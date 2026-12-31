# Configured Core connections

`client_core` remains independent of Qt. `ChatBackend::configure_connection` accepts
an optional `net::ConnectionOptions` value before connecting. Existing `connect`
and `connect_tls` signatures remain unchanged. The project provider rejects changes
while its transport or dispatch workers are active. Disconnect before changing or
resetting the options. Configuration is copied into the transport and is not
written to account metadata or a credential store.

Supported configured routes are direct, SOCKS5 CONNECT with no authentication or
username/password, and HTTP CONNECT with optional Basic proxy authentication.
The connector implements these protocol subsets; it does not claim GSSAPI, NTLM,
MTProto or complete SOCKS RFC compliance. Failed custom routes do not fall back
to direct access. Credentials are never included in transport error messages.
SOCKS username/password and HTTP Basic do not themselves encrypt proxy credentials.

After negotiation the existing plain or TLS stream carries the unchanged service
protocol. TLS continues to verify the original destination name and certificate.
Proxy failure never enables insecure TLS. The caller's existing explicit insecure
option remains separate. Proxy preferences do not introduce a new service provider.

The default direct route retains IPv4 behavior. `try_ipv6` enables IPv6 endpoint
attempts before IPv4 alternatives for direct or proxy connections. An explicit
proxy destination may use IPv4, a DNS name, or IPv6. Endpoint resolution uses the
platform resolver; its blocking duration is outside `timeout_ms`. The deadline
bounds subsequent configured TCP connection and proxy negotiation, including
fragmented replies. It does not replace the existing TLS handshake deadline.
HTTP response headers are bounded to 16 KiB and eight response header blocks,
including the final response. Successful
CONNECT responses retain following tunnel bytes and ignore body framing headers.

Build the Qt-free test with `cmake -S client/core -B build-core`, then
`cmake --build build-core --target proxy_transport_test`. Run
`python scripts/validate_proxy_transport.py --binary <program> --evidence-dir <new-directory>`.
The validator owns loopback relays and real Python CLI service processes. It checks
JSON and SQLite authentication, account ownership, messages, pushes, attachment
bytes, reconnect/resume and cold reload, plus separate protocol rejection fixtures.
IPv6 relay endpoint and target encoding are capability checked; the fixture maps
them to its owned IPv4 origin and does not prove an IPv6 service listener.
POSIX TLS uses process-local trust for the owned certificate. Windows self-signed
TLS default rejection and explicitly insecure positive fixtures are reported
separately; the validator never modifies system trust.

This component does not complete desktop proxy functionality. Immediate follow-on
work must wire desktop direct/system/custom selection, IPv6 preference, background
system proxy lookup, secure device credential lifetime, primary and secondary
login, public pre-login calls, recovery, signup, session restore and reconnect.
`AccountConnection` remains non-secret metadata. Existing MTProto preference fields
cannot make this project's JSON-line service an official MTProto provider. Full
desktop UI, installation and platform acceptance remain separate checkpoints.
Payment purchases are deferred by user instruction; mobile and Wallet follow later.

Protocol references: [SOCKS5](https://www.rfc-editor.org/rfc/rfc1928.html),
[username/password](https://www.rfc-editor.org/rfc/rfc1929.html),
[HTTP CONNECT](https://www.rfc-editor.org/rfc/rfc9110.html#section-9.3.6).
The desktop system lookup follow-on targets
[Qt 6.11 proxy discovery](https://doc.qt.io/qt-6.11/qnetworkproxyfactory.html).
