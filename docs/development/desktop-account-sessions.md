# Desktop account sign-in and session ownership

Desktop sign-in uses the shared Qt-free backend SDK and the Python service's
authoritative accounts, credentials and persistence. Email is the primary account
identifier; legacy usernames remain compatible. Email device identity already uses
an installation/account hash. This is separate from adding a saved-account registry.

## Staged secondary sign-in

The original Add Account form explicitly returned unavailable. Its primary sign-in
helper disconnects before authentication, so removing that guard alone would break
the active account. `SecondarySignInController` instead prepares another provider,
authentication and initial synchronization without changing the current client,
store, input fields, selection or session generation.

`PreparedAccountSession` owns the candidate's bounded push bridge. Its independent
Qt request context buffers events before acceptance and forwards them with the
current provider/generation guard after acceptance. Closed or cancelled attempts
cannot install their results. A shared successful activation helper supplies the
normal and secondary paths; native form validation and retry stay on their page.
Account controls cannot change the request while it is working. Changing the
identifier, password or endpoint cancels the former attempt and clears its factor.

Only actual authentication and initial data success permit activation. A duplicate
current account is rejected without replacing it. Successful activation retires the
old view context, applies the new scoped data and restores the prior window size.
Covered, closed, stale and cancelled pages cannot dismiss a different modal or
switch accounts. Passwords, authenticator codes and bearer credentials are not
persisted in QSettings. Temporary owned test inputs are not production storage.

## Ending an abandoned prepared session

`session_end_request` accepts only an empty object. It targets the authenticated
credential; it accepts no user, device or other session ID. `session_end_response`
confirms `ok: true`. Python saves the session removal under the credentials and
persistence locks. Failure restores the credential. Auth cache and live push route
invalidation occur after the save succeeds. Other credentials and the device's
authorization remain intact, including other sessions using the same device.

The optional SDK operation preserves older providers with unsupported feedback.
After a confirmed response it disconnects and clears that client's identity.
Abandoned received credentials are cleaned up after their authentication worker
finishes; bounded retries handle transient termination errors. Unconfirmed cleanup
is reported and is never represented as successful remote revocation. A credential
never received after a lost authentication reply cannot be ended by this local
path; authoritative expiry/device controls and later recovery work remain relevant.

## Explicit user logout

User confirmation is separate from local retirement for a server-ended or deleted
account. The native account sign-out controller sends the existing authenticated
self-session request off the GUI thread, using the captured active provider and
accepted endpoint. It retries bounded recoverable failures with that credential;
advanced input edits cannot redirect a credential to another server. A confirmed
ACK or authoritative invalid-session result permits local retirement. Failed save,
unsupported operation or unconfirmed transport does not fabricate server logout.

The additive SDK `request_current_session_end()` verifies server confirmation but
leaves the caller-owned connection and identity alone. Existing
`end_current_session()` retains its combined request/disconnect/identity-clearing
behavior for abandoned new sign-in sessions. The desktop worker uses the request-
only operation, and the GUI owner performs local view cleanup. Private connection
lifecycle synchronization prevents concurrent connect/disconnect/heartbeat joins.
`client_core` remains independent of Qt and platform credential storage.

Busy-state settlement and account mutation have different guards: completing an
old request releases its own disabled UI, while errors and retirement still require
the captured account/provider/generation. Closing settings cannot undo a confirmed
server termination. Preview providers retain explicitly disposable local logout;
that path cannot establish support in a real provider. The actual native logout
runner inspects the service credential and durable reload, rather than inferring
server completion from an empty local chat list. Its baseline captured local
retirement with no server request and a still-valid authoritative credential.

Authentication styling uses the native Open Sans-supported U+2022 password mask.
The former Qt default U+25CF lacks a glyph in that font in the verified environment.
Native field and screenshot checks remain necessary for acceptance.

## Acceptance boundaries

