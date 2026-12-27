# Story 网格真实管理

本功能接通自己资料页的选择、删除和归档：原生网格／选择栏 → Qt 无关的
`ChatBackend`／`ControlPlaneClient` → 认证后的 Python API → 权限和持久化。
原有 `story_manage_request` 单条接口及返回字段继续使用。

这部分记录 TASK-459 的 D-02／P-03 首批管理链路。后续置顶／取消置顶的
顺序和上限见本页“Profile Story pins”。归档页其余操作、完整转发、频道
Stories、整页视觉、系统及安装交付仍须分别完成。
不能由本功能的源码、一个成功截图或单个平台作业推断整个阶段通过。

## 协议和账号边界

`story_manage_batch_request` 使用以下字段：

| 字段 | 含义 |
| --- | --- |
| `story_ids` | 1 至 100 个不重复的 Story 标识；与现有网格选择上限一致 |
| `operation` | `delete`、`add_to_profile` 或 `remove_from_profile` |
| `request_id` | 一次操作的 32 位小写十六进制标识，供不确定结果重试 |

服务从有效会话取得操作者，逐项检查所有权。调用方提供的账号字段不授予权限。
空、重复、过量、类型错误及混合了他人／失效 Story 的选择在修改前拒绝。
自己资料页当前提供 Delete／Archive，资料成员关系的批量 API 另可供后续
归档页接入；不把没有接入的入口显示为已实现。

成功的 `story_manage_batch_response` 回显 `owner_user_id`、`operation`、
`managed_story_ids` 和 `request_id`。Core 必须确认完整的账号、操作、ID 集合
和请求标识，才能报告成功。缺项、重复、错误账号、错误操作或错误请求标识
都不是成功 ACK。

## 原子保存和重试

既有单条操作与批量操作共用已校验的状态修改实现。按既有顺序取得
`stories_lock`、`account_settings_lock`、`persistence_guard`：先准备全部
Story／相册／回执替换，再执行一次耐久保存。删除会清理相册引用，相册修订
只增加一次；保存失败则恢复所有选中 Story、原相册内容／修订和原回执状态。
媒体文件在保存成功后才清理。成员关系修改不删除媒体，也不修改独立的阅读
高水位、发布顺序或原有 50 条分页游标。

回执保存在当前账号的 `account_features.story_management` 中，沿用项目已有
操作回执的有限保留策略：七天、每账号最多 4096 条。已提交操作以同一个
`request_id` 和相同内容重试时不再次修改数据；换账号或更换操作／选择不能
复用该次成功。请求标识只识别操作意图，不承担认证。

Core 复用 `MutationRequestCache`。超时、未知保存结果或无效 ACK 保留原操作
标识，以便查询相同意图；成功或明确拒绝后清理相应项。超时不等于服务回滚。

## 原生页面

真实 `ProfileStoriesController` 继续负责分页、缩略图和刷新，并管理已选 ID、
范围选择、键盘操作和菜单失效。Main 复用既有图标菜单、原生确认框和后台请求
机制。确认前取消不提交写入；错误保留确认框与重试；有效 ACK 后清除选择，
重新读取服务数据。

页面、provider、账号、scope 和会话 generation 共同约束异步回调。已关闭或
切换账号的页面不会接收旧结果。被其他弹层遮盖的有效结果只结束自己的确认框，
不会关闭无关弹层；返回资料页后恢复可用的选择状态。发出请求后关闭页面不表示
撤销已经提交的服务操作。

选择栏新增独立的 `can_toggle_pin`，缺省保持既有预览行为。TASK-459 首批
入口未显示当时尚未接入的置顶或转发操作；后续真实置顶入口由服务返回的
能力元数据启用。预览适配器仍是预览用途，不能代替 Python 权限或成功回执。

## 验证入口

普通 Windows 构建及实际 Core／服务检查示例：

