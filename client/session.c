/*
 * session.c - connect to the server, say HELLO, receive replies (M5).
 * See session.h.
 */
#include "session.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shim.h" /* TEMPORARY: becomes "transport.h" once M6 is merged */

/* HELLO payload: u8 role, then our hostname as u16 length + bytes. */
static int send_hello(int server_fd)
{
    char hostname[MAX_HOSTNAME + 1];
    uint8_t payload[1 + 2 + MAX_HOSTNAME];
    size_t hostname_len;

    if (gethostname(hostname, sizeof hostname) != 0)
        strcpy(hostname, "unknown");
    hostname[MAX_HOSTNAME] = '\0'; /* a long name may arrive unterminated */
    hostname_len = strlen(hostname);

    put_u8(payload, ROLE_CLIENT);
    put_u16(payload + 1, (uint16_t)hostname_len);
    memcpy(payload + 3, hostname, hostname_len);
    return send_packet(server_fd, MSG_HELLO, 0, payload,
                       (uint32_t)(3 + hostname_len));
}

/* ERROR payload: u8 failed_type, u16 code, then u16 length + message. */
static void print_server_error(const uint8_t *payload, uint32_t payload_len)
{
    uint16_t message_len;

    if (payload_len < 5 || payload_len - 5 < get_u16(payload + 3)) {
        fprintf(stderr, "client: the server sent a malformed error\n");
        return;
    }
    message_len = get_u16(payload + 3);
    fprintf(stderr, "client: server error %s: %.*s\n",
            proto_error_name(get_u16(payload + 1)), (int)message_len,
            (const char *)(payload + 5));
}

int session_receive(int server_fd, uint8_t expected_type,
                    pkt_header_t *header_out, uint8_t **payload_out)
{
    *payload_out = NULL;
    if (recv_packet(server_fd, header_out, payload_out) != TRANSPORT_OK) {
        fprintf(stderr, "client: connection lost or reply damaged\n");
        return -1;
    }
    if (header_out->type == expected_type)
        return 0;

    if (header_out->type == MSG_ERROR)
        print_server_error(*payload_out, header_out->payload_len);
    else
        fprintf(stderr, "client: expected %s from the server, got %s\n",
                proto_type_name(expected_type),
                proto_type_name(header_out->type));
    free(*payload_out);
    *payload_out = NULL;
    return -1;
}

/* ACK payload: u8 acked_type, u32 id. */
int session_receive_ack(int server_fd, uint8_t request_type, uint32_t *id_out)
{
    pkt_header_t header;
    uint8_t *payload;
    int is_for_request;

    if (session_receive(server_fd, MSG_ACK, &header, &payload) != 0)
        return -1;
    is_for_request = header.payload_len == 5 && get_u8(payload) == request_type;
    if (is_for_request)
        *id_out = get_u32(payload + 1);
    else
        fprintf(stderr, "client: the server's ACK is not for our %s\n",
                proto_type_name(request_type));
    free(payload);
    return is_for_request ? 0 : -1;
}

int session_open(const char *server_ip)
{
    struct in_addr parsed_ip; /* only used to check the text */
    uint32_t ack_id;          /* always 0 for a client's HELLO */
    int server_fd;

    /* inet_pton turns IP text into the 4 bytes the network uses; 1 = valid */
    if (inet_pton(AF_INET, server_ip, &parsed_ip) != 1) {
        fprintf(stderr, "client: '%s' is not an IP address like 192.168.1.10\n",
                server_ip);
        return -1;
    }
    server_fd = tcp_connect(server_ip, TCP_PORT);
    if (server_fd < 0) {
        fprintf(stderr, "client: cannot connect to %s port %d: %s\n",
                server_ip, TCP_PORT, strerror(errno));
        return -1;
    }
    if (send_hello(server_fd) != TRANSPORT_OK) {
        fprintf(stderr, "client: could not send HELLO\n");
        close(server_fd);
        return -1;
    }
    if (session_receive_ack(server_fd, MSG_HELLO, &ack_id) != 0) {
        close(server_fd);
        return -1;
    }
    return server_fd;
}
