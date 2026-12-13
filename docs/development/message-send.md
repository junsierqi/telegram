# Reliable text-send operations

The project text routes `message_send` and `message_send_formatted` accept an
optional `request_id`. Omission or an empty string keeps the existing send API:
each call represents a new message, including intentional identical text.

A nonempty key is 1–128 ASCII letters, digits, dots, underscores or hyphens and
starts with a letter or digit. It belongs to the authenticated sender, never to
an actor named by untrusted payload data. Clients must create a new key for a new
intent and retain the same key across uncertain delivery and restarts.

Keyed acknowledgements retain the existing message fields and add `request_id`
and `replayed`. The first commit returns `replayed: false`; a matching replay
returns the same authoritative message identity with `replayed: true`. Legacy
acknowledgement and push payloads retain their existing shape.

The receipt binds conversation, exact text, reply, silent flag, original requested
schedule, normalized formatting and the original text draft-clear policy. Changing
any of these while reusing a key
returns `invalid_input_payload` with an explanatory message. A different account
has its own key namespace. Keys do not grant access to a conversation or message.

Python commits a receipt and its message in the same persistence transaction.
Receipts use normalized owner/key rows in SQLite and PostgreSQL and an explicit
list in JSON snapshots. PostgreSQL schema version 34 adds the table. A failed
save removes both staged objects before another snapshot can publish them.
Concurrent requests within the authoritative service serialize through the
existing delivery lock; supported deployment uses one authoritative writable
service process per state store. This is not a multi-writer database guarantee.

A replay checks current participant and message visibility. It returns current
edited content, without repeating fanout, scheduled notifications, business
responses or draft clearing. Deleted, expired, hidden or unavailable messages
cannot be recreated by replay. Receipts and immutable message linkage survive
history removals; retained receipt IDs also reserve numeric message IDs after
restart. Deleting the owner removes that owner's receipts with the existing
account-removal transaction.

The persisted message/receipt pair does not guarantee exactly-once external
notifications. If a process stops after commit but before fanout, clients recover
the authoritative message through synchronization. Raw retries must not be
implemented as a new message ID or inferred from text equality.

`validate_message_send_idempotency.py` exercises owned real TCP, actual service
process replacement and JSON/SQLite storage. Fault injection and storage/race
fixtures are labelled explicitly. PostgreSQL live validation requires a disposable
test DSN; without one it remains a source-only boundary, not a runtime pass.

This backend contract is a dependency of the desktop reliable-send feature.
The Qt-free shared backend exposes optional `send_text_once(conversation_id,
text, request_id, options, formatting)`. Unsupported providers return an explicit
error and never fall back to an unkeyed send. Existing text and attachment APIs
retain their behavior. `ControlPlaneClient` validates operation keys and options
before transmission and accepts delivery only when the acknowledgement binds the
same key, authenticated sender and conversation, a nonempty message ID and a
boolean `replayed` value. Current edited content can differ from the original
intent on replay. `MessageResult` appends `request_id` and `replayed` metadata.

`validate_text_send_sdk.py` drives the actual Qt-free executable through owned
TCP/SQLite and a real service process restart. Deliberately corrupted ACKs are
separate fixtures. Transport tests alone do not accept desktop or durable Core flows.

The portable store creates a new 128-bit random `send_request_id` for each new
text intent, retaining text, reply, formatting, silent flag, original schedule and
draft-clear policy.
`pending_text_send` returns a copy of that intent; `retry_pending_text_send` moves
only a failed owned text entry back to pending. Repeated retry clicks cannot
start another request while it is pending. Interrupted keyed cache entries load
as failed, retaining the same key; old unkeyed entries and attachments never
receive a guessed operation key. Enabled cache writes must succeed before the
desktop starts the operation. Explicitly disabled cache provides in-memory
recovery only.

Desktop regular, reply, scheduled and stashed text routes use this shared intent.
The failed-message menu offers explicit `Retry`; a fresh Send represents a new
intent. `Remove from Outbox` clears local tracking and does not undo a message
already committed by the service. Late keyed ACKs cannot recreate a removed
outbox or another account's model. Sync and scheduled-list replacement preserve
owned uncertain intents, and ACK resolution reconciles an already-synced server
row to one message ID.

`validate_text_outbox.py` exercises portable state boundaries and real client
and service process replacement after a deliberately dropped committed ACK on
JSON/SQLite. Its raw Core JSON cache is a fixture. The separate
`validate_desktop_text_outbox.py` uses real desktop controls, protected account
cache, executable/service restart and native Retry with SQLite; its screenshots
require inspection. Attachment upload retry and composite forward/comment
recovery remain separate required work, not accepted by text transport tests.

## Text cloud-draft policy

Both text routes accept `clear_draft`, a strict Boolean with default `true`.
Non-Boolean values fail protocol and direct service validation before effects.
Successful non-replayed `true` sends retain the existing conditional cloud clear;
`false` sends preserve the current cloud draft directly, including Reply target,
formatting and timestamp. Replays never repeat the draft effect. The false policy
is included in the receipt fingerprint; missing and explicit true retain the old
fingerprint bytes. Reusing a nonce with a changed policy conflicts.

An exact-user `account_features_response` advertises
`text_send_clear_draft_supported`. This is a protocol capability, not permission.
The desktop reuses its asynchronous features cache, bound to provider, generation,
user, service scope and authorization session. New independent text sends use false
only when preserving a distinct ordinary input under confirmed support. Unknown
support keeps the legacy true policy and its compensation. Consuming ordinary
submissions keep true; a consuming local association with false is rejected.

The original policy is stored before the send RPC. Optional protected-cache
`send_clear_draft:false` metadata belongs only to a keyed text intent; old caches
default to true and malformed or unkeyed false metadata fails atomically. Retry
retains the original nonce and Boolean rather than recomputing it from the current
window or server capabilities. The SDK rechecks support in its worker for false,
rejects missing/malformed/foreign support and user/session changes before the
message RPC, and never downgrades the original option to true.

A strict false ACK releases its matching preservation association without changing
ordinary input, local revision or dirty state, and without a compensating upload.
A clean false association does not block absence in a successful full cloud list;
ordinary dirty-input precedence remains. True keeps the legacy unresolved-absence
protection and new-dirty-version reassertion. This does not establish atomic
message-plus-draft writes or cross-device conflict/CAS behavior; the existing
post-commit draft-clear failure handling is unchanged.

An unsupported original false operation remains retryable and shows a native
explanation. Feedback is associated with its original nonce and withdrawn when
that operation succeeds or its error changes; a later unrelated toast is preserved.
Media APIs retain their existing reply/silent/schedule behavior. The text-only
`clear_draft` option must retain its true default at media boundaries; explicit
media intent uses the separate optional policy described below.

Verification includes 30 real TCP/JSON/SQLite service cases, 27 portable SDK checks
including actual authenticated user/session rebinding, and eight native client-cold
scenarios across both themes. Capability withdrawal/recovery uses explicit response
fixtures; the native service remains live. Existing protected Outbox separately
covers client/service process restart. Ten current frames were actually inspected,
64 regression commands passed, and the original overall 130/130 passed with required
native audio and the unchanged 300s application bound. These are bounded checks,
not all-peer/media, reference pixel, PostgreSQL live or complete-stage acceptance.

## Media cloud-draft policy

Configured attachment upload init accepts strict Boolean `options.clear_draft`.
Absence preserves the legacy cloud draft; false explicitly preserves it; true
captures the actor's original draft at init and conditionally clears that exact
record after a successful completion. Init, chunks, cancellation and failed
completion never clear it. A newer record, including an identical-text ABA save,
survives. Attachment commit and draft clear remain separate durable operations;
post-commit clear failures retain the existing text-send handling.

Portable `MessageSendOptions.media_clear_draft` represents these three states.
Text boundaries reject this field. Unsupported providers reject explicit media
intent before transport or progress. The SDK checks actor-scoped
`media_send_clear_draft_supported` before an explicit upload and fences the original
actor and authorization through completion. It rejects an acknowledgement with a
different peer, sender, filename, size, or missing message/attachment identity.
There is no policy downgrade or automatic resend after an uncertain outcome.

The desktop accepts capability only for the exact provider, generation, actor,
service scope and authorization. Its central media path freezes explicit false
when support is confirmed and otherwise retains the absent legacy policy. The
worker never recomputes this intent. Protected-cache `send_media_clear_draft`
exists only for an owned local pending/failed attachment; absent old metadata
stays absent, malformed types or incompatible message domains fail atomically,
and canonical acknowledgement or deletion removes this local metadata.

The current main-directory verification passes 32 JSON/SQLite API checks, 18 SDK
scenarios and three-state Core/cache rejection checks. Explicit acknowledgements
reject fractional sizes before integer conversion. The full Qt 6.11.3 application
build and four native light/dark supported/legacy file-sheet Send cases pass;
eight current frames were inspected. The sheet refits after show-time layout
settles so its caption remains fully visible. Native checks preserve a newer
second-device draft during an actual held upload and verify canonical settlement,
protected cache and durable SQLite data. Capability withdrawal is a declared
response fixture; these media cases do not restart the service process.

Existing text SDK, service drafts/attachments, scheduled attachments, protected
Outbox, account switching and supported/legacy Archive draft paths pass. The native
recurring test now selects the visible named chat model instead of a hidden Saved
Groups model; original waits and outcome assertions remain. The exact indexed
candidate independently builds the Qt-free Core and policy checks, passes the same
50 API/SDK cases and Core/cache test, and matches every indexed file. The actual
full working-tree application's original overall passes 130/130 with required
native audio, Qt 6.11.3 and the unchanged 300s bound; the Python process exit is
explicitly recorded as zero. Two validation-script lint fixes were reverified
against the candidate binary, and final docs were refreshed from the index.
The candidate is not claimed as a separately linked full Qt application. This policy does not
establish durable upload bodies, automatic recovery, grouped albums, full
Forward/Viewer handoff, PostgreSQL or full stage acceptance.

