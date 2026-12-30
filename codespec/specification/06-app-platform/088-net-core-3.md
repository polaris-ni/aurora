# 06-app-platform / 8.8 Socket 操作层（1/5 底座与传输）（续2）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

#### 8.8.8 代理握手字节层：CONNECT 与 SOCKS5 的编码、解析与落码

`src/aurora/net/detail/proxy_wire.h` + `src/aurora/net/detail/proxy_wire.cpp`（命名空间 `aurora::net::wire`，仅库实现可见，不属公共 API）把 §11 代理族的**握手字节**从传输里剥出来：零 socket、零平台头，产出待写的字节、消费已读的字节。「代理不可达绝不回退直连」这条禁令要能被逐值验证，前提就是它不依赖一个真实代理进程；反之把字节写进套接字、把结果翻成调用返回值属传输侧。六条定见：

- **解析是三态而非两态**（`Result<std::optional<T>>`）：有值 = 报文完整，成功且空 = 还没读够（调用方据此继续喂字节），失败 = 报文不合文法或超出头部上限。「没读到」不是错误——一次 `read()` 返回半个应答是常态，把它报成故障会让传输层写不出正确的重试循环。
- **状态字节到错误码的换算只有一处**（`connect_tunnel_error` / `socks5_error_for`）：CONNECT 的 `407`、SOCKS5 方法协商的 `0xFF`、用户名/密码子协商的非零状态 → `net-proxy-auth-required`；CONNECT 其余非 `2xx`、SOCKS5 的可达性类 `REP` → `net-proxy-unreachable`（同批把 §10 预留的这条码启用，**不回退直连**）；代理选用了本库不实现的形态（方法 `3` 的 TLS 协商、`REP` `X'07'` 命令不支持与 `X'08'` 地址类型不支持）→ `net-proxy-unsupported`；**这两值初稿记成 8/9**，那是把 `RFC 1928` §6 枚举表的下标当成了取值，落 §8.8.12 的逐阶段握手用例时按该节逐值核对纠正为 7/8。其余非零 `REP` 仍归可达性码：`X'01'` 服务器通用失败、`X'02'` 规则不允许、`X'03'` 网络不可达、`X'04'` 主机不可达、`X'05'` 连接被拒、`X'06'` TTL 超时，`X'09'`—`X'FF'` 该节明写「unassigned」，同样按可达性失败回报而不谎称本库不支持某个代理形态；报文不合文法或头部块越上限 → 本件新增的 `net-proxy-protocol`。「代理拒绝建隧道」与「代理不会说话」是两类故障：前者查代理配置与上游链路，后者多半是端口上坐着一个普通 HTTP 服务或强制门户（captive portal），混成一码会让排查方向错一半，故分码。同一个非零字节在不同阶段含义不同（`3` 在方法协商是「TLS 协商」，在子协商里是「失败」），所以 SOCKS5 侧的换算入口带阶段入参。
- **`ATYPE` 只由「解析权是否交给代理」决定**：`socks5h`（配置侧的 `resolves_via_proxy()`）走域名形态 `ATYPE=3`（长度 1..255）；未授权代理解析时本层不做 DNS，目标必须是数字字面量并按族走 `ATYPE=1` / `ATYPE=4`，给名字即 `net-endpoint-invalid`——把名字塞进一个未被授权解析的代理是不可见的行为差异，宁可当场报错。IPv6 作用域号在 SOCKS5 地址编码里没有字段可放，同样报错而不丢 zone（丢了就等于连到另一条链路上去）。
- **凭据只出现在写出的字节里**：CONNECT 的 `Proxy-Authorization: Basic` 就地按 `RFC 4648` §4 组装 base64，SOCKS5 子协商按 `RFC 1928` §3 的 `VER=1` 长度前缀形态；两型的诊断文本一律只带代理与目标的 `host:port`。用户名或密码超出单字节长度前缀（255）落 `net-proxy-config-invalid`——凭据没处安放是配置问题，不是网络故障。
- **头部块有上限**（`AURORA_PROXY_MAX_HEAD_BYTES = 16 KiB`）：不设上限时一个持续不发空行的对端会把读缓冲无界撑大，那是拒绝服务而不是兼容性。分行同时接受 CRLF 与裸 LF（本层只读不回写，为一条换行差异把可用代理判成畸形不值得）；原因短语可缺省。
- **字节读取一律经无符号八位组跳转**：`std::string_view` 的元素是带符号 `char`，`static_cast<std::uint8_t>` 会把 `0x90` 符号扩展成 `0xFF90`，而端口、长度前缀与方法号正是这类字节——这是 SOCKS5 绑定端口读回 `65424` 而非 `8080` 的根因，故本文件所有字节读取共用一枚 `octet()` 出口。应答解析只吃掉自己的长度（`header_bytes` / `consumed`），其后的字节属于隧道；误食首字节会表现成「隧道建立后第一条请求随机失败」，最难排查。

