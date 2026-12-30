# 06-app-platform / 8.8 Socket 操作层（1/5 底座与传输）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.8 Socket 操作层（`aurora::net`）

`include/aurora/net/blocking.h` + `src/aurora/net/socket.cpp` 是全仓**唯一**的 Winsock2 / BSD socket 适配落点：公共头零平台 socket 头，`#include <winsock2.h>` / `<sys/socket.h>` 只允许出现在该 `.cpp`（验收 grep 判据见 ）。范围收敛为「Inspector 工具链 + 本机 AI 交互」所需：**地址族由 `Endpoint` 决定**（IPv4 / IPv6 同一条 `connect` / `bind` 通路，`*_loopback` 两枚工厂仍固定绑 `127.0.0.1`，都不经 DNS）、同步阻塞 + 显式超时、失败一律 `Result<T>` + 表驱动 `net-*` 错误码（`ERROR_CATALOG.md`，message 携带 OS 原生码）。

该同步面按提案  §4 归位为 `aurora::net::blocking` 子命名空间，**仅供非 UI 线程的工具与测试宿主**（`InspectorServer` 工作线程、`tools/` 服务器与探针、单测里的回环桩）——面向使用者的路径一律走 §8.8.11 起的异步传输族，阻塞语义不得再渗回 UI 侧。旧名 `aurora::net::{StreamSocket,Listener}` 已移除，迁移时直接改用 `aurora::net::blocking` 同名类型（成员逐名不变）。

两个类型（外加一枚库内细节）：

- `detail::Session`（`src/aurora/net/detail/runtime.h`，**非公共面**）：作用域式运行时 RAII。Windows 腿引用计数配对 `WSAStartup`/`WSACleanup`（首个构造初始化、末个析构清理，嵌套/并存安全）；POSIX 腿零成本占位、`ok()` 恒真。不可拷贝/移动（纯作用域 guard）。公共面不再要求使用方自备它：`aurora::net::blocking` 在创建任何句柄前先钉住一枚**进程级、只申请不归还**的运行时引用（`src/aurora/net/socket.cpp` 的 `runtime_pinned()`，理由见 §8.8.16），引擎与传输层则各持一成员随自身生命周期收敛。
- `blocking::Listener`：`listen_loopback(port, backlog)`（只绑 `127.0.0.1`；port=0 由系统分配、`port()` 回报实际值）、`bind(endpoint, backlog)`（地址族取自 `Endpoint`，绑非回环地址即接受跨机连接，**访问控制交回调用方**）、`wait_readable(timeout) -> Result<bool>`（select 可中断等待，`false` = 纯超时非错误，两平台 nfds 差异内部消化）、`accept() -> Result<StreamSocket>`、`native_handle()`（借出原生句柄、不转移所有权，交 `wait_ready`/事件源注册口并入等待集）、`close()` 先 `shutdown(both)` 再关（唤醒并终止另一线程阻塞中的等待，`InspectorServer` 停机场径）。**并发停机是有定义的契约**：句柄与端口按原子发布，`close()` 以一次原子交换兼做「判有效」与「发布无效」，任意数量的并发调用中恰有一个执行 shutdown / close；`wait_readable()` 与 `accept()` 各取一次句柄快照、整段系统调用不重读成员，读到无效快照即按既有失败口径回报。`native_handle()` 借出的仍是未 `close()` 期间的瞬时值，并发停机期间不保证后续系统调用仍落在该监听口上。
- `blocking::StreamSocket`：`connect_loopback(port)`、`connect(endpoint)`（地址族取自 `Endpoint`；端口 0、本机 IPC 形态、无地址占位都在发起系统调用前落 `net-endpoint-invalid`——**同步阻塞面按既有裁决只承载 TCP 流**，本机 IPC 归异步传输族（§8.8.15），把同一地址形态在两个面上做成两种结果比统一拒掉更难排查）、`set_io_timeout(milliseconds)`（**毫秒统一口径**：Winsock 收 DWORD 毫秒、POSIX 收 `timeval`，形态换算封闭在实现侧——按平台字节形态误传会把 5 秒执行成 5 毫秒，本层的存在理由）、`read_some(span) -> Result<size_t>`（**0 = 对端有序关闭**，与错误态严格区分；超时落独立码 `net-recv-timeout`）、`write_all(span)`（内部 ≤1MiB 分块写满，`send` 返回值窄化一次解决）、`is_loopback_peer()`（服务端访问控制判据：`127.0.0.0/8` 全段 + `::1` + IPv4 内嵌形态 `::ffff:127.x`）、`peer_endpoint() -> Result<Endpoint>`（`getpeername` 还原为值类型，地址族与端口都带回来）、`native_handle()`（借出原生句柄、不转移所有权，同 `Listener`）。