```powershell
cmake --build build --config Release --target app_desktop story_management_test
python scripts/validate_story_management.py --binary build/client/src/core/Release/story_management_test.exe --evidence-dir artifacts/story-management/sdk
python scripts/validate_desktop_story_management.py --binary build/client/src/Release/app_desktop.exe --qt-bin "$env:QT_ROOT_DIR/bin" --evidence-dir artifacts/story-management/native
```

本地持续验证使用独立的工作树／完整候选输出目录，保留用户正在运行的程序。
不能用旧 App 的成功验证新源码。

服务检查包含实际 TCP 权限、原子回滚、相册清理、原单条兼容、JSON／SQLite
真实 CLI 进程重启及回执重放。`--binary` 增加编译后 Core 的十种真实请求／
故障 ACK 场景；省略时明确标记 Core 未验证。`--pg-dsn` 只用于自有父实例，
检查会创建并清理独立 schema；省略时明确标记物理 PostgreSQL 未验证。

原生完整矩阵为两种存储 × 明暗主题 × 七种场景：删除、归档、保存失败、
丢失 ACK、关闭、遮盖、实际独立 Bob 账号切换。保留每个子进程的真实退出码、
超时状态、请求结果和原始截图；截图需要额外人工核对。保存失败、丢弃／暂缓
回复和回执时钟／容量是明确的自有故障夹具。

原有五个资料刷新／媒体／失败／关闭／51–52 条分页与定时刷新场景保持原断言。
Windows、Linux、macOS 的编译／运行与原始画面，独立 Linux 无 Qt Core，以及
物理 PostgreSQL 结果分别记录。当前实现的验收状态以开发账本和对应源码、
程序、原始报告为准，不从 CI 接线或代码存在推断已通过。
## 真实 Story Archive

自己的资料页在实际服务返回非空归档后显示 Archive 入口。入口使用既有原生
Story Archive 页面和同一个 `ProfileStoriesController` 的归档模式，读取认证
账号的过期 Stories。归档成员关系独立于 `on_profile`：发布到资料页、移出资料页
和置顶都保留归档项目；删除才移除项目。归档按发布时间及 ID 自然分页，每页
最多 50 条，不继承资料页置顶顺序或置顶角标；隐藏于资料页的项目保留隐藏标记。

混合选择提供 Post to Profile；全部已在资料页的选择提供 Archive，并在已确认
服务能力时允许 Pin／Unpin。使用既有批量协议、服务权限、事务和持久化回执。
归档响应不增加资料页专用能力字段；客户端通过已有自己的资料页查询确认能力，
失败时保留归档内容、禁用未确认的置顶操作，显示错误及 Retry。旧服务缺少可选
能力元数据时不显示置顶动作。确认、取消、重试、关闭和账号切换沿用相同作用域。

归档媒体查看器使用当前已加载的归档快照，支持 PNG／MP4 及已加载项目间导航。
返回资料页后重新查询资料网格和归档入口可见性。完整转发、频道和相册分支、
完整参考查看器、整页视觉、系统及安装交付仍分别验收。

`python scripts/validate_story_archive.py --evidence-dir <目录>` 检查实际 JSON／SQLite
TCP 所有权、52 条分页、独立成员关系、事务回滚、真实 CLI 进程替换和耐久重放；
`--pg-dsn <自有父实例>` 增加独立物理 PostgreSQL schema 验证。
`validate_desktop_story_archive.py --binary <App> --qt-bin <Qt/bin> --evidence-dir <目录>`
运行 13 场景 × 两种存储 × 明暗主题，共 52 条原生流程。时钟、保存失败、丢弃／
暂缓回包、能力读取失败明确为自有夹具；保留原始退出、日志和截图，截图需另行
核对。CI 分别执行 Windows、Linux、macOS 架构矩阵；接线和代码存在不代表通过。

# Profile Story pins

The real My Profile grid supports Pin and Unpin through its context menu and
selection bar. Python owns the ordered IDs in the existing account feature
payload, with a limit of three, matching the fixed Desktop 7.4.4 default.
New pins follow descending publication order before existing pins. Unpinning
restores the normal chronological position. Only the authenticated owner can
change profile pins; every selected Story must belong to that owner and remain
on the profile. Delete and Archive remove pin references in the same durable
save as Story, album and retry receipt changes. Failed saves restore all state.

