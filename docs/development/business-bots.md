# Business bot connection configuration

TASK-306 / REQ-60 supplies the connection prerequisite within desktop stage one
and Python service stage two. Accepted evidence remains in the idea-to-code ledger. Execution is disabled
by default; current opt-in consumers are described in the later sections.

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

Without execution opt-in, settings explicitly report `configuration_available=true`
and `execution_available=false`. The stored permission bits are requested policy;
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
`execution_permissions` is zero when unavailable, otherwise includes mandatory
plaintext ViewMessages1 and implemented requested bits Reply2, MarkAsRead4,
DeleteSent8, DeleteReceived16 and global EditName32. Global effective masks are odd subsets of63;
per-chat message masks remain odd subsets of31. Both are subject to
current policy and deployment activation. Per-chat permissions also require eligible ordinary private peers,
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

The remaining 9 right consumers, media/ViewMessages completion, business edit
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
a GET write; at the TASK-310 milestone newly established owner-edited connections had
ceiling7. The current ceiling evolution is described below. Effective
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

## Same-Bot sent deletion (TASK-311 / REQ-65)

`business_bot_delete_messages_request` accepts `owner_user_id`, `connection_id`,
`pause_revision`, `conversation_id`, 1-100 unique `message_ids` and a caller-chosen
32-character lowercase hex `request_id`. Deletion is for everyone. Actual Bot
session/registration, current owner selection, Premium/source, private recipient,
pause and effective DeleteSent8 are checked under the canonical message lock.
Every target must currently be visible, nonscheduled and not deleted, retain the
owner as original sender and have immutable server-created `business_bot.id`
matching this Bot. Other owner output, forwarded copies and incoming/other-Bot
messages do not acquire authority from the owner's sender ID. Known messages sent
by the same Bot before the current configuration may be deleted under new current
consent. No owner credentials, membership or history-read grant is provided.

This operation reuses canonical owner-sent batch deletion and its existing rules;
Reply and an extra 24h activity gate are not required. Current public HTTP Bot API
broader all-message rights/time rules are supplementary, not substituted for the
pinned744 permission mapping or claimed as external-provider interoperability.
At the TASK-311 milestone DeleteReceived16 remained a separate consumer,
described below for the current implementation. The actual Bot send producer
is plaintext; full media/ViewMessages and business edit/delete event
streams remain open even though the owner sees ordinary canonical delete pushes.

Private runtime now adds `deletions`: per-incarnation keys map to conversation,
sorted target IDs, fingerprint and required permission8, without message content.
These keys are independent from owner `message_deletions` and Bot send `receipts`.
A private receipt scope stages metadata inside the same canonical deletion save;
failure restores messages/changes/attachments and owner features together. Blob
cleanup follows successful commit. Current-policy retry returns identifiers with
`for_everyone=true` and `replayed=true`; no deleted author or payload is resurrected,
and replay does not publish another deletion. Conflicting intent is rejected.
Each incarnation holds at most4096 deletion keys; replay works at capacity and a
new key is refused unchanged. Target IDs remain reserved across history compaction
and restart. Canonical cleanup prunes or retires receipts with their conversation.

Genuine legacy six-field runtime keeps ceiling3; seven-field TASK-310 runtime
keeps3/7. Both receive an empty deletion map in memory without a GET write. At
the TASK-311 milestone eight-field runtime allowed `activation_permissions`3/7/15
and strict `deletions`; genuine owner edits created15. Current31 evolution is
described below. No-op saves,
internal restrictions and account cleanup preserve the old ceiling. Pending rights
may be4/8/12 and are not automatically activated. Existing text/read abilities
remain usable. Native settings and the chat bar show actual deletion or pending
permissions; source Stop/Start visibility remains `canReply || paused`, including
DeleteSent-only9 where Revoke remains available.

`scripts/validate_business_bot_deletion.py` is the maintained actual TCP/store/SDK
check. `scripts/validate_desktop_business_bot_deletion.py` drives real owner widgets
and the Bot's typed SDK through deletion, upgrade, Pause/Resume and Revoke. Setup
uses named trusted registration/Premium/legacy/fault fixtures, not a fake author
or local deletion. Exact frozen source, builds and original evidence live in the
idea-to-code ledger; commands or source alone do not establish task acceptance.

## Received private-message deletion (TASK-313 / REQ-67)

