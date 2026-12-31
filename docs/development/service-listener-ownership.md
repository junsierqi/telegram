# Service listener ownership

On Windows, the TCP control plane and HTTP/WebSocket bridge bind their sockets
with `SO_EXCLUSIVEADDRUSE`, before the framework binds and listens. A second
service cannot silently share an active endpoint. Unix retains the existing
`SO_REUSEADDR` restart behavior. Public constructors, protocol and TLS settings
are unchanged; bind conflicts remain operating-system errors.

The scalar forward and durable outbox fixtures start their replacement service
on a fresh OS-selected port. Both clients explicitly connect to that returned
address, keeping the same durable data and operation identities. Their original
API, receipt, replay, permission, media and distinct-process assertions remain.
The outbox fixture uses its existing explicit account scope, not the socket port.
This avoids reusing a released endpoint that another parallel fixture may own.

`python scripts/validate_server_listener_ownership.py --evidence-dir <fresh-dir>`
checks both server classes against competing TCP, WebSocket and raw listeners,
real authenticated APIs, and same-endpoint restart. Other platform execution,
hardware, hosted providers and whole-stage acceptance require separate results.
An owned competing-service control reproduces the original forwarding assertion,
but does not establish the cause of the historical uninstrumented failure.
