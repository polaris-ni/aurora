# 构建、工具链、测试与门禁

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 构建系统

- 门槛 CMake ≥ 3.20 + C++20；预设见 `CMakePresets.json`：`ninja`（Ninja + gcc/g++）、`mingw`、`wasm`；`ninja-shards` 分片数 4，`measure` 关 ccache。
- 常用命令：

```powershell
cmake --preset ninja
cmake --build build --target <tgt>
ctest --preset ninja-test
cmake --build build --target aurora_api_json   # 改 widget / 类型 / 属性键后刷新 schema
```

- 目标类别：库、`tools`、测试（`utest_*` / `itest_*` / `etest_*`）、demo（`--target demos`，默认 `EXCLUDE_FROM_ALL` 不进默认构建）、`lint`（Clang-Tidy）、`format-check`、`docs`（Doxygen）。
- 新增 `.cpp` 须刷 GLOB（`CONFIGURE_DEPENDS` 多数自动）；禁止本机绝对路径（`check_no_hardcoded_paths`）。开关、宏、缓存变量只列 [`BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md)，它是唯一权威。

## 2 工具链与代码生成

- API schema：`aurora_api.json` 是公共 API 的机器可读真值（由 `gen_api_tools` 从真实头文件提取，受 75k token 预算 `check_api_budget` 与 `check_api_schema_sync` 守护），供序列化、校验、codegen、Inspector 与 MCP 使用。
- CLI：`aurora components / describe / search / validate / snapshot / render / preview / to-code / to-yaml / schema`；资产工具 `aurora_assets scan / pack / embed / verify / list / extract / watch`；服务 `aurora_mcp`、`aurora_lsp`。
- 代码/文档生成器在 `tools/gen/`：API、错误码（`errors.toml` → `ERROR_CATALOG.md` + 枚举/slug）、debug API 段、i18n 消息、主题对比度、codegen 矩阵；生成物入库并与源逐字节比对（golden 门禁）。
- 文档索引（机器缓存）与薄入口 `llms.txt` 由 `tools/gen/gen_codespec_index.py` 生成；明细见 `codespec/INDEX.json`。

## 3 测试写法纪律

- 目录定类型 + 前缀强制：`tests/unit/utest_*.cpp`、`tests/integration/itest_*.cpp`、`tests/e2e/etest_*.cpp`。
- 用例用 `AURORA_TEST_CASE` 静态注册，套件名等于文件 stem；feature 宏未开启时写 `AURORA_TEST_SKIP`；含 golden 的用例从仓库根直跑。
- 一源文件对应一个 `utest_*.cpp` 与一个 `demo_*.cpp`；跨控件集成放 `tests/integration/`。
- 像素断言只用 `HeadlessSurface`，不引入 GUI 交互测试；测试临时文件必须走 `isolation::temp_dir()`。
- 禁止 `using namespace`（测试 TU 与 clang-tidy 同口径）。

## 4 静态门禁（ctest 的 `check_*` 家族）

| 类别 | 代表门禁 |
|:---|:---|
| 文档一致性 | `check_codespec_xref`、`check_code_doc_sync`、`check_change_proposals`、`check_manual_test_format`、`check_codespec_index`、`check_doc_budget`、`check_agents_size` |
| API 与命名 | `check_api_schema_sync`、`check_naming_conventions`、`check_api_budget`、`check_doc_comments` |
| 分层与平台 | `check_core_layer_boundary`、`check_arch_module_map`、`check_umbrella_header`、`check_platform_macros`、`check_pimpl_isolation` |
| 生成物 golden | `check_gen_api_merge`、`check_i18n_gen_golden`、`check_theme_contrast`、`check_third_party_versions` |
| 仓库卫生 | `check_no_hardcoded_paths`、`check_no_cjk_literals`、`check_test_temp_hygiene`、`check_workflow_yaml`（完整清单以 `tools/check/declared_gates.txt` 为准） |

改动 → 必跑门禁矩阵见 [`AGENTS.md`](../../../AGENTS.md) §3.1 与 [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §14.6。日志走 `AURORA_LOG_*`（stderr），产品输出走 `AURORA_LOG_RAW`，测试与工具走 `AURORA_TEST_PRINTF*`；`tools/` 下不新增 `printf` / `std::cout`。

## 5 权威来源

- [`BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md)：CMake 开关、feature 宏、缓存变量、环境变量、安装与 find_package。
- [`CODING_STANDARDS.md`](../../CODING_STANDARDS.md) §3 测试写法、§4 日志、§10 提交信息、§14 字面量语言。
- [`08-tooling.md`](../../specification/08-tooling.md)、[`09-cli.md`](../../specification/09-cli.md)。
- [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §14 测试与 CI 架构。
