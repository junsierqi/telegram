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