`business_bot_delete_received_messages_request` uses the same six intent fields
as the sent-only request and returns `business_bot_delete_received_messages_response`.
The optional Qt-free method is `business_bot_delete_received_messages`; existing
request/result models are reused. It requires current activated DeleteReceived16,
not DeleteSent8, Reply2 or MarkAsRead4. View1+Received16 (17) is sufficient and adds
neither an incoming-message24h nor an activity24h gate. Known earlier-incarnation
message IDs may be used under current consent, without a history/content grant.

Only currently visible nonscheduled nondeleted ordinary private messages whose
actual sender is the resolved managed peer are eligible. Ordinary attachments
and legitimate peer output attributed to the peer's Bot remain peer-sent. Owner
output, including this or another Bot's owner-sent output, does not become received
output. Hidden/foreign/group/channel/self/bot chats and call/pin service actions
are outside this operation. Every selected row is checked before mutation.

The trusted service supplies a narrowly restricted received-peer context to the
canonical batch transaction together with the existing Bot receipt context. It
must resolve to the other member of a two-party ordinary user conversation and
permits only that sender. It is not a wire field or general ownership bypass.
Normal public owner deletion and the existing sent8 route retain their contracts;
the public ordinary private-inbox revoke policy/UI remains separate unfinished work.

Canonical tombstones/change pruning, attachment reference cleanup after commit,
atomic save/rollback, private participant unread pushes, owner drafts and sticky
shared-store history/delta/cache behavior are reused. No Bot membership, owner
credentials, preferences or message body is returned. Received deletion of known
attachment IDs does not supply a full media ViewMessages/event producer.

Sent and received deletion share the bounded4096 per-incarnation deletion key map.
Each receipt requires exactly8 or16 and its sorted target fingerprint. Cross-action
or different-target key reuse conflicts; matching current-authority replay has no
second save/push or content resurrection. Normal owner deletion and Bot-send keys
remain separate. Mixed sent/received batches are not accepted by either typed
intent. Runtime accepts historical6/7/8 fields with ceilings3/7/15 without GET
writes; current eight-field data also allows31. Receipt rights must fit its ceiling.
Only a genuine owner configuration change creates31. No-op/internal restriction
or account cleanup preserves older ceilings. Pending requested rights can combine
4/8/16; missing runtime still has its distinct reconnect meaning.

Native settings/bar describe received execution and pending activation. Only17
keeps source Stop hidden while Revoke is available; actual Pause and Revoke fence
the new operation and its retries. Maintained checks are
`scripts/validate_business_bot_received_deletion.py` and
`scripts/validate_desktop_business_bot_received_deletion.py`. The ledger records
actual frozen source/build/runtime/SDK/store/original-image acceptance; commands
and implementation alone do not accept the complete feature or stage.

The pinned7.4.4 `DeleteReceived` flag and current MTProto constructor concern
received private messages. Current HTTP Bot API `can_delete_all_messages` is a
broader contract; no implicit all-owner-output grant or external interoperability
is claimed. Other10 right consumers, full media View/event feed, business edit/delete
events, whole-page/platform/hardware/provider coverage and full desktop/service
checkpoints remain open. Mobile3 and Wallet4 follow later user discussion.

## Global owner name editing (TASK-315 / REQ-69)

`business_bot_set_name_request` has exactly `owner_user_id`, `connection_id`,
`first_name` and `last_name`. The registered business-capable Bot uses its own
session. Current owner selection, connection incarnation, deployment opt-in,
Premium and activated EditName32 are checked inside the canonical mutation.
A connection identifier is not a credential. This global profile permission
has no per-chat recipient, pause, incoming-message or 24-hour requirement;
chat controls continue to restrict message actions independently.

The optional Qt-free `business_bot_set_name` method accepts canonical names:
first1..64 and last0..64 Unicode scalars, using the same validation and durable
Auth/Chat name transaction as self edits. The joined public name can reach129.
Exact no-op does not save; a different split with the same full name saves the
private parts without a public-name delta. Actual public changes publish the
ordinary owner-attributed conversation updates after the durable commit. Save
failure rolls back names and public versions together. Standard set semantics
apply; no automatic uncertain-write retry or separate Bot name store is added.

The narrow response returns Bot/owner/connection IDs, configuration revision,
effective permissions, canonical first/last/display name and `changed`. It
never returns the owner's private ProfileResponse, email or credentials. SDK
validation checks current envelope actor/session, exact payload/identity/name
intent and activated32 before exposing any result.

New genuine owner configuration changes establish ceiling63. Historical
ceilings3/7/15/31 remain unchanged on GET, no-op saves, internal restrictions
and account-cleanup rotations. Newly implemented requested32 remains pending
until a genuine owner edit. Global settings/connections expose63/pending60;
per-chat message status remains31/pending28. Native global settings shows
actual enabled or pending name authority; per-chat Pause does not advertise
control over global profile permissions.