链接面：`ws2_32` 随核心 `aurora` 目标在 Windows 无条件 `PUBLIC` 传导（见 `BUILD_OPTIONS.md`），各消费者不再散挂。Emscripten 腿经其 BSD socket shim 编译，但浏览器运行时无真实监听语义，Inspector 相关用例在 wasm 构建下按 `AURORA_TEST_SKIP` 退避。回归：`utest_net_socket`（行为契约 + 迁移期别名同体）+ `utest_inspector_client`（超时平台形态）。

#### 8.8.1 底座值类型：端点与取消令牌（已落地部分）

`include/aurora/net/address.h` 与 `include/aurora/net/cancellation.h` 是通用网络栈的第一批落点。两者都不引入平台 socket 头，也**不改变**上一段所述同步传输面的当前范围（`*_loopback` 两枚工厂仍固定绑回环；地址族无关的 `connect` / `bind` 通路见 §8.8.6）。

- `Endpoint` / `AddressFamily`：一条字节流「去往或来自何处」的纯值类型。**解析与规范化由仓内手写、不经 `inet_pton`**——同一输入在 Win32 / POSIX / Emscripten 上必须给出同一结果与同一条诊断（§12.2 一致行为判据；交给 libc 等于把「哪些畸形串被谁容忍」交给各平台实现）。判据要点：IPv4 禁前导零（避开八进制歧义）；IPv6 支持 `::` 压缩与内嵌 IPv4 尾段，输出按 RFC 5952 规范化（小写、去前导零、最左最长零游程压缩，故 `0:0:0:0:0:0:0:1` 与 `::1` 判等）；方括号形态只服务 IPv6 且**不得内嵌端口**（`"[::1]:8080"` 直接拒）；zone id 仅在 link-local（`fe80::/10`）上合法；回环与通配判定**按解析后的地址族与二进制值**而非字符串（`"localhost"` 是名字、不是地址）；回环判据在 IPv6 上有**两条**：`::1`，以及按 RFC 4291 §2.5.5 **跟随内嵌 IPv4 段**的 `::ffff:127/8`——双栈监听口上的同机连接在内核里就登记成这个形态（WSL 腿实测 `getpeername` 回报 `::ffff:127.0.0.1`），只认 `::1` 会把本机连接误判成远端，`is_loopback_peer()` 一类判据随之全线失真，因此该规则唯一落点在 `Endpoint::is_loopback()`，同步面与异步面的对端判定都只做「取对端 → 问它」；本机 IPC 路径在值类型层就受 `AURORA_NET_MAX_LOCAL_PATH` 与 NUL 约束，但该上限取的是**最宽一条腿**的 `sun_path` 容量（108 与 104 两档），故它只是第一道闸：装配 `sockaddr_un` 时按本平台实际宽度再判一次，超出即在系统调用之前落 `net-endpoint-invalid` 并在 `detail` 里写明本腿上限（见 §8.8.15）。端口 `0` 在值类型里合法并表达「由系统分配」，语境合法性由 `bind()` / `connect()` 分别判——值类型不预判用途。默认构造的无效占位在 `is_loopback()` / `is_unspecified()` 上一律 false（全零字节不参与语义判定）。`is_multicast()` 与 `is_loopback()` 同源，也按解析后的地址族与二进制值判：IPv4 落 `224.0.0.0/4`（`RFC 5771` §2）、IPv6 首字节 `0xFF`（`RFC 4291` §2.7）；广播地址（`255.255.255.255`）**不是**组播，本机 IPC 路径与无效占位恒 false（判据供 §8.8.14 的组地址校验使用，不在值类型里做任何套接字动作）。
- `Cancellation`：异步网络操作的取消令牌，共享状态句柄（拷贝即共享同一状态，`shares_state_with()` 可断言）。三条契约：**取消不抛异常**，一律以 `Result<T>` 的 `net-cancelled` 抵达调用方；**钩子至多一次、且在调用线程同步执行**——引擎据此把「释放句柄」排在「投递取消结果」之前，顺序反了会让回调里就地重连撞上刚被占满的句柄表；**取消先于登记时钩子立即触发**，不留「登记即失效」的窄竞态（那类缺陷只在真实网络延迟下现形）。它与既有 `Task::cancel()` 的「回调不再触发」**刻意不同**：协程帧只能靠 `resume` 前进到 `co_return` 正常析构，「不恢复」等于泄漏帧。
- 错误码：`net-endpoint-invalid`（`message` 携 `detail=` 指明被拒原因）、`net-cancelled`（`retryable = true`，供重试与策略判定直接消费）。
- 回归：`utest_net_address`（解析、规范化、校验与判等黄金判据）、`utest_net_cancellation`（含跨线程钩子落点与钩子内重入不死锁）。

