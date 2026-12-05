# CHG-162 构建开关收敛：WebKitGTK 按平台推导、测试构建改三档枚举

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-162 |
| 提出日期 | 2026-12-05 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | 构建开关两处收敛，不涉及公共 API。① 删除 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 独立开关，宏改由 `AURORA_ENABLE_WEBVIEW ^ LINUX` 推导注入（宏名、TU 门控、`feature_flags` 镜像字段全部保留）；涉及 `cmake/AuroraBackendMedia.cmake` / `cmake/AuroraVerifyMedia.cmake` / `cmake/AuroraToolGenerators.cmake` 与五个 CI 工作流。② `AURORA_BUILD_TESTS` 由布尔改为 `OFF` / `UNIT` / `ALL` 三档字符串枚举，删除 `AURORA_BUILD_E2E`；涉及 `cmake/AuroraTests.cmake` / `AuroraTestRunner.cmake`、`CMakePresets.json`、`.github/workflows/` 五件、`CMakeLists.txt` 无改动；文档回写 `BUILD_OPTIONS.md` / `ARCHITECTURE.md` / `specification/08-tooling.md` / `CODING_STANDARDS.md` / `manual-test/23-net.md` 与根 `CHANGELOG.md`。 |

## 动机

两条开关的现状都保留了没有独立语义的自由度，且已在配置面制造无效组合：

1. **WebKitGTK 是唯一还留着独立旋钮的 WebView 引擎腿。** WebView2 与 WKWebView 早已由 `AURORA_ENABLE_WEBVIEW ^ 平台宏` 推导注入，无独立 `-D`；只有 WebKitGTK 单独声明为 `aurora_option` 并在非 Linux 显式打开时报 FATAL。这条独立性来自历史假设——「引擎编译需要 GTK3 / WebKitGTK dev 头」，但 `src/aurora/webview/engine_webkitgtk.cpp` 的现状是**只用 `dlopen` / `dlsym`，不 include 任何 GTK / WebKit 头**（自声明最小 ABI），构建机不需要任何开发包。三条腿因此完全同形：父开关打开且平台匹配就编入，运行期缺运行时即占位降级。独立旋钮的唯一实际效果是「Linux 上 WEBVIEW=ON 却不编 WebKitGTK」——一个没有产品语义的编译面逃生门。

2. **`AURORA_BUILD_E2E` 嵌在 `AURORA_BUILD_TESTS` 之下，存在静默无效组合。** `TESTS=OFF` 时 `E2E=ON` 被整段忽略，配置不报错也不提示；`TESTS=ON` 时 `E2E=OFF` 只是少一批用例。两个布尔实际表达「不建测试 / 只建单元与集成 / 全建」三态，却允许四种取值，其中一种无效。改单枚举可让「E2E 只在 ALL 时构建」成为类型层面的约束，不再依赖调用方记得两只开关的嵌套关系。

## 变更内容

### WebKitGTK 推导

- `cmake/AuroraBackendMedia.cmake`：删 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 的 `aurora_option` 与 `NOT LINUX` FATAL 守卫；在 `AURORA_ENABLE_WEBVIEW` 分支内按 `if (LINUX)` 注入同名 PRIVATE 宏与日志，与 `WIN32` / `APPLE` 两腿同形。
- `cmake/AuroraVerifyMedia.cmake`：真机探针门控从 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 改为 `AURORA_ENABLE_WEBVIEW`（保留 `LINUX` 与 `AURORA_BACKEND_X11`）。
- `cmake/AuroraToolGenerators.cmake`：宿主子工程开关串删除该旋钮（`AURORA_ENABLE_WEBVIEW=OFF` 已使其推导为关）。
- 宏名、`#ifdef` 门控、`feature_flags().webview_webkitgtk` 与 JSON 键全部不变。

### 测试构建三档枚举

- `cmake/AuroraTests.cmake`：`AURORA_BUILD_TESTS` 改为 `set(... CACHE STRING)` + 取值校验（`OFF` / `UNIT` / `ALL`，非法值 configure 期硬失败），`set_property(CACHE ... PROPERTY STRINGS ...)`；删除 `AURORA_BUILD_E2E`。语义：`OFF` = 不建 runner、不注册门禁；`UNIT` = `tests/*.cpp` + `tests/unit` + `tests/integration`；`ALL` = `UNIT` 再加 `tests/e2e`（Emscripten 下仍强制排除）。
- `cmake/AuroraTestRunner.cmake`：`registry_integrity` 的 `--tests-dir` 追加条件改 `AURORA_BUILD_TESTS STREQUAL "ALL"`。
- `CMakePresets.json`：`ninja` / `mingw` / `wasm` 三预设把 `AURORA_BUILD_TESTS` 置 `ALL`，删除 `AURORA_BUILD_E2E`。
- `.github/workflows/`：`ci.yml` 的 `AURORA_PINNED_DEFAULTS` 与 wasm 配置改 `ALL`；`fuzz.yml` / `nightly-bench.yml` / `release.yml` / `e2e-probe.yml` 同步；删除全部 `-DAURORA_BUILD_E2E` 与 `-DAURORA_ENABLE_WEBVIEW_WEBKITGTK`。
- `tools/verify/webkitgtk_webview_live_probe.cpp` 头注的编译示例去掉已删旋钮。

