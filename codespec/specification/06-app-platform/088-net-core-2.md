# 06-app-platform / 8.8 Socket 操作层（1/5 底座与传输）（续1）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

#### 8.8.4 引擎与常驻 poll 线程（`aurora::net::Engine` / `Capabilities`，底座）

`include/aurora/net/capabilities.h` + `include/aurora/net/engine.h`（实现 `src/aurora/net/engine.cpp`）：把 §8.8.3 的基元包成**常驻循环**并接上主线程完成投递，即提案 §2 的默认形态——「谁在什么线程、以什么节奏调用基元」就此定死。

- **`Capabilities` 是运行期唯一真值源**：9 枚具名 bool（`tcp` `udp` `local_ipc` `dns` `tls` `listens` `event_source` `streaming` `custom_headers`），缺省全 false。纪律：**能力位不得先于实现点亮**——`tcp` / `listens` / `event_source` / `streaming` / `custom_headers` / `udp` / `dns` 已随各自切片为真（后两枚表达的是平台限制而非实现进度，native 无 `ReadableStream` / CORS 约束）。`local_ipc` 是九枚里唯一**运行期探测**得来的位：本机 SDK 头是否提供 `AF_UNIX` 地址结构是编译期事实，而该地址族在运行时能否开出套接字是另一件事，两者在 Windows 腿上可以分开成立，故本位由 `src/aurora/net/detail/async_io.h` 的探测出口给出（进程内一次，结果缓存）。`tls` 由后端注册表是否非空回答（`detail::tls_backend_available()`，库内包装在 `src/aurora/net/tls_backend.cpp`），内置后端在注册表首次访问时就地安装、安装集合即被编译进来的那几枚后端 TU，故本位与「`handshake()` 真的能成功」同源；它同样不是硬编码的平台宏，因为同一平台上系统栈与 provider 两条腿可以**同时**在案，而装配结果与调用方注销/注入都会改变答案（见 §8.8.18）。`event_source` 的运行期落点就是 §8.8.2 的 `event_source_supported()`，两处真相不重复登记。
- **`Engine` 是引擎的公共面**：`instance()` / `name()` / `capabilities()` / `post()` / `post_after()` / `running()` / `shutdown()`。`name()` 回报实现名（自带引擎 `"poll"`、无 fd 语义腿 `"none"`），供 Inspector 与日志区分。查询能力**不**拉起线程；惰性启动的触发者是 `post` / `post_after`（§2「随首个需要它的对象惰性启动」）。
- **循环节奏**：「跑已到期任务 → 快照 `sources()` → `wait_ready` → 交回 `dispatch()`」，一条线程承载任务队列与到期定时器，不为定时器另起线程。等待窗口 = `min(最早到期定时, 空闲上限 200ms)` 且**下限 1ms**（不忙等；200ms 只是「唤醒通知丢失」的延迟上界，正常路径由唤醒通道即时打断）。
- **唤醒通道刻意不引入新平台代码**：它是一对**回环 TCP 流**（`blocking::Listener::listen_loopback` + `blocking::StreamSocket::connect_loopback` + `accept`），两平台的 poll 族都认得 socket 句柄，因此 `engine.cpp` 不出现 `poll.h` / `winsock2.h`——「平台 socket 头唯一落点是 `src/aurora/net/socket.cpp`」不变量继续成立。单轮只读一块（8 字节）且不计数：读只在 `POLLIN` 报可读后发生，故必不阻塞；残余字节让下一轮立刻返回可读。引擎另持一成员 `detail::Session`，随自身生命周期收敛运行时引用（§8.8.16 的归属 ②）。
- **投递纪律（三条，规范性）**：① `Dispatcher` 只在宿主未装时补 `aurora::detail::post_to_main` 形态（转发到进程级唯一队列 `MainQueue::post`，§1 不变量），宿主已装则不改；② `ChangeNotify` 归常驻等待方（即本引擎），登记与**注销**都要通知——注销后宿主随即关闭句柄，滞留快照会让下一次系统调用撞上无效句柄；③ **一条事件源只由一个驱动方等待**：常驻引擎循环与宿主自带等待集互斥，同时启用会让一次就绪投递两次。开关就是注册口的 `set_host_driven(bool)`（缺省假 = 引擎驱动），引擎每轮等待都读它，置真即让位、置回假即接管，两种转变都经 ② 的通知立刻生效，不必等一个等待窗口或先 `shutdown()`。本库各平台腿缺省全部走引擎驱动（宿主并改为可选项，理由见 §8.8.5）。
- **瞬态等待失败不终止循环**：注销与就绪同帧发生时本轮可能正持着含已关闭句柄的快照，`wait_ready` 落 `net-wait-failed` 属预期竞态；循环丢弃本轮结果并在下一轮重取快照（`utest_net_engine` 的 `unregister_during_wait_keeps_the_loop_alive` 即此判据）。
- **停机语义**：`shutdown()` 幂等，停止接收新任务、把**已入队任务与已到期定时跑完**再 join（不丢已承诺的工作），未到期的定时**丢弃且不执行**——静默跑一个过期续体会伪造出错误的完成时序；已投进主线程队列的完成事件由宿主退出路径排空（§2）。收敛后再次 `post` 会重新惰性启动。
- **退出收敛是显式的，进程级单例刻意不析构**：`shared_engine()` 以 `*new PollEngine()`（wasm 腿为 `NullEngine`）存储且不登记销毁函数，与 §8.8.9 里 `app::EventSourceRegistry` 的处置成对——常驻线程的收敛要加锁、`join`、关唤醒套接字、拆 `detail::Session`，而静态析构阶段这些原语已不可依赖：winpthread 的互斥体属于它自己的静态区，可能先于本单例拆除，MinGW 腿实测（进程只做一次 `post` 即返回）在 `PollEngine::shutdown()` → `detail::Session::~Session()` 的加锁处段错误。保留析构但不 `join` 更糟（`std::thread` 在 joinable 状态下析构即 `std::terminate`），改经 `std::atexit` 登记只是换到同一个拆除阶段的另一个登记处。代价是一枚不回收的进程内分配与一条随进程终止的线程；套接字与 Winsock 引用计数由操作系统在退出时收回。需要确定性收敛的调用方（宿主关闭流程、真机探针、集成用例的 `EngineGuard`）自己调 `shutdown()`，该路径不依赖拆除次序。
- **无 fd 语义腿**：wasm 装配 `NullEngine`（`name()=="none"`、能力全 false、`post`/`post_after` 一律 `net-platform-unavailable`），绝不假降级也不排队等位。
- 错误码：本切片**无新增码**，直接产出的只有 `net-platform-unavailable`（无 fd 语义腿、停机竞态拒收新任务）与 `net-runtime-failed`（平台网络运行时不可用）；唤醒通道构建腿的失败码由 §8.8 的同步回环原语**原样透传**（`net-socket-failed` / `net-bind-failed` / `net-listen-failed` / `net-connect-failed` / `net-accept-failed`），引擎不自造第二套口径。
- 回归：`utest_net_engine`（能力矩阵如实——`local_ipc` / `tls` 两枚与各自探测口同源而非硬编、查询不起线程、`post` 在非调用线程执行、空任务不占队列、`post_after` 不早于登记意图、常驻循环驱动真实事件源、注销同帧不毁循环、`shutdown` 幂等且可重启、`host_driven` 置真时引擎不再等待注册口条目而宿主自投一次、交回后引擎重新送达）。

