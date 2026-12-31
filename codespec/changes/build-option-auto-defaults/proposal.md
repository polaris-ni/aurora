# CHG-159 编译选项默认值的平台 / 特性 / 依赖自动推导与全量开关日志

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-159 |
| 提出日期 | 2026-12-04 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | **纯构建面**：`cmake/AuroraUtils.cmake`（新增 `aurora_option` / `aurora_option_summary`）、`cmake/AuroraBackendDesktop.cmake` / `AuroraBackendPlatforms.cmake` / `AuroraBackendMedia.cmake` / `AuroraBackendWgpu.cmake` / `AuroraNetTls.cmake` / `AuroraImageCodecs.cmake` / `AuroraCompression.cmake` / `AuroraCcache.cmake` / `AuroraLLVM.cmake` / `AuroraLint.cmake` / `AuroraFormat.cmake` / `AuroraUnity.cmake` / `AuroraInstrumentation.cmake` / `AuroraEmscripten.cmake` / `AuroraTests.cmake` / `AuroraDemos.cmake` / `AuroraToolDocs.cmake` / `AuroraToolInspector.cmake` / `AuroraFuzz.cmake` / `AuroraVerify.cmake` 与顶层 `CMakeLists.txt`（把 `option()` 换成 `aurora_option()`，默认值改为按平台 / 特性 / 依赖探测推导）、`CMakePresets.json`（本仓预设显式打开产物类开关）、`.github/workflows/` 下各流水线（把受影响的开关显式钉死）。**不动任何源文件、不动公共 API、不动错误码、不新增 cmake 模块文件、不新增门禁** |

## 动机

1. **用户侧的配置负担与开关数量不匹配。** 当前共 34 枚 `option()`，其中 20 枚默认 `OFF`。一个只想「用 Aurora 编个窗口程序」的下游用户拿到的是一份需要通读 `codespec/BUILD_OPTIONS.md` 才能起步的开关面：音频、WebView、SQLite、图片解码、GLFW、X11、Wayland、Inspector 服务器全部要手工 `-D` 打开，而它们中的绝大多数**要么在本平台根本没有第二个选择，要么依赖就在仓库里、要么零构建依赖**。默认值把这些「本该开」的项挡在门外，等于把框架的可用能力默认阉割。
2. **默认值没有区分「为什么关」。** 现在的 `OFF` 混着四种完全不同的理由：① 本平台不存在（`AURORA_BACKEND_WASM` 在非 Emscripten 下）；② 依赖可能不在（`AURORA_BACKEND_X11` 需要 libX11 + XFIXES，`AURORA_ENABLE_CLANG_TIDY` 需要 clang-tidy + python）；③ 源码就在仓库里、开了只是多编几个 TU（`AURORA_ENABLE_IMAGE_*` / `AURORA_ENABLE_STORAGE_SQLITE` / `AURORA_ENABLE_NET_TLS_MBEDTLS`）；④ 刻意不开（插桩类）。前三种都应该由环境自己回答，第四种才该由人决定。
3. **默认值是隐式的，用户看不见。** 现状下「这枚开关为什么是这个值」只能靠读 cmake 源码；configure 日志只在少数几处打了散落的 `aurora_log`（如 `Clang-Tidy: 'lint' / 'lint-fix' targets available`），既不覆盖全部开关，也不区分「用户显式指定」与「默认值」。用户无法在一次 configure 里确认自己拿到的到底是什么配置。
4. **「默认关」本身正在制造假绿风险。** `cmake/AuroraTests.cmake` 把 `enable_testing()` 与 `include(AuroraTestGates)`（全部 `check_*` 门禁）都包在 `if (AURORA_BUILD_TESTS)` 内，而 `.github/workflows/ci.yml` 绝大多数作业并不传 `-DAURORA_BUILD_TESTS`、依赖默认 `ON`。本批把产物类开关改为默认关之后，这条依赖必须被显式补上，否则 `ctest` 会空跑得全绿——覆盖面静默塌陷比红灯更危险。

## 变更内容

