# CHG-170 CI 编译时间专项：缓存预算、demo 编译面与 unity 铺开

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-170 |
| 提出日期 | 2026-12-12 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | 只动 CI 编排、demo 聚合目标、unity 排除列表与耗时观测工具，不涉及公共 API 与覆盖矩阵（后续补齐 `AURORA_UNITY_BUILD` 缺省 ON / batch 8 / `AURORA_UNITY_TARGETS` 与 `toggles-windows` 腿，见 `cmake/AuroraUnity.cmake` 与 `.github/workflows/ci-matrix.yml`）：① `.github/workflows/ci.yml` 的 ccache 容量、demos 步、工件上传与新增的 `timing-report` 观测作业；② `cmake/AuroraDemos.cmake` 新增 `demos-smoke` 聚合目标与其选集；③ 仓库根 `CMakeLists.txt` 的 unity 排除列表补 `storage/fs_backend.cpp` / `sqlite_backend.cpp`；④ `tools/check/build_baseline.py` 增 ccache 与墙钟两段，并新增同目录的 `ci_time_report.py`；⑤ `codespec/ARCHITECTURE.md` §14.4、`codespec/BUILD_OPTIONS.md` §2.1 / §4.3 / §4.8、`codespec/specification/08-tooling.md` §8.2 的口径回写。作业名与矩阵腿数不变（新增 1 个纯观测作业）；unity 的腿清单同样不变——Windows / macOS 的铺开被实测挡回，见「unity」节。 |

## 动机

CI 墙钟只由最长腿决定，不由平均腿决定：一次 push 运行展开 27 个作业，实测全部在 6 秒内起跑（同一事件无排队），因此「全绿用时」≈ 最慢作业的用时 + 约 1 分钟收尾。两次代表性运行（2026-12-10 与 2026-12-12 的 push，均为 success）：

| 作业 | 墙钟 | 主要构成 |
|:---|:---|:---|
| `backends (macos-appkit-glfw)` | 82.6 / 67.7 min | 第一遍构建 26.9 + 探针 1.6 + 第二遍构建 29.5 + demos 4.8 + 两遍 ctest 1.6 + LLVM 安装 1.9 |
| `core (windows-msvc)` | 57.5 / 46.8 min | Release 31.8 + Debug 12.5（VS 多配置，无 ccache） |
| `core (linux-gcc-release)` | 24.4 / 48.0 min | 构建 28.3 + demos 18.2 |
| `core (windows-llvm)` / `(windows-mingw)` | 38.6 / 37.6 min | 单遍全量构建 |
| `backends (windows-d3d11-glfw)` | 37.3 min | 单遍全量构建 |
| `asan (ubuntu-gcc)` | 34.7 min | `-O0` 插桩全量构建 |

矩阵整体：p50 ≈ 68 min、p90 ≈ 99 min，历史最坏 322 min（失败重试）。同一作业在两次运行间可差 2 倍（`core (linux-gcc-release)` 24.4 → 48.0），说明耗时不是稳定量，而是「缓存命中与否」的开关量。

拆开看，三个结构性成因各自独立、可分别处置：

**其一，缓存预算被单一作业吃穿，最长腿因此常年冷构建。** 仓库 Actions 缓存配额 10 GB，当前 19 份缓存合计 9.96 GB，其中 `ccache-asan-ubuntu-gcc` 一份占 **6.70 GB**（67%）。`ccache-backends-macos-appkit-glfw` 与 `ccache-backends-windows-d3d11-glfw` 已不在缓存清单里——前者正是墙钟最长的腿：它每跑一次都从零编译 1250 条边（macOS 侧编译边合计 8321 s），缓存被 LRU 挤掉后无处复用。这不是「编译慢」，而是「每次都从零」。

**其二，消费者侧的编译面远大于库本身，而摊薄它的旋钮只开在三张轻腿上。** 本机冷构建（ccache 关、16 逻辑核）按边秒归组：测试用例 60.5%（unit 38.2 + integration 20.3 + e2e 1.4 + framework 0.6）、主库 21.2%、三方 10.7%、工具 5.0%、代码生成 1.7%、链接 0.6%——主库在 182 s 就全部编完，其后 310 s 全是消费者。CI 侧同构：`core (linux-gcc-release)` 的 demos 步 18.2 min，占该腿 48.0 min 的 38%；编译边 p95 70.7 s，top-20 慢边里 17 条是 demo。根因是每个消费者 TU 都要各自解析一遍 300+ 公共头组成的伞头，而 `AURORA_UNITY_BUILD`（Batch 16 实测：16 核墙钟 -73%、CPU -43%）当前只开在 `linux-gcc-debug`、`linux-clang-release` 与 `toggles (fast-build)` 三张轻腿；墙钟前十的腿（backends 三腿、core 的 Windows 三腿、macOS 两遍）全是逐 TU 编译。4 vCPU 的 runner 是饱和机器，收益按 CPU 口径收敛，仍约 -40% 墙钟。

**其三，每个腿都重付一遍同构的冷构建，而墙钟由最慢的那条腿决定。** 二十余条构建腿各编一份库 + runner 是覆盖面要求（不同宏组合各自出对象），不是浪费；但每条腿的单位成本可以一起降下来。反过来，只优化平均腿（比如 asan、coverage、install）对墙钟贡献为零——它们都在 35 min 以下，永远不在关键路径上。

三条成因对应三组动作：把缓存预算从「一份 6.7 GB 的 asan 缓存」改回「每腿各自可驻留」，把 unity 从三张轻腿铺到全部重腿，再把 demo 的全量编译面从三条腿收口到一条腿 + 每周兜底。

### 本机冷构建实测：阶段与模块

`measure` 预设（ccache 关、Release、gcc 16.1 + Ninja、16 逻辑核，WIN32 + D3D11 + GLFW + 音频 + 三枚图像解码 + SQLite + FreeType/HarfBuzz；WebView 关，因 MinGW 下 `-Werror` 与 WebView2 头的 `#pragma warning` 不兼容）。demo 不进默认构建，故下表不含 demo：

| 阶段 | 边 | 边秒 | 占比 | 墙钟区间 |
|:---|--:|--:|--:|:---|
| tests/unit | 391 | 3244.6 | 38.2% | 274–475 s |
| tests/integration | 69 | 1721.3 | 20.3% | 189–303 s |
| library | 244 | 1797.9 | 21.2% | 50–182 s |
| third_party | 394 | 909.8 | 10.7% | 1–54 s |
| tools + bench | 10 | 427.0 | 5.0% | 152–205 s |
| codegen（6 个生成器） | 9 | 144.0 | 1.7% | 7–186 s |
| tests/e2e | 5 | 119.3 | 1.4% | 467–492 s |
| link | 25 | 52.5 | 0.6% | 4–494 s |