#### 8.8.5 逐平台驱动形态（底座收口裁决）

底座四件均已交付：值类型（§8.8.1）、事件源注册口（§8.8.2）、就绪基元（§8.8.3）、常驻引擎与能力矩阵（§8.8.4）。原列在 §17 底座里的「把注册口**并入各平台宿主等待集**」不再作为仓内宿主的改造项，改为宿主可选项——`set_host_driven(true)` 之后自行 `sources()`/`dispatch()`。三条理由：

- **分层方向**：注册口属 L0 `app`，提案 §1 只许可 L1 `net` 消费它（「L0 投递口」）。X11/Wayland 的 `poll` 数组与 AT-SPI 桥都在 window 后端，让后端回头消费 `app` 会形成 app↔window 双向依赖；要保住方向就得在公共 `Surface` 面上加一枚由 app 注入的「额外待等待 fd + 就绪回填」钩子——换来的是省掉一次微秒级跨线程投递，代价是公共 API 面扩大。
- **Win32 形态冲突**：`MsgWaitForMultipleObjectsEx` 只等内核对象，socket 要进句柄数组须经 `WSAEventSelect`，而该调用把套接字置入**事件态**，与 既有的同步收发面（同一句柄上的阻塞 `recv`/`send`）互斥；64 句柄上限还会把宿主等待集的规模变成注册口的容量约束。引擎腿用 `WSAPoll`，两处耦合都不存在。
- **一致性本就是默认形态**：提案 §2 写明自带引擎的默认形态是「引擎自持工作线程……不依赖各平台主循环的等待形态差异」，逐平台并入只是同一能力的第二种实现，不是新增能力。

