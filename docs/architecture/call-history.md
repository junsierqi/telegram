# Calls history grouping and deletion

Reference behavior comes from the pinned Telegram Desktop 7.4.4
`calls/calls_box_controller.cpp`. Adjacent records share a row when their peer,
local calendar day and direction match. Voice/video is not a grouping boundary;
the newest record supplies row metadata. The request expression uses a limit of
100 without an offset and 20 with an offset, despite the local constant names.
The reference list requests older records as it is scrolled.

## Shared core and desktop

`calls/call_history_groups.h` is Qt-free. Frontends supply local calendar days
and preserve newest-first service ordering. Groups retain every opaque call ID
for deletion, deduplicate identical page entries, reject conflicting identifiers,
and preserve adjacency. Time-zone/calendar conversion remains a frontend concern.

The desktop retains raw records while rebuilding grouped rows across page
boundaries. It fills a short grouped viewport automatically, then loads older
records at the bottom. Successful pages do not add a Load More footer; failed
requests expose Retry. In-flight older-page requests do not overlap. A refresh
supersedes stale page callbacks using the existing revision/account guards.

## Python service and provider contract

The existing `call_history_delete_request` accepts optional `call_ids` for one
atomic selection. It is mutually exclusive with `call_id` and `delete_all`.
A batch contains 1 to 10,000 unique, nonempty identifiers of at most 128 UTF-8 bytes.
All selected records must be visible to the authenticated account before any
mutation. Account-only and Delete for everyone retain their existing meanings.
One failed durable save restores every selected record. Private change events
are emitted only after a successful save. Single-record and Clear All entry
points retain their original method signatures and behavior.

The provider's `delete_call_history_entries` verifies that the acknowledgement
contains exactly the selected identifiers. Unsupported providers return the
existing unsupported-provider result. A group exceeding the bounded batch size
fails visibly rather than being partially deleted. Batch requests now support account-owned durable receipts for uncertain replies;
the details and bounded replay window are described below.

## Verification and remaining work

Portable grouping tests cover adjacency, day/direction changes, page boundaries,
repeated records and conflicting IDs. Live TCP tests cover JSON/SQLite permission
checks, mixed selectors, batch rollback, private pushes and restart. A typed C++
fixture rejects a deliberately incomplete acknowledgement before applying a real
selection, including the owned PostgreSQL integration path. The dedicated
desktop workflow uses 130 owned durable fixture records, crosses the 100/20 page
boundary, cancels a confirmation, rejects an old-account action, injects one
failed save, retries a 110-record group, and checks persistence and peer isolation.
The fixture records do not substitute for the separate real-call lifecycle tests.

This slice does not establish complete Calls-page parity. In particular, our
service history does not yet link to a persisted chat call-action message, so
Show in Chat cannot navigate to the reference's exact message anchor. Conference
messages, group/channel call administration and full-page visual acceptance also
remain open. Android/iOS can share grouping and service behavior but still need
their own UI acceptance. Wallet remains stage four.

Local verification passed for the working tree and complete isolated candidate:
the dedicated 110-record desktop case, typed partial-ACK protection, legacy call
history, shared-core process/SQLite recovery, and 130/130 desktop workflows each.
The overall workflow retained all three real call IDs in two grouped rows; its
former one-record/one-row assertion was updated without dropping ID, direction,
ordering or cancellation checks. JSON/SQLite and owned PostgreSQL batch tests
also passed, including the Windows C++ provider talking to Python/PostgreSQL.
The shared grouping header passed standalone GCC and the no-Qt MSVC targets.
Screenshots under `artifacts/call-history-*-final-evidence` show the count and
visible failed-save retry. These results do not close the separately documented
intermittent Business Hours issues or establish complete Calls-page parity.

## Uncertain replies and deletion receipts

The shared provider keeps a bounded `MutationRequestCache` of account/selection
keys and random operation identifiers. Uncertain transport, storage or malformed
responses retain the identifier for retry. Confirmed completion releases it; a
late completion cannot erase a newer operation. Existing public delete method
signatures stay unchanged. The cache is Qt-free and keeps at most 256 pending
operations and 16 MiB of encoded keys/identifiers per provider instance.