`scripts/validate_business_bot_name.py` checks actual TCP stores and the optional
Bot SDK. `scripts/validate_desktop_business_bot_name.py` drives real owner
checkbox/save/upgrade, actual Bot SDK mutation and exact owner dialog reopen.
Trusted registry, Premium, historical-runtime, fault and malformed-ACK inputs
are explicitly named fixtures. Source changes and command descriptions do not
establish acceptance: exact builds, results and remaining work are recorded in
the idea-to-code ledger. Full media/events, the other9 rights, external
providers, complete pages/platforms and stages1/2 remain open; mobile3 and
Wallet4 keep their agreed later order.

## Global owner bio editing (TASK-316 / REQ-70)

The additive `business_bot_set_bio_request` accepts exactly `owner_user_id`,
`connection_id` and `bio` from the registered Bot's own session. Current owner,
connection incarnation, deployment opt-in, Premium, trusted business identity
and activated EditBio64 are checked inside the canonical credential-first bio
transaction. Global profile editing is independent of per-chat message controls.

The existing owner bio normalization replaces CRLF, CR and LF with spaces and
trims surrounding Unicode whitespace; the service retains70/140 scalar limits,
empty clear, one durable save and rollback. Exact no-op has no save or hint.
The response contains only Bot/owner/CID/revision/effective rights, the submitted
canonical bio, its limit and changed. It grants no prior private bio/profile read.
The optional Qt-free SDK checks exact response shape, current session/actor,
connection identity, activated64, canonical intent and bounds before returning.
Standard set semantics apply; uncertain writes are not retried automatically.

TASK316 advances the current genuine-owner-edit ceiling from63 to127; historical
3/7/15/31/63 survive GET, no-op and restrictive internal/cleanup rotations.
Requested new rights remain pending until an actual owner change. Global
settings/connections now allow127/pending124; per-chat messages stay31/pending28.
The earlier TASK315 name32 SDK also accepts the new global ceiling.

Changed bios publish existing user_id-only invalidation hints to previous/current
privacy-visible peers and owner sessions. Peer reads still enforce current
privacy and blocking; no private bio is sent in the hint. Native self profiles
and clean owner editors reload. An editor with an unsaved draft retains its text
and updates its saved comparison value; in-flight saves and account/session
changes fence stale callbacks. The established project Save Bio action remains.

Maintained acceptance drivers are `validate_business_bot_bio.py` and
`validate_desktop_business_bot_bio.py`. Their trusted registry/Premium, historical
ceilings, injected faults and corrupted SDK ACKs are named fixtures. Build/runtime
acceptance and remaining work are recorded in the idea-to-code ledger; this
implementation description does not claim verification or stage completion.
Other8 right consumers, complete media/events/pages/platforms/providers and both
stage checkpoints remain open. Android/iOS3 and Wallet4 follow later discussion.

## Static main profile photos (TASK-317 / REQ-71)

`business_bot_set_photo_request` accepts exactly `owner_user_id`, `connection_id`
and `content_b64`. A registered Bot uses its own session; current eligible owner,
deployment source, connection incarnation, Premium and activated EditUserpic128
are checked inside the existing Chat mutation lock scope. The initial consumer
supports square PNG main photos using the existing upload validation and durable
owner-bound blobs. Empty content removes only the current main photo through the
existing revisioned deletion path, restoring the previous photo when present.
It does not clear the complete history. Removing an absent main photo is a no-op.

The six-field response contains Bot/owner/connection IDs, configuration revision,
effective execution permissions and `changed`. It never returns prior/current
private photo identifiers, bytes, history or the owner's private profile. Existing
photo privacy and attachment access checks remain authoritative. The additive
Qt-free SDK accepts PNG bytes, checks the response envelope and exact schema, and
does not automatically retry an uncertain write.

Genuine owner configuration changes establish ceiling255. Historical ceilings
3/7/15/31/63/127 remain unchanged on reads, no-op saves and internal restrictions
or cleanup; newly requested128 stays pending until a real owner change. Per-chat
message permissions remain31. Existing name and bio consumers accept ceiling255.
Changed main photos send user_id-only invalidation hints to prior/current visible
peers and owner sessions. Native own-photo labels and open history views reload
through existing session/provider/scope guards; photo revisions fence stale loads.

