# Current-state architecture

## TASK-462 / REQ-169：真实自己的 Story Archive

资料页 Archive 入口使用既有原生归档页面和共享资料 Stories 控制器的归档模式，
读取 Python 已有的本人过期归档。资料成员关系、归档自然分页和资料置顶顺序保持
独立；原有构造接口及 Core／服务协议不变。原生选择、Post／Archive／Delete、
Pin／Unpin、媒体及父页面刷新接到既有认证事务和耐久回执。能力读取失败时保留
内容并提供重试。详细契约和验证入口见 [Story 管理](../development/story-management.md)。

本任务运行结果以账本及原始证据为准。TASK461 的精确提交 CI 是先前代码的独立
反馈，不能作为 TASK462 的验收。前两阶段仍未全部完成；Story 剩余参考功能、
完整页面、系统集成、安装和各平台验收继续。移动端和 Wallet 保持后续顺序。

## TASK-459 / REQ-166：自己资料页 Stories 真实管理接入

本批按 D-02／P-03 继续贯通原生选择／删除／归档、Qt 无关 Core、认证后的
Python 批量管理、相册清理及耐久回执。旧单条接口、阅读高水位和分页保持兼容。
详细契约及验证入口见 [Story 管理](../development/story-management.md)。

TASK458 的有界观测能力已有两份完整源码回归及精确提交的托管原始探测记录；
探测未重现旧 AV，因此它不是生产崩溃修复，也不代表任一阶段完成。

TASK459 的服务初验与原服务回归和后续 App／Core 构建、原生界面、物理 PG、
平台 CI、整体验收分别记账。代码和 CI 入口存在不能代替运行结果。Stories
置顶、归档页其余操作、完整转发及频道条件分支继续保留；完整 UI、系统与安装
交付和前两阶段的总验收仍未关闭。移动端和 Wallet 按原定后续阶段处理。

TASK-458 / REQ-165 extends the existing opt-in Windows native observer with
numeric exception/access addresses and ordinary application COM lifecycle phases.
Explicit native-test-only apartment/provider trials compare the unchanged original
video workflow; normal application startup ignores their environment selector.
The apartment guard outlives QApplication and the audio-only monitor dies before
it. Original exits, dispatch, assertions, deadlines and baseline CI probes remain.
Local worker playback controls did not reproduce the hosted audio teardown AV;
this observation/control capability is not a production workaround or causal fix.
Actual source/build/runtime/hosted outcomes remain in the ledger. Portable TLS
has separate TASK-457 evidence; full UI, system, installation and both stages stay open.

TASK-456 / REQ-163 connects the real welcome action to `lng_start_msgs` and the
existing custom-backend explanation to project-owned `lng_intro_backend_about`.
Missing keys retain the exact existing English; reference-only preview copy and
login behavior stay unchanged. The standard `lng_intro_about` claims the official
Telegram app and is not reused for this custom service description. Existing
public language acceptance now observes both welcome consumers before selection
and after real replacement, with raw frames, glyphs and deliberate legacy fallback.
Published Chinese remains an owned test fixture, not a complete translation claim.
Current builds/runtime/platform/stage acceptance remain recorded in the ledger.

TASK-455 / REQ-162 makes the pinned native harness use its selected `--qt-bin`
runtime for DLL and platform-plugin paths. The early Windows probe passes the
installed CI runtime; the full sweep supplies the same argument through its
existing Qt routing. Missing runtime/plugin directories fail before fixture
startup. The optional local default and `TELEGRAM_QT_BIN` remain compatible.
Original pinned UI/API/durable assertions and 120-second deadline are retained;
runtime paths join the existing manifest. Exact453 timeout/dialog observations,
local non-default-runtime checks and later hosted causal acceptance remain
distinct. Product App/Core/service behavior and both stage checkpoints stay open.

TASK-454 / REQ-161 adds an explicit owned-instance PostgreSQL backup acceptance
wrapper around the unchanged existing application snapshot check. A unique fresh
database receives the destructive roundtrip; cleanup is bound to its created OID,
and the parent is never pruned/restored. Ownership/error units are labelled as
injected fixtures, separately from real PG runs. The owned CI job retains its
original repository/Story checks and adds the wrapper with per-step dynamic DSN
and pipefail evidence. Production service/Core/API/UI code stays unchanged;
physical local/candidate/hosted results and overall stage status remain in the ledger.

TASK-453 / REQ-160 routes the unchanged original video-files and SQLite-normal
pinned commands into independent Windows CI probes after the existing native
gates. Narrow log/status evidence is always uploaded before the central sweep;
probe failures retain failure status and the second probe/full sweep still run.
All App, Core and service producers remain TASK-452 bytes. Local source wiring
and mutation checks are separate from required exact-head hosted observations,
causal repairs and full platform/stage acceptance. No runtime failure is waived.

TASK-452 / REQ-159 adds MSVC-x64 smoke-only Windows exception/startup stack
observations for the existing photo-forward and pinned flows. The stateless EXE
handler continues original exception dispatch through late Qt teardown; a one-shot
30-second startup worker samples only its owned main thread and resumes it before
output/unwind. Normal launches remain disabled; original native assertions,
numeric exits and 120-second deadlines are retained. Explicit actual App fault/
stall controls and Windows sweep routing distinguish capability from reproduction.
No memory dumps, command arguments or credentials are recorded; Core and service
boundaries stay unchanged. Implementation, current builds and hosted repair status
are recorded in the ledger. Exact449Windows video C0000005 and pinned startup
timeout causes, full UI/system/install/platform and both stages remain open.
See [native diagnostic boundaries](../development/native-windows-diagnostics.md).

TASK-451 / REQ-158 binds the actual picker title/manual guest entry to the pinned
7.4.4 `lng_languages` key, with the existing `lng_settings_language` lookup as a
legacy fallback when canonical selected/base lookup is unavailable. Explicit
empty canonical values remain empty. The Settings row retains its own key;
picker search placeholder/accessibility use `lng_participant_filter`.
Current resource/native acceptance distinguishes canonical and Settings values,
checks translated search glyphs separately from old probes and exercises a real
old-key-only no-seed JSON/SQLite guest replacement without accounts/sessions.
TASK-450 actual guest integration is locally accepted. Current build/runtime/
render results and remaining exact-head platform feedback belong to the ledger;
complete intro, translation, refresh, UI/system/install and stage checks remain open.

TASK-450 / REQ-157 connects the real primary login Language link to a dedicated
blank-identity backend using the configured provider/endpoint/TLS/trust on the
existing request worker. Public directory and full selected/base resource reads
share bounded admission/cache checks; authenticated difference APIs retain their
contract. Account/generation/modal/configured-publisher guards protect cache and
restart publication. No synthetic account or session is used.
Acceptance requires actual visible guest entry without credentials or cache,
real replacement, no-seed main-CLI JSON/SQLite and reopened zero users/sessions,
plus close/stale/endpoint-change controls and the original private matrix.
Current source/build/runtime/render results belong to the development ledger.
TASK-449 is locally accepted and pushed for new exact-head platform feedback;
old Windows video/pinned causes, complete UI/system/install delivery and both
full stage checkpoints remain open.

TASK-449 / REQ-156 bundles an unchanged pinned static Noto Sans CJK SC Regular
font, original OFL license and copyright/provenance as desktop resources. Native
initialization selects it as application Han fallback on Qt 6.8 and later, with
an older-version compilation guard. The canonical Open Sans contract, primary
Latin family, Qt-free Core and service authorization remain unchanged. Native
language tags add embedded-resource/family/glyph diagnostics while retaining
the existing shaped UI positives and Latin-only missing-glyph negatives.
This addresses the observed 8d6ed76 hosted Windows title missing glyph; that run
skipped the following central sweep. Linux and both macOS architectures produced
readable language frames, but new exact-head Windows and overall acceptance are
still required. Earlier Windows video exit and pinned startup causes remain open.
TASK-448 public language APIs are locally verified; actual prelogin desktop entry,
complete UI/system/install delivery and both stage checkpoints remain unfinished.

TASK-445 / REQ-152 adds Linux CJK runtime font prerequisites and a retained
fontconfig resolution log. Native language acceptance inspects actual Qt shaped
glyphs for cached titles, Settings values and Away dates, with diagnostic JSON
and a local Latin-only missing-glyph control. Original Unicode/layout/ownership
checks remain. The earlier exact-e936 Linux job passed its functional checks
but raw date images had missing Chinese glyphs; those images remain visual FAIL.
Local Windows and wiring results enable a commit, while a new exact-head Linux
glyph check and readable rerender remain required. No package/stage completion.

