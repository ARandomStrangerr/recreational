# C Service Orchestrator

A TCP message broker in C with named service registration, hash-table lookup, nonblocking framed reads, and module-to-module forwarding.

**Nonblocking framing & routing milestone — December 2026:** accepted client sockets now switch to nonblocking mode and progress through a per-connection receive state machine across `kqueue` wakeups. Handshake lengths and request-header fields use network byte order (`uint32_t`), requests carry a 36-byte UUID (auto-generated when zeroed), `main.c` runs all four broker threads continuously, and console logs include ANSI color prefixes for `INFO`, `WARN`, and `ERROR`.

**Console logging milestone — 29 November 2026:** basic asynchronous console logging is working. Producers enqueue severity-prefixed messages into a bounded shared buffer; a dedicated consumer waits for work, drains messages in batches, and prints each complete entry outside the queue mutex. Logging is integrated into application startup and socket-management paths.

**Forwarding milestone — 7 November 2026:** the blocking prototype forwarded a message from one registered module to another through the central broker. The local forwarding demo registered `test_module_1` and `test_module_2`, looked up the destination by name using `uthash`, and delivered the payload to module 2.

This personal project explores POSIX sockets, memory ownership, message framing, event notification, and service coordination from first principles. It draws on a Java orchestration system I built for an earlier job. This repository is a separate C implementation.

