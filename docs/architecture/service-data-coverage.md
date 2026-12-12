# 服务数据与存储覆盖

本文记录当前代码的证据与后续实现义务，不表示服务端已验收完成。[架构基线](core-boundaries.md)规定依赖方向；客户端缓存不替代 Python 权威数据。

TASK-270 补齐私有 GIF/照片模板的有界分块读取，复用普通附件的协议、
Qt-free 下载器及 `AttachmentBlobStore.read_range`。权限仍由 Python 在每次
请求检查实际所有者及当前模板引用；移除最后引用后，下一次读取（含 EOF）
立即拒绝。无新表、隐藏会话或持久化字段。磁盘 seek 与内联 base64 范围解码
共用一处实现，聊天附件原有可见性检查保留。范围读取检查字节数，不声称
每块都验证整文件 SHA；原有完整私有媒体读取仍检查 SHA。真实 TCP 的三种
存储恢复、并发删除、共享引用、另一账号及缺失/截短/等长损坏检查见
[范围验证器](../../scripts/validate_template_media_ranges.py)；已有 Core 重启
链路也使用实际下载器读取私有照片。这是普通文件模板的前置能力，文件模板
上传、卡片、另存界面和第一、第二阶段总体仍未完成。

2026-11-29 使用[可重复诊断](../../scripts/audit_service_persistence.py)对每种本地存储检查22类代表性数据。它直接填充可信模型，执行真实 JSON/SQLite 保存、重新创建状态并比较结果；不证明接口授权、事务一致性、进程恢复或全部字段取值。活动通话明确是临时状态。下表的“保留”也只代表这组 codec fixture 通过，实际服务链路另行验证。

```powershell
python scripts/audit_service_persistence.py --output artifacts/service-data-coverage.json
```

存在应持久化但丢失的数据时返回退出码 **2**。当前代表性 JSON/SQLite 检查均为 0 类丢失。此脚本不加入 `validate_*.py` 的成功检查集合，不能把已知缺口当成通过。

| 类别 | JSON | SQLite | 消费方及实现义务 |
| --- | --- | --- | --- |
| 用户基础资料、密码散列 | 保留 | 保留 | 登录与资料；字段更新和账号删除还需事务验证 |
| 已确认两步验证 | 保留 | 保留 | 已有真实 TCP、验证码拒绝/成功、关闭和进程重启检查 |
| 用户头像引用 | 保留 | 保留 | Profile；引用保存、附件归属和字节生命周期分别处理 |
| 会话标题、成员、消息、已读、变更序列 | 保留 | 保留 | ChatStore 同步；已有当前 C++—Python 重启/增量/推送链路 |
| 会话头像引用 | 保留 | 保留 | 群/频道资料；不能只缓存到桌面头像控件 |
| 会话 owner/admin/member 角色 | 保留 | 保留 | 当前真实 TCP/进程重启后的 owner/admin/member、降权和权限检查通过；完整群管理仍单独验收 |
| 设备属性 | 保留 | 保留 | 会话/可信设备；撤销、权限和并发更新分别验证 |
| 会话凭证与最后活动 | 保留 | 保留 | 服务端认证；已修复可猜测凭证及失败验证码产生会话的路径 |
| RemoteSession 与 relay key 字段 | 保留 | 保留 | codec 字段通过不代表重启后网络 rendezvous/连接仍可用 |
| 联系人关系 | 保留 | 保留 | Contacts；用户边界及增删事务独立验证 |
| 每个用户的联系人别名 | 保留 | 保留 | Edit Contact；不能修改对方全局姓名来代替 |
| 联系人私人备注 | 保留 | 保留 | Edit Contact，本人读取，导出和删除覆盖备注 |
| 会话举报记录 | 保留 | 保留 | Report；服务受理、持久化和审计语义需明确 |
| 账号设置 | 保留 | 保留 | Settings；保存成功不能仅指内存更新 |
| 账号 features 容器 | 保留 | 保留 | Emoji status/story/gift 等要按业务模型拆仓储，不能由一个 fixture 认定业务完成 |
| 附件记录及本例内联内容 | 保留 | 保留 | 上传/下载；文件存储、大小上限、清理和权限另行验证 |
| 推送 token 注册 | 保留 | 保留 | 移动/桌面推送；注册与实际 FCM/APNs 投递是不同能力 |
| 黑名单 | 保留 | 保留 | Privacy 与发送约束；重启不应解除用户的屏蔽关系 |
| 会话静音 | 保留 | 保留 | Notifications；服务器偏好与各端本地通知投影分开 |
| 草稿 | 保留 | 保留 | 编辑器与跨端同步；必须区分“已保存”和待发送消息 |
| 会话置顶集合 | 保留 | 保留 | Chat list；本人偏好版本与跨设备契约见下文，顺序和上限另行对齐 |
| 会话归档集合 | 保留 | 保留 | Archive；属于每个用户，不是会话的全局属性 |
| 活动通话 | 按预期重置 | 按预期重置 | 运行中的呼叫状态及中继密钥仅在内存中保留 |
| 已结束的通话记录 | 保留 | 保留 | 记录双方、类型、时间、时长和结果，保存每方的删除状态 |

历史基线曾记录 JSON 9 类和 SQLite 13 类丢失。现有迁移使用独立表或明确列。设置及功能状态分别保存于各自的数据表。旧 SQL 未保存的数据无法从现有记录恢复。

本地隔离 PostgreSQL 16 实例也通过现有三组仓储测试及同一套 22 类代表数据的恢复检查。检查中修复了批量快照遗漏远程会话中继字段的问题。生产并发与部署恢复仍需独立验证。推送注册可以保存、轮换和撤销，实际系统通知仍需对接 FCM/APNs。

## 当前桌面与服务联合验收索引

`f0826b4` 的私有保存来源基础之后，继续同一 D-07 分组特性。本节点已加入
当前账号自己的 Saved 分组列表与分页历史读取接口，分组由可见、未删除、
非计划消息派生；原子快照复用 Chat 现有成员/消息/持久化锁，不另建分组表。
标识/游标绑定账号与 Saved 会话，且保存副本不授予原聊天访问。来源仍有
权限时返回标题/打开目标，离开后只显示不可用；旧记录明确按原作者/隐藏
作者/自己笔记归类，不伪造已知的实际保存来源。列表有自己 Saved 的版本，
用于 UI 在消息移动分组次序时检测分页变化，不假装跨请求有同一数据库快照。

纯 C++已有独立分组结果与分组历史结果、兼容的默认不支持方法、严格传输
解析和 Qt 无关 SDK 检查目标。选中分组的部分消息不是普通完整会话同步，
不能因此覆盖常规 Store。实际原程序对两个新请求返回 error/unknown 的证据
保留，未写成原程序支持的接口。新实际 TCP JSON/SQLite 服务场景已通过
分组/消息分页、隐藏原作者、附件/多跳、外人/伪造账号/游标拒绝、计划/
删除排除、退出来源群与未来标题隔离、失败清理回滚、重载和重新创建会话。
初次检查脚本沿用错误的 create/leave 响应名，已按既有 conversation_updated
协议更正后通过，未改原有创建/离开实现或降低权限断言。

当前 Qt禁用静态 Core 与5个测试目标均已实际构建，SDK 可执行文件依赖检查
无 Qt DLL；继承自未支持 Provider 的接口返回明确不支持，不伪造成功。
真实 SDK 的 JSON/SQLite场景、24个列表/17个历史畸形响应检查通过，拒绝
类型、账号/会话、选择器、枚举/计数、删除/计划消息、游标等无效返回，失败
不留下半份成功数据。又单独停止原测试服务，以新的 Python 进程从同一份
JSON/SQLite文件重载，新的实际 SDK 登录比较分组/消息/标识，两个存储均通过；
这与同一进程重新构造服务的检查分别保留，未重复畸形矩阵。

10项受影响 API/Core 命令通过，包含原来源/清理/转发/卡片/附件、25个
联系人 SDK 用例、事件、独立进程链路、Store和默认不支持边界。初次 Store
检查漏传隔离缓存路径，原失败保留，只补该必需参数复查通过，无源码变更。
旧 Python 模块 Ruff基线4/13/26诊断保持，新模块/脚本0；新C++控制分支遵循
仓库大括号约定。实际工作树 Qt6.11.3 桌面已重编译，3个原生联系人/失败/
深色 Calls 场景通过，验证新Core接口与现有界面适配器兼容；所有输出分开，
用户预览保持原样。本次原完整回归失败，实际退出码/日志保留，专项通过不能替代整体；到达 smoke ok 后原300秒退出失败，所属进程 Qt WASAPI/Windows AudioSES 栈保留，父驱动后续断言未执行。

下一步桌面必须保持分组浏览缓存与普通 ChatStore 同步游标隔离：历史结果
包含选中部分消息与该次读取的 Saved 版本，即使 full_snapshot=false，也
不能作为普通同步推进游标而跳过其他组更新。现有公开投影的 changes 默认
为空已核对，不把分组请求当作增量同步。分组渲染/查找/操作/分页/编辑删除/
新推送与返回普通历史、其他组更新、账号切换都必须按当前浏览上下文测试。
列表版本用于检测自己保存消息的次序变化，来源资料仍须请求时重新核验。
后续同一特性的桌面 Saved 分组资料页、历史导航、选择/渲染与实际联调仍
是必须工作，不将 API/Core 基础当作整页/阶段完成。其余菜单/布局/本地
间歇问题与移动端3、Wallet4清单保持，源码条件与缺口按证据逐项核对。


`a852f4d` 后进入 D-07 Saved Messages。既有实际 TCP JSON/SQLite 清空/删除/
越权/回滚/附件清理/重启检查通过；基本桌面入口已经走真实自会话接口。
固定7.4.4 的 SavedSublists（服务支持时）按 savedFromPeer、原作者、隐藏
作者及自己笔记映射，不能只按公开转发作者拼装。实际 Alice→Bob→Carol→
自己的 Saved 链证明：公开转发来源正确保留 Alice 的原始会话，但 Carol
实际从 Bob 的会话保存，且不能再读转发 Alice 的原会话；现有原作者字段
不是错误字段，不能改作保存来源，也不能从它猜测旧数据的来源。

现已给实际转发入当前账号 user 单人成员 Saved 的服务消息加私有来源会话/
消息字段，经原有原子提交持久化；同一 Saved 内再保存保留已有来源，旧
记录/普通笔记不猜来源，不改变普通转发公开字段、协议/Core/UI或数据库DDL。
新增实际 TCP 检查先在原服务上因缺少实际来源失败；修复后 JSON/SQLite
两个完整场景通过，覆盖多跳/隐藏作者/附件/自己再保存/旧数据不猜测/外发
白名单/外人拒绝/保存失败回滚/重试/重载。客户端附加的伪造来源字段不会
成为保存来源；自己的公开同步和普通聊天外发记录不含内部来源字段。
5项受影响真实 API/Core 命令通过：既有 Saved 清理/转发隐私/联系人卡片
转发/附件/独立 C++与Python进程重启链路，原断言保留。桌面及 Core 源码/
实际二进制均未改，用户预览未覆盖；当前整体沿用真实 Qt6.11.3 程序与
原生音频、原期限和父驱动断言，本次原完整回归130/130及父驱动 SQLite 断言通过；旧本地间歇故障仍保留。
此处只是可信私有来源的持久化基础，不能代替分组 API/Core/UI 功能完成。

下一步必须继续同一特性的分组列表/分组历史接口、Qt无关 client_core 模型/
传输及真实桌面整页联调，不能只停在本基础节点。活动频道通话/实时选择器
目录、D-05环/字母分组、后续菜单/设置/聊天/资料/认证/系统与集中布局仍
在清单；旧本地 SQLite 延迟/Qt音频退出问题保留，移动端3、Wallet4不变。


`06ff867` 后继续 D-06 Calls，既有实际 Windows 驱动再次通过130条记录分组/
分页、删除持久化失败、提交回复丢失、相同请求幂等重试、语音重拨与 SQLite
重载，保留现有接口和断言。已有会议创建/链接/邀请/媒体链路，不能根据旧
待办写成完全缺后端；固定源 Calls 顶部活动频道群通话列表与独立 conference
并非同一个能力，仍需单列映射，不能因会议已有就认定前者完成。

本次确认 New Call 使用常量 recently 和插入顺序；固定7.4.4
ConfInviteController 派生 ContactsBoxController，默认 Alphabet。已直接复用
上一节点的页面 Presence 控制器，明确名称字段并保留用户 ID/音视频选择；
按名称排序，在真实异步状态返回后重新应用搜索，保留原选中行和标签。
未增加后端/协议/数据库或复制状态权限实现。

新独立输出的 Qt6.11.3 构建通过，原用户预览未覆盖。旧二进制在新增真实
Carol Presence 查询断言上失败，原反例保留；当前浅色/深色选择器与原独立
通话记录共3个 Windows 原生场景通过：真实精确/隐私状态、名称顺序、搜索、
视频按钮鼠标选择、实际刷新后的 ID/视频/标签/过滤保留、取消不关闭历史页。
原130条历史分组/分页/保存失败/丢失提交回复/幂等重试/语音重拨/SQLite
重载全部保留；已查看实际浅深色截图，仅覆盖本次状态和选择投影。
已有延迟 Presence 控制器检查再次通过；6项真实 API/Core 命令通过，包含
历史/批删/回执、隐私、会议预览与独立 C++/Python 进程重启。初始目录/时间/
历史为明示自有 fixture，媒体/权限/持久化走真实服务；待刷新文字仅用于观察
实际异步请求完成，不伪造授权结果。本次原完整回归失败，实际退出码/日志保留，专项通过不能代替整体结果；到达 smoke ok 后原300秒退出失败，所属子进程 Qt WASAPI/Windows AudioSES 栈保留，父驱动后续断言未执行。
选择器实时目录更新、活动频道通话、D-05 Stories 环/字母分组、D-07及后续
整页布局仍在清单；继续按功能顺序推进，移动端第三阶段、Wallet第四阶段。
其他服务事务/创建未知结果/永久邀请与本地间歇故障未被这3个窗口场景关闭。


`36ea80e` 已封闭临时联系人关系的入站私有媒体读取边界，本次完整130/130及
父驱动 SQLite 断言通过；旧 SQLite 延迟/Qt WASAPI 退出间歇故障仍未关闭。
继续 D-05 源码/实际数据核查：默认在线排序与名称切换已存在，但联系人
离线标签常量 recently，且未投影真实 Presence 时间/隐私近似，已确认差异。
固定7.4.4 ContactsBoxController 使用准确 onlineTill（隐藏值为0），
Data::OnlineText 使用分钟/小时/今天/昨天/日期与隐私状态。现有服务与 Core
Presence 查询已支持数据，无需新增协议、数据库或权限实现。

桌面已加入页面拥有的异步
[Presence 控制器](../../client/src/app_desktop/contacts/contact_presence_controller.cpp)，
原联系人更新仍负责目录；新控制器查询当前 ID，校验账号/作用域/代际/目录/
窗口寿命，合并并发刷新，只在有效窗口按15秒刷新。以实际数据更新原行，
保留搜索/多选；只对授权时间赋予最近上线排序，模糊状态不伪造时间。
新独立输出构建通过，用户预览保持原样；旧生产二进制在新增实际查询检查
中因没有请求 Carol Presence 失败，反例保留。延迟提供者/固定时间为明确
fixture-only，实际控制器覆盖相对文字边界、隐私/时间排序、合并、目录变化、
账号上下文、失败清除精度及关闭/销毁回调。没有用这些 fixture 代替真实接口。

7项受影响 API/Core 命令通过，含真实联系人权限事务、隐私、25个 SDK 用例与
C++/Python 进程重启。11个实际 Windows Qt6.11.3 桌面场景通过，包含浅色/
深色实际 Presence、第二设备更新、失败重试、搜索/选择、删除/取消/关闭/
旧上下文；真实服务返回精确/模糊状态，并校验 SQLite 重载与零关闭目录读取。
已检查实际浅色最近上线排序及深色名称排序截图，显示2分钟前/2小时前/
一周内三种授权精度，未宣称所有DPI或整页像素完成。本次原完整回归130/130与父驱动 SQLite 断言通过，旧间歇性故障仍未因此关闭。
Stories 环/字母分组继续登记在 D-05，下一项按顺序审核 D-06 Calls、D-07
Saved Messages及后续功能；集中布局轮再整页验收，移动端第三阶段、Wallet
第四阶段不变。其他服务事务/初始创建未知结果/永久邀请等保留未完成边界。


`fe7da85` 后继续核对 D-05 相关读权限，实际 TCP 反例确认另一条边界：
虽然失败联系人不再落盘，Stories 读取并不获取联系人锁，仍可在失败添加的
临时关系存在时返回真正的私有 PNG；添加前及回滚后同一请求均为隐藏消息。
现在联系人新增、单删、批删复用现有应用权限变更独占访问；所有原账号安全/
邀请类型保留，联系人持久化保护保留。纯别名/备注编辑不改变成员关系，仍保留
共享访问，未用一个新的全局事务框架或给每个 Stories 方法增加锁。

[联系人事务检查](../../scripts/validate_contact_transactions.py)已增强为独立
并发的实际 Stories 列表/图片读取。原应用分类在新增检查中失败；修复后
JSON/SQLite 各4个场景通过，既验证关系变动等待最终结果，也检查真实允许/
拒绝、图片字节、目录/快照隔离、Bio、事件、重试与重载。原 PNG 泄露反例
保留；这些只覆盖当前入站 API 边界，不宣称所有受信任内部调用或其他服务
事务均已隔离。

14个受影响 API/Core 命令通过，包含实际图片/视频/回复/专辑与可见性、
联系人事件/25个 SDK 用例、隐私和 C++/Python 进程重启。9个实际 Windows
Qt6.11.3 联系人用例通过；Core 与桌面源码/二进制均未改变，未覆盖用户预览。
本次完整原生音频回归：本次原驱动完整130/130及父驱动 SQLite 断言通过；一次正常结果不证明旧间歇性故障已修复。没有放宽期限、禁用音频、降低持久化或
盲目重试到通过；历史正常130与全部 SQLite/退出失败分别保留。

继续 D-05 真实界面投影核查，再到 D-06/D-07：默认在线排序/名称切换已存在，
不能当成缺失；需核对离线精度、隐私近似状态及最近上线排序。现有 Presence
查询、Stories 活跃分页/已查看/媒体/专辑能力已经存在，先复用真实数据和
固定源条件，不能从旧待办臆造服务缺口。已记录的频道提示裁切留在集中布局
轮；完整页面/DPI、其他服务事务、初始创建未知结果、永久邀请与官方 provider
仍需继续，移动端第三阶段、Wallet 第四阶段。


`8dd6a16` 后的 D-05 联系人事务修复：已有新增、编辑、单删与批删共用
`ContactsService._save_owner`，现在从旧值快照、三组私有数据替换到保存/回滚
均持有既有持久化保护，联系人锁仍在外；返回列表、在线状态和通知工作不放在
持久化保护内。没有新锁框架、全局请求串行化、协议、数据表或 Qt/Core 接口变化。

原码真实 TCP/JSON 反例表明：失败编辑的别名/私人备注可被独立成功快照保存；
失败添加的联系人关系在重载后实际让 Bob 读到 Alice 的仅联系人 Bio。新增
[联系人事务检查](../../scripts/validate_contact_transactions.py)在原码上失败，
修复后通过 JSON/SQLite 各4种操作，共8个场景，覆盖并发列表读取/独立快照、
三个所属账号数据集合、失败不发成功事件、外国账号隔离、Bio 可见性、重试
与重新创建服务/加载数据。它不把同进程重新创建服务宣称为完整进程重启。

联系人、批量操作、Bio/头像隐私、群邀请、归档、账号生命周期、联系人事件、
严格联系人 SDK 和真实 C++/Python 进程重启链路10个命令通过，联系人 SDK
包含25个实际网络用例。另有9个真实 Windows Qt6.11.3 联系人用例通过：
浅/深色第二设备更新、读取失败、批量选择、保存失败、关闭与旧作用域回包。
这些复用未改的桌面程序，验证真实数据/界面流程，不重新宣告整个 Contacts
页面视觉完成。独立无 Qt 构建和实际 SDK 执行证明 `client_core` 未引入 Qt。

当前服务的完整原生音频回归仍是失败：桌面子流程到达 smoke ok，但300秒
未退出；仅验收子进程采栈再次定位于 Qt WASAPI 探测线程池析构等待 Windows
AudioSES 的格式支持查询。父驱动后续持久化/总断言没有执行，不能宣称本次
130/130。保留 `8dd6a16` 对应的历史130/130正常结果与原先全部响应/退出失败；
未禁用音频、放宽超时、降低持久化保证或修改 Qt/用户程序，也不因一次正常
或失败就断言间歇性问题已修复或由本次联系人改动引入。

D-05 继续按实际子操作核对，再到 D-06/D-07；现有联系人功能/服务不能被
笼统重标为缺失。下一项需核对真实在线/最近上线状态及排序投影：当前 Contacts
行只由 online 布尔值渲染 online/last seen recently，现有更丰富的 Presence
查询与近似值已在聊天/资料使用，需核对源码及真实接口后决定补齐路径。
这是后续核查，非本轮已交付。其他服务的事务写入、最初创建未知结果的幂等、
永久邀请、已记录的提示裁切和集中布局/DPI、官方 provider、移动端第三阶段
及 Wallet 第四阶段仍待完成；本批不宣告任何完整阶段验收通过。


`7c546b4` 后的 D-03/D-04 实际频道流程已补齐本轮子链路：先用现有 API
创建私有频道及可选头像，再进入同一频道的类型设置；Save 更新已有 ID，
Skip/关闭保留真实频道并继续成员选择。邀请按钮使用现有服务生成实际凭据，
只在当前窗口内存中保留原文，复制自有服务链接并在加入表单显式确认；
公开地址显示自有服务前缀，不能把自有用户名注册宣称为官方 `t.me` 注册。
参考预览仍是明确的独立 fixture 路径，不赋予它生产权限。

成员页加载真实联系人，排除已加入成员；部分添加成功后移除已提交行，
保留失败及未处理选择。已复现“成功入群的回复超过3000ms，重试返回已存在
但窗口无法完成”；现在只在额外真实查询确认该成员存在时收敛，不伪造成功。
关闭/账号作用域失效时丢弃迟到界面回调，成员循环停止后续请求；已经在途
且提交的服务请求不冒充已撤销。接口与数据权限继续由 Python 掌握。

[实际频道创建验收](../../scripts/validate_channel_creation.py)在 Qt6.11.3 上通过
浅/深色各8个场景（16个场景、18次实际桌面程序执行，含两个额外新账号
原生加入）：创建失败、邀请失败、公开冲突、Skip、部分成员失败、已提交迟到
回复及关闭/失效，均核对真实 TCP/SQLite 身份、成员、重试和重载；原码
先设置后创建的失败，以及迟到回复后重试失败的反例保留。第二账号测试最初
复用设备 ID 被服务正确拒绝，随后仅修正夹具设备 ID，未放宽设备归属。
原有群/频道预览4次回归通过；它们日志中的“production unverified”只限定
该 preview 检查，不能覆盖本轮独立实际流程。频道、邀请、隐私、邀请事务和
Qt-free C++/Python 进程重启链路5个命令通过；后续变动仅为 UI 地址前缀、
测试与夹具。已检查浅/深色设置及成员页实际渲染，不等于全页/DPI 全覆盖。
错误截图还确认：公开用户名冲突提示左侧被裁切，固定来源使用较短的
占用/无效提示；这项排入集中布局轮，不计为已对齐。单选按钮部分截图处在
现有120ms过渡动画中，仅作错误/状态证据，不宣告稳定像素验收完成。

首次 v4 整体失败于旧用例立即寻找设置页：实际创建回复约37ms，但旧用例未等待；
现在将普通创建验收移到独立原生测试模块，等待真实 ID、保存与成员 Skip，
保留原有字段/头像/权限/持久化断言。没有改产品 API、超时或跳过该流程。
本轮更新验收后的完整原生音频桌面回归：原驱动整体通过；这次正常结果不证明此前间歇性响应/退出问题已经修复。原超时限、音频检查及持久化保证保留，
先前 SQLite 慢提交、RPC 超时和 Qt 退出失败继续记为未证明修复。
最初创建请求的未知提交结果尚无持久化幂等键；不能从已创建后保存/成员重试
推断初始创建在所有网络故障下均不会重复。跨次打开的永久邀请恢复、完整
邀请管理/预览、外部 OS 深链注册、其余布局/DPI、官方 provider 兼容仍需继续。

下一步进入 D-05 联系人现有功能与失败路径：已有批量选择、私有备注、
别名、真实同步/删除等路径及其既有证据保留，逐项核对，不重新当成缺失。新的原码 JSON 并发反例显示，
失败联系人修改的别名与私人备注仍可被另一个成功快照写入存储；这是待修复
事务缺陷，不是本轮已交付，也未证明对外权限读取泄露。随后继续 D-06/D-07
及 Settings/Chat/Profile/Auth/System，桌面与服务仍未全量验收；移动端第三
阶段、Wallet 第四阶段。用户预览程序与本地账本/诊断产物不纳入或替换。


本轮邀请事务修复有原代码反例：失败的兑换在回滚前，另一已登录设备可以搜索
临时获准访问的私有历史；独立成功快照也可将失败入群状态写入存储。现有
邀请事务从快照到保存/回滚均持有持久化保护，兑换、审批、公开加入和添加成员
复用应用已有独占访问，API 查询等候最终结果；保留成员锁在前的顺序及归档
保护的可重入性，没有新增协议、数据库字段或锁框架。

[邀请事务检查](../../scripts/validate_invitation_transactions.py)通过真实 TCP
验证 JSON/SQLite 各8种操作的受控失败、并发搜索/快照、回滚、成功重试与重载，
并确认原始邀请凭据未写入存储。原代码执行新增检查失败，另有私有历史泄露反例。
已有邀请、邀请隐私、频道、角色、归档、心跳、设备、退出、账号删除及密码恢复
检查与 Qt-free C++/Python 进程重启链路一共12个命令通过。该证据只覆盖上述
邀请和入群路径；不能推断其他角色/成员变更或全部服务事务已隔离。

当前服务与未变的 Qt6.11.3 桌面程序整体回归：失败，原始日志与退出码保留。此前的3000ms
响应超时、SQLite 慢提交与 WASAPI 退出等待仍未证明修复；本轮没有放宽超时、
禁用音频或降低持久化要求。无桌面呈现修改，无需以新截图冒充视觉进展。
D-03/D-04 创建频道的私有邀请按钮仍被禁用，但服务已有创建/列出/兑换接口；
下一步按固定源码先创建频道、再设置类型与邀请、随后选择成员的生命周期补齐
实际 UI 路径。保存的只有邀请散列，不能假装从列表取回原始链接或保存明文来
掩盖缺口；完整邀请管理、其他桌面页面、服务与移动端仍须继续，Wallet 第四阶段。


