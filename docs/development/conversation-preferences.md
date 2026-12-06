# Ordered conversation preferences

Pin, archive, mute and manual unread marks are private account preferences.
Python authorizes and persists them; `client_core` validates and projects accepted state without Qt.
Main, Archive and retained inactive accounts share their owning canonical model.
This contract does not grant membership or turn a local cache into authority.

## Canonical state

Existing mutation endpoints and payload fields remain unchanged. Successful
responses and owner-only `conversation_preferences_changed` envelopes may carry
an optional top-level `preferences_state` object:

```json
{
  "conversation_id": "conv_alice_bob",
  "user_id": "u_alice",
  "pinned": true,
  "archived": false,
  "muted_until_ms": -1,
  "version": 2,
  "unread_mark": false
}
```

Conversation descriptors carry the same optional object. The three old flag
fields remain for existing consumers. A missing or null optional descriptor
state is legacy metadata. A present malformed object cannot become a successful
canonical acknowledgement. Flags are exact booleans; versions are integral,
nonnegative signed-32-bit values; mute deadlines are integral milliseconds in
the exact JSON-number range. Identifiers are opaque nonempty strings.

A preference version belongs to one user and conversation. It is independent
of message history and unread-state versions. Changing pin/archive/mute must
not acknowledge missed messages, clear unread counts or advance their cursors.
Other participants never receive the owner's private preference snapshot.
Manual unread marks are reminders, independent of actual unread messages and
receipts. Their optional canonical field preserves legacy metadata compatibility;
a new mark-update ACK must contain it. See [manual unread](manual-unread.md).

## Transactions and persistence

Actual changes advance the version in the same durable transaction as their
flags. Failed saves restore both the flags and the previous version before
releasing the preference domain and persistence guard. No-op commands return
the current state without saving, advancing a version or emitting an update.
Wrong input types are rejected rather than coerced into an operation.
Version exhaustion fails without changing flags; it never wraps or restarts.

Automatic archive/mute effects of delivery or invitations use the same revision
and roll back with the triggering transaction. Archive policy reads contacts
and account settings, so its order is preferences, contacts, settings, then
persistence. Call history additionally owns its existing calls (when held by the
caller), membership and delivery domains before that sequence. Contact mutation
can resolve presence policy while holding its contact domain; taking settings
before contacts would create the inverse cycle. This is a scoped ordering rule,
not acceptance of the entire service lock graph.

JSON and normalized SQLite/PostgreSQL tables preserve preference versions.
Existing stores without the new rows start at zero. PostgreSQL schema version
35 creates the revision table; version 36 adds independent manual reminder rows.
Account deletion and the existing saved-chat or channel removal paths include applicable version rows in their cleanup and
rollback. Membership visibility and rejoin policy remain service-owned.

Mute values retain their absolute deadline semantics: zero is unmuted and
negative values mute indefinitely. Clock expiry needs no new mutation version.
Core may retain an original expired timestamp when equal-version normalized
metadata differs; consumers evaluate it against the current clock. The desktop
conversation menu treats an expired positive deadline as unmuted.

## Live updates and missed sync

The service sends the existing preference event to all owning account sessions,
including the initiating session. Its legacy payload remains archive/mute;
canonical pin state is in the optional private envelope snapshot. Independent
versions handle events or acknowledgements that arrive out of order.

`SyncCursor` appends `preference_version` with a zero default. The SDK sends a
separate `preference_versions` map through the existing sync API. When only that
watermark differs, the service returns a metadata-only conversation descriptor
with empty messages/changes and `full_snapshot=false`. It does not manufacture
message changes. Clients without the new cursor can receive repeated small
metadata deltas after versioned changes; their existing API remains usable.

Core merges only state for its current actor and an already known conversation.
Unknown peers cannot be created by a preference event. Older states and
conflicting positive equal-version states are ignored. Incremental and history
replacements preserve newer flags; only a fresh authenticated bootstrap replaces
cache authority. Positive accepted watermarks prevent legacy payloads from
undoing canonical flags. Cache decoding validates the separate version before
publishing the staged snapshot; older caches default to zero.

The owning AccountSession validates live provider identity, account scope,
actor and peer before settling an ACK. A successful older reply may complete
its operation without downgrading current state. Desktop presentation checks
remain separate: an old account's reply updates only its canonical owner and
private cache, even after switching views. Retirement invalidates that owner.
Legacy providers without typed state retain their existing behavior and do not
claim modern cross-device ordering guarantees.

## Verification boundaries

Run `scripts/validate_conversation_preferences.py` for real TCP, JSON/SQLite,
privacy, missing-delta recovery, automatic archive, strict input, write rollback,
no-op, version bounds, account cleanup and restart. The portable
`conversation_preferences_test` covers strict decoding, foreign/older/conflicting
state, independent cursors, history and transactional cache. The actual
`account_session_test` also exercises the SDK and retained owner through TCP.

Native `validate_desktop_account_runtime.py` cases `preferences`,
`preferences-race`, `preferences-archive` and `preferences-expiry` exercise actual
menu actions, inactive private cache, late ACK after switching, Archive and cold
saved-account recovery. Timed mute expiry checks the actual list role as well as
its menu action; a window-owned one-shot deadline refreshes list, channel header
and current details without replaying history or changing canonical timestamps.
Working tree and full-index candidate require independent
checks and current affected frames. Layout/resource changes are not implied.

These checks do not accept whole desktop pixel parity, inactive OS notices/calls,
unrelated whole-graph replacement, every provider/service, native Android/iOS or
Wallet. Manual unread reminders have additional requirements and evidence in
[their contract](manual-unread.md).

The earlier independently reproduced Qt 6.11.3/Windows WASAPI shutdown wait
remains an intermittent regression risk. TASK-165's current working tree and
independent index candidate completed the full native-audio postvisual workflow
with 130/130 scenarios and normal exits each; those passing runs do not establish
the intermittent issue's root cause or resolution. PostgreSQL runtime proof must
name an isolated local fixture or remain explicitly unverified.
