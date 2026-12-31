# AGENTS.md — Aurora 协作单一入口（路由 + 硬约束）

> 目的：① 路由至 `codespec/` 唯一权威文档；② 列出硬约束（**细则不在这里**），导航见 §4。

---

## 1 项目定位

C++20 跨平台 **AI-first** GUI 库：声明式 + 响应式 + 概念可枚举，纯软件栅格 `Painter` 渲染（**无 `Renderer`/帧级 DisplayList/GPU 依赖**），单线程 UI + 同步事件 + 细粒度信号，编译型静态库交付。

- 命名空间 `aurora`；唯一伞头 `aurora/aurora.h`。
- alpha 预览版，**不构成稳定性承诺**；版本号取 `CHANGELOG.md` 顶部 `currentVersion`，破坏性变更按 semver 记入并给迁移路径（`SPECIFICATIONS.md` §12）。

## 2 目录布局

`include/`（公共头）+ `src/aurora/`（实现，非模板逻辑离头）、`tools/`、`cmake/`、`third_party/`（不许改）、`tests/`（`utest_*`/`itest_*`/`etest_*`）、`examples/demos/`；**文档全在 `codespec/`**。根留 `AGENTS.md`、生成物 `llms.txt`/`aurora_api.json`（勿手改）、`CHANGELOG.md`、`CMakePresets.json`、`compile_flags.txt`；`build*/` 不入 Git、不可引用。

## 3 构建 · 测试 · 门禁

```powershell
cmake --preset ninja # configure
cmake --build build --target <tgt> # 建库/工具/测试；全量 demo 用 --target demos
ctest --preset ninja-test # 全量测试 + 全部静态门禁
cmake --build build --target aurora_api_json # 改 widget / 类型 / 属性键后刷新
```

- 预设与变体见 `CMakePresets.json`（`ninja`/`mingw`/`wasm`；`ninja-shards` 分片=4、`measure` 关 ccache）；目标 `lint`（Clang-Tidy）、`format-check`（改写用 `format`）、`docs`（Doxygen）。
- demo 不进默认构建（`EXCLUDE_FROM_ALL`，见 `BUILD_OPTIONS.md` §2.1）；新增 `.cpp` 须刷 GLOB（`CONFIGURE_DEPENDS` 多自动）；禁本机绝对路径（`check_no_hardcoded_paths`）。开关/宏/变量只列 `BUILD_OPTIONS.md`。
- 测试写法见 `CODING_STANDARDS.md` §3.1–§3.2：一源文件一 `utest_*.cpp` 与 `demo_*.cpp`、`AURORA_TEST_CASE` 静态注册且**套件名=文件 stem**、feature 宏未开写 `AURORA_TEST_SKIP`、golden 从仓库根跑。

### 3.1 变更 → 必跑门禁

`ctest --preset ninja-test` 含全部 `check_*`（生成器类先建）；完整矩阵见 `ARCHITECTURE.md` §14.6，此处只列高频项：

| 改了什么 | 必跑门禁 |
|:---|:---|
| 公共 API（签名/类/信号/属性/枚举） | `check_api_schema_sync`（先 `aurora_api_json`）、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`lint`、`format-check` |
| `core/` 依赖/边界/目录/伞头 | `check_core_layer_boundary`、`check_arch_module_map`、`check_umbrella_header` |
| 平台/后端分支、feature 宏 | `check_platform_macros` + CI `toggles` 矩阵 |
| 平台后端公共头（Surface / 窗口宿主） | `check_pimpl_isolation`（`CODING_STANDARDS.md` §6.7：重型头/平台类型/内联 SDK 调用收进 `Impl`） |
| `codespec/` 文档/交叉引用 | `check_codespec_xref`、`check_code_doc_sync`、`check_manual_test_format`、`check_change_proposals`、`check_codespec_index`、`check_doc_budget`（改文档后跑 `gen_codespec_index.py --write`） |
| 新增「现役一票否决」门禁 | `check_declared_gates`（同步 `tools/check/declared_gates.txt`；声明须真实注册） |

`lint` 门禁耗时较长，本地只跑改动文件。

---

## 4 文档导航（codespec/）

标「权威」= 该领域唯一权威，冲突以它为准；另有生成物 `ERROR_CATALOG.md`（数据驱动、不可移动）、`manual-test/`、`changes/`（提案）、`derived/wiki/`（LLM 编译层，非契约）。

**先搜后读（`rg`，勿通读索引）**：需求 `rg -n "SPEC\." codespec`；章节 `rg -n "^#{2,6} .*关键词" codespec`；再按命中路径+锚点 `Read`。`INDEX.json` 仅机器缓存（可 grep/脚本查）；根 `llms.txt` 仅外部薄地图（均生成物勿手改）；外部 MCP 可选，不进门禁。

