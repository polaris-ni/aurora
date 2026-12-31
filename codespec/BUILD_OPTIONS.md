# 编译选项与宏定义统一参考

> 本文件是 Aurora 项目**所有**编译期可配置开关、缓存变量、传播宏与运行时环境变量的**唯一权威来源**。
> 凡涉及 CMake 构建选项、feature 宏、路径 / 插桩变量，一律以本文件为准；其余文档只做指针，不重复罗列，以避免文档漂移。

---

## 1 总览：三层命名分类法

所有构建选项按**语义**严格归入三组，组内前缀一致：

| 前缀 | 类别 | 语义 | 是否向库注入 feature 宏 |
|:---|:---|:---|:---|
| `AURORA_BUILD_*` | 构建产物开关 | 是否**构建**某个额外交付物（demos / tests / Inspector 服务器） | 否（例外：`AURORA_BUILD_INSPECTOR_SERVER`（§2.3）的开关名同时作为编译宏注入——与后端组「开关名 = 宏名」同惯例） |
| `AURORA_BACKEND_*` | 内置后端开关 | 每个**内置 `Surface` 图形后端**一个开关；**开关名 = PUBLIC feature 宏名** | 是（`#ifdef` 剪裁 + PUBLIC 传播给消费者） |
| `AURORA_ENABLE_*` | 插桩 / 分析 / 能力开关 | 是否注入编译 / 链接期分析工具（覆盖率 / 内存检测 / 调试 / 性能插桩）或开启构建加速 / 内部能力（lld / ccache / DEBUG（内含测试注入点）/ 内置音频设备后端 / 内置 WebView 引擎后端 / 内置 TLS 后端引擎；栅格 SIMD 恒开、无开关） | 多数否；`PROFILING` / `TRACING` 与架构级优化三开关及 `DEBUG` / `AUDIO` / `AUDIO_WASAPI` / `AUDIO_ALSA` / `AUDIO_COREAUDIO` / `AUDIO_WEBAUDIO` 注入 PUBLIC 宏（`AURORA_ENABLE_SIMD` / `AURORA_ENABLE_TEST_HOOKS` 两枚已退役，分别并入「恒开」与 `DEBUG`），`IMAGE_*` / `WEBVIEW` 组与 `NET_TLS_*` 组注入内部（PRIVATE）宏，`LLD` / `CCACHE` 不注入宏 |

> `Win32/GDI` 后端仅在 `_WIN32` 下编译，无需额外开关，已由 `AURORA_BACKEND_WIN32` 的内置默认值覆盖。
>
> 主题风格轴（`ThemeStyle` 五档 + 四套标定表 + 桌面外壳探测）**不设任何 `AURORA_*` 开关，也不新增缓存变量或 feature 宏**：全量编译进静态库，任何配置下都可用，消费者侧无需额外的 `find_package` 参数。探测不被门控的理由见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#52-默认根注入与-os-跟随) §5.2——关掉探测只会让无头 CI 与真机取到不同的默认风格档，而默认档正是所有观感判据的分母。被探测读取的两个环境变量（`XDG_CURRENT_DESKTOP` / `DESKTOP_SESSION`）在 §7 登记；它们**不是**本库的开关面，取值由桌面会话自身决定，本库只读不写。

### 1.1 CMake 脚本布局

顶层 `CMakeLists.txt` 只做「工程声明 + 核心库目标 + 模块编排」，具体逻辑按职责划分在 `cmake/` 下的模块（`include()` 不创建新作用域，各模块内 `option()` / 目标定义与写在顶层完全等价，开关名与默认值不变）。唯一例外是 `AURORA_BACKEND_MACOS` 的 `option()` 声明在顶层：它的取值同时决定 `enable_language(OBJCXX)` 要不要前置，而语言规则必须在 `add_library(aurora)` 之前就绪，后端模块却在其之后才 `include()`（本机裸 configure 实测踩过，generate 期报「OBJCXX requested but not enabled」），口径见 §3 该行：

| 模块 | 职责 |
|:---|:---|
| `cmake/AuroraFeatures.cmake` | **feature 宏单一入口** `aurora_define_feature(<宏> [SCOPE] [TARGET] [RAW] [EXPORT])`：定义注入 + `AURORA_FEATURE_DEFINES` 导出登记二合一；全部 feature 宏调用点（后端 / 优化 / PROFILING / TRACING / DEBUG / 编解码）经它声明。运行时查询入口 `aurora::debug::feature_flags()`（`include/aurora/debug/feature_flags.h`） |
| `cmake/AuroraThirdParty.cmake` | FreeType / HarfBuzz 源码构建 |
| `cmake/AuroraUtils.cmake` | 配置期日志（`aurora_log` / `aurora_warn` / `aurora_error`，统一 `BUILD AURORA:` 前缀，宏形态）+ **编译开关统一声明入口**（`aurora_option(<NAME> <doc> <auto-default> [REASON <ascii>])`：显式优先、未指定时按当前环境重算、登记日志；`aurora_option_summary()` 在 configure 末尾打印全量开关表；探测辅助 `aurora_probe_program` 每次 configure 重算，不沿用上一次的 `find_program` 缓存条目，见 §1.3）+ 消费者目标统一配置辅助（`aurora_setup_consumer_target`，demo / 测试 / 工具复用链接 / C++20；PCH 经 `AuroraPCH` 的 `aurora_pch_reuse` 复用，编译器旗标经 `AuroraCompiler` 分发）+ clang-format 定位（`aurora_find_clang_format`） |
| `cmake/AuroraCompiler.cmake` | 编译器专用设置分发入口：跨家族 GCC 风格旗标（`-Wall` 等、`-std=c99`、第三方 `-w`、`_CRT_SECURE_NO_WARNINGS`、Debug `-O3`）+ 按家族调用实现函数；家族实现成对放置，前置在 `add_library(aurora)` 之前 include、Targets 在其后 include。PCH 编译器侧判定归 `AuroraPCH` |
| `cmake/AuroraMSVC.cmake` / `cmake/AuroraMSVCTargets.cmake` | MSVC 专用：`/utf-8`、`/bigobj`、`/FS`、Debug 从 `CMAKE_*_FLAGS_DEBUG` 摘除 `/RTC1`（前置）；Debug `/O2` + 三方 `NDEBUG`（后置） |
| `cmake/AuroraGNU.cmake` / `cmake/AuroraGNUTargets.cmake` | GNU 家族（GCC / MinGW，含 Linux GCC）：当前无前置全局设置；后置含 MinGW `-Wa,-mbig-obj` / 静态 GCC runtime + winpthread（GCC 强制关 PCH 的判定归 `AuroraPCH`） |
| `cmake/AuroraPCH.cmake` / `cmake/AuroraPCHTargets.cmake` | PCH 单一真相：门控变量 `AURORA_PCH_ENABLED`（插桩 + 编译器侧判定）、库自身 PCH 接入、消费者复用入口 `aurora_pch_reuse`（前置）；消费者共享 PCH 锚点目标 `aurora_consumer_pch`（后置，须早于全部消费者目标）。成对 include 点与顺序见 `CMakeLists.txt` |
| `cmake/AuroraLLVM.cmake` / `cmake/AuroraLLVMTargets.cmake` | LLVM / Clang 家族：clang/Windows ASan 的 release CRT 切换与运行时 DLL 暂存、`AURORA_ENABLE_LLD` 探测与 `-fuse-ld=lld` 注入（前置）；当前无专属后置设置 |
| `cmake/AuroraEmscripten.cmake` / `cmake/AuroraEmscriptenTargets.cmake` | Emscripten 专用：`-fexceptions` 与 `AURORA_ENABLE_WASM_PTHREADS`（`-pthread`，编译 + 链接同参，前置）；当前无专属后置设置 |
| `cmake/AuroraBackends.cmake` | 后端开关编排入口（Headless 恒编入说明 + 子模块 include 顺序）；开关声明与装配拆在 `AuroraBackendDesktop.cmake`（`AURORA_BACKEND_WIN32` / `AURORA_BACKEND_D3D11` / `AURORA_BACKEND_GLFW`）、`AuroraBackendWgpu.cmake`（`AURORA_BACKEND_GPU_WGPU`）、`AuroraBackendPlatforms.cmake`（`AURORA_BACKEND_X11` / `AURORA_BACKEND_WAYLAND` / `AURORA_BACKEND_WASM`，唯一例外 `AURORA_BACKEND_MACOS` 的默认值声明在顶层，理由见 §1.1）、`AuroraBackendMedia.cmake`（`AURORA_ENABLE_AUDIO` 及其四枚平台推导宏、`AURORA_ENABLE_WEBVIEW`（含三枚按平台推导的引擎宏）、`AURORA_ENABLE_STORAGE_SQLITE`） |
| `cmake/AuroraCompression.cmake` | core 级压缩能力（恒编入；内置 wuffs 解码器 gzip / zlib / deflate 恒注册）+ wuffs OBJECT 库 `aurora_wuffs`（图片 PNG 编解码与压缩能力共用，恒创建） |
| `cmake/AuroraImageCodecs.cmake` | `AURORA_ENABLE_IMAGE_JPEG` / `AURORA_ENABLE_IMAGE_WEBP` / `AURORA_ENABLE_IMAGE_PNG`（编译期能力开关） |
| `cmake/AuroraSimd.cmake` | 光栅内核 SIMD 双实现（恒开，无开关；`-ffp-contract=off` 无条件注入） |
| `cmake/AuroraCcache.cmake` | `AURORA_ENABLE_CCACHE`（ccache 编译缓存启动器） |
| `cmake/AuroraUnity.cmake` | `AURORA_UNITY_BUILD`（Unity/jumbo 构建：`aurora_apply_unity` / `aurora_unity_exclude`，缺省 ON、批次缺省 8；按目标启用 `AURORA_UNITY_TARGETS`，见 §4.8） |
| `cmake/AuroraTools.cmake` | 工具目标统一样板 `aurora_add_tool()` 与 `aurora_json` 静态库；目标定义拆在 `AuroraToolGenerators.cmake`（构建期生成器）、`AuroraToolClients.cmake`（MCP / CLI / LSP / E2E）、`AuroraToolBenches.cmake`（性能基准）、`AuroraToolInspector.cmake`（`AURORA_BUILD_INSPECTOR_SERVER`）、`AuroraToolDocs.cmake`（`AURORA_BUILD_DOCS`，Doxygen `docs` 聚合目标，见 §2） |
| `cmake/AuroraVerify.cmake` | `AURORA_BUILD_VERIFY_TOOLS` 与探针样板 / 聚合目标；探针拆在 `AuroraVerifyDesktop.cmake` / `AuroraVerifyWin32.cmake` / `AuroraVerifyMacos.cmake` / `AuroraVerifyGraphics.cmake` / `AuroraVerifyMedia.cmake` / `AuroraVerifyWasm.cmake`（`tools/verify/` 下按「当前平台 + 已开启后端」条件定义，全部 `EXCLUDE_FROM_ALL`，**不进 CTest**） |
| `cmake/AuroraDemos.cmake` | 示例 demo 定义块（须在 `AuroraTools` 与 `AuroraTests` 之后 include，因其依赖 `aurora_inspector_server` 目标） |
| `cmake/AuroraTests.cmake` | `AURORA_BUILD_TESTS`（`OFF` / `UNIT` / `ALL` 三档枚举）与 GLOB、空源集 guard；门禁注册在 `AuroraTestGates.cmake`，runner / 分片 / 用例注册在 `AuroraTestRunner.cmake`（GLOB `tests/*.cpp`、`tests/unit/*.cpp`、`tests/integration/*.cpp`，`ALL` 时并加 `tests/e2e/*.cpp` → 单一 `aurora_test_runner`，`AURORA_TEST()` 自注册） |
| `cmake/AuroraInstrumentation.cmake` | `AURORA_ENABLE_COVERAGE` / `AURORA_ENABLE_ASAN` / `AURORA_ENABLE_PROFILING` / `AURORA_ENABLE_TRACING` / `AURORA_ENABLE_DEBUG`（须在全部目标定义之后 include） |
| `cmake/AuroraInstall.cmake` | 安装 + `find_package(Aurora)` 导出（须在后端开关之后 include） |
| `cmake/AuroraLint.cmake` | `AURORA_ENABLE_CLANG_TIDY`（`lint` / `lint-fix` 聚合目标，经 `tools/check/run_clang_tidy.py` 并行 lint 非 third_party 翻译单元，另可按 `AURORA_LINT_SHARD` 分片；须在全部目标定义之后 include） |
| `cmake/AuroraFormat.cmake` | `AURORA_ENABLE_CLANG_FORMAT`（`format` / `format-check` 聚合目标，经 `tools/check/run_clang_format.py` 并行校验 / 重写非 third_party 源文件；与目标定义无关，放最后 include 亦可） |
| `cmake/AuroraNetTls.cmake` | TLS 后端装配的**唯一决策点**（TLS 切片）：系统栈开关 `AURORA_ENABLE_NET_TLS_SYSTEM` 与 provider 列表 `AURORA_NET_TLS_PROVIDERS` **各自独立生效**（共存装配）、逐条 entry 的头/库探测、引擎宏推导、按种类建导入目标并聚合为 `aurora::net::tls`。细则见 §1.2 |

### 1.2 TLS 后端引擎宏与 `AURORA_ENABLE_NET_TLS_SYSTEM` / `AURORA_NET_TLS_PROVIDERS`

