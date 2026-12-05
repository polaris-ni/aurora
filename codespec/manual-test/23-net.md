# net 模块人工测试用例

> **文档状态：临时**
> 本文件按固定格式编写，供程序解析：字段顺序、字段名、值域与分隔符均为约定的一部分，见 §1.5。
> 格式规范与首份示例见 `codespec/manual-test/01-core.md`。

## 1 适用范围与约定

### 1.1 被测模块

`net/` —— 通用网络栈（提案  §17 的落地件），在实测依赖分层中位于 L0（`app::EventSourceRegistry`）之上、L3（HTTP）之下：

| 头 | 职责 |
|:---|:---|
| `net/engine.h` + `net/capabilities.h` | 常驻 poll 线程引擎与九枚能力位（`tls` 由被编译进来的后端探测口回答） |
| `net/transport.h` | 异步流式传输 `StreamTransport` / `StreamListener`（TLS 之下的那条流） |
| `net/tls.h` | `TlsContext` / `TlsVersion` / `PeerCertificate` / `TlsTransport`：TLS 通道，握手成功后与 L1 流同构 |
| `net/resolver.h`、`net/proxy.h` | 名称解析与代理配置（本文件的用例只作前置，不单独出题） |
| `net/http_binding.h` | 声明式交付面：`deliver` / `bind_resource` / `deliver_stream` / `image_fetcher`（把一次交换接成 `Task` 与三态资源，并把取消接回套接口） |
| `net/observability.h` | 进程级 `ExportPolicy` 与两段式呈现：`ExportSurface` / `FieldClass` / `allows` + `present`（只做脱敏，不依赖 HTTP） |
| `net/http_observability.h` | 网络活动存储与事件总线：`HttpStage` / `StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `NetEventSink` 与七枚配置查询口；Inspector 的 `/api/network*` 与 MCP 的两枚网络工具消费它 |
| `net/connectivity.h` | 链路态监听：`NetworkState` / `ConnectivitySource` / `ConnectivityChangeCause` / `ConnectivityFact` / `ConnectivityChange` / `ConnectivityOptions` / `ConnectivityMonitor` / `ConnectivityRegistration`；同步读 OS 路由事实，`/api/network` 顶层的 `connectivity` 对象与 `snapshot()` 同源 |

本文档覆盖四类判据：**① 必须出站才能成立的**——真实公网证书、真实对端的 ALPN 协商、真实 TLS 记录层上的往返；**② 必须有宿主帧循环参与的**——三态资源在真实帧循环里的逐支可视落地（`TC-NET-007`）；**③ 必须有真实进程间通道参与的**——进程级活动存储被真实宿主记账后，经 HTTP 端点与 MCP stdio 在另一进程取回（`TC-NET-008`）；**④ 必须改动真实链路状态的**——拔线 / 关网卡 / 删缺省路由之后采集腿读到的三档事实（`TC-NET-009`）。第四类是离线替身证明不了的那半截：`FakeEngine` + 注入钩子只能证明判据层对读数的反应，证明不了这台机器上读到的路由事实真是那样。第二类离线单测做不到：`tests/unit/` 里没有装帧循环的宿主，回投与唤醒这一段在测试里一律走「无投递器即同线程直调」那条腿，于是取消、失败与迟到结果这些「要看得见」的结局只剩运行期证据。第三类同样离线单测做不到：`utest_net_observability` 与 `utest_inspector_server` 里的交换、存储与端点都在同一进程、同一枚夹具内，MCP 的 stdio 往返也只在集成测试里出现；「一枚宿主进程记账 → 端点呈现 → 另一进程消费」这条链路只有两进程形态能证。离线可跑的判据（自签桩下的握手、未知 CA 被拒、过期证书、危险开关、pin 判定、ALPN 无交集、取消与关闭结局）全部在 `tests/unit/utest_net_tls.cpp` 里，**不在本文档重复**——重复记录会让「手工跑过」与「CI 跑过」两种证据在读者眼里混成一种。本口径自声明式交付面切片起追加第 ② 类、自网络可观测性切片起追加第 ③ 类、自链路态监听切片起追加第 ④ 类，第 ① 类的取舍不变。

### 1.2 执行载体

| 载体 | 构建目标 | 用途 |
|:---|:---|:---|
| `tools/verify/tls_live_probe.cpp` | `aurora_verify_tls_live` | 对真实公网端点跑六段自动判据：能力位 → 缺省口径握手 → 证书四项摘要 → ALPN → 加密通道往返 → pin 反向 |
| `examples/demos/demo_net_http.cpp` + `tools/servers/aurora_mcp.cpp` | `demo_net_http`、`aurora_mcp` | 宿主产生真实 HTTP 交换并以 `AURORA_INSPECTOR_PORT=6280` 起 `InspectorServer`；另一进程以 MCP stdio 调两枚网络工具。端口发现沿用 MCP 既有方案 ③：工具入参 `session`（`"6280"` 或 `"127.0.0.1:6280"`）> 环境变量 `AURORA_INSPECTOR_PORT` > 缺省 `6280`，主机恒 pin 到回环 |
| `tools/verify/net_connectivity_live_probe.cpp` | `aurora_verify_net_connectivity` | 真实路由 / 接口表上的链路态读数：自动段（首快照、订阅首拍、`snapshot()` 只读、句柄移动）与 `--expect online\|offline` 两枚等待段，供人工在三段链路操作之间各跑一次 |

探针的命令行口径（`aurora_verify::parse_command_line`）：

| 选项 | 值域 | 缺省 | 用途 |
|:---|:---|:---|:---|
| `--host` | DNS 名 | `www.example.com` | SNI 与主机名核对的输入 |
| `--port` | `1`–`65535` | `443` | TLS 端口的 TCP 端口 |
| `--alpn` | 单条 ASCII 标识 | 不发 ALPN 扩展 | 宣告一枚 ALPN 标识（`http/1.1` 在目标端点上协商得出，别的标识会被对端拒绝） |
| `--backend` | 单条后端 id | 走缺省候选链 | 将每次握手**指名**给某一枚后端（取值来自 `available_tls_backends()`）；指名字段只接受一个 id，且指名的那一条永不回落 |
| `--interactive` | 开关 | 关 | 在核对证书字段后暂停，供与浏览器逐项比对 |

**退出码即结论**：`0` 全部判据通过、`1` 有 `[FAIL]`、`2` 环境不可用（`[SKIP]`，两种成因：本腿没有 TLS 后端，或 DNS／出站路径不可用）。探针**不进 CTest**（`aurora_add_verify_probe` 的 `EXCLUDE_FROM_ALL` 与出站要求，见 §1.8），产品输出经 `AURORA_LOG_RAW` 走 stdout，因此 `[PASS]` / `[FAIL]` 行可直接重定向成文本比对。

**链路态探针的命令行口径**：`--expect auto|offline|online`（缺省 `auto`）与 `--timeout <1..300>`（缺省 20 s，单段等待上限）。`auto` 段全自动、不需要任何人工动作；`offline` / `online` 段等状态落到指定值，超时即 `[FAIL]`。退出码与上表同口径：`0` 全通过、`1` 有 `[FAIL]`、`2` 环境不可用（本构建没有采集腿，`source=none`，判据行明写「无源 → `Unknown`」）、`64` 命令行用法错误。探针**零出站**，故缺省路由被删掉之后它照样能跑——这正是第 ④ 类判据成立的前提。

**引擎生命周期是载体的一部分**：探针没有宿主帧循环，`main` 的第一条语句构造一枚 `EngineScope`，其析构显式调用 `Engine::instance().shutdown()`。少了这一步，常驻线程会跨过 `main` 的返回，在静态拆除阶段撞上已经不可依赖的加锁与 join（机制与裁决见 [`specification/06-app-platform.md`](../specification/06-app-platform.md) §8.8.4 与提案 §16 第 18 项）。执行时**退出码 139 不是判据失败**，而是这条收敛缺失或平台运行时拆除次序出问题，须按缺陷处理。

**可观测性载体的端口发现**：`demo_net_http` 经 `run_demo` 在环境变量 `AURORA_INSPECTOR_PORT` 被设置时启动 `InspectorServer`（未设置则完全静默，不占端口），故用例显式给出该变量；MCP 客户端侧按上表的方案 ③ 解析会话，用例在每次工具调用里显式传 `session`，避免执行环境里残留的同名变量把请求引到别的实例。该变量要求全串十进制 `1..65535`，脏值回落缺省 `6280`（[`specification/08-tooling.md`](../specification/08-tooling.md) §5.4）。`AURORA_BUILD_INSPECTOR_SERVER=OFF` 的构建根本不产出这两枚端点；`AURORA_ENABLE_DEBUG=OFF` 的构建端点存在但恒回 `{available:false, reason}`——用例以前置条件排除这两种形态，它们的判据在各构建的自动化用例里。

### 1.3 执行环境

| 项目 | 要求 |
|:---|:---|
| 平台 | 四条腿：Windows 本机（MinGW/GCC + Ninja，系统栈 Schannel）、WSL Ubuntu（POSIX `poll`，分别以**内置源码 mbedTLS** 与 **OpenSSL provider**，外加一条两者**同时在案**的共存腿） |
| 构建 | 每腿一个独立构建目录；WSL 各腿需 `-DAURORA_BUILD_TESTS=ALL -DAURORA_BUILD_VERIFY_TOOLS=ON`，其中 mbedTLS 腿用 `-DAURORA_ENABLE_NET_TLS_MBEDTLS=ON`（源码在 `third_party/mbedtls`，无需开发包），OpenSSL 腿用 `-DAURORA_NET_TLS_PROVIDERS=<static\|shared>:<安装根>`（列表可多条，条目间以 `,` 或 `;` 分隔） |
| 终端 | 支持 UTF-8 输出；可分离重定向 stdout 与 stderr |
| 网络 | **需出站访问 443**（本文档是全仓唯一允许出站的测试面）；`--host` 换成别的公网端点时 §2 的字段值断言须随之重取 |
| 对照 | 证书字段的独立对照源为浏览器证书查看器或 `openssl s_client -connect <host>:443 -servername <host>`（后者不受本库代码影响，故是有效的外部对照） |

**信任库差异**：Linux 两腿读的是各自引擎配置的 CA 束（内置源码 mbedTLS 腿由本层读入系统常规 CA 束文件，OpenSSL provider 腿走 `SSL_CTX_set_default_verify_paths`），Windows 腿读系统 ROOT 存储。因此同一张证书在两处「被谁信任」的成因不同，§2 只断言**结论**（成功 / 被拒及其错误码），不断言链的中间节点。

### 1.4 用例编号规则

格式 `TC-<模块段>-<三位序号>`，本模块段为 `NET`，自 001 起连续编号。

### 1.5 用例字段清单与格式规范

每条用例由**六个固定字段**组成，排布于同一张 Markdown 表格内。**字段顺序固定、字段名一字不差、每字段独占一行、单元格内不换行**（需要多条内容时用 `<br>` 分隔）：

| 序号 | 字段 | 格式 | 正则约束 | 说明 |
|:--:|:---|:---|:---|:---|
| 1 | 用例编号 | 单行 | `^TC-[A-Z0-9]+-\d{3}$` | 模块内唯一且不复用 |
| 2 | 测试目的 | 单行 | 自由文本 | 一句话，指向**单一**验证目标 |
| 3 | 前置条件 | 单行 | 自由文本 | 只描述**环境状态**；「必须先执行某用例」属依赖用例字段，不在此重复 |
| 4 | 依赖用例 | 单行 | `^无$` 或 `^TC-[A-Z0-9]+-\d{3}(, TC-[A-Z0-9]+-\d{3})*$` | 见下方规范 |
| 5 | 操作步骤 | 条目列表 | 每条目以 `^\d+\. ` 开头，条目间以 `<br>` 分隔 | 自 1 起连续编号 |
| 6 | 预期结果 | 条目列表 | 同操作步骤；编号是步骤号的**子集** | 见 §1.6 |

**依赖用例字段规范（四条硬性要求）：**

1. 无依赖时**必须**写 `无`，不得留空、不得写 `-`、`N/A`、`none` 等变体。
2. 有依赖时写**用例编号全称**（含模块段），不写省略形式；跨模块依赖同样写全称。
3. 多项依赖以**半角逗号加一个空格**（`, `）分隔；逗号前后不得出现空格以外的字符。
4. 多项依赖的**排列顺序即依赖先后**——先决者在前。因用例按编号升序声明，等价于按被依赖用例的**编号升序**排列。

**模块级约定**：各腿的 configure 与构建统一置于 `TC-NET-001`；其余用例不重复构建，通过依赖用例字段间接依赖该用例产出的探针可执行文件。

**为什么必须统一格式**：本文件由 `tools/check/check_manual_test_format.py` 解析守护（CTest 用例 `check_manual_test_format`，校验字段名与顺序、取值域、依赖拓扑、步骤-预期同号映射与执行记录表格式）。上述约定使每个字段可用**单条正则**校验，无需自然语言推断。

### 1.6 操作步骤与预期结果编号规则

**预期结果与操作步骤同号一一对应**：`预期结果 N` 即「步骤 N 的对应结果」。

1. 预期结果的序号**等于**其对应步骤的序号，两者严格相等——不得因省略而重排、压缩或重新连续编号。
2. 纯执行步骤**不产生预期结果**，其序号在预期结果列表中直接跳过。
3. 故预期结果的序号**不要求连续**，条数也无需等于步骤数。
4. 步骤列表中，纯执行步骤在文本末尾标注「（纯执行，无预期结果）」，供与预期结果列表逐号对照。

示例：某用例有步骤 1、2、3、4，其中步骤 3 为纯执行步骤，则该用例的预期结果共 3 条，编号为 1、2、4。

**该规则解决的问题**：执行者按步骤顺序推进时，编号本身即是映射关系，无需自行推断「这条预期结果对应哪一步」；执行记录可借步骤号精确落到失败点。

### 1.7 判定与记录

| 结果 | 含义 |
|:---|:---|
| PASS | 全部非空预期结果均满足 |
| FAIL | 任一非空预期结果不满足；须在记录表登记该预期结果对应的**步骤号**、实际现象与缺陷编号 |
| BLOCKED | 前置条件无法满足（如载体构建失败），未开始执行 |
| SKIP | 主动判定不适用于本环境（如被测平台与用例限定平台不符） |

探针输出里的**字节数、耗时、证书有效期与序列号**属可变部分，判定时只核对形态与是否出现，不比对具体值（`TC-NET-006` 的跨腿一致性除外——它比的是同一时刻同一端点的同一摘要）。

**执行记录表格式**（列顺序固定）：

| 列 | 格式 | 允许值 / 正则 |
|:---|:---|:---|
| 用例编号 | 单行 | 与 §2 用例编号一致 |
| 执行日期 | 单行 | `^\d{4}-\d{2}-\d{2}$` |
| 执行人 | 单行 | 自由文本 |
| 结果 | 单行 | `PASS` / `FAIL` / `BLOCKED` / `SKIP` |
| 失败步骤号 | 单行 | 留空（未失败或未执行），或 `^\d+(, \d+)*$`（多个以半角逗号加一个空格分隔） |
| 实际现象 | 单行 | 自由文本 |
| 缺陷编号 | 单行 | 留空或缺陷单号 |
| 备注 | 单行 | 自由文本 |

### 1.8 覆盖取舍

| 不做的项 | 理由 |
|:---|:---|
| 探针不进 CTest | 出站的成败不由本库决定（公网端点的证书轮换、限速、DNS 都可能让一条判据变红），把这种噪声接进门禁会让红灯失去归因价值；提案 §17 的切片纪律「不跨切片留红灯」因此要求这类用例只能手工触发 |
| 不做公网服务端互操作矩阵（各站点的实现偏差） | 判据是「本库的客户端在真实链上走得通」，不是「本库能通过任意服务器的考验」；后者要维护一枚不断漂移的站点集合，属另一件事 |
| 吊销检查（CRL / OCSP）不出题 | 各后端引擎一律不做吊销判定（见 [`specification/06-app-platform.md`](../specification/06-app-platform.md) §8.8.18），已知边界而非疏漏 |
| 会话恢复 / 0-RTT / 重协商的服务端侧 | 接缝只暴露「数据阶段可外发握手字节」这一条例外通路，服务端发起的形态需要一枚可控服务器，属离线用例范围 |
| 逐平台等待集并入宿主主循环 | 提案 §16 第 12 项把它收窄为宿主可选项，仓内宿主一律走常驻引擎线程 |

## 2 用例清单

### 2.1 装配与构建基线

#### TC-NET-001 多腿 configure 与探针构建，含共存装配与 provider 探测的失败形态

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-001 |
| 测试目的 | 验证 TLS 后端的装配唯一决策点：系统栈开关、OpenSSL provider 列表与内置 mbedTLS 开关**各自独立生效**（给了 provider / 内置 mbedTLS 也保住系统栈那条腿）、provider 逐条探测推导引擎宏、路径非法 / 同种类重复时 configure 期即失败，以及 Linux 无任何后端（既无 provider 也不开内置 mbedTLS 与系统栈）时的诚实降级 |
| 前置条件 | 本机有 Windows 与 WSL 两条腿；WSL 内已安装 OpenSSL 的开发文件（构成一枚「安装根」）；mbedTLS 由仓库内置源码构建，**不需要**开发包（`third_party/mbedtls` 随 checkout 就位） |
| 依赖用例 | 无 |
| 操作步骤 | 1. Windows 腿：不给任何 provider，`cmake --preset ninja` 后 `cmake --build build --target aurora_verify_tls_live`（纯执行，无预期结果）<br>2. 查看该次 configure 的输出中 `TLS backend:` 那一行，并确认产物存在<br>3. WSL mbedTLS 腿：`cmake -S <仓> -B <新目录> -G Ninja -DAURORA_BUILD_VERIFY_TOOLS=ON -DAURORA_ENABLE_NET_TLS_MBEDTLS=ON` 后构建同一目标（纯执行，无预期结果）<br>4. 查看该次 configure 的 `TLS backend:` 行与构建退出码，再从生成的 `build.ninja` 里取三枚 mbedTLS 归档在链接行上的先后次序<br>5. WSL OpenSSL 腿：同法以 `-DAURORA_NET_TLS_PROVIDERS=shared:/usr` configure 并构建（纯执行，无预期结果）<br>6. 查看该次 configure 的 `TLS backend:` 行与构建退出码<br>7. 把 provider 的安装根改成一枚不存在 `include/` 的目录再 configure 一次<br>8. Linux 腿既不给 OpenSSL provider、也不开内置 mbedTLS（`-DAURORA_ENABLE_NET_TLS_SYSTEM=OFF`）再 configure 一次，并跑一条只查能力位的用例<br>9. WSL 共存腿：同法以 `-DAURORA_ENABLE_NET_TLS_MBEDTLS=ON -DAURORA_NET_TLS_PROVIDERS=shared:/usr` configure 并构建库与测试可执行，查看该次 configure 的 `TLS backend:` 行数与构建退出码<br>10. 该共存腿的探针不带参数跑一次（读取 `backends on this leg:` 行与 `backend :` 注记），再各以 `--backend mbedtls`、`--backend openssl` 各跑一次<br>11. 同一共存腿上以 `-DAURORA_NET_TLS_PROVIDERS=shared:/usr,shared:<另一枚 OpenSSL 安装根>` 再 configure 一次<br>12. 该共存腿跑 TLS 两套件：`--run utest_net_tls_backend` 与 `--run utest_net_tls` |
| 预期结果 | 2. configure 日志为 `TLS backend: system stack (Schannel)`；构建 rc=0 且产出 `aurora_verify_tls_live.exe`<br>4. configure 日志为 `TLS backend: bundled mbedTLS (third_party/mbedtls source build)`；构建 rc=0；链接行上三枚归档的次序是 `libmbedtls.a` 在 `libmbedx509.a` 之前、`libmbedx509.a` 在 `libmbedcrypto.a` 之前（GNU ld 左到右求解，被依赖者须在右）<br>6. configure 日志为 `TLS backend: provider OPENSSL (shared) from /usr`；构建 rc=0<br>7. configure **失败**（非零退出），诊断打印实际检查过的 `include/` 与 `lib/` 组合；不得出现「configure 成功但一条后端也没装」的静默降级<br>8. configure 成功且日志里除 `TLS backend: system stack disabled (AURORA_ENABLE_NET_TLS_SYSTEM=OFF)` 外没有任何 `TLS backend:` 行，能力位用例回报 `capabilities().tls == false`，请求 TLS 通道落 `net-tls-engine-unavailable`（不存在退回明文的通路）<br>9. configure 日志同时出现 `bundled mbedTLS (third_party/mbedtls source build)` 与 `provider OPENSSL (shared) from /usr` 两行——内置 mbedTLS 与 OpenSSL provider 在同一次装配里各就位，互不挤掉；构建 rc=0<br>10. 不带参数时 `backends on this leg:` 行同时列出 `openssl` 与 `mbedtls`（缺省链按优先级降序，`backend :` 注记是其中排在前的那枚），两次带 `--backend` 的运行各以指定那一枚完成真握手，判据行 `the designated backend served the handshake (a designation never falls back)` 为 `[PASS]` 且 `backend :` 注记与指定值逐字相同；三次运行退出码同为 0<br>11. 两条 entry 推导到同一后端种类时 configure **失败**，诊断说明「同一种类至多一枚 provider」<br>12. `utest_net_tls_backend` 全绿（注册表与候选链的离线判据，不触网）；`utest_net_tls` 在本腿失败数为 0，且 `every_registered_backend_completes_a_real_handshake` 逐枚各完成一次真握手而非只跑缺省那一枚 |

### 2.2 真实公网链上的握手与摘要

#### TC-NET-002 缺省口径对真实证书的握手与证书四项摘要

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-002 |
| 测试目的 | 验证「校验默认开启且只用系统信任库」这一缺省口径在真实公网证书上成立，且 `peer_certificate()` 的四项字段来自真实证书 |
| 前置条件 | `TC-NET-001` 的三腿产物齐备；本机可出站访问 443；浏览器或 `openssl s_client` 可用于独立对照 |
| 依赖用例 | TC-NET-001 |
| 操作步骤 | 1. 三腿各运行一次 `aurora_verify_tls_live`（不带 `--alpn`）<br>2. 核对首段的能力位判据行<br>3. 核对缺省口径握手那一条判据行<br>4. 核对 `subject` / `issuer` / `valid` / `spki` 四行注记都非空<br>5. 用独立对照源取同一端点的证书，逐项比对主体、签发者与有效期<br>6. 核对 SPKI 摘要的形态 |
| 预期结果 | 1. 三腿退出码均为 `0`，输出末尾为 `result: PASS (exit 0)`<br>2. `[PASS] capabilities().tls reports the assembled backend`<br>3. `[PASS] handshake against the real chain in the system trust store succeeds`——真实证书在**未经任何追加**的系统信任库下被接受<br>4. 四行注记均有值：`subject` 含该端点的 `CN=`，`issuer` 是公网 CA 而非自签，`valid` 是两个 ISO-8601 时刻的区间且当前时刻落在其中<br>5. 主体与签发者与对照源逐字一致；有效期与对照源相符（秒级偏差不计）<br>6. `spki` 是 44 字符的 base64（结尾一枚 `=`）且只含 base64 字符集，即 `base64(SHA-256(DER(SubjectPublicKeyInfo)))` 的形态，不是十六进制指纹也不是整证摘要 |

### 2.3 ALPN 与加密通道上的往返

#### TC-NET-003 ALPN 宣告与协商回报

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-003 |
| 测试目的 | 验证 ALPN 在真实服务器上的两种结局都有确定形态：协商出标识时如实回报，对端不选时如实回报而不是伪造空串 |
| 前置条件 | 三腿产物齐备且可出站；目标端点在 `--alpn http/1.1` 下的行为已知（公网端点可能选中也可能拒绝该标识） |
| 依赖用例 | TC-NET-001 |
| 操作步骤 | 1. 三腿各运行 `aurora_verify_tls_live --alpn http/1.1`（纯执行，无预期结果）<br>2. 核对 ALPN 那一条判据行的三种可能形态<br>3. 三腿各运行不带 `--alpn` 的探针，与步骤 1 的判定行数对照<br>4. 任一腿以 `openssl s_client -alpn http/1.1 -connect <host>:443` 观察服务器是否选用该标识，作为独立对照 |
| 预期结果 | 2. 该行的结局只能是三种之一，且各腿各自成立即可（不做跨腿强制）：`[PASS] ...` 携协商出的 `http/1.1`；或 `[PASS] peer selected no ALPN id` 后一句说明通道仍可用；或 `[PASS]` 那条形为 `net-option-conflict` 的回报——**绝不允许**把「未协商」呈现为空串<br>3. 两次运行的判据行数相同，差别只在 ALPN 那一条的文案：不带 `--alpn` 时该行是「未宣告 ⇒ 回报形态不符而不是伪造空串」，带时才是协商结果本身（空集合必须不产缓冲，带着空表调用会让 ClientHello 发不出去，故这条判据在无宣告时同样要落一次确定性回报而不是缺席）<br>4. 对照源的结论与本腿回报一致：对照显示服务器未选择该标识时，本腿必须报「对端未选」而不是报协商成功 |

#### TC-NET-004 加密通道上与明文流同构的 HTTP/1.1 往返

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-004 |
| 测试目的 | 验证握手成功后的通道与 L1 流逐字同构：一条 `GET` 写得出去、响应读得回来，且记录层的分帧对上层不可见 |
| 前置条件 | 三腿产物齐备且可出站 |
| 依赖用例 | TC-NET-001 |
| 操作步骤 | 1. 三腿各运行探针（不带 `--alpn`）（纯执行，无预期结果）<br>2. 核对往返那一条判据行与其后的字节数注记<br>3. 观察 `received` 注记的字节数量级<br>4. 三腿各运行一次离线 TLS 套件的载荷跨记录用例（`aurora_test_runner --run utest_net_tls`，只看那一条） |
| 预期结果 | 2. `[PASS] response over the encrypted channel starts with HTTP/1.`，且 `received <N> bytes` 中 `N > 0`<br>3. `N` 与该端点一次真实首页响应的量级相符（数百字节至数千字节，不是 0、不是被截断的一枚记录大小）<br>4. 载荷跨记录往返那条为 OK：响应分片落在任意记录边界上都不影响上层拿到完整字节 |

#### TC-NET-005 SPKI pin 的反向判定与危险开关不遮蔽 pin

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-005 |
| 测试目的 | 验证 pin 集合外的公钥一定被拒，且拒因来自 pin 而不是别的分支——「不设防」与「防错对象」必须能分别表达 |
| 前置条件 | 三腿产物齐备且可出站 |
| 依赖用例 | TC-NET-001 |
| 操作步骤 | 1. 三腿各运行探针——其第六段会另起一条连接，用**改过一字符的真实摘要**作 pin（纯执行，无预期结果）<br>2. 核对 pin 那一条判据行<br>3. 核对该行紧随的 `observed:` 注记<br>4. 离线套件里跑「危险开关不遮蔽 pin」那条用例作正向配套 |
| 预期结果 | 2. `[PASS] a public key outside the pin set is rejected with net-tls-pin-mismatch`<br>3. `observed:` 里的错误码逐字为 `net-tls-pin-mismatch`，且消息体携带命中的摘要值（便于运维定位是哪一枚 pin 过期）；不得是 `net-tls-cert-rejected` 或握手类码——那说明判定发生在链之后或根本没发生<br>4. 该用例为 OK：`allow_insecure_certificate` 置真时 pin 仍生效，链校验跳过只影响链与主机名 |

### 2.4 跨腿一致性

#### TC-NET-006 同一真实端点的跨腿逐值一致性

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-006 |
| 测试目的 | 验证三条后端腿对同一真实端点给出同一结论与同一摘要，即跨平台一致行为在 TLS 层成立 |
| 前置条件 | 三腿产物齐备且可出站；三腿在同一次维护窗口内运行（证书轮换会让摘要合理地不同，属时间差而不是不一致） |
| 依赖用例 | TC-NET-001, TC-NET-002 |
| 操作步骤 | 1. 三腿各运行一次探针并把 stdout 分别重定向到三个文件（纯执行，无预期结果）<br>2. 比对三段的 `[PASS]` / `[FAIL]` 计数与退出码<br>3. 比对三段的 `spki` 行<br>4. 比对三段的 `subject` 与 `issuer` 行<br>5. 各腿再跑一次离线 TLS 套件（`aurora_test_runner --run utest_net_tls`），核对通过数与跳过数 |
| 预期结果 | 2. 三腿退出码同为 `0`，`[FAIL]` 计数同为 0<br>3. 三腿的 `spki` 逐字相同（同一张真实证书的 SPKI 摘要与后端无关；这条是 pin 计算跨腿可移植的唯一证据）<br>4. 三腿的 `subject` 与 `issuer` 文本逐字相同<br>5. 每腿 TLS 套件的失败数为 0；跳过只允许两枚，一是「本构建有后端，故无后端落点那例按环境缺失跳过」（每腿都有），二是 provider 腿缺少该能力对应的原生件（如 mbedTLS 3.6.5 无 PKCS#12 读取器 ⇒ 客户端身份那条，见 [`../specification/06-app-platform.md`](../specification/06-app-platform.md) §8.8.18）；离线用例不得因缺出站而跳过 |

### 2.5 声明式交付面在宿主帧循环里的三态

#### TC-NET-007 `Resource` 的三态逐支可视，且 `reload()` 的取消落到套接口上

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-007 |
| 测试目的 | 验证一次真实 HTTP 交换经 `net::http::bind_resource` 接成三态资源后，在宿主帧循环里把 Loading / Ready / Failed 三支逐支落地，且 `reload()` 的取消是真的掐断在途连接而不只是丢弃结果 |
| 前置条件 | `ninja` 预设的构建目录已 configure 且能建 `demo_net_http`；本机可绑 `127.0.0.1` 的临时端口（**全程不出站、可在断网环境执行**）；stderr 未被丢弃——判据的一半在日志里 |
| 依赖用例 | 无 |
| 操作步骤 | 1. `cmake --build build --target demo_net_http` 并运行 `build/demo_net_http.exe`，同时观察其 stderr（纯执行，无预期结果）<br>2. 起手立刻读窗口里的文本块与日志<br>3. 不做任何输入，等文本块自己变化后再读同一处<br>4. 按一次 `reload`，并在文本块仍是 `loading…` 的那段窗口内再按一次（桩的停顿就是应答前那次带超时的探针读，这一枚按得到）<br>5. 按 `stop / resume serving` 关掉供答，再按一次 `reload`<br>6. 再按一次 `stop / resume serving` 恢复供答，然后按 `reload` |
| 预期结果 | 2. 文本块为 `loading… (reload again within this pause to cut the exchange mid-flight)`，日志同文本一行，并先于它出现 `accepted a connection`<br>3. 文本块变成 `seq=1  status=200  the socket is the truth`，日志里 `answered, closing the connection` 早于这一行——即「对端已写出」与「宿主看见」之间确有间隔，但这一变化不依赖任何输入事件<br>4. 日志出现 `request vanished before the answer (that exchange was cancelled)` 或 `peer vanished before the answer (that exchange was cancelled)`（桩读请求那一枚、与应答前那枚探针读，任一读到对端收摊都算；只丢结果的取消两枚都读不到东西）：前一次那条连接被掐断，这是取消落到套接口上的唯一硬证据；文本块最终落到更大的序号上，前一次的迟到结果没有盖住这一次<br>5. 文本块进 Failed 支 `failed: http-protocol-error - peer closed before the body was complete`，日志给出 `serving halted: connection closed without an answer`；窗口不崩、不白屏，`Resource` 的错误侧就是这一行的全部来源<br>6. 文本块回到 Ready 支且序号比第 5 步之前更大：失败不是终态，同一枚资源可继续重发 |

**本用例只核对形态，不比对时刻**：第 3 步「对端已写出 → 宿主看见」之间的间隔由帧循环的唤醒时机决定，本机实测在数百毫秒到数秒之间浮动（宿主回投与唤醒属 `app` 层的既有行为，不是本交付面的判据），因此它只记为观察、不作红灯；若该间隔变成「直到下一次输入才落地」，才算唤醒丢失，按缺陷处理。

**桩在写出应答之前先做一次探针读**（带 1.5 s 超时的第二次 `read_some`），而不是睡一段固定时长：睡出来的停顿留下的窗口是「对端已经写完一份没人收的应答」，客户端那一侧照常收到完整字节，取消只发生在结果投递上——第 4 步要看的「对端读到收摊」在那种形态里根本不可能出现，用例退化成「日志里有没有那一行」的赌博。探针读把「客户端还在等」与「客户端已经收摊」分成两种**线上事实**：还在等的只会让这次读超时，被取消的那一条交出一次真实的读端收摊。于是这段窗口既是 Loading 分支的可见时间，也是人工按得到 `reload` 的取消窗口（1.5 s），一物两用。

**桩侧两处形态缺陷（2026-10-17 补跑时由真机暴露，同批已修）**：其一，读请求窗口 500 ms 短于宿主帧循环的请求写出延迟——`reload()` 起的新交换经回投节奏写出请求头，实测可到数秒，桩等不到就打了「`request vanished`」，把「暂时还没来」误报成「已取消」（两类事实混进同一条日志，取消判据失去分辨力）；修法是第一读放宽到 5 s 且**读超时不计收摊**（继续等，只有真错误或对端 FIN 才退出本环；取消仍会立刻以真实收摊打断等待，窗口语义不变）。其二，早退路径靠局部 socket 析构 `close`，套接口缓冲里若有未读数据，Windows 会以 RST 代 FIN——客户端那侧的失败形态从干净的 EOF（`http-protocol-error - peer closed before the body was complete`）被扭曲成 `net-recv-failed (os_error=10053)`，第 5 步的 Failed 分支判据认不出「桩主动收摊」这一支；修法是早退先排空一轮（读到超时或对端收摊）再 `close`，让缓冲无未读数据、close 走 FIN。两条修法都只动桩、不触客户端与库，修复后第 4–6 步判据逐字到位（见执行记录 2026-10-17 行）。

### 2.6 进程级记账与跨进程消费

#### TC-NET-008 真实 Inspector 宿主上的活动表、逐跳时间线与 MCP 两枚工具的返回

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-008 |
| 测试目的 | 验证一枚真实宿主进程里由 HTTP 交换产生的活动记录，可经 `GET /api/network`、`GET /api/network/request` 与 MCP 的两枚网络工具（stdio）在另一进程取回同一份已脱敏的活动条目与逐跳时间线，且过滤、缺参、未知 id 的分流与规格一致 |
| 前置条件 | `ninja` 预设构建目录已 configure 且能建 `demo_net_http` 与 `aurora_mcp`；该构建 `AURORA_BUILD_INSPECTOR_SERVER=ON` 且 `AURORA_ENABLE_DEBUG=ON`；端口 6280 空闲；本机可用 `curl`；有一个能以 stdio 启动 `build/aurora_mcp.exe` 的 MCP 客户端（或按 `Content-Length` 分帧自行发 JSON-RPC 2.0）；stderr 未被丢弃 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 构建载体：`cmake --build build --target demo_net_http aurora_mcp --parallel`（纯执行，无预期结果）<br>2. 以 Inspector 端口启动宿主并分离重定向：`AURORA_INSPECTOR_PORT=6280 ./build/demo_net_http.exe 1> net_out.txt 2> net_err.txt`（纯执行，无预期结果）<br>3. 等 `net_err.txt` 同时出现 Inspector 启动行与首条应答行后，请求 `curl -s http://127.0.0.1:6280/api/network`，核对顶层字段与首条活动条目的全部字段<br>4. 从首条条目取 `request_id` 与 `host`，请求 `curl -s "http://127.0.0.1:6280/api/network/request?id=<该值>"`，核对 `entry` 与 `timelines` 的逐跳结构<br>5. 请求 `curl -s -i "http://127.0.0.1:6280/api/network?limit=1&host=<步骤 4 的 host>&status=200"`，再分别请求 `limit=abc` 与 `status=70000` 两枚反例<br>6. 请求 `curl -s -i "http://127.0.0.1:6280/api/network/request"`（缺 `id`）与 `curl -s -i "http://127.0.0.1:6280/api/network/request?id=no-such-id"`（未知 id）<br>7. 用 MCP 客户端以 stdio 启动 `build/aurora_mcp.exe`，依次发 `initialize` 与 `tools/list`，核对工具总数与两枚网络工具的声明<br>8. 发 `tools/call`：`list_network_activity` 先以 `{"session":"6280"}` 调用，再以 `{"session":"6280","limit":1,"host":"<步骤 4 的 host>","status":200}` 调用；把两次返回与步骤 3 / 步骤 5 的 REST 响应对照<br>9. 发 `tools/call`：`describe_network_request` 以 `{"session":"127.0.0.1:6280","request_id":"<步骤 4 的 request_id>"}` 调用，把返回与步骤 4 的 REST 响应对照<br>10. 关闭 MCP 客户端并结束宿主进程（纯执行，无预期结果） |
| 预期结果 | 3. `net_err.txt` 同时含 `InspectorServer started on http://127.0.0.1:6280` 与 `answered, closing the connection`；`/api/network` 回 200，体为 `{available:true, count:N, dropped:0, truncated:0, entries:[…], connectivity:{state, source, generation, stale, since_ms, last_failure}}`（`N` ≥ 1，每按一次 `reload` 加 1；`connectivity` 是链路态对象，字段集合固定，取值与 `snapshot()` 同源，见 TC-NET-009）；首条 `method=GET`、`path=/quote`、`host=127.0.0.1:<桩端口>`、`hop=0`、`pass=0`、`status=200`、`error_code` 为空串、`error_class` / `failed_stage` 为 `null`、`sent` 与 `received` 均 > 0、`in_flight=false`、`abandoned=false`、`reused_connection=false`、`from_cache=false`、`truncated=false`；`request_id` 是 36 字符 UUIDv4 文本（8-4-4-4-12，第三段首字符 `4`，第四段首字符落 `8`/`9`/`a`/`b`）<br>4. `available=true`、`request_id` 与查询值逐字相同、`entry` 与步骤 3 的首条逐字段相同；`timelines` 恰 1 条（本载体无重定向与重试），`hop=0`、`pass=0`、`total_us>0`、`in_flight=false`、`reused_connection=false`；`marks` 的 `stage` 依次为 `connect`、`connection_acquired`、`request_sent`、`first_byte`、`body_done`（明文交换没有 `tls_handshake`），`offset_us` 单调不减且 `body_done` 的偏移不超过 `total_us`<br>5. 带过滤的响应 200 且 `count=1`、首条 `status=200`，与步骤 3 的首条逐字段相同（过滤先于 `limit`）；`limit=abc` 与 `status=70000` 各回 400，体分别含 `limit param must be a non-negative integer` 与 `status param must be an integer in 0..65535`，且不含 `entries`<br>6. 缺 `id` 回 400 且体含 `Missing required query parameter: id`；未知 id 回 404 且体含 `No network activity for the requested id`；两枚错误体都不回显入参（`no-such-id` 不出现）<br>7. `tools/list` 恰报 24 枚工具，`list_network_activity` 与 `describe_network_request` 在列；前者的 `inputSchema.properties` 含 `session`/`limit`/`host`/`status` 且四项皆非必填，后者的 `properties` 含 `session`/`request_id` 且 `required` 为 `["request_id"]`<br>8. 缺省调用回 `content[0].text` 的解析结果与步骤 3 的响应体逐字段相同、另多一枚 `http_status=200`（工具成功时统一缩进 2 重排并追加该字段，条目内容不裁剪）；过滤调用回 `count=1` 且该条与步骤 5 的响应体逐字段相同——两条路径读的是同一份进程级存储与同一 `InspectorJson` 呈现面<br>9. `content[0].text` 的解析结果与步骤 4 的响应体逐字段相同、另多一枚 `http_status=200`；`request_id` 原样回显，`timelines` 的条数与阶段标记和 REST 一致 |

