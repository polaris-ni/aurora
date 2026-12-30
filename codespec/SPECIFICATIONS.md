# Aurora 规格总纲

> **项目名称**：Aurora —— AI-First C++ 跨平台 UI 库
> **设计内核**：声明式、响应式、概念可枚举
> **版本说明**：本文档为设计规格（文档自身无版本号）。库发布版本见 `CHANGELOG.md`（`currentVersion`）；文档与实现冲突时以**代码运行时**为准并回填本文档。
>
> 本文件是**总纲与索引**：定位、设计原则、范围、约束、52 条特性清单与文档导航。各主题的详细契约见 `specification/` 十份子系统文档与五份顶层文档。

---

## 1 项目定位

Aurora 是一个 C++20 跨平台 **AI-first** GUI 库：以「声明式、响应式、概念可枚举」为设计内核，使用纯软件栅格 `Painter` 渲染，**不依赖 GPU**；以**编译型静态库**形式交付（`include/` 放声明，`src/aurora/*.cpp` 放实现），消费者 `#include "aurora/aurora.h"` 并链接静态库。

- 命名空间：`namespace aurora;`，推荐别名 `namespace au = aurora;`
- 入口头：`include/aurora/aurora.h`；另有可选前向声明头 `include/aurora/aurora_fwd.h`（仅前向声明重量级门面类型，供只需指针 / 引用的编译单元降低瞬时包含成本）
- 渲染内核：软件 `Painter`（**无 `Renderer` 接口**）
- 线程模型：单线程 UI、同步事件、响应式细粒度信号

---

## 2 设计原则