TASK-444 / REQ-151 strengthens reaction stale acceptance with an actual distinct
Bob login, synchronization and canonical runtime/store/window binding while keeping
the source Alice runtime and held request alive. Native identity witnesses and Python
authentication/API/SQLite checks establish separate accounts and durable preferences;
the original old-response assertion and deadlines remain. The former generation-only
fixture did not establish an account switch. This is a verification coverage repair,
not a production permission change or a claim that earlier hosted failures are fixed.
Exact-head platform feedback and full Desktop/Python acceptance remain required.

TASK-443 / REQ-150 records ordinary forwarding and pinned native process exit,
Windows hexadecimal status, timeout/launch error and elapsed time before failure.
Partial outputs remain evidence; original assertions and 120-second deadlines stay
in force. Flushed smoke-only startup markers separate QApplication construction
from icon loading. These diagnostics do not establish the cause or resolution of
earlier hosted Windows failures; exact-head CI feedback and any confirmed repair
remain required. Product UI, Core and Python service behavior are unchanged.

TASK-442 / REQ-149 wires the existing language validators into platform CI. The
standalone Linux Core build includes and executes the language SDK test. Qt jobs
explicitly build both the SDK and native resource test, execute native JSON/SQLite
workflows and dark tag/update checks, and retain language evidence on failure.
Windows keeps its central validator sweep and uses a separate dark-case evidence
directory. Local workflow checks establish wiring only; exact-head CI runtime
results, earlier Windows exit/startup diagnosis and full platform acceptance remain
separate requirements. This change does not alter product or service behavior.

TASK-441 / REQ-148 adds bounded Qt independent, owned one-pass named tag formatting,
constrained by canonical original templates. Desktop resource formatting skips invalid
selected/base templates before the original fallback; explicit empty values remain empty.
Business next-day/date/time and plain month labels consume this path. Python resource,
permission and persistence contracts are unchanged. Runtime evidence remains in the
task ledger; plural selection, remaining tag/static bindings, curated translations,
bootstrap/refresh and platform/system/install/full-stage acceptance remain open.

TASK-440 / REQ-147 extends language publication with bounded immutable optional
historical versions and an authenticated difference API. Qt independent admission
handles sparse changes, deletions, explicit empty values and full replacement fallback.
The desktop compares selected and base versions, fetches same-origin differences,
and retains the existing scoped whole-cache/restart transaction. Current resources
remain the only directory/full-pack output; old files and optional providers remain
compatible. Runtime results are recorded separately in the task's build and validation evidence.
Full translation coverage, plural/tag rendering, first-install bootstrap, automatic
refresh, cross-platform/system/install acceptance and both stages remain open.

TASK-439 / REQ-146 connects the native Language page to the real directory/full-pack
SDK and portable model, with a bounded atomic local cache, publication provenance,
scoped asynchronous requests, restart/rollback and startup resource restoration. Known
source-key lookups cover Language/Settings and existing Premium/Business label helpers;
full key coverage, plural/tag semantics and curated packs remain open. Explicit
preview reference flows retain their separate fixture boundary. Runtime acceptance and
original CI failures remain recorded in the task ledger; neither stage is complete.

TASK-438 / REQ-145 adds the Qt independent language snapshot model and optional
`ChatBackend` directory/full-pack SDK operations. Resource values are owned; full-set
replacement validates base graphs, UTF-8, bounds and versions before committing.
The control plane checks response identity and typed payloads. Python publication and
account authority retain the TASK-437 implementation. The native implementation is
described above; its bounded source-key coverage does not complete A-11 or either
delivery stage. See
[the language resource contract](../development/language-packs.md).

This is the authoritative reference for what actually exists in the repo
today. Unlike `overall.md` / `server.md` / `client.md` (which capture the
product direction and may still describe placeholder scaffolds), this file
walks the directory tree and annotates every real module with its current
responsibilities and its runtime contract.

## Current desktop/service acceptance scope (2026-12-11)

Desktop stage1 includes Windows, Linux and macOS; Windows is the current priority.
Stages1/2 develop simultaneously by complete feature through UI, Qt-free Core,
Python API, authoritative permissions, durable data and real integration tests.
They are separate acceptance checkpoints, not sequential development phases.
Discuss mobile stage3 and Wallet stage4 after desktop completion. Older Web
wording is not current development authorization.

Current code includes protected saved-session recovery in
[SavedAccountRecovery](../../client/src/app_desktop/accounts/saved_account_recovery.h),
shared account ownership in [AccountSession](../../client/src/accounts/account_session.h),
independent chat views in [ChatStore](../../client/src/chat/chat_store.h), and
prepared-media recovery through the existing account cache/outbox modules.
See the [cache contract](../development/chat-cache.md),
[send contract](../development/message-send.md) and
[current delivery plan](desktop-ui-delivery-plan.md) for implementation and
bounded acceptance evidence, including committed TASK259/260. The old bullets
below about missing protected recovery describe their dated baseline only.

Code and docs must corroborate. Keep reasonable responsibilities, simple clear
code and consistent project style, reusing existing modules and callers.
Full functional/page/service and platform acceptance remains open; passing local
regressions does not establish whole-stage completion. The following module
notes retain their recorded dates and must not override this current scope.

Last audited for desktop backend/identity and supported UI workflows:
2026-11-14. The detailed legacy module notes below include older milestones;
the current contract in this section supersedes their old direct-client,
shared-cache and inferred-peer assumptions.

## Desktop parity audit: current verified changes

- Live desktop code uses `backend::ChatBackend` and its provider factory. Shared
  DTOs live in `backend/backend_models.h`; the project TCP adapter keeps legacy
  `transport::*` aliases. Official Telegram provider is not installed.
- Cache scope includes provider, endpoint/transport/TLS name and account. Owner
  markers reject mismatched/legacy files. Existing legacy cache files remain
  untouched. Account changes and stale async results cannot merge former state.
- Plaintext remembered passwords are removed; account/endpoint metadata stays.
  Password re-entry after restart is the current behavior, pending protected
  session restoration.
- Explicit peer kind and full/delta/removal authority flow through custom
  descriptors, typed parsing, desktop cache and rendering. Names do not grant
  channel, group, bot or service behavior.
- Supported account login, retry, group member selection, media continuation,
  stale peer/view results and closing Contacts during a request have dedicated
  Qt runtime workflow coverage. Synthetic QR/phone reference screens are fixtures.
- Full original-screenshot 1:1 parity remains unproven. Functional GUI capture
  and static token checks are supporting evidence, not pixel acceptance.

See `telegram-compatibility.md` for implemented seams and remaining official
connector/auth/event work. Native store tests include owner/provider/server
isolation, large opaque IDs and authoritative state reconciliation.

---

## System shape

```
+--------------------------+            TCP control plane          +--------------------------+
|  C++ client (Windows)    |  <-- JSON-per-line envelopes --->     |  Python server          |
|                          |                                       |                          |
|  app_desktop.exe         |      UDP media plane (auth-gated)     |  - ThreadedTCPServer    |
|  app_chat.exe            |  <----------- relay --------------->  |  - ThreadedUDPServer    |
|  telegram_like_client.exe|                                       |  - InMemoryState        |
|                          |                                       |  - JSON or SQLite store |
+--------------------------+                                       +--------------------------+
       |                                                                      |
       |  also spoken by:                                                     |
       |                                                                      |
 scripts/chat_cli.py  (dev-only Python interactive CLI)                       |
 scripts/validate_*.py  (Python runtime validators)                           |
```

Control plane: line-delimited JSON over TCP, one persistent socket per
logged-in session. Request/response use matching `correlation_id`; server
pushes (message_deliver, message_edited, message_read_update, etc.) arrive
on the same socket with a `push_*` correlation_id.

Media plane: UDP. Authorized per-session by active remote-session
membership. Three body shapes — legacy echo, structured frame_chunk
subscribe stream, and peer RELAY forwarding. Reliability (NAK + ACK +
tail-loss tick) lives in `reliable_stream.py` as a pure algorithm module;
it is **not yet wired** into the UDP transport.

---

## Top-level layout

