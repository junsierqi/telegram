# Python service

The project service provides the line-delimited JSON TCP API used by the desktop
client and the Qt-free shared Core. Python owns account permissions and durable
service data, including users, sessions, conversations, messages, contacts and
account preferences. Client caches do not replace that authority.

This is the project's service, with email account registration and recovery.
It does not imply compatibility with the official Telegram service.
Feature-specific persistence and acceptance limits are recorded in
[service data coverage](../docs/architecture/service-data-coverage.md) and
[Core boundaries](../docs/architecture/core-boundaries.md). First- and
second-stage acceptance remains open.

Install the required service libraries from the repository root:

~~~powershell
python -m pip install "cryptography>=45.0.7" "tzdata>=2024.1"
~~~

The control-plane entrypoint imports `cryptography` for the existing call media
transport. `tzdata` supplies timezone data on hosts without a system database.
The Docker recipe includes both libraries and its existing PostgreSQL driver;
the isolated image entrypoint is checked independently of CI's host packages.
For a local PostgreSQL-backed service, also install `psycopg[binary]>=3.2,<4`.

Run from the repository root, preserving the `server.main` module entrypoint:

~~~powershell
python -m server.main
python -m server.main --tcp-server
python -m server.main --tcp-server --state-file .\server\data\local-state.json
python -m server.main --tcp-server --db-file .\server\data\local.sqlite3 --attachment-dir .\server\data\local-blobs
~~~

Without `--tcp-server`, the entrypoint runs the in-process dispatch demo.
The TCP default is `127.0.0.1:8787`; `--host` and `--port` select the listener.
With `--port 0`, the ready message reports the actual assigned port after a
successful bind.

Persistence selection is `--pg-dsn`, then `--db-file`, then `--state-file`.
The default JSON file is `server/data/runtime_state.json`. SQLite supersedes
the JSON file when selected; PostgreSQL supersedes both. For an existing local
PostgreSQL database, the corresponding command is:

~~~powershell
python -m server.main --tcp-server --pg-dsn "postgresql://localhost/telegram_like" --attachment-dir .\server\data\postgres-blobs
~~~

That example requires a configured local database and its normal credentials;
it does not create or deploy a database. `--attachment-dir` selects blob content
storage. If omitted, its default is `<db-file or state-file>.attachments`,
including when PostgreSQL is selected. Give separate local instances separate
data and blob paths.

Login sessions are persisted with configured storage and restored on restart.
The existing own-session recovery API reuses a valid credential; logout and
password recovery revoke credentials through the service. Without a persistence
store, directly constructed service instances keep sessions in memory.
`--session-ttl-seconds` configures session expiry; its default `0` disables
age-based expiry. Active calls are temporary state, rather than resumable live
calls after a process restart.

Built-in Alice/Bob accounts and a sample conversation are enabled by default for
development and the existing validators. Use a new owned data path and
`--no-seed-data` for an unseeded local instance:

~~~powershell
python -m server.main --tcp-server --no-seed-data --db-file .\server\data\unseeded.sqlite3 --attachment-dir .\server\data\unseeded-blobs
~~~

This flag does not erase an existing store. Email registration, password recovery
and email address updates use the configured email sender. The existing sender
uses SMTP over TLS (`SMTP_SSL`), a five-second connection timeout and certificate
validation from the default SSL context:

| Environment variable | Meaning |
| --- | --- |
| `TELEGRAM_EMAIL_SMTP_HOST` | SMTP host; absent means email delivery is unavailable |
| `TELEGRAM_EMAIL_SMTP_PORT` | Port, default `465` |
| `TELEGRAM_EMAIL_SMTP_FROM` | Required valid sender address when a host is configured |
| `TELEGRAM_EMAIL_SMTP_USER` | Optional login name; configure together with the password |
| `TELEGRAM_EMAIL_SMTP_PASSWORD` | Optional login password; configure together with the login name |

Without a configured sender, email-dependent operations return their existing
unavailable errors; they do not silently simulate delivery. Local email checks
retain owned outbox and SMTP mock coverage. `validate_email_smtp.py` also runs the
actual CLI service against an owned loopback TLS SMTP sink, with registration,
account-scoped address changes, password recovery and JSON/SQLite process restarts.
It checks certificate and SMTP login failures without changing the system trust
store. This validates local transport and integration; external provider delivery
requires separate acceptance.

For the TCP listener's existing native TLS support, provide both
`--tls-cert-file` and `--tls-key-file`. The client must use the matching TLS and
trust configuration. See `python -m server.main --help` for the full existing
configuration, including optional media, metrics and bridge listeners.

Custom notification sounds use the configured attachment blob directory and
FFmpeg for bounded actual audio validation. Install FFmpeg on the service PATH,
or pass `--notification-audio-decoder <executable>` (environment:
`TELEGRAM_NOTIFICATION_AUDIO_DECODER`). Without blob storage or a decoder the
service advertises custom upload as unavailable; Default and No sound remain
independent. See [notification tones](../docs/development/notification-tones.md)
for ownership, limits, normalized persistence and regression commands.

Existing local checks run from the repository root:

~~~powershell
python scripts/validate_server_entrypoint.py --evidence-dir artifacts/service-entrypoint-check
python scripts/validate_session_persistence.py
python scripts/validate_session_resume.py
python scripts/validate_session_end.py
python scripts/validate_email_registration.py
python scripts/validate_email_password_reset.py
python scripts/validate_email_smtp.py --evidence-dir artifacts/email-smtp-validation
~~~

Use a fresh evidence directory for each entrypoint run. These checks exercise
owned CLI processes, TCP requests, persistence reloads and negative cases;
email delivery and injected failures have explicit fixture boundaries.
PostgreSQL repository and feature checks are separate from the JSON/SQLite
checks above. Passing these checks does not establish complete desktop pages,
physical media, platform integration, installation or either whole stage.