`story_manage_batch_request` adds `pin_to_top` and `unpin_from_top` operations.
Existing single operations and literal `pin` remain unchanged. The existing
complete owner/operation/ID/request acknowledgement and bounded retry receipts
apply. Optional `pinned_to_top` descriptor flags and own-profile `pin_limit` /
`pinned_count` metadata drive the real native decorations and available actions.
Older servers without capability metadata keep pin actions hidden. Other viewers
receive only visible Story descriptors, with no private pin ID list or count.

Profile paging retains its 50-row bound and timestamp/Story-ID cursor. Pins
appear first on the first page; later pages exclude pins and continue natural
chronology. Publication counters, read high-water marks and view records do not
change when pinning. Pin/unpin submits directly through the guarded background
worker, retains selection and brings the error status fully into the current
profile viewport after an unconfirmed response, and
refreshes from the service after an exact acknowledgement.

Run `python scripts/validate_story_pinning.py` for real JSON/SQLite TCP and
public CLI replacement checks. Supply `--binary <story_management_test>` for
the actual Qt-free SDK and `--pg-dsn <owned parent>` for isolated physical
PostgreSQL. The existing native management validator includes pin/unpin and
named save/reply-loss fixtures in both themes and persistence modes. Retain raw
frames and inspect them separately. These checks cover this bounded feature;
remaining Story, full-page UI, OS, installation and stage acceptance continue.

## TASK-463: own Recent Stories source

The own-profile Recent row now reads the authenticated active collection, follows
all natural 50-row pages, and opens the existing Story player directly. It uses
the Qt-free ordering/first-selection helpers. Profile pins do not change the
active order; active items hidden from Profile remain in Recent. The newest
three real PNG/video previews, 15-second refresh, explicit error/Retry and
closed/covered/retired-account guards belong to the Qt adapter. Python retains
account authority and persistence; existing API fields are unchanged.

The source reference is Telegram Desktop 7.4.4 `makeRecentButton` in
`info/stories/info_stories_inner_widget.cpp` (403-467). Own Stories are already
read in the service, matching that reference row's zero unread count. This does
not introduce an own unread state.

`validate_story_recent.py` checks actual TCP JSON/SQLite and optional owned
PostgreSQL, 52 active records, visibility/order, unchanged read/view state, real
video bytes and public CLI process replacement. `validate_desktop_story_recent.py`
has ten native cases across JSON/SQLite and both themes: photo, video,
pagination, empty, load-failure, preview-failure, refresh, close, covered and
account switch. CI runs the full native matrix on Windows, Linux and each macOS
architecture, retains original frames/logs, and runs the owned PostgreSQL API.
The sweep runs a named bounded photo case and reports missing binaries/Qt
explicitly. The ledger records development results separately from final normal
actual/full candidate builds, affected regressions, personally reviewed raw
frames, the current overall sweep and exact-head hosted acceptance.

The complete independent reference viewer, its chrome/actions, sharing,
channels, albums, full-page geometry, system integration and installation are
separate unfinished work. Desktop stage one and Python stage two remain open.

## TASK-464: real native album tabs and collection reorder (acceptance pending)

The real own Profile now binds the existing native album tabs to canonical
`album_...` string IDs and existing authenticated album reads. Selecting a tab
loads that album's stored member order into the real grid and player. Existing
Recent/Archive playback keeps its chronological default. Source generations
discard late replies after switching tabs; page/account guards retire sources.

`story_albums_reorder_request` carries `owner_user_id`, `revision`, and an exact
`album_ids` permutation. It is separate from existing create/update/delete and
their `story_ids`. Python owns permission, collection revision, no-op detection,
rollback and durable dictionary order. The response adds optional `can_reorder`;
missing capability disables reorder with legacy servers. Published album title,
member visibility and CRUD contracts are unchanged; no storage migration is needed.

