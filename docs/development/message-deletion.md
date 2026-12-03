# Ordinary message deletion

This feature is being developed through the service, portable core and desktop.
The component milestone below is distinct from desktop integration acceptance.
The desktop confirmation flow is connected for the tested ordinary own/shared
deletion paths below. Wallet and native mobile acceptance remain separate.

## Additive contract

`message_delete_batch_request` accepts:

| Field | Rule |
| --- | --- |
| `conversation_id` | Nonempty opaque UTF-8 identifier, at most 256 bytes, no NUL |
| `message_ids` | 1–100 distinct identifiers with the same byte/encoding rules |
| `for_everyone` | JSON boolean; numbers and strings are rejected |
| `request_id` | 32 lowercase hexadecimal characters; identifies this account's operation |

`message_delete_batch_response` echoes the conversation, range and request ID,
and supplies `deleted_message_ids` for the complete selection. The C++ provider
requires all these fields and the exact ID set. A partial, duplicate or unrelated
confirmation is an error; it must not clear the pending request ID.

The old `message_delete` request and `message_deleted` response remain unchanged.
The new optional `ChatBackend::delete_messages` virtual is appended after existing
virtual declarations. Unsupported providers return an error. `client_core` stays
a Qt-free static library; the provider owns its transport and pending mutations.

## Authority and durable changes

The authenticated session supplies the actor. Client fields do not grant rights.
Every requested ordinary message is checked before changing any message.
Scheduled messages continue to use their separate queue APIs.

- Own-only deletion uses the existing account-owned `ConversationHistoryView`.
  It hides selected messages from that account's history, search, unread count
  and attachment authorization. Other participants retain their messages.
  Another visible reference may still authorize access to the same attachment.
- Shared deletion keeps the existing sender/channel-manager rules. It does not
  introduce an incoming-private-message revocation capability. Current-message
  bodies and structured media are replaced by minimal tombstones; prior changes
  for those messages are removed before adding deletion changes.
- Own-only deletion is supported for the service's user/group conversation kinds.
  The new API does not grant channel subscribers additional deletion rights.
- All changes, history versions and the receipt use one durable save. Failure
  restores messages, views, changes, attachment metadata and receipt state.
  `persistence_guard` prevents a concurrent durable snapshot from saving the
  transaction before it commits or rolls back.
- Shared attachments survive while an undeleted message references them. Removing
  the last reference removes their authoritative index entry and requests blob
  cleanup. This is not a claim of secure disk erasure or complete garbage collection.

The lock order is chat membership, chat delivery, account settings, persistence.
The legacy account-feature update also takes account settings and persistence
before reading its old value, and restores that value on save failure. Otherwise
its read/modify/write could overwrite a concurrently committed deletion receipt.
Own-only push notifications go to the actor's other sessions. A narrowly scoped
fanout option allows deletion tombstones through the account's hidden-message
filter; it does not bypass that filter for messages containing content. Shared
notifications follow participant fanout. The origin applies the batch ACK.

## Uncertain replies

The portable provider uses the existing bounded `MutationRequestCache` for both
message and call-history deletion. Keys include the actor, operation, conversation,
canonical selection and range. Reordering a retry does not create a new request ID.
The cache keeps at most 256 pending operations and 16 MiB of keys per provider.
It remains an in-memory cache, not a durable client outbox.

The service stores a content fingerprint and timestamp in that account's existing
`account_features.message_deletions`. Receipts live for seven days, with at most
4096 live entries per account; expired entries are pruned on the next successful
operation. They contain no message bodies or credentials. Conflicting reuse of
an ID fails before mutation. A matching receipt acknowledges the original
selection without saving again, including after service restart. There is no
unbounded retry promise beyond the retention window.

## Verification

Build `message_deletion_test` from the root or independent `client/core` project,
then run:

```powershell
python scripts/validate_message_deletion.py --binary <message_deletion_test.exe>
```

The service checks use owned TCP connections, JSON/SQLite files, accounts and
ports. They cover private multi-session pushes, other-account visibility,
search/unread/attachment filtering, authorization, scheduled-message rejection,
atomic save rollback, shared attachment lifetime, receipt conflicts/limits/expiry,
concurrent snapshot blocking and a separately spawned service process restart.

The current C++ provider/cache checks exercise ordinary operation and confirmations
with a partial/duplicate ID set, wrong range/type/conversation/nonce or missing
nonce. A handler belonging only to the fixture drops a successful reply **after**
commit and leaves the connection usable for retry. The fixture verifies stable
request IDs and unchanged service versions on receipt replay. Without `--binary`,
the script explicitly leaves the C++ portion unverified.