TASK-317 accepted a static main-photo slice. Public fallback is extended below;
video photo modes remain unimplemented and unaccepted; enabling128 does not claim complete EditUserpic
parity. The maintained service/native drivers are `validate_business_bot_photo.py`
and `validate_desktop_business_bot_photo.py`; their registry/Premium/legacy/fault
inputs are explicit fixtures. Build, runtime and image acceptance belong in the
idea-to-code ledger. Full pages/platforms/providers and stages1/2 remain open.

## TASK-318 / REQ-72: delegated static public fallback photos

The additive `business_bot_set_public_photo_request` / response reuse the existing
exact three-field photo DTO and six-field acknowledgement. The established main
photo route is unchanged. `BusinessBotPhotoRequest.is_public` defaults to false;
true selects the distinct public route and expected response in the existing
Qt-free SDK. An older provider rejects the unknown public request before any main
photo mutation. The SDK never retries an uncertain mutation automatically.

Python requires the current trusted Bot, eligible owner, connection, deployment,
Premium and activated EditUserpic128 under the existing Chat mutation lock. Public
set/remove reuses `Chat.update_profile_photo_privacy`, preserving the current
audience, direct/group exceptions and main photo history/revision. It replaces or
removes only the single public blob through the existing save/rollback path.
Absent public removal is a no-op. No new store, permission bit or activation
ceiling is added: global255, historical127 and earlier ceilings, and chat31 retain
their established meaning. Bot acknowledgements contain no photo identifiers,
private history or owner privacy rules.

Changed public photos publish the established privacy snapshot only to owner
sessions, plus user-id-only photo invalidations to prior/current visible peers.
Reads continue to enforce current blocks and privacy: allowed viewers see main;
other unblocked viewers can see public fallback; blocked pairs see neither.
Native status reports main editing and qualifies public photos as requiring a
compatible service: older services can advertise128 while implementing main only.
The dedicated request rejects unsupported providers safely. The existing privacy
editor reopens current data; an already open draft keeps the established revision
conflict behavior instead of silently overwriting a newer public photo.

The existing photo service/native drivers cover this bounded extension; build,
runtime and original-frame evidence must be accepted separately in idea-to-code.
This implementation description does not establish acceptance. Video photos,
complete EditUserpic parity, other rights/events/media, full-page/font/platform/
provider coverage, live PostgreSQL and whole stages1/2 remain open. Android/iOS3
and Wallet4 follow later discussion after desktop completion. No push is implied.

## Delegated public usernames (TASK-319 / REQ-73)

`business_bot_set_username_request` accepts exactly `owner_user_id`, `connection_id`
and `username`. A current trusted Bot uses its own session and needs an eligible
owner, matching deployment and connection, Premium and activated EditUsername256.
The optional Qt-free SDK method defaults to `unsupported_provider` for providers
without this operation. Its acknowledgement contains only Bot/owner/connection
IDs, configuration revision, effective permissions and `changed`; it exposes no
private login, email or complete owner profile and never retries an uncertain write.

The canonical `Auth.update_profile_username` transaction owns normalization,
uniqueness, no-op handling and durable save rollback. Its optional related context
follows the established credential-first order before checking current delegated
authority under Chat mutation locks. Bot input is bounded ASCII0-32; nonempty
values still obey the canonical username grammar and uniqueness rules. Empty
removes only the public username. The private login identity, credentials, name
parts, bio and photos remain unchanged.

Genuine owner configuration establishes global activation ceiling511. Historical
255/127/63/31/15/7/3 remain valid and are preserved by reads, no-op saves and internal
cleanup; they do not silently authorize256. Per-chat message rights remain31.
Global profile edits are independent of a particular chat's pause or exclusion.
Existing SDK name, bio, photo and connection parsing accepts the new global mask.

Changed owner and delegated writes send user-id-only username invalidations to
owner sessions and known unblocked peers. Peer profile details add an optional
public `username`: missing means the older provider supplies no value, while an
empty string means actual removal. The existing conversation access gate remains;
this field never substitutes the private login after a public username is removed.
The desktop reloads owner rows/self-profile and peer links, fences late reads and
mutation replies by current account/provider/session/revision, and withdraws retired
links and matching open QR views. A local username draft remains intact; its saved
baseline and Copy Link follow the current canonical value. Failed owner saves keep
the draft and allow explicit retry after canonical readback.

Maintained drivers are `validate_business_bot_username.py` and
`validate_desktop_business_bot_username.py`, using named registry/Premium/legacy/
fault/barrier fixtures and actual TCP/Core/native paths. Their raw checks without
an SDK do not establish strict SDK or desktop acceptance. Offscreen font coverage
requires an explicit available font directory; the product does not bundle a
Windows-specific font merely to alter a fixture. Builds, original-frame inspection,
runtime acceptance and remaining work belong in the idea-to-code ledger. Full
pages/fonts/platforms/providers, other rights, video and both stage checkpoints
remain open; mobile and Wallet work still await the agreed later discussion.

