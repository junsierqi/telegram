# Durable message reactions

The existing `message_reaction` request remains a toggle for the authenticated
actor. Successful `message_reaction_updated` replies and recipient events keep
their existing fields, sorted reaction summary and conversation change cursor.
Participant, visible-message, deleted-message and call-card restrictions are
checked before mutation. No protocol or storage migration is required.

`ChatService.toggle_reaction` uses the existing delivery lock and message-save
transaction. It copies the reaction mapping and the selected emoji's member list
before changing them. The transaction's shallow previous-message snapshot can
therefore restore both the message and its change cursor/log if persistence
fails. Other users and other emoji lists retain their values. A failed save
returns the existing structured `unknown` error; recipient fanout happens only
after successful persistence. Retrying a reported failure applies the intended
toggle rather than reversing an uncommitted in-memory mutation.

Run `python scripts/validate_message_reactions.py` for real owned TCP/JSON/SQLite
coverage of failed addition/removal, unchanged durable data/cursor/log, no failed
recipient event, successful retry/reload, concurrent actors and access/input
restrictions. Changed-state write failures and owned users are explicit test
fixtures. `verify(pg_dsn=...)` supports an independently owned PostgreSQL test
database. Existing call-message and desktop workflow regressions cover the call
restriction and actual desktop/SDK reaction path.

This transaction repair does not implement reaction or poll-vote notification
preferences, notification delivery, custom tones, or full desktop UI parity.
