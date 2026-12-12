# 架构基线与验证顺序

2026-11-29 用户确认：先稳定关键架构并验证真实业务链路，再扩大 UI 实现。本文区分现状、目标和待验证项；不表示架构或产品已全部验收。

## 当前优先级

1. 建立模块职责、依赖方向、数据契约、请求生命周期和独立构建基线。
2. 验证真实链路：登录 → 会话列表 → 发消息与接收事件 → 持久化 → 服务重启 → 恢复及增量同步；同时核对身份、错误、重试与重复提交。
3. 按业务模块完善公共逻辑、服务接口和桌面交互，再统一做桌面整页视觉验收。
4. 桌面与 Python 服务按完整功能同时开发、联调，分别保留验收检查点。桌面范围包括 Windows、Linux、macOS，当前优先 Windows；桌面完成后再讨论第三阶段移动端和第四阶段 Wallet。

基础服务需要提前进入真实链路验证。服务端完整验收仍是独立工作，不能等全部预览 UI 做完才首次联调，也不能用一条基础链路代替全部服务验收。原有桌面缺项清单全部保留；Wallet 继续最后处理。

先稳定职责、契约和兼容规则。具体类及实现目录随已验证的需求调整，避免先建设尚无消费者的完整框架。

## 已存在的基础

| 实现 | 当前证据 | 后续边界 |
| --- | --- | --- |
| [client_core](../../client/core/CMakeLists.txt) | C++20、无 Qt 目标；已有独立无 Qt 构建及单元验证 | 公共模型、状态、提供器契约和协议实现可复用；实际 Android/iOS SDK 编译仍需验证 |
| [ChatStore](../../client/src/chat/chat_store.h) | 桌面门面与 Qt Quick bridge 已复用同一状态模型 | UI 投影与控件各端拥有，避免再维护第二份权威消息状态 |
| [ChatBackend](../../client/src/backend/chat_backend.h) | 提供器门面与可选能力；正式工厂目前只支持 project | 保留有效门面，按真实需求拆内部职责；官方 Telegram 适配尚未实现 |
| [ControlPlaneClient](../../client/src/transport/control_plane_client.cpp) | 已有自有协议编解码及网络调用 | 线协议属于提供器适配；UI 不应自行复制协议序列化 |
| [Qt 辅助模块](../../client/cmake/SharedQtFrontend.cmake) | QtCore 文件、缓存和偏好，以及 QtGui 解码/播放等模块 | 可供 Qt 前端选用；不自动成为无 Qt 原生 SDK 的依赖 |
| [MobileChatBridge](../../client/src/app_mobile/mobile_chat_bridge.h) | 已共享 ChatStore，改用 ChatBackend 门面，并按 receiver/epoch 拦截过期结果 | TASK-85 的真实 host 生命周期检查已通过；transport 取消、资源上限与非 Qt 原生桥接仍需分别验收 |
| [桌面协调入口](../../client/src/app_desktop/main.cpp) | 同时包含页面、请求协调、草稿及不少交互测试 | 逐步提取可测试用例与请求生命周期；控件、文案和视觉投影保留在桌面层 |
| [Python 服务](../../server/server/app.py) | 已有认证、聊天、设备及其他服务代码 | 审核真实契约与状态行为后复用；不能因为 UI 使用预览就认定服务端不存在 |
| [状态存储](../../server/server/state.py)、[PostgreSQL repository](../../server/server/repositories.py) | 已有 JSON、SQLite 和可选 PostgreSQL 路径 | 按数据类别验证事务、重启恢复和覆盖范围；不能统一标成“持久化已完成” |

源文件存在、编译通过、隔离测试和真实端到端验证分别记录。例如 SQLite 的已有校验不能自动覆盖 PostgreSQL、所有服务数据或 C++ 客户端重启恢复。

## 独立聊天视图与账号数据