## Delegated ordinary photo reads (TASK-320 / REQ-74)

`business_bot_photo_events_request` uses the existing owner, connection and event
cursor query. Its separate response projects current visible ordinary PNG/JPEG
messages with caption and attachment metadata. The existing text event response
retains its strict text shape; both readers advance the existing durable cursor.
Scheduled photos enter the event transaction only when actually published.

`business_bot_photo_chunk_request` accepts exactly owner, connection, pause revision,
conversation, message, attachment, offset and limit. Each range rechecks the current
trusted Bot session, eligible owner, source, Premium, connection, private recipient,
block, pause and ViewMessages1 authority. The message must belong to this connection's
observed event history and still be visible with the same ordinary photo attachment.
Only then does the service call the canonical owner range reader under Chat mutation
locks. Limits remain 64KiB per range and 64MiB per attachment. A forwarded reference
is scoped to the current conversation: the reply contains no original source
conversation, uploader or owner credentials. Ordinary Bot attachment access stays
unchanged. Reads do not persist state or mark messages read.

The private runtime `photo_access` marker defaults to false for historical records.
GET, unchanged saves and internal cleanup preserve it; a genuine owner configuration
change activates new photo events. Global511, older activation ceilings and chat31
retain their meaning. Optional public `photo_access_available`/`photo_access_pending`
flags describe this boundary. Both absent means an older provider; present fields
must be booleans and consistent with ViewMessages1. Native settings show the
bounded PNG/JPEG status. No separate permission checkbox or storage is introduced.

The Qt-free SDK has separate optional photo methods, strict scoped response/range/
base64 validation and no general attachment or owner-session fallback. Unsupported
providers fail through the existing unsupported-provider result. The maintained
API and native drivers are `validate_business_bot_media.py` and
`validate_desktop_business_bot_media.py`; their execution, original images and
acceptance belong in the ledger. This contract does not establish a test pass.
Other media, grouped-album parity, edited/deleted events, complete ViewMessages
parity, gifts, Stars, all pages/platforms and stages1/2 remain open. Mobile3 and
Wallet4 await the agreed later discussion.

## Delegated ordinary file reads (TASK-321 / REQ-75)

`business_bot_file_events_request` uses the existing owner/connection/cursor query
and a separate response with caption and a `file` member. File metadata contains
attachment ID, filename, MIME type, size and mandatory nullable `document_media`.
Existing canonical regular/file attributes are preserved. Explicitly sending an
image as a file uses this path; photos, video, audio, animation and stickers keep
their existing classification. Text and photo event response shapes stay unchanged.

`business_bot_file_chunk_request` takes the same eight scoped coordinates as the
photo request and returns separate file metadata, offset, completion and bytes.
Each range checks the trusted Bot, current owner/source/Premium, connection,
recipient, both block directions, pause and ViewMessages1, plus the observed,
still-visible message and matching attachment. It reuses the canonical owner
range reader under existing locks, with 64KiB ranges and the 64MiB attachment limit.
Forwarded references expose no original source conversation or uploader. Reads
neither persist state nor mark messages read, and grant no ordinary attachment ACL.

The private `file_access` marker defaults false when absent. GET, no-op saves and
internal cleanup preserve old consent and permission ceilings; genuine owner
configuration activates future file events. `photo_access` keeps its meaning.
Optional paired `file_access_available`/`file_access_pending` flags follow the same
strict boolean/ViewMessages1 rules as photo flags. Older providers with both
fields absent report neither capability. Unknown file routes remain unsupported;
the SDK never falls back to general attachment access or owner credentials.

The Qt-free Core adds optional file methods and a generic attachment result while
preserving published photo types and methods. Native settings show active/pending
file access. `validate_business_bot_files.py` and
`validate_desktop_business_bot_files.py` cover the bounded API and real native
send/card/SDK path; run evidence and acceptance belong in the ledger. External file
opening, all media/event semantics, full pages/platforms and stages1/2 remain open.

## Delegated ordinary voice reads (TASK-323 / REQ-77)

