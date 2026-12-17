/*
 * shim.c - TEMPORARY stand-ins for M6's common code (M4). See shim.h.
 */
#include "shim.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

uint32_t wrk_crc32(uint32_t crc, const void *buf, size_t len)
{
    const uint8_t *p = buf;

    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

int wrk_send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    size_t sent = 0;

    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);

        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return WRK_ERR_IO;
        sent += (size_t)n;
    }
    return WRK_OK;
}

int wrk_recv_all(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    size_t got = 0;

    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);

        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return WRK_ERR_IO;
        if (n == 0)
            return WRK_ERR_CLOSED;
        got += (size_t)n;
    }
    return WRK_OK;
}

int wrk_tcp_connect(const char *ip, uint16_t port)
{
    struct sockaddr_in addr;
    int fd;

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1)
        return WRK_ERR;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return WRK_ERR;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        int saved = errno;

        close(fd);
        errno = saved;
        return WRK_ERR;
    }
    return fd;
}

int wrk_send_packet(int fd, uint8_t type, uint32_t job_id,
                    const void *payload, uint32_t len)
{
    uint8_t raw[PKT_HEADER_SIZE];
    pkt_header_t h;
    uint32_t crc;

    if (len > MAX_PAYLOAD)
        return WRK_ERR_TOOBIG;
    pkt_header_init(&h, type, job_id, len);
    pkt_header_encode(&h, raw);
    crc = wrk_crc32(0, raw, sizeof raw);
    if (len > 0)
        crc = wrk_crc32(crc, payload, len);
    pkt_header_set_crc(raw, crc);

    if (wrk_send_all(fd, raw, sizeof raw) != WRK_OK)
        return WRK_ERR_IO;
    if (len > 0 && wrk_send_all(fd, payload, len) != WRK_OK)
        return WRK_ERR_IO;
    return WRK_OK;
}

int wrk_recv_packet(int fd, pkt_header_t *h, uint8_t **payload_out)
{
    uint8_t raw[PKT_HEADER_SIZE];
    uint8_t *payload = NULL;
    uint32_t crc;
    int rc;

    *payload_out = NULL;
    rc = wrk_recv_all(fd, raw, sizeof raw);
    if (rc != WRK_OK)
        return rc;
    rc = pkt_header_decode(raw, h);
    if (rc != ERR_NONE)
        return rc == ERR_TOO_LARGE ? WRK_ERR_TOOBIG : WRK_ERR;

    if (h->payload_len > 0) {
        payload = malloc(h->payload_len);
        if (!payload)
            return WRK_ERR;
        rc = wrk_recv_all(fd, payload, h->payload_len);
        if (rc != WRK_OK) {
            free(payload);
            return rc;
        }
    }

    pkt_header_set_crc(raw, 0);
    crc = wrk_crc32(0, raw, sizeof raw);
    if (h->payload_len > 0)
        crc = wrk_crc32(crc, payload, h->payload_len);
    if (crc != h->crc32) {
        free(payload);
        return WRK_ERR_CRC;
    }
    *payload_out = payload;
    return WRK_OK;
}

int wrk_packet_check(const uint8_t *raw, size_t len, pkt_header_t *h)
{
    uint8_t hdr[PKT_HEADER_SIZE];
    uint32_t crc;

    if (len < PKT_HEADER_SIZE)
        return WRK_ERR;
    if (pkt_header_decode(raw, h) != ERR_NONE)
        return WRK_ERR;
    if (len != PKT_HEADER_SIZE + (size_t)h->payload_len)
        return WRK_ERR;

    memcpy(hdr, raw, sizeof hdr);
    pkt_header_set_crc(hdr, 0);
    crc = wrk_crc32(0, hdr, sizeof hdr);
    crc = wrk_crc32(crc, raw + PKT_HEADER_SIZE, h->payload_len);
    return crc == h->crc32 ? WRK_OK : WRK_ERR_CRC;
}

/* Trim leading/trailing whitespace in place; returns the new start. */
static char *trim(char *s)
{
    char *end;

    while (*s && isspace((unsigned char)*s))
        s++;
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return s;
}

int wrk_cfg_parse(const uint8_t *raw, size_t len, wrk_cfg_t *out)
{
    char buf[MAX_CFG_SIZE + 1];
    char *line, *next;
    int have_cmd = 0;

    if (len > MAX_CFG_SIZE)
        return -1;
    memcpy(buf, raw, len);
    buf[len] = '\0';
    out->cmd[0] = '\0';
    out->timeout_s = DEFAULT_TIMEOUT_S;

    for (line = buf; line; line = next) {
        char *key, *val;
        size_t sep;

        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        line = trim(line);
        if (*line == '\0' || *line == '#')
            continue;

        sep = strcspn(line, "=:");
        if (line[sep] == '\0')
            return -1;                       /* no separator */
        line[sep] = '\0';
        key = trim(line);
        val = trim(line + sep + 1);

        if (strcasecmp(key, "CMD") == 0) {
            if (*val == '\0')
                return -1;
            strcpy(out->cmd, val);           /* fits: val is inside buf */
            have_cmd = 1;
        } else if (strcasecmp(key, "Timeout") == 0) {
            char *end;
            long t;

            errno = 0;
            t = strtol(val, &end, 10);
            if (errno || end == val || *end != '\0' || t <= 0 || t > 86400)
                return -1;
            out->timeout_s = (int)t;
        }
        /* Inputs and unknown keys: ignored by the worker. */
    }
    return have_cmd ? 0 : -1;
}