总计 1167 条边 / 8488.8 边秒 / 墙钟 493.5 s（平均并行 17.2×）；configure 21.4 s（首次冷 33–38 s）；ctest 22.9 s（499 用例、16 路并行）。库内模块：net 392 s、window 360 s、app 205 s、widget 160 s（仅 10 个 TU，均值 16 s，`serialization.cpp` 单文件 59 s）、render 129 s、core 81 s。

三条与规划直接相关的读数：

1. **库不是大头，消费者是。** 主库 182 s 编完，之后 310 s 全部花在测试上；测试 60.5% vs 库 21.2%，与 CI 侧「demos 占该腿 38%」同向。
2. **三方不在关键路径上，但吃掉 10.7% 的 CPU。** 394 条边在 54 s 内全部结束；HarfBuzz 一家 541 s（6.4%），sqlite 单条 amalgamation 62 s，libjpeg 101 条边 61 s。缓存它省的是 CPU 占用，不是尾段墙钟。
3. **codegen 是测试面的串行前置。** 6 个生成器在 186 s 才全部落地（`gen_codegen_matrix` 36 s、`gen_api_tools` 34 s、`gen_contrast_tools` 34 s），测试编译 274 s 才起跑。4 核 runner 上这段串行段决定「第一批用例 TU 什么时候能开始」。

## 变更内容

### 缓存预算：按腿封顶，先让 macOS 缓存活下来

- `asan` / `asan-graphics` / `coverage` / `tsan` 四条插桩腿在 Configure 的 `-D` 串里加 `-DAURORA_CCACHE_MAX_SIZE=1.5G`。容量上限为此新增一个 cache 变量（默认 `10G`，经启动器注入为 `CCACHE_MAXSIZE`）：`--max-size` 是 ccache 的「特殊选项」，出现在编译器之前时只改容量、不编译，走 `AURORA_CCACHE_ARGS` 会让每条边都不产出目标文件（首次 push 实测 Build 步立即失败，见验收记录）。
- 其余腿维持框架默认的 10 G 上限不动：它们的实际落盘是 0.02–0.74 GB（见缓存清单），真正的挤占来自插桩腿。asan 从 6.70 GB 压到 ≤1.5 GB 后，配额余量从 0.04 GB 回到 5 GB 量级，`ccache-backends-macos-appkit-glfw` 才有驻留空间。
- 观测口径同步：`build_baseline.py` 增加 `ccache` 段（解析 `ccache --show-stats --verbose` 的 hit / miss / cache size），把「命中率」与「编译边耗时」放进同一份 JSON，避免下次再把「冷构建」误读成「编译变慢」。
- 上限只约束编译期写入：ccache 的自动清理是异步且逐次限时的，恢复进来的大缓存在一次构建内收不到上限（首次全矩阵实测 asan 腿 5.9 GB / 0.5 GB 限、388 次 cleanup 后仍超十倍）。故四条插桩腿在 Build 后各加一步 `ccache --max-size=1.5G && ccache --cleanup` 同步裁剪——保存进仓库配额的是收尾这一刻的体积。

预期：macOS 腿从「每跑必冷」变成「命中即热」，是本次专项里唯一能直接压缩最长腿的动作。风险低——纯 CI 参数，且插桩腿的对象复用率本来就低（`-O0` + 插桩旗标使缓存键几乎不重叠）。

### 三方产物：TU 级缓存已经就位，缺口在 MSVC 与预算

先把事实钉住，避免重复造轮子：

- **ccache 已经覆盖三方。** `AuroraCcache` 在 `add_subdirectory(third_party)` 之前就设置了目录作用域的 `CMAKE_{C,CXX}_COMPILER_LAUNCHER`，生成的 Ninja 规则逐条带 `${LAUNCHER}`（zlib / harfbuzz / freetype / libpng / libjpeg / libwebp / glfw / sqlite 皆然）。所以「三方 TU 级缓存」不是缺口，缺口是这份缓存被预算挤掉、以及 MSVC 腿根本没有启动器。
- **MSVC 腿是唯一真正没有三方缓存的形态。** `windows-msvc` 走默认 VS 多配置生成器，CMake 只在 Makefile / Ninja 生成器实现 `<LANG>_COMPILER_LAUNCHER`，sccache 同样挂不上——这不是 ccache 对 `cl` 的支持问题（三方目标不涉 PCH）。该腿每次重编 394 条三方边，冷态约 6–8 min，占其 Release 遍 31.8 min 的两成上下。
- **生成物不在 ccache 语义内。** 六个 `gen_*` 生成器的产物与 wgpu 的 cargo target 都由各自的输入决定；wgpu 已有独立 cache（`cargo-wgpu-*` + `Cache wgpu-native build`），codegen 产物小、重生成 <1 s/个，不值得单独缓存。

预编译三方包的账也算过：CPU 上限 10.7%（4 核腿约 3.8 min），代价是一套新的「预编译装配模式」+ 每条腿的 ABI/旗标矩阵（Release/Debug、ASan、覆盖率、MSVC/MinGW/clang、wasm 互不通用），并与「源码随仓库、断网可构建」的交付口径相冲突。**本次不做**；先让现有 ccache 真正命中（预算项），MSVC 腿的三方缓存作为有界后续项——先用一次运行确认三方边占该腿 ≥20%，再决定是给该腿换 Ninja + `cl` 单配置（可挂启动器，代价是 Debug 多一遍 configure），还是只对 `windows-msvc` 引入三方预编译包这一特例。

### demo 编译面：一条腿全量、其余腿选集、每周兜底

- `cmake/AuroraDemos.cmake` 新增聚合目标 `demos-smoke` 与选集变量 `AURORA_DEMO_SMOKE`（stem 清单，缺省为一组覆盖各控件族/后端面的代表：`demo_button`、`demo_text`、`demo_form`、`demo_line_chart`、`demo_animation`、`demo_i18n`、`demo_image_view`、`demo_multi_window`、`demo_command_palette`、`demo_inspector`）。未入选的 demo 仍然定义、仍可 `--target demo_<name>` 单建，只是不进聚合目标——`demos` 的语义与目标面一概不变。
- CI 的 `matrix.build-demos` 由布尔改为三态（`demos` / `smoke` / 空）：`core (linux-gcc-release)` 保持 `demos` 全量；`core (windows-llvm)` 与 `backends (macos-appkit-glfw)` 第二遍改 `demos-smoke`；每周 `schedule` 事件下 `core (linux-gcc-release)` 照旧全量（它已经是每周全量腿）。
- 选集判据写进 `AuroraDemos.cmake` 注释：每个真实后端至少一个、每个控件族至少一个、i18n / Inspector / 图像三条能力面各一个。选型变了要在 PR 里说明「新增的 demo 归哪一族、为什么不进 smoke」。

