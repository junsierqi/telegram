# Conference calls

The desktop New Call dialog supports real one-to-one calls. The Windows desktop
now routes multiple-contact or empty selections to a real conference window;
single-contact selections keep the one-to-one flow. Create Call Link uses the
real service through a separate copy/share/rotate/join dialog. Received standalone
call URLs open a summary and an explicit join confirmation. Selected participants
receive live conference invitations through the existing incoming call panel;
acceptance joins the conference window. Call-action timeline cards still need integration.
Wallet remains stage four.

## Control plane

`ConferenceService` uses the existing authenticated control connection and
`calls_lock`. The Qt-free `client_core` exposes the same operations through
`ChatBackend` and `ControlPlaneClient`:

| Request | Purpose |
| --- | --- |
| `conference_create_request` | Create a titled call with selected invitees; join the creator's current session |
| `conference_join_request` | Join as an invitee, owner, or holder of the invitation secret |
| `conference_get_request` | Read the visible roster and durable invitation state |
| `conference_media_state_request` | Publish the current joined session's ordered microphone/camera preferences |
| `conference_preview_request` | Read a bounded invitation summary without joining |
| `conference_invitations_request` | Recover pending incoming invitations after login or reconnect |
| `conference_invitation_get_request` | Read a caller/callee-visible invitation state |
| `conference_invitation_accept_request` | Explicitly join from the accepting login session |
| `conference_invitation_decline_request` | Decline an invitation or report a busy client |
| `conference_leave_request` | Leave from the session that joined |
| `conference_revoke_link_request` | Owner revokes the link using the current durable revision |
| `conference_rotate_link_request` | Owner replaces the invitation secret while keeping current participants |
| `conference_end_request` | Owner ends the call using the current durable revision |

Control responses and notifications use `conference_state`; preview replies use
`conference_preview`. Creation returns a random
43-character `link_token` only to the requester. Other responses and pushes omit
it. Storage retains its SHA-256 hash. These are invitation credentials, separate
from media encryption keys and relay registration credentials.

Live ringing is ephemeral and lasts 45 seconds. Durable creation must succeed
before invitations are published. A successful ordinary join also accepts its
pending invitation. `accepted_here` is computed for each authenticated session;
sharing a device ID does not share acceptance ownership. Session credentials
never appear in invitation payloads. Caller membership loss, session revocation,
blocking, timeout, conference termination and account removal cancel ringing.
Account removal publishes cancellation only after its durable transaction commits.
Restart restores conference metadata without reviving incoming calls.

The desktop controller combines push delivery with pending/status recovery and
ignores stale ringing responses following a terminal notification. Closing a
panel while acceptance is pending releases only the late result's local membership
claim. Private conference call-action messages/history remain a separate missing
workflow; a live invitation does not establish that those messages exist.

`scripts/validate_conference_invitations.py` checks real TCP signaling with JSON
and SQLite persistence, including failed durable creation and failed staged
account removal. `--binary` (or `TELEGRAM_CORE_SERVICE_CHAIN_BINARY`) additionally
exercises the Qt-free C++ provider against an owned service. Native conference
tests check pending/status recovery without a push handler and stale response
suppression. The desktop workflow drives the normal incoming panel's answer and
decline buttons, checks busy rejection, and compares the resulting service records.
The incoming participant summary now has a dedicated identity snapshot and desktop widget; its complete native-window pixel comparison remains open visual acceptance work.

The normal outgoing phone-call action activates an existing conference instead
of opening a second call panel, following `calls_instance.cpp::startOutgoingCall`
and `activateCurrentCall`. Incoming phone calls while another panel/conference
is active use `call_decline_request` with `reason: "busy"`; omitting the field
preserves ordinary decline. Both produce durable `declined` history, while the
live notification distinguishes `busy_by_callee` from `declined_by_callee`.
This does not implement the separate group/channel leave confirmation or private
conference migration flow. Incoming public names are fallbacks and preserve
known local contact display names.

Phone-call creation/acceptance can explicitly negotiate `lease_supported: true`.
The response's `lease_timeout_ms` confirms support; missing/zero keeps the legacy
contract. `CallOptions::membership_lease` is opt-in in the Qt-free provider.
Updated desktop panels opt in and send `call_heartbeat_request` at a bounded
fraction of the advertised 45-second timeout. Closing the panel stops renewal,
including when its asynchronous end request cannot be persisted. Heartbeat ACKs
do not replace an already-connected panel's media status with Connecting.

