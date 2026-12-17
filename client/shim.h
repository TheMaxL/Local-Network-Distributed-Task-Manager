/*
 * shim.h - TEMPORARY stand-in for M6's common/transport (M5).
 *
 * Same names, arguments and return codes as M6's transport.h. Once that is
 * merged and builds: delete this file and include "transport.h" instead.
 * Everything is static, so it cannot clash with M6's code at link time.
 */
#ifndef LANTASKER_CLIENT_SHIM_H
#define LANTASKER_CLIENT_SHIM_H

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.h"

#define TRANSPORT_OK          0
#define TRANSPORT_ERR        -1
#define TRANSPORT_ERR_CRC    -2
#define TRANSPORT_ERR_CLOSED -3
#define TRANSPORT_ERR_TOOBIG -4
#define TRANSPORT_ERR_IO     -5

/* Start with checksum = 0; pass the last result to continue with more data. */
static inline uint32_t shim_crc32(uint32_t checksum, const uint8_t *data,
                                  size_t data_len)
{
    checksum = ~checksum;
    for (size_t i = 0; i < data_len; i++) {
        checksum ^= data[i];
        for (int bit = 0; bit < 8; bit++)
            checksum = (checksum & 1u) ? (checksum >> 1) ^ 0xEDB88320u
                                       : checksum >> 1;
    }
    return ~checksum;
}

/* One send() may take only part of the data, so repeat until all is sent. */
static inline int shim_send_all(int fd, const uint8_t *data, size_t data_len)
{
    size_t sent = 0;

    while (sent < data_len) {
        ssize_t count = send(fd, data + sent, data_len - sent, MSG_NOSIGNAL);

        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            return TRANSPORT_ERR_IO;
        sent += (size_t)count;
    }
    return TRANSPORT_OK;
}

/* Likewise, one recv() may return only part of what we need. */
static inline int shim_recv_all(int fd, uint8_t *data, size_t data_len)
{
    size_t received = 0;

    while (received < data_len) {
        ssize_t count = recv(fd, data + received, data_len - received, 0);

        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            return TRANSPORT_ERR_IO;
        if (count == 0)
            return TRANSPORT_ERR_CLOSED;
        received += (size_t)count;
    }
    return TRANSPORT_OK;
}

/* Returns a connected socket, or TRANSPORT_ERR. */
static inline int tcp_connect(const char *ip, uint16_t port)
{
    struct sockaddr_in address;
    int fd;

    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1)
        return TRANSPORT_ERR;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return TRANSPORT_ERR;
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0) {
        int connect_errno = errno; /* close() may overwrite it */

        close(fd);
        errno = connect_errno;
        return TRANSPORT_ERR;
    }
    return fd;
}

static inline int send_packet(int fd, uint8_t type, uint32_t job_id,
                              const void *payload, uint32_t payload_len)
{
    uint8_t raw_header[PKT_HEADER_SIZE];
    pkt_header_t header;
    uint32_t checksum;

    if (payload_len > MAX_PAYLOAD)
        return TRANSPORT_ERR_TOOBIG;
    pkt_header_init(&header, type, job_id, payload_len);
    pkt_header_encode(&header, raw_header);
    checksum = shim_crc32(0, raw_header, sizeof raw_header);
    checksum = shim_crc32(checksum, payload, payload_len);
    pkt_header_set_crc(raw_header, checksum);

    if (shim_send_all(fd, raw_header, sizeof raw_header) != TRANSPORT_OK)
        return TRANSPORT_ERR;
    return shim_send_all(fd, payload, payload_len) == TRANSPORT_OK
               ? TRANSPORT_OK : TRANSPORT_ERR;
}

/* On success the caller must free(*payload_out). It is NULL if empty. */
static inline int recv_packet(int fd, pkt_header_t *header_out,
                              uint8_t **payload_out)
{
    uint8_t raw_header[PKT_HEADER_SIZE];
    uint8_t *payload = NULL;
    uint32_t checksum;
    int result;

    result = shim_recv_all(fd, raw_header, sizeof raw_header);
    if (result != TRANSPORT_OK)
        return result;
    result = pkt_header_decode(raw_header, header_out);
    if (result != ERR_NONE)
        return result == ERR_TOO_LARGE ? TRANSPORT_ERR_TOOBIG : TRANSPORT_ERR;

    if (header_out->payload_len > 0) {
        payload = malloc(header_out->payload_len);
        if (!payload)
            return TRANSPORT_ERR;
        result = shim_recv_all(fd, payload, header_out->payload_len);
        if (result != TRANSPORT_OK) {
            free(payload);
            return result;
        }
    }

    pkt_header_set_crc(raw_header, 0);
    checksum = shim_crc32(0, raw_header, sizeof raw_header);
    checksum = shim_crc32(checksum, payload, header_out->payload_len);
    if (checksum != header_out->crc32) {
        free(payload);
        return TRANSPORT_ERR_CRC;
    }
    *payload_out = payload;
    return TRANSPORT_OK;
}

/* Send one file: FILE_BEGIN (u32 size, then its name without the folder),
 * followed by FILE_DATA chunks. */
static inline int send_file(int fd, uint32_t job_id, const char *path)
{
    static uint8_t chunk[CHUNK_SIZE];
    uint8_t begin[4 + 2 + MAX_FILENAME];
    const char *last_slash = strrchr(path, '/');
    const char *name = last_slash ? last_slash + 1 : path;
    size_t name_len = strlen(name);
    FILE *file = fopen(path, "rb");
    long size = -1;
    uint32_t remaining;
    int result;

    if (!file)
        return TRANSPORT_ERR;
    if (fseek(file, 0, SEEK_END) == 0)
        size = ftell(file);
    if (size < 0 || size > (long)MAX_INPUT_FILE || name_len > MAX_FILENAME) {
        fclose(file);
        return TRANSPORT_ERR;
    }
    rewind(file);
    remaining = (uint32_t)size;

    put_u32(begin, remaining);
    put_u16(begin + 4, (uint16_t)name_len);
    memcpy(begin + 6, name, name_len);
    result = send_packet(fd, MSG_FILE_BEGIN, job_id, begin,
                         (uint32_t)(6 + name_len));

    while (result == TRANSPORT_OK && remaining > 0) {
        size_t wanted = remaining < CHUNK_SIZE ? remaining : CHUNK_SIZE;
        size_t count = fread(chunk, 1, wanted, file);

        if (count == 0) /* the file shrank while we were reading it */
            result = TRANSPORT_ERR;
        else
            result = send_packet(fd, MSG_FILE_DATA, job_id, chunk,
                                 (uint32_t)count);
        remaining -= (uint32_t)count;
    }
    fclose(file);
    return result;
}

#endif /* LANTASKER_CLIENT_SHIM_H */