## Media pending-cache admission

For a project account with a configured cache, the desktop must save the new
pending attachment state before starting its upload worker or changing upload
counters. A failed save returns false to the file sheet, retaining its prepared
bytes, caption and Reply. Only the newly allocated unsent local rows are retired
through existing local deletion; shared account views remain bound. The visible
storage error allows another Send after storage is restored. Existing explicitly
disabled-cache behavior remains compatible and does not establish durability.

The original 567bece product with the new native probe reproduced a cache-write
failure closing the file sheet. Its program, source identity and failed run are
retained. Eight actual native cases pass: supported/legacy refusal and recovery
in both themes, plus the four original normal media cases. Refusal preserves the
protected backup, shared account binding and input, retires exactly its new local
row and leaves that ID absent from the actual chat model. Active-row assertions
exclude deleted local tombstones while the original single-upload checks remain.
Eight current refusal/recovery frames were inspected; success hides its old error.
Fresh authorized service reads verify exact original file bytes in all eight
retained SQLite databases. The permanent driver includes that assertion and its
updated parent workflow also passes. These are not service PID restart checks.

The actual optimized Qt 6.11.3 full app and independent indexed Main/native-probe
objects compile separately. Candidate objects retain Release defines with /Od
and copied, hash-checked generated includes; no independent full Qt/MOC link is
claimed. Every indexed candidate file matches. Account switching, supported/legacy
Archive, protected Outbox and recurring sends pass. The original overall passes
130/130 with required native audio and the unchanged 300s limit, explicit exit0.
Unchanged Core/SDK/service proof is retained by source identity, not falsely rerun.
This admission guard does not persist media bodies or enable automatic retries
after an uncertain server outcome; remaining acceptance stays open.

## Preserving media send identity

The opt-in `attachment_upload_init_once_request`,
`attachment_upload_chunk_once_request` and `attachment_upload_complete_once_request`
carry the same nonempty `request_id`. The authenticated actor owns that key;
an upload identifier is neither an operation identity nor authorization. Once
upload identifiers are random across service lifetimes. Wrong actors, keys or
legacy/once routes cannot mutate or retire another active buffer. Incomplete
buffers remain ephemeral and bounded by the existing upload limits. There is
no upload-cancel RPC in this contract.
Uploads expire after 15 minutes without an accepted chunk. Valid initialization
reclaims expired slots before enforcing the existing limits. Ownership, route
mode and operation key are checked before lookup-side expiry or mutation, so an
invalid caller cannot retire or refresh another upload. Buffers are not resumed
across service restarts; a retry uploads the original bytes again.

The new `media_send_once_supported` account capability defaults to false in
providers. The Qt-free `send_attachment_once` method refuses unsupported
providers; it never falls back to an unkeyed send. Every once acknowledgement
echoes the key, and completion additionally carries a strict Boolean `replayed`.
The SDK retains the original actor/session across capability checks, progress
callbacks and all upload steps. The synchronous caller retains stable content
bytes; small intent metadata is frozen before callbacks.

The first successful commit binds the key to the received bytes' SHA-256,
filename, normalized MIME, caption, formatting, Reply, silent/original schedule,
repeat and optional media draft policy. It uses the existing actor-scoped
`MessageSendReceipt` and atomic attachment/message transaction with blob rollback;
no receipt schema or permission ownership moves to the client. A matching retry
reuploads the original bytes, then returns the current visible canonical message
without another blob, unread change, notification or draft effect. Current
membership and lineage remain required. Replay precedes checks that apply only
to new sends, including a past original schedule or a subsequently deleted Reply.
Deleted or hidden results are never recreated; a changed intent is rejected.

This reliable contract preserves cloud drafts: media `clear_draft` may be absent
or false; true is explicitly rejected before admission. Ordinary legacy media
true/false/absent behavior remains available. Reliable clearing needs durable
original-draft provenance and is not accepted here. Durable prepared client bodies
and desktop Retry wiring remain mandatory following work.

Reuse is an acceptance requirement: send capability checks share one typed-mode
implementation, text/forward/contact/media share canonical fingerprint encoding
and receipt/delivery logic while retaining their own ACL and scheduling rules.
Matching numeric readers share the existing JSON module. Tests extend the shared
upload fixture and use the existing TCP, process and dropped-reply fixtures.

Current foundation verification passes 41 named checks: 18 owned JSON/SQLite
API scenarios, 22 SDK scenarios including actual service PID replacement, and
one compatibility check covering seven fixed pre-refactor fingerprint vectors.
The same 41 named checks pass against a
separately built exact-index Core/SDK candidate. Original media policy50,
text SDK27, text receipts30, contact/forward and connection6 checks also pass
on the final service source. The candidate additionally passes legacy media50,
text SDK27, recurring service/SDK and both mention tests. Both SDK binaries have
no Qt runtime imports. Non-object payloads on every once route receive structured
attachment errors; actual partially received uploads are abandoned across PID
replacement without crossing new sessions.

The actual optimized full Qt 6.11.3 application builds and passes 11 targeted
native commands: four normal media/theme/provider combinations, two cache-failure
recoveries, account switching, mentions, badges, protected Outbox and recurring
sends. Six current confirmation/refusal/recovery frames were inspected. The
original overall passes 130/130 with required native audio, Qt 6.11.3, unchanged
300s and explicit process exit0. The exact-index candidate independently builds
and links the Qt-free Core/SDK; no separate candidate full Qt link is claimed.
All source/index/candidate bytes are checked. These checks retain legacy flows
and do not establish native reliable media Retry or complete either stage.

## Prepared media recovery (TASK-259)

The desktop extends the existing outbox and ordered upload worker. With an
accepted once capability and protected account cache, it saves the original
per-file intent and encrypted content before starting transport. Retry reads
that immutable content with the original key, caption, formatting, Reply and
schedule; it never resubmits the current composer or silently changes protocols.
The existing local cache publisher provides bounded reads and no-overwrite
publication. Bodies bind scope, actor, conversation, local ID and request key.
Only a successful durable account snapshot permits pruning unreferenced bodies;
failed admission removes only bodies newly published by that attempt.

Legacy providers, disabled caching and platforms without the existing local
protection implementation retain their ordinary send path, chosen before
admission. Already accepted reliable sends never downgrade. Shared Core carries
only typed metadata and remains independent of Qt. A disconnected accepted owner
can retain a prepared operation locally; the service still authenticates every
attempt. Body reads cap the actual read as well as checking the initial file size.
Removing a local outbox row or clearing its recovery cache removes local retry
material. It does not cancel an operation that may already have reached the
service. No upload cancellation RPC is implied.

The actual working tree and complete 2577-file index snapshot match byte for
byte. Their independently built Core/SDK pass the outbox/account checks and
43 media checks (20 API, 22 SDK, one seven-vector compatibility check). Original
media50, text SDK27 and recurring/mention checks remain compatible. Actual and
independent full-project Qt cache targets pass the original migration and new
body/binding/corruption/rollback/retirement checks. This is a separately linked
candidate Qt cache test, not an independent candidate desktop application link.

The optimized actual Qt 6.11.3 application passes 15 targeted Windows commands:
both themes' six media recovery cases, old text recovery, eight media policy/
cache/owner cases, switching, mentions, badges and recurring sends. The recovery
cases cover ordinary/scheduled committed ACK loss, offline admission, refused
cache writes, corrupt body rejection and explicit local removal. Real executable
and service PID changes retain the original key/bytes and one canonical result.
Inactive-owner settlement preserves the other account and newer independent
Reply draft. Seven final frames were inspected. The original overall130 passes
with native audio and the unchanged 300s limit under its original offscreen
conditions. An additional forced-Windows overall variant failed at Stories video
playback and remains separately recorded; it is not counted as a passing run.
The prior committed desktop binary reproduces that failure with the same current
service and Windows conditions. Native Stories window acceptance remains open.
Remaining desktop/service/full-page and other-platform acceptance stays open.

## Ordinary multi-recipient forwarding (TASK-262)

The Saved source view initializes account scope before user identity. Changing
scope deliberately clears the shared store's previous user and data; setting
the user afterwards lets its authenticated history pass the existing strict
mention checks. The opposite order produced an empty first history view and
was reproduced with the pre-change desktop binary before this repair.

The existing Forward chooser keeps its single-click recipient route. A row's
context-menu Select action enters multiple selection using the existing peer
list, animated checks and selected chips. Search preserves hidden selections;
keyboard toggling and chip removal use the same shared controls. The chooser
reuses the composer Forward options renderer with an explicitly owned external
draft, rather than another flags/preview implementation.

Explicit Send freezes each recipient's source IDs, options and rich comment.
A page-owned timer advances the existing asynchronous forward worker one
recipient at a time. Existing settlement removes acknowledged items; complete
recipients disappear from the remaining selection. Partial failures retain the
original per-recipient comment state and SDK request identity for explicit Retry
within that open batch. Successful recipients and acknowledged comments are not
submitted again. Stop pauses before the next recipient after the current one
settles; Retry resumes the retained remainder. A transport failure also stops
that recipient's current item loop rather than repeatedly attempting every item
against the unavailable transport. Each request still goes through the existing Python authority,
fingerprint, receipt and persistence transaction; there is no new batch RPC or
transaction covering all recipients.

Comments use the existing text outbox and explicit `clear_draft=false`. Accepted
support is required before comment transport; unsupported accounts keep their
selection without an unkeyed or draft-clearing fallback. Source and recipient
composer drafts remain independent. Existing single-recipient comment semantics
are retained. Only the already accepted operation can settle after account or
page retirement; a retired page cannot advance to another recipient. Closing
does not cancel an operation already accepted by the service.

This scope covers ordinary immediate sends. Silent/scheduled/topic forwarding
and persistent recovery of the entire recipient batch after client restart are
not established here. Local comment-outbox recovery and server receipt durability
do not imply that the chooser's whole batch is durable. Native and service
acceptance results for this change must be recorded independently of earlier
single-recipient, media or overall regressions.

