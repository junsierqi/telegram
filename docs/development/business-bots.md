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

## Owner per-chat controls

TASK-307 / REQ-61 extends the same desktop/service feature with authenticated
`business_bot_chat_get_request` and `business_bot_chat_update_request` operations.
Python resolves the actual ordinary private peer from conversation membership;
clients cannot substitute a peer ID or another account. Group/channel/self/bot
conversations are rejected. No history or credential is returned by these APIs.

The existing connection recipients remain canonical. Remove adds the peer to
their exclusion list; exclusion takes precedence even when the last explicitly
included peer is also retained. The existing100-user exclusion bound remains,
with an error on overflow. This internal restriction can remain available after
Premium or trusted registry capability loss, without allowing ordinary settings
edits to bypass their original gates. New/existing and contact categories follow
the established project Business automation history/contact classification;
these are not claims about external Telegram server selection semantics.

`account_features.business_bot_chats` contains only the selected bot ID, a pause
revision and paused user IDs. Both configuration and pause revisions are required
for mutation. Pause/resume, no-op, conflict and guarded save rollback are private
to the owner. Changing or disconnecting the bot retires old pause state in the
same save. Remove updates canonical exclusions and clears that peer's pause in
one save. Export includes the owner's pause policy; account deletion removes
references in the existing canonical transaction. Hints invalidate owner views;
clients reread authoritative state. Global connection invalidation includes
the originating session, so its independent chat bar also reloads after settings
save/disconnect. Canonical account deletion returns affected bot-policy owners;
only after commit does the application invalidate those owners' views. Failed
deletion publishes no policy change. The native editor also preserves a
service-read empty selected scope after the last recipient is deleted. Loading,
recipient-picker Cancel and unchanged close must not convert deny-all into all
chats or issue an unsolicited update. Existing deliberate recipient selection
flows keep their prior behavior.

The native selected-peer bar uses asynchronous typed load and Stop/Start,
Manage bot and Remove/Revoke controls. Manage opens the existing Bots page.
Failed writes trigger authoritative readback; unconfirmed writes disable further
mutations and offer read-only Retry. Rebinding selection/provider/account/session
retires old UI callbacks. `execution_available=false` remains explicit in every
reply and the bar: these controls save access policy, not evidence of a running
bot executor. Actual delegated events/actions and all15 permission consumers
remain required subsequent work.

Focused validation runners are `scripts/validate_business_bot_chats.py`, optional
`business_bot_chats_sdk_test`, and `scripts/validate_desktop_business_bot_chats.py`.
They distinguish actual TCP/persistence/widgets from owned registry/Premium/fault
and generation fixtures. Popup grabs are original widget images; host grabs are
original full-window images. Neither accepts whole-page pixel parity, actual
account switching, hardware, external providers or complete stages.


## Native recipient capture evidence

The native Bots smoke workflow waits for the actual recipient selector and its
selected rows to lie above the following help text in their common parent's
logical coordinates before grabbing an original image. A queued recipient
refresh may post a further Qt layout event; a single event-processing call is
not proof of settled geometry. The existing bounded wait fails if overlap
persists. It does not force product geometry or add an arbitrary capture delay.
Each image has a JSON geometry witness with its hash. The Python integration
runner independently checks the bounds and requires both selected category and
private-peer rows in the recipient scenarios. These checks support affected-page
evidence, not full-page pixel parity or automated bot execution acceptance.