```
telegram/
├── CMakeLists.txt                # top of C++ build (adds client/)
├── README.md
├── client/                       # C++20 client — Win32 today, POSIX-ready
│   └── src/
│       ├── CMakeLists.txt        # client_core.lib + CLI/demo/Qt GUI exe targets
│       ├── main.cpp              # entry for telegram_like_client.exe
│       ├── app/                  # scripted demo (app_shell)
│       ├── app_chat/             # interactive chat binary (A3)
│       ├── app_desktop/          # Qt Widgets desktop + local chat store/cache + incremental sync + attachments + devices (C1-C6c)
│       ├── auth/                 # AuthController (placeholder — see § 3.4)
│       ├── chat/                 # ChatController (placeholder)
│       ├── contacts/             # ContactController (placeholder)
│       ├── devices/              # DeviceController (placeholder)
│       ├── remote_control/       # RemoteSessionController (placeholder)
│       ├── net/                  # cross-platform socket abstraction (B1/A1)
│       └── transport/            # wire protocol + control-plane client (A2)
├── server/                       # Python 3.8+ server (stdlib only)
│   ├── main.py                   # argparse entry, wires TCP + UDP
│   └── server/
│       ├── app.py                # ServerApplication + dispatch() router
│       ├── control_plane.py      # ThreadedTCPServer + per-connection handler
│       ├── media_plane.py        # ThreadedUDPServer + frame/relay framing
│       ├── connection_registry.py# session_id -> thread-safe writer
│       ├── protocol.py           # MessageType enum + typed payload dataclasses
│       ├── state.py              # InMemoryState + JSON persistence
│       ├── crypto.py             # PBKDF2-SHA256 password hashing (F2)
│       ├── reliable_stream.py    # standalone NAK/ACK reliability algorithm
│       ├── screen_source.py      # ScreenSource protocol + test patterns
│       └── services/             # one module per service
│           ├── auth.py           # login + register + session resolution
│           ├── chat.py           # conversations, messages, read, edit, attach
│           ├── contacts.py       # directed per-user contact lists
│           ├── input.py          # remote-session input event injection
│           ├── presence.py       # heartbeat + TTL-based online
│           └── remote_session.py # full invite→approve→rendezvous→terminate lifecycle
├── shared/
│   └── include/shared/protocol/  # C++ mirror of wire types
│       ├── control_envelope.h
│       ├── message_types.h
│       ├── errors.h
│       ├── chat_models.h
│       └── remote_session.h
├── scripts/
│   ├── chat_cli.py               # dev-only Python interactive chat CLI
│   └── validate_*.py             # 39 validation scripts
├── docs/
│   ├── architecture/             # this file + overall.md / server.md / client.md / …
│   ├── flows/
│   └── diagrams/
├── build/                        # cmake out-of-source build (gitignored in intent)
```

---

## § 1. Server (Python)

Stdlib only. No third-party dependency. Plain `socketserver.ThreadedTCPServer`
+ `ThreadedUDPServer` for the two planes, JSON files for persistence,
`hashlib.pbkdf2_hmac` + `hmac.compare_digest` for password hashing.

### 1.1 Entry and routing

| File | Purpose |
|---|---|
| `server/main.py` | argparse CLI. `--tcp-server` starts control plane; `--udp-port` optionally starts media plane; `--state-file` picks the JSON persistence path; `--db-file` picks SQLite persistence; `--pg-dsn` picks PostgreSQL persistence; `--attachment-dir` picks blob storage; `--session-ttl-seconds` bounds login session age when nonzero; `--tls-cert-file` / `--tls-key-file` enable native TLS for the TCP control plane; `--screen-source <pattern>[:WxH]` attaches a synthetic frame source. Host, port, db/PG, attachment, session TTL, TLS and UDP settings can also be set through `TELEGRAM_*` environment variables for Docker deployment. Builds one `ServerApplication`, shares it between both planes so they see the same session state. |
| `server/server/app.py` | **`ServerApplication`** is the composition root. Owns `InMemoryState`, one of each service, the `ConnectionRegistry`, and an injectable `clock`. `dispatch(message: dict) -> dict` is the single entry point for every inbound TCP frame — it parses the envelope, resolves the session, dispatches to the matching service method, and handles fan-out of push envelopes. `_fanout_to_conversation` / `_fanout_to_users` generalize the push path so any conversation-scoped event (MESSAGE_DELIVER, MESSAGE_EDITED, MESSAGE_DELETED, MESSAGE_READ_UPDATE, CONVERSATION_UPDATED) reuses the same sender-exclusion rule. |
| `server/server/control_plane.py` | `ThreadedControlPlaneServer` (TCP, optionally TLS). The per-connection handler holds a write-lock, registers the session's writer into the registry on login, unregisters in a finally block. If both TLS certificate and key are provided, accepted sockets are wrapped with a server-side `ssl.SSLContext`; otherwise plaintext behavior remains the default. A TLS login round-trip validator exercises the real handshake path. This is where unsolicited pushes reach the socket. |
| `server/server/media_plane.py` | `ThreadedUdpMediaServer`. Two wire layers: the outer `sid_len|sid|body` envelope (per-session auth gate — silent drop if unauthorized), and the body verb set — legacy echo, `SUB:<count>:<cookie>` frame subscribe, `RELAY:<target_sid>:<body>` peer forward, `HELLO` register. `peer_registry` tracks session_id → last-seen addr; every authorized packet refreshes it. |
| `server/server/connection_registry.py` | Thread-safe `session_id -> writer callable` map. Writers are per-connection closures that hold the handler's write lock so request responses and push pushes never interleave bytes. |

### 1.2 Protocol and state

| File | Purpose |
|---|---|
| `server/server/protocol.py` | Single source of truth for the wire format. `MessageType` StrEnum (~40 values — login, register, message_send, service_command, message_forward, message_reaction, message_pin, message_read, message_edit, conversation_create, heartbeat_ping, presence_query_request, contact_*, attachment_*, remote_*, …). `ErrorCode` StrEnum (~40 codes) with matching human messages. Typed `@dataclass(slots=True)` payloads for every request and response, including message `created_at_ms`, reply/forward metadata, service-command payloads, reaction summary, pinned state, silent/scheduled send flags, attachment filename/mime/size metadata on synced messages, conversation-level pinned/archived/muted state, `ConversationSyncRequestPayload(cursors=..., versions=..., history_limits=..., before_message_ids=...)`, history-page `next_before_message_id` / `has_more`, message-search `offset` / `next_offset` / `has_more`, tdesktop-parity contact edit/share, report reason, leave confirmation, shared-media page payloads, account settings payloads and account feature payloads, and `ConversationChangeDescriptor` for incremental sync. `parse_request` dispatches to per-type parsers. `Envelope` / `RequestMessage` / `ResponseMessage` structs; `make_envelope`, `make_response`, `ServiceError`. |
| `server/server/state.py` | **`InMemoryState`** holds `users`, `devices`, `sessions`, `conversations`, `remote_sessions`, `contacts`, `contact_aliases`, `conversation_reports`, `account_settings`, `account_features`, `attachments`. Conversation records now include a durable `change_seq` and change log for edit/delete/read-marker deltas. It supports JSON `--state-file`, SQLite `--db-file`, and PostgreSQL `--pg-dsn` through `PostgresStateRepository`. `save_runtime_state()` writes the configured backend; `_load_runtime_state()` is defensive for JSON and schema-aware for SQLite/PostgreSQL. `sessions_for_user(uid)` is the fan-out lookup helper. |
| `server/server/crypto.py` | F2 deliverable. `hash_password(pt)` → `pbkdf2_sha256$iter$salt_hex$hash_hex`; `verify_password(pt, stored)` uses `hmac.compare_digest`. 120k iterations, 16 B salt, 32 B derived. |

### 1.3 Services

Each service owns a narrow slice of domain state mutations. All mutations
that need to survive restart call `self._state.save_runtime_state()`.

| File | Responsibility |
|---|---|
| `services/auth.py` | `login()` verifies via `verify_password` then creates a `SessionRecord` (populating `last_seen_at` via injected clock). `register()` validates username regex + password length + uniqueness, then creates user + device + session atomically. `resolve_session(sid)` is the dispatch-layer gate against `INVALID_SESSION`; when configured with `session_ttl_seconds`, expired sessions are removed and reported as invalid. |
| `services/attachment_store.py` | Filesystem-backed `AttachmentBlobStore`. Stores attachment bodies under an attachment blob directory and returns stable blob keys. This is the object-store-ready boundary; replacing it with S3/MinIO later should not require changing `ChatService` validation or the control-plane protocol. |
| `services/chat.py` | The fattest service. `sync_for_user_since` accepts per-conversation `last_message_id` cursors plus change versions, returns newer messages and durable edit/delete/read-marker/reaction/pin/conversation-metadata deltas, supports bounded history pages through `history_limits` / `before_message_ids`, compacts old change entries with a full-sync fallback for stale versions, and falls back to the full conversation for unknown cursors. Message search supports accessible-conversation filtering, offset paging and attachment filename matches. Also owns timestamped `send_message` with optional reply metadata, `forward_message`, reaction toggles, pin/unpin state, `create_conversation` / `add_participant` / `remove_participant`, confirmed self-leave, report reason persistence, shared media/files/links/voice pagination, `mark_read` (forward-only pointer), `edit_message` / `delete_message` (sender-only, soft-delete via `deleted=True`), `send_attachment_message` (1 MB cap, strict base64 validate, size match, metadata in state + content in blob store), `fetch_attachment` (participant-only access, content read from blob store or legacy inline base64). |
| `services/presence.py` | Injectable `clock` + `ttl_seconds` (default 30 s). `touch(sid)` refreshes `last_seen_at`. `is_user_online` / `is_device_online` / `is_session_fresh` all compare `(now - last_seen_at) <= ttl`. `query_users(ids)` returns typed status. `list_devices(uid)` routes `active` flag through the TTL check. |
| `services/contacts.py` | Directed per-user contact lists keyed by owner_user_id. `add` rejects self-adds + duplicates + unknown targets. `edit` stores per-owner display aliases, `share` returns a Telegram-style share string, `remove` clears the alias, and `list` returns descriptors enriched with live presence. |
| `services/input.py` | Remote-session keyboard/mouse input injection. Per-kind data-field validation (`key`, `mouse_move`, `mouse_button`, `scroll`). Records a monotonic event log. Only the requester of an active remote session can inject. |
| `services/remote_session.py` | Full remote-control lifecycle state machine: invite → awaiting_approval → approved → negotiating → terminated (with reject / cancel / disconnect branches). `request_rendezvous()` returns ICE-style candidate list + relay metadata. |

