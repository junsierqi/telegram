# Structured call messages

The portable `client_core` recognizes optional `call_action` metadata on message responses, synchronized messages, live deliveries and cached messages. It does not infer an action from ordinary message text. Missing, null or malformed metadata leaves the ordinary message usable without a call action. Deletion removes the metadata and stale deliveries cannot restore a tombstoned action. Account changes clear the store as before.

## Data contract

`call_action` contains `call_id`, `kind` (`audio` or `video`), terminal `outcome` (`ended`, `declined`, `canceled` or `missed`) and integer `duration_ms`. Identifiers contain 1-128 ASCII letters, digits, underscores or hyphens. Duration is nonnegative and at most 9007199254740991, the largest exactly representable integer in the JSON decoder's double representation. Only `ended` may have nonzero duration. These are our service contract choices, not claims about Telegram's closed backend.

Durable call-history records and list responses append `conversation_id`, `message_id` and `message_version`. A real message receives the conversation's actual change version when it is created. A grouped desktop row uses that version to choose its newest actual message inside the same conversation; it never orders opaque message/call identifiers lexically to infer message creation. Existing records default to empty links and version zero. They remain readable without fabricating old messages.

## Transaction and visibility

A terminal one-to-one call and its linked message are saved together. The message records the server's terminal timestamp, with a neutral Voice call/Video call text fallback for older clients. New renderers use validated structured metadata for directional titles and interactions. No ordinary-send payload can create a trusted call action.

Call signaling owns `calls_lock` before entering the chat history transaction. The transaction acquires chat membership, delivery, account settings and persistence locks in that order. Chat mutations do not acquire the signaling lock. Save failure restores the message list, change sequence/log, history row, reopened history and archive preferences; the runtime call remains active and no successful call-message delivery is emitted. Existing terminal API retries retain `call_already_terminal`; the transaction writer itself does not duplicate an already committed matching result.

Calls private deletion adds the message to the actor's durable private history view. Shared deletion tombstones the linked message. Both sides save and roll back with the history mutation and receipt. Account-scoped deletion pushes also reach the initiating session so its chat cache updates before a possibly lost acknowledgement. Call-history receipts keep their existing bounded, account-owned retry behavior.

Linked Calls deletion emits one `message_deleted` push per recipient and
conversation. The payload preserves `message_id` for the first target and the
existing singular fields, and appends `message_ids` for the complete selection.
Ordinary singular deletion payloads are unchanged. The shared store validates
the entire nonempty, unique batch (at most 10000 bounded identifiers, with its
primary ID included) before changing anything. It visits loaded messages once,
records tombstones for unloaded targets, and preserves these through cache and
stale deliveries. Missing batch metadata retains the singular path; malformed
batch metadata is ignored atomically.

The original real TCP/SQLite 3000-call experiment committed deletion but
triggered the default outbound queue's failure/abort before the active origin
received its acknowledgement. Coalescing fixes this without changing queue
limits, dropping notifications, shrinking the supported selection or extending
timeouts. The persistent validator covers private then shared deletion across
the origin, another session and the peer, failed-save rollback, replay without
another save, unrelated-message preservation and reload. The core test also
covers malformed/oversized batches, the 10000-ID limit, unloaded targets and
cache/stale-message safety.

Chat deletion, history clear and automatic expiry are reflected in the Calls list and account export by checking the real linked message and private history view. The call-history section of account export acquires the call and persistence locks before checking linked-message visibility. Batch deletion, legacy single deletion, history clear and expiry keep their call-affecting changes under the persistence guard, so a concurrent export cannot expose a mutation that later rolls back. This is a guarantee for that section, not a claim that all sections of account export form one global snapshot. The underlying row need not be destructively removed to hide its expired or privately deleted message. Call messages cannot be edited, forwarded, pinned or reacted to. Participants can revoke a genuinely linked call message for both sides, matching the existing Calls deletion right; this does not grant that right over ordinary incoming messages.

Call-history listing, export and Calls deletion reuse an operation-local message
index while holding their existing transaction/read locks. A conversation's
messages are indexed once per operation; no index survives a request or bypasses
participant, metadata or private-visibility checks. The 1000-record counted-list
fixture originally observed 500500 message visits for a 100-entry page; the
fixed path visits 1000. This is deterministic algorithmic evidence, not a
network-latency or large-production-deployment benchmark. Private/shared delete
and subsequent reads independently verify that visibility cannot become stale.

An unchanged1000-record deletion regression later found4000 visits instead of its
2000 limit. The extra2000 came from deriving unread state while publishing an
event with no receiving sessions, rather than the operation-local call index.
Fanout now waits until a session survives origin/device/duplicate filters before
loading that user's unread snapshot, and still loads it once for all eligible
devices. The same calculation, membership-error fallback and event fields remain
for real receivers. No unread cache or increased scan limit is introduced. Keep
the original full call-message driver, actual SDK, active-device/private/shared
deletion and current desktop call/navigation regressions as acceptance evidence.
This fixture counts algorithmic work; it is not a production latency benchmark.

## Desktop presentation

The reference is Telegram Desktop 7.4.4 at bf4f714036f21c750d535dab199c811b3f9bfdd4:

