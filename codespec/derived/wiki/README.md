# 编译层（derived wiki）说明

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30

## 1 定位

本目录是 LLM 编译层：按 Karpathy LLM Wiki 方法论，由 LLM 阅读 codespec 权威源文档与代码后编译出的叙述型、互相链接的知识页。它解决两个问题：

- 权威文档体量大、按规范条文组织，第一次接触的人或 Agent 缺少一条低成本的阅读路径。
- 跨模块的「为什么」与「全局图景」散落在多份文档里，需要一次性综合。

## 2 权威边界

- 本目录全部内容是**衍生副本**，不是契约：与权威文档冲突时，一律以 `SPECIFICATIONS.md`、`ARCHITECTURE.md`、`CODING_STANDARDS.md` 与 `specification/` 十篇为准。
- 本目录不参与任何门禁判据、不承载需求 ID；每页末尾「权威来源」列出应回查的源章节。
- 勘误或规则变更必须改源文档，禁止只改本目录；源文档变更后本层在下一个快照重新编译。

## 3 生成与更新

- 快照日期：2026-12-30，基于提出提案时的 dev-1.0.0-alpha.13 工作区编译。
- 更新方式：release 节点或重大重构后，由 LLM 重新通读源文档与代码、重写受影响页面并人工审阅 diff；快照日期随之更新。
- 机器可读索引见 `codespec/INDEX.json`（`derived` 分类）；根目录 `llms.txt` 仅薄入口地图，只链接本目录 README 与 `00-index.md`。

## 4 页面清单

| 页面 | 主题 |
|:---|:---|
| [`00-index.md`](00-index.md) | 导览与按任务阅读路径 |
| [`01-architecture-overview.md`](01-architecture-overview.md) | 分层架构、渲染管线与核心解耦 |
| [`02-concepts-and-state.md`](02-concepts-and-state.md) | 设计原则、响应式状态与错误处理 |
| [`03-rendering-and-layout.md`](03-rendering-and-layout.md) | 布局、软件栅格渲染、几何与资产管线 |
| [`04-widgets-and-modifiers.md`](04-widgets-and-modifiers.md) | 控件模型、修饰符与主题令牌 |
| [`05-events-animation-navigation.md`](05-events-animation-navigation.md) | 事件、焦点、动画与导航 |
| [`06-app-window-platform.md`](06-app-window-platform.md) | 应用、窗口、平台抽象与网络栈 |
| [`07-tooling-build-testing.md`](07-tooling-build-testing.md) | 构建、工具链、测试与门禁 |
| [`08-glossary.md`](08-glossary.md) | 术语表 |