The final optimized Windows build passed the extended Saved native workflow
with light/SQLite and dark/JSON against the actual TCP service. Each of three
recipients durably received one rich comment and two forwarded messages; owned
committed-ACK loss and save failure exercised stable-key retries without extra
comments/copies, preserving independent drafts. A declared capability-withdrawal
case observed no comment or forwarding transport. Existing single-recipient
options/comments, native media-outbox restart/Retry and retained-account
newer-draft checks also passed. The unchanged overall workflow passed 130/130
with required native audio, Qt 6.11.3 and its original 300-second limit.
Evidence is under `artifacts/forward-recipients-final-*`; independent complete
index source verification and changed-object compilation support interface
compatibility, while the actual full optimized app supplies runtime evidence.
This is same-agent validation/review and does not establish other-platform or
whole-page visual acceptance.

## Quick reply batch receipts (TASK-264)

`ChatService.send_quick_reply` now uses the existing `MessageSendReceipt`,
`intent_fingerprint` and `_commit_new_messages` transaction. The authenticated
actor and send key identify a batch; its tagged fingerprint binds the private
conversation, shortcut ID and revision. All batch messages and the receipt are
saved together and rolled back together on persistence failure. No new storage
table, RPC, client retry mechanism or permission authority is introduced.

A matching receipt returns the existing `messages=[]`, `replayed=true` response,
including after Saved history is cleared and service state is reloaded. It does
not recreate deliberately removed messages or publish another delivery. Current
template entitlement/revision and conversation delivery checks still apply.
Reuse for a different destination, shortcut revision or operation is rejected;
another authenticated account has its own operation namespace. The desktop's
existing stable-key retry and replay synchronization require no interface change.

Legacy message rows retain their existing replay check. Sends made before this
change do not acquire receipts retrospectively; if their rows were already
erased, their former identity cannot be reconstructed. This change does not
establish multimedia templates, persistent client batch recovery, other-platform
or full-page acceptance.

The actual TCP clear/reload probe duplicated messages on both SQLite and JSON
before the fix. The new regression failed against the original service. The
extended existing validator checks both stores, concurrent duplicate requests,
exact delivery counts, clear/reload replay, actor/target/revision/operation
isolation, current entitlement, failed-save rollback and legacy row replay.
Evidence is retained under `artifacts/quick-reply-receipt-*`; fault injection and
the legacy no-receipt setup are explicit fixtures. State reload here constructs
a new service application from durable storage; it is not a separate OS-process
restart test.

The affected shared text-send, preserving-media, forwarding and Saved-history
validators passed. The unchanged optimized Windows executable also passed the
original 130/130 desktop workflows against this service, with required native
audio, compiled/loaded Qt 6.11.3 and the original 300-second process limit;
`artifacts/quick-reply-receipt-final-overall-v1.log` retains that result. No new
desktop build or visual acceptance is claimed for this service-only behavior.

## Sticker templates in Quick Replies (TASK-265, bounded Windows acceptance)

The existing template mutation accepts an optional `sticker_id`. Python resolves
it from the current readable regular sticker catalogue and stores its canonical
descriptor in the account-owned template message; caller-supplied descriptors
do not become authoritative. Text messages and existing request defaults retain
their original behavior. Saving a sticker template creates no chat message.

Template references participate in sticker asset retention and account-owned
fetch permission. Withdrawing a pack does not erase a sticker still referenced
by a template. Removing the last template reference revokes the template-derived
grant; public catalogue, Favorite and Recent grants remain independent. The
existing catalogue pruning transaction collects unreferenced assets on its next
mutation. Account removal excludes the removed owner's references when pruning.
Account archive metadata includes template-owned sticker descriptors.

The existing shortcut send resolves authorized source bytes before taking chat
locks. It creates independent ordinary conversation attachments through the
existing blob store, then commits all messages, attachments and the shared batch
receipt together. Failed preparation removes staged blobs; failed persistence
rolls back attachments, messages and receipt. Replay keeps the established empty
batch response. Recipient copies remain independent of pack/template removal.
Lock order is sticker catalogue before account settings; chat mutations never
fetch a catalogue asset while holding chat locks.

The native editor binds its existing sticker selector to the existing template
mutation dispatcher and uses `StickerPlayback` for saved WebP/TGS/WebM frames.
Sticker insertion preserves the independent text draft, records Recent after
accepted save and supports the existing selection/delete actions and Copy Image.
The same typed sticker reader parses catalogue and template descriptors; shared
Core models remain independent of Qt. Preview text paths remain separate from
actual service acceptance.

At the TASK-265 milestone, this slice did not implement arbitrary photo/file/GIF
templates or automatic media replies. Media-containing automatic rules and active
media edits were explicitly refused. TASK-267 below extends the regular-sticker subset.
The original service rejected the
new real TCP create case with `invalid_input_payload` before this implementation.
The TASK-265 extended API checks passed for inline SQLite, inline JSON and SQLite with a
blob directory, including canonical bytes, reference ACL/withdrawal/reload,
mixed order, rollback, concurrent replay, count limits and account cleanup.

The optimized Windows Qt 6.11.3 executable passed the original 130/130 workflow
groups in light and dark themes, retaining required native audio and the original
300-second process limit. Actual template controls saved/reopened/deleted media,
preserved the independent text draft, copied decoded pixels, advanced TGS/WebM
frames and sent WebP/text/TGS/WebM through the native slash action. SQLite checks
require the original Saved note plus exactly four measured new IDs, canonical
independent attachment bytes and one batch receipt; old rich-text assertions remain.
Both Python exits and the driver exit were zero. Evidence:
`artifacts/template-stickers-native-final-light-v2.log` and
`artifacts/template-stickers-native-final-dark-v2.log`; executable SHA-256:
`1a355ab2acf73a565291a856ed3d29985364ef1f5aff80de3d1d059d7fbe333b`.

Manual inspection covered five actual captures per theme: selector, three template
frames and the sent Saved timeline. These are Windows offscreen native renders,
not physical-desktop, full-page parity or Linux/macOS acceptance. A separate
component fixture with real service data measured 20/20 decoded template rows in
a tall viewport; the original 16/20 failure led to configuring the existing player
for the established 20-message limit. This is distinct from main-window evidence.

API evidence is `artifacts/template-stickers-api-final-v3.log`; the isolated
candidate also passed the extended API checks. Existing sticker catalogue,
text automation, media (21), forwarding, text-send and lifecycle (10) suites pass.
Current Qt-free Core and isolated Core builds pass. The complete indexed candidate
and working tree separately match the index. Candidate changed objects compile
with `/Od /Ob0`; this does not claim a fully linked or executed candidate desktop.
The working-tree desktop used its ordinary optimized build. Same-agent review
covered the shared helpers, callers, locks, rollback and ownership boundaries.
Reload evidence in TASK-265 reconstructs service objects from durable storage;
TASK-266 below extends this to an actual service-process replacement.
Arbitrary media, automatic media and complete stages one/two remain open.

## Acknowledged empty history and process recovery (TASK-266, bounded acceptance)

The actual Core restart check exposed an existing synchronization defect: after
Saved history was cleared, its acknowledged version was sent without a last
message ID. The SDK correctly retains version/preference watermarks for empty
conversations; Python treated the absent message cursor as an unknown history and
returned the same full empty snapshot indefinitely. Both the current executable
and isolated candidate failed the original caught-up quiet assertion. The added
real TCP regression failed on the unchanged service with 8/9 passing, before the
product correction (`artifacts/empty-history-api-before-v1.log`).

Python now omits this redundant snapshot only when the request explicitly
acknowledges the authoritative conversation version, its history view is current,
its preference version matches, and its visible history is actually empty.
The existing visibility and preference helpers remain authoritative. Unknown,
stale or future versions, unknown nonempty cursors, nonempty/new history and
changed preferences retain their bootstrap/update behavior. Explicit history
pages are processed first. No new field, SDK method or storage format is needed.

The existing Qt-free Core/process harness now creates a rich-text/sticker template,
sends independent batches to a private recipient and own Saved, and clears Saved
before replacing the Python process. The resumed Core verifies the canonical
template/revision/formatting, recipient IDs/order/bytes, both send-key replays,
target collision rejection and another account's inability to read the template.
The cleared batch has no live rows to mask a missing receipt. Original cache,
delta, push, account deletion and quiet assertions remain; the new checkpoint
prevents an old executable from being reported as covering this feature.

Current and fully linked isolated Core executables passed with different actual
Python PIDs: 25136→12532 and 29040→35996 respectively. Evidence is
`artifacts/template-restart-current-runtime-v3.log` and
`artifacts/template-restart-candidate-runtime-v2.log`. This is SQLite with physical
attachment storage, graceful owned process replacement and Core credentials kept
in memory. Premium is explicitly seeded and saved only before the first process;
the replacement loads it. This does not prove purchases, fresh client credentials,
physical UI restart or crash/power-loss recovery. Candidate Core execution is
distinct from TASK-265's candidate desktop object-only compilation.

The extended incremental validator passes 9/9 on both current and candidate sources,
including real TCP JSON/SQLite empty bootstrap, new message, clear, version and
preference boundaries, explicit paging and durable object reload. Its scheduled
boundary supplies a deterministic clock to the real release transaction; it does
not claim wall-clock scheduler acceptance. Default connection checks pass 6/6;
preferences, Saved history/groups, paging and typed history-scope checks also pass.
The final original desktop regression against the corrected service passed
130/130 with Python/driver exit zero, required native audio, compiled/loaded
Qt 6.11.3 and the original 300-second process limit:
`artifacts/empty-history-final-native-v1.log`. The unchanged optimized desktop
SHA-256 remains `1a355ab2acf73a565291a856ed3d29985364ef1f5aff80de3d1d059d7fbe333b`.
No presentation changed; this does not add full-page or physical-platform visual
acceptance. Same-agent review and complete candidate/current source checks cover
the eight scoped files. Remaining desktop/service stages stay open.

