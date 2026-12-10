# 验证脚本调度

`python scripts/_sweep_validators.py` 按顺序执行当前环境可运行的 `validate_*.py`。
入口为需要编译程序的检查传入对应 CMake 目标，为需要证据的检查分配独立目录。
统计分别列出通过、失败和跳过；任一实际检查失败或超时，入口返回非零。
跳过不代表功能已经验收。

可以重复传入 `--build-dir`，查找标准 CMake 输出、独立 core 输出或直接放置程序的目录。
显式传入时只搜索这些目录；未传入时沿用仓库 `build*` 目录发现规则。
默认发现仍支持 `TELEGRAM_CORE_SERVICE_CHAIN_BINARY`；显式构建目录优先于该环境变量。
显式选择会清除子进程继承的这一变量，防止可选 SDK 检查误用另一份构建。
多个匹配按修改时间选择，因此验收时应指定待测构建目录。

使用 `--qt-bin` 或 `TELEGRAM_QT_BIN` 提供 Qt 运行时。
需要 Qt 参数的脚本会收到实际路径；缺失依赖以 `SKIP_NO_QT` 或 `SKIP_NO_BINARY` 标记。
默认路径依赖 Windows 插件、DLL 或受保护存储的检查在其他系统上标记 `SKIP_PLATFORM`。
原有外部服务检查保持 `SKIP_EXTERNAL`；来源和渲染器检查保持独立的缺失依赖标记。
原脚本的用例、超时、Qt 版本和音频断言保持原样。

例如只验证指定入口：

```powershell
python scripts/_sweep_validators.py --build-dir artifacts/my-integration-build --qt-bin C:/Qt/6.11.3/msvc2022_64/bin --only validate_desktop_account_runtime.py
```

`--only` 接受完整脚本文件名，可重复传入；未知名称直接报错。
`--evidence-root` 可以指定一个尚不存在的目录；默认路径为
`artifacts/validator-sweep/<唯一运行标识>`。每个脚本使用其中自己的子目录。
已有根目录会被拒绝，防止覆盖前一轮证据。

`--plan-json <文件>` 输出待执行命令和跳过原因，不运行检查或创建证据目录。
规划 JSON 本身会写入指定位置；它不能作为运行通过的证据。
`python -m unittest scripts.test_sweep_validators` 独立扫描实际 argparse 必填参数和
CMake 目标，检查调度完整性，并测试缺失依赖、目录隔离及失败统计。
这些调度测试包含明确的文件和子进程夹具，也不能替代真实服务及原生应用检查。
部分脚本的编译 SDK 参数本来就是可选项；服务检查通过不能据此计为其可选 SDK 已通过。

TASK-245 是完整桌面与 Python 服务验收前的调度修复。定向检查通过不代表完整 CI、
整页布局或第一、第二阶段已经完成。移动端仍为第三阶段，Wallet 为第四阶段。

本节点已通过 13 项调度测试，并通过修复后的入口实际运行附件服务就绪、CI 配置检查、
联系人 SDK、原生账号恢复和会话通话设置 SDK，结果为 5 通过、0 失败、0 跳过。
两个 SDK 程序由当前源码重新构建；原生应用复用 TASK-244 已核对源码哈希的 Qt 6.11.3
构建。全量规划包含 297 个脚本；未据此声称它们已经全部执行。
证据见 `artifacts/validator-routing-checks-v2.json` 和 `artifacts/validator-routing-real-v1.json`。