`ChatStore::fork_view()` 显式共用账号消息、删除记录和待发送 ID 分配，
各视图独立选择会话及阅读状态；普通复制仍是独立快照。缓存解码失败保持
所有视图不变，成功时原位更新共用数据。该模块继续不依赖 Qt，且不拥有
连接、系统通知或缓存文件写入权。具体约定见
[聊天视图所有权](../development/shared-chat-views.md)。

当前已有基于共享账号域的独立归档及主聊天窗口。实际代码复用
[`AccountSession`](../../client/src/accounts/account_session.h)、
[`ChatStore::fork_view()`](../../client/src/chat/chat_store.h) 和
[`Main` 窗口协调](../../client/src/app_desktop/main.cpp)；共享连接/缓存所有者与独立
选择/阅读视图分离。TASK-140/141/143/144 及 TASK-249、TASK-254 的局部证据记录于
[当前交付计划](desktop-ui-delivery-plan.md)。不能再根据早期说明把这项架构记作缺失。
这些有界证据也不代表全部窗口恢复、系统交互、整页或 Linux/macOS 已通过。

第一、第二阶段同时贯通 UI、共享核心、Python API、权限与持久化，并完成真实集成
测试；阶段编号不表示先桌面后服务。代码与文档必须相互印证，保持合理职责、简单
清晰的实现及一致风格；根据实际消费者提取共享逻辑，避免复制或无关全库重构。

## 目标依赖关系

下图表示职责方向，部分边界仍需从现有协调器中提取。

```mermaid
flowchart TD
    Desktop[桌面 UI] --> Cases[客户端用例与状态]
    Android[Android UI / bridge] --> Cases
    IOS[iOS UI / bridge] --> Cases
    Cases --> Store[公共 ChatStore / 模型 / 策略]
    Cases --> Ports[提供器及平台接口]
    Project[自有协议适配器] --> Ports
    Official[官方 Telegram 适配器：待实现] -.-> Ports
    Project --> Python[Python 认证 / 业务服务]
    Python --> Repository[仓储与持久化]
    Official -.-> Telegram[Telegram 服务]
    Platform[各端系统适配] --> Ports
```

- **公共 C++ 核心**：协议/业务模型、编解码、会话与消息状态、同步合并、可复用策略及明确的提供器接口。公共业务逻辑不依赖 Widgets、Quick、JNI 或 UIKit。
- **客户端用例**：协调状态、请求、重试和事件；不通过控件读写来保存业务真相。已有行为经过测试后再提取，避免一次改写所有控制器。
- **提供器**：将共同业务操作映射到自己的认证、线协议、ID、能力和错误。自有协议与官方 Telegram 协议独立；不能仅凭同名方法认定兼容。
- **平台适配**：文件授权、安全凭据存储、推送、通知、后台任务、音视频和系统打开方式。Qt 辅助模块属于可选适配，不强制原生客户端引入 Qt。
- **各端 UI**：导航、布局、输入、可访问性、状态投影和平台交互。通过命令与事件使用核心；系统差异仍会反过来检验接口设计。
- **Python 服务**：认证、授权、持久化数据与事件的权威。客户端传入的 actor、scope、能力或版本号均不能授予权限。

C++ 核心与 Python 服务统一业务契约，不要求共享实现语言。Android/iOS 原生源码以后按 [多端工程约定](monorepo.md) 独立存放；不承诺只替换一个接口就能复用上游全部 UI 与内部状态。

## 契约必须明确的内容

