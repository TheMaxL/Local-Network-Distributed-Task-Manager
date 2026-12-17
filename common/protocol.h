/*
 * protocol.h - LAN-Tasker wire protocol (single source of truth).
 *
 * Owner: M1. Do not change this file without telling M1: every binary
 * depends on it. Full spec: docs/protocol.md.
 *
 * Rules:
 *   - Every packet (TCP and UDP) starts with a 16-byte header (below).
 *   - All multi-byte integers go over the wire in network byte order
 *     (big-endian). Use the put_* / get_* helpers below; never memcpy a
 *     struct onto the wire.
 *   - Strings in payloads are "str": u16 length + bytes, no NUL.
 */
#ifndef LANTASKER_PROTOCOL_H
#define LANTASKER_PROTOCOL_H

#include <stdint.h>

#include "config.h"

/* ------------------------------------------------------------------ */
/* Header                                                              */
/* ------------------------------------------------------------------ */

#define PROTO_MAGIC       0x4C54u /* "LT" */
#define PROTO_VERSION     1u
#define PKT_HEADER_SIZE   16u

/*
 * Wire layout (offsets in bytes):
 *    0  u16 magic        PROTO_MAGIC
 *    2  u8  version      PROTO_VERSION
 *    3  u8  type         enum msg_type
 *    4  u32 job_id       0 when not applicable
 *    8  u32 payload_len  <= MAX_PAYLOAD
 *   12  u32 crc32        CRC32 over header (this field = 0) + payload
 *
 * Sending:   encode with crc32 = 0, compute CRC over header+payload,
 *            then pkt_header_set_crc().
 * Receiving: decode, read the payload, pkt_header_set_crc(buf, 0) on a
 *            copy of the raw header, recompute and compare with h.crc32.
 */
typedef struct {
    uint16_t magic;
    uint8_t  version;
    uint8_t  type;
    uint32_t job_id;
    uint32_t payload_len;
    uint32_t crc32;
} pkt_header_t;

/* ------------------------------------------------------------------ */
/* Message types (high nibble = group)                                 */
/* ------------------------------------------------------------------ */

enum msg_type {
    /* 0x0_ control */
    MSG_HELLO        = 0x01, /* worker/client -> server */
    MSG_ACK          = 0x02, /* any */
    MSG_ERROR        = 0x03, /* any */

    /* 0x1_ client -> server */
    MSG_JOB_SUBMIT   = 0x10,
    MSG_STATUS_REQ   = 0x11,
    MSG_LIST_REQ     = 0x12,
    MSG_CANCEL_REQ   = 0x13,

    /* 0x2_ server -> client */
    MSG_JOB_STATUS   = 0x20,
    MSG_LIST_RESP    = 0x21,

    /* 0x3_ server <-> worker */
    MSG_JOB_ASSIGN   = 0x30, /* server -> worker */
    MSG_JOB_STARTED  = 0x31, /* worker -> server */
    MSG_JOB_RESULT   = 0x32, /* worker -> server */

    /* 0x4_ file transfer (client -> server -> worker) */
    MSG_FILE_BEGIN   = 0x40,
    MSG_FILE_DATA    = 0x41,

    /* 0x5_ UDP */
    MSG_SERVER_HERE  = 0x50  /* server -> LAN, UDP_PORT */
};

/* HELLO role */
enum peer_role {
    ROLE_WORKER = 1,
    ROLE_CLIENT = 2
};

/* Job states (u8 on the wire) */
enum job_state {
    JOB_QUEUED    = 1,
    JOB_ASSIGNED  = 2,
    JOB_RUNNING   = 3,
    JOB_COMPLETED = 4,
    JOB_FAILED    = 5,
    JOB_CANCELLED = 6  /* added: not in Proposal.pdf, see protocol.md 8 */
};

