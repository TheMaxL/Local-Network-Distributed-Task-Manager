# LAN-Tasker Wire Protocol (v1)

Owner: M1. The code version of this spec is `common/protocol.h`, and the constants are in `common/config.h`. If this document and the header disagree, the header wins; report the mismatch to M1. The design follows `docs/Proposal.pdf`, and §8 lists the only departures.

## 1. Basics

| Item | Value |
|---|---|
| TCP port | `50001`: clients and workers connect to the server here |
| UDP port | `50000`: the server broadcasts `SERVER_HERE` every 2 s |
| Byte order | Every multi-byte integer is **big-endian** (network order) |
| Strings (`str`) | `u16 length` followed by that many bytes, with **no** NUL terminator |
| Max payload | `MAX_PAYLOAD` = 256 KiB per packet |

Every packet, on TCP and UDP alike, is a 16-byte header followed by `payload_len` bytes of payload.

## 2. Packet header (16 bytes)

```
offset size field        value
  0     2   magic        0x4C54 ("LT")
  2     1   version      1
  3     1   type         message ID (section 3)
  4     4   job_id       job id, or 0 when not applicable
  8     4   payload_len  0 .. MAX_PAYLOAD
 12     4   crc32        CRC-32 over the header (this field = 0) + payload
```

- **Sending:** encode the header with `crc32 = 0`, compute the CRC over the header bytes plus the payload, write the result into offset 12 (`pkt_header_set_crc`), then send.
- **Receiving:** read 16 bytes and decode them (`pkt_header_decode`). Read `payload_len` more bytes. Zero offset 12 in a copy of the raw header, recompute the CRC, and compare it with the received value.
- Encode and decode fields one at a time with the `put_*`/`get_*` helpers. **Never** `memcpy`/`send` a C struct: padding and endianness are not portable.
- TCP delivers bytes in order, so there is no sequence number.

## 3. Message types

The high nibble of the ID groups messages by direction.

**Source column:**
- **proposal**: named in Proposal.pdf feature 2b, or the `SERVER_HERE` beacon from feature 3
- **implied**: needed by the proposal's phases, edge cases or "chunk streaming", but not named there

| ID | Name | Direction | Payload | Source |
|---|---|---|---|---|
| 0x01 | `HELLO` | worker/client → server | `u8 role` (1=worker, 2=client), `str hostname` | proposal |
| 0x02 | `ACK` | any | `u8 acked_type`, `u32 id`: worker_id after HELLO from a worker, job_id after JOB_SUBMIT or CANCEL_REQ, otherwise 0 | proposal |
| 0x03 | `ERROR` | any | `u8 failed_type`, `u16 code` (section 5), `str message` | implied |
| 0x10 | `JOB_SUBMIT` | client → server | `u16 n_files`, `u32 cfg_len`, `cfg_len` bytes of raw task.cfg; then `n_files` file transfers (section 4) | proposal |
| 0x11 | `STATUS_REQ` | client → server | none; job_id goes in the header. The server replies with `JOB_STATUS` | implied |
| 0x12 | `LIST_REQ` | client → server | none. The server replies with `LIST_RESP` | implied |
| 0x13 | `CANCEL_REQ` | client → server | none; job_id goes in the header. The server replies `ACK` or `ERROR` | proposal |
| 0x20 | `JOB_STATUS` | server → client | `u8 state`; when the state is final, a result block follows | proposal |
| 0x21 | `LIST_RESP` | server → client | `u16 count`, then per job: `u32 job_id, u8 state, u32 worker_id (0 = none), str cmd` (at most 64 bytes) | implied |
| 0x30 | `JOB_ASSIGN` | server → worker | same payload as `JOB_SUBMIT`, job_id in the header; then the input files | proposal |
| 0x31 | `JOB_STARTED` | worker → server | none. Sent after `fork()`; moves the job from ASSIGNED to RUNNING | implied |
| 0x32 | `JOB_RESULT` | worker → server | result block | proposal |
| 0x40 | `FILE_BEGIN` | client → server, server → worker | `u32 size`, `str name` | implied |
| 0x41 | `FILE_DATA` | same | raw file bytes, 1..`CHUNK_SIZE` (32 KiB) | implied |
| 0x50 | `SERVER_HERE` | server → LAN, UDP 50000 | `u16 tcp_port`. Workers take the server's IP from `recvfrom()` | proposal |