## Regular-sticker automatic replies (TASK-267, bounded acceptance)

Greeting/Away now resolve canonical template-owned WebP/TGS/WebM through the
same content reader and attachment preparation used by manual templates. The
incoming message, automatic rows, cloned attachments and send receipt share the
existing guarded transaction. Saving a template still creates no chat message.
Automatic delivery uses the ordinary media payload and never re-enters automatic
selection. Text eligibility, recipient filters, Away priority and cooldown remain.

Catalogue writers keep their existing sticker/account/persistence order. The
narrow template reader requires an owned reference and holds account/persistence
through integrity-checked reads without taking the sticker lock after chat.
Business configuration saves also hold persistence through staging and rollback;
a real concurrent-save probe exposed publication before this guard was added.
Shared attachment staging distinguishes successful durable saves from later
notification errors; committed bytes remain available through ordinary sync.

Current and complete isolated candidate APIs pass JSON, SQLite and physical-blob
cases: mixed bytes/order, rollback, post-write failure, corrupt source, concurrent
withdrawal, lost committed ACK, active edit/conflict, scheduled release and reload
cooldown. Failed notifications are injected after commit, not used as successful
push evidence. Core checks passed with actual Python PIDs 14004 to 34672 and
22788 to 12084, retaining a rich-text/WebP rule/copy/cooldown and the original
cache/delta tests. The three-format object reload and native decoder checks are
separate evidence; the replaced-process case does not exercise all three formats.
Premium setup, media fixtures, controlled clocks and faults are declared test
inputs. Clients retain in-memory credentials; this is graceful service replacement.

The optimized Windows Qt 6.11.3 app passed both original 130-scenario native
runs with native audio and the unchanged 300-second process limit. Each Python
driver exited zero and its strict durable-data checks passed. The existing text
cases and chat-link assertion remain; the added test restores its original chat.
Evidence: `artifacts/automatic-stickers-native-light-v2.log` and
`artifacts/automatic-stickers-native-dark-v1.log`. Executable SHA-256:
`167d9152eaa4ae97ad4a2c6ba3af32ec7b5d35c3aa75af6f64eaf33156e4a340`.
Manual inspection covered the actual rule page and three recipient timeline
captures in each theme. Animation is established by runtime frame changes, not
by these still images. These are Windows offscreen captures, not physical or
full-page acceptance. Two earlier failed attempts remain recorded: a private
host type referenced by the test and a test that failed to restore its chat.

All 2577 tracked candidate/current files matched. Current and isolated candidate
Core executables linked and ran; candidate desktop proof is changed-object
compilation with `/Od /Ob0`, not a full candidate link/runtime. Actual desktop
used the normal optimized build. Same-agent review checked consumers, ownership,
lock order, rollback, old assertions and evidence boundaries. Arbitrary
photo/file/GIF templates, whole Business pages, physical desktop, Linux/macOS,
mobile, Wallet and overall stages remain open.

### TASK-268: durable document GIF/GIFV shortcut templates

The additive `gif_id` and typed `GifItem` fields use the existing canonical
catalogue and SDK reader. A template owns its media in the account's private
`quick_reply_media` feature; saving it creates no Saved GIF or hidden chat row.
Caption edits retain that asset. Source-message deletion and source unsaving
leave it readable; removing the last template reference revokes it and retires
its blob. Delivered copies are ordinary independent attachments. Owner reads
verify size and SHA-256. Export/archive includes public metadata, and account
removal stages references before deleting detached blobs after commit.

Manual sends and Greeting/Away reuse content preparation, attachment cloning,
durable message/receipt transactions and the existing postcommit notification
boundary. Automatic readers acquire account/persistence guards without taking
GIF/sticker catalogue locks after message locks. No table or migration was added.
The selector and template share `NativeGifPlayback`, a thin controller around
the existing cached decoder. Core remains Qt-free. Native captions reuse rich
text, with the existing 1024 UTF-16-unit normalization limit. Ordinary selection
preserves the compose draft; caption selection consumes it after acknowledgement;
caption edits restore the separate draft. Preview-only GIF mutations explicitly
require the real project service.

Real TCP checks passed separately in current and complete isolated candidate
trees for JSON, SQLite and physical blobs. They cover GIF/GIFV, rich captions,
Premium/foreign/stale/size rejection, source lifetime, twenty-message mixed order,
save/write failures and concurrent snapshot exclusion, corrupt bytes, stable
replay, last-reference/account cleanup and public export. Existing Business
scenarios retain text and three sticker formats, adding GIF/GIFV for priority,
cooldown, scheduled release, source unsaving, lost ACK, notification failure and
reload. Evidence: `artifacts/gif-templates-api-final-v1.log`,
`artifacts/gif-templates-api-candidate-final-v1.log`,
`artifacts/gif-templates-automatic-api-current-final-v1.log` and
`artifacts/gif-templates-automatic-api-candidate-v1.log`.

Actual Qt-free Core/Python PID replacement passed in both trees: current
23956 -> 10276 and candidate 11424 -> 27956. See
`artifacts/gif-templates-core-current-runtime-v2.log` and
`artifacts/gif-templates-core-candidate-runtime-v2.log`. This case uses a static
GIF and verifies private asset identity/caption, independent manual/automatic
bytes, cleared Saved replay, receipts and cooldown. It is a graceful restart
with warm client credentials and declared first-process Premium fixture data.
Encoded media, controlled time/faults and held real fetch timing are fixtures.

The final optimized Windows Qt 6.11.3 app passed both original 130-scenario
native runs with native audio and the unchanged 300-second limit. Both drivers
exited zero and strict durable-data assertions passed. Runtime checks include
actual GIFV frame changes, paused poster/resume, late real fetch retirement,
selector/caption/edit/reopen/draft behavior and manual/automatic recipient bytes.
Final evidence: `artifacts/gif-caption-repair-native-light-v1.log` and
`artifacts/gif-caption-repair-native-dark-v1.log`. Executable SHA-256:
`2cea178416bd18f9a257e0eb2f9369d84e663840b99e9507a60ed0a456e2465e`.

Visual review caught a shared timeline defect before commit: captioned GIFV
also received generic file download/name controls. The shared layout now reuses
its native-GIF predicate; actual GIF file-card hit rectangles are empty while
the original ordinary-file hit/interaction tests still pass. Sixteen final
captures were inspected, eight per theme: selector, template caption, manual
and automatic GIF timelines, rule page and three sticker timelines. These are
Windows offscreen captures; some non-target media is temporarily loading after
picker changes. Animation has separate runtime pixel assertions. This is not
full-page, physical desktop or all-format native acceptance.

Failure history is retained: initial API and candidate Core login timeouts
passed unchanged-deadline reruns; the first light parent incorrectly read media
attributes from an attachment instead of its source message and was corrected.
Earlier complete light/dark functional runs exposed the visual defect during
image review, so both themes were rerun after the shared repair. No partial
marker or pre-repair picture was substituted for final acceptance.

Affected GIF/sticker/storage/attachment/scheduled/lifecycle/forwarding checks,
snapshot and polls, media-preservation 21 checks, recurring SDK/process and four
text-outbox restart/ACK-loss cases passed. Complete candidate/current sources
match; current and candidate Core linked and ran. Candidate desktop evidence is
eight changed compilation units with `/Od /Ob0`, not a candidate full link or
runtime. The actual desktop uses the optimized linked app above. Same-agent
review checked the quality contract, callers, ownership, locks, old assertions,
cleanup and alternatives. Arbitrary photo/file templates, inline bots, complete
Business/full-page/physical/platform acceptance, mobile, Wallet and overall
stages remain open.

### TASK-269: local single-photo templates

One local still photo can be prepared, edited and saved directly into an owned
shortcut, with a rich caption of up to 1024 UTF-16 units. The client normalizes
the image to PNG within 8 MiB, 4096 pixels per side and aspect ratio 20. The
single-photo dialog hides unsupported file/group/add actions. This is the
declared format/size boundary, not support for every image plugin or input.

Normal chat and template photos share the actual upload byte registry,
actor/key ownership, sequence/size checks, quotas and monotonic expiry.
Completing buffers retain quota until persistence finishes. The existing Core
chunk loop and QuickReply codec are also shared; no second uploader, SQL table
or hidden chat/Saved anchor was introduced. Photo media, references and the
completed-body operation fingerprint/receipt commit in the existing feature
transaction. Private assets survive independent recipient copies; the last
template reference removes private bytes without removing recipient bytes.

Unknown save outcomes retain an immutable body, caption and operation key;
editing is locked until the same operation is resolved. A committed retry
returns current template state, including later photo removal. A deleted
template is never recreated by an old upload. Closing a dialog does not undo
an already authorized service commit. A cold application upload queue is not
provided by this feature.

The desktop reuses the existing prepared-file dialog, photo editor, caption
emoji wiring and clipboard account/source/sequence guards. Full-image copying
fetches verified original bytes rather than the bounded 430-pixel thumbnail.
GIF playback and photo views share the fetch lifetime helper; GIF decoding
remains on its existing cached decoder. Stories and template preparation share
PNG encoding. The shared twenty-message append restriction now permits editing
an existing message at capacity; it still prevents a twenty-first append.

Real TCP JSON/SQLite/blob checks pass metadata/rich-caption rejection, actual
post-write and save rollback, ownership/export, mixed chat/photo quota, crossed
purpose/key/actor, expiry, held-completion quota, response loss and same-key
retransmission. Dimension/aspect boundaries, twenty references, rich edits,
last-reference cleanup and delayed retries pass. Account deletion failures
retain actual photos and buffers; successful deletion removes only that
account's private photos/blobs and buffers. The other account's photo and
pending upload remain usable. Current and candidate evidence:
`artifacts/photo-templates-api-account-cleanup-v1.log` and
`artifacts/photo-templates-api-candidate-account-cleanup-v1.log`.