Only the exact caller or accepting callee session can renew its own membership.
UDP registrations/data do not renew it, and a new login sharing the device ID
cannot renew the old login. Expired participants cannot revive the lease. The
relay checks deadlines before forwarding in either direction, even before the
periodic cleanup or while terminal-history persistence fails. Cleanup retries
and publishes `participant_membership_expired` only after durable history commits.
Calls from peers that did not negotiate leases retain their original behavior.
`scripts/validate_call_membership.py` checks real encrypted UDP expiry, storage
rollback and legacy compatibility with JSON/SQLite, plus optional typed C++ RPCs.
The GUI workflow waits for a real timer-driven ACK while media remains Connected.
It also hides and restores the call panel while waiting: hiding a view does not
end the logical call or stop renewal. `CallMembershipController` owns desktop
scheduling and serializes RPC completion through the GUI thread; the shared C++
provider and models remain independent of Qt.

The owner and selected invitees can read and join by conference ID. An uninvited
account needs the secret to join; once it leaves it cannot read the roster. A
link does not bypass block lists. Selecting invitees also respects their saved
call privacy. Capacity is 16 live participants and 32 unfinished calls per owner.
Each account joins on one exact authenticated session. Another device must wait
for that session to leave or be revoked. Repeated joins from the same session
preserve the original join time. Revocation removes stale live membership.

Creating with `join_creator=false` prepares an invitation without joining the
creator. `create_conference_link` exposes this through the portable provider.
This matches the separate link-creation path in the pinned 7.4.4
`calls_group_common.cpp::MakeConferenceCall`. Link rotation matches its reset
invitation behavior; the old secret stops admitting new participants and existing
participants remain joined. Failed rotation restores the previous secret/revision.
`calls/conference_link.h` formats and strictly parses the existing application
scheme, `telegram-like://call/<conference_id>?token=<secret>`, without Qt.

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

## Account removal and existing one-to-one calls

Account deletion and inactivity expiry retain the established call-record removal
policy. The lifecycle service captures terminal call notices and visible history
removals in its staged snapshot. The application publishes them only after the
snapshot commits: accepted calls end, unanswered calls cancel, and surviving
devices reload removed history. Routing follows the original targeted-device or
all-callee-devices policy. Hidden history IDs are not broadcast. No call history
is recreated for the removed account, and no private cleanup fields are added to
the public deletion response. Failed persistence leaves calls, media grants and
history intact and emits no terminal notification.

`scripts/validate_account_call_cleanup.py` covers both removal paths with real
TCP and encrypted UDP, device routing, hidden history, staged-write failures and
JSON/SQLite restart. Its optional `--binary` (or the standard
`TELEGRAM_CORE_SERVICE_CHAIN_BINARY`) verifies the surviving C++ client's typed
terminal event and history refresh. PostgreSQL uses the same validator entry.

## Received invitation links

The authenticated preview request accepts the conference ID and invitation
token. Owner/invitee access and valid guest-link access follow the same block
checks as joining. The response contains the title, public owner identity,
participant count, at most three participant names/IDs and relay configuration.
It excludes device IDs, login sessions, invitation hashes, link secrets and
media credentials. Preview does not join, allocate an empty live room, renew
membership or write durable state. Token rotation/revocation affects previews
immediately. The portable `ConferencePreview` codec validates the identity,
types, count bounds and unique preview participants.

The main timeline recognizes unformatted messages containing a complete valid
application invitation URL. Clicking its text opens `ConferenceJoinBox`, which
loads the service summary and waits for explicit consent. Press/release must
remain on the same live message and respect drag distance and selection mode.
It does not launch an external browser or silently accept a call. Formatted or
embedded links and external application URL dispatch still need their common
text-link integration; they are not counted as supported by this entry.

The confirmation follows the pinned `ConferenceCallJoinConfirm` structure and
364px width, using its original 48px logo mask with 8px padding and three-scale
resources. Participant names and counts come from the service. Mask coverage
uses the same grayscale decoder as other desktop icons. Its standalone Qt test
checks actual rendered ink, service-backed consent and late join cleanup after
closing. This is functional coverage, not whole-page pixel-parity acceptance.

## Media negotiation

The Qt-free control client also tracks local membership ownership. Successful
create/join operations return a unique `local_membership_id` generated in C++;
it is never a protocol field, server credential or persisted value. A caller
transfers that claim to its active view and releases it with
`release_conference_membership`. Separate joins from one login keep separate
claims. Releasing an obsolete claim is idempotent; only the last claim sends an
actual leave request. Explicit `leave_conference` remains a force-leave operation.
TCP reconnect preserves claims for the same credential. Binding a different
authenticated session clears them, while server session/membership checks remain
the authority for access and media delivery.

