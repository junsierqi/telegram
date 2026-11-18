# Telegram UI fidelity and backend compatibility

## Product target

The desktop UI and supported interaction state transitions target faithful
Telegram Desktop behavior. The reference source is the sibling
`D:/code/tdesktop` checkout, including `intro/`, `info/`, `boxes/`, `history/`
and `.style` definitions. Screenshot resemblance and functional smoke are
separate acceptance dimensions; neither proves complete 1:1 parity.

The server and current wire protocol remain project-owned. Future access to
Telegram accounts must use a separate official-protocol connector. The custom
Python server is not a Telegram server, and custom RPC success is not evidence
of Telegram network compatibility.

## Implemented boundary

- `client/src/backend/backend_models.h` owns shared typed results and sync models.
  `transport::*` aliases preserve existing client source compatibility.
- `client/src/backend/chat_backend.h` defines the typed `ChatBackend` API,
  declared capabilities and provider factory. The live desktop stores this
  interface, not a concrete TCP client.
- `ControlPlaneClient` is the current project adapter. It translates project
  JSON requests/responses into shared models. Only `make_backend("project")`
  is installed; unknown providers, including `"telegram"`, return unavailable.
- The shared store header no longer imports TCP/network client implementation.
  Its legacy push consumer still accepts normalized JSON envelopes. This is
  a transitional event boundary, not a typed official-update integration.

The API currently includes project-specific account and remote-control tools.
An official connector must explicitly return unsupported results and declare
capabilities for domains it cannot provide; it must not silently route these
operations through the project backend. Auth challenge/QR states and true
broadcast-channel creation still need dedicated provider contracts.

## Identity and persistence

A desktop cache belongs to provider, transport/endpoint (including TLS server
name) and account. These identity values form an unambiguous JSON scope, hashed
into the cache filename and embedded in the file for ownership validation.
Wrong-owner and unscoped legacy files are never imported into a scoped session.
Legacy files remain untouched; the current backend repopulates a new cache.
Changing the authenticated user clears prior messages and cursors.

Delayed auth, push and operation results are checked against the active
session generation or client instance. Events received during initial sync
are buffered on the UI thread and replayed after the authenticated snapshot.
Shared-media consumers additionally guard peer, request and view context.
Heartbeat waiting is interruptible so disconnect does not stall the GUI for a
full heartbeat interval. Phone sign-in refuses to replace an authenticated
client in place; it requires a fresh dedicated authorization flow.

Remembered login stores endpoint/account metadata only. Legacy plaintext
`auth/password` is removed, and new passwords remain in memory. Restart requires
password re-entry until OS-protected session restoration is implemented.
A future connector owns its protected authorization/session store independently.

## Peer and synchronization semantics

Peer kind is explicit metadata (`user`, `group`, `supergroup`, `channel`, `bot`,
`service`) and is preserved through descriptors and caches. The current custom
server identifies created groups from durable roles and membership; names such
as `Proxy Chat` or `Official Bot` cannot change a peer's UI type or permissions.
Old descriptors without kind use only a limited participant-count fallback.
Screenshot reference peers declare their type in the fixture.

Custom sync reports `sync_mode` as snapshot or delta, per-peer `full_snapshot`
for authoritative cursor fallback, and removed conversation IDs for requested
peers that no longer exist or are no longer accessible. The store replaces
full snapshots and removes tombstoned peers without recreating the selected
conversation. Omitted unchanged delta peers are not treated as deletions.

Custom change-version integers are not Telegram `pts`, `qts` or `seq`. Official
update recovery state must stay opaque and provider-owned. Telegram peers use
typed identities and can require access hashes; adapters must preserve their
64-bit IDs as opaque strings and namespace them by provider/account rather than
coercing them through floating-point JSON or sharing local-server identifiers.

## Remaining official connector work

A TDLib-backed client-side adapter is the intended candidate because it can own
authorization challenges, update recovery, files and Telegram session storage.
No TDLib dependency or official connector is currently installed or validated.
Required follow-up includes normalized typed update events, auth state-machine
interfaces, capability gating throughout advanced tools, provider-owned recovery
and file handles, and mapping official peers/messages without identity loss.

Reference evidence is local: official `mtproto/scheme/api.tl` separates peer and
input-peer constructors and declares authorization/update APIs;
`data/data_peer_id.h` models typed peer IDs; `intro/intro_phone.cpp` validates
phones and advances to a code step; `intro/intro_qr.cpp` exports real expiring
login tokens. Decorative screenshot QR fixtures are never production login.

## Verification and limitations

`app_desktop_store_test` covers the adapter factory, legacy aliases, ownership
isolation, opaque large IDs, explicit peer persistence and authoritative sync.
`validate_backend_contracts.py` exercises the real custom server descriptors,
full/delta fallback and access-removal semantics. `validate_desktop_ui_workflows.py`
operates actual Qt controls against a disposable TCP server.

These checks do not establish complete pixel equality, real SMS/QR sign-in,
production provider integrations, or official Telegram connectivity. Those
items retain separate acceptance requirements and cannot be inferred from a
green functional smoke or a broad screenshot tolerance.