Native Reorder keeps a draft until explicit Apply. Escape/hide discard it. Failed,
stale and dropped mutation replies show an error and reconcile by reading canonical
data. `validate_story_album_reorder.py` checks TCP JSON/SQLite, CLI replacement,
optional physical PostgreSQL and compiled Qt-free `story_albums_test`.
`validate_desktop_story_albums.py` has twelve cases across JSON/SQLite and both
themes, with original sixty-second process bounds and retained raw frames.

Development normal Windows App/Core builds, actual typed Core, TCP JSON/SQLite,
CLI replacement and owned PostgreSQL checks passed. The twelve-case native matrix
passed all48 active-fixture combinations. Additional current cases verify private,
hidden-on-profile, expired own members in actual grid/player and real15-second
refresh; four real Windows-QPA light/dark tab/reorder samples passed as well.
Final acceptance is recorded separately in the idea-to-code ledger against the
complete actual/index/candidate source, normal builds, current native48/Windows4,
original regressions, physical PostgreSQL, final399, raw pages and exact hosted head.
These development results do not accept either whole stage.
Native create/name/member editor/delete, member drag UI, decoded video
grid posters and full independent viewer are still follow-up work. Both whole
desktop and Python stages remain unfinished; mobile and Wallet remain later.


## TASK-466: real native album actions (acceptance pending)

The real own Profile coordinator now connects the pinned Add entry, Edit Name
and Delete Album to the existing generic `StoryAlbumMutation`. Main supplies the
existing native name/confirmation widgets; the coordinator retains one canonical
snapshot, pending state, revision and asynchronous response path. Reorder keeps
its separate request and explicit draft/Apply/cancel behavior. Edit and delete
remain available for a single existing album independently of reorder eligibility.

`story_albums_response` adds optional boolean `has_own_stories`. Python computes
it from the authenticated owner's stored Stories, including active, expired and
hidden records. It is false on foreign responses; an existing empty album alone
does not imply Story presence. Old responses without it decode as false, while
non-boolean values fail checked Core decoding. This is native entry metadata,
not a new permission on the published generic empty-album creation API. Expired
Archive filtering, account authority, persistence schema and revisions are unchanged.

The native strip shows only Add when own Stories exist without albums; All and
canonical albums appear when albums exist, with a final pinned Add if available.
Both fixed entries stay outside collection reorder. Existing albums remain usable
with no own Story, and deleting the last Story removes creation availability after
a confirmed refresh. The native100-album limit uses the existing limit sheet.

Newly edited native names use the reference12 UTF-16-unit limit. The service's
existing48-character and96-byte UTF-16 bounds remain compatible. A legal longer
initial title is loaded whole before editing; Cancel and unchanged confirmation
do not truncate or send a write. Rename copies the entire existing ordered member
list, including private/hidden/expired own Stories. Delete removes album metadata
only, and a deleted selected album falls back to All.

Submission requires the actual active child dialog and the captured page/account
context. Double submit is disabled. The coordinator checks the returned revision,
canonical ID, title/member content and collection order before reporting success.
An uncertain write reports an error and reads canonical data; further writes wait
for a successful read rather than replaying an old request. Late callbacks cannot
replace a retired page/account or dismiss an unrelated covering sheet.

The existing API checks add own-presence and title/no-op/restart cases; their
physical PostgreSQL path uses another owned disposable schema. The existing
Qt-free SDK has explicit optional metadata response fixtures (absent/false and
malformed null/integer/string/array/object), classified separately from actual
service behavior. The native driver retains the original twelve cases and adds
fourteen named CRUD/availability/error/lifetime cases, across JSON/SQLite and both
themes, using the original60-second per-process bound. Save/drop/hold/legacy
response/source-deletion controls remain explicit owned fixtures, with raw numeric
exits, requests, persistence reloads and original PNGs.