本层不证明「隧道真的通了」（那需要一个假代理进程与真实字节往返），该判据随传输切片兑现。

- 错误码：新增 `net-proxy-protocol`（`domain = net`、`kind = corrupt`、`retryable=false`），同批启用 §10 预留的 `net-proxy-unreachable`（`retryable=true`，代理侧瞬时故障值得重试）与 `net-proxy-auth-required`（`retryable=false`，凭据缺失盲目重试只会刷对端日志）；数据源 `codespec/errors.toml`，`ERROR_CATALOG.md` 与生成头随生成器刷新。
- 回归：`utest_net_proxy_wire` 七例——CONNECT 请求行的 authority-form 与 IPv6 补括号、Basic 凭据逐字节（含手算 base64 与「明文密码不出现在请求里」的反assertion）、应答头部块三态（未出现空行为缺失态、`header_bytes` 恰好停在隧道首字节、裸 LF 形态、缺原因短语）、九类畸形状态行与越上限（上限值进诊断文本）、SOCKS5 方法协商与子协商的逐字节形态（含版本字节与三例凭据长度越界）、`ATYPE` 由解析授权选路（域名 / IPv4 / IPv6 逐字节，名字未授权、256 字节域名、带作用域号三类拒收）、应答的可变地址长度（IPv4 尾随隧道字节仍只吃 10 字节并还原绑定端点、IPv6 22 字节、域名型不还原端点、未知 `ATYPE` 与错版本落 `net-proxy-protocol`、非零 `REP` 仍解析成功）、握手状态到三枚错误码的分岔（`REP` 按 `RFC 1928` §6 逐值断言，含上条纠正后归可达性码的 `X'09'`）。全用例零 socket、零平台头，三平台与 wasm 一致，故无 `AURORA_TEST_SKIP`。

#### 8.8.9 主机名解析：`aurora::net::Resolver`（双栈与竞速切片第二件）

`include/aurora/net/resolver.h` + `src/aurora/net/resolver.cpp` 把「一个主机名 + 一个端口」变成「一组可直接连接的 `Endpoint`」：`lookup()` 是同步形状（供引擎线程与测试逐值断言），`resolve(host, port, ResolveDone)` 是面向使用者的异步形状——阻塞式 `getaddrinfo` 发生在 §8.8.4 的常驻引擎线程上，完成经 `aurora::detail::post_to_main` 回到主线程。平台查表的唯一落点仍在 `src/aurora/net/socket.cpp`（`net::detail::platform_lookup`，的「平台 socket 头唯一落点」不变量继续成立；`<netdb.h>` 与 `getaddrinfo` 不新增受限头之外的落点）。六条定见：