### 1.4 Standalone algorithm module

| File | Purpose |
|---|---|
| `server/server/reliable_stream.py` | `ReliableChannel` — pure algorithm, transport-agnostic. Wire verbs `REL:<seq>:<body>` / `NAK:<seqs>` / `ACK:<hw>`. Sender keeps unacked buffer, retransmits on NAK, trims on cumulative ACK, `tick_retransmit()` for tail-loss recovery. Receiver buffers out-of-order, drains contiguous in-order, re-NAKs on every gap-creating packet, emits cumulative ACK, ignores duplicates. Validated against 30 % random loss + 2-drop + reorder + duplicate + tail-loss scenarios. **Not yet wired** into `media_plane.py` — left for a later integration milestone. |
| `server/server/screen_source.py` | `ScreenSource` protocol + `StaticImageScreenSource` + `build_test_pattern` (gradient/black/white/red) + `make_test_pattern_source` factory. Plugs into `ThreadedUdpMediaServer` via `screen_source=`. |

---

## § 2. Client (C++20)

Built with CMake 3.24+. Currently Windows-only at runtime (MSVC-tested).
POSIX branches in `net/` are structurally correct but not yet
compile-exercised. Two executables + one static library:

- `client_core.lib` — all non-`main` sources
- `telegram_like_client.exe` — scripted demo (`app_shell`)
- `app_chat.exe` — interactive chat binary (A3)
- `app_desktop.exe` — Qt Widgets desktop baseline through incremental sync and device management (C1-C6c)

### 2.1 Networking foundation (`client/src/net/`)

This is the platform-abstracted layer — every socket call in the codebase
must route through here. The `#ifdef _WIN32 / #else` split inside each
file is the only place that knows about Winsock vs POSIX.

| File | Purpose |
|---|---|
| `net/platform.h` | Header-only façade. `using NativeSocket = SOCKET \| int`. `kInvalidSocket`, `kSocketError`, `socklen_type`, `is_valid(NativeSocket)`, `close_native_socket`, `set_recv_timeout_ms`, `native_send/recv/sendto/recvfrom`. Includes `<WinSock2.h>` + `<WS2tcpip.h>` on Win, `<sys/socket.h>` etc. on POSIX. |
| `net/socket_error.h/.cpp` | `NetErrorCode` enum (ok, would_block, timeout, connection_refused, dns_failure, …). `last_native_error()` → `WSAGetLastError()` or `errno`. `map_native_error(int)` → `NetErrorCode`. `describe(code)` returns stable snake_case name. |
| `net/socket_subsystem.h/.cpp` | `SocketSubsystem` RAII guard. On Windows, refcounted `WSAStartup`/`WSACleanup` behind a static mutex so multiple owners each construct/destruct without stepping on each other. On POSIX, no-op. |
| `net/socket_raii.h` | `Socket` — move-only RAII wrapper around `NativeSocket`. `reset`, `release`, `get`, `valid`. |
| `net/tcp_line_client.h/.cpp` | **A1/M67.** Async JSON-line TCP client. Background reader thread drains `\n`-delimited frames into a `std::deque<std::string>` behind mutex + condvar. `send_line()` is thread-safe via a separate write mutex. `wait_for(predicate, timeout_ms)` pops the first matching frame, leaves the rest in queue order. Predicate builders: `match_correlation_id(id)` (naive JSON scan), `match_any()`. Windows builds now expose a Schannel-backed `connect_tls` path with optional dev insecure certificate validation bypass; it compiles but local runtime smoke is blocked by Schannel credential acquisition. Destructor `shutdown(SD_BOTH / SHUT_RDWR)` to unblock `recv()`, then joins the reader. |

### 2.2 Wire & control-plane (`client/src/transport/`)

| File | Purpose |
|---|---|
| `transport/json_value.h/.cpp` | Hand-rolled JSON value + parser. `JsonValue` holds a `variant<nullptr, bool, double, string, array, object>`. `JsonParser` is a simple recursive-descent. `find_member`, `string_or_empty`, `array_size` helpers. |
| `transport/request_messages.h/.cpp` | Dataclass-style request structs + handwritten serializers for the **legacy** control-plane path (login, message_send, remote_* — the set that `app_shell` uses). |
| `transport/response_messages.h/.cpp` | Typed response payload variants + `parse_response_json`. Covers login, device_list, conversation_sync, message_deliver, and the full remote_* family. Does NOT yet cover the E-series push types — those parse via ad-hoc helpers in `control_plane_client.cpp`. |
| `transport/session_gateway_client.h/.cpp` | **Legacy** synchronous request/response TCP client. One send, read until `\n`, return. Used by `app_shell` for its scripted demo flow. Now built on `net/`. |
| `transport/control_plane_client.h/.cpp` | **A2/C3/C5/C6/M52/M54/M55/M56.** High-level typed wrapper around `TcpLineClient`. Every RPC assigns a fresh `rpc_<n>` correlation_id and blocks on the exact match. Typed results with `{ok, error_code, error_message}` for: `login`, `register_user`, `profile_get`, `profile_update`, `search_users`, `search_messages`, `conversation_sync`, `conversation_sync_since`, `conversation_history_page`, `send_message`, `reply_message`, `forward_message`, `toggle_reaction`, `set_message_pin`, `send_attachment`, `fetch_attachment`, `mark_read`, `edit_message`, `delete_message`, `list_contacts` / `add_contact` / `edit_contact` / `share_contact` / `remove_contact`, `account_settings_get` / `account_settings_update`, `account_features_get` / `account_features_update`, `create_conversation` / `add_conversation_participant` / `remove_conversation_participant` / `leave_conversation`, `report_conversation`, `shared_media_page`, `list_devices`, `revoke_device`, `update_device_trust`, `presence_query`, `heartbeat_ping`. Message responses parse `created_at_ms`, reply/forward metadata, reaction summary and pinned state; attachment sync responses parse attachment_id plus filename/mime/size; message-search and shared-media responses parse offset paging flags. Incremental sync cursors carry both `last_message_id` and `version`, history pages carry `next_before_message_id` / `has_more`, and responses parse `changes` plus read markers. A background **dispatcher thread** pulls any frame whose correlation_id starts with `push_` and invokes a single `PushHandler` callback (`type`, `envelope_json`). Optional `start_heartbeat(interval_ms)` spawns a periodic `heartbeat_ping` thread. |
| `transport/udp_media_probe.h/.cpp` | Simple UDP probe matching `media_plane.py`'s `sid_len\|sid\|body` framing. Now uses `net::SocketSubsystem` + `net::Socket`. |
| `transport/udp_frame_stream.h/.cpp` | `subscribe_and_collect(host, port, sid, count, cookie)` — UDP SUB + frame-chunk parser that mirrors the server wire format byte-for-byte (kind='F' \| seq \| payload_len \| width \| height \| timestamp_ms \| codec \| 3 rsv \| body). |

### 2.3 Executables

