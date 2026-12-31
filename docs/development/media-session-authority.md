# Configured media session authority

The production service's `--session-ttl-seconds` option applies to remote UDP,
accepted call media and conference routes as well as authenticated TCP requests.
The UDP entry point reuses `AuthService.resolve_session`; it does not implement
another TTL clock or treat cached metadata as authority. UDP traffic does not
renew a login session. The existing heartbeat remains the activity mechanism.

For negotiated calls and conference routes, both exact participant sessions
must remain valid. Existing membership deadlines, device ownership, route
registration and relay protection remain in place. The remote approval policy
is unchanged apart from using the same configured session authority.

Media checks acquire the application's existing permission access guard before
the call domain lock. They wait for permission changes to commit or roll back.
Direct state-only helper callers retain their original optional defaults; the
production entry point explicitly supplies its authority and access guard.

```text
python scripts/validate_media_session_authority.py --evidence-dir <fresh-directory>
```

The check starts owned local service processes with JSON and SQLite storage.
It negotiates remote, call and conference media, keeps one participant active,
and checks expired counterpart denial before sending that expired credential
over TCP. Normal pre-expiry traffic and TTL-zero compatibility remain positive
controls. Existing revocation, rollback, lease and native UI regressions are
separate acceptance evidence. These local service checks do not establish
physical device, hosted provider, restart or whole-stage acceptance.
