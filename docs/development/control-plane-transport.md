# Control-plane outbound delivery

Each accepted TCP/TLS connection owns one bounded `OutboundQueue` and one writer
thread. Request handlers and authenticated push routes enqueue immutable UTF-8
newline frames. Only that writer accesses the output stream, preserving FIFO
ordering between replies and pushes submitted to the same connection. Customer
send acknowledgements remain queued before automatic Business replies.

A slow recipient must not hold a conference mutation or roster read while its
socket drains. Queue admission does not acknowledge remote receipt. Durable
message state remains owned by the existing service/repository; reconnect and
synchronization use the existing authenticated protocol. Ephemeral conference
state still requires a fresh read and does not become durable through this queue.

## Limits and shutdown

Pending accounting includes the frame currently being written. Normal frames
share a 1 MiB budget. One larger frame may coexist with that budget, up to 64 MiB,
so existing large responses are not rejected merely for exceeding 1 MiB. At most
1024 frames may be pending. A second oversized frame, a frame above 64 MiB, or
exhausted byte/count capacity fails and shuts down that connection. The queue
never silently discards frames while leaving an overloaded connection usable.

A failed write also aborts the connection. Normal handler exit drains queued
frames for up to one second, then interrupts the socket and waits once more.
Route cleanup retains the existing writer-ownership check: closing an old
connection cannot unregister its replacement. No network write executes under
the queue condition lock. Each connection adds one daemon writer thread; this is
a bounded per-connection transport improvement, not a global connection limit.

## Verification

`python scripts/validate_control_plane_backpressure.py` checks FIFO, byte/count
limits, one large frame, write failure and shutdown. Its real TCP fixture blocks
one recipient output stream and requires both conference creation and an
independent roster read to finish before that stream is released. The original
synchronous implementation failed this fixture. A local TLS fixture checks
ordered message pushes alongside request/reply traffic without disabling the
service rate limiter. The standard validator sweep discovers this script.

Also run connection-resume ownership/revocation tests, Python TLS handshake,
Windows native C++ TLS login/sync, conference media/fault-injection integration,
and the desktop workflow suite against both the isolated commit candidate and
actual working tree. A passing run does not resolve the separately recorded
intermittent desktop integration failures without causal evidence.

## TLS handshake isolation

The accept loop hands raw connections to the existing per-connection worker.
TLS negotiation runs inside that worker with a five-second deadline. Incomplete
or invalid handshakes close only their own connection. A successful handshake
restores the original socket timeout before entering the authenticated handler.
An idle established TLS connection is not subject to that handshake deadline.

`python scripts/validate_tls_accept_isolation.py` leaves one accepted client
without a TLS greeting while another completes TLS login. It requires the first
connection to expire and the authenticated connection to synchronize successfully
after being idle longer than five seconds. The original accept-loop negotiation
failed the healthy client's handshake. This does not impose a total connection
or TLS-worker limit; deployment resource limits remain separate.