Current development TCP JSON/SQLite/CLI checks passed. Normal current compilation,
compiled Core fixtures, native controls/raw inspection, owned physical PostgreSQL,
overall regression and exact-head hosted acceptance are recorded separately in the
idea-to-code ledger; this section does not claim their pending results. Native
member selection/drag/sharing, decoded video grid posters, full independent viewer,
complete reference pages/DPI/system integration/install and both whole stages remain
unfinished. Android/iOS and Wallet remain later work.


## TASK-467: real native album members (acceptance in progress)

The real album context menu now opens Add Stories using the same native dialog
presentation as the existing preview editor. That factory only creates widgets;
preview metadata, integer album IDs and preview mutations remain in the preview
binding. The production binding uses canonical service IDs and a focused member
controller. The generic real checklist editor remains compatible.

The existing `story_list_request` accepts the additional `album_candidates`
section. It requires an explicit owner equal to the authenticated actor and
includes all that owner's active, private, hidden and expired Stories. It keeps
the existing fifty-row descending `(created_at_ms, story_id)` order and cursor.
The old active/profile filters and expired-only Archive are unchanged. There is
no new Core interface, protocol DTO, storage schema or Qt dependency in Core.

Native selection preserves initial members that have not been paged into view.
Surviving originals retain stored order; additions append in catalogue order.
Member updates preserve the complete legal forty-eight-character album title,
independently of the native name editor's twelve-unit limit. The wide footer is
forty-two pixels high and reads Add Stories for additions only, Save otherwise.
Cancel and unchanged Save send no mutation. Selecting more than one hundred
members shows feedback without truncating or silently dropping old members.

The member coordinator delegates Update to the existing parent album mutation
and reconciliation path. Owner, captured revision/title, checked acknowledgement,
pending state and uncertain-write handling remain there. Page/account retirement
and exact child guards cover close, covering sheets and late replies. Candidate
load/media/write errors retain selection; malformed, duplicate, foreign-owner or
cyclic pages do not become partial selectable authority. PNG previews share the
existing bounded decoder (8 MiB, 8192-pixel dimensions, 240 by 350 scaled result).
Placeholders are created on the GUI thread and decoding runs off it. Video IDs
remain selectable while a shared UI-owned queue progressively decodes their real
MP4 bytes through `story_media(id, false)`. The existing media probe supplies the
actual frame and duration; unavailable media retains an unknown-duration
placeholder. No service schema or viewed marker changes are needed.

The existing API checks now exercise real TCP permissions, all-own paging,
ordered updates, full titles, no-op/save rollback, unchanged read/media state,
restart and independent CLI replacement. JSON/SQLite and an owned physical
PostgreSQL cluster have passed development checks. The typed Qt-free SDK adds
real own/foreign catalogue calls. The native driver retains all twenty-six old
cases and adds twenty-two member cases with the original sixty-second process
bound. Save/drop/hold/past-clock/media and malformed-response controls are named
fixtures, recorded separately from production behavior. Empty own catalogues,
keyboard selection and committed range dragging receive explicit native checks.

Compilation, native matrix, original raw frame inspection, shared preview
regression, affected workflows, final overall regression and exact-head hosted
platform acceptance are tracked separately in the idea-to-code ledger. This
section does not claim those pending results or whole-stage completion. Member
drag/sharing, full independent viewer, complete pages/DPI,
system integration/install and both whole stages remain open; mobile and Wallet
remain later work.

Video preview work uses two application-owned workers and a sixty-four-result
cache per current source. Only loaded metadata is scheduled; this cache limit
does not bound the existing loaded grid's image storage. A completed preview
replaces one grid image and updates duration without resetting selection, range
gestures, focus, order, decorations or pending writes. The existing formatter and
selection-mode badge suppression are retained. Failures do not replace page or
save errors and are retried by reload/reopen rather than cached as successes.
Owner/source cancellation prevents late publication and queued retired reads.
Closing a page never joins the decoder; application quit clears only this queue
and drains active work while Qt remains alive, processing non-user events needed
by media teardown. The native album driver adds actual frame/time, gesture,
invalid-media recovery, close/account and pending-work quit cases; their results
and exact source/platform boundaries are recorded separately in the ledger.

