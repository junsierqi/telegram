# Chat cache recovery

`client_core` owns the portable `ChatStore` state and codec. Qt storage adapters
own filesystem locations and atomic writes; platform frontends own protected
storage and local lock handling. The Python service remains the authority for
accounts, permissions, messages and durable service data.

The existing version2 cache preserves pending text and attachments, local message
IDs, reply references, send options and deletion tombstones. Reopening a snapshot
must not let new pending work overwrite those saved IDs. Both text and attachment
creation use one private allocator. Loading recovers the largest representable
local number from messages and deletion IDs; allocation checks live/deleted IDs
and guards the numeric limit before incrementing. Opaque and out-of-range IDs stay
unchanged. No new serialized counter or wire field is required for older caches.

Full synchronization replaces server-backed history while retaining the current
actor's local pending or failed text and attachments in conversations still returned
by the server. Per-conversation replacements use the same rule. Exact authoritative IDs,
removals, deletion markers and scheduled-message boundaries take precedence;
retained local work does not increase unread totals or replace the last delivered
message. It remains undelivered and is never automatically resent.

The native `cached-pending` and `cached-pending-locked` recovery cases explicitly enable an absolute
cache base inside its temporary artifact directory; canonical parent checks reject
escaping paths. It also records that the owned pending ID was loaded before the
verified full replacement. Other preview/workflow cache
I/O stays disabled. This case uses the actual Send control and protected file, an
explicit service interruption before mutation, process restart and verified saved
session recovery. It checks the exact local ID/body and the absence of server or
SQLite delivery. The locked variant also checks that no credential recovery occurs
before the actual local passcode is entered. These checks do not establish lost-ACK
reconciliation or safe resend.

A local pending ID identifies one client state entry. It does not authenticate a
user or make a server send request idempotent. Failures and ACKs target the exact
local ID. Server request idempotency remains a separate service contract.

`chat_store_core_test <owned-cache-path>` exercises real file and stream recovery,
text/attachment additions, precise failure/ACK, multiple conversations, opaque and
maximum-looking IDs, deletion exclusion and cleared state. `chat_cache_test
<owned-directory>` also reopens the native cache in a separate process and adds a
new message while preserving the earlier failed pending message. These are state
and storage tests, not acceptance of the complete desktop offline UI.

Authenticated actor/origin cache identity, safe legacy migration, protected-cache
recovery, clear-cache no-resurrection and actual cache-enabled desktop/service
restart workflows require their own acceptance. Ordinary desktop workflow tests
that disable cache I/O do not prove those paths. Preserve original legacy files,
existing canonical snapshots and explicit clear tombstones when adding migration.

The desktop frontend uses Qt platform application-data storage by default; explicit
cache bases retain the existing scope-hash suffix, and an explicitly empty base
disables persistence. Preview/workflow I/O remains disabled except for the owned
recovery fixture. The native cache-storage fixture uses its own absolute data,
legacy and settings roots and never opens a network connection.

Protected snapshots use the same nested-directory and atomic replacement policy
as plain snapshots. Migration stages original bytes, then the frontend validates
the exact scope and its protection key before publication. Encrypted data is
opened only in memory; staged and published protected bytes remain sealed.
Missing/wrong keys, damaged data and foreign scopes cannot publish a destination.
Legacy sources remain untouched and existing canonical destinations always win.
The original plain JSON format, including surrounding whitespace, remains readable;
an active key reseals a successfully loaded plain snapshot.

Clear Local Cache keeps the active in-memory model and writes an empty scoped
snapshot. With an active key that tombstone remains protected. Atomic failure
retains the previous file; retained legacy files cannot replace a clear tombstone.
This clears the persisted local snapshot, including local pending work: a separate
durable outbox/clear policy and safe resend still require their own acceptance.

`validate_desktop_cache_storage.py` drives the actual frontend save/load/import/clear
adapters and platform encryption under owned temporary roots. Its seeded model is
a filesystem fixture, not evidence of service integration or complete UI parity.
The separate cached-pending recovery cases cover real Send/SDK/service/process
restart and the local passcode gate.

Authenticated activation initializes the existing account protection key before
its first cache save. This avoids leaving a plain initial snapshot on disk until
a later send or shutdown. A native first-login observation reproduced that gap
with only Alice authenticated, the key record present, and Bob's authentication
held before mutation while the window remained open.

Both cached recovery cases now open the first snapshot with the owned native key
and check its exact scope, Alice actor and current model immediately after primary
login, before adding Bob, sending or exiting. The driver retains the sealed first
snapshot and hashes alongside the existing protected pending/restart proof.
This preserves the existing unsupported-platform/key-creation failure policy;
it does not claim universal encryption on platforms without protected storage.

The dedicated native account-recovery test enables the existing production toast
path. Its replacement-write-failure case checks the real error label is visible
with settled opacity and that the old vault file is retained, then verifies logout
retires the active account and preserves the other one. The hidden debug status
summary is not the user-facing error indicator. Other generic workflow tests keep
their existing toast suppression; no new feedback framework or public API is needed.