预期：`core (linux-gcc-release)` 冷构建 -10~18 min（90 个 demo TU → 10 个）、macOS 第二遍 -4 min、`windows-llvm` -8~12 min。代价是 MSVC/clang 侧的全量 demo 编译面从「每次」降为「每周一次」。

### unity：Windows / macOS 的铺开被两类问题挡回，本轮不启

原计划是把 unity 铺到 `core (windows-msvc)`、`core (windows-llvm)`、macOS 两遍与 `backends` 三腿。实施时先在本机按 CI 同旗标（VS 2026 + Release + `AURORA_UNITY_BUILD=ON`）实测，失败点分两类，都不是「调参能过」的：

1. **匿名命名空间 ODR**：`storage/fs_backend.cpp` 与 `storage/sqlite_backend.cpp` 各自在本域的匿名命名空间定义 `mtime_to_ms` / `ms_to_mtime`，合并进同一批次即 MSVC C2084「函数已有主体」。这一对**与平台无关**——Linux 三张 unity 腿此前没红，只是因为两文件恰好落在不同批次，属批次边界运气。已按 `CMakeLists.txt` 既有原则（「不依赖 batch 边界运气」）把两文件补进排除列表，三张现有腿同时受益。同一类冲突在 Windows 面不止一对：`window/detail/win32_recent_documents.cpp` 的 `detail::{anonymous}::BridgeState` 与同域其他 TU 重名（GCC 报 `redefinition of struct`），另有 `media/audio_wasapi.cpp` 在 GCC 下的 `-Werror=subobject-linkage`（外部链接类的成员用到匿名命名空间类型）——说明这条路上还有一批未清点的对，不是补两个文件就完。
2. **Win32 对象式宏泄漏**：批次内任一 TU 先包含 `<windows.h>`，`render/display_list.cpp` 的 `CmdKind::DrawText` 就被替换成 `DrawTextA`（C2838 非法限定名 + C2676），`render/painter.cpp` 同处。这条**无法靠单文件排除收敛**：对象式宏对批次内所有后续 TU 生效，而 windows.h 由平台层多处在包含；要安全开启须先做一次「Win32 宏 × 公共标识符」审计或给公共头加 `#undef` 守卫。

判定：`backends` 三腿的第三方头泄漏（`json.h` 的 `Type` / `Value` / `Result` 被 wgpu / GL 头替换）与本条同类，macOS 第二遍（ObjC++ / WKWebView 头）同理未验证。故本轮 **unity 腿清单保持不变**（`linux-gcc-debug` / `linux-clang-release` / `toggles (fast-build)`），`core (linux-gcc-release)` 继续作非 unity 参照腿；「Win32 与后端头宏泄漏审计」单列后续项，审计通过后再谈铺开。

**后续（本版已落地，见 `BUILD_OPTIONS.md` §4.8）**：上述两类挡回项已按全量清点处理完毕——① 匿名命名空间重名改名（`storage/fs_backend.cpp` ↔ `sqlite_backend.cpp` 的 `mtime_to_ms` / `ms_to_mtime`、`win32_recent_documents.cpp` 的 `BridgeState`、Wayland / X11 桥接文件的 `set_nonblocking` / `live_backends` / `initiator_slot` / `backend_registered` 等）并把 `atspi_bridge.cpp` 与 `audio_wasapi.cpp` 归入平台组独立编译；② `display_list.h` 前 `#undef DrawText` 并保留 Windows 目标逐 include 宏守卫（`small` 等；`far` / `near` 不解除——SDK 的 `FAR` / `NEAR` 映射到它们），X11 TU 解除 `None` / `CursorShape` 等同名宏并显式限定 `::Display` / `::Window`，测试变量 `far` / `small` 改名、测试侧 `#undef Bool` 等；全库单 TU 探针（库 173 源 / 测试 481 源）编译零冲突。开关侧 `AURORA_UNITY_BUILD` 缺省改为 `ON`、`AURORA_UNITY_BATCH_SIZE` 缺省 `8`、新增 `AURORA_UNITY_TARGETS` 按目标启用（插桩 / 显式 clang-tidy 自动退化不变）；CI 新增 `toggles-windows`（MinGW + MSVC，unity ON/OFF 对照），`backends` 与 `fast-linux-backends` 腿显式 `-DAURORA_UNITY_BUILD=OFF`。本机 gcc 15 同轮实测全量墙钟 -41% / CPU -45%，单文件迭代端到端 2.57 倍（高于 2 倍目标，已如实回写 §4.8）；Windows 腿的 unity 结果待 `toggles-windows` 真实 runner 运行确认。

代价要说清：这一项原本是 proposal 里最大的单点收益（按 CPU 口径 -40%），砍掉后 macOS 腿的压缩只能靠缓存预算，`windows-msvc` 腿没有可用的编译加速旋钮（VS 生成器挂不上启动器、unity 又被挡回）。因此判据 1 的达标路径变小，实测后若仍超预算，应把「宏泄漏审计」提为独立提案，而不是在这里放宽判据。

### macOS 双遍：按判据决定是否拆回两个作业

- 现状是同一台 runner 串两遍（26.9 + 29.5 min），省一个 macOS 并发位。缓存预算与 demo 收口落地后若该腿仍 > 45 min，则拆成 `backends (macos-appkit-glfw)` 与 `core (macos-default-assembly)` 两个作业，各自独立 runner、各自 checkout + setup。
- 拆分代价明确：+1 个 macOS 并发位（账户级上限 5，当前 macOS 作业 3 个），+1 遍 setup（约 3–4 min）。并发位一旦吃紧（两个 PR 同时跑），排队会把省下的墙钟还回去——所以这条是**判据触发**，不默认执行：先看「缓存 + demo 收口」之后的实测值，> 45 min 才拆。unity 原是该判据的前置（本指望它把两遍各压到 16/18 min），但它被挡回，故判据提前到「缓存与 demo 收口后」，否则这条永远等不到触发条件。

预期：拆分后 macOS 侧两条腿各约 25–30 min，矩阵墙钟由 macOS 决定变为由 windows-msvc 决定。

### GCC 消费者 PCH：一次时间盒实验，不达标即归档

- 现状（§2.2 已记）：GCC 下消费者 PCH 被强制关闭，理由是实测 296 MB 的 `.gch` 从未被消费者命中（生成/消费侧编译器设置失配、`-Winvalid-pch` 拒用），却仍要每 TU 探测加载 + 全文 hash，净收益为负。
- 实验口径：在 `measure` 预设（ccache 关、固定 gcc/Release）上，把消费者 PCH 固定按 `-O2` 生成、用例 TU 也跟随 `-O2`（当前 `AURORA_TEST_OPT_LEVEL=auto` 注入 `-O1`，正是最可能的失配源），只量 `core (linux-gcc-release)` 的 700 个消费者 TU。
- 采纳门槛：PCH 命中率 ≥ 80%（以 `-Winvalid-pch` 计数为 0 为准）**且** 消费者 TU 总时长下降 ≥ 25%。不达标就把结论与复现步骤写回 §2.2，明确「已证否」，不再重复尝试。