执行顺序见[桌面当前清单](desktop-ui-delivery-plan.md#当前全量清单)和
[当前下一步](desktop-ui-delivery-plan.md#当前下一步)。桌面、核心与 Python
按功能共同开发；第一、第二阶段分别验收 UI 与服务完整性，不能把所有接口
推迟到预览页面全部结束后才补。下面列的是已验证子集，不表示整页或全服务完成。

| 功能链路 | 当前证据与剩余边界 |
| --- | --- |
| 邮箱账号、资料和身份 | `330be2e` 历史整体130/130含注册、密码恢复、双重验证、邮箱修改和 SQLite 重载；真实邮件服务部署和完整 provider 兼容另验 |
| 账号/窗口/聊天数据 | 静态 Qt-free `AccountSession` 保留账号数据和身份；真实 SDK 与 Windows 后台/切换/冷启动验证。共享 Archive 独立视图、迟到 ACK、远端消息、搜索、锁定、姓名同步和重载专项通过；客户端缓存不授予权限 |
| 私有偏好、未读与通知 | 实际聊天/文件夹操作、独立水位、私有规则推送、类别/明确例外/到期、自动归档静音及事务失败/重载已有对应验证；后台 OS 通知/来电及完整 shell 效果另验 |
| 创建、联系人与其余业务 | 整体工作流覆盖已实现的群/频道、联系人及多项隐私/Stories/Business 路径；覆盖范围按实际断言与数据重载核对，不能从入口、测试名或容器字段推断其他分支完成 |
| 持久化适配 | 上方22类直接模型保存/加载仍是 codec fixture。真实接口/权限/原子事务/重启由功能专项分别证明；JSON/SQLite 的通过不代替 PostgreSQL 生产并发或部署恢复 |

`InMemoryState` 的类名不等于只存在内存。要检查具体服务的存储配置、真实保存、
失败回滚和重载路径；反过来，有表或能保存一个模型也不等于完整服务验收。
可复用的当前检查包括
[账号 SDK](../../scripts/validate_account_session.py)、
[账号后台与冷启动](../../scripts/validate_desktop_account_runtime.py)、
[独立归档窗口](../../scripts/validate_archive_windows.py)、
[通知静音事务](../../scripts/validate_notification_mute_publication.py)及
[整体 UI/服务工作流](../../scripts/validate_desktop_ui_workflows.py)。

本地继承静音场景保留一次完成断言后的退出超时，随后三次独立诊断和整体回归
正常退出；原因未定位，不能因重试正常而声称已修复，也不属于外部验收依赖。
只对验收创建的子进程采栈，保留用户程序和原超时限。外部邮件、FCM/APNs、
实体设备、公网及托管环境按实际条件单独验收。Android/iOS 共用服务属于第三
阶段，Wallet 第四阶段；本索引不宣告任一完整阶段通过。

## 契约中已观察到的单位与边界

会话同步携带服务端按当前账号计算的未读总数，统计覆盖整个会话，并排除本人消息、定时消息、已删除和对当前账号隐藏的消息。读标记按消息的存储顺序确定位置。共享 C++ 客户端在完整与增量同步时采用该值，旧接口缺少该字段时保留兼容处理。桌面状态和托盘应读取同一会话状态。

| 字段 | 当前语义 | 后续约束 |
| --- | --- | --- |
| session/user/device/conversation/message/attachment ID | 不透明字符串，各提供器拥有自己的命名空间 | 客户端不得从前缀猜权限；账号作用域包含提供器/服务端及用户 |
| session.last_seen_at | 浮点秒时间戳 | TTL、缓存失效、设备撤销和数据库写入分别核对 |
| message.created_at_ms / scheduled_at_ms | 毫秒时间戳；调度使用0表示未调度 | 跨语言整数范围与非法值处理仍需逐字段契约 |
| blocked_at_ms / updated_at_ms / registered_at_ms | 毫秒时间戳 | 分别归属黑名单、草稿、推送注册，不与秒混用 |
| muted_until_ms | 0解除、-1永久、正值为毫秒到期时间；读取过期值返回0 | 各端保持相同 sentinel 规则；过期清理不得变成授权依据 |
| SyncCursor.version / Conversation.change_seq | 普通消息投递批次持久化推进变更序列；未读状态使用独立水位 | 游标失效的快照回退、删除/编辑与溢出继续按各流程验收 |
| account inactivity.days | 天，服务支持 30、90、180、365、548、720 天，保存后启用到期处理 | 使用账号设置修订号与作用域验证 |
| 本地 pending ID 与服务端 message ID | ACK 后替换并按 canonical ID 合并；普通文本使用请求键及发送者作用域回执，持久化失败回滚 | 其他媒体及操作分别验收，不能由文本幂等推断全部流程幂等 |

## 认证与提供器边界

Telegram 的开源客户端与公开 API 为功能与兼容接口提供参考。项目的 Python 服务负责自有账号、权限、消息、同步和持久化。将来连接 Telegram 官方云服务时，由单独的客户端适配器提供能力，经公共 C++ 接口供各端使用。参见 [Telegram FAQ](https://telegram.org/faq#q-can-i-get-telegram-39s-server-side-code) 和 [Telegram API](https://core.telegram.org/api)。

自有服务以已验证邮箱作为新账号的主要登录身份，现有用户名继续可用，手机号是可选登录方式。邮箱保存在账号私有字段，公开资料、搜索和联系人分享只使用公开字段。用户在自己的账号导出中可读到邮箱。邮箱按大小写不敏感处理，需先验证邮箱再创建账号；登录仍需要密码，并遵循账号已启用的两步验证。JSON、SQLite 和隔离 PostgreSQL 已验证重载后使用同一邮箱登录。

本地 SMTP 接收器已通过实际 TLS 连接收到注册、密码重置和更换邮箱邮件，并验证不受信任的证书会被拒绝。公网邮件的最终送达需要部署凭据和获准使用的测试邮箱。密码重置使用独立的邮箱验证码，已启用两步验证的账号在重置时仍需验证。成功后旧会话会从持久化存储、实时路由和缓存撤销。JSON、SQLite 和隔离 PostgreSQL 的重载与新密码登录已通过。

已有用户名账号可在验证密码、当前两步验证和新邮箱后绑定或更换邮箱。同一账号保留现有 ID、资料和消息。不同账号的邮箱更换验证码不能互用，邮箱重新分配后发给旧账号的重置码也不能用于新账号。已验证邮箱的读取限于已登录用户的本人资料与账号导出。注销与跨设备确认须继续独立验收。

本人资料接口支持显示名称和简介更新。简介限额从服务端返回，普通账号为 70 个 Unicode 字符，Premium 账号为 140 个。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证账号隔离、限额、失败回滚、清空和重载。桌面资料编辑已验证保存姓名和简介、更新 My Profile、保留头像及 SQLite 重读。公开用户名区域读取服务端返回的资料字段，邮箱只在本人账号界面显示。

My Profile 的 Recent Stories 与 Story Archive 入口查询当前账号的真实 Stories 集合。近期入口已从实际发布的 Story 验证导航到 active 集合。archive 到期入口仍需单独的桌面验收。姓名编辑器在关闭或被覆盖时拒绝提交，取消后再次触发 Save 已验证不会改写真实资料。本人历史头像已补充列表、恢复旧头像和按修订号删除接口，SQLite、JSON 和隔离 PostgreSQL 28 验证了账号隔离、冲突、写入失败回滚及重启；Qt 无关 C++ 提供器已通过实际 TCP 联调。旧头像仅本人可下载，其他账号仍按当前头像隐私授权。Qt 6.11.3 的 98 组真实桌面联调验证了浏览历史、恢复、取消和确认删除，以及按设备偏好下载并记录账号归属；查看器与确认框已采集渲染图。删除跟随 7.4.4 源码先关闭查看器再确认。头像上传日期、其他设备修改时已打开相册的刷新及其他账号的历史头像列表仍待补齐，不能据此宣称整页已完成。资料音乐仍需独立的数据和权限契约。

个人频道已补充本人的候选列表、关联、移除、修订号冲突及同账号设备通知。候选限于本人有管理权限的公开广播频道，群组、私有频道和无权限频道被拒绝。对方资料接口只返回已关联公开频道及最新帖子，不返回管理候选列表；权限撤销后读回隐藏该关联。SQLite、JSON 和隔离 PostgreSQL 已验证保存、回滚、重启与权限撤销，PostgreSQL 28→29 和旧 SQLite 升级保留已有头像历史。Qt 无关 C++ 提供器验证了真实接口、公开资料及服务进程重启后的关联恢复。100 组真实桌面联调覆盖本人选择器、Done 不保存、账号切换保护、真实头像缩略图，以及本人和对方资料页的最新帖子卡片、点击导航与关联移除后的即时刷新。公开广播频道的当前头像允许已登录非成员读取，私有频道及改为私有后的头像拒绝读取；字节内容和重启恢复已经验证。选择器按钮和资料卡按固定参照调整并采集渲染图。最新帖子查询过滤过期消息，不等待后台清理。未缓存频道仍使用预填的查找频道入口，完整原生频道预览、无文字媒体摘要，以及帖子、标题、头像和管理权限变化时已打开资料卡的刷新仍待补齐。My Profile 的 Stories 网格进度见下文，不能据此宣称整页完成。

Business Hours 保存回调现在先释放请求状态，再检查页面与账号上下文，防止切换账号后遗留保存中状态。真实拒绝请求与账号切换回归验证了状态释放且服务端日程不变。此前一次日程加载失败在同一构建复测和最终无诊断的 100 组回归中未再出现，首次失败原因尚未确认。

My Profile 的正式账号 Stories 区域已从预览元数据分支分离，由独立的桌面 `ProfileStoriesController` 查询共享核心的真实资料页故事接口。空列表显示固定参照的空文案，照片缩略图读取实际媒体且不标记观看；网格支持分页、点击进入现有真实查看器，以及资料页移除后的刷新。已加载分页在定时刷新时重新读取，不直接丢弃额外页面。Qt 6.11.3 的 104 组真实桌面联调覆盖空状态、列表中断重试、缩略图中断重试、实际图片像素、点击打开和移除刷新。新增用例实际发布 51 条故事，验证 50 条分页边界与末页追加；再通过服务接口发布一张不同颜色的照片，验证可见页定时刷新后显示 52 条、最新缩略图像素正确且保留已加载页面，最后删除夹具恢复空状态。滚动后的网格已采集渲染图。Stories 与相册的 SQLite/JSON 服务回归通过，包含权限、原始媒体、过期归档、回滚和重启。视频当前使用明确的播放占位，真实视频封面、网格批量操作、原生相册页、完整查看器布局与另一设备实际发起变更的桌面验收仍待补齐。此前记录的 Stories 网格未接入已由本项解决，整页仍未完成。

公开用户名和登录身份独立保存。服务端支持检查、更新和清除公开用户名，搜索可以通过 `@用户名` 找到账号。旧用户名登录和邮箱登录保留原有账号 ID 及凭据。桌面已验证从账号设置更新公开名、My Profile 显示、其他账号按公开名查询，以及更改邮箱后保留公开名。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证冲突拒绝、保存失败回滚、重载和邮箱地址的公开搜索隔离。PostgreSQL 从结构版本 11 升级至 18 后保留旧账号公开名、私聊、群组和消息。

Contacts 在一次写入中保存关系和个人备注名。Qt 联调已验证按公开用户名添加联系人、点击新联系人打开私聊、从公开搜索进入资料页再发消息，以及从菜单打开「已保存的消息」并发送。私聊复用已有双人会话，收藏会话只包含自己。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证账号隔离、回滚及服务重启。其他联系人操作需要各自的桌面联调证据。

联系人编辑保存私人备注及其格式。备注仅向保存者的设备和本人导出返回，联系人分享也不会携带备注。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证另一台设备读取、表情字符范围、保存失败回滚、删除及重启。Qt 已验证编辑保存、关闭后重开和 SQLite 重读。

发送联系人卡片只使用可分享的资料。卡片可转发，但不能改写其他人的资料。旧账号使用手机号构成的标识不会进入卡片。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证发送、转发、失败回滚、删除和重启。Qt 已验证从 Contacts 选聊天发送，并从会话内打开卡片的个人资料。无 Qt 的聊天存储测试也覆盖了本地缓存、实时推送以及删除后收到旧事件的情况。

从消息菜单举报时，服务端记录当前账号、会话、确切的消息 ID、原因和说明。服务端验证所选消息属于当前可读会话且来自其他账号。重复请求复用已有记录，保存失败保留输入供重试。此链路覆盖举报提交和持久化，审核人员处理流程仍待实现。

通话信令通过 TCP 向相关设备发送响铃、接听、挂断和超时状态。接听后，只有参与设备可获取通话中继密钥和登记信息。UDP 登记要求设备证明持有登记密钥，并将证明绑定到此次登记的地址。桌面已用独立账号验证来电接听、从聊天头部拨号、远端状态和 Calls 记录。清空前可取消，默认仅删除当前账号的记录。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证分页、单条删除、双方删除、失败回滚、重启、账号导出和删除。Windows 媒体模块接入麦克风、播放设备、摄像头以及单独选择的屏幕或窗口。合成媒体回归覆盖加密双向音频和视频分片、静音、关闭摄像头、确认或取消共享、停止共享及恢复用户已开启的摄像头。实体设备和窗口捕获、公网中继、共享画面可读性仍待验收。群呼仍有实现缺项。

聊天文件夹按账号持久化有序规则、明确包含和排除的会话及版本号。不同设备修改同一版本时，后来请求会收到冲突提示。Qt 已验证从设置选择聊天保存、侧栏筛选、第二台设备重命名、桌面即时更新和 SQLite 重载。旧本地文件夹在首次保存时可以同步，服务端已有规则后使用该账号的服务端版本。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 通过账号隔离、保存失败回滚和其他偏好保留检查。

归档规则支持收到未静音消息时返回主列表、保留文件夹内的聊天或始终保留。打开「归档并静音」后，来自非联系人的新私聊和直接加入的群组或频道会自动归档并静音。规则和消息、入群写入共用相应事务，实时更新只发送给受影响的账号。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 验证了策略、失败回滚及重启后的状态。Qt 已验证从设置保存规则、收到真实消息后仍留在归档、切回规则后退出归档，以及 SQLite 重读。

定时文字消息在服务重启后仍会到点投递，接收者无需轮询。排队、编辑、改期、取消和队列事件只对发送者开放。发送者可在另一台设备查看和更新队列。立即发送沿用原消息 ID，成功后从队列移除。Qt 已验证从日期控件提交、打开队列、改期、确认立即发送，以及 SQLite 中只保留一份已发送消息。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证重启、原定时间不会误发改期消息及对端权限。

文字消息的格式按 UTF‑16 范围传输并持久化，无 Qt 的 C++ 核心保留发送确认、实时事件、历史、增量编辑和本地缓存中的格式。Qt 已验证编辑器发送、气泡显示、重新编辑、回复、暂存发送和转发，以及附件说明带格式的静默定时发送。服务端已验证格式范围、定时投递、转发数据复制和 SQLite 重载。旧服务收到独立的富文本请求类型时可明确拒绝，桌面保留草稿。

聊天草稿按账号和会话保存文字、格式范围和回复目标，其他成员无权查询。登录或重连时可读取格式，桌面保护已有的本地编辑。写入失败时恢复旧草稿，发送完成只清除发送开始时看到的版本，另一台设备新保存的草稿继续保留。

离线消息进入推送队列前会检查账号通知开关、聊天静音期限和本次发送的静音标志。关闭消息预览时，测试运输层只收到通用提示。实际 FCM 和 APNs 投递仍需供应商配置和设备验收。

共享会话状态、送达和已读模型、增量合并与缓存位于 `client/src/chat`。桌面的 HTML 与文本快照由独立展示模块生成。无 Qt 验收分别覆盖状态单元测试，以及 C++ 客户端连接真实 Python TCP 服务后发送、收到事件、恢复缓存、重启服务和增量同步。

「已保存的消息」支持清空已发送历史和删除个人会话。清空保留未到期的提醒。删除会移除该会话和待发送提醒，重新打开时分配新的会话 ID。被转发到其他聊天的文件继续由有权访问该聊天的账号查看。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证作用域、附件保留、失败回滚和重启。Qt 已验证取消、确认清空、删除、重开和发送新消息。

私聊清空支持仅自己或双方。群聊清空只影响当前账号。仅为自己删除私聊会从聊天列表隐藏它，重新打开或收到新消息时恢复会话入口。清空的旧消息不会重新出现在历史、搜索、共享媒体或转发入口。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证重启后保留这些规则。Qt 已验证默认仅自己、确认清空、私人删除、收到新消息时重新出现以及双方清空。

自动删除支持账号默认值、指定聊天和批量应用默认值。旧消息保留原规则，定时消息在实际投递时开始倒计时。到期删除主动推送给在线设备，重连设备通过增量同步接收。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证批量权限、失败回滚、重启待删除队列和附件权限。Qt 已验证从隐私设置保存默认值和应用到指定私聊、从聊天清空窗口关闭计时器、接收另一方的设置变化，以及无需刷新就清除过期消息。创建群组时可选择单独的期限，群、成员和期限同时保存。

群邀请隐私支持所有人、我的联系人和无人三种范围，以及始终允许和从不允许的个人账号名单。桌面从已加载私聊、服务端联系人和已保存名单选择账号，在一次请求中保存规则。真实桌面联调验证了例外写入、其他偏好保留及 SQLite 重读。创建群与向已有群或频道添加成员时，以被邀请者的设置为准，黑名单优先。旧的全量设置接口也会保留例外名单。SQLite 和隔离 PostgreSQL 已验证拒绝邀请、保存失败保留原规则及重载后的执行效果。

群和频道的邀请支持直接加入或需审批、有效期、撤销和审批队列。服务端保存邀请令牌摘要，创建时一次性返回可复制的邀请码。待审批用户无法读取会话或历史。桌面频道已通过真实 TCP 验证创建、显示申请人、拒绝、再次申请、批准、取消撤销、确认撤销和使用邀请码加入私有频道。SQLite 重载保留批准后的成员，并且撤销的邀请码及已处理申请均已清除。JSON 与隔离 PostgreSQL 已验证服务端重载、失败回滚、拒绝和过期。

自有服务保存频道类型、简介、公开用户名和成员角色。桌面已通过真实 TCP 服务验证创建频道、发布、按用户名查找、加入、订阅者只读、资料展示、静音切换与确认退出。公开查询返回频道资料和加入状态，加入后才可读取历史。频道所有者和管理员可以发布与管理帖子，普通成员可读取及投票。频道资料编辑在同一次写入中保存标题、简介与公开用户名，并将结果推送给在线成员。返回私有状态会撤掉公开入口并保留成员。桌面已验证将所有权转交给当前成员、取消转移、双方角色更新、原所有者失去专属编辑入口和 SQLite 重载。原所有者转为管理员并可退出。JSON、SQLite 和隔离 PostgreSQL 已验证频道权限重载，PostgreSQL 从结构版本 11 升级至 15 后保留历史群、私聊和消息。后续覆盖频道头像、频道删除和视觉验收。

两人群同样执行已有群角色权限。移除成员或退出后，服务端向失去权限的设备只发送会话 ID，成员列表和消息历史只发给仍在群里的成员。真实 TCP、SQLite 和隔离 PostgreSQL 已验证多设备撤销及重载后的会话可见性。

群权限从真实服务读取，使用独立修订号拒绝覆盖其他设备的新设置。服务端按消息类型执行成员发送权限、慢速模式、邀请成员和置顶限制，群主和管理员可管理规则。群名称、描述与头像受同一编辑权限控制并实时推给成员。成员标签有独立修订号，群管理者可修改成员标签，普通成员只有被授权才能改自己的标签。桌面已验证成员菜单、成员列表和聊天发送者标签的实时更新。SQLite、JSON 与隔离 PostgreSQL 也验证了群资料回滚、撤权、退群清理和重启。嵌入链接权限仍待接入。

频道所有者可以在管理页确认删除频道。取消保留频道与公开入口，确认后所有订阅者失去访问权限。频道资料、待完成上传和独立头像被清理，其他聊天中的转发副本仍可读取其附件。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证管理员权限、失败回滚、重启和转发附件。Qt 已验证创建、订阅、取消、确认删除和订阅者失去访问权限。

头像引用经自有服务验证上传者、会话归属和图片类型，频道及群头像由所有者或管理员更新。独立头像上传支持保存、替换和删除，并在同一事务中更新图片及其引用。本人头像只向本人提供原始图片，群和频道头像只向当前成员提供图片。上传及换图不会写入聊天历史。真实 TCP、JSON、SQLite 和隔离 PostgreSQL 已验证授权、失败回滚、重载和旧版本迁移至结构版本 16。桌面已通过实际控件验证频道和本人头像的选图、裁剪、上传、显示及 SQLite 重读。

创建群组和频道时可随新会话提交裁剪过的头像。保存失败时会话与头像一起回滚，桌面保留选图供重试。新会话的第一条成员更新已包含头像引用。桌面的频道入口使用两步向导，第一步收集名称、说明和头像，第二步保存公开用户名或保留私有状态。

用户名和手机号登录使用同一种不透明凭证，并在签发前检查已启用的两步验证。新手机号账号使用随机 ID，公开资料不返回内部手机号登录名。旧账号保留原 ID 以维持现有引用，并对公共搜索隐藏含手机号的旧 ID。已有会话和联系人引用中的旧 ID 需要单独迁移。未配置短信供应商的服务关闭短信登录。JSON、SQLite 和隔离 PostgreSQL 均验证重载后可以使用同一手机号、设备及两步验证重新登录。真实短信投递需要部署环境和测试手机号验收。

## 后续验收

聊天历史导出从当前会话的真实服务分页读取，按日期和附件选项生成 HTML、JSON 或两者。只有写完全部页面和选中的附件后才发布本地目录。会话授权失败或下载失败时，暂存文件会被清理。账号数据归档使用独立的授权索引列出可见会话和选中的账号资料，公开群和频道的归档只包含本人消息。选中 Stories 时会导出本人的照片故事及归档。会话凭证和推送令牌留在服务端。个人资料音乐尚未提供导出数据，选中时会在结果中标明。

投票支持单选、多选、允许或禁止改投、作者确认结束、测验答案和到期关闭。实时消息与离线增量携带版本，用于合并多设备状态。勾选隐藏结果时，截止前的接口和归档均省略票数。个人选项仅返回给投票者本人，测验的答案和说明只向作者、已投票用户或已关闭测验的成员显示。群与私聊可创建公开投票，参与者可查看已公开结果的分组选项名单。允许追加选项的投票保持原选项和票数。洗牌对每个投票账号使用稳定顺序，作者仍看见创建顺序，投票与计数始终使用原选项标识。桌面已验证跨设备追加和按洗牌后的显示顺序投票，SQLite、JSON 和隔离 PostgreSQL 验证了名单分页、权限、重载和写入失败回滚。

Checklist 使用聊天消息的存储、定时发送和保留规则。创建权限由账户的 Premium 权益和会话发送权限共同控制。作者可以分别授权其他成员追加与勾选任务，版本校验避免覆盖并行更新。真实 TCP、SQLite 与 JSON 已验证开启协作、访问限制、冲突处理、写入回滚、定时项重启恢复和发送后向成员公布。

Stories 使用独立的存储记录，并支持本地附件目录中的 PNG 和 MP4。可见范围支持所有人、我的联系人、选定联系人和仅自己，读取元数据、媒体与点赞均执行原有访问规则。到期后作者可从归档访问，保留在资料页的故事仍按原范围授权。桌面验证了查看与点赞、作者查看浏览者名单、删除确认，以及上传、播放和导出 MP4 原始文件。私聊回复保留故事引用和富文本，重复请求沿用发送标识，重新打开原故事时再次检查授权。相册支持选择、排序和编辑，其中的故事仍依自己的资料页状态和观看范围授权。删除相册会保留故事，删除故事会从相册清理引用。SQLite、JSON、隔离 PostgreSQL 和桌面已验证这些流程的对应权限、持久化与导航。桌面 MP4 上传上限为 8 MB，视频编辑和贴纸仍待接入。

通知分类和会话例外存储在账号设置里。分类可限时静音，到期恢复投递，例外可继承分类、指定免打扰期限或保持通知，并保存声音和预览选择。桌面已验证限时静音、手动恢复和按分类批量删除例外，取消确认保留原规则。账号总开关和会话的独立静音规则仍参与实际投递判断。真实 TCP、SQLite 与 JSON 验证了跨设备更新、账号隔离、混合请求的回滚和后台队列的预览隐藏。FCM 请求保留声音偏好，实际投递和系统通知声仍需要各端与部署凭证验收。

Emoji Status 支持 Unicode 表情、永久或限时设置以及清除。服务端检查 Premium 权益和版本，并在到期后返回空状态。私聊对方资料只返回展示所需的表情和到期时间。桌面已验证私聊标题和资料页接收更新，两处保持打开时均会移除到期表情。真实 TCP、SQLite 和 JSON 验证了跨设备、错误回滚及重启后的到期行为。聊天列表和自定义表情目录仍待接入。

附件的配置上传支持静默、定时、回复引用和说明文字格式。待发送文件与下载权限一起保存，只有发送者能提前读取；发布后依会话授权可见。真实 TCP、SQLite 和 JSON 验证了重启、改期、立即发送、文件字节一致、写入失败清理和旧上传接口。

桌面从聊天下载时使用已选路径，并保留同名文件。设备按账号、会话和附件标识维护下载索引。再次点击附件时，桌面验证本地文件，再按文件类型决定直接打开或询问。测试使用模拟打开器，覆盖取消、确认和记住扩展名。设置页可读回并清除例外。Windows 关联程序和实际外部应用启动仍需单独验收。

Advanced 的 Downloads 显示本账号的在途任务及已保存文件。聊天联调验证了历史记录中的附件引用、取消删除及删除确认后保留后来保存的副本。普通文档气泡随本地副本的可用状态更新。取消下载会阻止迟到的响应写入磁盘。传输中止和逐字节进度仍待接入。

限制保存和转发目前由桌面预览提供器演示。自有服务需要同步会话保护状态，并分别核对聊天内浏览、附件下载、转发和导出的权限。桌面和移动端从同一服务状态控制对应入口。验收覆盖状态变化后仍打开的查看器、下载中的附件和已断开设备的增量同步。

Business 快捷回复保存在账号中，支持带格式的文字、同名检查、版本冲突、编辑和删除。空白编辑草稿留在客户端，添加第一条消息时才写入服务端。桌面已验证从设置创建、重新打开和改名。私聊通过斜杠选择整组回复，服务端在一次写入中提交，重试沿用发送标识。真实 TCP、SQLite 和 JSON 已验证顺序、多设备权限、失败回滚和持久化重载后的重复请求。TASK-265 已贯通目录贴纸模板：Python 保存规范化资源引用、保留模板拥有的资源，发送时创建独立聊天附件；SQLite、JSON、附件目录、并发/丢失回复重试、回滚、访问控制和服务对象重载检查通过。Windows Qt6.11.3 优化程序的浅/深色原130条回归、实际原生模板操作和落盘复核通过，详见消息发送文档及桌面执行计划的 TASK-265 证据。20条播放器容量另由真实数据组件场景验证，不混作整页验收。TASK-266 的当前及独立候选 Qt-free Core 已验证 SQLite/附件目录的实际 Python 进程更换、模板/副本字节与清空后回执；保留内存客户端凭证、首次进程显式 Premium 测试数据，不等于购买、客户端冷启动或崩溃恢复。该检查发现并修复已确认空历史仍反复整份同步的问题，原断言保留，受影响服务检查和最终桌面原130条回归均通过。TASK-267 已贯通并局部验收普通贴纸自动回复，证据与边界见下文。任意照片/文件/GIF 模板仍待完成；不能将贴纸子集计为全部多媒体或跨平台支持。

Business Hours 保存每周营业区间与 IANA 时区标识，时区菜单的当前偏移包含夏令时。关闭营业时间显示会保留编辑过的时段供再次开启。真实 TCP、SQLite、JSON 和隔离 PostgreSQL 已验证跨周区间、失败回滚、版本冲突和重启恢复。桌面已验证编辑、返回保存和读取已发布的私聊对方营业时间。资料页能展开一周时段，发布者撤回或向查看者屏蔽时，服务端不再返回日程。

Business 的问候和离开消息引用已保存的文字模板，按私聊对方、联系人分类、已有会话及例外范围判断。离开规则可按指定日期、营业时间或在线状态判断，本服务对同一私聊的离开消息设 24 小时冷却，两种规则同时匹配时优先使用离开消息。收到的消息与自动回复在同一次写入提交，推送顺序保留客户发问在前。桌面验证了两种规则的创建、模板保存、返回后重开、关闭与实时收发。SQLite、JSON 和隔离 PostgreSQL 验证了权限、冲突、回滚、定时消息实际发送后触发和重启恢复。

Business 聊天链接使用自有协议地址，保留标题、带格式的预填消息和打开次数。桌面验证了从设置创建、复制和确认撤销，从聊天消息菜单打开时跳到私聊并填入富文本草稿。SQLite、JSON 和隔离 PostgreSQL 验证了归属、失效链接、屏蔽、计数失败回滚及重启。操作系统外部链接唤起和部署域名仍待接入。

Business 聊天起始页支持标题、说明和内置问候图标。只有当前私聊可以读取对方对外发布的字段。桌面验证了编辑预览、保存重开、重置、对方在空会话中查看以及收到首条消息后移除起始卡片。SQLite、JSON 和隔离 PostgreSQL 验证了访问控制、并行编辑、写入失败回滚和重启。官方贴纸包及其播放留待贴纸模块联调。

Business 地址支持多行文本与可选经纬度，两项坐标以百万分之一度保存。桌面验证了保存、重开、资料页显示与复制，以及撤回后隐藏。SQLite、JSON 和隔离 PostgreSQL 验证了精准坐标、屏蔽、版本冲突、回滚与重启。地图选点与底图依赖部署地图服务，保留后续验收。

语音与视频消息隐私支持所有人、联系人、无人及允许和禁止例外。桌面通过真实设置页保存规则，服务在私聊即时及定时发送时执行规则，普通音频文件继续按附件处理。SQLite 和 JSON 验证了规则重载、账号删除清理、另一个设备更新、写入失败回滚及被拒绝的上传清理。群管理可以分别允许视频文件和视频消息，旧规则沿用原视频权限，保存后两项独立生效。Windows 桌面已用合成输入通过圆形视频录制、上传及接收端解码，实体摄像头和麦克风待验收。

生日可以只填月和日，资料页按所有人、联系人、无人及例外名单显示。桌面通过设置、例外选择器和对方资料页验证了保存、撤回和跨账号可见范围。SQLite、JSON 和隔离 PostgreSQL 验证了闰日、可选年份、并行编辑、失败回滚和重启。生日建议另有消息链路，仍待接入。

Last Seen & Online 通过设置保存可见范围和例外。联系人列表、用户搜索、精确状态查询及实时推送执行相同规则，隐私收紧时会清除已知相关会话中另一端的精确状态。受限的一端只能查询大致时间，也不会收到活动推送。普通账号遵循双向共享，Premium 只解除查看方自身设置造成的限制。桌面聊天标题和资料页会跟随两端设置更新。SQLite、JSON 和隔离 PostgreSQL 验证了屏蔽、设置冲突、回滚及重启。

通话隐私支持所有人、联系人、无人及账号例外。受限账号的音视频邀请在创建通话前被拒绝。桌面实测了从隐私设置拒绝视频呼入、加入允许名单后语音来电正常响铃，以及挂断后的清理。SQLite、JSON 和隔离 PostgreSQL 验证了跨设备更新、屏蔽优先、回滚和重启。项目通话使用中继，当前无点对点传输。Qt 6.11.3 的真实联调进度为 79 组。

私聊的精确已读时间跟随首次有效的已读游标保存，只对七天以内的本人发出消息提供查询。隐藏时间后，另一端仍收到独立的已读游标和已读标记。桌面验证了设置保存、菜单显示、对方隐藏后显示已读以及恢复精确时间。SQLite、JSON 和隔离 PostgreSQL 验证了越权查询、时间窗口、屏蔽、例外、回滚和重启。

转发隐私在创建转发时按原作者对转发者的权限判断。受限转发只保存原作者显示名，实时推送、同步和导出均省略原账号及消息标识。再次转发保留这一状态，已有转发不随之后的规则变动改写。桌面从设置切换规则后验证了另一账号的真实转发及气泡显示。SQLite、JSON 和隔离 PostgreSQL 覆盖推送、重新转发、回滚和重启，Qt 无关的共享缓存也验证了姓名保留。Qt 6.11.3 的真实联调进度为 81 组。

资料头像保留现有的默认私密行为。用户可按所有人、联系人和账号例外明确授权。资料查询与图片字节下载使用同一权限，撤回后清除对方已打开的资料页头像，同时拒绝旧图片标识的下载。Qt 6.11.3 已通过包含这条链路的 82 组桌面联调。SQLite、JSON 和隔离 PostgreSQL 验证了联系人变化、屏蔽、替换、版本冲突、回滚及重启。

公开备用头像与私密原图分别保存。桌面选择和裁剪照片后，点保存才提交，取消可放弃草稿。移除也跟随隐私设置保存。受限账号只能获取启用的备用头像。SQLite、JSON 和隔离 PostgreSQL 验证了原图权限、备用头像的原子保存、替换与账号删除清理。

Bio 默认保留为私密资料，授权范围由本人设置。桌面验证了发布、编辑和撤回后更新对方已打开的资料页，SQLite、JSON 和隔离 PostgreSQL 覆盖联系人、例外、屏蔽、并行保存和重启。带公开备用头像的 Qt 6.11.3 真实联调已通过 84 组。

Messages 隐私对普通私聊新消息执行接收规则。联系人、Premium 发送者以及已由接收方发起过聊天的账号可以发送。桌面用一个独立注册的账号验证了拒绝首次消息和允许回复。SQLite、JSON 和隔离 PostgreSQL 还验证了附件、跨设备同步、写入回滚及定时发送。定时消息在发布时重查规则，受限时仍留在发送者的队列中。

在线状态、通话、转发、头像和 Bio 支持真正的群组例外，个人例外优先于群组；同时匹配允许群和禁止群时，禁止规则优先。桌面验证了从例外选择器添加真实群组，以及群成员离开时撤回对方资料页的可见内容。SQLite、JSON 和隔离 PostgreSQL 验证了成员范围、优先级、越权群组及重启。Qt 6.11.3 的真实联调进度为 86 组。

圆形视频消息在结束录制并完成 MP4 写入后上传。Qt 6.11.3 的隔离桌面用合成摄像头帧验证了取消、录制、上传、另一账号下载、查看器解码以及 SQLite 重载。实际摄像头和麦克风仍需设备验收。

投票支持从创建窗口发送编辑后的题目照片，在投票结果页显示并保留投票、统计和结束操作。群内发送同时要求投票和照片权限。SQLite、JSON 和隔离 PostgreSQL 验证了权限、群成员离开后撤回图片读取、写入失败回滚和重启。无 Qt 的共享 C++ 测试还验证了真实推送、缓存恢复、Python 进程重启后取图和投票。整套真实桌面联调通过 87 组，其中原有多选投票流程增加了附图断言。

选项和测验解释也可附照片，题目、选项和解释的 PNG 合计上限为 1 MiB。桌面已验证发送选项图、另一账号读取、结果页显示和聊天气泡绘制。未投票者在测验开放期间拿不到解释图标识，直接请求文件也会被拒绝。桌面已验证投票前后结果页和导出的可见范围，导出使用相对文件路径。独立的 `client_core` 已在 Windows 与 Linux 上联调真实服务，验证推送及进程重启后的取图。SQLite、JSON 和隔离 PostgreSQL 验证了权限、写入回滚、删除和重启恢复。投票视频仍待接入。

隔离 PostgreSQL 的空库启动现在会先保存启用的预置账号及设备，再为这些设备签发首个会话。仓储与备份恢复测试已通过。登录写入失败时回滚本次会话和新设备，并保留原有状态。PostgreSQL、SQLite 和 JSON 验证了已保存的空快照重启后仍为空。

账号删除在持久化成功后才更新在线状态。JSON、SQLite 和隔离 PostgreSQL 均通过失败保留账号、另一账号并行发送、重试及重启验证。删除会关闭关联的远程会话并清理无引用的附件。其他账号的转发保留附件内容，清除原上传者标识。文件存储检查和 PostgreSQL v26 到 v27 的迁移已通过。

桌面删除入口已通过取消、错误凭据、成功后清空本地会话及缓存、重载后拒绝原账号登录的联调。包含该流程的整套桌面联调通过 88 组。设备撤销、邮件重置密码和删除账号发送针对已撤销会话的事件。真实 TCP 和无 Qt 的共享 C++ 验证了会话、账号匹配和拒绝继续同步。SQLite 与隔离 PostgreSQL 验证了设备撤销和设备信任写入失败时保留原会话与路由。

桌面实测了同一账号的控制设备撤销另一设备，被撤销的桌面退出并回到登录界面，控制设备仍可操作。包含这条流程的 Qt 6.11.3 桌面联调通过 89 组。

账号删除同步会清除受影响会话的旧变更记录，使持有旧游标的设备重新获取会话和消息状态。无 Qt 的 C++ 与 Python 进程重启联调验证了另一参与者可以用原游标刷新，保留私聊记录并拒绝新消息。Qt 6.11.3 的 89 组桌面联调也验证了以另一账号登录后，原私聊显示为只读。

在线参与者也会收到权限范围内的历史快照并更新原会话。Qt 6.11.3 和无 Qt 的共享 C++ 已通过真实 TCP 验证。账号删除会丢弃未发布的定时消息，已发消息仅保留历史占位所需字段。SQLite、JSON 和隔离 PostgreSQL 均已验证重启恢复。

Contacts 的加载、写入回调和操作入口已统一检查发起页面是否仍打开，以及服务对象、会话代数、用户和账号作用域。102 组真实桌面联调验证了延迟列表加载期间切换账号后，旧结果不填入页面，旧 Add Contact 动作也不打开编辑器；已有关闭期间延迟响应、增删改、备注和分享回归继续通过。精确 `@username` 添加使用匹配项的身份，不能取搜索结果第一项。真实服务夹具将相似用户名排在精确项之前，SQLite 读回验证了正确账号的别名、备注和私聊，以及相似账号未被添加。新增检查带来一次预期的联系人加载，原有关闭不刷新检查保留。

Calls 的列表回调、新通话选择器与删除确认已复用账号和页面上下文保护。103 组真实桌面联调验证了切换作用域后的旧选择器不能拨号，旧确认框不能删除记录，恢复后的取消和正常清空仍可使用。服务端观察到的删除请求精确覆盖 Alice 的正常清空和既有 Bob 单条双方删除，没有旧确认框的额外请求。群呼与通话链接仍缺完整的共享核心、自有服务和桌面链路，属于开发缺项；实体设备、窗口捕获和公网中继另作环境验收。不能把现有单人通话和记录回归视为整个 Calls 已完成。

## 多端代码边界

贴纸目录已补公共素材与贴纸集、账号收藏/最近选择/安装列表的独立持久化，以及发布、撤下、查询、查单项和修改接口。SQLite、JSON、隔离 PostgreSQL 和 v30→v31 迁移检查通过。真实 TCP 覆盖账号匹配、20+1 分页、旧版本拒绝、另一设备事件、来源消息删除、撤下后的读取权限及最后引用清理。无 Qt 的 C++ 提供器已通过真实服务进程重启和另一设备读回。桌面选择器的正式服务联调仍待完成，不能将这些服务/核心证据计为整页 UI 验收。接口边界见 [贴纸目录契约](sticker-library.md)。

GIF 收藏的自有服务与无 Qt 的 C++ 提供器已接通。收藏保存账号私有副本，来源消息删除后仍可读取；其他账号不能通过附件标识读取副本。SQLite、JSON 和隔离 PostgreSQL 已验证权限、分页、版本冲突、保存与移除失败回滚、文件完整性、重启、导出元数据和账号删除清理。PostgreSQL v29 到 v30 迁移保留头像历史。共享 C++ 已验证真实服务进程重启后的收藏读回和另一登录设备收到变更。桌面选择器已通过真实搜索、动画播放、收藏、另一设备移除后自动刷新和点击发送验证。隔离提交候选和完整工作区分别通过 105 组真实服务联调，工作区综合 UI 预览通过，约 434 秒。当前搜索只覆盖收藏和有权访问的聊天动画，全网 GIF 搜索、完整原文件导出另列待办。

Calls 附加预览综合回归最初在共享聊天照片布局处失败。隔离测量确认普通 PNG 被未解码动画缓存的 `kind=-1` 误判为 GIF，图片实际显示为 320×180。模型现在先按消息媒体属性判断是否为动画，再读取动画缓存；没有改动已有的照片尺寸常量。移除临时诊断后，Qt 6.11.3 的完整 Calls 预览回归通过，包括收发两侧的普通照片信息层、430px 图片宽度、标题图片避免重复时间戳，以及 Calls 菜单、取消清空、跳转、视频重拨和新通话选择器。

当前实际工作区已单独完成 Qt 6.11.3 Release 整合构建及 104 组真实服务联调。整合时发现头像下载回归引用的全局命名空间别名已被原有工作区修改移除，现已改为局部显式别名，下载文件、账号归属及设备偏好读回验证通过。程序输出到独立验收目录，原验收程序文件未覆盖。完整工作区的综合 UI 预览回归通过，约 415 秒；随后只增加分页验收用例，界面实现未改变。隔离提交构建、工作区整合、综合预览与物理窗口验收分别记录，不能相互替代。

`client/core` 是 `client_core` 的独立 CMake 入口。共享核心负责自有协议、会话、消息状态和同步。桌面、Qt Quick 以及未来原生移动客户端分别接入，`shared/` 继续承载跨语言数据契约。

```powershell
cmake -S client/core -B build-core
cmake --build build-core --config Release
```

- `client/android` 预留给原生 Android 工程。官方工程使用 Java、Gradle 和 JNI/NDK，可以沿这个结构评估原生 UI 复用与 C++ 接入。 [Telegram Android 构建配置](https://github.com/TelegramMessenger/Telegram-Android/blob/master/TMessagesProj/build.gradle) [Android 源码说明](https://github.com/TelegramMessenger/Telegram-Android/blob/master/README.md)
- `client/ios` 预留给原生 iOS 工程。官方用 Bazel 构建 Swift UI，并支持生成 Xcode 工程。与共享 C++ 的桥接可以通过 Swift/C++ 互操作或 Objective-C++ 实现。 [TelegramUI 构建定义](https://github.com/TelegramMessenger/Telegram-iOS/blob/master/submodules/TelegramUI/BUILD) [iOS 构建指南](https://github.com/TelegramMessenger/Telegram-iOS/blob/master/README.md)
- `app_mobile` 保持现有 Qt Quick 构建入口。模块和代码名称按职责与平台确定，上游版本记录在参照和导入说明里。自有服务和官方 Telegram 兼容使用各自的提供器。

## 整体阶段验收状态

验收按四个阶段推进。第一阶段完成桌面功能和整页 UI，第二阶段完成 Python 服务端接口、数据、持久化与联调，第三阶段完成 Android、iOS 与共享服务端，第四阶段单独完成 Wallet 的 UI、接口和功能。桌面开发同步记录服务需求，Wallet 保留在第四阶段验收。

桌面与服务端按功能共同开发。每项功能贯通 UI、共享核心、接口、持久化与真实联调，并核对读回和跨设备更新。第一、第二阶段分别验收桌面体验和服务端完整性。预览数据流程明确登记，服务端变化回归受影响的操作链路，展示变化时重新渲染对应页面，阶段结束执行整体回归。

Windows 上的 Qt 6.11.3 综合回归通过 166 项。完整桌面预览在原时限超时，使用同一构建复测约 436 秒后通过。其余 4 项需要 Docker 部署、PostgreSQL 仓储或备份恢复、外部 TLS 代理环境。本机检查覆盖了 Qt 交互和实际服务联调，原生设备、操作系统交互及 7.4.4 逐页视觉验收仍单独记录。

| 阶段 | 已有证据 | 尚需验收 |
| --- | --- | --- |
| 桌面菜单、设置与账号 | 固定参照为 Telegram Desktop 7.4.4 `bf4f714036`。Qt 6.11.3 的桌面真实联调通过 104 组，覆盖邮件注册、登录、找回、2FA、资料和隐私规则，包括编辑器打开时刷新隐私页摘要。Windows Local Passcode 已验证启用、锁定、输错、重启解锁、更改和关闭，另有加密缓存篡改检查与深色高 DPI 设置页回归。 | 继续逐页核对布局、主题、高 DPI 和实际 Windows 交互。较早构建的「最后上线时间」保存曾失败一次，同构建复跑和新回归均通过，首次失败原因尚未确认。Local Passcode 的 macOS、Linux 支持仍待实现。 |
| 桌面聊天、媒体与业务 | 私聊、群、频道、定时消息、资料、Story 和多项 Business 设置已接通自有服务。在线、权限和读回状态有跨设备验证。桌面已验证圆形视频和投票题目、选项及测验解释的图片。 | 继续补齐仍走预览的媒体编辑、贴纸、投票视频、Business 机器人和其他页面流程。Wallet 保留到最后。 |
| Python 服务端与共享核心 | 90 个本地 Python 服务验证脚本通过。核心联调验证 C++ 传输、缓存、增量同步和 Python 进程重启。新增权限功能分别在 SQLite、JSON 和隔离 PostgreSQL 验证。 | 接口覆盖和生产部署需继续验收。正式 SMTP、系统推送和外网音视频中继属于外部验收。 |
| 移动端与官方兼容 | Windows 上的现有 Qt Quick 前端已通过明暗主题启动，链接 `client_core` 后通过 9 项移动前端检查。 | Android 与 iOS 的原生 UI、设备权限、构建签名和真机联调仍待验收。官方 Telegram 认证和协议提供器另行验收。 |

逐项验证跨设备同步、请求冲突和写入失败恢复。头像引用与附件字节的授权、清理和一致性需要实际上传与下载链路。账号 features 的容器恢复覆盖现有字段，完整的 Stories、礼物和其他业务仍需各自的数据模型与服务。桌面继续逐页接通已支持的权限、偏好与编辑操作，并验收导航、加载、失败和保存状态。Wallet 保持最后讨论。

Qt 6.11.3 的隔离截图已通过现有 35 个状态的采集检查。严格比较使用的原图清单绑定的是旧参照 `690d9209ee`，报告为 26 个状态未通过、9 个状态的原图边界待确认。本机运行的官方客户端文件版本为 7.3.3.0。已在隔离目录准备 7.4.4 Windows 便携包，官方 SHA‑256、Telegram FZ‑LLC 签名及可执行文件版本 7.4.4.0 均核验通过。7.4.4 原图仍待用相同窗口尺寸、主题和 DPI 采集。 [Telegram Desktop 7.4.4 官方发布](https://github.com/telegramdesktop/tdesktop/releases/tag/v7.4.4)

桌面代理设置已在浅色及深色 150% 缩放下验证连接模式互斥、保存后立即在列表显示地址和删除入口，以及删除后恢复系统模式。代理配置仍只保存为设备偏好，实际代理连接待实现。

GIF integration regression note: one concurrent run failed to load Business Hours. A diagnostic run returned a Premium schedule and 555 time zones; the original runner then passed 105/105 serially. No cause was established and no timeout was changed. The failed and successful logs are retained under artifacts/gif-library-*.


## 会话置顶与归档的失败事务

置顶和归档按用户分别保存。修改时先持有会话偏好锁，再进入现有持久化保护；保存失败会在释放锁前恢复原集合，并返回已有结构化错误，允许重试。读取同样经过偏好锁；其他全量保存不能把失败操作的暂存值写入磁盘。重复提交相同状态不再触发写盘。

`scripts/validate_conversation_flag_transactions.py` 使用真实 TCP、JSON/SQLite 重载和受控写入失败，验证置顶、取消置顶、归档、取消归档、重试、账号隔离，以及并发读取和全量保存的隔离。它不代表置顶顺序、数量上限、跨设备事件或全部服务事务已完成；PostgreSQL 的本项运行验收仍需单独执行。

Earlier full desktop regression reproduced an intermittent Qt 6.11.3/Windows
WASAPI format-probe thread-pool exit wait in a minimal QApplication/QMediaDevices
program. For TASK-165, the current working tree and independent index candidate
both passed 130/130 full native-audio desktop/service scenarios after affected
light/dark frame inspection, with normal process exits. These passing runs do
not identify or fix that earlier intermittent Qt issue; retain its probe and
failed-run evidence and continue checking shutdown during later regressions.


通话结果写入会嵌套执行归档规则，因此通话历史事务必须先获取会话偏好锁，再获取账号设置锁和持久化保护。调用方可能已持有通话锁；随后按成员、投递、会话偏好、账号设置、持久化的顺序获取锁。不得在持有持久化锁后再等待置顶或归档操作占用的偏好锁。现有事务验证器通过真实外层通话历史保护、嵌套归档处理和并发置顶/归档，检查两个工作线程均完成，并保留旧顺序互锁的失败证据；这不表示整个服务的锁图已全面验收。


## 跨设备会话偏好

置顶、归档、静音通过本人专属的 `preferences_state`、独立版本和增量偏好游标同步；不会用一次置顶更新代替消息或已读同步。旧接口和载荷字段保留，失败或无变化的操作不推进版本。自动归档与触发它的消息一同保存或回滚，账号及相应会话清理包含偏好版本记录。SQLite/JSON 与 PostgreSQL codec 均维护新增记录，PostgreSQL 版本为 35；实际运行验收必须注明存储夹具，不能由源码推断已经通过。

共享 C++ 核心负责严格解码、归属、顺序与缓存，桌面负责当前窗口展示；非当前账号的更新进入其私有缓存。完整字段、旧提供方边界、消息游标隔离、并发锁顺序和验收命令见 [会话偏好契约](../development/conversation-preferences.md)。桌面菜单、归档、迟到回复和重启仍须分别验证，不能仅凭服务端成功认定整页 UI 已完成。

## Manual unread reminders

The account-private `unread_mark` is independent of actual unread messages and
read receipts. Python stores it in `conversation_unread_marks`, with the existing
private preference revision and missed-sync cursor. Read clearing, account
deletion, Saved Messages removal and channel deletion save or roll back the mark
with their owning state. PostgreSQL schema 36 adds the table; runtime acceptance
still requires an isolated PostgreSQL fixture.

The desktop projects canonical state into menu actions, marked-only dots, Unread
filters, Archive and aggregate badges. Preview and other unsupported adapters
leave the new operation disabled. The real Qt/Core/TCP/JSON/SQLite workflows and
their boundaries are described in [manual unread reminders](../development/manual-unread.md).
Targeted checks do not establish complete desktop/service/provider parity,
inactive OS notices/calls, native mobile clients or Wallet.

## Folder update publication isolation

Folder updates acquire the existing account-settings lock before the reentrant
persistence guard, and hold both from before staging through commit or rollback.
A competing whole-state save therefore cannot publish a folder revision that
the owning failed operation later restores in memory. Existing folder revisions,
no-op behavior, participant checks, private fanout and other account settings keep
their existing contracts; this is not a general service transaction migration.

`scripts/validate_chat_folders.py` covers real TCP privacy/conflicts/no-op and
JSON/SQLite reload. Its failed-publication regression uses an actual failed
nonblocking lock acquisition, two worker completions, an interrupted save,
unchanged memory/durable revisions and unrelated settings, followed by a durable
healthy retry. The original two-storage failures remain recorded separately.
No desktop presentation changed. Genuine custom-folder membership in the chat-list
menu, its remaining conditional actions and full-page parity still require their
own UI/Core/service acceptance; native mobile and Wallet remain later stages.

## Chat-list folder membership integration

The chat-list `Add to folder` action reuses the existing private revisioned folder
API and its guarded durable transaction. Shared Qt-free rules compute a copied
membership intent, while Python retains permission, limits and persistence.
Main/Archive use the owning account's canonical loaded folder metadata; request
failure/conflict and old replies do not silently overwrite accepted or foreign
state. The exact field/legacy/unknown-metadata and native acceptance boundaries
are recorded in [chat-folder membership](../development/chat-folders.md).

This node does not complete every conditional chat-list/header/profile menu or
whole service/provider parity. Native mobile shares the service in stage three;
Wallet remains stage four. External PostgreSQL and hosted CI need their own proof.

### Chat-list target mute and sound controls (TASK168, REQ-5)

Desktop row and header menus reuse one target-scoped projection over the existing
conversation-mute and private notification-rules/tone APIs. Python remains the
permission/revision/durable-data authority; `client_core` and public protocol
fields are unchanged. Preview retains its explicit local path; unsupported sound
adapters do not claim a local authenticated save. No new endpoint is introduced
for an existing feature. Native owned-account scenarios cover unselected targets,
real picker/tone buttons, cancel/save, refused durable mute/retry, independent
Archive, accepted legacy values and cold SQLite/service reload. Relevant real
notification/preferences/rollback regressions and current frames/overall are
required before this node is accepted. This does not establish completion of
other context menus, independent chat windows, full pages or all providers.

The explicit-peer mute controls above are a bounded node. Inherited category
defaults and notification-exception mute state still need coherent menu/list/
folder projection and unmute intent acceptance. Existing real JSON/SQLite TCP
evidence confirms that mute-update0 alone retains a disabled category, while the
existing notification-rule exception0 can override it. This is not evidence that
a new endpoint is required. Complete that existing-API/Core/service interaction
before accepting the entire mute feature or moving to final page layout.
The permanent action preserves its displayed intent when accepted state changes
between paint and click; its owned native timing fixture holds only the menu's
label refresh around an actual typed SDK/service preference update.


### Effective mute across explicit APIs and desktop surfaces

Existing conversation-mute and notification-rule fields express both inherited
and explicit peer mute intent. The notification-domain settlement helper saves
rule revisions, affected scalar preference versions and private durable data
atomically; failed/no-op writes stay quiet. The pure Qt-free Core policy projects
effective mute for active Main/Archive/header/list/folder/profile/settings views.
Accepted rules settle in the matching desktop account owner even when the source
dialog closes; view callbacks still validate their own provider/generation/actor.
Owned real TCP JSON/SQLite, portable SDK and native category-editor/reset paths
are the required evidence, followed by affected frames and overall regression.

Automatic archive-and-mute rule revision/events and inactive-account tray policy
remain separate source-audit follow-ups, not accepted by the explicit-API node.
Hosted CI, external notification delivery, PostgreSQL deployment, native mobile
and Wallet acceptance require their own evidence.


自动归档静音与消息、入群共用一次持久化，并同时推进账号私有通知规则版本。
旧声音编辑器会收到版本冲突，不再覆盖刚生效的自动静音。失败保存会在释放
既有锁前恢复账号规则、归档、静音和偏好版本；提交后发送既有私有规则事件。
发布失败只记录故障，不把已提交的消息或成员数据误回滚。实际 TCP、JSON/
SQLite 专项检查包括双设备隔离、自定义声音、陌生人首条消息、群/频道邀请、
联系人例外、重复消息、旧负值、版本边界、失败重试、并发策略读取及冷启动。
参见 `scripts/validate_automatic_notification_mute.py` 和通知规则开发契约。
这不表示所有归档条件、非当前账号托盘策略、整个桌面或服务端已完成验收。
Qt6.11.3/Windows 退出与后续邮件流程、PostgreSQL/设备/物理音频仍分别记录，
移动端是第三阶段，Wallet 是第四阶段。


私有事件分发只在存在通过来源设备、目标设备和重复会话过滤的接收会话后，
才计算该账号的未读快照；同账号多个接收设备继续复用一次当前结果。没有
接收会话时不再扫描消息。实际接收者的未读字段、成员撤销错误回退和私有
权限保持原有路径。通话删除的原1000条计数断言仍限制为2000次访问，不能
提高阈值掩盖多余工作；完整真实通话、共享/私有删除、SDK 和桌面联调仍需
验收。本项不是整个事件系统性能或全部桌面/服务端已完成的声明。

## Retained notification metadata and unread badges

`AccountSession` owns identity/scope/revision-guarded notification snapshots and
private rules pushes. Desktop tray/title/Archive counts reuse effective peer mute
policy for active and retained accounts, including cold recovery and local expiry.
See [notification rules](../development/notification-rules.md#retained-account-notification-policy)
for ownership, negative fixtures and acceptance boundaries. The actual account SDK
and retained desktop `badge-policy` scenario exercise this feature; physical shell
appearance and the remaining overall desktop/service/mobile/Wallet work stay open.


### TASK-186: Desktop Saved groups view ownership

The desktop `saved_messages/SavedGroupsController` consumes the committed owner-scoped group APIs through the portable backend. It owns list and selected partial history separately from ordinary ChatStore and never advances account synchronization cursors. Context, selection and refresh epochs guard asynchronous completion; one request is in flight per controller. Pagination detects revision changes and cursor loops and supports retry without mixing groups. Source744 Sublist bottom controls expose Open Chat or hidden-author explanation. The actual Qt6.11.3 desktop target and separate controller test compile successfully. Deterministic event-loop fixtures pass for delayed selection/account/provider changes, revision/cursor paging, retry, missing account, deletion, close and destruction. The compiled desktop controller also passes real TCP group/history verification against both JSON and SQLite Python services; the final current-code overall regression passes 130/130 native desktop workflows and its parent service assertions. This proves the controller boundary, not an implemented group page: actual native list/history binding, presentation, actions and full desktop/service acceptance remain mandatory next. Existing WASAPI shutdown and SQLite latency failures remain recorded as local failures.


### TASK-187: Native Saved groups read/navigation surfaces

Native Saved Info rows and selected group history consume the verified controller and real owner-scoped APIs. Existing dialog rows and message bubbles are reused; selected history has a private view-only Store and cannot advance ordinary account sync cursors. Main-window back/close, paging/retry and permission-projected source navigation are being integrated. The actual Qt6.11.3 working-tree app compiles. Real SQLite/light and JSON/dark native window workflows pass for five source-confirmed group cases, independently retained message IDs, real pagination past50, My Notes Open Chat, hidden-author explanation, source navigation, Esc/back, known public author labels, live theme round trip and session invalidation. Ordinary account sync cursors remain unchanged by grouped reads; full-page frames inspected. The final overall regression FAILS at approval-invite redemption: native RPC misses its 3-second deadline at3014ms while server dispatch completes at3392ms. The compound assertion mentions premature access, but requested.ok is false; this run does not establish an ACL grant. Remaining overall/parent assertions were not completed. Keep this local persistence/latency failure and earlier WASAPI shutdown failures unresolved; no timeout/audio/durability workaround.

This is a verified read/navigation milestone with partial overall acceptance. Saved-specific media/search/context/mutation/pinning/details, legacy-author direct-chat opening and retained older range during live refresh remain mandatory. The ordinary names descriptor currently includes participants/senders, not publicly linked forwarders; group metadata supplies some public labels, but missing forwarder names need authoritative projection and live updates. Record these service requirements rather than infer hidden authors or original chat authority. UI retry wiring has controller-level failure coverage; native read-failure/retry still needs explicit integration verification. Saved Info plus emoji-dock restoration and offline group continuity also need targeted replay before parity acceptance. Continue local failure repair and remaining desktop/service feature work, then native mobile stage3 and Wallet stage4.


### TASK-188: SQLite snapshot row write reduction

Original no-op saves rewrote every persisted table; the realistic owned UI database clone recorded348 changes per unchanged save. The SQLite path now compares actual persisted row multisets inside its existing BEGIN IMMEDIATE transaction and preserves equal rows. Matching primary keys update in place to preserve existing record order after reload; new rows retain the original insert statements/bindings and constraints. There is no persistent row memo, schema, PRAGMA, durability, lock order or RPC deadline change. Standalone SQL tests pass for no-op0 changes, a single setting1 change, named/positional/columnless bindings, duplicate/null multiplicities, original constraint errors, atomic injected failure/rollback, retry, external SQL reconciliation and a separate Python process reload. A realistic owned175-row database clone changes0/0 rows for two saves instead of348/348; its single setting changes1 row. An initial delete/reinsert prototype reordered user records after reload; the original strict auth rejection test caught it. Matching-key in-place updates fix that issue without changing the existing auth test, payload serializer or JSON/Postgres paths.

All28 service regression entry points,4 actual static C++ SDK integrations and4 native window workflows pass. The current-code overall passes130/130 desktop workflows and original parent assertions with native audio and original3-second RPC deadlines; sampled successful invite redemptions take2–34ms. API/SDK checks precede only a documented helper docstring correction with identical semantic AST; native and overall use the final source. Actual unchanged desktop and core source/binary identity are checked separately from the Python commit candidate, and the user preview remains untouched. Original latency/WASAPI failures remain recorded, not erased by a passing rerun; this verifies avoidable row-write reduction, not all physical I/O conditions. Reducing redundant writes does not itself establish a fix for all prior latency or WASAPI failures; full desktop/service and remaining Saved feature acceptance stay open.


### TASK-189: Public forward-author display names

The existing viewer-scoped conversation `user_display_names` map now includes publicly linked forward authors in visible, published, nondeleted messages, even when the author is neither a conversation participant nor its message sender. Successful public-name changes invalidate related conversations through the existing versioned descriptor/push path. Hidden-author text, private immediate Saved provenance and owner contact aliases do not supply public identities. No new wire field, SDK interface, original-chat access or client alias-precedence rule is introduced.

Actual TCP JSON and SQLite scenarios pass for ordinary and immediate-source Saved histories without legacy author-group fallback, public rename pushes, distinct private owner aliases, hidden-only Saved provenance, rejected-save rollback/no push, scheduled/deleted/locally hidden exclusions, foreign access and durable reload. The first old-code test fails on the missing author map; two subsequent new-test deletion request IDs were invalid and were corrected to the existing required32-hex contract. Original failures retained. All11 affected service entry points and4 compiled static C++ SDK integrations pass. Actual Qt6.11.3 SQLite/light and JSON/dark native Saved windows pass, with frames inspected for public forward labels and hidden-author controls; this does not establish complete page parity or native rename/alias-specific interaction coverage. The unchanged overall passes130/130 desktop workflows plus original parent assertions, native audio and original3-second RPC deadlines. The isolated staged Python candidate also passes the new real TCP JSON/SQLite regression, independently of the actual-working-tree runs. Current desktop/core source and compiled identities are checked separately and the user preview is preserved. Original latency/audio failures remain recorded, not erased by passing runs; full desktop/service acceptance remains open, as do Saved live older-range continuity, media/search/actions/details, other desktop pages and mobile3/Wallet4.


### TASK-190: Coherent Saved group loaded-range refresh

The desktop Saved controller now stages a fresh authoritative history prefix over bounded50-message pages when refreshing previously loaded history. Required depth accounts for prior loaded messages and the public group's count change. The previous coherent display remains until all required same-version pages complete; selected/account epochs cancel old work, cursor loops and mixed revisions are rejected/restarted, and unavailable group/session errors clear retained content. Staging remains independent of ordinary account Store and sync cursors.

The original compiled Qt fixture fails because the old controller drops loaded older history on refresh. Current controller fixtures pass100 old messages plus a new head, authoritative removal, failed-page retry, mid-refresh revision restart, staged cursor loops and context change, alongside the original selection/scope/paging/retry/destruction cases. A verification wrapper initially looked for success on stderr instead of stdout; that wrapper failure and the original passing binary output are retained, and corrected verification reruns the unchanged binary without rebuilding. The actual current Qt6.11.3 full application and controller build passes. Compiled controller fixtures and real TCP JSON/SQLite controller flows pass. Actual SQLite/light and JSON/dark windows receive a real second-session message while browsing older Saved history, retain all independently recorded old/new message IDs and the visible message anchor, and preserve ordinary cursors after their legitimate real push advance. Final original overall passes130/130 desktop workflows and parent service assertions, native audio and original3s RPC deadline. Isolated staged controller compilation/fixtures and full current working-tree app are verified separately; source/index/patch tree identity and untouched original preview are checked. No complete Saved/page parity or universal I/O/audio fix claim; earlier failures remain recorded. Broader desktop/service parity and remaining Saved media/search/actions/details, mobile3 and Wallet4 remain open.

The first actual native live-refresh run fails its unchanged10s wait despite a successful independent real send receipt. Ordinary message pushes update the loaded head without an authoritative conversation version, while Root watched only sync_version and peer metadata. The existing invalidation key now also observes loaded message count and final message ID for local/remote head changes. This preserves server version semantics and uses no new polling. Original v1 failure/receipt/log remain; the exact same native assertions must verify the repair. Live edit/reaction-only invalidation remains separate pending work.


### TASK-191: Contacts alphabet sections and source name keys

Contacts now uses source744 accent-folded name keys and alphabetical section labels, with29px nonselectable/no-ID header rows, regular13px text at16/7 and existing native colors. Online sorting hides all headers. One Qt-only helper rebuilds sections after contact/presence sorting, search and live directory refresh while retaining actual contact items and selected user IDs. Private aliases still come from the existing owner-scoped Python contact API; no protocol/service/static client_core changes or external reference checkout dependency are introduced. Source contact/section controller/style conditions and all695 accent mappings plus exact diacritic rules were checked before implementation.

The old actual native window fails the new unchanged alphabet-header assertion, and its real TCP fixture/log is retained. New widget interactions pass Unicode keys, section/header identity exclusion, search/empty filters, online/alpha transitions, hidden selected users, live alias rebuild, Select All and selected removal. An initial fixture incorrectly expected uppercase Cyrillic Ё to fold like lowercase ё. Compiled extracted fixed744 functions demonstrate the actual case-specific source behavior; the fixture expectation was corrected, with product helper unchanged. The compiled reference/product comparison passes262144 single/mixed strings covering codepoints0..0x1ffff; both failed and corrected fixture records remain. The actual current Qt6.11.3 full app and widget target compile. All6 actual native service workflows pass: normal, SQL save-failure/retry, close-pending, stale-context, remote owner rename/presence and remote read-error recovery, across light/dark windows. Header clicks do not select/open a user; filtering and online/alpha transitions preserve hidden user selections; real server batch requests contain only original real user IDs and SQLite reload preserves private owner data. Actual normal and live-rename header frames inspected. The final original overall passes130/130 desktop workflows and parent assertions with native audio and original deadlines. Separately compiled isolated staged widget/selection tests and current complete working-tree app are verified independently; only final two docs differ from the tested frozen source. The original preview remains unchanged. An owned offscreen widget preflight initially times out30s in the deployed Windows-only plugin directory. Same binary bytes pass0.26s in a clean directory; read-only owned thread stacks show Qt init_platform blocked in its plugin-error MessageBox. Explicit installed Qt6.11.3 plugin paths fix the fixture environment with identical product bytes and original30s limit. Both timeout diagnostics are retained; normal Windows packaging and product/source/audio/deadlines are unchanged. Earlier latency/WASAPI failures remain recorded; no universal fix or whole-page parity claim. This milestone does not complete Contacts Stories aggregation/rings/viewer, all Contacts/page layout, remaining Saved/desktop/service functionality, native mobile3 or Wallet4.

### TASK-192: Private Stories feed invalidation (service/core component)

The existing authorized paged active feed now has private `story_feed_changed` hints. Successful story publication/deletion, first read/like, contact subscription/audience and block/unblock mutations compare authoritative per-viewer membership/viewed projections. Only changed recipients receive their own user ID; no author/story/alias/media data is pushed. Read activity invalidates the reader's sessions without broadcasting analytics to other accounts. Read guards are released across mutations and fanout; existing durable transactions and access-state exclusion remain authoritative. No new read endpoint, schema or persistent client cache is introduced.

The optional Qt-free backend sequence preserves legacy implementations, and the real transport validates session, actor, push correlation and recipient before incrementing it. The shared wire enum appends value60 while preserving58/59. Actual TCP JSON/SQLite privacy, read/like, contact and two-direction block changes, no-op/error suppression, explicit failed-save rollback and durable reload pass. The actual Qt-disabled static SDK passes parser boundaries and real TCP publication/read/delete/account-rebind integration. The complete current Qt6.11.3 desktop app compiles; light/dark native profile Story mutation/refresh flows pass. Eight affected existing API/core entry points pass, including legacy contact invalidation and a real Python process restart. The unchanged overall passes130/130 desktop workflows and parent assertions, native audio and original deadlines. Only the two new test inputs changed after those app/native/API runs; every product source hash remains identical. The SDK fixture originally supplied Base64 text to the established raw-byte API; its rejection is retained, and only the fixture input is corrected to an owned raw PNG file. A separately compiled isolated staged static SDK and real TCP JSON/SQLite candidate check are verified independently from the actual working-tree app. No complete Contacts Stories UI or whole-page acceptance is claimed. Initial new-test mistakes (state_file argument, duplicate block response, alias edit method) are retained as fixture failures. Contacts Stories rings/viewer binding immediately follows this component; complete desktop/service parity, mobile3 and Wallet4 remain open. The original user preview and earlier audio/latency failures are preserved.


### TASK-193: Native Contacts Stories feed and avatar binding

Contacts now consumes the authorized active feed through a desktop-only asynchronous paged controller. It stages complete pages under a stable SDK hint sequence, rejects duplicate/cyclic pages, retries failed reads, discards late account/generation results and removes expired badges locally. Existing theme gradient/read colors and source744 segment widths/order/50-segment cap drive the avatar outline. Avatar press/release routes to the existing real photo/video loader and NativeStoriesPhotoViewer; text/keyboard chat and selection retain priority. Contact list recreation reapplies the latest state without fabricating Story data.

Source inspection also proves the reused viewer hardcoded My Story for all authors. An optional owner-name setter and existing author avatar now bind the actual contact identity while preserving the default own-story behavior. The actual current Qt6.11.3 full application and controller fixtures pass. All6 actual native service workflows pass: light/dark52-row paged Contacts feed, independent publication/read/delete, private alias/viewer identity and list recreation, selected-audience exclusion, block revoke/restore, canceled avatar gestures, selection priority and text-to-chat, plus prior selection/stale-context and profile refresh/media paths. The dark feed scenario retries a declared older-page failure; SQLite reload verifies remaining author rows, exact read states, private alias and restored block state. Actual ring/read/selection and foreign/private-alias viewer frames inspected. Extracted fixed744 factory/paint bodies match13280 component images across counts1..80, read/unread combinations, two palettes and DPR1/2; dependency types/constants/finite-positive rounding are supplied adapters, not a complete upstream build. The final original overall passes130/130 and parent assertions with native audio and original deadlines. A separately compiled isolated staged Qt controller/fixture and complete actual working-tree app are verified independently, with final docs-only delta and user preview preserved. Initial native fixtures stopped at child creation before queued Qt show (correct image/ID, visible=false); the same original8s guard now waits for all unchanged visible/image/ID assertions. A later new collector omitted the existing PNG story_photo_request path; it now records photo and media paths and verifies all3 actual actor reads. Original failed runs remain recorded, no product workaround/deadline relaxation. Visual review also found the embedded viewer's480px minimum clipped the real reply button in a narrow host. An explicit embedded layout respects the actual viewport, centers media and contains header/control geometry while retaining the original standalone API; compiled extracted old/current implementations match480 default-layout size/notch cases. The embedded call uses the current account name for own-avatar initials, separate from the My Story label. Native geometry asserts the reply action and media/header/controls are fully visible. This is a verified feed/first-media component, not full owner-sequence or full-page acceptance. This binds the first unread media; full owner sequence/navigation and remaining Story features are not accepted by this component. Complete Contacts/full-page and desktop/service, Saved actions/media/search/edit-only updates, mobile3 and Wallet4 remain open; the original preview remains untouched.


### TASK-194: Story read boundaries and portable source ordering

Source744 data_stories.cpp178 opens the earliest unread story using readTill, falling back to the oldest when all are read. The existing single-media loader and per-story viewed flags do not establish full owner playback acceptance. Server data now separates actual viewed records from durable read boundaries and a publication high-water that survives deletion. Additive read/publication_order DTO fields preserve viewed semantics, UUIDs and existing opaque cursors. JSON/SQLite/PostgreSQL mappings include normalized source/boundary rows, legacy migration, rollback and account cleanup. PostgreSQL schema37 mapping/SQL shape is fixture-only; a configured owned real database remains an external acceptance gate.

The optional media-free read acknowledgement has explicit record_view behavior. Legacy media/like operations share the atomic boundary/view path; private hints follow read state and account deletion removes author memberships. New Qt-free client_core Story rules select canonical source order, earliest unread and oldest fallback, with compatible metadata fallback. Contacts consumes these shared rules and real secondary-device read-only updates without inventing view counts. The Qt-disabled static core and portable ordering unit pass. Eight actual SDK modes verify real receipts, legacy metadata, malformed read/order values and committed-but-invalid response reconciliation. Twelve affected service/core entry points pass, including actual TCP JSON/SQLite permissions, cursor-only read without media or fake views, monotonic order after all retained items are deleted, legacy migration, failed-write and concurrent snapshot isolation, author/account cleanup and durable reload. The actual complete Qt6.11.3 desktop application and controller fixture pass; six actual native workflows cover source-earliest unread, oldest all-read fallback, secondary-device cursor-only updates, independent publication/deletion, alias recreation, private audience/block changes and existing profile/selection paths. Four legacy media reads create exactly three unique views, while the independent last-item cursor leaves all52 stories read and the publication high-water53 after reload. The unchanged original overall passes130/130 with parent assertions, native audio and original deadlines. A separately checked-out candidate compiles its own static Qt-free core and runs the new actual service/SDK suite independently of the complete working-tree app. The initial new fixture passed its business checks but failed Windows cleanup because sqlite3 connection context management does not close the connection; explicit closing fixes only the owned fixture resource. The original cleanup failure and pre-change real read-boundary failure remain recorded. Source/index/replayed candidate equality, final docs-only delta and untouched user preview are checked. The new receipt's full desktop playback consumer, source200ms playback timing, chronological multi-story navigation and actions are immediate TASK-195 work; the existing media loader still uses its legacy view path. Complete desktop/service/full-page acceptance and remaining Saved/other feature work stay open, followed by mobile3 and Wallet4. Original failures, audio/deadlines and user preview remain preserved.


### TASK-195: Real owner Story playback and current-item actions

The existing native viewer now has a scoped desktop playback adapter over the existing authorized Contacts owner snapshot. It retains canonical shared ordering, loads current/adjacent media without viewed side effects, limits media concurrency/cache and uses the optional media-free receipt for source200ms playback or forward skip without fake views. Source/permission/expiry updates reuse the same popup and preserve unchanged media. Like, reply, profile/delete and Viewers bind the current item; reply drafts/nonces and late response guards are per story. Singleton profile/archive and unsupported receipt adapters remain explicit.

The complete actual Qt6.11.3 working-tree app and scoped controller fixture pass. Eight actual native SDK/TCP/SQLite workflows pass: image and real MP4 owner-sequence playback, media failure/retry, prefetch without views, forward skip read without fake analytics, committed-but-malformed receipt reconciliation, source200ms playback acknowledgement, current-ID Like/reply, delayed second-item reply preserving third-item draft, remote current deletion and permission revoke/restore, plus previous light/dark Contacts, selection and profile paths. Actual durable reload verifies one remaining actual view, skipped item without views, correct liked item and exactly one reply to the second item. The original overall passes130/130 and parent assertions with native audio and unchanged deadlines. An isolated candidate independently compiles adapter/viewer/native-workflow objects; Root linking and actual runtime acceptance are separately verified in the full working-tree app, not claimed as an isolated complete application. Static Core, protocol and service sources are identical to verified9d3ea1b. The original image case passed, but the first real-video run exposed disabled reply controls after decoded readiness while paused. The adapter now publishes readiness transitions; the unchanged8s native guard requires the actual ready empty enabled editor. Original failure evidence remains. Receipt errors/retries are per item and authoritative convergence clears stale retry state, verified with a deliberately malformed committed cursor reply. A later prior-Contacts check paused because the owned native window lost actual Windows activation (visible, paused=false, running=false, app inactive, position62ms). The original diagnostic/failure is retained. The harness now requests ordinary Qt window activation and observes real active-window/application state before the unchanged playback wait; no forced Windows Qt active state, inactive bypass or deadline change. Actual narrow embedded MP4 frames still elide header text beside playback controls; full-screen presentation remains a layout acceptance item, not claimed completed by playback integration. Production caption overlay binding also remains in the later Profile/Story functional audit: media metadata carries caption text, but the current Root sheet does not attach the existing caption overlay. The first original overall run stopped at an old object-existence loading guard; the exact photo pixel assertion is retained and the same8s guard now awaits actual media/ready controls. Video additionally must decode and advance its position. The native viewer pauses behind actual modal layers and retains own current-item like totals; the original Viewers flow asserts background playback is paused. Original failed overall and frames remain recorded. Source/index/replay, final docs-only delta and untouched preview are checked. This is not full-screen page parity, sibling-author navigation, all entry-point sequences or complete Story/desktop/service acceptance. Remaining features continue after this component, then mobile3 and Wallet4; physical PostgreSQL remains an external gate.


### TASK-196: Conversation-bound call service and portable Core

Fixed744 Calls lists active group/channel peers and separates row chat navigation from right-action Join. The actual group header remains preview-only and standalone conference records previously had no chat binding. Existing conference/session/media code is reused with optional durable conversation_id and start_key_hash; chat membership authorizes viewing/joining, current owner/admin role authorizes start/end. Original-key replay returns the original resource even after it ends; an unrelated active call conflicts, and exact call IDs/revisions protect replacement calls. No public invitation token is group authority. Atomic create/end/channel-delete/empty-group cleanup, current every-datagram group membership, private recipient-only lifecycle hints and optional static Qt-free SDK controls/list/counter are added.

Actual JSON/SQLite TCP and encrypted UDP authority, failed-save rollback, concurrent snapshot isolation, original-key terminal/replacement replay, role/title/member changes, session ownership, private hints, channel/empty-group/account cleanup, pagination and cold reload pass. All15 affected existing service regressions pass, including standalone conference links/invitations/media, group/channel/account permissions and SQLite snapshot writes. The actual static Qt-free SDK passes eight happy/malformed modes and private-event checks; committed malformed responses reconcile without forged local ownership. The complete actual Qt6.11.3 desktop build, three existing native Calls light/dark/history/picker workflows pass. Original overall reaches desktop ui workflow smoke ok but fails its unchanged300s exit deadline: owned240s stacks show Qt WASAPI probe thread-pool destruction waiting for Windows AudioSES IsFormatSupported COM/RPC. Original failed overall/frames/stacks remain; no130/130 or parent assertion pass is claimed. No audio disable, force exit, SDK patch or weakened deadline. An independently checked-out commit candidate builds its full static Core and runs its own actual service/SDK suite; actual working-tree desktop validation is separate. The initial extended fixture expected the wrong unblock acknowledgement; only the test was corrected to existing block_user_ack. Original fixture failure remains. Ruff then found owned test import ordering, nested contexts and loop closures. After frozen overall termination, per-mode fixture setup was extracted, contexts combined and imports sorted; final SDK and isolated candidate suites rerun and new Python module/script Ruff pass. Desktop/Core sources remain identical to the tested desktop build; final fixture-only and docs deltas, index/replayed candidate and preserved preview are explicitly checked. The new service import block was also formatted; its AST is identical to testedv1 and the final real service/SDK suite is rerun. Desktop/Core source and Python behavior remain unchanged. This is a foundation, not active-call UI acceptance: TASK197 immediately must bind production Calls active rows, group/channel header Start/Join, current admin/media window and real native workflows. Source-scale participant/broadcast behavior, granular permissions/service messages and complete pages remain explicit work; existing16-person mesh is not presented as source-scale broadcasting. Remaining Story caption/full-screen/other-entry/sibling, Saved/settings/chat/profile/auth/system, mobile3 then Wallet4 remain open. Physical PostgreSQL and external device/credential acceptance are separate.


### TASK-197: Production conversation-call desktop integration

The production Calls page now consumes authorized active group/channel calls through an account-scoped desktop controller, complete staged pagination and the private Core change sequence. Row navigation opens the chat; the separate right action joins. Group/channel headers consume typed current capabilities, retain an original creation key across uncertain starts and reuse existing replacement/owned-membership/media windows. Bound windows use current administrator capability, exact conversation/call/revision End and close after membership revocation; standalone invitation entry is hidden for member-authorized calls. Existing standalone calls retain their interfaces.

The complete actual Qt6.11.3 desktop, contact fixture and native media executable build. Actual native light/dark production Calls workflows pass chat navigation without joining, separate Join, current admin demotion/promotion, live title, member removal/restore, remote End, production group/channel Start/Join/End, committed lost-start-reply recovery with the same creation key, exact owned membership and account invalidation/restoration, plus durable terminal reload. An initial single malformed selected capability response converged via another pending hint; the controlled1-second capability-failure window instead reproduces a hidden channel Start button in the original8s guard. A scoped1500ms single-shot retry now recovers transient reads without retrying permanent access/session/unsupported failures; both final themes pass this counterexample. Call replacement reservations persist through queued GUI adoption. Initial activity screenshots captured before layout; actual full visible-region guards now confirm the Join action is physically reachable before capture. Actual light-theme call title/roster white-on-white was an inherited child-widget background defect; transparent heading/rows fix it, and actual title foreground-contrast checks pass. Frames inspected. Existing Calls history/picker and actual native encrypted three-peer PCM/video/settings/mute/push-to-talk/session/media regression pass. The ignoredv2 helper incorrectly changed an unchanged Core fixture path tov2; its FileNotFound failure remains, only that path corrected and media rerun passes. An initial ignored build-report reader also hit an incomplete JSON write before any native case; only the orchestration reader was corrected, original failure retained. Final test-only additions verify51 real active calls: a malformed second page exposes Retry without publishing a partial50-call snapshot, full retry and last-row scrolling succeed, all51 active resources survive reload. The actual final app reruns this paging case and production light workflow; all product/Core/service sources are byte-identical tov2. Independent final candidate controller/section/window/native-workflow object compilation passes, separate from complete working-tree Root linking/runtime; no isolated full-app claim. New Python script Ruff, source/index/replay, final docs-only delta and untouched preview checks pass. Original overallv2 reaches smoke completion but FAILED unchanged300s shutdown; owned240s stacks again show Qt WASAPI thread-pool destruction waiting on Windows AudioSES IsFormatSupported COM/RPC. Original failure/frames/stacks remain, parent assertions did not run, no130/130 or exit fix claimed. Native audio and original deadlines remain. Backend/protocol/static Core stay at verifiedfcaa5f9. This is not full-page or source-scale broadcasting acceptance. Remaining desktop/service features and consolidated layout, then mobile3 and Wallet4 continue; physical PG and hardware are separate.

This component is not whole Calls page parity: active rows currently use a separate bounded scroll area and generic group/channel status; source privacy labels, consolidated scrolling, native error/retry padding/style and whole-page layout still need acceptance. Source-scale broadcasting/capacity, granular admin rights and service messages remain functionality work. Continue fixed menu breadth with D07 Saved media/actions/search/details and corresponding real service workflows, keeping these D06 items and the local WASAPI shutdown failure open.


### TASK-198: Saved sublist selection, Copy and durable deletion

The existing isolated Saved history widget exposes a readonly message source and accepts the existing native selection header. Root wires subset-specific selection/Copy/context menu and supplies an optional scoped deletion source to the existing native delete confirmation/typed batch API. Current loaded subset IDs and selection are checked before initial confirmation; immutable retries keep the original IDs after committed pushes remove rows. Account/group/lifetime guards and scoped completion preserve a newer selection. No grouped history enters normal Store or its sync cursors, and existing ordinary/download deletion callers keep their defaults. Existing Python durable permissions, batch receipts and static Core are reused unchanged.

Fixed744 inline Saved sublist supports multi-selection/Delete/Forward, while its listSearch callback is empty; no missing inline-search feature is invented. This component covers selection/Copy/Delete only. The old actual compiled app completes Saved read/navigation but never exercises the new action fixture's durable failure/dropped acknowledgement, confirming absence of the action chain; failure retained. Complete actual Qt6.11.3 app/controller fixture and independent isolated widget/native-workflow object compilation pass; complete Root linking/runtime is separate working-tree evidence, no isolated full-app claim. Actual SQLite/light and JSON/dark native cases pass older rows outside a declared supported ordinary50-row history window, real viewport context selection, Copy/Cancel, failed-save rollback, committed physically dropped reply, same Core request key across three attempts, authoritative error reconciliation before retry, newer selection retention, wrong-group retry and stale-confirmation rejection, own forwarded-copy deletion with original-chat rows unchanged, other-device older-row deletion push refresh and durable reload. Initiating sessions receive no own deletion push, so uncertain outcomes explicitly refresh the current group without changing its immutable retry target/key. Remote deletion hints also refresh open Saved groups; no partial history enters normal Store or advances its cursors. Light/dark selection/error frames inspected. Original controller privacy/error tests and actual ordinary-delete/Calls-history regressions pass. Actual JSON/SQLite deletion atomicity/permissions/rollback/concurrency/restart and nine SDK reply/retry modes, edit/delete10 cases and Saved source/history/group regressions pass. Server, protocol and static Qt-free Core sources remain byte-identical to HEAD and their service verification. Initial fixture-only failures exposed an unsupported normal-history assumption (default bootstrap is unbounded), additive selection API misuse and wrong context-event receiver; corrected using actual supported50-row limits, explicit selection replacement and viewport delivery, with strict assertions retained. Subsequent real product failures showed missing older-row push refresh and missing originator uncertain-response reconciliation; both are fixed and original failures retained. Original overall with native audio and unchanged3s/300s deadlines passes; earlier shutdown failures remain recorded. Ruff, index/replay, product candidate identity, final docs-only delta and preserved user preview checks pass. Forward/media/viewer/reactions/edit/pin/details/empty-group lifecycle and consolidated page acceptance continue; D06 residuals, other desktop/service features, mobile3 and Wallet4 remain open.


### TASK-199: Saved older-source forwarding

Saved sublist Forward and Forward Selected use the existing native recipient chooser/composer/options pipeline. A bounded immutable source snapshot travels through account-scoped ephemeral composer drafts; live normal rows take precedence and no partial Saved history enters ordinary Store or its synchronization cursors. Actual Saved copy IDs are submitted to the existing Python service, which remains responsible for current visibility, delivery permissions and persistence. Cancel/completion clear the captured source with the corresponding draft; ordinary forwarding keeps its default inputs.

Complete actual Qt6.11.3 app/controller fixture and independently archived widget/native-workflow object compilation pass. Actual SQLite/light and JSON/dark native workflows pass older two-message selection outside declared supported50-row ordinary history, Forward chooser Cancel, visible recipient preview, full options preview, Change Recipient to Saved and back, source/recipient draft restoration, actual comment-plus-two-copy delivery, newer input preservation, remote deletion of a staged older source with server rejection and retained failed draft, wrong-group and stale-account chooser rejection, original-chat row isolation and durable reload. Actual native light/dark recipient/options frames inspected. Existing Saved Copy/Delete failed-save/lost-reply/remote/source-scope regression, ordinary deletion and Calls-history workflows pass against this actual binary. Real JSON/SQLite forward privacy, hidden provenance, public author names/private aliases, rename pushes, reforwarding, rollback/restart regressions pass; backend/protocol/static Core sources stay byte-identical to HEAD. Initial native test compilation omitted desktop_widgets.h/ComposerField, then incorrectly called load_older_history instead of the existing load_older method. Independent candidate failures retained; actualv1 build was deliberately canceled only at the verified owned compiler after the known candidate failure, actualv2 failed the same test method, no runtime claim. Corrected test includes/method and guarded dialog pointers; finalv3 full app and native runtime pass. No product-source changes betweenv2/v3. Independent candidate proves object compilation; actual complete Root linking/runtime is separate working-tree evidence, no isolated full-app claim. Original overall130 scenarios and service parent assertions pass with native audio and unchanged3s/300s deadlines; historical intermittent WASAPI shutdown failures remain recorded, no universal fix claimed. Ruff, source/index/replay, candidate product identity, final docs-only delta and preserved user preview checks pass. Sender/caption removal and silent/scheduled forward options remain explicitly unsupported in the existing backend and require subsequent coherent service/Core work. Remaining Saved media/actions/empty-group/full-page work, D06 residuals and other desktop/service features, mobile3 and Wallet4 remain open.


### TASK-200: Durable sender and caption forwarding options

The visible Hide Sender Name and Hide Caption intent now has portable drop_author/drop_media_captions flags and an optional provider method. The real project Core binds each forward to a cached operation key and validates its nonce/source/target/actor/options/replay acknowledgement before accepting it. Python reuses existing MessageSendReceipt storage and atomic delivery rollback; replay reads only an authorized existing target copy and suppresses duplicate fanout. Legacy no-key requests and preview-provider defaults remain compatible. Public attribution is stripped on request; caption removal retains attachment data and clears caption formatting. Native options preview retains contact/document/formatting metadata and public hidden-author names until removal is selected.

Complete actual final Qt6.11.3 desktop/controller fixture and independently archived native/widget/transport/SDK object compilation pass; complete actual Root linking/runtime and static Core link are separate working-tree evidence, no isolated full-app claim. Actual SQLite/light and JSON/dark native older Saved baseline and sender/caption options pass real toggles/previews, dropped committed reply with retained draft, same-key recovery without duplicate copy, successful intentional repeat with a new key/copy, caption-free delivery retaining the exact attachment and source caption, scoped drafts and durable reload. Firstv1 native option cases also passed; additional actual counterexamples exposed legitimate edited-target replay rejected by Core and own-Saved recipient selection leaving grouped history over its composer. Original failures retained. Final Core binds the same receipt/current authorized copy on replay, while fresh caption-removal content validation and all nonce/actor/source/target/options/replay checks remain. Final13 static SDK cases include an actual other-session edit before recovery, along with original malformed/lost-ACK guards; all pass. Selecting a recipient exits the isolated group; final native self-target composer visibility/Cancel/source-draft cases pass. Actual light/dark option/recipient/uncertain-state frames inspected. Final Saved deletion rollback/physical lost-ACK/remote/source-scope regression and ordinary deletion/Calls history pass. Real JSON/SQLite forward receipt/copy rollback/concurrent single fanout, formatted caption keep/drop, existing-copy editing, source and target revocation, private grouping/public projection and restart pass; Qt disabled/static client_core/noQt DLL boundary passes. Existing24 text-receipt cases,17 text SDK cases, deletion API/SDK, Saved groups and forward privacy/public-author regressions passed on the identical service and identical non-forward Core functions; final Core change is confined to forward replay. Final preflight reruns all13 forward SDK cases and privacy/author tests. Original overall FAILED unchanged300s shutdown after smoke completion; owned240s stacks again show Qt WASAPI pool destruction waiting Windows AudioSES IsFormatSupported COM/RPC. Parents did not run; no130 claim. Original failure/frames/audio/deadlines remain open. Ruff for the changed validation scripts/message_sends, source/index/replay, candidate identity/final docs-only delta and untouched preview checks pass. Existing broad service modules retain historical lint findings; no whole-repository lint-clean claim. Silent/scheduled forwards, uncertainty of an ordinary separately sent forward comment, other Saved media/viewer/reaction/edit/pin/details/empty-group/full-page work, D06 residuals and remaining desktop/service features, mobile3 and Wallet4 continue. Existing comment submission uses the old non-keyed send path; audit/reuse current keyed text/outbox infrastructure next instead of claiming its unknown-outcome retry accepted.


### TASK-201: Forward comment recovery through protected text outbox

Forward comments now use the existing project PendingTextSend/protected-cache/send_text_once path. Scoped shared composer state retains original text/format/request/target across snapshots and uncertain replies; the worker receives immutable Core intent. A primary-owner weak status observer accepts actual typed Retry results. Removed unconfirmed outbox rows block stale resend, and changing recipient detaches the old target's pending comment. Active/retained account settlement reuses the existing text path. Preview providers retain their defaults; Core and Python public interfaces/data remain unchanged.

The actual pre-change native TCP/SQLite counterexample committed an unkeyed comment, physically lost its reply and failed the forward workflow; original evidence retained. Complete actual Qt6.11.3 desktop and controller fixture build, independently archived native/widget objects, SQLite/light and JSON/dark actual native formatted-comment save rollback, lost committed ACK, immutable original key/text/format, newer-input preservation, real outbox Retry confirmation and Remove cancellation pass. Each real service records six bound requests across three intents, exactly two durable comments and four copies, no canceled/newer-input delivery, unchanged source originals and durable server reload. The direct Saved harness explicitly disables cache: its parent UI recovery proof is in-memory. Separate existing protected text-outbox light/dark ordinary/scheduled/offline/cache-save-failure and process/cache recovery checks pass; these do not establish persisted parent-forward or batch restart recovery. Existing forward-option and Saved deletion, ordinary deletion, Calls history, actual account switch/recovery and old-send/newer-draft regressions pass against the exact same executable. Account cases are existing retained-runtime checks, not dedicated parent-forward restart acceptance. Actual light/dark uncertain/outbox frames inspected. Original overall130 scenarios and service parent assertions pass with required native audio and unchanged RPC3s/app300s deadlines. Historical intermittent WASAPI/AudioSES shutdown failures, including TASK200, remain retained; this pass does not establish a universal shutdown repair. Core/server/transport/chat/shared tracked sources remain byte-identical to TASK200; no new protocol, Qt dependency or durable store. Ruff, exact frozen-source/candidate/index/patch replay and untouched user-preview checks pass. Persisted parent-forward/batch restart, silent/scheduled forwarding, other Saved media/actions/full-page, remaining desktop/service, mobile3 and Wallet4 remain open. Continue fixed744 source audit of remaining Saved media functionality before declaring further differences.


### TASK-202: Saved media through existing viewer and downloads

Fixed Telegram Desktop7.4.4 inline Saved delegate opens photos/documents with actual Saved message context. Our separate Saved bubble model lacked attachment handlers and thumbnail loading; ordinary viewer only searched normal account history. Reuse the existing preview loader, automatic download limits and native viewer/download registry with a bounded immutable MessageSourceSnapshot, exact current group/account/item/attachment checks and existing Saved Forward/Delete. Show in Chat returns to the loaded group; saved filenames remain available when ordinary history does not contain the older message. Ordinary media defaults and Core/service contracts remain unchanged.

Actual pre-change complete-app TCP/SQLite native evidence confirmed valid older photo had no native photo hit region; source separately confirmed unwired Saved attachment receivers and ordinary-only viewer/thumbnail ownership. Initial fixture metadata lookup was corrected before this reproduction; original fixture failure remains retained. First final build/native inspection actually decoded both photos/video and passed copy/save/gallery, then the test's press-only right-button injection failed to open a release-driven existing menu. The native driver now clicks the actual More button without changing menu assertions or deadlines. A separate launcher typo and combined-log naming mistake are recorded in saved-media-launch-failure-v1.json; actual per-run native failure/frame directories remain separate. Final independently archived native/widget object compilation and complete actual Qt6.11.3 desktop/controller fixture pass; isolated Root/full-app runtime is not claimed. Final actual SQLite/light and JSON/dark native older photos absent ordinary50-row history, automatic thumbnails, decoded gallery/photos/video, copied exact image, saved original bytes, decoded-video thumbnail feedback, scoped Show in Chat, actual More/Forward/recipient composer/send and one durable photo copy, native Saved Delete confirmation/durable own-copy deletion, group retirement closing viewer, correct older document filename/exact bytes and read-only cursor isolation pass. Real service reload preserves forward and deletion, and original other-chat rows remain unchanged. Inspected actual light/dark photo/video frames. Existing actual Saved protected comments/options/delete, ordinary deletion and Calls history regressions pass against exactly the final executable. Core/backend/transport/chat/server/shared and media fixture bytes remain identical to TASK201; existing durable attachment/forward/deletion authority is reused, no new API/store/Qt dependency. Original overall130 scenarios and service parent assertions pass with native audio and unchanged RPC3s/app300s deadlines. Historical intermittent WASAPI shutdown failures remain recorded; no universal fix claimed. Ruff scoped script, exact frozen-source/candidate/index/patch replay/final docs-only delta and unchanged user preview checks pass. Viewer metadata is bounded to100 currently loaded nearby media; complete gallery continuation beyond that window remains open. Download cancel hookup and Draw source checks are source-level reuse, not dedicated new Saved cancellation/editor workflow acceptance. Inline voice/GIF/sticker, poll/contact/checklist and other message actions still need fixed744 audit and actual acceptance; no full Saved media/UI claim. Parent-forward persistence/silent/scheduled forwarding, D06/remaining desktop/service, mobile3 and Wallet4 remain open.


### TASK-203: Durable checklist forwarding and Saved interaction

Actual TCP JSON/SQLite forwarding persisted valid poll/checklist messages as plain text. Fixed744 MediaTodoList clones under the new message FullMsgId through duplicateTodoList, copying title/items; history_item target restrictions exclude todo broadcasts/monoforums. Checklist copies now deep-copy existing tasks, completions and collaboration flags under an independent revision1, reject channel targets, and reuse existing atomic forward receipts and current authorized replay. Actual forward response/fanout carries the existing typed checklist descriptor. Portable SDK retains its pending key when a present checklist has malformed tasks/flags/completion types instead of accepting an acknowledged text downgrade. Missing/null optional descriptors retain plain legacy-message compatibility, not an assertion about the expected source kind.

Original actual TCP JSON/SQLite source-confirmed structured-forward loss is retained in structured-forward-before-v2. Independent archived native/widget/transport/SDK objects and complete actual final Qt6.11.3 desktop/controller fixture pass; no isolated Root/full-app runtime claim. Qt-disabled client_core remains StaticLibrary and actual forward SDK has no Qt DLL dependency. Real JSON/SQLite checklist completion/flags/stable task IDs/new copy revision1, independent source/copy edits, current edited replay, failed-save message/receipt rollback, target channel/access denial, two-session same-key one-copy/one-fanout and reload pass. All19 actual static forward SDK modes pass: 13 original guards plus structured checklist intentional repeats, duplicate-task/flag/completion corruption, legitimate other-session edited target replay and physically lost committed ACK with original3s deadline. Existing forward privacy/author names, checklist API/revisions/collaboration/scheduling/restart,12 poll and typed media permission/rollback/restart regressions pass. First actual native older Saved checklist UI already passed load/mark/add/failed-save/retirement/recipient-copy and ordinary editing, then a Python comparison incorrectly equated wire DTO defaults with omitted raw completion fields. Original failure/logs/frames/read-only stored source proof retained. Final fixture snapshots original raw persisted checklist before target operations and preserves strict before/after equality; no assertion was removed. Only that fixture script differs from the frozen service/SDK source set; all product/SDK/service sources are byte-identical. Final actual SQLite/light and JSON/dark native runs pass older source absent ordinary50 rows, actual task loading/completions, declared save rollback/retry, mark/add/isolated bubble refresh without ordinary rows/cursor merge, retired group rejecting controls, real recipient Forward/composer/send and editing the independent new recipient checklist, unchanged original, exact3 scoped mutation attempts and durable reload of all three lists. Actual light/dark initial/error/updated/recipient frames inspected. The existing task dialog is reused: inline checklist/card and full-page visual parity are not accepted by this flow proof. Direct Saved harness cache remains disabled; no parent-forward process recovery claim. Final actual Saved media/photo/video/actions, protected comments, name/caption options, Saved deletion faults, ordinary delete and Calls history pass against the exact same app. Original overall130 scenarios and service parent assertions pass with native audio and unchanged RPC3s/app300s deadlines. Historical intermittent WASAPI shutdown failures remain recorded; no universal fix claimed. Scoped Ruff and exact frozen-source/candidate/index/patch replay/docs-only final delta/preview checks pass; legacy broad Chat module lint is not claimed clean. Public wire/schema/enums/Qt boundary unchanged, non-forward Core functions byte-identical. Shared poll identity/votes/privacy/closing/persistence remains a separately confirmed required next feature; checklist independence is not a poll fix. Saved contact/audio/other interactions, media continuation/dedicated Draw/cancel, parent-forward journal/silent/scheduled forwarding, D06/remaining desktop/service and full-page, mobile3/Wallet4 remain open.

### TASK-204: canonical poll storage foundation (component verified)

Poll records now own private durable poll identity, creator and data. Active messages
retain an in-memory legacy poll view and persist a reference. JSON, SQLite and
PostgreSQL mappings are additive; legacy embedded records migrate before serving
resumed sessions. This is a storage upgrade: older server binaries cannot read the
normalized reference-only format. Existing client wire descriptors are unchanged.
Snapshot guards serialize poll mutations and account deletion with persistence;
failed writes restore new bindings and retain records pending successful pruning.

This foundation does not accept poll forwarding, cross-copy updates, canonical
creator permissions, Saved poll controls or full-page parity. Those remain open.
Dedicated live PostgreSQL verification depends on an isolated test database.


Independent archived commit candidate and actual working tree each pass real JSON/SQLite poll requests, normalized storage, new-create/vote writer failures, concurrent unrelated snapshot isolation, durable reload, fixture shared-reference identity/pruning and legacy JSON/pre-table SQLite migration. Missing canonical data and duplicate records fail closed. Existing12 poll, public voters,10 account lifecycle, checklist, typed media, forward privacy/author tests pass. Additional real account deletion/export checks preserve private identity, staged rollback and durable creator tombstone; retained second reference is explicitly a storage fixture. SQLite triggers observe zero writes on unchanged save and one canonical row change per vote. Full actual Qt6.11.3 desktop build, unchanged static SDK19, Saved checklist native light/dark and original overall130 plus service parent assertions pass with native audio/RPC3s/app300s unchanged. PowerShell redirected overall launcher returned1 while its Python workflow result.json is0 and all130/parent assertions completed; retain both wrapper status and original full output, no wrapper-success claim. Initial validator passed data assertions but left its own SQLite reader open at temporary cleanup; explicit closing fixes the fixture without weakening assertions. Final sources stay frozen throughout checks; only this evidence/docs delta follows. Existing user preview preserved. PostgreSQL schema38 mapping is source-reviewed only: isolated test DSN absent, no shared/default database mutated. No C++/wire fields changed, no client or Saved full-page poll forwarding acceptance. Historical WASAPI intermittent failures remain recorded. Continue canonical forwarding/creator authority/per-viewer fanout/SDK/Saved interaction next.

### TASK-205: shared poll authority and forwarding (backend component verified)

Forwarded polls reference canonical data under existing atomic receipts. Creator
authority, quiz feedback and option order use original identity, shared changes
commit across active copies, and pushes project each receiver's current local
view. Canonical expiry survives original deletion. The delivery DTO gains an
optional poll descriptor at the end; existing fields and positional arguments
remain compatible. Strict portable SDK and Saved native UI remain required.

Independent archived candidate and separately actual working tree pass real TCP JSON/SQLite shared forwarding, one identity/vote/revision across copies, current replay, new-copy receipt rollback, all-copy change-sequence/vote rollback, canonical creator close/quiz authority, stable shuffled order, per-viewer and origin-other-copy pushes, author-forwarded quiz privacy, public voters/original-author activity with failed-write rollback, broadcast public-vote rejection, hidden-copy access and durable reload. Actual option/question/explanation media survive original deletion; pre-vote explanation fetch denied, post-vote allowed; drop media captions preserves the poll question. Additional actual source membership revocation preserves only local-copy vote/media access and denies source access; actual last-copy deletion prunes canonical poll/media across reload. Canonical deadline closes surviving copy after original deletion, failed close write retries. Initial delivery field omission failed actual forward response after commit; original log retained, scope re-gated before optional DTO addition. Expanded test exposed missing original public-vote activity through own Saved copy; original failed assertion retained, canonical creator reference now receives activity in the same rollback boundary. Existing poll records/migration,12 poll, public voters, notification activity, channel permissions,10 account lifecycle, checklist, typed media and forward privacy/author regressions pass. Complete actual Qt6.11.3 app/controller build, original unchanged static SDK19, actual Saved checklist light/dark, media/forward-options pass. Original overall failed at the unchanged300s exit deadline after the C++ native workflow printed its success marker; Python final130/service-parent assertions did not run. Owned read-only240s stacks again show Qt Multimedia WASAPI threadpool destruction waiting on AudioSES IsFormatSupported COM/RPC. Original failure output/frames/stacks retained; no passing overall or universal fix claimed, no Qt/audio/driver/deadline/assertion bypass. TASK204 historical overall130/parents passed with C++ sources unchanged, but does not prove current overall completion. Scoped new validator/helper Ruff and exact frozen-source/candidate/index/patch replay/docs-only delta/preview checks pass. Public delivery gains only optional poll at the end; no renamed fields/enums/storage/Qt dependency. No isolated full Qt app runtime claim. Backend component only: strict typed forward SDK, server-derived close capability display/cache and native Saved poll interaction/full-page remain required next. No desktop/service stage completion; remaining breadth/mobile3/Wallet4 continue. Live PostgreSQL remains external.
### TASK-206: typed poll consumer and close capability (functional component verified)

Python derives optional can_close from original-message creator/current local post
management or channel original-post editing rights for get/history/forward/push.
Forwarded copies do not expose stop controls, including hidden-author copies;
close execution uses the same injected policy. Quiz feedback remains independent.
No creator identity or global poll ID is
exposed. Portable typed delivery and cache retain poll/capability; malformed present
forward poll data keeps its pending receipt key. Saved UI reuses existing operations
with current group/account ownership. Native and overall checks remain pending.

Actual v2 native run failed at the first poll click: measured poll card data existed,
but contactCardRect returned the zero text height instead of pollCardHeight. Keep
the original desktop failure/logs/frames. Scoped BubbleDelegate hit geometry now
uses the same card dimensions/media offsets as painting. Source744 canStopPoll
delegates to canBeEdited, which excludes forwarded messages and includes channel
post editors; capability and execution policy were refined together. Unknown
legacy capability hides End, and equal-revision capability changes repaint. These
corrections require fresh affected service/native and overall checks.

The v3 native poll click, failed-write retry and isolated bubble refresh passed,
then actual original-message close did not refresh the open Saved dialog. Keep the
failed assertion and initial/error/updated frames. A poll push for the current own
Saved conversation now refreshes its existing scoped group controller, as deletion
already does; no partial history enters the ordinary store. Recheck remote close,
retirement and recipient flow against the newly linked actual application.

Source744 MediaPoll::clone shares PollData; history_item.cpp3479/3513 canBeEdited/canStopPoll exclude forwarded messages and include channel post editors. Existing Python canonical identity/votes remain shared; one injected close policy now serves action and capability, including original channel managers, hidden forwarded copies/private marker and legacy forward receipt/provenance fallback. Quiz feedback stays canonical-creator/voter/closed based, independently of channel management. Optional can_close reveals no original identity and is false for closed/forwarded copies; unknown legacy UI capability hides End and equal-revision capability updates repaint when supplied. MessageResult/live delivery/store/cache retain typed polls and capability. Strict present forward poll ACK rejects malformed flags/counts/choices/capability without losing pending key, valid question media preserves its question under caption flags. Absent/null legacy descriptor remains compatible, not proof of expected source kind. Real Qt-disabled static Core/cache and27 SDK cases pass actual working tree and independently archived final candidate; original19 guards plus valid poll/media, bad flag/count/choice/capability, current shared edited replay and physically dropped committed ACK retain original RPC3s. Ordering/media-field strict checks are additionally source-reviewed. Final candidate native/widget/BubbleDelegate objects compile separately; full Root/link/runtime belongs to actual complete Qt6.11.3 app/controller build, no isolated full Qt runtime claim. Existing11 real service suites passed v3; exact v4 server/Core/SDK/fixture bytes are identical, reused with explicit Root-push/evidence-docs-only delta, not claimed rerun11. Final candidate separately executes current shared service/SDK and new channel manager/forward copy/canonical quiz capability tests. Original test-only wrong Store method compile failure retained and corrected to existing API. Actual v2 valid poll card had zero text-height hit rectangle; original failure/logs/base frames retained, BubbleDelegate now uses measured poll card size/media offsets for the actual click. Actual v3 load/write-failure retry/vote/model isolation passed then remote close was stale; original read-only SQLite proves canonical closed revision3 while UI failed, logs/frames retained. V4 scoped own-Saved poll push refreshes the existing controller. Actual SQLite/light and JSON/dark older Saved poll absent ordinary50 rows, real card hit/open, noncreator End hidden, writer rollback/error/retry, shared vote/isolated bubble refresh and ordinary cursor isolation, actual other-user original close updating active modal, group retirement, native recipient chooser/composer/send and ordinary typed closed poll, one canonical record and durable reload all pass. Inspected actual light/dark frames. Direct harness cache disabled; independent Core cache proof is not full client process recovery. Final comments/options/Saved delete/ordinary delete/Calls/media regressions pass exact same binary. First v4 media completed native proofs then exceeded original120s exit; retained immutable evidence, cause unclassified. One fresh v5 same-binary diagnostic attempt passed all media/parent assertions and exited before90s; ownership observer needed no stacks. Initial parent Popen cannot observe a grandchild, corrected by exact exe/flag/evidence/validator-parent ownership observer; no false stack capture or media cause claim. Original final overall failed at unchanged300s exit after the C++ native success marker; final Python130/service-parent assertions did not run. Owned read-only240s stacks again show Qt Multimedia WASAPI threadpool destruction waiting on AudioSES IsFormatSupported COM/RPC. Original output/frames/stacks remain failures; no passing overall or universal fix claimed. Native audio, app/RPC/native deadlines and assertions unchanged; historical WASAPI failures remain. Exact final source/index/patch replay and docs-only evidence delta/preview checks pass. Existing generic results dialog proves function, not inline poll voting/results layout or full-page visual parity. Saved contact/audio/GIF/sticker/other actions, media continuation/Draw/cancel, parent-forward journal/silent/scheduled, D06/full desktop and Python acceptance remain open; native mobile3/Wallet4 later, no whole-stage completion.

### TASK-207: Saved registered contact card (functional component verified)

Saved grouped-history contact clicks now reuse the existing scoped public-user profile route. Native acceptance exercises an older isolated Saved card, owner-private alias isolation, real Add Contact write failure and retry, Message creating a real direct conversation, actual send, and forwarding the public card again, with JSON/SQLite reload. These checks are pending; no passing result is asserted. No service, shared Core, protocol or schema changes are introduced. Telegram744 history_view_contact.cpp uses known-contact primary SendMessage and a separate AddContact action; this scoped profile-route reuse is functional breadth only. Primary/action-row layout, raw vCard contacts, full-page presentation and overall desktop/service acceptance remain open. Wallet remains stage four.

TASK207 first native v1 failed opening the visible profile: Saved list still occupied details_stack_ although open_info_user updated its base profile. Original logs/base frames retained. Scoped Saved contact dispatch now leaves Saved-info mode and selects the existing base profile stack before opening the target; initial failure capture added. No success claimed until fresh actual run.

Saved typed registered contact cards now enter the existing account/provider-owned profile route without merging older Saved rows into ordinary history. First actual native v1 exposed details_stack_ retaining the Saved list over the updated profile; original failure/base frames retained. Scoped dispatch now leaves Saved-info mode and selects the existing base profile stack before opening the public target. Actual SQLite/light and JSON/dark native card clicks, public-name/private-alias separation, real Add Contact durable write failure with rollback and draft-preserving retry, receiver alias refresh, Message creating actual direct chat and confirmed send, return to isolated Saved, native chooser/composer reforward and ordinary recipient card click all pass. Actual server reload retains both owners' distinct aliases, the direct message and unchanged public typed source/Saved/recipient cards. Current complete Qt6.11.3 Root/app/controller build and independently archived exact candidate native/widget/transport object compilation pass separately; no isolated full Root/runtime claim. Five actual contact/transaction/update/batch/direct service suites passed frozen v1, reused only after all service and validator bytes match v2; not claimed rerun. Server/shared portable Core/transport/cache inputs remain byte-identical to prior static Qt-free Core/SDK27 evidence, no new Core/service/protocol/schema changes or rerun claim. Seven current same-binary poll/checklist/comment/options/Saved-actions/ordinary-delete/Calls regressions pass. Media finished native proof and success marker, then failed original120s exit; actual parent durable assertions did not run. Exact owned90s read-only stacks confirm WASAPI threadpool destruction/AudioSES format-probe wait; original log/frames/failure retained, no passing media regression claimed. Original overall130 and actual service-parent assertions passed in this run; historical audio exit failures remain retained and are not universally fixed. Native audio, original deadlines/assertions and user's preview binary unchanged. Same-agent source review and actual light/dark frames inspected. Source744 history_view_contact.cpp known-contact primary SendMessage and separate AddContact row remain layout/action work: this profile-first reuse is functional breadth only. Raw vCard/phone contacts, full contact card and whole-page layout, Saved playback/remaining actions, media continuation/Draw/cancel, parent-forward journal/silent/scheduled, D06 and complete desktop/Python acceptance remain open. Native Android/iOS stage3 and Wallet4 remain later.

### TASK-208: Saved scoped native audio playback (functional component verified)

Saved grouped audio now uses the existing native VoicePlayback and authoritative attachment fetch through a captured current source. Ordinary defaults remain, with one provider/actor/account/session/group/message/attachment lifetime check, isolated visual progress, and invalidation on source retirement. Existing native test contract adds read-only actual player/fetch completion observation, separate from photo media_state, to prove a successful late response is rejected. Planned actual tests cover first blob I/O failure/retry, native play/pause/seek/resume, source-group retirement, actual recipient forwarding and ordinary playback, held successful fetch across context invalidation, actual Saved deletion stopping playback, exact bytes/access denial and JSON/SQLite reload. Checks are pending; native audio and original deadlines/assertions remain unchanged. Physical speaker quality, full voice waveform layout/transcription/music/view-once/round-video, GIF/sticker and remaining desktop/Python full-page acceptance remain open; mobile3 Wallet4 later. No Core/server/protocol/schema change.

TASK208 first independent and actual build v1 both failed only in the new native test seek helper: Windows max macro expanded std::max. Root product source compiled. The helper now uses existing Qt qMax; original failing logs retained. Four affected actual service suites passed frozen v1. Fresh complete actual and candidate checks required, no native success claimed yet.

TASK208 v2 exact candidate objects and complete actual Root/app compiled. Native fixture failed before launching the desktop because attachment_dir was not configured, so the existing service correctly used legacy inline attachment content. Audio-specific real fixture and reload now pass an explicit isolated attachments directory; no service fix or substituted read path. Original prelaunch failure retained; fresh actual native checks pending.

TASK208 v3 actual card reached real durable blob read failure, but native visible-error assertion failed because existing global statusBar forwarding suppresses general workflow smoke feedback. Audio now directly uses the existing native toast for fetch/size/player errors, consistent with explicit feature feedback; keep visible retry assertion, original3s/10s/120s/300s limits and raw failed run. No fake I/O/domain result or test-only toast was added. Fresh full Root and native acceptance required.

TASK208 v4 actual SQLite/light native audio flow completed every native assertion and exited0, including I/O failure/retry, real non-preview decode/player pause/seek, isolated progress, group retirement, actual recipient playback, successful late response rejected across context invalidation, and actual deletion stopping playback. Parent persistence assertion then failed with test-only KeyError mime_type: durable message stores attachment_id, MIME is normalized in AttachmentRecord and projected by fetch. Assertion corrected to actual durable attachment MIME and retained typed fetch/byte checks. Native output also contains IAudioClient3 endpoint-duplicate initialization warnings; decoder/UI progress does not prove physical speaker sound, external audio output acceptance remains open. Original failures/frames/attempts retained; new full parent/reload run pending.

Saved older audio uses existing native VoicePlayback and one source-aware play/pause/seek path, exact provider/actor/scope/session/group/message/attachment checks before/after fetch and while active, isolated Saved/ordinary visual progress and retirement. Ordinary default stays available. Existing Snapshot owns current data; no partial history/cursor merge or new domain API/Core/schema. Audio failures use explicit existing native toast, not workflow-suppressed global status forwarding. Read-only existing native test contract exposes actual player/loading/fetch-completion/success, separate from photo media_state; no mocked decoder or forced domain result. Real SQLite/light and JSON/dark native card events and declared first actual durable blob I/O failure/retry, non-preview PCM decode/player play/pause/card seek/resume, source-group stop, ordinary recipient chooser/composer/send/play, successful held real response returned after session invalidation and discarded, actual other-session Saved deletion retiring player, ordinary cursor isolation, exact fetch bytes, unauthorized fetch denial and service reload all pass. PCM is a generic audio file, not a typed Telegram voice message; card seek target is tested, full voice waveform drawing/typed semantics not accepted. Native logs include IAudioClient3 endpoint-duplicate initialization warnings, so decoder/state progress does not prove physical speaker output. Physical audio acceptance remains external/open. Actual complete Qt6.11.3 Root/controller build and independently archived exact candidate native/widget/transport object compilation pass separately, no isolated full Root runtime claim. Four actual attachment/range/voice-privacy/Saved-source service suites passed frozen v1 and are reused only after exact current service/validator byte equality; not claimed rerun. Portable server/shared/Core/transport/cache inputs remain unchanged from prior static Qt-free Core/SDK27 evidence, not rerun or substitute for actual UI. Original v1 max-macro test compile failure, v2 fixture missing explicit blob directory before app launch, v3 suppressed-status feedback assertion and v4 test-only normalized MIME KeyError remain retained; each fixed at its actual boundary without weakening assertions/deadlines. Eight current same-binary contact/poll/checklist/comment/options/Saved-actions/ordinary-delete/Calls regressions pass. Media finished native proof/marker then failed original120s exit; media parent durable assertions did not run. Exact owned90s read-only stacks confirm WASAPI threadpool destruction/AudioSES format-probe wait; original log/frames/failure retained, no passing media regression claimed. Original overall130 and actual service-parent assertions passed in this run; historical audio exit failures remain retained and are not universally fixed. Actual light/dark frames inspected; direct native cache disabled, service reload not whole client process recovery. Native audio/original RPC3s/app300s/native10s and120s assertions/user preview preserved. Observed fixed744 media_player_instance.cpp928 marks voice/video media read; current backend/Core/protocol has no corresponding content receipt flow, distinct from conversation read markers. Record required typed Python-owned durable contract after exact reference semantics review; current playback is not that feature. Saved GIF/sticker inline playback still enumerates ordinary view/store and remains source-confirmed open. Full voice/transcription/music/view-once/round-video, obsolete error feedback retirement, contact primary/action-row/raw-vCard, full-page layouts, media continuation/Draw/cancel, parent-forward journal/silent/scheduled, D06 and complete desktop/Python acceptance remain open. Native Android/iOS3 and Wallet4 later.

### TASK-209: Saved inline animation and stickers (functional component verified)

Source-confirmed ordinary-only inline GIF/sticker scanning and fixed ordinary sticker presenter now use one current message-view/source selector. Existing players/StickerPlayback interfaces and actual conversation IDs remain unchanged; Root binds provider/actor/account/session/group/message/attachment/document metadata, clears retired surface frames, and keeps Saved rows/cursors isolated. GIF autoplay/manual start-stop and unknown/static fallback preserve the current source and existing bounded viewer path. Source also showed photo/video fallback filtering by MIME included typed WebP/WebM stickers, contrary to existing shared-media classification; Saved builder and viewer now exclude stickers. Existing native media-state observation adds read-only gallery count. Planned real native cases use typed configured uploads, actual animation_mp4/WebP/TGS/WebM bytes and changing decoded pixels, isolated preferences, manual GIF/viewer, group/session retirement, recipient rendering, actual Saved deletion, private attachment access and JSON/SQLite reload. Verification is pending. No domain Core/server/protocol/schema or shared decoder/controller interface changes. Full layouts/packs/search/custom emoji, media-read service/Core contract, voice refinements and remaining desktop/Python remain open; mobile3 Wallet4 later. Original audio/deadline/assertion/preview protections remain.

TASK209 v1 complete actual Root and exact candidate objects compiled; every new actual SQLite/light native assertion passed and the process exited0, with independently collected changing GIF/TGS/WebM hashes and static WebP frame, preferences/manual/viewer/retirement/recipient/delete. Parent then failed a test-only document_media lookup on raw AttachmentFetchResponsePayload, which intentionally returns bytes/MIME/size rather than message type attributes. Parent now verifies document metadata through actual conversation-sync source/Saved/recipient projections before and after reload, and bytes/MIME/size through the raw fetch contract. No service/Core/wire change. Preference tests additionally demonstrate active changing pixels immediately before disabling sticker/GIF autoplay; original assertions/limits remain and first failure is retained. Fresh final native/parent checks pending.

Saved inline GIF/sticker consumers now reuse one current view/source selector, actual conversation IDs and existing native players/StickerPlayback. Exact provider/actor/account/session/group/message/attachment/document checks and retired surface clearing keep grouped history/cursors isolated. Sticker controller/shared decoder/Core/server interfaces unchanged; Root presenter shutdown guard retains lifetime safety. GIF manual/autoplay/static fallback and source thumbnail/viewer routing reuse current helpers. Typed WebP/WebM stickers excluded from local photo/video gallery, consistent with existing typed shared-media classification; read-only existing media-state adds count. Actual SQLite/light and JSON/dark configured private uploads and forwards, older Saved GIF/WebP/TGS/WebM frames, distinct actual decoded pixel hashes for GIF/TGS/WebM and static WebP load pass. Actual moving frames are demonstrated immediately before preference disable, sticker freeze/resume and GIF auto-off/manual play-stop/re-enable, auto-click viewer with gallery count1 excluding stickers all pass. Actual group return, native recipient chooser/composer/multi-forward with ordinary GIF/TGS changing frames, session invalidation and fresh current rendering, other-session Saved GIF deletion, typed source/Saved/recipient conversation-sync metadata, exact raw bytes/MIME/size, unauthorized attachment denial and JSON/SQLite reload pass. Group/session/deletion native retirement is exercised; exhaustive held-decoder actor/provider permutations are not claimed. Source guards and unchanged shared controller lifetime logic are separately inspected. Native test cache disabled; service reload is not whole client process recovery. Independent exact candidate native/widget/transport object compilation and actual complete Qt6.11.3 Root/controller build pass separately, no isolated full Root runtime claim. Three actual GIF/sticker/library storage suites passed frozen v1 and are reused only with exact current server/validator input equality; not claimed rerun. Server/shared portable Core/transport/cache source bytes remain identical to prior static Qt-free Core/SDK27 evidence, not rerun or substitute for actual UI. First v1 native flow completed and exited0, then parent test wrongly expected document_media in raw AttachmentFetchResponsePayload; failure/frames/hashes retained. Corrected parent uses actual conversation-sync message projections for type attributes and raw fetch for bytes/MIME/size, without inventing protocol fields or changing server behavior. V2 strengthens active-animation preference preconditions and completes full native/parent paths. Ten current same-binary audio/ordinary-GIF/contact/poll/checklist/comment/options/Saved-actions/ordinary-delete/Calls regressions pass. Media completed native proof/marker then failed original120s exit; media parent durable assertions did not run. Exact owned90s read-only stacks confirm WASAPI threadpool destruction/AudioSES probe wait; original log/frames/failure retained, no passing media regression claimed. Original overall failed at unchanged300s exit after native success marker; final Python130/service-parent assertions did not run. Owned read-only240s WASAPI/AudioSES stacks and original frames/logs retained, no passing overall or universal fix claimed. Actual light/dark rendered frames inspected. Native audio, original RPC3s/app300s/native10s/120s and ordinary GIF40s deadlines/assertions and user preview preserved. Functional consumers only: observed animated card/file strip and sticker/whole-page layout, packs/search/premium/custom emoji remain open. Exact744 data_session.cpp2063 enumerates loaded document items with unread mention or incoming unread media; apiwrap.cpp1473 marks contents read via messages/channels methods, and history_item.cpp1995 also clears unread reaction/poll-vote state. Project content-read/mention/reaction/poll unread contracts require explicit shared Core/Python work; existing conversation read markers do not implement these. Typed voice/transcription/music/view-once/round-video, physical speaker output, error feedback retirement, contact primary/action-row/raw-vCard, remaining Saved actions, media continuation/Draw/cancel, parent-forward journal/silent/scheduled, D06/full-page and complete desktop/Python acceptance remain open. Native Android/iOS3 and Wallet4 later.

TASK-210: Authoritative message media-read service (service foundation verified). message_media_read identifies conversation/message/expected attachment; authenticated incoming viewer, current visibility, eligible body and durable save are authoritative. Private reader lists do not enter public descriptors; reader devices and direct sender receive media-only state. Group readers remain isolated. Legacy unknown, forwards, schedule publication, rollback, incremental sync and account deletion require JSON/SQLite checks. Core/UI consumers remain required next; mentions/reactions/poll unread are separate open contracts.

TASK-210 service foundation: actual working-tree and separately archived exact candidate both pass real TCP JSON/SQLite media-only request/viewer/push/delta/reload, durable-writer rollback with unchanged dialog watermark, expected attachment and current visibility validation, malformed input rejection, private sender and second-device state, group reader isolation, concurrent reader preservation, new forward/Saved independence, legacy unknown, schedule publication, hidden/deleted denial and account-deletion cleanup. Incoming delivery and sender ACK projections agree with sync. Ordinary text fanout retains its existing path; only typed voice/video-note receipts query current media state. Nine affected service suites pass (read receipts/private read time/unread state/typed permissions/scheduled attachments/deletion/shared polls/Saved groups/account lifecycle). Existing recurring SDK two-process durable scenario passes fresh serial v5, using unchanged historical SDK binary for backward compatibility, not a new Core build. V3 orchestration omitted required recurring arguments; v4 original recurring run failed reading revoke-request.json with PermissionError, retained; v5 fresh original run passes without deadline/assertion changes. The pre-existing file-publication/read race remains a test-harness follow-up, not claimed fixed. Initial new fixture lacked Carol registration; next fixture used an invalid deletion operation ID; both fixture failures retained and corrected to existing registration/32-hex ID contracts. Fixture bytes are opaque transport data, not native decoder/output acceptance. No desktop/Core source, renderer, ordinary audio or user preview changed. This is a service foundation, not completed media functionality or full UI/service acceptance: typed Qt-free client_core/SDK/cache and actual desktop playback/state rendering are required immediately next. Group outgoing projection currently has no aggregate listener receipt; reader state is private per viewer. Mention/reaction/poll unread and remaining typed media/full-page work stay open. Final full desktop regression and rerender follow actual UI integration. Native Android/iOS stage3, Wallet4. No push; continue authorized work after local commit.

TASK-211: Qt-free media-read core and SDK (portable component verified). Optional media state and strict expected-body receipts now flow through portable DTOs, transport, current-account loaded targets, live/delta updates and cache. Confirmed read state is retained for the exact same body across stale snapshots; owner/body changes retire it. Actual linked Core, SDK fault/retry and full desktop compatibility checks remain required. Root playback dispatch and visible unread state are the next required integration, not completed by this Core milestone.

TASK-211 portable media-read component verified: static Qt-free client_core and linked message codec/store/cache unit checks, real working-tree twenty JSON/SQLite SDK scenarios and separately archived/compiled candidate twenty SDK scenarios pass. Exact message/attachment/session/actor IDs, false-only typed ACKs, malformed flags/identities and committed dropped-reply retries are checked at the unchanged RPC3s limit; second-device/private-sender push, sync/delta/cache and durable service state pass. Loaded current-account incoming targets exclude unknown/own/music/scheduled bodies; confirmed read survives same-body stale snapshots, body/document replacement resets it, and owner reset rejects old bodies. Prior read indexing excludes ordinary text instead of repeatedly searching its history. Default optional backend operation preserves other provider interfaces. Actual full Qt6.11.3 desktop and canonical ChatStore tests pass in separate output; this is compilation compatibility and portable runtime, not a new native rendered/playback acceptance. Read queue, snapshot state, preferences, private conversation calls, Story mapping units, real names/cache/forks/offline recovery/two-service processes and conversation-call SDK regressions pass. Original story regression exposed a stale PostgreSQL37 fixture while repository is38: corrected fixture now tracks legacy37/current migration metadata and retains exact story SQL/data rows; actual and new exact archived candidate both pass JSON/SQLite and all eight Story SDK modes. SQL connection is explicitly fixture-only; physical PostgreSQL remains external acceptance. Only that Python fixture changed after C++ builds; exact C++/CMake equality permits reusing completed actual/candidate builds and media SDK runtime, not claiming recompilation. Initial SDK unit build failed a test callback signature, then was corrected to existing two-argument API. Initial regression invocations omitted required names/cache arguments; corrected original invocations pass. First isolated archive omitted existing Speex dependency, failed configuration, and was rebuilt from complete client/shared/server/scripts/third_party candidate inputs without disabling native audio or dependencies. Original failures remain retained. Existing recurring file-publication/read race from TASK210 is still a test-harness follow-up. Current user preview is unchanged. Required next: actual desktop playback-triggered authoritative receipts and visible media-unread state with native light/dark and failure/retirement/overall checks; no complete media UI or full desktop/service claim. Mention/reaction/poll unread, typed waveform/transcription/music/view-once/round-video/full-page and other desktop/service obligations remain open; Android/iOS3, Wallet4.

TASK-212: Desktop playback media-read and native unread state (component verified; native exit limitations retained). Actual non-preview typed voice PlayingState uses loaded incoming Core targets and strict SDK receipts. Current owner/body guards, deduped bounded transient retry, background event/cache persistence and the 744 status dot (7px/5px/6px) are wired. New native workflow must prove pre/post dot, real Saved playback, first save failure/rollback/retry, second-device update, old unloaded-original isolation, retired successful reply and JSON/SQLite reload. Full waveform/round-video/full-page and broader contents-read semantics remain open; original audio/deadlines/user preview are preserved.

TASK-212 review refinement before acceptance: serialize media receipt I/O through one private desktop worker queue, prioritize the actually played incoming message, retain exact provider authentication session plus UI/account generation and body guards, and prove two loaded incoming aliases recover in order after a real save failure. This changes desktop scheduling only; target selection/DTO/strict SDK/cache remain in Qt-free client_core and permissions/durable readers remain Python-owned. Initial v2 light/dark native assertions and copied durable TCP checks passed, but both original120s exits failed with owned WASAPI/AudioSES stacks; generic media regression and original300s overall retain the same independently observed failure. Those remain failures, not accepted full runs. New queue/source changes require fresh v3 validation; user preview and native audio/deadlines remain preserved.

TASK-212 current v3 actual full Qt6.11.3 Root/controller build and independently archived candidate native/widget/transport/model objects pass; candidate object proof is not an isolated full Root runtime. Actual SQLite/light and JSON/dark native flows each complete ten media assertions and the common Saved native success marker: real non-preview typed WAV PlayingState/decoded duration/progress, unplayed dot survives chat open, real durable writer failure/rollback keeps unread, one in-flight RPC serializes two loaded aliases through bounded retry, Saved self stays read and unloaded old original is never requested, other-device state updates native model, and a held successful reply is retired after context generation changes. Current provider authentication session, actor/account/UI generation and exact message/attachment/sender/document are checked. Loaded target authority and strict SDK/cache remain in static Qt-free client_core; permissions/durable readers stay Python-owned. Light before and dark after frames inspected. Both primary processes fail their original120s exit; fresh exact-owned90s stacks show Qt WASAPI pool destruction/AudioSES format-probe wait. Original failures remain and parent post-exit assertions did not run. Separate fresh TCP against copies of those actual durable states passes both storage modes, serial alias order, recipient and sender projections, exact WAV bytes/MIME, unauthorized access denial and reload; original database hashes unchanged. This does not retroactively pass the original processes/parents. Current same-binary eleven regressions: GIF, contacts, polls, checklists, forward comments/options, actions, ordinary deletion, Calls and media pass complete parent paths; audio completes native assertions but fails original120s cleanup with fresh owned WASAPI stacks. Original overall then passes130/130 and all parent assertions with native audio and original300s limit. Prior v2 overall/primary/media failures remain recorded. Physical speaker audibility is not established by decoder state. Second-device native update is not claimed push-only; portable SDK sender/second-session push proof is reused only with exact unchanged Core/server sources. Original RPC3s, native10s/120s, overall300s and GIF40s assertions/deadlines/audio unchanged; user preview unchanged. Initial v1 native fixture used an out-of-scope local scroll helper and failed compilation, then corrected to a local helper. V2 exposed review improvements for serial I/O and actual auth session, implemented and freshly built/tested as v3. Same-agent review, not independent delegation. Full waveform data/layout, transcription/music/view-once/round-video, contents mention/reaction/poll unread, contact primary/action-row/raw-vCard, media continuation/Draw/cancel, forward journal/silent/scheduled, D06/full-page and remaining desktop/Python acceptance remain open. Native Android/iOS3 and Wallet4 later. Recorded recurring marker PermissionError is unverified root cause: current SDK writer already uses atomic rename; do not assume non-atomic publication without reproduction.

TASK-213: Registered contact primary action (primary component verified). Exact744 registered contact without raw vCard uses SendMessage as its primary. Ordinary and Saved handlers now share a current source/body/provider/auth-session/account-scoped adapter to existing authoritative direct-chat API and validate returned participants before selection. Explicit View Contact remains profile access; chat header opens profile/add/private alias. Existing unsupported-provider/preview profile fallback is not project/official parity. Native contacts cover both real primary chats, header profile, failed add/save retry, receiver alias, actual message send, forwarded public card and durable reload. Graphical contact card/action-row follows separately; raw vCard and unregistered contacts, full-page/remaining desktop/Python, Android/iOS3 and Wallet4 remain open. Original preview, native audio and deadlines remain preserved.

TASK-213 registered contact primary routing verified against exact744 history_view_contact.cpp56/243-291. Ordinary/Saved primary now enters an actual server-owned private conversation using existing static Core/API; current provider/auth session/actor/account and source conversation/message/contact user/name/username guards reject changed, missing, deleted or retired source at completion. Shared direct request helper rechecks auth session before worker request and on UI completion. Expected returned participants are checked before selection. Project offline failures keep the chat gesture/error route rather than changing to profile; unsupported-provider/preview profile fallback is explicit and not official-provider acceptance. Native SQLite/light and JSON/dark both pass full original120s process and parent assertions: actual Saved primary chat, actual ordinary forwarded primary chat, chat-header profile, first contact save rollback/retry, receiver-only private alias, real message send and forwarded public card plus durable reload. Existing source history cursors are retained; a newly created real conversation legitimately adds its own cursor. Stale/deleted/changed source and malformed-participant guard permutations are source-only review, not new adversarial native runtime proof. Actual complete Qt6.11.3 Root/controller and separately archived candidate native/widget/model/transport objects pass; no isolated complete Root runtime claim. Native contact selection normal/save-failure/close-pending/stale-context and contact updates/read-failure/presence pass. Direct-conversation JSON/SQLite, contacts10/10 and eight contact transaction storage cases pass; server/shared/Core and affected service validator inputs unchanged since these actual v1 runs, reused by exact source identity rather than falsely rerun. Original overall passes130/130 with all service parent assertions/native audio and unchanged deadlines. Main embedded old-profile expectation corrected to require real primary chat then actual header profile; original assertions are replaced by stronger intended-behavior assertions, not removed. Original v2 native overall completed but its Python parent failed the old exact marker at490; failure and unstarted dependent regression retained. Corrected both Python marker expectations without changing130 count, native audio or limits. Fresh actual v3 overall130 and separately archived exact Python/server/fixtures candidate overall130 pass against the same v2 native binary. Exact C++/CMake equality permits build/native reuse after only Python fixture change; no new C++ compilation or isolated complete candidate Root runtime claim. V1 light/dark complete before final helper/session/offline refinement; v2 freshly built and tested. Initial patch missed existing scheduled-history guard and was rejected without mutation; corrected patch retains that guard. Same-agent review; preserve source/account isolation, existing public interfaces and private style. Current preview unchanged. Full registered card/action-row geometry is next; raw vCard/unregistered contacts, other desktop/Python/full-page/native-exit/physical audio obligations, Android/iOS3 and Wallet4 remain open. Actual dark ordinary-contact-primary-chat frame still shows the previous contact-save failure toast after successful retry/navigation; preserve this observed feedback-retirement candidate for source/reference follow-up, not a claim that every toast is defective or this primary change introduced it. Execution learning: find embedded overall gesture assertions before freezing a build; this was discovered late and required an additional Root build. Existing recurring SDK writer already publishes atomically; prior marker PermissionError root cause remains unverified, not an established non-atomic writer defect.

TASK-214: Registered contact card and actions (registered fallback/action component verified). One shared model/delegate card replaces generic painted text for current registered ordinary/Saved contact bodies. Append-only ContactBodyRole carries existing public name/username and current actor/scope-bound known membership from actual Root contact cache. Unknown status stays unknown; self/known contacts have no Add. Reference component42px fallback avatar, quote padding10/5/7/7,36px equal action row and1px separator share paint/hit geometry. Public username is the existing project identity data; no phone/login email is inferred. Real target photo cache beyond current profile and raw vCard/unregistered fields remain explicit follow-ups. Existing scheduled contact fallback and guard remain. Root current-source adapter routes Add into existing account-owned form/API and Send into real direct chat. Native workflow now returns to the actual Saved row for Add, proves failed save/retry and Send-only membership transition, then real chat/header/private alias/message and ordinary forwarded Send. Whole-page/hover-ripple fidelity, prior-failure toast retirement, remaining desktop/Python/native audio limitations and mobile3/Wallet4 remain open. Native audio/deadlines/public marker and user preview preserved.

TASK-214 registered contact card/action component verified. One ordinary/Saved delegate uses42px native initials/gradient fallback, source quote padding10/5/7/7,36px equal action row and1px separator; base outline3/radius5 are confirmed in reference chat_helpers.style1284. Existing public name/username is displayed without invented phone or login email. Actual photographs are not supplied by this fallback and remain required separate work. Append-only ContactBodyRole receives current actor/scope-bound known membership from existing provider-owned actual contacts; unknown/self/known-contact Add exclusions and account clearing are source-only guard review, not all adversarial native permutations. Same scoped adapter keeps current message/body/account/provider/auth-session guards and reuses actual contact form/API/direct-chat service. Python remains private alias/permission/durable authority; Core/wire unchanged. Native actual SQLite/light and JSON/dark both pass14 assertions and complete original process/parent checks: visible Saved Add, failed durable save/retained alias/retry, current membership then Send-only row, actual Saved and ordinary Send, real private chat/header/profile/message, public-card forwarding/reload. Final review identified untested incoming paint branch, so native fixture now opens actual source and sends real wheel history paging to load the older original incoming card, checks incoming/public metadata/Send-only, captures it and clicks real Send. This is legitimate requested ordinary paging, not an inferred original lookup or Saved history merge. Light/dark outgoing before/after and incoming frames inspected. Actual full Qt6.11.3 Root/controller and separate archived candidate native/model/widget/transport object compilation pass; no isolated complete Root runtime claim. Nine actual v1 same-binary contact selection(four modes), updates/read-failure/presence, poll/checklist/media/audio/GIF regressions pass all original process/parent paths, alongside v1 overall130 and parents. V2 only adds contact native coverage and QWheelEvent include; exact product/headers/CMake/validators and unrelated native function bytes match, so those nine v1 proofs are reused rather than falsely rerun against v2. Fresh final v2 original overall also passes130/130 with all service parent assertions/native audio and unchanged limits. Existing successful actual service/Core validations retained only with unchanged authority/SDK sources, not a new backend implementation. Original RPC3s/native10s/120s/GIF40s/overall300s, audio and public marker contract unchanged. Prior WASAPI failures remain recorded, no universal physical audio fix claim. Current preview unchanged. Same-agent review, not independent delegation. Full-page/ripple/real card photos, raw vCard/unregistered contacts, remaining desktop/Python, mobile3/Wallet4 stay open. Actual before/after/incoming frames reproduce old contact failure toast remaining after success/navigation; source confirms contact failure calls show_native_toast(error) without dialog context despite existing context hide/destruction handling. Correct caller ownership is the next confirmed repair.

TASK-215: Contact failure feedback ownership (owned lifecycle verified). Actual prior native frames and source confirm the contact save error used global show_native_toast(error) despite a current guarded form. The caller now passes that form to existing context Hide/destruction handling. Toast duration/200ms fade and all other callers/interfaces remain unchanged; replacement context keeps unrelated newer feedback owned separately. Native contact acceptance waits for the real failed writer's matching visible toast/opacity, checks retirement on successful close, and adds contacts-only --contact-cancel-retry fixture manifest to click actual Cancel, retain nonmembership, reopen actual Saved Add and finish real alias/chat/forward/reload. This is a test flow flag, no product/wire/service state. Real contact photos, raw vCard/unregistered cards, full-page/remaining desktop/Python, historical native audio limits and mobile3/Wallet4 remain open. Preserve original preview/audio/RPC3s/native10s/120s/overall300s/GIF40s; no global toast redesign.

TASK-215 confirmed contact form feedback ownership repaired through the existing context API. Exact product diff is one caller changing show_native_toast(error) to show_native_toast(error, dialog), with local statement formatting only. Existing200ms fade/1500ms default duration, owner Hide/destruction filter, replacement-context protection and every other product function are byte-identical. No global clear, timer shortening or new toast framework. Actual complete Qt6.11.3 Root/controller and independent archived candidate native/widget/model/transport object compilation pass; archived exact Python fixture independently compiles. This is not an isolated full Root runtime or archived Python TCP claim. Four actual native/full-parent paths pass: SQLite/light and JSON/dark direct retry plus both storage/theme Cancel/reopen variants. Each actual failed durable writer first shows matching native text at opacity>=0.8 before screenshot; real successful close retires it. Cancel variants click actual Cancel, immediately prove hidden form/feedback and unchanged nonmembership, reopen real Saved Add, submit alias, and finish actual private-chat/header/message/ordinary and older wheel-paged incoming card/forward and JSON/SQLite reload. No direct toast hide or artificial domain success in fixtures. New --contact-cancel-retry is owned-validator-only and requires --contacts; default fixture flows unchanged. Visible-error, successful-close and cancelled-owner frames inspected; old stale error no longer appears after success/cancel. Unrelated newer feedback preservation is source review of unchanged context replacement, not an added native adversarial case. Four current affected scripts pass: native contact selection normal/save-failure/close-pending/stale-context, second-device updates/read-failure/presence and durable reload. Original current overall passes130/130 with all service parent assertions/native audio and original limits. Core/server/protocol/caches remain unchanged; previous service and Qt-free static Core proof is retained by exact source identity, not falsely rerun. Original RPC3s/native10s/120s/overall300s/GIF40s/audio and user preview preserved. Previous WASAPI failures remain, no physical speaker/universal driver fix claim. Same-agent review, not independent delegation. Actual contact photo/cache routing, raw vCard/unregistered cards, full-page/ripple and remaining desktop/Python remain required; Android/iOS3 and Wallet4 later. Continue the next source-confirmed feature after this verified local commit.


### TASK-216: Viewer-specific user avatar metadata (actual and candidate service verified)

Authenticated `user_avatar_get_request` returns only the echoed target `user_id` and viewer-visible `avatar_attachment_id`, through the existing authoritative `profile_photo_for` policy. Unknown/deleted/private/blocked/unavailable targets return an empty photo without an account-existence flag. Invalid identity types/length are rejected; body viewer/actor fields cannot replace the authenticated viewer. No conversation creation, contact mutation, account email, schema change or duplicated privacy policy. Existing attachment fetch rechecks current access independently. Real TCP JSON/SQLite privacy, bytes, no-chat/read-only, reload and deletion acceptance is required. Qt-free client_core endpoint integration and desktop image/cache/invalidation are required follow-ups; this API foundation does not complete actual contact photo UI. Android/iOS remain stage three and Wallet stage four.

TASK-216 verified a narrow authenticated user_avatar_get_request/user_avatar_response. The two-field result echoes user_id and viewer-visible avatar_attachment_id through unchanged canonical ChatService.profile_photo_for; current session owns viewer, with strict nonempty string/max128 identity validation. Unknown/deleted/private/blocked targets return empty visibility, with no existence flag, account email, alias, new conversation, schema, grants, subscriptions or durable domain mutation. Source-only: complete quality contract and acceptance matrix, exact service policy reuse and client/shared/CMake source identity against TASK-215 compiled Qt6.11.3 executable. Actual current and separately archived candidate Python/server/scripts run real TCP JSON and SQLite cases: newly registered target without chats, self/foreign default hidden/everybody, directional owner contacts, always/never exceptions, public fallback, both block directions, revoke and exact PNG bytes, malformed inputs, no session and payload viewer spoof, unchanged conversations/contacts/avatar records, durable reload, account deletion and blob pruning. This is real-product-path, with configured PNG/account fixtures only; not a rendered image/cache claim. Five current affected suites pass: avatars, photo privacy/history, contact transactions, account lifecycle; suite boundaries retain their own in-process/TCP coverage. Original desktop overall passes130/130 and all service parents with required native audio and unchanged deadlines on the exact unchanged previously built client. No new C++ build claimed. Prior native WASAPI exit failures remain historical; no physical audibility/universal fix claim. User preview preserved. Same-agent review, not independent delegation. Obvious better alternative considered: read-only metadata reuses canonical visibility rather than creating a chat or returning broad owner ProfileResult; selected route is smaller, simpler and more maintainable. Required next: Qt-free client_core typed strict SDK, then actual decoded image/cache/account/source/invalidation UI and native acceptance. Full desktop/service/raw vCard/full-page obligations remain open; Android/iOS stage3, Wallet4. Continue after local milestone, no push.

### TASK-217：共享头像读取接口已联调

`backend::UserAvatarResult` 与可选的 `ChatBackend::user_avatar(user_id)` 已接入真实服务；尚未实现该能力的 Provider 返回 `unsupported_provider`。接口仍属于静态、无 Qt 的 `client_core`，不读取对方账号邮箱，不创建聊天，也不把头像引用写进可转发联系人消息。

传输层校验请求前后账号／会话、响应类型、目标用户及头像字段类型。空头像表示当前无可见图片；失败结果不包含未经确认的用户／图片 ID。用户标识按 Unicode 字符上限校验，保留原有 3 秒 RPC 超时。实际工作树与隔离候选分别完成静态 Core 编译和 30 个 JSON／SQLite TCP 用例，覆盖公开／隐藏／备用头像、权限收回后的字节拒绝、畸形响应及丢包重试。实际完整桌面已重编译，整体 130/130 与服务端断言通过。图片解码、桌面缓存、账号隔离及权限变化后的界面刷新仍须继续验收；本节点不代表真实头像已显示或整页对齐完成。

### TASK-218：联系人真实头像已联调

联系人卡片通过真实元数据与字节接口显示获授权的照片，图片只放在桌面投影中，公开联系人消息仍保留原字段。可见卡片使用有限异步缓存，刷新无推送关系的转发对象；Provider、账号、认证会话、范围、界面代次和请求版本均校验，交付给窗口时还核验窗口当前上下文。失效或失败时显示原有默认头像。

SQLite／浅色与 JSON／深色已通过实际圆形绘制像素、隐私收回、公开备用照片、换图及旧代次迟到字节检查，覆盖 Saved、转发及真实分页后的较早来信卡片。原联系人流程、持久化、相关回归与当前整体130/130通过。现有解码尺寸限制保持；账号切换的特定照片场景仍须补实际窗口验收，不能由代次失效检查推定。私人联系人照片、vCard／未注册联系人、其他头像界面与桌面整页仍继续；Android／iOS第三阶段，Wallet第四阶段。

### TASK-219：普通用户聊天行真实头像已联调

聊天列表通过显式用户标识复用已有的账号／会话隔离图片控制器。可见行参与刷新，图片变化原地更新角色；Saved 书签、服务、群／频道与预览路径保持原分类。单图查询区分未跟踪与当前无确认图片，后者阻止旧选中资料照片回退。

SQLite／浅色与 JSON／深色的实际窗口已验证：关闭联系人卡片、返回普通 Saved 后，列表照片仍能加载；真实隐私收回及恢复分别显示默认头像和当前照片。持久行索引、选择和本例滚动值保持，别名、公开卡片与当前图片重载通过。原联系人流程、相关回归及整体130/130通过。该节点不代表群／频道、仅 Contacts／Calls 中的图片兴趣或特定跨账号图片场景完成；这些与 vCard／其他桌面功能继续推进，移动端第三阶段，Wallet第四阶段。


TASK-220：独立静态 client_core 已加入 vCard 展示解析，按固定7.4.4的13类字段及顺序生成有限投影，支持32KiB单卡片、UTF-8、折行/转义/quoted-printable、完整URL冒号及姓名/地址结构。实际工作树与单独归档候选的 Core 构建和链接测试均通过，涵盖有效编码、恶意边界及2048组确定性输入；依赖检查无Qt。候选初次漏归档现有 SpeexDSP 的配置失败保留，补齐验证副本后通过，产品代码未因此修改。当前桌面尚未消费该解析器，未将解析测试声称为服务/UI验收，未重复原生音频整体回归。下一步继续同一功能的消息快照/API/持久化、共享模型缓存和详情窗口真实联调；整页及阶段仍未完成，Android/iOS第三阶段、Wallet第四阶段。


TASK-221：新增真实 `message_send_contact_once`，注册对象由服务端生成公开快照，未注册 vCard 只保存调用者明确提供的消息内容，不创建账号/联系人/会话；旧三字段卡片保持兼容，有详情时才增加 vcard。复用现有消息收据和原子提交，无新表。实际与独立归档候选的 TCP JSON/SQLite 验证通过：身份/类型/大小边界、私有别名/邮箱隔离、改名或移除后同一发送快照、并发单条/单推送、失败回滚、转发/同步/重载，以及真实丢回复后更换服务进程并用原会话重试。实际 Qt6.11.3 桌面重建、两种主题旧联系人原生流程、受影响旧接口和原整体130/130/原生音频/父断言通过。原收据脚本初次漏必需 evidence-dir 的 Usage2 记录保留，补参数后24项通过。之后仅整理标准库导入顺序和新验证脚本风格，产品非导入 AST 未变，实际/候选新接口复跑通过、Ruff0；未声称在该纯风格差异后重跑整体。共享 vCard DTO/SDK/cache 和实际详情窗口/主体与页脚交互仍待接入，不能据此声称桌面功能或整页完成。Android/iOS第三阶段，Wallet第四阶段。


TASK-222：共享 ContactCard 已追加可选 vcard，严格可选发送 SDK、推送／同步／转发和 Core 缓存保留详情，空值维持旧三字段格式。实际与独立候选 Qt-free Core 构建及各4项单元检查通过；各50个真实 JSON/SQLite SDK 场景通过，共100项，包含畸形／丢回复后的同 nonce 重试、实时消息、独立进程缓存恢复。Native按真实数据验证13类字段、原注册用户 Add/失败重试/发消息、主体详情与 Send 页脚、未注册 View-only、字段复制、普通转发、持久化与来源退休。两主题详情和两组原照片流程4场景通过，实际完整 Qt6.11.3 桌面、单独候选 UI 对象/MOC 和最终原整体130/130／原生音频／父断言通过。候选没有声称独立完整 Root 链接。初次未注册点击区域错误、第二次抓图处理 GUI 事件后旧坐标失效及v3暗色链接／备注半行截图均保留；已由当前内容命中区域、刷新坐标及专用值渲染修复，真实像素和完整／部分复制检查通过。后续仅3个 app_desktop cpp 与原SDK快照不同，Core/协议/服务/验证脚本输入完全相同，保留100 SDK证据并明确未重跑。UI store 另存/重读验证的是实际数据的缓存 codec，不是关闭 cache-file 的该次程序冷启动。尚未迁移旧注册卡片 composer 的可靠 outbox，也未执行外部邮件／浏览器启动；完整号码分组、悬停等整页视觉轮和其他桌面／服务功能仍待验收。Android/iOS第三阶段、Wallet第四阶段。

TASK-223：设置搜索已为已确认的页面入口提供 Copy Link，最近记录菜单按复制、移除顺序复用原生带图标菜单。17个固定7.4.4规范目标（含根页／搜索）集中映射，未知控件不猜地址；仅精确规范 URL 可进入现有页面处理器，普通外链行为保持，旧 owner／账号／会话／scope／代际回调不能写入剪贴板或最近记录。独立候选搜索模块与实际完整桌面均编译并通过链接测试；新菜单／复制／不导航／内部资料链接跳转与 Back／隐藏页面／失效代际检查在浅色、深色实际 Qt 中通过，3张菜单图已复查。SID 校验为源码审查，未伪称单独运行时更换 SID；其余普通消息链接、系统协议注册、所有控件链接／动态 FAQ／完整搜索索引仍待完成。较广 drawer 回归在下载记录 Show in Chat 的精确定位高亮断言失败；旧提交的真实程序在同一断言复现，保留失败，未将整套 drawer 标绿。旧程序直接诊断前核对了全部产品源哈希与提交一致；旧二进制也被当前预览脚本的源码时间检查拒绝，未绕过该检查冒充当前验收。当前最后整体130/130、原生音频和父断言通过，输入冻结及预览不变。本项为局部验证节点，接下来优先修复下载定位，再处理有源码依据的通知静音文件夹开关／未读角标。该导航属于桌面本地行为，不新增服务权限或持久化表；服务端及各阶段仍按既定任务推进，Android/iOS第三阶段、Wallet第四阶段。

TASK-224：下载 Show in Chat 的原失败断言已查明为测试选错视图：实际 JSON 记录显示 first-child 为隐藏的 savedGroupMessages（0行），可见 chatMessages 已包含并高亮正确目标。改为检查具名主消息视图，保留原精确 FocusedRole 断言，不以高亮结果挑选测试对象。v1／v2 失败及旧程序对照均保留；不能把这次失败声称为实际跳转未成功，也不能把同时进行的高亮生命周期改进声称为原断言失败原因。独立的视图状态改进将临时导航目标与普通搜索投影分开，空搜索重绘保留原1500ms高亮；显式搜索覆盖它，旧计时器不能清掉新搜索，账号 scope／会话切换退休旧目标。实际 Root 同步刷新后定位仍保留并按原计时器结束，附加视图级生命周期检查通过；这些注入状态检查不冒充真实 Root 跨账号操作。独立候选 UI 对象/MOC 与实际完整桌面编译通过，anchor 单元检查通过；浅色／深色完整 drawer 原生回归均通过，真实 SQLite 分页定位的未载入历史、失败／删除及迟到回复检查通过；最终原整体130/130、原生音频／父断言通过，原超时／断言和用户预览保持。两张实际定位图已复查，不代表全页像素验收。Qt本地导航状态未新增服务 API／权限／表；下一步继续有源码依据的通知静音文件夹开关与自定义文件夹未读角标，复用真实同步的未读／静音／成员数据。其他桌面／服务功能和视觉轮仍待完成，Android/iOS第三阶段、Wallet第四阶段。

TASK-225：自定义文件夹增加真实未读聊天计数（包含手动未读标记），复用 Qt-free Core 的成员规则与已有未读／有效静音状态。通知页按固定7.4.4源码增加独立的 Include muted chats in folder counters，本机偏好默认开启、无文件夹时不显示；不改变全局托盘的消息计数／包含静音设置。计数原位刷新，不重建按钮或改变选择，复用既有未读时钟处理定时静音到期，即使托盘未注册。原生控件覆盖永久／定时静音、标记、排除静音、两项全局设置独立性、关闭重开、被覆盖对话框／旧账号epoch回调退休；后两项是明确注入的生命周期场景，不冒充真实账号切换。SQLite浅色／JSON深色均通过实际 TCP／Core／Qt 联调，新服务实例重新加载验证消息、偏好、文件夹revision与成员；不是独立服务进程重启。19px角标、12px粗体、5px间隔／边距、超过999显示99+来自固定源码；字面ampersand、0／999／1000等是组件检查。V1诊断类型编译失败、初始不存在Carol的夹具假设及V3／V4截图失败均保留；最终通过真实注册取得服务身份，采用真实行点击并等待原动画结束，修正选中标题白色前景，独立检查实际背景对比与标题像素。最终两个主题图已复查，整条文件夹布局仍未完成整页验收。候选UI对象/MOC与实际完整桌面构建、anchor检查通过；V4四组相关API、Ruff和两主题完整drawer均通过，V5仅一个绘制颜色表达式及对应断言变化，这些未变控制／领域路径结果保留、不声称重新运行；最终V5真实计数两主题与原整体130/130／原生音频／父断言通过。整体启动辅助脚本路径错误已保留并修复，不修改产品或原测试超时／断言。Qt本机展示偏好没有新增服务表／权限／协议字段；现有服务继续持有消息、未读、静音、成员权威。用户预览未关闭／覆盖。下一步核对并补齐真实账号 Accept calls on this device 的当前授权开关、服务端准入和桌面行为；完整桌面／Python和整页视觉轮仍未完成，Android/iOS第三阶段、Wallet第四阶段。

TASK-226：Accept calls on this device 的服务端基础按固定7.4.4 authorizations.callsDisabledHere 实现为当前登录授权 calls_disabled（默认false），没有混成账号／设备共用开关。新增严格当前SID get/update接口，仅接受空get及一个布尔update字段，拒绝额外目标SID／device、非布尔、伪造actor和无效／已注销会话。Python SessionCallSettingsService在持久化guard内保存、失败恢复；状态覆盖JSON、SQLite旧表迁移／约束／快照／读取，以及PostgreSQL39迁移与normalized upsert/save/load。禁用授权不收被叫ringing推送、pending为空且accept被拒绝，不全局decline、不影响同设备另一授权、其他设备、主叫、已接通通话或终态清理。实际TCP JSON／SQLite分别通过这些流程及重新加载；新登录默认开启、旧授权仍关闭。遗留JSON与实际缺列SQLite迁移通过；存储失败注入是明确夹具，PostgreSQL记录游标验证适配器参数／schema／保存／加载，不冒充真实SQL执行，独立可丢弃PostgreSQL环境验收待外部条件。候选归档与实际工作树分别运行新验证通过，Ruff通过。V2已通过的12组原有来电／通话／会话撤销／设备／权限／占线／成员／替换／账号清理／SQLite快照／持久化／backend契约保留；V3仅新测试连接改用closing，修复Windows临时SQLite句柄清理，未更改领域实现。另一个原有validate_call_messages性能断言失败，在未修改HEAD59d01cd归档也复现：Private deletion repeatedly scanned linked messages，明确未通过、立即单独修复，不能称整体回归全绿。初始SQLite丢失字段和测试句柄失败均保留。此节点未接入Core／桌面行，不代表该功能或桌面／服务端验收完成；先处理已确认性能缺陷，再立即继续纯C++ SDK／实际桌面授权开关／来电窗口联调及两主题重绘，最终再跑整体。保护的用户预览未关闭／覆盖。Android/iOS第三阶段、Wallet第四阶段。

TASK-227：通话消息扫描断言的产品性能缺陷假设已被实际来源计数推翻。1000条私有删除共4000次访问，两个linked_call_message索引2000次，canonical poll绑定1000次、引用清理1000次，均为固定线性扫描。验证器按迭代调用者模块分开通话索引与投票维护，每次迭代器仅检查一次来源；保留原通话<=2*size断言，新增投票<=2*size独立断言，没有直接抬高旧阈值、关闭canonical持久化或修改产品。完整原通话消息验证在精确隔离候选及实际工作树分别通过，使用新独立输出的Qt-free client_core/call_message_test，真实SDK关联/删除通过；原JSON/SQLite、批量、清空、过期、并发失败回滚及导出场景均保留。canonical poll记录/共享/投票、通话批量/持久回执及当前授权设置回归全部通过（8组）。只修改验证器及本两文档，源哈希冻结、候选与工作树兼容性独立检查、用户预览不变。TASK226记录的旧失败现已解除，不能称为产品N+1修复；接听授权服务端仍需下一任务纯C++SDK及实际桌面通知/媒体两入口、来电窗口行为与真实原生界面/最终整体回归。完整桌面/Python和视觉轮未完成；移动端第三阶段、Wallet第四阶段。

TASK-228：独立Qt-free STATIC client_core接入当前授权接听设置。新增SessionCallSettingsResult及ChatBackend可选get/update，未实现provider返回unsupported，不新增抽象方法破坏旧实现。ControlPlaneClient仅发当前SID空get或calls_disabled布尔update，false明确为更新；RPC前后检查当前actor/SID，严格验证回包同actor/SID/type及真正bool字段。错误／缺字段／错误类型／错授权／传输失败均不产生已确认设置，Python仍拥有权限与持久数据。候选归档与实际工作树分别纯Core构建及三个原生单元检查通过，session_end/session_resume也编译；预览后端和现有Qt移动桥接/MOC在两边分别对象编译通过，不冒充完整桌面／移动应用验收。两边各48例实际SDK/TCP JSON/SQLite（共96例）通过，覆盖get/off/on、同设备不同授权、关闭后pending／accept拒绝而另一授权可接、字段／actor／SID／type错误、结构化错误、首次更新回包丢失后read-back／幂等重试及新服务实例持久化读取。故障为真实服务首回包变换／丢弃的明确夹具，不是伪造服务成功，不代表真实客户端并发换号或独立进程重启。daemon恢复前两边各24例JSON已完成，源哈希和成功manifest核对后保留，只补跑SQLite及余项，中断目录保留。原完整call-message Qt-free SDK候选和工作树各自通过，当前授权服务验证及Ruff通过。此节点未改变桌面行或窗口，下一项立即继续Qt界面授权controller、通知/媒体两入口、旧modal/actor/SID回调退休、关闭本地待接窗口但不全局拒接、真实来电与两主题重绘，最后整体回归。保护预览未关闭／覆盖。完整桌面/Python/整页视觉尚未完成；Android/iOS第三阶段、Wallet第四阶段。

TASK-228格式补充：提交前将新SDK测试文件从CRLF转换为仓库要求的LF；逻辑文本与预处理token相同，产品/Core/接口字节未变。最终LF候选与工作树重新构建及原生单元通过，96例真实SDK结果按未变领域输入保留，不声称在LF重编译后重跑96例。

TASK-229：固定7.4.4 Accept calls on this device 已贯通实际桌面→独立纯C++Core→Python当前SID持久授权。新增桌面Qt CallAuthorizationController只管理异步展示/待定/确认/错误与生命周期，两个原生设置入口共享同一账号controller，保留原caption/icon/38或40px行/ID，加载及更新时禁用，真实权限不写QSettings，旧preview分支保留。失败更新回包不能确认是否提交，先取消确认再自动read-back；初次加载失败可重开/实际来电重试。provider/actor/SID/代次/页面scope/活动modal守卫阻止旧页写入，迟到/销毁回包不落新状态。被叫ringing在busy拒接和窗口创建前检查当前已确认授权；确认关闭只退休本机未接听窗口，沿用已存在的禁止远端finish标记，不向其他登录全局decline/end；既有已接通/呼出路径不变。精确候选Qt控制器/UI对象/MOC通过并引用已核对未变的独立Core候选库，实际完整桌面/controller/anchor构建通过。候选及工作树各6组Qt/TCP控制器JSON/SQLite场景通过，包括明确注入的迟到/销毁/失效owner/异常ACK/read-back/加载失败重试；不是实际Root换号证明。实际Root两个主题/两种存储通过真实行鼠标点击、同步/重开、covered旧页/旧epoch注入、关闭后不显示来电、恢复后显示真实Bob来电、当前待接窗口opt-out且另一同设备登录仍能接听同一通话；新服务实例重新读取授权flags和ended历史，preview键未改变。8张实际功能图逐一复查，未冒充整页像素/物理音频/独立服务进程重启验收。旧来电恢复/排序/同设备授权回归及Ruff通过。初次完整浅色drawer界面断言与完成marker通过，但退出卡在Qt WASAPI系统音频RPC探测，原720秒TIMEOUT保留为失败；旧已验证程序同Qt DLL哈希也捕获相同探测/析构等待，最终自然退出0。未改代码/音频/断言/超时，原整体独立执行130/130及原生音频/父断言通过；恢复后完整浅色drawer自然通过；深色界面断言及完成marker通过，但退出仍在相同WASAPI探测等待，原720秒TIMEOUT保留为未通过。按用户已授权的外部条件处理，系统音频设备条件的深色退出验收暂跳过并保留待复测，不把失败标绿；原超时及对照栈不覆盖。保护用户预览未关闭/覆盖。此接听设置功能的实际UI/API/数据局部验收完成；深色全菜单退出检查仍未验收，完整桌面/Python与整页视觉仍未完成。下一项继续源码已确认的群组置顶被通知选项无实现分支阻断的问题，先核对silent和pm_oneside、数据/通知/持久化合同再推进UI/Core/服务；不能把已有置顶权限检查误报为缺失。Android/iOS第三阶段、Wallet第四阶段。

## TASK-230 私聊消息置顶作用域服务基础

新增严格 `message_pin_scoped_request`，四个字段为 conversation_id、message_id、pinned、only_for_me；作用域来自当前授权用户，不允许指定其他用户。使用独立请求避免旧服务忽略新参数后意外给双方置顶。旧 message_pin 保留字段及省略 pinned=true 的行为，并拒绝未知字段和非布尔值。现有成员、群组 PIN、频道管理、通话消息、删除、隐藏和计划消息限制保留。

Python 将仅自己置顶的用户集合原子保存在原消息中，双方一致时仍使用旧 pinned 布尔值，不新增平行存储或数据库表。列表不会进入公共消息协议；完整、分页、增量及通用会话元数据推送按查看者投影。仅自己变更只向本人其他授权连接推送，对方不能重放私密置顶事件。全局置顶/取消仍影响双方。失败回滚覆盖消息、私密集合、事件和序号；重复意图不产生新事件。导出只包含自己可见的私密置顶引用，账户删除移除私密所有者。初次真实测试发现导出响应 DTO 漏传该字段，已修正并完整复测。

隔离候选与实际工作树分别通过真实 TCP JSON/SQLite 的本人多连接、对方隔离、分页/增量/自动删除元数据推送、全局与私密切换、严格参数、保存失败/重试、重载、账户清理和权限检查。畸形存储记录为 fixture-only；新旧消息负载通用存储与固定 7.4.4 pm_oneside 来源为 source-only。原群组权限、后端契约、通话消息、投票、SQLite 快照、账户生命周期/通话清理、自动删除、历史分页/清理和接听设置回归通过。没有把 Python 基础验收写成桌面 UI 已支持；下一节点立即补齐 Qt 无关 Core 类型/严格传输及实际私聊复选框、PinBar 联调，再处理群组 Notify all members 和本地置顶提醒设置。真实 PostgreSQL 外部条件验收仍未完成。TASK-229 深色完整 drawer 退出的外部 WASAPI 超时仍保留为未验收；此节点不改 Qt/音频。桌面与服务整体仍未完成，移动端第三阶段，Wallet 第四阶段。

## TASK-231 Qt 无关私聊置顶作用域 SDK

`client_core` 新增 MessagePinScope::Everyone/OnlyMe 与兼容的可选 set_message_pin_scoped 接口，复用现有 MessagePinResult。旧 set_message_pin 签名及全局请求不变，其他 Provider 默认明确返回不支持。真实传输使用独立 scoped 请求，不回退到旧全局接口；调用前后检查 actor/SID，严格检查响应类型、会话/消息/操作用户、真实布尔值及意图一致性，异常结果不残留部分成功字段。空目标与无效枚举在发包前拒绝，RPC 原 3 秒保持。

候选与实际工作树独立构建 Qt 无关静态 Core 和对应可执行检查，通过原通话消息/通知规则单元检查；PreviewBackend 与 Qt 移动桥接/MOC 分别完成候选和工作树对象编译，不代表移动 UI 已验收。实际 Core 各完成 36 个 TCP JSON/SQLite 场景，覆盖本人同设备另一授权、对方隔离、全局/私密取消、旧接口取消、提交后丢 ACK/同步读回/重试、畸形身份/目标/类型/布尔值及旧 Provider 拒绝后无全局回退，服务重新创建后私密状态仍保留。原私密置顶服务检查与新脚本 Ruff 通过。

候选首轮 sqlite/string 在登录阶段出现一次失败，保留首轮失败；没有改源码、二进制或超时，串行复跑失败项与余下 13 项全部通过，已通过的 22 项复用原独立 manifest，不覆盖或隐藏失败。该瞬时登录失败根因未确认，不虚构为功能修复。上述数据为实际 SDK/服务路径；丢包、畸形响应和不支持 Provider 为明确 fixture-only。仍须下一节点接通实际桌面私聊默认复选框和 PinBar，再处理群组通知，不能据此宣称桌面置顶或所有页面完成。TASK-229 深色完整 drawer 的 WASAPI 外部退出检查仍未验收；移动端第三阶段，Wallet 第四阶段。

## TASK-232 实际桌面私聊置顶确认与已加载 PinBar

实际主程序的私聊置顶确认框现在默认走 Core OnlyMe，勾选 Also pin for peer 才走旧全局置顶；直接取消置顶、Saved 和频道行为保留。现有 320px 提示、默认值、换行标签及按钮不重设计。群组 Notify all members 仍明确保留待实现，不用忽略选项来伪造支持。

确认前检查活动模态、Provider、账号/代数、精确 SID、当前会话及活消息；被覆盖或过期确认框不发请求。提交时固定复选框，失败恢复原选择与重试。仅自己置顶遇到 transport_error/bad_response/unknown 时使用原 Provider 实际同步读回；确认自身目标状态后再关闭，否则保留错误，不回退为全局。Store、缓存和已加载目标 PinBar 使用真实结果；被覆盖页面不会误关当前其他模态。旧 PreviewBackend 仍不支持私密作用域，原检查调整为等待异步失败，保留原默认、错误、重试和几何断言。

隔离候选的原生检查组件对象编译与当前工作树完整 Qt6.11.3 主程序构建通过；没有把候选组件编译写成候选完整 Root 构建。实际 Root 六个正常/丢响应/拒绝重试场景覆盖浅色 SQLite、深色 JSON：真实鼠标确认、本人另一授权同步、对方隔离、双方置顶/全局取消、PinBar、Cancel/草稿、覆盖/注入旧代数拒绝及重新创建服务后的私密状态均通过。查看八张默认/错误/PinBar/取消截图，组件布局未见本次回归；不代表全部页面像素验收。原 PinBar 五项检查、私密置顶服务两存储、脚本 Ruff、完整 Calls 专项及原整体 130/130、原生音频/父流程通过，原超时与音频行为不改。用户保留的预览二进制未被覆盖。

该节点只验收私聊置顶操作和已加载目标的 PinBar；多置顶计数、未加载旧置顶目标、pinningOld 提示变体及群组通知仍待相应功能/整页审核。下一节点立即补群组 Notify all members 的服务通知语义，再接 Core/实际桌面与本地置顶提醒设置。TASK-229 深色完整 drawer 的 WASAPI 外部退出检查仍未验收，未因本轮 Calls/整体通过而标绿。完整桌面/Python与整页视觉仍开放，移动端第三阶段，Wallet 第四阶段。

## TASK-233 群组置顶通知的持久服务消息基础

新增严格的群组专用 message_pin_notify_request，仅接收 conversation_id、message_id、notify_members。旧全局/私密接口不变，通知参数不塞进旧接口而被静默忽略。既有成员、群组 PIN、管理、隐藏、删除、计划及通话限制继续生效。实际首次置顶原子更新原消息并生成一条普通历史服务消息，pin_action 保存目标 message_id 与 notify_members，reply_to 引用同会话目标，silent 与通知选项取反。没有把 f_silent 错写成完全不显示通知，也未复用只属于原消息作者的反应/投票活动表。

服务事件复用真实历史、未读、分页/增量、持久化、归档/历史上下文及过期逻辑。事务使用既有 message_mutation 的锁顺序，失败在持久化保护内回滚原置顶、事件尾部、变更序号及归档偏好，成功后才推送；同一已置顶意图重复或并发不会多生成提醒。新服务消息不能编辑、转发、再次置顶或反应；删除和账户注销沿用现有消息权限与墓碑。动作不复制目标正文，接收者已清空的原目标仍保持隐藏。

作者消息导出原先在 archive_metadata 的保护段之后采集，现移入既有 calls_lock/persistence_guard 范围；只在 export 显式请求时构建，轻量 archive_metadata 默认结构不变，不在外围增加会反转锁顺序的新锁。自己的可见作者消息含动作引用，其他作者或隐藏内容不被导出。JSON/SQLite 事件及动作字段重载通过，PostgreSQL 通用消息负载保留为 source-only，真实数据库仍为外部验收项。

独立候选与工作树真实 TCP JSON/SQLite 通过三成员/本人另一授权、通知/静默及推送顺序、未读、完整/分页/增量、严格参数/非成员/群权限/私聊频道隔离、只读动作、重复/并发、保存失败/并发导出/重试、归档和清空历史保护、计划/删除/隐藏、畸形存储、导出/重载/账户注销。原群权限、后端契约、通话、投票、SQLite 快照、账户生命周期/通话清理、自动删除、历史、接听设置、私密置顶及会话归档等回归通过。共 17 个冻结命令通过；实际 be43d37 主程序重新对接当前服务完成浅色 SQLite 与深色 JSON 私聊确认/PinBar渲染，查看两张代表帧，证明当前服务兼容既有桌面链路，不证明群组 UI 已接通。

首轮测试复用设备 ID 被既有 device_id_taken 拒绝、将私聊 remove_conversation=true 用于群组被现有权限拒绝，均仅修正 fixture；群组改用实际支持的本地清空与独立归档接口，未为测试放宽产品权限。下一节点立即补纯 C++ 的通知接口/服务动作解码，再接实际群组确认框、服务行、本地 Pinned messages 与静默/静音策略，之后做完整整体回归。多置顶计数、未加载目标、旧置顶提示与完整页面仍开放；TASK-229 深色 drawer 外部 WASAPI 退出仍未验收，移动端第三阶段、Wallet 第四阶段。

## TASK-234 Qt 无关群组通知与服务动作 SDK

纯静态 client_core 新增 PinMessageAction(message_id, notify_members) 可选数据，覆盖 MessageResult、SyncedMessage 与 SyncedChange。可选 set_message_pin_notify 默认明确不支持，新传输只使用群组通知端点，不退回无通知语义的旧接口。私密置顶接口签名/请求及旧全局方法保持；私密与群组请求共用内部身份/目标/布尔意图确认，原 RPC 3 秒不改，异常结果不伪造成功。

新 pin_action_codec 沿用现有 schedule/call 解码方式：缺失/null 是旧数据缺省，出现时严格验证字段、布尔值与目标 ID；投影前递归验证形状，具体消息与增量再检查回复目标、独立事件 ID、silent 反向关系、删除/计划/通话冲突及群组上下文。畸形同步不会返回半份成功会话。账户导出作者条目可只携带动作引用，未错误要求导出具备完整投递字段。

候选与工作树各完成独立静态 Core 构建和七个步骤，包含新动作/通知、原私密置顶、会话接听、通话消息与通知规则单元检查；PreviewBackend 和 Qt 移动桥接/MOC 两边对象编译通过，未宣称完整桌面或移动 UI 构建。真实编译 SDK 对接 TCP JSON/SQLite：群组每边 80 场景、原私密每边 36 场景，共 232 个不同组合覆盖创建/通知/静默/动作、本人另一授权与未读、完整/分页/增量、旧全局取消、重复/重试/丢 ACK、严格身份/目标/动作冲突、旧 Provider 拒绝后无回退及持久化重载。

首轮并行批次四个 suite 均在某个 SQLite 登录阶段失败，尚未执行对应置顶操作，原失败完整保留。没有修改源码、二进制或时限；单项原样诊断通过，三个登录响应 712/82/83ms。随后只补跑失败和未执行的 79 项，串行全部通过，并复用最初成功的独立 manifest；237 个登录观察均成功，最大服务 dispatch 为 1968ms。上述观察没有确定最初失败根因，也不代表并行登录可靠性已验收，不能将初次失败标绿。新脚本 Ruff 和群组服务回归通过，候选服务模块实际从候选目录导入并留证。

下一节点立即把动作接入共享 Store/缓存、实际群组确认框与服务行，以及本地 Pinned messages 和静默/静音通知策略，再做真实窗口和整体回归。此处只验收 SDK，群组界面仍未接通。多置顶、未加载目标、旧置顶提示和整页验收继续开放；TASK-229 深色 drawer 外部 WASAPI 退出仍未验收，移动端第三阶段、Wallet 第四阶段。

## TASK-235 发送者通知策略与共享置顶提醒判断

按固定 7.4.4 源码，未静音会话可直接提醒；静音群组的置顶提及还要结合发送者的私聊通知策略和本机 Pinned messages 偏好。新增只读 notification_actor_policy_request，仅允许 sender_user_id，查看者始终来自当前授权。结果包含调用者自己的 enabled、revision 和 next_change_ms，不返回对方偏好、隐藏私聊 ID 或内容。复用既有通知分类、例外、旧静音和到期逻辑；隐藏私聊仍参与计算，没有私聊时使用临时策略上下文，不创建或重新显示会话，也不增加持久化表。

纯静态 client_core 提供默认不支持的可选类型接口，严格验证响应类型、当前 actor/SID、发送者、实际布尔值和有界整数；原 RPC 三秒保持。既有 notification_policy 新增消息级判断：未知策略等待确认、未静音会话无需发送者查询、静音会话只允许开启本机偏好的 notify_members 置顶动作再结合已确认发送者策略。该判断不改变会话的持久静音或图标，账户通知总开关仍单独执行。

候选提交与实际工作树分别通过九步 Qt 无关 Core 构建/单元执行，并各完成 PreviewBackend 与移动桥接/MOC 对象编译。两个真实 SDK 各完成 JSON/SQLite 52 个组合，共 104 项，覆盖策略拒绝、隐藏会话、畸形类型/身份/目标/数值、结构化错误、丢回执与原样重试。接口两边各通过两种持久化真实 TCP 检查，包含账户隔离、分类/例外/旧静音、受控到期、总开关、隐藏不重开、无私聊不新建、删除用户与重新加载。群组/私密置顶、通知规则、会话接听、账户生命周期、静音发布和自动静音回归通过。候选与实际源码分别验证，源码哈希冻结，保留用户预览程序。

这里完成的是实际界面所需输入和共享决策，尚未接入群组确认框、Store/缓存、服务行及异步发送者缓存；下一节点立即继续这些实际桌面流程并做完整构建和整体回归。原 TASK-234 并行 SQLite 登录失败根因仍未知，本节点串行通过不能替代并行可靠性验收。多置顶、未加载目标、旧提示、整页验收及 TASK-229 深色 drawer 外部 WASAPI 退出仍开放；移动端第三阶段、Wallet 第四阶段。

## TASK-236 置顶服务动作共享存储与缓存

既有 Qt 无关 ChatStore 的 Message 末尾加入可选 pin_action，完整/增量/分页同步、MessageResult 和实时消息均保留类型。缓存继续使用现有格式及字符串转义，兼容旧数据缺省，并沿用动作 codec 严格检查类型、回复目标、事件独立性、silent 反向关系、群组上下文及删除/计划/通话冲突。缓存解码失败不发布半份模型；实时推送在消息及未读更新之前拒绝畸形动作或未知/非群组会话，等待权威同步。动作随消息墓碑清除，旧推送/同步不能复活；服务动作也不能成为待重试的本地文本意图，不另建客户端存储。

新增持久 Core 检查覆盖完整/增量/分页/结果/推送/缓存、损坏解码原子性、引用转义、共享视图与独立副本、墓碑、旧文本兼容及账户隔离。首轮测试错误地把正在阅读的会话期望为未读，明确设置非激活视图后保留原断言重新构建；失败记录留存。第二轮编译及新检查通过后，辅助运行器错误地直接调用需要 host/port/mode 的既有 SDK 程序；保留该失败，源码和二进制不变，使用其原有真实联调入口完成文本发送和删除测试，没有删除原有测试或改变产品时限。

最终候选提交和实际工作树分别完成 13 个构建/检查步骤，含新存储检查、请求缓存、通知策略、群组/私密置顶、会话接听、通话消息和通知规则，以及原文本发送 17 项真实 SDK 检查和原删除权限/回滚/独立服务进程恢复/九种真实 SDK 场景。两边 Qt PreviewBackend/移动桥接/MOC 对象编译通过。扩展后的真实群组 SDK 将完整/分页/增量数据送入 Store 再缓存重载，并处理真实对端推送；JSON/SQLite 正常、丢回执、旧 Provider 拒绝及 full/page/delta 畸形响应六种组合，两边共 24 项通过。使用原 RPC 三秒与 SDK 子进程 120 秒，源码冻结且用户预览未动。继承 Python harness 的旧 manifest 仍描述更窄的无 Store 边界，外层证据明确记录新编译探针扩展的实际 Store/缓存覆盖，未冒称旧测试已有此证明。

下一节点立即接通实际群组确认框、服务行和本机 Pinned messages/异步发送者策略，随后真实 Qt 构建、页面渲染及最终整体回归。当前仍不是完整群组界面或完整桌面/Python 验收。多置顶、未加载目标、旧提示、整页验收及原并行登录原因和深色 drawer 外部退出继续开放；移动端第三阶段、Wallet 第四阶段。

## TASK-237 群组置顶确认、服务行与实际提醒

实际群组确认框已使用独立 set_message_pin_notify 路径，保留用户的 Notify all members 选择并在请求中冻结；成功后读取真实增量，补上原授权不会收到推送的本人服务动作。丢失或畸形回执只在捕获游标之后，找到同一发送者/目标/通知选择的服务动作及确认置顶状态后才认定成功；不以旧动作、其他人的动作或旧全局接口充当成功。保留当前 Provider、UID、SID、generation、目标、所选聊天及活动模态层检查，取消/过期/遮挡不发送；服务端拒绝保留选择供重试。私聊仅自己/全局及直接取消置顶流程保持原行为。

时间线按明确 pin_action 显示居中服务行，普通文本不获得服务身份；正确分离普通消息分组、头像和尾巴，并使用相同几何进行发送者/目标链接命中测试。发送者打开当前真实用户资料，目标沿用已加载或历史定位路径，重新渲染会取消旧按压。共享格式器提供文本、媒体、Loading/删除、Unicode 16 字符规则及保护文本/HTML 转义，并复用于时间线、列表预览、通知与复制文字，避免列表原始动作文本或重复发送者。服务消息不提供编辑/转发/重置顶/表情和普通 Reply；删除仍由现有规则决定。

Pinned messages 已成为真实本机偏好。Qt 专属 ActorPolicyCache 复用已验证的本人发送者策略接口，合并请求、限制条目/并发、按通知版本和到期时间更新、失败冷却重试，并检查账户/SID/generation/QPointer；未知策略不假定允许，也不创建或显示隐藏私聊。真实提醒复用纯 Core 的消息级决定和账户总开关，确认前不提前消费通知；静音群只在开启本机偏好、notify_members 且发送者未被静音时获得提及例外，会话本身保持静音。静默消息不播放声音，未静音会话仍可显示横幅。

候选 Qt 支持/模型/原生探针对象、文字组件，以及实际完整 Qt 6.11.3 桌面/定位检查分别通过，最终七步构建全部成功；不是候选完整 Root 构建声明。最终冻结源码的 17 个检查通过：群组和原私聊各六种浅色 SQLite/深色 JSON 正常、丢回执、拒绝重试真实窗口场景；候选 Qt 策略两种实际存储；PinBar 五项源码检查、新脚本 Ruff、原 Calls 全量预览及原整体回归。群组覆盖实际可见开关、取消/过期/遮挡、服务行导航、本人其他授权/对端、重复不增历史、持久化重载、隐藏发送者静音及真实横幅；静音静默被抑制，未静音静默有横幅。八张最终实际帧已检查，测试专用 INI 隔离且修改的偏好仍恢复。实际窗口均为真实 Qt Widgets 的 offscreen 渲染和鼠标事件，不等于人工 Windows 桌面验收。

原 Calls 预览按原 720 秒自然退出，整体回归维持原 300 秒及 require-native-audio，完整 130 场景和原生音频要求通过。未关闭、覆盖或附加用户保留的预览程序。最初 v1 正常窗口与 v2 丢回执诊断保留为旧版本证据；源码交叉核对修正了增量事件名，查看实际帧发现并修正重复发送者/列表文本，且实际开关测试先滚动到可见区域。这些诊断不替代最终 v3 验收。

下一节点继续服务端权威置顶元数据/列表、共享 Core/Store 及实际 PinBar/旧置顶提示，整条功能一起完成。现有 PinBar 仍选加载历史的第一条置顶；五项旧源码检查仅证明连接，不能作为 7.4.4 多置顶/未加载目标的对齐证明。参考 PinnedTracker 的 count/index/稀疏数据及 PinMessageBox 的旧目标判定，不从公开不透明 ID 或加载子集猜测；Saved ID 还包含随机值。原 TASK-234 并行 SQLite 登录失败根因、TASK-229 深色 drawer 外部 WASAPI 退出继续开放；其他整页及完整桌面/Python 验收尚未完成，移动端第三阶段、Wallet 第四阶段。

## TASK-238 权威置顶列表、导航、搜索与条件清空

新增 message_pins_request/response 与 message_pins_clear_request/response，查询覆盖不透明消息锚点、前后页、数量上限、正文/发送者、日期和结果 token。服务在既有计划/过期维护后使用统一消息事务锁，复用查看者可见历史及描述符；目标权限和旧消息事实由 Python 判断。条件清空只处理当前查看者可见的置顶，隐藏的对方私密记录不被误清；数量/token 冲突、提交后丢 ACK、重复空清空、保存失败回滚与持久化重载均有真实路径证据，未添加平行权限或置顶存储。

Qt 无关 client_core 的可选强类型接口严格检查当前 actor/SID、十项查询回显、真实布尔值、范围、唯一消息、位置、游标和 token；不支持的 Provider 明确拒绝，不回退为本地猜测。派生置顶集合独立于普通同步及历史游标，桌面使用此集合与现有来源捕获、历史导航及媒体/删除/转发处理器。另一授权连接的已听推送会触发权威置顶刷新；回执会增加服务变更序号，不另建客户端权威读状态。

候选与工作树纯 Core 各十步、60项实际 SDK 和五项服务回归通过；复用前逐文件核对实际 Core/传输/Python 输入未变。实际完整桌面及候选组件分别验证，原整体130/130和原生音频要求通过，Calls全量预览通过。新窗口场景七种完整通过；剩余SQLite正常场景操作与独立一致快照的服务重载验证通过，原退出检查因外部Qt/WASAPI等待失败，仍不计完整通过。群组两项、Saved媒体/音频的退出也保留未验收；原始失败、线程栈与单独回读边界保留。JSON/SQLite为实际服务路径；丢回执/损坏响应/受控并发和保存失败注入为fixture-only；固定7.4.4规则、默认不支持及资源来源为source-only。没有新增表或把通用存储codec检查冒称真实PostgreSQL联调。

后续继续按功能贯通桌面、共享Core、API和数据。D-01账号未读展示先核实既有后台会话/通知规则/计数输入，缺UI不代表缺API；完整桌面与服务、官方协议兼容仍开放，移动端第三阶段，Wallet第四阶段。


## TASK-239 ordinary account drawer unread presentation

Collapsed other-account and expanded per-account badges now project the existing authoritative account unread/mark and notification models. Tray and drawer reuse per-store mute classification and aggregation, preserve active-account exclusion, measured source badge/header geometry, count preferences and live mute expiry without recreating a popup. Real retained-account native badge/policy/read cases are extended; validation results are recorded after execution.

Source unreadWithMentionsBadge additionally requires a durable viewer-specific unread-mention projection, absent from the current service/Core contract. That vertical service/data/UI follow-up remains open; ordinary unread presentation is not full mention parity. See [account unread badges](../development/account-unread-badges.md). Full desktop/service acceptance remains open; mobile stage3 and Wallet stage4 follow.


TASK-239 bounded verification passed: actual Qt6113 full build/four units, isolated candidate Root/components, five real TCP/SQLite native account scenarios (two with cold restart) and two existing unread service regressions. Overall regression remains unaccepted: initial native operations completed but original300s exit failed in Qt WASAPI; the unchanged retry exposed a real peer-profile avatar rendering race. TASK-240 must repair cache-to-profile invalidation and rerun affected/overall checks. This is not an all130 pass or an external-only failure. Active account rows have no unread badge. See [account unread badges](../development/account-unread-badges.md) for fixture/frame/process boundaries. Service/Core protocol inputs and the protected preview stayed unchanged; mention projection, account-row identity/context actions and full desktop/service acceptance remain open.


## TASK-240 current profile avatar refresh

The real overall regression exposed a missing profile consumer of UserAvatarImages cache invalidation/completion. The current visible user profile now repaints through the existing scoped lookup; pending/private emptiness still hides older manual pixels. Original publication/withdrawal assertions remain, with explicit fixture-only cache ordering and actual metadata/attachment refetch plus two retained frames. No new service/Core authority or protocol is introduced. See [profile avatar refresh](../development/profile-avatar-refresh.md); execution results follow after verification.


TASK-240 bounded verification: actual Qt6113 full worktree build/four units and independent candidate Root/components compiled. Serial JSON/SQLite user-avatar metadata and photo-privacy service regressions passed; initial concurrent login/register socket timeouts are retained, with cause still unestablished. The original native overall main-window sequence now completed every assertion, including the previously failed public peer photo, explicit cache invalidation/refetch ordering and real privacy withdrawal. Actual pending/restored full-window frames were inspected. Overall process exit still failed the original300s bound in captured Qt WASAPI probe shutdown. Parent post-process/130-scenario checks remain unaccepted, not a130/130 pass. No audio/deadline/assertion bypass, cache fallback/authority change or preview overwrite. Remaining menus, mentions, full desktop/service, mobile3 and Wallet4 continue.


### TASK-241：群组提及纵向接入

已接入服务端稳定收件人、独立文字回执、共享 Core/缓存、账号菜单与侧栏提及、实际可见文字回执和媒体回执衍生状态。JSON/SQLite、独立 Core/SDK/Qt 控制器、明暗主题真实窗口均有对应校验入口；窗口场景同时覆盖当前会话与其他会话的媒体回执，并核对文字请求不含语音。提及导航、输入选择器与账号菜单的全部已读操作分别跟踪；本节点不表示全部桌面或 Python 服务端阶段完成，移动端为第三阶段、Wallet 为第四阶段。详见 `docs/development/message-mentions.md`。


### TASK-242 account and archive read-all

Account context read-all and Archive now share a Qt-free bounded executor using existing Python history/read/preferences APIs. Actual per-chat ACKs settle in the owning retained AccountSession; no media/mention contents receipt or optimistic unread clearing. Source744 message threshold/mute/archive rules are recorded in `docs/development/mark-all-read.md`. Actual Qt6113 desktop and isolated Core builds, separately compiled candidate desktop components with final source-hash reuse, JSON/SQLite Core integration, light/dark native menus and archive regression passed. The resumed original overall regression exited normally with130/130 and required native audio under the unchanged300s application bound. This bounded feature does not complete remaining account context commands, cross-account windows, full-page pixel acceptance or the whole desktop/service stages.

### TASK-243 account identity and activation context

The account menu now offers authenticated own-email copy and inactive Activate
independently of ordinary unread. Copy uses the original retained provider and
rejects empty/foreign/failed or locked/retired results; Activate reuses the existing
row switch and draft ownership. The existing Python private profile API supplies
the required data, with no duplicate endpoint or identity store. Actual Qt6113
app/Store/passcode, isolated candidate components and candidate-service native
scene, light/dark identity/error/lock/activation/zero-unread cases, original
read-all/archive/cold switch and profile/email service regressions passed. The
original overall exited normally130/130 with native audio and unchanged300s app
bound; see `docs/development/account-context-menu.md`. Independent windows,
inactive logout and whole desktop/service/full-page acceptance remain open.

### TASK-244 inactive-account durable logout

The inactive account's attention Log Out action now captures its own connection,
UID/SID/scope and registry identity, uses the existing confirmation/session-end
controller, and settles only authoritative termination. Pending activation/recovery
is fenced; lock cannot discard a committed end, and existing pending catalogue
forgets flush on unlock. No new backend endpoint or credential store is introduced.
Independent review found a live-row defect and the v1 real native run reproduced
it. Canonical live-row refresh repaired it; independent re-review and final v2
actual/candidate builds, ten light/dark logout cases, candidate-service scene and
seven existing native account/menu/archive cases passed normally. Store26/26,
passcode, TCP JSON/SQLite/Qt-free session-end and four current-signout regressions
passed. Original overall130/130 exited normally with native audio and unchanged300s
application bound. Original failure and capacity/pre-unlock abrupt-restart gaps
remain explicit. We remain in stages one and two: complete desktop and Python
service acceptance are unfinished. A passing existing130-scenario regression does
not establish complete source-function, interaction or full-page parity. See
`docs/development/account-context-menu.md`; independent windows and remaining
desktop/service work continue before native mobile stage3 and Wallet stage4.

### TASK-252 ordinary primary draft Quit integration

No Python endpoint, wire field, permission rule or authoritative data store changes
in this milestone. Existing draft save/list APIs and SQLite remain authoritative.
The Qt-free client account store now retains versioned local ordinary draft intent,
including dirty clear tombstones, inside the existing protected device cache.
Exact-version ACK clears only that revision; failures retain intent for later retry.
Successful cloud lists update clean records and absence, while failed lists can
restore clean or dirty local records. This is device recovery, not cross-device CAS.

Final native Qt 6.11.3 Quit/cold-restart cases check original authorizations, actual
composer restoration before allowing cloud retry, and independent fresh SQLite
objects. Sixteen cases passed across both themes, including genuine cold list RPC
failure, refusal, offline input, clear, lock and cancelled local write failure.
The service stays live between these Quit phases. Existing protected Outbox cases
separately restart owned client and service processes and verify durable messages;
their no-effect field means no message-send/receipt/message effect. A later ordinary
draft save after releasing the file fault is allowed. Closing the checker's own
QFile reader corrected an extended Windows denial without weakening original
message, protected-cache, composer or toast checks.

Actual working-tree acceptance and isolated candidate verification are distinct:
changed Qt OBJECTs compile separately; candidate portable Core independently links
and runs against candidate Python over owned TCP/temporary SQLite without Qt DLLs.
Eight component/check commands, 44 affected regression commands including four
Outbox cases, fourteen inspected frames and the original overall 130/130 with
native audio and unchanged 300s bound passed. See
`artifacts/quit-drafts-final-review-v8.json` for hashes and retained failures.

Unfinished service requirement: empty/blank Reply drafts must retain a valid reply
target through save/list and durable reload; current blank-text removal drops it.
Formatting alone must still allow blank ordinary drafts to clear. This needs API,
permissions, rollback, JSON/SQLite and actual desktop/cold-Quit tests next. Independent
Archive draft ownership/durability and complex compose/conflict rules also remain
mandatory. No complete desktop/service or full-page acceptance is claimed; native
mobile stage three and Wallet four follow completion of stages one and two.

### TASK-253 empty Reply null semantics and durable integration

DraftsService now clears blank text only when reply_to_message_id is empty.
Empty/blank Reply contents retain their exact text, target and valid formatting
through the existing save/list wire fields and JSON/SQLite representation. Blank
ordinary drafts still clear even with formatting. Existing account/membership,
target resolution, message-send policy and transaction implementation are preserved.
The four-case before probe confirms actual dispatch/fresh storage reload target loss;
the repaired service suite passes 9/9 with original credentials, account isolation,
membership/auth failures, clear/save-as-clear rollback and cancellation. Generic
formatted replacement rollback remains separately covered; the new fault cases do
not establish every possible Reply replacement. Full Unicode whitespace parity
is also outside these bounded cases.

The existing Qt-free model/codec and transport preserve empty Reply data. Portable
tests now verify exact empty/blank text and target, shared ownership, stale ACK
against newer cancellation and old-cloud resurrection prevention. Main/header
required no change. Sixteen real native cases cover both themes, accepted/refused
save, protected local cold recovery, explicitly fresh-chat-cache cloud recovery,
actual Reply/Cancel controls and fresh SQLite reconciliation. Exactly one real
seed message is required; saving empty drafts and cancelling cannot create another
message. Native cancellation covers empty/blank text; nonempty ordinary text after
Reply has API coverage. The service stays live across Quit client processes.

Original Quit16, nine component/check commands, ten affected regression commands
including original protected Outbox4, ten inspected frames and final original
overall130/130 with native audio/unchanged300s passed. Outbox separately restarts
owned client/service processes. Actual Qt6113 full application validation and
isolated candidate verification are distinct: changed native OBJECT compilation,
unchanged Root/header exact prior hashes, independently linked portable Core with
candidate Python owned TCP/temporary SQLite SDK and candidate draft9 checks. No
separately linked candidate Qt application is claimed. Documentation alone changed
after frozen acceptance; see `artifacts/empty-reply-final-review-v1.json`.

Archive composer durability and window/draft ownership still require source-backed
design and integration. Complex compose/cloud conflicts, remaining service/media/
account/full-page/CI acceptance and stages one/two stay mandatory before native
mobile three and Wallet four.

## TASK-254: Archive ordinary input through existing durable service APIs

Unique Archive input now uses the existing typed draft APIs, shared Qt-free local
revision state, protected cache and accepted account runtime. Service permissions
and durable data remain Python-owned. Normal same-history navigation reuses its
accepted presenter; it does not create a per-window draft database or new service
namespace. Exact local original-request associations express consumption versus
protection of an independent primary input. They survive cold retry, reject
nonce/mode rebinding and lose authority on newer input/ABA/Cancel/accepted cloud
replacement or matching local outbox removal. Optional protected-cache fields are
device intent metadata, not service authorization.

Actual before failures and corrected source hashes are retained separately. The
current Qt 6.11.3 working tree passed nine component/check commands including service draft9,
legacy2, Archive send14/ordinary Quit16/empty-or-blank Reply16, original primary
Quit16/Reply16, broad44 commands including protected Outbox4, and original overall
130/130 with required native audio and the unchanged 300s application bound. Native
proofs check original authorizations, actual Quit/cold UI and fresh SQLite objects.
The service remains live across Quit; Outbox separately covers owned client/service
process restart. New Archive send cases use an independent one-member group; every
private optimistic-send/media branch is not independently accepted here. Removal
revocation has portable counterexamples and source UI-route inspection, without a
new separately executed Archive Remove native scene.

The exact isolated candidate independently compiled Root/native/conference/runtime/registry
OBJECTs and separate test objects. Portable Core independently linked and ran with
candidate Python TCP/temporary SQLite SDK checks, no Qt DLL dependency and candidate
draft9/9. This is separate from the actual full Qt application runtime; no independently
linked isolated Qt application is claimed. All ten sources were frozen during validation;
the final delta is documentation only and all seven code hashes match both snapshots.

At this checkpoint the authoritative cloud-clear policy was still incomplete: text sends cleared
the current draft on non-replayed success. Client protection reasserts an unchanged
primary as a new dirty version after strict completion, but cannot establish the
reference's explicit `clearDraft` behavior or cross-device conflict/CAS parity.
The next mandatory vertical must add an explicit policy with confirmed capability,
immutable original outbox options, strict Boolean validation, default-true receipt
compatibility and real TCP/JSON/SQLite verification. A supported false policy must
preserve cloud data directly without a compensating upload; media paths must not
silently drop a shared option.

Eighteen current frames were inspected; full reference pixels, the before-Retry
delivered/failed-local duplicate presentation and the confirmed group-header
singular/plural discrepancy remain unaccepted. Then complete Forward/Viewer payload
handoff and remaining desktop/service/peer/media/account/full-page/CI acceptance.
REQ-5/MB-7 and stages one/two remain open before native mobile three and Wallet four.
See `artifacts/archive-drafts-final-review-v10.json` and
`artifacts/fullpage-member-count-parity-gap.md`.

## TASK-255: Explicit text cloud-clear policy

Python text DTOs and direct service boundaries now validate strict Boolean
`clear_draft`, default true. An exact-user account features response advertises
`text_send_clear_draft_supported`; capability does not authorize membership or
Reply access. False first commits and replays preserve cloud body, Reply target,
formatting and timestamp without a compensating upload. Default true retains the
existing conditional clear and post-commit error handling. Message/receipt storage
is still atomic under its existing transaction; this adds no message-plus-draft
transaction or cross-device CAS guarantee.

Receipt fingerprints include only the non-default false policy, so prior true
receipts and omitted/explicit true calls remain compatible without schema changes.
The Qt-free Core and protected account cache retain the original option with its
keyed intent. Retry confirms false support and the same user/session before sending;
missing/malformed/foreign capability refuses before message effects, without changing
the option. Strict false completion unlinks preservation without changing local
revision/dirty state. Clean full-list absence and dirty-input precedence remain
explicit, while original true keeps its legacy compensation.

Real TCP/JSON/SQLite service30 and portable SDK27 passed, including actual service
process replacement in the service suite, original credential recovery and actual
SDK user/session rebinding. Native8 across both themes checks protected client-cold
retry, original true after capability upgrade and original false refusal/recovery.
Capability transitions are response fixtures; these native cases keep the service
live. Original protected Outbox4 separately replaces client/service processes.
The 64-command regression chain and original overall130 with required native audio
and original 300s limit passed. PostgreSQL live, all private/media branches and
physical/mobile paths are not accepted by these checks.

Ten current native frames were actually viewed. Refusal is readable and its own
toast disappears immediately after successful Retry without changing draft data.
Uncertain canonical/local duplicate presentation and the known group singular
grammar still require full-reference acceptance. Complete shared-media policy is
mandatory next: media false currently fails explicitly before upload/progress/model
effects, rather than silently accepting an unimplemented option. Continue complete
Forward/Viewer action handoff and remaining desktop/service/compose/account/pages/CI;
REQ-5/MB-7 and stages one/two stay open before native mobile three and Wallet four.

TASK-256 adds a separate optional media policy after that text-only milestone.
Configured init accepts strict Boolean `options.clear_draft`; absence and false
preserve, while true consumes only the original init-time draft after successful
completion. Actor-scoped capability and immutable SDK/desktop upload intent fence
explicit policies. Pending-cache metadata is restricted to owned local attachment
rows and is removed on acknowledgement/deletion. It does not persist upload bodies
or authorize automatic Retry of an uncertain send. Main-directory API/SDK checks
pass 50 cases (32 API, 18 SDK), including fractional-size acknowledgement rejection.
The actual complete Qt 6.11.3 app builds; four native light/dark supported/legacy
file-sheet Send cases pass with protected-cache settlement, a newer second-device
draft and SQLite reload. Eight current frames were inspected after correcting a
show-time caption layout defect. These media cases keep the service process live;
capability withdrawal uses a declared response fixture. Existing text, drafts,
attachments, scheduled attachments, protected Outbox, recurring sends, account
switching and supported/legacy Archive draft regressions pass. The recurring
harness selects the actual named visible chat model, retaining original waits and
outcome assertions. The exact indexed candidate separately builds the Qt-free Core,
passes the same 50 API/SDK checks and Core/cache test, and matches all indexed files.
The actual full working-tree app passes the original overall 130/130 with required
native audio, Qt 6.11.3, unchanged 300s bound and explicitly recorded Python exit0.
The final test-script lint refinement was reverified with the candidate binary;
final docs are the remaining non-executable delta. No isolated full Qt link is claimed.
Outside search work is retained as a review candidate, without importing old
interfaces or transferring its separate ledger's completed states.

TASK-257 continues the local media admission boundary. The existing project path
ignored the pending-cache save result; the unchanged 567bece product with a new
native fault probe actually closed its file sheet when cache writes failed.
The desktop now checks that save before upload counters or worker creation,
retires only its own new unsent local rows and retains the sheet/prepared data
with visible storage feedback. Existing local deletion preserves shared account
bindings; no service/Core/schema or permission change is involved. Configured
cache failure is refused, while explicit cache disabling retains its documented
non-durable behavior. Actual native8 passes: four supported/legacy, light/dark
cache-refusal/recovery cases and four normal media cases. Exactly its new local
row is retired and absent from the actual chat model; protected backup, shared
binding, caption/Reply and other-account input survive. Existing single-upload
assertions remain, with active row counts excluding allowed deleted tombstones.
Eight current frames were inspected. Fresh authorized domain reads confirm exact
original file bytes in all8 retained SQLite databases; the permanent parent driver
adds this check and its updated end-to-end case passes. No service PID restart or
additional TCP fetch is inferred from those fresh database reads.

The actual optimized full Qt6113 application and indexed candidate Main/native
probe objects pass separately; candidate objects use Release defines with /Od and
copied/hash-checked generated includes, not an independent full Qt/MOC link.
Every indexed candidate file matches. Account switching, Archive supported/legacy,
protected Outbox and recurring native regressions pass; original overall130 with
required native audio, unchanged300s and explicit Python exit0 passes. Core/SDK/
service sources are identical to567bece, retaining their earlier verified proof.
All original failures remain. Durable media body/Retry and remaining REQ5/MB7,
desktop/service/fullpage acceptance remain open before mobile3 and Wallet4.

TASK-258 adds preserving media-once API/portable SDK identity on the existing
receipt and attachment/message transaction. No new durable table or client-owned
permission is introduced. Every once upload step carries the original actor/key;
ephemeral buffer IDs are random across service lifetimes. Matching committed
replay returns current visible media without new durable or notification effects.
Reliable media clear=true is refused; ordinary policy remains compatible. The
shared fingerprint encoder, receipt guard, delivery mapper, SDK feature check,
JSON integer reader and network/upload fixtures reduce duplicate implementations.
Actual and independently built exact-index candidate each pass41 named checks
(API18, SDK22, one seven-vector legacy fingerprint check). Final once routes
reject non-object payloads with structured errors; actual PID replacement loses
partial upload buffers without crossing sessions and retains committed receipts.
Legacy media50, text SDK27/receipts30, contact/forward and connection6 pass;
candidate also passes legacy media50/text27, recurring and both mention tests.
Both SDK binaries import no Qt. Actual optimized full Qt6113 builds, passes11
targeted native commands and original overall130 with required native audio,
unchanged300s and explicit process exit0. Six current frames were inspected.
Candidate Core/SDK links independently; no candidate full Qt link is claimed.
This does not accept native durable media bodies/Retry or complete either stage.
Uncommitted buffers retain the existing active-upload limits and have no new
expiration/cancellation guarantee; client recovery and service cleanup remain open.

Current roadmap: finish Windows desktop and real Python service first, considering
Linux/macOS portability with independent platform verification. Stage3 covers
mobile and Web; stage4 is Wallet. Discuss their scope after stages1/2 are complete.

TASK-259 prepared-media recovery extends the existing typed
outbox, account settlement, protected cache publication and ordered worker.
Original bytes remain device-local encrypted data, with no service permissions
or remote durable state moved into Core. Service upload buffers now expire after
15 minutes of inactivity; accepted chunks refresh activity, and valid init
reclaims expired slots before existing limits. Wrong actor/key/mode cannot
mutate or refresh another buffer. This adds no daemon, cancel RPC or durable
upload-buffer schema. Accepted native sends preserve encrypted original content
and intent before transport; cold Retry never downgrades or reads a newer input.
Only a durable snapshot permits ordinary body retirement; failed admission
discards only its newly published bodies. Actual file reads are bounded.

Actual and complete exact-index candidates pass Core/account checks and43
media API/SDK checks. Independent candidate Core/SDK and full-project Qt cache
targets link separately. Both cache targets pass original migration and new
binding/corruption/rollback/retirement checks. Actual optimized Qt6113 passes15
targeted Windows commands, including light/dark cold media recovery, inactive
owner settlement, legacy/cache refusal, old text, switching and recurring sends.
The original overall130/native audio/300s passes using its original offscreen
conditions. A separately forced-Windows overall fails at Stories video playback
and is retained as an unaccepted variant. No whole-stage, full-page or other-OS
acceptance follows from this local milestone.
The prior committed desktop binary also reproduces the same playback failure
against the current service in that Windows variant; its follow-up stays open.

### TASK-267：普通贴纸自动回复（局部验收）

Greeting/Away 复用手动模板的规范资源读取、独立附件准备与既有消息事务。
输入、自动回复、附件映射和请求回执一起保存；定时输入仅在实际释放时触发。
模板拥有权读取持有账号与持久化锁，不在聊天锁后获取目录锁。规则保存的并发快照
问题已用真实失败复现并修复。提交后的通知故障保留已提交附件，可由普通同步追平。
当前与完整隔离候选的 JSON/SQLite/附件目录 API 检查通过，包含丢失回执、真实撤包
竞争、保存与写文件失败、定时释放、活动模板编辑及重载冷却；Core 实际进程更换
也通过，实际进程用例是富文本加 WebP；三格式服务对象重载是另一组证据。
测试 Premium、媒体和时钟是显式夹具。优化 Windows Qt6.11.3 程序的浅深色原130条
回归均通过，保留原生音频和原300秒期限；两轮驱动退出码均0，严格数据库断言通过。
规则页与三张时间线截图各主题逐张查看，共八张；它们是离屏渲染，动画另有实际帧
变化断言。最终日志、程序哈希和候选边界见消息发送文档及执行计划。完整候选与
工作树2577个跟踪文件一致，Core 两者完整链接运行，候选桌面仅修改对象编译。
由同一代理审核，不将局部证据计为完整页面、任意媒体或任何平台总体验收。

### TASK-268：GIF/GIFV 模板局部验收

模板通过已有规范 GIF 目录与 SDK 读取器创建账号私有媒体；不生成隐藏消息或
Saved GIF。源消息删除或取消收藏不撤销模板，说明编辑保持资源身份；最后引用
删除后撤销私有读取并清理文件，已发送副本沿用独立普通附件生命周期。私有读取
检查拥有权、长度及 SHA-256；导出仅含公开元数据。账号删除在持久化提交后清理
脱离文件。复用手动/自动批次、请求回执和通知提交边界，没有新增表或迁移。
自动读取不在聊天锁后取得目录锁；Core 仍独立于 Qt。

当前与完整候选的 JSON/SQLite/物理文件 API 分别通过，包含 GIF/GIFV 富文本、
权限/版本/尺寸、20条混合消息、源生命周期、并发快照、写入与保存失败、丢失回执、
通知故障、定时释放、冷却、导出及最后引用/账号清理。Core 两次实际进程链通过：
当前23956→10276，候选11424→27956；该用例是静态 GIF 字节，原生 GIFV 动画另验。
凭证保留、首次进程 Premium、编码媒体、时钟与故障是明确夹具。

最终优化 Windows Qt6.11.3 程序的浅深色原130项均通过，两轮驱动退出0，原生音频、
原300秒期限及严格数据库断言保留。看图发现的带说明 GIFV 文件行重复问题已在
共享布局修复，真实代理矩形与普通文件反例同时通过；修复后两主题重新整轮通过。
每主题8张最终截图逐一检查，共16张；有非目标媒体的暂时加载状态，不据此宣称
完整整页通过。详细日志、失败记录、程序哈希和候选对象编译边界见消息发送文档。
同一代理审核；照片/文件/内联机器人、完整 Business、实机与其他平台及阶段总体
仍开放。桌面完成后才讨论移动端与 Wallet。

### TASK-269：本地单张照片模板（Windows 功能验证）

单张本地图片经 Qt 准备/编辑为规范 PNG：不超过 8 MiB、单边 4096、长宽比 20，
富说明不超过 1024 UTF-16 单元。照片模板直接进入账号私有媒体池，媒体、引用、
实际完整字节指纹和回执在原功能事务提交，不建新表或隐藏聊天/Saved 中转消息。
普通聊天和模板复用上传缓冲/额度/顺序/超时，完成中仍占额度；Core 保持无 Qt。
手动及自动回复生成独立普通附件；删除最后模板引用不删除已发送副本。

当前和候选的 JSON/SQLite/附件目录用例均通过：元数据/说明拒绝、实际写文件后
失败与并发保存回滚、权限/导出、跨用途/操作键/账号、真实过期、完成中额度、
实际已提交回执丢失与同键重传、尺寸/比例边界、20 条容量与富说明编辑、末引用
清理及删除后重试。账号删除失败保留真实照片/文件/缓冲；成功只清理目标账号，
另一账号的照片和待完成上传仍可用。原混合自动回复加入照片，优先级、定时释放、
冷却、活动编辑、故障和独立副本等原断言保留。普通媒体 21 项、原 Stories/生命周期/
QuickReply、普通附件 23 项（22 个 SDK 场景加指纹夹具）与草稿 API/SDK 50 项通过。

当前/候选 Core 完整链接运行，并实际替换 Python PID 验证回执、权限、照片替换、
删除重试和旧文字/贴纸/GIF；详见消息发送文档的哈希与 PID。最终优化 Windows
Qt 6.11.3 浅深色驱动均退出 0，原 130/130、原生音频与原 300 秒期限保留。新增
真实选择/取消/旋转/保存/说明/完整图片复制、错误回执锁定重试、手动/Away 发送、
满 20 条时编辑及仅清理临时消息的检查均通过。每主题 20 张最终图片逐一查看，
共 40 张。图片是局部视口，部分非目标媒体加载中，手动时间线的时间脚注有局部
裁切，不据此宣称整页通过。初次旧计数、测试悬空引用和真实满额编辑缺陷的失败
及修复证据均保留，没有以旧运行或旧图替代最终通过。

完整当前/候选 2590 文件一致；候选桌面仅七个修改单元对象证明，实际桌面是优化
完整链接运行；审核由同一代理执行。服务 PNG 结构/尺寸读取不是完整图片解码。
普通文件/相册/视频模板、模板照片查看器、内联/自定义表情、完整 Business/整页/
实机/Linux/macOS 和第一第二阶段总体仍开放。桌面完成后才讨论移动端与 Wallet。
