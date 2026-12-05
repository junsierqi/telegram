# 多端工程与共享核心约定

状态：2026-11-29 用户确认的实施方向。本文记录目标边界，不表示所有端或服务已经实现。

## 交付顺序

本轮用户已确认调整优先级：先验证统一架构与真实链路，不再先填完所有预览界面。具体职责及退出条件见 [架构基线](core-boundaries.md)。

0. 基础阶段：保留并回归核心/前端/平台/提供器/服务端/仓储边界及真实登录、会话、消息、持久化、重启恢复和增量同步证据。当前按业务功能同时推进桌面、共享核心及 Python 服务；早期基础阶段的页面冻结要求不再作为后续执行门槛。
1. 桌面版按业务模块推进：复用已验证核心，逐模块完善接口、服务与桌面功能，之后完成整页布局、主题、DPI 和实际 Windows 验收。保持 Qt 6.11.3、固定 Telegram Desktop 7.4.4 主要参照及 [桌面执行清单](desktop-ui-delivery-plan.md)；Wallet 最后处理。
2. Python 服务端全量验收：真实认证、接口、数据、持久化、权限、事件和联调独立验收。基础链路提前进入验证，其余服务随业务模块逐步实现；预览提供器、本地设置和模拟 ACK 均不能代替服务实现。
3. 移动端：独立对齐 Android/iOS 的 UI、交互与系统能力，接入同一服务端，完成 SDK、打包和设备验收。
4. Wallet：其余界面、服务和移动端阶段完成后单独讨论及验收，保留当前已确认入口。

基础阶段保留并验证现有核心、UI 与 Python 服务实现，按证据拆分职责，不推倒重做或预先定死所有类。空目录、占位 CI 和仅移动文件不能代替架构验证。当前基础阶段及三项最终交付都尚未整体验收。

## 核心与各端职责

共享 C++ 核心可以承载协议模型与编解码、提供器接口、会话和消息状态、同步及可复用业务规则。具体模块以真实调用需求逐步提取，不强制所有代码使用 Qt，也不把桌面控件或桌面英文文案放入核心。

当前 `client_core` 是 C++20 静态库，独立构建入口为 [client/core/CMakeLists.txt](../../client/core/CMakeLists.txt)，也能由独立工程通过 `add_subdirectory` 使用。公共 QtCore/QtGui 辅助目标仅供使用 Qt 的前端选择。 [SharedQtFrontend.cmake](../../client/cmake/SharedQtFrontend.cmake)

各端拥有自己的 UI、导航、生命周期和系统适配：文件选择与访问授权、通知与推送、权限、音视频设备、后台任务、安全凭据存储以及平台文件打开方式。Android 可通过 JNI 连接 C++，iOS 可评估 Swift/C++ 或 Objective-C++ 桥；具体桥接和线程/对象生命周期需要独立实现与验证，当前未据此声明移动端已接通。

现有 [app_mobile](../../client/src/app_mobile/main.cpp) 是 Qt Quick 实现，保留已有工作。后续移动 UI 不限定 Qt；是否复用或替换该前端，要在移动阶段结合原生源码、平台能力和实际构建结果决定，不提前完整重写 Telegram Android/iOS。

官方 Android 工程的应用代码使用 Java，Gradle 配置连接 JNI/NDK 的原生代码。我们的 Android 工程可沿用 Java 和 Gradle，通过 JNI 适配共享 C++ 核心。 [Telegram Android 构建配置](https://github.com/TelegramMessenger/Telegram-Android/blob/master/TMessagesProj/build.gradle) [Android 源码说明](https://github.com/TelegramMessenger/Telegram-Android/blob/master/README.md)

官方 iOS 工程通过 Bazel 定义 Swift UI 模块，并可生成 Xcode 工程。我们的 iOS 工程可用 Swift，通过 Swift/C++ 互操作或 Objective-C++ 桥接接入核心，实际方案由 SDK 编译和生命周期测试决定。 [TelegramUI 构建定义](https://github.com/TelegramMessenger/Telegram-iOS/blob/master/submodules/TelegramUI/BUILD) [iOS 构建指南](https://github.com/TelegramMessenger/Telegram-iOS/blob/master/README.md)

目录和目标按平台与职责命名。核心用 `client_core`，自有服务和 Telegram 官方兼容走各自的提供器。Qt Quick 沿用现有目标和产物路径，原生平台使用 `client/android` 与 `client/ios`。上游版本和提交号记录在参照与导入说明中。

Python 服务端是账户、权限和持久化数据的权威。共享客户端模型、缓存和客户端传入的 actor/scope 不构成授权。跨语言接口契约在 `shared/` 管理，Python 无需为了共享客户端核心而改用 C++。

自有服务提供器与官方 Telegram 提供器可面向相同业务接口，但具有各自的认证、协议、能力及错误映射；统一核心不代表两种线上协议相同或官方兼容已经实现。

## 目录归属

| 位置 | 归属与状态 |
| --- | --- |
| `client/src/` 中的公共模块 | 当前 C++ 核心和可选 Qt 辅助模块；实际依赖边界见 [client.md](client.md) |
| `client/src/app_desktop/` | 当前桌面 Widgets UI、控制器、平台适配和桌面资源 |
| `client/src/app_mobile/` | 当前 Qt Quick 前端；不是官方 Android/iOS 源码 |
| `client/android/` | 未来原生 Android 工程的约定位置，目前未导入；维护独立构建入口 |
| `client/ios/` | 未来原生 iOS 工程的约定位置，目前未导入；维护独立构建入口 |
| `client/assets/shared/` | 未来经核实可共用的原始资源位置，目前尚未迁移；不包含桌面专用控件素材 |
| `shared/` | 跨语言协议/数据契约，分别映射到 C++ 与 Python；不放 UI 或运行数据 |
| `server/` | Python 服务实现；`server/data/` 的运行数据与源码分离 |
| `third_party/` | 独立第三方代码、许可证和固定来源记录 |
| `tools/desktop_assets/`、`scripts/` | 资源生成器与导入、验证工具，不作为客户端运行资源打包 |
| `deploy/<platform>/` | 当前部署模板/配置；`deploy/android`、`deploy/ios` 不等于已导入原生源码 |

将来导入 Android/iOS 时先审查各上游构建体系、依赖、固定 revision、许可证和资源来源，保留它们的完整工程边界。不要把完整上游仓库塞入通用核心、资源目录或桌面目录。

## 资源、数据与 CI

图标、品牌图等只有在语义、字节、许可证和来源均核实后才能共用；各端用自己的资源打包适配。桌面样式、原生控件素材和平台启动图标仍分别管理。当前桌面资源别名、清单和导入工具需保持可验证；不能因名称相同就合并不同版本字体或图片。共享源码资源不代表共享应用缓存、账户凭据或数据库路径。

GitHub CI 按可独立执行的任务组织：无 Qt 核心检查、桌面各平台、Python 服务、现有 Qt Quick，以及未来有真实构建入口后的原生 Android/iOS。各平台 SDK、签名和设备条件分别管理；不能用主机 Qt Quick 构建替代 Android/iOS 验收，也不建立无实际编译的绿色占位任务。当前工作流尚未因此自动完成原生移动端构建。

## 桌面阶段同步记录的接口需求

每个已审核界面记录：操作与输入输出、账户/会话作用域、服务能力条件、状态与错误、取消/重试、持久化与并发冲突、事件及权限执行。记录来源、当前真实实现、预览覆盖和未实现项，避免从 mock 反推“服务已完成”。移动端可复用这些业务契约，但需独立实现平台 UI 与交互验收。
