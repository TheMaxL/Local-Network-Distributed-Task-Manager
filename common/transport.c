#include "transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "crc32.h"

/* ---------- Socket setup ---------- */

int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return TRANSPORT_ERR;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return TRANSPORT_ERR;
    return TRANSPORT_OK;
}

int tcp_listen(uint16_t port, int backlog) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return TRANSPORT_ERR;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return TRANSPORT_ERR;
    }
    if (listen(fd, backlog) < 0) {
        close(fd);
        return TRANSPORT_ERR;
    }
    return fd;
}

int tcp_connect(const char *ip, uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return TRANSPORT_ERR;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) <= 0) {
        close(fd);
        return TRANSPORT_ERR;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return TRANSPORT_ERR;
    }
    return fd;
}

int tcp_accept(int listen_fd, char *peer_ip_out, size_t peer_ip_len) {
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int fd = accept(listen_fd, (struct sockaddr *)&peer, &peer_len);
    if (fd < 0) return TRANSPORT_ERR;

    if (peer_ip_out && peer_ip_len > 0) {
        inet_ntop(AF_INET, &peer.sin_addr, peer_ip_out, (socklen_t)peer_ip_len);
    }
    return fd;
}

int udp_open_broadcast(uint16_t port) {
    (void)port;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return TRANSPORT_ERR;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    return fd;
}

int udp_open_listen(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return TRANSPORT_ERR;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return TRANSPORT_ERR;
    }
    return fd;
}

int udp_send_broadcast(int fd, uint16_t port, const void *buf, size_t len) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    ssize_t n = sendto(fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr));
    return (n == (ssize_t)len) ? TRANSPORT_OK : TRANSPORT_ERR;
}

ssize_t udp_recv(int fd, void *buf, size_t len) {
    return recvfrom(fd, buf, len, 0, NULL, NULL);
}

/* ---------- Full-buffer I/O ---------- */

int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return TRANSPORT_ERR_IO;
        }
        if (n == 0) return TRANSPORT_ERR_CLOSED;
        sent += (size_t)n;
    }
    return TRANSPORT_OK;
}

int recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return TRANSPORT_ERR_IO;
        }
        if (n == 0) return TRANSPORT_ERR_CLOSED;
        got += (size_t)n;
    }
    return TRANSPORT_OK;
}

/* ---------- Framed packet I/O ---------- */

int send_packet(int fd, uint8_t type, uint32_t job_id,
                const void *payload, uint32_t len)
{
    if (len > MAX_PAYLOAD) return TRANSPORT_ERR_TOOBIG;

    pkt_header_t h;
    pkt_header_init(&h, type, job_id, len);

    uint8_t header[PKT_HEADER_SIZE];
    pkt_header_encode(&h, header); /* crc field = 0 */

    /* CRC32 over header (crc=0) + payload, incremental (no malloc). */
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, header, PKT_HEADER_SIZE);
    if (len > 0 && payload != NULL) {
        crc = crc32_update(crc, payload, len);
    }
    crc = crc32_final(crc);

    pkt_header_set_crc(header, crc);

    if (send_all(fd, header, PKT_HEADER_SIZE) != TRANSPORT_OK)
        return TRANSPORT_ERR;
    if (len > 0 && payload != NULL) {
        if (send_all(fd, payload, len) != TRANSPORT_OK)
            return TRANSPORT_ERR;
    }
    return TRANSPORT_OK;
}

int recv_packet(int fd, pkt_header_t *hdr_out, uint8_t **payload_out)
{
    uint8_t raw_header[PKT_HEADER_SIZE];
    int rc = recv_all(fd, raw_header, PKT_HEADER_SIZE);
    if (rc != TRANSPORT_OK) return rc;

    pkt_header_t h;
    int dec = pkt_header_decode(raw_header, &h);
    if (dec != ERR_NONE) {
        if (dec == ERR_TOO_LARGE) return TRANSPORT_ERR_TOOBIG;
        return TRANSPORT_ERR;
    }

    uint8_t *payload = NULL;
    if (h.payload_len > 0) {
        payload = (uint8_t *)malloc(h.payload_len);
        if (!payload) return TRANSPORT_ERR;
        rc = recv_all(fd, payload, h.payload_len);
        if (rc != TRANSPORT_OK) {
            free(payload);
            return rc;
        }
    }

    /* Recompute CRC over header (crc field zeroed) + payload */
    uint8_t zero_crc_header[PKT_HEADER_SIZE];
    memcpy(zero_crc_header, raw_header, PKT_HEADER_SIZE);
    pkt_header_set_crc(zero_crc_header, 0);

    uint32_t computed = 0xFFFFFFFFu;
    computed = crc32_update(computed, zero_crc_header, PKT_HEADER_SIZE);
    if (h.payload_len > 0) {
        computed = crc32_update(computed, payload, h.payload_len);
    }
    computed = crc32_final(computed);

    if (computed != h.crc32) {
        free(payload);
        return TRANSPORT_ERR_CRC;
    }

    if (hdr_out) *hdr_out = h;
    if (payload_out) *payload_out = payload;
    return TRANSPORT_OK;
}