/* Result block flags */
#define RES_TIMED_OUT     0x01u
#define RES_STDOUT_TRUNC  0x02u
#define RES_STDERR_TRUNC  0x04u

/* ERROR codes (u16 on the wire). 0 means "no error" in C code only. */
enum proto_error {
    ERR_NONE            = 0,
    ERR_BAD_MAGIC       = 1,
    ERR_BAD_VERSION     = 2,
    ERR_BAD_CRC         = 3,
    ERR_BAD_TYPE        = 4,
    ERR_BAD_PAYLOAD     = 5,
    ERR_TOO_LARGE       = 6,
    ERR_BAD_CFG         = 7,
    ERR_NO_SUCH_JOB     = 8,
    ERR_NOT_CANCELLABLE = 9,
    ERR_SERVER_FULL     = 10
};

_Static_assert(PKT_HEADER_SIZE == 16, "header must be 16 bytes");
_Static_assert(MSG_SERVER_HERE <= 0xFF, "message types must fit in u8");
_Static_assert(MAX_PAYLOAD >= CHUNK_SIZE, "a FILE_DATA chunk must fit in one packet");
_Static_assert(MAX_PAYLOAD >= 2 * MAX_OUTPUT + 64,
               "a full JOB_RESULT must fit in one packet");

/* ------------------------------------------------------------------ */
/* Big-endian buffer helpers                                           */
/* ------------------------------------------------------------------ */

static inline void put_u8(uint8_t *p, uint8_t v) { p[0] = v; }

static inline void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static inline void put_i32(uint8_t *p, int32_t v) { put_u32(p, (uint32_t)v); }

static inline uint8_t get_u8(const uint8_t *p) { return p[0]; }

static inline uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline int32_t get_i32(const uint8_t *p)
{
    uint32_t v = get_u32(p);
    /* portable two's-complement conversion */
    return v <= (uint32_t)INT32_MAX ? (int32_t)v
                                    : -(int32_t)(UINT32_MAX - v) - 1;
}

/* ------------------------------------------------------------------ */
/* Header encode / decode                                              */
/* ------------------------------------------------------------------ */

static inline void pkt_header_init(pkt_header_t *h, uint8_t type,
                                   uint32_t job_id, uint32_t payload_len)
{
    h->magic = PROTO_MAGIC;
    h->version = PROTO_VERSION;
    h->type = type;
    h->job_id = job_id;
    h->payload_len = payload_len;
    h->crc32 = 0;
}

static inline void pkt_header_encode(const pkt_header_t *h,
                                     uint8_t out[PKT_HEADER_SIZE])
{
    put_u16(out + 0, h->magic);
    put_u8(out + 2, h->version);
    put_u8(out + 3, h->type);
    put_u32(out + 4, h->job_id);
    put_u32(out + 8, h->payload_len);
    put_u32(out + 12, h->crc32);
}

/* Overwrite the crc32 field of an already-encoded header. */
static inline void pkt_header_set_crc(uint8_t buf[PKT_HEADER_SIZE], uint32_t crc)
{
    put_u32(buf + 12, crc);
}

/*
 * Decode and sanity-check a raw header. Returns ERR_NONE, ERR_BAD_MAGIC,
 * ERR_BAD_VERSION or ERR_TOO_LARGE. On BAD_MAGIC/BAD_VERSION close the
 * connection; the stream can no longer be trusted. Unknown types are not
 * rejected here: the handler answers ERR_BAD_TYPE (see proto_type_known).
 */
static inline int pkt_header_decode(const uint8_t in[PKT_HEADER_SIZE],
                                    pkt_header_t *h)
{
    h->magic = get_u16(in + 0);
    h->version = get_u8(in + 2);
    h->type = get_u8(in + 3);
    h->job_id = get_u32(in + 4);
    h->payload_len = get_u32(in + 8);
    h->crc32 = get_u32(in + 12);

    if (h->magic != PROTO_MAGIC)
        return ERR_BAD_MAGIC;
    if (h->version != PROTO_VERSION)
        return ERR_BAD_VERSION;
    if (h->payload_len > MAX_PAYLOAD)
        return ERR_TOO_LARGE;
    return ERR_NONE;
}