Confirmation/link dialogs release only their own late join results. The call
window transfers ownership when a new result replaces an older view, and shares
the pending request's claim with its final cleanup through an atomic value and
request mutex. This prevents a closed old confirmation from removing a newer
accepted membership, and prevents cancellation of a redundant join from removing
an already active view. A failed network leave releases local ownership; the
server's lease still expires abandoned membership.

The native regression deliberately delays the first real join response, closes
that box, accepts another confirmation and then releases the old response. The
previous implementation removed the newer member in this case. The test also
covers the opposite order, with an existing active claim retained when a redundant
confirmation is canceled. The portable core test checks distinct claims,
duplicate release, TCP reconnect and the final real leave.

Live conference membership has a 45-second monotonic lease. Only an authenticated
roster read, join or media negotiation from the exact joined session renews it.
Another login on the same device cannot keep an abandoned call alive. UDP
registration and forwarded packets do not renew the lease. Both directions lose
relay authorization at expiry, even before maintenance removes the member and
its pair keys. Maintenance sends the remaining roster to participants and
invitees. Joining again negotiates fresh pair keys and registration tokens.
These deadlines and routes are never persisted. Empty roster reads do not
allocate live rooms; the owner limit applies to 32 simultaneously active rooms,
so creating durable idle invitation links does not consume that capacity.

`scripts/validate_conference_membership.py` drives these cases through real TCP
and encrypted UDP using a controlled monotonic clock, including same-device
alternate logins, expiry before cleanup, rejoin, capacity recovery and restart.

One-to-one call records also bind the exact inviting and accepting login
sessions. Device IDs alone are insufficient: another session can legitimately
use the same device ID. Media authorization checks both bound session records
on each datagram; revoking either session stops both directions immediately.
Logging in again on that device does not restore an old call's authorization.
The periodic sweep cancels a ringing call whose caller session is gone and ends
accepted calls after a participant session is removed. History is saved before
the terminal notification. A failed history write leaves cleanup retryable but
does not reopen media access. Device revocation and its rollback hold the call
lock so the sweep cannot publish a false hangup from an uncommitted revocation.
Acceptance prepares its key and timestamp before transitioning from ringing.

`scripts/validate_call_session_revocation.py` checks these rules with real TCP
and encrypted UDP, including simultaneous cleanup during a failed revocation,
same-device alternate sessions, re-login, caller removal and storage failures.
It runs JSON and SQLite by default; its `verify` function accepts PostgreSQL.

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

`restart_media=true` rebuilds the requester's pair routes with new identities,
keys and registration credentials, then pushes a secret-free roster notification
to peers so they renegotiate. Changing only the UDP registration would retain
old replay/ordering counters at the other endpoint and discard the restarted
stream. A regression reproduced that failure; the corrected Python and native
three-peer tests verify new-socket delivery in both directions. Pairs that do not
involve the reconnecting participant remain unchanged. Native queued callbacks
also carry a per-transport epoch to reject callbacks from replaced transports.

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

The desktop New Call selector, link dialog and call window now have real
UI-to-service workflow coverage. This does not establish native page pixel
parity. Physical microphone, camera and speaker acceptance remains separate from
the synthetic transport test.

`calls/conference_window.cpp` isolates the new window from the desktop entry
file. It fetches the actual roster and media assignments, checks account/session
scope, supports mute/video, leaves on close and ends a call as owner. Its test
opens two real service-backed windows, verifies their roster/registration, uses
the mute and owner-end buttons, and waits for both windows to close. Pinned
Open Sans is loaded explicitly for offscreen screenshot evidence. Initial
380x520 size and 51px heading follow `calls.style`; this does not establish
whole-page pixel parity. Incoming invitation panels and plain-text received call
URLs now have real service coverage as described below. Formatted URL entities
and external URL dispatch, group/channel-bound voice chats, device selection,
screen sharing and final visual acceptance remain open.

`conference_link_box.cpp` shares to service-backed conversations and propagates
canonical send acknowledgements to the sender's chat store. Completed sends
still deliver their ACK callback if the picker has already closed. Partial
success removes acknowledged targets before retry. The link box detects a newer
invitation revision and stops advertising its stale token; an owner can request
a new token explicitly. Window requests share a lifetime gate and request mutex
so a pending refresh/rejoin cannot run after the final leave. End clicks during
a pending request are queued. Media route changes clear obsolete video tiles.

The standalone native test exercises these states using real service traffic,
including actual video tiles and camera-off, peer stream restart, external link
rotation, closing a submitted share, window destruction and a queued end. The
desktop workflow additionally follows the normal New Call entries and applies
the shared message ACK to its real chat store. The share fixture uses its own
conversation so it does not consume another workflow's composer draft.