Existing mixed Business cases now include a photo alongside text, stickers,
GIF and GIFV. The original ordering, corruption, transaction rollback,
catalogue concurrency, notification failure, lost ACK, priority, scheduled
release, active edit, deletion and reload/cooldown assertions remain and pass
in current and candidate runs (`photo-templates-automation[-candidate]-v1.log`).
Original ordinary-media API 21 checks, Stories, lifecycle and QuickReply
regressions pass. The ordinary-upload run has 23 checks: 22 SDK scenarios plus
one legacy fingerprint fixture. Media draft policy has 50 API/SDK checks.

The Qt-free current and candidate Core chains both link and run through actual
service PID replacement. Photo checks cover progress-callback caller mutation,
real account switching, private/recipient bytes, replay/conflict, replacement
with text and deleted-template retry, while retaining old text/sticker/GIF
checks. Current SHA-256
`4a3a4f31b77e22a3f1e33f3543f1787f205bf15b9294e350572f5a1596affe32`
observed PID 30484 to 30496; candidate
`209c4dd2f6a6556f24f98d16aeaaf57daa90814382a512703e8f6e8b37aa4135`
observed PID 35192 to 32700. This is a graceful restart with credentials retained
in memory and Premium declared as first-process fixture data, not a purchase.

Final optimized Windows Qt 6.11.3 executable SHA-256:
`d7ebebc948d3608b422090ce53c2c9a6ffd88bef77163c4dd21f75d2911be80a`.
Both complete drivers exit 0 and report the original 130/130 scenarios, retaining
native audio, the Qt version check and the original 300-second limit:
`artifacts/photo-templates-final-native-light-v1.log` and
`artifacts/photo-templates-final-native-dark-v1.log`. Added checks exercise the
actual Qt file picker (the fixture disables OS-native dialogs), cancellation,
source-file mutation after preparation, rotation/apply, rich captions, reopen,
full-image copy, manual and Away delivery and private cleanup. An actual service
commit with a deliberately mismatched outward ACK must leave the view unchanged,
lock edits and retry the same key to one durable asset. The full-template case
uses actual composer operations, edits at twenty, deletes only fourteen temporary
messages through the existing selection confirmation, and restores the original
six-item mixed template and draft. No old prefix/byte/ID assertion was removed.

Twenty final images per theme were individually inspected: eight photo images
and twelve affected GIF/sticker/rule/timeline images, forty total. Captures are
bounded viewports; some non-target media are temporarily loading, and a manual
timeline crop cuts part of the time footer. These images do not establish full
page, physical desktop, all formats or other-platform acceptance.

Failure history is retained. A stale Core test object failed the required new
marker and was explicitly rebuilt. The first native build exposed a missing
namespace qualification. The first complete native child then failed the outer
obsolete five-message count. A later access violation was traced from an actual
dump and an identical-code-section MAP link to a new test holding a Qt container
element reference across GUI events; an owned snapshot and timer-boundary check
fixed it. A real before-case confirmed full-template editing was blocked; the
shared restriction was corrected. Capture timing was then settled before the
final two-theme reruns. Earlier passes or pictures were not substituted for
final-source evidence.

The complete 2590-file current/candidate trees match. Candidate Core evidence is
a full link/runtime; candidate desktop evidence is seven changed compilation
units at `/Od /Ob0`, not a candidate full desktop link/runtime. The actual desktop
above is optimized and fully linked. Review is by the same agent, including the
quality contract, shared callers, locks, ownership, counterexamples and simpler
alternatives. PNG envelope/dimension parsing follows the existing service photo
convention and is not a full server image codec. Arbitrary file/album/video
templates, template photo viewer, inline/custom emoji, complete Business,
full-page/physical/Linux/macOS acceptance and overall stages remain open.
Mobile and Wallet remain for discussion after desktop completion.

## Private template attachment ranges (TASK-270 prerequisite)

The existing `attachment_fetch_chunk_request` now also reads referenced private
GIF/photo template assets. It returns the existing chunk DTO with an empty
`conversation_id` and the authenticated owner as `uploader_user_id`. Every request,
including an EOF request, checks the current owner and template references. Other
accounts and removed last references return `unknown_attachment`; invalid ranges
retain `invalid_attachment_payload`. No hidden message, peer, schema or new
download protocol is introduced.

Ordinary chat and private template reads share `AttachmentBlobStore.read_range`.
File blobs use bounded seek/read; inline base64 uses aligned bounded decoding.
The caller retains domain authorization and locks. Missing/short data is rejected;
each range checks its byte count, without computing a whole-object SHA. The
existing full private-media fetch still checks its stored SHA and rejects
equal-size corruption. A future file-template consumer must verify final content
before publication. TASK-270 alone did not implement file templates or their
Save As UI; TASK-271 below supplies that consumer.

`validate_template_media_ranges.py` uses real TCP, existing photo/GIF uploads and
JSON/SQLite/blob reloads. Declared fault fixtures cover missing/truncated storage,
invalid inline base64, equal-size corruption and a held actual range while a
received delete waits. Other checks cover odd offsets, EOF, bounds/types, another
actor, shared references and last-reference revocation. Full-read spies ensure
the bounded path does not load the entire blob. The existing Qt-free downloader
also reads exact photo bytes before and after real service PID replacement in
`core_service_chain_test`; its parent requires the new range-completion marker.

Current and isolated candidate Core builds/runs and ordinary range API/SDK checks
passed separately. Logs use `artifacts/private-media-range-*`; current Core SHA256
is `4bbfc4bd4fe42077e7fd329c03332ad7c665ab02a6381427c7fe803f19b3a040`,
candidate is `f7b074a183e79bee8009a79db5f5c5fcbf3274d43af9ae654d06d47c166c769a`.
The final unchanged optimized desktop driver passed 130/130 in each theme with
native audio, Qt 6.11.3 and its original 300-second process limit. Existing photo
upload, QuickReply and Business regressions also passed. No presentation changed;
this adds no full-page, physical-device, Linux/macOS or whole-stage acceptance.

## Local single-file templates (TASK-271)

An owned shortcut can now append one nonempty local file within the existing
64 MiB chunked-upload limit. The prepared bytes, original MIME and chosen filename
remain immutable through upload and uncertain-ACK retry. Selecting `All files (*)`
in the existing attachment picker explicitly preserves File document kind even
for PNG, GIF or MP4; it does not normalize or transcode those inputs. The photo
filter retains the existing photo editor and PNG normalization. Both paths use
the existing prepared-file dialog, rename handling and 1024-UTF-16-unit rich
caption contract. Album, video-template and cold upload-queue support remain open.

Photo and file uploads share the existing upload registry, quota, expiry,
completion ownership, Core chunk loop and feature transaction. The old photo
public wrappers and exact receipt fingerprint remain compatible; the new file
fingerprint additionally binds its kind. Private bytes and references commit
with the receipt, without a hidden chat or Saved message. A same-key retry
returns current template state, including later edits/removal, and never
resurrects a deleted shortcut. Closing the dialog cannot undo a committed save.
Manual and automatic delivery create independent ordinary attachment copies.

The template and ordinary timeline reuse the file icon, filename elision and
size formatter. File captions can be edited; templates can be reopened or
removed. File click/Save As uses the existing staged bounded downloader with
expected attachment ID, filename, MIME, length and SHA-256. It hashes the actual
sink and rejects a mismatch before publishing over the selected destination.
Download history records `private-template` origin, the actual account and peer,
and no invented chat message ID. A missing private download must be reopened
from its source rather than treated as a chat-history jump or generated file.
Preview providers explicitly reject unsupported file uploads.

Evidence is under `artifacts/file-templates-*`. Current and isolated candidate
API runs each pass six fixture invocations: three storage modes, shared quota
and expiry, held completion, and actual 64 MiB SQLite/blob upload and bounded
read edges. Fault fixtures cover lost committed ACK, persistence failure and
account cleanup rollback; ownership, export, old-photo fingerprint and cross-kind
rejection remain checked. The 64 MiB result does not prove native UI transfer of
that size. Current/candidate range checks cover JSON, SQLite and blob storage.
Ordinary upload regression has 43 checks (20 API, 22 actual SDK and one legacy
fingerprint fixture); draft regression has 50. Existing photo, QuickReply,
Business and media-permission regressions also pass.

Both Qt-free Core chains fully link and exercise actual Python PID replacement:
current 36632 to 3652, SHA-256
`bf3290e78a6331295f8fd97cd514eb163ea74367aabf7113eb8fc4eeb10c5e6f`;
candidate 36320 to 32372, SHA-256
`dad0039e922d8a76df53e1bda7a92d9df4ae4b3f30645c190072079341c0cd87`.
The file checks retain caller-mutation, private-range, independent-recipient,
current-state replay and deleted-retry assertions alongside prior media tests.
Credentials remain in memory through graceful restart; initial Premium and
media bytes are declared fixtures, not purchase or cold-start evidence.

The actual Qt staged-download run passes three distinct process modes with all
original range/cancel/byte assertions retained: prepare/resume each issue 31
ranges after five integrity transfers are added; legacy uses 11 ranges and 11
full fetches. Seven current download unit executables pass. Actual ordinary
download integration passes in both themes with cancellation, shared progress,
saved bytes and durable index checks. Its initial reopen failure also reproduced
in the preserved TASK-269 binary: reopening intentionally clears a duplicate
peer display. The test now restores its existing explicit two-view fixture with
`prepare_views()` after reopen; production navigation and assertions are unchanged.

The actual optimized Windows Qt 6.11.3 app is built in a separate output directory
to preserve the prior verification program. Candidate desktop evidence comprises
12 changed compilation units at `/Od /Ob0`, including the final download fixture;
it is not a candidate full app link/runtime. Review is same-agent review.
Complete Business, full-page and Linux/macOS acceptance and overall stages one
and two remain open. Mobile and Wallet remain for discussion after desktop.