The Archive driver also has an explicit `first-frame-handoff` diagnostic. It uses
the same authenticated, cached one-second MP4 and existing real player/start gate,
then stalls only its owned test app's GUI delivery for 1.5 seconds. It records the
first frame timestamp/span, GUI delivery and EOF times, position/duration/error
and original frame before asserting that initial playback was not consumed before
handoff. The original eight-second observation and sixty-second process limits
remain; all original Archive cases are retained. A failing baseline is a named
fixture counterexample, not a repaired player or a proven platform cause. The
initial diagnostic work does not change production playback behavior.

The cached video player prepares its initial frame while effectively paused when
a frame receiver exists. After the first real frame callback returns with a live
receiver and player, it acknowledges delivery and applies the latest requested
pause state through the existing worker command path. This reserves playback time
for a short clip when GUI delivery is delayed. Cold paused starts, seeks and
metadata-only consumers keep their existing request semantics; closing during
delivery cannot resume a retired player. Platform acceptance remains separate
from the controlled handoff regression.

## Public-name album link boundary

The authenticated `story_album_link_request` accepts `owner_user_id` and
`album_id`; `story_album_resolve_request` accepts an exact canonical `url`.
Both return `story_album_link_response` with `url`, safe `owner_user_id`, public
`owner_name` and one existing `album` descriptor. Links use this service's
`telegram-like://user/USERNAME/a/ALBUM_ID` form, with a lowercase public username
and the existing `album_` plus thirty-two hexadecimal digits. No new link table
or public catalogue is stored.

Both operations read the current public identity and existing filtered album
projection under the established domain locks and persistence guard. They do
not record views, advance read boundaries, change revisions, save state or emit
management events. A public username is required independently of edit rights.
An owner can retrieve an empty album; a foreign reader receives only currently
visible on-profile members in their existing order. Empty foreign projections,
private members, either-direction blocks, removed usernames and deleted albums
do not become accessible through a link. Exact resolution does not use capped
prefix search or fall back to private email, hidden phone identifiers or an old
login name after public username removal.

Canonical names also preserve the existing public login-name fallback: three to
thirty-two ASCII characters, an initial letter/digit/underscore, and later
letters/digits/underscore/dot/hyphen, lowercased in a link. Numeric and underscore
initials and legacy punctuation are exercised through real Auth registration,
login, publication, album lookup, durable reload and compiled Core. The narrower
explicit profile-username policy is unchanged; email/phone login identities do
not become public aliases through this compatibility rule.

The public owner name retains the existing first/last name-parts contract of up
to sixty-four Unicode scalars per part. The typed response therefore permits the
full 513 UTF-8 bytes, including the separator. Actual profile updates, durable
reload and both typed link operations exercise that boundary; malformed name
types and over-bound replies remain explicit rejection fixtures.

The Qt-free backend exposes `StoryAlbumLink` and typed get/resolve methods. The
new response parser binds the requested URL or owner/album, checks canonical
identifiers and bounded unique members, and rejects malformed metadata, foreign
hidden members or private metrics without returning partial success. Existing
album CRUD, reorder and owner-binding methods remain unchanged.

`validate_story_album_links.py` exercises real TCP actors, PNG/MP4 reads, public
identity changes, visibility, blocks, idempotent URL-first text delivery with
`clear_draft=false`, JSON/SQLite reload and public CLI replacement. Physical
PostgreSQL and compiled `story_albums_test` are explicit options. Historical
identity/crowded-name setup and altered compiled-client replies are named
fixtures; they do not establish phone/email verification or production malformed
responses. This domain checkpoint does not accept the native Share picker,
desktop outbox, recipient viewer, platform delivery or either complete stage.
Native sender/receiver acceptance is recorded separately from this domain checkpoint.

## Native album sharing