| 内容 | 当前实现/需要验证的规则 |
| --- | --- |
| 身份与账号作用域 | 会话凭证由服务端签发和校验；UI 切换账号后拒绝旧回调。提供器命名空间与账号 ID 分开定义，ID 作为不透明值传递 |
| 请求与错误 | correlation ID、超时、取消、重试、错误码及未知能力需要有明确语义；未知、不可用和空集合分开处理 |
| 时间与整数 | 逐字段记录秒、毫秒、天、取值范围及线格式。当前 account inactivity 使用天，消息调度使用毫秒；跨语言整数精度不能靠默认 JSON 行为猜测 |
| 消息状态 | 本地 pending ID、服务端 ID、规范 ACK、事件与历史合并规则明确；失败重试是否产生重复消息需真实验证 |
| 同步与分页 | 当前 C++ SyncCursor 包含 conversation_id、last_message_id、version；自有线协议另有 cursors/versions/history_limits/before_message_ids 映射。需要确认快照、增量、删除及游标失效语义 |
| 幂等与冲突 | MessageSendRequestPayload 已有可选 request_id；可靠文本 outbox 在缓存成功后传输，服务端按认证账号和请求标识保存回执并核对相同意图。实际 C++/Python 的进程重启、丢失 ACK 与重试已有验证，见 [缓存与 outbox 契约](../development/chat-cache.md)。该证据不自动覆盖所有媒体/批量操作；expected revision 是并发前提，不是授权 |
| 生命周期 | 会话 epoch、提供器所有权、页面/窗口销毁、取消与晚到响应统一处理；真实服务已提交的操作不能被界面误当成“已取消” |
| 持久化 | 区分客户端缓存、服务端权威数据、临时文件、可恢复 outbox 与运行时会话；分别规定事务、迁移、清理和重启行为 |

契约来源目前分布在 [C++ 模型](../../client/src/backend/backend_models.h)、[请求编解码](../../client/src/transport/request_messages.cpp)、[响应处理](../../client/src/transport/control_plane_client.cpp)、[Python 协议](../../server/server/protocol.py) 与 `shared/include/shared/protocol`。线 DTO、领域模型和视图模型可以不同；需要明确映射及兼容性测试，不机械合并所有结构。