Final actual app SHA-256 is
`c76b928aae6f9931b3e1a5c5a2b71045addbade7c4c0c994818ca4cea6ba4df3`.
`file-templates-final-native-light-v1.log` and `-dark-v1.log` each exit 0 with
130/130, retaining native audio, Qt 6.11.3 and the original 300-second process
limit. Actual picker/rename/cancel/source overwrite/frozen Retry/caption/reopen/
Save As and delivery checks run inside the existing scenario; the old six-item
manual prefix grows to seven, and automatic incoming-plus-six grows to eight.
Both actual saved file bodies are checked as 192 KiB plus 19 bytes per theme.
Twenty-eight final images were individually inspected: nine file and two photo
preview images per theme, plus three ordinary document transfer states per theme.
File icon/colors match ordinary outgoing files; photo previews retain their
original title. These are bounded Windows captures with declared media fixtures,
not complete-page or physical native file-dialog acceptance. Initial failed
tests/builds and superseded diagnostic images remain separate from final evidence.

## Private template photo viewer (TASK-272)

Template photo clicks now route to the existing `NativePhotoViewer`, account
viewer resource and `NativePhotoImageLoader`. Its items retain the actual template
message ID, attachment ID and caption; they do not create a conversation or invent
chat sender/date metadata. Navigation, zoom, rotation and geometry use the same
viewer engine as ordinary photos. Supported source actions are Back to template,
Copy and Save As (or Retry on a failed load); forwarding, profile navigation and
destructive viewer actions are outside this slice.

`decode_owned_photo` is the one private-photo validation/decoding path for the
template thumbnail, original clipboard copy and full viewer. It checks the owned
descriptor, fetch result ID/name/MIME/size, actual body SHA, PNG dimensions and
decoded size. Only thumbnail callers pass a 430-pixel bound; viewer and clipboard
keep original pixels. Rotation changes presentation, while Copy and Save As
preserve the original. Save As uses the existing staged downloader with expected
metadata/SHA and `private-template` download origin.

The viewer captures provider, actor, account scope, generation, source page and
template revision. Existing context invalidation closes a stale viewer; changing
selection cancels obsolete image loads. Copy retains the existing clipboard
sequence guard, and saving checks the selected item after the picker and before
publication. No new Python API/schema or Core Qt dependency is introduced; the
existing service still checks current owner/template references and private SHA.
The existing account lock closes owned top-level windows; account retirement
also closes the shared viewer and advances the session generation. These
established paths remain in use, alongside the new source revision guard.

Final optimized Windows Qt 6.11.3 app SHA-256:
`8278ff1669cdaf5746f0dd30ebcb0f377ef4635beab81f626579a331562f3824`.
`artifacts/template-viewer-final-native-light-v1.log` and `-dark-v1.log` each exit
0 with the original 130/130, native audio and unchanged 300-second process limit.
The actual workflow opens a private photo through its bubble, compares full
pixels, navigates to a distinct purple photo and back, rotates, copies original
pixels and saves exact original PNG bytes. Temporary photo cleanup advances the
source revision and closes the viewer; reopening then closing the source closes
it again. The temporary photo is removed before the original six-message prefix
continues to its seven-message file batch. Parent checks require the new marker,
captures and a persisted private-template download row with actual owner peer
and no chat message ID. Seven explicit altered-result fixtures reject ID, name,
MIME, length, body hash, dimension and failure-state mismatches.

Fourteen final images were individually inspected: original/next/rotated viewer,
manual photo template, file template, automatic photo template and profile gallery
in each theme. These are bounded Windows captures of declared media fixtures.
Native OS file dialogs, physical desktop, all codecs, full-page parity and other
platforms are not accepted here. The chooser fixture temporarily uses actual Qt
dialogs and restores the previous dialog policy.

Existing photo API regression (14 fixture invocations), private ranges in three
storage modes and the unchanged Qt staged-download binary's three-process run
pass against current sources. Current and candidate Core binaries from TASK-271
are reused with all 213 relevant source inputs unchanged; fresh real Python PIDs
are 31660 to 36668 and 12656 to 26856. They retain the prior text/media/cache/push
and receipt assertions. This remains graceful restart with in-memory credentials
and declared initial Premium, not cold upload recovery or purchase evidence.
Ordinary native download integration passes in both themes on diagnostic app
`a742c58aa4e9eb4f8a96ac0a373770f72573d9aac6de7dcc72f84acd398481ad`;
only navigation test data/assertions changed before the final app was relinked
and the complete two-theme regression ran. Candidate desktop evidence is four
changed Qt objects at `/Od /Ob0`, including the final test recompile, not a full
candidate app link/runtime. All 2598 current/candidate files match, and index
identity checks pass separately for the candidate and working tree. Same-agent
review checks the quality contract, actual shared consumers, source/selection
guards, original assertions and simpler alternatives before the local commit.

The first build failed on missing `this` captures in the menu callbacks; it was
corrected, and the failure log remains. The first diagnostic pass used two photos
with identical colors; the final navigation fixture uses different actual pixels
to avoid accepting index-only navigation. Old diagnostic pictures are not final
evidence. No installed workflow skill or user verification program was changed.
This milestone leaves template video/album/forwarding/destructive viewer actions,
cold queues, full Business/pages/platforms and overall stages one/two open.

## Direct template photo context Save As (TASK-273)

The photo context menu adds Save As before Copy Image, using the existing private
file saver and staged expected-metadata/SHA publisher. Photo and file sources
share the revision, media identity, account and picker/publication guards. The
photo remains the project's original normalized PNG; saving does not open a
viewer or reencode its thumbnail. Download history retains private-template
origin with no chat message ID.

The Qt-free `photo_attachment_item` projection now serves photo validation,
upload ACK metadata, viewer saving and the shared context saver. Flat `PhotoItem`
fields, old photo receipt fingerprints and Python authority remain unchanged.
New native checks cover actual chooser cancellation, original byte saving and
the real intermediate download row before viewer saving updates the same key.
The native workflow compares the selected PNG with actual fetched private bytes,
checks that cancel creates no selected file or photo download row and retains
the draft, and confirms no viewer opens. It snapshots the real persisted context
download row before the later viewer save updates the same attachment key. The
parent checks that both saved files match and that both records have the same
actual account/peer/attachment, private-template origin and no chat message ID.
Existing final viewer-index and six/seven/eight-message assertions remain intact.

Final optimized Windows Qt 6.11.3 app SHA-256:
`b5d5bdd9574b2179ad955775fcd5555d513d8e9b88bb084a876d5d10e59f45f3`.
`artifacts/template-context-save-final-native-light-v1.log` and `-dark-v1.log`
each exit 0 with original 130/130, native audio and the original 300-second
process limit. Eight final images were individually inspected: context menu,
source after save, original viewer and file template per theme. Menu order and
the existing Save Image asset follow pinned 7.4.4; this is bounded Windows/Qt
dialog evidence, not physical/native-OS-dialog, all-format or full-page acceptance.

Current and candidate Core binaries were rebuilt and fully linked separately:
current SHA-256 `07c49b1e8932d90089bd75eabea1c7596fbfde069635a7364209057de21ba95f`
observes real Python PID 36112 to 20740; candidate
`017a0c2b515269d9d0216ef58263b75a48870eb673441fbea4502829f6761710`
observes 35324 to 33356. Prior media/receipt/cache/push assertions remain. This is
graceful restart with retained in-memory credentials and declared initial Premium.
Both new ordinary-download SDK binaries pass actual API/range/stop/sink/restart
checks. Current photo API 14 fixture invocations, current/candidate private ranges
in three stores, freshly linked Qt staged download in three process modes and
ordinary native transfer in both themes pass. Candidate desktop evidence is two
changed Qt objects at `/Od /Ob0`, including the final fixture recompile; it is not
a full candidate desktop link/runtime. Core inputs are frozen across 213 files;
source/index/current identity and same-agent quality review are checked separately.

Failure history is retained. Initial ordinary-download invocations omitted the
required evidence directory; a candidate relative path then failed under its
child's different working directory. Corrected absolute-path invocations pass;
no product script fix is claimed. The first native diagnostic failed in the
existing personal-channel removal case before the new photo action: server
response took 3033 ms against the unchanged 3000 ms client wait, after commit.
The exact same app then passed a serial diagnostic (that removal took 43 ms) and
both final complete runs. The latency source was not established; this does not
claim a personal-channel recovery fix, and overall stability remains subject to
the broader acceptance work. No timeout or assertion was weakened.

No Python schema, API, account permission, photo encoding or old receipt changed.
Other media, full Business/pages, Linux/macOS and overall desktop/service stages
remain open; mobile/Wallet discussion follows desktop completion.

## Private GIF template original Save As (TASK-275)

本项通过下述有界验证。模板 GIF/GIFV 的右键另存复用
文件、照片的私有保存器；原件通过现有已鉴权的完整附件读取建立大小和 SHA，
再经既有范围下载、暂存校验及发布写入所选文件。完整读取上限为 8 MiB，
不从显示帧重新编码，也不依赖播放缓存是否就绪。

`checked_attachment_metadata` 核对实际响应的身份、名称、MIME、大小和字节数，
计算实际 SHA；照片解码也复用它，再与照片既有描述符严格比较，并保留 PNG
尺寸、解码及缩放校验。这个 UI 层函数不负责授权；Python 服务仍拥有私有
原件、引用和权限，页面/账号/提供器/版本约束仍由原有调用路径检查。

GIF 另存多一次有界完整读取，之后的范围内容若变化，最终 SHA 校验会拒绝
发布。文件和照片保留直接使用已知描述符的路径。没有新增协议、公开 DTO
或存储结构。视频编码、封面、相册及完整阶段继续开放。

