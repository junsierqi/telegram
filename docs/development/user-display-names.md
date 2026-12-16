# Public user names in conversations

The Python service projects `UserRecord.public_display_name` into authenticated
conversation snapshots as `user_display_names`. Current participants and visible,
ordinary, nondeleted historical authors are included. Hidden-only former authors,
unrelated conversations, scheduled-only authors, contact aliases and credential
fields are excluded. The existing public phone-name sanitation remains in force.
Common fanout descriptors are projected again for each recipient.

`client_core` retains this optional map in canonical conversation data shared by
independent views and in the existing account cache. `user_names_version` records
the accepted conversation metadata version for names separately. A names-only push
does not acknowledge other missed message changes. Older name snapshots cannot
replace newer names, including across an incremental full-history replacement.
Missing fields from an older service remain compatible; names are then unknown or
last known rather than fabricated.

Profile rename validates under the existing Auth credential lock, enters the Chat
membership/delivery and persistence guards, assigns the name, marks related peer
metadata and saves once. Failure restores name and metadata together. Descriptor
reads use the persistence guard. Same-name updates remain no-ops. Successful pushes
are metadata-only with `full_snapshot: false`; missed pushes recover using durable
conversation change history after reconnect or service restart.

The desktop renders canonical public names below actor contact aliases. Validated
owner contact results are mirrored to the same-session archive because an origin
session does not receive its own contact-change push. Authoritative contact removal
clears the retired alias, and older child contact requests are invalidated before
mirroring. Each view keeps its selection/composer, provider and private account
scope. The existing self-profile and preview interfaces remain authoritative.

`validate_user_names.py` verifies production visibility, sanitized fields, no-op and
invalid input, failed-save rollback and concurrent descriptor reads. Its portable
probe covers real SDK data, shared views/cache, stale and malformed optional data,
contact/public-name separation and offline rename recovery across distinct service
processes with independent SQLite reload. The owned archive workflow additionally
checks rendered names on both native windows, real remote rename and alias add/remove.
These checks do not establish a general global identity directory, official protocol,
full desktop/service acceptance or native mobile UI acceptance.

Ordinary real direct-user titles use the same canonical public identity below the
actor's contact alias, so sidebar, chat header and profile agree after rename or
alias removal. Saved Messages, preview peers, other peer kinds, deleted-account
and missing-public-name fallbacks retain their established behavior. The native
workflow opens both real direct profiles at each name/alias step and checks the
rendered header, profile title and archived sidebar row before restoring selection.

The expanded archive folder preview also resolves each peer through the common
title rule. Its accessible description includes the same visible names; collapsed
state keeps its existing description. The native rename/alias/removal workflow
checks this aggregate row alongside the direct title and profile. Summary ordering,
count, unread badge and location preferences are unchanged by this name correction.

### TASK-314 / REQ-68：独立保存个人姓名

姓名编辑沿用 Telegram Desktop 7.4.4 的两个 64 字符字段、Save 的仅姓氏提升规则，以及 Enter 在空姓氏字段上的原有行为。Python `UserRecord` 保存可空的 `first_name` / `last_name`；旧记录两项均为空，表示尚不知道分界，迁移不猜测。新 `profile_name_parts_update_request` 只修改当前会话自己的姓名，严格接受两个字段。`profile_response` 增加 `supports_name_parts` 与姓名字段；旧 `display_name` 请求仍限制为 64 字符。新独立字段对普通账号各允许 64 字符，注册 Bot 身份仍受原有合并名称 64 字符约束。

公开名称由姓名组合得到，沿用 Auth → Chat → 持久化的单次事务和公开作者投影。仅改变姓名分界时保存个人字段，不增加公开名称版本；旧接口同名请求保留已知分界，真正改名后清除未知分界。失败回滚姓名、显示名和相关会话变更。JSON / SQLite 保存独立字段，PostgreSQL 同步增加可空列及用户写入、读取、单行更新映射；账号导出保留这些个人资料。当前环境 PostgreSQL 服务和驱动缺失，其实际数据库运行验证仍未完成，游标夹具仅验证映射。Core 保持无 Qt，新增可选接口及严格的账号、会话、能力和姓名 ACK 检查。桌面异步读取最新资料后允许编辑，关闭或失效账号的加载结果不能回填；旧提供方保留旧接口。

本项是后续 Business Bot EditName32 的基础，未启用该权限或新的执行上限。其余 Bot 权限、完整页面与跨平台验收仍开放；桌面第一阶段与 Python 第二阶段继续按功能共同开发，Android/iOS 第三阶段和 Wallet 第四阶段随后安排。验证由 `validate_profile_names.py`、`validate_desktop_profile_names.py`、既有公开名称及完整回归共同提供；完成状态以 idea-to-code 账本和实际证据为准。

Profile name fields opt into the shared editor Unicode length limit, matching Python. Other fields retain their existing physical length interface. Native checks cover 64 supplementary-plane characters, paste overflow, undo, redo and exact saved-name reload.