### 2.7 真实链路状态的三段读数

#### TC-NET-009 采集腿在真机上把「有缺省链路 / 无缺省链路」读成 Online / Offline

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-NET-009 |
| 测试目的 | 验证链路态采集腿在真机上按 OS 事实给出三档读数：链路正常时 `Online`、断掉缺省路由后 `Offline`、恢复后回到 `Online`；且首快照的 `Unknown` 只属「尚未采样」，不是把读不到折算成离线或在线 |
| 前置条件 | 该腿构建目录已 configure 且 `AURORA_BUILD_VERIFY_TOOLS=ON`；执行者能在本机启停缺省路由（Windows 可禁用活动网卡 / 断开 Wi-Fi / 拔网线；Linux 可删改缺省路由）；探针零出站，断链期间不需要外网；无采集腿的平台（当前 Apple 腿未落地）只执行步骤 1–2 并如实记 `None` |
| 依赖用例 | 无 |
| 操作步骤 | 1. 构建探针：`cmake --build build --target aurora_verify_net_connectivity --parallel`（纯执行，无预期结果）<br>2. 链路正常时跑自动段：`./build/aurora_verify_net_connectivity.exe --expect auto`<br>3. 同一链路状态下跑 `--expect online`<br>4. 断开缺省链路（Windows 禁用活动网卡 / 关闭 Wi-Fi / 拔网线；Linux `sudo ip route del default`），等至少一个采样周期（缺省 5 s）后跑 `--expect offline`<br>5. 恢复链路（重新启用网卡 / 打开 Wi-Fi / 插回网线；Linux 按原网关加回缺省路由），等至少两个采样周期后跑 `--expect online`<br>6. 汇总三次运行的退出码与 `first snapshot` / `landed` 两行注记，与本腿的编译期腿令牌对照 |
| 预期结果 | 2. 21 条判据全 `[PASS]`、末尾 `result: PASS (exit 0)`；`first snapshot : state=unknown source=<本腿令牌> generation=0 stale=true since_ms=0 last_failure=null`；`first change : cause=subscription_start ... generation>=1 stale=false`，且该行的 `previous` 与首快照逐字段相同；`snapshot()` 连续两次读取不推进 `generation`、不发布通知；移动后源句柄 `is_registered=false` 且 `token=0`<br>3. 新进程首快照仍是 `Unknown`（`snapshot()` 只在有订阅时采样），订阅首拍把状态带出并落定在 `online`：`[PASS] the leg reaches online within <n>s`，`landed : cause=subscription_start state=online source=<本腿令牌> generation=1 stale=false since_ms>0 last_failure=null`，退出码 0<br>4. 同一形态再跑一次：`[PASS] the leg reaches offline within <n>s`，`landed` 行 `state=offline`、`generation=1`、`stale=false`；成因是 `subscription_start`——**不是**任何连接失败促成的转换（探针零出站）；每次运行都是新进程，代次一律从 1 起，**不与步骤 3 的数字比大小**；退出码 0<br>5. `[PASS] the leg reaches online within <n>s` 且 `landed` 行 `state=online`、`generation=1`；新进程的 `Unknown→Online` 只需一拍正证，故首拍即可落定；`online_evidence=2` 的不对称门槛只约束同一进程内 `Offline→Online` 的恢复路径（由离线单测覆盖，不由本探针跨进程重放）；超过 `--timeout` 才落 `[FAIL]`；退出码 0<br>6. 三次退出码同为 0；`source` 三行逐字相同且与本腿编译期腿令牌一致（Windows `ip_helper`、Linux `link_files`）；无源腿跑步骤 2 落 `result: ENV-UNAVAILABLE (exit 2)` 并打印 `[SKIP] no probe leg in this build: ... (source=none)`，记录里如实写「无源 → `Unknown`」 |