1. **新增统一的开关声明入口 `aurora_option(<NAME> <doc> <auto-default> [REASON <ascii>])`**，落在 `cmake/AuroraUtils.cmake`（该模块在顶层最早 include，全部开关声明都在它之后）。语义三条：
   - **显式优先**：命令行 / 预设 / 手工写入的 cache 项一律生效，且**每次 configure 都不被覆盖**；
   - **未指定时按当前环境重算**：自动值写入 cache 并在一枚 INTERNAL 影子项 `_AURORA_AUTO_<NAME>` 里记下「这个值是我们算的」；下次 configure 若发现 cache 现值仍等于影子值，就重新探测并覆盖（依赖装上 / 卸掉即时反映），若不等于影子值则判定为用户改过，此后恒为显式；
   - **登记日志**：每枚开关把 `NAME | 取值 | 来源 | 原因` 追加到全局属性，供 `aurora_option_summary()` 在 configure 末尾打印全量表。
2. **新增 `aurora_option_summary()`**，在顶层 `CMakeLists.txt` 末尾调用，打印一张全量开关表（每行：开关名 / `ON`·`OFF` / 来源 `auto`·`explicit` / 原因）。原因文本一律 ASCII（`check_no_cjk_literals` 扫 `cmake/*.cmake` 与根 `CMakeLists.txt` 的引号实参）。不新增 cmake 模块文件，故 `codespec/BUILD_OPTIONS.md` §1.1 的模块表与 `tools/check/check_code_doc_sync.py` 的 TEST-R7 CMake 扫描清单都不需要增删。
3. **默认值按三类规则重排**（逐枚见「默认值来源」表）：
   - **平台相关**：`AURORA_BACKEND_WASM`（Emscripten）、`AURORA_BACKEND_D3D11`（Windows 且三枚系统库可链）；已有的 `AURORA_BACKEND_WIN32` / `AURORA_BACKEND_MACOS` / `AURORA_ENABLE_NET_TLS_SYSTEM` / `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 保持平台推导，只改为经 `aurora_option` 声明以便进日志表。
   - **特性相关**：`AURORA_ENABLE_AUDIO` / `AURORA_ENABLE_WEBVIEW` 默认 `ON`（零构建依赖；未启用或运行期探测不到时已是静默 / 占位降级）。
   - **依赖探测**：X11（`find_package(X11 QUIET)` + `X11_Xfixes_FOUND`）、Wayland（`pkg_check_modules` 三件套 + `wayland-scanner` + xdg-shell XML）、GLFW（`third_party/glfw` + OpenGL）、`AURORA_ENABLE_IMAGE_JPEG` / `_WEBP` / `_PNG`、`AURORA_ENABLE_STORAGE_SQLITE`、`AURORA_ENABLE_NET_TLS_MBEDTLS`（各自探 `third_party/` 下源码）、`AURORA_ENABLE_CCACHE`、`AURORA_ENABLE_LLD`、`AURORA_ENABLE_CLANG_TIDY`、`AURORA_ENABLE_CLANG_FORMAT`（沿用 `aurora_find_clang_format` 的「能解析本仓 `.clang-format`」判据）。探测一律 `QUIET` / `find_program`，**开关打开后的既有 `REQUIRED` / `FATAL` 校验一字不动**——显式打开而依赖缺失仍然是 configure 期硬失败，不静默降级。
4. **保持显式 `OFF` 的清单**（不属于平台 / 特性 / 依赖三类，改产物语义、性能口径或对宿主有硬要求）：`AURORA_ENABLE_COVERAGE`、`AURORA_ENABLE_ASAN`、`AURORA_ENABLE_TRACING`、`AURORA_ENABLE_WASM_PTHREADS`（需宿主页面 COOP/COEP）、`AURORA_BACKEND_GPU_WGPU`（cargo 源码构建代价高）；`AURORA_UNITY_BUILD` 后改为缺省 `ON`（批大小 8、插桩/显式 clang-tidy 自动退化，见 `BUILD_OPTIONS.md` §4.8）；以及全部产物类开关 `AURORA_BUILD_TESTS` / `AURORA_BUILD_E2E` / `AURORA_BUILD_DEMOS` / `AURORA_BUILD_DOCS` / `AURORA_BUILD_VERIFY_TOOLS` / `AURORA_BUILD_INSPECTOR_SERVER` / `AURORA_BUILD_FUZZ`——它们对「把 Aurora 当框架用」的下游没有意义，默认关才能让 `add_subdirectory` 消费零配置。
5. **本仓侧显式化**：`CMakePresets.json` 的 `ninja` / `mingw` / `wasm` / `ninja-shards` / `measure` 预设显式打开产物类开关（本仓开发与 `ctest --preset ninja-test` 流程因此不变）；`.github/workflows/` 下各流水线的 configure 步骤把受影响的开关显式钉死为**当前的实际取值**（含 `AURORA_BUILD_TESTS=ON` 等），使 CI 覆盖面与失败模式与本批之前一字不差。
6. **`AURORA_BUILD_TESTS=OFF` 时打印醒目告警**：明确告知 `enable_testing()` 与全部 `check_*` 门禁未注册、`ctest` 将空跑，避免下游把「没有用例」读成「全部通过」。
7. **既有构建目录零变化**：影子项只在 `aurora_option` 自己写过值时才存在；升级前已 configure 过的目录里 cache 项没有影子，一律判为显式，reconfigure 后全部开关取值与升级前逐字相同。只有**新建**构建目录才走自动探测。
8. **落码期追加两处修正**（默认开之后才暴露的构建问题，见「实施记录与偏离」）：内置 mbedTLS 的默认值收敛为「无系统栈的平台 ∧ 源码在库」；libwebp 在 Clang + Windows 下给 `*_sse41.c` / `*_avx2.c` 补目标特性旗标。

## 默认值来源

| 开关 | 新默认 | 来源类别 | 判定 |
| :---|:---|:---|:---|
| `AURORA_BACKEND_WIN32` | Windows `ON`，否则 `OFF` | 平台 | `WIN32` |
| `AURORA_BACKEND_MACOS` | Apple `ON`，否则 `OFF` | 平台 | `APPLE` |
| `AURORA_BACKEND_WASM` | Emscripten `ON`，否则 `OFF` | 平台 | `EMSCRIPTEN` |
| `AURORA_BACKEND_D3D11` | Windows 且系统库可链时 `ON` | 平台 + 依赖 | `WIN32` 且 `d3d11` / `dxgi` / `d3dcompiler` 三枚库都能找到 |
| `AURORA_BACKEND_X11` | 探测命中 `ON` | 依赖 | 非 Apple 的 Unix，且 `find_package(X11 QUIET)` 命中 `X11_Xfixes_FOUND` |
| `AURORA_BACKEND_WAYLAND` | 探测命中 `ON` | 依赖 | 非 Apple 的 Unix，且 `wayland-client` / `wayland-cursor` / `xkbcommon` / `wayland-scanner` 与 xdg-shell XML 齐备 |
| `AURORA_BACKEND_GLFW` | 探测命中 `ON` | 依赖 | `third_party/glfw` 在库，且 OpenGL 可用（Windows 恒可用，其余平台 `find_package(OpenGL QUIET)`） |
| `AURORA_BACKEND_GPU_WGPU` | `OFF` | 保持显式 | cargo 源码构建代价高 |
| `AURORA_ENABLE_AUDIO` | `ON` | 特性 | 零构建依赖；平台子宏仍按平台推导 |
| `AURORA_ENABLE_WEBVIEW` | `ON` | 特性 | 零构建依赖；引擎运行期绑定，缺失即占位降级 |
| `AURORA_ENABLE_WEBVIEW_WEBKITGTK` | Linux `ON`，否则 `OFF` | 平台 | `LINUX` |
| `AURORA_ENABLE_STORAGE_SQLITE` | 探测命中 `ON` | 依赖 | `third_party/sqlite/sqlite3.c` 存在 |
| `AURORA_ENABLE_COMPRESSION` | `ON` | 特性 | 维持现状 |
| `AURORA_ENABLE_IMAGE_JPEG` / `_WEBP` / `_PNG` | 探测命中 `ON` | 依赖 | 各自 `third_party/` 源码存在 |
| `AURORA_ENABLE_NET_TLS_SYSTEM` | Win32 / Apple `ON`，否则 `OFF` | 平台 | 维持现状 |
| `AURORA_ENABLE_NET_TLS_MBEDTLS` | 无系统栈的平台（Linux / 其它 POSIX）且 `third_party/mbedtls/CMakeLists.txt` 存在时 `ON`；Windows / macOS `OFF` | 依赖 + 平台 | 见「实施记录与偏离」第 1 条 |
| `AURORA_ENABLE_CCACHE` | 探测命中 `ON` | 依赖 | PATH 上有可用的 `ccache`（`--version` 通过） |
| `AURORA_ENABLE_LLD` | 探测命中 `ON` | 依赖 | GNU / Clang 家族且找得到 `ld.lld` |
| `AURORA_ENABLE_CLANG_TIDY` | 探测命中 `ON` | 依赖 | `clang-tidy` + python + `tools/check/run_clang_tidy.py` 三者齐备 |
| `AURORA_ENABLE_CLANG_FORMAT` | 探测命中 `ON` | 依赖 | `aurora_find_clang_format` 选出了能解析本仓配置的可执行 + python + 脚本 |
| `AURORA_ENABLE_COVERAGE` / `_ASAN` / `_TRACING` | `OFF` | 保持显式 | 改产物语义与性能口径 |
| `AURORA_UNITY_BUILD` | `ON` | 特性 / 构建策略（见 §4.8） | 后改为缺省 `ON`、批大小 8；需单文件迭代优先时显式 `OFF` |
| `AURORA_ENABLE_WASM_PTHREADS` | `OFF` | 保持显式 | 宿主页面须 COOP/COEP |
| `AURORA_BUILD_TESTS` / `_E2E` / `_DEMOS` / `_DOCS` / `_VERIFY_TOOLS` / `_INSPECTOR_SERVER` / `_FUZZ` | `OFF` | 产物类 | 对下游无意义；本仓靠预设与 CI 显式打开 |

## 验收判据

1. **全新构建目录的裸 configure 打印全量开关表**：`cmake -S . -B <新目录>`（不带任何 `-D`）退出码 0，日志末尾出现一张表，覆盖上表全部开关，每行给出取值、来源（`auto` / `explicit`）与 ASCII 原因；表内不得出现中文字面量（`check_no_cjk_literals` 复跑）。
2. **显式 `-D` 压过自动探测**：在探测命中的机器上 `-DAURORA_ENABLE_AUDIO=OFF`、`-DAURORA_BACKEND_X11=OFF`、`-DAURORA_ENABLE_CLANG_TIDY=OFF` 生效，日志来源标 `explicit`；再 reconfigure 一次取值不变。
3. **依赖缺失自动降级且说清原因**：把 `clang-tidy` 与 `ccache` 移出 PATH 后 configure，对应两枚开关自动 `OFF` 且原因点名缺失项；此时显式 `-DAURORA_ENABLE_CLANG_TIDY=ON` 仍按现状打警告并跳过 `lint` 目标（不硬失败），显式打开后端而依赖缺失仍 configure 期硬失败。
4. **既有构建目录零变化**：升级前已 configure 过的目录 reconfigure 后，全部 34 枚开关取值与升级前逐字相同（无影子项 ⇒ 一律判显式），并有日志标明来源为 `explicit`。
5. **产物类默认关不制造假绿**：裸 configure 下 `AURORA_BUILD_TESTS=OFF` 打出「门禁与用例未注册、`ctest` 将空跑」的告警；`cmake --preset ninja` 仍构建 runner 并注册全部门禁，`ctest -N` 的用例条数与本批之前一致。
6. **CI 覆盖面不变**：各流水线显式钉死后，`gh run view <id> --json jobs` 的作业集合与各作业结论与本批之前一致；`toggles` 作业仍能验证「关掉某能力」这一极性。
7. **门禁**：`check_change_proposals` / `check_codespec_xref` / `check_code_doc_sync` / `check_no_cjk_literals` / `check_no_hardcoded_paths` / `check_declared_gates`（本批不新增门禁）/ `format-check` 全绿。

## 回写落点

- `codespec/BUILD_OPTIONS.md`：§1.1（`AuroraUtils` 一行补 `aurora_option` / `aurora_option_summary`）、§2 产物开关表的默认值列、§3 后端开关表的默认值列、§4 能力开关表的默认值列、§10 速查表逐行标注新默认，并新增一节说明「默认值的三个来源 + 影子项语义 + 显式优先 + 既有构建目录兼容」。
- `codespec/ARCHITECTURE.md`：§14.6 门禁矩阵里「`ctest` 前置需 `AURORA_BUILD_TESTS=ON`」的口径补一句（本批之后门禁不再随默认配置自动注册）。
- `codespec/CODING_STANDARDS.md`：若需登记「新增开关一律经 `aurora_option` 声明、不再裸写 `option()`」这条构建面约定，则在对应小节补一条并说明理由。
- 变更记录写根 CHANGELOG（`[Unreleased] / Changed`）：默认值来源重排、CI 与预设显式化、既有构建目录兼容口径。

## 落码次序

`cmake/AuroraUtils.cmake`（`aurora_option` / `aurora_option_summary`）→ 各模块把 `option()` 换成 `aurora_option()` 并接上探测 → 顶层末尾调用汇总 + `AURORA_BUILD_TESTS=OFF` 告警 → 本机四向实测（裸 configure / 显式 `-D` / 屏蔽依赖 / 既有目录 reconfigure）→ `CMakePresets.json` 与 `.github/workflows/` 显式化 → 文档回写 → 门禁复跑。

## 不做清单

1. **不改任何开关名、宏名、传播面**：`aurora_define_feature(... EXPORT)` 的调用点与 `AURORA_FEATURE_DEFINES` 的导出登记一字不动，`aurora::debug::feature_flags()` 的镜像面不变。
2. **不把显式打开后的硬失败改成静默降级**：开关 `ON` 而依赖缺失仍然 configure 期 `FATAL_ERROR`（后端）或按现状警告跳过（工具类目标）。自动探测只决定「没指定时给什么」，不改变「指定了之后怎么校验」。
3. **不让自动探测覆盖显式值**：影子项机制的唯一目的就是把「用户改过」与「我们算的」分开；任何情况下命令行 / 预设 / 手工 cache 项都不被自动值覆盖。
4. **不在预设里钉死依赖探测类开关**：预设用于本仓开发，钉死会让本机装了什么依赖都拿不到对应能力，与「少配置」的初衷相反；需要确定性的一方是 CI，由流水线显式钉死。
5. **不动 `AURORA_ENABLE_PROFILING` / `AURORA_ENABLE_DEBUG`**：二者已是 `AUTO` 三态缓存字符串，不属本批的布尔开关面。
6. **不新增 cmake 模块文件、不新增门禁**：日志表与开关声明入口都收敛在既有 `cmake/AuroraUtils.cmake`。

## 实施记录与偏离（落码期回写）

1. **内置 mbedTLS 的默认值与提案初稿不同：加了平台条件。** 初稿按「源码在库即默认开」落码，本机（Windows + vanilla clang）实测**编不过**——mbedTLS 自带 CMake 在 `CMAKE_COMPILER_IS_MSVC` 为真时注入 `/W3 /utf-8 /WX`，而 clang 不认这三枚旗标（`clang: error: no such file or directory: '/W3'`）。CI 侧也印证 Windows 从不开它（`LINT_CAPABILITY_FLAGS` 只被 ubuntu 作业消费，Windows lint 腿自带的显式串里没有 mbedTLS）。改为「**无系统栈的平台 ∧ 源码在库**」：Linux / 其它 POSIX 缺了它就没有任何内置 TLS 引擎，正是它该默认在场的场景；Windows / macOS 的系统栈已默认开，再编一套只是白付构建时间。
2. **libwebp 在 Clang + Windows 下补目标特性旗标（默认开之后才暴露的既有缺陷）。** `third_party/libwebp/src/dsp/cpu.h` 按 `_MSC_VER` 判定 SSE2 / SSE4.1 / AVX2 可用（MSVC 允许不带目标特性直接用 intrinsics），而 Windows 上的 clang 在 MSVC ABI 下同样定义 `_MSC_VER` 却要求显式目标特性，`*_sse41.c` 报 `always_inline function '_mm_shuffle_epi8' requires target feature 'ssse3'`。修法与上游构建同口径：只给 `*_sse41.c` / `*_avx2.c` 这几枚 dispatch TU 补 `-msse4.1` / `-mavx2`，运行期仍由 libwebp 自己的 CPU 探测决定是否调用（不抬高库整体的指令集下限），且只在「Clang 且 Windows」这一实测失败形态上生效。
3. **`AURORA_BACKEND_D3D11` 的探测手段由 `find_library` 换成链接探针。** 初稿用 `find_library(d3d11 / dxgi / d3dcompiler)`，本机 clang 上三枚全 NOTFOUND（find_library 默认不搜 Windows SDK 的 lib 目录），而链接器实际拿得到；改为 `check_cxx_source_compiles` + `CMAKE_REQUIRED_LIBRARIES` 的真实编译链接探针后判定正确（每次 configure 重算）。
4. **`aurora_option` 的原因文本踩过一次 CMake 列表语义**：原因里写分号会被 `cmake_parse_arguments` 拆成多余实参、后半句被静默吞掉；已在函数内把未解析实参接回原因，并把登记项的 `;` / `|` 归一，避免再出现幽灵条目。
5. **判据 1–4 本机兑现**：全新目录裸 configure（clang + Ninja）退出码 0、开关表 34 行齐全；显式 `-D`（AUDIO / GLFW / IMAGE_WEBP / CLANG_TIDY / BUILD_TESTS）压过探测且跨 reconfigure 稳定；屏蔽 ccache 的 PATH 下该开关自动 `OFF` 并写明缺失项，同一 PATH 下显式 `ON` 仍按现状打日志并禁用缓存（不硬失败）；既有构建目录 `cmake-build-debug-llvm` reconfigure 后 41 条 `AURORA_*` cache 项与升级前逐字相同、34 枚开关全部标 `explicit`。按自动默认值 `ninja aurora` 全量建库通过（607 个目标，含 D3D11 / GLFW / JPEG / WebP / PNG / SQLite / 音频 / WebView / Schannel）。
6. **判据 5 兑现**：`AURORA_BUILD_TESTS=OFF` 时打 WARNING（Call Stack 落到 `cmake/AuroraTests.cmake`）；`CMakePresets.json` 的 `ninja` / `mingw` / `wasm` 预设显式打开 TESTS / E2E / DEMOS / DOCS（`ninja-shards` 与 `measure` 继承 `ninja`）。
7. **判据 6 的 CI 侧只做了静态钉死，未跑 CI**：五个 workflow 各加一条顶层 `env` 串 `AURORA_PINNED_DEFAULTS`（取值 = 改动前各作业的实际默认值），插在每个 configure 命令的 `-B <dir>` 之后、作业自己的 `-D` 之前；`check_workflow_yaml` 通过。作业集合与结论是否逐字不变须由推送后的 CI run 证实，本批不留「已验证」的说法。
8. **预设不钉死依赖探测类开关（与「不做清单」第 4 条一致）**：预设只显式打开产物类开关，依赖探测类留给本机环境；需要确定性的一方是 CI。
9. **`AURORA_ENABLE_CLANG_TIDY` / `AURORA_ENABLE_CLANG_FORMAT` 的探测各只做一次**：初稿为算默认值探一遍、模块主体再 `find_program` 一遍，会让 clang-format 的 `--dump-config` 跑两遍并把「候选被拒」日志打两遍。改为探测结果直接落在 `AURORA_CLANG_TIDY_EXE` / `AURORA_CLANG_FORMAT_BIN` / `PYTHON3_EXE` 上，默认值与目标共用同一份结论；已有值若仍是可执行文件则保留（显式 `-D` 指向 PATH 之外的构建仍然有效）。实测：有依赖时两枚仍为 `ON [auto]`，屏蔽 LLVM `bin` 后两枚转 `OFF [auto]` 并写明缺失项，同一环境下显式 `ON` 仍只打警告、不硬失败。