| 你要解决的问题 | 读这个 |
|:---|:---|
| 定位、设计原则、需求、地图、版本门禁 | `SPECIFICATIONS.md`（§5 特性 / §8 地图 / §12 版本门禁） |
| 架构、分层、运行时、数据流、渲染、不变量、性能、测试与 CI、门禁矩阵、变更流程 | 权威 `ARCHITECTURE.md`（§14 测试与 CI / §15 变更流程） |
| 错误处理、命名、日志、注释、字面量、AI 友好、SemVer、提交、反例 | 权威 `CODING_STANDARDS.md`（§10 提交 / §13 注释 / §14 字面量 / §15 反例） |
| CMake 开关、缓存变量、feature 宏、环境变量、find_package | 权威 `BUILD_OPTIONS.md` |
| 概念语义、跨框架对照、状态作用域决策树 | `CONCEPTS.md` |
| 最小可编译配方 | `GUIDELINE.md` |

子系统规格 `codespec/specification/01-core.md` … `10-asset.md` 共十篇（模块域→文件映射见 `SPECIFICATIONS.md` §8.1）。

> 模块存在性：`a11y` 跨 `core/`+`widget/`，`audio` 属 `media/`（经 `AURORA_ENABLE_AUDIO`）；均未单列 spec。编号写法见 `CODING_STANDARDS.md` §11。

---

## 5 硬规则（编号对外有引用，勿改序）

1. **改公共 API 前先读、改完回写**：先读 `SPECIFICATIONS.md`/`ARCHITECTURE.md` 对齐契约，落码后按 §3.1 回写。
2. **代码与文档同批次同步**：公共 API（签名/类/类型/信号/属性键/命名空间）或核心设计变更，同批更新 `codespec/`。
3. **新增 widget/类型须刷 schema**：`--target aurora_api_json`，受 `CODING_STANDARDS.md` §6「AI 友好性」约束。
4. **不得凭训练记忆假设某 API 存在**——头文件与 `aurora_api.json` 是唯一事实。
5. **文档一律放 `codespec/`**：根目录只留 `AGENTS.md`、数据文件与生成的 `llms.txt`；变更记录写 `CHANGELOG.md`。
6. **概念语义有疑问查 `CONCEPTS.md`** 跨框架映射，勿按 React/Flutter 命令式直觉写码。
7. **新增公共 API/widget/核心逻辑须配套单测**（`tests/unit/`）：覆盖不变量、属性/信号读写订阅、序列化往返；像素用 `HeadlessSurface` 且**不引入 GUI 交互测试**；一次性示例标「无单测」。
8. **禁止直触标准输出**：日志走 `AURORA_LOG_*`（stderr）、产品输出走 `AURORA_LOG_RAW`（stdout 无前缀）、测试与工具用 `AURORA_TEST_PRINTF*`；tools/ 下勿新增 `printf`/`std::cout`，唯一例外 `src/aurora/core/log.cpp`（§4.1）。
9. **不得无故改变既有可见性**：保持被改符号原访问区；仅当本次语义要求时调整并说明理由。
10. **禁止任务/优先级/阶段编号**（`P0`、`D1`、`Phase 1`、`Step 3`）出现在代码、提交、`codespec/` 与本文件；唯一例外是需求 ID 体系。
11. **引用须可达且随仓库分发**：文档引用写仓库相对路径+真实锚点/需求 ID，代码引用不写行号；**禁引** `*.draft.md`/`.workbuddy/`、`build*/`、本机绝对路径；未落地规划标「计划/待建」。
12. **公共 API 注释按 `CODING_STANDARDS.md` §13 写全**：`///`（尾注 `///<`）、`@` 命令前缀、`@brief` 居首，补 `@param`/`@return`/`@tparam`/枚举项；豁免写 `DOC-EXEMPT: <规则> <原因>`。
13. **字符串字面量不得含中文**（`CODING_STANDARDS.md` §14）：注释可中文，字面量抵不过终端代码页；例外仅限功能必需并就地标 `CJK-LITERAL: <类别> - <原因>`。
14. **<试行>改动先落变更提案再落码**：触及公共 API/分层边界/后端矩阵或性能门槛，先在 `codespec/changes/<语义短名>/proposal.md` 写清动机、变更、验收与回写，状态按 `已提议 → 实施中 → 已归档`；代码/注释/文档禁出现提案编号与语义短名；日常小修免提案。
15. **AI 文档层**：`INDEX.json`（机器缓存）与根 `llms.txt`（外部薄地图）只由 `tools/gen/gen_codespec_index.py` 生成（勿手改）；`derived/wiki/` 是 LLM 编译层，非契约，勘误只改源文档。

> 规则增量由 §3.1 门禁把关；存量豁免白名单内置脚本并注原因；门禁输出必须全 ASCII。