- **声明式优先**：界面是「状态 → 视图」的纯函数；改状态而非改树。
- **概念最小正交**：控件 + 修饰 + 状态原语，互不重叠。
- **概念可枚举**：全部 UI 原语可枚举、可命名、可映射（见 [`CONCEPTS.md`](CONCEPTS.md#1-核心概念审计) §1）。
- **Token 经济**：API 表面紧凑，AI 在有限上下文即可装载全部概念。
- **AI 友好错误**：错误信息携带「修复建议」与文档锚点（见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#1-错误处理) §1）。
- **降级而非中止**：非法输入产出 `Diagnostics` 并降级，而非崩溃（见 [`01-core.md`](specification/01-core.md#83-specqualitycoregraceful-degradation001-错误恢复与降级渲染) §8.3）。
- **跨平台零依赖**：核心渲染（软件栅格）不依赖 GPU，且是像素输出唯一参考实现（golden SSOT）；Win32/GDI 零三方依赖；D3D11 仅作可选 GPU 像素上屏（默认 OFF）；GPU 栅格（`GpuGlRhi`，OpenGL 3.3 core，自写 GL loader 零三方，§8.7；`WgpuRhi`，经 wgpu-native 覆盖 Vulkan/D3D12/Metal/GLES，宿主 `WgpuWin32Surface`（Win32）/ `WgpuX11Surface`（X11）/ `WgpuWaylandSurface`（Wayland），§8.8）为 DisplayList 的可选平级消费者（默认 OFF，与软件路径逐公式同源，失败自动回退软件），见 [`03-layout-render.md`](specification/03-layout-render.md#87-gpu-gl-栅格后端gpuglrhi) §8.7/§8.8。

---

## 3 为什么需要 AI First

AI（LLM）使用 UI 库的方式与人类有本质不同：

| 维度 | 人类开发者 | AI / LLM |
|:---|:---|:---|
| 学习方式 | 读文档、看教程、试错 | 基于训练语料中的**模式匹配** |
| 记忆方式 | 理解原理后灵活应用 | 依赖**高频模式**和**一致性** |
| 调试方式 | 设断点、看调用栈、凭经验 | 依赖**错误信息文本**和**代码上下文** |
| 生成方式 | 从需求出发设计 | 从**已有模式**组合拼装 |

Aurora 本质上是一个**把 UI 开发变成「结构化数据描述」问题**的库。AI 最擅长处理结构化的、模式一致的、可验证的任务——Aurora 的设计让 UI 开发恰好落入这个区间。

**AI 生成代码的两大失败来源**：① 内存与所有权错误（悬空指针、use-after-free、泄漏）；② 并发与线程安全错误（死锁、竞态、在错误线程更新 UI）。Aurora 的设计从根本上去除这两类错误的可能性（分别见 SPEC.QUALITY.CORE.MEMORY-SAFETY.001 与单线程 UI 不变量）。

---

## 4 范围、非目标与技术约束

### 4.1 范围

**包含**：声明式组件、响应式状态、布局引擎、软件渲染、平台 Surface（Headless / Win32 / Glfw / X11 / Wayland / Wasm / macOS / Tui）、序列化、导航、动画、异步、定时任务（Scheduler / Timer）、环境注入、偏好与存储、无障碍（a11y，语义树 + 平台桥，见 [`ARCHITECTURE.md` §8.5](ARCHITECTURE.md#85-无障碍桥接platform-accessibility-bridge)）、音频（audio，Web Audio 语义节点图 + 设备后端，见 `03-layout-render.md`）、网络（`aurora::net`：事件驱动传输 + 代理族 + TLS / HTTP / WebSocket 引擎与三态绑定，见 §5 表 `SPEC.*.NET.*` 各行）。

**不包含**：3D、硬件加速渲染、原生控件嵌入、跨进程、复杂数据网格。

### 4.2 非目标

- 不做「又一套 CSS」：布局用代码表达，不引入样式表语言。
- 不做服务端渲染。
- 不做可视化拖拽编辑器（除非社区驱动）。
- 不提供 Playground / REPL；MCP / CLI 与 LSP 已提供（见 SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001）。

### 4.3 技术约束（SPEC.PERF.API.TOKEN-EFFICIENCY.001 Token 效率 + 编译速度约束）

- C++20 最小标准。
- 静态库交付（非 header-only）。
- 软件栅格渲染，核心不依赖 GPU（D3D11 仅用于可选 GPU 像素上屏，默认 OFF；GPU 栅格 `GpuGlRhi` / `WgpuRhi` 为可选平级渲染路径，默认 OFF，契约见 [`03-layout-render.md`](specification/03-layout-render.md#87-gpu-gl-栅格后端gpuglrhi) §8.7/§8.8）。
- Windows 优先验证（Win32/GDI），跨平台后端可选。
- 模板深度 ≤ 3 层，避免模板元编程导致的编译爆炸与不可读错误。
- 头文件尽量只放声明、实现下沉 `src/aurora/*.cpp`，减少编译单元重编范围。
- 平台后端头一律 pimpl 隔离，消费者编译单元不被拉入重型平台头（见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#67-平台后端头必须-pimpl-隔离硬规则) §6.7）。

---

## 5 特性清单（需求 ID 体系，52 条）

需求 ID 形如 `SPEC.<类目>.<域>.[<子域>…]<语义短名>.<数字尾>`：全大写、点分割、层级不限，短名多词用连字符。
类目封闭 6 类（`API` 语言与接口设计原则 / `FEAT` 面向使用者的功能能力 / `QUALITY` 质量不变量与保证 /
`PERF` 效率目标 / `PLATFORM` 平台适配目标 / `TEST` 可验证性机制），域段对齐 `specification/` 的模块切分。
**数字尾是三位序号（`001` 起）**：只有前面的前缀（`SPEC.<类目>.<域>.[<子域>…]<语义短名>`）完全相同时才依次递增
为 `002`、`003`；前缀不同则一律从 `001` 起，因此插入新需求既不改写既有 ID、也不会让任何引用偏移。
`§N` 只表示章节号，需求引用一律写需求 ID。
下表给出每条需求的**规格落点**（文档 + 章节）。

| 需求 ID | 特性 | 核心目标 | 规格落点 |
|:---|:---|:---|:---|
| SPEC.API.DECLARATIVE-DUAL-API.001 | 声明式双模 API（链式 / 分步 / 配置块等价） | AI 易生成 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#111-specapideclarative-dual-api001-声明式双模-api链式--分步--配置块等价) §11.1 |
| SPEC.API.NAMING-CONSISTENCY.001 | 极致命名一致性 + 扁平命名空间 | AI 易补全 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#112-specapinaming-consistency001-极致命名一致性--扁平命名空间) §11.2 |
| SPEC.API.MINIMAL-COMPOSITION.001 | 正交可组合的最小核心 API | AI 少幻觉 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#113-specapiminimal-composition001-正交可组合的最小核心-api) §11.3 |
| SPEC.API.STRONG-TYPES.001 | 强类型 + 单位标注 + 编译期校验；公开 `enum class` 定义处登记 `EnumTraits` 且成员名唯一线格式 | 编译即验证、枚举字符串可往返 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#114-specapistrong-types001-强类型--单位标注--编译期校验) §11.4 |
| SPEC.API.SENSIBLE-DEFAULTS.001 | 合理默认值（声明处可见；度量与配色默认值 = 平台风格解算出的整套主题令牌） | AI 少写少错 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#115-specapisensible-defaults001-合理默认值声明处可见) §11.5 |
| SPEC.FEAT.STATE.SIGNAL-STATE.001 | 单向数据流 + 细粒度信号状态模型 | AI 易理解状态 | [`02-state.md`](specification/02-state.md#71-specfeatstatesignal-state001-单向数据流与细粒度信号状态模型) §7.1 |
| SPEC.FEAT.WIDGET.FLAT-COMPONENTS.001 | 扁平组合模型 + 共享所有权组件（命中链解引用一律经 `lock()` 持强引用） | AI 易追踪逻辑 | [`04-widget.md`](specification/04-widget.md#61-specfeatwidgetflat-components001-扁平组合模型--共享所有权组件) §6.1 |
| SPEC.API.EXPLICIT-FIRST.001 | 显式优于隐式（含样式继承） | AI 无理解盲区 | [`05-event-navigation.md`](specification/05-event-navigation.md#81-specapiexplicit-first001-显式优于隐式含样式继承) §8.1 |
| SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 | 结构化错误信息（JSON 可解析） | AI 易调试 | [`08-tooling.md`](specification/08-tooling.md#101-specqualitycorestructured-error001-结构化错误信息json-可解析) §10.1 |
| SPEC.FEAT.TOOLING.UI-INSPECTOR.001 | 内置 UI Inspector（HTTP / MCP 接口） | AI 可观测运行时 | [`08-tooling.md`](specification/08-tooling.md#102-specfeattoolingui-inspector001-内置-ui-inspector) §10.2 |
| SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001 | 确定性渲染 + 逻辑快照测试 | AI 可验证正确性 | [`03-layout-render.md`](specification/03-layout-render.md#101-spectestrenderdeterministic-snapshot001-确定性渲染--逻辑快照测试) §10.1 |
| SPEC.FEAT.TOOLING.API-SCHEMA.001 | 机器可读 API Schema | AI 工具链直接消费 | [`08-tooling.md`](specification/08-tooling.md#103-specfeattoolingapi-schema001-机器可读-api-schema) §10.3（工具链侧）、[`07-environment-modifier.md`](specification/07-environment-modifier.md#81-specfeattoolingapi-schema001-机器可读-api-schema) §8.1（控件自描述侧） |
| SPEC.FEAT.TOOLING.UI-SERIALIZATION.001 | UI 树序列化 + 差分 Patch 协议 | AI 可增量修改 UI | [`08-tooling.md`](specification/08-tooling.md#104-specfeattoolingui-serialization001-ui-树序列化--差分-patch-协议) §10.4 |
| SPEC.PLATFORM.ZERO-IFDEF.001 | 零 `#ifdef` 跨平台 + 插件式平台扩展 | AI 无需处理平台分支 | [`06-app-platform/12-requirements.md`](specification/06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展) §12.1 |
| SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001 | 跨平台一致行为 + 黄金文件验证 | AI 无需考虑平台差异 | [`06-app-platform/12-requirements.md`](specification/06-app-platform/12-requirements.md#122-specplatformconsistent-behavior001-跨平台一致行为--黄金文件验证) §12.2 |
| SPEC.FEAT.TOOLING.RECIPE-DOCS.001 | 示例驱动文档（Recipe 形式） | AI 从示例高效学习 | [`08-tooling.md`](specification/08-tooling.md#105-specfeattoolingrecipe-docs001-示例驱动文档recipe-形式) §10.5 |
| SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001 | LSP / MCP Server / CLI 工具链 | AI Agent 直接集成 | [`08-tooling.md`](specification/08-tooling.md#106-specfeattoolingai-toolchain001-lsp--mcp-server--cli-工具链) §10.6、[`09-cli.md`](specification/09-cli.md#101-specfeattoolingai-toolchain001-lsp--mcp-server--cli-工具链) §10.1（argv 解析底座） |
| SPEC.QUALITY.CORE.MEMORY-SAFETY.001 | 安全的内存与所有权模型 | AI 生成无内存错误的代码 | [`01-core.md`](specification/01-core.md#81-specqualitycorememory-safety001-安全的内存与所有权模型) §8.1 |
| SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 | 结构化异步与并发模型（进程级唯一队列 `MainQueue` + 值班租约；发起需循环在场、落地晚于打烊 = 取消、无就地回退；`Task<T>::blocking_wait` 为循环外取结果出口） | AI 轻松处理耗时操作 | [`01-core.md`](specification/01-core.md#82-specfeatcoreasync-concurrency001-结构化异步与并发模型) §8.2、[`02-state.md`](specification/02-state.md#72-specfeatcoreasync-concurrency001-结构化异步与并发模型异步侧契约) §7.2 |
| SPEC.QUALITY.LAYOUT.ALGEBRA.001 | 布局系统的代数一致性 | AI 可推理尺寸和位置 | [`03-layout-render.md`](specification/03-layout-render.md#102-specqualitylayoutalgebra001-布局系统的代数一致性) §10.2 |
| SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001 | 错误恢复与降级渲染 | AI 生成的错误 UI 不会崩溃 | [`01-core.md`](specification/01-core.md#83-specqualitycoregraceful-degradation001-错误恢复与降级渲染) §8.3 |
| SPEC.FEAT.TOOLING.UI-TO-CODE.001 | 可逆性：UI → 代码的参考还原 | AI 可分析现有界面并重构 | [`08-tooling.md`](specification/08-tooling.md#107-specfeattoolingui-to-code001-可逆性ui--代码的参考还原) §10.7（工具链侧）、[`04-widget.md`](specification/04-widget.md#62-specfeattoolingui-to-code001-可逆性ui--代码的参考还原控件侧) §6.2（控件侧） |
| SPEC.QUALITY.CORE.PARTIAL-TOLERANCE.001 | 部分代码容错（半成品可编译可运行） | AI 可增量开发 | [`01-core.md`](specification/01-core.md#84-specqualitycorepartial-tolerance001-部分代码容错半成品可编译可运行) §8.4 |
| SPEC.PERF.API.TOKEN-EFFICIENCY.001 | Token 效率 + 编译速度约束 | AI 迭代循环效率 | 本文 §4.3 |
| SPEC.FEAT.APP.MULTI-WINDOW.001 | 多窗口（一个进程多个顶层窗口） | AI 生成的复合应用可多窗协同，且不退化单窗调用模型；逐窗几何记忆（尺寸 / 位置 / 几何态三项落盘，重启后几何态经幂等原语追回那一档，`Minimized` 按政策恢复为 `Normal`）；窗口关闭请求可经闸门在销毁前可否决（来源三档 + 边沿闩一次一问 + fail-open 后置条件）；活动窗口寻址（`Application::active_window()` 答「最近一次用户输入派发的目的窗口」，**不等价于 OS 前台窗**，记账 O(1)、回收即清号）；OS 明暗偏好的应用级聚合读点（`os_color_scheme_state()` / `set_on_os_color_scheme()` / 显式 seed `refresh_os_color_scheme()`，跨宿主同值只通知一次、原值透传不回落）；运行期窗口显隐与置顶开关（`Surface` / `Window` 的 `set_visible` / `is_visible` / `set_always_on_top` / `is_always_on_top`，建窗档只是初值；Win32 / D3D11 / macOS 三档已接线，显示档不抢焦点、置顶切换不动几何；未接线后端是可观测 no-op，先查 `capabilities().runtime_visibility` / `runtime_always_on_top`）；程序化窗控四槽（`minimize` / `toggle_maximize` / `set_window_mode` / `set_fullscreen`，Win32 / D3D11 / Wayland / macOS / X11 / GLFW 六家桌面后端全部接通——Win32 / D3D11 经 `Win32Host` 目标态、X11 经 `XIconifyWindow` 与 `_NET_WM_STATE_*` 原子、GLFW 经 `glfwIconifyWindow` / `glfwMaximizeWindow` 与 borderless 全屏，能力位 `runtime_window_mode` / `runtime_fullscreen` 按「公共入口是否全部接通」申报为 true；WASM / Headless 恒 false）；无边框窗口的拖边缩放（`WindowResizeGrip` 把边缘带上的按下翻译成 `WindowChrome::begin_resize`，八档边档配四档光标、非 `Normal` 窗口模式不命中；D3D11 与 wgpu 面按既有缺口不转发，控件在那里是可观测的 no-op） | [`06-app-platform/02-application-scene-2.md`](specification/06-app-platform/02-application-scene-2.md#24-多窗口) §2.4（活动窗口查询 / 关闭请求闸门）/ §3.6（建窗可见性档与运行期显隐 / 置顶）/ §5（能力位与置位矩阵）/ §6.2（应用级聚合与聚合范围差异、`compute_window_state` 的 `on_screen` 输入） |
| SPEC.FEAT.WIDGET.LAYOUT.BASELINE-ALIGN.001 | 交叉轴基线对齐（`CrossAxisAlignment::Baseline`） | 同一行内文本与控件的首行基线共线（含 Modifier 内边距与退化路径） | [`03-layout-render.md`](specification/03-layout-render.md#38-交叉轴对齐) §3.8、[`04-widget.md`](specification/04-widget.md#33-布局容器) §3.3 |
| SPEC.FEAT.WIDGET.LAYOUT.SCROLL-RESTORE.001 | 滚动位置保存/恢复（`app::ScrollStorage`） | 重建 / 重启后滚动位置可还原，且多窗口与同键争用不串味 | [`06-app-platform/09-preferences-storage.md`](specification/06-app-platform/09-preferences-storage.md#93-scrollstorage) §9.3、[`04-widget.md`](specification/04-widget.md#33-布局容器) §3.3 |
| SPEC.FEAT.WIDGET.DATA.LIST-REORDER.001 | 列表拖拽重排（`ReorderableList`） | 用户可拖动条目换位：跟手 / 让位 / 近边缘自动滚动 / 落位动画，数据由控件改写 | [`04-widget.md`](specification/04-widget.md#34-列表与虚拟化) §3.4、[`GUIDELINE.md`](GUIDELINE.md#36-列表拖拽重排) §36 |
| SPEC.FEAT.WIDGET.SCROLL-INTERACTION.001 | 滚动交互增强（`ScrollSnap` / `PullToRefresh` / `StickyHeader` / `offset_signal` / 滚动条可视化：`Classic` 收缩内容盒恒绘、`Overlay` 浮层悬停显现两档、拖拽 / 轨道翻页 / 悬停加粗） | 轮播整页对齐、分组头部钉顶、到顶下拉即刷新、嵌套滚动余量移交，且全程尊重 reduce-motion；虚拟列表另有三条运行期入口——条目内容刷新 `invalidate_items`（只置位、下一帧回收重建）、布局前即可表达的末尾锚定 `scroll_to_end`（走显式待定偏移，优先于 `restore_key`）、偏移变更回调 `set_on_scroll_changed`（不进依赖收集作用域也有旁听口，落位才通知）；滚动条经共用纯函数内核（几何 / 拖拽 / 翻页 / 悬停）逐位同构，色走 `scrollbar_thumb` / `scrollbar_track` 两枚角色，基线逐像素可判 | [`04-widget.md`](specification/04-widget.md#33-布局容器) §3.3、§3.4、§4.1（滚动条几何、模式与交互）、[`05-event-navigation.md`](specification/05-event-navigation.md#31-eventdispatcher) §3.1（滚动条拖拽为指针捕获消费者）、§3.2（条带自交自身）、§3.3、§5.2、[`06-app-platform/03-window-frameloop.md`](specification/06-app-platform/03-window-frameloop.md#31-帧循环) §3.1（帧计时去留）、[`GUIDELINE.md`](GUIDELINE.md#38-滚动增强吸附分页--下拉刷新--吸顶头部--滚动驱动动画) §38 |
| SPEC.FEAT.CORE.JSON.001 | 自研 JSON 值容器与编解码器（`au::json`） | AI 可在无第三方 JSON 依赖下解析（DOM / SAX 双出口）/ 构造 / 序列化，按 RFC 6901 路径寻址读写删，读缺失键不隐式变更文档，并通过外部语料的 RFC 8259 合规验收 | [`01-core.md`](specification/01-core.md#9-json-值容器corejsonh) §9、[`GUIDELINE.md`](GUIDELINE.md#42-json-值容器aujson) §42 |
| SPEC.FEAT.APP.SYSTEM-DRAG-DROP.001 | 系统级拖放（OS↔应用跨进程互操作：enter / over / leave / drop 四态事件族、MIME 载荷、Copy / Move / Link 动作协商、拖入反馈与拖出发起；`text/uri-list` 解码出口有结构性非法条目闸门，真实路径边界归调用方） | AI 可让应用与资源管理器 / 其他应用互拖文件与文本，拖入反馈与动作协商跨后端一致 | [`05-event-navigation.md`](specification/05-event-navigation.md#52-拖拽) §5.2、[`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8 |
| SPEC.FEAT.APP.CLIPBOARD-RICH-FORMATS.001 | 剪贴板富格式（files / uri-list / HTML / 自定义 MIME；uri-list 解码出口有结构性非法条目闸门，真实路径边界归调用方） | AI 可实现文件清单与富文本的剪贴板交互；MIME 词汇与空口径同系统拖放一致 | [`06-app-platform/08-platform-shell-2.md`](specification/06-app-platform/08-platform-shell-2.md#82-剪贴板) §8.2 |
| SPEC.FEAT.APP.NATIVE-MENU-BAR.001 | 原生菜单栏（MenuModel 单一真源 + 原生渲染桥：Win32 `HMENU` 与 macOS `NSMenu` 两座桥已落地；Linux 无 OS 级菜单栏机制，能力位如实为 `false` 并回落自绘） | AI 声明一次菜单即获原生渲染（Win32 / macOS），自绘与原生二显一存、不建平行菜单 API；桥缺位平台应用内菜单行为一致，安装入口明确报错（`native-menu-unsupported`）而非静默 | [`06-app-platform/08-platform-shell-3.md`](specification/06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示) §8.4 |
| SPEC.FEAT.APP.RECENT-DOCUMENTS.001 | 最近文档列表（应用内 store 持久化 + OS 级投影：显式 `project_to_os` / `clear_os_projection`、平台无关投影计划、Win32 `SHAddToRecentDocs` 桥与 macOS `NSDocumentController` 桥、投影记账撤销） | AI 可实现跨重启的最近文档，并让用户在系统入口（跳转列表 / 资源管理器「最近」/ Dock 最近文档）看到同一批文档；OS 级投影缺位（Linux 无该机制，能力位如实为 `false`）时应用内列表全平台行为一致、投影入口明确报错而不静默 | [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8.10 |
| SPEC.FEAT.APP.FILE-DIALOG.001 | 文件 / 目录选择器（三入口共用 `Options`：标题、初始目录、建议文件名、缺省扩展名、筛选器；Win32 COM 腿、macOS 原生 NSOpenPanel / NSSavePanel 腿与桌面自绘腿三真实现 + 内联回退腿） | AI 声明一次 `Options` 即得「打开到哪、叫什么名、什么类型」的完整意图，三条真实现腿逐格真实消费（`suggested_name` 只另存为消费、`initial_dir` 不可解析时留 WARN 并按 OS 默认位置降级；macOS 原生面板无命名筛选器，`Filter::name` 在该腿如实不消费、扩展名折成类型白名单）；无真实选择器平台仅保钩子语义、无上下文等价取消，取消恒为 `Ok(空)` 不是 `Error` | [`06-app-platform/08-platform-shell.md`](specification/06-app-platform/08-platform-shell.md#81-文件对话框) §8.1 |
| SPEC.FEAT.APP.PRINT-SESSION.001 | 文档输出与打印会话（跨平台多页栅格入 PDF：毫米纸张几何 + DPI 栅格、逐页绘制回调、不透明合成；Windows GDI / macOS AppKit 打印会话；打印面板自绘） | AI 可把界面按纸张几何与目标 DPI 导出为可打印 PDF 或直接送打印机；**栅格入 PDF 的三条局限**（文本不可选不可搜 / 放大失真 / 体积随页数线性膨胀）在需求层明示；Linux 不声称原生打印会话（能力位如实为 `false`），无打印机时返回空列表配 `Ok` 而非错误 | [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8.11、§8.12 |
| SPEC.FEAT.APP.URL-SCHEME.001 | URL 方案注册与单实例转交（用户级登记：Windows `HKCU\Software\Classes` / Linux 桌面条目 + `mimeapps.list` / macOS 包内 `CFBundleURLTypes`；归属校验后撤销；命令行 URI 交付已运行实例） | AI 可让应用被系统深链唤起，且第二个进程把 URI 交给已运行实例、失败时回落为新实例（不「闪一个空窗」也不默默退出）；撤销不越过别人的登记，Linux 本机通道落在 0700 私有目录而非 `/tmp` | [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8.13 |
| SPEC.FEAT.APP.FILE-ASSOCIATION.001 | 文件关联查询与声明候选（Win32 `HKCU` ProgID + `RegisteredApplications`/Capabilities、macOS UTI + Launch Services、Linux `mimeapps.list` 的 `[Added Associations]`；扩展名规范化 + 扩展名→MIME 单一真源） | AI 可查询某扩展名当前归谁、声明本应用可处理它，并出现在系统「打开方式」候选里；**不抢占默认处理程序**（默认归用户偏好），撤销只摘本应用的声明 | [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8.14 |
| SPEC.FEAT.APP.RUN-AT-LOGIN.001 | 登录项三态（`Enabled` / `Disabled` / `Unsupported`；Windows `HKCU` Run 值 + `StartupApproved` 禁用记录、Linux 自动启动桌面条目的 `Hidden=` 开关键、macOS `SMAppService`） | AI 能区分「未设置 / 用户禁用 / 本机无机制 / 查询失败」，用户手工禁用的条目保留实体、不被「删文件当禁用」抹掉；沙箱 / 裸可执行形态如实报 `Unsupported` 并点名成因 | [`06-app-platform/05-platform-query.md`](specification/06-app-platform/05-platform-query.md#5-运行时平台查询) §5、§8.15 |
| SPEC.FEAT.NET.ENGINE-PLUGGABILITY.001 | 可插拔网络引擎（公共 API 面不加宏，实现按平台引擎可选） | AI 生成的网络代码零 `#ifdef`、无能力平台明确降级报错而非静默失败 | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 |
| SPEC.PLATFORM.NET.EVENT-SOURCE.001 | 事件循环网络完成事件与通用事件源注册口 | 网络结果恒回主线程投递，UI 线程不阻塞在 I/O 等待上 | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 |
| SPEC.FEAT.NET.TRANSPORT-SUITE.001 | 异步 TCP / UDP / 本地 IPC（UDS / NamedPipe）传输族，含 DNS 双栈与竞速、代理族（`CONNECT` / SOCKS5 / 系统与环境变量）、分帧工具与读写背压 | 可连任意主机、可监听服务、可取消，为第三方非阻塞会话（如 SSH）提供字节流底座，且慢消费者不导致无界缓冲；阻塞监听口的关闭唤醒为有定义的并发操作（句柄原子交换、读侧单次快照） | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 |
| SPEC.PLATFORM.NET.TLS-BACKEND.001 | TLS 通道（可插拔后端注册表：系统栈引擎与使用方 provider **共存装配** + 每次握手指定后端 + 默认证书校验与自定义信任根） | 加密通道与明文流同构，上层协议无需感知，校验失败即断连；后端可注入 / 可注销 / 可查询，缺省走有序候选链、回落只发生在握手开始前，显式指定后端则绝不换腿；名字判定按 SAN 优先（SAN 扩展存在即不再回看 CN），CN-only 分叉由跨后端对账用例记录 | [`06-app-platform/088-net-tls-http.md`](specification/06-app-platform/088-net-tls-http.md#8818-tls-通道tlstransport-会话状态机与可插拔后端注册表tls-切片) §8.8.18 |
| SPEC.FEAT.NET.HTTP-CLIENT.001 | HTTP/1.1 客户端（`Url` 值类型 / 基础请求集 / 流式与帧对齐进度 / gzip 透明解压 / 条件请求与内存缓存 / Cookie / 认证 / SSE / 交换钩子（客户端级登记链：只读请求视图 + 头改写通道 / `send` 上短路交付）） | AI 可直接拉取数据与资源，手拼 URL 与静默字符集替换这类高频错误在类型层消失，大文件不占满内存，跨平台协议语义逐值一致；协程等待体的完成决议跨线程串行、恰好一次恢复 | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 |
| SPEC.FEAT.NET.WEBSOCKET.001 | WebSocket 客户端（RFC 6455 握手 / 分帧 / ping-pong / close code） | 长连接双向增量数据可订阅，帧上限与关闭语义明确 | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 |
| SPEC.FEAT.NET.DECLARATIVE-BINDING.001 | 异步结果三态响应式绑定（`state` 模块的 `Resource` / `StreamResource`） | 请求即状态源，`loading / ready / failed` 定点刷新，重发自动取消前序且宿主失效不回调 | [`02-state.md`](specification/02-state.md#73-specfeatnetdeclarative-binding001-异步结果三态响应式绑定) §7.3 |
| SPEC.FEAT.NET.OBSERVABILITY.001 | 网络活动可观测（进程级事件总线与活动存储、请求时间线 + 活动表、Inspector / MCP 暴露、凭据分级强制脱敏） | AI 能从一次界面异常按 `X-Request-Id` 反查到每一跳的耗时、失败阶段与归因，且四个导出面（`Timeline` / `InspectorJson` / `Log` / `ErrorDetail`）在宿主策略下均不泄漏凭据原值；Release 构建如实回 unavailable 而非静默假成功 | [`06-app-platform/088-net-observe.md`](specification/06-app-platform/088-net-observe.md#8836-网络事件总线与进程级活动存储neteventsink--activityoptions--七枚配置与查询口) §8.8.36–§8.8.39、[`08-tooling.md`](specification/08-tooling.md#102-specfeattoolingui-inspector001-内置-ui-inspector) §10.2、[`ARCHITECTURE.md`](ARCHITECTURE.md#14-测试与-ci-架构) §14 |
| SPEC.FEAT.NET.CONNECTIVITY.001 | 网络链路态监听（同步采集腿读 OS 事实：Windows 路由 / 接口表、Linux 路由伪文件 + sysfs `operstate`、macOS `SystemConfiguration` 动态存储的全局 IPv4/IPv6 键；不对称三态状态机、变更订阅与建连旁证插队） | AI 能把一批失败归因到同一场链路故障（`/api/network` 的 `connectivity` 字段与 `snapshot()` 同源），且库**不因此拒发任何请求**——链路态只是读者可查询的事实与退避提示，闸仍只在 `NetPolicy` 与能力闸；无源与读不到一律如实回 `Unknown`，不折算成离线也不折算成在线 | [`06-app-platform/088-net-observe-4.md`](specification/06-app-platform/088-net-observe-4.md#8841-链路态监听同步采集腿不对称状态机与变更订阅networkstate--connectivitysource--connectivitychangecause--connectivityfact--connectivitychange--connectivityoptions--connectivitymonitor--connectivityregistration) §8.8.41 |
| SPEC.TEST.NET.OFFLINE-FIXTURE.001 | 可注入假引擎与离线网络夹具（`FakeEngine` + 条件等待辅助） | 超时、取消、半关闭、TLS 失败等故障可在禁网 CI 内逐值断言，网络行为可验证性不退化 | [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8、[`ARCHITECTURE.md`](ARCHITECTURE.md#14-测试与-ci-架构) §14 |
| SPEC.PERF.RUNTIME.FRAME-BUDGET.001 | 量化运行时性能需求（帧预算与分位数口径、按测试环境分桶的结构化读数与同机交错对照） | 跨提交趋势可比对且性能退化可检出，不承诺跨机器绝对数值 | [`08-tooling.md`](specification/08-tooling.md#74-工具可执行与自定义目标) §7.4、[`GUIDELINE.md`](GUIDELINE.md#14-渲染性能测量确定性基准) §14 |
| SPEC.FEAT.RENDER.MATERIAL-EFFECTS.001 | 材质效果原语与可回放效果命令（`effects.h` 参数契约：背景滤镜 / 折射 / 颜色矩阵 / 噪声 / 形状阴影（含内阴影与 `spread`）/ 渐变描边 / 椭圆；`PaintKind` 11–16 与 `CmdKind` 效果命令追加不改既有值；`RhiCapabilities` 四个效果能力位，软件后端恒为 `true` 且八枚原语全部落像素，其余后端未实现时逐条计入 `FrameStats::skipped_cmds` 并按命令种类各记一次 `Warn`） | 效果参数以「一份 spec、一条命令、双端同源解释」进入命令流：软件路径是唯一像素基准，`replay(Painter &)` 与 `replay(rhi::RhiBackend &)` 逐位一致；GPU 路径按能力位降级不静默出错；色彩矩阵为首个全量实现的参考效果（sRGB 归一化域计算、恒等矩阵逐位不变快路、强度混合与 `blend_region` 同式），其余七枚原语的像素语义、退化档与既有原语的逐位等价判据见 §11.4 | [`03-layout-render.md`](specification/03-layout-render.md#11-效果命令与参数契约specfeatrendermaterial-effects001) §11（效果命令与参数契约）、[`04-widget.md`](specification/04-widget.md) 修饰链效果属性、[`07-environment-modifier.md`](specification/07-environment-modifier.md) 效果节点链序、[`ARCHITECTURE.md`](ARCHITECTURE.md) 设计不变量 |
| SPEC.FEAT.ASSET.PIPELINE.001 | 统一资产管理（`AssetPath` 逻辑路径唯一身份、JSON 清单 schema 1、`AUPK` v1 确定性包、变体打分解析、四类生命周期 `AssetValue`/`AssetReader`/`AssetLease`/`AssetDocument`、目录 / 内存 / 包 / 内嵌来源、热重载、`aurora_assets` 工具与 CMake 助手、`Environment` 经 `with<AssetManager*>` 注入） | AI 能按逻辑路径枚举与加载资产，同一请求在单源 / 多源 / 打包 / 内嵌形态下解析结果一致；路径、清单、包哈希与变体打分全部确定性可校验，热重载走显式 `poll()` 且旧值快照继续有效 | [`10-asset.md`](specification/10-asset.md#101-模块边界与公共头) §10.1–§10.12（逻辑路径 / 清单 schema / 变体打分 / AUPK v1 / 来源 / 生命周期 / 热重载 / 工具 / CMake） |

---

## 6 特性间的张力与取舍

| 张力对 | 冲突点 | 解决方案 |
|:---|:---|:---|
| SPEC.API.SENSIBLE-DEFAULTS.001 默认值 vs SPEC.API.EXPLICIT-FIRST.001 显式 | 默认值是「隐式」的 | **默认值在声明处可见**（LSP hover 显示），运行时可查询 `Xxx::defaults()`，但代码中可省略 |
| SPEC.API.DECLARATIVE-DUAL-API.001 链式 vs SPEC.API.MINIMAL-COMPOSITION.001 最小 API | 链式需要每个方法返回 `this`，增加 API 面 | 链式方法 = 属性 setter 的语法糖，不增加新概念 |
| SPEC.FEAT.STATE.SIGNAL-STATE.001 细粒度信号 vs SPEC.FEAT.WIDGET.FLAT-COMPONENTS.001 共享所有权 | 信号变化需定点刷新，但组件树需可被复制 / 移动 | `Node` 持有 `shared_ptr<Widget>`（拷贝即共享），信号变化仅重绘依赖组件（见 SPEC.FEAT.WIDGET.FLAT-COMPONENTS.001 / SPEC.QUALITY.CORE.MEMORY-SAFETY.001） |
| SPEC.API.STRONG-TYPES.001 强类型 vs 编译速度 | 大量模板 / 概念检查拖慢编译 | 核心路径用简单类型，高级校验放在**独立验证工具**中（CLI），不阻塞编译 |
| SPEC.FEAT.TOOLING.API-SCHEMA.001 机器 Schema vs SPEC.API.NAMING-CONSISTENCY.001 命名一致 | Schema 需要额外维护 | Schema 从代码**自动生成**（`gen_api_tools`），保证与实现同步 |
| SPEC.FEAT.STATE.SIGNAL-STATE.001 信号刷新 vs 高频交互 | 每帧走全链路延迟不可接受 | 默认细粒度信号定点刷新；高频绘制用 `Canvas` opt-in |
| SPEC.QUALITY.CORE.MEMORY-SAFETY.001 单线程 UI vs SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 异步 | 异步结果需回 UI 线程 | `au::async` 经进程级唯一队列 `MainQueue` 回投值班循环；发起需循环在场，打烊后落地 = 取消（无就地回退） |
| SPEC.API.NAMING-CONSISTENCY.001 命名一致 vs 历史 API | AI 可能混用新旧命名 | 文档统一 snake_case 属性 + CamelCase 类型，废弃名仅在兼容层标注 |

---

## 7 分层蓝图

```text
┌──────────────────────────────────────────────────────────────┐
│                  Aurora AI Tooling Layer                      │
│   aurora_mcp · aurora_lsp · aurora_cli · itest_ai_compat      │
│   aurora_api.json · Recipe Search · Diff Patch · to_code()   │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Serialization Layer                   │
│   to_json / from_json · diff / apply_patch                   │
│   to_yaml · to_code · canonical form                         │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Component Layer                       │
│   控件清单（见 04-widget.md）· 共享所有权(shared_ptr<Node>)   │
│   稳定 ID(Node::id) · 双模 API · 降级渲染 · 部分代码容错      │
├──────────────────────────────────────────────────────────────┤
│   Modifier · 动画(Animator) · 环境(Provider) · 导航(Navigator)│
│   序列化(to_json/diff) · i18n(LocalizedString) · 焦点管理     │
├──────────────────────────────────────────────────────────────┤
│                  Aurora State + Event Layer                   │
│   句柄 State / ReadOnlyState · 派生 computed · 副作用 effect  │
│   细粒度定点刷新 · Canvas 高频 opt-in                         │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Async Layer                           │
│   ThreadPool(有界 worker) · async() · co_async()              │
│   CoroTask<T> 协程 · 自动 UI 线程回归 · 取消 / 超时           │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Layout Engine                         │
│   正交原语 + 组合配方 · 代数一致盒模型                        │
│   无边距合并 · 显式百分比参照 · 溢出策略 · 确定性求解         │
│   两遍布局（宽 → 高）· 动画不影响布局                         │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Platform Abstraction                  │
│   运行时能力查询 · 插件式扩展 · Surface 后端家族              │
│   Win / Mac / Linux(X11·Wayland) / Web(WASM) / Headless       │
├──────────────────────────────────────────────────────────────┤
│                  Aurora Rendering Core                        │
│   自研光栅化 · 像素级一致 · 离屏渲染 · 无头模式               │
│   结构快照 · 盒模型快照 · 像素快照                            │
└──────────────────────────────────────────────────────────────┘
```

---

## 8 文档导航

### 8.1 子系统规格（`specification/`）

| 文档 | 覆盖 |
|:---|:---|
| [`01-core.md`](specification/01-core.md) | 基础层 `core/`：几何与尺寸意图、错误与结果、诊断与降级、日志、线程池、JSON 值容器、`au::TODO`；需求 SPEC.QUALITY.CORE.MEMORY-SAFETY.001 / SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 / SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001 / SPEC.QUALITY.CORE.PARTIAL-TOLERANCE.001 / SPEC.FEAT.CORE.JSON.001 |
| [`02-state.md`](specification/02-state.md) | 响应式 `state/`：状态句柄、派生与副作用、订阅生命周期、异步、资源快照、依赖图与撤销；需求 SPEC.FEAT.STATE.SIGNAL-STATE.001 / SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 / SPEC.FEAT.NET.DECLARATIVE-BINDING.001 |
| [`03-layout-render.md`](specification/03-layout-render.md) | `layout/` + `render/` + `image/` + `media/`：布局协议、Flex / Grid 算法、Painter、字体引擎、Surface 与后端、音频图（Web Audio 语义节点图 + WASAPI / ALSA / CoreAudio / Web Audio 四端设备层）；需求 SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001 / SPEC.QUALITY.LAYOUT.ALGEBRA.001 |
| [`04-widget.md`](specification/04-widget.md) | `widget/` + `ui/`：控件基类契约、自描述、控件清单、可定制性契约；需求 SPEC.FEAT.WIDGET.FLAT-COMPONENTS.001 / SPEC.FEAT.TOOLING.UI-TO-CODE.001 |
| [`05-event-navigation.md`](specification/05-event-navigation.md) | `event/` + `animation/` + `navigation/`：事件模型、命中测试、焦点、手势、动画、页面栈；需求 SPEC.API.EXPLICIT-FIRST.001 |
| [`06-app-platform.md`](specification/06-app-platform.md) | `app/` + `window/`（平台 API 在 `window/platform.h`）+ `preferences/` + `storage/` + `perf/` + `debug/`：应用驱动、多窗口容器（`WindowHost`）、帧循环、窗口生命周期、定时任务、平台 Shell、持久化、调试门面；需求 SPEC.PLATFORM.ZERO-IFDEF.001 / SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001 / SPEC.FEAT.APP.MULTI-WINDOW.001
| [`07-environment-modifier.md`](specification/07-environment-modifier.md) | `environment/` + `theming/` + `i18n/` + `modifier/`：环境注入、媒体查询、窗口装饰、主题、国际化、Modifier；需求 SPEC.FEAT.TOOLING.API-SCHEMA.001 |
| [`08-tooling.md`](specification/08-tooling.md) | 序列化 / 代码生成 / YAML、控件树检查、Inspector 面板与远程服务、自描述发现、MCP / CLI / LSP、测试原语、日志通道；需求 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 / SPEC.FEAT.TOOLING.UI-INSPECTOR.001 / SPEC.FEAT.TOOLING.API-SCHEMA.001 / SPEC.FEAT.TOOLING.UI-SERIALIZATION.001 / SPEC.FEAT.TOOLING.RECIPE-DOCS.001 / SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001 / SPEC.FEAT.TOOLING.UI-TO-CODE.001 / SPEC.PERF.RUNTIME.FRAME-BUDGET.001 |
| [`09-cli.md`](specification/09-cli.md) | `cli/`：argv → 强类型值的声明表驱动解析（GNU/POSIX 语法全集、`cli-*` 错误码、usage / help / schema 派生视图），工具链与 demo 的共用底座；需求 SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001 |
| [`10-asset.md`](specification/10-asset.md) | `asset/`：逻辑路径、清单 schema 1、变体打分、AUPK v1 包、来源与挂载、四类生命周期与缓存、热重载、适配器、`aurora_assets` 工具与 CMake 助手；需求 SPEC.FEAT.ASSET.PIPELINE.001 |

### 8.2 顶层文档（`codespec/`）

| 文档 | 角色 |
|:---|:---|
| [`SPECIFICATIONS.md`](SPECIFICATIONS.md) | 本文件：总纲、设计原则、特性清单与文档导航 |
| [`ARCHITECTURE.md`](ARCHITECTURE.md) | 分层、运行时、模块映射、核心数据流、组件树、事件、渲染、性能、设计不变量、错误处理架构、AI-first 原则、测试与 CI |
| [`CONCEPTS.md`](CONCEPTS.md) | 核心概念审计（可枚举 UI 原语）、状态作用域决策树、React / Flutter / Qt 概念映射、迁移要点 |
| [`CODING_STANDARDS.md`](CODING_STANDARDS.md) | 错误处理、命名、文档与示例、元数据与可观测、契约表达、AI 友好性、版本管理、函数签名、内部工具层、提交规范；需求 SPEC.API.DECLARATIVE-DUAL-API.001–SPEC.API.SENSIBLE-DEFAULTS.001 |
| [`GUIDELINE.md`](GUIDELINE.md) | 复制即用配方集 |
| [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md) | 全部 CMake 开关、feature 宏、缓存变量、环境变量、安装与 find_package |

### 8.3 数据文件（`codespec/`，位置固定）

| 文件 | 说明 |
|:---|:---|
| [`errors.toml`](errors.toml) | 错误码单一声明源（slug / domain / kind / severity / retryable / 元数据 / message 模板） |
| [`debug_api.toml`](debug_api.toml) | `aurora::debug` 公共自由函数声明源 |
| [`ERROR_CATALOG.md`](ERROR_CATALOG.md) | 由 `cmake/aurora_gen_error_codes.cmake` 在 CMake configure 阶段生成的错误码全量清单（**生成物，勿手改**） |

三个文件路径被 `tools/` 与 `src/aurora/core/diagnostics.cpp` 硬编码，**不可移动或改名**。

### 8.4 机器可读索引与编译层

| 路径 | 说明 |
|:---|:---|
| [`INDEX.json`](INDEX.json) | 标题/字节/token/锚点/需求落点（`tools/gen/gen_codespec_index.py` 生成，**勿手改**）；仅机器缓存 |
| 根 `llms.txt` | 薄入口地图（核心/顶层规格/编译层入口，≤ 6144 B，**勿改**）；分卷不展开 |
| [`derived/wiki/`](derived/wiki/README.md) | LLM 编译层：知识页，**衍生物非契约**，按 release 快照 |

检索默认 `ripgrep` 先搜后读（`SPEC.*`/标题/全文→path+锚点 Read）；外部 MCP 可选不进 CI。`check_codespec_index` 守护索引/`llms.txt`，`check_doc_budget` 守护体量（新 ≤ 24 KiB，存量按 `tools/check/doc_budget_ceilings.tsv` 只降不升）。

---

## 9 命名速查

| 场景 | 用法 |
|:---|:---|
| 完整命名空间 | `aurora::Button` |
| 推荐别名 | `namespace au = aurora;` → `au::Button` |
| 头文件 | `#include "aurora/aurora.h"` |
| CLI 工具 | `aurora components / describe / search / validate / snapshot / render / preview / to-code / to-yaml / schema`；`aurora_assets scan / pack / embed / verify / list / extract / watch` |
| MCP 服务 | `aurora_mcp` |
| LSP 服务 | `aurora_lsp` |
| API Schema 文件 | `aurora_api.json` |
| 错误码（枚举 / slug） | `LayoutNullChild` / `layout-null-child`（slug 冻结为对外契约；命名空间 `aurora::ErrorCode`） |

---

## 10 API 兼容策略

AI 的训练数据中可能包含同一库的多个版本。当 Aurora API 演进时：

```cpp
// ✅ 向后兼容的废弃策略
[[deprecated("Use .text() instead.")]]
Button& setCaption(std::string s) { return text(std::move(s)); }
```

**原则**：非主版本**只增不删**——API 一旦发布，签名在 MINOR / PATCH 内不改变。因为 AI 无法「忘记」旧 API。破坏性变更只能进 MAJOR，并须在 `CHANGELOG.md` 记录 `breakingChanges` 且提供 `migrations`。详见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#7-版本与变更管理) §7。

---

## 11 终极检验标准

> **如果一个从未见过 Aurora 的 LLM，仅凭有限 token 的 system prompt（含 API schema 摘要 + 3 个示例），能否正确生成一个包含 5 个组件的表单 UI，且一次编译通过？**

如果不能，说明 API 设计还不够 AI-First。

这个「一次通过」标准应当作为 Aurora 的**持续集成测试**——每次 API 变更后，用多个 LLM 做生成测试，通过率低于阈值就回滚变更。离线近似由 `itest_ai_compat`（`tests/integration/itest_ai_compat.cpp` 的集成用例）承担：遍历 `tests/fixtures/ai_compat/` 下的 JSON fixture（`valid_*` 期望通过、`error_*` 期望报错、`interact_*` 为交互回归脚本），无 LLM 调用，运行 `ctest -R itest_ai_compat`。

```bash
ctest -R itest_ai_compat
# ✓ valid_*/error_* fixture 管线全部通过
# ✓ interact_* 交互脚本回归通过
```

**这才是 AI-First 的真正含义：不是为 AI 加功能，而是让 AI 成为 API 设计的第一用户和持续测试者。**

---

## 12 版本与稳定性门禁

> 本 § 定义 Aurora 从 alpha 走向稳定发行的阶段判据与 CI 门禁清单。CHANGELOG 纪律条目为暂缓项，留占位待用户启动 CHANGELOG 补账时填实（见 §10）。

### 12.1 阶段判据

| 阶段 | 判据 | 允许变更 |
|:---|:---|:---|
| **alpha** | 公共 API 未冻结；门禁脚手架（ctest / 守护脚本）仍在建设 | 任意破坏性改动（仅本阶段允许） |
| **beta** | API 冻结（`aurora_api.json` 为 SSOT，由 `check_api_schema_sync` 守护）+ 全部门禁全绿 + 文档同步守护（`check_codespec_xref` / `check_code_doc_sync`）生效 | 仅 MINOR / PATCH 增量，严禁 breaking |
| **1.0** | beta 基础上叠加 CHANGELOG 纪律与 breaking 变更正式流程（见 §12.3） | 进入 SemVer 主版本维护 |

**当前状态**：截至本 § 落地，项目处于 **alpha → beta 收敛期**——API 冻结 SSOT 与门禁脚本已就位（见 M1.2 / M1.4），待 CHANGELOG 补账完成后正式进入 beta。

### 12.2 API 冻结单一真相源（SSOT）

- 冻结基准 = `aurora_api.json`（由 `gen_api_tools` 生成器从代码自动生成，见 SPEC.FEAT.TOOLING.API-SCHEMA.001）。
- 任何公共 widget / 类型 / 属性键的新增或删除，必须先更新代码并重新生成该 JSON，再由 CTest `check_api_schema_sync` 校验「代码 ↔ JSON」零漂移。
- 冻结后，新增属性键不得改变既有键的语义；删除 / 重命名键视为 breaking（见 §12.3）。

### 12.3 breaking 变更流程（占位）

> 本小节为占位，待用户启动 CHANGELOG 补账工作时填实具体迁移路径。

- 流程骨架：SemVer 判定 breaking → 在 `CHANGELOG.md` 记录 `breakingChanges` + 提供 `migrations` 迁移脚本 → 仅可进 MAJOR（见 [`CODING_STANDARDS.md` §7](CODING_STANDARDS.md#7-版本与变更管理) 的向后兼容原则）。
- 迁移路径模板、自动化巡检项在此预留，不在本文首版展开。

### 12.4 门禁清单（CI 必须全绿）

每次 API 或核心设计变更后，以下门禁须全部通过：

| 门禁 | 命令 / 用例 | 守护 |
|:---|:---|:---|
| 全量构建 | `cmake --build build` 0 error | — |
| 完整测试 | `ctest` 全绿（含 `aurora_test_runner` 单元 / 集成） | — |
| API 漂移 | `ctest -R check_api_schema_sync` | `check_api_schema_sync` |
| 命名一致性 | `ctest -R check_naming_conventions`（SPEC.API.NAMING-CONSISTENCY.001：类型 PascalCase、属性/事件/函数 snake_case、事件 `on_` 前缀；另带属性公共面白名单一腿——继承链上类的 public 区除 `clear` 与 `rows` 外不得出现机制件（`assign` / `rebind` / `resolve` / `stated` / `get` / `read` / `present` / `bind` / `props_*`），也不得经 `using 基类::机制件;` 把 protected 的那一面再暴露出来；链外同名接口不归它管） | `check_naming_conventions` |
| 零原生平台宏 | `ctest -R check_platform_macros`（SPEC.PLATFORM.ZERO-IFDEF.001：预处理分支禁原生平台/架构宏，规范化宏密度仅报告） | `check_platform_macros` |
| API token 预算 | `ctest -R check_api_budget`（SPEC.PERF.API.TOKEN-EFFICIENCY.001：`aurora_api.json` 估算 token 数 ≤ 预算） | `check_api_budget` |
| 无写死本机路径 | `ctest -R check_no_hardcoded_paths`（禁止盘符 / 用户主目录等本机专属绝对路径入库，外部路径须显式传入） | `check_no_hardcoded_paths` |
| 豁免指令排版 | `ctest -R check_nolint_layout`（clang-tidy 豁免只在物理行生效：理由夹在指令与代码之间、被豁免语句折行、注释散文抄裸令牌，三类均静默失效，见 [`CODING_STANDARDS.md` §5.2](CODING_STANDARDS.md#52-nolint-抑制规则)） | `check_nolint_layout` |
| 属性权威表覆盖 | `ctest -R check_props_table_coverage`（单一声明口径的机械判据：已迁移的 `XxxProps` 须「一私有字段 / 一表行 / 一 JSON 键」三方计数相等、每行回落点与必填二选一、读面每行恰一件且形状由回落点决定、写件逐行转调对号，公共面不得出现句柄读件 / 合成读件 / 组合便利写件 / 具名撤表态件；未迁移的公有字段聚合体放行——18 型在册后该放行分支已无对象，留着是给「新增聚合却暂未收表」的窗口期） | `check_props_table_coverage` |
| 属性基类接线 | `ctest -R check_widget_bind_pattern`（迁移后的控件与属性面之间的两条结构判据：`XxxProps` 必须是该控件的**末位公有基类**——基类子对象先于成员子对象移动，次序颠倒则移动后的控件静默失联；非转调构造的函数体尾部必须**恰有一次** `bind(*this)` 且实参为 `*this`，默认构造与只在头文件里声明、`src/` 也无定义的构造同判红灯；转调委托的构造豁免） | `check_widget_bind_pattern` |
| 公共签名裸类型 | `ctest -R check_no_optional_in_public_signature`（属性面公共签名禁 `std::optional`：写件参数与读件返回值均取裸 `T`，可空性只活在存储层的表态位里；同时拦 `ReadOnlyState<T>` 作读面、`ReadOnlyState<std::optional<T>>` 一类双重空态、`PropRow` 进参数或作非行访问件的返回值；豁免逐处登记，登记而未命中即红） | `check_no_optional_in_public_signature` |
| codespec 交叉引用 | `ctest -R check_codespec_xref` | `check_codespec_xref` |
| 代码-文档同步 | `ctest -R check_code_doc_sync` | `check_code_doc_sync` |
| Doxygen 注释规范 | `ctest -R check_doc_comments`（[`CODING_STANDARDS.md` §13](CODING_STANDARDS.md#13-注释规范doxygen) 的 DOC-R1–DOC-R8：标记唯一 / `@` 前缀 / `///` 须挂声明 / `include/` 公共声明须 `///` / 覆盖与命令必选矩阵 / 排版次序 / 矩阵禁写侧（`@param` 名须真实、`void` 与构造析构不写 `@return`）/ `///<` 只挂真实成员） | `check_doc_comments` |
| 人工用例格式契约 | `ctest -R check_manual_test_format`（`codespec/manual-test/*.md` 的六字段名/顺序/取值域、编号升序、依赖拓扑可解、步骤-预期同号映射、执行记录表列格式） | `check_manual_test_format` |
| 字面量语言 | `ctest -R check_no_cjk_literals`（[`CODING_STANDARDS.md` §14](CODING_STANDARDS.md#14-字面量语言规范控制台可读性) 的 LIT-1/LIT-2：注释外的 C++/Python/CMake 字符串字面量禁中日韩字符，功能必需的中文数据须 `CJK-LITERAL: <类别> - <原因>` 就地豁免，失效的文件级白名单即红灯） | `check_no_cjk_literals` |
| 黄金文件 | `ctest -R golden`（确定性渲染基准） | golden 基准图 |

### 12.5 alpha.13 枚举字符串契约破坏性摘要

- 公开 `enum class` 在定义处经 `AURORA_ENUM_STRINGIFY` / `AURORA_ENUM_STRINGIFY_FLAGS` 登记 `EnumTraits<E>`；泛型 `aurora::to_string` / `from_string` 以 C++ 成员名作为唯一线格式（`"Center"` / `"Bold"`，flags 为 `"Underline | LineThrough"`），旧小写、kebab 与 `"700"` 等线名不再被接受。
- `KeyCode` 23 个小键盘成员标识符 `KP_*` 改名 `Keypad*`，`key_name()` 快捷键线名（`"KP_Insert"` 等）保持不变；`from_string<KeyCode>` 接受成员名，`key_code_from_name` 仍拒 `"Unknown"` 且不认成员名。
- 删除 `props_io.h` / `button.h` / `divider.h` / `web_view.h` / `chart_common.h` 中 18 对（36 个）公开枚举 JSON 函数；枚举属性写路径统一 `PropCodec<E>::validate`（`EnumPropCodec<E>` 基座 + `AURORA_PROP_ENUM_CODEC`，22 个特化），非法输入拒写并上报 `Diagnostics`，不再静默回落。
- 非模板 `to_string(ErrorCode)` / `to_string(ErrorDomain)` / `to_string(ErrorKind)` / `to_string(ErrorSeverity)` 移除，改用 `domain_slug` / `kind_slug` / `severity_slug`；`to_string(WindowState)` / `to_string(WindowMode)` 由泛型接管；`AssetKind::to_string` / `cli::ValueKind::to_string` 改名 `asset_kind_text` / `cli_value_kind_text`；`aurora::json::Type` 改名 `aurora::JsonType`；`Text` 的 `overflow()` / `set_overflow()` / JSON 键改为 `text_overflow()` / `set_text_overflow()` / `"text_overflow"`，基类 `overflow` 值由小写改成员名，`props[].type` 对 `overflow` 由 `"string"` 改 `"OverflowStrategy"`。
- `to_code` 默认 `ns_prefix` 由 `"au"` 改 `"aurora"`；`known_enums` 键 `Curve`→`CurveKind`、删 `ColorPalette`、增 `OverflowStrategy`；`sizeof(Error)` 由 56 增至 72（新增 `static_hint_` 视图，移动后源 `hint()` 为空）；新增错误码 `GeneralInvalidEnumValue`。

「一次通过」终极检验（§11）由 `itest_ai_compat`（`tests/integration/`，运行 `ctest -R itest_ai_compat`） 离线近似承担，不依赖在线 LLM。