- `history/view/media/history_view_call.cpp` uses custom info layout, minimum 240x56, a title at (16,9), status at y29 and the original 36x36 icon positioned 12px from the right and 10px from the top. Its 16x16 direction arrow starts at (15,30).
- `ui/chat/chat.style`, `ui/chat/chat_style.cpp`, `lib_ui/ui/colors.palette` and English language strings determine the measurements, colors, directional terminal labels and duration text. The default missed-arrow fallback is #dd5b4a when the imported theme does not resolve the conditional palette alias.
- `calls/calls_box_controller.cpp` opens the newest actual message in a grouped row. Row and Show in Chat use the account/provider/route-fenced message navigator. Legacy unlinked rows retain the peer-chat fallback.
- A call card preserves its audio/video kind when redialing. The right-hand Calls list action remains voice-only. Reply/Copy Text/Delete/Select remain available; unsupported call mutations are hidden and rejected by the service.

Source geometry and actual Qt interaction checks do not establish full-application pixel parity. Native camera/screen/device and official-provider behavior have separate acceptance boundaries.

## Validation

`call_message_test` without arguments covers production decoding and the shared store's sync, history pages, message results, push, cache compatibility, malformed metadata, tombstones and account scope. It has no Qt dependency. An optional loopback port exercises controlled response metadata through actual SDK decoders (fixture-only). A port followed by `service` exercises the real call/history/message/deletion service path.

`python scripts/validate_call_messages.py --binary <call_message_test>` covers owned TCP with SQLite and JSON, failed save (including new direct-conversation creation), one committed result, participant visibility, unsupported mutations, forgery, private/shared deletion in both directions, history clear, expiry, concurrent history/sync reads waiting for rollback, authenticated export waiting for failed batch/single/clear/expiry mutations, and reload. Separate owned PostgreSQL runs reuse the same cases. A run without the binary explicitly leaves the C++ SDK unverified.

`python scripts/validate_desktop_call_messages.py --binary <app_desktop> --qt-bin <Qt bin> --evidence-dir <owned output>` uses real service-generated messages and actual Qt controls. It covers terminal card titles, geometry, selection, menu restrictions, ordinary-text separation, same-time grouped row/context navigation, video-card redial, linked Calls failed-save/lost-ACK retry and shared incoming-call deletion. `--theme dark` runs the dark variant; the native test checks the actual active theme. Settings/data are temporary; retained evidence contains public fixture-derived screenshots/hashes, not account settings or bearer credentials. These validators are persistent product tests.

The call-message feature passed independent working-tree and complete-index candidate builds and real Qt 6.11.3 light/dark interactions, including linked Calls failed-save/lost-ACK retry and shared incoming-call deletion. Each final binary also passed all 130 overall desktop/service workflows. SQLite/JSON and owned PostgreSQL integration, the 3000-record notification regression, strict Qt-free core/store tests and four host mobile bridge lifetime scenarios passed. This accepts the feature milestone; the unresolved intermittent observations below remain open. Hosted CI, native mobile devices, remaining desktop/service features and whole-application visual acceptance are separate.

### Unresolved overall-regression observations

The first working-tree ordinary deletion smoke in this integration failed at
`Unchecked outgoing revoke failed`. Its original output remains in
`artifacts/call-message-integration-worktree-original-delete-failure.log`.
A subsequent owned server-side diagnostic run of the same executable passed all
eight deletion requests, including the intentional failed-save and dropped-ACK
cases; the ordinary private deletion completed in 29 ms in that run. The original
unmodified validator also passed on rerun. These passes do not establish the
cause or a fix for the initial failure.

The first working-tree overall workflow then reproduced the existing
`Business Hours opened without its live schedule or time zones` failure. The
client diagnostic recorded a missing timezone response after its unchanged
3000 ms RPC deadline. The original output remains in
`artifacts/call-message-integration-worktree-original-workflows-failure.log`. Subsequent
server dispatch/write diagnostics are separate evidence; a passing diagnostic
run cannot close this intermittent issue. Whole-application acceptance remains
open pending investigation, alongside the previously documented integration
issues. No enlarged deadline or suppressed assertion is used as a fix.


### No-receiver unread work: local verification

The unchanged counted-call fixture now records2000 visits for1000 messages at
the original2000 limit; a separate read-only HEAD comparison still records4000.
The complete original call-message driver passes, including real3000-call TCP
batching, private/shared deletion, rollback/receipt replay/export/reload and the
actually built Qt-free call SDK. All14 affected service drivers and four actual
Qt/NoQt notification/account SDK drivers pass against the current service.

Actual Qt call-card/menu/navigation/redial/deletion workflows pass in both themes
with normal exits; these owned offscreen Widgets checks do not establish physical
Windows/display/device or whole-page pixel acceptance. Current captures were
inspected. The full required-native-audio desktop/service driver also passes
130/130 with normal exits, including later email registration, password recovery
and verified-address change through its owned delivery fixture. Physical mail/
speaker delivery is separate. Earlier intermittent Qt6.11.3/device exit failures
remain retained; this passing run neither diagnoses nor claims to repair them.

This verifies the bounded fanout work removal. Remaining desktop menus/windows/
full-page/provider review, inactive-account tray classification, complete Python
service acceptance, native Android/iOS stage3 and Wallet stage4 remain open.