由此定下的运行期口径：**Win32 / X11 / Wayland / macOS / GLFW / Headless 一律缺省由常驻引擎线程驱动**（回调经主线程投递器回 UI 线程，唤醒走各腿既有 `request_wake`：Win32 `PostMessage`、X11/Wayland 唤醒管道、GLFW `glfwPostEmptyEvent`）；**wasm 无 fd 语义**，能力位假且注册即报 `net-platform-unavailable`。§18-1 的「64 句柄上限以运行期错误显式暴露」因此只约束**宿主驱动腿**（宿主自有等待集的规模由宿主负责），本库缺省腿不受该上限约束。AT-SPI 的 DBus watch fd 通道维持其在 window 后端的自有集成（它早于注册口，且是 main-thread-only 的无障碍关键路径），注册口的「首例消费者」改为 libssh2 一类第三方会话——那才是它的外部用途，且已用真实回环 fd 在 Headless 基线里逐值验证。

传输族的异步流核心、名字 / 隧道连接编排、分帧器与数据报已落地（§8.8.11—§8.8.14），本机 IPC 流形态与 `NativeOptions` 逃生舱随 §8.8.15 落地；`Resource` 绑定、`FakeEngine`、TLS、HTTP、SSE、WebSocket 依 §17 顺序已各自落地（SSE 见 §8.8.33，WebSocket 见 §8.8.34 与其声明式接线 §8.8.35），可观测性已随 §8.8.36—§8.8.39 落地（事件总线与进程级活动存储、请求时间线与活动条目、凭据分级脱敏与进程级 `ExportPolicy`、Inspector 路由注册表与两枚 network 端点）（`Url` 与 `Headers` 两枚基础件已落地，见 [`01-core.md`](../01-core.md) §10、§11；地址族无关化见 §8.8.6，代理配置侧见 §8.8.7，握手字节层见 §8.8.8，主机名解析见 §8.8.9，系统代理读取见 §8.8.10）。

#### 8.8.6 地址族无关化（双栈与竞速切片首件）

`AF_INET` 的硬编码构造点（`socket()` 与两处地址组装）整体改为**地址族取自 `Endpoint`**，这是双栈与竞速的前置条件——`Resolver` 同查 A / AAAA 之后，连接侧必须能把 IPv6 端点变成 `sockaddr_in6`，否则解析结果无处可去。三条定见：