### Result block
Used by `JOB_RESULT` and by a final `JOB_STATUS`:
```
i32 exit_code
u8  flags        bit0 TIMED_OUT  bit1 STDOUT_TRUNC  bit2 STDERR_TRUNC
u32 out_len      followed by out_len bytes of stdout   (<= MAX_OUTPUT, 64 KiB)
u32 err_len      followed by err_len bytes of stderr   (<= MAX_OUTPUT)
```
The worker truncates stdout or stderr beyond `MAX_OUTPUT` and sets the matching flag. On a timeout, `exit_code = 124` and `TIMED_OUT` is set. For a `CANCELLED` job, the result block is all zeros: exit 0, no flags, empty output.

### Job states (`u8`)
| Value | State | Source |
|---|---|---|
| 1 | `QUEUED` | proposal |
| 2 | `ASSIGNED` | proposal |
| 3 | `RUNNING` | proposal |
| 4 | `COMPLETED` | proposal |
| 5 | `FAILED` | proposal |
| 6 | `CANCELLED` | added (§8) |

```
QUEUED ──assign──▶ ASSIGNED ──JOB_STARTED──▶ RUNNING ──JOB_RESULT──▶ COMPLETED (exit 0)
  │  ▲                 │                        │                  └▶ FAILED (exit ≠ 0 / timeout)
  │  └── worker lost ──┴────────────────────────┘
  └──CANCEL_REQ──▶ CANCELLED
```

Worker IDLE/BUSY state never goes over the wire. It is defined in `server/workers.h` (M3), not here.

## 4. File transfer

A file is one `FILE_BEGIN` followed by `FILE_DATA` packets. The receiver knows the file is complete once it has received `size` bytes; there is no end marker. A zero-byte file is a `FILE_BEGIN` with no data packets.

- `name` must be a bare file name: no `/`, not `.` or `..`, and at most `MAX_FILENAME` bytes. The receiver rejects anything else with `ERROR BAD_PAYLOAD`.
- Each input file is limited to `MAX_INPUT_FILE` (64 MiB).
- Every packet carries its own CRC, so files have no separate checksum.
- Files travel client → server (staged in `staging/<job_id>/`) → worker (written to `workdir.XXXXXX/`). Only input files are transferred. A job returns its stdout, stderr and exit code in the result block.

## 5. Error codes

| Code | Name | Typical cause | After sending |
|---|---|---|---|
| 1 | `BAD_MAGIC` | wrong magic | close the connection without sending (stream untrusted) |
| 2 | `BAD_VERSION` | version ≠ 1 | close the connection without sending |
| 3 | `BAD_CRC` | CRC mismatch | send the ERROR, then close |
| 4 | `BAD_TYPE` | unknown message type | keep the connection open |
| 5 | `BAD_PAYLOAD` | payload too short, bad string, bad file name | keep the connection open |
| 6 | `TOO_LARGE` | `payload_len > MAX_PAYLOAD`, or a file over `MAX_INPUT_FILE` | send, then close |
| 7 | `BAD_CFG` | task.cfg failed `taskcfg_validate` | keep the connection open |
| 8 | `NO_SUCH_JOB` | unknown job_id | keep the connection open |
| 9 | `NOT_CANCELLABLE` | the job is not QUEUED | keep the connection open |
| 10 | `SERVER_FULL` | `MAX_CLIENTS` / `MAX_WORKERS` / `MAX_JOBS` reached | send, then close |

When a worker's connection closes for any reason, the server requeues that worker's job (phase 5).

## 6. Flows (these follow the Proposal.pdf phase diagrams)