会话凭证必须对客户端保持不透明。当前修复通过 Python [`secrets`](https://docs.python.org/3/library/secrets.html) 显式生成32字节随机量，并保持既有字符串字段及错误码。旧 `sess_<数字>` 凭证不再被认证，即使仍存在于持久化或缓存中，也需要重新登录；不删除账号、消息或其他业务数据。合法新凭证仍可在新连接上用于认证请求。此修复不等于已完成 TLS、凭据存储、全部会话生命周期或生产安全验收。

新增可选 C++ 接口不等于线上协议已经实现。当前正式 ControlPlaneClient 已支持 account inactivity，Python ACCOUNT_INACTIVITY_REQUEST 按认证账号校验 scope/revision 并调用 account_lifecycle_service；Bio 隐私也已有真实服务与 TCP 校验。各项以对应服务处理器、权限和持久化/联调结果分别记录，不能沿用早期仅预览的缺项描述，也不能由这些结果推断 Saved Music、Voice、支付等全部能力通过。

## 可执行边界与验证入口

[validate_client_layer_boundaries.py](../../scripts/validate_client_layer_boundaries.py) 检查：

- 从实际 CMake 读取公共核心的显式源文件，并递归检查项目内头文件依赖；拒绝核心导入 Qt 或前端代码，以及直接将 Qt 链入核心。
- 公共可选辅助模块不得导入桌面/移动 UI、Widgets 或 Quick/QML 页面层；移动前端不得导入桌面 Widgets。
- 运行资源不得混入生成器 C++ 或 CMake 工程；服务运行数据和 skill 账本不得被 Git 跟踪。
- 用临时源文件图验证直接/传递 Qt 或前端依赖会被拒绝，同时允许合法的标准库及可选 Qt 辅助依赖。

执行：`python scripts/validate_client_layer_boundaries.py`。现有 [validator sweep](../../scripts/_sweep_validators.py) 会自动发现该脚本。检查范围是项目源码依赖与打包归属，不是完整 CMake 解释器、外部库审计或运行时架构证明。

公共核心还需持续执行真实的 `CMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE` 构建；Widgets、Qt Quick、Python 及未来原生 SDK 任务独立验证。当前部分 CI SDK 配置与本机 Qt 6.11.3 基线不同，后续需区分兼容性任务和发布基线，核实 SDK 可获取性后更新，不能把旧 SDK 构建当作基线验收。

已有 [SQLite 持久化校验](../../scripts/validate_sqlite_persistence.py) 和 [C++—Python 聊天校验](../../scripts/validate_cpp_chat_e2e.py) 可复用。必须确认使用当前构建；SKIP、历史二进制或分离的单元测试不能冒充组合链路通过。

## 基础阶段的下一步与退出条件

| 项目 | 当前状态 / 必须完成的证据 |
| --- | --- |
| 模块与依赖基线 | 本文及源边界检查；无 Qt 核心的实际构建已有验证，原生 SDK 编译仍待验证 |
| 身份与会话 | 隔离真实 TCP 已确认计数器凭证可被猜测用于读取样例账号；当前修复改用安全随机凭证，并在缓存查找前拒绝旧数字凭证。本轮凭证、缓存、持久化及当前 C++ 客户端兼容回归已通过；完整安全、注销和恢复链路仍分别核对 |
| 真实纵向链路 | TASK-84 当前无 Qt C++ 核心与独立 Python 进程/SQLite/缓存重载/增量/新推送链路已通过；完整客户端进程安全凭证恢复另行验收 |
| 请求生命周期 | TASK-85 移动 Qt 桥接的旧登录/profile、账号切换、晚到结果与销毁检查通过；取消/超时全路径、资源上限、桌面协调和重试重复发送仍待验证 |
| 提供器边界 | 桌面与移动 Qt bridge 使用 ChatBackend 门面；工厂仅 project 可用，官方适配和非 Qt 平台接入另行验收 |
| 数据与存储覆盖 | [当前存储覆盖表](service-data-coverage.md)记录了 22 类代表数据的 JSON、SQLite 和独立 PostgreSQL 实际恢复结果。完整业务的事务、并发、迁移和部署仍逐项验收。 |
| 跨平台入口 | 独立核心/桌面/Qt Quick 构建，以及可用环境下的 Android/iOS 最小核心桥接；完整移动 UI 后续实施 |

基础链路已有后续真实验证，当前按功能同时推进桌面、共享核心与 Python 服务，持续回归这些边界；基础阶段的页面冻结要求不再作为执行阻塞。整页视觉、Python 全量服务、移动端 UI 和官方提供器仍分别验收。下列 TASK82 起的记录是历史里程碑及当时边界，当前状态还需结合后续提交和 [桌面执行清单](desktop-ui-delivery-plan.md)。

## TASK-82 凭证修复验证结果

隔离的原始 TCP 负例在旧 AuthService 上确实返回了样例账号的1条会话数据；修复后原检查代码不变，返回 invalid_session。新校验脚本的7组场景通过，涵盖登录/注册使用固定32字节安全随机源、有效凭证唯一性、碰撞及随机源失败不产生新账号/设备/会话、缓存中的旧数字凭证拒绝、JSON 与 SQLite 的强凭证重启恢复，以及真实 TCP 上的猜测拒绝、actor 不匹配拒绝和有效凭证跨连接请求。缓存使用 FakeRedis 的部分与真实 sockets/数据库路径分开记录。

15组本地检查入口全部通过，包括上述负例/新场景和已有认证缓存、会话 TTL、会话持久化、注册、SQLite、Redis fixture、presence cache、rate limiting、two-factor、账号生命周期、UDP 认证、后端契约及客户端边界检查。原持久化测试中精确计数器 ID 的断言已按新安全契约替换为强凭证格式、唯一性及重启后所有旧强凭证继续有效；其余既有断言保留。

当前源码重新构建的 app_chat 通过原有 C++—Python 双客户端登录、消息发送与推送测试，原测试断言未变；明确选择当前二进制，子服务配置隔离并使用自有临时目录、端口和进程。未改 C++/UI、线字段、数据库 schema 或实际运行数据，也未替换/关闭用户预览程序。旧数字凭证需要重新认证，此行为不表示删除业务数据。

这组结果验证凭证修复与已有客户端兼容性，不等于组合的消息重启/增量同步链路、真实 Redis/PostgreSQL、TLS 部署、全部会话生命周期或整体生产安全通过。下一步继续真实持久化恢复/增量链路和请求所有权验证；新增 UI 页面仍等待基础阶段退出。

## TASK-83 连接恢复与推送所有权

真实本地 TCP 负例已复现：有效凭证在第二条连接上同步成功，但投递仍写入第一条连接，恢复连接等待超时。原 transport 仅首次 login_response 绑定推送；注册、电话登录及复用持久化会话的成功请求也需要建立连接关联。

当前修复只在非错误响应包含有效凭证、且 AuthService 重新解析后的账号与响应 actor 一致时绑定，不信任请求字段或错误响应回显。每条连接只在会话变化时更换关联；后来的有效连接接管同一会话后，旧连接继续请求不会抢回路由。旧连接关闭或旧 writer 投递失败，仅按 writer 身份移除自己拥有的路由；不传 writer 的 unregister 仍提供既有显式撤销语义。每个会话仍只关联一条推送连接，多设备应使用各自的会话。

本轮5组新增连接检查及共20个服务/契约/边界检查入口已通过；当前 C++ 双客户端登录、发送与推送兼容检查也通过。真实独立 Python 子进程重启后，原持久化凭证无需重新登录，按旧 cursor/version 增量取回离线 UTF-8/换行/引号消息、reply 与 silent 属性，并实际收到重启后的新消息推送。旧连接结束事件经同步屏障确认，随后新连接仍收到真实消息；注册与切换账号、错误请求不能抢占关联、旧 writer 失败期间替换不会被误清理等场景均已检查。测试使用自有临时账号、数据库、端口和子进程，凭证不输出。Python 层恢复不等同于 C++ ChatStore 缓存重载/完整客户端进程恢复；后者仍需独立组合验收。服务撤销与绑定的更广泛事务竞争、重发幂等和移动端请求生命周期仍未整体验收。用户预览程序、UI、线协议与数据库结构保持原样，Wallet 仍最后处理。

## TASK-84 可移植 C++ 核心与真实服务恢复链路

新增 core_service_chain_test 只链接既有 client_core，调用真实 ChatBackend 工厂与 ChatStore；后台推送仅排队，Store 始终由测试主线程更新。Release 下保留显式检查。Python 驱动复用 TASK-83 的独立服务进程与真实 TCP fixture，在自有临时 SQLite/缓存目录中验证登录、初始快照、pending 到 canonical ACK、UTF-8/转义、推送、缓存保存、离线编辑/reply/silent/read、新服务进程、缓存重载、增量合并与新推送。本地 Qt 禁用构建与上述组合链路已通过；实际服务子进程 PID 从51744变为23328，当前可移植测试二进制 SHA256 为1949d0df1d894c568a45fa543b7fa11e7d5c410c6a4e6c2583abc34be5305e03。现有 ChatStore、JSON 解析器、连接恢复、后端契约与客户端边界检查也通过。活动构建项目依赖只有新测试目标和 client_core，未链接 Qt 或桌面/移动前端。

本轮重启的是 Python 服务进程，并创建新的 Store 对象读取磁盘缓存；C++ backend 对象保留内存中的登录凭证。因此这不证明整个客户端进程退出后的凭证安全保存/恢复，也不证明发送重试幂等。重复应用相同 delta 只检查客户端合并不重复。官方 provider、平台 UI/SDK、移动请求生命周期、后端事务/存储全覆盖仍需单独验收。

CI 的 Linux 无 Qt 构建新增此目标，并明确向脚本传递刚构建的路径；Python-only sweep 在缺少此二进制时显式跳过。CI 配置变更不表示本地已运行 hosted Linux 作业。桌面/移动 UI 与用户预览保持原样。

校验中纠正了一项测试假设：普通消息可只推进消息 cursor，mutation version 在首次编辑/已读前保持0是现有有效契约。测试改为独立比较 Python 读取到的 C++ 缓存版本与真实 API 版本相等，并在离线编辑/已读之后检查版本推进、重复 delta 不重复及后续同步为空。没有为满足测试臆造服务器缺陷或修改业务实现。整个客户端进程安全凭证恢复、发送重试幂等及移动请求所有权仍未通过此链路覆盖。

## TASK-85 Qt 前端请求归属与对象生命周期

真实 Qt6.11.3 桥接负例已复现：受控 TCP 服务延迟 Alice 登录，随后 Bob 登录成功并显示 u_bob；旧 Alice 登录返回后又显示 u_alice。旧代码的36处直接投递均未带账号代次，33个 detached worker 也可能在对象销毁后调用 invokeMethod(this)。后者是源码风险，不能仅凭源码声称已实际崩溃。

本轮增加可选 QtRequestContext，保持在 portable core 之外；共享 receiver/epoch 状态与互斥锁保护 enqueue 和销毁的边界，排队回调在 Qt 线程执行前再次核对代次。桥接析构入口先失效 receiver；切换登录先推进代次，清除旧界面状态并断开旧 provider。所有请求/错误/推送结果只通过静态 gate 返回，不在 worker 上访问界面成员。worker 完成计数用于受控测试排空，不是完整任务取消、连接超时或背压实现。

桥接 provider 成员与构造改为既有 ChatBackend 接口及 project 工厂，不再持有具体 ControlPlaneClient；这没有添加官方 Telegram provider 或更改线协议。可选 Qt 帮助类也不代表 Android/iOS 原生 UI 必须使用 Qt。现有信号与 QML 布局保持原样。

新增真实 Qt 桥接/TCP 的旧登录延迟、旧 profile 跨账号、登录期间销毁和 profile 期间销毁检查，以及独立 context 排队代次/receiver 销毁/worker 排空检查。当前 Qt6.11.3 常规移动构建与禁用桌面的独立移动构建均通过；两个当前二进制各自通过全部4组真实 TCP/Qt 桥接场景及 context 单元屏障检查。7项移动/QML/平台准备/后端契约/代码边界检查通过；独立移动活动构建图无 Widgets 或桌面项目依赖。host 测试目标不加入 Android/iOS SDK 目标，Linux Qt CI 构建后显式选用当前二进制；未声称 hosted CI 或原生设备已通过。

受控旧 profile 未返回时，直接在界面线程释放旧 provider 会阻塞新登录启动；当前切换与析构改为先失效 receiver/epoch，再由跟踪 worker 释放自有 provider。4组测试分别以服务端事件和 worker 计数排空作为屏障，确认 Bob 保持当前身份、过期 profile/error 不发给新账号、销毁在释放旧 RPC 之前即可返回、最终全部自有工作结束。此行为保证本轮 UI 所有权边界，不承诺 transport 内部断开/取消的全部时间上界或背压能力。

原静态 mobile UI 检查强制要求直接 std::thread/detach/invokeMethod，已将该部分有意替换为代次捕获、静态受控投递、登录/析构失效且禁止裸 invoke 的检查；其他断言逐字保留并由逆向源校验确认。正常 profile 刷新会再次发出 identityChanged，因此测试按账号变化计数，不将当前账号元信息通知臆造成错误。所有33个 RPC worker 与36个结果/推送投递均纳入新机制；另有2处跟踪的 provider 释放工作。可移植核心源码、桌面源码及受保护 QML/预览均未改动。

常规生命周期测试 SHA256 为ff03fb0fac57875bb633b72b873585c29091db91e2e51a83d29f17e11912ba0b；独立移动测试为99b353ab27be7e4b8e198e3446f5ed728a1f699f6361c2894a0bff66704c77c1。真实 core/server/cache/restart 链路保留 TASK-84 当前核心源码未变的既有证据；本轮不将无关重复测试算作新增覆盖。全客户端安全凭证恢复、请求取消/并发资源上限、幂等 outbox、完整服务存储映射和桌面/原生设备/官方适配/Wallet 验收继续保留。

## TASK-86 确认的两步验证状态必须持久化

真实本地 TCP 负例确认：JSON/SQLite 中启用并确认两步验证后，当前服务拒绝无验证码登录；重载同一数据后却返回 login_response。原 state.py SHA256 为a8dd2b3b3d5df81512ec2a3d27502767a84c42ed85fc745acf7937ac10d6501f。JSON 已保存 UserRecord 的 secret 字段，但恢复时遗漏；SQLite 与 PostgreSQL users 规范表及读写只处理旧4字段，缺少该项。

本轮补齐 UserRecord 加载与 SQLite users 的可重复追加列迁移、写入和读取；PostgreSQL schema version4 追加同字段并覆盖 bulk/upsert/load，部分用户更新未提供该字段时保留现有 secret，显式空字符串才表示关闭。旧无字段数据默认未启用，不能为过去 SQL 未保存过的 secret 凭空生成或声称恢复。JSON 中已有确认字段则直接恢复。尚未确认的 enrollment 继续只存在运行时 pending 集合。

上述7组检查已通过：真实 JSON/SQLite TCP enrollment、重载后缺失/错误验证码拒绝、正确验证码成功、关闭后重载，旧 JSON 默认兼容、旧4列 SQLite 原数据不丢失且重复迁移不清空已确认 secret，未确认 enrollment 不激活，独立 SQLite 服务进程重启后仍要求验证码及再次重启后关闭状态保留；PostgreSQL 仅适配 SQL/参数/行映射 fixture 通过。另有15个既有回归入口通过，包含当前 C++ 核心与当前 Python 服务重启/缓存/增量/新推送组合链路（服务 PID42188变为23028，C++ 二进制1949d0df1d894c568a45fa543b7fa11e7d5c410c6a4e6c2583abc34be5305e03）。PostgreSQL mock cursor 只能验证适配 SQL/参数和行映射，实际外部 PostgreSQL 仍需独立环境验收。本轮未修改验证码算法、线协议、客户端、UI 或实际运行数据库，未输出 secret/验证码/会话凭证。

仍有其他存储覆盖缺口需要分别核对：源码的 drafts、blocked/mute、push tokens、置顶归档及头像/roles 等并未由这次字段修复全部补齐。认证失败时会话先签发再回滚的持久化/缓存行为，也应单独验证；不能将本轮 enrollment 修复说成全部认证安全或数据持久化完成。

## TASK-87 认证条件必须在签发之前完成

在自有临时 SQLite/FakeRedis 与真实 TCP 中复现：缺少两步验证码返回 two_fa_required，内存 sessions 已移除临时凭证，但数据库多出1个 session、1个 device，缓存仍可解析该凭证。测试从内部 fixture 数据库取得凭证用于检查，不表示发现了远程获取随机凭证的办法。原 dispatcher 先调用 login 写入状态，再验证验证码，仅 pop 内存 session，未撤销其他写入。

当前将既有 verify_totp 检查移到 AuthService.login：密码验证成功后读取已确认 factor，再核对缺失/错误验证码，全部成功才开始新凭证生成、设备、数据库和缓存写入。新增可选关键字 two_fa_code，不改变旧无2FA调用的参数；dispatcher 只透传已有线字段，移除后置验证和不完整回滚。算法、协议与持久化 schema 保持原样。并发 enable/revoke/登录的全面事务语义、电话认证路径、外部 Redis/PG 与完整认证安全不由此自动通过。

上述新增4组检查通过：直接 AuthService 及真实 TCP 下，新/旧设备缺少或错误验证码均在 issuer 之前拒绝，内存完整 payload、JSON/SQLite 重载 payload 和 FakeRedis cache keys 保持原样；密码/未知用户错误优先级正确。合法验证码只创建1个新会话与预期设备，缓存可解析、重载后继续有效；未启用/已关闭2FA的旧3参数调用正常。另有16个既有回归入口通过，包括 TASK-86 的7组持久化场景和当前 C++ 核心—Python 重启/缓存/增量/推送组合链路。原失败 TCP probe 现在残留会话、设备、缓存解析均为0/false。已有旧数据无法可靠区分哪些会话来自过去失败尝试，本轮不删除实际会话或声称清理过去数据；使用者实际数据未被访问。

## 基础阶段的边界评估

模块与依赖基线、当前无 Qt 核心—真实 Python/SQLite 的基本恢复链路、移动 Qt receiver/账号代次及上述确认的认证缺陷已有本地证据；这使后续模块可以建立在真实核心和声明的契约上。存储盘点不等于修复，详见[数据覆盖与实施顺序](service-data-coverage.md)。诊断发现应持久化的数据丢失时返回2，不能算作服务验收通过。

下一步按授权/隐私、会话偏好、资料/设置等业务切片补明确仓储与调用链，再完成整页桌面 UI 验收。不先为所有平台冻结类结构，也不回到只扩充预览菜单的模式。桌面请求协调的全面生命周期、真正取消与资源上限、客户端安全凭据恢复、重试幂等和原生 SDK/设备仍未整体验收；完整 Python 服务、移动 UI 和官方提供器继续独立验收，Wallet 最后处理。架构基线已可作为实施依据，但整体基础与产品没有被宣布全部完成。

## TASK-89 角色与群主权限的持久化

真实三人群 TCP 负例确认：Alice 建群并提升 Bob 管理员后，同一 JSON/SQLite 重载会得到空 roles，Alice 的降权操作反而返回 conversation_permission_denied。当前补齐 JSON 角色恢复、SQLite roles_json 与 PostgreSQL roles JSONB 的追加列迁移/保存/读取，PostgreSQL schema version5。沿用现有 ChatService 权限规则，没有按成员顺序猜测群主。旧 SQL 从未保存的角色不能凭空恢复，旧无字段记录保持空映射。

新增6组检查与18个既有回归入口通过：真实 JSON/SQLite 的 owner/admin 保留，普通成员移除群主及分配角色被拒绝、admin 不能分配角色、群主不可被改成 admin，owner 降权结果经再次重载保留；SQLite 独立服务进程两次更换后同样通过，旧 JSON/SQL 缺字段不猜测 owner，PG 仅 SQL/参数与 JSON 文本/对象行解码 fixture。当前 C++—Python 重启/缓存/增量/推送及既有认证检查也通过；PostgreSQL 只有适配 SQL/参数/读行 fixture，尚无外部数据库验收。数据覆盖表已按本轮实际诊断更新为 JSON8/SQLite12 类剩余丢失，只有角色类别改善；诊断仍返回2，其他存储与群管理/客户端能力不由单一字段修复自动通过。旧空角色群的权限与会话类型迁移仍需单独验收，本轮不改变其旧政策或按参与者顺序授予权限。


## 服务来源与已接通的桌面功能

Telegram 未公开官方云服务端源码。桌面、Android 和 iOS 的开源客户端与 Telegram 公布的 API 可作为业务行为和兼容接口的依据。项目的 Python 服务定义自己的权限、持久化和同步行为。连接官方服务的客户端适配器按 Telegram API 开发，并通过 ChatBackend 与桌面和移动端复用公共业务模型。参见 [Telegram FAQ](https://telegram.org/faq#q-can-i-get-telegram-39s-server-side-code) 与 [Telegram API](https://core.telegram.org/api)。

本地 JSON、SQLite 及隔离 PostgreSQL 16 的代表性状态均通过恢复检查。另有旧 PostgreSQL 结构升级、历史资料保留、SQLite 写入故障回滚与 JSON 替换故障回归。真实系统通知、跨设备实时同步、完整部署验收仍有工作。

桌面的黑名单页面已通过真实服务读取、解除拉黑与更新列表测试。普通文本草稿已接通登录时恢复、编辑和清空。富文本草稿、已登录设备间的实时草稿更新与最终整页视觉仍需单独验收。

桌面用户名登录与设置已联调两步验证。手机号登录在服务端复用会话签发与两步验证规则，支持配置 Twilio 送信，未配置供应商的服务禁用短信登录。真实短信送达与桌面手机号登录界面仍需验收。
