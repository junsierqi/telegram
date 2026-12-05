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

Cache-enabled recovery cases open the first snapshot with the owned native key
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

Authenticated project accounts route their cache file using the existing saved
account key: the full service connection and authenticated user ID. The login
email is not part of that key. The model namespace remains separate: new accounts
use the canonical account namespace, while valid imported accounts keep their
previous namespace so archive and download preferences remain attached.

The encrypted version-1 account catalogue accepts an optional `cache_scope` hint;
older records without it remain readable. The snapshot also carries its scope and
actor through the existing Core cache format. The desktop-only account-cache
adapter checks both before installing the model. It introduces no Qt dependency
in `client_core` and no protocol or server schema change.

An existing canonical file always wins, including an empty clear marker. A failed
canonical read blocks automatic writes and cannot fall back to an older snapshot.
Legacy publication preserves source bytes and refuses to replace an occupied
canonical destination. Plain imports are sealed before publication when a key is
available. Legacy TLS scopes omit verification policy, so ambiguous TLS imports
are retained without assuming a trust configuration. Explicitly empty cache bases
continue to disable persistence.

The focused `desktop_account_cache_test` covers routing, catalogue compatibility,
actor and origin isolation, protected import, canonical precedence, clear markers,
publication failure and retained source data. The native recovery driver adds an
externally verified email-change fixture and an explicitly declared legacy-file
fixture. Repeated real desktop processes must retain the pending ID, namespace,
archive preference and protected canonical file without resending. The locked
email case checks the credential gate on each restart. The external email fixture
is not acceptance of an email challenge or account-editor UI; those workflows are
verified separately.

Keyed text outbox entries add optional `send_request_id` to version 2. They retain
the complete original text send intent and never derive identity from body or
`local_N`. The portable loader rejects malformed keys, duplicate operation IDs,
foreign keyed owners or non-text keyed entries before replacing the model.
Interrupted keyed pending entries become explicitly retryable failed entries;
legacy unkeyed pending entries retain their old representation. Both ordinary
and scheduled sync preserve owned keyed outbox entries until acknowledged or
explicitly removed. Removed entries lose their operation key and cannot be
recreated by a late keyed completion.

The production desktop writes an enabled owned cache before starting a keyed
send/retry; storage failure keeps the composer and does not transmit. An
explicitly disabled cache has no restart guarantee. The portable outbox driver
uses raw JSON only as a fixture; the native outbox driver opens the actual
protected file and checks the restored operation against its owner/scope.


Snapshot decoding stages deletion markers, decoded rows, identity/selection and
allocator recovery in a temporary model. Existing scope and current-actor checks
still use the caller's identity. Only existing tombstones, the allocator high-water
mark and read-active flag are copied as decoding context; current message histories
remain untouched. A nonthrowing move publishes the result after every row validates.

A rejected late reliable-send intent must preserve the exact current snapshot and
borrowed message storage, including invisible deletion markers. It must not hide
a later valid authoritative message with the same ID. Successful loading continues
to merge existing deletion protection and recover the allocator; deleted data stays
deleted and read-active state is preserved. The portable text-outbox regression
distinguishes both deletion-ID and deleted-row paths from valid accepted snapshots.