Original development observations remain local:

- `artifacts/message-deletion-initial-integration.log`: own deletion initially
  suppressed its own other-session notification through the hidden filter.
- `artifacts/message-deletion-private-push-integration.log`: a later assertion
  reused the preceding fixture's database and therefore inherited hidden rows.
  Scenario stores are now independent; this was not a global-fanout defect.
- `artifacts/message-deletion-attachment-snapshot-integration.log`: a C++ shared
  deletion failed under the initial 700 ms general-purpose fixture timeout,
  without recording its error code. A subsequent diagnostic basic run passed.
  Its cause is unresolved. Normal fixture operations now use the established
  five-second integration timeout; only the deliberate lost-reply case uses
  700 ms. Damaged-ACK tests require `bad_response`, so a timeout cannot pass as
  proof that a malformed confirmation was rejected.
- `artifacts/message-deletion-account-update-original.log`: two actual TCP
  connections and a controlled read/modify barrier reproduced an account update
  overwriting a committed receipt. The same fixture passes after serializing
  account-feature updates; its failed-save case also preserves the prior receipt.

Later passing runs do not establish the cause of the uninstrumented failure.
No desktop, production deployment, official-provider or native-device acceptance
is inferred from these component checks.

## Component milestone evidence

The actual working tree passed a complete no-Qt root build. The complete-index
candidate separately built the independent `client/core` project. Both passed
the integration script with JSON/SQLite, real fixture blob directories and their
current C++ binaries. A separately initialized PostgreSQL 16 cluster also passed
private/shared deletion, attachment lifetime, concurrent account updates and
Windows C++ ordinary/lost-reply cases for both source snapshots. Its fixture
stops only the cluster it created.

Local evidence includes `message-deletion-{worktree,candidate}-filesystem-final-integration.log`,
`message-deletion-owned-postgres.log`, the two core build logs and candidate identity
verification. Existing message operations/attachments/history/call receipts passed,
along with current C++ restart/history-scope/call-batch and pending-mutation tests.
Desktop presentation remains unchanged at this component milestone; its integration
and final overall regression remain required.

## Desktop integration

The project adapter declares `message_batch_delete`; its confirmation and selected
message actions use the atomic API for own/shared deletion. That capability is a
client route, not server permission. Providers without it retain their existing
single-message behavior and unavailable own-only feedback. The project route
does not silently fall back after an uncertain batch result.

First submission validates the visible immutable targets. After a batch attempt,
retry can use those original IDs even if authoritative sync has already removed
the rows. Provider, generation, actor, account scope and current-chat guards still
apply. A real desktop fixture reproduced the original failure after a successful
commit, dropped reply and sync: the confirmation refused its own retry before
dispatch. Evidence is in `desktop-message-deletion-worktree-initial-ui.log`.

`validate_desktop_message_deletion.py` drives the actual confirmation buttons and
selection over owned TCP/SQLite state. It uses a new temporary settings directory
for each run and exports only screenshots and noncredential verification metadata.
Its held-reply case injects a replacement UI context to check callback ownership;
this is not acceptance of the complete native account-picker/sign-in workflow.
Neither the fixture nor dialog screenshots establish full-page pixel parity.

The actual working tree and independent complete-index candidate each passed:

- Real desktop cancel, incoming own-only, remembered outgoing own-only, complete
  shared selection, failed-save retry, committed lost-reply recovery after sync,
  held-reply context guards, other-session delivery and SQLite reload.
- Existing dark Calls/menu preview checks, real Calls history/retry checks,
  message-anchor navigation and cold device/account session-end scenarios.
- All 130 overall desktop/service workflow scenarios on Qt 6.11.3.

Both desktop binaries were rebuilt independently. The shared-interface change
also passed a no-Qt working-tree build, independent candidate core build and a
rebuilt host mobile bridge's four actual TCP/lifetime checks. These host checks
do not establish Android/iOS device acceptance. The protected user preview
executable was neither replaced nor closed.

Evidence is under `artifacts/desktop-message-deletion-*`; each dedicated UI
verification records its source/binary hashes, matching compile/runtime Qt,
isolated settings and screenshot hashes. `delete-result.png` captures the normal
confirmed deletions before the separate held-reply context-invalidation case.
The original failed retry remains in the initial UI log; it is not replaced by
the later positive evidence. The broader intermittent issues documented in
`desktop-integration-known-issues.md` remain unresolved.
