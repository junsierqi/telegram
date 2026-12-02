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
fails visibly rather than being partially deleted. Retry of a lost delete reply
is not made idempotent by this protocol extension; do not claim that acceptance.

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
