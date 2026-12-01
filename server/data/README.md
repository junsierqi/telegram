# Service runtime data

This directory holds local service state and attachment content. Git ignores
runtime state, SQLite databases and their WAL, SHM and journal files, and nested
attachment directories.

`server/main.py` defaults to `runtime_state.json` here. `--state-file`,
`--db-file` and `--attachment-dir` (or their documented environment variables)
select explicit service storage locations.

Keep reusable test fixtures outside this runtime directory. Client account
caches and downloads live on each device. Configure production storage and backups
in the deployment environment.