- **组装与还原只有一条通路**：`make_address(Endpoint) → sockaddr_storage`（按族清零后填族字段、端口、地址字节与作用域号）与 `endpoint_from_address(sockaddr_storage) → Result<Endpoint>` 互为逆映射。为此 `Endpoint` 增加 `from_bytes(family, bytes, port, zone)` 工厂——二进制地址的规范化渲染与 `from_ip()` 共用同一套实现，因此 `getaddrinfo` 的字节序结果不会另产生一种写法（`from_bytes(...) == from_ip(host(), port())` 对无 zone 地址成立）。平台 DNS 与 `getpeername` 的出参从此不经任何 libc 文本转换，跨平台一致行为判据不因 `inet_ntop` 的差异漂移。
- **IPv6 作用域号只认十进制**：`sin6_scope_id` 是数字，`Endpoint` 的 zone 却是文本，中间那步「接口名→索引」在 POSIX 是 `if_nametoindex`、在 Winsock 属 iphlpapi 的 `if_nameindex`，两条腿的可达性不同。与其让同一个 `[fe80::1%eth0]` 在一台机器上能连、另一台上报错，一律按**十进制作用域号**判：非数字 zone 在发起系统调用前落 `net-endpoint-invalid`（数字 zone 则照常装配，链路可达性交网络层回报）。
- **回环判定升级为三段**：`is_loopback_peer()` 不再只看 `127.0.0.0/8`，另认 `::1` 与 IPv4 内嵌形态 `::ffff:127.0.0.1`——后者是双栈机上「v4 客户端接入 `::` 监听口」时 `getpeername` 的常见回报，漏判会把本机连接误认成外部连接。`peer_endpoint()` 同时把对端地址族与端口作为值类型交回，服务端访问控制从此可按地址族分别决策。

访问控制口径不变：`listen_loopback` / `connect_loopback` 固定绑 `127.0.0.1`，Inspector 工具链的信任模型逐值不动；新增的 `bind(endpoint, backlog)` 与 `connect(endpoint)` 是通用入口，**绑到非回环地址即接受跨机连接，访问控制由调用方负责**（本层不做「只允许本机」的隐式拦截，否则第三方库接管句柄时会得到无法解释的拒绝）。Windows 的 IPv6 套接字缺省是 v6-only（`IPV6_V6ONLY` 由注册表决定），因此「`::` 监听口收 127.0.0.1 接入并回报内嵌形态」这条判据在 POSIX 腿兑现、Windows 腿按环境缺失 `AURORA_TEST_SKIP`；显式清 `IPV6_V6ONLY` 属原生选项逃生舱（§11），不在本件里预支。

- 错误码：本件无新增码，`net-endpoint-invalid`（端点不合用：端口 0、本机 IPC 形态、无地址占位、非数字 zone）与既有的 `net-socket-failed` / `net-bind-failed` / `net-listen-failed` / `net-connect-failed` 覆盖全部失败分支。
- 回归：`utest_net_socket` 新增四例（不合用端点在发起系统调用前即拒、数字与接口名两型 zone 的分岔、`[::1]` 往返与两侧回环判定及 `peer_endpoint()` 端口回报、双栈监听口上的内嵌形态识别）。

#### 8.8.7 代理配置侧：`ProxyConfig` / `NoProxy` / `ProxyEnvironment`

`include/aurora/net/proxy.h` + `src/aurora/net/proxy.cpp` 交付 §11 代理族的**配置与决策**部分：五个类型全是值语义，零 socket、零 DNS、零平台头，唯一职责是把「配置文本」变成「可判定的规则集合」。`CONNECT` 与 SOCKS5 的握手字节属传输侧，不在本件。六条定见：