## 3 执行记录表

| 用例编号 | 执行日期 | 执行人 | 结果 | 失败步骤号 | 实际现象 | 缺陷编号 | 备注 |
|:---|:---|:---|:---|:---|:---|:---|:---|
| TC-NET-001 | 2026-10-17 | Qoder Agent | PASS | | Windows 腿 configure 日志 `TLS backend: system stack (Schannel)`、构建 rc=0 且产出 `aurora_verify_tls_live.exe`，探针 `backends on this leg: schannel`、缺省 `backend : schannel`、`--backend schannel` 判据行 `[PASS] the designated backend served the handshake (a designation never falls back)`、`--backend mbedtls` 单次失败落 `net-tls-engine-unavailable`（detail 逐字 `tls backend 'mbedtls' is not registered (in the registry: schannel)`）且不再试任何其他后端；WSL 单枚 mbedTLS 腿日志 `TLS backend: provider MBEDTLS (static) from <该腿的 mbedTLS 安装根>`（安装根是本机路径，按门禁纪律不入仓库文本，`-D` 传入）、rc=0，`build.ninja` 链接行三枚归档次序 `libmbedtls.a` → `libmbedx509.a` → `libmbedcrypto.a`；WSL 单枚 OpenSSL 腿日志 `TLS backend: provider OPENSSL (shared) from /usr`、rc=0；共存腿 `-DAURORA_NET_TLS_PROVIDERS=static:<安装根>,shared:/usr`（逗号分隔形态）同一次 configure 打出 `provider MBEDTLS (static)` 与 `provider OPENSSL (shared)` 两行、rc=0，`libaurora.a` 里 `make_tls_backend_mbedtls` 与 `make_tls_backend_openssl` 两枚工厂符号同时在案，探针 `backends on this leg: openssl, mbedtls`、缺省 `backend : openssl`（优先级 60 > 40 取走在前的那枚）、`--backend mbedtls` 与 `--backend openssl` 各以指名那一枚完成真握手且 `backend :` 注记与指定值逐字相同、三次退出码同为 0，`--backend no-such` 落 `net-tls-engine-unavailable`（detail 逐字 `tls backend 'no-such' is not registered (in the registry: openssl, mbedtls)`）且一次也没试别的后端；三条 configure 硬失败均为 rc=1：安装根改成不存在 `include/` 时打印实际检查过的 `include/` 与 `lib/` 组合、两条 entry 同种类时 `Two TLS providers resolve to the same backend kind 'openssl'`、新旧旋钮同设时 `Both AURORA_NET_TLS_PROVIDER and AURORA_NET_TLS_PROVIDERS are set`；只给旧单值的 configure 与步骤 3/5 逐字一致（别名仍可用）；无 provider 且 `AURORA_ENABLE_NET_TLS_SYSTEM=OFF` 的 Linux 腿 configure rc=0、日志除 `TLS backend: system stack disabled (AURORA_ENABLE_NET_TLS_SYSTEM=OFF)` 外没有任何 `TLS backend:` 行，`utest_net_tls.absent_backend_reports_engine_unavailable` 在该腿实跑 OK；测试面：`utest_net_tls_backend` Windows 腿与 WSL 共存腿各 20 例全绿（共存腿另以 `--shuffle 7 --repeat 3` 复跑 60 例全绿），`utest_net_tls` Windows 腿 22 跑 4 跳、WSL 共存腿 25 跑 1 跳（唯一跳过 `absent_backend_reports_engine_unavailable`，成因「本构建有后端」），无 provider 腿 5 跑 21 跳 | | 本行取代 2026-10-14 的旧记录（那一次只有「恰好一枚后端」的装配形态，configure 日志为 `AURORA_NET_TLS_*` 旧宏名、无后端腿打印 `TLS backend: none`，步骤 9–12 当时不存在）；共存腿上原先 mbedTLS 单腿缺的 PKCS#12 判据（`client_identity_satisfies_a_verified_peer_request`）转为实跑通过，因为候选链先取 OpenSSL 接手——这正是步骤 10「共存 + 回落只发生在握手前」的运行形态；无 provider 腿的 `utest_net_tls_backend` 为 18 跑 2 跳，跳过成因逐字 `this build carries no builtin tls backend, the case inspects the builtin surface only` |
| TC-NET-002 | 2026-10-14 | Qoder Agent | PASS | | 三腿（Windows Schannel、WSL OpenSSL、WSL mbedTLS）退出码均为 0 且末尾 `result: PASS (exit 0)`，判据行各 7 条 `[PASS]` 无 `[FAIL]`；首条为 `capabilities().tls reports the assembled backend`，缺省口径条目为 `handshake against the real chain in the system trust store succeeds`；四行注记均有值——`subject CN=example.com`、`issuer C=US, O=SSL Corporation, CN=Cloudflare TLS Issuing ECC CA 3`、`valid 2026-09-26T22:49:11Z .. 2026-12-25T22:56:35Z`、`spki toyMGpiThuoVaTygu6QeCcnum2PKJknnGOsHalH7BzU=`；`openssl s_client` 独立对照给出逐字相同的 `subject=` 与 `issuer=`，`openssl x509 -pubkey` 到 SPKI DER 再到 SHA-256 base64 的独立算得值与 `spki` 行逐字相同（44 字符、结尾一枚 `=`、纯 base64 字符集）  macOS 腿 2026-12-02 在本机 Apple 构建（`AURORA_BACKEND_MACOS=ON`）补跑：缺省口径、`--backend securetransport`、`--alpn http/1.1` 三跑均 7 条 `[PASS]` 无 `[FAIL]`、`result: PASS (exit 0)`；`backends on this leg: securetransport`，缺省与指定后端两跑首条 `[PASS] capabilities().tls reports the assembled backend`、缺省条目 `[PASS] handshake against the real chain in the system trust store succeeds`，指定后端跑另多 `[PASS] the designated backend served the handshake (a designation never falls back)`（`backend : securetransport`）；四行注记 `subject : 2.5.4.15=Private Organization, 1.3.6.1.4.1.311.60.2.1.3=US, 1.3.6.1.4.1.311.60.2.1.2=California, serialNumber=C0806592, C=US, ST=California, L=Cupertino, O=Apple Inc., CN=www.apple.com`、`issuer  : C=US, O=Apple Inc., CN=Apple Public EV Server RSA CA 4 - G1`、`valid   : 2026-08-27T16:12:00Z .. 2027-03-02T18:09:33Z`、`spki    : 1NnPrhG3qrwFtBeuAJIj4cPGALbg3QaHM+N9w6HzapQ=`（与本次端点证书逐字对应；同日更早一次抓取的旧链值为 `Rrx+LOBa1kZcWoY06mH0GKWs32+6oC7xKRr59uaBZQE=`，证书轮换后已变）| | 三腿全程未追加任何信任根，真实证书由系统信任库直接接受；SPKI 形态即 `base64(SHA-256(DER(SPKI)))`，不是十六进制指纹也不是整证摘要 |
| TC-NET-003 | 2026-10-14 | Qoder Agent | PASS | | 三腿 `--alpn http/1.1` 运行均 rc=0，ALPN 判据行为 `[PASS] negotiated ALPN is the advertised id (a peer may only pick from the advertisement)`；不带 `--alpn` 的运行判据行数仍为 7 条 `[PASS]`，那一条换成 `[PASS] no ALPN advertised -> negotiated_alpn() reports the shape mismatch, not an empty id`；`openssl s_client -alpn http/1.1` 独立对照输出 `ALPN protocol: http/1.1`，与本腿回报一致  macOS 腿 2026-12-02 三跑均 `result: PASS (exit 0)`：`--alpn http/1.1` 跑 `[PASS] negotiated ALPN is the advertised id (a peer may only pick from the advertisement)`，缺省与 `--backend securetransport` 两跑的 7 条 `[PASS]` 中该条为 `[PASS] no ALPN advertised -> negotiated_alpn() reports the shape mismatch, not an empty id`| | 本端点确实选中该标识，故三腿都落在「协商出标识」这一分支；「未协商」与「未宣告」两分支的可执行形态由离线套件覆盖，不依赖公网端点行为 |
| TC-NET-004 | 2026-10-14 | Qoder Agent | PASS | | 三腿均报 `[PASS] response over the encrypted channel starts with HTTP/1.` 且注记 `received 931 bytes`（三腿同一数量级、逐字节相同），非 0 也不是单枚记录大小；离线套件 `utest_net_tls` 的载荷跨记录往返用例在三腿均为 OK（分片落在任意记录边界上上层仍拿到完整字节）  macOS 腿 2026-12-02 三跑均 `[PASS] response over the encrypted channel starts with HTTP/1.` 且注记 `received 122469 bytes`（同一维护窗口内同一端点三跑逐字相同），非 0 也不是单枚记录大小，均 `result: PASS (exit 0)`| | 931 字节与 `https://www.example.com/` 一次真实首页响应的量级相符 |
| TC-NET-005 | 2026-10-14 | Qoder Agent | PASS | | 三腿探针第六段（另起一条连接、以改过一字符的真实摘要作 pin）均报 `[PASS] a public key outside the pin set is rejected with net-tls-pin-mismatch`，紧随的 `observed:` 注记逐字为 `net-tls-pin-mismatch (TLS certificate pin mismatch: 'peer public key pin toyMGpiThuoVaTygu6QeCcnum2PKJknnGOsHalH7BzU= is not in the configured pin set')`，携带命中的摘要值且不是链拒绝或握手类码；离线套件的「危险开关不遮蔽 pin」用例在三腿均为 OK  macOS 腿 2026-12-02 三跑第六段均 `[PASS] a public key outside the pin set is rejected with net-tls-pin-mismatch`，紧随的 `observed:` 注记逐字为 `net-tls-pin-mismatch (TLS certificate pin mismatch: 'peer public key pin 1NnPrhG3qrwFtBeuAJIj4cPGALbg3QaHM+N9w6HzapQ= is not in the configured pin set')`——携带命中的摘要值，不是链拒绝或握手类码；三跑均 `result: PASS (exit 0)`| | 拒因来自 pin 判定本身；`allow_insecure_certificate` 置真只跳过链与主机名校验，pin 仍生效 |
| TC-NET-006 | 2026-10-14 | Qoder Agent | PASS | | 三腿 stdout 逐字节比对：退出码同为 0，`[FAIL]` 计数同为 0，`subject`、`issuer`、`valid`、`spki` 四行与 `received 931 bytes` 三腿逐字相同；离线 TLS 套件失败数为 0，Windows 腿 19 跑 1 跳、WSL OpenSSL 腿 19 跑 1 跳、WSL mbedTLS 腿 18 跑 2 跳，跳过集合为 `absent_backend_reports_engine_unavailable`（三腿皆有后端故按环境缺失跳过）加 mbedTLS 腿的 `client_identity_satisfies_a_verified_peer_request`（3.6.5 无 PKCS#12 读取器）；`utest_net_test_double` 三腿各 14 例全跑全绿  macOS 腿 2026-12-02 三跑 stdout 逐字节比对：退出码同为 0、`[FAIL]` 计数同为 0，`subject`、`issuer`、`valid`、`spki` 四行与 `received 122469 bytes` 三跑逐字相同（后端 `securetransport` 三跑同一枚）；证书轮换只影响跨日比对，同一维护窗口内的逐值一致性成立| | 三条腿在同一次维护窗口内运行，故摘要一致性与证书轮换无关；`subject`/`issuer` 的文本形态自本批起按 DER 正序统一（OpenSSL 腿此前用 `XN_FLAG_RFC2253` 会反序，实测暴露后已改），跨腿可逐字比对的唯一值仍是 `spki` |
| TC-NET-007 | 2026-10-17 | Trae Agent | PASS | | 六步全程受控执行（人手点击 + stderr 留档；2026-10-16 首轮因桌面锁屏仅见第 2、3 步，BLOCKED 记录由本行取代，裁决段见 §2.5 末段）：第 2、3 步逐字成立（`accepted a connection` 先于 `loading…` 行；无输入即落 `seq=1`，`answered` 早于该行）。第 4 步：`reload` 后在探针窗口内第二次 `reload`，日志出现 `peer vanished before the answer (that exchange was cancelled)`（应答前那枚探针读）与 `request vanished before the answer (that exchange was cancelled)`（桩读请求那枚，另轮同见），两枚取消硬证据各自成立；文本块落到更大的序号且迟到结果未盖住新结果。第 5 步：`serving = off` 后 `reload`，日志 `serving halted: connection closed without an answer`，文本块逐字落到 `failed: http-protocol-error - peer closed before the body was complete`，窗口不崩。第 6 步：`serving = on` 后 `reload`，文本块回到 Ready 支 `seq=3`（比第 5 步之前的 `seq=2` 更大）——失败不是终态 | | 首两轮执行暴露 demo 桩两处形态缺陷（同批已修，见 §2.5 末段）：读请求窗口 500 ms 短于宿主帧循环的请求写出延迟、早退路径析构 close 遇未读数据转 RST，把客户端失败形态扭曲成 `net-recv-failed (os_error=10053)`——修复（第一读放宽到 5 s 且超时不计收摊、早退先排空再 close）后三步判据逐字到位。「取消落到套接口」的硬证据自此有真机形态 |
| TC-NET-008 | 2026-10-20 | Qoder Agent | PASS | | 十步全程受控执行：`cmake --build build --target demo_net_http aurora_mcp --parallel` rc=0；宿主以 `AURORA_INSPECTOR_PORT=6280` 启动，`net_obs_err.txt` 同时含 `InspectorServer started on http://127.0.0.1:6280` 与 `answered, closing the connection`。第 3 步 `/api/network` 回 `{"available":true,"count":1,"dropped":0,"truncated":0,"entries":[...]}`，首条 `exchange_id=1`、`request_id=e023c7ac-b536-4837-b83f-c19bb6adc722`、`method=GET`、`path=/quote`、`host=127.0.0.1:59160`、`status=200`、`error_code` 空、`error_class`/`failed_stage` 为 `null`、`sent=130`、`received=136`、四枚布尔结局位全假。第 4 步 `?id=` 回同一条目，`timelines` 恰 1 条：`hop=0`、`pass=0`、`total_us=3528248`，`marks` 依次 `connect`(897) / `connection_acquired`(900) / `request_sent`(961) / `first_byte`(3527892) / `body_done`(3527992)，偏移单调不减且末枚不超过 `total_us`，无 `tls_handshake`。第 5 步带过滤回 `count=1` 且与首条逐字段相同；`limit=abc` 与 `status=70000` 各回 400，错误体逐字命中规格文案且不含 `entries`。第 6 步缺 `id` 回 400 `Missing required query parameter: id`，未知 id 回 404 `No network activity for the requested id`，`no-such-id` 未回显。第 7 步 MCP stdio 一次会话发 5 帧（initialize / tools/list / 三次 tools/call）全部应答：`tools/list` 恰 24 枚，两枚网络工具在列，`list_network_activity` 的 schema 含 `session`/`limit`/`host`/`status` 且无 `required`，`describe_network_request` 的 `required` 为 `["request_id"]`。第 8、9 步三次工具调用的 `content[0].text` 解析后与对应 REST 响应体逐字段相等，另各多一枚 `http_status=200`（缺省 `list_network_activity` 与步骤 3、过滤调用与步骤 5、`describe_network_request` 与步骤 4 三对逐一相等） | | 第 3 步的 `elapsed_us` 约 3.5 s 含 demo 桩应答前那次 1.5 s 探针读与宿主帧循环的请求写出延迟，属载体形态而非记账偏差；步骤 2 的宿主在同一桌面会话下正常起窗，未触发锁屏吞输入的问题（本用例不依赖点击） |
| TC-NET-009 | 2026-10-28 | Qoder Agent | PASS | | Windows 腿 `--expect auto` 21 条判据全 `[PASS]`、`result: PASS (exit 0)`（`source=ip_helper`、首快照 `state=unknown generation=0 stale=true`、首变更 `cause=subscription_start state=online`、`generation=1`、`stale` 转假，`since_ms` 约 5.0 s）。WSL Ubuntu 腿（`build-wsl-tls`，`source=link_files`，真实接口 `eth3`）：首轮 `--expect auto` 在读得到缺省路由时读成 `offline`，暴露两处采集腿缺陷并同批修复；修复后 `--expect auto` 21 条全 PASS、`first change : cause=subscription_start state=online source=link_files generation=1 stale=false since_ms=5014`、`--expect online` rc=0；`sudo ip route del default` 与 `sudo ip -6 route del default` 后 `--expect offline` rc=0、`[PASS] the leg reaches offline within 20s`、`landed : cause=subscription_start state=offline source=link_files generation=1 stale=false since_ms=5018`；按原值加回 v4/v6 缺省路由（`getent hosts archive.ubuntu.com` 恢复解析）后 `--expect online` rc=0、`landed : cause=subscription_start state=online source=link_files generation=1 stale=false since_ms=5017`。macOS 腿 2026-11-01 在本机 Apple 构建（`AURORA_BACKEND_MACOS=ON`）补跑：`--expect auto` 21 条判据全 `[PASS]`、`result: PASS (exit 0)`（`source=dynamic_store`、首快照 `state=unknown generation=0 stale=true`、首变更 `cause=subscription_start state=online generation=1 stale=false since_ms=5009`）——`compiled_source()` 的 macOS 分支已随采集腿落地，不再恒 `None`；2026-12-02 同一 `--expect auto` 复跑仍是 21 条 `[PASS]`、`result: PASS (exit 0)`（`source=dynamic_store`），链路态判据无回归 | | 两处缺陷同批修复：① `sysfs` 的 `flags` 以 `0x` 前缀给出（实测 `0x1003`），解析器只认纯十六进制字符，接口被误判「读不到」；② `linux_default_route()` 把「接口状态读不到」先于「两族文件可读 ⇒ 离线」返回，把读不到折算成离线，违反自身「绝不把读不到当成 down」的约定。修复后四跑逐字到位；跨运行不比较 `generation`（每次运行都是新进程，代次从 1 起） |