The optional `business_bot_voice_events_request` and
`business_bot_voice_chunk_request` use the established scoped event query and
eight chunk coordinates. Responses use a separate `voice` member with attachment
ID, filename, normalized MIME type, size and mandatory nullable `document_media`.
Canonical Voice attributes and unknown duration `0` are preserved; legacy audio
with a `voice-message.` filename may have null attributes. Music, ordinary audio
and explicit File attributes retain their separate canonical classification.
Existing text, photo and file public contracts remain unchanged.

Voice ranges use the existing 64 MiB source and 64 KiB range limits. Each read
rechecks current connection, trusted Bot source, Premium, recipient, both block
directions, pause revision and the observed, still-visible message/attachment.
It grants no general attachment access and returns no original private source or
uploader metadata. Reading neither saves state nor changes read markers. New
voice observations share canonical send, forwarding, scheduled publication,
send-once receipts and rollback; scheduled content is observed only on publication.

Missing private `voice_access` remains false. A genuine owner configuration change
enables future observations; GET, no-op saves, internal cleanup and failed writes
cannot upgrade consent. Photo/file consent, global 511 and chat 31 stay unchanged.
Settings expose a consistent boolean `voice_access_available`/`voice_access_pending`
pair; older providers may omit both. Portable voice methods default to unsupported
and never fall back to owner credentials or general attachment fetching.

Native validation reuses recording, cancellation, sending and the existing voice
message control. Its recording input is explicitly the existing controlled PCM
fixture; sending, Core calls, Python persistence and Bot SDK downloads use real
paths. This does not establish microphone hardware or permission acceptance.
The maintained voice API/native drivers and actual/candidate/runtime/original-image
evidence require separate execution in the ledger. Other media/events, all pages,
platforms and stages 1/2 remain open; mobile 3 and Wallet 4 keep the agreed later order.

## Ordinary delegated music reads

`business_bot_music_events_request` and `business_bot_music_chunk_request` add
canonical MUSIC observations and scoped bytes under the existing ViewMessages
permission. They reuse the event cursor, connection and pause revisions, generic
attachment chunks and canonical publication transaction. Text, photo, file and
voice interfaces retain their existing meanings; ordinary Bot attachment fetch
does not acquire an account-wide grant.

Each `music` value includes mandatory nullable `document_media`. Canonical music
may have null metadata, explicit `music` with unknown duration zero, or `regular`
audio attributes, including dimensions allowed by the existing validator. Explicit
Music/Regular kind overrides a legacy voice filename. Explicit Voice/File and
null-metadata legacy voice filenames remain excluded. The service classifier and
portable `media::is_music` define this boundary; no new title, performer or cover
fields are implied.

The private `music_access` marker is false when absent. GET, no-op configuration,
cleanup and failed saves preserve that value and the existing photo/file/voice
markers. A genuine successful configuration change enables future observations;
it does not import old history. No new permission bit, store or schema is added.
Every range checks the current trusted source, Premium eligibility, recipient and
block policy, visible observed message/AID, connection and pause revision. Source
and range limits remain 64 MiB and 64 KiB. Reads neither save state nor mark read.
Scheduled observations publish only in the existing guarded commit.

Native checks use the existing audio attachment modal, Send and music card. A
generated PCM tone is an explicit file input; source, owner and SDK bytes must
match. The existing uploader may retain unknown duration zero even when the WAV
contains one second and the player later resolves a duration. Separate ledger
evidence is required for Core/SDK, actual/candidate, process durability, current
original images and overall regressions. Hardware, universal playback/formats,
full song metadata, other media/events, full pages and stages 1/2 remain open.

## Ordinary delegated video reads

`business_bot_video_events_request` and `business_bot_video_chunk_request` expose
ordinary canonical VIDEO messages under ViewMessages. They reuse the current
connection, event cursor, observed visible message and attachment identity, pause
revision and guarded publication transaction. Each range rechecks trusted source,
Premium, recipients and both block directions. Limits remain 64 MiB per source and
64 KiB per range. Reads neither save state nor mark messages read.

The mandatory nullable `document_media` is null or `regular`; there is no new
Video document kind. Unknown dimensions or duration zero remain valid. Explicit
Regular metadata overrides the legacy `video-message.` filename convention;
absent metadata retains that round-video convention. Explicit File, VideoNote,
Animation, Sticker, Voice and Music keep their separate classifications. Old
text/photo/file/voice/music interfaces retain their meanings.

Missing private `video_access` is false through GET, no-op configuration, cleanup
and failed activation. A genuine successful configuration change enables future
observations, preserving all older consent markers and permission ceilings.
No new permission bit, durable store or schema is introduced.

