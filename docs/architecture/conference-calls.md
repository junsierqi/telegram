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

`media_available` reports whether the service has a relay endpoint configured.
It does not report a completed handshake or working capture/playback device.
Creation/joining alone must not make the UI report an established audio/video
connection.

## Media negotiation

`conference_rendezvous_request` requires membership from the exact session that
joined. `conference_rendezvous_info` returns the caller's current peer routes.
The Qt-free provider exposes these through `conference_media_rendezvous`.

Each pair receives its own AES-256-GCM key, directed sender/recipient identities
and separate registration credentials. Credentials are stable while both exact
sessions remain joined; refreshing the roster does not reset working routes.
Keys and registration credentials are never persisted or included in account
exports or roster pushes. This reuses the existing authenticated UDP registration
challenge and encrypted relay framing used by one-to-one calls. The relay checks
both sessions and memberships on each datagram and only forwards to the paired
recipient. A departed participant loses its routes; revoking an invitation link
keeps existing participants connected. Ending and account deletion clear routes.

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

`scripts/validate_conference_media.py` negotiates three participants over real
TCP and exchanges encrypted payloads in both directions on all three pairs over
the real UDP relay. It checks unique pair keys, no persisted media credentials,
link revocation, leave, independent rooms, real device revocation, ending and
account deletion rollback/cleanup. Pass `--binary` to also exercise the portable
C++ media contract using `core_service_chain_test --conference-media` against
that same service and relay.

## Remaining acceptance

`NativeConferenceMedia` implements one desktop microphone and playback sink,
bounded per-peer receive queues, participant-scoped encrypted transports and
single-camera video capture. `media/pcm_audio.h` supplies Qt-free 48 kHz mono
mixing, stereo capture downmix and saturating signed-16-bit output. The desktop
synthetic test verifies three real native media engines against the service and
UDP relay: unchanged PCM bytes, two-speaker playback mixing, video decoding,
mute, roster changes and destruction from a queued playback callback. It does
not open hardware devices. Both the working tree and isolated candidate pass.
Linux/macOS CI is configured to exercise the portable mixer; Windows CI also
exercises the native engines. These remote CI jobs have not been run locally.

Connect selected contacts and call links to the desktop, preserving account
and window lifetimes, and validate actual UI-to-service workflows. No conference
call-window, call-link UI or native page parity acceptance is claimed by the
media-component milestones. Physical microphone, camera and speaker acceptance
also remains separate from the synthetic transport test.