/* ------------------------------------------------------------------ */
/* Names (for logs and the CLI)                                        */
/* ------------------------------------------------------------------ */

/* 1 if t is a defined message type, 0 otherwise (answer ERR_BAD_TYPE). */
static inline int proto_type_known(uint8_t t)
{
    switch (t) {
    case MSG_HELLO: case MSG_ACK: case MSG_ERROR:
    case MSG_JOB_SUBMIT: case MSG_STATUS_REQ: case MSG_LIST_REQ:
    case MSG_CANCEL_REQ:
    case MSG_JOB_STATUS: case MSG_LIST_RESP:
    case MSG_JOB_ASSIGN: case MSG_JOB_STARTED: case MSG_JOB_RESULT:
    case MSG_FILE_BEGIN: case MSG_FILE_DATA:
    case MSG_SERVER_HERE:
        return 1;
    default:
        return 0;
    }
}

static inline const char *proto_type_name(uint8_t t)
{
    switch (t) {
    case MSG_HELLO:       return "HELLO";
    case MSG_ACK:         return "ACK";
    case MSG_ERROR:       return "ERROR";
    case MSG_JOB_SUBMIT:  return "JOB_SUBMIT";
    case MSG_STATUS_REQ:  return "STATUS_REQ";
    case MSG_LIST_REQ:    return "LIST_REQ";
    case MSG_CANCEL_REQ:  return "CANCEL_REQ";
    case MSG_JOB_STATUS:  return "JOB_STATUS";
    case MSG_LIST_RESP:   return "LIST_RESP";
    case MSG_JOB_ASSIGN:  return "JOB_ASSIGN";
    case MSG_JOB_STARTED: return "JOB_STARTED";
    case MSG_JOB_RESULT:  return "JOB_RESULT";
    case MSG_FILE_BEGIN:  return "FILE_BEGIN";
    case MSG_FILE_DATA:   return "FILE_DATA";
    case MSG_SERVER_HERE: return "SERVER_HERE";
    default:              return "UNKNOWN";
    }
}

static inline const char *proto_state_name(uint8_t s)
{
    switch (s) {
    case JOB_QUEUED:    return "QUEUED";
    case JOB_ASSIGNED:  return "ASSIGNED";
    case JOB_RUNNING:   return "RUNNING";
    case JOB_COMPLETED: return "COMPLETED";
    case JOB_FAILED:    return "FAILED";
    case JOB_CANCELLED: return "CANCELLED";
    default:            return "UNKNOWN";
    }
}

static inline int proto_state_is_final(uint8_t s)
{
    return s == JOB_COMPLETED || s == JOB_FAILED || s == JOB_CANCELLED;
}

static inline const char *proto_error_name(uint16_t e)
{
    switch (e) {
    case ERR_NONE:            return "NONE";
    case ERR_BAD_MAGIC:       return "BAD_MAGIC";
    case ERR_BAD_VERSION:     return "BAD_VERSION";
    case ERR_BAD_CRC:         return "BAD_CRC";
    case ERR_BAD_TYPE:        return "BAD_TYPE";
    case ERR_BAD_PAYLOAD:     return "BAD_PAYLOAD";
    case ERR_TOO_LARGE:       return "TOO_LARGE";
    case ERR_BAD_CFG:         return "BAD_CFG";
    case ERR_NO_SUCH_JOB:     return "NO_SUCH_JOB";
    case ERR_NOT_CANCELLABLE: return "NOT_CANCELLABLE";
    case ERR_SERVER_FULL:     return "SERVER_FULL";
    default:                  return "UNKNOWN";
    }
}

#endif /* LANTASKER_PROTOCOL_H */