| File | Purpose |
|---|---|
| `client/src/main.cpp` | Entry for `telegram_like_client.exe` → calls `app_shell`. |
| `client/src/app/app_shell.cpp` | Scripted demo flow: alice+bob login → device_list → conversation_sync → message_send → remote_invite → approve → rendezvous → (optional UDP probe + frame subscribe if `TELEGRAM_LIKE_UDP_PORT` env set) → terminate. Used as an end-to-end smoke test for the legacy path. |
| `client/src/app_chat/main.cpp` | **A3.** Interactive stdin-driven chat binary. Matches `scripts/chat_cli.py` UX: slash commands `/sync /read /edit /del /contacts /add /presence /q`, non-slash lines = `send_message` on the configured conversation. Uses `ControlPlaneClient` + registers a `PushHandler` that pretty-prints MESSAGE_DELIVER / MESSAGE_EDITED / MESSAGE_DELETED / MESSAGE_READ_UPDATE / CONVERSATION_UPDATED. |
| `client/src/app_desktop/main.cpp` | **C1-C6c/C3e + registration/contacts/groups/timeline/profile/search/message-actions UI.** Qt Widgets desktop baseline. Provides host/port/conversation fields, login/register form, profile load/update controls, user discovery search with online/contact flags, chat-list filtering, All/Unread/Pinned/Archived folder tabs, selected-conversation message search with prev/next navigation, server-side search result cards, older-history loading for the selected conversation, left-side conversation list, rich read-only message timeline, composer, live push display, text send, reply/forward/reaction/pin controls, an Attach button, attachment-id save control, stage-based attachment transfer status, contacts add/remove/list controls, group create/member controls and a device-management panel. Device panel lists active/trusted devices, confirms destructive revoke, and can revoke non-current devices or toggle trust. Message rows render through the custom `BubbleListView` / `BubbleDelegate` painter pipeline as Telegram-style inbound/outbound bubbles with timestamps, pending/sent/failed/read status, per-member group read details, reply/forward/reaction/pin metadata, service/date chips, media/document surfaces, image time overlays, reaction affordances, bottom-info metadata (`views` / `comments` / `forwards` / edited / tick) and search match/focused highlighting. Hovering a bubble exposes a Telegram-style action button that opens the same message menu as right-click; that menu now routes quick reaction selection, attachment save/copy actions, reply/forward/pin/delete and inline edit. The composer exposes reply/edit headers, inline edit submission through the message send path, a compact composer status line, retained send-as identity UI state, silent/scheduled send options, emoji/sticker preview with recent token tracking, voice-as-audio attachment state and multi-file photo/video/audio/file drag-drop routing while keeping legacy power-user controls hidden by default. The left chat list exposes real pin/archive/mute and mark-as-read quick actions backed by control-plane RPCs, folder route shortcuts from the row menu, and live All/Unread/Pinned/Archived tab counts. The hamburger drawer routes profile/account, Wallet/Premium/Stories feature state, Emoji Status, account switching, Archived Chats with count plus context menu, Calls, Saved Messages as the current user self-peer, Cloud Storage account-export summary, Reset Scale and a custom Night Mode toggle to real local/server state; the Night Mode toggle applies the theme immediately without the old hidden-checkbox bridge, and the drawer footer lives in the scrollable menu content and resizes with the window like tdesktop's main menu footer. Attachment rows show filename/size metadata, type previews and the save dialog defaults to the known filename. The Telegram Desktop reference shell includes the collapsible right details panel; reference states for channel, one-to-one contact, bot/service and group info render through explicit `DetailPeerKind` classification (`User`, `Bot`, `Service`, `BasicGroup`, `MegaGroup`, `BroadcastChannel`) and separate peer-specific branches so `reference-09-chat-channel-info-panel.png`, `reference-10-chat-user-info-panel.png` and `reference-11-chat-group-info-panel-empty.png` can keep their distinct titles, subtitles, actions, media rows and member/contact sections without leaking group/channel danger actions into one-to-one profiles; one-to-one user info stays as a direct profile surface with a real notifications toggle, media counts and contact actions instead of extra right-column navigation rows. The right details panel now opens/closes through a tdesktop-style right-column helper that tries to extend or shrink the window width outside locked screenshot mode. Service and bot conversations no longer share the same peer kind: official service conversations use notification/security rows, while bot conversations expose command/add-to-group style rows. Official-service rows call the backend `service_command` RPC for `/start`, `/help` and `/security`; slash commands typed directly into the composer take the same service-command path instead of becoming plain chat messages, and typing `/` opens a Telegram-style command suggestion popup for the supported service commands. Shared media/files/links/voice rows are exposed as Telegram-style profile rows or drill-in surfaces rather than visible Qt tab controls; the underlying rows carry message/attachment/link metadata so clicking can focus a message, select an attachment id for saving, or copy a shared link, and their right-click menu exposes focus/copy/save actions while Load-more rows call the server `shared_media_page` provider. Settings General modal rows route into the real settings stack pages for Appearance, Connection, Privacy, Chat Tools, Devices, Contacts and Advanced, plus Proxy opens the proxy settings dialog; Privacy and Connection pages can persist account settings through the server-backed notification/privacy/security/proxy model. The Contacts modal now behaves closer to tdesktop `peer_list_box`: selected rows support edit alias, share-to-clipboard and delete through typed contact RPCs. The Profile modal uses a compact info/profile box shape with top edit/close buttons, avatar header and form-like read-only fields, and its Stories area publishes through the account-features RPC. The right details panel uses real data for shared media/files/links/voice rows, filters group members from `participant_user_ids`, derives profile fields from the selected conversation/user id/message counts instead of fixed screenshot strings, lets member clicks open the Contacts action page for that user, and routes visible action buttons to message focus, mute/unmute, chat info, service/bot command/settings/add-group rows, contact share/edit/delete, block user, backend Gift recording, report-reason submission and confirmed leave. Visible drawer/modal/right-panel buttons now have explicit response coverage: profile edit opens Profile settings, contacts sort toggles A-Z/Z-A, create/proxy overflow menus open concrete routes, proxy share copies a link, FAQ copies the Telegram FAQ URL, and Gift/Wallet/Stories/Emoji Status call account-domain RPCs. Includes `--smoke` / `--smoke-register` / `--smoke-attachment` / `--gui-smoke` / `--smoke-save-dir` mode for non-interactive validation of connect → login/register → local navigation/search → server message search → profile get/update → user search → sync → text send → reply/forward/reaction/pin → incremental sync → device list → contacts add/remove → group create → attachment send/fetch/save plus transfer-status markers and locked desktop reference screenshots. The UI renders from `DesktopChatStore`, loads `--cache-file` before network sync, sends cached cursors to `conversation_sync_since`, and writes after sync/send/push/select/action/history-page. |
| `client/src/app_desktop/desktop_chat_store.h/.cpp` | **C2/C6c/C3e + timeline/search/message actions.** GUI-facing local conversation/message store. Applies full `conversation_sync`, incremental sync, bounded older-history pages, local pending/sent/failed text and attachment send states and push envelopes (`message_deliver`, `message_edited`, `message_deleted`, `message_read_update`, `message_reaction_updated`, `message_pin_updated`), tracks selected conversation, unread counts for unselected conversations, read markers, per-conversation `last_message_id` plus `sync_version` cursors, history-page `next_before_message_id` / `has_more`, and conversation-level pinned/archived/muted flags for folder filtering and quick actions. It retains timestamps, reply/forward metadata, reaction summary, pinned state, silent/scheduled flags, attachment IDs plus filename/mime/size/preview metadata for local sends/cache reloads, supports local conversation filtering and selected-conversation message search, feeds the `BubbleMessageModel` painter roles plus testable text/HTML snapshots with match/focused markers, and can save/load its JSON cache. Cached state displays first, then incremental sync merges missed messages, applies edit/delete/read-marker/reaction/pin deltas and updates title/participant metadata from the server. |

### 2.4 Controller placeholders

`client/src/{auth,chat,contacts,devices,remote_control}/*_controller.*` are
empty shells preserved from the original scaffold. They define module
boundaries but do not carry real logic — actual chat logic lives in
`transport/control_plane_client.cpp` today. When a UI layer (Qt / Android /
iOS) lands, these controllers are the intended attach points for
view-model orchestration.

---

## § 3. Shared protocol (`shared/include/shared/protocol/`)

C++ mirror of the Python `protocol.py`. Kept byte-identical wire values
across both sides.

| Header | Purpose |
|---|---|
| `message_types.h` | `enum class MessageType` + `to_string()`. Mirrors Python `MessageType` enum values. |
| `control_envelope.h` | Envelope fields (`type`, `correlation_id`, `session_id`, `actor_user_id`, `sequence`). |
| `errors.h` | `enum class ErrorCode` + `to_wire` / `from_wire` helpers. Matches Python `ErrorCode`. |
| `chat_models.h` | Shared struct shapes for conversation / message descriptors. |
| `remote_session.h` | Remote-session state enum + payload shapes. |

---

## § 4. Dev tooling

### 4.1 `scripts/chat_cli.py`