`validate_session_end.py` exercises real TCP authorization, strict payload shape,
write failure, same-device and other-account isolation, live delivery and durable
JSON/SQLite reload. Its optional `session_end_test` runs the actual Qt-free SDK.
Owned PostgreSQL and Linux/Windows Qt-disabled builds are separate checks.
`validate_desktop_secondary_sign_in.py` drives the actual drawer and native forms
against an owned SQLite service, including failures, factor retry, cancellation,
late responses, modal ownership, candidate cleanup and stale message completion.

Saved-account recovery is developed through `SESSION_INFO_REQUEST`, the optional
Qt-free SDK `resume_session()` operation and the desktop `AccountRegistry`.
Inspection returns only the authenticated session's authoritative user, device,
display name and current email/legacy login identifier. It never creates another
credential. The SDK rejects mismatched identity and never replaces an already-bound
working client. Failed or cancelled recovery disconnects its candidate without
revoking the existing credential; abandoned newly created login credentials retain
the separate termination policy above.

Windows account catalogues use the existing DPAPI protection and local passcode key.
The entire bounded JSON catalogue is sealed with an internal versioned context;
credentials and connection metadata are not stored in plaintext preferences. Account
identity combines immutable accepted provider/host/port/TLS configuration with the
actual user ID, so email changes preserve identity and different origins stay separate.
Atomic writes reject malformed/duplicate accounts and report persistence errors.
The active account key comes from accepted authentication and origin metadata,
independently of whether its catalogue replacement succeeds. When file access
recovers, logging out a newer credential also removes that account's older local
remembered entry; the server still ends only the current authorization. The native
`credential-save-failure` case checks both local retirement and retained remote
authorizations after a real failed replacement write.
A locked desktop does not open the catalogue or initiate saved-session recovery.
Forgotten-passcode reset explicitly removes the local saved-account catalogue.
If removal fails, the previous protected key record is restored and the lock stays
visible with an error; the old catalogue remains intact. Successful reset permits
a fresh sign-in to create usable protected storage. This local reset does not claim
remote revocation of unreadable saved credentials; other authorized clients can
manage those device/session authorizations.
Unsupported operating systems have no plaintext persistence fallback; their native
secure stores and the non-Windows TLS transport remain mandatory portability work.

`validate_session_resume.py` checks real JSON/SQLite authority and the actual SDK.
`validate_desktop_account_recovery.py` drives the native account drawer, real sign-in,
process restart, saved-session switching and explicit logout against owned SQLite/TCP.
It separately labels Windows cryptographic corruption/key/passcode fixtures. Passing
this bounded workflow does not establish inactive-account notifications or independent
windows; those remain required desktop work. Acceptance evidence must be produced
for both the actual working tree and the isolated full-index candidate. Whole-page visual parity, native Android/iOS, official
provider connectivity, hosted CI and Wallet stage four are not inferred from this
bounded sign-in path. Preserve user previews and verify both the actual working
tree and full-index commit candidate before accepting a milestone.

## Retained accepted account sessions

The portable `accounts::AccountSession` belongs to `client_core`. It owns one
accepted provider, immutable authentication identity and canonical shared chat
data. Qt is not a dependency. The static `chat_desktop_account_sessions` adapter
marshals events and activation back to the desktop thread; it creates no hidden
desktop window per account. Runtime keys use accepted origin and user identity.

Once visited in the running process, inactive accounts retain their connection
and ordinary message/unread model. Each root view forks that canonical model;
switching detaches the old view without clearing the account data. Every queued
frame must match its captured session ID. Returning to a live account refreshes
profile, incremental conversations and drafts through the same provider rather
than logging in or resuming another credential. Draft writes are serialized per
account, and activation waits for outstanding draft writes before fetching drafts.
Cache paths, encryption ownership and ordinary text drafts stay account scoped.

Explicit logout retires only that runtime. Remote termination can retire an
inactive runtime; local catalogue removal deferred during a passcode lock is
retried after unlock. Successful forgotten-passcode reset retires local runtimes
without claiming remote revocation. Transport replacement preserves account text
intent; removal discards it. The pool bounds live accounts to sixteen, evicting
inactive local connections without revoking their saved server credentials.