Native checks use the existing media Send modal and video-capable viewer. The
synthetic H264/AAC fixture has an audio track because the existing desktop treats
small silent H264 as animation. A valid ISO-BMFF free box supplies multi-range API
input without changing decoded content. Source, owner and SDK bytes must match;
decoded frame checks remain separate from physical playback or camera acceptance.
Actual/candidate, process durability, original-image and overall evidence belongs
in the ledger. Other media/events, full pages/platforms and stages 1/2 remain open.

## Delegated round-video reads

The optional `business_bot_video_note_events_request` and
`business_bot_video_note_chunk_request` expose canonical VIDEO_NOTE messages under
ViewMessages. They reuse current connection and observed-message authority,
attachment identity, pause revision, guarded publication and durable transactions.
Every range rechecks source registration, Premium, recipients and both block
directions. Existing 64 KiB range and 64 MiB shared source ceilings apply; recorder
and template upload limits keep their existing meanings. Reads neither save state
nor mark messages read, and they grant no general Bot attachment access.

Explicit VideoNote metadata requires valid square MP4 attributes, including valid
unknown zero values. Absent metadata uses the legacy video-message filename and
video MIME convention. Explicit Regular remains ordinary Video. Existing
text/photo/file/voice/music/video interfaces and permission masks are unchanged.
Missing private `video_note_access` stays false through GET, no-op configuration,
cleanup and failed saves. A genuine successful configuration change enables future
observations while preserving all five earlier media consent markers.

The desktop uses its existing composer recording action, recorder, upload and
viewer. Controlled native validation supplies synthetic silent 320 by 320 frames;
API cases use the existing silent 64 by 64 fixture and an explicit valid ISO-BMFF
free box for multiple ranges. Ordinary recorded chat messages retain VideoNote
metadata with unknown dimensions and duration. Byte-derived MP4 attributes and
actual decoder pixels are checked separately; template uploads already derive
attributes through their existing private path. Source, owner and SDK bytes must
match. These fixtures do not establish camera, microphone or physical playback
support. Working-tree/candidate builds, API process durability, current original
images and overall regressions remain separate acceptance evidence in the ledger.
Other media/events, full pages/platforms/system integration and stages 1/2 stay open.


### Business Bot animation reads (TASK-327)

The optional `business_bot_animation_events_request` and
`business_bot_animation_chunk_request` expose observed GIF/Animation messages under
current ViewMessages authority. Each chunk rechecks the current connection,
visible message and attachment, pause revision, recipient policy, source,
Premium and both block directions. Reads grant no general attachment access and
neither save service state nor mark messages read. The shared source limit is
64 MiB and the maximum range is 64 KiB.

Python owns durable observations and the private `animation_access` consent.
Missing legacy consent stays false through GET, no-op, pruning and failed saves;
a genuine successful configuration change enables future observations. Existing
media markers, permission ceilings, methods and protocol fields remain intact.
The Qt-free optional Core reuses the attachment DTO and rejects malformed replies
atomically. Image GIF with null/Regular/Animation metadata and explicit MP4
Animation follow existing canonical classification. Explicit File and Sticker,
including Sticker sharing the GIF group permission, are excluded; ordinary MP4
remains on the video route.

Desktop integration reuses the existing media sender, animated bubble, viewer and
Business Bot settings. Controlled synthetic silent GIFV and two-frame GIF fixtures
exercise source/owner/SDK byte equality and actual decoded pixels. This scope does
not establish hardware, playback, universal formats, full-page or platform parity.
Validation and acceptance evidence are recorded in the idea-to-code ledger; the
first two stages and remaining MB-7 work stay open.

### Business Bot canonical sticker reads (TASK-328)

The optional `business_bot_sticker_events_request` and `business_bot_sticker_chunk_request`
use the existing current ViewMessages authority and observed, visible private message reference.
Python owns the durable `sticker_access` marker; absent legacy markers remain false through
GET, unchanged saves and pruning. A genuine successful configuration change enables future
observations. Every chunk rechecks connection, pause, source, Premium, recipient and both blocks.

Only explicit canonical Sticker with a matching WebP/TGS/WebM descriptor is eligible.
The Qt-free optional Core API preserves all six descriptor fields and rejects malformed
responses atomically. Existing Animation and other media routes retain their meanings.
The desktop uses its existing catalogue picker, private uploader and inline decoder;
catalogue asset IDs do not grant private attachment access. No general Bot fetch grant,
new permission bit, renderer, schema or catalogue entitlement is introduced.

Acceptance requires native workflow, persistence, an independently validated commit
candidate, current images and overall regression; evidence is recorded in the task ledger.
Desktop/Python stages, full pages, other platforms and system integration remain open.

