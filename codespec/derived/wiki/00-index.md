# Aurora 编译层导览

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 冲突时以文末「权威来源」为准

## 1 这是一个什么样的库

Aurora 是一个 C++20 跨平台 AI-first GUI 库：声明式 + 响应式 + 概念可枚举，纯软件栅格渲染（`Painter`），单线程 UI、同步事件、细粒度响应式信号，以静态库交付，命名空间 `aurora`，唯一伞头 `include/aurora/aurora.h`。当前处于 alpha 预览期，不构成稳定性承诺。

它的设计目标是让 UI 开发变成「结构化数据描述」问题：用最少的正交概念（控件、修饰、状态原语）表达界面，API 表面紧凑到可以被 AI 在有限上下文里整体装载，错误信息自带修复建议与文档锚点。

## 2 按任务选阅读路径

| 你的任务 | 先读本层 | 回查权威源 |
|:---|:---|:---|
| 快速建立全局认识 | [`01-architecture-overview.md`](01-architecture-overview.md) | [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §2、§5 |
| 写界面、懂状态与错误处理 | [`02-concepts-and-state.md`](02-concepts-and-state.md) | [`CONCEPTS.md`](../../CONCEPTS.md) §2、[`02-state.md`](../../specification/02-state.md) |
| 布局、渲染、几何、资产 | [`03-rendering-and-layout.md`](03-rendering-and-layout.md) | [`03-layout-render.md`](../../specification/03-layout-render.md)、[`10-asset.md`](../../specification/10-asset.md) |
| 写控件、用 Modifier、主题 | [`04-widgets-and-modifiers.md`](04-widgets-and-modifiers.md) | [`04-widget.md`](../../specification/04-widget.md)、[`07-environment-modifier.md`](../../specification/07-environment-modifier.md) |
| 事件、焦点、手势、动画、导航 | [`05-events-animation-navigation.md`](05-events-animation-navigation.md) | [`05-event-navigation.md`](../../specification/05-event-navigation.md) |
| 应用、多窗口、平台与网络 | [`06-app-window-platform.md`](06-app-window-platform.md) | [`06-app-platform.md`](../../specification/06-app-platform.md) |
| 构建、工具链、测试与门禁 | [`07-tooling-build-testing.md`](07-tooling-build-testing.md) | [`BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md)、[`CODING_STANDARDS.md`](../../CODING_STANDARDS.md) |
| 看到不认识的名词 | [`08-glossary.md`](08-glossary.md) | [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md) §9 |

## 3 机器可读入口

- 章节/锚点/需求 ID/token 估算的完整目录：`codespec/INDEX.json`（生成物，勿手改）。
- 仓库根 `llms.txt`：面向外部 Agent 的薄入口地图（只列核心文档、顶层规格与编译层入口；细节用 ripgrep/INDEX.json 定位）。
- 摘录代码配方：权威 [`GUIDELINE.md`](../../GUIDELINE.md)；API 契约以 `aurora_api.json` 与公共头文件为唯一事实。

## 4 权威来源

- [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md)：项目定位（§1）、设计原则（§2）、为什么 AI First（§3）、命名速查（§9）。
- [`ARCHITECTURE.md`](../../ARCHITECTURE.md)：分层架构（§2）、运行时（§3）、设计不变量（§11）。
- [`AGENTS.md`](../../../AGENTS.md)：仓库硬规则与构建/测试命令。
