# Local-Network-Distributed-Task-Manager

## Overview

LAN-Tasker is a lightweight networked task manager written in C. A central manager server queues jobs, assigns them round-robin to worker daemons, and returns the results to the submitting client over the LAN. A print job is just an execution task whose command produces a printable file.

- **server**: FIFO job queue, round-robin worker ring, file staging; one `poll()` loop for all connections.
- **worker**: finds the server from its UDP beacon, connects over TCP, and runs jobs with `fork()`/`exec()`.
- **client**: CLI to submit a `task.cfg` bundle and to check status, list jobs, and cancel queued jobs.

The design is in `docs/Proposal.pdf` (local only; PDFs are gitignored). The wire protocol is in [docs/protocol.md](docs/protocol.md).

## Repo layout

| Path                                                       | Purpose                                                   | Owner |
| ---------------------------------------------------------- | --------------------------------------------------------- | ----- |
| `common/protocol.h`                                        | wire format, message types, states, error codes           | M1    |
| `common/config.h`                                          | ports, sizes, limits, paths                               | M1    |
| `common/taskcfg.c/h`                                       | `task.cfg` parser                                         | M6    |
| `common/transport.c/h`                                     | TCP/UDP wrappers, packet send/receive                     | M6    |
| `common/crc32.c/h`                                         | CRC32 checksum                                            | M6    |
| `server/queue.c/h`, `dispatch.c/h`                         | FIFO queue, worker ring, dispatch and requeue             | M2    |
| `server/main.c`, `clients`, `workers`, `staging`, `beacon` | `poll()` loop, connections, registry, staging, UDP beacon | M3    |
| `worker/`                                                  | discovery, `fork`/`exec` with timeout, temp dirs          | M4    |
| `client/`                                                  | CLI: submit, status, list, cancel                         | M5    |
| `Makefile`                                                 | build                                                     | M1    |
| `docs/protocol.md`                                         | protocol spec                                             | M1    |
| `tests/`                                                   | unit and integration tests                                | M6    |
| `README.md`                                                | build, run, demo docs                                     | M6    |

## Building (WSL/Linux)

Prerequisites: `sudo apt install build-essential gdb`

| Target                              | What it does                                          |
| ----------------------------------- | ----------------------------------------------------- |
| `make` / `make all`                 | build every binary whose `main.c` exists, into `bin/` |
| `make server` / `worker` / `client` | build one binary                                      |
| `make tests`                        | build the unit tests (`tests/unit/test_*.c`)          |
| `make test`                         | build and run the unit tests                          |
| `make integration`                  | run `tests/integration/run_local.sh`                  |
| `make debug`                        | clean rebuild with `-O0` and ASan/UBSan               |
| `make clean`                        | remove `build/` and `bin/`                            |
| `make distclean`                    | `clean`, plus `staging/` and `workdir.*/`             |

Binaries whose `main.c` doesn't exist yet are skipped. Config values can be overridden at build time, e.g. `make CFLAGS_EXTRA='-DTCP_PORT=6001'`.

## M1: protocol and build (done)

- **[common/protocol.h](common/protocol.h)**
  - the 16-byte packet header: magic, version, type, job_id, payload_len, crc32
  - the message types, job states and error codes
  - big-endian `put_*`/`get_*` helpers
  - `pkt_header_init`, `pkt_header_encode`, `pkt_header_decode` and `pkt_header_set_crc`
  - `proto_*_name()` helpers for logs
- **[common/config.h](common/config.h)**: TCP port 50001, UDP port 50000, beacon interval 2000 ms, chunk, payload, output and file size limits, worker/client/job limits, the default timeout (60 s), the timeout exit code (124), and the `staging` and `workdir.XXXXXX` paths. Every value can be overridden with `-D`.
- **[Makefile](Makefile)**: the targets above.
- **[tests/unit/test_protocol.c](tests/unit/test_protocol.c)**: checks the header bytes, the encode/decode round trip, and rejection of bad headers.
- **[docs/protocol.md](docs/protocol.md)**: the full spec (message payloads, flows for each phase, error handling).

Two departures from the proposal, both listed in protocol.md §8:

