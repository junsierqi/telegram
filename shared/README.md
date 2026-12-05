# Shared contracts

This directory contains existing cross-language protocol declarations under
`include/shared/protocol`. Coverage is partial; these C++ headers are not an
implemented schema generator or the sole authoritative specification of every
current Python/C++ payload.

The current source of each wire mapping must be traced through the C++ transport
codec and Python protocol/service implementation. Domain snapshots and UI view
models may differ from wire DTOs; keep explicit, tested mappings rather than
merging similarly named structures mechanically.

The [architecture baseline](../docs/architecture/core-boundaries.md) defines the
current contract inventory and architecture-first validation order. Record
identity/scope, errors, optional capabilities, numeric ranges and units,
pagination/sync, idempotency, revisions and compatibility before extending APIs.
Client-supplied identity fields never grant server authorization.

The common C++ client core can serve multiple frontends while Python remains the
authoritative service. The project protocol and the future official Telegram
adapter keep separate wire/authentication mappings. Client caches, runtime
service databases, platform resources and skill ledgers do not belong here.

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