New Call keeps its selector and selected contacts when conference creation fails,
and blocks duplicate submissions while waiting for the service. The pinned
`calls_group_invite_controller.cpp::PrepareCreateCallBox` explicitly retains its
box after a failed Create Call Link request. Our asynchronous conference creation
also retains the selector on a service failure. Closing a pending selector
discards the late result and ends the newly created conference; if ending cannot
be persisted, leaving still removes the current session's live membership.
Account/session guards prevent cleanup from operating through a replacement login.
The desktop integration fixture interrupts the first create request and also
closes a submitted selector, checking the final durable records and live rooms.

History mapping needs a source audit before adding custom records to a native
history list. The pinned `calls_box_controller.cpp` uses the phone-call message
filter for its history and has a separate active group-call section driven by
channels with active calls. This does not establish that every private call-link
record belongs in the one-to-one history list. Owned-link recovery and active
conversation-call discovery still need explicit service/UI coverage.

The pinned `data_media_types.cpp::ComputeCallData` also explicitly handles
`messageActionConferenceCall`, including its conference ID, other participants,
duration, missed/active/invitation states. `history_view_call.cpp` resolves that
conference when its timeline card is activated. Real conference invitation/call
messages therefore still need a dedicated service/core/timeline mapping; plain
shared invitation URLs do not replace these call-action messages.


## Ordinary phone-call recovery

`call_pending_request` returns at most 32 ringing calls eligible for the current
user/device, with an explicit `has_more` flag. `call_get_request` reads a known
participant's state. These operations never accept a call or renew its lease.
Public display names support callers outside the local contact list. `owned_here`
is computed for the exact caller/accepting session; another login on the same
device does not own the call. Session credentials and media keys are omitted.

An optional caller-generated `request_id` deduplicates creation within the exact
login session. Reusing it with different options is rejected. Only that caller
session receives the ID and can resolve it through `call_request_get_request`.
The desktop queries a committed request after a lost reply and reconciles later
ACKs with observed state. It does not automatically issue another invite. The
in-memory request map is removed with its call or revoked session; service restart
does not restore active calls or their request IDs.

`IncomingCallController` combines push events with bounded pending/status polling.
Accepted and terminal states suppress delayed ringing snapshots. The controller
and membership timer form the QtCore-only static `chat_desktop_call_control`
target; the platform call window remains in the desktop UI. The shared static
`client_core` still has no Qt dependency. Closing a panel marks it closed before
deferred widget deletion, so an asynchronous result cannot start media afterward.

`scripts/validate_incoming_calls.py` covers JSON/SQLite, exact-login ownership,
private request IDs, bounded recovery, and duplicate creation. Its C++ mode drops
one real creation reply on an owned TCP server and recovers the existing call.
Its QtCore mode checks pending recovery and a delayed ringing snapshot arriving
after another login accepts. Desktop regression additionally exercises another
login with the same device ID, a lost outgoing reply, real connected media and
the resulting durable call-history records. These checks do not establish full
call-panel pixel parity, conference migration or group/channel-call completion.

Media initialization uses the call's logical lifetime, including a hidden panel
awaiting a remote answer. Window visibility cannot veto an accepted call's route
response; closing, replacing the call, or switching accounts still does. The
actual desktop test hides the panel before acceptance, connects media while
hidden, restores it, and verifies encrypted audio/video and lease renewal.


## Incoming conference participant summary

Incoming invitation `other_participants` is a bounded snapshot of the caller and
selected invitees excluding that invitation's receiver. It contains only public
user IDs and display names, with caller first. This describes the invitation,
not current joined membership. Reading pending/status metadata neither joins the
conference nor issues media credentials. Names/identities remain available for
post-commit account-removal cancellation without reading deleted records.

The pinned `data_media_types.cpp::ComputeCallData` consumes conference-action
other participants; `calls_instance.cpp::showConferenceInvite` adds the caller
if missing. `calls_panel.cpp::initConferenceInvite` renders only for at least two
identities, uses at most three avatars, and omits the caller from the avatar row
when more than three identities exist. The desktop widget follows these rules
and the 24px avatar, 10px advance, 2px stroke, pill padding and body offset in
`calls.style` and `replace_boost_box.cpp::CreateUserpicsWithMoreBadge`.

The service uses its own invitation membership snapshot because Telegram's
closed server cannot establish our participant-selection semantics. This does
not mark conference action timeline messages implemented. Legacy providers that
omit the optional identity list keep the existing panel without a summary.


## Replacing an ordinary call with a private conference