Interactive Python chat client. Same UX as `app_chat.exe`. Kept as a
dev-only tool — do not build UI on top of it. Used for quick two-terminal
manual testing.

### 4.2 Runtime validators

36 scripts. Each is standalone — no pytest, no fixture
framework. Convention: `SCENARIOS = [(name, fn), ...]`; each scenario
function raises on failure; `main()` returns non-zero if any fail.

| Validator | Covers |
|---|---|
| `validate_typed_errors.py` | Every `ErrorCode` has a human message + dispatch returns typed codes for the full known error set. |
| `validate_session_persistence.py` | Session counter recovery; session survives restart; no-state-file stays in-memory. |
| `validate_session_hardening.py` | Configured login-session TTL expiry, heartbeat refresh and zero-TTL legacy behavior. |
| `validate_tls_config.py` | Native TLS control-plane config guards: plaintext default, cert/key pair requirement and invalid material rejection. |
| `validate_tls_handshake.py` | Generates a temporary self-signed cert, starts the TLS control plane and performs a TLS login request. |
| `validate_tls_deployment_config.py` | Static checks for the Docker `nginx` TLS termination profiles and proxy configs, including the default SQLite service and PostgreSQL-backed service. |
| `validate_tls_dev_cert.py` | Verifies `generate_tls_dev_cert.py` emits usable PEM material and refuses accidental overwrite by default. |
| `validate_tls_proxy_smoke.py` | Performs a TLS login request through a Docker nginx stream proxy. Defaults to the SQLite-backed proxy on port 8443; can target the PostgreSQL-backed proxy on 8444. |
| `validate_cpp_tls_client.py` | Starts native TLS server mode and drives `app_chat.exe --tls --tls-insecure` through login/sync. Currently documents a local Schannel `SEC_E_NO_CREDENTIALS` blocker. |
| `validate_empty_state_file.py` | `_load_runtime_state` is defensive vs empty / whitespace / missing-path. |
| `validate_terminate_disconnect.py` | Remote session terminate + disconnect + post-terminal guards. |
| `validate_rendezvous.py` | Rendezvous state transitions + candidate list shape + actor auth. |
| `validate_udp_media.py` / `_auth.py` / `_relay.py` | UDP echo, per-session auth drop, peer relay, registry refresh. |
| `validate_media_frames.py` / `validate_screen_source.py` | Structured frame_chunk stream + synthetic screen source patterns. |
| `validate_input_injection.py` | Key/mouse/scroll input events, per-kind validation, seq monotonicity. |
| `validate_reliable_stream.py` | ReliableChannel under clean / drops / reorder / duplicate / 30 % random loss. |
| `validate_message_fanout.py` | Real TCP server, 2 clients, MESSAGE_DELIVER push to others + not to sender. |
| `validate_presence_heartbeat.py` | FakeClock + short TTL: login populates last_seen_at, heartbeat refreshes, stale flips offline. |
| `validate_registration.py` | Register flow, password hashed (not plaintext), uniqueness, persistence. |
| `validate_group_conversations.py` | Create, add/remove participant, fan-out, persistence. |
| `validate_incremental_sync.py` | C6 `conversation_sync` cursor semantics: newer messages only, no-change empty response, unknown-cursor full fallback, new conversation inclusion, edit/delete/read-marker deltas, membership metadata deltas, JSON/SQLite change-log persistence and compacted-log full fallback. |
| `validate_read_receipts.py` | mark_read advances pointer forward-only, push to others, sync exposes markers. |
| `validate_message_edit_delete.py` | Sender-only auth, push, soft-delete, reject after delete. |
| `validate_message_actions.py` | Reply metadata, forwarded-message metadata, reaction toggle summaries, pin/unpin state, fan-out, conversation_sync descriptors and SQLite persistence of action metadata. |
| `validate_message_search.py` | Server-side message search across accessible conversations, optional conversation scoping, non-participant exclusion, attachment filename matches and empty-query rejection. |
| `validate_history_paging.py` | Server-side history pages from newest to older with `next_before_message_id`, plus message-search offset paging without overlap. |
| `validate_contacts.py` | Add/remove/list, directed semantics, presence-aware online flag. |
| `validate_tdesktop_parity_backend.py` | Runtime control-plane validator for tdesktop-parity backend contracts: contact edit/share/delete, report reason validation, leave confirmation and shared-media provider pagination. |
| `validate_tdesktop_account_domains.py` | Runtime control-plane validator for account-domain settings/features: notification/privacy/security/proxy preferences and Premium/Wallet/Stories/Emoji Status/Gift state. |
| `validate_profile_search.py` | Current profile get/update, display-name validation and persistence, user search by identity/display text, self-exclusion, online/contact flags. |
| `validate_attachments.py` | Size cap, base64 validation, fetch auth, metadata-vs-blob separation, blob restart round-trip, legacy inline-base64 migration and sync descriptor coverage for attachment id plus filename/mime/size metadata. |
| `validate_cpp_chat_e2e.py` | Spawns Python server + 2 real `app_chat.exe` subprocesses, asserts bob's push handler prints alice's MESSAGE_DELIVER. |
| `validate_desktop_smoke.py` | Spawns Python server + real `app_desktop.exe --smoke`, asserts the Qt desktop target can connect, log in, exercise local chat/message navigation search, server message search through `ControlPlaneClient`, get/update profile, search users, sync, send, reply/forward/react/pin a message, perform incremental sync, list devices, add/remove a contact, create a group, send/fetch/save an attachment through `ControlPlaneClient`, emit upload/download/save transfer-status markers, and register a new account via `--smoke-register`. |
| `validate_desktop_composer_interactions.py` | Static P1 desktop parity validator for composer-side interactions: retained send-as UI state, compact composer status line, emoji/sticker preview and recent tokens, and preservation of silent/scheduled backend send paths. |
| `validate_desktop_message_interactions.py` | Static P1 desktop parity validator for message-surface interactions: bubble hover action hit-test, quick reaction selector wiring, attachment save/copy actions from the message menu, and inline composer edit submission. |
| `validate_desktop_sidebar_interactions.py` | Static P1 desktop parity validator for left-column and drawer interactions: folder tab counts, row folder routing, mark-as-read, drawer account expansion, archive count and animated Night Mode toggle. |
| `validate_desktop_button_responses.py` | Static desktop button-response validator for visible drawer rows, modal tool buttons, proxy/help controls and right-panel leave/report/gift actions. |
| `validate_desktop_right_panel.py` | Static tdesktop right-column validator for clean Profile section navigation into Media/Members, user contact actions, group member search/profile media and channel subscribers/discussion/similar-channel rows. |
| `validate_desktop_tdesktop_parity_functions.py` | Static desktop validator for the current tdesktop parity batch: compact Profile modal, peer-list Contacts actions, right-panel report/leave/shared-media routing and typed client RPC exposure. |
| `validate_desktop_account_domain_wiring.py` | Static desktop validator for Settings/Gift/Wallet/Stories/Emoji Status account-domain RPC wiring. |
| `validate_desktop_service_interactions.py` | Static desktop parity validator for service/bot right-panel branch and command rows, settings-row routing into real pages/proxy dialog, typed service commands, command suggestions, and actionable shared media rows plus context menus. |
| `validate_service_commands.py` | Runtime control-plane validator for service/bot commands: `/start`, `/help`, `/security`, unknown-command guidance, empty-command rejection, and sync visibility for stored command/reply history. |
| `validate_device_management.py` | Covers trust/untrust, non-current device revoke, current-device revoke denial and SQLite persistence of trust state. |
| `validate_sqlite_persistence.py` | Exercises `--db-file` persistence for sessions, messages, contacts, remote sessions and attachments, plus a JSON-mode regression guard. |
| `validate_postgres_repository.py` | Exercises the PostgreSQL repository-backed runtime domains and schema version marker. |
| `validate_postgres_backup_restore.py` | App-level repository backup/restore round trip for messages, contacts, attachments and remote sessions. |
| `app_desktop_store_test.exe` | C++ store-level test binary covering sync initialization, sent/pushed message merge, attachment metadata and preview retention, edit/delete/read-marker/reaction/pin mutation, unread count for unselected conversations, cache save/load, full-sync reconciliation, incremental merge, edit and message-action delta application, metadata delta application, pending/failed local send state, group per-member read details, rich HTML bubble rendering, legacy timestamp fallback, local navigation search/filtering, clickable message-action targets and per-conversation cursor/version persistence. |

---

## § 5. Data flow example — `message_send` end-to-end

To anchor module responsibilities, here is what happens when Alice sends
a message from `app_chat.exe`:

