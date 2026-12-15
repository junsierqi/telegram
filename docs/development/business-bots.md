# Business bot connection configuration

TASK-306 / REQ-60 supplies the connection prerequisite within desktop stage one
and Python service stage two. The current task's accepted evidence remains in
the idea-to-code ledger. Automated delegated actions remain unavailable.

The service owns one private, revisioned configuration per account under
`account_features.business_bots`. `business_bots_get_request`,
`business_bots_lookup_request` and `business_bots_update_request` require an
authenticated account. Updates store the selected bot, requested 15-bit policy
and recipient include/exclude rules, with mandatory view bit, Premium checks,
optimistic conflict detection, no-op handling and durable save rollback. Owner
devices receive invalidation hints; they read authoritative state again.
Disconnect remains possible after Premium expires. Account export includes the
owner's configuration. Account deletion scrubs bot and recipient references.

Trusted registrations are an operator-supplied JSON file, via
`--business-bots-file` or `TELEGRAM_BUSINESS_BOTS_FILE`:

```json
{"version":1,"registrations":[{"user_id":"existing_service_user_id","owner_user_id":"","supports_business":true}]}
```

The default source is empty. The file is bounded to 1 MiB and 120 unique typed
records. Entries must resolve to existing public service users with usernames;
their role is never inferred from a username suffix. An optional owner identity
must also remain valid. Lookup returns at most three identities, ordered by
exact username, owned results and then other registered results. This registry
is a trusted local service source, not Telegram Bot API discovery.

Every settings response explicitly reports `configuration_available=true` and
`execution_available=false`. The stored permission bits are requested policy;
they grant no chat access, message sending, gifts, Stars or account actions.
Delegated event delivery/action execution, per-chat pause/remove controls and
all permission consumers are required subsequent work. External providers,
payments, mobile platforms and full-page visual parity are not accepted here.

The optional SDK remains Qt-free. Unsupported older services return an explicit
`unsupported_provider` result. Strict decoding rejects malformed complete replies
without retaining partial identities or policy. The native page reuses existing
controls with asynchronous typed load/lookup/save and owner/session fencing.
Failed writes trigger authoritative readback. A lost reply can be resolved
without repeating the update; unresolved writes keep the draft and offer Retry
or a real confirmation before leaving. Private hints preserve dirty drafts.

Reproducible checks are `scripts/validate_business_bots.py` (optionally `--sdk`
and `--evidence-dir`), `business_bots_sdk_test`,
`scripts/validate_desktop_business_bots.py` and the server entrypoint suite.
Registry/Premium/fault/retirement data are explicitly owned fixtures; API,
typed transport, native widgets and JSON/SQLite persistence use product paths.
Malformed-reply checks require healthy controls and witnessed replacements.
Runtime acceptance, screenshots and remaining limitations must be read from
the current task evidence rather than inferred from the existence of tests.