The pinned `calls_instance.cpp::startOrJoinConferenceCall` destroys the current
call before starting a private conference, except for explicit migration. The
shared Qt-free `calls::finish_call_for_replacement` reads the old call, declines
an incoming ring or ends an owned outgoing/accepted call, and verifies a durable
terminal acknowledgement. A lost end reply is recovered through status lookup.
Another login sharing a device ID cannot end the accepted call. A failed durable
end leaves the old call active and prevents the conference join/create operation.

Desktop join confirmations, owned-link Join, and immediate conference creation
prepare a current-call snapshot on the GUI thread and run termination before the
new service operation. Successful termination closes only that exact old panel;
creating an idle invitation link does not end the phone call. Failed replacement
retains the join confirmation and its retry action. The provider's normal Python
permissions and persistence still decide whether termination succeeds.

`scripts/validate_call_replacement.py` exercises the real C++ helper against JSON
and SQLite, including lost terminal replies and failed accepted-call persistence.
The desktop fixture also checks that encrypted audio remains usable after a
failed replacement, then retries the actual join and checks both service states.
Private conference switching uses the checked departure flow below. Group/channel
leave confirmation remains a distinct open path.

A session/account-scoped desktop reservation covers the interval from an
explicit join/create click through presentation of its result. Incoming calls
remain busy during this interval even after the old panel closes. Reservation
lifetime extends through the GUI result callback, including failed requests and
cancelled dialogs; a worker returning is not sufficient to release it. The
integration fixture delays a real join reply while allowing other TCP messages
through and verifies busy rejection without creating another incoming panel.


## Checked private conference departure

`conference_state.member_here` describes the exact authenticated member session,
including personalized pushes. Sharing a user/device ID does not share live
membership. The Qt-free DTO distinguishes an omitted legacy field from an
explicit false value. `conference_membership_request` returns only the requested
conference ID and this session's membership boolean. It does not renew a lease
or reveal room existence, title, owner or other members. This remains available
after a link guest leaves and loses permission to read the full room metadata.

The shared core checks departure acknowledgements and uses this private status
to recover a lost leave reply. Failed departure restores a local view claim.
An existing active member may rejoin idempotently from the same exact session
without a live invitation token, while a different login or expired membership
must still satisfy current invitation access. Blocking and room-end checks still
apply. Invitation revocation therefore prevents entry without breaking recovery
of an already authorized member.

The desktop suspends old media/refreshes and serializes departure behind any
in-flight roster request. A view generation rejects old queued callbacks. Success
closes the old window before presenting the next call. Failure reacquires the
view claim, clears stale video, restarts media with fresh routes and retains the
new confirmation's retry. Switching leaves other participants in the old call;
it does not perform the owner's End Call for Everyone action.

Real TCP tests cover two logins sharing a device, no membership-query lease
renewal, revoked/expired invitation access, lost leave replies and claim recovery.
The desktop flow additionally restores encrypted audio/video after failed leave,
retries a conference switch and observes that the old window does not rejoin.


## Replacing a pending private conference invitation

An explicit new join/create declines the old incoming conference invitation and
checks its terminal response before proceeding. A lost decline reply is recovered
through invitation status. A service failure retains the old panel and the new
confirmation's retry action. The old panel is disabled during this operation to
prevent a simultaneous local Answer click. An already pending acceptance must
finish its presentation before another transition; accepted membership belonging
to another login is never ended by declining this panel.

The Qt-free helper and real TCP fixtures exercise decline failure, dropped
terminal replies, stale UI sessions and accepted invitations on the same or a
different login. The desktop workflow uses its real incoming panel and Join
confirmation, and verifies that the caller remains alone in the old conference
while the client joins only the new destination.


## Conference device preferences

The private conference reads the same local capture/playback overrides, inherited
media device preferences and camera selection as ordinary calls. Roster polling
applies changed preferences to a running conference. Audio device switching
restarts only capture/playback; it preserves encrypted peer transports, camera
and mute state. A failed switch attempts to restore the preceding audio devices
and reports an error. These are platform-local preferences, not service-owned
account data.

The synthetic native media test switches devices while muted and verifies real
incoming encrypted PCM through the unchanged relay connection before returning
to default devices. Physical device switching, unplug/replug behavior and the
physical audio quality still require external acceptance. The conference device-selection menu is covered below.


## Shared desktop device enumeration

`app_desktop/platform/media_devices` owns desktop Qt device enumeration and the
recently disconnected device model. `chat_desktop_media_devices` is a separate
static QtCore target with an optional Qt Multimedia implementation. The existing
`desktop_widgets.h` includes its public header to retain source compatibility;
settings and conference controls can share the model without linking the full
widget collection. This platform module is separate from the Qt-free `client_core`.