The service's optional `request_id` binds a deletion to the authenticated account
and a SHA-256 fingerprint of its canonical selected IDs and Delete for everyone
flag. Matching replay confirms the previous selection even after records have
been removed. Reusing the identifier for a different selection fails. Receipts
are stored in the account's private service metadata in the same save as deletion;
account removal removes that metadata. Receipts contain hashes and timestamps,
not a copy of the deleted call contents. The replay window is seven days, with
4096 live receipts per account. Expired entries are pruned on a subsequent commit;
capacity exhaustion fails before mutation. This does not give legacy providers
that ignore the optional field durable replay semantics.

`InMemoryState.persistence_guard()` lets a caller hold snapshot serialization
across mutation, save and rollback. The caller owns rollback. Call-history
completion and deletion now use it; ordinary full-state saves also take the same
lock. A controlled two-thread fixture reproduced a concurrent snapshot persisting
an uncommitted deletion before this guard, then verified that the snapshot waits
for rollback. This is not a claim that every other service mutation has been
audited for the same guard contract.

The desktop fixture first fails a save, then discards a committed successful
reply, then retries the same selection. The confirmation stays open until the
receipt is confirmed, and the retry does not perform another save. Separate
fixtures cover account ownership, fingerprint conflicts, JSON/SQLite reload,
actual process restart, expiry, capacity and concurrent snapshot isolation.


### Call-action message requirements still open

Pinned source `bf4f714036f21c750d535dab199c811b3f9bfdd4` provides the following
implementation constraints, rather than a generic text-message substitute:

- `calls/calls_box_controller.cpp`: row navigation targets the newest call-message
  ID. The context action targets the selected row's message. Clearing history
  uses DeletePhoneCallHistory and removes the returned chat-message IDs as well.
- `data/data_media_types.cpp`, `MediaCall::Text`: the visible label depends on
  direction, voice/video and missed/busy/finished state. `allowsForward()` is
  false. `history/history_item.cpp`, `canPin()`, rejects call media.
- `history/view/media/history_view_call.cpp`: the card uses the message date and
  call duration; missed/busy calls have no duration. Its private-peer activation
  preserves the card's video flag. This differs from the Calls-list right action,
  which invokes `startOutgoingCall(user, {})` and starts voice.

Our service must create a trusted structured call event with a stable conversation
and message ID as part of call completion. Own/shared history deletion, ordinary
chat-message deletion, sync, account removal, export and restart must agree about
visibility. Shared-core DTOs and cache serialization must preserve the event;
frontends must render its state and navigate to the exact message. User-provided
message text must not be accepted as a trusted call event. These are pending
implementation and integration requirements, not completed acceptance items.


Receipt verification passed on the actual working tree and the complete indexed
candidate: the dedicated desktop lost-reply workflow, shared-core recovery,
legacy and batch contracts, and 130/130 overall desktop workflows for each.
Artifacts use `receipt-{worktree,candidate}-final-*.log` and the corresponding
receipt evidence directories. The owned PostgreSQL run also passed Windows C++
to Python/PostgreSQL receipt replay and concurrent snapshot rollback. Standalone
GCC and no-Qt MSVC verified the portable pending-request cache. These results do
not close the existing intermittent Business Hours issues documented separately.


## Calls-list voice redial

The right-hand Calls-history action now starts voice, matching pinned
`BoxController::rowRightActionClicked`. A video row retains its video icon as
historical information. Chat call-card video redial remains a separate pending
implementation; this change does not make the default universal to all call UI.
The owned desktop fixture clicks a video row's actual right-hand hit target,
checks the live service's `audio` ringing state and unchecked camera, hangs up,
and verifies the new audio result after SQLite reload. Both the actual working
tree and complete indexed candidate passed this case and 130/130 overall desktop
workflows. Logs and screenshots use `artifacts/calls-redial-*`.