`validate_desktop_account_runtime.py` drives actual Add Account and drawer rows,
native sending, background unread, provider identity reuse, text draft retention
and clearing, independent decrypted cache reads and process restart against an
owned SQLite/TCP service. Additional scenarios use actual logout confirmation,
external authenticated device revocation/deletion, locked revocation followed by
native unlock, and confirmed local passcode reset. Intact profile/send responses
can be held briefly after production dispatch to check cancelled activation and
old-account send reconciliation; SDK deadlines and response payloads stay intact.
An acknowledged text intent settles through its captured portable account session
even when its old view generation has gone away. Account, scope and operation
identity are checked before resolving the canonical pending row. Old completion
does not invoke old view callbacks; matching submitted drafts are cleared while
newer account drafts are preserved. The queued settlement captures the account
owner independently of an archive window, so account switching can destroy that
window without losing the original text acknowledgement. The native archive-send
case covers that destruction while preserving the primary composer's draft.
Adding an already live inactive identity is rejected without replacing its
accepted provider; any newly issued duplicate credential is explicitly ended.
The recovery write-failure fixture first closes only the inactive owned TCP
connection while preserving its server authorization and encrypted catalogue,
then tests replacing that disconnected remembered credential. This transport-loss
setup is fixture-only; the subsequent native authentication, failed catalogue
write, selective logout and durable authorization checks remain real workflows. Fixture-only setup supplies one private Alice peer.
Acceptance requires current binaries and evidence from both working tree and
isolated index; this document records implementation boundaries, not a passing
test claim before those runs complete.

All saved accounts are not yet prewarmed after process restart: only the active
saved account is initially restored. Aggregate badges, inactive OS notifications,
calls, presence/profile auxiliary routing, and background upload/download jobs
remain follow-up work. Scheduled/forward/file composer continuation and complete
multi-account visual parity are also outside this ordinary text/runtime node.
Android/iOS and Wallet remain stages three and four.

### Saved inactive account startup recovery (TASK-156)

After the selected saved account is accepted, the desktop restores other saved
credentials through one bounded serial QtCore recovery owner. Recovery uses the
real service resume/sync/draft APIs and an independently scoped protected cache;
it does not create new login tokens or change the selected account. Foreground
selection prioritizes or joins an existing recovery, then uses retained activation.
Local lock cancels pending recovery and clears queued credentials; abandoned saved
sessions disconnect without revoking their service credentials. Unlock retries
eligible accounts; explicit selection retries a failed background attempt.

Initial selected-credential failure fallback, aggregate unread badges/notifications,
incoming-call presentation and full-page visual acceptance remain separate pending
work. This feature does not establish complete multiaccount or desktop parity.
Real Windows Qt/SDK/Python SQLite restart, inactive incoming delivery, cache and
credential lifecycle workflows must pass separately for the working tree and
the full-index candidate before this node can be accepted.

### Initial saved recovery and latest foreground activation (TASK-157)

Initial startup uses the same serial saved-session owner as background recovery
and later selection. Repeated requests join one resume. Authoritative invalidation
forgets only that credential and tries another saved account before showing sign-in;
all invalid credentials return to sign-in. Transient errors retain credentials.
An initial target retired during fresh validation schedules guarded continuation
after its catalogue removal. Lock, current-row cancel, new login and primary
authentication invalidate the prior foreground intent.

The latest retained activation waits for canceled validation workers and pending
account drafts to drain. Fresh profile/sync/draft validation is retained; the earlier
full bootstrap is recorded separately rather than replaying a stale snapshot over
buffered messages. Strict pending-ID/owner/migration/no-resend checks remain.
Aggregate account badges/notifications/calls, remaining global functional and
visual acceptance, service/provider completeness, mobile3 and Wallet4 remain open.

### Aggregate account unread badges (TASK-158)

Tray and total title counts derive from the active canonical view plus other valid
retained account sessions, excluding the current provider from the inactive loop.
An archive window delegates to its root; the shared account model is never counted
twice. Existing unread-message/chat and muted-counter preferences and native icon
rendering remain in use. Background pushes, recovery and retirement refresh titles
and tray without switching accounts or changing selected read state.

