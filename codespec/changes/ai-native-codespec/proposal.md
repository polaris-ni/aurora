# CHG-187 AI 原生文档层：机器可读索引、锚点引用与 LLM 编译层

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-187 |
| 提出日期 | 2026-12-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | codespec/ 文档层契约与门禁（check_codespec_xref 锚点校验、新增 check_codespec_index / check_doc_budget）、根目录 llms.txt、AGENTS.md 硬规则 5/11 与新增 AI 可读层规则、codespec/derived/wiki 编译层；不改 C++ 公共 API、运行时与构建产物 |

## 动机

codespec/ 目前 229 个文件、约 6.3 MB，是仓库内唯一权威文档源；但它面向人类写作，AI 消费成本高：

- 体量失衡：specification/06-app-platform.md 单文件 649 KB（2205 行，其中 §8.8 Socket 操作层 208 KB），ARCHITECTURE.md 201 KB，BUILD_OPTIONS.md 212 KB，GUIDELINE.md 132 KB；AI 无法整读，只能猜测切片。
- 入口只有一级：AGENTS.md 只路由到 6 份顶层文档，没有「任务/主题 → 文件 + 章节」的机器可读二级索引。
- 引用不可机读：codespec 内 1081 行含 `§N` 纯文本引用、带 `#锚点` 的链接为 0；check_codespec_xref 只校验带锚点链接，跨文档 `§N` 漂移无法发现，AI 也不能顺链接跳转。
- 机读层缺位：errors.toml → ERROR_CATALOG.md 已是成功范例，但文档导航、需求落点、章节锚点仍只存在于 prose。
- 缺少面向外部的叙述层：外部 Agent 一次性读规范成本过高；而把真源迁到外部 GitHub Wiki 会离开 PR 审阅与版本绑定，因此叙述层应当是仓库内源文档的衍生物。

## 变更内容

1. 机器可读索引层：新增 tools/gen/gen_codespec_index.py，从 codespec/ 顶层文档、specification/ 与 derived/wiki/ 生成 codespec/INDEX.json（文件、标题、字节数、估算 token、章节锚点、需求 ID 反向落点）与根目录 llms.txt（llms.txt 约定：H1 + 摘要 + 分节链接）；索引为生成物，禁止手改。
2. 索引新鲜度门禁：新增 tools/check/check_codespec_index.py，重新生成并与入库产物逐字节比对，同时断言每份文档有条目、锚点唯一、需求落点可达；注册进 CTest（cmake/AuroraTestGates.cmake）。
3. 文档体量预算门禁：新增 tools/check/check_doc_budget.py 与基线 tools/check/doc_budget_ceilings.tsv；新文档上限 24 KiB，存量文档按基线只降不升（ratchet），超限必须拆分；`--update-ceilings` 只降低/清理存量基线，不给新文档授予 legacy 上限。门禁范围递归覆盖 `codespec/specification/**/*.md`。
4. 超大文档原子拆分：`codespec/specification/06-app-platform.md`（649 KB）拆为章节目录索引页 + `codespec/specification/06-app-platform/` 下 45 个 ≤24 KiB 原子分卷（保持原 § 编号、锚点 slug 与标题层级，超长无子标题小节按段落续卷并链回目录）；全仓链接、代码注释与生成索引同步迁移。
5. 跨文档引用锚点化：对 codespec 文档中「Markdown 链接后跟 §N」与「反引号路径后跟 §N」两种纯文本跨文档引用，批量改写为「链接 + 文件内稳定锚点」，由 check_codespec_xref 的 R1 锚点校验兜底；R4 反引号路径解析增加 `codespec/specification` 候选以匹配拆分后的引用写法。
6. 规则与入口修订：AGENTS.md 调整硬规则 5（文档源一律在 codespec/，根目录 llms.txt 为生成物）与硬规则 11（引用必须带可达锚点/需求 ID），新增硬规则 15（索引/llms.txt 只由生成器产出，禁止手改；编译层为衍生物，不构成契约）；§2/§4 指向 codespec/INDEX.json、llms.txt 与 derived wiki。
7. LLM 编译层：新增 codespec/derived/wiki/，按 Karpathy LLM Wiki 方法论由源文档与代码编译成互相链接的叙述型知识页（导览、架构、响应式状态、渲染布局、控件、事件导航、平台、工具链与测试、术语表），每页标注「衍生物、非契约、按 release 快照」；补充 SPECIFICATIONS.md §8 与 CODING_STANDARDS.md §6 的文档层条款。
8. 门禁登记：declared_gates.txt 增加 check_codespec_index 与 check_doc_budget，并在 cmake/AuroraTestGates.cmake 注册。

## 验收判据

1. `python tools/check/check_codespec_index.py` 通过且重复运行 `--write` 产物逐字节稳定。
2. `python tools/check/check_doc_budget.py` 通过，存量文件超基线即失败、新文档超 24 KiB 即失败、基线条目缺失即失败。
3. `python tools/check/check_codespec_xref.py` 在锚点批量改写后报告 0 problems。
4. codespec/derived/wiki/ 每页含衍生物声明与至少一条源文档链接，check_codespec_xref 对其链接/章节号校验通过。
5. `python tools/check/check_change_proposals.py`、`check_agents_size.py`、`check_code_doc_sync.py`、`check_arch_module_map.py`、`check_layout...`/`check_manual_test_format.py` 等相关门禁全部保持通过。

## 回写落点

- `codespec/SPECIFICATIONS.md`（§8 文档导航补 INDEX.json / llms.txt / derived wiki）
- `codespec/CODING_STANDARDS.md`（§6 AI 友好性补文档层 AI 可读条款）
- `codespec/derived/wiki/README.md`（编译层声明、生成方式与权威边界）
