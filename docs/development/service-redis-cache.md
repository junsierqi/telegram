# 可选 Redis HTTP 缓存

服务现有的 `--redis-url` 和 `--redis-token` 配置启用 HTTP 缓存。
`--redis-fake` 继续只用于本地内存缓存；未配置缓存时保持原有行为。
`RedisHttpTransport` 的默认 `dry_run=True` 不发请求，继续记录操作并返回缓存未命中。
显式 `dry_run=False` 缺少地址或令牌时仍抛出既有 `PA-011` 错误。

配置使用现有 Upstash 风格 HTTP 接口。`GET` 和 `DEL` 对键进行 URL 编码，
`SETEX` 把原始字节放入 POST 请求体。读取请求使用 base64 响应，避免非 UTF-8
字节被替换；空字节与未命中分别是 `b""` 和 `None`。
接口约定参见 [Redis REST API](https://upstash.com/docs/redis/features/restapi)。

传输默认采用两秒的套接字无活动超时，可在构造时用 `timeout_seconds` 调整；
这不是请求总时限。响应最多读取 1 MiB 加一个探测字节，超限、错误 HTTP 状态、
错误或无效 JSON／base64、异常操作结果均作为缓存错误返回。
不跟随重定向，避免把认证头发往重定向目标；HTTPS 使用标准库的默认验证。
日志只记录操作和 dry-run 状态，不写令牌、值或会话缓存键。

缓存只加速在线状态和保存会话元数据，不承担认证或耐久存储。
账号权限、隐私、撤销状态和持久数据仍由 Python 服务的权威状态执行。
缓存格式、字段类型或请求标识不匹配时作为未命中，沿用既有权威状态回退；
会话缓存不能让已撤销的会话重新获得权限。

```text
python scripts/validate_redis_http.py --evidence-dir <新的证据目录>
```

验证器运行自有本地 HTTP 协议夹具，检查字节、键编码、TTL、删除、错误响应、
超时和重定向；随后通过真实 TCP 服务验证 JSON／SQLite 的权限、隐私、撤销、
缓存故障回退和对象重建后的耐久结果。它不连接托管 Redis，也不宣称新服务 PID
恢复、PostgreSQL、完整桌面或两个阶段验收通过。受影响的原生联系人状态流程、
实际工作树和候选绑定、总体回归及精确提交 CI 结果另行保留。
