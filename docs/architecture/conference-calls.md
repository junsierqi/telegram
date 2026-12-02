# Conference calls

The desktop New Call dialog currently supports real one-to-one calls. Its
multiple-contact and Create Call Link actions remain unavailable until the
conference media transport and desktop call session are connected. Wallet is
unrelated and remains stage four.

## Control plane

`ConferenceService` uses the existing authenticated control connection and
`calls_lock`. The Qt-free `client_core` exposes the same operations through
`ChatBackend` and `ControlPlaneClient`:

| Request | Purpose |
| --- | --- |
| `conference_create_request` | Create a titled call with selected invitees; join the creator's current session |
| `conference_join_request` | Join as an invitee, owner, or holder of the invitation secret |
| `conference_get_request` | Read the visible roster and durable invitation state |
| `conference_leave_request` | Leave from the session that joined |
| `conference_revoke_link_request` | Owner revokes the link using the current durable revision |
| `conference_end_request` | Owner ends the call using the current durable revision |

Responses and notifications use `conference_state`. Creation returns a random
43-character `link_token` only to the requester. Other responses and pushes omit
it. Storage retains its SHA-256 hash. These are invitation credentials, separate
from media encryption keys and relay registration credentials.

The owner and selected invitees can read and join by conference ID. An uninvited
account needs the secret to join; once it leaves it cannot read the roster. A
link does not bypass block lists. Selecting invitees also respects their saved
call privacy. Capacity is 16 live participants and 32 unfinished calls per owner.
Each account joins on one exact authenticated session. Another device must wait
for that session to leave or be revoked. Repeated joins from the same session
preserve the original join time. Revocation removes stale live membership.

Invitation metadata, link revocation, ending and revisions survive JSON, SQLite
and PostgreSQL restarts. PostgreSQL schema version is 32. Live session membership
does not survive a service restart. Failed durable writes restore the prior
invitation and preserve the existing live room. Account deletion removes owned
calls, removes the account from other invitations and live rosters, and rolls
back these changes if persistence fails. Account export includes owned and
invited conference metadata without invitation hashes or live session IDs.

`media_available` is currently false. Creation/joining alone must not make the UI
report an established audio/video connection.

## Validation

`scripts/validate_conference.py` uses real authenticated TCP peers and tests
access control, multi-account rosters, exact-session binding, privacy and blocks,
owner revisions, secret-free notifications/export, persistence failures,
revocation, ending, restart and account deletion. It runs JSON and SQLite by
default and accepts a PostgreSQL DSN through its `verify` function. An owned
temporary PostgreSQL 16 instance passed the same workflow locally.

`core_service_chain_test` additionally exercises the C++ provider against a real
Python process, restarts the process, verifies durable invitations and empty live
membership, rejoins, revokes the link and ends the call. The isolated commit
candidate and working tree both pass. The existing one-to-one call session,
history, privacy and account lifecycle validators also pass.

## Remaining acceptance

Implement participant-scoped media credentials, encrypted multi-peer relay
transport, leave/end/revocation cleanup, audio mixing and video presentation.
Then connect selected contacts and call links to the desktop, preserving account
and window lifetimes, and validate actual UI-to-service workflows. No conference
audio/video, call-link UI or native page parity acceptance is claimed by the
control-plane milestone.