- **数字字面量永不查 DNS，且短路点在注入接缝之前**：`Endpoint::from_ip()` 认得的形态（IPv4 点分、带括号 IPv6、含 zone id）直接产出单条答案，既不让一次网络往返去解析一个自足的字面量，也让测试能同时证明「字面量这条路没走 DNS」——接缝装在短路之后就证不出这一点。
- **异步形状用回调而不是 `Task<Result<…>>`**：解析器在 L1，`Task` / 协程在 L4（`state/async.h`），把 `Task` 写进 `net/` 公共头会让下层反向依赖上层。因此公共头只带 `ResolveDone`，`state/async.h` 的引用只出现在 `resolver.cpp`（实现侧消费 `post_to_main`，与 `Task<T>` 同一条主线程通道，不新增第三种排队形态）。协程包装随绑定层（`Resource`）在上层给出。
- **查表参数只认数字，且不做「本机才有」的过滤**：`AI_NUMERICSERV` 让服务名不参与解析（`/etc/services` 的名字表按机器而异，把它牵进来会让同一份代码给出不同端口）；**不启用 `AI_ADDRCONFIG`**——该标志按「本机当前是否有 IPv6 地址」过滤回报，于是同一份代码在纯 v4 与双栈机器上拿到不同次序与条数，与跨平台一致行为判据冲突；一族实际不可达由连接尝试本身暴露（竞速切片据此换族）。回报也不做排序：地址族偏好属连接策略（Happy Eyeballs 的 200 ms 交错随竞速切片落地），解析层排序会把那个策略拆成两处。缓存同样不在本层——一份带 TTL 的地址缓存是另一个子系统的职责，本层留 `lookup()` 这个无状态出口给它复用。
- **产出恒规范化且去重**：结果经 `endpoint_from_address()` → `Endpoint::from_bytes()`，与文本形态共用同一套 RFC 5952 规范化渲染（不经 `inet_ntop`）；「同族同地址同端口」只留首次出现的一条，且**保持首次出现次序**——列表规模恒为个位数，故用线性判重而非哈希，哈希会把这条唯一事实变成不确定项。
- **三枚码的分岔是排查方向的分岔**：空主机名落 `net-endpoint-invalid`（用法错误不得报成网络故障，否则 `net-dns-failed` 的 `hint` 会让调用方去重试一个永远不会成功的入参）；查表失败与「查成功但零条可用记录」都落 `net-dns-failed`（后者等同不可用，message 必带主机名）；异步排队失败（引擎起不来）把引擎的原因原样带进回调并冠以排队说明，**不静默悬挂**——一次永不触发的回调是本类最难定位的缺陷。
- **接缝只存在于库内**：`net::detail::lookup.h` 的 `set_lookup_hook()` 让全部次序与形态判据在无 DNS、无网络的环境下逐值可断言；它刻意不进公共 API，因为「一个会改变解析结果的公开开关」本身是安全隐患（`getaddrinfo` 结果被替换等于替换了目标主机）。真实平台腿仍有一例：`*.invalid` 是 RFC 6761 保留域，合规解析器必须回 NXDOMAIN，而完全离线的机器同样回失败，故该判据不依赖网络可达性，也不需要 `AURORA_TEST_SKIP`。

- 错误码：新增 `net-dns-failed`（`domain = net`、`kind = io`、`retryable = true`；`hint` 指明数字字面量永不到达本码，故 DNS 本身是被测对象时直接用字面量）。
- 回归：`utest_net_resolver` 七例——字面量在钩子之前短路（v4 / `[::1]` / 带 zone 的 `fe80::1%2`，钩子调用次数须保持 0）、空主机名判成用法错误、去重且保首次次序（同址不同端口算独立条目）、查表失败与空回报同为 `net-dns-failed`（后者诊断含主机名）、真实平台腿对保留域失败、异步完成恰一次且查表腿与回调都不在调用线程上、空回调连查表都不发起。异步用例以 RAII 收敛引擎（`Engine::shutdown()` 幂等），不把在跑的线程留给同 runner 的后续用例——常驻循环与用例自有的事件源驱动方同时等同一注册口会造成二次投递。

#### 8.8.10 系统代理读取：`ProxyEnvironment::from_system()`（代理族第三件）

§11 代理族的「操作系统里配了什么」这一支。纯换算与平台采集分成两半：`src/aurora/net/detail/system_proxy.{h,cpp}` 把 `SystemProxySnapshot`（五个字段：手工开关、服务器表、例外清单、PAC URL、WPAD 开关）压成 `ProxyEnvironment`，零平台头、可逐值断言；`src/aurora/net/system_proxy.cpp` 是**本仓唯一的系统代理 API 落点**（Win32 走 `WinHttpGetIEProxyConfigForCurrentUser`、macOS 走 `SCDynamicStoreCopyProxies`，其余腿回空值），出口类型只有那个快照。七条定见：