已编译当前优化程序及候选四个改动单元。Core/服务的 212 个输入未改动，
复用已链接程序后实际运行通过，当前服务 PID 为 3508→34872→21112，候选
为 28996→30200→36632；没有将复用二进制称为重新构建。当前/候选私有范围
三种存储、当前 GIF 库、快捷回复及 Business 自动回复专项和 Qt 暂存完整性
检查通过。初版浅色完整回归通过 130/130，但保存后源页图片含异步加载状态，
没有据此接受视觉结果；测试现等待所有可见 GIF 的真实帧及 playing/paused。
旧式源复用原有 1×1 单帧透明 GIF，并使用普通临时说明文字辨认，不更改原件。
这些测试仍保留原照片七项反例、三种格式的共用元数据反例和原六/七/八项
有序数据。首两轮浅色程序和图片均保留，不以其加载中的源页作为最终视觉证据。

最终优化程序位于 artifacts/template-gif-context-save-desktop-bin-v3，SHA256 为
b6c23e59816de4cbc8c281fa594ce017a73d253079b91ef89db34a570c5f091d。
template-gif-context-save-final-native-light-v3.log 与 dark-v1.log 各退出 0、130/130，
原生音频、编译/加载 Qt 6.11.3 及原 300 秒限制保留。GIFV、旧式 GIF 和照片
实际取消无输出/索引/草稿/查看器变化；保存后字节匹配真实原件，实际私有来源
记录为本账号、空聊天消息 ID，原六/七/八项顺序及后续服务数据检查保留。
逐张检查两主题的 GIF 菜单/源页及相关照片/查看器/文件共 14 张最终原图。
这是有界 Windows/Qt 对话框证据，未代表物理系统选择器或完整页面验收。

候选共四个改动单元在 /Od /Ob0 编译，随后只重编译源页检查变化的测试单元；
不称完整候选桌面链接或运行。Core 复用前后均核对上述 212 个输入及二进制
哈希，当前树及候选各自实际运行，不以单独候选编译代替工作区验证。
原调用方、权限、协议、数据及旧 GIF/文件/照片行为均保留；第一、第二阶段
总体、其他平台和其余业务媒体继续开放。

## Private template Add to GIFs (TASK-276)

模板 GIF/GIFV 的 `Add to GIFs` 对齐固定上游 7.4.4 的
`AddDocumentActions` / `SaveGif(..., true)`：它始终添加，重复使用不删除收藏。
现有 SDK 先用当前 GIF 库 scope/revision 核对完整条目，再调用同一更新接口。
页面、模板版本、账号和会话失效后不显示过期结果；等待期间阻止同页重复操作。
缺少确认时显示可重试错误，不自动重发写操作，也不承诺本次写入的独立回执。

`QuickReplyMediaService.gif_item` 只显式解析本账号仍有模板引用的 GIF；照片和
强制文件不能借 MIME 伪装成 GIF。该元数据读取不读原件；实际添加调用已有
私有 `fetch` / `get_verified` 校验大小和 SHA。私有模板不会因此进入搜索结果。
`GifLibraryService._source_body` 供模板来源和 GIF 库复制共用，核对真实附件身份、
MIME、长度和 8 MiB 限制，保留普通消息原有文件名覆盖。工厂以两个延迟回调
连接现有服务，未增加协议字段、持久化表、隐藏消息或第二套收藏引擎。

保存沿用 GIF 库配额、版本、独立 `saved_gif_` 标识及 `source_attachment_id`
去重、数据写入和失败回滚。事务按 GIF 库→消息→账号→持久化的既有顺序加锁，
保护添加时的原件读取和独立副本提交；取消收藏保留原来不获取消息锁的路径，
兼容已持有账号锁的自动回复目录撤回调用方。删除最后模板引用撤销私有原件；已保存副本继续
由 GIF 库独立授权，也能再次作为模板来源。该副本不携带猜测的模板说明文字。

服务专项 `scripts/validate_template_gif_library.py` 使用真实 TCP 与原件：JSON、
SQLite、SQLite/blob 分别检查 GIF/GIFV、越权、类型、损坏、配额、失败回滚、
重复添加、源删除和重新加载；另有真实服务进程替换、缺少确认及并发删除检查。
媒体、权益、存储错误、类型/哈希损坏和确认丢失是声明的测试夹具或故障注入，
成功副本来自真实读取，未替造成功结果。桌面与最终审核证据在交付计划登记。

最终优化程序位于 `artifacts/template-gif-library-desktop-bin-v3/app_desktop.exe`，
SHA256 为 `89b849c19f62c02fa70cc0aaf4bee8f547aec129fb6b76364277a66a134c7568`。
`template-gif-library-final-native-{light,dark}-v1.log` 各 130/130、退出 0，保留原
音频、Qt 6.11.3、300 秒和全部旧断言。共用原生测试从实际菜单添加两次，检查
同一副本和版本，再打开空查询的真实 GIF 库，用实际单元格 ID 和解码帧证明
回到 UI；不触发选择发送，草稿保留。GIFV 为 3214 字节、至少两帧；旧式 GIF
为既有 42 字节 1×1 透明原件、至少一帧，空白库单元格不代表没有记录或未解码。
每主题 `quick-reply-{gif,legacy-gif}-add.json` 保存真实来源、副本、库 ID、帧数、
长度和原件 SHA；`*-add-menu.png`、`*-library.png` 是实际界面。测试移除自己
创建的副本，保留原有六/七/八项数据和旧原字节保存证据。

当前/候选 `template-gif-library-api-*-final-v1.log` 各三种存储与实际进程测试通过，
进程 PID 分别 28908→11664、24720→4572。GIF/快捷回复/私有范围专项和
`template-gif-library-automation-v2.log` 完整回归通过。最初无条件获取消息锁
导致既有目录取消收藏调用相互等待，`automation-v1` 和停止原因保留；最终仅
添加分支获取该锁，既有目录并发重新通过。最初响应类型和搜索断言错误日志也
保留，不计为成功。两次 Core 三代进程集成分别通过；只核对链接 C++ 的 114
个输入后复用 Core 程序，不声称改动过的 Python 服务输入未变或重新编译了 Core。

两主题 22 张菜单、库、源页及受影响照片/查看器/文件原图逐张检查。菜单使用
固定 7.4.4 的 `menu/gif` 三档原图，经哈希核对；源页无新加载占位。深色库媒体
行仍有浅色底块，现有 `GifCell` 使用 `palette().alternateBase()`，该绘制模块
本节点未改；随后由 TASK-277 单独验证修复，未把功能成功称作整个面板视觉通过。
候选只编译两个改动 Qt 单元，最终仅重编译测试单元；完整优化桌面单独实际
运行，当前与候选源码/暂存索引分别核对。该结果只接受添加功能，不代表完整
页面、其他平台、服务生产运行或第一、第二阶段总体完成。

## Shared GIF library background (TASK-277)

TASK-276 原图显示的浅色底块来自共享 `GifCell::paintEvent`，与私有来源或 GIF
字节无关。固定上游 `GifsListWidget::paintEvent` 填充 `st().bg`，默认选择器的
`defaultEmojiPan.bg` 为 `emojiPanBg`。本节点用既有 `native_theme_color` 解析
同一颜色，只替换单元格背景的 Qt `alternateBase` 读取；未修改全局调色板、
布局、媒体帧、播放状态、选择发送、库数据或服务。

旧两主题两种媒体的四个真实原图取样点均为 `#f7f7f7`；独立主题表期望浅色
Classic 为 `#ffffff`、深色 Tinted 为 `#17212b`，负例保存在
`artifacts/gif-library-palette-before-v1.json`。共用真实库测试抓取已加载单元格的
设备像素比换算后的背景点，将实际颜色写入 `*-add.json` 的 `library_background`。
父脚本独立读取主题表并核对该颜色，保留 ID、帧数、原字节、草稿和所有旧检查。
透明 1×1 旧式 GIF 保留原件，不以替换媒体掩盖背景问题。

最终优化程序在 `artifacts/gif-library-palette-desktop-bin-v2/app_desktop.exe`，
SHA256 为 `e15c5e3fbad679cda3bacce11784330d5eccdd187beb4a5e25c4b3a4f52a426c`。
`gif-library-palette-final-native-{light,dark}-v1.log` 各 130/130、退出 0；原 Qt
6.11.3、原生音频、300 秒和旧断言保留。四张库原图的背景点与实际单元格证明
一致，浅色为 `#ffffff`、深色为 `#17212b`，顶部 alpha 均为 255；对照与原件
哈希在 `gif-library-palette-after-v1.json`。两主题 18 张菜单、库、源页及照片、
查看器、文件原图逐张检查，关闭这个背景缺陷，不称完整面板几何验收。

初轮 20dd 程序的两主题功能及像素通过，但旧式 GIF 单帧先于选择器的展开
动画结束，原截图顶部/底部透明，未作稳定视觉接受。共用测试现在等待已有
`emojiPanelReveal` / `emojiPanelOpacity` 自然停止、实际单元格可见，再检验
抓图顶部不透明；未强制完成动画、重绘伪造截图或加长期限。中途图与程序保留。
候选只编译两个小 Qt 单元，0 警告/0 错误，最终仅增量编译测试；当前优化桌面
分别实际运行。212 个 Core/服务输入与 TASK-276 冻结快照相同，旧程序哈希
保留，复用既有后端真实验证；本节点没有服务改动，不声称新 Core 构建或
新服务进程运行。其他主题只有解析路径覆盖，没有本节点运行证据；完整页面、
平台和第一、第二阶段总体继续开放。

## Template sticker-set context entry (TASK-280)

固定 7.4.4 根据当前安装状态在消息右键菜单显示 `Add Stickers` 或
`View Sticker Set`，两者都打开同一贴纸包窗口。此前两主题实际模板菜单只有
收藏、复制、删除和选择，缺少该入口；原图保留在 TASK-279 的运行证据中。

`NativeStickerPanel::make_set_dialog` 从既有选择器实现提取窗口构建，选择器和
模板右键共用；既有选择器仍自行处理关闭后刷新和呈现。模板两入口共用同一
provider 工厂与追加条件，右键窗口直接进入现有模态栈，不创建隐藏选择器。
子窗口关闭后最终追加仍要求父模板活动，并保留控件、账号/会话、来源版本、
Premium、编辑状态和容量检查。只查看、安装或取消不要求允许追加。