`media_devices_test` uses only preview devices. It verifies disconnect/reconnect,
retained device identity, Unavailable state, category isolation and notifications
without constructing a physical device monitor. Existing desktop preference and
conference workflows provide the integration regression after extraction.


## Private conference Settings and device picker

The pinned `calls_group_panel.cpp::initSettings` opens a Settings box from the
bottom controls. `calls_group_settings.cpp::SettingsBox` puts Speakers before
Microphone and uses the inherited call-device resolver. The desktop now uses a
separate Qt Widgets settings component and the shared device model. Selections
save an explicit local call override, refresh the settings value and apply to
capture/playback immediately. The picker follows `ChooseMediaDeviceBox`: Default,
active devices, and a disabled Unavailable entry only for the current known
selection. Losing the account/window scope closes the page without a late save.
A failed device activation is reported on the Settings page separately from a
successfully saved preference. Closing an unchanged picker does not write a
preference. Device names containing
ampersands retain their literal display and accessible name.

`conference_device_picker_test` uses an isolated temporary settings directory
and preview devices. It checks inheritance, explicit Default, persistence,
disconnect/reconnect, stale-account rejection, unchanged close and the actual
Settings-to-picker navigation. The real conference window fixture follows the
bottom Settings control, chooses its microphone and checks preserved mute,
unchanged pair route/key and actual encrypted PCM. Settings and picker screenshots
are taken after layout events and checked for visible controls and an unclipped
selected name. Original 1x/2x/3x settings masks are copied byte-for-byte from the
pinned reference; their provenance and hashes are under `assets/application/conference`.

This closes the audio selection path, not the complete Settings box. The microphone
level meter, noise suppression and Windows global push-to-talk controls are
implemented below. Join-muted administration applies
to a non-conference group call and must come from group/channel call permissions,
not a fabricated private-call option. Conditional call messages require a separate
capability/state audit before adding a toggle. Full-page layout remains unaccepted.

Media reconnection now hides an emptied video area immediately after removing
obsolete video tiles, rather than leaving a blank region until the next roster
poll. Native integration requires both stale tiles and their empty area to be
gone. The bottom controls reserve sufficient width for the active Stop Video
label; mute/camera accessible names and tooltips follow their current action.


## Media preference probes and call capture priority

The Speakers and Camera page uses a level-only microphone listener and a camera
preview while visible and idle. `VoiceCapture::start(bool)` retains its original
recording interface; `start_level_monitor(bool)` shares the existing sample parser
without retaining PCM or producing WAV data. Fixture levels, frames and failures
are explicit inputs, and fixture setup returns before enumerating hardware.

Phone calls, conferences, a pending conference join and voice recording suspend
these probes. The conference window invokes its scoped prepare-capture callback
before creating its media engine, stopping already active Settings probes before
opening the call's devices. A hidden, closed or expired account page stops its
probes; an idle visible page can resume. Device changes reset the relevant probe,
and failures stay visible until retry. Camera frames and callbacks are revision
scoped. Error, mode-change and frame callbacks may destroy their owner; QPointer
guards avoid accessing the destroyed capture/preview afterward.

The focused media frontend test exercises nonretention, legacy recording,
level consumption/reset, frames, device changes, failure/retry, call/voice
suspension, hiding, close and stale-account cleanup. It also destroys capture and
camera objects from their callbacks. The real conference workflow opens the
actual preference page and verifies that neither probe competes with call media.
These are fixture and real transport checks; physical microphone/camera access,
permissions, hotplug and output quality remain external acceptance requirements.


## Conference microphone input level

The shared Qt-free `media::call_audio_level` reads signed little-endian 16-bit
capture samples without retaining them. It handles full-scale negative samples,
interleaved channel peaks, silence and malformed partial samples. Native capture
measures before the mute gate. Only local capture contributes; received playback
does not. The read consumes the peak, device restart clears it, old samples expire
and opening Settings discards the peak accumulated while the page was closed.

The Settings meter reads the existing conference engine every 100 ms and uses
200 ms interpolation, following `settings_calls.h`. Its 44 bars, 3 px width,
18 px height and active/inactive colors follow `groupCallLevelMeter`; spacing is
capped at the source's 5 px and compresses to keep all bars inside a narrow page.
It never opens another capture device. Muted input remains useful for checking
the microphone while the send gate continues to reject its audio frames.

The portable test runs under MSVC and standalone GCC without Qt. Qt controls
checks rendered level changes and return to silence. Real native integration
feeds a muted input through the conference meter and verifies that no peer audio
callback receives it, then exercises ordinary encrypted audio and video. These
checks do not establish physical microphone calibration or noise-reduction quality.