预期：上限是消费者 TU -30%（700 个 TU 一次伞头解析省下来）；下限是零收益 + 一次实验成本。这条是唯一带不确定性的工作项，所以单独时间盒、不进主线判据。

**本轮状态**：未执行。它省的是与 unity 同一批消费者 TU，而 unity 被挡回后这条成了唯一还剩的消费面旋钮——本轮先把缓存与 demo 收口跑出实测，再决定是否开工；口径与门槛原样保留。

### 观测与预算：让「慢」在当天可见

- `tools/check/build_baseline.py` 增两段：`ccache`（hit / miss / 命中率 / `缓存大小 ÷ 上限` / PCH 拒绝计数，来自 `ccache --show-stats --verbose`）与 `wall`（`.ninja_log` 首边起点到末边终点的跨度；`--wall-seconds` 保留为外部实测覆盖项）。实施时发现「`.ninja_log` 没有全局跨度」这一旧结论不成立：本机 `measure` 目录的跨度算出 493.5 s，与秒表实测逐位相同，故 CI 无需另传墙钟。
- 修一个既有的观测缺口：`upload-artifact` 默认不收隐藏文件，`build/.ninja_log` 因此**从未真正上传**（工件里只有 `build-baseline.json` 与 `LastTest.log`）。给两个上传步加 `include-hidden-files: true`。
- 新增耗时汇总脚本（`ci_time_report.py`，与 `build_baseline.py` 同目录）：读一次运行的多个 `build-timing-*` 工件，汇总成「腿 / 墙钟 / 编译边总秒 / p95 / 缓存命中率」一张表，并给出矩阵 p50 / p90 与预算对照；挂在新加的 `timing-report` 作业上写 `$GITHUB_STEP_SUMMARY`。纯观测、恒退出 0、不进门禁——runner 抖动会让硬门禁产生假红。该作业 `needs: [core, backends]`，只增加约 20 s 收尾，不改变任何矩阵腿。
- `ARCHITECTURE.md` §14.4 增一行预算口径：单腿 ≤ 35 min、矩阵 p50 ≤ 40 min，标注「观测不红」。

预期：任何一次回归都能在下一次运行里以数字形式出现，而不是靠「感觉最近 CI 变慢了」。

## 验收判据

