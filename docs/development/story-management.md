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