int recv_packet_expect(int fd, uint8_t expected_type, uint32_t expected_job_id,
                       pkt_header_t *hdr_out, uint8_t **payload_out)
{
    pkt_header_t h;
    uint8_t *payload = NULL;
    int rc = recv_packet(fd, &h, &payload);
    if (rc != TRANSPORT_OK) return rc;

    if (h.type != expected_type || h.job_id != expected_job_id) {
        free(payload);
        return TRANSPORT_ERR;
    }

    if (hdr_out) *hdr_out = h;
    if (payload_out) *payload_out = payload;
    return TRANSPORT_OK;
}

/* ---------- Chunked file transfer ---------- */

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

int send_file(int fd, uint32_t job_id, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return TRANSPORT_ERR;

    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return TRANSPORT_ERR; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return TRANSPORT_ERR; }
    rewind(fp);
    uint32_t file_size = (uint32_t)sz;

    const char *name = path_basename(path);
    size_t name_len = strlen(name);
    if (name_len > 0xFFFF) { fclose(fp); return TRANSPORT_ERR; }

    /* FILE_BEGIN payload: u32 file_size, u16 name_len, name bytes */
    uint32_t begin_len = 4 + 2 + (uint32_t)name_len;
    uint8_t *begin = (uint8_t *)malloc(begin_len);
    if (!begin) { fclose(fp); return TRANSPORT_ERR; }
    put_u32(begin + 0, file_size);
    put_u16(begin + 4, (uint16_t)name_len);
    memcpy(begin + 6, name, name_len);

    int rc = send_packet(fd, MSG_FILE_BEGIN, job_id, begin, begin_len);
    free(begin);
    if (rc != TRANSPORT_OK) { fclose(fp); return rc; }

    uint32_t chunk_cap = CHUNK_SIZE;
    if (chunk_cap > MAX_PAYLOAD) chunk_cap = MAX_PAYLOAD;
    uint8_t *buf = (uint8_t *)malloc(chunk_cap);
    if (!buf) { fclose(fp); return TRANSPORT_ERR; }

    uint32_t remaining = file_size;
    while (remaining > 0) {
        uint32_t want = remaining < chunk_cap ? remaining : chunk_cap;
        size_t got = fread(buf, 1, want, fp);
        if (got == 0) { rc = TRANSPORT_ERR; break; }
        rc = send_packet(fd, MSG_FILE_DATA, job_id, buf, (uint32_t)got);
        if (rc != TRANSPORT_OK) break;
        remaining -= (uint32_t)got;
    }

    free(buf);
    fclose(fp);
    return rc;
}

int recv_file(int fd, uint32_t expected_job_id, const char *out_path) {
    pkt_header_t h;
    uint8_t *payload = NULL;
    int rc = recv_packet(fd, &h, &payload);
    if (rc != TRANSPORT_OK) return rc;

    if (h.type != MSG_FILE_BEGIN || h.job_id != expected_job_id) {
        free(payload);
        return TRANSPORT_ERR;
    }
    if (h.payload_len < 6) { free(payload); return TRANSPORT_ERR; }

    uint32_t file_size = get_u32(payload + 0);
    uint16_t name_len  = get_u16(payload + 4);
    if (h.payload_len < 6u + name_len) { free(payload); return TRANSPORT_ERR; }
    free(payload);

    FILE *fp = fopen(out_path, "wb");
    if (!fp) return TRANSPORT_ERR;

    uint32_t remaining = file_size;
    while (remaining > 0) {
        pkt_header_t dh;
        uint8_t *dpay = NULL;
        rc = recv_packet(fd, &dh, &dpay);
        if (rc != TRANSPORT_OK) { fclose(fp); return rc; }

        if (dh.type != MSG_FILE_DATA || dh.job_id != expected_job_id ||
            dh.payload_len == 0 || dh.payload_len > remaining) {
            free(dpay);
            fclose(fp);
            return TRANSPORT_ERR;
        }
        if (fwrite(dpay, 1, dh.payload_len, fp) != dh.payload_len) {
            free(dpay);
            fclose(fp);
            return TRANSPORT_ERR;
        }
        remaining -= dh.payload_len;
        free(dpay);
    }

    fclose(fp);
    return TRANSPORT_OK;
}