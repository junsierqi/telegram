# server

Python control-plane service skeleton for:

- auth
- chat routing
- presence
- device registry
- future remote-session coordination

Current milestone:

- in-memory login dispatch
- in-memory device list response
- lightweight JSON persistence for conversation and remote-session runtime state
- conversation sync response
- message send and delivery response
- remote invite, reject, cancel, and approval flow
- relay assignment placeholder response

Install the required service libraries from the repository root:

```powershell
python -m pip install "cryptography>=45.0.7" "tzdata>=2024.1"
```

The control-plane entrypoint imports `cryptography` for the existing call media
transport. `tzdata` supplies timezone data on hosts without a system database.
The Docker recipe includes both libraries and its existing PostgreSQL driver;
the isolated image entrypoint is checked independently of CI's host packages.
For a local PostgreSQL-backed service, also install `psycopg[binary]>=3.2,<4`.

Run from the repository root, preserving the `server.main` module entrypoint:

```powershell
python -m server.main
python -m server.main --tcp-server
python -m server.main --state-file .\server\data\runtime_state.json
```

`python -m server.main` runs the in-process dispatch demo.

`python -m server.main --tcp-server` runs the local line-delimited JSON TCP control plane on `127.0.0.1:8787`.

The default runtime state file is `server/data/runtime_state.json`. Conversations and remote-session
records are saved there so messages and remote-session state survive process restarts. Active login
sessions still remain in memory for now.

Custom notification sounds use the configured attachment blob directory and
FFmpeg for bounded actual audio validation. Install FFmpeg on the service PATH,
or pass `--notification-audio-decoder <executable>` (environment:
`TELEGRAM_NOTIFICATION_AUDIO_DECODER`). Without blob storage or a decoder the
service advertises custom upload as unavailable; Default and No sound remain
independent. See [notification tones](../docs/development/notification-tones.md)
for ownership, limits, normalized persistence and regression commands.