1. **墙钟**：同一提交、同一事件（push）下，矩阵 p50 ≤ 40 min（基线 68）、p90 ≤ 50 min（基线 99）；任一作业 ≤ 35 min。以 `ci_time_report.py` 的汇总表为准，取连续 5 次运行的中位数。
2. **缓存**：Actions 缓存总量 ≤ 8 GB；`ccache-backends-macos-appkit-glfw` 在连续两次运行之间稳定在列（不被挤掉）；`asan` 腿落盘 ≤ 1.5 GB。
3. **编译工作量**：各腿 `build_baseline.py` 的 `total_edge_seconds` 相对本提案记录的基线下降 ≥ 30%（macOS 腿以缓存命中后的热构建口径计）。unity 本轮被挡回，本判据的达标路径只剩缓存命中与 demo 收口；若实测不足 30%，在验收记录里写明缺口归属与后续项（宏泄漏审计 / PCH 实验），不调低数值。
4. **覆盖面不变**：矩阵作业数与作业名除一处等价拆分外逐条不变——`backends (macos-appkit-glfw)` 的第二遍判据拆成 `core` 的新条目 `macos-clang`（同一台 macOS runner 上的两遍串行改为两条并行腿，编译面逐条相同）；每腿编译的后端 / 宏组合不变；`ctest` 注册用例数以 `core (linux-gcc-release)` 为参照不变（499）；`core (linux-gcc-release)` 仍为非 unity 参照腿。
5. **demo 覆盖**：`core (linux-gcc-release)` 每次全量构建 `demos`；`windows-llvm` 与 `core (macos-clang)` 构建 `demos-smoke`；每周 `schedule` 事件下至少一条腿全量构建 `demos`。`demos` 目标语义（全量）不变。
6. **观测可用**：工件里同时存在 `.ninja_log`（或 `ninja_log.txt`）、`build-baseline.json`，且 JSON 含 `ccache` 与 `wall` 两段。
7. **门禁**：`check_workflow_yaml`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_no_hardcoded_paths` 全绿；`ci.yml` 经 `yaml.safe_load` 解析通过。
8. **三方缓存**：热运行下 `third_party` 目标的 ccache 命中率 ≥ 80%（以 `ccache --show-stats --verbose` 的分类计数为准）；`windows-msvc` 腿的三方边占比有一次运行记录，作为是否给它单独做缓存的判据。

## 回写落点

- `codespec/ARCHITECTURE.md`：§14.4 的 `ci.yml` 行（缓存预算、demos 三态、unity 腿清单、macOS 双遍判据）与「编译耗时观测」段的预算口径（单腿 35 min / 矩阵 p50 40 min）。
- `codespec/BUILD_OPTIONS.md`：§4.3 增「按腿缓存上限」小节（`AURORA_CCACHE_MAX_SIZE` 与 `AURORA_CCACHE_ARGS` 的分工、CI 取值与理由）、§4.8 增「CI 侧 unity 腿清单与非 unity 参照腿」、§2.1 增 `demos-smoke` 聚合目标与选集判据、§2.2 按 GCC 消费者 PCH 实验结果补「采纳」或「已证否」结论。
- `codespec/specification/08-tooling.md`：§8.2「CI 作业口径」期望集表里 demo 覆盖一列（全量 / smoke / 每周全量）。
- `codespec/changes/ci-compile-time-budget/proposal.md`：状态流转与验收记录。

## 变更内容（第二批：关键路径与 MSVC 缓存）

第一批把整轮从 99 min 压到 78.1 min 后，最长腿仍是 macOS 的 76.9 min（两遍串行），其次是 D3D11 的 49.4 min 与 MSVC 的 38.6 min。第二批按「先摘最长腿、再给两条最重的无缓存腿接上缓存」的顺序动三处：

- **macOS 拆腿**：`backends` 作业删掉第二遍四个步骤，`core` 矩阵新增 `macos-clang` 条目（os `macos-latest`、Release、`-G Ninja`、音频 / 三枚图片解码 / SQLite / Tracing / WebView 全开、`build-demos: smoke`、E2E 期望集为空）。两条 macOS 腿并行，理论最长腿落到 D3D11 的 49.4 min；代价是多占一个并发位（macOS 侧 4 个作业，账户上限 5），这是对第一批「省一个并发位」设计的显式反转，依据是实测 37.6 + 35.8 的串行构成。
- **两条 MSVC 腿接 sccache**：`windows-msvc` 与 `windows-d3d11-glfw` 由 VS 生成器改 `Ninja Multi-Config`，`cmake-flags` 带 `-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_{C,CXX}_COMPILER_LAUNCHER=sccache`，作业里加 `ilammy/msvc-dev-cmd@v1`（Ninja 生成器不像 VS 生成器自带工具链定位）与 `mozilla-actions/sccache-action@v0.0.9`（GHA 后端）。VS 生成器不实现 `<LANG>_COMPILER_LAUNCHER`，`cl` 又不被 ccache 支持（`AuroraCcache` 在 MSVC 下整体禁用），这是两条腿此前零缓存的唯一成因。（其中 `windows-msvc` 一条在热跑复核后回退，实测依据见「验收记录」的 45.0 min 一轮。）
- **Windows 腿的 PCH 取舍按编译器分化**：`windows-llvm` 关 PCH（clang-cl 的 `/Yu` / `/Fp` 边 ccache 一律拒，实测 893 条边仅 152 条可缓存、命中 0%；关掉后冷建 22.8 → 24.9 min，可缓存面升到 100%）。两条 MSVC 腿**保留 PCH**：关掉 PCH 确实能把可缓存面扩到全腿（本机 644/644 命中、重编 0.4 min），但 `cl` 的冷建从 26.2 min 涨到 48 min 以上（run 49009676147 实测），而冷建是这条腿的常态成本；折中是只缓存 394 条三方边（不带 PCH 的 TU 逐条可缓存），库与消费者的 PCH 边照旧直编。`cmake/AuroraPCH.cmake` 的 `aurora_pch_enabled()` 仍把 `CMAKE_DISABLE_PRECOMPILE_HEADERS` 纳入门控，供 `windows-llvm` 与 `lint-macos` 使用。
- **不做的部分（第二批）**：第三方跨腿共享缓存（`CCACHE_DIR` 单列 + 平台级固定 key）留到这批结果出来后再评估——它只对 Linux gcc Release 族有意义（feature 宏只作用于 aurora 目标），收益 3–4 min/腿，且与「同 key 不可变、无法随源码更新」的维护负担相抵，先把前三条的命中率拿到手再决定。

## 兼容性与迁移

- 公共 API、`aurora_api.json`、构建开关默认值、`CMakePresets.json` 均无差异；本地构建与 `add_subdirectory` 消费方不受影响。新增的 `AURORA_CCACHE_MAX_SIZE` 默认 `10G`，与改动前的 `CCACHE_MAXSIZE` 取值一致，行为等价。
- 变更记录按 AGENTS.md 硬规则 5 记入仓库根 `CHANGELOG.md` 的 `Changed` 类（无公共 API 影响）。
- 作业名不变，分支保护若按 job 名配了必需检查，无需改动。
- `demos-smoke` 是新增聚合目标；`demos` 仍是全量，语义不变。未入选 smoke 的 demo 仍可按名单建。
- 唯一的行为面变化在 CI：MSVC / clang 侧的全量 demo 编译从「每次 push」降为「每周一次 + smoke 每次」。这是本次专项明确接受的覆盖取舍，兜底路径写进 §8.2 的期望集表。

## 风险与取舍

- **缓存收紧会让 asan 腿冷跑回退**：asan 本来就 34.7 min，不在关键路径上；它的插桩对象复用率低，1.5 GB 上限只影响「第二次跑能否少编一点」，不影响判据。
- **unity 与 ODR / 宏泄漏**：本轮不扩 unity 腿。已发现 `storage/fs_backend.cpp` 与 `sqlite_backend.cpp` 的匿名命名空间重名并补进排除列表（三张现有 unity 腿此前只是靠批次边界运气避开，同批受益）；Win32 对象式宏（`DrawText` → `DrawTextA`）与后端头泄漏（`json.h` 的 `Type` / `Value` / `Result`）留待专项审计。
- **demo 选集漏掉个别 MSVC 编译失败**：smoke 按「控件族 / 能力面 / 装配面各一」选型，配合每周全量与「未入选者仍按名可建」兜底；新增 demo 必须在 PR 里声明归属族与不进 smoke 的理由。
- **预算只观测不设红**：runner 抖动（同腿 24.4 ↔ 48.0）会让硬门禁长期假红，故预算进 summary 与文档，不进 `check_*`。
- **不做的部分**：不换自托管 runner / 付费大 runner（成本决策，另议）；不删任何后端 × 编译器腿；不优化用例运行期耗时（ctest 串行合计 83 s Linux / 176 s macOS，不在关键路径）；不动 lint 家族（push 事件走增量遍，实测 2.5 min）；不上 `AURORA_TEST_SHARDS`——链接与用例执行合计不足 2 min/腿，收益低于「多进程 + 多份产物」的复杂度；不缓存 codegen 产物（六个生成器合计 144 s，产物重生成 <1 s/个，维护面大于收益）；不做通用三方预编译包（ABI 矩阵与交付口径的代价高于 10.7% 的 CPU 上限）。

## 验收记录

- 基线采集（2026-12-12，只读，未改任何文件）：
  - 作业墙钟与分步耗时取自两次 push 运行（2026-12-10 01:26 与 2026-12-12 06:48，均 success）的 jobs / steps 时间戳；27 个作业起跑时间集中在 6 秒内。
  - 编译边分布取自该两次运行的 `build-timing-*` 工件（`build-baseline.json`：Linux 1253 边 / 16701 s / p95 70.7 s；macOS 1250 边 / 8321 s / p95 21.7 s）。
  - 缓存配额与逐份体积取自仓库 Actions caches 接口（19 份 / 9.96 GB / asan 6.70 GB / macOS backends 不在列）。
  - 目标归组（runner 53% / demo 36% / 库 9%）取自本机 `build/.ninja_log` 的 1150 条编译边（Windows + gcc，ccache 部分命中），与 CI 侧「demos 步 18.2 / 48.0 min」的 38% 同构。
- 实施（2026-12-12）：
  - `cmake/AuroraDemos.cmake`：`demos-smoke` 与 `AURORA_DEMO_SMOKE` 落地；本机 `measure` 目录实测十枚代表 24 条边 / 37.4 s（16 核），按 CPU 口径折算 4 vCPU 约 3 min，对照全量 90 枚的 18.2 min。
  - `.github/workflows/ci.yml`：四条插桩腿加 `-DAURORA_CCACHE_MAX_SIZE=1.5G`（首次实现误用 `AURORA_CCACHE_ARGS`，push `be47a71a` 的 asan / coverage 两条腿在 Build 步失败，已改为新增 cache 变量并重推）；`matrix.build-demos` 改三态（`linux-gcc-release`=demos、`windows-llvm`=smoke、其余缺省）；macOS 第二遍 demos → demos-smoke；两处 timing 上传加 `include-hidden-files: true`；新增 `timing-report` 观测作业（`needs: [core, backends]`，恒退出 0）。
  - `cmake/AuroraCcache.cmake`：新增 `AURORA_CCACHE_MAX_SIZE`（默认 `10G`），启动器的 `CCACHE_MAXSIZE` 改由它取值；容量单列变量的原因写进文件头注释与 §4.3。
  - `tools/check/build_baseline.py`：`wall` 段取 `.ninja_log` 首边起点到末边终点（本机 493.5 s，与秒表逐位一致）+ `ccache` 段（本机读数 33.1% 命中 / 7.50 ÷ 20.00 GB / PCH 拒绝 44801）；`--wall-seconds` 保留为外部覆盖。`tools/check/ci_time_report.py` 新增，对 9 份历史工件出表正常、缺失目录恒退出 0。
  - `CMakeLists.txt`：`storage/fs_backend.cpp` 与 `sqlite_backend.cpp` 进 unity 排除列表。
  - MSVC unity 实测（VS 2026 + Release + `AURORA_UNITY_BUILD=ON`，与 CI 同 `AURORA_PINNED_DEFAULTS`）：281.8 s 后失败于 C2084（storage 匿名命名空间）与 C2838 / C2676（`DrawText` 宏）；MinGW + unity 下另复现 `win32_recent_documents.cpp` 的 `BridgeState` 重定义与 `audio_wasapi.cpp` 的 `-Werror=subobject-linkage`。据此判定 Windows / macOS 不启 unity（详见「unity」节）。排除列表本身以 configure 日志（两文件各 `excluded 1 file(s)`）与非 unity 腿的常态构建佐证——被排除文件独立编译，与关闭 unity 时逐字节相同。
  - 文档回写：`ARCHITECTURE.md` §14.4、`BUILD_OPTIONS.md` §2.1 / §4.3 / §4.8、`specification/08-tooling.md` §8.2、`CHANGELOG.md` 的 Changed。§8.2 的 demo 覆盖以子表落地而非往原「期望集」表里加一列——那张表四列全是后端口径，混入 demo 维会破坏其语义。
  - 门禁：`check_workflow_yaml`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_no_hardcoded_paths` 全绿；`ci.yml` 经 `yaml.safe_load` 通过。