## Ordinary plaintext edit observations (TASK-329 / REQ-83)

The optional `business_bot_edit_events_request`/`response` uses the existing query
and six-field current plaintext projection. It has its own edit cursor, preserving
all created/media feed cursors. Repeated edits reference the latest visible text;
they never store or return historical body snapshots. Formatting-only changes notify
without adding rich entities to this plaintext contract. Captions and deletion
notifications remain separate work.

Missing private edit consent stays disabled through reads, no-op saves, pruning and
failed configuration changes. A genuine successful configuration change enables
future edits only for messages observed by that connection. Capture and delivery
check current authority, recipients, pause, both blocks, Premium and visibility.
The canonical edit and its reference save or roll back together. Reads do not mark
messages read or grant reply authority. Older providers default to unsupported.

The desktop reuses its existing Edit bar, composer and Send control, preserving the
ordinary draft. Acceptance requires native and SDK integration, new-process durable
checks, separate actual/candidate verification, current images and overall regression;
the ledger records results. Desktop/Python stages and full-page acceptance stay open.

## Ordinary plaintext deletion observations (TASK-330 / REQ-84)

The optional `business_bot_deletion_events_request`/`response` reuses the existing
event query and connection envelope. Each event contains only `event_id`,
`conversation_id`, `peer_user_id` and `message_id`. Its independent cursor preserves
created, edited and media feed meanings. No historical body is retained or returned.
Older providers omit both capability flags and explicitly return unsupported;
clients do not fall back to created events or general history.

Only removal of currently visible ordinary plaintext already observed by the
current connection is captured. Single deletion and batch deletion for everyone
notify consenting owners losing the message. Local hiding notifies only the owner
who hides it. Replays and failed writes add no duplicate notice. Media, scheduled,
expiry, history-clear and account-delete notifications remain separate work.

Private consent is conservative for existing runtimes. GET, unchanged saves,
pruning and failed saves never activate it. A genuine successful configuration
change enables future eligible removals. Capture and delivery check current
connection, trusted source, Premium, recipients, pause, both blocks and ViewMessages1.
Reading a notice grants no reply, read-marker or deletion authority.

The native path reuses the ordinary Delete confirmation, scope checkbox and Delete
button, preserving the composer draft through cancellation, failure and retry.
Acceptance requires separate actual/candidate Core/API/persistence/native evidence,
current original images and final overall regression recorded in the ledger.
Desktop/Python stages and whole-page acceptance remain open.

## Ordinary supported-media deletion observations (TASK-331 / REQ-85)

The optional `business_bot_media_deletion_events_request`/`response` reuses the
existing query and ID-only deletion result. One media cursor covers the eight
already-supported photo, file, voice, music, video, video-note, animation and
sticker domains. The accepted plaintext deletion feed and its cursor keep their
existing meaning. Neither feed returns a deleted body, caption, attributes or bytes.

Capture requires the original connection observation, current per-kind media
consent and typed visibility before canonical removal. Current connection, source,
Premium, recipients, pause, both blocks and ViewMessages1 still apply. Local hiding
notifies only the losing owner. Reading IDs grants no deletion or other action.
GET, unchanged saves, pruning and failed saves cannot enable legacy connections;
a genuine successful configuration change enables future eligible removals.

The desktop uses the existing Delete confirmation and scope controls, preserves
ordinary drafts, and distinguishes pending from available media notices. Older
providers omit the optional capability pair and remain explicitly unsupported;
there is no plaintext-feed or general-history fallback. Acceptance requires actual
and isolated Core/API/persistence/native evidence, current original page inspection
and final overall regression in the ledger. Expiry, history clear, account deletion,
new formats, playback, full pages/platforms and stages1/2 remain open.

## Supported-media MarkAsRead4 (TASK-333 / REQ-87)

The existing `business_bot_mark_read_request` also accepts incoming photo, file,
voice, music, video, video-note, animation and sticker targets already observed by
the current connection. The existing action4 and the corresponding current media
access consent are both required. Missing or false media consent, stale connections,
hidden, deleted, scheduled, invalid or blocked content remains unavailable. Plaintext
behavior and the ID-only request/acknowledgement stay unchanged.

Python resolves targets through the established typed readers and delegates to the
same canonical read transaction, including unread marks, private read times, owner
and peer pushes, rollback and monotonic retries. No new permission, consent flag,
route, Core interface or read ledger is introduced. The shared API and native read
validators retain their text defaults; the media entries reuse those workflows.
Acceptance evidence and remaining stage work are recorded in the idea-to-code ledger.
