# shared

Shared protocol and model placeholders used to keep client and server aligned.

Current scope:

- control-plane message type vocabulary
- future shared schemas for auth, chat, presence and remote-session negotiation

## Project privacy contracts

The project backend exposes separate authenticated settings for presence, calls,
forwards, profile photos, bio, incoming messages, voice messages and birthdays.
The owning session supplies the account and update revision. Reads return the
current revision, and a stale update returns the domain's conflict error. The
[C++ backend interface](../client/src/backend/chat_backend.h) exposes typed results
and the [Python wire implementation](../server/server/protocol.py) defines the
project request and response names.

Presence, calls, forwards, profile photos and bio support account and group
exceptions. Current responses include `always_group_ids` and `never_group_ids`.
An omitted update field preserves existing group exceptions, and an empty list
clears that side. A group must contain the owner and the affected user when a
rule is evaluated. Direct account exceptions take precedence over group
exceptions, and a deny group takes precedence over an allow group when both
apply.

Personal profile and privacy queries remain authorized on the server. Presence
can return a coarse time without an exact timestamp. Exact private read times
use a separate query. A hidden forward includes a display name without an
original message, conversation or sender identifier. Profile photo downloads
enforce the same permissions as the profile query. See
[service data coverage](../docs/architecture/service-data-coverage.md) for the
desktop and persistence evidence.
