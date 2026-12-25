# Linux 与 macOS 的 Core TLS

`client_core` 在 Linux、Darwin 使用 OpenSSL 3，在 Windows 继续使用 Schannel。
公开的 `connect_tls`、验证模式、JSON 协议和 Python 服务权限边界保持兼容。
Android、iOS 的 TLS 适配留在第三阶段。

默认验证使用 OpenSSL 的 CA 路径，并检查 DNS 名称或 IP 地址。DNS 连接同时设置 SNI，
最低版本为 TLS 1.2。已有的跳过验证选项必须显式启用；握手失败直接返回错误，不回退到明文。
OpenSSL 的默认 CA 路径可由进程环境 `SSL_CERT_FILE`、`SSL_CERT_DIR` 指定。
macOS 此路径属于 OpenSSL 的 CA 配置，不代表已经接入 Apple Keychain。
参见 [OpenSSL CA 路径说明](https://docs.openssl.org/3.0/man3/SSL_CTX_load_verify_locations/)。

`PosixTlsStream` 借用 `TcpLineClient` 的 socket。握手完成后，仅现有读取线程操作 SSL 和
memory BIO；发送方交付一份待发送数据，通过自有 socketpair 唤醒读取线程，在密文实际写入
socket 后返回。密文队列限制为 256 KiB。关闭会取消待发送请求、唤醒读取线程，完成 join 后
才释放 SSL、BIO 和唤醒描述符。握手等待最多十秒；普通发送仍保留既有的同步语义，关闭可以
中断背压中的发送。Linux 使用 `MSG_NOSIGNAL`，macOS 为自有 socket 设置 `SO_NOSIGPIPE`。
线程所有权依据 [OpenSSL 对象线程约束](https://docs.openssl.org/3.0/man7/openssl-threads/)，
BIO 所有权依据 [SSL BIO 接口](https://docs.openssl.org/3.0/man3/SSL_set_bio/)。

Linux 开发环境需要 OpenSSL 3 的头文件和库，例如 `libssl-dev`。macOS CI 使用
[Homebrew openssl@3](https://formulae.brew.sh/formula/openssl@3)，并向 CMake 显式提供
`OPENSSL_ROOT_DIR`。安装包仍须分别验收动态库、许可证、CA 路径和目标机运行，构建成功不能
替代安装交付验收。

独立 Core 的真实联调入口：

```sh
cmake -S client/core -B build-core -DCMAKE_BUILD_TYPE=Release
cmake --build build-core --target portable_tls_test
python scripts/validate_portable_tls.py --binary build-core/portable_tls_test --evidence-dir artifacts/tls-core
```

验证程序启动自有 Python main CLI TLS 服务，分别覆盖 JSON、SQLite 的账号认证、权限拒绝、
大消息、推送、并发请求、重连和实际服务进程重启。错误 CA、错误 DNS/IP、明文服务、握手超时、
空闲关闭和发送中断使用明确的自有测试端点。测试证书仅在子进程环境受信任，结束后删除私钥，
不修改全局信任库。

`validate_desktop_tls_runtime.py` 使用现有真实语言页面验证器及其原始断言，通过受信任 TLS
执行 JSON/SQLite、浅色/深色四条 UI→Core→Python→缓存→真实进程替换路径，再重新打开持久化
存储核对零账号、零会话。页面翻译属于测试发布数据。它不代表完整页面、系统集成、安装交付或
第一、第二阶段全部通过；平台运行、原始退出码和渲染证据须分别记录。
