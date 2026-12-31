# 核心理念：设计原则、状态与错误处理

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 七条设计原则

- **声明式优先**：界面是「状态 → 视图」的纯函数；改状态而非改树。
- **概念最小正交**：控件 + 修饰 + 状态原语，互不重叠。
- **概念可枚举**：全部 UI 原语可枚举、可命名、可映射（见 [`CONCEPTS.md`](../../CONCEPTS.md) §1）。
- **Token 经济**：API 表面紧凑，AI 在有限上下文即可装载全部概念（公共 API 总量受 `check_api_budget` 守护，预算 75,000 tokens）。
- **AI 友好错误**：错误信息携带修复建议与文档锚点。
- **降级而非中止**：非法输入产出 `Diagnostics` 并降级到安全默认，不抛异常。
- **跨平台零依赖**：软件栅格渲染不依赖 GPU；Win32/GDI 零三方依赖；GPU 后端均为可选。

## 2 状态作用域决策树

日常只需要四个词：`State<T>`、`ReadOnlyState<T>`、`computed(fn)`、`effect(fn)`；引入异步或显式取消时才出现 `Resource` 与 `Subscription`。

```text
消费方需要直接改这个值吗？
├─ 需要（本控件或同一来源的多个编辑者） ──► State<T>（可写句柄）
├─ 不需要，但值会变 ─────────────────────► ReadOnlyState<T>
│    ├─ 由其他状态算出 ──────────────────► computed(fn)
│    ├─ 来自异步作业 ────────────────────► Resource<T> → ReadOnlyState<ResourceSnapshot<T>>
│    └─ 父级下发 / 属性常量 ────────────► 参数或属性直传 ReadOnlyState<T>
└─ 值变时要执行副作用 ───────────────────► effect(fn)，返回 Subscription
```

**共享写权限**：跨不相关子树共享时用 `Provider<State<T>>` 显式授予写权限；`Provider<T>` 只注入只读值。应用级长生命周期对象用 `shared_ptr<State<T>>` 自持所有权再下发句柄副本。

**生命周期要点**：

- `State<T>` / `ReadOnlyState<T>` 按值持有的句柄共享来源所有权，复制句柄不新增来源。
- `Subscription` 析构或 `reset()` 即取消，并保活依赖来源。
- `Resource<T>` 在最后一个控制句柄、订阅或派生闭包释放时取消未完成作业。
- `get()` 返回借用，不得跨写入、来源重绑或最后持有者释放保存；跨异步边界先复制数据或持有句柄本身。

## 3 错误与诊断

- 公共 API 以 `Result<T>` / 错误类型表达可预期失败，不抛异常（`Error` 携带 slug、消息、修复建议与 source_location）。
- 错误码清单在 [`ERROR_CATALOG.md`](../../ERROR_CATALOG.md)（由 `errors.toml` 生成）；错误码 slug 冻结为对外契约。
- 非法输入优先产出 `Diagnostics` 并降级；诊断是 `Error` 的视图，可输出统一 JSON。
- 错误处理架构细节见 [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §12。

## 4 权威来源

- [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md) §2 设计原则、§5 特性清单（需求 ID 体系）、§10 API 兼容策略。
- [`CONCEPTS.md`](../../CONCEPTS.md) §2 状态作用域决策树、§3 React / Flutter / Qt 概念映射。
- [`02-state.md`](../../specification/02-state.md)：信号、派生、副作用、订阅生命周期、异步、资源、依赖图与撤销。
- [`01-core.md`](../../specification/01-core.md)：`Result` / `Error` / `Diagnostics` 的精确契约。
