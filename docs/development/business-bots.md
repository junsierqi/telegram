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


## Opt-in plaintext execution (TASK-309 / REQ-63)

The unavailable-execution statements above describe the default service and
the TASK-306/307 milestones. Operators may now opt in with
`--business-bots-execution` or `TELEGRAM_BUSINESS_BOTS_EXECUTION=1`, together
with the existing trusted registrations. Factory callers use
`business_bot_execution_enabled=True`. The flag defaults to false. A username
suffix does not establish a Bot identity, and a connection ID grants no authority.

After an explicit owner configuration change, the registered Bot's own ordinary
service session can call `business_bot_connections_request`,
`business_bot_events_request` and `business_bot_reply_request`. Connections and
events page at most 30 entries. Connection IDs are `business:<owner>:<revision>`;
every changed configuration retires the old event/receipt scope. Existing stored
configuration without runtime reports `execution_reconnect_required=true` and
does not activate automatically. A no-op settings save stays a no-op; change or
disconnect/reconnect the configuration to establish explicit consent.

The requested 15-bit configuration remains canonical. Effective
`execution_permissions` is 0, 1 (plaintext events), 3 (events and text replies),
5 (events and mark-read), or 7 (all three implemented text capabilities). Per-chat permissions also require eligible ordinary private peers,
current recipient rules and an unpaused connection. Replies require incoming
non-Bot text/history in the last 24 hours. The project's agreed owner Premium
gate remains; current public Telegram documentation is not a replacement for
the pinned project contract. Remaining rights are unavailable. ViewMessages is
partial because media and edited/deleted business events remain open.

`account_features.business_bot_runtime` stores the configuration revision, Bot,
private-peer existing-chat cohort captured under the canonical message lock,
monotonic event references, and request receipts. The cohort prevents the first
incoming message from changing a NewChats connection into ExistingChats.
Events reference canonical messages and expose only currently visible eligible
plaintext created after connection. They do not grant arbitrary preconnection
history. Revoked, hidden, deleted and paused content is filtered on every read.
This local protocol is not external Bot API or MTProto interoperability.

Replies use a caller request ID scoped to the current connection, with a
fingerprint conflict check. Message, event and receipt are saved in the same
canonical transaction and roll back together. Concurrent or lost-ack retries
return the same message ID; replay returns `message:null`, never an old content
snapshot. Current policy still gates replay. A fresh result and ordinary owner
push/history/delta carry server-created `business_bot:{id,name,username}`.
Bot replies retain the owner as sender, preserve owner drafts and never grant
Bot conversation membership or trigger recursive Business automatic replies.
The Qt-free shared store/cache preserves attribution. Native bubbles show the
Bot name followed by comma/date with the pinned 144px signature bound and full
identity tooltip; adjacent messages with different authors remain separate.

Native settings and chat status show actual text capability, recent-incoming,
paused, reconnect or unavailable state. Other actions are not inferred from
requested policy. Export includes runtime metadata; the configuration export's
`execution_available=false` describes portable exported data, not live authority.
Account cleanup prunes Bot references, events/receipts and private-peer cohorts
under the existing durable deletion transaction and publishes hints after commit.

`scripts/validate_business_bot_execution.py` drives actual TCP memory/JSON/SQLite,
separate-process restart and the optional `business_bot_execution_sdk_test`.
`scripts/validate_desktop_business_bot_execution.py` drives real Bot-session SDK
replies into native Qt widgets with original images. Trusted registry, Premium,
clock, fault and bounded-peer setup are named fixtures. The offscreen long-name
case explicitly registers an installed Windows CJK font and records its hash and
actual nonmissing name glyphs. A separate native-Windows/offscreen diagnostic
distinguishes system font discovery from that fixture; it is not whole-platform
font acceptance. Final task verification and its exact frozen inputs live in the
idea-to-code ledger; these commands or
source changes alone do not establish acceptance.

The remaining 12 right consumers, media/ViewMessages completion, business edit
and delete events, external providers, full-page/platform/hardware acceptance,
MB-7/MB-8 and complete desktop1/Python2 remain open. Mobile3 and Wallet4 retain
their later order.

## Delegated mark-read and activation compatibility (TASK-310 / REQ-64)

`business_bot_mark_read_request` accepts `owner_user_id`, `connection_id`,
`pause_revision`, `conversation_id` and `message_id` from the registered Bot's
own session. The target must be a currently visible incoming plaintext message
referenced by this connection's events. Current consent, ordinary private peer,
recipient selection, pause, source, Premium and effective bit4 are checked under
the canonical message transaction. The chat must have visible incoming or outgoing
activity within24h; future, scheduled and deleted messages do not count. This is
an explicit local protocol contract, with current public Telegram docs supplementary
to the pinned744 client, not an external-provider compatibility claim.

The operation delegates to the owner's canonical monotonic read marker, clears
manual unread with its preference version, stamps eligible private read times and
saves atomically. Failure restores every affected domain. Duplicate/concurrent
requests cannot move the marker backwards. Owner and participant pushes use the
owner's reader identity and each recipient's own unread state; the Bot receives
only connection/target/effective-marker identifiers and a `changed` flag, never
owner preferences, membership or credentials. There is no second read ledger.

Runtime adds `activation_permissions`: old six-field records have ceiling3 without
a GET write; newly established owner-edited connections have ceiling7. Effective
rights are canonical requested rights intersected with this ceiling and implemented
rights. `pending_execution_permissions=4` tells the owner a newly implemented
requested right awaits a genuine configuration change. Existing text access stays
usable. No-op saves, internal recipient restrictions and account-cleanup rotations
preserve the ceiling; they cannot silently activate a permission. The old
`execution_reconnect_required` still means an absent runtime, not a pending right.
Native settings and chat status expose these distinctions. Source Stop/Start
visibility remains `canReply || paused`.

`scripts/validate_business_bot_read.py` covers actual TCP stores and separate-process
restart plus optional strict SDK. Native `mark-read` and `read-upgrade` scenarios
hold the target chat unselected, observe unread first, run the actual Bot SDK read,
and observe the owner badge clear before selecting it. Named fixture boundaries
and original evidence remain in the task ledger; source alone is not acceptance.