- **畸形即失败，绝不静默直连**：`HTTP_PROXY=http//host` 若被当作「没配代理」，症状是「在办公网能通、在客户网络不通」，且日志里无痕。故 `parse()` / `from_environment()` 返回 `Result`，且失败 message 必带**是哪个变量**或**是第几条规则**（`detail=HTTPS_PROXY: ...`、`detail=exception entry #2 '...': ...`——条目语境不写死成变量名，因为同一套文法也服务于系统设置里的例外清单），运维定位不需要先复现。
- **scheme 决定怎么连代理，不决定目标是否 TLS**：`HTTPS_PROXY=http://proxy:3128` 是合法且最常见的形态（明文连代理、代理隧道到 https 目标）。代理自身走 TLS（`https://`）与 SOCKS4 属已知但不实现，报独立的 `net-proxy-unsupported` 而非 `net-proxy-config-invalid`——调用方要能区分「用户写错了」与「本库不支持」；两者都**不退化成明文跳**，否则代理链路上的凭据会被送到错误信道。
- **决策只有一处**：`ProxyEnvironment::for_target(host, port, secure)` 是唯一入口，次序为「例外优先 → 安全目标 `HTTPS_PROXY`→`ALL_PROXY`→直连 / 明文目标 `HTTP_PROXY`→`ALL_PROXY`→直连」。安全目标**绝不**回退到 `HTTP_PROXY`：两个变量之间的隔离是运维的契约，把它猜平等于让企业网按直觉分流。缺省端口沿用 curl / Go 口径（CONNECT 80、SOCKS5 1080），裸 `host[:port]` 按 CONNECT 处理。
- **主机文法只有一套**：代理主机与例外项的规范化一律借 `Url::from_parts` / `Endpoint::from_ip` 的既有出口（ASCII 小写、punycode、IPv6 去括号、去尾点），本层不新造第二套主机文法，否则同一台代理会有两种拼写却判不等。
- **`NO_PROXY` 是封闭文法**：只接受 `*`、域名（`example.com` / `.example.com` / `*.example.com` 三写法等价，匹配本体与任意深层子域）、数字字面量（**全等**匹配，不做后缀——否则 `.0.0.1` 会把无关主机卷进例外）、CIDR（`10.0.0.0/8` / `fd00::/8`，主机位非零即拒），以及上述形态后跟 `:端口` 的限定；分隔符 `,` `;` 与空白等价、空项忽略。IPv6 项必须带括号（不带括号时 `:` 无法与端口限定区分）。CIDR 只与**数字字面量**目标比较——名字型目标在本层不做解析，口径与 Go / curl 一致。另接受两枚**系统代理专属令牌**：`<local>` 折算成「无限定域主机名」规则（名字里既无 `.` 也不是数字字面量——`<local>` 的意图正是「本机所在的无边局域网」，带点的主机不属它），`<-loopback>` 折算成 `127.0.0.0/8` 与 `::1/128` 两条前缀。二者都不是主机名，直接丢进域名文法会得到 `Rule::Kind::Domain` 的空壳或畸形报错，故在文法层单独建枚举形态而非事后特判。
- **凭据只在内存里**：userinfo 解析时立即百分号解码（密码里的 `%3A` 与用户名里的 `%40` 都保持原义，拆分只认第一个 `:`），`to_string()` 恒把密码替换为 `***` 且 IPv6 代理重新补括号（渲染结果必须可回解析）；诊断字段 `source()` 不参与相等比较，故「环境变量来的配置」与「代码里同值配置」判等。

环境变量读取器 `ProxyEnvironment::Reader` 是本件的注入接缝：每个变量先大写后小写（`HTTP_PROXY` 然后 `http_proxy`），空串视为未设置（CI 与容器里的显式清空写法），单测因此无需真实环境变量即可覆盖全部次序与例外形态。系统代理读取（Win32 WinHTTP 查询、macOS 系统配置，且只取地址与例外、不执行 PAC）见 §8.8.10；代理自身的 TLS 属非目标。

- 错误码：新增 `net-proxy-config-invalid` 与 `net-proxy-unsupported`（`domain = net`，`kind` 分别 `invalid` / `unsupported`、`retryable=false`，数据源 `codespec/errors.toml`，`ERROR_CATALOG.md` 已随生成器刷新）。§10 预留的 `net-proxy-unreachable` / `net-proxy-auth-required` 待握手切片按真实失败分支启用，本件不预支。
- 回归：`utest_net_proxy` 十例——形态与缺省端口、七类畸形值与两码分岔、凭据解码与打印掩码、结构化工厂的入参校验、域名与端口限定匹配、字面量全等与 CIDR 前缀（含 `/0` 与 `fe80::/8` 越界样本）、封闭文法的十一类拒收与「第几条」定位、大小写优先级与变量名回报、`for_target` 的完整选择次序、`source()` 不参与判等。全用例纯逻辑，三平台一致，wasm 腿同样可跑，故无 `AURORA_TEST_SKIP`。

> 本节续见：[088-net-core-3.md](088-net-core-3.md)