#### 8.8.2 事件源注册口（`aurora::app::EventSourceRegistry`，底座）

网络栈 L0 宿主集成层的通用就绪通知底座（`include/aurora/app/event_source_registry.h` + `src/aurora/app/event_source_registry.cpp`）：把「一个可等待句柄 + 就绪回调」汇成一张待等待表，供第三方非阻塞会话（libssh2、DBus 一类）与库自带的 poll 线程引擎共同复用。**缺省驱动方是 §8.8.4 的常驻引擎线程**（本库各平台腿的统一形态）；自带等待集的宿主调 `set_host_driven(true)` 接管，引擎随即只等自己的唤醒通道。提案  §2 的逐平台并入点与 §18 定案 1 的竞态契约仍然有效，但**仓内宿主不再各自并入**（理由见 §8.8.5 与提案 §16 第 12 项）。

- **平台无关且位于 `net/` 之下**：本 `.cpp` 不出现任何平台 socket/poll 头（`winsock2.h`/`poll.h` 唯一落点仍是 `src/aurora/net/socket.cpp`，不变量不破）。真正的「阻塞直到某些句柄就绪」经三枚可注入接缝表达——`set_poller(Poller)`（等待实现，由 net 引擎层或测试安装）、`set_dispatcher(Dispatcher)`（主线程投递实现，缺省为就地同步执行——这是本接缝的显式缺省，宿主要「回主线程」语义须装 `MainQueue::post` 形态；库内引擎即如此）、`set_change_notify(ChangeNotify)`（表变动与驱动方转变的通知，归常驻等待方独占，判据见 §8.8.4 投递纪律 ②）。自带等待集的宿主不装 `Poller`、改走 `sources()` 取快照 + `dispatch(ready)` 投递。无 fd 语义的腿（wasm）在**构造期**把 `event_source_supported()` 置假（编译期事实只落一处，公共头维持零 `#ifdef`），此后 `register_source` 一律回 `net-platform-unavailable`，`wait_and_dispatch` 在未装 Poller 时同码，均**不忙等、不假降级**。
- **句柄生命周期与三条竞态契约（§18-1，规范性）**：`register_source` 返回 move-only RAII 句柄 `EventSourceRegistration`，析构即注销且**幂等**、移动后源转空态、其析构不再触发二次注销。注销语义 = **停止产生新回调**：`dispatch` 在锁内只快照待投递闭包（`shared_ptr` 按值捕获令条目独立于注册表存活），**释放锁后**才逐个投递——因此已进入 `Dispatcher` 队列的一次尾批仍会抵达一次（回调载荷须由使用方以弱令牌保护宿主），但此后新的 `dispatch` 不再为该令牌产生回调。需连尾批一起作废另用 `cancel_pending()`（置条目的 `cancelled` 原子位），该调用与析构**互不隐含**：前者只作废尾批、不影响后续投递；后者只移除快照条目、不作废已入队尾批。回调内可安全再注册/注销（投递在锁外）。
- **令牌关联**：同 `handle` 可多次登记、各自持独立令牌与回调（`next_token()` 单调、从 1 起、0 留空态）；宿主等待回来后按令牌回填 `ReadySource`，注销后重登记取新令牌、旧令牌的迟到就绪不会误触发新条目回调。
- **进程级单例刻意不析构**：本表的存续期必须覆盖**整个静态析构阶段**。常驻引擎先构造完自己、再在 `ensure_started()` 里首次触到本表，按「构造完成逆序析构」的口径本表反而先死，而 `~PollEngine` 在退出路径上收敛线程时要经 `set_change_notify` 回收接缝——给一枚已析构的 `mutex` 加锁即未定义行为（MinGW 腿实测为退出时段错误）。表里只有 `std::function` 与计数，没有任何需要归还给操作系统的资源，故泄漏没有代价；把正确性寄托在「谁先被碰到」上才有代价。
- 错误码：复用 `net-platform-unavailable`（本次新增，`retryable = false`；`hint` 指向 `Engine::capabilities()` 查询与能力矩阵）。
- 回归：`utest_app_event_source_registry`（有效句柄与 `-1`/不支持腿的拒绝、就绪回调「抵达次数 == 就绪次数」、原生宿主无 Poller 走 `sources()`/`dispatch()` 的通路、`unregister` 与 `cancel_pending` 在排程 Dispatcher 下的尾批分岔、移动不双重注销、同句柄重登记取新令牌、`host_driven` 两次转变都通知常驻方）。引擎侧的互斥落地判据见 §8.8.4 的 `utest_net_engine`。

