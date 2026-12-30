# 控件、修饰符与主题令牌

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 扁平控件 + 修饰符模型

Aurora 刻意不采用「一切皆包裹控件」的嵌套模型（`Padding` / `Container` / `Opacity` / `ClipRRect`…），而是：

- **扁平控件**：控件集合平铺、可枚举，每个控件只描述自身语义（文本、按钮、输入框、列表等）。
- **单一 `Modifier` 类型**：装饰能力（内边距、尺寸、圆角、透明度、变换、事件修饰等）收敛为一条 `Modifier` 链，约 44 个链式工厂 / 访问器与可枚举的 `Kind` 枚举；扁平 `.modifier` 链比深层嵌套更不易生成错位，也与扁平序列化模型天然契合。

## 2 属性对象与构造纪律

- 属性对象一律用链式写件：`XxxProps().set_x(...)`；`*Props` 无公有字段，指定初始化器编译即红。
- 子节点是构造首参的容器写 `Column({ 子项 }, ColumnProps()...)`；指定初始化器只留给 `Theme` 这类纯数据聚合。
- 多参数构造优先用具名写法而非位置参数，避免顺序错误。
- 每个控件持有 `Modifier` 槽；装饰、命中与绘制由框架统一应用。

## 3 主题与令牌

- 度量 / 形状 / 配色类默认值不写字面量，属性侧用 `std::optional<T>`（空 = 跟随主题）；绘制期经 `resolve_xxx(const BuildContext&)` 读 `inherit_theme(ctx)` 的令牌（`shapes.*` / `spacing.*` / `controls.*` / `roles.*` / `conventions.*`）。
- 主题由 `Theme::from_style(...)` 按平台风格与明暗解算；对比度档位由 `with_accessibility` 控制，`check_theme_contrast` 按 WCAG 4.5 / 3.0 实测。源码中出现 `theme.` 字面量即违规（须经登记表与令牌组派生）。

## 4 自描述与 UI-to-code

- 控件与属性带机器可读元数据（描述符、默认值来源、枚举取值），统一导出到 `aurora_api.json`，供代码生成、校验、Inspector、MCP 与 UI-to-code 消费。
- 控件树可序列化为扁平 JSON、可 diff、可 `apply_patch`，与声明式 API 一一对应；非法树返回带修复建议的结构化错误。

## 5 权威来源

- [`04-widget.md`](../../specification/04-widget.md)：控件基类契约、自描述、控件清单（§3）、可定制性契约（§4）。
- [`07-environment-modifier.md`](../../specification/07-environment-modifier.md)：环境注入、窗口装饰、主题令牌、国际化、Modifier。
- [`CODING_STANDARDS.md`](../../CODING_STANDARDS.md) §6 AI 友好性（扁平模型与 Modifier 的理由）。
- [`GUIDELINE.md`](../../GUIDELINE.md)：可复制的最小控件配方。