- 首推失败与纠正（2026-12-12，push `be47a71a` / run 48992562161）：`asan (ubuntu-gcc)` 与 `coverage (ubuntu-gcc)` 在 Build 步立刻失败。根因是用 `AURORA_CCACHE_ARGS` 携带 `--max-size=1.5G`——它是 ccache 的「特殊选项」，启动器变成 `cmake -E env … ccache --max-size=1.5G <编译器>` 后，ccache 把后续参数当 `key=value` 继续解析并报 `missing equal sign`，一条边也不编译（本机 ccache 4.14.2 复现）。改为新增 `AURORA_CCACHE_MAX_SIZE` 走 `CCACHE_MAXSIZE` 环境注入并加形状校验（非法值 configure 期报错）；本机 ninja 规则 663 处带 `CCACHE_MAXSIZE=1.5G`，`ccache --show-config` 读回 `(environment) max_size = 1.5 GB`。
- 首次全矩阵实测（2026-12-12，run 48993780634，23 个非跳过作业全绿，整轮 78.1 min）：
  - 判据 1 矩阵 p50 = 11.4 min（≤40，达标）；判据 2 p90 = 38.6（≤50，达标）；判据 3 单腿 ≤35 **未达**——macOS 76.9 / d3d11 49.4 / msvc 38.6 / tls-macos 35.0。整轮墙钟 ≈ 最慢腿 76.9 + 1.2，再次印证「墙钟 = 最慢腿 + 约 1 分钟」。
  - 逐腿边秒（`ci_time_report.py` 直读工件）：linux-gcc-release 1254 边 / 6959 边秒（基线 16701，−58%）、命中 69.3%；macOS 1251 / 10668（命中 35.3%，本轮冷跑）；windows-llvm 973 / 7436（命中 0%，待查）；x11-wayland 1195 / 1824（92.1%）；mingw 945 / 3570（62.9%）；linux-clang-release 447 / 3474（68.7%）。两条 VS 多配置腿不产 `.ninja_log`，报告按缺失显示。
  - 判据 8（热运行三方命中率 ≥80%）未取值：本轮 macOS 属冷跑（其缓存末段才落盘），且工件只有整腿汇总、没有按边命中分布。
  - 缓存总量 20 份 / 10.09 GB，**判据未达**：asan 单份仍 5.83 GB。根因不是上限没传进去，而是 ccache 自动清理异步且逐次限时（该腿 stats 记 5.9 GB / 0.5 GB 限、388 次 cleanup）。修法见变更内容的「收尾同步裁剪」，待下次运行验证。
  - `demos-smoke` 在 windows-llvm（clang-cl + Debug）编译通过，该腿 22.8 min（基线 38.6）；`timing-report` 作业与 `include-hidden-files` 均生效，7 条腿的 `.ninja_log` 进了工件。