- **PAC / WPAD 一律报 `net-proxy-unsupported`，绝不回空集合**：这两类配置的意图就是「流量须经代理」，把它读成「没配」会让办公网流量直连出去且无痕——正是 §11 立「代理不可达不静默回退直连」时要防的那类故障。判定先于手工开关，PAC 与手工项并存时同样不能假装手工项是全部意图。执行脚本本身属非目标（要 JS 引擎），本件只把「这里有个脚本」如实报出来，诊断文本带上脚本 URL。
- **「读不到」与「没配」在类型上就是两件事**：本腿没有系统代理概念（Linux / wasm）→ 回空快照 → `from_system()` 报 `net-platform-unavailable`；通道存在而被拒（注册表访问失败、动态存储无回报）→ 新增的 `net-proxy-config-unreadable`（`retryable = true`）。两者都**不**折算成空集合，否则 `from_environment_or_system()` 会把「策略封锁」表现成「这台机器直连就行」。
- **`fAutoDetect` 的三态不能压成布尔**：WinINet 口径里 `TRUE` 才是「开了自动探测」，`FALSE` 是明确关闭，`-1` 是用户从未表达过偏好；按布尔读会让默认镜像上的每台机器都被判成 WPAD 配置而全线报错。
- **服务器表按 scheme 令牌分槽，槽位与变量集合一一对应**：`http=` → `HTTP_PROXY` 槽、`https=` → `HTTPS_PROXY` 槽、裸项与 `all=` / `other=` / `*` → `ALL_PROXY` 槽、`socks5=` → `ALL_PROXY` 槽并按 `socks5h`（代理解析目标名——系统设置里的 SOCKS 从来是服务端解析）。`ftp=` / `gopher=` 整项略过：本库不发起这两类连接，它们既不决定路由也不该造成故障。`socks=`（Windows 与 IE 口径里的 SOCKS4）报 `net-proxy-unsupported`——配置里没有版本字段，猜成 SOCKS5 会让同一份配置在不同机器上连到不同协议的端口。同槽重复项报 `net-proxy-config-invalid` 而不是后者覆盖前者。
- **主机与例外文法只有一套**：每个项经 `ProxyConfig::parse()`、例外清单经 `NoProxy::parse()`，本件不新造第二套；内层错误码原样透出（`http=https://proxy:8443` 是「代理自身走 TLS」，仍属 `net-proxy-unsupported`，折算成配置畸形会把排查方向带偏），只加「第几项 + 原文」的语境。系统专属令牌 `<local>` / `<-loopback>` 在 `NoProxy` 里建成独立规则形态（见 §8.8.7），不在本件做特判。
- **接缝只存在于库内**：`detail::set_system_proxy_hook()` 让全部判据在不碰真实注册表 / 动态存储的环境下逐值断言。公共 API 里放一枚「改变代理决策来源」的开关，等于让任何调用方能把企业网流量指到直连上去，与「绝不静默绕过代理」的纪律同源冲突——这与 §8.8.9 的解析钩子是同一条理由。
- **合并次序是运维契约**：`from_environment_or_system(reader)` 先读环境变量，任一代理变量存在即**接管**（系统腿不被询问），不做逐槽位合并；容器 / CI / 代理调试现场全靠这条覆盖机器级配置，合并会让「设了却没生效」变成新的排查黑洞。系统腿回 `net-platform-unavailable` 时结果等价于纯环境变量读取（Linux 上这就是一次正常读取），回其它码时原样上抛。

- 错误码：新增 `net-proxy-config-unreadable`（`domain = net`、`kind = io`、`retryable = true`）。链接依赖随之扩面：Windows 加 `winhttp`、Apple 加 `-framework SystemConfiguration -framework CoreFoundation`（均 `PUBLIC` 传导，见根 `CMakeLists.txt`；口径记于 `BUILD_OPTIONS.md`）。macOS 腿在本机不可运行验证，由 `macos (clang, unified)` 作业的 unified 构建阶段（默认装配 + 全部后端/能力/TLS provider 一次配置）做编译与运行验证。
- 回归：`utest_net_system_proxy` 八例——PAC/WPAD/两者并存三类都判成 `net-proxy-unsupported` 且诊断带脚本 URL、没配代理是成功的空集合（带例外清单时例外仍解析）、四类 scheme 令牌落四个槽（`source()` 为 `system:<令牌>`）、裸项归 `all` 且 `ftp=`/`gopher=` 略过（缺省端口沿用配置侧口径）、六类歧义与畸形条目分岔到两码（含 SOCKS4、TLS-to-proxy、同槽重复、`=` 位置颠倒）、`<local>` 与 `<-loopback>` 的匹配面（无限定域名命中、带点与数字字面量不命中、`127.9.9.9` 与 `::1` 命中）、采集钩子三条回报（快照 / 畸形 / 空快照判成 `net-platform-unavailable`）、合并次序四态（接管时系统腿调用次数为 0、无变量时采纳快照、无通道等价环境变量、读失败原样上抛）。全用例零平台 API、零真实环境变量，三平台与 wasm 一致，故无 `AURORA_TEST_SKIP`。

> 本节续见：[088-net-core-4.md](088-net-core-4.md)