## Local microphone noise suppression

The separate static `client_audio_processing` target is C++20 without Qt or a
platform UI. It can be configured directly with `cmake -S client/audio -B build-audio`.
It wraps the pinned SpeexDSP 1.2.1 floating-point preprocessor and accepts exactly
480 mono signed little-endian 16-bit samples at 48 kHz. The algorithm is our
implementation choice, not a claim of WebRTC audio-processing equivalence.
The upstream code, provenance hashes and redistribution notices live under
`third_party/speexdsp`; desktop build outputs carry `licenses/SpeexDSP.txt`.

Conference Settings exposes the source's **Enable Noise Suppression** row, stores
`media/group_call_noise_suppression` locally (default disabled, matching `core_settings.h`), and applies changes
to the existing media engine immediately. Failed saves restore the selection;
failed activation remains visible. This is a local device preference, so there is
no server API or account-permission change. Persistent service data remains under
the Python service. The preference can be reused by other frontends without Qt.

The actual capture path downmixes to mono, measures raw input, checks mute, applies
the noise filter and sends encrypted frames to peers. Prepared wire-frame injection
and remote playback bypass microphone processing. Muting cannot leak filtered
frames; opening Settings does not create another microphone. Disabling processing
is byte-exact, and changing modes discards the learned noise profile. Automatic
gain control, voice activity gating and echo cancellation are not enabled here.

Portable MSVC/GCC checks cover malformed frames, bypass, silence, profile reset
and stationary-noise energy after warmup. Native integration sends deterministic
noise through a real encrypted three-peer session, verifies attenuation at a peer,
then disables processing and verifies exact capture bytes. The actual conference
Settings switch is checked against the live engine; device/mute/video checks remain
in that integration suite. These checks do not establish physical microphone,
voice intelligibility, echo cancellation or subjective audio quality. Push to talk,
source-complete Settings layout and the other outstanding conference workflows
remain separate work; this node does not mark the whole page accepted.


## Ordered session-owned microphone and camera state

`conference_media_state_request` accepts `conference_id`, `media_sequence`,
`muted` and `camera_enabled`. The sequence must be an integer from 1 through
2^53 - 1; both preferences must be actual booleans. Only the exact authenticated
session currently joined for the actor may update them. Another login sharing
the same account and device ID cannot change that participant's media state.
Older sequences and conflicting values at the same sequence are rejected. An
exact replay is idempotent. These self-reported device preferences are not an
administrator mute permission and do not claim to detect physical capture.

The additive `media_state_supported` capability distinguishes the new service
from an older provider. Each participant includes `media_state_known`,
`media_sequence`, `muted` and `camera_enabled`. A fresh membership has unknown
state and sequence zero. Rejoining creates fresh state; updates do not rotate
pair routes/keys or modify the durable invitation revision. Live media state
belongs to the ephemeral, leased membership and is deliberately absent after
service restart. Durable conference metadata remains under Python persistence.

The Qt-free core validates the capability, field types, sequence range and
known-state consistency. Update acknowledgments must describe the requested
conference, the current login's membership and exactly the requested preferences.
Missing capability remains supported as a legacy response with unknown flags.
The desktop closes the local audio send gate immediately, then publishes through
its existing serialized, account-scoped refresh worker. Rapid changes queue a
fresh read/publish; the next update uses the service's current sequence. Failed
publication is visible and retries on refresh. A committed update with a lost
reply is reconciled by reading the service rather than assuming success. Remote
roster rows display the service-backed mute state.

Real TCP checks cover SQLite and JSON persistence, session permissions, invalid
values, stale/conflicting sequences, idempotent replay, unchanged routes/keys,
rejoining and active-membership restart cleanup. Typed C++ integration also drops
a committed reply and injects malformed and legacy responses. Native window tests
exercise the actual controls, remote roster, immediate muted send gate, failed
publication and lost-reply recovery while continuing encrypted audio/video.
Physical device quality and the remaining full-page conference layout still need
separate acceptance.


## Conference push to talk

The Qt-free `calls::PushToTalkState` preserves manual microphone intent separately
from a temporary held shortcut. Releasing a shortcut restores mute after the chosen
delay; a renewed press cancels the old release deadline. Manual mute, disabling the
feature and recording a new combination cancel temporary transmission. A held key
cannot override a later manual mute. The source's delay range is 0-2000 ms in
10 ms steps; the core clamps invalid persisted delays to that range.