**逐平台等待集并入 = 宿主可选项，仓内宿主一律走引擎线程**（裁决与理由见 §8.8.5；提案 §16 第 12 项）：本注册口对外提供的就是这条可选项——自带循环的宿主（含嵌入本库的第三方事件循环）装 `set_host_driven(true)` 后自行 `sources()`/`dispatch()`，其余腿由常驻引擎驱动，回调一律经 `MainQueue` 回到值班循环。

#### 8.8.3 事件驱动就绪基元（`aurora::net::wait_ready`，底座）

`include/aurora/net/poll.h` + 实现在 `src/aurora/net/socket.cpp`：给一组 `{句柄, 关注方向}` 阻塞到部分就绪或超时的**多句柄、四向（读/写/错误/挂断）事件驱动等待基元**。它是 §8.8.2 注册口 `Poller` 接缝的具体实现来源（引擎与测试都把它包成 Poller 装入），也是未来 poll 线程引擎与第三方会话共用的一条底座——刻意与 `blocking::Listener::wait_readable`（单句柄、`select`、同步回环）分工：本基元**只做等待、不碰协议语义**，不知道句柄背后是 socket、管道还是 DBus 描述符。

- **平台 socket/poll 头唯一落点不破**：POSIX `poll` 走 `<poll.h>`、Winsock `WSAPoll`/`WSAPOLLFD` 走 `<winsock2.h>`，两者都只在 `src/aurora/net/socket.cpp` 出现（不变量继续成立；`<poll.h>` 本就在受限清单之外，但 `WSAPoll` 依赖 `winsock2.h` 故必须落在此 TU）。`net/poll.h` 零平台头。
- **就绪语义定见**：返回向量与入参 `PollDescriptor` **等长同序**（第 `i` 项描述第 `i` 句柄），第 `i` 项 `handle < 0` 时该槽恒全 false 且**不进系统调用**——一个坏句柄不毁整批等待（POSIX 负 fd、Windows 传 `INVALID_SOCKET` 会 `WSAENOTSOCK` 让全批失败，故排除而非透传）。`readable`/`writable` 仅在对应方向被 `want_*` 请求时才置位（`POLLIN`/`POLLOUT` 按请求上报），`error`（含 `POLLNVAL`）与 `hangup`（`POLLHUP`）无条件上报（内核这两态不受 `events` 请求约束）。**纯超时不是错误**：无句柄就绪时返回 OK + 全 false 向量，调用方据此轮询自有停止标志；仅系统调用真失败落 `net-wait-failed`（message 携 OS 原生码）。
- **「等某个方向」就只能请求那个方向**：一次等待里任一被请求的方向就绪即返回（这正是 poll 的语义），故同时请求读与写的等待在「对端尚未把字节送到位」时会立刻带着「可写、不可读」回来，超时窗口形同虚设。Linux 回环上这一点必然现形（数据落地可以晚于 `send()` 返回，而可写位当场就成立），Windows 的同步投递把它掩盖掉——`utest_net_poll` 的「写入后可读」在 WSL 腿据此改为只请求可读。调用方要等某方向，要么单独请求它，要么按电平触发自己重轮询（`net::Engine` 走的正是后者）。
- **超时口径**：`timeout` 是**单次系统调用**的上限，POSIX 被 `EINTR` 打断时以同一预算重新武装（不吞错误、不提前返回），Windows `WSAPoll` 无 `EINTR` 语义故单次调用；`timeout <= 0` 表示非阻塞立即回报当前就绪态。跨平台一致行为判据下不承诺单调时钟意义下的精确总时长。
- **`native_handle()`（同步面新增的借用出口）**：`blocking::StreamSocket`/`blocking::Listener` 各加 `native_handle() -> std::intptr_t`（`-1` 恒无效，与 `is_valid()` 同口径），把原生句柄借给 `wait_ready`、事件源注册口或第三方库（libssh2 一类）接管。约束：**非所有权转移**，仅在本对象存活且未 `close()` 期间有效，调用方不得自行关闭（双重关闭会误伤系统复用后的新句柄）。Windows 腿为 `SOCKET`、POSIX 腿为文件描述符。
- **Windows 前置条件**：`WSAPoll` 需活跃 Winsock 运行时；该前置由实现侧承担（句柄创建点先钉住进程级运行时，见 §8.8.16），调用方不再自备会话。运行时确实起不来时以 `WSAENETDOWN` 落 `net-wait-failed`。测试用 `WSAPoll` 历史不稳的两条路径（listener 待 `accept` 的 `POLLIN`、对端 `FD_CLOSE` 的 `POLLHUP`）不作断言判据，只锁「连接即可写 / 写入后可读 / 排空即纯超时」这三条两平台同色的语义。
- **Headless 基线（§2「先立无 GUI 行为基线」）**：把 `wait_ready` 包成 Poller 装入 `EventSourceRegistry`、登记真实回环句柄，即可在无 GUI 单测里逐值验证「注册 → 就绪回调抵达次数 == 就绪次数 → 析构注销后 `sources()` 清空、`wait_and_dispatch` 空转且回调不再抵达」——这是 §18-1 生命周期契约在真实 fd 上的落地证据。
- 错误码：复用既有 `net-wait-failed`，本切片无新增码。
- 回归：`utest_net_poll`（空集合 OK、无效槽不毁批、可写→可读→空闲三态、注册口经真实 fd 的端到端事件源循环）。

> 本节续见：[088-net-core-2.md](088-net-core-2.md)
