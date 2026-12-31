# 应用、窗口与平台（app / window / platform / preferences / storage / perf）

> 覆盖 `include/aurora/app/`（20 个头）、`window/`（21 个头）、`preferences/`、`storage/`、`perf/`、`debug/` 与后端 `Surface`（后端清单见 [`03-layout-render.md`](03-layout-render.md#85-后端与工厂) §8.5）。
> 本规格已拆分为按主题的原子文档（保留原 § 编号，单篇 ≤24 KiB）；本文件是章节目录，也是应用驱动、帧循环、窗口生命周期、定时任务、平台 Shell、持久化与性能观测的**唯一权威**入口。

## 章节目录

| 覆盖章节 | 文档 |
|:---|:---|
| §1 模块范围 | [`01-scope.md`](06-app-platform/01-scope.md) |
| §2–§2.3 Application 与 Scene | [`02-application-scene.md`](06-app-platform/02-application-scene.md) |
| §2.4 多窗口 | [`02-application-scene-2.md`](06-app-platform/02-application-scene-2.md) |
| §2.4 多窗口（续） | [`02-application-scene-3.md`](06-app-platform/02-application-scene-3.md) |
| §3–§3.6 Window 与帧循环 | [`03-window-frameloop.md`](06-app-platform/03-window-frameloop.md) |
| §4 App 流式构建器 | [`04-app-builder.md`](06-app-platform/04-app-builder.md) |
| §5 运行时平台查询 | [`05-platform-query.md`](06-app-platform/05-platform-query.md) |
| §6–§6.4 生命周期 | [`06-lifecycle.md`](06-app-platform/06-lifecycle.md) |
| §6.5 Wasm 无障碍桥（ARIA 镜像） | [`06-lifecycle-2.md`](06-app-platform/06-lifecycle-2.md) |
| §7–§7.3 定时任务 | [`07-scheduled-tasks.md`](06-app-platform/07-scheduled-tasks.md) |
| §8–§8.1.6 平台 Shell | [`08-platform-shell.md`](06-app-platform/08-platform-shell.md) |
| §8.2 剪贴板 | [`08-platform-shell-2.md`](06-app-platform/08-platform-shell-2.md) |
| §8.3–§8.4 系统托盘 | [`08-platform-shell-3.md`](06-app-platform/08-platform-shell-3.md) |
| §8.6–§8.8 OS 级全局热键（无焦点时也触发） | [`08-platform-shell-4.md`](06-app-platform/08-platform-shell-4.md) |
| §8.9 系统拖放（跨进程） | [`08-platform-shell-5.md`](06-app-platform/08-platform-shell-5.md) |
| §8.10–§8.13 最近文档（`app/recent_documents.h`） | [`08-platform-shell-6.md`](06-app-platform/08-platform-shell-6.md) |
| §8.14–§8.15 文件关联（`app/file_association.h`） | [`08-platform-shell-7.md`](06-app-platform/08-platform-shell-7.md) |
| §8.8–§8.8.3 Socket 操作层（`aurora::net`） | [`088-net-core.md`](06-app-platform/088-net-core.md) |
| §8.8.4–§8.8.7 引擎与常驻 poll 线程（`aurora::net::Engine` / `Capabilities`，底座） | [`088-net-core-2.md`](06-app-platform/088-net-core-2.md) |
| §8.8.8–§8.8.10 代理握手字节层：CONNECT 与 SOCKS5 的编码、解析与落码 | [`088-net-core-3.md`](06-app-platform/088-net-core-3.md) |
| §8.8.11–§8.8.13 异步流传输：`StreamTransport` / `StreamListener`（传输族首件） | [`088-net-core-4.md`](06-app-platform/088-net-core-4.md) |
| §8.8.14–§8.8.16 数据报传输：`DatagramTransport` 的消息边界、connect 过滤与组播 / 广播（传输族） | [`088-net-core-5.md`](06-app-platform/088-net-core-5.md) |
| §8.8.17 测试替身与等待辅助：脚本化时钟、脚本化对端与共用泵（测试替身切片） | [`088-net-core-6.md`](06-app-platform/088-net-core-6.md) |
| §8.8.26–§8.8.27 声明式安全策略：`NetPolicy` 的三维判定、进程级默认与发起侧闸门（§13 的策略件） | [`088-net-http-a.md`](06-app-platform/088-net-http-a.md) |
| §8.8.28 上传 / 下载便捷面：`BodySource` 流式请求体、`MultipartWriter`、字节范围与 `Expect: 100-continue`（§12 的上传便捷面） | [`088-net-http-a-2.md`](06-app-platform/088-net-http-a-2.md) |
| §8.8.29 HTTP 认证：`Authenticator` 协程抽象类与 401 / 407 挑战驱动的补凭据重发（§12 的认证切片） | [`088-net-http-a-3.md`](06-app-platform/088-net-http-a-3.md) |
| §8.8.30 声明式交付面：一次 HTTP 交换接成 `Task` / `Resource` / `StreamResource`，取消落到套接口上（§12 的接线件） | [`088-net-http-a-4.md`](06-app-platform/088-net-http-a-4.md) |
| §8.8.31–§8.8.32 会话治理：连接池挂 `Client`、`Session` 身份层与 Cookie Jar（§12「分段超时与连接池治理」「Cookie」条） | [`088-net-http-b.md`](06-app-platform/088-net-http-b.md) |
| §8.8.33 事件流订阅：`Client::open_sse`、自带三型行终止的解析器与 `deliver_sse`（§12「SSE 续传」条、§16 第 38 项） | [`088-net-http-b-2.md`](06-app-platform/088-net-http-b-2.md) |
| §8.8.34 WebSocket 客户端：`Client::connect_websocket`、库内分帧与握手、会话句柄（§12「WebSocket 细则」条、§16 第 39 项） | [`088-net-http-b-3.md`](06-app-platform/088-net-http-b-3.md) |
| §8.8.34 WebSocket 客户端：`Client::connect_websocket`、库内分帧与握手、会话句柄（§12「WebSocket 细则」条、§16 第 39 项）（续） | [`088-net-http-b-4.md`](06-app-platform/088-net-http-b-4.md) |
| §8.8.35–§8.8.36 `deliver_ws`：一条成形消息一条记录的声明式收摊（§16 第 39 项末段、§8.8.30 的按帧解码纠回） | [`088-net-observe.md`](06-app-platform/088-net-observe.md) |
| §8.8.37–§8.8.39 请求时间线与活动条目（`HttpStage` / `StageMark` / `HttpRequestTimeline`） | [`088-net-observe-2.md`](06-app-platform/088-net-observe-2.md) |
| §8.8.40 交换钩子：客户端级登记链与 `send` 上的短路交付（`ExchangeHook` / `ExchangeRequestView` / `ExchangeLeg` / `ExchangeHookRegistration`） | [`088-net-observe-3.md`](06-app-platform/088-net-observe-3.md) |
| §8.8.41 链路态监听：同步采集腿、不对称状态机与变更订阅（`NetworkState` / `ConnectivitySource` / `ConnectivityChangeCause` / `ConnectivityFact` / `ConnectivityChange` / `ConnectivityOptions` / `ConnectivityMonitor` / `ConnectivityRegistration`） | [`088-net-observe-4.md`](06-app-platform/088-net-observe-4.md) |
| §8.8.18 TLS 通道：`TlsTransport` 会话状态机与可插拔后端注册表（TLS 切片） | [`088-net-tls-http.md`](06-app-platform/088-net-tls-http.md) |
| §8.8.18 TLS 通道：`TlsTransport` 会话状态机与可插拔后端注册表（TLS 切片）（续） | [`088-net-tls-http-2.md`](06-app-platform/088-net-tls-http-2.md) |
| §8.8.18–§8.8.19 TLS 通道：`TlsTransport` 会话状态机与可插拔后端注册表（TLS 切片）（续2） | [`088-net-tls-http-3.md`](06-app-platform/088-net-tls-http-3.md) |
| §8.8.20–§8.8.21 HTTP 发起侧客户端：`Client::send`（§6 / §12 发起侧·核心闭环） | [`088-net-tls-http-4.md`](06-app-platform/088-net-tls-http-4.md) |
| §8.8.22–§8.8.23 HTTP 失败分型：`HttpErrorClass` 与两枚归因函数（§12 错误分型切片） | [`088-net-tls-http-5.md`](06-app-platform/088-net-tls-http-5.md) |
| §8.8.24–§8.8.25 HTTP 条件请求与内存缓存：`CacheOptions` / `no_cache` / `from_cache`（§12 缓存校验切片） | [`088-net-tls-http-6.md`](06-app-platform/088-net-tls-http-6.md) |
| §9–§9.3 偏好与存储 | [`09-preferences-storage.md`](06-app-platform/09-preferences-storage.md) |
| §10 性能观测 | [`10-perf-observation.md`](06-app-platform/10-perf-observation.md) |
| §11–§11.2 调试门面（`aurora::debug`） | [`11-debug-facade.md`](06-app-platform/11-debug-facade.md) |
| §12–§12.2 需求规格 | [`12-requirements.md`](06-app-platform/12-requirements.md) |