`aurora::net` 的事件引擎、事件源注册口、传输族与链路态监听**没有开关**：公共 API 恒在（提案 §8 的第一句裁决），裁剪面只落在「哪个 TLS 引擎被编进来」这一处，因此 `AURORA_ENABLE_NET` / `AURORA_NET_ENGINE_POLL` / `AURORA_NET_EVENT_SOURCE` / `AURORA_NET_HTTP_FETCH` 四枚原规划宏**不属首批落地面**（提案 §8 的宏表按本条读取，「平台 HTTP 引擎」是 §16 的非目标）。链路态监听（[`06-app-platform/088-net-observe-4.md`](specification/06-app-platform/088-net-observe-4.md#8841-链路态监听同步采集腿不对称状态机与变更订阅networkstate--connectivitysource--connectivitychangecause--connectivityfact--connectivitychange--connectivityoptions--connectivitymonitor--connectivityregistration) §8.8.41）还多一条：它**不随 `AURORA_ENABLE_DEBUG` 裁切**——正因如此，建连旁证走库内单点入口而不是事件总线（总线在 Debug 关时整类退化为空壳），`/api/network` 的 `connectivity` 字段在 Release 构建下也照常产出。**wasm 腿的浏览器 `fetch` HTTP 路径随平台直接启用、无独立开关**（提案 §16 第 37 项：`Client::send` 在 `AURORA_PLATFORM_WASM` 下自动改道 fetch 桥，node 真跑探针 `aurora_verify_wasm_fetch` 随默认 wasm 构建交付）。

| 宏 | 默认 | 语义 |
|:---|:---|:---|
| 系统栈（Schannel / SecureTransport） | 由 `AURORA_ENABLE_NET_TLS_SYSTEM ^ 平台宏` 推导（Windows / macOS 缺省 `ON`） | 系统栈 TLS 引擎（零依赖，随 servicing 打补丁）；`SYSTEM=ON` 时注入同名 PRIVATE 宏，不再注入独立引擎宏 |
| `AURORA_ENABLE_NET_TLS_OPENSSL` | **由 provider 列表逐条探测推导，不接受手工设置**（`-DAURORA_ENABLE_NET_TLS_OPENSSL=ON` 一类不认） | OpenSSL provider 库适配引擎（外部安装根） |
| `AURORA_ENABLE_NET_TLS_MBEDTLS` | 无系统栈的平台（Linux / 其它 POSIX）且 `third_party/mbedtls` 在库时 `ON`；Windows / macOS `OFF` | mbedTLS 引擎：从 `third_party/mbedtls` 内置源码构建，非外部 provider。Windows / macOS 已有默认开的系统栈（Schannel / SecureTransport），再编一套只是白付构建时间——且实测 Windows + vanilla clang 下 mbedTLS 自带 CMake 会注入 MSVC 风格旗标（`/W3 /utf-8 /WX`）而 clang 不认，该组合编不过（CI 的 Windows 腿也从不开启它） |

四枚都是 **`PRIVATE` 作用域**：公共头零 `#ifdef`（`SPEC.PLATFORM.ZERO-IFDEF.001`），消费者编译不需要它们，故也不 `EXPORT`——导出会让安装侧出现「头里没有、宏却有」的剪裁不一致，也不进 `aurora::debug::feature_flags()`。**多枚同时为真是本装配面的目标形态而非冲突**：宏只回答「哪几枚引擎的 TU 被编了进来」，「这次握手用哪一枚」由运行期后端注册表按候选链决定（`include/aurora/net/tls_backend.h`，细则见 [`06-app-platform/088-net-tls-http.md` §8.8.18](specification/06-app-platform/088-net-tls-http.md#8818-tls-通道tlstransport-会话状态机与可插拔后端注册表tls-切片)）。运行期真值另有唯一入口：`Engine::capabilities().tls` 由**注册表是否非空**回答，内置后端在注册表首次访问时就地安装、安装集合即被编进来的那几枚 TU，因此能力位与「调用真的能成功」仍然同源。Linux / 其它 POSIX 腿**没有可驱动的系统 TLS 栈**：未给 provider 即没有任何内置后端，`capabilities().tls` 为 false、TLS 构造报 `net-tls-engine-unavailable`，不存在退回明文的通路（也没有「无后端桩」TU——该形态下回答能力位的逻辑就是注册表本身）。

装配面由**两枚互相独立的旋钮**决定，这是「系统栈与 provider 共存」的构建前提：

| 旋钮 | 类型 | 缺省 | 语义 |
|:---|:---|:---|:---|
| `AURORA_ENABLE_NET_TLS_SYSTEM` | `option` | Win32 / APPLE `ON`，其余平台 `OFF` | 是否编入本平台系统栈引擎。在不具备可驱动系统栈的平台上显式置 `ON` 即 configure 期硬失败——静默无后端会把「拼错平台」伪装成「构建成功」 |
| `AURORA_NET_TLS_PROVIDERS` | 缓存字符串（列表） | 空 | 编入哪几枚 provider 库适配引擎，形如 `<static\|shared>:<安装根>` 的条目串 |

`AURORA_NET_TLS_PROVIDERS` 的取值规则：

- 多条 entry 的分隔符接受 `;` 与 `,`：命令行里裸 `;` 会被 shell 当成语句结束，装配面需要一个不需要转义的写法。安装根里带逗号的目录名不被支持（本库三个 runner 上都不存在这种路径，静默切开会让诊断指向一条没打算装的 entry）。
- 单项值形如 `<static|shared>:<prefix>`：`prefix` **只接受安装根**（含 `include/` 与 `lib/`，形如 `static:/opt/mbedtls`、`shared:/usr/local`），不做向上猜测或递归搜索；写错路径时诊断打印实际检查过的组合。分隔符只按第一个冒号切分，故 Windows 安装根的盘符冒号（`C:\openssl`）合法。
- 引擎种类逐条由头探测推导：`<prefix>/include/openssl/ssl.h` → OpenSSL，`<prefix>/include/mbedtls/ssl.h` → mbedTLS；**两者皆无即 configure 期硬失败**（不静默降级为「无 TLS」），同一根内多命中时 OpenSSL 优先并在配置日志显式记录。
- **同一后端种类至多一枚 provider**：两个 OpenSSL 根没有可区分的语义，猜哪一个都是错，列表里重复命中即 configure 期硬失败。该变量回答的是「哪些栈存在」，不是「同一个栈的哪份安装」。
- 库定位按**推导出的种类自己的库名**查找（OpenSSL 腿查 `ssl` / `crypto`，mbedTLS 腿查 `mbedtls` / `mbedcrypto` / `mbedx509`），只在 `<prefix>/lib` 及其 multiarch 子目录（`lib/<三元组>`，Debian 系的实际位置）内查，找不到即 configure 期硬失败并打印查找过的目录。名字不取两套库的并集——并集会让「头推导出 mbedTLS、却链上 OpenSSL 的库」在安装根混挂两套库时发生（实测于 WSL / Ubuntu：链接期 `undefined reference to psa_generate_random`），现在这类错配在装配面被构造性排除。mbedTLS 额外要求 `mbedx509`（证书链解析在 TLS 记录层之外）。
- 每枚 provider 生成一个按种类命名的导入目标（`aurora::net::tls.openssl` / `aurora::net::tls.mbedtls`），再由它们聚合成 `aurora::net::tls`（`INTERFACE`）——本体 / 测试 / 工具 / 安装侧的引用点因此不随 provider 数目变化。静态 mbedTLS 的三枚 archive 按 GNU ld 左到右求解规则排为 `mbedtls → mbedx509 → mbedcrypto`。`shared` 的运行期寻址交宿主部署负责，本模块不写 RPATH、不拷 DLL（Windows 动态腿只证明链得上：`lib/` 下是导入库、`bin/` 下才是 DLL）。
- 仓库**自带 mbedTLS、不自带 OpenSSL 源码**：mbedTLS 走下条内置源码构建（`third_party/mbedtls`，「断网可构建」不变，其上游 LICENSE 随源码一并登记进 `THIRD_PARTY_LICENSES.md`）；OpenSSL 仍是外部 provider 安装根、本仓不内置。
- **`AURORA_ENABLE_NET_TLS_MBEDTLS`（缺省 `OFF`）：mbedTLS 的构建方式由「用户手动传 provider 安装根」改轨为「仓库内置源码构建」**——置 `ON` 即 `add_subdirectory(third_party/mbedtls … EXCLUDE_FROM_ALL)` 编译并链接内置的 `mbedtls` / `mbedx509` / `mbedcrypto`（与 GLFW / SQLite 同口径：源码进仓库、版本确定、不改上游、无需外部根、不联网；子项目自带 `install()` 由 `SKIP_INSTALL_RULES` 抑制，以免污染本库手写的 AuroraConfig 导出包）。它与 `AURORA_NET_TLS_PROVIDERS` 里挂 mbedTLS 安装根的**旧写法互斥**：二者同置即 configure 期硬失败（同一引擎不留第二个真相源）。迁移期旧 provider-mbedTLS 路径暂存，待 `third_party/mbedtls` vendor 到位后删除该旧路径、CI 的 mbedTLS 装配从临时安装根前缀翻到本开关。
- ⚠️ **mbedTLS 在 CI 走内置源码开关，不走 provider 安装根**：Debian / Ubuntu 的 `/usr` 同时挂着 openssl 与 mbedtls 两套头，多命中时按上条规则 OpenSSL 优先——把 mbedTLS 那条 entry 写成 `shared:/usr` 等价于永远选不中 mbedTLS，`tls_mbedtls.cpp` 这条编译面会悄悄消失（这也是新旧两写法互斥、同置即 configure 期硬失败的理由）。故 `.github/actions/setup-net-capability-flags` 的 Linux 串只给 `AURORA_ENABLE_NET_TLS_MBEDTLS=ON`、不安装任何依赖（源码在 `third_party/mbedtls`、随 checkout 就位）；需要 OpenSSL 的一侧在矩阵里**追加一条 `shared:/usr`**，那里 openssl 头本就在优先命中位。
- CI 的 `tls-providers` 作业据此排矩阵（Windows 动态 OpenSSL（作业自建 vcpkg 根）与系统栈 Schannel 并存；macOS 在 `macos (clang, unified)` 作业的 unified 构建阶段一次配置同时启用 SecureTransport 系统栈与 Homebrew OpenSSL provider（keg-only 根）共存，并随全量 ctest 跑两套件），使动态 OpenSSL 的两种安装根形态、系统栈缺省装配与**共存装配**都有真编译与真握手覆盖；内置源码 mbedTLS 的编译面由公共前缀覆盖，Linux 的双引擎（内置 mbedTLS + 动态 OpenSSL）运行面由 `toggles` 的 TLS 反极性腿承担（同一份 cache 值 + 全量 ctest，含两套 TLS 套件），故不在本作业单列腿；作业清单见 `.github/workflows/ci-matrix.yml` 的 `tls-providers` 与 `macos` 作业定义，逐腿期望集见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)。
- 除本作业外，网络能力面还是**整条流水线的公共前缀**：`AURORA_BUILD_INSPECTOR_SERVER` 与 `AURORA_NET_TLS_PROVIDERS`（Linux 侧）由 `.github/actions/setup-net-capability-flags` 复合动作统一装配，core / backends / toggles / asan / coverage / install-consumer / wasm 全部引用同一份串——两枚开关关的是**运行面**而非编译面（`utest_inspector_server` 整文件降级 SKIP、`utest_net_tls` 按 `capabilities().tls` 大半 SKIP），漏一个作业就少一处没有替补的覆盖。个别腿需要反极性时在 `matrix.cmake-flags` 里**追加同名 `-D`**（CMake 命令行取同名变量最后一次出现的值），故装配脚本必须把公共串排在矩阵串之前。
- **静态 mbedTLS 的归档次序由本模块负责**：链接面按 `mbedtls → mbedx509 → mbedcrypto` 给出（x509 必须排在 crypto **之前**，否则 GNU ld 的单遍扫描会把 x509 对 crypto 的引用留在已收档的 crypto 之后而未解析）。次序写在 `cmake/AuroraNetTls.cmake` 的导入目标里，使用方不需要在自己一侧再排一遍，也不需要 `--start-group` 一类的兜底。
- **macOS 系统栈腿的版本口径**：`SecureTransport` 整族自 macOS 10.15 起弃用，该 TU 因此整段关闭 `-Wdeprecated-declarations`（只圈本文件，不外溢到其他源）；所选 API 组合把**运行期下限留在 macOS 10.14**（`SecTrustEvaluateWithError` 是其中下限最高的一枚，ALPN 两枚访问器自 10.13、取链访问器自 10.7）。本仓不设 `CMAKE_OSX_DEPLOYMENT_TARGET`，故这是「本库能在哪个版本上跑起来」的下限声明，不改变使用方自己的部署目标。

---

## 1.3 默认值的三个来源、显式优先与全量开关日志

全部布尔开关一律经 `cmake/AuroraUtils.cmake` 的 `aurora_option()` 声明（不再裸写 `option()`），默认值按三类来源给出；`AURORA_BUILD_TESTS` 是唯一的三档字符串枚举（`OFF` / `UNIT` / `ALL`，见 §2），按缓存字符串声明并做取值校验，不经 `aurora_option`：

| 来源 | 判据 | 例子 |
|:---|:---|:---|
| **平台** | 当前编译平台 | `AURORA_BACKEND_WIN32`（`WIN32`）、`AURORA_BACKEND_WASM`（`EMSCRIPTEN`）、`AURORA_ENABLE_NET_TLS_SYSTEM`（`WIN32` / `APPLE`） |
| **特性** | 零构建依赖、缺席即降级的能力，默认开 | `AURORA_ENABLE_AUDIO`、`AURORA_ENABLE_WEBVIEW` |
| **依赖探测** | 依赖在场即默认开，缺席即默认关并把缺失项写进日志 | `AURORA_BACKEND_X11`（libX11 + XFIXES）、`AURORA_BACKEND_WAYLAND`（pkg-config 三件套 + `wayland-scanner` + xdg-shell XML）、`AURORA_BACKEND_GLFW`（内置源码 + OpenGL）、`AURORA_BACKEND_D3D11`（Windows + 三枚系统库链接探针）、`AURORA_ENABLE_IMAGE_JPEG` / `_WEBP` / `_PNG`、`AURORA_ENABLE_STORAGE_SQLITE`、`AURORA_ENABLE_NET_TLS_MBEDTLS`、`AURORA_ENABLE_CCACHE`、`AURORA_ENABLE_LLD`、`AURORA_ENABLE_CLANG_TIDY`、`AURORA_ENABLE_CLANG_FORMAT`。**平台例外**：Emscripten 目标下三个桌面窗口后端（GLFW / X11 / Wayland）探测恒 `OFF`——目标平台不适用，emcc 的 GL 头与宿主桌面开发包会让探测产生假阳性 |

**不属于以上三类的开关保持显式 `OFF`**，由人决定：插桩与构建策略（`AURORA_ENABLE_COVERAGE` / `_ASAN` / `_TRACING` / `AURORA_ENABLE_WASM_PTHREADS`，改产物语义与性能口径或对宿主有硬要求）、`AURORA_BACKEND_GPU_WGPU`（cargo 源码构建代价高），以及**全部产物类开关**（`AURORA_BUILD_TESTS`（三档枚举，见 §2） / `_DEMOS` / `_DOCS` / `_VERIFY_TOOLS` / `_INSPECTOR_SERVER` / `_FUZZ`）——它们对「把 Aurora 当框架用」的下游没有意义，默认关才能让 `add_subdirectory` 消费零配置；本仓自身开发与 CI 经 `CMakePresets.json` 与流水线显式打开。**例外**：构建策略旋钮 `AURORA_UNITY_BUILD` 自本版起缺省 `ON`（全量 / 冷构建收益主导，批大小缺省 8 把单文件迭代劣化压低约一半；本轮实测端到端约 2.6 倍，若 2 倍为目标硬门槛需显式 `-DAURORA_UNITY_BUILD=OFF`，或只给个别目标开启 `AURORA_UNITY_TARGETS`，见 §4.8）；它在插桩 / 显式 clang-tidy 门下仍自动退化，不改变「产物语义」的显式 `OFF` 清单。

三条语义：

1. **显式优先**：命令行 `-D`、`CMakePresets.json` 的 `cacheVariables`、手工写进 `CMakeCache.txt` 的值一律生效，且每次 configure 都不被自动值覆盖。显式打开而依赖缺失，仍按各模块既有口径处理（后端类 configure 期硬失败；工具类目标打警告并跳过），**自动探测只决定「没指定时给什么」，不改变「指定了之后怎么校验」**。
2. **未指定时每次 configure 重算**：`aurora_option` 把自动值写进 cache，同时在一枚 INTERNAL 影子项 `_AURORA_AUTO_<NAME>` 里记下「这个值是我们算的」。下次 configure 时 cache 现值等于影子值即重算并覆盖（依赖装上 / 卸掉即时反映），不等于则判定为用户改过、此后恒为显式。**已知边界**：显式传的值恰好等于当时的自动值时二者不可区分，后续仍会随环境变化自动调整——每行日志都标了来源，取值变化看得见。
3. **既有构建目录零变化**：影子项只在 `aurora_option` 自己写过值时才存在；升级前已 configure 过的目录里 cache 项没有影子，一律判为显式，reconfigure 后全部开关取值与升级前逐字相同。只有**新建**构建目录才走自动探测。

**全量开关日志**：configure 末尾由 `aurora_option_summary()` 打印一张表，每行给出 `开关名 / ON·OFF / 来源（auto·explicit）/ 原因`，开与关都打印；显式覆盖的行同时写出「自动值本会是什么」。原因文本一律 ASCII（`check_no_cjk_literals` 扫 `cmake/*.cmake` 与根 `CMakeLists.txt` 的引号实参）。

**探测的缓存语义**：`aurora_probe_program` 每次 configure 先清掉上一次的 `find_program` 缓存条目，故 PATH 上的工具装上 / 卸掉即时反映；`find_package(X11)` / `pkg_check_modules` 走 CMake 标准模块自身的缓存语义，依赖被卸载后需清 cache 才反映。

**CI 必须显式钉死**：依赖探测意味着同一份源码在不同机器上编出不同产物。各流水线在顶层 `env` 里以 `AURORA_PINNED_DEFAULTS` 串显式钉住受影响的开关（取值 = 改动之前各作业的实际默认值），并插在每个 configure 命令的 `-B <dir>` 之后、作业自己的 `-D` 之前（CMake 命令行取同名变量最后一次出现的值，故作业意图恒胜）。新增依赖探测类开关时须同步在该串补一条。

---

## 2 `AURORA_BUILD_*`：构建产物开关

控制「是否编译某个额外交付物」。这些开关**不向库代码注入 feature 宏**，只决定目标是否被加入构建。

| 选项 | 默认值 | 含义 | 引入的目标 |
|:---|:---|:---|:---|
| `AURORA_BUILD_DEMOS` | `OFF` | **定义**（非默认构建）`examples/demos/` 下每组件一个的可运行窗口 demo 目标；均 `EXCLUDE_FROM_ALL`，按需构建。**产物类开关默认关**：对「把 Aurora 当框架用」的下游没有意义，关掉才能让 `add_subdirectory` 消费零配置；本仓开发与 CI 经 `CMakePresets.json` 与流水线显式打开 | 各 `demo_<组件>` 可执行文件 + 聚合目标 `demos` |
| `AURORA_BUILD_TESTS` | `OFF` | 三档字符串枚举（`OFF` / `UNIT` / `ALL`，非法值 configure 期硬失败）：`OFF` = 不建 runner、不注册门禁；`UNIT` = 编译 `tests/*.cpp` + `tests/unit` + `tests/integration` 并接入 CTest（`AURORA_TEST()` 注册、单一 runner 一次链接，逐条 `--run=<stem>` 隔离）；`ALL` = `UNIT` 再加 `tests/e2e/`（`etest_` 前缀的**真实后端端到端**用例：建真实窗口 + 走上屏链路 + 读回像素断言；Emscripten 下仍强制排除）。**`OFF` 时 `enable_testing()` 不调用、全部 `check_*` 门禁不注册，`ctest` 在该构建目录里一个用例都不跑**（configure 期打 WARNING 说明「空跑不是通过」）；本仓经预设 / CI 显式置 `ALL` | `aurora_test_runner` 可执行 + `enable_testing()` + `registry_integrity` 守护；`ALL` 时 `etest_` 用例额外打 `LABELS e2e`（供 `ctest -L e2e` 分层编排），`registry_integrity` 的 `--tests-dir` 与 GLOB 同口径 |
| `AURORA_E2E_TIMEOUT_MS` | `60000` | E2E 用例的看门狗超时（非开关、为正整数字符串缓存变量）：按 stem 前缀 `etest_` 以 `--timeout=<ms>` 注入。runner 默认不设限，而真实窗口事件循环一旦挂起没有兜底，故须显式设限——到点先写报告再以退出码 3 结束 | 无（仅改变 `etest_` 用例的 CTest 命令行） |
| `AURORA_WATCHDOG_CASES` | `itest_gl_golden` | 需看门狗兜底的非 E2E 用例清单（stem 精确匹配、分号分隔、缓存字符串）：清单中的 `itest_*` / `utest_*` 用例同样以 `--timeout=${AURORA_E2E_TIMEOUT_MS}` 注入 runner 看门狗。背景：`itest_gl_golden` 在 macOS GitHub runner 的 WindowServer 会话偶发不稳定时，`glfwInit` / `glfwCreateWindow` 会在 AppKit 握手处无限阻塞（2026-12-22 fast-macos 实锤：同 runner 上次 1.63s Passed、本次挂 2h 被 job 超时取消）；runner 默认不设限时进程级无兜底，单个用例即可拖死整批 ctest。注入后 watchdog 线程到点 `std::_Exit(3)`，用例记超时失败（FAIL）而非挂死 | 无（仅改变清单内用例的 CTest 命令行；分片注册同口径） |
| `AURORA_TEST_OPT_LEVEL` | `auto` | 测试用例 TU 的优化级别（非开关、缓存字符串）：`auto`（缺省）= 优化构建（非 Debug）按 `-O1` 编译用例 TU、Debug 维持 `-O0`——注入条件四条同时满足（单配置生成器 + configure 期非 Debug + 非 MSVC 系旗标 + 消费者 PCH 关闭）：多配置生成器（VS）下 configure 期判不出 Debug 配置，而 CMake Debug 默认含 `/RTC1`、与 `/O*` 并存是 MSVC D8016 硬错误（CI `windows-msvc` 的 Debug 配置即该形态）；MSVC 系（MSVC / clang-cl）优化构建默认档本就是 `/O2` 而非 `-O3`，降 `/O1` 是净降级、实测口径不成立；消费者 PCH（`aurora_consumer_pch`，仅 clang 系默认开，见 §2.2）按构建类型默认档编译且被 demo / 工具 / 测试共用，clang 要求 TU 与 PCH 优化档一致——emscripten 直接报 `OptimizationLevel differs in precompiled file` 硬错（CI wasm 作业两遍实测），vanilla clang 仅 `-Winvalid-pch` 警告回退、runner TU 静默失去 PCH，两种形态都不取，故 PCH 门下不注入（GCC 与插桩构建 PCH 本就关闭，注入不受影响；该缺失曾致 CI wasm 作业红灯）。`0`-`3` = 显式档位（GCC/Clang `-O0..-O3`，MSVC `/Od../O2`；恒注入——MSVC Debug 配置下 `/O1../O2` 与默认 `/RTC1` 并存会 D8016，需要时先按 `cmake/AuroraMSVC.cmake` 的做法从 `CMAKE_CXX_FLAGS_DEBUG` 摘除 `/RTC1`；消费者 PCH 门下不注入并发 WARNING 明示请求未兑现）；`none` = 永不覆盖（跟随构建类型）。用例是正确性校验而非性能热点（热点全在 `-O3` 的 aurora 库与三方文本光栅内），降档只改用例 TU 自身代码生成速度，不触碰任何 ABI 相关标志（异常 / RTTI / NDEBUG / C++ 标准与库逐项一致）。实测（16 核冷构建、ccache 关、gcc 即 PCH 关闭形态）：全量构建 CPU 时间 -27%、墙钟 -18%，且改动单个用例文件后的增量编译同样变快 | 仅改变 `aurora_test_runner`（含分片）用例 TU 的 `-O` 档位；库 / 工具 / demo 一律不受影响 |
| `AURORA_BUILD_INSPECTOR_SERVER` | `OFF` | 编译 Inspector 远程 HTTP 服务器（跨平台：传输经核心 `aurora::net`，Windows 的 `ws2_32` 随核心 `PUBLIC` 传导 / POSIX 链 `pthread`） | `aurora_inspector_server` 静态库 |
| `AURORA_BUILD_VERIFY_TOOLS` | `OFF` | **定义**（非默认构建）`tools/verify/` 下的真机验收探针：按「当前平台 + 已开启后端」条件定义，全部 `EXCLUDE_FROM_ALL`，**不进 CTest**（会创建真实窗口、读取屏幕光标，非确定且干扰用户桌面） | 各 `aurora_verify_<平台>_cursor` 可执行文件 + 聚合目标 `aurora_verify` |
| `AURORA_BUILD_FUZZ` | `OFF` | **定义**（非默认构建）`tests/fuzz/` 下的六个覆盖引导模糊测试目标：五个正式目标 + 一个故意含缺陷的有效性自证目标，全部 `EXCLUDE_FROM_ALL`、**不进 CTest**；配置期要求 `CMAKE_CXX_COMPILER_ID` 为 `Clang`，并拒绝与覆盖率 / 地址消毒同开 | 各 `fuzz_<面>` 可执行文件 + 聚合目标 `aurora_fuzz` |
| `AURORA_BUILD_DOCS` | `OFF` | 是否**提供** Doxygen API 文档站目标：配置期 `find_program(doxygen)` 探测，未找到则跳过定义（不 FATAL——doxygen 属可选外部工具），也可显式传入可执行路径。目标本身 `EXCLUDE_FROM_ALL`，`cmake --build build` 不触发；配置单一来源是仓库根 `Doxyfile`（`WARN_AS_ERROR=YES`，告警即失败），口径见 [`CODING_STANDARDS.md` §13.7](CODING_STANDARDS.md#137-工具链与门禁) | `docs` 聚合目标（产物 `build/docs/`，告警日志 `build/docs/doxygen_warnings.log`） |
| `AURORA_DOXYGEN_EXECUTABLE` | 空（= 在 PATH 上找） | doxygen 可执行路径（非开关、FILEPATH 缓存变量）：PATH 上没有 doxygen 的机器用它显式接入，仓库内不写死任何本机路径 | 仅改变 `docs` 目标调用的可执行 |
### 2.1 demo 构建方式

demo 不进默认构建（`EXCLUDE_FROM_ALL`）：日常 `cmake --build build` 只建库 / 工具 / 测试；单个 demo 按名构建（`cmake --build build --target demo_lazy_list`），全部 demo 用聚合目标（`cmake --build build --target demos`）。关闭 `AURORA_BUILD_DEMOS` 则连目标都不定义。

**冒烟选集 `demos-smoke`**：第二个聚合目标，只建 `AURORA_DEMO_SMOKE`（缓存变量，缺省十枚：`demo_button` / `demo_text` / `demo_form` / `demo_line_chart` / `demo_animation` / `demo_i18n` / `demo_image_view` / `demo_multi_window` / `demo_command_palette` / `demo_inspector`）。`demos` 的语义（全量）不变，未入选的 demo 仍按名可建，只是不进这个聚合目标——CI 上只有 `core (linux-gcc-release)` 每次 push 建全量 `demos`（每周 `schedule` 亦由它兜底），`windows-llvm` 与 macOS 第二遍只建 `demos-smoke`：90 个 demo TU 折成 10 个，直接省下每条腿 10~18 min 的伞头解析。选集判据写在 `cmake/AuroraDemos.cmake`：控件族（基础控件/图表/动画）+ 能力面（i18n 外部词表、图像解码、Inspector）+ 装配面（多窗口、锚定浮层）各至少一枚；名字写错即 configure 期报错。新增 demo 若改变了某一族的代表，须在 PR 里说明归属与不进 smoke 的理由。

### 2.2 预编译头（PCH）

门控变量、库自身 PCH、编译器侧判定与消费者复用入口实现于 `cmake/AuroraPCH.cmake`，消费者锚点目标实现于 `cmake/AuroraPCHTargets.cmake`（§1.1）；两者成对 include，顺序不得对调。

- **库自身**：`include/aurora/aurora_pch.h` 收录标准库（不含 aurora 自有头，保证库开发时命中率），`aurora` 库 PRIVATE 编译一份。**GCC（MinGW）下同样强制关闭**：实测 122MB 的库 gch 每库 TU 全量加载 + ccache 全文 hash，且 gch 字节参与缓存 key（头文件一变全部库 TU 失效）；关闭后全量重编 155.4s → 68s（库侧），冷构建省约 1 分钟。MSVC/Clang 不变。（原收录的第三方 JSON 单头已移除：自研 JSON 值容器 `au::json::Value` 已收敛并承担其角色；见 [`specification/01-core.md`](specification/01-core.md#9-json-值容器corejsonh) §9。）
- **消费者**：MSVC/Clang 下 `aurora_consumer_pch` 锚定目标把 `aurora.h` 伞头整体预编译一份，全部 demo / 测试 / 工具经 `target_precompile_headers(REUSE_FROM aurora_consumer_pch)` 复用（aurora 头变更本就触发消费者重编，不增加失效面）。**GCC（MinGW）下消费者 PCH 强制关闭**：实测 296MB 的 .gch 从未被消费者命中（生成/消费侧编译器设置失配，`-Winvalid-pch` 拒用），却仍要每 TU 全量探测加载（GCC）+ 全文 hash（ccache），每 TU ≈ 600MB 纯亏损 I/O，净收益为负；消费者改走伞头文本编译 + ccache 缓存。
- 覆盖率 / ASan 开启时 PCH 全部自动关闭（与 GCC 判定共用同一门控变量）。`CMAKE_DISABLE_PRECOMPILE_HEADERS=ON` 同样关闭全部门控——它是 CMake 自带的全局 PCH 关闭口，CI 的 `windows-llvm` 腿靠它把 clang-cl 的可缓存率从 17% 抬到 100%（冷建代价 +2.1 min）；两条 MSVC 腿不关：`cl` 的冷建在无 PCH 时要多花 20 min 以上，缓存只覆盖三方边更划算（口径见 [`ARCHITECTURE.md`](ARCHITECTURE.md#144-ci-执行层) §14.4）。
- **优化档一致性约束**：consumer PCH 按构建类型默认档（Release = `-O3`）编译，clang 要求复用它的 TU 优化档与 PCH 一致——emscripten 档位失配直接报 `OptimizationLevel differs in precompiled file` 硬错，vanilla clang 仅 `-Winvalid-pch` 警告回退（TU 静默失去 PCH）。故 `AURORA_TEST_OPT_LEVEL`（§2）在 PCH 门下不注入优化档；该 PCH 被全部消费者共用，无法随单一目标降档。
- **Clang PCH 与 ccache 共存**：Clang/AppleClang 且 PCH 开启时，`AuroraPCH.cmake` 给 PCH 生成边（`aurora`、`aurora_consumer_pch`）与全部消费边统一加 `-Xclang -fno-pch-timestamp`（cc1 选项，直接传驱动会报 unknown argument）。缺该旗标时 PCH 内嵌构建时间戳，ccache 清单/预处理哈希每轮都变——macOS 腿实测不带 PCH 的三方边 413 条命中、带 PCH 的 720 条库与消费者边全 miss（命中率恒为 36%，与缓存容量无关）。这是 ccache 手册「Precompiled headers」对 Clang 的明确要求；GCC 已整体关 PCH、MSVC/clang-cl 不接 ccache，故旗标只对 Clang 家族注入（`AURORA_PCH_CCACHE_OPTIONS`）。

### 2.3 `AURORA_BUILD_INSPECTOR_SERVER`

| 属性 | 值 |
|:---|:---|
| 类型 | `option()` |
| 默认值 | `OFF` |
| 说明 | 编译 Inspector 远程 HTTP 服务器（`InspectorServer`），暴露 REST 端点供外部工具远程访问运行时控件树 |
| 传播宏 | `AURORA_BUILD_INSPECTOR_SERVER`（开关名 = 宏名，与 `AURORA_BACKEND_*` 同惯例；`aurora_inspector_server` 目标 PUBLIC，随链接注入 demo / 测试，经 `aurora_define_feature` 注入） |
| 平台限制 | 跨平台（Windows: `ws2_32` 随核心 `aurora` 目标 `PUBLIC` 传导，不再散挂 / POSIX: `pthread`） |
| 产物 | `aurora_inspector_server` 静态库（`src/aurora/inspector/inspector_server.cpp`） |
| 头文件 | `include/aurora/inspector/inspector_server.h` |

开关关闭时 `tests/unit/utest_inspector_server.cpp` 的用例恒注册但体内按 `AURORA_TEST_SKIP` 降级，因此**是否真在场决定的是运行面覆盖，而不是可选的编译面**：CI 侧由 `.github/actions/setup-net-capability-flags` 把它作为全流水线公共前缀打开（含 Emscripten 配置，该配置下实测可产出 `libaurora_inspector_server.a`），本机 / 手工验证请同样显式带上，否则看绿等于看 SKIP。安装面不受此开关影响：`cmake/AuroraInstall.cmake` 只安装核心 `aurora` 库，消费端须自行提供服务器目标。

`inspector_server.cpp` 已从核心 `aurora` 库源文件列表中排除（`list(FILTER ... EXCLUDE)`），仅当开关为 `ON` 时编入独立静态库——排除的目的只是**按开关剪裁服务器实现本身**：socket 能力已随核心公共模块 `aurora::net`（`src/aurora/net/socket.cpp`）常驻核心，Windows 链接面由核心 `PUBLIC ws2_32` 统一传导，各消费者（demo / 测试 / 工具）不再各自挂载。

```powershell
cmake -S . -B build -DAURORA_BUILD_INSPECTOR_SERVER=ON
```

### 2.4 `AURORA_BUILD_VERIFY_TOOLS`（真机验收探针）

| 属性 | 值 |
|:---|:---|
| 类型 | `option()` |
| 默认值 | `OFF` |
| 说明 | 定义 `tools/verify/` 下的**真机验收探针**可执行目标。这类探针证明的是「无头 CI 无法证明」的平台接线能力（典型：光标形状的各后端 `Surface::set_cursor` 是否真的改变了屏幕上显示的光标；输入法桥的 `WM_IME_*` 是否真的落到焦点控件） |
| 传播宏 | 无（纯交付物开关，不向库代码注入宏） |
| 模块 | `cmake/AuroraVerify.cmake` |
| 产物 | 按条件定义：`aurora_verify_x11_cursor`（`AURORA_BACKEND_X11`）/ `aurora_verify_wayland_cursor`（`AURORA_BACKEND_WAYLAND`）/ `aurora_verify_win32_cursor`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`）/ `aurora_verify_macos_cursor`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++）/ `aurora_verify_glfw_cursor`（`AURORA_BACKEND_GLFW`）/ `aurora_verify_glfw_gpu_features`（`AURORA_BACKEND_GLFW`，GPU 通道随其恒编入）/ `aurora_verify_win32_ua`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`，另链 `oleacc`）/ `aurora_verify_win32_ime`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`，`imm32` 已随库 PUBLIC 链接）/ `aurora_verify_x11_ime`（`LINUX` 且开 `AURORA_BACKEND_X11`，XIM 协商/焦点宣告/XTEST 落键）/ `aurora_verify_wayland_ime`（`LINUX` 且开 `AURORA_BACKEND_WAYLAND`，门 `AURORA_HAVE_WL_TEXT_INPUT`）/ `aurora_verify_win32_wgpu`（`WIN32` 且开 `AURORA_BACKEND_GPU_WGPU` + `AURORA_BACKEND_WIN32`，§3.8）/ `aurora_verify_x11_wgpu`（开 `AURORA_BACKEND_GPU_WGPU` + `AURORA_BACKEND_X11`，§3.8，XGetImage 截图物证，需 `AURORA_ENABLE_DEBUG` 开启）/ `aurora_verify_wayland_wgpu`（开 `AURORA_BACKEND_GPU_WGPU` + `AURORA_BACKEND_WAYLAND`，§3.8）/ `aurora_verify_macos_wgpu`（`APPLE` 且开 `AURORA_BACKEND_GPU_WGPU` + `AURORA_BACKEND_MACOS`，需 ObjC++：真窗口多帧 present、离屏流式纹理 / 层缓存像素读回、`set_size` 后继续上屏、`gpu_active()` / `software_present_count()==0` / `data()==nullptr` 口径与 `--interactive` 人工段，§3.8）/ `aurora_verify_wasapi_audio`（`WIN32` 且开 `AURORA_ENABLE_AUDIO`）/ `aurora_verify_alsa_audio`（`LINUX` 且开 `AURORA_ENABLE_AUDIO`）/ `aurora_verify_coreaudio_audio`（`APPLE` 且开 `AURORA_ENABLE_AUDIO`：`AudioQueue` 激活 / 客户端格式契约 / 图时钟 / 缓冲源与推流 / suspend-resume / 重路由 / 采集观察口 + `--interactive` 出声人工段；**无输出设备的机器（如无虚拟声卡的虚拟机）自动段以退出码 2 报 ENV-UNAVAILABLE，属合法降级**，真机出声段须在带音频设备的 macOS 上补做）/ `aurora_verify_win32_os_hotkey`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`：`OsHotkeyRegistry` 的注册表 API 面 + 「应用无焦点也触发」人工段，见 §2.4 末与 [`06-app-platform/08-platform-shell-4.md` §8.6](specification/06-app-platform/08-platform-shell-4.md#86-os-级全局热键无焦点时也触发)）/ `aurora_verify_win32_recent_documents`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`：真机验收 `RecentDocuments::project_to_os()` / `clear_os_projection()` 是否真在 OS 侧落记录与撤销。取证**独立于被测桥**——探针自带 Recent 目录枚举 + `.lnk` 目标解析，且因壳「写出晚于 `SHAddToRecentDocs` 返回」按**有界轮询**读（5s 上限）；探针文件建在 `%LOCALAPPDATA%\aurora_verify` 而非 `%TEMP%`（实测壳把临时目录排除在最近文档之外）；用户关闭「最近使用的项目」（`Start_TrackDocs=0`）时如实以退出码 2 报环境不可用，见 [`06-app-platform/08-platform-shell-6.md` §8.10](specification/06-app-platform/08-platform-shell-6.md#810-最近文档apprecent_documentsh)）/ `aurora_verify_win32_menu_bar`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`：真机验收 `NativeMenuBar::install()` 在真实窗口上建出 `HMENU` 菜单栏——能力位、建树与层级保真、点击经 `WM_COMMAND` 回投命令注册表、空 `id` 项不回投、非本桥命令 id 不消费、重复 `install` 替换旧树、`uninstall` 摘下菜单，见 [`06-app-platform/08-platform-shell-3.md` §8.4](specification/06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示)）/ `aurora_verify_win32_file_dialog`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11`：真机验收文件对话框 Win32 腿的意图投递——在真实 COM 对话框对象上逐项读回 `GetFileName` / `GetFolder`：非 ASCII 建议名逐字节往返、正斜杠 `initial_dir` 归一后命中、解析不了的目录走 WARN 降级且恰留一条可归因 WARN、三入口共用同一条 folder 腿、名字栏与目录互不覆盖。缺省扩展名**没有 OS getter**（实测 SDK 四个对话框接口只声明 `SetDefaultExtension`），自动段只证「投出去的那一份被 OS 接受」，「补全得对不对」由 `--interactive` 段确认后读 `GetResult` 返回名机判——`IFileDialog` 只返回选定路径、**不写文件**（实测确认后暂存目录里始终没有该文件），故收尾只摘探针自建的空目录 `%LOCALAPPDATA%urora_verify`，见 [`06-app-platform/08-platform-shell.md` §8.1](specification/06-app-platform/08-platform-shell.md#81-文件对话框)）/ `aurora_verify_macos_drag`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：自动段以探针自带的 `NSDraggingInfo` 替身驱动桥——真实 `NSPasteboard` 往返、库自带目标视图五方法转发、折算层与真派发链全走 shipping 代码；AppKit 真实会话与拖出终态留人工段，无窗口服务器记 PENDING（退出码 3），见 [`06-app-platform/08-platform-shell-5.md` §8.9](specification/06-app-platform/08-platform-shell-5.md#89-系统拖放跨进程)）/ `aurora_verify_macos_surface`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：以公共 API 建真实 AppKit 窗口，核对帧缓冲尺寸 = 逻辑尺寸 × `backingScaleFactor`、Painter 像素落点与清屏底色、`frame_count`、`set_size` / `set_position` 往返、`display_id` 与 `app::list_displays` 同一 id 空间、`os_color_scheme()` 跟随 `NSApp` 外观切换、`MediaQuery::from_surface` 的屏幕尺寸与方向取真实主显示器（非窗口尺寸）、`close` / `cancel_close` 语义；不依赖截图（无背景图形会话时 `screencapture` 不可用），见 `specification/03-layout-render.md`）/ `aurora_verify_macos_ax`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++ + ARC：建真实 AppKit 窗口（经 E2E 内核 `e2e::open(Backend::MacOS)`、`NoActivate` 不夺前台），从内容视图递归 `accessibilityChildren` 读无障碍桥的投影并逐类比对角色 / 名称 / 屏幕几何，另有 `accessibilityHitTest:` 回指、`accessibilityValue` 读回、`accessibilityPerformPress` 往返后值重投影、桥的惰性激活时机；已授权的 `AXUIElement` 客户端加强腿（`e2e::ax_collect`）仅在 TCC「辅助功能」授权时执行，未授权如实记 `SKIP`，见 [`specification/08-tooling.md` §7.5](specification/08-tooling.md#75-真机验收探针toolsverify) 与 §8.2）/ `aurora_verify_macos_os_input`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++ + ARC：建 `Normal` 档真实窗口（OS 输入不打进隐藏窗口是本层硬前提），经同进程 `[NSApp postEvent:]` 队列注入驱动整段输入管线——指针点击让 Checkbox 往返两次翻转且新帧在语义盒区域内确有像素变化、合成 `keyDown` 的 `characters:` 经 `on_changed` 回读上屏；`CGEvent` 真实输入流那一腿须 TCC「辅助功能」授权，未授权时改判「通道自我申报不可用 + 裸 `CGEventPostToPid` 确实一个事件都不送达」并记 `SKIP`，见 [`specification/08-tooling.md` §7.5](specification/08-tooling.md#75-真机验收探针toolsverify) 与 §8.2）/ `aurora_verify_macos_menu_bar`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：安装真实 `NSApp.mainMenu` 并逐项核对标题 / 分隔符 / 勾选 / 禁用 / 子菜单，以 `performActionForItemAtIndex:` 驱动真实 target-action 链验 id 路由；真实鼠标点击留人工段，见 [`06-app-platform/08-platform-shell-3.md` §8.4](specification/06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示)）/ `aurora_verify_macos_recent_documents`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：不建窗口以覆盖无宿主进程的自举通路，用 `recentDocumentURLs` 独立取证条目出现 / 重复投影去重 / 撤销后清空；`NSDocumentController` 只对已签名 `.app` 记录最近文档（裸可执行调用成功而集合恒空，本机实测），故构建后封装 `.app` 并 ad-hoc 签名，见 [`06-app-platform/08-platform-shell-6.md` §8.10](specification/06-app-platform/08-platform-shell-6.md#810-最近文档apprecent_documentsh)）/ `aurora_verify_macos_clipboard`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：走公共门面验原始载荷 / HTML / 文件清单往返、`pbcopy` 互操作、惰性提供触发与所有权丢失回调；跨应用读取留人工段，见 [`06-app-platform/08-platform-shell-2.md` §8.2](specification/06-app-platform/08-platform-shell-2.md#82-剪贴板)）/ `aurora_verify_macos_notification`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：核对投递条目、同 tag 原位替换、紧急度声音映射、空 tag 占位标识、delegate 激活接线与 pump 安全；通知中心同样只对 bundle 应用可得（裸二进制单例为 nil），故同样封装 `.app` + ad-hoc 签名，裸跑核对「结构化失败而非谎报成功」并以退出码 3 报 PENDING，见 [`06-app-platform/08-platform-shell-4.md` §8.7](specification/06-app-platform/08-platform-shell-4.md#87-跨平台系统通知)）/ `aurora_verify_macos_tray`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：核对状态项挂载 / 可见性 / tooltip / 图标 / 菜单映射与叶子项路由（合成 target-action）、移动构造与析构收尾；真实鼠标点击菜单栏留人工段，气泡走通知中心故亦封装 `.app` + ad-hoc 签名，见 [`06-app-platform/08-platform-shell-3.md` §8.3](specification/06-app-platform/08-platform-shell-3.md#83-系统托盘)）/ `aurora_verify_macos_hotkey`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：真实 `RegisterEventHotKey` 注册组合后向应用事件目标合成 `kEventHotKeyPressed`，逐项核对「系统注册 → 处理器 → 队列 → drain 执行」接线；真实键盘按键留人工段，见 §2.4 末与 [`06-app-platform/08-platform-shell-4.md` §8.6](specification/06-app-platform/08-platform-shell-4.md#86-os-级全局热键无焦点时也触发)）/ `aurora_verify_macos_double_click`（`APPLE` 且开 `AURORA_BACKEND_MACOS`，需 ObjC++：以**独立 AppKit 读回 + 探针自带折算**交叉见证 `os_double_click_ms()` 的 macOS 腿，并核对 `EventDispatcher` / `TouchDispatcher` 的 `click_window_ms` 初值接线；本机出厂值与回退常量同为 500ms 时如实记 WARN，「跟随滑杆」须 `--interactive` 现场挪 System Settings → Mouse 的双击速度滑杆按秒轮询取证，观察不到变化以退出码 3 报 PENDING，见 §2.4 末与 [`specification/05-event-navigation.md` §2.2.1](specification/05-event-navigation.md#221-连击序号mouseeventclick_count)、[`specification/08-tooling.md` §7.5](specification/08-tooling.md#75-真机验收探针toolsverify)）/ `aurora_verify_linux_notification`（`LINUX` 且开 `AURORA_BACKEND_X11` 或 `AURORA_BACKEND_WAYLAND`：`NotificationCenter` 的 API 面 + XDG 桌面气泡人工段，仅桌面 Linux 可构建（含 `#error` 守卫），见 [`06-app-platform/08-platform-shell-4.md` §8.7](specification/06-app-platform/08-platform-shell-4.md#87-跨平台系统通知)）/ `aurora_verify_webview_webview2`（`WIN32` 且开 `AURORA_BACKEND_WIN32` 或 `D3D11` + `AURORA_ENABLE_WEBVIEW`：真机验收——真实窗口下异步环境/控制器创建、导航（Loading→Finished）/ 标题 / evaluate 往返 / 双向消息、WebView2 子窗几何与可见性（交互视图可见、快照视图不可见）、改控件尺寸意图后子窗几何随动、快照位图；运行期须 `WebView2Loader.dll` 可被 `LoadLibrary` 找到（应用侧可再分发件，放到 exe 同目录或加进 `PATH`），须走 `Application` 路径以取得 `NativeViewHost` 宿主，见 [`06-app-platform/12-requirements.md` §12.1](specification/06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展)）/ `aurora_verify_webview_webkitgtk`（`LINUX` 且开 `AURORA_BACKEND_X11` + `AURORA_ENABLE_WEBVIEW`：**强制 X11** 的真机验收——真实窗口下导航（Loading→Finished）/ 标题 / evaluate 往返 / 双向消息、收养的 X11 子窗几何与映射态（交互视图映射、快照视图不映射）、改控件尺寸意图后子窗几何随动、快照位图；须走 `Application` 路径以取得 `NativeViewHost` 宿主，见 [`06-app-platform/12-requirements.md` §12.1](specification/06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展)）/ `aurora_verify_webview_wkwebview`（`APPLE` 且开 `AURORA_BACKEND_MACOS` + `AURORA_ENABLE_WEBVIEW`，需 ObjC++：真机验收——真实 AppKit 窗口下导航（Loading→Finished）/ 标题 / evaluate 往返 / 双向消息、WKWebView 子视图几何与显隐（独立 AppKit 读回 contentView.subviews，交互视图 hidden=no、快照视图 hidden=yes）、改控件尺寸意图后子视图几何随动（轮询到落定，上限 10s）、快照位图；WKWebView 腿由 `AURORA_ENABLE_WEBVIEW ^ APPLE` 推导编入，须走 `Application` 路径以取得 `NativeViewHost` 宿主，无图形会话以退出码 2 报环境不可用，见 [`06-app-platform/12-requirements.md` §12.1](specification/06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展)）/ `aurora_verify_document_output`（`WIN32` / `LINUX` / `APPLE`：导出三页 PDF 到临时目录并用**独立解析**核对 `%PDF-1.4` 头、`/Count 3`、xref 偏移逐条指向对象头、三幅图像 XObject 的 stored zlib 流合法（`0x78 0x01` + 长度补码 + Adler-32 复算）且解压字节数等于 `page_content_raster()` 读回像素数 × 3、全文档无文本操作符；`print_targets()` 在有位平台必须 `Ok`（空列表合法）、无位平台必须 `print-session-unsupported`。Linux 的 `native_print_session` 为 false，探针按「如实报 unsupported」取证而非跳过；`--interactive` 段把导出的 PDF 交人用本机阅读器逐页确认，见 [`06-app-platform/08-platform-shell-6.md` §8.11](specification/06-app-platform/08-platform-shell-6.md#811-文档输出appdocument_outputh) / §8.12）/ `aurora_verify_url_scheme`（`WIN32` / `LINUX` / `APPLE`：注册临时方案 → `registered_url_scheme_owner` 与系统独立取证承认归属 → 异主身份撤销被拒且原登记一个字节未变 → 撤下 → 归属回空、二次撤销幂等；全部写用户级位置，结束还原基线，见 §8.13）/ `aurora_verify_file_association`（`WIN32` / `LINUX` / `APPLE`：基线查询 → 声明临时扩展名 → 独立取证（Windows 注册表 ProgID / Capabilities / `RegisteredApplications`、Linux 桌面条目 + `[Added Associations]`）→ 系统默认处理程序证据**逐字节不变** → 撤销 → 回基线、二次撤销幂等；探针自建的应用级登记收尾删除，见 §8.14）/ `aurora_verify_run_at_login`（`WIN32` / `LINUX` / `APPLE`：启用 → 三态为 `Enabled` 且独立取证条目出现 → 模拟用户禁用 → 报 `Disabled` 且条目仍在 → 关闭 → 条目不生效、用户禁用记录保留 → 机器上其它登录项逐值不变 → 还原基线，见 §8.15）；聚合目标 `aurora_verify`。**浏览器**产物另按 `EMSCRIPTEN` + `AURORA_BACKEND_WASM` 定义 `aurora_verify_wasm_raf` / `aurora_verify_wasm_multiwin` / `aurora_verify_wasm_aria` / `aurora_verify_wasm_audio`（另需 `AURORA_ENABLE_AUDIO`）/ `aurora_verify_wasm_drag`（HTML5 DataTransfer 拖放四态与拖出要约，判据见 [`06-app-platform/08-platform-shell-5.md` §8.9](specification/06-app-platform/08-platform-shell-5.md#89-系统拖放跨进程)）——它们是 `.html+.js+.wasm` 三件套、须走本地 http 由无头 Edge 打开，判据由随库的 `tools/verify/wasm_*_cdp_drive.mjs` 派发，**有意不进**聚合目标（该目标面向本机直接运行的探针） |

三点与其它"产物开关"不同的地方：

1. **不进 CTest**：探针会创建真实窗口、读取屏幕光标/指针状态，非确定且会干扰用户桌面，属**人工触发的验收工具**而非自动化用例。
2. **条件定义**：按「当前平台 + 已开启后端」逐一判定；无一匹配时连目标都不定义（与 demo `EXCLUDE_FROM_ALL` 同口径）。macOS 路会条件 `enable_language(OBJCXX)`，对其它平台零影响。
3. **默认 OFF 且 `EXCLUDE_FROM_ALL`**：`cmake --build build` 不会连带构建，既有构建/门禁/CI 完全不受影响。

```powershell
# 例：在 Linux 桌面验收 X11 光标接线
cmake -S . -B build-verify -G Ninja -DCMAKE_BUILD_TYPE=Release `
      -DAURORA_BACKEND_X11=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify --target aurora_verify_x11_cursor
./build-verify/aurora_verify_x11_cursor
```

各探针的验收范围、逐项期望、退出码语义写在对应源文件头注释内（`tools/verify/*.cpp|.mm`）；真机验收须在**对应平台**手工执行（探针不进 CTest，见上方三点）。

---

## 3 `AURORA_BACKEND_*`：后端开关（= feature 宏）

每个内置 `Surface` 图形后端一个开关；GPU 栅格后端 `AURORA_BACKEND_GPU_WGPU`（wgpu，§3.8）与终端语义单元格后端 `AURORA_BACKEND_TUI` 亦归此组。GLFW 后端的 GPU 栅格模式随其恒编入、非独立开关；内置音频设备后端（`AURORA_ENABLE_AUDIO` / `AURORA_ENABLE_AUDIO_WASAPI` / `AURORA_ENABLE_AUDIO_ALSA` / `AURORA_ENABLE_AUDIO_COREAUDIO` / `AURORA_ENABLE_AUDIO_WEBAUDIO`）为能力开关，二者均归 `AURORA_ENABLE_*` 组（§4）。**开关名与 PUBLIC 编译宏名完全相同**，宏以 `target_compile_definitions(aurora PUBLIC …)` 传播给所有消费者；库代码用 `#ifdef AURORA_BACKEND_XXX` 做代码剪裁。关闭某后端后，对应实现类、工厂重载与重型平台头被预处理器剔除，链接产物不再含该后端。**例外**：无头后端 `HeadlessSurface` 恒编入、不设开关（测试套件与读回回退路径的基底，见 §6 固定注入表）。自定义注入路径（自定义 `Surface` / 自定义 `AudioDeviceBackend`）始终可用，故「只用自定义 backend」可不编译任何内置后端。

| 选项 | 默认值 | 含义 | 传播宏 | 额外链接 |
|:---|:---|:---|:---|:---|
| `AURORA_BACKEND_WIN32` | Windows `ON`，否则 `OFF` | Win32/GDI 后端（`Win32Surface` + `Win32Host` 共享宿主） | `AURORA_BACKEND_WIN32` | `user32` `gdi32` `shell32` `ole32` `uuid` `imm32` `dwmapi`（仅 `_WIN32`；`imm32` 供输入法组合桥，`dwmapi` 供 CSD 能力探测与帧扩展） |
| `AURORA_BACKEND_D3D11` | Windows `ON`（且 `d3d11`/`dxgi`/`d3dcompiler` 链接探针通过），否则 `OFF` | D3D11 GPU 增量上屏后端（`D3D11Surface`） | `AURORA_BACKEND_D3D11` | `d3d11` `dxgi` `d3dcompiler`（仅 `_WIN32`） |
| `AURORA_BACKEND_GPU_WGPU` | `OFF`（**刻意不做依赖探测**：cargo 源码构建要在线拉 crates.io 依赖图、冷构建数分钟，且要求 rustup 的 host 三元组与 C++ 编译器 ABI 一致；「装了 Rust 就自动跑一遍 cargo」对任何机器都是意外成本） | wgpu GPU 栅格后端（`WgpuRhi`；真窗口帧路径 `WgpuWin32Surface` / `WgpuX11Surface` / `WgpuWaylandSurface` 另与宿主 `AURORA_BACKEND_WIN32` ∨ `AURORA_BACKEND_X11` ∨ `AURORA_BACKEND_WAYLAND` 合取），源码经 cargo 构建，需 Rust 工具链 + libclang，配置期缺项 FATAL，见 §3.8 | `AURORA_BACKEND_GPU_WGPU` | `wgpu_native` 静态库 + `ws2_32` `userenv` `bcrypt` `advapi32` `oleaut32` `ntdll`(Windows)/`dl` `pthread` `m`(Linux) |
| `AURORA_BACKEND_GLFW` | 依赖探测：内置 `third_party/glfw` 在库且本平台有可链的 OpenGL（Windows 的 `opengl32` 恒在，其余平台 `find_package(OpenGL QUIET)`）时 `ON`，否则 `OFF`；**Emscripten 目标恒 `OFF`**（浏览器面是 WASM 后端，桌面窗口后端不适用，emcc 的 GL 头会让探测产生假阳性） | GLFW + OpenGL（上下文 3.3 兼容剖面，绘制 1.1 立即模式） | `AURORA_BACKEND_GLFW` | `glfw` 目标（源码静态库）+ `opengl32`(Windows)/`OpenGL::GL`(其他平台) |
| `AURORA_BACKEND_X11` | 依赖探测：非 Apple 的 Unix 且 `find_package(X11)` 命中 `X11_Xfixes_FOUND` 时 `ON`，否则 `OFF`；**Emscripten 目标恒 `OFF`**（同上，不适用） | X11 / Linux 桌面后端（`X11Surface`，pimpl 完整实现） | `AURORA_BACKEND_X11` | `${X11_LIBRARIES} ${X11_Xfixes_LIB}`（`find_package(X11)`；XFIXES 供剪贴板选择区归属监听，缺项配置期 FATAL） |
| `AURORA_BACKEND_WAYLAND` | 依赖探测：非 Apple 的 Unix 且 `wayland-client` / `wayland-cursor` / `xkbcommon` / `wayland-scanner` 与 xdg-shell XML 齐备时 `ON`，否则 `OFF`；**Emscripten 目标恒 `OFF`**（同上，不适用） | 原生 Wayland / Linux 桌面后端（`WaylandSurface`，pimpl 完整实现） | `AURORA_BACKEND_WAYLAND` | `${WAYLAND_CLIENT_LIBRARIES}` `${WAYLAND_CURSOR_LIBRARIES}` `${XKBCOMMON_LIBRARIES}`（`pkg-config`） |
| `AURORA_BACKEND_MACOS` | Apple `ON`，否则 `OFF` | macOS 后端（`MacOSSurface`）。开关默认值与 `enable_language(OBJCXX)` 同处在顶层 `CMakeLists.txt` 声明并先于目标定义：后端模块在 `add_library(aurora)` 之后才 include，默认值若留在那里声明，不带 `-D` 的裸 configure 会取不到 OBJCXX 语言规则而在 generate 期报错（本机实测）。非 Apple 开启 FATAL；**Apple 上关闭同样 FATAL**——`src/aurora/app/detail/` 下的 macOS 应用域实现（通知、托盘、最近文档、菜单栏桥）只按平台宏门控，关掉后端后它们仍被编成纯 C++ 却拿不到框架与桥符号，该组合当前不可构建，故显式拒绝而非留个静默坏态 | `AURORA_BACKEND_MACOS` | `Cocoa` `AppKit` `Carbon` `UniformTypeIdentifiers`（框架；`Carbon` 供热键，`UniformTypeIdentifiers` 供文件对话框的 `UTType` 筛选折算） |
| `AURORA_BACKEND_WASM` | Emscripten `ON`，否则 `OFF` | WebAssembly 后端（`WasmSurface`，需 Emscripten 工具链：`cmake --preset wasm`（经 `$EMSDK` 注入 toolchain，等价 `emcmake cmake`）；非 Emscripten 开启 FATAL。构建期生成器在 Emscripten 与一切交叉编译（含 MSVC `-A ARM64`）下统一切到 `_native_tools` 宿主子项目产出，见 `AuroraTools.cmake` / `AuroraToolGenerators.cmake`：判定为 `EMSCRIPTEN OR CMAKE_CROSSCOMPILING`，并由目标/宿主处理器不一致兜底（Visual Studio 用 `-A` 选架构时不一定置位 `CMAKE_CROSSCOMPILING`）；子配置把生成器平台钉回宿主架构、逐配置输出目录钉平，并按「仅生成器」口径显式关掉产物类目标、桌面后端与 lint/format——不钉死时会落到依赖探测，宿主装了 Wayland / OpenGL 开发包就把 `third_party/glfw` 拉进子 configure 并索要 `wayland-client` 等 pkg-config 模块，只装 Emscripten 依赖的作业于是在产出生成器之前硬失败；唯一例外是链接库本体的 `gen_codegen_matrix`——它要在构建期跑，而在 node 下由 `-sNODERAWFS` 直接透传宿主文件系统，免去为它整编一遍原生库） | `AURORA_BACKEND_WASM` | Emscripten 工具链 |
| `AURORA_BACKEND_TUI` | `OFF`（刻意 opt-in：终端不能作为全局自动探测结果，否则从终端启动的桌面应用会被意外路由到 TUI；**Emscripten 恒 `OFF`，开启 FATAL**） | 终端语义单元格后端（`TuiSurface` + 内部 `TuiRhi` / 输入折算层）。`TuiSurface` 仅经 `Application(Scene, unique_ptr<Surface>)` 显式注入，不参与 `auto_detect_surface()`；单终端会话仅支持单窗口，第二实例 `create()` 返回明确错误 | `AURORA_BACKEND_TUI` | 无三方依赖（Windows 复用 `user32` 控制台 API，POSIX 复用 termios / ioctl） |

### 3.1 GLFW 源码构建

GLFW 后端**无伴随缓存变量**：依赖仓库内置 `third_party/glfw` 源码构建（与 FreeType / HarfBuzz 同口径——源码进仓库、断网可构建、版本确定），不存在外部安装根定位。

```powershell
cmake -S . -B build -DAURORA_BACKEND_GLFW=ON
```

构建细节：关 examples / tests / docs / install、`EXCLUDE_FROM_ALL`（仅 aurora 链接时连带构建）、静态链接无 DLL 依赖。仓库缺 `third_party/glfw` 源码时配置期直接 `FATAL_ERROR`（不回退外部二进制，避免发行版路径漂移）。

`AURORA_BACKEND_GLFW=ON` 时 GLFW 窗口可请求 GPU 渲染模式（`GlfwOptions::gpu = true`）：`GlfwSurface` 负责创建 3.3 core 上下文与 swapBuffers 呈现，`GpuGlRhi` 只实现「DisplayList → GL 批渲染」（自写最小函数表 loader，无 GLAD/gl3w 三方依赖）。GPU 初始化失败（驱动过老 / 无 3.3）运行期自动回退软件纹理上传路径，不抛异常；`Surface::gpu_backend()` 非空时其 `name()` 恒为 `"gpu-gl"`。

### 3.2 Linux 桌面后端（X11 / 原生 Wayland）

两个 Linux 桌面后端均为纯软件 `Painter` 上屏（无 GPU），可单开或**同时开启**；同时开启时运行期按会话类型自动择优：`WAYLAND_DISPLAY` 存在 → 优先原生 `WaylandSurface`，否则 `X11Surface`（Wayland 会话下经 XWayland）；真实显示不可用时 `create_native_window` 回退 `HeadlessSurface`。

**开发依赖**（仅编译期，运行库桌面环境通常已自带）：

| 后端 | Fedora / RHEL | Debian / Ubuntu |
|:---|:---|:---|
| X11 | `dnf install libX11-devel libXfixes-devel` | `apt install libx11-dev libxfixes-dev` |
| Wayland | `dnf install wayland-devel wayland-protocols-devel libxkbcommon-devel` | `apt install libwayland-dev wayland-protocols libxkbcommon-dev` |
| GLFW（X11 扩展） | `dnf install libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel libXext-devel` | `apt install libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev` |
| GLFW（OpenGL 链接） | `dnf install mesa-libGL-devel` | `apt install libgl1-mesa-dev` |

构建示例（同时开启，最常见的 Linux 桌面配置）：

```bash
cmake -S . -B build -DAURORA_BACKEND_X11=ON -DAURORA_BACKEND_WAYLAND=ON
cmake --build build -j $(nproc)
```

要点：

- Wayland 后端在配置期用 `pkg-config` 检测 `wayland-client` / `wayland-cursor` / `xkbcommon`（三者皆 `REQUIRED`：客户端主题光标 `wl_cursor_theme_*` 是 `set_cursor` 的硬依赖，缺失即配置期红灯而非运行期降级），并调用 `wayland-scanner` 把 `xdg-shell.xml` / `xdg-decoration-unstable-v1.xml` 生成为 C 胶水（落在 `build/wayland-gen/`，不入仓）。**依赖表无需追加包**：`libwayland-cursor` 属 wayland 核心项目，其头与 `.pc` 随核心 devel 包发布（Debian/Ubuntu 实测 `wayland-cursor.h` / `wayland-cursor.pc` 均在 `libwayland-dev` 内），上表已覆盖。
- 服务端窗口装饰经 `zxdg_decoration_manager_v1` 协商：KDE 等支持方绘制标题栏；**GNOME / WSLg Weston 不实现该协议 → 后端自绘 CSD 标题栏兜底**（`AURORA_LOG_INFO` 提示），属合成器限制而非缺陷。
- **平台差异（自绘装饰 / CSD）**：X11 后端的像素级 CSD 探针 `aurora_verify_x11_csd` 仅在
  `AURORA_BACKEND_X11 ∧ AURORA_ENABLE_DEBUG ∧ AURORA_BUILD_VERIFY_TOOLS` 三开关同开时定义
  （判据直读 `data()` 帧缓冲，Release 构建下该口被裁掉）；X11 无外延阴影 margin（不假设 ARGB
  视觉与合成器），`WindowFrameStyle::shadow_margin_dp` 在该后端只作用于内缘缩放热区宽度。
  Win32 后端的像素级 CSD 探针 `aurora_verify_win32_csd` 同款门控（`AURORA_BACKEND_WIN32 ∧
  AURORA_ENABLE_DEBUG ∧ AURORA_BUILD_VERIFY_TOOLS`）。Win32 自绘装饰已落地（见
  [`specification/07-environment-modifier.md` §4.1](specification/07-environment-modifier.md#41-decorationpolicy) 三后端映射表）：自绘档依赖 DWM 合成
  （关闭时缩放热区/投影带宽归零降级），且**不代偿 Aero Snap 布局面板与 Alt+Space 系统菜单**
  （系统档 Auto/ServerSide 保留两者；自绘档缺失为平台边界，非缺陷）；探针不覆盖的
  拖拽/双击最大化/Aero Snap 手势由系统 `HTCAPTION`/`HT*` 免费提供，属手工验收范围
  （manual-test TC-WINDOW-015）。
- 输入法桥协议 `zwp_text_input_manager_v3` 为**软探测**（`AURORA_HAVE_WL_TEXT_INPUT`，`PUBLIC` 编译宏 = `1`/`0`）：配置期在 `wayland-protocols` 的 XML 清单中找 `text-input-unstable-v3.xml`，命中则 `wayland-scanner` 生成胶水并置 `1`；缺失（老协议集发行版）则跳过生成并置 `0`——桥体整段被宏裁切，后端其余能力照常编译，**不报配置期红灯**（与 xdg-shell 硬依赖区分：输入法可运行期降级，协议头缺失不可）。
- 非 Linux（含 Apple）平台开启任一后端将触发 `FATAL_ERROR`。
- 静态分析口径：CI 的 lint 作业显式打开 X11 / Wayland / GLFW 及其余能力开关（§4.5），**只按上面「最小后端」示例 configure 的本地构建不构成 lint 覆盖面**——未开的宏其 `#ifdef` 收口代码不参与分析，`unique_findings = 0` 会被误读成「查过了」。

### 3.3 架构级渲染 / 布局优化（恒开）

四项互不依赖的架构级优化恒编入库中，**没有 CMake 选项、没有 feature 宏、没有退化路径**：

- **布局约束缓存**：约束不变且非 layout dirty 时跳过子树 layout 递归；
- **遮挡剔除**：跳过不与 Painter 裁剪区相交的子控件绘制；
- **Display List 录制 / 回放**：子树未脏时直接 replay 命令，跳过 paint 遍历；
- **圆角填充行级全覆写快路径**：逐行求出 coverage 恒为 1 的区间后整行批量混合，只有过渡区逐像素求 SDF；半径按含 AA 阈值的有效值 `rad + t` 求解，胶囊形（半径 = 半高）与普通圆角一视同仁。

历史上的 `AURORA_ENABLE_LAYOUT_CACHE` / `AURORA_ENABLE_OCCLUSION_CULLING` / `AURORA_ENABLE_DISPLAY_LIST` 三枚开关已删除（见 `CHANGELOG.md` 破坏性变更条目）；再传 `-D...=OFF` 不会关闭任何能力，只会留下未使用的缓存变量。`aurora::debug::feature_flags()` 也不再报告这三项。

### 3.4 Display List 集成约束（正确性不变量）

- **绘制副作用 / 每帧变动内容的控件必须退出 DL 缓存**：`Widget::can_cache_display_list()` 默认 `true`；绘制阶段产生副作用（如 `Hero` 向 `HeroRegistry` 上报几何）或内容每帧变化（如 `TransitionLayer` / `NavigatorHost` 按 `progress` 合成淡变）的控件**必须**覆盖为 `false`，否则缓存回放会跳过必要的每帧 `on_paint`，导致注册丢失 / 转场冻结。命中不可缓存控件时，其祖先录制会被标记 `mark_recording_dynamic()`。
- **外部裁剪不参与控件 DL**：`present_root` 的脏区裁剪 `push_clip` 不录入控件 DL；故 `Widget::paint` 在 `Painter::has_clip()` 为真时直接重录但**不缓存**，避免无裁剪帧回放越界绘制（见 `tests/integration/itest_dirty_clip_paint.cpp`）。
- **全局光栅状态按世代失效**：`Widget::paint` 的 DL / 离屏层缓存命中条件含 `FontEngine::raster_generation()`；`set_text_aa_mode` 与字体注入接口在值变化时自增它，从而让全树缓存下一帧重录。新增「全局影响字形光栅」的设置时，须在 setter 内自增该世代，否则缓存会回放旧光栅。
- **布局变更同步失效 DL**：`Widget::mark_needs_layout()` 一并调用 `invalidate_display_list_up()`，保证重排后的几何 / 内容不被旧 `bounds` 录制的 DL 回放。
- **`layout_parent_` 悬垂安全**：`Node` 析构时将其持有的子控件 `layout_parent_` 置空，使树重建（父容器销毁而子控件经共享所有权存活）时 `mark_needs_layout()` / `invalidate_display_list_up()` 不会解引用已释放的父指针。

### 3.5 事件驱动帧循环运行时选项（非编译开关）

以下为 `WindowOptions` **运行时字段**（非 CMake 开关，随窗口选项传入）：

| 字段 | 类型 | 默认值 | 含义 |
|:---|:---|:---|:---|
| `max_fps` | `int` | `60` | 活跃帧（有脏区 / 动画）帧率上限；`0` = 不限帧率。同步为 `FrameStats` 帧预算 |
| `power_saving` | `bool` | `true` | idle 时阻塞等待事件（省电）；`false` = 忙轮询旧行为，供持续重绘场景 opt-out |
| `renderer` | `RendererPreference` | `Auto` | 上屏后端偏好，见下表 |

**`renderer` 与 `AURORA_BACKEND_D3D11` / `AURORA_BACKEND_GPU_WGPU` 编译开关的关系**（Win32 工厂 `create_window(Win32Options)` 生效；`GpuWgpu` 行同款语义亦适用 X11 工厂 `create_window(X11Options)`，Linux 下 `create_native_window` 对该偏好直接走 X11 工厂；列 = 对应后端「编译进库且设备/adapter 可用」与否）：

| `renderer` \ 编译 | 对应后端 `ON` 且设备可用 | 后端未编译 / 设备（adapter）创建失败 |
|:---|:---|:---|
| `Auto`（默认） | 选 D3D11 GPU 上屏 | 静默回退 Win32/GDI（`AURORA_LOG_INFO` 说明） |
| `Software` | 强制 Win32/GDI | Win32/GDI |
| `GpuD3D11` | 选 D3D11（含 WARP 兜底） | 返回 `renderer-unavailable` 错误（不静默降级，错误归属调用方） |
| `GpuWgpu` | 与 `AURORA_BACKEND_GPU_WGPU` 合取：编译且 adapter 可用时选 `WgpuWin32Surface`（Win32 宿主）/ `WgpuX11Surface`（X11 宿主）/ `WgpuWaylandSurface`（Wayland 宿主；`create_native_window` 运行期按 `WAYLAND_DISPLAY` 会话择路，§3.8）/ `WgpuMacOSSurface`（macOS 宿主）（GPU 栅格） | 未编译 / 无 adapter 时返回 `renderer-unavailable`（不降级；`Auto` 优先序不含 wgpu） |

`AURORA_BACKEND_D3D11=ON` 时 `D3D11Options.vsync`（默认 `true`）控制 `Present(1,0)`（阻塞到 vblank，后端自带帧节拍，帧调度跳过 CPU sleep）或 `Present(0,0)`（交还 CPU 帧预算节流）。

### 3.6 `aurora_api.json` 的生成（三段 merge-only，互不截断）

`aurora_api.json`（API 描述数据，供 Inspector / codegen 消费）由三处独立生成逻辑各写各自段、读现有文件保留其它段，共用 `cmake/aurora_gen_api_json_merge.cmake` 的 merge-only 与损坏拒写口径：

| 生成器 | 源 | 写入段 |
|:---|:---|:---|
| `cmake/aurora_gen_error_codes.cmake`（configure 阶段纯 CMake 脚本） | `codespec/errors.toml` | `error_codes` |
| `gen_api_tools`（`tools/gen/gen_api.cpp`） | 库注册表 | `widgets` / `enums` / `layout_rules` / `state_patterns`，并 merge 现有 `error_codes` + `debug` |
| `cmake/aurora_gen_debug_api.cmake`（configure 阶段纯 CMake 脚本） | `codespec/debug_api.toml` | `debug`（仅声明 `aurora::debug` 公共自由函数） |

```powershell
cmake --preset ninja                                # configure 阶段自动重刷 error_codes / debug 两段（声明源变更时）
cmake --build build --target aurora_api_json        # gen_api_tools 直写 aurora_api.json，并保留既有 error_codes / debug 段
cmake --build build --target gen_debug_api_json     # 兼容空目标（debug 段已在 configure 阶段刷新）
```

新增 / 删除 widget 或类型后，须重新生成 aurora_api.json 以使其与 `register_core_widgets()` 注册表保持一致。

### 3.7 无障碍桥（Win32 UIA / Linux AT-SPI2）：**无独立开关**

无障碍桥**不引入任何 CMake 选项或 feature 宏**（编译期定义按模块头直接 `#include core/platform.h`，无新宏）。门控规则只有两条：

1. **编译门控**：Win32 UIA 桥实现在 `src/aurora/window/detail/win32_ua.{h,cpp}`，随 `AURORA_BACKEND_WIN32`（Windows 默认 ON）编入；`AURORA_BACKEND_D3D11` 复用同一桥，故门控为「平台宏 ∧ 后端宏析取」，与 `src/aurora/window/win32_cursor.h` 同款。Linux AT-SPI2 桥（`src/aurora/window/detail/atspi_{protocol,bridge}.{h,cpp}`）门控为「Linux 平台 ∧（`AURORA_BACKEND_X11` ∨ `AURORA_BACKEND_WAYLAND`）」，两后端共用同一桥。语义树 / 钩子升级（`core/accessibility.h`、`core/a11y_*.h`、`Widget` 虚钩子）**无任何门控**——公共头纯增量，所有构建路径可见。
2. **运行期门控**：`UIAutomationCore.dll` **动态加载**（`LoadLibraryA`），无链接期依赖；缺库或必要导出缺失时整桥降级为 no-op 并 `Diagnostics::warn` 一次。桥本身**惰性构造**——首个平台查询（`WM_GETOBJECT`）到达才构建，无读屏在线时零开销。Linux 侧同样 **`dlopen("libdbus-1.so.3")`** 动态加载（无链接期依赖）：libdbus 缺失、无会话总线、`org.a11y.Bus` 不可达或 `NO_AT_BRIDGE=1` 时整桥降级为不存在；构造时机为首帧语义树根注入（Linux 无查询驱动信号，见 [`06-app-platform/06-lifecycle.md` §6.4](specification/06-app-platform/06-lifecycle.md#64-linux-无障碍桥at-spi2)），总线地址可用 `AT_SPI_BUS_ADDRESS` 显式直给。

### 3.8 wgpu GPU 栅格后端（cargo 源码构建 + Rust 工具链探测）

`AURORA_BACKEND_GPU_WGPU=ON`（默认 `OFF`）启用 `WgpuRhi`（同一套 WGSL 管线覆盖 Vulkan / D3D12 / Metal / GLES）；真窗口帧路径 `WgpuWin32Surface`（Win32 宿主）/ `WgpuX11Surface`（X11 宿主）/ `WgpuWaylandSurface`（Wayland 宿主）/ `WgpuMacOSSurface`（macOS 宿主）与 `create_window(WgpuOptions)` 另与 `AURORA_BACKEND_WIN32` ∨ `AURORA_BACKEND_X11` ∨ `AURORA_BACKEND_WAYLAND` ∨ `AURORA_BACKEND_MACOS` 合取门控（有哪个宿主宏就产出哪个宿主；Linux 两宏并开时 `WgpuOptions` 编译期取 X11，Wayland 宿主经 `WaylandOptions` + `GpuWgpu` 或 `create_native_window` 会话选择直达）。依赖为仓库内置 `third_party/wgpu-native/`（gfx-rs v29 源码，**保持上游原样不修改**），经 cargo 构建为静态库（staticlib）链入——对齐「静态交付、消费者无额外 DLL」。

```powershell
cmake -S . -B build -DAURORA_BACKEND_GPU_WGPU=ON -DAURORA_BACKEND_WIN32=ON
cmake --build build   # 首次连带 cargo build --release wgpu-native（在线拉取 crates.io 依赖）
```

Linux/X11 宿主同口径（WSLg 等带真实显示的环境可跑真机探针）：

```bash
cmake -S . -B build -G Ninja -DAURORA_BACKEND_GPU_WGPU=ON -DAURORA_BACKEND_X11=ON
cmake --build build
```

- **Rust 依赖不入库**：仅 `wgpu-native` 自身源码 + `Cargo.lock`（版本确定）入库，crates.io 依赖首次构建由 cargo 在线拉取进本机缓存，缓存命中后支持断网增量构建；cargo 的 `target/` 构建树不入库（`.gitignore`），静态库产物拷贝至 `build/wgpu-native/` 供 IMPORTED 目标引用。国内网络可在用户 cargo 配置（家目录下 `.cargo` 目录内的 config.toml）配 rsproxy 镜像加速：
  ```toml
  [source.crates-io]
  replace-with = 'rsproxy-sparse'
  [source.rsproxy-sparse]
  registry = "sparse+https://rsproxy.cn/index/"
  ```
- **配置期探测**（任一缺项 `FATAL_ERROR`，不静默回退）：`cargo` / `rustc` 在 `PATH`（缺失提示按平台给出安装命令：Windows winget / Linux rustup）；host 三元组与 C++ 编译器**实际 target 三元组** ABI 一致（Windows 上按 `<CXX> -dumpmachine` 判族，`windows-msvc` 要求 `*-windows-msvc`、`windows-gnu`/MinGW 要求 `*-windows-gnu`；clang++ 在 Windows 上驱动名虽为 GNU 风格，默认 target 仍是 `windows-msvc`，故要求 msvc 工具链、不能只看 CMake 的 `MSVC` 变量；Linux 要求 `*-linux-(gnu|musl)`，否则静态库 ABI 不兼容并给出修复命令）；`libclang` 共享库（wgpu-native 的 `build.rs` 经 bindgen 从 `webgpu.h` 生成 FFI 所必需。定位按「显式传入优先、自动探测兜底」四级：`-DAURORA_LIBCLANG_DIR=<目录>` → 环境变量 `LIBCLANG_PATH` → `PATH` 上的 `clang` 旁目录 → 平台通用默认位（Windows：LLVM 安装器写入的注册表键与 `%ProgramFiles%`；Linux：按 `llvm-*/lib/libclang.so*` 与发行版 `libclang-*.so*` 布局择最高版本）。**CMake 内禁止写死任何本机安装路径**（盘符 / 用户目录一律不得入库——换机即失效且污染他人构建）；显式传入项若不存在即 `FATAL_ERROR`，不静默回退）；`third_party/wgpu-native` 源文件完整。
- **构建接线**：`add_custom_command` 执行 `cargo build --release --target <host 三元组>`（`DEPENDS` `src/*.rs` / `build.rs` / `Cargo.toml` / `Cargo.lock` 做增量），聚合为 `wgpu_native_build` 目标；以 `RUSTUP_TOOLCHAIN=<当前活动工具链完整 id>` 覆盖上游 `rust-toolchain.toml` 的钉版通道（避免 rustup 按宿主启发误装其它 toolchain）。
- **链接面**：`wgpu_native` 静态库 + Rust `windows` crate / libc 族的系统库（Windows：`ws2_32` `userenv` `bcrypt` `advapi32` `oleaut32` `ntdll`；Linux：`dl` `pthread` `m`，Vulkan/Xlib 运行期 dlopen 加载，静态库侧无需 `libx11-dev`——X11 头/库仅 C++ 侧经 `AURORA_BACKEND_X11` 已链接）。`webgpu.h` / `wgpu.h` 仅给库内实现 TU（pimpl 隔离，公共头不外泄三方头）。
- **运行期**：无可用 adapter / 驱动失败 → `WgpuRhi::valid()` false；`create_window(WgpuOptions)` 与 `renderer = GpuWgpu` 强制路由报 `renderer-unavailable`（不降级），`Auto` 偏好优先序不含 wgpu 路径，行为不变。
- **静态分析口径**：CI 的 lint 作业已把本后端纳入分析面（§4.5 的 macro 全集含 `AURORA_BACKEND_GPU_WGPU`）。lint 口径下该宏**只做 configure 期工具链探测**（`cargo` / `rustc` / `libclang`），`lint` 目标不 `DEPENDS` `wgpu_native_build`，故作业以 apt 装 `libclang1-22` + 一步 rustup（镜像预装则跳过）满足探测，不触发真正的 cargo 编译——静态分析面因此覆盖 `#ifdef AURORA_BACKEND_GPU_WGPU` 收口的 RHI 层与 GPU 表面，而无需为门禁付一次 Rust 构建。

---

## 4 `AURORA_ENABLE_*`：插桩 / 分析 / 能力开关

不影响库功能，只改工具链参数，用于开发期质量保障。本组除插桩 / 分析外，亦含构建加速（`LLD` / `CCACHE`）与内部能力（`DEBUG` 等）开关，均按 `AURORA_ENABLE_*` 命名组归类；栅格 SIMD 自开关退役后恒开，不再出现在本组。

| 选项 | 默认值 | 含义 | 注入内容 |
|:---|:---|:---|:---|
| `AURORA_ENABLE_COVERAGE` | `OFF` | 行覆盖率（终端摘要；Clang + POSIX 另产 `coverage.csv` 与 `coverage.html`；按编译器分流） | GCC：`--coverage -O0 -g`（gcov，MinGW 追加 `-Wa,-mbig-obj`，并对 `painter.cpp` 单独提升 `-O1`，见下方约束）；Clang：`-fprofile-instr-generate -fcoverage-mapping -O0 -g`（LLVM 原生 source-based）。均清除默认 `-O3/-Os/-DNDEBUG`、关闭 PCH，提供 `coverage` custom target |
| `AURORA_ENABLE_ASAN` | `OFF` | AddressSanitizer + UndefinedBehaviorSanitizer | 对所有目标注入 `-fsanitize=address,undefined -fno-omit-frame-pointer -g -O0`；仅 GNU/Clang 生效。Clang + Windows 另有 release CRT 切换与运行时 DLL 暂存的前置决策（`cmake/AuroraLLVM.cmake`），见下方约束 |
| `AURORA_ENABLE_PROFILING` | `AUTO` | 渲染性能插桩（作用域计时 + 渲染计数器） | 三态，见 §4.1 |
| `AURORA_ENABLE_TRACING` | `OFF` | Chrome Trace Event 时间线落盘 | 注入 `AURORA_ENABLE_TRACING`（PUBLIC 传播 + 安装导出），**并强制**打开 `AURORA_ENABLE_PROFILING` |
| `AURORA_ENABLE_DEBUG` | `AUTO` | 真实后端 DEBUG 能力（截图、控件树、性能快照、可视化调试叠层、控件拾取） | 三态；注入 `AURORA_ENABLE_DEBUG`（**PUBLIC 传播**，经 `aurora_define_feature` 注册）。PUBLIC 的原因：Widget 类在宏下新增数据成员会改变类 ABI 布局，消费者（demo / tests / 宿主应用）必须与库同值，否则构造与成员偏移错位（ODR / 访问冲突）。**随安装导出**（`AuroraConfig.cmake`）且导出面严格对齐**安装产物的实际取值**：强制 ON、或 `AUTO` + 单配置 `Debug`/`RelWithDebInfo` 时导出；`AUTO` + Release（含空构建类型）与强制 OFF 时不导出（无条件导出会让发布态产物反向失配）。调试 API 与测试注入 API 均在头文件始终声明、`.cpp` 体按宏裁切，消费端调用始终可编译、关闭时返回 disabled。网络可观测性同批接入本宏：事件总线、进程级活动存储与三处 emit 点随宏裁切（关时 `activity_snapshot()` 回 unavailable、`timeline_of()` 回 `nullopt`、`timelines_of()` 回空、`subscribe_events()` 为 no-op），**不涉及任何公共类型的布局**；脱敏 helper 与 `ExportPolicy` 不随宏裁切，Release 的 Inspector 树导出仍受保护（[`06-app-platform/088-net-observe.md`](specification/06-app-platform/088-net-observe.md#8836-网络事件总线与进程级活动存储neteventsink--activityoptions--七枚配置与查询口) §8.8.36、§8.8.38） |
| 测试注入点 | 无开关（并入 `AURORA_ENABLE_DEBUG`） | 库侧测试注入点（进程内 memory 剪贴板后端等，供仓库私有测试设施并行隔离） | 注入 API 声明常驻，实现体按 `AURORA_ENABLE_DEBUG` 单宏裁切，关闭（含 Release 下 DEBUG AUTO 自动关闭）返回 `false` / no-op，平台行为不变；真正的行为开关一直是 `AURORA_ENABLE_DEBUG` |
| SIMD | 无开关（恒开） | 光栅内核 SIMD 双实现（SSE2 基线 + AVX2 运行时分发） | 宏已删；`-ffp-contract=off` 无条件注入；详见 §4.2 |
| `AURORA_ENABLE_CCACHE` | 依赖探测：PATH 上有 `ccache` 且 `--version` 通过、且非 MSVC 时 `ON`，否则 `OFF` | ccache 编译缓存（加速重复编译） | 设置 `CMAKE_C_COMPILER_LAUNCHER` 与 `CMAKE_CXX_COMPILER_LAUNCHER`（`cmake -E env` 前缀注入 ccache 配置环境变量，构建期生效）；支持 winget 安装路径自动检测；详见 §4.3 |
| `AURORA_ENABLE_LLD` | 依赖探测：GNU / Clang 家族且找得到 `ld.lld` 时 `ON`，否则 `OFF` | 链接器选择（lld 加速静态链接） | GNU/Clang 下 `find_program(ld.lld)` + `check_linker_flag` 探测通过则全局注入 `-fuse-ld=lld -B<lld 目录>`；失败静默回退 GNU ld；**不注入 feature 宏** |
| `AURORA_ENABLE_WASM_PTHREADS` | `OFF` | WASM 真并行（`-pthread`）：`__EMSCRIPTEN_PTHREADS__` 与 `AURORA_CAP_THREADS` 同翻 1，`ThreadPool` 从「任务只入队、帧尾 `pump()` 排空」回到普通 worker 池。**代价在宿主页面**：产物要求 SharedArrayBuffer，须跨源隔离（`COOP: same-origin` + `COEP: require-corp`）方可实例化（裸 Node 无此约束），非 Emscripten 开启 FATAL。故默认关闭——无隔离头的站点宁用单线程 deferred 排空也不换回打不开的产物 | 全局追加 `-pthread` 到 `CMAKE_C_FLAGS` / `CMAKE_CXX_FLAGS` / `CMAKE_EXE_LINKER_FLAGS`（**编译 + 链接同参，且须先于 `add_subdirectory(third_party/*)` 的标志快照**——`-pthread` 是整个链接闭包的约束，漏掉 freetype/harfbuzz 的 `.o` 时链接报 `wasm-ld: --shared-memory is disallowed by harfbuzz.cc.o`，实测；故本体位于 `cmake/AuroraEmscripten.cmake` 而非 `AuroraBackends.cmake`）。**不注入 feature 宏**，不出现在 `debug::feature_flags` 镜像，运行期查询用 `ThreadPool::default_pool().is_deferred()` |
| `AURORA_ENABLE_CLANG_TIDY` | 依赖探测：`clang-tidy` + python 解释器 + `tools/check/run_clang_tidy.py` 三者齐备时 `ON`，否则 `OFF` | Clang-Tidy 门禁（`lint` / `lint-fix` 聚合目标） | 需 `clang-tidy` 与 python 在 PATH；未开启时自动打开 `CMAKE_EXPORT_COMPILE_COMMANDS`。经 `tools/check/run_clang_tidy.py` 并行 lint **非 third_party** 翻译单元并按 `(file, line, check)` 去重；详见 §4.5。**CI 的 lint 口径显式打开除 Windows / macOS 特有宏外的全部后端 / 能力开关**（§4.5），只按默认 configure 的构建其宏门控代码在分析面上不是「干净」而是「不存在」，最小后端口径不构成静态分析覆盖 |
| `AURORA_LINT_SHARD` | 空（= 一遍跑全量） | Clang-Tidy 门禁的 TU 分片（非开关、形如 `<i>/<n>` 的字符串缓存变量，与 `AURORA_TEST_SHARDS` 同族）：`lint` / `lint-fix` 只跑已排序 TU 清单的第 i 片（`tus[i::n]`），供 CI 把一遍摊成多个作业并跑 | 校验在 configure 期：格式非法或 `i >= n` 直接 `FATAL_ERROR`；片内选中 0 个 TU 由 runner 以退出码 2 拒跑。只改排布不改覆盖面，也不改「任一片红即整门红」的判据；详见 §4.5「墙钟与分片」 |
| `AURORA_ENABLE_CLANG_FORMAT` | 依赖探测：能解析本仓 `.clang-format` 的可执行（`aurora_find_clang_format`）+ python + `tools/check/run_clang_format.py` 三者齐备时 `ON`，否则 `OFF` | clang-format 门禁（`format` / `format-check` 聚合目标） | 需读得懂本仓 `.clang-format` 的 clang-format（门槛是**较新 patch 构建**而非主版本 ≥ 20，见 §4.7；由 `AURORA_CLANG_FORMAT_CANDIDATES` 试跑探测）与 python 在 PATH。经 `tools/check/run_clang_format.py` 并行处理 **非 third_party** 源文件（配置源为仓库根 `.clang-format`）；`--fix` 即 `format`，默认只读校验即 `format-check`；详见 §4.7 |
| `AURORA_ENABLE_IMAGE_JPEG` | 依赖探测：`third_party/libjpeg-turbo` 源码在库时 `ON`，否则 `OFF` | JPEG 图像解码能力（libjpeg-turbo 源码构建） | 注入 `AURORA_ENABLE_IMAGE_JPEG`（仅库内部，不 PUBLIC 传播）；详见 §4.6 |
| `AURORA_ENABLE_IMAGE_WEBP` | 依赖探测：`third_party/libwebp`（`src/` 与 `sharpyuv/`）在库时 `ON`，否则 `OFF` | WebP 图像解码能力（libwebp 源码构建） | 注入 `AURORA_ENABLE_IMAGE_WEBP`（同上）。**Clang + Windows 额外接线**：libwebp 的 `third_party/libwebp/src/dsp/cpu.h` 按 `_MSC_VER` 判定 SSE2/SSE4.1/AVX2 可用，而 Windows 上的 clang 在 MSVC ABI 下同样定义 `_MSC_VER` 却要求显式目标特性，`*_sse41.c` / `*_avx2.c` 会报 `requires target feature 'ssse3'`；故该形态下给这几枚 dispatch TU 单独补 `-msse4.1` / `-mavx2`（运行期仍由 libwebp 自己的 CPU 探测决定是否调用，不抬高库整体的指令集下限） |
| `AURORA_ENABLE_IMAGE_PNG` | 依赖探测：`third_party/wuffs` 单文件源码在库时 `ON`，否则 `OFF` | PNG/GIF 图像解码能力（wuffs 源码构建） | 注入 `AURORA_ENABLE_IMAGE_PNG`（同上） |
| `AURORA_ENABLE_AUDIO` | `ON` | 内置音频设备后端（`media/audio.h` 的 `AudioContext` 图 API **恒编译**——对齐 RHI 先例：契约常在、能力经 `feature_flags().audio` 运行期查询；本开关只决定是否编入内置设备后端。未启用或设备初始化失败 → `AudioContext` 静默模式：图照常运转、样本消费后丢弃，`device_state()==Silent`，对齐 GPU 通道回退语义）。**特性类默认开**：零构建依赖（Windows 链 `ole32` / Linux `dlopen` / macOS 链系统框架 / wasm 零导出），不需要构建机装任何开发包。后端明细见下四行 | 注入 `AURORA_ENABLE_AUDIO`（PUBLIC 传播，经 `aurora_define_feature` 注册） |
| `AURORA_ENABLE_AUDIO_WASAPI` | `AURORA_ENABLE_AUDIO=ON` 时 Windows `ON`，否则 `OFF` | WASAPI 音频设备后端（shared mode event-driven；`AudioContext` 的 Windows 内置默认设备。**由 `AURORA_ENABLE_AUDIO=ON ^ WIN32` 推导注入，无独立开关**） | 注入 `AURORA_ENABLE_AUDIO_WASAPI`（PUBLIC 传播，经 `aurora_define_feature` 注册；额外链接 `ole32`——COM：MMDevice + IAudioClient，仅 Windows） |
| `AURORA_ENABLE_AUDIO_ALSA` | `AURORA_ENABLE_AUDIO=ON` 时 Linux `ON`，否则 `OFF` | ALSA 音频设备后端（Linux 对位后端：`"default"` 端点 + 简单参数 API，设备线程 avail/writei 驱动，XRUN/挂起自愈、断连退避重开）。**运行时绑定 `dlopen("libasound.so.2")`——零构建期依赖**（不需 libasound dev 包、不链 libasound；库缺失仅运行期 `start` 返回 false → 静默降级）。**由 `AURORA_ENABLE_AUDIO=ON ^ LINUX` 推导注入，无独立开关** | 注入 `AURORA_ENABLE_AUDIO_ALSA`（PUBLIC 传播，经 `aurora_define_feature` 注册；另链 `${CMAKE_DL_LIBS}`——glibc < 2.34 需 `-ldl`，之后为空） |
| `AURORA_ENABLE_AUDIO_COREAUDIO` | `AURORA_ENABLE_AUDIO=ON` 时 Apple `ON`，否则 `OFF` | CoreAudio 音频设备后端（macOS 对位后端：AudioToolbox `AudioQueue` 输出腿 + 同族输入腿采集，`src/aurora/media/audio_coreaudio.cpp`）。渲染端客户端格式恒 48000/2 float32 交错，设备侧差异由队列内建转换吸收（与 ALSA 靠插件层、WASAPI 靠 `AUTOCONVERTPCM` 同一口径）；采集端直取默认输入设备的原生率/声道，**不做输入侧重采样**。默认输出设备变更经属性监听**只置位**、由后端自持控制线程按 200ms 节拍重建队列（回调不在通知线程里做设备级操作），并以 `kAudioQueueProperty_IsRunning` 轮询兜底。**代价如实申报**：队列水位 3 × 20ms ⇒ 端到端约 40–60ms，高于 WASAPI event-driven 的约 20ms；AudioUnit 低延迟路径属独立优化批次。**麦克风纪律（安全边界）**：`start()` 建队列前先用 CoreFoundation 读 main bundle Info.plist 的 `NSMicrophoneUsageDescription`，缺键即拒绝——未声明该键的进程访问麦克风会被系统**直接终止**而非返回错误。**由 `AURORA_ENABLE_AUDIO=ON ^ APPLE` 推导注入，无独立开关** | 注入 `AURORA_ENABLE_AUDIO_COREAUDIO`（PUBLIC 传播，经 `aurora_define_feature` 注册；`feature_flags().enable_audio_coreaudio` 运行期可查）；另 PUBLIC 链接 `-framework AudioToolbox -framework CoreAudio`——两枚属系统 SDK，故不需 ALSA 那套 `dlopen` 逃逸 |
| `AURORA_ENABLE_AUDIO_WEBAUDIO` | `AURORA_ENABLE_AUDIO=ON` 时 Emscripten `ON`，否则 `OFF` | Web Audio 音频设备后端（浏览器对位后端：`AudioContext` + `ScriptProcessorNode` 消费链 + 主线程定间隔**推式环**缓冲，`src/aurora/media/audio_webaudio.cpp`）。与桌面后端的根本差异是**没有设备线程**——JS 侧回调调不进 wasm，故 C++ 每 20ms 把图渲染成帧推入线性内存环、JS 按头尾两个 int32 地址消费；跨边界只传地址，**零链接标志、零导出符号**（`EXPORT_KEEPALIVE` 默认 0 时 JS 调不到 wasm 函数，`embind` 又是 port）。另有自动播放闸门：`start()` 返回 true 只表示「设备在收样」，**不等于出声**，需用户手势后由排空拍限速 `resume()` 开闸；端到端延迟约 60–150ms，欠载补零并计数。采集（`getUserMedia`）首切片**未接线** → `WebAudioCaptureBackend` 恒 disabled 桩。**由 `AURORA_ENABLE_AUDIO=ON ^ EMSCRIPTEN` 推导注入，无独立开关** | 注入 `AURORA_ENABLE_AUDIO_WEBAUDIO`（PUBLIC 传播，经 `aurora_define_feature` 注册；`feature_flags().enable_audio_webaudio` 运行期可查） |
| `AURORA_ENABLE_WEBVIEW` | `ON` | `WebView` 控件（系统原生 Web 嵌入，不引入 CEF 等自绘引擎）。`include/aurora/webview/` 的公共模块（`web_view.h` / `native_view_host.h`）**恒编译**——对齐 `AUDIO` 先例：契约常在、能力经 `feature_flags().webview` / `WebViewCapabilities` 运行期查询；本开关只决定是否编入内置平台引擎后端。未启用 → 控件 `degraded()`、占位降级、能力查询报 `Disabled`。**特性类默认开**：三枚平台引擎都是运行期绑定（WebView2 动态加载 / WebKitGTK `dlopen` / WKWebView 直链系统框架），构建机不需要装任何开发包，探测不到引擎运行时即占位降级。平台引擎明细见下三行 | 注入 `AURORA_ENABLE_WEBVIEW`（**SCOPE PRIVATE，不 PUBLIC 传播**——公共头零宏引用，能力查询走运行期值；经 `aurora_define_feature` 注册；`FeatureFlags` 四字段 `webview` / `webview_webview2` / `webview_webkitgtk` / `webview_wkwebview` 运行期可查） |
| `AURORA_ENABLE_WEBVIEW_WEBVIEW2` | `AURORA_ENABLE_WEBVIEW=ON` 时 Windows `ON`，否则 `OFF` | WebView2 引擎后端（Windows 对位后端：系统 `Microsoft.Web.WebView2` 运行时，**运行时绑定 `LoadLibrary`——零构建期链接依赖**；`WebView2.h` 与运行环境头 vendor 于 `third_party/webview2/`，**不含 loader 二进制**）。缺运行时 → `probe()` 报 `MissingRuntime` → 占位降级。**由 `AURORA_ENABLE_WEBVIEW=ON ^ WIN32` 推导注入，无独立开关** | 注入 `AURORA_ENABLE_WEBVIEW_WEBVIEW2`（**SCOPE PRIVATE**，经 `aurora_define_feature` 注册） |
| `AURORA_ENABLE_WEBVIEW_WEBKITGTK` | `AURORA_ENABLE_WEBVIEW=ON` 时 Linux `ON`，否则 `OFF` | WebKitGTK 引擎后端（Linux 对位后端：系统 **GTK3 + WebKitGTK 4.1**，运行时 `dlopen`——零构建期链接依赖；实现只用 `dlopen` / `dlsym` 取符号，**不含任何 GTK/WebKit 头**）。仅 **X11** 可行（收养外部 X11 句柄 `gdk_x11_window_foreign_new_for_display`）；Wayland 不能把另一客户端 GTK surface 作定位子 surface ⇒ `probe()` 报 `UnsupportedPlatform`。缺运行时 → 报 `MissingRuntime`。**由 `AURORA_ENABLE_WEBVIEW=ON ^ LINUX` 推导注入，无独立开关**（与 WebView2 / WKWebView 两腿同形） | 注入 `AURORA_ENABLE_WEBVIEW_WEBKITGTK`（**SCOPE PRIVATE**，经 `aurora_define_feature` 注册；`feature_flags().webview_webkitgtk` 运行期可查） |
| `AURORA_ENABLE_WEBVIEW_WKWEBVIEW` | `AURORA_ENABLE_WEBVIEW=ON` 时 Apple `ON`，否则 `OFF` | WKWebView 引擎后端（macOS 对位后端：系统 **WebKit 框架直链**——Apple 无「构建机缺 dev 包」问题，取 CoreAudio 直链先例，不做 dlopen 逃逸；运行期仍 `NSClassFromString(@"WKWebView")` 判类一次，缺类报 `MissingRuntime` → 占位降级）。WKWebView 作 `NSWindow.contentView`（flipped）子视图挂入，宿主物理像素矩形按 `backingScaleFactor` 除回 point 下发；快照走 `takeSnapshotWithConfiguration:`（隐藏视图捕获期临时可见并屏外停放，对位 WebView2 腿）。**功能下限 macOS 11**（`pageZoom` / `allowsContentJavaScript` 按 `@available` 守卫，11 以下如实空操作；不取已弃用的 `WKPreferences.javaScriptEnabled`）；js 开关作用于后续导航（挂载序「先设 js 再初始导航」覆盖主路径）。**由 `AURORA_ENABLE_WEBVIEW=ON ^ APPLE` 推导注入，无独立开关** | 注入 `AURORA_ENABLE_WEBVIEW_WKWEBVIEW`（**SCOPE PRIVATE**，经 `aurora_define_feature` 注册；`feature_flags().webview_wkwebview` 运行期可查）；另 PUBLIC 链接 `-framework WebKit`，引擎 TU 标记 OBJCXX（MRC，与 macOS 后端各桥同口径） |
| `AURORA_ENABLE_STORAGE_SQLITE` | 依赖探测：`third_party/sqlite/sqlite3.c` 在库时 `ON`，否则 `OFF` | 存储层 `SqliteBackend` 后端（记录仓储第三后端：真事务 BEGIN IMMEDIATE/COMMIT/ROLLBACK、二进制载荷 BLOB 内联无 sidecar、`contains`/`clear` 单语句化）。存储门面与 Memory/Filesystem 两后端**恒编译**；本开关只决定是否编入 SQLite 后端与 `Storage::create(SqliteOptions)` 重载。sqlite3 以 amalgamation 源码入库 `third_party/sqlite/`（3.53.4，Public Domain），关闭时链接产物完全不含该组件 | 注入 `AURORA_ENABLE_STORAGE_SQLITE`（PUBLIC 传播，经 `aurora_define_feature` 注册；独立静态目标 `aurora_sqlite3` 编入 `sqlite3.c`，定义 `SQLITE_THREADSAFE=1` / `SQLITE_OMIT_LOAD_EXTENSION`，非 Win 另链 `dl`/`pthread`） |


**约束**：

- `AURORA_ENABLE_COVERAGE` 与 `AURORA_ENABLE_ASAN` **互斥**：同时 `ON` 触发 `FATAL_ERROR`（都改写代码生成）。
- **Clang + Windows（非 MinGW）+ ASan 的 CRT 前置决策**：LLVM 的动态 ASan 运行时（`clang_rt.asan_dynamic-*.dll`）按 release CRT 构建，与 CMake Debug 默认的 `/MDd` 调试 CRT 不兼容——进程退出阶段 `ucrtbased`/`MSVCP140D` 的内部释放被 ASan 判定 bad-free 稳定 abort（构建期生成器因此无法运行）。开启 ASan 时，`cmake/AuroraLLVM.cmake` 的前置决策统一切 `MultiThreadedDLL`（含三方 freetype/harfbuzz，避免 `_ITERATOR_DEBUG_LEVEL` 混链 `LNK2038`），并把运行时 DLL 暂存进构建目录（Windows 加载器对 exe 同目录的搜索优先于 PATH，生成器/测试无需手工配置）。Debug 配置的 MSVC 调试 STL 检查由 ASan 顶替。该决策须先于三方 `add_subdirectory`，故位于前置编译器模块而非 `AuroraInstrumentation.cmake`。
- **Clang 下禁止注入 `--coverage`**：clang 的 gcov 兼容运行时（`llvm_gcda_*`）在 Windows 进程退出刷写 `.gcda` 时稳定崩溃（关闭窗口 / 测试退出即 `0xC0000005`）。现已按 `CMAKE_CXX_COMPILER_ID` 自动分流，同一开关对两套工具链透明。
- **MinGW GCC 两项特例**：(1) `-O0 --coverage` 组合会击穿 COFF 目标文件默认段数上限（大 TU 汇编报 "file too big"），故追加 `-Wa,-mbig-obj`；(2) `-O0 --coverage` 下对带 `target("sse4.1")/target("avx2")` 属性的函数（`painter_simd.inl` SIMD 栅格内核）生成崩溃代码（box blur AVX2 路径运行时 `0xC0000005`，`-O3` 与标量路径均正常），故对 `painter.cpp`（该内核唯一 TU）以源文件级 `-O1` 覆盖，gcov 行映射完整、SIMD 实现行不豁免出统计。
- 覆盖率需覆盖测试目标（大量 widget 是 header-only，仅在测试编译单元中被编译，否则覆盖率严重偏低）。
- 插桩构建（`-O0` 全量插桩）退出前写 profile 较慢：关闭窗口后进程可能需数秒至十余秒才退出，属正常现象。
- **`AURORA_ENABLE_WASM_PTHREADS` 的注入位置在 `cmake/AuroraEmscripten.cmake`**（与 `-fexceptions` 同处；ASan 的 CRT 前置决策同属前置编译器模块族 `cmake/AuroraLLVM.cmake`），而非 `AuroraBackends.cmake`：`add_subdirectory(third_party/*)` 建立子目录时对 `CMAKE_C_FLAGS` / `CMAKE_CXX_FLAGS` 取**快照**，而 `AuroraBackends.cmake` 晚于它 include——在那里追加只会让库自身带上 `-pthread`，freetype/harfbuzz 的 `.o` 缺 atomics/bulk-memory 特性，链接期报 `wasm-ld: --shared-memory is disallowed by harfbuzz.cc.o`（实测）。同因，标志也不能只挂在 `aurora` 目标的 `PUBLIC` 选项上。
- **没有 `AURORA_ENABLE_TSAN`**：线程消毒不设项目开关，CI 的竞态定点红线直接以全局编译标志注入——`CMAKE_C_FLAGS` 与 `CMAKE_CXX_FLAGS` 同时给 `-fsanitize=thread -fno-omit-frame-pointer -g`（C 侧不能省，third_party 含未插桩的 C 库会漏报/误报），`CMAKE_C_FLAGS_RELEASE` / `CMAKE_CXX_FLAGS_RELEASE` 给 `-O1 -g -DNDEBUG` 覆盖 Release 缺省的 `-O3`（否则竞态时序被优化改写），两类链接器标志同给 `-fsanitize=thread`，并置 `CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`。不新增开关的理由：TSan 与 ASan / 覆盖率三套运行时互斥，且这套注入参数已在普查与定点门禁中逐字验证；若做成选项，须同步改动选项注册、平台互斥分支与本文档的开关表，并重新证明「开关注入」与「全局注入」等价，收益只是把一条 CI 命令搬进 CMake。逐项参数与判据见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2「线程消毒定点判据」。

- **`AURORA_BUILD_FUZZ` 须配独立 Clang 构建目录**：libFuzzer 只有 Clang 运行时，gcc / MSVC / AppleClang / Emscripten 均不提供；SanitizerCoverage 与 `--coverage` / `-fprofile-instr-generate` 互相干扰，地址消毒的逐目标注入也会重复。故该开关在配置期即拒绝非 `Clang` 编译器与 `AURORA_ENABLE_ASAN` / `AURORA_ENABLE_COVERAGE` 同时为 ON，并要求 `CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`；编译与链接同参注入 `-fsanitize=fuzzer,address,undefined`，`-O1 -g` 覆盖缺省优化。目标只编译被测解析路径所需的少数翻译单元、不链接整库，因此不引入平台后端与第三方解码器。独立目录同时保证主 `compile_commands.json` 零污染。判据与有效性自证见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2。

覆盖率摘要用法（GCC 与 Clang 工具链相同命令）：

```powershell
cmake -S . -B build -DAURORA_ENABLE_COVERAGE=ON
cmake --build build --target coverage -- -j $env:NUMBER_OF_PROCESSORS
```

- GCC：ctest 后经 `tools/coverage/coverage_report.ps1` 聚合 gcov 行覆盖。
- Clang：ctest 在 `LLVM_PROFILE_FILE=<build>/profraw/aurora-%p.profraw`（按 pid 分文件，并行不互覆）环境下运行，再按平台分流：Windows 经 `tools/coverage/coverage_report_llvm.ps1`，macOS / Linux 经 `tools/coverage/coverage_report_llvm.sh`（`llvm-profdata merge` + `llvm-cov report/export/show`；工具按「传入 LLVM bin → PATH → `xcrun -f`」解析，`llvm-cov export` 交 `tools/coverage/llvm_cov_aggregate.py` 产 `coverage.csv` + `coverage.html`，`llvm-cov show -format=html` 尽力产逐行 HTML 到 `coverage-html/`）。

### 4.1 `AURORA_ENABLE_PROFILING`（三态）

本开关**注入 feature 宏**（`AURORA_ENABLE_PROFILING`，PUBLIC 传播），控制 `aurora::perf` 子系统（`Stopwatch` / `Profiler` / `ScopedTimer` / `RenderCounters`）的编译期存在性。

| 取值 | Debug / RelWithDebInfo | Release / MinSizeRel | 说明 |
|:---|:---|:---|:---|
| `AUTO`（默认） | 注入 | 不注入 | 经生成器表达式 `$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:…>` 按配置分流 |
| `ON` | 注入 | 注入 | 全配置强制开启；同时进入 `AURORA_EXPORTED_DEFINES`（安装期导出给消费者） |
| `OFF` | 不注入 | 不注入 | 全配置强制关闭 |

分级语义（宏关闭时全部退化为**零开销**空语句，不产生任何指令）：

| 层级 | 接口 | 宏关闭时行为 |
|:---|:---|:---|
| 帧级 | `PerfLog` / `PerfOverlay` / `FrameStats`（**不受本开关控制**） | 始终可用 |
| 作用域级 | `AURORA_PROFILE_SCOPE(name)` / `AURORA_PROFILE_FUNCTION()` | 展开为 `((void)0)`，`ScopedTimer` 对象不构造 |
| 计数器级 | `AURORA_PROFILE_COUNT(field, n)` / `AURORA_PROFILE_SET(f, v)` | 展开为 `((void)0)`，`RenderCounters::current()` 不调用 |
| 编译期查询 | `constexpr bool aurora::profiling_enabled()` | 返回 `false`（可用于 `if constexpr` 剪裁） |

**下游订阅门面是第三层，且恒开**：`include/aurora/perf/frame_monitor.h` 的多订阅帧回调、命名指标注册与作用域计时入口不读 `AURORA_ENABLE_PROFILING`，在 `AUTO` / `ON` / `OFF` 三态与 Release 下都编译进库并可用。零订阅者时门面在入口即返回：不挂底层帧钩子、不分配、不读时钟、不写产物，底层钩子注册数、堆分配次数、时钟读取次数与产物字节数恒为零；该契约由确定性计数单测与一次真注入变异守护。深度作用域插桩仍由上表的作用域级 / 计数器级编译期归零承担，二者开销边界互不借用。独立 `AURORA_ENABLE_TRACING=ON` 隐含强制打开 `AURORA_ENABLE_PROFILING` 的既有关系不变。

常用组合：

```powershell
# 日常开发（Debug 自动带插桩）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug

# 性能压测：Release 优化级别 + 插桩（计数器 / 作用域计时可读）
cmake -S . -B build-prof -DCMAKE_BUILD_TYPE=Release -DAURORA_ENABLE_PROFILING=ON

# 纯净基线：Release 无插桩（时间类硬门槛以此配置为准）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAURORA_ENABLE_PROFILING=OFF

# 时间线落盘（Chrome about:tracing / Perfetto 可读）
cmake -S . -B build-trace -DCMAKE_BUILD_TYPE=Release -DAURORA_ENABLE_TRACING=ON
```

> **门槛配置约定**：**时间类**硬门槛（帧时间、P99、长任务）在 `Release + PROFILING=OFF` 下测量，避免插桩污染读数；**计数类**硬门槛（`RenderCounters` 各字段、脏区面积比、full-redraw 帧数）在 `Release + PROFILING=ON` 下测量——计数器在宏关闭时恒为 0，无法作为门槛。计数类门槛现由 `tests/unit/utest_scroll.cpp` 的用例 `scroll_regression_counter_gates` 实断言：阈值只登记在 `tools/check/perf_gates.json`（G-5 至 G-8），用例按 `id` 读取，`PROFILING=ON` 时逐项对照、否则注册 skip 桩。
> 两者互不冲突：计数是确定性的（与机器无关），可作为 CI 回归锚点；时间是环境相关的，只做趋势对比。测量配方见 [`GUIDELINE.md`](GUIDELINE.md#14-渲染性能测量确定性基准) §14。

### 4.2 SIMD（恒开，无开关）

| 项 | 值 |
|:---|:---|
| 开关 | 无——标量参考 + SSE2/AVX2 快路径恒编入，运行期 CPUID 分发；无 CMake option、无 feature 宏 |
| 编译期行为 | `painter_simd.inl` 中的 SSE2（x86-64 基线恒可用）+ AVX2（运行时 CPUID 分发）快路径与标量黄金路径一并编译；`-ffp-contract=off` 无条件注入（库侧与 runner 侧同口径） |
| 运行时分发 | `detect_simd_level()` 懒初始化 `g_simd_level`；SSE2 恒可用，AVX2 仅在 CPU 支持时启用，未支持则回退 SSE2 / 标量尾补。非 x86 架构按架构门在用例体内 `AURORA_TEST_SKIP`，套件仍注册 |
| 确定性约束 | SIMD 路径必须与标量黄金路径**逐位一致**（`-ffp-contract=off` 禁 FMA + 同序浮点运算 + `cvtt` 整型截断）；CI 由 `utest_simd_parity` 逐位比对，一票否决。实物是 `tests/unit/utest_simd_parity.cpp`（五组三元组逐字节比对）；「声明现役即须真实注册」由 `check_declared_gates` 核对清单与 CTest 注册集合，判据见 [`ARCHITECTURE.md` §14.6](ARCHITECTURE.md#146-按改动类型的门禁矩阵) 与 [`specification/08-tooling.md` §7.4.3](specification/08-tooling.md#743-现役门禁声明的注册核对check_declared_gates) |
| 迁移 | 原 `-DAURORA_ENABLE_SIMD=OFF` 不再关闭任何能力（仅留下未使用的缓存变量）；关闭档语义输出与默认构建逐位相同 |

SIMD 是**纯内部优化**：消费者代码与 ABI 均不感知，不引入新的公共 API；相关函数位于 `aurora::detail`（`include/aurora/render/detail/painter_simd.h`），不计入 `aurora_api.json`。

### 4.3 `AURORA_ENABLE_CCACHE`

| 项 | 值 |
|:---|:---|
| 默认值 | `ON` |
| feature 宏 | 不注入，仅设置编译器启动器 |
| 缓存策略 | 压缩（level 6）、缓存大小上限默认 10G、`SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime`、`BASEDIR=<源码根>` + `NOHASHDIR`（多构建目录共享缓存）。以上默认由框架经 env 注入（保 PCH 可缓存）；用户侧暴露 `AURORA_CCACHE_MAX_SIZE`（容量）与 `AURORA_CCACHE_ARGS`（其余选项）两个变量 |

- **安装方式**：Aurora 作为三方库**不主动安装 ccache**，仅在 `PATH` 中查找；未找到则提示用户自行安装（见 configure 日志），缓存关闭不影响构建正确性。不支持扫描 winget 等安装目录的自动检测。
- **配置注入机制**：CMake 的 `set(ENV{...})` 只在 configure 期生效、不随构建期子进程传递，因此全部 ccache 配置经编译器启动器注入——`CMAKE_{C,CXX}_COMPILER_LAUNCHER = cmake -E env <CCACHE_*>… ccache [<用户选项>]`，在每个编译边构建期展开，精确作用于本项目、不污染全局环境，对 Ninja / Make / Visual Studio 生成器与 GCC/Clang/MSVC 一律适用。
- **SLOPPINESS 各项**：`pch_defines` + `time_macros` 为 PCH 场景必需（缺省时命令行带 `-include cmake_pch.hxx` 的消费者 TU 直接被判 Uncacheable）；`include_file_mtime` / `include_file_ctime` 让头文件时间戳变化而内容不变时仍命中（preprocessor 模式按内容摘要，安全）。
- **容量上限 `AURORA_CCACHE_MAX_SIZE`**：字符串，默认 `10G`，经启动器环境注入为 `CCACHE_MAXSIZE`。容量必须单列变量而不是走 `AURORA_CCACHE_ARGS`：`--max-size` 是 ccache 的「特殊选项」，作为编译器之前的第一个参数出现时只改容量、不执行编译，嵌进启动器会让每条编译边都不产出目标文件（CI 实测：Build 步立即失败）。
- **其余选项 `AURORA_CCACHE_ARGS`**：字符串，configure 期追加 ccache 命令行选项，**嵌在框架默认 `CCACHE_*` 环境之后**，例如 `-DAURORA_CCACHE_ARGS="--max-files=1000000"`。ccache CLI 选项优先级高于同名 `CCACHE_*` 环境变量（CLI > env > config > builtin），故用户覆盖直观可控；框架默认（PCH 必需的 `SLOPPINESS` 等）在用户未覆盖时仍逐字生效，开箱即 PCH 可缓存。此变量只接受能与编译器命令共存的选项。**缓存目录不是 CLI 选项**：ccache 4.x 已无 `--cache-dir`（旧文档示例作废），改用环境变量 `CCACHE_DIR=/path/to/ccache`（构建时导出即可；启动器用 `cmake -E env` 只覆写列出的 `CCACHE_*`，其余环境变量原样继承），或经 `--set-config=cache_dir=/path/to/ccache` 写入配置（同样持久化，注意与 `ccache.conf` 的交互）。
  注：CLI 选项会写入用户缓存的 `ccache.conf` 并**持久生效**；若覆盖了 `SLOPPINESS` 等导致 PCH 失配，移除 `AURORA_CCACHE_ARGS` 重 configure 后框架默认会重新注入，但 `ccache.conf` 里的残留需手动清（或清缓存目录）。
- **完全接管**：若需绕过框架默认，用 `-DAURORA_ENABLE_CCACHE=OFF` 关闭后自行在构建环境配置 ccache（也可在 `AURORA_CCACHE_ARGS` 中覆盖全部相关项）。
- **MSVC 豁免**：当检测到的编译器为 MSVC（`cl`）时，即便 `AURORA_ENABLE_CCACHE=ON`，ccache 也会整体被禁用（见 `cmake/AuroraCcache.cmake`）：ccache 对 MSVC 的 `/Yu + /FI + /Fp` PCH 旗标组合支持不完整，改写强制包含会丢失 PCH 边界匹配导致 C1010；且 VS 多配置生成器本就不实现 `<LANG>_COMPILER_LAUNCHER`。MSVC 的缓存路径是 sccache（同样不缓存 PCH 边，故两条 MSVC 腿在 CI 上关 PCH），由工作流直接注入启动器，不经过本开关。AUNCHER`（Ninja + cl 同样命中）。MSVC 下靠 PCH 提速（MSVC 上 PCH 为正收益），不接入 ccache。
- **CI 按腿封顶**：插桩腿（asan / asan-graphics / tsan / coverage）在 Configure 串里带 `-DAURORA_CCACHE_MAX_SIZE=1.5G`。这些腿的插桩对象复用率最低，却曾以单份 6.70 GB 吃穿仓库 10 GB 配额，把 `ccache-backends-macos-appkit-glfw` 挤出 LRU——墙钟最长的腿因此每跑必冷（同一条腿两次 push 实测 24.4 ↔ 48.0 min 的差异就是缓存驻留与否，不是编译变慢）。其余腿维持 10 G 默认。三方库 TU 无需单独缓存：启动器在 `add_subdirectory(third_party)` 之前就已设到目录作用域。
- **CI 侧真正的上限来自缓存动作**：`hendrikmuhs/ccache-action` 的 `max-size` 默认 500M，它写进 runner 的 `ccache.conf`，实测会盖过上面的 `CCACHE_MAXSIZE` 环境注入——macOS 腿内容需要 1.2 GB，被压在 0.5 GB 上反复清理（`Cache size 1.3 / 0.5 GB`，413 命中 / 720 miss）。故 `ci-matrix.yml` 显式给 `max-size`：普通腿 2G、插桩腿 1.5G、`macos (clang, unified)` 作业 4G（拆出的 macos asan / coverage / tsan 三腿各自 1.5G）（各阶段 configure 同步 `-DAURORA_CCACHE_MAX_SIZE=4G`，避免共享目录上限不一致）。
- **收尾同步裁剪**：上限只约束编译期写入。ccache 的自动清理是异步、且逐次限时的，恢复进来的大缓存在一次构建内收不到上限（实测 asan 腿 5.9 GB / 0.5 GB 限、388 次 cleanup 后仍超十倍），而保存进仓库配额的是收尾这一刻的体积。故四条插桩腿在 Build 后各加一步 `ccache --max-size=1.5G && ccache --cleanup`，把保存体积真正压到预算内。

```powershell
cmake -S . -B build -DAURORA_ENABLE_CCACHE=OFF                                  # 禁用
cmake -S . -B build -DAURORA_CCACHE_MAX_SIZE=20G                                # 改容量（保留默认 SLOPPINESS 等）
cmake -S . -B build -DAURORA_CCACHE_MAX_SIZE=20G -DAURORA_CCACHE_ARGS="--max-files=1000000"  # 容量 + 叠加多项选项
CCACHE_DIR=/path/to/ccache cmake --build build                                     # 换缓存目录：ccache 4.x 用环境变量 CCACHE_DIR（无 --cache-dir CLI）
cmake -S . -B build -DAURORA_CCACHE_ARGS="--compression-level=9"               # 改压缩级别（覆盖默认 6）
```

### 4.4 `AURORA_ENABLE_LLD`

| 项 | 值 |
|:---|:---|
| 默认值 | `ON` |
| feature 宏 | 不注入，仅影响链接器选择 |
| 编译期行为 | `find_program(ld.lld)` + `check_linker_flag` 探测通过则全局切换至 lld；找不到或检查失败静默回退 GNU ld |
| 自定义 | 非 PATH 安装的 LLVM 可用 `-DAURORA_LLD_DIR=<LLVM bin>` 提示位置 |

```powershell
cmake -S . -B build -DAURORA_ENABLE_LLD=OFF                                     # 回退 GNU ld
cmake -S . -B build -DAURORA_LLD_DIR="<LLVM 安装根>/bin"                        # 显式指定
```

### 4.5 `AURORA_ENABLE_CLANG_TIDY`

| 项 | 值 |
|:---|:---|
| 默认值 | `ON`（找不到 `clang-tidy` 或 python 时自动降级：仅告警，不定义目标） |
| 提供目标 | `lint`（存在 warning 及以上即退出码 1）、`lint-fix`（就地应用 fix-it，**不因告警失败**） |
| 配置来源 | 仓库根 `.clang-tidy`（`Checks` / `CheckOptions` / `HeaderFilterRegex`） |
| 扫描范围 | `compile_commands.json` 中全部**非 `third_party/`** 翻译单元，另有具名排除（见下「排除名单」） |
| 去重 | 按 `(file, line, check)` 去重——头文件诊断会在每个包含它的 TU 中重复上报，原始条数不可直接用作门禁计数 |
| 结构化清单 | `lint` / `lint-fix` 始终把完整清单写到该构建目录的 `lint-findings.json`（`shard` / `tu_count` / `tu_total` / `unique_findings` / `broken_tus` / `crashed_tus` / `missing_tus` / `by_check` / `by_file` / `findings`）：门禁 stdout 只印 top-N 文件表，尾数不在其中，判因与存量清点必须以这份 JSON 为准。`findings` 每条为 `[文件, 行, check, severity, 消息, 首发 TU]`——头文件告警按 `(file, line, check)` 去重后只剩一条，「谁把它拉进分析的」这个判因起点靠第 6 位留下（`clang-analyzer` 一类只在某条具体调用路径上才命中的检查尤其需要）；解析按 sorted 清单顺序走、与并发完成顺序无关，故「首发」跨轮次确定可比 |
| 分片 | `AURORA_LINT_SHARD=<i>/<n>`（默认空 = 一遍跑全量）：把已排序的 TU 清单切成 n 份、本目录只跑第 i 份，供 CI 矩阵并跑多个作业。只改排布、不减覆盖面，也**不改判据**（任一片红即整门红）。详见下「墙钟与分片」 |
| 依赖 | `clang-tidy`（PATH）+ python（PATH）+ `CMAKE_EXPORT_COMPILE_COMMANDS`（未开启时本模块自动打开） |
| 生成物先决 | 聚合目标 `lint-prereq` 收全部「lint 直读源文件所依赖的构建期产物」：`wayland-gen`（存在时）+ 全部构建期词表生成目标（`cmake/AuroraI18n.cmake` 经全局属性 `AURORA_I18N_LINT_PREREQ_TARGETS` 登记，demos 关闭时该段清单为空）。`lint` / `lint-fix` 在 configure 期依赖它，不经编译链的 lint 腿（CI 增量作业直接调 `run_clang_tidy.py`）显式 `cmake --build <dir> --target lint-prereq` |

为何不用 `CMAKE_CXX_CLANG_TIDY` 随构建执行：该变量必须在目标定义**之前**设置才生效，与本项目「模块在最后 include」的编排冲突；且会让每次编译额外跑一遍 clang-tidy，日常开发构建被拖慢一个数量级。

生成物先决是同一层道理的下一环：`lint` 不经编译链，直接对源文件跑分析，故凡 `#include` 构建期生成头的翻译单元（wayland 协议头、i18n 词表生成头即两例）在「只配不编」的构建目录里会先撞上一条 `clang-diagnostic-error`，其余真实检查全被这条编译错误吞掉——门禁报出来的是一堆「文件找不到」而不是代码问题。先决清单因此收敛成一枚 `lint-prereq` 聚合目标，口径只在一处定义：本机 `--target lint` 由依赖自动带上，CI 各 lint 腿（含不经 `lint` 目标的增量腿）显式跑它一次，新增生成物不必回头改工作流。

```powershell
cmake --build build --target lint        # 全量 lint，有告警则失败；同时写出 build/lint-findings.json
cmake --build build --target lint-fix    # 就地应用 fix-it，随后必须人工审阅 diff
python tools/check/run_clang_tidy.py --build-dir build --json-out findings.json  # 结构化清单
python tools/check/run_clang_tidy.py --build-dir build --include 'src/'          # 只 lint 库代码
python tools/check/run_clang_tidy.py --build-dir build --shard 0/6 --print-tus   # 看第 0 片跑哪些 TU（不跑 tidy）
python tools/check/run_clang_tidy.py --self-test                                 # 记账判据自检（不跑 tidy、不需构建目录）
cmake -S . -B build-shard0 -DAURORA_LINT_SHARD=0/6 ...                           # 本目录的 lint 目标只跑第 0 片
python tools/check/select_lint_tus.py --build-dir build --git-diff HEAD~1        # 按改动挑 TU（见下节）
python tools/check/run_clang_tidy.py --build-dir build --tu-list build/lint-selection/tus_0.txt \
       --deps build/lint-selection/deps.json --cache-dir .tidy-cache              # 只跑挑出来的那批 + 结果缓存
```

**墙钟与分片（`--shard=i/n`）**：门禁的墙钟 = TU 数 × 单 TU 分析成本 ÷ 并行度，而 CI runner 只有 4 vCPU，并行度已经开满核数——native 一遍约 500+ TU 实测 `elapsed 5172s`（86 分钟，run 35844126045 的 86.9 分钟连 DEBUG=ON 那遍都没跑到），多道 pass 串在一个作业里就是数小时量级。剩下的唯一变量是**把 TU 摊到多个作业**：`-DAURORA_LINT_SHARD=i/n` 让本目录的 `lint` 目标只跑第 i 片，主遍因此按 shard(6) = 6 个作业并跑，每片约 83 TU ≈ 15 分钟（按 4 片时代实测折算），而**主遍总核时分毫未变**。三份编译库不再是三份全量：主遍只留把 DEBUG 钉 ON 的那一份（`AURORA_ENABLE_SIMD` / `AURORA_ENABLE_TEST_HOOKS` 两枚开关已退役，不再有对应极性），另一份极性由 `lint-polarity` 按宏 token 定向选集补扫（见下「反极性覆盖」），native 全量分片作业由 12 个降到 6 个，另加两个辅助定向单 job（`lint-polarity` 一遍 + `lint-aux` 一遍）。
三点约束：① 切分只在 `load_tus()` 的 `sorted()` 结果上做 `tus[i::n]`，清单顺序唯一确定「谁归哪片」，同一份编译库重复取片稳定，且相邻同目录（往往同样重）的 TU 被摊到不同片上；② 分片**不减覆盖面也不改判据**——任一片红即整门红，缺片等于缺覆盖面，故格式非法 / 索引越界在 configure 期 `FATAL_ERROR`，片内选中 0 个 TU 在 runner 期以退出码 2 拒跑，两层都不许「跑到了但没活儿」被读成「跑过且干净」；③ 每片 JSON 自带 `shard` 与 `tu_total`（切分前的全量条数）自述「本片是全量的哪一份」，`--print-tus` 则只打印本片清单便退出，用来离线核验互斥性与并集完整性（本机实测：Windows LLVM 编译库 817 TU → 6 片分别 137 / 136×5，两两不相交、并集恰等于全量）。

**进度可观测**：runner 启动时先印本片覆盖面分解（总数 / 待分析 / 缓存复放），此后每完成一个 TU 印一行 `[lint] <已处理>/<总数> processed, <未处理> pending | <耗时>s | exit <码> | <文件>`，按真实完成顺序输出，故能从日志直接看出还剩几个、哪个 TU 拖慢了整片。分母含缓存复放的 TU，否则「已处理 + 未处理」会随命中数漂移。`lint` / `lint-fix` 目标用 `USES_TERMINAL` 把命令放进 Ninja 的 console pool、Python 另加 `-u`，绕开「自定义命令 stdout 缓冲到结束才吐」——lint 动辄几十分钟，作业一旦被超时取消，缓冲里的进度会整段丢失，日志只剩一行目标描述；现在即使被取消也能看到停在哪个 TU。

**每个 TU 的结论按退出码对账（`crashed` 与 `broken` 分开记账）**：干净 TU 在 `--quiet` 下输出为空、退出码 0，故「输出非空」不能当作「分析跑过」的凭据；进程被 OOM killer 杀掉、`abort`、栈溢出时同样一行诊断都不产出，唯一可用的判据是**子进程退出码**。runner 因此把退出码原样带回、归一成六格（`ok` / `broken` / `crashed` / `timeout` / `error` / `missing`）：`.clang-tidy` 的 `WarningsAsErrors` 为空，有告警不改变退出码，故「退出码 ≠ 0 且没有前端诊断」只可能是「这次分析没给出结论」——记为 `crashed`（附带十六进制退出码 / 信号编号 / `LLVM ERROR:` 原文），与编译失败（`broken`）分开列在汇总里，两者都让整遍红灯并写成 `crashed_tus` / `broken_tus` 两栏；此外每个选中的 TU 必须产出一条完成记录，worker 抛异常或结果缺项记为 `missing`（`missing_tus`），绝不按空输出归成 `ok`。收尾再打一行 `[lint] completeness: <总数> selected | <分析> + <复放> | ok … | broken … | crashed … | timed out … | spawn-failed … | missing … | unaccounted 0`：六格相加必须等于总数，缺一格即「没跑到」，与「跑过且干净」在日志里长得不一样。

这条对账直接决定并行跑法能不能信：`--jobs` 越高，内存峰值越容易被系统回收——小 TU 先跑完报了告警，大 TU 被杀，整遍就只剩前者的诊断（本机曾实测同一份 5 TU 清单三次分别得 3 / 3 / 12 条、且 3.3 s 就收工）。判据的注入式自检是 `python tools/check/run_clang_tidy.py --self-test`（各形态的 `(输出, 退出码)` 直喂归一函数，含结果缺失哨兵，CTest 用例名 `check_lint_runner_accounting`），它不跑 tidy、不需要构建目录。

**缓存只收「有结论」的结果**：条目携带 `verdict` 字段且只有 `ok` 才被复放，`CACHE_SCHEMA` 参与指纹（格式一变老条目自然落空）。这条是上一条的影子：一次被杀留下的空结果若进了缓存，就会在同一份指纹下被永久复放——本机实测过三阶段复现（`stored 1` → `replayed 1` → 真会报诊断的同指纹 TU 仍 `replayed 1`、根本没分析）。CI 的 `.tidy-cache` 走 `actions/cache` 跨 run 恢复，缓存一旦被污染，假绿会跟着缓存走。

**按改动选集（`tools/check/select_lint_tus.py`）**：分片解决的是「一遍太慢」， 选集解决的是「这一遍里的大多数 TU 与本次改动无关」。输入一份改动清单（`--changed <文件>` 或直接 `--git-diff <ref>`），输出 `selection.json` / `deps.json` / `tus_<i>.txt`，再交给 runner 的 `--tu-list` 消费。判据不变（仍是 0 finding 才过），变的只是「这一轮把判据施加在哪些 TU 上」—— 可行性来自一条事实：clang-tidy 的诊断只可能来自 TU 自身与它读到的头文件，没被挑中的 TU 本轮 不可能因本次改动而产生新告警。

判定依据是**编译库自身的 include 闭包**（对每条编译命令跑一次 `-MM`），不是构建图：

> `ninja -t deps` 只认**已经构建过**的目标，而 demos 是 `EXCLUDE_FROM_ALL`——它们不在构建图里， 却实实在在在编译库里、也实实在在会因为改一个公共头而产生新告警。本机实测：`keycode.h` 的 一条 `readability-string-compare` 正是从应用级 demo（已退役的 `demo_google_play.cpp`）这个 TU 报出来的，按构建图选集会正好漏掉它。

三条「宁可多选、不可漏选」的兜底：① 取依赖失败（超时 / 编译器缺失 / 不支持 `-MM`）的 TU 一律 入选；② 改动里出现**已不存在**的文件（删头，删后闭包算不出来）→ 退化为全量；③ 改动命中 「全局配置」（`.clang-tidy`、`compile_flags.txt`、CMake 模块、本脚本与 runner 自身）→ 退化为 全量，因为这类文件改的是**分析口径本身**，选任何子集都是错的。 反向守卫是脚本唯一会以退出码 2 失败的情形：**改动里存在本编译库认得的 C/C++ 文件，却一个 TU 都没选中**——逻辑上不可能，一旦发生说明选集链路坏了，不能让它以「0 待跑」的形态流进 CI。 本机实测口径：556 TU 的编译库做一轮依赖探测 ~22 秒（8 并行）；该批改动（10 个 C/C++ 文件） 选中 184 个 TU（33%）。

**结果缓存（`--cache-dir` + `--deps`）**：指纹 = clang-tidy 版本 + 编译器版本 + `.clang-tidy` 内容 + 该 TU 的编译 argv + TU 自身内容 + 依赖逐文件内容；命中即**复放上一次的原始输出**，不是 「记为通过」。两条硬边界：① 编译失败 / 超时的 TU **绝不入缓存**——这类 TU 一条 `[check]` 诊断 都不产出，把这种「0 告警」写进缓存等于把一次偶发塌方固化成永久绿灯；② `--deps` 里没有的 TU 不缓存，否则指纹退化成「只看自身内容」，改了它包含的头却命中旧结果，那是本缓存唯一能造出的 假绿。本机实测：10 个 demo TU 冷跑 92 秒 → 热跑 0.38 秒，两轮 `findings` 逐条相等。

**CI 的全量 / 增量分界**：lint 全量矩阵（主遍 `lint` 6 片 + `lint-polarity` 1 job + `lint-aux` 的 wasm 全量 1 job + `lint-windows` 1 job + `macos-lint` 矩阵作业的 debug-off / debug-on 两遍，共 11 个覆盖面）由 full 车道承载：`ci-full.yml` 的 PR（任意目标分支）、master(+main) 推送与手动触发，以及 `ci-weekly.yml` 的每周定时（cron `0 18 * * 5` UTC，即北京时间周六 02:00；枚举 master + 最近 ≤5 个 `dev-*` 分支）统一调用 `ci-matrix.yml` 的 `mode: full`。**非 master 分支推送只触发快车道 `ci-fast.yml`**，lint 改由 `fast-tidy` 单 job 覆盖——单 job 内顺序跑 native(DEBUG OFF/ON) 与 wasm 三套编译库上「本次改动**本身即 TU**」的那批（`--changed-only`，**不展开 include 闭包**），把分支 push 的 lint 开销从全量 lint 作业集合压到 1 个；闭包级覆盖只属于全量口径（PR / master 推送 / 周遍），故「改一个公共头」这类分支推送在增量口径下即空闲（留 `idle` 记录），由 full 全量遍兜底。`fast-tidy` 与全量矩阵走同一套 `run_clang_tidy.py`，有告警即非零退出，零漏红；子集为空（而非全集）时写一份 `idle: true` 的 JSON 留痕——「没活儿」与「跑过且干净」在日志里长得一模一样，故空片必须留痕。取不到基线（浅克隆、首推 / 强推）时回落「相对 origin/master 的净改动」仍为有界子集，**绝不退化成空集**。旧 push/PR 查重 `gate` 作业已删除：open PR 分支推送仍并行跑快车道（唯一查重是 `fast-macos` 在同 SHA 已有 open PR 时跳过，API 失败 fail-open），由 PR 腿的 11 覆盖面全量矩阵兜底；`ci-weekly.yml` 多分支调用的工件与 tidy 缓存追加分支 suffix 隔离。

**排除名单（脚本的 `DEFAULT_EXCLUDE`）**：`third_party/` 与两份具名排除——① `tests/support/fake_gl.h`（GL 驱动桩：56 条告警里 48 条 `readability-named-parameter`、5 条指针算术。桩不读参数、签名须逐字对齐 `GLFn` 函数表，「按本仓规范改名」即失真）；② **构建目录里的生成物** `GENERATED_EXCLUDE`（`(^|/)[^/]*-gen/`，典型是 `wayland-scanner` 在 configure 期编出的 `<build>/wayland-gen/*-protocol.c`）：这些 `.c` 属于生成物、不受本仓风格约束，且缺生成头会让整片 TU 编译失败（`broken_tus`）。⚠️ 刻意**不**用裸 `gen/`：源码树里 `tools/gen/` 是本仓 API / 错误码生成器的正式目录，全局匹配会把第一方代码静默踢出覆盖面；构建目录专属的 `<build>/gen/` 由 `default_exclude(build_dir)` 在锚定到本轮构建目录之后再补上。逐文件 / 逐形态点名而非目录通配：新增排除必须显式登记，杜绝整目录被静默放行。判据是「哪种手段留下的盲点小」，不是「看着像不像三方代码」——整文件排除会让该文件此后的手写代码一并脱离检查，故仅当告警类别没有更窄的豁免手段时才用它。反例已量过：`src/aurora/render/gpu/gl_core.h`（49 条）与 `src/aurora/window/detail/atspi_protocol.h`（74 条）曾进同一候选名单，但它们的告警几乎全是 `readability-identifier-naming`，而该检查有**按类别**的 `*IgnoredRegexp`（clang-tidy 22 实测：与 `EnumConstantCase` 同配时，命中正则的枚举常量不再上报，未命中的照常上报），所以这两份留在覆盖面内、由命名豁免处置。两种取舍都能复证：把 `HeaderFilterRegex` 换成分隔符无关的配置、只跑包含这三份头的 TU，桩一条也不上报（被排除），另两份分别报回 74 / 49 条（在覆盖面内）。

**点名豁免（脚本的 `LINT_EXEMPT_SOURCES`）**：与上面「排除」同一纪律（逐文件点名、必须留痕），但理由不同——这些 TU 的输入是**构建期生成物**，而生成那枚产物的代价等同整编一遍 aurora。当前仅一条：`tests/integration/itest_codegen_matrix.cpp` 直接 include `gen_codegen_matrix` 产出的 `codegen_matrix.inc`，而该生成器链接库本体（取 `aurora::serialization::to_code`），lint 腿「只配不编」拿不到产物。两条替代路都不通：不生成产物时该 TU 只剩一条 `clang-diagnostic-error`，且**编译未过的 TU 会把 `tests/framework` 头里的检查结果一并吐出来**（实测 6 条噪音盖住真实信号）；把生成器挂进 `lint-prereq` 则要求 lint 腿整编一遍 aurora——正是本节末条明确排除的成本。该 TU 的价值（生成物逐格可编译）由每个真正编译 runner 的作业承担：所有核心 / 后端 / 打包作业都在编它，lint 侧不重复付这份成本。

**覆盖面自述（`generated_skipped` / `exempt_skipped` / `enabled_options`）**：排除必须留痕，否则「生成物被排除」与「本就没生成」在日志里长得一样。`run_clang_tidy.py` 的汇总 JSON 因此另带三个字段：`generated_skipped`（编译库里被「构建目录生成物」排除命中的 TU 条数）、`exempt_skipped`（被点名豁免剔除的条数，选集脚本与 runner 打印同一口径）与 `enabled_options`（从编译库 argv 的 `-D` 反推出本遍显式打开的 `AURORA_{BACKEND,ENABLE,BUILD}_*` 开关）。后者是「跑到了但体内无代码」这一塌陷（宏默认 OFF → 函数体为空 → `unique_findings = 0` 被读成「查过了」）的直接对策：扩面作业 configure 时漏写一个 `-D`，覆盖面就会悄悄缩水而日志看不出来，`enabled_options` 把覆盖面写进产物，便于与本节口径逐项比对。

**NOLINT 纪律**：凡用 `NOLINT` / `NOLINTNEXTLINE` 抑制告警，须遵守 [`CODING_STANDARDS.md` §5.2](CODING_STANDARDS.md#52-nolint-抑制规则)——写明具体检查名（禁止裸 `NOLINT` 的新增使用），并紧邻注释说明「为何不能按建议修复」。抑制只在物理行上生效，排错位即静默失效，故该纪律由 CTest 用例 `check_nolint_layout` 常驻把关（clang-tidy 自身查不出这一类）。

**排除项的取舍判据 = 实测规模**：`Checks` 里每一条 `-check-name,` 之前都写了它的实测条数与结论，量法见下面的「如何量一个当前被排除的检查」。已开启 / 保持关闭不由口味决定：`bugprone-exception-escape` 曾因「逐点噪声过大」整体排除，残留仅 22 条后**改为开启**并逐点处置；`cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 同法量得残留 2050 条且与本库两处刻意设计冲突，**保持关闭**。

**如何量一个当前被排除的检查**：`run_clang_tidy.py --config <去掉该排除项的配置> --include <范围> --json-out <结果>`，读 JSON 的 `by_check`。三点须知（脚本 docstring 同步记有一份）：① `--config` 是**整体替换**而非叠加，临时配置须把 `Checks` 全串抄过来再删那一行排除项，否则等于只跑一条检查、数出来的规模毫无意义；② 结果里的条数是**净新增**——代码里已写的豁免会被静默消费，所以「开启的总代价 = 净新增 + 既有豁免数」，只看净新增会低估；③ 量之前先确认豁免排版有效（`check_nolint_layout` 绿），否则失效豁免既不消费告警、也不出现在任何计数里，会把「已有人判过因」的代码读成「无人管过的存量」。

**门禁覆盖范围 = 该 build 目录的编译库**：`lint` 扫的是 `--build-dir` 下 `compile_commands.json` 里的 TU，因此只覆盖**该次 configure 实际定义的翻译单元**。浏览器专属件（`EMSCRIPTEN` 门后的 `wasm_*` 实现与 `aurora_verify_wasm_*` 探针）由 `lint-aux`（wasm 全量定向 job）在其 wasm 编译库上补；按平台条件定义的真机探针与 `#ifdef _WIN32` / `__APPLE__` 分支分别由 `lint-windows` 与 `macos-lint` 作业（矩阵两遍）在各自的编译库上补（主 Linux 遍开不了这两组平台特有的编译选项）。**扩面后主 Linux 遍打开除 Windows / macOS 特有宏之外的全部后端与能力开关**：`-DAURORA_BACKEND_X11=ON -DAURORA_BACKEND_WAYLAND=ON -DAURORA_BACKEND_GLFW=ON -DAURORA_BACKEND_GPU_WGPU=ON -DAURORA_ENABLE_AUDIO=ON -DAURORA_ENABLE_STORAGE_SQLITE=ON -DAURORA_ENABLE_IMAGE_JPEG=ON -DAURORA_ENABLE_IMAGE_WEBP=ON -DAURORA_ENABLE_IMAGE_PNG=ON -DAURORA_ENABLE_PROFILING=ON -DAURORA_ENABLE_TRACING=ON -DAURORA_BUILD_INSPECTOR_SERVER=ON -DAURORA_BUILD_VERIFY_TOOLS=ON`（这些默认 OFF，不显式打开时对应 `#ifdef` 收口的分支在分析面上不是「干净」而是「不存在」，`unique_findings = 0` 会被读成「查过了」）。X11 / Wayland / GLFW 的 configure 依赖由作业的 apt 步骤提供（`libx11-dev` … `libwayland-dev wayland-protocols libxkbcommon-dev libgl1-mesa-dev`）；ALSA 音频走运行期 `dlopen("libasound.so.2")`，**无 dev 包依赖**。GPU 相关两个宏另需两项前提：`AURORA_BACKEND_GPU_WGPU=ON` 在 configure 期硬探测 `cargo` / `rustc` / `libclang`（见 §3.8），故作业在 configure 前装 `libclang1-22`（`clang-tidy-22` 只拉 C++ 接口的 `libclang-cpp22`，bindgen 要的是 C 接口的 `libclang-22.so.1`）并跑一步 `Ensure Rust toolchain`（镜像已预装则跳过，缺则 rustup 装最小 stable）；**`lint` 目标不 `DEPENDS` `wgpu_native_build`，该宏在 lint 口径下只做 configure 期工具链探测，不触发真正的 cargo 编译**。

**生成物先决走 `lint-prereq`**：被分析的 TU 会 include 构建期产物——`wayland-scanner` 产出的协议头（`<build>/wayland-gen/*-client-protocol.h`）与构建期词表生成头（`<build>/<target>_i18n/messages_*.hpp`）。`lint` / `lint-fix` 目标在 configure 期依赖 `lint-prereq`，本机无须记得先跑一步生成；不经 `lint` 目标的 lint 腿（CI 的 `fast-tidy` 增量作业直接调脚本）在 configure 之后、分析之前跑 `cmake --build <build> --target lint-prereq`（`cmake/AuroraLint.cmake` 收敛的轻量聚合目标，内含 `wayland-gen` 与各词表生成目标，秒级）。缺头会导致 `broken_tus` / `clang-diagnostic-error` 而非静默漏报——不用 `--target aurora`（那会把整个库编一遍，是扩面成本的主要来源，而 tidy 只需要那几个头）。

**浏览器口径用 `--emscripten`**：`build-wasm` 之类的 db 直接喂给 clang-tidy 不可用——`em++` 是驱动包装器，其真实 argv 里的 wasm 三元组、`__EMSCRIPTEN__`、`include/compat` 之类的垫片目录都由驱动内部注入，且 PCH 由 emsdk 自带 clang 生成（本机 clang-tidy 版本稍差即判 `invalid or out-of-date precompiled header`）。故 `run_clang_tidy.py --build-dir <wasm_db 目录> --emscripten` 先把编译库重写成 native clang-tidy 可消费的形态（换三元组、指 sysroot、弃 PCH、补驱动宏）落到 `<build-dir>/tidy_emscripten/`，再走同一套并行/去重/汇总流程，两种口径的计数因此可比：

```powershell
python tools/check/run_clang_tidy.py --build-dir build-wasm --emscripten   # 浏览器 TU + #ifdef AURORA_BACKEND_WASM 分支
```

两条口径各自的把关面：native 遍覆盖 host 后端与 `#else` 分支，wasm 遍覆盖 `AURORA_PLATFORM_*` 的另一侧（POSIX 派发分支、Web Audio 后端、`wasm_*` 探针）与 libc++ 差异面。CI 两条口径都跑，且各自是一道独立的必过位：`lint` 主遍把 DEBUG 钉 ON 并全量分 6 片，`lint-polarity` 与 `lint-aux` 分别按宏 token 定向补扫极性差集与浏览器专属 TU（分支推送增量面另由 `fast-tidy` 覆盖）；`lint-aux` 仍跑 `--emscripten` 口径；二者互不替代——任一绿灯都不构成另一条通过的证据。浏览器口径原本挂在 `wasm` 作业的末步，拆出：单遍实测 69.7 分钟，占该作业 79.4 分钟的 88%，整条 workflow 的墙钟被一个静态检查步骤卡住；拆成独立的 `lint-aux` 辅助作业后 `wasm` 作业回到 ~10 分钟（configure + 构建 + ctest），两条 lint 门禁并行同量级。

**反极性覆盖（`lint-polarity` 辅助遍）**：`AURORA_ENABLE_DEBUG` 的三态分支由辅助遍补扫。辅助遍按 `debug-off` 一份编译库把极性反过来，但**只扫宏 token 命中的那批 TU**（`git grep -lE` 生成清单，再经 `select_lint_tus.py --changed-only` 保留本身是 TU 的文件，与平台子作业同构），1 个单 job、不分片。token 选集可能漏掉「宏经公共头间接生效」的 TU，故每周定时事件下辅助遍改跑 `lint` 全量目标兜底，`timeout-minutes` 因此留到 120。定向补扫的核时远低于旧「三份编译库各自全量 × 4 片」的 12 个 native 作业。

**平台子作业（`lint-windows` / `macos-lint` 矩阵作业）**：Windows / macOS 特有的编译选项只在各自平台存在，主 Linux 遍开不了，故各在**本平台编译库**跑 `run_clang_tidy.py`。Windows 仍**只扫平台相关 TU、不扫全仓**：用 `git grep -lE <平台 token 集>` 从第一方源码现场生成文件清单（不落硬编码文件表；同一量法在 Windows 侧命中 150 个文件；编译库分母随能力开关与测试文件增删浮动，量级约 770），再交给 `select_lint_tus.py --changed-only` 保留其中「本身即 TU」的那些。clang-tidy 钉同一大版本 22（Windows / macOS 各取 LLVM 官方 tarball，见作业的安装步骤），使检查集与主遍可比。Windows 作业另在**每周定时**多跑一遍全量编译库，兜住「未命中 token 的共享代码经伞头间接看到 `windows.h`」这类间接面。**macOS 矩阵两遍为独立作业（`macos (clang-tidy, debug-off)` / `macos (clang-tidy, debug-on)`，`DEBUG=OFF` / `DEBUG=ON`，`build-lint` / `build-lint-dbg` 两个目录），与 Windows 同形态按平台 token 定向选集 + 每周全量兜底**：`cmake --build <dir> --target lint-prereq` 物化生成头后，日常遍用 `git grep -lE <平台 token 集>` 从第一方源码现场生成 macOS 相关文件清单（覆盖 `AURORA_PLATFORM_MACOS` / `AURORA_BACKEND_MACOS` / `__APPLE__` / AppKit 与 Foundation 符号 / `macos_` 命名 / Objective-C 语法标记等，不落硬编码文件表），经 `select_lint_tus.py --changed-only` 保留其中「本身即 TU」的那些，交 `run_clang_tidy.py --tu-list` 只扫这批平台相关 TU；`schedule` 事件（含周遍经 `workflow_call`，被调用工作流保留 `github.event_name == 'schedule'`）则改走 `cmake --build <dir> --target lint` 全量编译库，补回公共 TU 在 macOS 宏极性下才展开的分支——两遍 findings 各自上传（`tidy-findings-macos-debug-off` / `tidy-findings-macos-debug-on`）。曾短暂改为「每次都全量编译库两遍」（旧 token 口径实测只命中 79 文件 / 48 TU，会漏掉公共 TU 的 macOS 极性分支才改全量），但全量单遍 867 TU 在 4 vCPU macOS runner 需 100–110 分钟、超 75 min lint 步上限而稳定超时（2026-12-19 master run 两遍均被取消、重试仍超时），故收敛回「日常定向 + 每周全量」：覆盖面由每周全量兜底补回，不是删掉覆盖。第二遍 `DEBUG=ON` 补上真实后端的调试能力（截图 / 控件树 / 性能快照 / 可视化叠层）全在 `AURORA_ENABLE_DEBUG` 宏后的那批实现。两遍的 configure 能力串对齐顶层 env 的 `LINT_CAPABILITY_FLAGS`，另补 GLFW 与其 GPU 特性、wgpu 宿主、Profiling + Tracing 与内置 mbedTLS（Apple 上系统栈 SecureTransport 默认 ON，mbedTLS 是与之并存的第二引擎）；这些门下的 TU 过去在 macOS 分析面上根本不存在。两遍并行运行且可分别重跑（各 90 min job 超时、75 min lint 步超时），full 模式无条件运行、fast 模式不跑。

⚠️ **macOS 子作业的 configure 仍须显式关 PCH（`-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON`）**：该作业只构建 `lint-prereq` 生成头、**不编译业务 TU**，而 `AURORA_PCH_ENABLED` 在 clang 侧默认 ON（GCC 侧一律 OFF，见 §2.2），于是 `compile_commands.json` 每条命令都带 `-include .../cmake_pch.hxx`，而 PCH 产物从未生成 ⇒ clang-tidy 对**每个** TU 报 `PCH file '...' not found: module file not found [clang-diagnostic-error]` 并计入 `broken_tus`（实测曾把 16 个 TU 里的 15 个判 broken，只余 1 个能分析——此时「0 告警」毫无意义）。关掉 PCH 后编译命令不再带 `-include-pch`，覆盖面恢复为整个 macOS 编译库。native / wasm / Windows 各遍基于 GCC，本就 PCH-off，不受该 flag 影响。

⚠️ 本机跑 native 遍还有一层与 CI 不同：门禁口径的 native 遍在 **Linux runner** 上跑，而本机在 Windows 上跑，于是 `AURORA_PLATFORM_LINUX` 独享的 `#if` 分支不进分析（`bugprone-dynamic-static-initializers` 那类「随编译目标而变的命中分支」同一根因的另一面，见 [`CODING_STANDARDS.md` §5.2](CODING_STANDARDS.md#52-nolint-抑制规则)）。已核过其规模：库与测试里的 Linux-only 文件（x11 / wayland / wgpu 表面、atspi 桥）在 CI 默认开关下整文件即空 TU，真正只有 Linux 才分析的代码是 `clipboard.cpp` / `font_discovery.cpp` 等文件里约百行量级的平台分支。该项属**已申报的残余盲区**，CI 首跑即为其真机测量；转红时按处置阶梯清理，不回退门禁语义。

⚠️ CI 里 **clang-tidy 的安装步骤必须排在该作业的 configure 之前**：`AuroraLint.cmake` 在 configure 阶段 `find_program(clang-tidy)`，找不到即 `return()`——`lint` / `lint-fix` 目标根本不会被定义，把安装排在 configure 之后只会让末尾那步报 `no rule to make target 'lint'`。本地同理：换目录重新 configure 时先确认 `clang-tidy` 已在 `PATH`。

**「0 告警」不等于「跑到了」**：TU 编译失败时 clang-tidy 不产出任何带 `[check]` 的诊断，静默下来就是一轮绿灯。故本脚本对**前端 `error:`（含 `fatal error:`、`unable to handle compilation`）与超时**单独记账并以退出码 1 失败，`--emscripten` 重写还会校验条数守恒与 include 目录存在性，任一不满足直接以退出码 2 拒跑。反例实测：用 `shlex.split(posix=True)` 拆 Windows 编译库里的 `command`，会把反斜杠一律当转义符吃掉——盘符与目录粘连、分隔符丢失，路径全废，整轮 TU 编译不过，而门禁显示 0 告警。

**`HeaderFilterRegex` 的路径分隔符缺口**：现值为 `(include[/\\]aurora|src[/\\]aurora|[/\\]tests[/\\]|[/\\]tools[/\\]|[/\\]examples[/\\])`，**分隔符无关**。缺口本身：旧值只认正斜杠，而编译库里的头文件路径常是「正斜杠根 + 反斜杠段」的混合形态，某一段的分隔符与正则不符，该段之后的头文件告警就被过滤掉。实测后果（扩面前）：同一份 `tests/framework` 下的头文件，收口前 native 遍报 0 条、wasm 遍报十余条（两条口径拼出的路径形态不同，穿过过滤的能力也就不同），因此**本机 native 门禁的有效覆盖面主要是主文件诊断**——本机那句「两口径 0 findings」证明的面比字面窄。缺口在 Linux runner 上不存在（路径全正斜杠）：CI 首跑因此放出 native 422 条 / wasm 470 条，与本机 0 并不矛盾，是同一份代码在两张覆盖面下的两个数。扩面的一次性代价本机也量过：**417 条 / 64 文件**（多为同一头文件被多个 TU 重复上报），其中 `readability-identifier-naming` 163 条（global constant 76、enum constant 47）、`readability-named-parameter` 50 条。这批存量已按下面的处置阶梯逐项清到 0（改名 / `CheckOptions` 按类别豁免 / 带理由的逐点与区间式 `NOLINT`），两条口径复验各自 **0 findings**，本机与 CI 自此量的是同一张覆盖面。

**CI 语义：lint 家族均为必过门禁**。full 模式（PR / master 推送 / 周遍 / 手动）= 主遍 `lint` 6 片 + `lint-polarity` 1 个定向 job + `lint-aux` 的 wasm 全量 1 个定向 job + `lint-windows` 1 个平台子作业 + `macos-lint` 矩阵作业两遍（debug-off / debug-on）；**整门绿 = 11 个覆盖面全绿**，任一片 `unique_findings` 非 0（或有 TU 编译失败）即让该片红、进而让整门红；非 master 分支推送由 `ci-fast.yml` 的 `fast-tidy` 增量单 job 承担（同样有告警即非零退出，空片写 `idle: true` 留痕，不降低全量口径）。各片 `lint-findings.json` 以 `tidy-findings-main-shard{0..5}` / `tidy-findings-{debug-off,wasm}` / `tidy-findings-windows` / `tidy-findings-macos-{debug-off,debug-on}` 逐片落盘（周遍多分支调用时追加分支后缀）——**「不报」与「跑到了」是两件事**，判因与回归定位都要看清单，而分片后清单是互补的：读单片只是全量的 1/n，聚合时按 `shard` / `tu_total` 核对片数齐没齐。为什么曾经 report-only：该门禁自引入起从未绿过——先红在装不上 clang-tidy-22（apt 404），修好后红在上述分隔符缺口兑现的存量；一个永远红的必过位不等于门禁，只是把红灯常态化、让每个 PR 背一个与自身无关的失败。收回条件（各份清单的 `unique_findings` 均为 0）已于本轮达成，随即扩面 + 转必过。**日后在此转红按同一阶梯清理，不得再次回退 report-only。** 存量按覆盖面代价从小到大处置：① `.clang-tidy` 的 `CheckOptions`（命名类占大头，`*IgnoredRegexp` 按类别精确豁免，不牺牲文件其余检查）；② 逐点 `NOLINT` + 原因（受 §4.5「NOLINT 纪律」与 `check_nolint_layout` 约束）；③ 整文件排除（永久盲点，只给桩/替身这类本就不受本仓风格约束的文件）。

### 4.6 `AURORA_ENABLE_IMAGE_*`（图像编解码能力）

| 项 | 值 |
|:---|:---|
| 默认值 | 均 `OFF` |
| feature 宏 | 注入同名 `AURORA_ENABLE_IMAGE_*`，**仅库内部使用，不 PUBLIC 传播、不导出给消费者** |
| 编译期行为 | `ON` 时对应 third_party 源码（libjpeg-turbo / libwebp / wuffs）编为 OBJECT 库链入 aurora，codec 编译单元以 `#ifdef` 剪裁参与编译；`OFF` 时该格式解码路径不参与编译，消费者需自行提供解码后像素 |
| 运行时影响 | 关闭仅损失解码能力、不改变像素输出；能力查询走 `aurora::debug::feature_flags()`（§11.2 调试门面） |

⚠️ CI 的 lint 口径显式打开这三个 `AURORA_ENABLE_IMAGE_*`（§4.5）：默认（均 `OFF`）configure 的构建里这些解码路径不进分析面，`unique_findings = 0` 不是「干净」而是「不存在」。

---

### 4.7 `AURORA_ENABLE_CLANG_FORMAT`

| 项 | 值 |
|:---|:---|
| 默认值 | `ON`（**没有**能读懂本仓 `.clang-format` 的 clang-format、或找不到 python 时自动降级：仅告警，不定义目标） |
| 提供目标 | `format-check`（只读校验，任一非 third_party 源文件与 `.clang-format` 不一致即退出码 1）、`format`（就地重写） |
| 配置来源 | 仓库根 `.clang-format`（`BasedOnStyle: Google` + 本仓覆盖项，含 `PointerAlignment: Right`、`DerivePointerAlignment: false`） |
| 扫描范围 | `git ls-files` 中全部**非 `third_party/`、非 `build*/`** 的 `.cpp/.cc/.h/.hpp/.cxx`（无 git 时退化为文件系统遍历） |
| 依赖 | clang-format（版本须读得懂本仓配置，见下）+ python（PATH）；**不需要** `compile_commands.json` |
| 定位方式 | `aurora_find_clang_format`（`cmake/AuroraUtils.cmake`）按缓存变量 `AURORA_CLANG_FORMAT_CANDIDATES`（默认 `clang-format-22;clang-format-21;clang-format-20;clang-format`）逐个试跑 `--dump-config --style=file:<仓库根绝对路径>`（钉死形态，见 §4.7 末「配置来源钉死」裁决），取**第一个退出码为 0** 者；结果以 `--clang-format <path>` 显式传给 runner |

为何要有这道门禁：门禁的作用是让排版漂移在**引入的那一刻**暴露，而不是攒到需要一次性大改。

**版本口径：调 clang-format 之前必须先证明它读得懂本仓配置。** `.clang-format` 里有新于发行版包的
枚举取值——`BinPackParameters: BinPack`（把它当布尔的构建不认）。这些构建读到它即
`.clang-format:46:20: error: invalid boolean` / `Error reading …: Invalid argument` 并以退出码 1 结束，
**且这不是「排版判红」而是「命令失败」**：任何把 clang-format 排进构建链的地方都会因此炸掉。
实测代价：`generate_error_codes` 的生成后折行一步用了`find_program(clang-format)`，于是 ubuntu runner 上的发行版版本被选中，凡依赖该生成物的作业
（core linux / 各 toggles / install / coverage / asan / wasm）**全红**，Windows、macOS 与装了
clang-format-22 的 `clang-format` 作业全绿——同一份配置、两种命运，差别只在 PATH 上那个二进制的版本。

**门槛是 patch 构建，不是主版本号**：GitHub
ubuntu-latest 镜像预装的 `clang-format`（发行版 18）与候选表里的 `clang-format-20 / -21 / -22`
**四个全拒**，而同一条 run 里 apt.llvm.org 的 `1:22.1.8~++20260714` 快照接受；本机 git 构建 `22.1.2`
与 WSL 的 Ubuntu `21.1.8` 也都接受。所以 `>= 20` 这类按 major 的劝告会把人直接引到坑里，两侧同一
主版本都可能一侧能跑一侧不能——判据只能是**试跑**，这也正是探针存在的原因。另测得 `true` 与
`BinPack` 在本机门禁**同判**（把 `.clang-format:46` 临时改成 `true` 复跑全仓：875/875 合规、差异 0 行），
仓库保留枚举形态只为与该构建自身 `--dump-config` 的打印一致；`Break` 两侧都不是合法取值。

处置是把「存在」与「可用」分开判：`aurora_find_clang_format` 以 `--dump-config --style=<钉死配置路径>` 真跑一遍
（探针判别力本机实测（v22.1.2）——合法配置返回 `0`，换一份含非法取值的配置（`IndentWidth: abc`）即返回 `1`
并打印 `error: invalid number`）。
生成链（`cmake/AuroraTools.cmake` 的 `generate_error_codes`）与排版门禁共用该函数，两处必然落在同一个
二进制上；生成链在判不到可用版本时**告警跳过而不中断构建**（仓库内已提交的 `error_codes.gen.h` 本就是
格式化后的形态，生成器自身也已按 `.clang-format` 输出固定点，缺工具不再造成格式漂移；真漂移仍由 format 门禁判，不该由它决定编译成败）。

**配置来源钉死（裁决）**：仓库内每一次 clang-format 调用都必须显式带上 `AURORA_CLANG_FORMAT_STYLE`
（= `file:${AURORA_SOURCE_DIR}/.clang-format`），不得写裸 `--style=file` / `-style=file`。判据是 clang-format 的
配置解析**按入参类型分两条路**：给**具名文件**时从「该文件所在目录」逐级上溯找 `.clang-format`，只有走标准输入时
才看工作目录。生成链折行的正是具名文件，且它是 `<build>/_gen_error_codes_stage/` 里的**构建目录产物**——构建目录
位于仓库外（`cmake -B <仓外目录>`、WSL 侧的仓外构建树）时裸形态上溯不到配置，clang-format **不报错、静默退化成
内置 LLVM 风格**（2 空格 / 80 列），随后 `copy_if_different` 把这份退化产物拷进版控文件。实测代价：内容与规范
产物一字未改，仅排版退化即让 `check_doc_comments` 报 26 条（`DOC-R3`，折行后的 `///` 续行块被判定为不紧贴可文档化
声明）、`format-check` 判整文件差异。旧口径「cwd 钉在仓库根，`--style=file` 才从那里上溯找配置」**已被本条取代**
——它当初是为排版门禁设计的（传绝对路径 + cwd=仓库根，两条解析路恰好都命中），但对生成链的仓外暂存产物不成立；
把解析依赖从「cwd / 文件位置」收到「显式绝对路径」，是为了让退化在任何构建目录布局下都不可达，也让探测与实调用
同形态（否则探测恒通过、产物却红）。排版门禁 `tools/check/run_clang_format.py` 与 CI 的装后自证本轮一并改为同
一形态，仓内不再有裸 `--style=file` 的调用点。两侧实测：Windows `22.1.2` 与 WSL Ubuntu `21.1.8`
在钉死形态下重新生成的 `error_codes.gen.h` 与规范产物**逐字节相同**；生成器自身输出也已是 clang-format
固定点（17–23 实测格式化零差异）。另一条同族防线在生成器自身：`cmake/aurora_gen_error_codes.cmake` 的四个路径参数一律**必需**，缺省即报错退出——
曾允许省略并默认写 `include/aurora/core/error_codes.gen.h` 等源码树文件，那条路绕过了生成后的暂存与
`copy_if_different` 流程，直接改写版控文件；`cmake/aurora_gen_debug_api.cmake` 的两个路径参数同样必需。
「告警跳过」的代价被证实是真的：tidy / toggles / wasm 等作业的 configure 日志里
`no clang-format on PATH can parse the repo .clang-format` 一路静默通过，`format` / `format-check`
聚合目标在这些作业里压根没生成。故 CI 改为**每个跑 configure 的 Linux 作业**都装一个读得懂配置的
clang-format——命令收在 `.github/actions/setup-clang-format`（apt.llvm.org 的 llvm-22 快照 +
`/usr/local/bin/clang-format` 软链 + 装完立刻用与探针同形态的
`--dump-config --style=file:<仓库根绝对路径>` 自证），
`clang-format` 门禁作业与两道 `clang-tidy` 作业共用同一口径（后者在同一次 apt 里多带一个包，不重复
`apt-get update`）。Windows / macOS 作业未纳入：那里没有 apt，且这两侧此前从未因该探测红过。

为何要有独立 runner（而非直接 `clang-format --dry-run --Werror`）：

1. 需要把范围限定在 first-party 源码——`third_party/` 自带各自的 `.clang-format`，不能被重写；
2. 需要并行（千文件级）；
3. 需要稳定的「按文件 / 按总量」摘要供 CI 日志阅读，而不是几百段原始 diff；
4. 需要固定**已知正确**的调用形态：clang-format 解析 `file` 风格时从**实参所在目录**向上查找，用相对路径的 `--assume-filename` 或在不同的 cwd 下运行，都会静默退回内建默认风格、得出方向相反的结论。runner 一律传绝对路径实参并把 cwd 钉在仓库根。

```powershell
cmake --build build --target format-check   # 只读校验，任一处不一致即失败
cmake --build build --target format         # 就地重写，随后必须人工审阅 diff
python tools/check/run_clang_format.py --include 'src/'                 # 只校验库代码
python tools/check/run_clang_format.py --fix --include 'src/aurora/window/'   # 只重写某子树
```

**排版与 NOLINT 的耦合**：`ReflowComments: Always` 会重排注释，可能把 `NOLINTNEXTLINE` 的理由注释折到它与目标行之间，使抑制失效（该形态曾一次性造成 36 条告警）。因此**理由注释一律写在 `NOLINTNEXTLINE` 之前**，且写完改动后须再跑一次 `format-check` 确认幂等。

同一方向还有反过来的一刀：抑制只认**物理行**，而 `ColumnLimit: 120` 会把长语句折行——`NOLINTNEXTLINE` 下方那条语句一旦变成多行，告警所在行就不再是它指向的行，抑制同样静默失效（实测 `cppcoreguidelines-pro-bounds-pointer-arithmetic` 与 `pro-type-reinterpret-cast` 各一处）。故**可能被折行的语句用 `NOLINTBEGIN/NOLINTEND` 覆盖整段**，`NOLINTNEXTLINE` 只留给确定单行的语句；判据以「重跑目标 tidy 归零」为准，别只看写了 NOLINT 就以为已豁免。

**排版与 `EM_JS` / `EM_ASM` 的耦合**：Emscripten 的 `EM_JS` / `EM_ASM` / `MAIN_THREAD_EM_ASM_*` 宏体是 **JavaScript**，而 clang-format 一律按 C++ 解析，会做出三类**破坏语义**的重排：`===` 拆成 `== =`、箭头 `=>` 拆成 `= >`、以及把 `EM_JS` 第三个宏实参（形参列表）的外层括号吃掉（`(const char *x)` → `const char *x`，宏参数数目随即错位）。这些改动**排版门禁查不出、构建期才炸**（WASM 侧报 `expected ';' after top level declarator` 之类），故所有 JS 宏块必须整块排除在排版之外：

```cpp
// EM_JS/EM_ASM 体是 JavaScript：clang-format 按 C++ 解析会拆坏 === / => / 实参括号，故整块不排版。
// clang-format off
EM_JS(int, wa_available, (), { return typeof AudioContext === 'undefined' ? 0 : 1; });
// clang-format on
```

⚠️ 指令必须**裸写**：clang-format 22 把带尾注的 `// clang-format off  (理由)` 当成普通注释、保护**不生效**（实测静默损坏），理由注释另起一行放在指令上方即可（该处在保护体外，可被正常重排）。落点见 `src/aurora/media/audio_webaudio.cpp`、`src/aurora/window/wasm_aria.cpp`、`src/aurora/window/wasm_surface.cpp`、`include/aurora/app/application.h` 与 `tools/verify/wasm_*_live_probe.cpp`；新增任何触达 DOM 的 JS 宏时同样处理，并在 `format` 之后核对 JS 块与改前逐字一致。

### 4.8 `AURORA_UNITY_BUILD`（Unity / jumbo 构建）

| 项 | 值 |
|:---|:---|
| 默认值 | `ON` |
| feature 宏 | 不注入，纯构建编排 |
| 批次大小 | `AURORA_UNITY_BATCH_SIZE`（缺省 `8`，正整数缓存变量） |
| 按目标启用 | `AURORA_UNITY_TARGETS`（分号分隔的目标名，缺省空；全局 `AURORA_UNITY_BUILD=OFF` 时仍为列出的目标开启，例如 `-DAURORA_UNITY_TARGETS=aurora_test_runner`；分片 runner 目标名 `aurora_test_runner_s0` / `_s1` … 需逐个列出；全局 ON 时列出的目标视为对其显式表态，不参与 clang-tidy 自动退化） |
| 生效目标 | `aurora` 库、`aurora_test_runner`（含分片）、`aurora_add_tool` 族、`aurora_json`；单文件目标（各 demo / `gen_*` 生成器）合并没有收益，自动为空操作 |
| 强制关闭 | 覆盖率 / ASan 插桩构建；**显式** clang-tidy 门禁构建（`AURORA_ENABLE_CLANG_TIDY` 为真、来源为显式，且 unity 未显式表态，见下「极性判定」） |
| 模块 | `cmake/AuroraUnity.cmake`（`aurora_apply_unity()` / `aurora_unity_exclude()`；显式来源判定复用 `cmake/AuroraUtils.cmake` 的 `aurora_option_is_explicit()`） |

**机制**：把目标的多个源文件合并为少量批处理 TU（CMake 生成 `#include` 原文件的 unity 源），把「每个 TU 各解析一遍 `aurora.h` 伞头（300+ 公共头）」的重复成本摊到一批文件上。消费者 TU 的最大解析成本就是这把伞头，故 unity 对**全量 / 冷构建**收益最大，对单文件迭代是净亏（见下）。

**取舍（为何缺省 ON、批大小 8）**：unity 用「单文件迭代变慢」换「全量构建变快」——改动一个文件会令其所在整个批次（`AURORA_UNITY_BATCH_SIZE` 个文件）一起重编，且批次内容变了 ccache 亦不命中（缓存键按批处理 TU 的完整内容计算，改一个文件 = 整批换键）。全量 / 冷构建收益远大于单文件迭代惩罚（前者占日常大多数构建时长，后者单次只碰一个文件），故缺省改为 `ON`；批大小从 `16` 收到 `8`，把单文件迭代劣化压低约一半（同轮实测见下表：纯编译 2.99 倍、端到端 2.57 倍，**仍高于 2 倍目标**——批大小与批内文件构成共同决定劣化，若把 2 倍当硬门槛需显式关 unity 或把 `AURORA_UNITY_BATCH_SIZE` 调到更小档并复测）。需要把单文件迭代放在第一位时显式 `-DAURORA_UNITY_BUILD=OFF`（ccache + `AURORA_TEST_OPT_LEVEL` 兜底仍在，见 §2）；或保持全局 OFF 而只给大目标开启：`-DAURORA_UNITY_TARGETS=aurora_test_runner`。

**实测**（本机 16 核、gcc 15、Release、ccache 关、`-j16`，全量目标 `all`（含三方与工具）、测试 `-O1` 即 `AURORA_TEST_OPT_LEVEL=auto`）：

| 配置 | 墙钟 | CPU 时间 | 相对同轮对照 | 说明 |
|:---|:---|:---|:---|:---|
| 基线（unity OFF、测试 `-O3`） | 12:17 | 45:21 | — | 历史基线（批大小 16 时代） |
| unity batch 16（测试 `-O3`） | 3:21 | 25:59 | — | 历史对照：-73% / -43% |
| unity batch 16 + 测试 `-O1` | 2:35 | 17:33 | — | 历史对照：-79% / -61% |
| unity batch 8 + 测试 `-O1`（当前缺省） | 3:17 | 42:36 | -41% / -45% | 本轮同轮实测 |
| unity OFF + 测试 `-O1` | 5:33 | 77:48 | 对照 | 本轮同轮实测 |

（最后两行为同轮同条件互比（墙钟 -40.8% / CPU -45.2%，CPU = user+sys）；前三行为历史同轮测量，不与本轮绝对值直接相减——本轮机器绝对 CPU 显著偏高，收益看同轮比值。）

单文件迭代（同条件，触碰 `utest_button.cpp` 后增量构建，每档三次取中位，ninja/g++ 实测）：
- unity OFF：单 TU 编译 5.96 s（5.95–6.00），含链接端到端 7.38 s；
- unity batch 8：该文件落在 `unity_14`（8 文件：`utest_build_context` / `utest_button` / `utest_canvas` / `utest_chart_common` / `utest_checkbox` / `utest_chip` / `utest_cli` / `utest_cli_format`），批次 TU 编译 17.84 s（17.80–17.88），端到端 18.95 s；
- 劣化：纯编译 2.99 倍、端到端 2.57 倍（链接约 1.4 s 固定开销摊薄比例）。batch 16 历史批次约 34 s（相对单 TU 约 5–8 倍），batch 8 约为其一半；同批前 4 个文件组批实测 13.94 s（仍约 2.4 倍），说明批内重文件构成影响显著，2 倍硬门槛应显式 OFF（或换更小批次并复测）。

**ODR 冲突源排除**：合并进同一 unity TU 会重定义的文件经 `aurora_unity_exclude()` 标记 `SKIP_UNITY_BUILD_INCLUSION`（CMake 4.4 起对普通源文件生效）**独立编译，与关闭 unity 时逐字节相同**，其余 TU 照常合并。已知冲突源：
- `src/aurora/net/` 多文件在匿名命名空间重名（`protocol_error` / `trim_ows` / `decimal` / `to_lower_ascii` / `ascii_lower` 等）且 `detail` 命名空间按文件重组；
- `src/aurora/perf/profiler.cpp` 与 `perf_session.cpp` 重名 `same_zone_name`；
- `window/detail/atspi_bridge.cpp`（Linux）：`AtspiBridge::Impl` 是外部链接类的嵌套定义，成员用到匿名命名空间的 `LibDbus` / `DBusWatch*`，GCC 报 `-Werror=subobject-linkage`（与 `media/audio_wasapi.cpp` 同族）；
- 成对实现文件在各自匿名命名空间定义同名符号（两个语义不同的后端 / RHI 各自实现）：`app/os_hotkey.cpp` 与 `app/clipboard.cpp` 的 `test_backend()` / `TestBackend*`、`render/gpu/gpu_gl_rhi.cpp` 与 `render/gpu/wgpu_rhi.cpp` 的 `Vertex` / `VSOut` / `sample_gradient_lut` / `hex_u32` / `AURORA_MSAA_*` 等、`window/d3d11_surface.cpp` 的 `VSOut` 与 `wgpu_rhi.cpp` 冲突、`webview/engine_webkitgtk.cpp` 与 `engine_webview2.cpp` 的 `PendingEval` / `PendingCapture`、`webview/engine_null.cpp` 的 `NullEngine` 与 `net/engine.cpp`（已由 `net/*.cpp` 排除）冲突——典型报错 `redefinition of struct Vertex` / `ambiguating new declaration of test_backend()`。
判定方法：全库扫描匿名命名空间内跨文件同名定义（类型 / constexpr·const 变量 / 函数），逐一排除冲突对——**不依赖 batch 边界运气**：之前本地 unity 全绿只是 batch 分组恰好避开冲突对、CI 上分组不同即撞，故凡发现跨文件同名匿名定义的文件对都整对排除。测试目录经全量单 TU 探针验证零冲突，无需排除。新增源文件若引入同类冲突，unity 构建会以重定义错误显式失败——把文件加进 `CMakeLists.txt` 的排除列表即可（不需要时为纯净收益）。

**宏泄漏（另一类 batch 边界脆弱点）**：ODR 冲突是「同一 TU 内两个定义」；宏泄漏是「先包含的某个头 `#define` 了某标识符，后续头把它当宏展开」——二者都随 batch 边界（文件顺序 / 新增文件）漂移，属同一族「依赖 batch 边界运气」的问题。本仓的暴露案例：`backends (linux-x11-wayland-glfw)` 腿开 unity 后，`json.h` 在合并 TU 内被先包含的后端第三方头（`wgpu` / GL / X11 / GLFW）以宏替换了 `Type` / `Value` / `Result` / `Json`，`enum class Type` 被替换成 `enum class int` → `expected identifier before 'int'` 并级联 `does not name a type`。**判定**：unity 构建失败时，报错集中在某个本仓公共头（如 `json.h` / `result.h`）首行，且被污染的是一组常见标识符而非单一符号——先 `git grep -n '#define\s\+<标识符>'` 在全仓与 vendored 头里找元凶；若本仓内无定义，则来自系统 / 第三方头，需在该头 `#include` 之后、`json.h` 之前 `#undef`，或把引入该头且又 transitively 拉到公共头的源文件整文件排除出 unity（更省事、零侵入）。**处理**：优先「整文件排除」——把冲突源所在的 `.cpp` 加进 `CMakeLists.txt` 的排除列表独立编译（与关闭 unity 逐字节相同）；彻底修法是逐个公共头加 `#undef` 守卫，但那是独立审计，成本高。**历史受阻项**：早期把 unity 铺到 `core (windows-msvc)` / `core (windows-llvm)` 与 macOS 第二遍的尝试实测被两类问题挡回（本机 VS 2026 + Release、与 CI 同旗标）：① **匿名命名空间 ODR**——`storage/fs_backend.cpp` 与 `storage/sqlite_backend.cpp` 各自定义 `mtime_to_ms` / `ms_to_mtime`，MSVC 报 C2084「已有主体」；已按本节的「不依赖 batch 边界」原则补进排除列表，Linux 三腿同样受益（此前它们靠批次分组运气避开）。同族冲突在 Windows 面还有一批：`window/detail/win32_recent_documents.cpp` 的 `detail::{anonymous}::BridgeState` 与同域 TU 重名（GCC `redefinition of struct`），`media/audio_wasapi.cpp` 在 GCC 下触发 `-Werror=subobject-linkage`——说明需要一次全量清点而非逐条打补丁。② **Win32 对象式宏泄漏**——批次里任一 TU 先包含 `<windows.h>`，`render/display_list.cpp` 的 `CmdKind::DrawText` 就被替换成 `DrawTextA`（C2838 非法限定名 + C2676），`render/painter.cpp` 同处；GCC 侧同一位置报 `'DrawTextA' is not a member of 'aurora::CmdKind'`。第二条无法靠单文件排除收敛：对象式宏（`DrawText` / `CreateWindow` / `LoadImage` …）对批次内所有后续 TU 生效，而 windows.h 由平台层多处在包含。**Win32 宏审计已完成并落地守卫**（本机 gcc 16 冷构建实测驱动）：① ODR 类——`storage/fs_backend.cpp` 与 `sqlite_backend.cpp` 的 `mtime_to_ms` / `ms_to_mtime` 已各自改名（`fs_*` / `sqlite_*`）、`win32_recent_documents.cpp` 的 `BridgeState` 已改名为 `RecentDocumentsBridgeState`，三文件不再需要排除；`audio_wasapi.cpp` 的 `-Werror=subobject-linkage` 与 Linux 侧同族的 `atspi_bridge.cpp` 仍整文件独立编译；② 宏泄漏类——本仓从不调用裸 `DrawText` / `CreateWindow` API（`LoadImage` 只用带后缀的 `LoadImageW`），故在 Windows 目标上用 CMake 原生 `UNITY_BUILD_CODE_BEFORE_INCLUDE` 逐 include 前置 `#undef`（文件顶部单次 `#undef` 无效——同批次后续 TU 会重新 `#define`），与顶层 `NOMINMAX` 范式同款且只在 Windows 注入。本机实测：加守卫 + 排除后两档 unity 全量构建通过、ctest 全绿，CPU 边秒 -52.9%（batch 16）/ -46.6%（batch 8），墙钟 -48.2% / -43.8%。CI 侧：真实 runner 上的 unity 验证全绿后已铺开——`core` 矩阵全部 7 腿（linux-gcc-release/debug、linux-clang-release、windows-msvc/msvc-debug/mingw/llvm）与 `macos (clang, unified)` 的 unified 阶段均显式开启 unity；插桩作业（ASan / coverage / TSan / clang-tidy）按本节强制关闭口径自动退化，不受影响。默认开关已改为 `ON`（批大小缺省 `8`；插桩 / 显式 clang-tidy 自动退化不变）。`backends` 三腿的第三方头宏泄漏（`json.h` 的 `Type` / `Value` / `Result`）属同类未审计项，故 `backends` 腿与 `fast-linux-backends` 显式 `-DAURORA_UNITY_BUILD=OFF`（`core` / macos / fast 各腿显式 ON 或走缺省 ON 均已实测全绿）。

**铺开首跑暴露的三类新事实（run 50297980965，均已修复）**：
1. **MSVC 家族特有宏 `small`**：Windows SDK 链（`rpc.h` → `rpcndr.h`）定义 `#define small char`，MinGW 无此头链——测试代码大量以 `small` 作变量名 / 成员名（`shapes.small` / `const WebSocketOptions small{}`），CI `windows-msvc` / `windows-llvm` 实锤（C2059 / C2628）。守卫清单已加 `#undef small`（本仓不使用 RPC，安全）。教训：**宏守卫清单按「MinGW 绿、MSVC 家族红」的差集排查**——两家族 SDK 头链不同。
2. **单源文件目标合并非零收益且有害**：demo 目标经 `aurora_setup_consumer_target` 无条件吃到 unity，协程 lambda 的 TU-local 类型在合并 TU 中触发 `-Werror=subobject-linkage`（CI linux-gcc-release 的 `demo_async` 实测）。`aurora_apply_unity` 现对 `SOURCES` 数为 1 的目标跳过（本节「单文件目标自动为空操作」的实现落点）。demo 是 `EXCLUDE_FROM_ALL`，本地默认构建不编 demo，此问题只有 CI 的 `build-demos` 腿暴露。
3. **macOS ObjC++ 批次 ODR**：`app` 侧 `clipboard` / `notification` / `tray` / `shell_integration` / `file_dialog_macos` 在各自匿名命名空间定义同签名 helper（`ns_string` / `to_utf8`），合并进同一 `.mm` 批次即 redefinition（CI macos unified 实测）。已按「不依赖 batch 边界运气」原则把 macOS 平台文件整组（16 文件）排除。
4. **macOS SDK 类型撞名（测试侧）**：`MacTypes.h`（CoreGraphics 头链）在全局命名空间定义 `struct Point` / `struct Rect` / `typedef long Size`，与测试文件的 `using au::Point;` 等声明冲突（CI macos unified 实测，报 `declaration conflicts with target of using declaration` / `reference to 'Point' is ambiguous`）。**两轮迭代得到正确形态**：把 using 收进全局匿名命名空间**不够**——匿名命名空间隐式是全局命名空间成员，MacTypes 的 `typedef struct Point Point;` 无限定引用在全局作用域查找时仍把匿名命名空间成员当候选判 ambiguous；正确形态是把 using 块移进文件既有的具名命名空间 `aurora::test_cases::<stem>` 内的匿名命名空间（仓内既有 7 个测试文件即此形态，其它 unity 批次在 CI 上实测安全）：名字不进全局命名空间，SDK 头的引用无候选冲突，而命名空间内的非限定查找仍命中。修法覆盖 6 个文件的全部 using（不止 Point/Rect——`using au::Size;` 同样与 `typedef long Size` 撞）。教训：**合成自证必须覆盖 SDK 头的真实引用形态（typedef 引用），只测 struct 定义会漏判**。

**默认 ON 后全量清点的冲突与处置（Linux / Windows 共用一份清单）**：
1. **匿名命名空间重名**：`storage/fs_backend.cpp` ↔ `sqlite_backend.cpp` 的 `mtime_to_ms` / `ms_to_mtime` → 按文件前缀改名 `fs_mtime_to_ms` / `sqlite_mtime_to_ms`；`window/detail/win32_recent_documents.cpp` 的 `BridgeState` / `state()` → `RecentDocumentsBridgeState` / `recent_documents_state()`；`window/detail/wayland_drag.cpp` ↔ `wayland_clipboard.cpp` 的 `AURORA_WL_PIPE_CHUNK` / `set_nonblocking` / `source_send` / `source_cancelled` → 拖放侧加 `drag_` / `AURORA_WL_DRAG_*` 前缀；`window/detail/x11_*.cpp` 与 `window/x11_surface.cpp` 的 `AURORA_X_NONE` 改为各文件唯一名且用字面量 `0L` / `0UL` 赋值（不依赖 Xlib 的 `None` 宏仍存活）。
2. **Win32 对象式宏泄漏**：`include/aurora/render/display_list.h` 在进入 `namespace aurora` 前 `#ifdef DrawText #undef DrawText #endif`；同时 Windows 目标仍保留 `UNITY_BUILD_CODE_BEFORE_INCLUDE` 逐 include 守卫（`DrawText` / `CreateWindow` / `LoadImage` / `small`）。测试变量名 `far` / `small` 等改为非宏名（`itest_shadow.cpp`、`utest_net_http.cpp`、`utest_net_websocket.cpp`、`utest_scatter_chart.cpp`、`utest_segmented_control.cpp`、`utest_net_datagram.cpp`、`utest_net_framer.cpp`、`utest_containers.cpp`、`utest_text_input.cpp`、`utest_image_widget.cpp`、`utest_drawer.cpp`），并保留对 MSVC 家族 `small`（`rpcndr.h`）的守卫。**`far` / `near` 不得进守卫清单**：Windows SDK 的 `minwindef.h` 把 `FAR` / `NEAR` 映射到这两个空宏，批次之间 `#undef far` / `#undef near` 会让后续 TU 的 `oleauto.h` / `combaseapi.h` 里 `BYTE FAR*` 等声明展开成未定义标识符（clang-cl 报 `expected ')'`）；测试变量改名后已无同名标识符，无需解除。
3. **Xlib 宏泄漏（Linux）**：X11 TU 在包含 Xlib 之后解除与本仓同名的通用词宏（`None` / `CursorShape` / `Bool` 等；使用它们的文件先取常量），并统一用 `0UL` 常量取代 `None`；`tests/unit/utest_x11_surface.cpp` 在 Xlib 之后 `#undef None / Bool / Status / Success / True / False / CursorShape`，防止同批后续测试 TU 的 `json.h` 枚举项 `Bool` 被替换成 `int`。
4. **第三方头依赖 Bool 宏的边界**：`glfw_surface.cpp` 经 `glfw3native.h` → `Xrandr` → `Xrender` → `Xutil` 需要 Xlib 的 `Bool` 宏，因此库内 X11 TU 不解除 `Bool`（保持其可见直到 `glfw_surface.cpp` 自己在 aurora 头之前解除）；该约束对 batch 重排敏感，若新增 X11/GL 相关 TU 需重跑单 TU 探针。

**极性判定（clang-tidy 门禁）**：`AURORA_ENABLE_CLANG_TIDY` 默认 `ON`，其 cache 项在**首次 configure 后即存在**；若按「clang-tidy 当前值」直接判定，普通构建目录的任何一次 reconfigure（glob verify / cmake 文件变更）都会把 unity 悄悄关掉（首次 configure 时 `option()` 尚未运行、项不存在故放行，之后恒存在故拦截）。故判据是「**clang-tidy 开且来源为显式，且 unity 未被用户显式表态** 才跳过」（`aurora_option_is_explicit()` 区分显式 `-D` 与自动探测值；`AURORA_UNITY_TARGETS` 列出的目标或显式 `-DAURORA_UNITY_BUILD=ON` 均视为用户对 unity 的显式表态）：`AURORA_UNITY_BUILD=ON` 由 `-D` 持久进 cache，用户意图跨 reconfigure 稳定；CI lint 作业（`-DAURORA_ENABLE_CLANG_TIDY=ON`、不带 unity）因此恒得真实 TU 路径——lint 从 `compile_commands.json` 取 TU 清单，unity 下清单会变成构建目录里的生成文件，按路径的排除名单 / 分片 / `--git-diff` 挑选全部失真。显式同时开两者时以用户意图为准（lint 将看到 unity TU，属已知取舍）。

**与其它开关的相互作用**：

- **ccache**：批处理 TU 同样走缓存；首轮 unity 构建是冷编译，之后命中。多构建目录共享缓存（`CCACHE_BASEDIR` + `NOHASHDIR`，见 §4.3）对 unity 与非 unity 构建同样成立。
- **PCH**：正交。GCC 下两者皆关（§2.2）；MSVC/Clang 下消费者 PCH 的 REUSE 对 unity TU 同样生效。
- **覆盖率 / ASan**：强制关闭——行覆盖会全部归属生成的 unity 文件，per-file 归因失效；符号归因同样劣化。与 PCH 门控同口径。
- **测试分片**（`AURORA_TEST_SHARDS`）：正交，各分片 runner 独立合并。

```powershell
cmake -S . -B build                                                     # 缺省开启（batch 8）
cmake -S . -B build -DAURORA_UNITY_BUILD=OFF                            # 单文件迭代优先（ccache + 测试 -O1 兜底）
cmake -S . -B build -DAURORA_UNITY_BUILD=OFF -DAURORA_UNITY_TARGETS=aurora_test_runner  # 全局关、只给 runner 开
cmake -S . -B build -DAURORA_UNITY_BUILD=ON -DAURORA_UNITY_BATCH_SIZE=16   # 更大批次：全量更快、单文件迭代更慢
cmake -S . -B build -DAURORA_UNITY_BUILD=ON -DAURORA_TEST_OPT_LEVEL=2      # 叠加测试 -O2
```

## 5 强制缓存变量（三方库源码构建内部）

FreeType 与 HarfBuzz 均从仓库内置源码（`third_party/freetype`、`third_party/harfbuzz`）经 `add_subdirectory` 编入 `aurora` 静态库（断网可构建、版本确定）。内置 HarfBuzz 已剔除上游 `test/` 目录下的 subset/layout 校验数据（含超 Windows `MAX_PATH` 的文件名），仅保留测试夹具 `test/api/fonts/NotoColorEmoji.subset.multiple_size_tables.ttf`；避免未开启 `core.longpaths` 的 Windows 首次检出或同步失败，构建与测试均不依赖被移除的数据。构建顺序 `zlib` → `libpng` → `freetype` → `harfbuzz`：libpng 以 `find_package(ZLIB REQUIRED)` 取内置 zlib（`cmake/AuroraThirdParty.cmake` 预置 cache + 同名 ALIAS 接入，见其注释），freetype 以 `find_package(PNG)` 取内置 libpng；harfbuzz 在 `if (TARGET freetype)` 时自动开启 `HB_HAVE_FREETYPE`（提供 `hb-ft.h` 并链接 freetype）。aurora 直接 `target_link_libraries(aurora PUBLIC freetype harfbuzz)`，文本 shaping 由 HarfBuzz（`hb_shape` + `hb_ft_font`）完成，故 FreeType 自身保持 `FT_DISABLE_HARFBUZZ=ON`（standalone，避免别名耦合）。

**PNG 链（zlib + libpng）是 CBDT/CBLC 彩色位图字形的硬前提**：这类字体的彩色位图是内嵌 PNG（如 Noto Color Emoji），FreeType 需 `FT_CONFIG_OPTION_USE_PNG` 才能解码；禁用它则 `FT_LOAD_COLOR` 拿不到位图，静默回退到兼容外轮廓——彩色 emoji 渲染成单色文字色（CI 的 Linux 腿实锤过）。COLR 矢量彩色字形（如 Segoe UI Emoji）不依赖此链。GPU 彩色字形页统一为 RGBA8、上传字节零重排（原始 BGRA）并由片元 `.bgra` swizzle 还原——与 `FT_DISABLE_PNG` 的边界是职责分工：PNG 链负责解出 BGRA 位图，页格式与管线负责承载与混合；关闭 PNG 链则彩色位图解码不出，GPU 页无彩色输入可载。

以下变量由 Aurora 以 `CACHE BOOL "" FORCE` 强制设置，**普通消费者无需手动配置**：

| 变量 | 值 | 说明 |
|:---|:---|:---|
| `FT_DISABLE_BZIP2` | `ON` | 关闭 FreeType 的 bzip2 依赖 |
| `FT_DISABLE_PNG` | `OFF` | FreeType PNG 子模块开，取内置 `third_party/libpng` + `third_party/zlib`（CBDT 位图解码前提） |
| `FT_DISABLE_HARFBUZZ` | `ON` | FreeType 不自带 HarfBuzz |
| `BUILD_SHARED_LIBS` | `OFF` | 静态链接，消费者无需额外 DLL |
| `SKIP_INSTALL_ALL` | `ON` | libpng / freetype 的 install(EXPORT) 要求依赖目标同 export set，本仓不安装三方产物，整体跳过 |
| `ZLIB_BUILD_SHARED` | `OFF` | 内置 zlib 只出静态目标 `zlibstatic` |
| `ZLIB_BUILD_TESTING` / `ZLIB_INSTALL` | `OFF` | 内置 zlib：关测试与安装规则 |
| `PNG_SHARED` | `OFF` | 内置 libpng 只出静态目标 `png_static` |
| `PNG_TOOLS` / `PNG_TESTS` / `PNG_EXECUTABLES` / `PNG_FRAMEWORK` | `OFF` | 内置 libpng：关工具、测试、安装规则与 macOS framework 形态 |
| `HB_BUILD_SUBSET` | `OFF` | 关闭 HarfBuzz subset 库 |
| `HB_BUILD_RASTER` | `OFF` | 关闭 HarfBuzz raster 库 |
| `HB_BUILD_VECTOR` | `OFF` | 关闭 HarfBuzz vector 库 |
| `HB_BUILD_GPU` | `OFF` | 关闭 HarfBuzz GPU 后端 |
| `HB_BUILD_UTILS` | `OFF` | 关闭 HarfBuzz 命令行工具 |
| `HB_BUILD_GPU_DEMO` | `OFF` | HarfBuzz：关 GPU 演示（`AUTO` 也会探测，显式规定） |
| `HB_HAVE_CORETEXT` / `HB_HAVE_DIRECTWRITE` / `HB_HAVE_GDI` / `HB_HAVE_UNISCRIBE` / `HB_HAVE_GLIB` / `HB_HAVE_GRAPHITE2` / `HB_HAVE_ICU` / `HB_HAVE_CAIRO` / `HB_HAVE_GOBJECT` / `HB_HAVE_INTROSPECTION` | `OFF` | HarfBuzz 只保留核心 OpenType shaper + `hb-ft`，关闭全部平台/外部绑定后端（避免 macOS 默认 CoreText 造成跨平台差异） |
| `GLFW_BUILD_EXAMPLES` | `OFF` | GLFW（仅 `AURORA_BACKEND_GLFW=ON`）：关示例 |
| `GLFW_BUILD_TESTS` | `OFF` | GLFW：关测试 |
| `GLFW_BUILD_DOCS` | `OFF` | GLFW：关文档 |
| `GLFW_INSTALL` | `OFF` | GLFW：关安装规则 |

**三方库编译面裁剪**（在上述缓存开关之外，按本仓实际用到的能力剔除空 TU 与未用模块）：

- **Wuffs**：`AuroraCompression.cmake` 以 `WUFFS_CONFIG__MODULES` 启用模块化编译，仅开 `BASE / ADLER32 / CRC32 / DEFLATE / LZW / GIF / GZIP / ZLIB / PNG`，关闭 BMP/BZIP2/CBOR/JSON/NIE/TGA/WBMP 与 aux 层。
- **FreeType**：以 `FT_CONFIG_MODULES_H="aurora_ftmodule.h"` 指向生成的裁剪模块表，仅注册 `autofit / tt / cff / psaux / psnames / pshinter / sfnt / smooth / svg`；从目标剔除 BDF/PCF/PFR/Type1/Type42/CID/WinFNT/HVF/SDF/raster1 驱动源文件与全部 WIN32 下的 `ftver.rc`（`44 → 33` TU）。保留 `FT_DISABLE_BZIP2=ON`、PNG 链、SVG 渲染与 bzip2 公开桩。
- **HarfBuzz**：关闭全部平台/外部后端后，从 `harfbuzz` 目标剔除 CMake 无条件列出的空壳源文件（`hb-coretext* / hb-directwrite* / hb-gdi / hb-uniscribe / hb-glib / hb-graphite2 / hb-wasm-*`，`69 → 57` TU）。
- **zlib / libpng**：消费者不直接 include 其头文件；zlib 剔除 `gz*.c` 与 `compress.c` / `uncompr.c`（只留 inflate/deflate 内核与校验，`15 → 9` TU），libpng 维持完整读写路径（`png.c` 简化 API 引用写侧销毁符号，不拆写侧）。
- **libjpeg-turbo**：仅编译库源（跳过工具/测试 shim），并剔除关闭特性对应的算术编码模块 `jaricom/jcarith/jdarith`；`jmorecfg.h` 无条件启用 lossless，8/12/16 精度与 lossless 源必须保留（`101 → 98` TU）。
- **libwebp**：仅保留 `src/` 与 `sharpyuv/` 中实际链路（decode/encode/demux + SharpYUV），剔除 `src/mux/` 与 `demux/anim_decode.c`；按目标架构剔除 `_neon.c` / `_sse2|_sse41|_avx2` / `_mips*|_msa` 空桩（Apple 多架构按 `CMAKE_OSX_ARCHITECTURES` 保留全部切片，`123 → 86` TU，x86_64 口径）。不全局定义 `WEBP_HAVE_SSE2`（即使是 `=0`）：dsp 调度按 `defined(WEBP_HAVE_SSE2)` 判断，在 ARM 等无 SSE2 目标会引用已剔除的 SSE2 初始化桩；由 `cpu.h` 按 `__SSE2__` / `_MSC_VER` 自行判定。

GLFW 同口径自 `third_party/glfw` 源码构建，但仅在 `AURORA_BACKEND_GLFW=ON` 时经 `add_subdirectory(... EXCLUDE_FROM_ALL)` 引入并静态链接；默认 OFF 时链接产物不含 GLFW。

---

## 6 全局编译定义（非选项，固定注入）

| 宏 | 注入方式 | 作用域 | 说明 |
|:---|:---|:---|:---|
| `NOMINMAX` | `add_compile_definitions(NOMINMAX)` | 全局 | 抑制 `<windows.h>` 的 `min` / `max` 宏，保证 `std::min` / `std::max` 在 Windows 可用 |
| `_CRT_SECURE_NO_WARNINGS` | `target_compile_definitions(aurora PUBLIC …)` | 仅 MSVC | 抑制 MSVC 对 `std::fopen` 等 POSIX 函数的弃用警告 |
| `AURORA_BACKEND_*` | `target_compile_definitions(aurora PUBLIC …)` | 由 §3 开关控制 | 后端 feature 宏（HEADLESS 除外，见下行） |
| 无头后端 | 无 feature 宏（宏已删） | 恒编入 | 无头内存 / PNG 后端**恒编入、无开关**：测试套件与像素读回回退路径以 `HeadlessSurface` 为基底（大量测试 TU 直接引用），关闭它不存在受支持的构建组合。相关代码恒编入，消费端无从也无需判定该能力 |

除宏定义外，`aurora_setup_consumer_target`（`cmake/AuroraUtils.cmake`）经 `aurora_compiler_consumer_options`（`cmake/AuroraCompiler.cmake`）在 **MinGW** 下对全部消费者目标（demo / 测试 / 工具）追加 `-Wa,-mbig-obj`（实现见 `cmake/AuroraGNUTargets.cmake`）：MinGW 汇编器的 COFF 目标文件默认段数上限 65535 会被 Debug（`-g`）下的超大消费者 TU 击穿（实测已退役的 `demo_google_play.cpp` 达 33614 段，报 "too many sections" / "file too big"），该标志把上限放宽到 2^32 段，产物仍为标准 COFF，对链接器透明。**MSVC 撞的是同一枚上限，但撞点在 obj 写出器而非汇编器**（`cl` 无独立汇编步骤，经典 COFF 文件头的段数字段是 16 位），超限在 TU 编译末尾报 `fatal error C1128` 且不产出 obj，对位旗标是 `/bigobj`，见 §8 编译器行与 `cmake/AuroraMSVC.cmake`（触发 TU、CI 定年与本机段数读数就地记在那段注释里）。clang-cl 按同一枚 COFF 布局写 obj，实测未撞上限（CI `windows-llvm` Debug 腿与 MinGW 腿同绿），不注入。`AURORA_ENABLE_COVERAGE` 的 GCC 分支出于同一原因亦注入（见 §4 约束）。

---

## 7 运行时 / 测试环境变量

以下变量不进入编译，在运行测试 / demo 时被 `std::getenv` 读取；标「库内」的行是**产品运行期**读取的桌面会话证据（不是测试开关），由桌面环境自身写入，本库只读不写。

| 变量 | 取值 | 作用 |
|:---|:---|:---|
| `AURORA_GOLDEN_DIR` | 目录路径 | golden 真值目录；缺省为 `tests/golden` |
| `AURORA_UPDATE_GOLDEN` | 非空（如 `1`） | 把当前渲染覆盖为新的 golden（首次生成 / 主动更新真值）；像素 golden 与 `utest_offscreen` 的逻辑快照基准（`tests/golden/logical_snapshots.json`）共用此变量 |
| `AURORA_GOLDEN_MAX_DIFF` | 整数 | 像素最大允许色差阈值（软件逐位红线的显式放松开关；GPU 容差层 `golden::compare_gpu_tolerance` 不读此旋钮，容差带逐场景申报，见 [`specification/03-layout-render.md` §8.4.2](specification/03-layout-render.md#842-golden-测试的共享设施)） |
| `AURORA_GOLDEN_MAX_PIXELS` | 整数 | 允许不一致像素数上限（同上，仅 `compare_or_update` 族读取） |
| `AURORA_REPO_ROOT` | 目录路径 | 测试框架仓库根定位的显式锚点（`tests/framework/isolation.cpp`）。缺省先按可执行文件位置、再按 cwd 逐级上溯找 `codespec/`+`CMakeLists.txt`；runner 构建 / 安装于仓库外（如 WSL home 目录构建 `/mnt/c` 源码仓）时上溯必然落空，用本变量指向仓库根即可，值须形如仓库根，否则忽略回落自动查找 |
| `AURORA_LIVE_X11` / `AURORA_LIVE_WAYLAND` | 非空（如 `1`） | 后端**真机**单测用例的显式选择加入开关（`utest_x11_surface` / `utest_wayland_surface`）：未置时该用例走 `AURORA_TEST_SKIP` 桩，置了才连接真实 X server / 合成器并创建真实窗口断言端到端接线。默认关闭的原因与探针同源——需要桌面会话、非确定且会动用户屏幕，不进无头 CTest |
| `AURORA_LIVE_ATSPI` | 非空（如 `1`） | Linux AT-SPI2 桥**真机**单测用例（`utest_atspi_bridge.live_embed_handshake_and_teardown`）的选择加入开关：置了才连真实会话总线走完整 dlopen + `Socket.Embed` 握手；未置走 `AURORA_TEST_SKIP` 桩。外部客户端视角（libatspi 逐检查项比对）由探针 `aurora_verify_atspi` 把关，见 [`specification/08-tooling.md` §7.5](specification/08-tooling.md#75-真机验收探针toolsverify) |
| `AURORA_E2E_EXPECT` | 逗号分隔的后端短名（如 `win32,glfw`） | E2E（`etest_`）用例的**期望后端集**：由编排方声明「在本运行环境里这些后端**必须**可用」。声明了却在建窗或读回时不可用 → 判**失败**（环境或构建配置漂移，必须修）；未声明而不可用 → 走 `AURORA_TEST_SKIP`。未设置即空集，本地开发一律跳过、行为与普通 skip 桩无异。短名取自 `e2e::backend_name()`（`auto` / `headless` / `win32` / `d3d11` / `glfw` / `x11` / `wayland` / `wgpu`），大小写与首尾空白不敏感。注意期望集的语义是「期望**可读回**」而非「期望能建窗」：建窗成功但 `Surface::data()` 为 `nullptr`（如该后端的读回受 `AURORA_ENABLE_DEBUG` 门控而本构建未生效）同样计入不可用。CI 各作业按**实际编译的后端面**逐作业声明（工作流矩阵字段注入本变量），纯 Headless 编译面的作业刻意留空——零覆盖是声明的事实而非疏漏，逐作业口径见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)「CI 作业口径」 |
| `AURORA_E2E_METRICS_FILE` | 文件路径 | E2E golden 容差层的度量 artifact 通道：置定时逐用例追加一行 JSONL（差异像素数 / 最大单通道差 / 帧与基线尺寸 / 容差与预算及判定 / 失败帧 PNG 路径），供 CI 上传与容差预算校准；未置不写，写失败不影响用例结果。见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) |
| `AURORA_E2E_OS_INPUT` | `1`/`on`/`yes`/`true`（大小写不敏感） | OS 级输入注入通道（真机增强层 `tests/e2e/etest_os_input.cpp`）的选择加入开关：未置时该用例组为 skip 桩；置了才执行真实注入（Windows SendInput / PostMessage、Linux XTest、macOS CGEvent——后者另须 TCC「辅助功能」授权，未授权时该用例带原因 skip 并指向默认证据探针 `aurora_verify_macos_os_input`）。SendInput 是全局注入无法定向，置位后须以**独立 ctest 调用**独占执行（`ctest -L e2e -R etest_os_input`），不与默认并行混跑；锁定 / 非交互桌面下以 `no_interactive_desktop` 明确原因 skip。见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) |
| `NO_AT_BRIDGE` | 非 `0` 即生效 | GNOME 惯例的显式免提开关：置位后 Linux AT-SPI2 桥 `create()` 恒返回 `nullptr`，不碰 libdbus / 总线，无障碍路径整体退出 |
| `AT_SPI_BUS_ADDRESS` | D-Bus 地址串 | 无障碍总线地址显式直给（跳过 `org.a11y.Bus.GetAddress` 查询），用于非常规桌面 / 测试注入；置了但地址无效仍按降级处理 |
| `XDG_CURRENT_DESKTOP`（库内） | 桌面会话标识，惯例为冒号分隔（如 `GNOME`、`KDE`、`ubuntu:GNOME`） | **主题风格轴的第二枚证据**：`desktop_environment()`（`window/platform.h`，实现体在 `src/aurora/theming/detail/theme_probe.cpp`）逐段折小写做子串匹配，**KDE 先于 GNOME** 判定。仅 Linux / BSD 分支读取；Windows / macOS / WASM / Android / 无头恒不读（它们的外壳证据在 `platform().kind` 那一轴）。口径与判据表见 [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5 |
| `DESKTOP_SESSION`（库内） | 会话名（如 `plasma`、`gnome`、`gnome-classic`） | `XDG_CURRENT_DESKTOP` 未置或不含可识别段时的**次级证据**，同一套匹配规则。两段都非空却一个也不认识 → `Other`；两段皆缺 → `Unknown`（探测**没有失败态**，`Unknown` 与 `Other` 分列）。风格解算侧只在进程内读一次（`Theme::default_style()` 的静态局部量），改环境变量须重启应用；本库的 `os_color_scheme()` 相反，每次现读 |
| `AURORA_INSPECTOR_PORT` | 1–65535 | `aurora_mcp` 的 `live_*` 工具与 E2E 客户端 `aurora_e2e_client` 连接运行中应用的默认端口；缺省 `6280`（与 `InspectorServer::start()` 默认值一致）。`aurora_mcp` 单个工具调用可用 `session` 入参（`"6280"` 或 `"127.0.0.1:6280"`）覆盖；`aurora_e2e_client` 可用 `--port` 覆盖。**同为 demo 侧的启动开关**：`demo_common.h` 的 `run_demo` 检测到该变量（值非空）即随 demo 启动 `InspectorServer`，未设置不启动；值非法按未声明回落默认（脏值不截断）。两侧各自独立解析同一变量，天然对齐。主机恒为回环，见 [`specification/08-tooling.md` §5.4](specification/08-tooling.md#54-mcp-如何连到运行中的应用)–5.5 |

> CTest 默认 CWD = `build/`，故依赖相对路径的 golden / fixture 测试以仓库根为基准：测试框架启动时统一把 cwd 切换到仓库根（`tests/framework/test_main.cpp` 的 `isolation::setup()`），故 `ctest` 下直接可跑，无需为各用例单独设置 `WORKING_DIRECTORY`（原 14 条 `WORKING_DIRECTORY` 白名单已移除）。

---

## 7.1 `aurora_test_runner` CLI

测试框架的命令行接口（实现于 `tests/framework/test_main.cpp`）。CTest 用例默认以 `--run=<stem>` 单文件粒度调用。

| 参数 | 作用 |
|:---|:---|
| `--run=<suite>` | 只执行指定套件的用例（套件名恒等于测试文件 stem） |
| `--filter=<substr>` | 按用例全名 `Suite.Case` 的子串过滤 |
| `--list` | 列出已注册用例后退出；每行 `Suite.Case` |
| `--format=<fmt>` | 仅对 `--list` 生效：`cases`（默认）或 `suites`（每行一个套件名，供 `registry_integrity` 比对） |
| `--verbose` | 额外输出用例诊断笔记 |
| `--report=<path>` | 结果报告落盘：扩展名 `.xml` → JUnit XML，其余 → JSON；超时同样写入（已完成的部分结果） |
| `--shuffle[=<seed>]` | 打乱用例顺序（暴露顺序依赖）；带种子可复现 |
| `--repeat=<n>` | 把选中集合跑 n 轮（暴露状态泄漏；报告里用例名带 `#轮次`） |
| `--timeout=<ms>` | 本轮总时限。看门狗到点先写报告、再以退出码 `3` 结束（协作式：进程内无法强杀死循环线程）；CTest 侧不设 `TIMEOUT` 属性，etest_ 用例的进程级兜底即由 `AURORA_E2E_TIMEOUT_MS` 注入的本参数承担 |
| `--selftest` | 执行框架内建自检（synthetic 用例，不消费注册表） |
| `-h` / `--help` | 显示帮助 |

框架内部参数（由死亡测试自行拼装，人工不必使用）：`--death-child=<站点键>` 让本进程以死亡测试子进程身份重跑同一用例；
`--death-capture=<file>` 指定子进程把 stderr 接管到哪个采集文件（子进程自行 `freopen`，命令行里因此不需要任何 shell 重定向）。

退出码协议：

| 码 | 含义 |
|:---|:---|
| `0` | 全部通过（Skipped 不计失败） |
| `1` | 至少一个用例失败 |
| `2` | CLI 参数错误、筛选结果为空（含「文件漏写注册宏」）、或报告无法写入 |
| `3` | 超时（看门狗触发；已完成的用例结果仍写入 `--report`） |

---

## 8 标准 CMake 变量

| 变量 | 默认值 | 说明 |
|:---|:---|:---|
| `AURORA_SOURCE_DIR` | Aurora 源码树根（顶层 `CMakeLists.txt` 设置，`CACHE INTERNAL`） | 本仓源码树根；子项目安全版 `CMAKE_SOURCE_DIR`——Aurora 内部指向自身源码树的路径一律经它表达（约定与理由见 §9.5） |
| `CMAKE_BUILD_TYPE` | `Release`（若未设） | 常规构建默认 Release；覆盖率 / ASan 开关会自行清除其中的 `-O3` / `-Os` / `-DNDEBUG` |
| `CMAKE_CXX_STANDARD` | `20` | 强制 C++20（`CMAKE_CXX_STANDARD_REQUIRED ON`，`CMAKE_CXX_EXTENSIONS OFF`） |
| 生成器 | — | 推荐 `Ninja`（空转 / 增量调度远快于 Make）；Make 仍支持。GLFW / D3D11 后端链接依赖对应工具链的 `lib-*` 目录 |
| 编译器 | — | GCC / Clang / MSVC（Visual Studio 2022 x64，经 vcvars / VsDevShell 提供 `cl`）均为受支持工具链。MSVC 注记：源码为 UTF-8，构建系统自动加 `/utf-8`；`/bigobj` 同处全局注入（放宽 obj 的 COFF 段数字段，触发面与代价见 §6 末段与 `cmake/AuroraMSVC.cmake` 注释），它不是 usage requirement，装走的库与消费者无需携带；`/FS` 亦同处注入（并行 `cl` 共写同一 `.PDB` 的串行化开关——VS 生成器由 MSBuild 自动加、Ninja 生成器不加，`Ninja Multi-Config` 的 Debug `/Zi` 边并发时直接报 C1041；被 sccache 等启动器包住时 `/FS` 仍不够，`/Z7` 可解但会牵动 `CMP0141`，CI 最终没走这条路，见 [`ARCHITECTURE.md`](ARCHITECTURE.md#144-ci-执行层) §14.4）；项目统一告警 `-Wall -Wextra -Wpedantic -Werror`（告警即错误）仅注入 GCC/Clang 目标；MSVC 分支为默认 `/W3` 面加 `/WX`（同口径，MSVC 全消费者面零 C 告警已经本机 VS18 实测；`jpeg_turbo_codec.cpp` 刻意 `/EHa` 与目标 PCH 的 `/EHsc` 不一致会报 C4652，已对该 TU 关闭预编译头消除；该 `/EHa` 与关 PCH 的门控取「MSVC 前端」而非仅 MSVC 编译器——clang-cl 对 `/EHsc` 内含 `/EHc`（假定 extern "C" 不抛）的落实比 MSVC 激进，会把 extern "C" 帧按 noexcept 区域处理，JPEG 错误回调经 libjpeg C 帧抛出的 C++ 异常被跳过本该匹配的 catch 直接外逸（实测 23.1.6，5 个图像测试报 unexpected non-standard exception；MSVC 下该假设仅作用于优化器、Debug `/Od` 侥幸可用）；驱动层提示 D9025 无抑制手段且 `/WX` 不将其升为错误），经 `aurora_compiler_library_warnings` 单一来源注入 aurora 库与全部消费者目标（测试 / 工具 / demo / 验收探针 / 消费者 PCH 锚点；`aurora_json` / `aurora_inspector_server` / `gen_i18n` 同口径接入）；测试 runner 另因 GCC 16 `std::variant` / `std::optional` 联合存储析构路径的 `-Wmaybe-uninitialized` 分析器误报（TU 内 pragma 不可抑制，实证与理由见 `cmake/AuroraTestRunner.cmake`）在目标级关闭该告警组，库目标保持全武装；`-ffp-contract=off` 的 MSVC 等价为 `/fp:precise`。**`-Werror` / `/WX` 没有独立开关**：它硬编码在 `cmake/AuroraCompiler.cmake` 的 `aurora_compiler_library_warnings()`（库与全部消费者目标经 `aurora_compiler_consumer_options()` 共用），不存在 `AURORA_ENABLE_WERROR` 之类的 `-D` 旋钮，也不随 `CMAKE_BUILD_TYPE` 或插桩构建放宽（插桩只改 `-O` / 插桩旗标，不改告警面）；第三方目标统一 `-w` / `/w` 抑制，不参与告警面。需要临时诊断本地构建时只能经 `CMAKE_CXX_FLAGS` 追加覆盖（属本地临时手段，不入库、不改变 CI 门禁口径） |

---

## 9 安装与 find_package（消费端集成）

Aurora 以静态库交付，并提供 `find_package(Aurora)` 消费端集成。安装产物布局（前缀 `<PREFIX>`）：

```text
<PREFIX>/include/aurora/...        # 公共 API 头（aurora.h 入口）
<PREFIX>/include/freetype2/...     # FreeType 头
<PREFIX>/include/harfbuzz/...      # HarfBuzz 头
<PREFIX>/lib/libaurora.a           # 主静态库
<PREFIX>/lib/libfreetype.a         # 随附 FreeType 静态库（Debug 安装为 libfreetyped.a / freetyped.lib）
<PREFIX>/lib/libharfbuzz.a         # 随附 HarfBuzz 静态库
<PREFIX>/lib/cmake/Aurora/AuroraConfig.cmake         # 包配置（定义导入目标）
<PREFIX>/lib/cmake/Aurora/AuroraConfigVersion.cmake
```

随附 FreeType 自带调试后缀：单配置 Debug 安装的库名为 `freetyped.lib` / `libfreetyped.a`，而 `aurora` 与 `harfbuzz` 不加后缀。`AuroraConfig.cmake` 因此按「发布态优先、调试态兜底」枚举 FreeType 候选库名，两类安装产物都可直接 `find_package(Aurora)`，消费者无需按构建类型改配置或手工补库名副本。CI 的 `install-consumer` 作业覆盖 Release 安装产物；Debug 安装产物的消费端由 `installed_consumer` 探针（安装 → 配置 → 编译 → 运行全流程，不做任何人工改名）验证。

### 9.1 安装

```powershell
cmake --install build --prefix <PREFIX>     # 或 CMAKE_INSTALL_PREFIX
```

安装规则由 `cmake/AuroraInstall.cmake` 提供（采用**手写 `AuroraConfig.cmake`**，不依赖三方自带的 export 集，以避免整图导出冲突与 `ZLIB::ZLIB` 等跨工程引用失效）。

### 9.2 消费端用法

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(Aurora REQUIRED)               # 指向 <PREFIX>/lib/cmake/Aurora
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE Aurora::aurora)
```

`AuroraConfig.cmake` 定义导入目标（全部 `STATIC IMPORTED`，路径相对安装前缀解析，不依赖绝对路径硬编码）：

| 导入目标 | 含义 |
|:---|:---|
| `Aurora::aurora` | 主静态库：携带 `cxx_std_20`、公开 include、`AURORA_BACKEND_*` 等 feature 宏，以及下列传递依赖 |
| `freetype` | 随附 FreeType 静态库 |
| `harfbuzz` | 随附 HarfBuzz 静态库 |

`Aurora::aurora` 自动传递链接：`freetype` + `harfbuzz` + zlib（FreeType 解压字体表需要，尽力定位；找不到则跳过）+ `winpthread` / `pthread`（HarfBuzz 内部互斥，MinGW 下为 `winpthread`）+ Win32 系统库（`user32 gdi32 shell32 ole32 uuid imm32 dwmapi advapi32`，仅 `WIN32`；`dwmapi`/`advapi32` 供 CSD 能力探测与 `os_color_scheme` 注册表读取）+ 网络系统库（`WIN32`：`ws2_32` 供 `aurora::net` 传输层、`winhttp` 供系统代理采集腿、`bcrypt` 供系统熵源 `aurora::net::default_random_source()`（`BCryptGenRandom`；它与 TLS 无关，故挂在顶层而非 `cmake/AuroraNetTls.cmake` 的 provider 块内——那一条只在系统栈缺省装配时才链，而随机面是 WebSocket 掩码、multipart 边界与链路标识的共同底座，本批从可选 TLS provider 的链接面升入基础链接库）、`secur32 crypt32` 供 Schannel TLS 后端（握手与记录层 / 证书链与 DN 文本 / SPKI 摘要），两枚只在「系统栈缺省装配」时挂上，provider 形态改由导入目标 `aurora::net::tls` 传导；`APPLE`：`-framework SystemConfiguration` 与 `-framework CoreFoundation` 供同一采集腿的动态存储读取、`-framework Security` 与 `-framework CoreFoundation` 供 SecureTransport TLS 后端，均与渲染后端开关无关）。消费者**无需**手动 `find_package(FreeType)` / `find_package(HarfBuzz)`。

### 9.3 feature 宏导出约定

安装期将编译期生效的 `AURORA_BACKEND_*` 与全局 `NOMINMAX` 收集进 `AURORA_EXPORTED_DEFINES`，由 `Aurora::aurora` 的 `INTERFACE` 编译定义导出，使消费者以与库**完全一致**的宏集编译 `aurora.h`（避免 ODR / 剪裁不一致）。新增 feature 宏时须同步本段与 `CMakeLists.txt` 的收集列表。

`AURORA_ENABLE_PROFILING` / `AURORA_ENABLE_TRACING` 亦为 PUBLIC feature 宏，但导出策略特殊：

- `AURORA_ENABLE_PROFILING=ON`（显式强制）→ 宏对全部配置生效，写入 `AURORA_EXPORTED_DEFINES`；
- `AURORA_ENABLE_PROFILING=AUTO` → 宏由生成器表达式按**构建配置**决定，安装期无法用单一值表达，故**不导出**；消费者若需插桩接口，自行 `-DAURORA_ENABLE_PROFILING` 或安装 `=ON` 的构建；
- `AURORA_ENABLE_TRACING=ON` → 写入 `AURORA_EXPORTED_DEFINES`（其隐含的 PROFILING 亦被强制为 `ON`，一并导出）。

**下游性能脚手架不依赖上述导出**：恒开订阅门面 `include/aurora/perf/frame_monitor.h` 编在库内，消费者只需链接预编译库即可注册帧回调、命名指标与读取结构化快照，**无需重编库、无需 `AURORA_ENABLE_PROFILING` 宏、也不要求安装产物导出该宏**。安装态可用性契约由 `tools/verify/installed_consumer/` 的独立消费工程验证（`cmake --install` → `find_package(Aurora)` → 编译链接 → 运行），深度作用域插桩仍按 §4.1 的编译期归零口径使用。

### 9.4 最小验证示例

最小消费端验证由 CI 的 `install-consumer` job 承担：`cmake --install` 后，在工作流内联生成一个仅含 `CMakeLists.txt`（`find_package(Aurora REQUIRED)` + 链接 `Aurora::aurora`）与 `main.cpp`（[`GUIDELINE.md`](GUIDELINE.md#1-最小可用界面) §1 最小配方：`Scene::render_to_png` 出 PNG）的临时工程，端到端验证 `find_package` + 静态链接（含 FreeType / HarfBuzz 传递依赖）在目标工具链上工作。配方：

```powershell
cd consumer
cmake -S . -B build -DCMAKE_PREFIX_PATH="<PREFIX>"
cmake --build build
./build/consumer.exe          # 输出 hello.png
```

> 消费端生成器须与安装库的生成器 / 工具链一致。

### 9.5 源码树消费（add_subdirectory）

**何时用源码树而非安装产物**：同机开发、需要联调 / 步进框架源码、或希望框架与下游共享同一份构建与编译缓存时，用 `add_subdirectory` 直接挂 Aurora 源码树；交付 / 分发 / CI 场景仍走 §9.1–§9.4 的安装产物 + `find_package`。

**最小可用写法**（下游顶层 `CMakeLists.txt` 片段）：

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app CXX)

# ① 先以缓存变量钉死 Aurora 的产物 / 门禁开关（默认 OFF，显式书写免受既有缓存影响）
set(AURORA_BUILD_TESTS OFF CACHE STRING "" FORCE)   # OFF / UNIT / ALL
set(AURORA_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_CLANG_FORMAT OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_CLANG_TIDY OFF CACHE BOOL "" FORCE)
set(AURORA_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_CCACHE OFF CACHE BOOL "" FORCE)

# ② 再挂源码树；第二参数给独立构建子目录，避免 Aurora 产物散进下游构建根
add_subdirectory(<aurora 源树> <构建子目录>)

add_executable(my_app main.cpp)
aurora_setup_consumer_target(my_app)      # 可选再追加若干 PRIVATE include 目录
```

**① 为什么必须写在 `add_subdirectory` 之前**：`option()` 只在缓存变量**尚不存在**时写入默认值，先用 `set(... CACHE BOOL ... FORCE)` 预置后，Aurora 侧的 `option()` 即退化为读取；写在之后则无效——那时 ON 已进缓存，且相关目标（测试 runner、demo、lint / format / docs）已被加入构建面。

| 开关 | 默认 | 子项目下保留默认的下场 |
|:---|:---|:---|
| `AURORA_BUILD_TESTS` | `OFF` | 不建 runner、不注册任何 `check_*` 静态门禁（下游 CTest 空跑，§2） |
| `AURORA_BUILD_DEMOS` | `ON` | 每组件一个 demo 可执行（`EXCLUDE_FROM_ALL`，但仍占 configure 与目标面，§2.1） |
| `AURORA_ENABLE_CLANG_FORMAT` | `ON` | 多出 `format` / `format-check`，工作目录为 Aurora 源码树（§4.7） |
| `AURORA_ENABLE_CLANG_TIDY` | `ON` | 多出 `lint` / `lint-fix`；runner 读的是下游构建根的 `compile_commands.json`，覆盖面随之扩到下游 TU，并把 `lint-findings.json` 写进下游构建根（§4.5） |
| `AURORA_BUILD_DOCS` | `ON` | 多出 `docs`（`EXCLUDE_FROM_ALL`，缺 doxygen 时自动跳过，§2） |
| `AURORA_ENABLE_CCACHE` | `ON` | Aurora 目录作用域内的 `CMAKE_{C,CXX}_COMPILER_LAUNCHER` 被换成 ccache 启动器（§4.3） |

其余开关保持默认即可，需要时按 §10 速查表逐项覆盖。

**`aurora_setup_consumer_target(<tgt> [额外私有 include 目录...])`**：由 `cmake/AuroraUtils.cmake` 提供（§1.1、§6），对已存在的目标一次性完成——`target_link_libraries(... PRIVATE aurora)`（PUBLIC 传递头目录 / feature 宏 / 版本定义）、`CXX_STANDARD 20`、复用消费者共享 PCH（经 `cmake/AuroraPCH.cmake` 的 `aurora_pch_reuse` → `REUSE_FROM aurora_consumer_pch`，§2.2；`AURORA_PCH_ENABLED` 为假时自动跳过）、项目统一告警、MinGW 下 `-Wa,-mbig-obj`（编译/链接旗标经 `cmake/AuroraCompiler.cmake` 分发到 `cmake/AuroraGNUTargets.cmake`）；尾随参数作为额外 PRIVATE include 目录。demo / 测试 / 工具与下游目标走同一条路径，不要自行拼这套旗标。

> §6 的 `NOMINMAX` 是 Aurora 顶层 `add_compile_definitions`，作用域只到 Aurora 目录及其子目录，不会传播到下游目录；Windows 下游须自行声明。

**`AURORA_SOURCE_DIR` 约定**（登记见 §8）：

- **定义**：顶层 `CMakeLists.txt` 在 `project()` 之后设置 `AURORA_SOURCE_DIR`，值恒为 Aurora 源码树根。
- **用法**：Aurora 内部一切「指向自身源码树」的路径一律经它表达——生成器的 `codespec/errors.toml`、生成产物 `include/aurora/core/error_codes.gen.h`、`tools/check` 脚本、`third_party/` 下的源码路径等。新写的 `cmake/` 模块继续沿用该约定，不要回退到 `CMAKE_SOURCE_DIR`。
- **为什么不用 `CMAKE_SOURCE_DIR`**：Aurora 作为子项目时它指向**下游**根，上述路径全部指错，生成器与 custom command 落不到任何规则上（ninja 报 `error_codes.gen.h missing and no known rule to make it`）。
- **为什么是 `CACHE INTERNAL`**：本仓定义的函数 / 宏（如 `cmake/AuroraUtils.cmake`、`cmake/AuroraTools.cmake` 中的 `aurora_*`）在下游目录作用域被调用时，普通目录变量已不可见；缓存条目不受目录作用域限制，取值恒可用。
- **第三方源码例外**：`third_party/freetype/CMakeLists.txt` 仍用 `CMAKE_SOURCE_DIR`（仅用于拼 `third_party/freetype/builds/cmake/iOS.cmake` 与 in-source 构建守卫），`third_party/glfw/CMakeLists.txt` 据此判定 `GLFW_STANDALONE`（子项目下为非独立，正是期望值）。二者属三方源码，不做改动。

---

## 10 快速参考（速查表）

```text
# 产物开关（默认一律 OFF：本仓经 CMakePresets.json 与 CI 显式打开；下游消费零配置）
-D AURORA_BUILD_DEMOS=ON|OFF                  # demos（默认 OFF）
-D AURORA_BUILD_TESTS=OFF|UNIT|ALL          # CTest（默认 OFF；UNIT = 单元 + 集成，ALL 再加真实后端 E2E；OFF 时门禁与用例全部不注册）
-D AURORA_TEST_SHARDS=<N>                     # 测试 runner 分片数（默认 1 = 单 runner；显式开启：cmake --preset ninja-shards = 4 片）
-D AURORA_TEST_OPT_LEVEL=auto|none|0-3        # 测试用例 TU 优化级别（默认 auto = 优化构建 -O1 / Debug 维持 -O0；消费者 PCH 门下不注入；none = 跟随构建类型）
-D AURORA_E2E_TIMEOUT_MS=<ms>                 # etest_ 用例看门狗超时（仅 ALL 档构建；默认 60000）
-D AURORA_BUILD_INSPECTOR_SERVER=ON|OFF       # Inspector HTTP 服务器（默认 OFF）
-D AURORA_BUILD_VERIFY_TOOLS=ON|OFF           # 真机验收探针 tools/verify/（默认 OFF，EXCLUDE_FROM_ALL）
-D AURORA_BUILD_DOCS=ON|OFF                   # Doxygen docs 目标（默认 OFF，EXCLUDE_FROM_ALL；缺 doxygen 自动跳过）
-D AURORA_DOXYGEN_EXECUTABLE=<路径>           # PATH 上没有 doxygen 时显式指定

# 后端开关（= feature 宏，PUBLIC 传播）；未指定时按平台 / 依赖探测自动取值，见 §1.3
-D AURORA_BACKEND_WIN32=ON|OFF      # Win32/GDI（Win 默认 ON，否则 OFF）
-D AURORA_BACKEND_D3D11=ON|OFF      # D3D11 GPU 上屏（Win 且三枚系统库链接探针通过时 ON，否则 OFF）
-D AURORA_BACKEND_GPU_WGPU=ON|OFF   # wgpu GPU 栅格（默认 OFF，刻意不探测；需 Rust 工具链 + libclang，见 §3.8）
-D AURORA_BACKEND_GLFW=ON|OFF       # GLFW/OpenGL（内置源码 + OpenGL 可用时 ON，否则 OFF）
-D AURORA_BACKEND_X11=ON|OFF        # X11/Xlib（libX11 + XFIXES 在场时 ON，否则 OFF）
-D AURORA_BACKEND_WAYLAND=ON|OFF    # 原生 Wayland（pkg-config 三件套 + wayland-scanner + xdg-shell XML 齐备时 ON，否则 OFF）
-D AURORA_BACKEND_MACOS=ON|OFF      # macOS（Apple 默认 ON，否则 OFF；Apple 上关闭 FATAL，见 §3）
-D AURORA_BACKEND_WASM=ON|OFF       # WebAssembly（Emscripten 默认 ON，否则 OFF）
-D AURORA_ENABLE_WASM_PTHREADS=ON|OFF   # WASM -pthread 真并行线程池（默认 OFF，刻意不按平台自动开；仅 Emscripten；纯构建标志不注 feature 宏；宿主页面须 COOP/COEP，见 §4）
-D AURORA_ENABLE_AUDIO=ON|OFF       # 内置音频设备后端（默认 ON；图 API 恒编译，关闭=静默模式）
-D AURORA_ENABLE_AUDIO_WASAPI=ON|OFF   # WASAPI 音频（依赖 ENABLE_AUDIO=ON；Win 默认 ON，否则 OFF）
-D AURORA_ENABLE_AUDIO_ALSA=ON|OFF   # ALSA 音频（依赖 ENABLE_AUDIO=ON；Linux 默认 ON，否则 OFF；dlopen 零构建依赖）
-D AURORA_ENABLE_AUDIO_COREAUDIO=ON|OFF   # CoreAudio 音频（依赖 ENABLE_AUDIO=ON；Apple 默认 ON，否则 OFF；AudioQueue + 两枚系统 framework）
-D AURORA_ENABLE_AUDIO_WEBAUDIO=ON|OFF   # Web Audio 音频（依赖 ENABLE_AUDIO=ON；Emscripten 默认 ON，否则 OFF；推式环零导出）
-D AURORA_ENABLE_STORAGE_SQLITE=ON|OFF   # SQLite 存储后端（third_party/sqlite 在库时 ON，否则 OFF；存储门面与 Memory/Filesystem 恒编译）
-D AURORA_ENABLE_WEBVIEW=ON|OFF     # WebView 控件（默认 ON；公共模块恒编译，运行期探测不到引擎即占位降级；PRIVATE 宏不传播）
# WebView2 引擎（Windows）无 -D 旋钮：由 ENABLE_WEBVIEW=ON ^ WIN32 推导注入（运行期绑定）
# WebKitGTK 引擎（Linux）无 -D 旋钮：由 ENABLE_WEBVIEW=ON ^ LINUX 推导注入（dlopen，零构建依赖）
# WKWebView 引擎（macOS）无 -D 旋钮：由 ENABLE_WEBVIEW=ON ^ APPLE 推导注入（系统 WebKit 框架直链）
-D AURORA_ENABLE_IMAGE_JPEG=ON|OFF  # JPEG 解码 libjpeg-turbo（third_party 在库时 ON，否则 OFF；内部宏）
-D AURORA_ENABLE_IMAGE_WEBP=ON|OFF  # WebP 解码 libwebp（同上；Clang + Windows 另给 SSE4.1/AVX2 dispatch TU 补目标特性）
-D AURORA_ENABLE_IMAGE_PNG=ON|OFF   # PNG/GIF 解码 wuffs（同上）
-D AURORA_ENABLE_NET_TLS_MBEDTLS=ON|OFF   # 内置 mbedTLS（无系统栈的平台且 third_party 在库时 ON；Win/macOS 默认 OFF）

# 插桩（COVERAGE 与 ASAN 互斥；三枚一律默认 OFF，不做自动探测）
-D AURORA_ENABLE_COVERAGE=ON|OFF         # gcov / llvm-cov（默认 OFF）
-D AURORA_ENABLE_ASAN=ON|OFF             # ASan/UBSan（默认 OFF）
-D AURORA_ENABLE_PROFILING=AUTO|ON|OFF   # 渲染插桩（默认 AUTO）
-D AURORA_ENABLE_TRACING=ON|OFF          # Chrome Trace（默认 OFF，隐含 PROFILING=ON）
-D AURORA_ENABLE_DEBUG=AUTO|ON|OFF       # 真实后端 DEBUG 能力（默认 AUTO，PUBLIC 宏）
# 测试注入点随 AURORA_ENABLE_DEBUG 裁切；SIMD 恒开；GLFW GPU 栅格随 AURORA_BACKEND_GLFW 恒编入
-D AURORA_ENABLE_CCACHE=ON|OFF           # ccache 编译缓存（PATH 上有可用 ccache 且非 MSVC 时 ON，否则 OFF）
-D AURORA_ENABLE_LLD=ON|OFF              # lld 链接器（GNU/Clang 家族且找得到 ld.lld 时 ON，否则 OFF）
-D AURORA_UNITY_BUILD=ON|OFF             # Unity/jumbo 构建（默认 ON；全量构建加速、单文件迭代变慢，见 §4.8）
-D AURORA_UNITY_BATCH_SIZE=<N>           # unity 批次大小（默认 8；仅 AURORA_UNITY_BUILD=ON 时生效）
-D AURORA_UNITY_TARGETS=<targets>        # 全局关闭时仍启用 unity 的目标名（分号分隔，如 aurora_test_runner）
-D AURORA_ENABLE_CLANG_TIDY=ON|OFF       # lint / lint-fix 目标（clang-tidy + python + runner 脚本齐备时 ON，否则 OFF）
-D AURORA_LINT_SHARD=0/6                 # TU 分片（默认空 = 全量一遍；CI 矩阵用，见 §4.5）
-D AURORA_ENABLE_CLANG_FORMAT=ON|OFF     # format / format-check 目标（能解析本仓 .clang-format 的可执行 + python + 脚本齐备时 ON，否则 OFF）

# 静态检查
cmake --build build --target lint        # 全量 lint（非 third_party，去重后计数）

# 安装 / 消费端
cmake --install build --prefix <PREFIX>
cmake -S app -B app/build -DAurora_DIR="<PREFIX>/lib/cmake/Aurora"

# 运行时（测试）
AURORA_GOLDEN_DIR=<dir> AURORA_UPDATE_GOLDEN=1 ./build/aurora_test_runner --run=utest_offscreen
AURORA_E2E_EXPECT=win32,glfw ./build/aurora_test_runner --run=etest_smoke_render   # 声明本环境期望可用的后端
```

