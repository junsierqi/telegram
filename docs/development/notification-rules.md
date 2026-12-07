# Authoritative desktop notification rules

Account notification and preview flags are part of the versioned rules returned
by the service. Changing either flag through account settings advances the rules
revision once in the existing locked save transaction. Categories, exceptions
and category mutes are retained. No-op and unrelated saves retain the revision;
failed persistence restores the previous account data and revision.

The Qt-free transport uses one decoder for RPC notification rules and typed
`notification_rules_changed` events. Events must match the authenticated session
and user and contain the full account flags and categories. Invalid ownership,
shape or permission values cannot update the desktop snapshot. Older RPC
snapshots cannot replace a newer pushed revision.

Desktop message notifications wait while initial project-service policy is
unknown. Waiting does not mark a newly arrived message as handled. A successful
policy load processes it once if allowed, or suppresses it under the account,
category, peer, silent-message, read and foreground checks. Preview-provider
behavior is unchanged. Requests are coalesced for each provider/account
generation; a failed unknown-policy load retries with a one-second cooldown.
Callbacks and retry timers from an old account cannot update a new account.

Device-local master/category/peer volumes remain separate; see
`notification-sound.md` for their account/server isolation and playback precedence.
Custom-tone implementation and its separate acceptance are described in
`notification-tones.md`. Reaction/poll notification completeness is not implied
by policy synchronization.

Run `scripts/validate_notification_rules.py` for real TCP JSON/SQLite policy,
version, no-op, rollback and reload checks. Pass `--binary` naming the Qt-free
`notification_rules_test` executable for actual SDK typed-push and conflict
checks; the executable also runs malformed-event and ownership checks.

`scripts/validate_desktop_notification_rules.py` drives an actual Qt client with
owned accounts and explicitly muted audio output. It withholds real policy RPC
responses and observes both actual message receipt and queued UI completion.
Cases cover enabled initial policy without dropping a pending notification,
failed initial policy/retry with notifications disabled, and late responses in
both directions after real account preference updates. This verifies playback
requests and policy ordering; physical speaker audibility is separate acceptance.

## Category and conversation Default / No sound

`category_sounds` contains private/groups/channels default sound flags. The
optional update field `category_sound_enabled` changes a category through the
existing revision/rollback transaction. Missing data or old responses default
to enabled. Malformed supplied values are rejected. Account-level notification
or device master sound suppression remains separate.

Peer exceptions append `inherit_sound` without changing the existing boolean
`sound_enabled` field. Old stored rows and old requests retain explicit sound
behavior (`inherit_sound=false`). New untouched desktop exceptions inherit the
category; editing mute/preview alone preserves that relationship. Reads resolve
the effective `sound_enabled` value while retaining the inheritance marker.
An explicit peer Default or No sound overrides the category's sound flag.

Actual category and header sound actions use the service. Tone-dialog drafts
commit on Save; errors retain the dialog for retry. Valid completed saves update
the account cache even after the initiating dialog closes. Closed/stale UI
callbacks cannot alter a new view; a covered successful dialog waits until its
own card is active before closing. Unscoped legacy local/preview preferences are
not silently interpreted as authenticated cloud data.

`validate_desktop_notification_tones.py` covers native controls and real incoming
messages with owned SQLite/TCP accounts, muted audio, failed-save and held-response
fixtures. The service/SDK regression covers category defaults, inherited and
explicit overrides, no-op/version conflicts, rollback/no fanout, old stored rows
and reload. Local push-queue sound descriptors are fixture evidence; external
FCM/APNs delivery and physical speakers remain separate acceptance. Device-local
category/peer volume is described in `notification-sound.md`. Custom-tone APIs,
ownership, optional rule IDs and desktop acceptance are tracked in
`notification-tones.md`. That local feature milestone passes its native and
overall regressions; reaction/poll notification preferences and delivery remain
separate required work.

## Target-scoped chat-list mute controls

The chat-list and header menus share `populate_peer_mute_menu`. The header keeps
its selected-peer predicate; Main and independent Archive rows capture their
clicked peer, provider, generation, authenticated actor and account scope.
Opening or changing a row's mute controls does not select or read that row.
The helper adds its window/lock lifetime checks before executing caller predicates.
Self peers omit the action. Expired positive deadlines are unmuted; accepted
negative legacy values remain indefinite rather than becoming an enabled submenu.

Unmuted rows expose Select tone, Enable/Disable sound, remembered durations,
the existing duration picker and the attention-colored permanent mute action.
Muted rows expose Unmute with a remaining-time suffix for finite durations.
Sound and tone still use private revisioned notification rules; mute durations
still use the typed conversation-preference API. Their meanings stay separate.
Production writes never fall back to preview QSettings. Unsupported sound
adapters disable those controls. The existing retained account/session settlement
continues to handle accepted asynchronous preference state.