## 验收判据

1. 全仓检索 `AURORA_BUILD_E2E` 与 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 的 CMake `option` / `-D` 用法零残留；后者仅作为推导注入的宏名存在于源码门控、`feature_flags` 与探针。
2. `cmake --preset ninja` 在既有构建目录 reconfigure 成功（预设显式 `ALL`）；`-DAURORA_BUILD_TESTS=BOGUS` 在全新目录 configure 期硬失败并打印合法取值。
3. `ctest --preset ninja-test` 全绿，含 `check_platform_macros`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`registry_integrity` 与 `format-check`。
4. Linux 上 `AURORA_ENABLE_WEBVIEW=ON` 构建时 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 进入编译定义，`feature_flags().webview_webkitgtk` 为真；`WEBVIEW=OFF` 或非 Linux 时为假，且无新增构建依赖。
5. `AURORA_BUILD_TESTS=UNIT` 构建的 CTest 不含 `etest_` 用例（`ctest -N` 无 `etest_`），`ALL` 构建含且 `LABELS e2e` 不变；`OFF` 仍打印「门禁与用例未注册」WARNING。

## 回写落点

- `codespec/BUILD_OPTIONS.md`：§1.1 模块表（AuroraBackendMedia / AuroraTests 行）、§1.3 开关计数与产物类列举、§2 选项表、§4 WebView 引擎行、§9.5 源码树消费片段、§10 速查表。
- `codespec/ARCHITECTURE.md`：§14.2 E2E 段、§14.6 门禁前置说明。
- `codespec/specification/08-tooling.md`：§8.2 E2E 门控与 wasm 排除表述。
- `codespec/CODING_STANDARDS.md`：§3 `etest_` 归属判据的开关名。
- `codespec/manual-test/23-net.md`：手工构建命令的测试开关取值。
- `codespec/changes/build-switch-consolidation/proposal.md`：状态流转与验收记录。

## 兼容性与迁移

- `-DAURORA_BUILD_TESTS=ON|OFF`：`OFF` 继续合法；`ON` 不再合法（configure 期硬失败并提示改用 `UNIT` / `ALL`）。迁移：要单元与集成用 `UNIT`，要真实后端 E2E 用 `ALL`。既有构建目录的 `BOOL` 缓存项需显式传新值或删除缓存后重配。
- `-DAURORA_BUILD_E2E=OFF|ON`：旋钮消失，缓存项成为未使用项；`ON` 的等价写法是 `-DAURORA_BUILD_TESTS=ALL`。
- `-DAURORA_ENABLE_WEBVIEW_WEBKITGTK=OFF`：旋钮消失，Linux 上 `WEBVIEW=ON` 即编入 WebKitGTK 引擎（dlopen，不含构建期依赖）；需要该引擎缺席时只能关闭 `AURORA_ENABLE_WEBVIEW`。
- 公共 API 与 `aurora_api.json` 无差异：`FeatureFlags::webview_webkitgtk` 字段与 JSON 键保留，含义仍是「该引擎 TU 是否编入」。

## 验收记录

- 状态流转：已提议 → 实施中 → 已归档（2026-12-05）。
- 配置实证：`cmake --preset ninja` 成功；`-DAURORA_BUILD_TESTS=BOGUS` 在全新目录 configure 期硬失败并打印合法取值 `OFF, UNIT, ALL`。
- 推导实证：Linux + `AURORA_ENABLE_WEBVIEW=ON` 的 `build.ninja` 中 `AURORA_ENABLE_WEBVIEW_WEBKITGTK` 出现在全部库 TU 的编译定义里；`AURORA_ENABLE_WEBVIEW=OFF` 的构建目录零命中。
- 用例分档实证：`AURORA_BUILD_TESTS=UNIT` 的 `ctest -N` 注册 489 项、`etest_` 0 项；`ALL` 构建含 5 条 `etest_` 用例。
- 门禁：`check_change_proposals` / `check_codespec_xref` / `check_code_doc_sync` / `check_platform_macros` / `check_declared_gates` / `check_manual_test_format` / `check_workflow_yaml` / `registry_integrity` 全过；改动 TU 的 `run_clang_format.py --include webkitgtk_webview_live_probe` 零差异。
- 未执行：Windows / macOS / wasm 远端 CI 腿（由推送后的 CI 矩阵覆盖）。