1. `app_chat/main.cpp` reads stdin, calls `ControlPlaneClient::send_message(conv, text)`.
2. `control_plane_client.cpp` composes a `{type:"message_send", correlation_id:"rpc_N", payload:{conversation_id, text}, …}` envelope and calls `TcpLineClient::send_line`.
3. `tcp_line_client.cpp` sends `envelope + "\n"` through `net::native_send` — which on Windows becomes `::send(SOCKET, const char*, int, 0)`.
4. Server `control_plane.py::_ControlPlaneHandler` reads the line, hands it to `app.dispatch(message)`.
5. `app.py::dispatch` → `MESSAGE_SEND` branch → `ChatService.send_message` validates participant + non-empty + creates message record + calls `state.save_runtime_state()`.
6. `app.py` then calls `_fanout_to_conversation(...)` which iterates every participant session (via `state.sessions_for_user`), composes a `MESSAGE_DELIVER` envelope with `correlation_id="push_<msg_id>"` and recipient's `session_id`, and calls `connection_registry.push(sid, envelope)` — which grabs the target handler's write-lock and flushes the bytes.
7. The original handler writes the RPC response (typed MESSAGE_DELIVER with alice's own correlation_id) back to Alice's socket.
8. Alice's `TcpLineClient` reader-thread pushes the RPC response frame into the inbox; her `wait_for(match_correlation_id("rpc_N"))` returns it; `send_message` returns an `ok` result to app_chat.
9. Bob's `TcpLineClient` reader-thread pushes the `push_*` frame into his inbox; his dispatcher thread matches the `push_` predicate, calls his `PushHandler`, which in `app_chat` prints `[u_alice] <text>  (msg=msg_N)` to stdout.

---

## § 6. Build + run quick reference

```bash
# Server (Python 3.8+ stdlib — no venv needed for dev)
python -m server.main --tcp-server --port 8787 --state-file <path>.json

# Optional: also serve UDP media plane with a synthetic gradient source
python -m server.main --tcp-server --port 8787 --udp-port 8787 \
                     --screen-source gradient:24x16 --state-file <path>.json

# C++ client build (configure once, build many times)
cmake -S . -B build
cmake --build build --config Debug

# Interactive chat (two terminals)
./build/client/src/Debug/app_chat.exe --user alice --password alice_pw --device dev_alice_win
./build/client/src/Debug/app_chat.exe --user bob   --password bob_pw   --device dev_bob_win

# Python equivalent for quick testing
python scripts/chat_cli.py --user alice --password alice_pw --device dev_alice_win

# Run a validator (any one)
python scripts/validate_message_fanout.py

# Run all validators
for f in scripts/validate_*.py; do python "$f" 2>&1 | tail -2; done
```

---

## § 7. Local development records

Skill execution ledgers stay local and are ignored by Git. Builds and CI
do not depend on a developer skill installation or local ledger files.

---

## § 8. Known gaps / deferred

| Area | Why it's not here yet |
|---|---|
| POSIX compile path | Code structurally correct; CI now builds Linux + macOS + Windows + Android on every push (M89/M113/M130). |
| C++ client parity with E-series | `app_chat` covers send / read / edit / delete / contacts / presence. `app_desktop` covers registration, profile update, user discovery, contacts, group creation/member management, attachments + image preview, byte-level chunked upload progress, **Remote control + Call settings pages** (M108/M128). |
| AuthService / ChatService callsite refactor for transactional PG writes | Per-entity `upsert_user` / `upsert_session` / `delete_session` / `upsert_remote_session` methods exist on PostgresStateRepository (M129) but the legacy snapshot `save()` is still called by the dispatch path. Wiring AuthService and ChatService to call the per-entity methods on every write is a focused future milestone. |
| UI layer breadth (Android / iOS / Web) | Android (Qt Quick QML, M85) + Web (HTML/JS browser client, M110/M123/M124) shipped. iOS scaffold (Info.plist + CMake guard) ready for a real macOS host (PA-010). Mobile QML now covers Settings hub + Profile / Contacts / Devices / Search / Attachments / RemoteControl / Call (M120-M122) plus the same account settings/features RPC bridge used by desktop for notifications, privacy, security, proxy, Premium/Wallet/Gifts/Stories and Emoji Status. The browser client now keeps its 3-pane shape but adds a right info/settings panel, shared-media pagination and message-row reaction/pin/edit/delete actions over the same WebSocket control-plane envelopes. |
| Desktop visual reference gates | Tracked `desktop-reference-map.json`; strict original `--parity` reports dimension/pixel/coverage failures; missing captures never pass. GUI smoke is functional evidence only. Intro source masks and logical PNG window coordinates restored; main header icons/text surfaces and classic light bubble contrast repaired. Eight modal alignments and JPEG scale remain unverified; full UI parity remains incomplete. See `tdesktop-parity-audit.md`. |
| Real audio / video codecs + capture / playback | Signaling FSM + AEAD-sealed audio frame transport ship today (M109/M127/M128); `PassThroughCodec` is the default and `OpusCodec` is a stub gated on PA-012 (libopus / opuslib). Real platform capture / playback (CoreAudio / WASAPI / ALSA / AAudio) is the next deliverable when PA-012 lands. |
| Designer-supplied PWA icon assets | The browser client (M110/M124) ships an installable PWA manifest + service worker, but `/icons/*` paths are intentionally not yet served — a designer asset bundle is the next deliverable. |
| Product-grade desktop UI polish | Telegram-style 3-pane shell + side menu + 8-page Settings + Remote + Call panels + right info reference states + `BubbleListView` painted message timeline + composer send-as/options/drop-zone controls + design-token palette + real image preview (M125) + byte-level upload progress (M126) ship. Remaining polish: deeper reaction selector/sticker panel behavior, advanced conflict recovery metadata, bot/service-specific right-column variants and CSS-style design system coverage for every QSS literal. |
| TLS/client transport parity | The Python TCP control plane can run native TLS with configured PEM material and has a real TLS login smoke. Docker includes `nginx` stream TLS termination profiles for the SQLite-backed service on 8443 and the PostgreSQL-backed service on 8444; a dev cert generator and proxy smoke validator are available. The SQLite proxy has live smoke evidence; PostgreSQL proxy live smoke is a pending action until approved. C++ clients expose `--tls` / `--tls-insecure` and `ControlPlaneClient::connect_tls` on Windows via Schannel, but direct runtime smoke is still partial because this environment returns `SEC_E_NO_CREDENTIALS` during credential acquisition. |
| Linux Docker deployment | `deploy/docker/server.Dockerfile`, `deploy/docker/docker-compose.yml`, `deploy/docker/README.md` and `scripts/deploy_wsl_docker.ps1` define the default Linux container path. The default server exposes 8787 and persists SQLite state plus attachments under `/data`; SQLite remains the default local-test backend. The `postgres` profile starts PostgreSQL plus `telegram-server-postgres` on port 8788 using `TELEGRAM_PG_DSN`. WSL Docker build/up/smoke has passed with Docker daemon proxy configured. |
| PostgreSQL repository boundary | `server/server/repositories.py` contains the production repository slice. `PostgresStateRepository` normalizes users, devices, sessions, conversations, messages, conversation change logs, contacts, attachment metadata and remote sessions into PostgreSQL tables in a single save transaction. It creates `schema_migrations`, records the current repository schema version, and is covered by a backup/restore round-trip validator. The JSONB runtime snapshot remains only as a compatibility fallback for older databases. `InMemoryState(pg_dsn=...)` delegates load/save to this repository; `--pg-dsn` / `TELEGRAM_PG_DSN` enable it. |
| Windows package staging | `scripts/package_windows_desktop.ps1` stages the three existing executables, licenses, checksums and optional ZIP/Inno installer. Deployment selects Qt 6.11.3 from build metadata or `-QtBinDir`; x64 Release packages carry official VC143 runtime DLLs from the build's Visual Studio redistributable directory or `-VcRuntimeDir`. `-SkipQtDeploy` retains bare developer staging. `scripts/validate_windows_package.ps1 -Config Release -DeployRuntime` checks Qt/CRT presence and complete payload/ZIP hashes; Windows CI runs this mode. Actual installed library origins, signing, clean-OS and full platform acceptance remain separate checkpoints in `desktop-ui-delivery-plan.md`. |

---

## § 9. Sibling docs

- `overall.md` — product direction, long-term phase plan (older, still mostly valid as vision)
- `server.md` / `client.md` — per-side deep-dive (descriptions of **intended** boundaries; reference this file for current state)
- `remote-control.md` / `telegram-compatibility.md` — subsystem notes
- `implementation-roadmap.md` — multi-phase plan
- `document-maintenance.md` — rule: docs are part of the implementation, update in the same change set
- `../flows/*.md` and `../diagrams/*.mmd` — user/system flow documents + Mermaid diagrams


## Desktop UI parity expansion (TASK-5 / REQ-5)

The actual Qt Widgets frontend now shares pinned Telegram Desktop artwork/fonts, a native-height multiline composer, an emoji popup, local-preview recording states, a dedicated call surface, client-layer sheets, and Windows caption/tray preferences. Contact/profile/group/channel forms and settings entry points use the same application controllers. Modern centered info covers and legacy horizontal JPEG-family covers are separate, declared capture variants. Media/contact rows follow source38px geometry; member rows use58px. Internal peer IDs are not substituted for missing phone/bio/public-link metadata.

`preview-ui.cmd` and `app_desktop_preview.exe` select the in-memory desktop-only provider explicitly. Production startup, provider selection, account/cache ownership and typed RPCs remain separate. Preview microphone paths generate sample WAV without device access. Provider authorization, call media, real audio devices, payment, server-side notification/folder/TTL settings and contact phone privacy are unverified. Local controls do not claim remote effects.

The reference map inventories34 supplied originals and35 actual capture states.26 PNG-family capture geometries are declared verified; nine JPEG-family alignments remain unverified. Source geometry, screenshot reachability and pixel acceptance are distinct. No original reference is promoted to a trusted baseline. See [UI trace](desktop-ui-trace.md), [preview guide](desktop-ui-preview.md) and [parity audit](tdesktop-parity-audit.md) for evidence and remaining differences.

TASK-5 frontend update (2026-11-14): native Settings hub now follows the96px source cover and40px icon/38px plain row styles, with search, profile QR, scroll, interface scale and native subpages. Country picker contains231 official fallback countries; folders filter actual chats and are scoped by provider/server/account. Notification geometry/privacy and preview voice capture/playback controls have isolated actualQt tests. Real media hardware, official auth/provider and enforced privacy remain unverified/unavailable. Reference coverage is35 captured states for34 originals,26 established PNG layout contracts plus9 inferredJPEG contracts. Strict pixel parity remains FAIL; see desktop-ui-trace.md and tdesktop-parity-audit.md for evidence and boundaries.

## Integer language plurals — TASK-446

The shared Qt-free language model now selects integer plural forms using the pinned
Telegram Desktop 7.4.4 language rules. Group member and channel subscriber subtitles
use this model and desktop-local decimal formatting. The selected descriptor's
`plural_code` controls translated families, including inherited forms; families
without published values retain original English selection.

The existing flat service resource contract is unchanged: missing forms inherit by
key, explicit empty strings stay empty, and invalid tagged forms fall through to
the base then original English. Canonical variants define permitted tags together;
inserted values remain owned and are never parsed again. This adapter does not
reinterpret flat records as MTProto grouped plurals.

Acceptance requires current Core/cache/native/API/durable regression evidence.
The new owned catalogue separates Chinese display text from Russian plural rules
to verify metadata handling with actual group/channel membership. It is a test
fixture. Fractional and shortened count consumers, remaining language resources,
full desktop UI, platform integration and installation, and the first two stage
acceptance checkpoints remain open. Linux glyph acceptance still needs new exact
head CI evidence and readable raw light/dark frames.

The Qt CI language steps also schedule the explicit dark plural scenario on Linux,
both macOS architectures and Windows, with separate retained `plurals-dark` output.
The default native matrix includes the light plural scenario; the extra command
completes the theme coverage already checked locally in TASK-446. CI scheduling
requires new exact-head runtime results and raw-image review before platform
acceptance. The completed old `e93671a` Windows run remains 334 passed, 2 failed,
49 skipped: an access violation after media functional success and a pinned flow
timeout before the QApplication constructed marker. Their causes remain open.
# 登录前语言引导的服务与 Core 边界（TASK-448）

Python 服务新增独立的 `public_languages_get_request` / `public_language_pack_get_request`，只返回管理员明确公开的当前语言目录和完整资源。`--public-language-code` 可重复指定；默认公开集合为空，代码必须已存在、不可重复，并显式包含完整基语言链。未列入的基语言不会被自动公开。公开接口要求空账号及会话，原有账号语言接口和差量接口继续鉴权。

无 Qt SDK 提供可选的 `public_languages()` / `public_language_pack()`，复用有界资源解析；公开响应必须属于独立命名空间且身份为空，已登录 SDK 不允许调用这些公开方法。真实 TCP 和无演示账号的 main CLI 已作为现有语言验证器的检查路径；JSON、SQLite 分别检查服务进程替换及重新打开持久数据后账号、会话仍为空。语言发布配置仍由运营文件提供，不是新建的账号数据，也不包含虚构的完整翻译。

这是首次安装功能的服务与 Core 部分。真实桌面登录前语言页、选择、缓存、确认及实际重启的完整联调仍须紧接着实现与验收；本条不表示语言功能、第一阶段或第二阶段已完成。新增公开方法涉及共享接口头文件，当前实际工作树和独立候选均须重新构建并验证兼容性，不用旧 GUI 程序代替当前源码构建。
# TASK-457：便携 Core TLS（开发与验收进行中）

Linux／macOS 的 `connect_tls` 原先直接失败，现正在接入 OpenSSL 3，保持 Core 无 Qt、Windows
Schannel 接口及 Python 权限与持久化边界。新增真实 Python TLS 和原生语言页面联调入口，分别
覆盖传输、账号权限、服务重启与 UI 真实进程替换。实现说明见
[便携 TLS](../development/portable-tls.md)。当前仍需实际／候选工作树构建、运行、渲染及平台 CI
结果；本条不是通过记录。完整桌面、系统集成、安装交付及前两阶段总体验收仍未完成。
# Profile Story top pins continuation

Real My Profile top pins now use the existing atomic Story management path
through the Qt-free client and authenticated Python service. Account feature
data owns the ordered list and three-pin limit; profile paging, read state and
old APIs retain their contracts. Native selection/menu/grid decorations project
service state. Verification and current-platform results are recorded in the
idea-to-code TASK-460 ledger; implementation alone does not complete either
Desktop or Python acceptance stage.

### TASK-461: Windows cached-audio application ownership (in progress)

The first Windows audio-enabled cached-video worker now establishes a public
application-owned Qt audio provider before starting. Per-clip decoding and
existing draining remain asynchronous; no-audio/GIF and non-Windows paths retain
their guards. The lazy signal connection initializes the backend and includes
synchronous endpoint enumeration, so hardware-dependent latency keeps its
original workflow deadline and acceptance boundary.

The new actual native output check requires both final application phases on
the same owner with an explicit apartment. Three valid and16 invalid metadata
fixtures pass the checker contract. A retained normal4f App completes the real
video forward with numeric0 but the new check rejects its implicitMTA end phases
as expected. This is a regression guard baseline, not a reproduced or repaired
access violation. New normal actual/candidate builds, affected real workflows,
raw frames, complete393 sweeps and new exact-head full platform results remain
pending. Original5f Windows failure and current4f feedback are retained.

Details: `docs/development/native-audio-ownership.md`. Complete desktop/Python
stages, remaining Story/archive/forward/channel UI, system integration and
installation delivery remain open. Android/iOS and Wallet keep their later order.

### TASK-463 / REQ-170: real own Recent Stories source

Own-profile Recent now has a dedicated Qt controller backed by the existing
authenticated active/media APIs and shared Qt-free Story order helpers. It
fetches every active page, renders three actual image/video previews and opens
the existing player directly. Refresh/error/retry and account/page lifetime
guards are implemented. No production Python protocol or Core interface was
changed. Development TCP JSON/SQLite/public CLI, physical PostgreSQL and native
results are recorded in the ledger. Final actual/full candidate builds, raw
frame review, original regressions, overall sweep and exact-head hosted
platform evidence have separate acceptance records.
This does not accept the full viewer or either of the first two whole stages.
Android/iOS remain stage three; Wallet remains stage four and is not implemented.

### TASK-464 / REQ-171: native album source and tab reorder, acceptance pending

Native own-profile album tabs now use actual string IDs and authenticated data.
The grid/player explicitly preserve stored album member order; default publication
ordering stays compatible elsewhere. A Qt-free reorder API reaches Python's
existing owner/global-revision/durable account feature authority, with exact
permutation checks, no-op and rollback. Native drafts apply only explicitly;
errors reconcile canonical data. Development normal Windows App/Core builds,
actual typed Core, TCP JSON/SQLite, public CLI replacement and owned PostgreSQL
checks passed. Native48 active-fixture cases, two hidden/expired member-source
cases and Windows-QPA4 samples passed. The ledger records final actual/candidate,
regression, physical PostgreSQL, raw-page and exact-head hosted evidence separately.
Neither whole stage is accepted by these development results.
