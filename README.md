# C Service Orchestrator

A TCP message broker in C with named service registration, hash-table lookup, length-prefixed messages, and module-to-module forwarding.

**Console logging milestone — 29 November 2026:** basic asynchronous console logging is working. Producers enqueue severity-prefixed messages into a bounded shared buffer; a dedicated consumer waits for work, drains messages in batches, and prints each complete entry outside the queue mutex. Logging is integrated into application startup and selected socket-management paths.

**Forwarding milestone — 7 November 2026:** the blocking prototype forwarded a message from one registered module to another through the central broker. The local forwarding demo registered `test_module_1` and `test_module_2`, looked up the destination by name using `uthash`, and delivered the payload to module 2.

This personal project explores POSIX sockets, memory ownership, message framing, event notification, and service coordination from first principles. It draws on a Java orchestration system I built for an earlier job. This repository is a separate C implementation.

See [Console logging](#console-logging) for the completed basic logging behavior, validation, and remaining extensions.

## Forwarding milestone

The earlier manual forwarding demo exercised the complete forwarding path:

1. The broker starts its listener, acceptor, handshake thread, and request-handler thread.
2. Two modules connect over separate TCP connections and register their names.
3. Module 1 sends a destination name, a payload length, and the payload.
4. The broker uses `HASH_FIND_STR` to retrieve the destination's registered socket.
5. Module 2 receives and prints the forwarded payload.

The receiver prints:

```text
hello 1234 from module 1
```

That demo ran the broker and both modules as pthreads in one process, with TCP connections through `127.0.0.1:8080`. It demonstrated one-way forwarding between two named modules. The latest `main.c` is a startup and logging harness, described below. Bidirectional request/response correlation and multi-service workflows are planned extensions.

## Implemented components

| Component | Current behavior |
| --- | --- |
| Socket wrapper | Opaque client/server types, server creation, bind/listen/accept, outgoing connections, blocking reads/writes, and socket cleanup functions. |
| Connection acceptance | Accepts TCP clients and registers their sockets with the unverified `kqueue`. |
| Service handshake | Receives a length-prefixed module name, then registers the module's name and socket. |
| Service registry | Uses `uthash` to associate module names with socket entries. |
| Event notification | Uses separate unverified and verified `kqueue` queues to notify the handshake and request-handler threads of readable sockets. |
| Message framing | Reads destination and payload fields using length prefixes. |
| Forwarding | Resolves the destination by name and sends the payload length and payload to that module. |
| Demo harnesses | The earlier harness demonstrated two-module forwarding. The latest `main.c` exercises logging, server startup, and queue initialization. |
| Console logging | Uses a bounded shared buffer, severity prefixes, synchronized appends, condition-variable wakeups, and batch output from a dedicated consumer. |

The socket wrapper contains IPv6 paths. The startup and forwarding harnesses use IPv4 TCP.

## Console logging

The basic console logger separates message production from terminal output. Each entry is copied into shared storage before `log_write()` returns, so the queue owns its message bytes independently of the caller's string lifetime. A dedicated `log_read()` thread handles output.

Implemented behavior:

- Five severity prefixes: `DEBUG`, `INFO`, `WARN`, `ERROR`, and `FATAL`.
- A fixed **512-byte total queue**, with an occupied-byte count. Prefixes and terminating NUL bytes are included in that capacity; records that do not fit are rejected.
- Mutex protection around capacity checks, appends, and draining, including release of the mutex on rejection.
- A producer that signals the condition variable after enqueueing a complete entry.
- A consumer that waits in a condition-variable loop, copies all queued bytes into its own buffer, resets the shared occupied count, and releases the mutex before printing.
- Per-message traversal of the copied batch: each entry is printed once, and the reader advances by that entry's length plus its NUL terminator.

Because the consumer drains the entire queue at once, a linear buffer is sufficient: producers append at the occupied-byte offset, and the next batch starts at zero after a drain. This avoids circular-index bookkeeping and per-record heap allocation. Multiple NUL-separated entries can share a batch, and producers can reuse the shared buffer while the consumer prints its private copy.

With `<pthread.h>` and `"log/log.h"` included, start the consumer from your application's startup function:

```c
pthread_t log_thread;
pthread_create(&log_thread, NULL, log_read, NULL);
log_write(LOG_INFO, "Server socket is listening");
```

`log_write()` returns `1` when an entry is queued, `-1` for a NULL message, or `-2` when the complete prefixed entry and its terminator do not fit in the available queue space. Producers reject entries when capacity is exhausted; console output happens on the consumer thread. The current API takes plain message strings; the declared variadic arguments are not yet formatted.

Focused local validation used temporary C review harnesses with AddressSanitizer and UndefinedBehaviorSanitizer:

- **25,650 producer capacity/content cases passed**, including exact fits, full-buffer rejection, terminator copying, and unlocking after rejection.
- A waiting consumer woke after enqueue notification and drained the expected record.
- A batch of seven startup messages with different lengths printed completely and exactly once after correcting traversal to use each current message's length.

These checks cover the logger's buffer, wakeup, and record-boundary behavior. A reproducible repository test target, file output, variadic formatting, bounded temporary allocation for oversized input, and orderly shutdown that drains accepted entries remain future work.

## Build and run

Requirements:

- macOS or a BSD system providing `kqueue` and `<sys/event.h>`.
- A C compiler such as Clang or GCC.
- POSIX sockets and pthreads.
- `uthash.h` available at `structure/uthash.h`.
- Port `8080` available.

From the repository root:

```sh
cc -std=c11 -Wall -Wextra -pthread \
  communication/socket.c \
  orchestrator/socket_management.c \
  log/log.c \
  main.c \
  -o socket-demo

./socket-demo
```

Link all four source files: the startup harness and socket-management code call the logging API. The active registry is implemented inside `socket_management.c`.

The latest `main.c` starts the log consumer, creates an IPv4 server socket on port `8080`, starts listening, initializes both socket-event queues, and waits briefly before exiting. Representative startup entries include:

```text
INFO - started thread for log
INFO - started socket and bind socket to port 8080
INFO - socket start to listen
```

The full forwarding milestone above was confirmed through the author's manual run of the earlier two-module harness. The latest startup harness uses a five-second sleep and process exit rather than orderly thread shutdown. Deterministic lifecycle handling and automated integration assertions remain to be added. The server binds to all IPv4 interfaces; the earlier forwarding clients used loopback.

The current event backend uses `kqueue`. Linux support requires a compatible backend or a future `epoll` implementation.

## Current message format

### Registration

A connecting module sends:

1. A `soc_management_handshake_header` containing `module_name_length` as a native `uint32_t`.
2. Exactly that many module-name bytes.

The receiver appends a local string terminator. The latest registration exchange contains the module name; parameter descriptions and parameter-driven routing remain future work.

### Module-to-broker request

The forwarding handler uses this sequence:

| Field | Representation |
| --- | --- |
| Destination-name length | Native C `size_t` |
| Destination name | The stated number of bytes, excluding a terminating NUL |
| Payload length | Native C `size_t` |
| Payload | The stated number of bytes |

### Broker-to-module delivery

The broker sends the payload length as a native `size_t`, followed by the payload bytes. The receiving demo appends `'\0'` before printing its text payload.

The implementation sends native C representations directly. A portable wire format with fixed-width fields, defined byte order, and versioning is future work. The declared `soc_management_header` with correlation and size fields is an earlier protocol proposal; the current handler uses the framing above.

## Current limitations

- **Blocking transfers.** Socket reads and writes loop over partial transfers until the requested byte count is reached. A client that stalls mid-message, or a destination that stops reading, can hold up the thread handling it.
- **Validation and failure handling.** Length limits, allocation checks, read/write-result checks, and missing-destination handling need to be completed before arbitrary input is supported.
- **Registration timing and synchronization.** The earlier forwarding demo used a delay before sending to the second module. Registration acknowledgements and synchronization of registry access across threads remain to be implemented.
- **Connection lifecycle.** Disconnect handling, registry removal, string ownership, and orderly thread shutdown need further work. The current handshake EOF path still frees a socket before passing it to the queue-removal helper.
- **Logging lifecycle and input bounds.** File output, variadic formatting, explicit shutdown/flush handling, and bounds on temporary message allocation remain to be implemented. The fixed queue rejects entries when full; callers must handle the return status.
- **Broker validation.** The forwarding milestone is a manual local demonstration. Throughput, multi-machine operation, and resilience under concurrent or malformed traffic have not been measured. The focused logging checks above do not establish broker performance or delivery guarantees.
- **Planned capabilities.** TLS, authentication, replica selection, round-robin balancing, retries, delivery guarantees, and automatic response routing remain future work.

## Next milestones

1. Complete input validation, error handling, and connection cleanup.
2. Add persistent per-connection receive state and nonblocking reads.
3. Queue outgoing data and resume partial writes on write-readiness events.
4. Enforce per-client handshake deadlines and replace sleep-based coordination with explicit readiness.
5. Harden logging with bounded formatting, orderly shutdown, and broader event coverage.
6. Add reproducible logger tests and integration tests covering partial messages, invalid lengths, unavailable destinations, disconnects, and slow clients.
7. Define portable framing, correlation IDs, and request/response behavior.

## Source layout

| File | Purpose |
| --- | --- |
| [`communication/socket.h`](communication/socket.h) | Public socket API and opaque types. |
| [`communication/socket.c`](communication/socket.c) | POSIX socket operations and blocking transfer loops. |
| [`orchestrator/socket_management.h`](orchestrator/socket_management.h) | Management API and protocol declarations. |
| [`orchestrator/socket_management.c`](orchestrator/socket_management.c) | Acceptor, handshake, `kqueue` watches, service registry, and forwarding handler. |
| [`log/log.h`](log/log.h) | Logging levels and producer/consumer declarations. |
| [`log/log.c`](log/log.c) | Bounded shared message buffer, mutex/condition synchronization, batch draining, and console output. |
| [`structure/uthash.h`](structure/uthash.h) | Hash-table macros used for module-name lookup. |
| [`main.c`](main.c) | Current startup and logging harness. |

