# Scheduled snapshot reads

`client_core` exposes the Qt-free, caller-serialized `sync::SnapshotReadState`.
It controls request lifecycle only. Python remains authoritative for access,
scheduled messages, persistence and revisions; desktop owns rendering and lifetime.

A forced refresh during a pending read is retained. Repeated forces coalesce into
one followup; the superseded result is discarded so a pre-commit empty snapshot
cannot hide a newly committed scheduled message. Each read has a local attempt ID,
distinct from the server revision. Normal header repaints do not bypass the retry
backoff. Failed reads retain the last-good projection; attempt/context-guarded Qt
timers retry only the still-current selected peer. An authoritative push supersedes
an obsolete retry. Account generation resets all local request state.

The old request method was reproduced in a declared minimal QObject host using
the actual SDK/TCP/SQLite: durable queue1, applied old model0, forced read dropped.
That is fixture-only coordinator evidence, not a whole desktop before-image or
proof of the exact cause of an earlier intermittent full-workflow observation.

`snapshot_read_state_test` checks force bursts, cached reads, initial/forced errors,
retry attempt identity, push supersession and reset, including an independent
NoQt build. `validate_desktop_scheduled_snapshot.py` runs the actual native program
with a test SDK subclass delaying delivery of a real empty response. Real file,
animation and video-file UI flows commit while the read is pending. Releasing the
old result must cause one latest read, visible/selectable queue data and actual
native Send Now cleanup. Schedule intent, silent/caption/media data and SQLite
reload are checked. The timing gate never fabricates a service record or ACK and
is released on fixture exit.

This fixes request coordination. Repeating schedule options still need separate
portable send-intent and service implementation. Full static-page alignment,
other desktop/service flows, shared-session windows, mobile and Wallet remain
separate acceptance work.
