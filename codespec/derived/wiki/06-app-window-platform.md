# 应用、窗口、平台抽象与网络栈

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 Application、Scene 与窗口

- `Application` 是应用驱动核心：负责事件循环、定时任务、退出与生命周期回调；最小示例用 `Scene` 即可直接渲染一张离线快照（见 [`GUIDELINE.md`](../../GUIDELINE.md) §1）。
- `Window` 提供帧循环、窗口生命周期与呈现；`Window::present_root` 对同一根只挂载一次（根挂载唯一不变量）。
- **`WindowHost` 是多窗口容器**（平台宿主）：统一承接创建/销毁、窗口状态（最小化/最大化/全屏）、位置类事件派发与 `content_inset()` 内容区几何；客户区/边框策略由 `DecorationPolicy` 决定，绘制与命中共享同一 inset 真源。
- `App` 流式构建器用于组合应用根、窗口、场景与全局配置。

## 2 平台抽象（零 `#ifdef`）

- 平台差异收敛到 `Surface` 家族（`window/platform.h`）：Win32 / X11 / Wayland / macOS / Web(WASM) / Headless 各自实现表面、窗口宿主与输入转发。
- 第二类扩展点 `NativeViewHost` 承载由窗口系统直接叠加的原生子视图（如系统 WebView）：不参与 `Painter` / `RhiBackend` 帧流，aurora 只下发几何/可见性并按需读快照像素。
- 公共头与业务代码禁止出现原生平台宏（`check_platform_macros` 守护）；差平台行为通过运行期能力查询与统一契约保持语义一致。

## 3 平台 Shell 与系统集成

`app/` 的平台 Shell 按子系统成规：文件对话框、剪贴板、系统托盘、菜单/快捷键/命令、全局热键、系统通知、输入法桥（Win32 IMM32 / X11 XIM / Wayland text-input-v3）、系统拖放、最近文档、文档输出/打印会话、URL 方案与单实例转交、文件关联、登录项等。每项在无对应平台能力时降级而不中止。

## 4 持久化、性能与调试门面

- 偏好与存储（`preferences/`、`storage/`）：键值偏好、持久化存储与敏感数据保护（平台加密后端），生命周期随应用。
- 性能观测（`perf/`）：帧预算、帧时间线与计数器，供性能门禁与 Inspector 使用。
- 调试门面 `aurora::debug`：运行期检查器、控件树查看与远程服务入口。

## 5 网络栈（`aurora::net`，规格 §8.8）

- 常驻 poll 线程驱动的事件引擎 `Engine`，地址族无关（双栈、竞速连接），支持代理（`ProxyConfig`、SOCKS5 / CONNECT）与主机名解析 `Resolver`。
- 异步传输层：`StreamTransport` / `StreamListener`、`DatagramTransport`、本机 IPC 与 `Framer` 分帧背压；TLS 通道 `TlsTransport` 以可插拔后端注册表接入。
- HTTP 发起侧 `Client`：`send` / `open_stream`、重试策略、条件请求与缓存、代理接入、认证（401/407 挑战）、上传/下载、SSE 与 WebSocket 客户端、会话池与 Cookie。
- 可观测：`NetEventSink`、请求时间线、凭据分级脱敏、Inspector network 端点与状态监听 `NetworkState`。
- 平台 socket 头唯一适配 TU 是 `src/aurora/net/socket.cpp`；其它 TU 不得包含平台 socket 头。

## 6 权威来源

- [`06-app-platform.md`](../../specification/06-app-platform.md)：Application/Scene（§2）、Window 与帧循环（§3）、生命周期（§6）、平台 Shell（§8，含 §8.8 Socket 操作层）、偏好存储（§9）、性能（§10）、调试门面（§11）、需求规格（§12）。
- [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §3 运行时、§11 设计不变量、§12 错误处理架构。