1. **No UDP completion alert.** Results go to the client over TCP only.
2. **Added `CANCELLED` state**, so a client waiting on a cancelled job gets a final status.

## What every dev must know

- Include shared headers as `#include "protocol.h"`. Never `memcpy` a struct onto the wire; use the encode/decode helpers. Every integer goes over the wire big-endian.
- The first packet on any TCP connection is `HELLO`. A final `JOB_STATUS` always carries a result block, which is all zeros for `CANCELLED`.
- Don't change `protocol.h` or `config.h` yourself. Open an issue or message M1; the change goes into `protocol.h` and `protocol.md` together.
- Add your `.c` files under your own folder; the Makefile picks them up. Run `make test` before every push.

## Per-member notes

- **M2**: FIFO queue and round-robin dispatch; requeue the job when a worker disconnects.
- **M3**: broadcast `SERVER_HERE` every 2 s on UDP 50000. Worker IDLE/BUSY lives in `server/workers.h`, not `protocol.h`. Delete `staging/<job_id>/` when the job finishes.
- **M4**: listen for `SERVER_HERE`, send `HELLO`, send `JOB_STARTED` after `fork()`, then `JOB_RESULT`. A timeout gives exit code 124 with the `TIMED_OUT` flag.
- **M5**: submit, status, list and cancel. Results arrive as the final `JOB_STATUS`.
- **M6**: done. `common/crc32.c/h` (CRC32 + incremental update), `common/transport.c/h` (framed TCP/UDP I/O, chunked file transfer), `common/taskcfg.c/h` (`task.cfg` parser with keys `CMD`, `Inputs`, `Timeout`), and unit tests `test_crc32`, `test_transport`, `test_taskcfg` (all passing under `make test`).

## Git workflow

One branch per member (e.g. `m1-protocol`), a pull request into `main`, and at least one reviewer.

## Running / demo

### Prerequisites
- Linux or WSL (Ubuntu)
- `sudo apt install build-essential gdb`

### Build
```bash
make
```
Binaries land in `bin/`: `bin/server`, `bin/worker`, `bin/client`. Targets whose `main.c` doesn't exist yet are skipped.

### Demo (3 terminals)

**Terminal 1 — server:**
```bash
./bin/server
```
Binds TCP `50001` for clients and workers, and broadcasts `SERVER_HERE` on UDP `50000` every 2 s.

**Terminal 2 — worker:**
```bash
./bin/worker
```
Listens on UDP `50000`, auto-discovers the server from `SERVER_HERE` (no IP typed in), connects over TCP, sends `HELLO`, and waits for `JOB_ASSIGN`.

**Terminal 3 — client:**
```bash
./bin/client submit examples/task.cfg
```
Parses `task.cfg`, opens a TCP connection to the server, uploads `task.cfg` plus every file listed under `Inputs`, and waits for the final `JOB_STATUS` carrying stdout, stderr and exit code.

### Other client commands
```bash
./bin/client status <job_id>
./bin/client list
./bin/client cancel <job_id>
```

### Example `task.cfg`
```ini
# CMD is required; Inputs and Timeout are optional
CMD=gcc main.c -o app && ./app in.txt > out.txt
Inputs=main.c,in.txt
Timeout=30
```
- `CMD` — shell command run via `/bin/sh -c` on the worker
- `Inputs` — comma-separated bare filenames uploaded with the job (no `/`)
- `Timeout` — seconds; defaults to `DEFAULT_TIMEOUT_S` (60) if omitted

### Unit tests
```bash
make test
```
Builds and runs every `tests/unit/test_*.c` into `bin/test_*`:
`test_protocol`, `test_crc32`, `test_transport`, `test_taskcfg`, `test_queue`, `test_dispatch`.

### Integration test
```bash
make integration
```
Runs `tests/integration/run_local.sh`: starts a server and workers locally, submits jobs, kills a worker mid-job to verify requeue, and checks the returned results.

### Debug build (ASan/UBSan)
```bash
make debug
```
Clean rebuild with `-O0 -g -fsanitize=address,undefined`.

### Clean
```bash
make clean       # remove build/ and bin/
make distclean   # clean + staging/ and workdir.*/
```