See [Console logging](#console-logging) for the completed logging behavior, validation, and remaining extensions.

## Forwarding and nonblocking test flow

Two Python scripts (`test_connection.py` and `test_connection2.py`) exercise the current broker over `127.0.0.1:8080`:

1. The broker starts its log consumer, TCP listener, acceptor, handshake thread, and request-handler thread.

2. `test_connection2.py` connects and registers `testModule2`, then waits to receive a forwarded payload.

3. `test_connection.py` connects and sends the 4-byte big-endian length for `testModule1`, followed by `"test"`, a 2-second pause, and `"Module1"` to exercise partial nonblocking handshake reads.

4. `test_connection.py` sends a 48-byte request header (destination length, body length, status code `1`, and a 36-byte zeroed UUID), followed by `"BODY MESSAGE"` and `"testModule2"`.

5. The broker generates a lowercase UUID, resolves `testModule2` via `HASH_FIND_STR`, and forwards the payload bytes to `testModule2`.

The receiver prints:

```text
b'BODY MESSAGE'
```

Bidirectional request/response correlation and framed broker-to-module delivery headers are planned extensions.

## Implemented components

| Component | Current behavior |
| ----- | ----- |
| Socket wrapper | Opaque client/server types, server creation, bind/listen/accept, outgoing connections, peer connection info (`soc_get_connection_info`), nonblocking mode (`soc_set_socket_nonblocking`), blocking reads/writes, nonblocking partial reads (`soc_read_nonblock`), and socket cleanup functions. |
| Connection acceptance | Accepts TCP clients, initializes a per-connection `soc_management_socket_entry`, records peer address/port, registers sockets with the unverified `kqueue`, and converts them to nonblocking mode. |
| Service handshake | Runs a two-stage nonblocking read cycle (`MODULE_NAME_LENGTH` -> `MODULE_NAME`) with a big-endian `uint32_t` length prefix; resumes partial reads on subsequent `kqueue` events, moves completed connections to the verified `kqueue`, and registers them in `service_map`. |
| Service registry | Uses `uthash` to associate module names with socket entries. |
| Event notification | Uses separate unverified and verified `kqueue` queues to notify the handshake (with a configurable `kevent` timeout) and request-handler threads of readable sockets. |
| Message framing | Runs a three-stage nonblocking read cycle (`HEADER` -> `BODY` -> `TO_MODULE_NAME`) using a 48-byte request header with network-byte-order integer fields and a 36-byte ASCII UUID (auto-generated via `<uuid/uuid.h>` when zeroed). |
| Forwarding | Resolves the destination by name via `HASH_FIND_STR`, logs an error if missing, and writes the payload bytes to the destination socket via `soc_write`. |
| Runtime & test scripts | `main.c` runs the full broker across four joined pthreads. `test_connection.py` and `test_connection2.py` exercise split-packet registration and module-to-module forwarding. |
| Console logging | Bounded shared buffer (default 512 bytes), ANSI-colored severity prefixes (`INFO` green, `WARN` yellow, `ERROR` red; `DEBUG` and `FATAL` plain), synchronized appends, condition-variable wakeups, and batch output from a dedicated consumer. |

The socket wrapper contains IPv6 paths. The broker startup and test scripts use IPv4 TCP.

## Console logging

The console logger separates message production from terminal output. Each entry is copied into shared storage before `log_write()` returns, so the queue owns its message bytes independently of the caller's string lifetime. A dedicated `log_read()` thread handles output.

Implemented behavior:

* Five severity prefixes: `DEBUG`, `INFO` (green, `\033[32m`), `WARN` (yellow, `\033[33m`), `ERROR` (red, `\033[31m`), and `FATAL`.

* A fixed **512-byte total queue** by default (configurable at compile time via `MSG_LOG_SIZE`), with an occupied-byte count. Severity prefixes, ANSI escape sequences, and terminating NUL bytes are included in that capacity; records that do not fit are rejected.

* Mutex protection around capacity checks, appends, and draining, including release of the mutex on rejection.

* A producer that signals the condition variable after enqueueing a complete entry.

* A consumer that waits in a condition-variable loop, copies all queued bytes into its own buffer, resets the shared occupied count, and releases the mutex before printing.

* Per-message traversal of the copied batch: each entry is printed once, and the reader advances by that entry's length plus its NUL terminator.

Because the consumer drains the entire queue at once, a linear buffer is sufficient: producers append at the occupied-byte offset, and the next batch starts at zero after a drain. This avoids circular-index bookkeeping and per-record heap allocation. Multiple NUL-separated entries can share a batch, and producers can reuse the shared buffer while the consumer prints its private copy.

With `<pthread.h>` and `"log/log.h"` included, start the consumer from your application's startup function:

```c
pthread_t log_thread;
pthread_create(&log_thread, NULL, log_read, NULL);
log_write(LOG_INFO, "Server socket is listening");
```

`log_write()` returns `1` when an entry is queued, `-1` for a NULL message, or `-2` when the complete prefixed entry and its terminator do not fit in the available queue space. Producers reject entries when capacity is exhausted; console output happens on the consumer thread. The current API takes plain message strings; the declared variadic arguments are not yet formatted.

Focused local validation of the initial logger implementation used temporary C review harnesses with AddressSanitizer and UndefinedBehaviorSanitizer:

* **25,650 producer capacity/content cases passed**, including exact fits, full-buffer rejection, terminator copying, and unlocking after rejection.

* A waiting consumer woke after enqueue notification and drained the expected record.

* A batch of seven startup messages with different lengths printed completely and exactly once after correcting traversal to use each current message's length.

These checks cover the logger's buffer, wakeup, and record-boundary behavior. A reproducible repository test target, file output, variadic formatting, bounded temporary allocation for oversized input, and orderly shutdown that drains accepted entries remain future work.

## Build and run

Requirements:

* macOS or a BSD system providing `kqueue` (`<sys/event.h>`) and `<uuid/uuid.h>`.

* A C compiler such as `gcc` or `clang`, plus `make`.

* POSIX sockets and pthreads.

* `uthash.h` available at `structure/uthash.h`.

* Port `8080` available.

* Python 3 (optional, to run `test_connection.py` and `test_connection2.py`).

From the repository root, build and run using the included `makefile`:

```sh
make
./out
```

To remove compiled object files and the `out` binary:

```sh
make clean
```

The `makefile` compiles `communication/socket.c`, `orchestrator/socket_management.c`, `log/log.c`, and `main.c` with `gcc -Wall -Wextra -g` into `./out`.

`main.c` starts the log consumer, binds an IPv4 TCP server socket on port `8080`, listens with a backlog of `10`, initializes both `kqueue` instances, and spawns and joins the acceptor, handshake (5-second `kevent` timeout), and request-handler threads. Representative startup entries include (`INFO` renders in green on ANSI-capable terminals):

```text
INFO - started thread for log
INFO - started socket and bind socket to port 8080
INFO - socket start to listen
INFO - unverified kqueue has been created
INFO - verified kqueue has been created
INFO - Orchestrator - Acceptor - up and running
INFO - Orchestrator - Handshake | up and running
```

With `./out` running, run the receiver first and then the sender in separate terminals:

```sh
python3 test_connection2.py
python3 test_connection.py
```

The server binds to all IPv4 interfaces; the test scripts connect over loopback (`127.0.0.1:8080`). The current event backend uses `kqueue`; Linux support requires a compatible backend or a future `epoll` implementation.

## Current message format

### Registration

A connecting module sends:

1. `module_name_length` as a 4-byte `uint32_t` in network byte order (big-endian).

2. Exactly `module_name_length` module-name bytes (excluding a terminating NUL).

The broker reads both stages nonblockingly across `kqueue` wakeups and appends `'\0'` locally. Registration currently carries only the module name; parameter descriptions and parameter-driven routing remain future work.

### Module-to-broker request

After registration, the request handler reads a 48-byte `soc_management_request_header`, followed by the body and destination module name:

| Field | Size | Representation |
| ----- | ----- | ----- |
| `to_length` | 4 bytes | `uint32_t`, network byte order (big-endian) |
| `body_size` | 4 bytes | `uint32_t`, network byte order (big-endian) |
| `status` | 4 bytes | `uint32_t`, network byte order (big-endian) |
| `uuid` | 36 bytes | ASCII UUID without a terminating NUL. If all `'0'`s, the broker generates a lowercase UUID. |
| `body` | `body_size` bytes | Raw payload bytes |
| `to_module_name` | `to_length` bytes | Destination module name bytes, excluding a terminating NUL |

The declared `soc_management_header` struct in `socket_management.h` is an earlier protocol proposal and is not used by the active handler.

### Broker-to-module delivery

The broker currently forwards the raw payload bytes (`body_size` bytes) directly to the destination socket via `soc_write()`, without prepending a header or length prefix. A framed delivery envelope with explicit length, status, and correlation UUID is future work.

## Current limitations

* **Blocking writes.** Incoming reads use `soc_read_nonblock` with per-connection state, but `soc_write` still loops until all bytes are written. A destination that stops reading can stall the request-handler thread.

* **Validation, error handling, and memory cleanup.** Nonblocking read error and EOF branches (`stt < 0`) in the handshake and request handler are not yet implemented. Length bounds, `malloc` failure checks, freeing per-request `msg` and `to_module_name` buffers between messages, and NUL-safe UUID logging (`%.*s` instead of `%s` for the 36-byte `uuid` array) remain to be completed.

* **Registration timing and synchronization.** The test scripts coordinate with `time.sleep()` rather than registration acknowledgements. `service_map` is updated on the handshake thread and read on the request-handler thread without synchronization, and `soc_set_socket_nonblocking` is currently called just after registering the accepted socket with the unverified `kqueue`.

* **Connection lifecycle.** Disconnect cleanup, `kqueue` withdrawal on EOF/error, `service_map` removal, per-client handshake deadline enforcement, and orderly thread shutdown remain to be implemented.

* **Logging lifecycle and input bounds.** File output, variadic formatting, explicit shutdown/flush handling, and bounds/sizing checks on temporary message allocation (including ANSI escape overhead on `ERROR` prefixes) remain to be implemented. The fixed queue rejects entries when full; callers must handle the return status.

* **Broker validation.** Forwarding is verified manually with the local Python scripts. Throughput, multi-machine operation, and resilience under concurrent or malformed traffic have not been measured.

* **Planned capabilities.** TLS, authentication, replica selection, round-robin balancing, retries, delivery guarantees, and automatic response routing remain future work.

## Next milestones

1. Complete input validation, error/EOF handling, per-request buffer cleanup, and thread synchronization around `service_map`.

2. Queue outgoing data and replace blocking `soc_write` with nonblocking write-readiness handling.

3. Enforce per-client handshake deadlines and replace sleep-based coordination with explicit registration acknowledgements.

4. Add framed headers (length, status, and correlation UUID) to broker-to-module delivery and support request/response routing.

5. Harden logging with bounded formatting, orderly shutdown, and broader event coverage.

6. Add reproducible logger and integration tests covering partial messages, invalid lengths, unavailable destinations, disconnects, and slow clients.

## Source layout

| File | Purpose |
| ----- | ----- |
| [`makefile`](makefile) | Builds the `out` binary with `gcc -Wall -Wextra -g` and provides a `clean` target. |
| [`communication/socket.h`](communication/socket.h) | Public socket API and opaque types. |
| [`communication/socket.c`](communication/socket.c) | POSIX socket operations, connection info lookup, nonblocking mode, blocking transfers, and nonblocking partial reads. |
| [`orchestrator/socket_management.h`](orchestrator/socket_management.h) | Management API and protocol declarations. |
| [`orchestrator/socket_management.c`](orchestrator/socket_management.c) | Acceptor, nonblocking handshake and request state machines, `kqueue` watches, service registry, UUID generation, and forwarding handler. |
| [`log/log.h`](log/log.h) | Logging levels and producer/consumer declarations. |
| [`log/log.c`](log/log.c) | Bounded shared message buffer, ANSI-colored severity prefixes, mutex/condition synchronization, batch draining, and console output. |
| [`structure/uthash.h`](structure/uthash.h) | Hash-table macros used for module-name lookup. |
| [`main.c`](main.c) | Broker entry point starting and joining the logger, acceptor, handshake, and request-handler threads. |
| [`test_connection.py`](test_connection.py) | Local test client registering `testModule1` in split chunks and sending a framed request to `testModule2`. |
| [`test_connection2.py`](test_connection2.py) | Local test client registering `testModule2` and printing the forwarded payload. |

## Acknowledgement

<<<<<<< HEAD
<<<<<<< HEAD
This documentation was generated with the help of AI, but the entire codebase was written by hand like a caveman.
=======
This documentation was generated with the help of AI, but the entire codebase was written by hand like a caveman.
>>>>>>> 0039d64 (non-blocking socket message)
=======
This documentation was generated with the help of AI, but the entire codebase was written by hand like a caveman.
>>>>>>> a136201 (rebase readme)