`app_desktop/platform/global_shortcut` is a separate desktop QtCore adapter.
Windows keyboard/mouse hooks run on a dedicated message-loop thread and always
pass input along the hook chain. Multiple monitors share that worker. Global key
state never enters `client_core`, the service or a network payload. Only a chosen
combination is saved locally, with a platform-tagged format; no input transcript
is retained. Keyboard extended-key identity distinguishes, for example, ordinary
Enter from numeric-keypad Enter. The adapter supports the pinned source's four-key
recording limit and right/middle/extended mouse buttons. Recording waits for the
chosen held keys to be released, or completes at the four-key limit. Preview input
is an explicit fixture API rejected by production monitors.

Queued watcher events reconcile against the current held combination, so a press
released while the UI was busy cannot later open the microphone. A delayed,
release-only asynchronous key-state check handles missing key-up events for the
standard keyboard/mouse keys. It never synthesizes a press. The low-level callback
itself does not query asynchronous key state; see Microsoft's
[hook callback documentation](https://learn.microsoft.com/en-us/windows/win32/winmsg/lowlevelkeyboardproc)
and [key-state API documentation](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getasynckeystate).

Conference Settings uses the pinned **Push-to-Talk Shortcut**, **Edit Keyboard
Shortcut** and **Stop Recording** labels. It saves the local
`media/group_call_push_to_talk`, `media/group_call_push_to_talk_shortcut` and
`media/group_call_push_to_talk_delay_ms` preferences, then applies them immediately.
Recording blocks Qt's default keyboard handling while still allowing Stop Recording
with the mouse. Closing or destroying the page stops recording; stale account
callbacks cannot save a new shortcut. Failed saves/activation remain visible.

The conference uses the shared state machine to operate the existing audio send
gate and publishes effective mute through the previous section's session-owned
media-state API. No new Python endpoint is required. Unmute discards device-buffered
audio from before that transition. Source capability gating keeps the control out
of frontends without a supported shortcut adapter.

Portable tests cover press/release, bounded delay, renewed presses and manual mute
priority. Desktop adapter tests cover combinations, recording, mouse keys, extended
keys, stale queued input, invalid serialization and callback destruction. Settings
checks cover persistence, displayed units, cancellation, Escape handling and
account expiry. Native integration records the actual page's shortcut, transmits
real encrypted microphone PCM only while allowed, checks delayed remute and manual
mute priority, then continues ordinary camera/audio checks. Local Windows hook
initialization/sharing/shutdown is tested without injecting OS input. Actual
physical shortcut/secure-desktop and device-quality matrices remain external
acceptance; these checks do not establish complete conference-page visual parity.


## Remaining message-controls audit

The pinned `calls_group_settings.cpp` and `data_group_call.cpp` distinguish
conference messages from group/channel administration. For a private conference,
the server's messages-enabled capability permits the row, but closing Settings
changes the local `Data::GroupCall` display preference. It does not invoke the
group/channel `phone.toggleGroupCallSettings` administration RPC. Group/channel
controls additionally require the corresponding management permission.

`main_app_config.cpp` defaults ordinary call-message length to 128 and lifetime
to 10 seconds. `calls_group_messages.cpp` uses a pending local message ID/random ID,
then accepts an actual send result and expires acknowledged ordinary messages.
Private-conference sends use the encrypted-message path; this must be considered
when implementing our provider's delivery rather than labeling a plain local
preview as an implemented equivalent. These message controls/delivery and group/
channel voice-call administration remain open. This audit records source facts;
it does not mark their UI, encryption, service or persistence work complete.


## Native transport platform build boundary

The desktop native call and conference targets cover Windows, Linux and macOS
when Qt Multimedia and Network are available. Windows retains its existing CNG
provider and `bcrypt` linkage. Linux and macOS use the existing OpenSSL 3 build
dependency for the same AES-256-GCM media envelope: a 12-byte nonce, unchanged
audio/video ciphertext and 16-byte tag, with the existing sender/recipient
identity as authenticated data. The protocol, Core interfaces, Python grants,
session membership and durable service data remain unchanged.

The OpenSSL adapter checks provider initialization, random generation and every
cipher operation, then releases the per-operation context and clears its owned
secret bytes at shutdown. Existing local Windows API behavior remains in its
platform branch. This is transport/library integration, without a new media
algorithm or product-level key/permission policy.

Linux and both macOS architectures build and run the existing authenticated
TCP/UDP Core/native media integration explicitly in CI, with retained build and
execution logs and failure propagation. Local cross-provider component checks
are fixtures; they do not substitute for those actual host executions. Platform
acceptance remains open until the corresponding exact-head results are retained.
Physical microphone/camera/screen capture, global shortcut support, complete
conference visual parity and other remaining call controls retain their separate
acceptance boundaries. Android/iOS and Wallet remain outside this desktop change.
