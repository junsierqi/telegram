# Conversation unread state

Python owns unread counts, read markers, visibility and durable ordering. Clients
use canonical counts even when the read target is outside their loaded history.
This contract extends existing conversation events and read requests; it adds no
read-permission grant, login identity rule or second service counter database.

## Wire and authority

Successful read responses and conversation-bearing pushes may include an optional
top-level `unread_state` object:

```json
{
  "conversation_id": "conversation-id",
  "user_id": "recipient-user-id",
  "unread_count": 1,
  "version": 12,
  "last_read_message_id": "opaque-message-id"
}
```

The server computes each recipient's state under membership, delivery and
persistence guards. Count excludes own, deleted, scheduled and actor-hidden
messages, using the same calculation as synchronization. Removed or inaccessible
conversations have no unread metadata. An actor-hidden marker is not published.
The event actor can be another participant; `unread_state.user_id` is always the
receiving account, never that participant's private unread count. Request fields
cannot set this state. A failed durable write publishes no successful read state.

`version` uses the durable conversation change sequence. Ordinary delivered
message batches advance it in their existing transaction, with message/change
rollback on failure; replayed sends do not advance it. Scheduled delivery and
other mutations keep their established sequence updates. A batch state covers all
its messages, so repeated event bodies must not add the count again.

Legacy responses omit the object entirely. Existing required envelope/payload
fields and `mark_read` remain available. This optional extension does not imply
that older servers or other providers implement authoritative unread state.

## Shared C++ and desktop

`ConversationUnreadState` and `ConversationReadResult` are Qt-free Backend models.
`mark_read_with_state` adds a typed operation; the established `mark_read` stays
unchanged. The SDK checks the successful read's actor, session, conversation and
canonical marker. Present but malformed/mismatched state is an error, not an
authoritative success. The shared parser accepts finite nonnegative integral
counts in the exact JSON-number range and bounded integral versions, never
booleans, fractional values or numeric strings.

ChatStore keeps `unread_state_version` separately from `sync_version`. Count-only
state cannot acknowledge missed messages or edits. Payload bodies still merge,
but an old body's local unread effect is restored to the already newer canonical
count. Own marker and count do not move backwards on old read state. Incremental
and history responses cannot replace newer unread state with an older count.
The existing visible-selected-chat suppression remains a local view policy.

The cache codec persists the watermark; older caches default it to zero. A fresh
authenticated full bootstrap can replace a cached watermark, because local cache
data cannot overrule live server authority. This does not change unrelated
whole-graph full-snapshot replacement or account/cache ownership rules.

Desktop and Archive consume typed read state only after their existing provider,
actor, scope and generation checks. Older no-state providers use the conservative
latest-known-target fallback; they do not claim support for authoritative
partial/unloaded-history counts. Future native mobile frontends can consume the
same SDK/Core models without Qt.

## Acceptance boundaries

Persistent service tests cover real TCP recipient privacy, partial/full reads,
monotonic duplicates, read/send write rollback, durable reload and owned session
cleanup. Portable Core tests cover actual other-device delivery/read, a delayed
typed read acknowledgement after a newer real message, old/duplicate/malformed
state, unknown local history and cache compatibility. Native cases exercise an
inactive account read from another device and a held real desktop read response
released only after newer delivery is visible in the actual window.

Actual working tree and full-index candidate need separate builds and regression.
These contracts do not accept whole desktop pixel parity, OS notifications/calls,
unrelated history replacement, official-provider completeness, native mobile or
Wallet. Existing recovery, private cache, pending outbox and service permission
assertions remain required.

Unread-state projection can run from callbacks inside existing call/history
transactions. Membership and delivery guards are reentrant and always acquired
in that order before persistence. This prevents nested snapshot self-deadlock
and the competing membership/delivery cycle. Deterministic service fixtures
exercise both the production call-history guard and a history-reopen callback
with a competing membership worker, in addition to real TCP workflows.

The aggregate badge fixture establishes Bob's seeded inbox baseline through the
actual desktop read command and checks the durable marker/count independently.
Ordinary visible-history acknowledgements use a per-account portable queue.
The desktop observes the latest incoming message only in an active visible
ordinary Main or Archive timeline at its loaded bottom. Hidden, minimized,
locked, scrolled older history and scheduled-message views cannot authorize a
new read. Synthetic local badge fixtures cannot authorize a network request.

The queue coalesces paints and targets, keeps one request in flight, retries
transient failures with bounded backoff and rejects replies from forgotten
conversation epochs. An already observed read may finish after switching away;
its response settles only its owning account. The service owns the durable
marker and unread count. Older authoritative responses cannot clear newer unread
state. Pending queue intent is in memory; it is not a durable service receipt.

The local loaded-tail guard excludes a known missing cached tail. The synced
conversation descriptor has no separate remote history-head field, so this does
not establish complete remote history coverage. No wire field is invented.
Validation must check real request records and SQLite, including write rollback,
retry and late replies. The separately retained intermittent configured animation
preview failure remains open; this workflow does not claim to repair it.
