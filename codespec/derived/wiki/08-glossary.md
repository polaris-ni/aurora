# 术语表

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 项目与文档体系

| 术语 | 释义 |
|:---|:---|
| codespec | 仓库内唯一权威文档源，位于仓库根的 codespec 目录；含总纲、架构、编码规范、概念、配方、构建、错误目录与十份子系统规格 |
| 硬规则 | 见 [`AGENTS.md`](../../../AGENTS.md) §5 的编号规则，编号对外有引用，不得改序 |
| 门禁 | 由 ctest 托管的确定性检查（`check_*` 脚本与测试不变量），红灯即阻断合入；声明清单见 `tools/check/declared_gates.txt` |
| 变更提案 | `codespec/changes/<短名>/proposal.md`，触及公共 API / 分层边界 / 后端矩阵 / 性能门槛前先落提案，状态按 已提议 → 实施中 → 已归档 流转 |
| 需求 ID | 形如 `SPEC.<类目>.<域>.<短名>.<三位数字>` 的稳定需求标识，首列登记于 [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md) §5 特性表 |
| 编译层 | `codespec/derived/wiki/`：LLM 依据权威源编译的叙述型衍生物，非契约、按 release 快照 |

## 2 架构与 API

| 术语 | 释义 |
|:---|:---|
| DisplayList | 绘制命令列表，渲染管线的唯一命令来源；由 `RhiBackend` 消费者回放 |
| Painter | 纯软件栅格渲染器，像素输出唯一参考实现（golden SSOT） |
| RhiBackend / SoftwareRhi | 渲染后端抽象及其软件实现；GPU 后端（`GpuGlRhi`、`WgpuRhi`）为可选平级消费者 |
| Surface | 平台抽象的输出表面；`HeadlessSurface` 用于确定性像素测试 |
| NativeViewHost | 原生子视图宿主扩展点（如系统 WebView），像素不进入 `Painter` / `RhiBackend` 帧流 |
| Widget / Modifier | 扁平 UI 原语与单一类型的链式修饰符；概念最小正交、可枚举 |
| Props 对象 | 控件属性写件，链式 `XxxProps().set_x(...)`，无公有字段 |
| 令牌（token） | 主题度量/形状/配色默认值的具名来源；属性空值表示跟随主题 |
| Provider | 显式作用域注入：`Provider<State<T>>` 授予写权限，`Provider<T>` 只注入只读值 |
| State / ReadOnlyState / computed / effect | 响应式四词：可写句柄、只读句柄、派生、副作用（返回 `Subscription`） |
| Resource / StreamResource | 异步作业资源句柄，最后持有者释放时取消未完成作业 |
| Result / Error / Diagnostics | 错误与诊断体系：可预期失败走 `Result`，非法输入降级并产出结构化诊断，不抛异常 |
| 错误 slug | 错误码的冻结对外契约（如 `layout-null-child`）；清单由 `errors.toml` 生成到 [`ERROR_CATALOG.md`](../../ERROR_CATALOG.md) |

## 3 构建与工具

| 术语 | 释义 |
|:---|:---|
| aurora_api.json | 公共 API 机器可读 schema 真值，受 token 预算与同步门禁守护 |
| aurora_mcp / aurora_lsp | 面向 AI 与编辑器的 MCP 服务与 LSP 服务可执行目标 |
| AUPK | 资产包格式 v1（固定 magic bytes、清单字节数），由 `aurora_assets` 管理 |
| golden | 由确定性契约产出的基准快照/产物，入库与当前生成逐字节比对 |
| HeadlessSurface | 无头软件表面，像素断言与 golden 的唯一载体 |

## 4 权威来源

- [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md) §5 特性清单、§8 文档导航、§9 命名速查、§12 版本与稳定性门禁。
- [`CODING_STANDARDS.md`](../../CODING_STANDARDS.md) §6 AI 友好性、§11 命名与编号写法。
- [`CONCEPTS.md`](../../CONCEPTS.md) 核心概念审计与跨框架映射。
