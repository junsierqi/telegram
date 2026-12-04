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
schedule and normalized formatting. Changing any of these while reusing a key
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
separate fixtures. Persistent `client_core` intent identity and actual desktop
Retry, legacy pending policy, attachments and outbox-clear acceptance remain
required follow-up. Transport tests do not accept those UI or durable Core flows.