`message_text_preflight_request` accepts one to one hundred distinct `targets`,
the complete `text`, `formatting`, and the existing flat text-send options.
Each target contains exactly one nonempty `conversation_id` or `target_user_id`.
The authenticated response returns ordered `checks` with both target fields,
`allowed`, `error_code` and `error_message`. The portable client rejects a missing,
reordered, duplicate or wrongly typed check without exposing partial success.
The protocol batch size does not impose a limit on native recipient selection.

Python applies the same recipient deletion, membership, block, message-privacy,
channel role, group text and slow-mode policies as delivery. A contact without a
chat and Saved Messages can be checked without creating a conversation. These
checks neither persist state nor consume send quota, modify drafts or create
message receipts. A passing check does not reserve a permission: ordinary
delivery still authorizes the eventual send. Album metadata adds optional
`can_share` independently of `can_edit`; old replies without it remain readable
and do not imply permission to expose Share.

The native sender uses the existing Share widgets, chip editor, avatar cache,
rich input and date/time picker. Its focused controller reads actual contacts,
dialogs and blocked users, coalesces search requests, and checks all selected
targets again before admission. A changed canonical album URL leaves the comment
available with an error. Each target receives a URL-first message; the ASCII URL
and optional newline shift comment spans and blocks in UTF-16 units. All sends
use `clear_draft=false` and their original independent operation IDs.

The shared store admits a whole batch before the first message RPC. An enabled
account cache must save every original operation first. Its rollback validates
and removes only those undispatched local rows, preserves existing messages and
drafts, and never rewinds operation ID counters. After admission, the existing
account runtime owns settlement and retries even when the source presentation
closes. Explicitly disabled cache retains the established in-memory policy.

`validate_story_album_sharing.py` covers real API/TCP policy and durability with
optional compiled Core and physical PostgreSQL. Altered replies and Premium
prerequisites are named fixtures. `validate_desktop_story_album_sharing.py`
provides named native scenarios with original process status, server observations
and raw captures. Adding a scenario or building the executable does not accept
that scenario: actual successful execution and separate personal inspection are
required. The native driver distinguishes ordinary sends, rich comments, silent
sends, scheduled acknowledgments, Saved Messages reminders, policy changes,
covered or retired requests, account switches and local-cache replacement faults.
Scheduled acknowledgments do not establish later scheduled delivery.

The recovery scenario drops one committed reply on the owned TCP server. It
starts another native process through the saved-account entry, restores the
original protected operation and clicks the real Retry action twice. Original
request IDs, payload, receipt and server message ID must remain identical, with
one local and server message. Physical service-state reload is checked separately;
this native scenario does not replace the service process. The API driver retains
its own CLI replacement and PostgreSQL checks.

Native workflow evidence must observe the effective cache policy. The existing
workflow harness disables caches by default; an explicitly owned cache test uses
a base inside its evidence directory and the established recovery-cache gate.
The sharing observer records the actual authenticated actor, scope, selected
conversation and effective cache path. Ordinary conversation activation loads
the independent composer before Share opens. Early UI-only captures without
that observation do not establish durable admission.

Saved-account recovery for this workflow uses the same explicit owned-cache
guard and stores its account registry inside the evidence directory. It is
enabled only for an absolute cache base within that directory. The default
cache-disabled profile workflow keeps its existing policy.

The receiver opens from the exact clicked message URL or its targeted context
action and uses the existing Story grid and ordered playback source. Timeline
measurement, painting and hit testing share document layout; hidden spoilers
reveal before navigation. Operating-system activation of copied custom URLs is
a separate desktop integration requirement and is not accepted by these
in-application message tests.

Receiver scenarios also exercise the exact-URI context action, a resolve reply
covered by an unrelated dialog, actual owner deletion followed by grid reload,
and refusal of the old URL. A removed linked album keeps its requested identity
instead of falling back to another collection. Photo playback waits for the
original media to become Ready and for the loading indicator to stop or fade;
video playback requires a decoded frame and advancing playback position. These
checks reuse the existing viewer and do not accept complete reference-viewer,
platform, installation or whole-stage parity.