`validate_desktop_account_runtime.py` cases `mute-controls`, `mute-failure`,
`mute-archive` and `mute-legacy` drive actual Windows-owned menus, radio/buttons,
keyboard duration choice, remembered duration, permanent mute/unmute and real
SQLite reload. The failure fixture refuses one actual durable save, then verifies
rollback and healthy retry; it does not fabricate a successful/error response.
Existing preference cases use the same real nested menu. General draft, private
history/read, credential and unrelated-account invariants remain enabled.
Account-runtime smoke output uses the existing muted-output player mode; actual
QtMultimedia playback and full native-audio overall requirements remain intact.
Physical audibility is separate acceptance.

Exact add-folder/silent masks are preserved at three scales in the established
application controls overlay. `controls/chat_menus.json` records pinned source
paths/hashes; the older native resource archive is unchanged. Folder membership
uses the active check palette and source44px text reserve. Whole-page folder-tab
layout/contrast/overflow and remaining conditional actions/windows are still open.

Inherited category and notification-exception mute state use the shared pure
Core projection and coherent existing service operations described below.
The earlier owned JSON/SQLite probes are retained as before-change evidence,
rather than evidence that a new endpoint is required. Whole desktop/service
acceptance remains separate from this explicit-API integration node.
The permanent action preserves its displayed intent when accepted state changes
between paint and click; its owned native timing fixture holds only the menu's
label refresh around an actual typed SDK/service preference update.

## Atomic explicit mute publication

Explicit mute writes acquire conversation preferences, account settings and
persistence in that order, before staging state. This matches the existing
call-history mutation order. The TCP handler retains its outer preference
guard when capturing preference versions. Notification delivery
policy reads already hold the account settings lock; they observe the committed
mute or the restored value after a failed save, never an uncommitted unmute.

`validate_notification_mute_publication.py` exercises direct service and real
TCP writers against actual policy readers for successful and refused saves in
JSON and SQLite. A separate contention check verifies a writer waiting for
preferences leaves account settings available, preventing an inverted order.
A fixture pauses the real durable save and observes a failed
nonblocking acquisition of the actual policy lock, then releases both workers
and checks policy, private preference version, no-op behavior and cold reload.
The refusal and timing barrier are fixtures; external notification delivery is
not asserted. Inherited category/exception projection and coherent cross-API
mute intent remain the next required feature work.


## Effective peer mute through existing service APIs

`client_core` provides `notifications/notification_policy` without Qt or platform
UI. It combines category defaults, peer exceptions and active legacy scalar
mutes, preserving unknown metadata and negative indefinite values. An explicit
peer unmute overrides category mute; an expired explicit peer deadline remains
unmuted, matching pinned `NotifySettings::isMuted` precedence. Account-wide
notification delivery stays separate from a peer's mute status.

The existing mute and notification-rule APIs settle logical rule changes,
affected scalar preferences and their independent versions in one Python save.
Failures restore every staged domain before releasing the existing preference,
account-settings and persistence locks. Already-enabled mute0 stays a no-op;
unmuting an inherited category creates a peer override without inventing a scalar
version change. Sound, tone and preview settings survive peer mute writes.
Accepted changes publish private rules/preferences after commit; no-op and failed
explicit/rule operations do not publish accepted updates. Active legacy scalar
rows are projected without rewriting their numeric values during reads.
A sound/tone/preview save may carry an unchanged existing deadline, including
an expired or older long deadline; this does not permit a new out-of-range
rule deadline. Unchanged mute fields do not recreate expired scalar entries
or advance their preference version during unrelated rule saves.

Desktop Main/Archive/header menus, list mute indicators, folder filters, channel
mute controls, profile toggle and category exception status use this projection.
Lists request missing policy without requiring a menu to be opened. Unknown
project mute controls stay disabled. Finite category/peer changes reschedule the
existing expiry timer. Matching Archive windows use the account owner's accepted
rules; accepted data settlement is independent of the initiating dialog lifetime,
while presentation callbacks retain their source/account/generation guards.

`validate_notification_mute.py` exercises real owned TCP JSON/SQLite dual-API
intent, inherited defaults, explicit expiry, no-op, private events, refused saves
and cold reload. `notification_policy_test` checks the pure contract and the
portable notification-rules SDK regression checks the same existing operations
and typed private pushes. Native retained-account case `mute-inherited` uses real
Main mute controls, the category exception editor and reset confirmation, then
the existing sound/duration/cold flow. Case `mute-archive-closed` holds an actual
committed sound-rule reply, destroys only its owned Archive source, then verifies
the passive Root account cache accepted the result before reopening Archive.
The local QA loop explicitly dispatches DeferredDelete for its owned source
window, and the TCP observer rejects a policy refetch that could mask settlement.
Existing failure/Archive/legacy/expiry and
full required-native-audio regressions remain required, with affected light/dark
frames inspected before acceptance.