The Python service remains authoritative for unread/read and persistence. This
feature reuses existing message/read/sync APIs; it adds no endpoint or durable
client counter. Inactive OS notifications/calls, marked-unread functionality,
remaining full-page desktop/service/provider acceptance, mobile3 and Wallet4 remain
separate work. Actual/index native delivery/read/removal/restart and durable tests
must pass before accepting this node.

### Authoritative conversation unread state (TASK-159)

Other-device reads and read acknowledgements use optional actor-private unread
state computed by Python from durable conversation data. Shared Core validates
recipient/peer/types and maintains a separate persisted unread watermark, keeping
general missed-change cursors independent. Ordinary delivered batches now advance
the existing durable conversation sequence, rolling back with their messages on
save failure. Desktop and Archive consume typed read state after existing owner
guards so an older acknowledgement cannot erase newer unread messages.

See [the shared contract](../development/conversation-unread-state.md) for wire,
cache and legacy-provider boundaries. Actual native inactive reads and delayed
read/new-message replies, portable SDK/Core and TCP/SQLite tests, plus independent
actual/index full regression remain the acceptance gate. OS notifications/calls,
other desktop functionality/full-page UI and service/provider completeness,
native mobile3 and Wallet4 remain open.

## Visible-history read ownership

Each retained AccountRuntime owns a Qt-free ReadAcknowledgementQueue and a Qt
worker/timer adapter. Main and Archive submit only actual visible ordinary
history targets. AccountSession validates scope and authoritative unread state
before settlement. Switching accounts does not transfer pending reads; retiring
an account invalidates its callbacks. Repeated paints do not bypass backoff.
Service persistence, not local selected-row suppression, establishes a read.

Stale-context integration fixtures must isolate deliberately invalid UI scopes
from the retained account graph. Keep the original view in the scope guard,
mutate a detached copy, then move the original view back. Restoring a deep copy
changes graph identity and can invalidate the retained runtime for later tests.
The workflow checks the restored runtime and shared conversation graph.

## Durable heartbeat failure

Presence refresh keeps the previous session timestamp until its existing save
succeeds. The shared persistence guard covers the mutation, save and failure
rollback so another whole-state snapshot cannot persist a failed refresh.
Unknown sessions remain a no-op, and cache/online-transition publication follows
successful persistence outside the guard. This preserves callback lock ordering;
it does not introduce isolation for every volatile presence read.

Run `python scripts/validate_presence_transactions.py` for actual local TCP actor
checks, JSON/SQLite reload, failed-save/retry and concurrent-snapshot cases.
Save failures and cache transport are controlled fixtures. Existing heartbeat,
presence privacy/push/cache, session and SQLite regressions remain required.
No UI or protocol changes require a new render for this service-only correction.

This fixes failed timestamp rollback. It does not establish a repair for the
separately observed slow SQLite transaction commits and three-second desktop
response timeouts. Preserve the failed overall runs and the original intermittent
native exit evidence; run the unchanged desktop/service overall regression on
the current service before claiming complete integration acceptance.


## Password authentication and concurrent snapshots

Password login and registration keep their staged account, device and session
changes inside the existing persistence guard through save or failure rollback.
The credential-domain lock is acquired first. Existing password, required factor,
device ownership and registration checks still precede admission. Session-cache
publication follows successful durable persistence outside the state guard.
This does not introduce isolation for every volatile read or another transaction
framework, and does not change device metadata, trust or public protocol fields.

Run `python scripts/validate_auth_failure_transaction.py --evidence-dir <fresh-path>`.
The original four factor/issuer/legacy cases remain. Sixteen additional owned TCP
cases cover JSON and SQLite, new/active/revoked devices and email registration,
with serial and concurrent saves. A pre-write failure and event barrier are
explicit fixtures; the unrelated thread calls the original whole-state save.
Failed authentication must leave runtime, durable auth collections and optional
cache unchanged. The same request then retries successfully, restores a valid
session through a newly opened service listener, and preserves revoked old
credentials and existing device trust/metadata. Registration reuses its delivered
email code after the failed save and consumes it only after success.