- 第二批实施（2026-12-13，push `11e20db6` 起）：
  - 两条 MSVC 腿在构建后各加一步 `sccache --show-stats`：该腿没有 ccache，`build_baseline.py` 的 `ccache` 段会跳过，命中率与 `Non-cacheable reasons` 只能从这里读。
  - `core` 矩阵新增 `macos-clang`、`backends` 删第二遍四步、两处注释同步改写；`yaml.safe_load` 通过，18 个作业 / `core` 7 条腿 / `backends` 3 条腿。
  - MSVC 实机验证（本机 16 核、VS 2026 / MSVC 14.52、`Ninja Multi-Config`、sccache 0.21.0、`-DAURORA_ENABLE_CCACHE=OFF -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON`，`aurora` 目标 656 条边）：首次 650 请求 / 644 执行 / 0 命中（冷跑预期，无 PCH 相关拒绝）；随后同目录 `--clean-first` 重编 **0.4 min、644/644 命中**，仅 6 条非编译请求被拒。日志落 `.scratch/msvc-nmc.log` 与 `.scratch/msvc-nmc2.log`。
  - 最小 PCH 试验（`.scratch/sccache-test`）：3/3 不可缓存，`Non-cacheable reasons: /Fp 2, /Yc 1`，与 CI 日志的 17% 可缓存互证。
  - clang-cl 可缓存性：run 48993780634 的 `core (windows-llvm)` 记 `Cacheable calls: 152 / 893`、命中 0%；关 PCH 后同一编译器侧达到 100%（sccache 侧 644/644）。
  - 文档回写：`ARCHITECTURE.md` §14.4（core 段的 `macos-clang` 与 MSVC 生成器口径、缓存两条）、`BUILD_OPTIONS.md` §2.2（`CMAKE_DISABLE_PRECOMPILE_HEADERS` 门控）与 §4.3（MSVC 走 sccache）、`specification/08-tooling.md` §8.2（macOS 拆两条腿）、`CHANGELOG.md`。
  - 门禁：`check_workflow_yaml`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_no_hardcoded_paths` 全绿。
- 第二批首推失败与纠正（2026-12-13，push `11e20db6` / run 49009676147）：`backends (windows-d3d11-glfw)` 在 Build 步失败于 wgpu-native 的 cargo 构建——`error: linking with link.exe failed`，日志显示 rustc 实际调用的是 `C:\Program Files\Git\usr\bin\link.exe`（GNU coreutils），报 `missing operand`。根因是 MSBuild 式 vcvars 之后，构建步仍跑在 MSYS 的 PATH 下，`/usr/bin` 排在 MSVC 的 `bin` 之前；该腿此前一直靠 cargo 缓存命中躲过这一步（本次缓存被挤出，才第一次真正链接 wgpu 的构建脚本）。修法：backends 的 Build 步在 Windows 上用 `vswhere -find VC\Tools\MSVC\**\bin\HostX64\x64\link.exe` 取绝对路径并导出 `CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER`，把 rustc 的链接器钉回 MSVC。同一轮另修一处：`sccache --show-stats` 显示 `Cache location = Local disk`——`mozilla-actions/sccache-action` 不自动启用 GHA 后端，须显式给 `SCCACHE_GHA_ENABLED=true`（现已提到 workflow 级 env），否则 MSVC 腿的缓存既不跨作业也不跨运行。
- 第二批实测（2026-12-13，run 49009676147 与 49019521889）：
  - `core (macos-clang)` 绿，整腿 **9.7 min**（原串行两遍合计 76.9；本腿 1122 条编译边全 miss 冷跑），拆腿收益成立；后续两轮 29–33 min（runner 型号与 ccache 恢复状态不同），仍远低于 76.9。
  - `core (windows-llvm)` 冷跑 24.9 min 绿；下一轮 ccache 命中 **894 / 0 miss**、Build 步 **42 s**、整腿 3 min（基线 22.8 / 38.6）。
  - `backends (windows-d3d11-glfw)` 在修掉 rustc 误用 Git 的 `link.exe` 之后建测全绿，冷跑 42 min（基线 43.3，含 wgpu cargo 构建）。
  - `core (windows-msvc)` 关 PCH 时 Release 建到 48 min 仍未结束（基线 26.2），据此判定 MSVC 侧「关 PCH 换缓存」不成立，改为保留 PCH、只缓存三方边。改回后 Debug 配置两轮都报 C1041（并行 `cl` 写同一 `.PDB`）：先补 `/FS` 无效——sccache 包装下仍撞；最终用 `-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded`（`/Z7`）把调试信息内嵌进 obj，同时让 Debug 对象可缓存。
- 第三轮全绿（2026-12-13，run 49026286291，整轮 **48.5 min**，基线 78.1）：
  - `core (windows-llvm)` 2.9 min（基线 38.6）：Build 步 42 s、ccache 894 命中 / 0 miss，关 PCH 换来的整腿命中成立。
  - `core (macos-clang)` 10.2 min（原两遍串行 76.9）。
  - `backends (windows-d3d11-glfw)` 40.8 min（基线 43.3），rustc 链接器修复后建测全绿。
  - `core (windows-msvc)` 48.4 min（基线 38.6）：`/Z7` 修掉 C1041 后建测绿，但 sccache 的可缓存面只剩 316 条（PCH 边 1470 条一律不可缓存），本轮全 miss；这条腿成了新的最长腿，冷建成本比 VS 生成器版本高约 10 min，待下一轮命中后复测是否回落（可缓存面只覆盖三方边，预计回收 3–4 min）。若稳定后仍高于 38.6，回退该腿到 VS 生成器是明确的备选。
- 热跑复核与 `core (windows-msvc)` 回退（2026-12-13，run 49031737838，全绿，整轮 **45.0 min**）：
  - 同腿热跑 **44.7 min**（Release 32.7 + Debug 8.7 + 测试约 2），sccache 158 命中 / 158 miss、可缓存 316 条——回收不足 3 min，仍比 VS 生成器基线的 38.6 慢：PCH 的 1470 条不可缓存边在每次构建里照样逐条支付包装与判定成本，而缓存只能打在三方边上。判定为负收益，**回退**：`windows-msvc` 回到 VS 生成器、删掉 `sccache: true` 与 job 里为它准备的 `Setup MSVC dev environment` / `Setup sccache` / `sccache stats` 三步（`backends` 的同名三步保留给 d3d11 腿），仅服务于该组合的 `/Z7`（`CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded`）与 `CMAKE_POLICY_DEFAULT_CMP0141=NEW` 一并撤下；`cmake/AuroraMSVC.cmake` 的 `/FS` 留下，Ninja 生成器下并行写 `.PDB` 仍需要它。
  - `backends (windows-d3d11-glfw)` 同轮热跑 **27.3 min**（基线 43.3），保留 `Ninja Multi-Config` + sccache 不变。
  - 回退后预期最长腿为 `backends (macos-appkit-glfw)` 的 36.5 min 与 `tls provider (macos-system-then-openssl)` 的 34.3 min；判据 3（单腿 ≤35）仍差一步，macOS 侧是下一个抓手（该腿 ccache 已接，命中率未取值）。
- 回退后首轮（2026-12-13，run 49058579218，push `b7708fed`，全绿，整轮 **60.4 min**）：
  - 这一轮落在明显偏慢的 runner 上：同一份代码，`core (macos-clang)` 33.2 → 58.6 min、`backends (macos-appkit-glfw)` 36.5 → 56.6 min、`core (windows-msvc)` 的 Configure 26 → 39 s（单线程步最能反映机器速度）。绝对值不可与 45.0 那轮直接比较，只作趋势参考。
  - 回退本身验证通过：`core (windows-msvc)` Release 39.3 + Debug 14.2 min，与「慢机器上 VS 生成器的应有值」一致，不再带 sccache 包装；`backends (windows-d3d11-glfw)` 同轮 23.2 min（更快的机器上一次是 27.3），sccache 继续有效。
  - 新发现（macOS 命中的真正瓶颈）：两条 macOS 腿 ccache 只有 35–36% 命中（413/1133、386/1106），stats 是 `Cache size 1.3 / 0.5 GB (257%)`——`hendrikmuhs/ccache-action` 的 `max-size` 默认 500M，写进 runner 的 `ccache.conf` 后盖过了仓库侧 `CCACHE_MAXSIZE` 的 env 注入，1.2 GB 的内容被压在 0.5 GB 上反复清理。修法：`ci.yml` 十处 Setup ccache 显式给 `max-size`（普通腿 2G、插桩腿 1.5G，与 `AURORA_CCACHE_MAX_SIZE` 同值）；仓库缓存总量 5.6 / 10 GB，加容量后仍在配额内。
- 容量修复后一轮（2026-12-13，run 49064577513，push `d094279e`，全绿，整轮 **59.7 min**）：`core (macos-clang)` **10.2 min**（上一轮 58.6、45.0 那轮 33.2），容量放开后命中恢复，macOS 关键路径回到「拆腿 + 命中」应有的量级；`backends (macos-appkit-glfw)` 36.6。同轮 Windows 侧仍落在慢机器上（msvc Configure 42 s、Release 40.9、Debug 15.2、整腿 56.1；d3d11 39.2，其 sccache 仍 178 命中 / 29 miss / 735 条 PCH 不可缓存），整轮墙钟由这台机器的 msvc 腿决定。结论：跨轮绝对值受 runner 硬件支配（同一条腿 23 ↔ 39 min、10 ↔ 59 min），后续只看「同轮相对基线」与逐腿可复现的改动。
- Clang PCH 时间戳定位与修复（2026-12-14）：
  - 热跑 run 49070321738（`cb7b34a1`，纯文档提交、源码零变更）macOS 两腿命中率仍是 35–36%，且计数与上一轮逐位相同（backends 413 命中 / 720 miss、macos-clang 386/730），缓存容量已放到 2G（占用 1.4G），排除容量与缓存持久化问题。
  - 按 `.ninja_log` 归组（run 49064577513）：394 条三方编译边合计仅 34.8 s（命中后的预处理/查找耗时），761 条 aurora 库与测试边合计 9006 s（miss 后完整重编），分裂面正好是「不带 PCH / 带 PCH」。GCC 腿因 PCH 已整体关闭而 100% 命中，反向印证。
  - 依据 ccache 手册「Precompiled headers」对 Clang 的明确要求（`pch_defines,time_macros` 之外需 `-fno-pch-timestamp`），在 `cmake/AuroraPCH.cmake` 新增 `AURORA_PCH_CCACHE_OPTIONS`：Clang/AppleClang 且 PCH 开启时带 `-fno-pch-timestamp`，并分别加到 `aurora` 与 `aurora_consumer_pch` 的 PCH 生成边、以及 `aurora_pch_reuse()` 的全部消费边；GCC / MSVC / clang-cl 不受影响。本机 mingw 重新 configure 通过且 `build.ninja` 无该旗标（GCC 分支为空）。
  - 验证方式：旗标改变编译键，推送后首轮仍偏冷；待其缓存落盘后用 `workflow_dispatch` 在同一 SHA 复跑，预期 macOS 两腿命中率升到与 Linux 同档（≥80%），backends 腿编译墙钟显著下降。若次轮仍恒定 miss，则回退本改动并改用 `CCACHE_LOGFILE` 取单 TU 的 miss 原因。
  - 首推纠正（run 49320425101）：直接传 `-fno-pch-timestamp` 被 clang 驱动拒绝（`unknown argument ... did you mean -Xclang -fno-pch-timestamp`），`linux-clang-release` 与 `wasm` 两腿在 PCH 生成边失败、macOS 三腿被 fail-fast 连带取消。改为列表形式 `-Xclang -fno-pch-timestamp` 经 cc1 转发后重推。
- 缓存治理、MSVC Release/Debug 拆腿与 wasm 接入 ccache（2026-12-16）：
  - 实测轮（run 49813592475，全绿）：`core (windows-msvc)` **57.4 min**（Release Build 39.7 + Debug Build 14.8 + 测试 2.0），是唯一 >50 min 的腿；`backends (macos-appkit-glfw)` 50.9 min、`windows-d3d11-glfw` 43.1 min、`wasm` 23.5 min。macOS 两腿 ccache 0 命中、日志 `No cache found`：Actions 缓存 235 个条目约 9.4 GiB / 10 GB，ccache-action 每轮带时间戳 key 存新份、旧代不清理，配额顶满后 LRU 先淘汰体积最小的 macOS 缓存（128–151 MB）。PCH `-Xclang -fno-pch-timestamp` 修复的效果在上一轮已验证：run 49781156449 中 `backends (macos-appkit-glfw)` 1144/1149 = **99.56%**、`core (macos-clang)` 904/1122 = **80.6%**、`core (linux-clang-release)` 384/389 = 98.7%。
  - 改动：① 新增 `tools/ci/prune_actions_caches.py` 与 `ci.yml` 的 `cache-prune` 作业（`needs` 覆盖全部 ccache 腿，`if: always() && !cancelled()`，步骤 `continue-on-error`），按 `ccache-<家族>-<ISO 时间戳>` 只保留最新 1 代并删除旧代，不带时间戳后缀的 `cargo-*` / `sccache/*` 不动；本机 dry-run 实测可立即回收 1790 MB（4 条重复代）。② `windows-msvc` 串行两遍拆为 `windows-msvc`（Release、E2E 空）与 `windows-msvc-debug`（Debug、E2E `win32`）两个并行矩阵项，删除 core 里的 Debug 追加步骤；代价是 +1 Windows 并发位与一遍 setup，机器分钟基本不变。③ `wasm` 作业接入 `ccache-action`（key `wasm`、`max-size: 1.5G`）并加 `ccache stats` 步骤。
  - 待验证：推后看 `cache-prune` 是否清掉旧代、macOS 腿下一轮恢复高命中；`windows-msvc-debug` 腿应 ≈15 min 且不影响 Release 腿；wasm 侧验证 em++ 是否被 ccache 接受（若全 miss 则回退该步，不影响构建）。
  - 文档回写：`ARCHITECTURE.md` §14.4、`specification/08-tooling.md` §8.2、`CHANGELOG.md`；门禁 `check_workflow_yaml` / `check_change_proposals` / `check_codespec_xref` / `check_code_doc_sync` / `check_no_hardcoded_paths` 全绿。
- 状态：实施中（2026-12-13）。判据 1 / 2 已在 run 48993780634 取值达标；判据 3 由第一批的 −58%（`linux-gcc-release`）、macOS 拆腿（76.9 → 10–36）与 clang-cl 整腿命中（38.6 → 3.5）共同推进，整轮墙钟 78.1 → 45.0，回退 `core (windows-msvc)` 后预计 ~40，剩余缺口在 macOS 两条腿；判据 4 因 macOS 拆腿改为「等价拆分 + 其余不变」口径；判据 8 已由 sccache 读数部分回答（clang-cl 894/894 命中、MSVC 侧 316 可缓存 / 1470 不可缓存），三方跨腿共享仍待评估。unity 铺开与 GCC 消费者 PCH 两项另立后续。