This node covers explicit mute and notification-rule intent. Automatic archive
mute now stages canonical rule intent/revision in its existing message/membership
save and publishes the committed private snapshot; see the automatic-writer
contract below. The original stale sound-only overwrite is retained as a real
JSON/SQLite counterexample. This is not whole mute acceptance: multi-account tray
classification still needs policy for inactive accounts, beyond the active
desktop-owner cache, and automatic archive/unarchive conditions need the remaining
feature review.
Remaining conditional menus/windows/full-page layout, general provider/server
completion, native mobile stage3 and Wallet stage4 remain authorized work.

## Automatic archive mute transaction

Automatic first-message and group/channel-invitation mute uses the same canonical
peer intent as explicit APIs. `NotificationRulesService` prepares account data
under the existing Archive guards before the scalar is staged. The message or
membership caller still owns the single durable save. Archive snapshots the
previous account along with archive/scalar/preference versions and restores every
staged domain if save or revision bounds reject the operation. Existing sound,
custom tone and preview settings survive the automatic mute. Already indefinite
legacy scalars retain their negative value; unchanged projected policy does not
invent a rule revision or event.

After the caller save succeeds, Archive captures immutable owner rule snapshots,
releases its guards and invokes its optional domain callback into existing private
fanout. Only that account's sessions receive the existing rules-changed event.
Post-commit publication failure is logged and cannot roll back already committed
message/membership data. Connection writer failure remains best effort; reconnect
and explicit rule retrieval read the durable revision. A stale exception editor
must receive the existing revision conflict instead of clearing automatic mute.

`scripts/validate_automatic_notification_mute.py` exercises actual owned TCP with
JSON and SQLite, real custom-tone upload, two devices/private events, stale and
fresh saves, first messages, group/channel invitations, contacts, logical no-op,
legacy values, overflow, failed message/invitation saves and retry, cold reload.
Its held-save refusal/success fixture observes the actual account lock excluding
a direct production policy reader until rollback/commit; an RPC reader can block
earlier at authentication and is not used as a false timing marker. A separate
callback refusal verifies committed data survives publication failure.

This service repair changes no protocol, Core or Qt source. Existing typed SDK
and Qt6.11.3 integration must run against the current service; unchanged binaries
are identified explicitly. Current Qt/Windows exit failures remain unpassed,
including any later overall email steps skipped by that failure. Hosted CI,
PostgreSQL/device/physical audio, whole-page desktop/provider completion, native
mobile3 and Wallet4 remain separate acceptance.

## Retained account notification policy

Accepted notification rules now belong to the portable `AccountSession`, scoped
to its provider identity, canonical store and monotonic rules revision. Private
typed pushes update inactive accounts; failed, foreign, stale and retired results
cannot replace accepted metadata. The cache grants no operation authority.
`valid()` still requires a connected accepted provider. Last known read-only
metadata remains usable only while the provider retains the accepted identity.

Desktop request ownership stays in `AccountRuntime`, outside replaceable view
state. Initial Root requests transfer into the adopted account without another
in-flight fetch. Accepted account data survives source-page closure or account
switching; widget and generation guards still control presentation callbacks.
Cold saved-account recovery loads notification rules before that account is
visited. The existing effective peer policy now feeds tray, title and independent
Archive unread counts, including category defaults, explicit overrides and local
deadline expiry. Unknown project policy conservatively excludes attention;
account delivery enablement remains separate from peer mute state.

Validation covers actual SDK/TCP/SQLite private events and actual Qt Root badge
state, background actors, explicit unmute, timed category expiry and cold recovery.
Captured stale responses and foreign envelopes are negative fixtures, not server
authority. Native shell overlays, DPI, live mail and physical audio acceptance
remain separate. This change does not complete the full desktop/service matrix,
inactive OS notification/call presentation, mobile stage three or Wallet stage four.

The current feature check passed both Qt and disabled-Qt builds, eighteen pure/SDK
commands, six affected service drivers, the actual Windows light/dark retained
badge scenarios and initial-load refusal/retry, and the full130/130 desktop/service
workflow suite with native audio required and normal exits. The existing retained
account scenarios also cover provider/draft/cache isolation, cold recovery,
Archive closure, inactive revocation and notification freshness.

One inherited-category scenario completed its assertions but exceeded its original
120-second exit deadline. Its independent diagnostic rerun completed both normal
execution and cold recovery before stack capture was needed. Preserve the initial
failure: this is an unresolved intermittent exit issue, not an external dependency
or a defect proved fixed by retrying. Further exit diagnosis must target only a
harness-created child, preserve production deadlines and keep the user's preview
running. Native Root state checks do not prove Windows shell icon rendering.