右键收藏与贴纸包入口共用当前规范资源核对，另查询指定包的当前安装状态。
贴纸包动作在结果到达前禁用，按实际状态启用；包不可用不伪造成功，也不阻断
仍有本账号模板引用的合法收藏。多选和非贴纸不显示此单条入口，过期页面或
来源不接受旧动作。服务、协议和持久化权威不变。

真实测试复用原有选择/原件/草稿/恢复和关闭页面检查，分别覆盖选择器与右键，
另检查安装状态对应菜单、查看/取消不改模板、不额外创建选择器及菜单范围。
最终优化程序为 `artifacts/template-message-sticker-set-desktop-bin-v4/app_desktop.exe`，
SHA256 为 `4e4bfcdb3e2d53c744f57dbbbf15d7e2aedf9bb541566cd4961d5c48701da4a4`。
`native-{light,dark}-v4` 各 130/130、退出 0，原 Qt 6.11.3、音频及 300 秒保留。
两个入口的三格式选择均核对原件/规范描述符、追加与恢复、草稿和活动子窗口；
右键版本 12→13→14、14→15→16、16→17→18，原 5 条恢复，选择器数为 0→0。
安装/移除菜单及取消不改模板、非贴纸/多选范围和关闭父模板旧控件拒绝写入通过。
18 份证明及两主题 54 张逐张检查的原图身份在
`artifacts/template-message-sticker-set-final-proof-v1.json`；完整贴纸包视觉、
导出、复杂用户资源和其他平台不由本项推定完成。

初轮第二个右键菜单断言失败，诊断版空菜单抓图异常也保留。空对象保护后的
实际记录显示服务包未安装、父模板活动但菜单已销毁；最终共用测试辅助函数
在下一次用户事件前处理前一动作的普通事件和延迟销毁。每主题 43 次菜单事件
中有 10 次观察到已关闭确认框 1→0，随后两主题全回归通过。没有改产品判断、
重试缺少的菜单或放宽断言/期限；不把失败记录当通过，也不声称已定位每条 Qt
内部关闭消息。完整构建恢复和候选边界见交付计划。

## Template choice from an owned sticker set (TASK-279)

模板选择器已有 `View Sticker Set` 窗口。旧路径把父模板必须处于活动层的
条件一并用于点击准备，但此时活动层属于贴纸包子窗口，因而点击没有追加。
测试先只改测试代码运行旧产品：实际 WebP 已解码、子窗口活动，模板条数仍为
5、版本仍为 6，命中缺少追加的断言；原图与数据保留在
`artifacts/template-sticker-set-selection-regression-light-v1`。

现有控件可见/启用条件与模板追加条件各自复用。贴纸点击准备允许所属子窗口
处于活动层，仍核对页面生命期、账号/会话、捕获版本、Premium、非编辑状态和
容量。子窗口沿用既有回调，先关闭自己，再调用父模板选中逻辑；最终写入仍
要求父模板恢复活动。普通选择器和 GIF 的活动层约束保持不变。没有新窗口、
发送器、协议或客户端权威数据。

真实回归覆盖 WebP/TGS/WebM 子窗口安装状态往返、加载后点击、规范来源与原件、
模板版本/条数增加、删除测试追加并恢复原消息和草稿，以及关闭父模板后的旧
子窗口不能写入。父脚本在失败时也保存本项原图和证明，成功时核对服务端规范
资源。最终验证登记在交付计划；本项不代表贴纸包完整视觉或直接从模板消息
右键打开贴纸包的入口已完成。

最终优化程序 SHA256 为 `64604b47029546ea531000cd30a755a4dc5d40e3d94ba3d41ba35f65f6ce22b9`。
两主题各 130/130、退出 0，原 Qt 6.11.3、音频和 300 秒限制保留。三格式版本
往返为 6→7→8、8→9→10、10→11→12，每次恢复 5 条，原件分别为 54/233/807
字节；两次旧控件在父模板关闭后仍存活并被点击，模板版本仍为 12、条数仍为
5。实际证明和两主题 28 张相关原图身份记录在
`artifacts/template-sticker-set-selection-final-proof-v1.json`，原图逐张检查。
保留原失败图；贴纸使用声明的简单颜色素材，不夸称复杂用户资源覆盖。

## Template sticker Favorites (TASK-278)

模板贴纸收藏入口沿用固定 7.4.4 的 `Add to Favorites` / `Remove from Favorites`
及 `menu/favorite`、`menu/unfavorite` 三档原件。模板内存储的收藏标记可以过期，
所以菜单先保持禁用，经既有异步页面任务读取当前贴纸库和条目；只允许收藏位
随当前库变化，其余规范描述符必须与模板来源一致。随后绑定明确的目标状态、
actor、scope 和 revision，再用既有 SDK 更新。多选菜单不显示收藏，因此不
额外查询；页面、来源版本、账号或会话失效不接收过期结果。冲突要求重新打开
菜单，缺少确认不自动重发或猜测成功；读取失败保持禁用并允许重新打开重试。

服务端现有 `_asset` / `update` / `_commit` 已处理模板所属授权、配额、去重、
回滚和引用清理，无新增协议、存储结构或隐藏发送。贴纸收藏引用同一规范资源，
不复制新资产；公开集合撤回后本账号仍能从模板加入收藏，模板删除后收藏独立
保留，最后引用移除才清理。每次真实读取仍走已有原件校验和解码；收藏这个
元数据操作不另加上传或复制引擎。

共用原生模板测试切换三种格式的 Add/Remove，真实 Favorites 分组必须加载
对应 ID；核对原件哈希、模板版本/消息、草稿和最后恢复的库状态。GIF、贴纸
选择器共用现有自然展开完成检查，保留上一节点背景像素断言及原六/七/八项
模板数据。父脚本核对实际资源元数据与最终收藏成员，保存真实菜单/库图和
证明；最终桌面结果在交付计划登记。

现有 `scripts/validate_quick_replies.py` 增加实际 TCP 私有引用收藏反例和独立
进程替换检查，共用查询/请求形状辅助函数。撤回集合后的所属权限、失败回滚、
重复添加不变、旧版本冲突、不改模板、重新加载继续检查；实际服务替换前证明
blob 存在，模板已删除但收藏可读，替换后原字节仍保留；最后取消收藏后两个
账号均不能读取且 blob 消失。当前 `quick-current-v2` 与候选 `quick-candidate-v1`
专项分别通过，进程为 18916→10640、28864→33168。原有 JSON/SQLite/blob
快捷回复及贴纸库专项仍通过。完整页面、贴纸包查看/导出、其他平台和阶段总体
继续开放。

最终优化程序为 `artifacts/template-sticker-favorites-desktop-bin-v2/app_desktop.exe`，
SHA256 为 `c22feff6a54cf863120fe9aba2443de80058ca680525f23d22c69cab5dcd1d2f`。
`template-sticker-favorites-native-{light,dark}-v1.log` 各 130/130、退出 0，保留原
音频、Qt 6.11.3、300 秒、旧断言及上一节点 GIF 背景像素检查。两主题 WebP、
TGS、WebM 原件分别 54、233、807 字节且哈希一致，实际库 ID 与来源一致，
每种 Add/Remove 后版本增加 2，模板版本始终为 6，草稿和消息不变，最终收藏
成员恢复。六份实际证明合并在 `template-sticker-favorites-final-proof-v1.json`；
每主题 `quick-reply-sticker-favorite-{0,1,2}` 的 JSON、添加/移除菜单和真实库图
均保留。三种格式使用声明的简单颜色原件，不夸称复杂真实用户贴纸。

两主题 30 张新菜单/库、源页及相关 GIF/照片/查看器/文件原图逐张检查，无本轮
新增加载占位或不完整展开；只接受此功能的有界呈现，不称整页或全部平台通过。
六张图标资源与固定上游原件逐字节一致。候选只编译 Main 和实际测试单元，
0 错误、146 条已有警告，警告编号/文本/次数与上一节点相同；完整优化桌面
另实际运行。首轮 35b5 程序保留为编译结果，未作 UI 接受；随后去掉多选菜单
中不会显示的收藏预读，重建 c22f 并完成两主题运行。2612 个源文件及暂存
索引的当前/候选分别核对；212 个 Core/服务产品输入和保留程序哈希未改，
复用先前 Core 集成证据，没有声称新 Core 链接或新服务实现。

## Template sticker original Save As (TASK-281)

模板贴纸右键沿用固定 7.4.4 的 Save As... 和下载图标，放在 Copy Image 前；
现有贴纸包和收藏入口保留。保存原始 WebP/TGS/WebM 文件，不把解码帧导出为 PNG。
原件读取与 GIF 共用 checked_attachment_metadata，贴纸上限 2 MiB 且必须与规范
描述符大小相等；GIF 保留 8 MiB。随后仍走原 save_attachment、暂存下载器及
最终 SHA 校验。额外元数据读取有界，不新增导出器、协议或服务接口。

来源保护包含模板版本、消息 ID、完整媒体描述符、账号和窗口寿命。原生文件框
返回后和发布前仍校验当前来源；取消不增加下载记录，关闭来源后旧动作无效。
不支持真实快捷回复服务的预览入口保持禁用。下载索引的 private-template 表示
发起操作的 UI 来源；贴纸资产实际仍按现有目录/模板引用权限读取，不伪造聊天
或消息授权。Python 继续拥有资源权限和持久化，目录原件仍经 get_verified 校验。

共用原生 context_save 检查三种格式的菜单、图标、取消、原字节、下载索引、
草稿和完整模板不变，另核对整个账号贴纸库和关闭父窗口后的旧动作。原照片、
GIF 断言保留，父验证器从独立原件检查实际输出并保留原图。构建与运行结果见
当前交付计划；语音、圆视频、相册、完整贴纸包视觉和全部阶段仍需后续验收。