### Phase 0: Discovery and registration
1. The server opens TCP 50001 and UDP 50000, and broadcasts `SERVER_HERE{tcp_port}` every `BEACON_INTERVAL_MS`.
2. A worker receives the beacon, connects over TCP, and sends `HELLO{role=1, hostname}`.
3. The server registers the worker as IDLE, adds it to the round-robin ring, and replies `ACK{HELLO, worker_id}`. It then calls `dispatch_try()`.

The first packet on any TCP connection must be `HELLO`. A client sends `HELLO{role=2}`, and the server replies `ACK{HELLO, 0}`.

### Phase 1: Submit
```
client                         server
  HELLO ─────────────────────▶
  ◀───────────────────── ACK
  JOB_SUBMIT{n, cfg} ────────▶  validate cfg (ERROR BAD_CFG on failure)
  FILE_BEGIN/FILE_DATA… ×n ──▶  write staging/<job_id>/
  ◀──────── ACK{JOB_SUBMIT, job_id}
  ◀──────── JOB_STATUS{QUEUED}  then dispatch_try()
  (waits for the final JOB_STATUS)
```

### Phase 2: Assign (round-robin)
`dispatch_try()` takes the head of the FIFO queue. It then advances the ring pointer to the next IDLE worker, skipping BUSY and disconnected ones. If the queue is empty, or no worker is idle, it returns. Once it finds a worker:
1. It sends `JOB_ASSIGN` and the input files from staging.
2. The job becomes ASSIGNED and the worker BUSY.

### Phase 3: Execute
The worker creates `workdir.XXXXXX/`, receives the files, forks, and sends `JOB_STARTED`, which moves the job to RUNNING. The child runs `/bin/sh -c CMD`. The parent captures stdout and stderr with the timeout from task.cfg; on timeout it sends `SIGKILL` and sets exit code 124. The worker then sends `JOB_RESULT` and removes the workdir.

### Phase 4: Result
The server marks the job COMPLETED (exit 0) or FAILED (anything else, including a timeout). It removes `staging/<job_id>/` (`rm -rf`) and marks the worker IDLE. It sends the final `JOB_STATUS` with the result block to the submitter, then calls `dispatch_try()`.

### Phase 5: Worker lost mid-job
`poll()` reports POLLHUP or POLLERR, or `recv()` returns 0. The server closes the worker's connection. If the worker had a job, the server sets that job back to QUEUED and pushes it onto the **head** of the queue, removes the worker from the ring, and calls `dispatch_try()`. The submitting client sees no change and keeps waiting.

### Status, list and cancel
- `STATUS_REQ` → `JOB_STATUS` (with the result block if the job is finished), or `ERROR NO_SUCH_JOB`.
- `LIST_REQ` → `LIST_RESP` with every job the server knows about.
- `CANCEL_REQ` works only on a QUEUED job. The server removes the job from the queue, deletes `staging/<job_id>/`, replies `ACK{CANCEL_REQ, job_id}`, and sends `JOB_STATUS{CANCELLED}` to the original submitter if that client is still connected. A job in any other state gets `ERROR NOT_CANCELLABLE`.

If a submitter disconnects, its job keeps running, and its status updates are dropped. Anyone can query the result later with `STATUS_REQ`.

## 7. task.cfg keys
The parser lives in `taskcfg.c` (M6):

| Key | Meaning |
|---|---|
| `CMD` | shell command, run with `/bin/sh -c` |
| `Inputs` | comma-separated input files (at most `MAX_INPUTS`) |
| `Timeout` | seconds; default `DEFAULT_TIMEOUT_S` (60) |

## 8. Departures from Proposal.pdf

| Change | Proposal.pdf | v1 protocol | Why |
|---|---|---|---|
| No UDP completion alert | Feature 1a says "custom protocol over TCP (with UDP for completion alerts)" | Results go to the client over TCP only, as in the phase 4 diagram. UDP carries only `SERVER_HERE` | The diagrams never use a UDP alert, and the TCP result already reaches the waiting client |
| `CANCELLED` state | The state machine is `QUEUED → ASSIGNED → RUNNING → COMPLETED / FAILED` | Adds `CANCELLED = 6` for queued jobs removed by `CANCEL_REQ` | A client waiting on a job that gets cancelled needs a final status. Without it, the client would wait forever |