Email delivery uses an owned outbox and the optional cache uses FakeRedis in this
validator. Reopened listeners run in the same process; independent processes and
physical PostgreSQL have separate acceptance evidence. No client presentation
changed. A passing focused check does not replace the current Core/desktop overall
regressions, external delivery, platform/system/install or first-two-stage gates.


## Verified email changes and password reset snapshots

Verified-email password reset and email-address update also hold the existing
persistence guard through their staged mutation, save and failure rollback.
Credential-domain locking and existing admission checks retain their order;
password hashing precedes the protected reset snapshot. The application still
owns account-scoped email confirmation and publishes reset revocation/cache/
connection callbacks only after the service returns durable success.

The existing auth transaction validator additionally records eight reset/update
cases in `email-verification.json`: JSON/SQLite, serial/concurrent saves and both
operations. Existing factor4 and login/register16 receipts/assertions remain.
Failed reset keeps the old password, sessions, optional cache and connection
registry, with no session-ended event. Failed update keeps the old address. The
same delivered code retries, becomes single-use after success, and the existing
reset callbacks or owner-only address update then take effect. Another account's
session remains usable; authoritative reopen checks old/new password/address and
the appropriate old-session state. Device identity, trust and metadata stay intact.

Outboxes, an owned factor/cache clock, FakeRedis and pre-write failure/barrier are
explicit test controls. Reopened listeners here share the validation process;
physical PostgreSQL and distinct Python processes need their own evidence. These
guards do not create general isolation for every volatile read, new protocol or
new transaction/cache framework. Full native/Core/current-service regressions,
platform/system/install and first-two-stage acceptance remain separate.


## Desktop authenticator instructions

Secondary account sign-in and the verified-email reset/update form use the
existing primary-login wording for `two_fa_required` and `invalid_two_fa_code`.
A small desktop-only presentation helper maps those two machine codes and returns
the caller's original fallback for every other error. It does not change backend
messages, required factors, error codes, Core interfaces or account authority.
Primary login and the dedicated phone controller retain their existing behavior.

The original secondary native two-factor scenario verifies the missing-factor
code, visible human instruction, actual invalid-factor rejection and unchanged
active account, then completes with the correct code. It captures the original
rejected-factor frame. Existing real full-workflow email reset/update steps also
assert their required-factor labels and capture the native forms without adding
RPCs or changing deadlines. These are real local service paths with explicitly
owned outbox/factor inputs, not simulated authentication success.

Run existing secondary and phone validators in light/dark, plus original full
desktop workflows/recovery on each current source context/platform. Preserve raw
email child PNGs before the original validator's temporary cleanup using the
owned evidence wrapper; byte-copying a frame is not new rendering or independent
verification. Changes to Main/controller/tests require true current Qt6.11.3
compilation in separate outputs. Unchanged Python/Core service/storage/process
evidence must be labelled as carried, while full stage/system/install/platform
acceptance remains separate.


## Verified-email action geometry

The password-reset/address-update form gives its two native box actions the
existing source34px height. Their14px semibold font,7px text origin, widths,
palette, text and default-button behavior stay unchanged. The shared button
class and other dialogs are unaffected. Send/Resend, required-factor retry and
successful reset/update still use the existing service requests and owner guards.

The original real email smoke checks both actions' source height/font and actual
font metrics before its existing required-factor captures. It retains every
original request, assertion and deadline. Capture the two raw forms in explicit
light/dark child settings before temporary cleanup and inspect complete action
glyphs; do not shrink text, crop away clipping or call a source check pixel parity.
Main changes require true current Qt6.11.3 Windows/nativeLinux builds into separate
outputs and current actual/candidate original complete workflows. Unchanged
Python/Core evidence is carried explicitly, and fullpage/platform/system/install
and first-two-stage acceptance remain separate.
