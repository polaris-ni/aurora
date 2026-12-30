# 架构总览：分层、渲染管线与解耦

> 衍生物（LLM 编译层）· 非契约 · 快照 2026-12-30 · 权威来源见文末

## 1 自上而下的分层

```text
App / Examples      应用层：组装组件树、注册自定义控件
Widgets / Controls  组件层：声明式 UI 原语（widget/ + ui/）
Reactive Core       响应式核心：State / ReadOnlyState / computed / effect
Layout Engine       布局引擎：Constraints / Flex / Grid 求解
Render Core         渲染核心：DisplayList → RhiBackend（Painter 软件栅格为参考实现）
Platform Abstraction 平台抽象：Surface 家族（window/platform.h）
Foundation          基础层：types / Result / Error / Diagnostics / Log / JSON
```

依赖方向以向下为主，`core/` 是硬边界：其公共头不依赖任何其他 aurora 模块（门禁 `tools/check/check_core_layer_boundary.py` 守护）。其它层允许在下层需要时有限反向引用，但必须是非传递的叶子级事实。

## 2 四条关键解耦

1. **内核 / 适配分离**：平台差异全部收敛到 `Surface` 实现。第二类扩展点是 `NativeViewHost`（嵌入系统原生视图，如 WebView），其像素不经 `Painter` / `RhiBackend` 帧流。控件与宿主零 `#ifdef`，缺引擎只降级。
2. **命令流与执行分离**：`DisplayList` 是绘制命令的唯一来源；`RhiBackend` 是它的回放目标抽象。软件 `Painter`（经 `SoftwareRhi`）与可选 GPU 后端（`GpuGlRhi`、`WgpuRhi`，默认 OFF，失败自动回退软件）是平级消费者。新增后端只实现 `RhiBackend`，不改录制侧与 `DisplayList`。
3. **响应式与渲染解耦**：状态变更经 `State` / `ReadOnlyState` 订阅精确投递到受影响的 widget 子树，不做「整树 diff + 重建」；渲染核心只负责把控件树绘制到 `Surface`。
4. **单线程 UI + 同步事件**：widget 树、状态订阅、重绘调度只在主线程；`State::set` 仅限主线程。并发被收进线程池、异步作业与网络引擎等边界内，不进入 UI 状态核心。

## 3 渲染与软件的确定性

- 软件栅格（纯 CPU `Painter`）不依赖 GPU，是像素输出的唯一参考实现（golden SSOT）。
- 确定性渲染不变量：相同控件树 + 相同尺寸 → 相同像素输出，可用 `HeadlessSurface` 快照比对。
- 主链路：控件树 → 布局（Constraints 求解）→ 录制 `DisplayList` → 后端回放 → `Surface`。

## 4 平台层速写

平台能力经运行期绑定的后端提供：Win32 / X11 / Wayland / macOS / Web(WASM) / Headless 等实现各自 `Surface`、窗口宿主与输入转发；原生平台宏不出现在公共头与业务代码中（`check_platform_macros` 守护）。网络栈（`aurora::net`）在 `06-app-platform` 规格的 §8.8 中定义，平台 socket 头唯一落点是 `src/aurora/net/socket.cpp`。

## 5 权威来源

- [`ARCHITECTURE.md`](../../ARCHITECTURE.md) §2 分层架构、§3 运行时、§5 核心数据流、§7 事件与命中测试、§8 渲染与布局、§11 设计不变量、§12 错误处理架构。
- [`SPECIFICATIONS.md`](../../SPECIFICATIONS.md) §2 设计原则、§7 分层蓝图。
- [`03-layout-render.md`](../../specification/03-layout-render.md) §8 渲染与后端。
