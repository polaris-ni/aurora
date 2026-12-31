# Aurora 架构

> 本文件是架构、运行时、分层、模块映射与设计不变量的**唯一权威**。
> 功能规格与 API 契约见 [`SPECIFICATIONS.md`](SPECIFICATIONS.md) 及 `specification/` 八份子系统文档；概念映射见 [`CONCEPTS.md`](CONCEPTS.md)；编码规则见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md)；复制即用配方见 [`GUIDELINE.md`](GUIDELINE.md)；编译选项见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md)。

---

## 1 概览

Aurora 是一个 C++20 跨平台 GUI 库，以**声明式 + 响应式**为核心范式。其 API 经过专门设计以对 AI 编码助手友好（§13）：概念可枚举、声明式优于命令式、数据单向流动、错误信息携带修复建议。

区别于传统 GUI 框架，Aurora **不引入 GPU 依赖**，采用纯软件栅格渲染（`Painter`），并以「内核 / 适配分离」的分层架构实现跨平台：`Painter` 只操作抽象帧缓冲，平台差异收敛到 `Surface` 实现（Headless 内存、Win32/GDI、D3D11 GPU 上屏、GLFW/OpenGL、X11/Xlib、Wayland、Wasm/Canvas、macOS/AppKit）。

---

## 2 分层架构

```text
┌───────────────────────────────────────────┐
│  App / Examples (examples/)               │  应用层：组装组件树、注册自定义控件
├───────────────────────────────────────────┤
│  Widgets / Controls (include/aurora/widget/)│  组件层：声明式 UI 原语
├───────────────────────────────────────────┤
│  Reactive Core (include/aurora/state/)    │  响应式核心：State / ReadOnlyState / computed / effect
├───────────────────────────────────────────┤
│  Layout Engine (include/aurora/layout/)   │  布局引擎：Constraints / flex / grid 求解
├───────────────────────────────────────────┤
│  Render Core (include/aurora/render/)     │  渲染核心：DisplayList → RHI 后端（Painter 软件栅格）
├───────────────────────────────────────────┤
│  Platform Abstraction (include/aurora/window/) │  平台抽象：Surface 家族
├───────────────────────────────────────────┤
│  Foundation (include/aurora/core/)        │  基础层：types / Result / Error / Log / JSON 值容器
└───────────────────────────────────────────┘
```

- **依赖方向以向下为主，`core/` 为硬边界**：`core/`（基础层）的**公共头不依赖任何其他 aurora 模块**（只依赖自身与标准库）；其余层间以「上层依赖下层」为常态，确有必要时下层可反向引用上层（例：`render/offscreen.h` 的 `render_to_logical_snapshot` 需读取 widget 类型名与属性以产出逻辑快照；`window/` 的 `Surface` 家族需渲染类型）。该边界由门禁 `tools/check/check_core_layer_boundary.py` 守护（扫描 `include/aurora/core/**` 的 `#include`，任何指向上层的包含即失败）。`src/aurora/core/` 的实现**不在门禁范围**——其 2 处既知上层引用属叶子级、非传递性的元数据查阅：`diagnostics.cpp` 读 `widget/props_io.h` 以格式化属性值、`image.cpp` 委派 `image/image_codec.h` 解码。
- **内核 / 适配分离**：平台差异收敛到 `Surface` 实现。**第二类平台扩展点** `NativeViewHost`（`include/aurora/webview/`）另行收敛「宿主管理的原生子视图」——嵌入的系统原生视图（首例 `WebView`）由窗口系统叠加显示，其像素**不经** `Painter` / `RhiBackend` 帧流；控件与宿主保持零 `#ifdef`，平台差异仅在引擎实现源文件内、经运行期绑定（缺引擎只降级）。
- **命令流与执行分离**：`DisplayList` 是绘制命令的**唯一来源**，`rhi::RhiBackend` 是它的**回放目标抽象**（command sink）；软件 `Painter`（经 `rhi::SoftwareRhi`）与 GPU 后端是它的**平级消费者**。新增后端只实现 `RhiBackend`，不改动录制侧与 `DisplayList`。
- **响应式与渲染解耦**：状态变更经 `State` / `ReadOnlyState` 订阅精确投递到受影响的 widget 子树，不经「整树 diff + 重建」；渲染核心只负责把 widget 树绘制到 `Surface`。

---

## 3 运行时

### 3.1 线程与事件模型

- **单线程 UI**：所有 widget 树操作、状态变更、事件处理都在主线程。`State::set` 仅限主线程调用（赋值 + notify 无锁无原子）；跨线程计算结果须经 `au::async` 回投进程级唯一队列（`MainQueue`）并由值班循环在主线程执行后再写 `State`。
- **多窗口（仍在同一线程内）**：一个 `Application` 持有一组 `WindowHost`（各自 `Window` + `Scene` + `FocusManager` + 指针/触控捕获表 + 帧统计），由**单一帧循环**统一驱动（`Application::run`，不再委托 `Window::run`）。**焦点与捕获不跨窗口**；`Animator` / `Scheduler` / 快捷键 / 命令注册表为应用级共享（`dt` 每帧只推进一次）。详见 [`06-app-platform/02-application-scene-2.md` §2.4](specification/06-app-platform/02-application-scene-2.md#24-多窗口)。
- **活动窗口记账点在派发链上的位置**：`Application::active_window()` 的记账落在两处——① 宿主级键盘派发的键盘前置拦截器内，**早于** `ShortcutRegistry::handle`（故快捷键闭包内读到的是本次派发来源）；② 应用级六条程序化派发入口，按「用户输入意图类」事件范围过滤后记账。宿主级直调程序化入口不记账（`WindowHost` 无 `Application` 反指，刻意不加）。记账为 O(1) 指针赋值（成员 `mutable`，以适配 const 派发入口），帧循环零新增开销。它与 `FocusManager` 的**逐窗隔离**是两件互补的事：后者答「窗内哪个控件有焦点」，前者答「这条输入落在哪一扇窗」，二者互不替代，也都不等价于 OS 前台态。语义与范围见 [`06-app-platform/02-application-scene-2.md` §2.4](specification/06-app-platform/02-application-scene-2.md#24-多窗口)。
- **同步事件**：`EventDispatcher` 在收到原生平台事件后同步派发，命中测试链自最深节点向根冒泡，写 `e.handled = true` 即止。
- **响应式细粒度信号**：`State<T>` / `computed` 订阅精确到具体订阅者；状态变更只刷新依赖它的 widget，避免整树重绘。

### 3.2 几何权威

命中链的根矩形取自根 `Node` 的 `bounds_`（由 `Window::present_root` 写入窗口矩形）；子树几何由容器在布局时经 `child.set_bounds(box)` 写入各 `Node`。`Widget` **不持有任何几何缓存**。

输入坐标本地化在 `EventDispatcher`：命中链 `hit_test_chain` 返回 `std::vector<HitNode>`，派发器在冒泡每个控件前写入 `MouseEvent::local_position = position - origin`，控件在 `on_pointer_event` 中直接消费本地坐标。

### 3.3 跨帧缓存引用的生命周期

命中链、悬停链、指针捕获（`HitNode`）与焦点记录（`FocusManager`）都会**跨事件、跨帧**缓存控件引用，而控件可能在两次使用之间被销毁（`LazyList` 滚动回收子项、`push_replacement` 重建页面、用户 `on_click` 里销毁自身子树）。统一模式：

- 构造时探测该控件是否由 `shared_ptr` 持有——是则存 `weak_ptr` 守卫并在取用时判活；
- 否则（栈 / 成员控件的 `weak_from_this()` 为空弱引用）回退为裸指针，其生命周期由持有者保证。

> 只用 `weak_ptr` 会让栈上控件恒 `lock` 失败而静默吞掉全部事件；只用裸指针则是 use-after-free。两者都不可取。

**同步回调期间必须持住强引用**：事件派发是同步的，用户回调可以在回调内销毁触发它的控件；而回调返回后框架仍要继续访问该控件（`Widget::on_pointer_event` 写 `pressed_` 等）。因此凡要解引用跨帧缓存的控件引用，都须在**整个调用期间**持有强引用（`HitNode::lock(keepalive)`），而非仅做一次「取指针 + 判空」。

**观察者图生命周期安全**：来源节点持裸指针观察者表，派生与终端按共享句柄保活其依赖；取消、析构与失败回滚都成对解边，内核不构造强引用环。终端交付前逐依赖保鲜，失效派生节点在传播排空前重算，故任一侧先析构都不会被解引用。

**非拥有登记必须成对注销**：`Animator::drive` / `bind` 以裸指针登记控制器与目标 `State`。若被登记对象的生命周期短于 `Animator`（典型：widget 成员控制器注册进应用级 `Animator`），**必须**在其析构函数中调用 `Animator::remove(c)`，否则下一帧 `tick` 即写入已释放内存。凡新增「把自身成员注册进更长寿命管理器」的代码，都要同时写好注销路径。

### 3.4 确定性与降级

- **确定性渲染**：`Painter` 为纯函数式绘制（给定 widget 树 + 尺寸 → 确定像素），便于 `HeadlessSurface` 输出可比对快照（golden test）。
- **降级而非中止**：非法输入 / 部分代码缺失产出 `Diagnostics` 并降级到安全默认，而非抛异常崩溃。

---

## 4 模块映射

路径前缀均为 `include/aurora/`，实现位于 `src/aurora/`（静态库）。头文件引用的最终校验见 `tools/check/check_arch_module_map.py`（缺失 / 歧义 / 错位引用返回非零退出码，可作 CI 门禁）。

### 4.1 基础层与响应式核心

| 模块 | 路径 | 主要头文件 |
|:---|:---|:---|
| 基础层 | `core/` | `types.h` `result.h`（`Result<T>` / `Error`） `log.h` `diagnostics.h` `color.h` `dimension.h` `image.h` `font.h` `strict_mode.h` `event_stream.h` `accessibility.h` `a11y_types.h` `a11y_provider.h` `a11y_text.h` `json.h`（JSON 值容器，见 [`specification/01-core.md` §9](specification/01-core.md#9-json-值容器corejsonh)） `headers.h`（大小写不敏感 HTTP 头集合，见 [`specification/01-core.md` §10](specification/01-core.md#10-http-头集合coreheadersh)） `url.h`（URL 值类型与查询参数，见 [`specification/01-core.md` §11](specification/01-core.md#11-url-值类型coreurlh)） `compression.h`（压缩解压编解码器与注册表：字符串格式 ID + 可替换实现，见 [`specification/01-core.md` §12](specification/01-core.md#12-压缩解压编解码器与注册表corecompressionh)） |
| 响应式核心 | `state/` | `state.h` `read_only_state.h`（`State<T>` / `ReadOnlyState<T>` / `StateSink`） `computed.h` `effect.h` `publish.h`（`AlwaysPublish` / `always_publish`） `subscription.h` `async.h` `coroutine.h` `state_graph.h` `undo_stack.h` `resource.h`（三态异步绑定与公开快照 `Resource<T>` / `StreamResource<T>` / `ResourceSnapshot<T>` / `StreamSnapshot<T>`，见 [`specification/02-state.md` §5.4](specification/02-state.md#54-三态资源绑定-resourcet-与-streamresourcet)）；内核节点与传播引擎在 `state/detail/` |

**观察者登记**：来源的观察者表由登记侧保证唯一——固定来源订阅先挂接以避免首跑排队窗口丢通知，首跑读依赖时跳过重复项；取消与「首跑未读到预登记来源」都会摘除已挂接项。内核登记入口只做一次追加，不做防御性线性扫描，唯一性由 Debug 断言复核。观察者数越过 64 条的宽扇入来源，追加时同步维护一张「观察者身份 → 槽位」索引，退订改为查槽位、与末位交换、弹出三步（被挪动者就地改写槽位），回落到 32 条以下释放索引；窄扇入来源保持线性摘除。索引只服务登记与退订，标脏仍按下标遍历观察者表，边集合与交付顺序（同轮按 `seq` 全序）不因索引存在而变化。契约见 [`specification/02-state.md`](specification/02-state.md#34-固定来源订阅) §3.4 与附录 A.3。

### 4.2 布局与渲染

| 模块 | 路径 | 主要头文件 |
|:---|:---|:---|
| 布局引擎 | `layout/` | `flex.h` `flex_layouter.h` `layout_box.h` `layout_engine.h`（`Constraints` 在 `core/types.h`） |
| 渲染核心 | `render/` | `painter.h` `font_engine.h` `bitmap_font.h` `png.h` `offscreen.h` `blend.h` `dirty_region.h` `display_list.h` `font_discovery.h` `glyph_atlas.h` `image_cache.h` `snapshot_diff.h` `text_aa_mode.h` `render/rhi/rhi_backend.h` `render/rhi/software_rhi.h` |

> **RHI 抽象（command sink）**：`DisplayList` 回放的目标是 `rhi::RhiBackend`（`render/rhi/rhi_backend.h`：`name()` + 单一 `submit(const DrawCmd&, const CmdData&)`），`rhi::SoftwareRhi`（`render/rhi/software_rhi.h`）把每条命令逐条转发回 `Painter` 对应原语——即抽取前的 `DisplayList::replay(Painter&)` 语义，**像素输出逐位不变**。`DisplayList::replay` 的两个重载（`RhiBackend&` 为唯一实现、`Painter&` 为兼容薄壳）见 [`specification/03-layout-render.md` §8.6](specification/03-layout-render.md#86-显示列表与-rhi-后端)。接口收成单一 `submit` 而非 32 个平铺虚函数：命令几何/标量已全在 `DrawCmd` 内，把「如何解释命令、如何合并批次」留给后端（GPU 后端正靠此做管线切换与批处理）。

### 4.3 平台抽象

| 模块 | 路径 | 主要头文件 |
|:---|:---|:---|
| 平台抽象 | `window/` | `surface.h`（`Surface` / `HeadlessSurface`） `window.h` `native_surfaces.h` `win32_host.h` `win32_surface.h` `glfw_surface.h` `x11_surface.h` `wayland_surface.h` `wasm_surface.h` `macos_surface.h` `d3d11_surface.h` `tui_surface.h` `frame_pacing.h` `title_bar_geometry.h` `title_bar_style.h` `window_chrome.h` `window_state.h` `platform.h`（`au::platform()` / `Platform` / `PlatformCapabilities`） |

`Surface` 为可扩展边界：自定义 Surface 经 `Application(Scene, unique_ptr<Surface>)` 注入，不随内置 Surface 增长；各后端由 feature 宏 `AURORA_BACKEND_*` 控制代码剪裁（该宏组覆盖内置 `Surface` 图形后端；音频设备后端开关归 `AURORA_ENABLE_AUDIO` / `AURORA_ENABLE_AUDIO_WASAPI` / `AURORA_ENABLE_AUDIO_ALSA` / `AURORA_ENABLE_AUDIO_COREAUDIO` / `AURORA_ENABLE_AUDIO_WEBAUDIO`，见 [`BUILD_OPTIONS.md` §1](BUILD_OPTIONS.md#1-总览三层命名分类法)/§3/§4）。

`win32_host.h`、`win32_surface.h` 与 `d3d11_surface.h` 均 **pimpl 隔离**，公共头零 `<windows.h>` / `<d3d11.h>` 依赖——GDI 上屏资源（`HDC` / `HBITMAP` / DIB section）、D3D11 COM 接口（device / context / swapchain 等）与拖拽、最大化判档等 SDK 调用连同 `win32_media_query` 的 `GetSystemMetrics` 一并收进实现侧，原生句柄仍以 `void*` 对外。全部真实后端（`Win32Host` / `Win32Surface` / `D3D11Surface` / `GlfwSurface` / `X11Surface` / `WaylandSurface` / `MacOSSurface` / `WasmSurface` / Wgpu 四族）的公共头均已收敛为 pimpl 句柄，即便后端开启，消费者编译单元也不会被拉入重型平台头，连带避免 `min` / `max`、`None` / `Bool` / `Status` 等宏污染。`check_pimpl_isolation` 机械守住这条边界（零登记豁免）。`window.h` 的 `Window` 非模板成员、`surface.h` 的 `HeadlessSurface` 与 `Surface` 默认实现、`wasm_surface.h` 的 Emscripten/JS 实现、`platform.h` 的 Linux GTK 解析分别落在 `window.cpp` / `headless_surface.cpp` / `surface_defaults.cpp` / `wasm_surface.cpp` / `linux_platform.cpp`，公共头只留声明与文档。全部真实窗口后端构造不抛异常：初始化或建窗失败置不可用态，经 `is_available()` 报告并由 `create_window(...)` 工厂转为 `Result` 错误（`GlfwSurface` 同口径，不再抛 `std::runtime_error`）。

### 4.4 组件层、修饰与控制流

| 模块 | 路径 | 职责 |
|:---|:---|:---|
| 组件层 | `widget/`（80 个头） | `widget.h` `descriptor.h` `props_io.h` `a11y_tree.h` `a11y_diff.h` `containers.h` `text.h` `button.h` `image_widget.h` `checkbox.h` `switch.h` `slider.h` `canvas.h` `progress.h` `divider.h` `rich_text.h` `scroll.h` `stack.h` `grid.h` `spacer.h` `show.h` `repeater.h` `provider.h` `timer.h` `lifecycle.h` `text_span.h` `codegen.h` `inspect.h` `inspector_panel.h` `layout_query.h` `serialization.h` `yaml.h` `recipes.h` 等 |
| 修饰节点 | `modifier/` | `modifier_base.h`（`ModifierNode` 基类）`modifier_layout.h`（Padding / PaddingEdges / FlexWeight / SizeModifier）`modifier_paint.h`（Background / GradientBackground / ShadowNode / BlendNode / ShaderMaskNode / CacheLayerNode / Border / Clip / ClipRounded / OpacityNode / BlurNode）`modifier_transform.h`（AlignNode / OffsetNode / TransformNode）`modifier_input.h`（CursorNode / Clickable / Draggable / LongPress / TouchListener / TooltipNode / ContextMenuNode） |
| 控制流 | `widget/` | `show.h` `repeater.h` `provider.h` `timer.h` |
| 图标 | `icon/` | `icon.h`（`IconData` 值语义：`GlyphIcon` 字形 / `SvgIcon` 矢量两变体；`IconRegistry` 应用侧语义名注册表，库不预置条目）`icon_svg.h`（`SvgIconCache`：内容摘要键 LRU 解析缓存，值为 `SvgShapeDoc` 形状表）。资产由应用经 `FontEngine::register_font*` 与字节注入提供，库不内置任何图标字体或 SVG；绘制入口 `paint_icon_data` 供 `Icon` / `IconButton` / `Chip` 头像槽共用，SVG 变体经 `detail::parse_svg_shapes` 解析后按 `Painter` 图元矢量直绘（不经位图重采样，DPR / 小数落点 / 着色与解析缓存解耦；契约见 [`specification/03-layout-render.md`](specification/03-layout-render.md#82-fontengine) §8.2 与 [`specification/04-widget.md`](specification/04-widget.md#36-图像绘制与占位) §3.6） |
| 序列化 | `widget/serialization.h` `widget/codegen.h` `widget/yaml.h` | 树 ⇄ JSON、差异补丁、树 ⇄ 源码、树 → YAML |

### 4.5 导航、动画、环境、国际化

| 模块 | 路径 | 主要头文件 |
|:---|:---|:---|
| 导航 | `navigation/` | `navigator.h` `route.h`（`Route` / `RouteTransition`） `router.h` `transition_layer.h` `navigator_host.h` `hero.h` |
| 动画 | `animation/` | `timeline.h`（`Tween` / `Keyframes` / `TimelineSpec`） `animator.h`（`AnimationController` / `Animator` / `AnimatedValue` / `TimelinePlayer`） `easing.h`（`Curve`） `spring.h`（`SpringSimulation` / `SpringAnimation`） |
| 主题 | `theming/` | `theme.h`（聚合 + `from_style` / `default_style` / `defaults`，四套风格的标定表实现体在 `theming/theme_presets.cpp`） `theme_style.h` `color_scheme.h` `color_roles.h` `type_scale.h` `csd_roles.h` `shape_scale.h` `spacing_scale.h` `motion_scale.h` `control_metrics.h` `layout_conventions.h`（度量令牌各组各带「成员指针 → 短名」编译期对照表，供属性行作活令牌回落点） `csd_style_bridge.h` `theme_scope.h` `theme_query.h` `theme_extension.h`；桌面外壳探测的实现体 `theming/detail/theme_probe.cpp`（全库唯一的环境变量读取点） |
| 环境注入 | `environment/` | `environment.h` `media_query.h` `build_context.h` |
| 国际化 | `i18n/` | `message_id.h`（`MessageId`） `locale.h` `localized_string.h`（`LocalizedString` / `MessageArg`） `message_catalog.h`（`MessageCatalog` / `default_catalog`） `plural.h`（CLDR 表驱动判定） `format.h`（数字 / 货币 / 日期 + `CivilDate`） `builtin_messages.h`（内置词表薄封装，生成件 `builtin_messages.gen.h`） |
| 事件 | `event/` | `event.h` `dispatcher.h` `gesture.h` `focus.h` `keycode.h` `drag_drop.h` |

### 4.6 应用驱动与持久化

| 模块 | 路径 | 职责 |
|:---|:---|:---|
| 应用驱动 | `app/` | `application.h` `scheduler.h` `scene.h` `clipboard.h` `file_dialog.h` `system_tray.h` `display.h` `perf_overlay.h` `menu.h` `shortcuts.h` `validate.h` `validate_ui.h` `generate_ui.h` `hot_reload.h` `window_host.h`（窗口宿主）`window_bus.h`（跨窗事件总线）`window_geometry.h`（几何持久化）`event_source_registry.h`（`aurora::app::EventSourceRegistry`：L0 通用事件源注册口，把可等待句柄并入宿主等待集，契约见 [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#882-事件源注册口auroraappeventsourceregistry底座) §8.8.2） |
| 偏好配置 | `preferences/` | `preferences.h`（JSON 文件后端 + 响应式键值存储；不新增 UI 控件） |
| 数据存储 | `storage/` | `storage.h`（`Storage` 门面） `storage_backend.h` `memory_backend.h` `fs_backend.h` `serializable.h` `storage_types.h` |

### 4.7 性能、媒体、调试、入口

| 模块 | 路径 | 职责 |
|:---|:---|:---|
| 性能检测 | `perf/` | `perf_log.h` `counters.h` `profiler.h` `stopwatch.h` `perf_session.h` `trace_writer.h` `scroll_bench.h` |
| 媒体 | `media/` | `video_player.h` `video_source.h` `video_controls.h` `image_sequence_source.h` |
| 调试门面 | `debug/` | `debug_backend.h` `debug_paint.h` `debug_runtime.h` `debug_trace.h`（`aurora::debug`） |
| 图像编解码 | `image/` | `image_codec.h` |
| 资产管线 | `asset/` | `path.h`（`AssetPath`） `manifest.h`（清单 / 变体） `source.h`（来源 / 读取器） `loader.h`（loader 注册表） `asset.h`（`AssetManager` / 四类生命周期） |
| 检查器 | `inspector/` | `inspector_server.h` `inspector_api.h` |
| 网络套接字层 | `net/` | `blocking.h`（`aurora::net::blocking`：`Listener` / `StreamSocket` 同步阻塞面，**仅供非 UI 线程的工具与测试宿主**；Winsock2/BSD socket 的仓内唯一适配落点是 `net/socket.cpp`，运行时由实现侧随句柄钉住、使用方不感知，地址族取自 `Endpoint`，契约见 [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 与 []()）、`address.h`（`Endpoint` / `AddressFamily`：仓内手写的 IPv4 / IPv6 / zone id / 本机 IPC 路径解析与规范化，契约见 []()）、`cancellation.h`（`Cancellation`：异步网络操作的取消令牌）、`poll.h`（`wait_ready`：多句柄四向事件驱动就绪等待基元，POSIX `poll`/Winsock `WSAPoll` 实现落 `socket.cpp`，契约见 [`06-app-platform/088-net-core.md`](specification/06-app-platform/088-net-core.md#883-事件驱动就绪基元auroranetwait_ready底座) §8.8.3）、`capabilities.h`（`Capabilities`：具名布尔能力矩阵，`Engine::capabilities()` 的唯一真值源）、`engine.h`（`Engine`：常驻事件驱动引擎抽象面——任务/定时器投递与停机语义，`instance()` 取进程级实现，契约见 [`06-app-platform/088-net-core-2.md`](specification/06-app-platform/088-net-core-2.md#884-引擎与常驻-poll-线程auroranetengine--capabilities底座) §8.8.4）、`proxy.h`（`ProxyConfig` / `ProxyCredentials` / `NoProxy` / `ProxyEnvironment`：目标 → 代理的唯一决策入口与封闭文法，含系统代理读取，契约见同文件 §8.8.7 与 §8.8.10）、`resolver.h`（`Resolver`：主机名 → 规范化去重的端点列表，数字字面量在查表前短路、不排序不缓存，契约见同文件 §8.8.9）、`transport.h`（`StreamTransport` / `StreamListener` / `StreamOptions` / `ShutdownMode`：异步流与监听、读写背压与半关闭，含按主机名连接的双栈竞速与 `connect_via` 的代理隧道，以及各腿 `AF_UNIX` 本机 IPC 流与 `NativeOptions` 原生选项逃生舱（`peer_credentials()` 只在内核登记对端身份的腿给数值答复），契约见同文件 §8.8.11、§8.8.12 与 §8.8.15）、`framer.h`（`Framer` / `FrameOptions` / `FrameSink` / `LengthByteOrder`：把字节流切成完整消息的三型分帧器（按行 / 按分隔符 / 按长度前缀），拉模型背压与终态超限，零 socket 零平台头，契约见同文件 §8.8.13）、`datagram.h`（`DatagramTransport` / `Datagram` / `DatagramOptions`：UDP 数据报收发、connect 模式对端过滤、组播加入 / 离开与广播允许位，一次接收恰一条消息且截断在库内判定，契约见同文件 §8.8.14）、`tls.h`（`TlsVersion` / `PeerCertificate` / `TlsContext` / `TlsTransport`：把既有 `StreamTransport` 升级为记录级收发的 TLS 通道，`TlsTransport::handshake()` 是唯一入口，读写纪律逐字沿用 L1；信任判定（链 / 主机名 / 有效期 / SPKI pin 叠加）由本层产出，危险开关只有 `allow_insecure_certificate` 一枚且启用必留 warning 诊断；后端引擎由 `cmake/AuroraNetTls.cmake` 探测装配（Windows Schannel / macOS SecureTransport / provider 库 OpenSSL 或 mbedTLS 二选一），契约见同文件 §8.8.18 与 []()）、`http.h`（`aurora::net::http::Method` / `Request` / `Response`：HTTP 发起侧的请求 / 应答值类型与方法令牌双向换算，六枚同名工厂在构造时即 `Url::parse`、`render_head()` 补 `Content-Length` 并复用字节层 `net/detail/http_wire.h` 序列化，零 socket 零平台头；发起侧 `Client` 见 `http_client.h`，§12 其余语义件（流式与进度节流 / 条件请求与缓存 / 认证 / `MultipartWriter` / 连接池与 `Session`）待建，契约见同文件 §8.8.19）、`http_client.h`（`aurora::net::http::Client`：HTTP 发起侧客户端，`send(Request) -> CoroTask<Result<Response>>` 协程把 `Request` 送出并物化 `Response`——`http://` 直连 `StreamTransport`、`https://` 先 `TlsTransport::handshake()` 再套流，逐段喂 `net/detail/http_wire.h` 的 `ResponseAssembler` 按分帧装配、物化完毕再按 `net/detail/http_encoding.h`（库内 TU，不占公共 API）透明解压 `Content-Encoding`——宣告集与支持集同源（`gzip, deflate`）、编码链按 `RFC 9110` §8.4 的应用次序反序逐层解、`deflate` 采 zlib→裸流回落、core 的三枚 `compression-*` 一律换算为 `http-content-encoding-unsupported` / `http-body-too-large` / `http-body-corrupt` 而不穿透，解压产物另有独立上限 `max_decompressed_bytes()`（未设跟随 `max_body_bytes`）、core 注册表三槽（gzip / zlib / deflate）未全部注册时既不注入 `Accept-Encoding` 也不接受编码载荷（内置解码器随库恒编入，应用可自注册补位或替换）；按 `Location` 跟随重定向（超限落 `http-redirect-limit`）、三档超时任一到点落 `http-timeout`；回调→协程桥接落库内 `net/detail/http_await.h`（不占公共 API），连接生命周期由池口径裁决（`Client::pool()` 挂池、缺省关，复用资格五判据与排队计入 `connect` 档，契约见同文件 §8.8.20 / §8.8.31））、`http_hook.h`（`aurora::net::http::ExchangeLeg` / `ExchangeRequestView` / `ExchangeHook` / `ExchangeHookRegistration`：客户端级交换钩子的公共契约——钩子只拿得到一枚**只读**请求视图与一枚**只改请求头**的写通道，方法 / 目标 / 消息体 / `BodySource` / 协议旋钮 / 超时在类型上不可达；`before_request` 可在 `send` 腿短路整次交换（其余三条腿交出短路值即整次落 `http-request-invalid`），`after_response` 只问成功交出应答的那次。链内核、逐钩子保留头差分与线程局部递归闸落库内 `net/detail/http_hook_chain.{h,cpp}`（不占公共 API、不进伞头），触点差异比较器（钩子经手字段名集合：跨 origin 重定向剥离 + 缓存 `Vary` 追加名）同处，短路交付的记账落 `net/http_client.cpp` 的库内 `record_hook_delivery`；`Client::use()` 登记的链由 `Client` 拷贝共享，契约见同文件 §8.8.40 与 §16 第 47 项）、`http_session.h`（`Session`：HTTP 会话面——身份层，持一枚 Cookie Jar（`RFC 6265` 最小集，`Secure` 遇明文不发送也不存储、缓存键自动看见 Cookie）并装进自持的 `Client`，`client()` 交出的引用挂同一张连接池；裸 `Client` 不收不发 Cookie，契约见同文件 §8.8.31）、`http_sse.h`（`aurora::net::http::SseEvent` / `SseSink` / `SseOutcome`：`text/event-stream` 的订阅面——`Client::open_sse` 住在 `open_stream` 之上，只加行与字段的语义（库内 `net/detail/http_sse.{h,cpp}` 自带 CR / CRLF / LF 三型行终止与 BOM 剥离的增量解析器，**不复用 `Framer`**）与「重连之后还是同一次订阅」的会话状态（`Last-Event-ID` 由库带着、`retry:` 原样驱动窗口、自动重连缺省开且 `SseOptions` 两级口径）；声明式侧 `http_binding.h` 同批多出 `SseRecord` 与 `deliver_sse`，契约见同文件 §8.8.33 与 §16 第 38 项）、`random.h`（`aurora::net::RandomSource` / `default_random_source()`：进程级系统熵的唯一取值口，抽象类留应用自实现，缺省源 Windows 走 `BCryptGenRandom`、POSIX 与 macOS 读 `/dev/urandom`、wasm 经 WebCrypto 且按单调用上限切段；熵不可得即交出 `net-platform-unavailable`，协议必需档（掩码密钥、multipart 缺省边界）绝不回落伪随机，观测性档降级并留 WARN，契约见同文件 §8.8.34 与 §8.8.27）、`websocket.h`（`aurora::net::WsMessageKind` / `WsCloseInfo` / `WebSocketSink` / `WebSocketOptions` / `WsSent` 与 move-only 的 `WebSocket` 句柄：`RFC 6455` 客户端**升级之后**的双向会话——`Client::connect_websocket` 住在 HTTP 那条腿之上，`Upgrade` / `Connection` / `Sec-WebSocket-Version: 13` / `Sec-WebSocket-Key` 四枚字段由库写定，分帧与编帧落库内 `net/detail/ws_frame.{h,cpp}`、应答判定落 `net/detail/ws_handshake.{h,cpp}`（**不复用 `Framer`、也不上 `wire::ResponseAssembler`**），句柄自持读环且析构尽力投递 `close(1000)`，队满只拒当次发送不断连接、心跳被动为主且判定时不读时钟；声明式侧 `http_binding.h` 同批多出 `WsRecord` 与 `deliver_ws`（一条成形消息一条记录），契约见同文件 §8.8.34 与 §8.8.35 及 §16 第 39 项）、`observability.h`（`aurora::net::ExportSurface` / `FieldClass` / `ExportPolicy` / `present_field` / `present_url`：凭据分级与两段式呈现——`Secret` 恒折叠且宿主无权放大、`Sensitive` 按 `(导出面 + 键)` 放行、消息体恒不导出；不随 `AURORA_ENABLE_DEBUG` 裁切，契约见同文件 §8.8.38）、`http_observability.h`（`aurora::net::http::HttpStage` / `StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `ActivityOptions` / `ActivitySnapshot` / `NetEventSink` 与七枚配置 / 查询函数：进程级活动存储与事件总线，三处 emit 由内部 RAII 守卫 `net/detail/observability_trace.h` 驱动，最新一跳含在途、容量淘汰不豁免在途、迟到 end 不复活；Release 下整体裁切并如实回 unavailable，契约见同文件 §8.8.36 与 §8.8.37）、`connectivity.h`（`aurora::net::NetworkState` / `ConnectivitySource` / `ConnectivityChangeCause` / `ConnectivityFact` / `ConnectivityChange` / `ConnectivityOptions` / `ConnectivityMonitor` / `ConnectivityRegistration` 与三枚令牌换算函数：进程级链路态——同步采集腿读 OS 事实（Windows 路由 / 接口表查询落 `socket.cpp`，Linux 读路由伪文件 + sysfs `operstate`，macOS 读 `SystemConfiguration` 动态存储的全局 IPv4/IPv6 键），不对称阈值状态机（判断快、判通慢，连接失败只触发采样不判决），定时复用引擎 `post_after` 并以 epoch + pending 合并插队，订阅回调经 `post_to_main` 回投；**零新线程、零出站 I/O、无新增错误码、不随 `AURORA_ENABLE_DEBUG` 裁切**，`/api/network` 顶层的 `connectivity` 对象与本面同源，契约见同文件 §8.8.41 与 §16 第 48 项） |
| WebView 嵌入 | `webview/` | `web_view.h` `native_view_host.h`（`aurora::webview`：`WebView` 控件 + 宿主侧原生子视图书架 `NativeViewHost`；第二类平台扩展点，像素不经 `Painter` 合成。契约见 [`06-app-platform/12-requirements.md`](specification/06-app-platform/12-requirements.md#121-specplatformzero-ifdef001-零-ifdef-跨平台--插件式平台扩展) §12.1） |
| 工厂语法糖 | `ui/` | 声明式工厂函数（见 [`specification/04-widget.md`](specification/04-widget.md#5-auui-工厂语法糖) §5） |
| 入口 | `aurora.h` | 聚合 include + `namespace au` 别名提示 |
| 命令行解析 | `cli/` | `args.h`（`ValueKind` `Arity` `Value` `Arguments` `EarlyView` `Invocation` `parse`） `command.h`（`CommandSpec` `Builtins` `OptionSchema` `PositionalSchema` `validate` `usage_line` `help_text` `version_text` `schema_json`）；`--help` / `--version` 为惰性注入的内建，与调用方自标的 `early_view` 旗标共用一条展示通道；契约见 [`specification/09-cli.md`](specification/09-cli.md) |

### 4.8 数据存储抽象层（Storage）

`Storage` 是比 `preferences` 更通用的持久化抽象（信封 / 类型化 / 异步 / 事务 / 可注入后端），与 UI 控件解耦。**新代码默认优先 `Storage`**，`preferences::Preferences` 保留为面向「响应式键值 + JSON 文件」的轻量特化。

**契约要点：**

- **门面**：`put` / `get` / `remove` / `list` / `contains` / `clear`（value 为 `Json` 或原生 `StorageBytes`）；类型化 `put<T>` / `get<T>` 经 `StorageSerializable` ADL 定制点序列化；信封级 `put_record` / `get_record`；异步 `async_put` / `async_get` / `async_get_value` / `async_remove` / `async_list`（返回 `aurora::Task<T>`，把 IO 卸载出 UI 线程）；`on_change(cb)` 返回 `aurora::Subscription`；`transaction(body)`（默认实现为顺序执行 body、失败不回滚；`MemoryBackend` 覆写为快照回滚，`SqliteBackend`(opt-in) 走真事务 `BEGIN IMMEDIATE`/`COMMIT`/`ROLLBACK` 真实回滚）；进程级 `default_instance()` 单例。
- **后端抽象** `StorageBackend`：纯虚 `put_record` / `get_record` / `remove` / `list`（信封级），另有带默认实现的 `contains` / `clear` / `flush` / `close` 与默认 `transaction`（顺序 apply + **无原子回滚**）。`MemoryBackend` 以 `std::map` 全量快照实现回滚；`FilesystemBackend` 每记录一文件（原子写 `tmp` + `rename`）、目录级锁串行化事务；`SqliteBackend`（opt-in：`AURORA_ENABLE_STORAGE_SQLITE`，sqlite3 amalgamation 源码构建）单文件库或 `:memory:`，真事务 `BEGIN IMMEDIATE`/`COMMIT`/`ROLLBACK`（嵌套计深度加入同一事务）、二进制载荷 BLOB 内联（无 sidecar）、`contains`/`clear` 单语句化，C++ 侧递归互斥 + serialized sqlite 双保险支撑 `async_*` 的 worker 线程触库。
- **信封** `StorageRecord{ id, type, version, encoding, mtime, payload, blob_ref }`：版本号支撑乐观并发与迁移。`StorageChange{ op(Put|Remove|Clear|Batch), id }` 供 `on_change` 投递。
- **错误模型**：统一经 `Result<T>`；后端 IO 失败返回 `Error` 而非抛异常；`get` 未命中返回「未找到」错误（区分于 `null` 值）；事务语义取决于后端：默认实现不回滚（失败仅报告首个原因），仅 `MemoryBackend` 在快照失败时整体回滚并报告首个失败原因。
- **线程模型**：门面 API 主线程调用，`async_*` 经 `au::async` 卸载到 worker 线程；同步 `get` 直通后端（门面无内存缓存）。后端实现须线程安全。
- **静态加密（可选）**：`SealedBackend` 在门面层装饰真实后端，写路径把载荷封成 `StorageBytes`、读路径解封后还原原始编码，后端对密钥与算法零知识。内置 `AesGcmSealer` 用 AES-256-GCM：Windows 走 CNG、macOS 走 CommonCrypto（ECB 单块 + 仓内 GHASH，不依赖第三方 libcrypto）、其余 unix 运行期 `dlopen` libcrypto；主密钥来源为 Windows DPAPI、Linux Secret Service（`libsecret` 运行期 `dlopen`）、macOS Keychain（`Security.framework`）或宿主给定 32 字节。能力缺失时 `Storage::create` 直接报 `storage-crypto-unavailable`，绝不静默降级为明文。详见 [`06-app-platform/09-preferences-storage.md`](specification/06-app-platform/09-preferences-storage.md#92-storage) §9.2 的静态加密小节（含线格式与 AAD 绑定位）。

API 契约以 `include/aurora/storage/*.h` 的落地声明为准（见 [`06-app-platform/09-preferences-storage.md`](specification/06-app-platform/09-preferences-storage.md#92-storage) §9.2）。

---

## 5 核心数据流

```text
[State 变更]
      │
      ▼
[Reactive Core 计算依赖图] ──精确──► [受影响的 Widget 子树]
      │                                        │
      ▼                                        ▼
[Layout Engine 求解 Constraints]        [局部重绘调度（主线程）]
      │                                        │
      ▼                                        ▼
[Render Core: Painter 绘制到 Surface] ◄────────┘
      │
      ▼
[Platform Surface: Headless / Win32(GDI) / D3D11(GPU) / Glfw(OpenGL) / X11 / Wayland / Wasm]
```

### 5.1 要点

- 状态变更**不**触发整树重建，只通知订阅它的 widget 子树（fine-grained）。
- **布局与渲染按脏分类按需执行**（脏区追踪，默认开启），决策矩阵见 [`06-app-platform/03-window-frameloop.md`](specification/06-app-platform/03-window-frameloop.md#32-脏区追踪默认开启) §3.2。仅绘制脏的帧跳过 `begin_frame` 保留上帧缓冲、对脏区并界先 `clear_rect` 零基底、再以 `Surface::clear_color()` 重铺脏区底色、然后 `push_clip` 裁剪重绘，使脏区重绘与整帧**逐位一致**。若不重铺底色，脏区内无不透明背景的控件（裸 `Text`、无背景 `LazyList` 子项）归零后只画字形会露出黑底。
- **脏区裁剪期间禁用 Display List 子树缓存**（`Painter::set_skip_dl_record`，部分脏路径设置、退出即清）：partial clip 下 `paint` 只遍历命中裁剪区的子节点，若此时录制 DL 会**丢失裁剪区外子节点的命令**，后续整帧回放该 DL 时这些子节点永久消失。故裁剪帧强制直绘，下帧整帧再重录完整 DL。
- **全局光栅状态变更按世代失效缓存**：控件 DL（`dl_valid_`）与离屏层（**`Modifier::cache_layer`**，`paint_cache_valid_`）把光栅结果固化在录制/生成时点，而 `mark_needs_paint()` 只沿父链向上失效、不触及后代缓存。故两类缓存的命中条件均含 `render::FontEngine::raster_generation()`——AA 模式 / 默认字体变更会自增该世代，使全树缓存在下一帧按需重录，无需整树遍历。缺少此判据时，切换 AA 模式后后代控件仍回放旧光栅（表现为「切换瞬间无变化、过一会儿才零星生效」）。
- **子节点视图接口 `child_nodes()` 返回 `const std::vector<Node>&`（引用，非副本）**：`Container` 直接返回 `children_` 成员，单子容器与惰性容器以 `mutable` 成员缓存惰性重建。若按值返回 `std::vector<Node>`，临时副本析构会触发 `Node::~Node` 清空子控件的 `layout_parent_`，遍历后子控件 `request_frame` 沿父链上溯断链、脏标记无法到达渲染根。调用方仅限**单帧内只读遍历**（`dump_tree` / `validate` / `hit_test` / inspector），树重建期间引用可能失效。
- **三端一致**：脏追踪是 `Surface` 无关的核心层改动，全部后端共用同一 `present_root`；仅各后端在上屏方式（`BitBlt` / `XPutImage` / `wl_shm` / 纹理上传 / `putImageData`）与系统重绘处理上有差异。

### 5.2 事件驱动帧循环

`Application::run` 为**事件驱动 + 帧节流**模型：每帧末尾经纯函数 `compute_wait_timeout`（`window/frame_pacing.h`）决策下次唤醒，循环在 `Surface::wait_events(timeout_ms)` 阻塞（`Window` 不再自带帧循环）。

**帧内次序（`Application::run` 的 `step_frame`）**：

```text
drain_posted → pump_all_once → on_frame_ → 关闭闸门询问步 poll_close_requests() → tick_all
             → anim / sched tick → render_all → reap_closed → pump_deferred_work → wait_once
```

关闭闸门询问步（`poll_close_requests()`）位于 `on_frame_()` 之后、`tick_all()` 之前：晚于 `pump_all_once` 使当帧的 OS 关闭消息必被问到，早于 `render_all` 与 `reap_closed` 的收集步使被否窗口当帧照常出图且不进回收；而排在 `on_frame_()` **之后**是决定性的一条——应用最典型的写法是在 `on_frame_` 里调 `close_window()`，排在其之前会让该关闭当帧即被回收、永远不过闸。闸门语义见 [`06-app-platform/02-application-scene-2.md`](specification/06-app-platform/02-application-scene-2.md#24-多窗口) §2.4。

| 情形 | 行为 |
|:---|:---|
| 完全空闲（无脏区 / 无动画 / 无定时任务） | 无限等待事件，静态界面 CPU 趋近 0 |
| 有脏区 / 动画（活跃帧） | 按 `WindowOptions::max_fps` 帧预算节流 |
| 仅定时任务 | 睡到最近到期时刻（`Scheduler::next_deadline_ms`） |
| 后端自带节拍（D3D11 vsync，`Surface::paces_frames()` 为真） | 跳过 CPU sleep，避免双重限速 |

「有动画」分支的读法须与动画层的两个机制对齐：`repeat(-1, ...)` 的无限循环与在途 `SpringAnimation` 都算「有动画」，前者本就要求常驻帧（能力本身的代价），后者在 `is_settled` 定格并 `stop()` 登记时钟后自动退出该分支。反向的一条是**冻结不得变成常驻帧**：`Animator::set_time_scale(0.0)` 下 `has_active()` 恒假、登记控制器不置脏，控件自驱路径拿到 0 步长也不标脏、不请求帧——「停着不动却满帧唤醒」是缺陷不是设计。解冻不能靠控件自醒（每帧计时是逐控件私有标志），`0 → >0` 由 `Animator::take_rearm_request()` 请求「下一帧不深睡」，那一帧各控件照常推进并自行续帧。

各后端实现真阻塞：`Win32` 经 `MsgWaitForMultipleObjectsEx`、`Glfw` 经 `glfwWaitEventsTimeout`；`Headless` 为 no-op（测试以 `max_frames` 驱动，保证确定性与速度）。跨线程回投（`au::async` 的 `then` 回调）经 `MainQueue::post` 入队，由上岗者注入的唤醒体（`Application` 传 `request_wake_all`）唤醒睡眠中的主循环，下一帧开头 `take_batch` 在主线程排水执行。

`power_saving = false` 或 `max_fps = 0` 退回忙轮询（持续重绘场景的 opt-out）。`FrameStats` 以 `wakeups_per_sec()` 与 `sleep_ratio()` 观测。

---

## 6 组件树与组合模型

- **不可变声明式树**：`Node` 持有 `Widget` 的共享引用；组件以声明式构造，状态变更驱动局部刷新。
- **组合优于继承**：布局与装饰通过 `Modifier`（`Padding` / `Background` 等）包裹节点，而非继承子类。
- **扁平组合**：深层嵌套应尽量避免；库提供 `Column` / `Row` / `Stack` / `Grid` / `Scroll` 等容器与 `Modifier` 来扁平表达。
- **控制流原语**：`Show`（条件）、`Repeater`（数据驱动列表）、`Provider`（环境注入）、`Lifecycle`（挂载副作用）、`Timer`（周期刷新）以组件形式存在，而非语言级关键字。

---

## 7 事件与命中测试

- **命中测试链**：`Widget::hit_test_chain` 返回「根 → 最深」的节点路径。
- **冒泡**：`EventDispatcher::dispatch(MouseEvent&)` 自最深向根调用 `on_pointer_event`；某节点写 `e.handled = true` 即停止向上传递。
- **纯展示控件**（如 `Text`）不置位 `wants_click()`，以便事件冒泡给父级 `Clickable`；可点击控件（如 `Button`）覆写 `wants_click()` 为「有 `on_click`」。
- **指针点击语义**：`Press` 置 `pressed`；`Release` 且 `pressed` 触发一次；点击与长按互斥（`click_pending_` 在 Press 置位，Release 时若未触发长按且未拖拽才触发 click）。
- **焦点**：`FocusManager`（root + focused）按 `tab_index()` 排序移动（`move_focus(FocusDirection)` 循环取前 / 后），候选集谓词为 `focusable() && wants_focus()`——前者是宿主侧否决位，后者是控件类型侧的 Tab 停点意愿（基类默认 `true`，纯布局容器与纯展示件覆写为「有输入语义才入序」，见 [`specification/05-event-navigation.md` §4.2](specification/05-event-navigation.md#42-组件焦点接口)）；`Widget::request_focus()` 读取派发期线程局部「当前焦点管理器」（`current_focus_manager()`），控件自身不持有 `FocusManager*`。焦点态经两条通道外显可观测：树快照里持焦节点带 `focused: true`（见 [`specification/08-tooling.md` §3](specification/08-tooling.md#3-控件树检查)），以及基类在持焦控件盒外统一绘制焦点环（环色取主题命名令牌 `focus.ring`，`wants_focus_ring()`，显隐还取决于焦点到达方式 `FocusArrival`——指针送达与作用域入口落点不画环、键盘与显式程序化送达画环，见 [`specification/05-event-navigation.md` §4.4](specification/05-event-navigation.md#44-焦点可视化基类统一焦点环)）。
- **多点触控并发（按指针分发）**：`TouchDispatcher`（实例级，由 `Application` 持有）对 `TouchEvent` 按 pointer id 做命中缓存与独立路由——某 pointer id 首按做命中测试并缓存链，活跃期复用缓存链，抬起即清缓存。因此 `draggable` / `long_press` / `pinch` / `rotate` 各自绑定具体指针，支持单指持发 + 多指并发。每次 `TouchEvent` 同时 (1) 向缓存链广播完整 `TouchEvent`（原始流，供 `TouchListener` 修饰回调）、(2) 合成带 `pointer_id` 的 `MouseEvent` 驱动既有点击 / 拖拽手势。
- **输入法组合只到焦点控件**：`TextCompositionEvent` 与 `TextInputEvent` 同径——不经命中链、不冒泡，仅交给 `FocusManager` 当前焦点控件的 `on_text_composition`（容器误吞即丢字）。组合串由平台桥折算后同步投出，preedit 不进 `value()`（详见 §8.6）。
- **悬停态基础设施**：`EventDispatcher` 在无捕获 Move 时把新命中链与上次悬停链 diff，对离开 / 进入控件回调 `Widget::on_hover_change(bool)`（默认仅记录 `hover_` 不标脏；需要视觉反馈的控件覆写并追加 `mark_needs_paint`）；`Widget::hovered()` 供 `on_paint` 读取。Win32 宿主经 `TrackMouseEvent(TME_LEAVE)` 在光标离窗时合成远离 Move 清除悬停，否则高亮残留。
- **指针移动帧内合并**：`WindowHost` 在事件泵入口把 `MouseAction::Move` 收进单一待投递项（只留最新样本、不插值、不补发中间点），帧尾与任何非移动事件之前各冲刷派发一次。不变量：合并只减少同一帧内移动的派发次数，**最终指针位置、按下 / 抬起目标、悬停进出的先后顺序与点击路由必须与逐事件处理逐项一致**——故冲刷必须先于任何非移动事件（保「先移动、后按下」的相对序），且每次派发仍完整走命中测试（命中带副作用，不存在「同控件内跳过重新命中」的旁路）；非移动事件永不进合并槽、不被延后。契约见 [`specification/05-event-navigation.md` §3.5](specification/05-event-navigation.md#35-指针移动的帧内合并)，端到端由 `utest_dispatcher` 的帧内合并用例钉住。

---

## 8 渲染与布局

### 8.1 渲染核心

- **`Painter`**：纯软件栅格（RGBA8 帧缓冲），不依赖 GPU；接口为纯函数式（给定节点 + 约束 → 确定像素），支持确定性快照比对。
- **圆角抗锯齿裁剪**：`Painter` 用 SDF coverage + 1px 羽化。
- **圆角填充的行级全覆写快路径**：`fill_rect_slow_path` 逐行先求「coverage 恒为 1」的 x 区间，区间内整行批量混合、只有过渡区逐像素求 SDF，避免整块矩形都付 `sqrt` 的代价。区间求解的半径必须是**含 AA 阈值的有效半径** `rad + t`（`t = −0.5` 抗锯齿 / `0` 硬边）：圆弧段解根 `sqrt((rad + t)² − py²)`、越界判定 `py > rad + t`、直边段半宽 `hw + t`；右界取 `floor(cx + half_range) + 1`。把 `t` 直接当半径会漏掉几乎全部行——**胶囊形（半径 = 半高）会整条退回逐像素**，普通圆角矩形只在两端各 `rad` 行受影响，因此该缺陷只在胶囊控件上成片显形。快路径必须在这些形态上与逐像素 coverage 逐位一致（判据见 §10.5）。
- **矢量描边原语**：`draw_line(a, b, width, color)`（点到线段距离 SDF，圆帽 + 1px 羽化）、`fill_rounded_rect(r, radius, color)`、`draw_rounded_border(r, radius, thickness, color)`（圆角矩形 SDF 带状覆盖、向内描边）；三者均接入 Display List 录制回放，回放与直绘逐位一致。
- **羽化带与渐变填充的双路径不变量**：全覆写区 / 零覆盖区可走批量写入或平方上界提前剔除（免掉徒劳的 `sqrt` / 采样），真正跨界的边缘像素必须保留原覆盖度公式与取整口径——`draw_line` / `stroke_polyline` 的羽化外沿用 `dist² > (hw+0.5)²` 剔除零覆盖像素，径向渐变多色标行内区按 `t=dist/r` 的 V 形拆两段单调推进色标索引（免掉逐像素线性搜索），`dist` 的 `sqrt` 与 `sample_gradient` 的插值 / 量化口径逐字不变。每项改动须有「快路径 ↔ 逐像素正交路径」的逐位对照用例，且存在可让既有 golden / 对照用例转红的注入变异；不靠放宽 golden 容差或重生成基线通过。
- **GPU 栅格后端（`GpuGlRhi`）**：`DisplayList` 的第二类消费者（与软件 `Painter` 平级，见 §2 命令流与执行分离）。语义与软件路径**同源**——渐变经 1D LUT 纹理复现软件采样；图像预乘 alpha（PMA）上传、`ONE/ONE_MINUS_SRC_ALPHA` 混合规避半透明缩放暗晕；文本复用软件 `GlyphAtlas` 光栅化（经字形发射桥 `emit_text_glyphs`，shaping / 度量 / 缓存单一代码路径），彩色字形与灰度字形分池承载：彩色页为 RGBA8，`FontEngine` 产出的预乘 BGRA 字节原样直传（零重排），片元 `.bgra` swizzle 还原后走不乘文字色的 `TextColor` 管线（仅 `v_color.a` 承接全局 / 图层 alpha，PMA 混合），彩色页池按 16 MB 字节预算 LRU 淘汰，灰度池维持 8 页上限；Shadow/Blur/Blend/Mask 按软件逐像素公式以 SDF / ping-pong pass 等价实现。GL 函数表自写最小 loader（无 GLAD/gl3w），GL 上下文创建与呈现由所在 Surface（GLFW）承担，本后端只做「DisplayList → 批渲染」。**常驻资源双通道**：GPU 层缓存把 `cache_layer` 子树重定向到 FBO 常驻层纹理（epoch + 尺寸键控失效，干净帧仅一条 `DrawLayer` 合成；软件回退经 `SoftwareRhi` 进程级全局层存储语义对齐）；流式纹理常驻槽按 `stream_key` 寻址、`stream_version` 门控增量子上传（视频 / 大图逐帧更新免全量重传）。能力位 `RhiCapabilities` 与原生 GPU 表面导入 `import_native_surface` 为后端无关契约位（GL 恒返回 0，供平台互操作后端兑现）。
- **wgpu GPU 栅格后端（`WgpuRhi` + `WgpuWin32Surface`）**：跨平台 GPU 主力路径——同一套 WGSL 管线经 wgpu-native（Rust 静态库，源码 vendored 于 `third_party/wgpu-native/`，cargo 构建）覆盖 Vulkan / D3D12 / Metal / GLES。命令消费面与 `GpuGlRhi` 实现同一 `RhiBackend` + `RhiFrameSink` 契约、语义同源（SDF 裁剪 / LUT 渐变 / PMA 图像 / 字形图集复用（含彩色字形的 RGBA8 页、`.bgra` swizzle 与 `TextColor` 管线，彩色页池按 16 MB 字节预算 LRU 淘汰）/ 层缓存 + 流式槽）；另有离屏模式（`read_pixels` 全帧读回，测试与探针通道）。compute 实路径：静态大图整条 mip 链由 `cs_mip` compute shader 逐级生成、`DrawImage` 缩小走三线性 mip 采样（`compute` 能力位 Vulkan/D3D12/Metal 端为 true，GLES 端与管线构建失败时如实回落单级 + lod0）。宿主接线：`WgpuWin32Surface` 复用 `Win32Host` 宿主、`WgpuX11Surface` / `WgpuWaylandSurface` / `WgpuMacOSSurface` 组合内嵌 `X11Surface` / `WaylandSurface` / `MacOSSurface` 宿主，做 GPU 直渲上屏（`end_frame` 内 present），失败永久回退软件上传路径（GDI / XPutImage / wl_shm / CGImage）；`RendererPreference::GpuWgpu` 强制路由不降级（Linux `create_native_window` 运行期按 `WAYLAND_DISPLAY` 会话择宿主）。规格见 [`specification/03-layout-render.md` §8.8](specification/03-layout-render.md#88-gpu-wgpu-栅格后端wgpurhi与-wgpuwin32surface)。
- **帧级命令汇语义（`Surface::gpu_backend()`）**：该槽返回 `RhiFrameSink`，机制中立、消费者不限于 GPU。`TuiSurface` 把同一帧 `DisplayList` 回放给内部 `TuiRhi`，栅格化为「字符 + 前景色 + 背景色」的终端单元格；`Window` / `Painter` / widget 层零分支。名称保留 `gpu_backend` 仅为历史兼容，头注释已如实申报为命令汇。
- **帧基底与脏区重绘**：`Painter::begin` 默认把整块物理缓冲重置为零基底，脏区补绘（`clear_rect` + 裁剪保留上帧像素）依赖该不变量。整帧路径中，后端若在 `begin_frame` 内立即以不透明底色（alpha = 255）铺满整块缓冲，可跳过这次清零——被跳过的字节随后被底色逐字节覆盖，**不改变任何可见像素**。跳过仅在「底色不透明 + 铺满整块 + 非显示列表录制态」时成立；缓冲尺寸变化、首次分配、`set_scale` 变更后的首帧与半透明/未铺满基底一律回落清零。脏区补绘不经过 `Painter::begin`，与本优化无交集（契约见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)）。
- **显示列表回放不重排命令**：`DisplayList::replay` 只把列表中**连续**且属性全同（字体 / 颜色 / 抗锯齿 / 排版 opts / 回退链）的 `DrawText` 并为一次 `draw_text_runs`，不重排、不跨命令移动，遇任何非文本命令（含裁剪 / 层捕获）即断开。不变量：合并只省同属性文本重复的字体面解析，命令的相对顺序、裁剪栈作用范围与**覆盖顺序**必须与逐条回放逐项一致——故被覆盖的第一条文本不会被错误地排到其后矩形之后重绘。契约见 [`specification/03-layout-render.md` §8.6](specification/03-layout-render.md#86-显示列表与-rhi-后端)。

### 8.2 高 DPI

所有 widget / 布局坐标均为**逻辑 dp**（96 DPI 基准 = 1 dp ≈ 1 px@96）。`Surface::scale_factor()` 返回 `dpi/96`；`Painter::set_scale(scale)` 把 dp 几何 ×scale 放大到物理像素，1:1 贴窗避免发虚。事件坐标在 `Surface` 内由物理像素 `/scale` 还原为 dp。

**调用顺序不变量**：`SetProcessDpiAwarenessContext` 在「进程已有任何窗口」时失败。因此 `aurora::enable_dpi_awareness()` 必须在 `init_console()`（`AllocConsole` 会创建控制台窗口）与 `create_window()` **之前**调用。否则进程退化为 DPI 未感知，窗口以系统 DPI 虚拟化缩放（scale = 1.0），高分屏下界面发虚。

字体测量（`measure_width` / `caret_x` / `hit_test_char`）在逻辑 dp 空间进行，而光栅化（`FontEngine::draw_text`）按真实屏幕 DPI 生成物理分辨率字形——二者解耦，高 DPI 下文字清晰。

### 8.3 Scroll 离屏内容缓冲（滑窗）

`Scroll` 把内容录进与滚动偏移无关的**内容坐标滑窗缓冲** `content_`（`unique_ptr<Painter>`），尺寸 = 视口高 × (1 + 2 × `overscan`)，仅覆盖可见区上下各 `overscan` 视口高的带而非整页；`buffer_origin_y_` 标记该带在内容坐标系中的锚点。`ScrollProps::overscan()`（默认 `1.0F`，共 3 屏厚，唯一绘制档行）控制缓冲带厚度。

- 滚动帧满足「内容仍有效且为纯滚动且未触发重锚点」时，直接 `p.composite(*content_, translate(0, buffer_origin_y_ - offset_y_))` 一次 blit，不重新栅格。
- **程序化跳转**（`set_offset` / `restore_key` 恢复）**不**置 `content_valid_ = false`：偏移不参与内容录制（内容以稳定内容坐标录进缓冲），跳越缓冲窗口时由 `on_paint` 的 `!in_buffer → reanchor` 分支整块/条带重录兜底，故无需在此强制整块重录。
- 视口逼近缓冲带两端时把 `buffer_origin_y_` 重锚并**重录当前缓冲带**。
- 非滚动帧（子动画 / 内容变化）按脏区**重录当前缓冲带**。

重锚点几何与 composite 几何均用**逻辑 dp**，避免单位 bug 导致缓冲错位。该设计使缓冲字节数 = 视口像素 × 4 × (1 + 2 × `overscan`)，**与内容总量无关**。

### 8.4 后端家族

| 后端 | 上屏方式 | 开关 |
|:---|:---|:---|
| `HeadlessSurface` | 内存帧缓冲，可同步导出 PNG | 恒编入，无开关（宏已删） |
| `Win32Surface` | 常驻 BGRA DIB section + `BitBlt`（RGBA→BGRA CPU swizzle，运行时 AVX2 分发、逐字节与标量参考等价；单次 ≥ 256K 像素的整幅转换走非临时存储，小体量脏区走缓存写），支持 `set_present_dirty` 增量上屏 | `AURORA_BACKEND_WIN32`（Windows 默认 ON） |
| `D3D11Surface` | 复用 `Win32Host` 宿主，把 `Painter` RGBA8 帧缓冲作为动态纹理，脏矩形经 `UpdateSubresource` 增量上传，全屏三角形 + 像素着色器线性采样呈现（`Present(1,0)`） | `AURORA_BACKEND_D3D11`（默认 OFF） |
| `WgpuWin32Surface` | 复用 `Win32Host` 宿主，帧级 DisplayList 交 `WgpuRhi` 在 GPU 端光栅化并 `wgpuSurfacePresent` 直渲上屏；GPU 失败永久回退 GDI `SetDIBitsToDevice` 上传路径 | `AURORA_BACKEND_GPU_WGPU` ∧ `AURORA_BACKEND_WIN32`（默认 OFF） |
| `GlfwSurface` | OpenGL 3.3 兼容剖面（绘制采用 1.1 立即模式），pimpl 隔离；GPU 渲染模式随 GLFW 后端恒编入、可请求（`GlfwOptions::gpu`），上下文与 swapBuffers 仍由本后端承担 | `AURORA_BACKEND_GLFW` |
| `GpuGlRhi`（`Surface::gpu_backend()`） | DisplayList 的 OpenGL 3.3 core 批渲染：整帧回放 → Solid/Border/Grad/Image/Text/TextColor/Shadow 管线合批（纹理 / 状态变化断批；TextColor 为彩色字形，RGBA8 图集页 + `.bgra` swizzle + PMA）；MSAA 渲染缓冲 + resolve 呈现；区域效果（Blur/Blend/Mask）经 resolve 纹理 ping-pong 回写；GPU 层缓存（FBO 常驻层纹理，epoch 键控失效）与流式纹理常驻槽（版本门控增量子上传）；初始化失败运行期回退软件路径 | 随 `AURORA_BACKEND_GLFW` 恒编入（无独立开关） |
| `WgpuRhi`（`Surface::gpu_backend()`） | DisplayList 的 wgpu（WGSL）批渲染：与 `GpuGlRhi` 同一命令契约与批切分口径（含彩色字形 `TextColor` 管线与 RGBA8 图集页、同样按 16 MB 字节预算淘汰的彩色页池）；宿主模式（Win32 HWND / X11 Display+XID / Wayland display+wl_surface → swapchain）与离屏模式（内部纹理 + `read_pixels` 读回）双形态；后端 Auto 择链（Windows：D3D12 → Vulkan → GLES） | `AURORA_BACKEND_GPU_WGPU`（默认 OFF） |
| `X11Surface` | 按 Visual 掩码 CPU swizzle 后 `XPutImage`，支持增量上屏；`wait_events` 经 `poll(2)`；`scale_factor` 解析 `Xft.dpi` | `AURORA_BACKEND_X11`（默认 OFF） |
| `WgpuX11Surface` | 组合内嵌 `X11Surface` 宿主（窗口/事件/光标全走它，本类零 Xlib），帧级 DisplayList 交 `WgpuRhi` 在 GPU 端光栅化并 swapchain present 直渲上屏；GPU 失败永久回退内嵌宿主的 `XPutImage` 上传路径 | `AURORA_BACKEND_GPU_WGPU` ∧ `AURORA_BACKEND_X11`（默认 OFF） |
| `WaylandSurface` | CPU swizzle 到 `WL_SHM_FORMAT_ARGB8888`（预乘 alpha）经 `wl_shm` 共享内存双缓冲槽，CSD 态缓冲含四周 10dp 阴影 margin（swizzle 后 `csd::compose_shadow_margins_bgra` 直写真 alpha，`set_window_geometry` 声明内容边界、opaque region 仅报内容矩形，见 `specification/03` §8.5 与 `specification/07` §4.1）；`wait_events` 经 `poll(2)`；`scale_factor` 取 `wl_output.scale`；光标走 `libwayland-cursor` 客户端主题（cursor 专用 `wl_surface` + `wl_pointer.set_cursor`，见 `specification/03` §8.3） | `AURORA_BACKEND_WAYLAND`（默认 OFF） |
| `WgpuWaylandSurface` | 组合内嵌 `WaylandSurface` 宿主（窗口壳/事件/xkb/CSD 全走它，本类零 wayland-client），帧级 DisplayList 交 `WgpuRhi` 在 GPU 端光栅化并经 Wayland surface swapchain present 直渲同一 `wl_surface`；GPU 失败永久回退内嵌宿主的 `wl_shm` 上传路径；GPU 模式下 CSD 分两层合成进帧（begin_frame 阴影 underlay + end_frame 标题 overlay，见 `specification/03` §8.8） | `AURORA_BACKEND_GPU_WGPU` ∧ `AURORA_BACKEND_WAYLAND`（默认 OFF） |
| `WasmSurface` | `<canvas>` 像素写回（`EM_ASM` `putImageData`） | `AURORA_BACKEND_WASM`（默认 OFF） |
| `TuiSurface` | 终端语义单元格：帧级 `DisplayList` 回放给内部 `TuiRhi`（每格 = 字符 + 前景色 + 背景色），`present` 与上帧差分后经 `AURORA_LOG_RAW` 写 ANSI 序列；raw / alternate screen / SGR 1006 鼠标模式在析构恢复；resize 由 SIGWINCH（POSIX）或控制台尺寸轮询（Win32）驱动整帧重排 | `AURORA_BACKEND_TUI`（默认 OFF，仅显式注入，不参与 `auto_detect_surface()`） |
| `MacOSSurface` | AppKit / CoreGraphics（`NSWindow` + 自定义 `NSView`；`present` 把 Painter 缓冲零拷贝包装成 `CGImage` 交视图重绘；事件泵 `nextEventMatchingMask` + `sendEvent`；鼠标 / 滚轮 / 键盘 / `NSTextInputClient` 文本输入与 IME / 系统拖放 / 最近文档 / 明暗跟随已接，见 `specification/03` §8 与 `specification/05` / `06`） | `AURORA_BACKEND_MACOS`（Apple 默认 ON，其余平台默认 OFF 且开启 FATAL；Apple 上关闭亦 FATAL，见 §8.4 末段） |
| `WgpuMacOSSurface` | 组合内嵌 `MacOSSurface` 宿主（窗口壳/事件泵/IME/光标全走它，本类零 AppKit 调用），帧级 DisplayList 交 `WgpuRhi` 在 GPU 端光栅化并经 `WGPUSurfaceSourceMetalLayer` 在专用 Metal 子视图（`CAMetalLayer`）present 直渲上屏；GPU 失败永久回退内嵌宿主的 `CGImage` 上传路径（金属子视图隐藏恢复软件路径） | `AURORA_BACKEND_GPU_WGPU` ∧ `AURORA_BACKEND_MACOS`（默认 OFF） |

`Win32Surface`、`D3D11Surface` 与 `WgpuWin32Surface` 共用 `Win32Host` 宿主（创建 / 消息泵 / 事件翻译 / DPI / 同步重渲染 / 运行期标题），仅 present 后端不同。宿主采用 pimpl 隔离，故 `hwnd()` / `background_brush()` 以 `void*` 返回（调用方 `static_cast`）。窗口过程按**消息族**分派到各 `handle_*` 函数，取代单体 switch。X11/Wayland 侧的 `WgpuX11Surface` / `WgpuWaylandSurface` 不走共享宿主路线而是**组合**内嵌 `X11Surface` / `WaylandSurface`（窗口创建 / 事件泵 / 光标全走它，本类只做 GPU 帧路径与软件回退分流，句柄以 void* 同源取得），避免把 Xlib / wayland-client 逻辑复制第二份。macOS 侧 `WgpuMacOSSurface` 同为组合内嵌 `MacOSSurface`（本类零 AppKit 调用），差别在上屏装配：不换宿主内容视图的层（软件路径 drawRect + CGImage 不动），而是宿主内容视图上挂一个 `layerClass = CAMetalLayer` 的专用子视图（hitTest 返回 nil 事件穿透、autoresizing 随父缩放），层指针经 `MacOSSurface::content_view()` 以 void* 取得后交 `WgpuRhi` 的 `WGPUSurfaceSourceMetalLayer`；GPU 失效即隐藏金属子视图，软件路径无感接管。

**多窗口契约（`Surface` 上的可选覆写）**：多窗口帧循环需要后端自述两类能力——`pumps_thread_queue()`（事件泵是否抽干线程/进程级共享队列：Win32/GLFW/D3D11/WGPU = true，X11/Wayland/Wasm = false）与 `waits_thread_queue()`（等待通道是否覆盖全部窗口）。此外提供父子/模态（`set_owner` / `set_enabled`）、z 序与显示（`raise` / `focus_window` / `display_id` / `position` / `set_position` / `set_size`）与 DPI 变化上报（`set_scale_change_handler`）。**全部有默认空实现**，自定义后端不覆写即退化为单窗口语义，源码兼容。详见 [`06-app-platform/02-application-scene-2.md` §2.4](specification/06-app-platform/02-application-scene-2.md#24-多窗口)。

**自定义后端**：任意 `Surface` 子类经 `Application(Scene, unique_ptr<Surface>)` / `App().surface(...)` 注入，无需为每种后端在 `Application` 上加构造重载；`Surface` 之外的扩展点收口在 `create_window` 工厂。

**编译 / 链接期代码剪裁**：关闭某 `AURORA_BACKEND_*` 后，对应 `Surface` 实现类、工厂重载与重型平台头被预处理器剔除，链接产物不再含该后端；关闭 `AURORA_ENABLE_AUDIO_WASAPI` / `AURORA_ENABLE_AUDIO_ALSA` / `AURORA_ENABLE_AUDIO_COREAUDIO` / `AURORA_ENABLE_AUDIO_WEBAUDIO` 同样剔除对应音频设备后端实现。自定义注入路径（自定义 `Surface` / 自定义 `AudioDeviceBackend`）不受影响，故「只用自定义 backend」可不编译任何内置后端。**一处例外**：`AURORA_BACKEND_MACOS` 在 Apple 上默认 ON 且不允许关闭（配置期 FATAL，口径见 [`BUILD_OPTIONS.md` §3](BUILD_OPTIONS.md#3-aurora_backend_后端开关-feature-宏)）。例外不是设计偏好而是当前事实——`Surface` 之外的 macOS 应用域实现（通知中心、系统托盘、最近文档投影、原生菜单栏桥，见 [`06-app-platform/08-platform-shell.md` §8](specification/06-app-platform/08-platform-shell.md#8-平台-shell)）按**平台宏**而非**后端宏**门控，因为它们对接的是 OS 级服务而非上屏路径，关掉后端只会让这些文件被编成不含 AppKit 的纯 C++（实测报 `unknown type name 'NSString'` 与未声明的桥符号），得到一台构建不过的机器。把门控改成后端宏被试过并否决：那只是把洞从「链接期」搬到「运行期静默失效」，且让 Apple 平台出现一条从未被任何 CI 作业构建过的组合。口径与 `AURORA_BACKEND_WIN32`（Windows 默认 ON）及四枚 `AURORA_ENABLE_AUDIO_*`（各自平台默认 ON）一致：**自己平台的原生后端默认开**。Linux / Windows 上按本段剪裁后端不受影响。

### 8.5 无障碍桥接（platform accessibility bridge）

**分层与所有权。** 无障碍能力分三层，公共头零平台污染：语义树（纯值类型与节点 / 事件 / 设置留在 `core/a11y_types.h` 与 `core/accessibility.h`——`core/` 侧只以**指针**持 `Widget`；需要遍历控件树的构建器与快照落在 `widget/a11y_tree.h` 与 `widget/a11y_diff.h`，故 `core/` 不反向依赖任何模块，见 §2）→ 桥抽象（`core/a11y_provider.h` 的 `a11y::Provider` 接口 + 进程级 `ProviderRegistry`）→ 平台实现（Win32 = `src/aurora/window/detail/win32_ua.{h,cpp}`，随 `AURORA_BACKEND_WIN32` 编入；D3D11 复用同一桥，门控为「平台宏 ∧ 后端宏析取」，与 `win32_cursor.h` 同款；Linux = AT-SPI2 桥，拆「中立折算 `detail/atspi_protocol.{h,cpp}` + libdbus 传输 `detail/atspi_bridge.{h,cpp}`」两文件，门控为「Linux 平台 ∧（X11 ∨ Wayland）后端析取」，`dlopen("libdbus-1.so.3")` 运行时加载，折算层零 D-Bus 依赖故无头单测可全证其语义）。桥实例由 `Win32Host::Impl` **唯一持有**（`Win32Surface` / `D3D11Surface` / `WgpuWin32Surface` 都转发同一实例），避免两份 `id → Widget*` 映射分裂。

**Surface 扩展点（两处，均有默认空实现）。**

| 扩展点 | 作用 |
|:---|:---|
| `Surface::accessibility_provider() const -> a11y::Provider*` | 返回本窗口的桥（无桥后端返回 `nullptr`）。**只读**：不构造桥。 |
| `Surface::set_accessibility_root(Widget*) -> void` | 每帧由 `Window::present_root` 在布局与绘制完成后调用，注入语义树根。 |

为什么不只靠 `accessibility_provider()`：桥是**惰性**构造的（首个平台查询到达才构造，见下）——首个查询到达时它才存在，此刻若还没有任何注入记录就无根可投影。故根由**恒存在**的宿主（`Win32Host::Impl::a11y_root`）承接，桥构造后由宿主补喂；无桥后端为 no-op。注入点在 `paint` 之后：语义树几何取自布局与绘制产物，先于此即无效。

**语义角色、动作与模态的归属边界。** `core/` 不再提供 `type_name()` 字符串角色推断；基类 `Widget::accessibility_role()` 默认返回 `AccessibilityRole::Generic`，内置与自定义控件以覆写自声明角色（不扩 `AccessibilityRole` 的现有取值，近似角色在 `04-widget.md` 记录降级理由），派生控件未覆写时沿虚继承链继承父控件角色；`WidgetRegistry` 全类型角色由测试内冻结表全量对账（新增注册类型未表态即红灯）。`Skeleton` / `Dismissible` 这类装饰或纯包装层覆写 `accessibility_is_semantic()` 返回 false，语义由子件承载。动作分两层：`Widget::accessibility_actions()` 声明「能做什么」（默认回落 `default_actions(role)`），`Widget::perform_accessibility_action()` 负责执行；列表项的 `Select` 由此闭环，`AccessibilityState::selected` 由控件覆写 `accessibility_state()` 填充（不再是预留位）。语义模态走**建树期裁剪**：`Widget::set_accessibility_modal()` 声明边界，`a11y_tree.h` 用文件内谓词递归判断子树是否含模态节点，含模态时同层仅保留模态分支；`AccessibilityNode` 不新增 `modal` 字段，四座平台桥（win32_ua / macos_ax / atspi / aria）零改动。被裁子树的 `labelled_by` 引用在整树建好后的引用解析阶段按既有缺失目标路径降级并出诊断。

**重建模型（拉取式）。** 事件到达只置 dirty（`Provider::mark_dirty()`），平台查询（UIA `Navigate` / 属性拉取）到达时才 `sync_if_dirty()` → 全量重投影 + 快照 diff + 派发平台事件。**不进帧循环**：无读屏在线时零构建、零事件。规模假设是「桌面应用百级节点」，全量 O(n) 足够，避免高频变更下的重建风暴。

**根的生命周期（两处硬不变量，均为实机崩溃的修复结论）。**
1. 桥只持**根**的裸指针（子节点每次查询重投影，不缓存）。根控件销毁时经 `Node::~Node()` 的单源通道 `notify_accessibility_widget_destroying()` 广播到已激活桥，桥立即切断根 / 快照 / 平台对象并停发事件——否则宿主「先拆 UI 树、后拆窗口」的常规顺序下，窗口存活期间的平台查询会拿悬垂根重建语义树。
2. 窗口销毁时 `disconnect_all()` 会先立**单向拆除门闩**再调 `UiaDisconnectProvider`：该 API 会**同步重入** provider 取属性（UIA 需为被丢弃的侦听者补发属性变更事件），门闩保证重入路径只读旧快照、绝不重建。

`deactivate()` 与 `disconnect_all()` 等价且幂等，并在其中**从 `ProviderRegistry` 注销** —— 缺这一步，进程级事件广播会在已析构的桥上调用 `is_active()`（use-after-free）。
**线程与降级（provider 回调一律回投主人线程）。** 语义树与桥**没有**额外的 UI 线程：但 in-proc provider 的回调由 `UIAutomationCore.dll` 投递在其 **COM/RPC 线程**上（激活时初始化 STA 套间只保证公寓模型，不等于「回调落在 UI 线程」），故桥对 provider 只暴露「回投主人线程 + 按值副本」的访问口（`eval_on_main` 家族），`sync_if_dirty` / `rebuild` / `find_node` 等裸口保持主人线程专用；主人线程自己调回投口时就地执行、零等待；非主人线程一律经 `MainQueue::try_post`（无值班 = 无头 / 已打烊 ⇒ 返回 false、零值收场并映射 `UIA_E_ELEMENTNOTAVAILABLE`，不再有「槽为空就地执行」的第二条回退）。回投按预算限时等待（读 250ms / 动作 500ms），超时返回零值并映射 `UIA_E_ELEMENTNOTAVAILABLE`，且以 `abandoned`（调用方已放弃 ⇒ 晚到项不补做动作）与 `alive_`（桥已析构 ⇒ 闭包不碰树）两道闸封死两条迟到路径 —— 访问面劈分、超时降级与不变量详见 [`06-app-platform/06-lifecycle.md`](specification/06-app-platform/06-lifecycle.md#63-无障碍桥的激活与销毁) §6.3。`UIAutomationCore.dll` 运行时 `LoadLibraryA` 动态加载，缺库或函数缺失即整桥降级 no-op + 一次 `Diagnostics::warn`，无链接期依赖。

**Linux 桥差异（AT-SPI2）。** 无 `WM_GETOBJECT` 式「读屏在线才出现」的查询信号，故构造时机改为**首次语义树根注入时一次性尝试**（失败 = 永久降级，不再重试）；建树同步点由「入站查询」与「帧循环 dirty」双侧驱动——`pump()` 每轮开头 `sync_point()`（若脏），事件推送不依赖客户端恰好在做查询。D-Bus 传输 fd 经 `Provider` 侧 `poll_watches()` 并入 X11/Wayland 事件等待的 `poll`，fd 就绪由 `pump()` 读入并派发（单线程、无额外线程）。事件通道 = 快照 diff 的另一种消费：`sync_point()` 产 `TreeDiff` 后按上游 `atk-adaptor` 线格式发 D-Bus 信号广播（added/removed → Cache Add/RemoveAccessible + children-changed；Name/Value/Hint/State → property-/state-changed；焦点 → Event.Focus；播报 → Announcement 直发），与 Win32 UIA 桥 `queue_*` 系列同一「diff → 平台事件」消费范式。降级面 = 无会话总线 / `org.a11y.Bus` 不可达 / libdbus 缺失 / `NO_AT_BRIDGE=1`；线格式契约与申报空位见 [`06-app-platform/06-lifecycle.md`](specification/06-app-platform/06-lifecycle.md#64-linux-无障碍桥at-spi2) §6.4。

**Wasm 桥差异（ARIA 镜像）。** 第三个平台实现（`include/aurora/window/wasm_aria.h` + `src/aurora/window/wasm_aria.cpp`，门控 `AURORA_PLATFORM_WASM ∧ AURORA_BACKEND_WASM`，折算层同样是零平台头的 `detail/aria_protocol.{h,cpp}` + 无头单测 `utest_aria_protocol`），消费端不是 IPC 协议而是**浏览器原生 ARIA 支持**：快照折算成页面隐藏 DOM 镜像（clip 隐藏保进树、`role`/`aria-*`/`aria-activedescendant`/`aria-live`），读屏经无障碍引擎直接消费，故无 `sync_point` 应答面、也**无几何面**（申报）。激活为惰性激活的既定例外（浏览器无读屏探测信号，首根注入即激活）；同步与反向动作排水由桥**自持 rAF 蹦床**每拍执行（`live_bridges()` 成员性做悬垂守卫），不挂 `present()` 帧尾——静止页面没有脏帧就没有 present，读屏动作会被饿死。反向动作走 JS 写队列 + 帧尾轮询（刻意避开 `-sEXPORTED_FUNCTIONS`，保消费者零链接配置）。契约、载荷协议与 CDP 真机验收见 [`06-app-platform/06-lifecycle-2.md`](specification/06-app-platform/06-lifecycle-2.md#65-wasm-无障碍桥aria-镜像) §6.5。

**macOS 桥差异（NSAccessibility）。** 第四座平台实现（`src/aurora/window/detail/macos_ax_bridge.{h,cpp}`，门控 `AURORA_PLATFORM_MACOS ∧ AURORA_BACKEND_MACOS`，由 `MacOSSurface::Impl` 唯一持有）消费端是 AppKit 的无障碍协议而非自研 IPC：内容视图 `isAccessibilityElement` 回 NO、角色为 group，`accessibilityChildren` / `accessibilityHitTest:` / `accessibilityFocusedUIElement` 转发给桥——**首个查询到达才构造并激活**（与 Win32 的惰性口径同形），激活时回填 `screen_reader_active`；宿主在桥存在前记下的根由 `ensure_a11y()` 补喂。重建仍是拉取式：查询即 `sync_if_dirty()`，语义树 → 快照（`a11y::build_tree_snapshot`）→ 按 `runtime_id` 复用的 `NSAccessibilityElement` 元素树，字段按值持有、帧经 `convertRect:toView:` + `convertRectToScreen:` 换算成屏幕点；`set_root` 恒置脏（帧是元素属性，布局每帧可动）。反向动作按节点 id 回控件（Invoke→Click→Toggle / 步进 Value / Focus），推送面把快照 diff 折成 `FocusedUIElementChanged` / `TitleChanged` / `ValueChanged` / 视图级 `LayoutChanged` 与 `AnnouncementRequested`。拆除与另三桥同两条硬不变量：窗口销毁先 `deactivate()`（注销注册表、清元素与快照）再放视图；根控件销毁经 `on_widget_destroying` 立即切断。AppKit 查询只在主线程，故无 UIA 的跨线程回投面。

### 8.6 输入法桥接（platform IME bridge）

**分层与所有权。** 与无障碍桥同构，但方向相反（平台 → 树，而非树 → 平台）：组合事件值类型（`event/event.h` 的 `TextCompositionEvent`，平台中立）→ 折算层（`src/aurora/window/detail/ime_composition.{h,cpp}`，**零平台头**：UTF-16/UTF-8 字节下标 → 码点、组合属性 → 待转换选区）→ 平台桥（Win32 IMM32 = `src/aurora/window/detail/win32_ime.{h,cpp}` 独立桥类；X11 XIM 与 Wayland text-input-v3 = 分别内联在 `x11_surface.cpp` / `wayland_surface.cpp` 的 `Impl` 内——各自只有五六个协议入口点，拆文件只会把一条调用链劈成两半）。折算层刻意不含平台头，故「无头 CI 证明不了的只有与 IMM32 / XIM / v3 的三条平台接缝」——接缝由真机验收探针 `tools/verify/win32_ime_live_probe.cpp` / `x11_ime_live_probe.cpp` / `wayland_ime_live_probe.cpp` 覆盖，其余全部落在 `utest_ime_composition` 的可执行覆盖里。

桥与窗口一一对应：Win32 由 `Win32Host::Impl` **唯一持有并随窗口构造**（`Win32Surface` / `D3D11Surface` / `WgpuWin32Surface` 转发同一实例），X11/Wayland 随各自 `Impl` 构造。与 a11y 桥的**惰性激活相反**：桥本身没有查询代价，且无输入法环境下一条平台事件也不会投递，早构造零成本，故无需门闩与注册表（Wayland 另有构建期软门 `AURORA_HAVE_WL_TEXT_INPUT`，缺协议 XML 即整桥裁切）。

**Surface 扩展点（一处，默认空实现）**：`Surface::set_composition_caret_provider(std::function<Rect()>)`。方向与 a11y 的 `set_accessibility_root`（宿主 push）相反——插入点是**拉取**的：候选窗定位只在组合期才需要，而「当前焦点是哪个控件」只有上层 `FocusManager` 知道，故由宿主提供查询回调（`WindowHost` 返回焦点控件的 `Widget::composition_caret_bounds()`，窗口逻辑 dp；桥内 `× scale` 后映射到平台坐标——Win32 `ClientToScreen` / X11 `XNSpotLocation` / Wayland `set_cursor_rectangle`），三平台共用同一判据形状：provider 报零盒 = 不接管（Win32 不移候选窗、Wayland 保持 disable）。

**两条不变量（均为实机行为结论，非推测）**：

1. **上屏只有一条通道**。Win32 侧 `GCS_RESULTSTR` 是唯一的 commit 来源，故 `WM_IME_CHAR` 必须吞掉、组合期间的 `WM_CHAR` 必须丢弃——放行任一条即与 `DefWindowProc` 的逐字 `WM_CHAR` 转换叠加，同一汉字上屏两次（DBCS ACP 下还会被拆成前导/尾随字节产出乱码）。X11/Wayland 同理：组合期上屏只认平台 commit 通道（cb 风格下 `Xutf8LookupString` 的提交串 / v3 `commit_string`）并折算进 `committed`，普通键文本路径仅在无组合时落字。
2. **preedit 永不进数据模型**。组合串只在绘制与测量期参与（`composed_text()`），`value()` / 序列化 / golden 因此与「用户是否正打到一半」无关，保持确定性。

**为何是 IMM32 而非 TSF**：TSF 要求实现 `ITextStoreACPServices` 全套文本存储代理（约 1.5k 行 COM，且与「控件自持状态、无 Windows 文本对象」的模型正交）；Win10/11 的 CTF 加载器对非 TSF-store 窗口提供 IMM32 兼容**读**通道，组合串 / 上屏串 / 光标 / 属性全部可读、候选窗定位亦生效。代价是该通道不接受外部**写**（`ImmSetCompositionStringW` 被 TSF 型输入法拒绝），因此组合文本无法自动化注入，preedit 渲染须人工目视收口。桥的对外形状（`Hooks` + `handle()`）与 TSF 无冲突，后续替换不动上层。

契约与接线状态表见 [`specification/05-event-navigation.md` §2.4](specification/05-event-navigation.md#24-输入法组合ime契约)，各平台侧细节（IMM32 取舍 / XIM 风格协商与取字溢出 / v3 enable 判据与去重）见 [`06-app-platform/08-platform-shell-4.md` §8.5](specification/06-app-platform/08-platform-shell-4.md#85-输入法桥win32-imm32--x11-xim--wayland-text-input-v3)。

### 8.7 系统拖放桥接（platform system-drag bridge）

**分层与所有权。** 与无障碍桥、输入法桥同构：平台中立值类型（`event/event.h` 的 `SystemDropEvent` 四态与 `SystemDragOutcome`，已由既有切片冻结）→ 折算层（`src/aurora/window/detail/system_drag_translate.{h,cpp}`，**零平台头**：剪贴板格式 ↔ MIME、`MK_*` → `ModifierKey`、X11 state → `ModifierKey`、客户区像素 → 逻辑 dp、`DragAction` ↔ `DROPEFFECT` / ↔ `XdndAction*` atom 名、目标名 ↔ MIME、同步载荷阈值）→ 平台桥（Win32 OLE、X11 Xdnd、Wayland `wl_data_device` 与 macOS AppKit 各自独立成桥类：`src/aurora/window/detail/win32_drag.{h,cpp}`、`src/aurora/window/detail/x11_drag.{h,cpp}`、`src/aurora/window/detail/wayland_drag.{h,cpp}`、`src/aurora/window/detail/macos_drag.{h,cpp}`）。Xdnd 之所以独立成桥（而不是像早期设想那样内联进 `x11_surface.cpp`）：它有完整的双向状态机（拖入四消息 + selection round-trip + ICCCM `INCR` 分块；拖出 `XdndSelection` 属主 + 指针 grab + 目标探测 + 光标更新），内联会让 `Impl` 同时承载窗口生命周期与会话状态机。Wayland 侧同判据：`wl_data_device` 的 data_offer / enter / motion / leave / drop 五事件 + 管道取数 + `accept` / `set_actions` 回写，拖出 `wl_data_source` + `start_drag(serial)`，一样是完整双向状态机，故一样独立成桥而不内联进 `wayland_surface.cpp`。 macOS 侧同判据且形态更整：拖入是内容视图的 `NSDraggingDestination` 五方法（accept 闸门是 `prepareForDragOperation` 的返回值，取数在 `performDragOperation` 内**同步**完成——AppKit 读取 API 自身阻塞到数据就绪，故本平台没有另两桥那种 tick 级读取泵），拖出是 `NSDraggingSource` 委托 + `beginDraggingSessionWithItems:event:source:`（需宿主在指针按下时暂存的 `NSEvent`，终态取自 `draggingSession:endedAtPoint:operation:`），一样是完整双向状态机，故一样独立成桥而不内联进 `macos_surface.cpp`。

**拖入入口（与前两桥不同的一点）**：拖出由本进程发起（`system_drag::begin`），拖入由**外部进程**发起，故多一层「宿主投事件的唯一入口」`src/aurora/event/detail/system_drag_ingress.h`（内部头，不进 `include/`）：平台桥把折算好的事件交给它、拿回派发器写定的 `allowed` 去回写 OS 光标；配套的 inert 拖入后端（`install_test_drag_in` 一族，双宏裁切）在接管期间**抑制真实派发**，使拖入链在无头环境可被完整接管。槽由调用方持有而非全局登记——多窗口下进程级单槽会让后登记者覆盖先登记者。

**窗口归属与能力位**：桥由各自的 `Impl` 唯一持有——Win32 侧 `Win32Host::Impl`（`Win32Surface` / `D3D11Surface` / `WgpuWin32Surface` 转发同一实例，与 §8.5、§8.6 同纪律）；X11 侧 `X11Surface::Impl`（析构时先于 X 资源销毁）；Wayland 侧 `WaylandSurface::Impl`（构造末尾 install、随窗口销毁期卸载，按下序 serial 由指针按下路径经 `note_press_serial` 刷新）。 macOS 侧 `MacOSSurface::Impl`（构造末尾 install、`destroy_window` 内先收桥再放视图；按下 `NSEvent` 由指针按下路径经 `note_press_event` 暂存，`attach_view` 供「视图由桥自己产出」的宿主与探针回装）。拖出侧另经 `src/aurora/event/detail/system_drag_backend.h`（内部头）向事件层注册进程级单槽后端（发起 / 取消 / 在途要约索取），由各窗口宿主持有期注册、「先到者优先」去重。能力位 `system_drag_in` / `system_drag_out` **按方向独立翻位**（拖入与拖出分批次落地，成对翻位会让未落地的方向谎报支持），当前 `Win32`、`D3D11`、`X11`、`Wayland` 与 `MacOS` 五类 `SurfaceKind` 两个方向均为 true（macOS 的窗口壳已实写：内容视图在 `create_window` 内建出后即 `install()`，运行期 install 失败如实记日志降级；能力位表机制归属，与 `multitouch` 等位的声明口径一致）。

**受理信号的两条来源（不改派发器）**：`EventDispatcher` 只对 `Enter` / `Over` 写 `event.allowed`（既有单测锁定该语义），而目标侧要回写给源的终态事件（Xdnd 的 `XdndFinished`、Wayland 的 `wl_data_offer.finish`）需要「这一次落放到底有没有被消费」。故 `Drop` 态的受理信号取事件的 `is_handled`——派发器语义不动，桥在 sink 里读回即可（Xdnd 侧另需执行动作，取目标侧 `XdndStatus` 缓存；Wayland 的 `finish` 不带动作，受理位即全部信息）。 macOS 侧没有回写给源的终态事件（AppKit 目标侧不回报执行动作），受理只影响 `prepareForDragOperation` 闸门的返回值——闸门为 NO 时 AppKit 根本不会调 `performDragOperation`。

**已落地与剩余边界**：拖入四态 + 同步载荷；Win32 拖出（`IDropSource` + `DoDragDrop`，会话跑在库自管拖拽线程上、UI 线程帧循环照常推进）与 X11 双向（Xdnd v5，拖入含 selection round-trip 与 ICCCM `INCR` 分块，拖出含 `XdndSelection` 属主与指针 grab）与 Wayland 双向（`wl_data_device` v3，拖入含 data_offer / enter / motion / leave / drop 五事件、`accept` + `set_actions` 协商回写与管道取数，拖出含 `wl_data_source` + `start_drag(serial)` 与 `dnd_finished` / `cancelled` 终态折算；v1/v2 下 `cancelled` 一词二义，按「是否应答过 send」分叉）已交付。剩余：Win32 侧大载荷异步通道、`CF_DIBV5` → PNG 转码，以及 macOS 侧窗口壳实写后的端到端联调（桥与接线已交付，运行期会话需真实窗口承载）。真机接缝由 `tools/verify/win32_drag_live_probe.cpp`、`tools/verify/x11_drag_live_probe.cpp`、`tools/verify/wayland_drag_live_probe.cpp` 与 `tools/verify/macos_drag_live_probe.mm` 覆盖（拖入四态人工段 + 拖出自拖放全链路自动腿；X11 探针另设一条「探针以另一条 X 连接充当外部源」的拖入腿，不依赖窗口栈与真实指针，故在 Xwayland 下也能取证；Wayland 探针则把**合成器搬进进程**——服务端自建 `wl_display` 并实现 `wl_compositor` / `wl_seat` / `wl_data_device_manager` 三段 global，客户端经 socketpair 连上后经 registry 绑定拿到与桥同侧的真实代理，mock 源 / mock 要约 / mock 取数全部走真实协议报文，另设可选冒烟腿在有 `WAYLAND_DISPLAY` 时建真实 `WaylandSurface` 泵帧，证明「真实合成器上装得上、不断链」）；macOS 探针的替身落点是**协议对象**——AppKit 会话由窗口服务器按真实指针手势派发，既无客户端注入 API、窗口服务器也无法搬进进程，故探针以真实 `NSPasteboard` + 库自带目标视图 + 一枚只回答桥真正读取的三个 `NSDraggingInfo` 选择子的对象驱动桥，覆盖折算层、同步取数、闸门与真派发链，而「AppKit 真的把会话投给本窗口」与拖出终态留人工段，无窗口服务器时记 `[PENDING]` 并以退出码 `3` 结束）。无头可证明的部分全在 `utest_system_drag_translate` / `utest_system_drag_ingress` / `utest_drag_payload` 里（Wayland 批新增 7 枚零平台头纯函数与 32 例单测）——目标口径与 §8.6 一致：**无头 CI 证明不了的只剩平台接缝与跨进程真机联调**。

契约与四后端映射表见 [`specification/05-event-navigation.md` §5.2](specification/05-event-navigation.md#52-拖拽)，平台侧细节（OLE 初始化与降级、窄路径移除、拖入注入面）见 [`06-app-platform/08-platform-shell-5.md` §8.9](specification/06-app-platform/08-platform-shell-5.md#89-系统拖放跨进程)。

---

## 9 序列化与元信息

- **JSON 值容器**：`au::json::Value`（`core/json.h`）是序列化层的底层值载体，自带解析 / 构造 / 序列化与三族读出口（宽容 / 指针 / 严格），不依赖任何第三方 JSON 库；契约见 [`specification/01-core.md`](specification/01-core.md#9-json-值容器corejsonh) §9。
- **树 ⇄ JSON**：`serialization::to_json` / `from_json` / `diff` / `diff_into` / `apply_patch`，结合 `WidgetRegistry`（工厂注册）。`from_json` 流程：`make` → `deserialize_props` → `adopt_children`。
- **树 → YAML**：`serialization::to_yaml(const Widget&)` / `to_yaml(const Json&)`，内部经 `yaml.h` 的递归下降发射器把 JSON 转为 YAML（仅输出方向，无 `from_yaml`）。
- **树 ⇄ 源码**：`serialization::to_code` 反向生成等效构造代码。
- **API 描述**：`gen_api_tools` 输出 `aurora_api.json`（全部 widget 类型、属性键、核心枚举），供 LSP / 文档生成 / 设计工具消费。
- **Schema 只读视图**：schema 缓存持有 `std::shared_ptr<const Json>`，命中查询只做一次引用计数递增；`describe_component_view` / `list_all_schema_views` 供只读消费端（prompt 构建、代码生成、校验）使用，`describe_component` / `list_all_schemas` 的按值契约保持不变。重注册或失效只影响之后的查询，已取得的视图继续指向当时的快照。
- **不可重建控件**：`Repeater` / `Canvas` 的工厂返回「not-restorable」错误；含它们的树 `from_json` 应作预期提示而非硬失败。

---

## 10 性能检测体系

Aurora 内置轻量级运行时性能检测体系，提供帧级指标采集、分阶段计时、可视化叠加与日志导出。整个体系零外部依赖，开销按**分级**契约而非「所有组件默认关闭」：帧级采集（`FrameStats` / `PerfOverlay` / `PerfLog`）与恒开的下游订阅门面不受插桩开关控制；分阶段计时与深度作用域插桩由 `AURORA_ENABLE_PROFILING` 编译期归零；可视化叠加层默认 `set_visible(false)`。下游订阅门面在无订阅者时不挂底层采集、不分配、不读时钟，因此 Release 与预编译库都可用。

### 10.1 FrameStats

`include/aurora/app/perf_overlay.h`，128 帧环形缓冲区 O(1) 采集。

**归属（多窗口）**：默认实例为进程级单例 `FrameStats::instance()`；单窗口用法（含既有基准与性能集成测试）始终写入它，行为不变。登记**第二个**窗口起，各 `WindowHost` 改绑自有实例（`Window::set_frame_stats`），避免多窗数据互相污染；`PerfOverlay` 经 `Application::set_overlay` 自动绑定主窗口统计，其他窗口请显式 `bind_frame_stats(&host->frame_stats())`。

**指标**：FPS（滑动窗口平均）、平均帧时间、P50 / P95 / P99 百分位帧时间、帧时间标准差（jitter）、掉帧计数与掉帧率、hitch 计数（帧耗时超过帧预算 2 倍）、idle 帧计数。

**停帧陈旧语义**：`fps()` 是滑动窗口内已记录帧的均值、**不做时间衰减**——渲染一停环形缓冲不再有新样本，返回值便冻结在最后一次活跃 burst 上（HUD 显示「421.0 FPS」而实际已停帧数秒，是误导而非信息）。`WindowHost` 在 idle 帧上以本帧墙钟间隔调用 `record_idle(dt)` 累计空闲时长（任何一次 `record(dt)` 都将其清零），累计达 `AURORA_FPS_STALE_MS`（500ms）后 `is_stale()` 为真，`stale_duration_ms()` 给出空闲时长。**取值保持末值、不归零**：归零会丢掉「上次活跃帧率」这一排障信息。判据基于空闲**时长**而非帧数——空闲段里帧循环仍可能被事件 / 定时器 / HUD 刷新唤醒，用帧数衡量会把「一帧都没有」误判成「刚过了几帧」。

**分阶段计时**：`record_phases(layout_ms, paint_ms, present_ms)` 独立记录三阶段耗时，64 帧环形缓冲，提供 `avg_layout_ms` / `avg_paint_ms` / `avg_present_ms`。

**帧预算**：`set_frame_budget_ms(ms)`（默认 16.67ms ≈ 60 FPS），超出即计为掉帧。`reset()` 清空状态用于基准隔离。

### 10.2 PerfOverlay

右上角叠加面板，实时显示多行统计文本（FPS / avg / P99 / jitter / 掉帧数 / hitch 数 / idle 帧数）、FPS 颜色告警（绿 ≥ 55、黄 ≥ 30、红 < 30）与帧时间条形图（最多绘制最近 64 根柱，超预算帧标红；底层环形缓冲为 128 帧）。读数陈旧时（`FrameStats::is_stale()`）第一行由绿/黄/红**转为灰色**并在末尾追加 `stale <空闲秒数>`，避免把冻结值当成本刻帧率；统计行一律显式传入本面板绑定的统计实例（无参重载读进程级单例，多窗口下不一致）。经 `PerfOverlay::set_visible(false)` 关闭显示。

**分层 HUD 叠加层（推荐用法）**：`PerfOverlay` 既可作普通 `SingleChild` 包裹内容，也推荐作为**独立 HUD 叠加层**使用——经 `Application::set_overlay(...)` / `Window::set_overlay(...)` / `App::overlay(...)` 注入后，它**脱离 widget 树**，由 `Window::present_root` 在 tree paint 之后、present 之前合成到主缓冲：

- 叠加层渲染到独立离屏 `Painter` 缓冲，仅按 `Window::HUD_REFRESH_MS`（500ms）重绘自身（面板背景不透明，确保叠在保留自上一帧的主缓冲之上不产生重影）；
- 每帧把缓存的 HUD 缓冲 `composite` 到主缓冲；app 树仅在**其自身脏**时重绘，叠加层刷新开销被隔离在离屏缓冲内，不再触发整树重绘；
- 叠加层内容发生重绘的帧强制全量上屏（HUD 像素可能落在 app 脏区之外，避免滞后 1 帧）；
- **空闲期不会深睡**：整树无脏但叠加层到期时，脏决策仍放行一帧——软件路径下只把新 HUD 合成到保留的主缓冲再全量上屏（不重排、不重绘树），且该帧仍记 idle（避免 HUD 用自己的刷新抬高它自己显示的帧率）；GPU 路径因软件缓冲只有底色而标全脏、退回完整重渲染。同时 `WindowHost::decide_wait` 把 `hud_refresh_due_ms()` 并入「非渲染唤醒」截止时间，否则空闲分支会睡到下一个定时器（无定时器即无限等待）。缺少这两处，脏决策会在 HUD 合成段之前直接 `return`，读数永久停在最后活跃帧上；
- 空闲期唤醒频率由此固定为约 2Hz（叠加层可见时）；卸下叠加层后本窗口恢复正常的事件驱动深睡；
- 与「把 `PerfOverlay` 作为根控件包裹内容」的旧用法**互斥**：启用叠加层后，`Scene` 根即为真实内容树，`PerfOverlay` 不应再出现在树内。

### 10.3 PerfLog

`include/aurora/perf/perf_log.h`：定期日志输出 + 快照导出。`enable(interval_frames)`（默认每 300 帧）、`on_frame_end()`、`snapshot_json()` / `snapshot_csv()`。日志经 `Log` 子系统输出，可重定向。

### 10.4 Idle 帧区分

`Window::is_idle_frame()` 判定当前帧是否为脏区跳帧；`FrameStats::record_idle(dt)` 单独计数并累计空闲时长。无脏且尺寸未变时整帧跳过——这类 idle 帧不应污染 FPS / 帧时间 / 掉帧等渲染指标。

脏决策有三种落点，**后两种都记 idle（未渲染树）**：

| 落点 | 触发 | 是否上屏 | `is_idle_frame()` |
|:---|:---|:---|:---|
| 整帧跳过 | 无脏、尺寸未变、叠加层未到期、无系统重绘请求 | 否 | true |
| HUD-only 帧 | 无脏、尺寸未变，但叠加层到期且软件缓冲可复用 | 是（仅合成新 HUD） | true |
| 完整渲染 | 有脏 / 布局脏 / 尺寸变化 / 根变化 / 系统重绘 / GPU 路径下叠加层到期 | 是 | false |

空闲期两种场景（无叠加层的事件驱动深睡、叠加层可见的每 500 ms 一帧）的实测基线与复现步骤见 [`specification/08-tooling.md`](specification/08-tooling.md#741-空闲--叠加层刷新实测基线与复现) §7.4.1（口径、基线与复现）与人工用例 [`manual-test/17-perf.md`](manual-test/17-perf.md)（TC-PERF-006 覆盖无叠加层；叠加层可见原由 TC-PERF-008 覆盖，其载具退役后改由集成用例 `itest_perf_overlay_refresh` 承担）。

### 10.5 硬约束

- **快速路径逐位一致**：所有快速路径必须与慢路径 golden 零差异，修改后须跑 `utest_offscreen` 全量回归。圆角填充的行级全覆写快路径由 `utest_painter` 的逐位用例单独钉住：以「圆角裁剪 + 逐像素 `blend_pixel`」作独立基准，对正胶囊 / 胶囊偏锚点 / 普通圆角 / 普通圆角偏锚点四种形态比对 `fill_rounded_rect` 的输出，要求 0 像素差异——覆盖度差一档即转红。
- **SIMD 双实现确定性**：SIMD 路径必须与标量黄金路径逐位一致（`-ffp-contract=off`、同浮点运算序列、整型 `cvtt` 截断）；CI 由 `utest_simd_parity` 逐位比对，一票否决。实物落点是 `tests/unit/utest_simd_parity.cpp`：五组「标量 ↔ SSE2 ↔ AVX2」三元组各以同一份确定性输入逐字节比对，混合与扫描线覆盖非 4/8 倍数的尾部回落，非 x86 档在用例体内按能力退让声明不失踪；「文档声明的现役门禁名是否真的注册」另由 `check_declared_gates` 守护（见 §14.6）。标量黄金的取整也必须是整数形式：`linear_to_srgb` 用 `v × 4095 + 0.5` 后截断，不得回退 `std::lroundf`（优化构建下是 libm 调用，单像素 gamma 混合三次，且与 SIMD 形式分叉），由 `utest_gamma_lut` 的参考比对用例钉住。
- **批量与逐像素 alpha 口径单一来源**：同一图形内「全覆写带」与「过渡带」的覆盖率取整只允许一个口径（截断或 `lround` 二选一，以既有 golden 为基线选定）。新增批量落笔前先核对 `set_pixel` 的换算次序；口径变更属像素基线变更，须逐位比对并给出差异像素数与分布，**不得只重生成 golden 或放宽容差**。
- **裁剪交集缓存**：`Painter` 在 push/pop 裁剪时维护各层裁剪矩形的整数交集（`clip_x0_ … clip_y1_`），`set_pixel` / `blend_subpixel` 由此只做一次判界而不是逐像素遍历 `clip_stack_`；批量路径（`blend_region` / `mask_region` / `shrink_to_clips`）求界必须并入 `clip_stack_` 交集，取整与 `Rect::contains` 的含右/下边界语义逐字一致，否则裁剪区外的效果会外溢。
- **渐变色标规范化在入口一次完成**：线性渐变在入口把「首标 ≤ 0、末标 < 1 且整体非降序」的色标补一个终点色标（取尾色），让尾部平台复用既有分段路径；首标晚于 0、乱序、色标与颜色长度不符等非常规输入保持原逐像素采样。不得为这两种形态各写一条求色分支，否则插值次序必然分叉。径向渐变的全覆写区在同一守卫下把同段且 `t` 严格在 `(0,1)` 内的连续 run 复用扫描线内核（`gradient_radial_fill`），守卫为各色标全不透明、`global_alpha == 1`、无圆角裁剪；`t` 饱和端点保持逐像素取首 / 尾色且不推进段索引，不得并入内核。
- **box blur 的窗口计数除法用精确常量除法**：`blur_region` 的窗口计数 `n = 2r+1` 恒定，SSE2 / AVX2 内核以魔数乘移 `q = (acc·m) >> 32`（`m = floor(2^32/n)+1`）替代逐像素整数除法，对 `acc ≤ 255·n` 且 `n ≤ 4096` 与标量整除逐位一致；`n > 4096` 回落标量整数除法。实现上，256 位魔数**不得**作为 `__m256i` 跨函数调用存活——GCC 会把它以 `vmovdqa` 溢出到仅 16 字节对齐的栈槽而触发访问违例（`target("avx2")` 函数的栈帧不保证 32 字节对齐）；须以标量 `std::uint32_t` 传入、在 `target("avx2")` 函数体内就地 `_mm256_set1_epi32` 构造。分离式两遍的垂直遍按行主序整行累加器实现（种子整行累加 + 逐行 `acc += 下行 − 上行`），避免列优先遍历在大区域上的跨行步长缓存抖动；整数加法重排保持逐位一致。水平遍内区按 4/8 像素块前缀和向量化（边界仍逐像素 clamp）；AVX2 每寄存器含 2 像素时，块内前缀**不得**按整寄存器直接累加，须先做组内前缀（高半道 += 低半道）再做组间进位（上一组末像素广播），否则第二个像素会漏掉第一个像素的累加量。分离式两遍的中间缓冲由 `Painter` 私有成员按容量复用并传入所择档的内核（容量不足才增长，同尺寸复用不分配、不清零），避免每帧堆分配与零初始化；标量黄金同样消费该缓冲，不另分配——否则无 SIMD 分支的配置会把这份开销留在生产路径上，形参也会因只剩空转使用而被静态检查误判为可指向 const。
- **热路径禁止每次调用的固定堆分配**：主帧路径（绘制、布局、事件分发、响应式提交）不得每次调用新建临时容器或闭包捕获的堆对象；确需缓冲时提升为成员并复用（见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#614-热路径分配纪律) §6.14）。
- **离屏合成缓冲按嵌套深度复用**：非恒等变换的离屏 `Painter` 从线程局部 LIFO 池租借、用完归还，池容量有上限（超出即析构）；`begin` 仍须整块清零，不得为省清零而保留上帧像素（透明区域会叠影）。复用只改分配时机，不改任何像素。
- **修饰链的绘制期解释不得逐节点 RTTI**：`Modifier::transform` / `paint_boxes` 读链内私有分派缓存（按链长与逐项节点指针校验，链变更后自动重建）；无盒收缩节点的 `paint_boxes` 直接返回空表，不得分配。语义（累加次序、命中盒只被 `AlignNode` 收缩、内边距不收缩）以 [`specification/07-environment-modifier.md` §7.3](specification/07-environment-modifier.md#73-四类切片与绘制顺序) / §7.4 为准。
- **滚动重锚只搬会被读取的行段，不得整块搬离屏缓冲**：滚动缓冲高 = 视口高 ×(1 + 2×`overscan`)（默认 3 屏），合成只读视口那一屏。重锚点只搬移新视口内能由当前有效行段覆盖的行（`detail::ScrollShiftAccess`），未覆盖的前导行段按段重绘；有效行段以 `valid_lo_/valid_hi_` 跟踪（整块重录 = 整块缓冲，行搬移后 = 新视口，锚点未变时按新旧视口并集生长）。动画脏带按本帧锚点位移换算并夹到新视口。实测（1100×760 视口）：`synthetic-uniform` 整帧 0.92 → 0.53 ms、`shift` 0.52 → 0.15 ms、p99 1.61 → 0.98 ms；`app-uniform` 整帧 0.89 → 0.85 ms、p99 3.56 → 3.2 ms；`lazy` / `grid` 平移合成路径不变（0.55 / 0.58 ms）。像素逐位一致由滚动 dump 整幅 SHA-256 与「动画标脏 / 不标脏」两路对照钉住，口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **离屏缓冲的局部裁剪重绘不得经由 Display List 录制 / 回放**：滚动容器在离屏 `content_` 上按「前导条带 / 动画脏带」重绘子树时必须暂设 `set_skip_dl_record(true)`（与 §4「脏区裁剪期间禁用 Display List 子树缓存」同源）：缓冲尺寸与绘制界每帧随锚点变化，局部裁剪下 DL 缓存要么整棵子树重录、要么在锚点不变时命中并回放整树命令集，十余行的条带会周期性付出毫秒级开销（库外探针：`app-uniform` 条带墙钟 p50 0.035 / p95 1.255 / max 3.42 ms，`dl_replays` 0.15/帧）。抑制后条带墙钟 0.451 → 0.030 ms、`scroll_total` 0.726 → 0.306 ms，`app-uniform` 整帧 0.85 → 0.39 ms（p99 3.2 → 1.23），`synthetic-uniform` 0.54 → 0.53 ms（p99 1.00 → 0.89），`lazy` / `grid` 不变；像素逐位一致由滚动 dump 整幅 SHA-256 与新增 `utest_scroll.incremental_scroll_matches_one_shot_jump_pixels`（逐帧小步与一次跳转整幅对照）钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **视口留在缓冲窗口内时不得逐帧搬移离屏缓冲**：滚动增量路径须区分「原位补绘」与「搬移重锚」——视口仍完整落在缓冲窗口内、且 blit 物理位移为整数（`(buffer_origin_y_ - offset_y_) * scale` 与 `-overscan * scale` 同为整数，此时合成按 `floor` 取最近源行恰为纯平移）时，锚点不动，只把新进视口的行段按内容坐标 `clear + 裁剪重绘`，有效行段随后生长；只有视口脱离缓冲窗口或位移非整数（亚像素偏移 / 缩放比不成整数）才搬移重锚。逐帧整屏 `memmove` 是纯浪费：3 屏缓冲里视口两侧各有约一屏余量。实测（1100×760 视口）`synthetic-uniform` 整帧 0.535 → 0.329 ms（p99 0.887 → 0.478），`app-uniform` 0.391 → 0.299 ms（p99 1.226 → 1.049），`lazy` / `grid` 不变；像素逐位一致由滚动 dump 整幅 SHA-256 与 `utest_scroll.incremental_scroll_matches_one_shot_jump_pixels`（整数步进与 2.5dp 亚像素步进两段均与一次跳转整幅相同）钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **连续源段合成的整组 alpha 判定按字掩码做**：可分离合成的连续源段快路径以 8 像素（32 字节 = 4 个字，每字 2 像素）为一组，alpha 槽位掩码由字节序列经 `std::bit_cast` 合成（不做字节序假设），整组不透明 / 全透明判定各用 4 次整字载入 + 掩码与 / 或，取代 8 次逐字节取 alpha；混合组逐像素回落，写出口径不变。合成微基准（1100×608，透明底 + 不透明条带 + 半透明色块，300 次）0.1543 → 0.1428 ms（-7.5%），端到端 `app-uniform` 0.299 → 0.277 ms、`synthetic-uniform` 0.329 → 0.320 ms，`lazy` / `grid` 不变；像素逐位一致由滚动 dump 整幅 SHA-256 与 `utest_painter` 的逐像素基准用例钉住。另：整幅宽度 `clear_rect` 合并单次 `memset` 经微基准无收益（0.060 ms 持平），不采用。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **可分离合成的连续源段必须整段搬运，不得逐像素重复 alpha 分支**：可分离快路径的有效列区间映射为步长 +1 的连续段（纯平移恒真）时，目标行与源行都连续，须按 8 像素一组判 alpha 齐一——全 255 整组 32 字节直写、全 0 整组跳过，其余回落与逐像素分支逐字相同的判定与写出口径（`0` 跳过 / `255` 直写 RGB 且 A=255 / 其余线性光混合），尾部不足一组走逐像素。滚动容器每帧整幅合成（1100×760 视口）0.56 → 0.24 ms，`bench_scroll` 的 `synthetic-uniform` 帧耗时 1.25 → 0.91 ms、`app-uniform` 1.16 → 0.88 ms；像素逐位一致由 `utest_painter` 的混合 alpha 行基准与滚动 dump 整幅 SHA-256 相同钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **离屏合成的逐像素映射不得每像素重复求坐标**：可分离仿射（`m12 == m21 == 0`）走一维映射表快路径；一般仿射预计算列中心 / 两个列乘项 / 行中心及其乘项，`global_alpha == 1` 时跳过逐像素 alpha 量化，无圆角裁剪时内联同口径写入，但坐标结合次序与分支次序必须与慢路径逐字相同（快速路径逐位一致是硬约束，见 §10.5 首条）。逐像素落点取整必须用整数等价换算（向零截断后按差值补一），不得在内层循环调用 `std::floor`——基线构建下它是 libm 调用，而每个像素要算两个坐标（30° 旋转合成 1920×1080 0.33 → 0.25 ms，约 -20%～-24%）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **只为 GPU 纹理寻址服务的图像摘要不得在软件路径上无条件预计算**：`Image::content_hash()` 是逐字节串行的 FNV-1a 64（1920×1080 全屏约 7.3 ms），唯一消费方是 GPU 后端的纹理缓存；纯软件栅格不读它。`DisplayList::add_image(Image &&)` 接管的是每帧重建的临时离屏缓冲（录制态离屏合成），预计算摘要无法被后续拷贝摊薄，故不预热、留待上传首次取用时惰性求值；`add_image(const Image &)` 的跨帧复用源仍预热，以摊销逐帧池拷贝。摘要值不变，GPU 每帧总成本不变。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter) / §8.7。
- **解析可求的覆盖包络不得退化为整包围盒逐像素求距离**：`draw_line` 的羽化带是「线段 ⊕ 半径 `sqrt((hw+0.5)²·1.01)` 圆盘」的胶囊体（`t` 钳到 `[0,1]`），与扫描线的交集是连续 x 区间，须按行解析求出并只在该区间（±1 列浮点余量）内逐像素求距离；被排除的列必然 `dist² >` 同一阈值，故输出逐位不变。斜线的包围盒等于整幅画布，退化扫描会把「算完即丢」的投影 / 平方距离摊到每个像素上（1920×1080 两条 24 dp 斜线约 11.6 ms → 0.9 ms）。新增同类描边（如折线按段并集）时先看包络是否解析可求，不得默认整包围盒扫描。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **SIMD 内核的像素装配不得逐通道回栈散写**：渐变扫描线内核须把各通道的 `cvtt` 结果按小端布局拼成 32 位像素（`R | G<<8 | B<<16 | 0xFF000000`）后一次 16 / 32 字节存储，而不是每通道 `storeu` 到栈上再逐字节散写——后者每组 16 / 32 次标量字节存储把装配成本压到插值之上（全屏 1920×1080 线性渐变 3.12 ms → 1.37 ms、径向 3.52 → 1.54 ms）。量化口径（同一浮点表达式、向零截断、`[0,255]` 夹取）不变，逐位一致由 `utest_simd_parity` 的三元组比对钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **SIMD 内核的像素载入同样不得逐字节取放**：整组像素应按 16 / 32 字节一次载入，再用移位 + 掩码按 32 位通道提取（`R`、`R>>8`、`R>>16`），而不是逐通道 4 / 8 次标量字节读 + `setr` 拼向量 + 栈往返。线性 alpha 混合即因此从全屏 1920×1080 2.95 ms 降到 1.51 ms（约 2 倍）。混合表达式与截断口径同上不变。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **圆角填充与渐变的逐像素回退域必须收缩到 coverage > 0 的支持区间**：SDF 羽化只有 1 像素宽，圆角填充每行的左右过渡带里绝大多数列 `coverage == 0`；若整带逐像素走 `set_pixel`，每列都要付判界 + 剪裁栈遍历 + SDF 开方后才早退，半径越大浪费越大（200 个 184×40 胶囊 1.80 ms vs 同尺寸普通填充 0.18 ms）。回退迭代域须先与 `rounded_full_x_range(…, +0.5F)`（即 `d < 0.5` 的列）逐圆角裁剪取交、外扩 1 像素兜住取整差；区间外 coverage 乘积必为 0、写入本就为空操作，故逐位不变。全覆写区间为空的退化行保持整行扫描，不得用该收缩推断支持界。像素边界取整用整数等价换算（向零截断补一），不得在每行热路径上通过 `std::ceil` / `std::floor` 落库函数。线性 / 径向渐变的圆角裁剪感知路径同受此约束：其行迭代域只被 `shrink_to_clips` 收进裁剪矩形，大半径裁剪的每行全覆写界还会再内缩上百列，不收缩则每行扫空数百列（整屏渐变 + 半径为半高的胶囊裁剪：1920×1080 线性 18.08 → 14.44 ms、径向 21.61 → 18.08 ms）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **覆盖度端点的闭式结果不得走完整伽马混合**：逐像素混合内核（`blend_subpixel_span` 的批量段、`fill_rect` 慢路径的全覆写段）在源不透明时，覆盖率 0 与 255 两个端点必须走闭式而非完整 gamma 往返——0 覆盖的结果恒等于目标像素本身（`linear_to_srgb ∘ srgb_to_linear` 对 8 位分量恒等），只有 A 通道的写入可观测；255 覆盖即源色本身。字形位图的零覆盖像素常占包围盒一半以上，全屏圆角卡片的不透明全覆写段则占九成以上面积，两者都靠这条退化拿到成倍收益（文字批量段 1920×1080 @1.0 约 23%、圆角填充 1.735 → 0.285 ms）。A 通道的写法必须逐路径保持原口径（矩形裁剪路径零覆盖不写、圆角裁剪路径写 255；透明 / 半透明目标是唯一例外，见下一条），中间覆盖度与半透明源不得改走分支。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **透明 / 半透明目标上的落墨必须遵循直 alpha 语义**：`blend_subpixel` / `blend_subpixel_block` / `blend_color_block`、`set_pixel`（快 / 圆角慢路径）、`fill_rect`（快路径半透明分支与圆角慢路径）、`fill_opaque_span` 的半透明回退（`draw_line` / `stroke_polyline` / `fill_sector` / `stroke_arc` 核心段）与 `composite_pixels` 在目标像素 A < 255 时不得按「不透明底混合 + 写 A=255」落墨——离屏直 alpha 缓冲（Scroll 滑动窗口、HUD 叠加层等）经 straight-over 贴回视口，那样字形边缘会与清零黑底相乘变暗并落成不透明（滚入视口的文字带断续黑描边），既有半透明层则被拍成不透明。三分支口径：dst A == 0 写 (源色, 量化 alpha)；dst A ∈ (0,255) 按 straight-over 合成（`A = cov + da·(1−cov)`、`RGB = (src·cov + dst·da·(1−cov)) / A`，线性光；LCD 的 A 取覆盖度均值、RGB 分子按各通道覆盖度）；dst A == 255（主画布恒有底色）维持既有口径逐位不变。零覆盖与全透明源（含量化后为 0）整像素不落墨，且不得写 RGB 非零而 A=0（A==0 ⇔ RGB==0）。整段填充按目标 alpha 分档时，255 段必须沿用调用点原混合内核（`blend_srgb_over_region` / `blend_linear_region` 是两个不同内核——线性光与字节空间），不得借分档合并内核。逐位判据：`utest_painter` 的透明 / 半透明目标八用例与 `utest_scroll.scroll_buffer_glyph_blends_match_direct_render`。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **源不透明且覆盖度为 1 的混合必须退化为覆写**：`fill_rect` 慢路径（圆角裁剪 / 全局透明度 < 1）对行内全覆写段的批量混合，在 `fa == 1.0`（源 alpha 255 且全局透明度 1）时须直接整段写入，不得再走 `blend_linear_region` 的伽马往返——该往返 `linear_to_srgb(srgb_to_linear(v))` 对 8 位分量穷举恒等，空转代价是全屏圆角卡片背景的主要耗时（1920×1080 @1.0 1.735 ms → 0.285 ms）。非不透明源保持原混合调用与表达式不变；覆写与 `set_pixel` 的 `a == 255` 分支同口径，逐位一致由 `utest_painter` 的圆角填充逐像素基准用例钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **把逐像素循环批量化时，只能搬运算术、不能替换算术**：分段线性渐变的内区 `t` 是标量递推 `t = t + t_step`，而扫描线内核按 `t = ((x−sx)·dx + py)·inv_len_sq` 直接求值，两者尾数可差 1 ulp（实测全屏 1920×1080 差 8348 像素、分量差 ≤ 1 级），因此**不能**直接复用扫描线内核。可行做法是把「逐步递推」留给标量侧，只把钳位、插值、截断、打包搬到 SIMD（IEEE 单精度逐通道运算与标量同口径，`-ffp-contract=off` 保证无 FMA 融合），批量区间还必须整组落在同一段内且 `0 < t < 1`，否则回落单像素。组内合法性用单调性只比首尾两项，不逐项分支；组宽取向量宽度的整数倍（一次分发处理多组），把分发与校验摊薄。整屏渐变 + 胶囊裁剪 1920×1080 由 7.66 ms 降到 2.35 ms（其中由逐项校验改首尾校验、组宽 4× 带来约 -43%）。任何「等价改写」在合入前都要用逐字节 buffer 对照证明等价，不能只看公式相似。
- **过渡带逐像素写入可以内联特化，但算式必须逐字复刻**：圆角填充的部分覆盖像素占其总耗时六成以上（50×27 r8 关抗锯齿 643 ns vs 开 1784 ns），故裁剪栈中唯一带半径的圆角裁剪即可内联过渡带写入（量化外提、按下标直写、覆盖度只取该裁剪的 `coverage()`）——其余层都是矩形裁剪，`shrink_to_clips` 已把行迭代域收进其包围矩形（含边界），coverage 恒为 1，故不要求裁剪栈只有一层。这条快路径与 `set_pixel` 的圆角分支必须逐字同式：`uint8(clamp(double(a_quantized) * cov))`、`blend_srgb_over` 逐通道、A 通道写 255（量化 alpha 为 0 的像素整点跳过——A==0 ⇔ RGB==0，两侧同口径）。改任何一侧都要同步另一侧，并用逐字节 dump 证明；多个圆角裁剪并存时必须回落到 `set_pixel`。实测 50×27 r8 1784 → 1518 ns、200×100 r8 7361 → 5013 ns，像素不变。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **无全覆写列的退化行按弦中段常覆盖率整段混合**：圆弧顶 / 底行（长弦）的 `t = -0.5` 全覆写区间为空，此前整条 AA 支持区间逐像素求 `coverage()`（含开方），成本只与宽度成正比、与半径近似无关（1100×48 圆角 r=2 / r=8 / r=24 分别 17.3 / 17.5 / 18.2 µs，同尺寸直角 3.4 µs），虚拟列表 / 网格的整行宽条目背景整帧开销几乎全在这里。唯一圆角裁剪下弦中段 `|x − cx| ≤ hw − rad` 内 `qx ≤ 0` 且 `qx < qy`，SDF 只剩 `qy`、与 x 无关，coverage 为常量：须取该段（两端各收 2 列使 `qx` 严格为负，吸收浮点舍入）、段内求一次覆盖度后整段 `blend_srgb_over_region` 混合（与逐像素同一量化式，写 A = 255），两端圆弧仍逐像素；覆盖度为 0 或弦中段为空时回落逐像素扫描（逐点早退、不写字节）。胶囊没有直边段、行行区间不同，整行不透明区间拼不出跨行复用，故按 16 像素源模式整块复制；圆弧过渡带的源色线性值与 `1 − a` 外提到循环外（写入缓冲与 gamma 表的疑似别名会让逐像素重算反复回读三张表），算式与 `blend_srgb_over` 同式同序。实测胶囊 1100×48 16.6 → 5.1 µs、1100×24 15.5 → 3.5 µs；整帧 `lazy-uniform` 0.577 → 0.300 ms、`grid-uniform` 0.608 → 0.461 ms、`app-uniform` 0.306 → 0.257 ms、`synthetic-uniform` 0.312 → 0.274 ms；像素逐位一致由滚动 dump 整幅 SHA-256 与 `utest_painter` / `utest_scroll` 钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **AA 支持区间不得由全覆写区间外扩推得**：圆角 SDF 只是对 x 1-Lipschitz（`|Δd| ≤ |Δx|`），给不出 `Δx` 上界——圆弧顶部 1 个阈值单位对应最多 `√(2r)` 列，故「全覆写界外扩 N 列」作支持界会在圆角顶部漏掉部分覆盖像素（900×700 实测漏 3342 / 358 像素）。`fill_rect_slow_path` 的支持界必须继续由 `rounded_full_x_range(…, +0.5F)` 解析求根；整行只有部分覆盖、无全覆写列的行尤其不能由空全覆写界推得。直边段窗口（`py ≤ 0`）可缓存两组区间，但不得合并成一次推导。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **全局透明度的整数化不得在内层循环逐像素走 `std::lround`**：`quantize_global_alpha` 是标量与批量路径共用的唯一口径，但它的实现是 `lround(double)`，基线构建（SSE2）下落到 libm。`global_alpha == 1` 时该函数对任意 8 位 alpha 恒等（穷举 0..255 成立），故渐变内区这类逐像素写入必须先判一次 `global_alpha_ == 1.0` 并直接取 `c.a`；其余取值仍调用同一函数，不得改写其取整口径。热路径上的「只读一次的不变量」应整段判定，不要把不受输入影响的函数调用留在每像素循环里（整屏渐变 + 胶囊裁剪 1920×1080 13.51 → 7.66 ms）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **批量内核的启用条件只由写出口径决定，不得用「无圆角裁剪」代替「coverage 恒为 1」**：径向渐变把同段 run 交给 `gradient_radial_fill` 的守卫原要求 `grad_rounded_count == 0`，但内核只作用于每行全覆写区 `[safe_x0, safe_x1)`——它按定义是各圆角裁剪全覆写范围的交集，coverage 恒为 1；守卫真正需要的条件是源不透明且全局透明度为 1。以「无裁剪」代替「coverage 恒为 1」会让圆角裁剪下的整段内部退回逐像素开方（整屏渐变 + 半径为半高的胶囊裁剪：1920×1080 18.9 → 1.85 ms）。新增任何把逐像素路径批量化的守卫时，先确认批量区间上的 coverage 是否可证为 1，再据此写条件，不要顺手加上裁剪形态限制。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **批量内核前的区间发现不得逐像素重算内核本就要算的量**：多色标径向渐变的段内 run 长度若靠逐像素预扫 `t` 求得，等于每个像素被采样两次（全屏 1920×1080 多色标径向 5.11 ms vs 两色标 1.54 ms）。`t` 在圆心两侧各自关于 x 单调，故须用与内核逐字相同的 float 谓词求首个不满足处，且探针与 `sample` 共用同一段号推进条件（`GradientSpan::locate_from`）；非内部点（`t` 饱和）的区间颜色恒定，须整段常色写入：`t >= 1` 的平台在该半边只能延伸到端点（增序）或是一段前缀（降序），前者直接写到行尾，后者按 `|x − cx| = sqrt(r² − py²)` 解析定位、再用同一谓词收敛；逐像素处理饱和平台会让整行饱和的几何付出与全量内核同级的代价（全屏 1920×1080 半径 1 的五色标径向 3.55 → 0.21 ms，半径半宽的常规场景 2.03 → 1.72 ms）。求边界本身应先做解析反解（`px = sqrt((s / inv_r)² − py²)`）再以同一谓词步进校正，使每行每半边从约十次谓词求值降到两三次；纯二分只作浮点极端（边界与扫描线相切）的兜底，不得作为主路径。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **多行小位图须整块进内核，不得逐行调用行级原语**：字形覆盖率位图通常只有十几行、每行不足十字，逐行调用 `blend_subpixel_span` 时每行的入口检查、y 取舍、x 交集与源色查表等固定开销会压过像素本身（实测每行约五十个周期，而一行只有几个像素）。`Painter::blend_subpixel_block` 是行级原语的推广，`blend_subpixel_span` 即其 `h == 1` 的特例，两者共用同一实现，故口径由构造一致；块入口把行取舍（画布边界与矩形裁剪的 y 区间）与 x 交集一次算完，逐行只跑像素循环。行取舍必须与逐行提前返回逐字等价（取整：下界 `ceil`、上界 `floor`），录制态与「圆角裁剪 + 源 alpha 归一因子不为 1」仍逐像素回退（后者批量公式与 `blend_subpixel` 不等价）。内部入口经 `detail::GlyphBlitAccess` 转发，不进公共 API 面。网格文本 1920×1080 0.96 → 0.82 ms、12 行 CJK 0.34 → 0.28 ms、树形重绘 2560×1440 1.07 → 1.00 ms。
- **宽线的内区必须按行解析求区间，不得逐像素分类**：宽描边每行的 coverage 恒为 1 段是一个连续区间，逐像素做投影 / 距离判定等于每个内区像素都付一次除法、乘加与分支（32 dp 宽斜线 1920×1080 0.58 ms，其中内区分类约占三成）。可用同一 `capsule_row_span` 以缩小的半径求核包络、两端再各收 1 列后整段覆写；**余量必须使区间严格是 coverage 恒为 1 的像素子集**（本文取 0.98× 半径 + 1 列，核包络无交的行按整行羽化带处理，防空行），带宽内仍用精确除法与 `lround`，逐位一致由 `utest_painter` 的逐像素基准与 golden 钉住。集合判定可改用乘倒数以省除法，但只允许用于分类；写覆盖率的像素必须保留精确除法（倒数误差比 1% 半径余量小三个数量级）。窄线保留原逐像素路径，避免为几列内区多付一次包络求解。实测 32 dp 宽斜线 0.58 → 0.40 ms、100 dp 1.30 → 0.52 ms，4 dp 不变。
- **扫描线渐变内核的尾段须以重叠整组补齐，不得逐像素回落标量**：渐变每组像素只依赖本组首列 x，同一起点重复执行写出字节完全相同（幂等），故余数（0～向量宽度−1 个像素）可由「起点前移（宽度−余数）的整组」重写同值覆盖，内核恒返回 n、调用方不再有标量尾；不足一组时仍回落标量黄金。逐 run 的标量尾在多色标径向这类每行多个短 run 的几何上是主要残差——每个 run 只有 4～7 个像素，却各付一次 sqrt、除法与三通道量化，开销与 run 数成正比而非与像素数成正比（1920×1080 多色标径向 1.71 → 1.46 ms、径向胶囊裁剪 1.84 → 1.52 ms）。新增扫描线内核时不得把「已填充像素数」当作可小于 n 的返回值让调用方补尾。逐位一致由 `utest_simd_parity` 的三元组比对钉住（返回计数断言为恒等于 n）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **常量色的批量羽化不得逐像素重算源色线性值与全局透明度量化**：`draw_shadow` 的边缘环内所有像素共享同一 RGB，逐像素 `set_pixel` 会把源色的 3 次 `srgb_to_linear` 查表、裁剪判界与 `quantize_global_alpha` 重复到每个像素上。批量路径须把源色线性值提到循环外、以 alpha 归一表代替逐像素除法，并且只在「全部矩形裁剪（coverage 恒 1）且全局透明度为 1（量化恒等）」时省去逐像素判界；混合表达式、量化与 A 通道写法必须与 `set_pixel` 逐字相同，圆角裁剪或非 1 全局透明度回落逐像素口径。实测 400×300 卡片、blur 16 的阴影在 1920×1080 上 0.36 → 0.20 ms。逐位一致由 `utest_painter` 的阴影逐像素基准用例钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **混合分发须按组宽设短段阈值**：SIMD 内核的尾部本就是标量黄金，`n` 不足组宽（AVX2 8、SSE2 4）时应在分发处直接走标量，别让 `n = 1` 的 AA 过渡带白付向量常量装配（`stroke_wide_slanted` 1920×1080 -5%～-10%）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **圆角裁剪填充不得逐行重算直边段区间**：`fill_rect_slow_path` 每行每裁剪两次 `rounded_full_x_range`，而直边段（`py ≤ 0`）的区间与 y 无关——须在行循环前按裁剪预计算直边段行窗口与两个区间（窗口保守收缩两行，边界行仍走公式），窗口内复用；行内全覆写区间在 `fa == 1` 时先写一行、后续同起点同长度行整段复制。实测 `rounded_clip_fill` 1920×1080 -13%，`tree_full_redraw` 1920×1080@1.5 -13%。逐像素路径口径不变。见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **字符命中的总码点数必须惰性求值**：`cp_count` 是整串扫描，而命中入口只在「空串早退」「`x ≤ 0` 的 RTL 末尾」「行尾右侧越过末字符」三处需要它；行内命中在单趟扫描里提前返回。入口与单趟扫描各预扫一遍整串会让一次点击白付两次 O(n)，实测 252 码点行 0.081 → 0.038 ms（-53%）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **文本命中扫描的循环不变量必须外提**：字符级命中是逐码点前缀推进，间距乘积（`letter/word_spacing × spacing_scale`）与「`divisor == 1`」都是循环不变量。`divisor == 1.0F` 时 `w / 1.0F` 与 `w` 逐位相同，可直接取 `w` 省掉逐字符一次浮点除法；实显版（`divisor == scale`）仍走原除法，边界值只允许与 `caret_x` / `display_caret_x` 逐位一致。实测 252 码点行的字符命中 1920×1080 0.114 → 0.080 ms（-30%）。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **控件命中的子树扫描须先问申报位，且申报位不得缓存**：`covers_extra_hit_box` 对每个不含该点的兄弟子节点递归整棵子树，而全库只有三处覆写 `extra_hit_box`，普通控件树的扫描注定全假（库外探针：整次命中 588 µs，其中兄弟行的聚合占 542 µs）。故聚合入口先问 `may_declare_extra_hit_box()`（缺省 `true`；`LeafWidget` 恒 `false`；容器按任一直接子节点聚合），为假整段跳过。`false` 是断言而非开关：凡覆写 `extra_hit_box` 者必须覆写申报位为 `true`。**不得缓存聚合值**——`children_` 是 protected 成员，派生容器的直接增删点收不全，漏失效会在新增申报型子节点后留下陈旧 `false`，覆盖区静默不可点；现算的代价与被省掉的递归同阶。实测 `hit_test_x1000` 1920×1080@1.0 0.562 → 0.332 ms（-41%），绘制路径不受影响。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **分段渐变内区的 `t` 递推不得替换为直接求值**：多色标线性渐变的全覆写区按 `t += t_step` 逐像素递推（与逐像素黄金同口径），而 SIMD 扫描线内核按 `((x−sx)·dx + py)·inv_len_sq` 直接求值；两者尾数可差 1 ulp，全屏 1920×1080 实测 8348 像素不同（分量差 ≤ 1 级，胶囊裁剪 6438、2 色标胶囊 3393），故 2 色标可走内核、多色标不能。代价是色标段数线性抬高：2 色标 1.28 ms、3 色标 1.85 ms、5 色标 2.43 ms（1920×1080 全屏），圆角裁剪本身只再添约 0.4 ms。该交换已实测否决：替换后 5 色标仅 2.43 → 2.30 ms（-7%）、2 色标胶囊 1.80 → 1.72 ms（-4%），收益不值一次像素基线重定；替换须先有维护者批准的提案与逐位差异清单。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **分段渐变的批量落笔粒度按「本段可用像素数」取，不得要求整批都在段内**：递推口径既已钉死（上一条），剩下的唯一自由度是每次分发写多少个像素。原来的守卫要求一整批（向量宽度 × 4 = 32）全部落在同一色标段且 `0 < t < 1` 内，否则该像素回落标量——于是行长短于一批（小尺寸控件的渐变背景）或段长短于一批（色标密集的徽标、按钮）时整行退回逐像素，每像素还要重试一次 32 项建组。正确做法是：按 `min(批次上限, 本行剩余)` 递推建组，用单调性以首尾两项判定整组在位，否则逐项回退求前缀，再把能整除向量宽度的前缀交给内核（不足一组才回落标量）；某段内一旦凑不出一组就在本段内不再重试，段推进时复位。像素口径不变（内核与逐像素同式，且此前每行尾部本来就是「内核 + 标量尾」混排）。实测 1280×720 全屏五色标线性渐变 1.24 → 0.86 ms（-31%，胶囊裁剪 / 半径 32 裁剪同幅），50×27 r8 圆角裁剪下的五色标 12.6 → 6.2 µs（-51%）、120×40 11.9 → 9.6 µs、两色标同形态 -18%～-25%，两色标 SIMD 快路径与径向路径不变。逐位一致由 18 组 dump（含满屏、非整数锚点、双层裁剪、非 [0,1] 色标、1.5 缩放）与 golden 钉住。
- **渐变过渡带可内联 `set_pixel` 的圆角分支（与 `fill_rect` 的结论不同，须按路径实测）**：`fill_rect_slow_path` 的过渡带内联只有约 1% 收益（`set_pixel` 已被完整内联），但渐变过渡带的每像素还夹着 `sample_gradient` 与直接求 `t`，裁剪栈遍历的占比随之抬到可观测：裁剪栈只有一项且就是圆角裁剪时内联覆盖度、按下标直写，实测圆角裁剪下的渐变 -4%～-8%（50×27 5.8 → 5.5 µs 级、200×100 与径向同幅）。算式必须与 `set_pixel` 的圆角分支逐字相同（量化后 `uint8(clamp(double(a) * cov))`、`blend_srgb_over` 逐通道、A 写 255），多裁剪形态回落 `set_pixel`。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。
- **逐像素 alpha 取整与几何边界取整不得调用 libm**：`x = c.a * cov ∈ [0, 255]` 与 `x ∈ [0, 255]` 的 `quantize_global_alpha` 一律用 `floor(x + 0.5)`（该量级 `+ 0.5` 精确可表示，与非负域 `std::lround` 逐值相同）；基线构建（SSE2）下 `std::lround` / `std::floor` / `std::ceil` 都不内联，逐像素或逐行调用即外部函数开销。统一入口是 `detail::round_half_up` 与 `ceil_to_int` / `floor_to_int`，不得在热点循环里直接写 `std::lround` / `std::floor`。文本排版的字形落点（每字形两次）同样用整数换算，不逐字形走 libm。实测 `stroke_wide_slanted` 1920×1080 0.40 → 0.29 ms，各缩放档 -25%～-32%；文本场景 1%～5%。逐位一致由 golden 与 `utest_painter` 的逐像素基准钉住。口径见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。



### 10.6 调试能力的设计依据

`aurora::debug` 门面（帧缓冲 / 真实窗口截图、控件树、性能快照、可视化调试叠层、控件拾取）的 API 契约见 [`06-app-platform/11-debug-facade.md`](specification/06-app-platform/11-debug-facade.md#11-调试门面auroradebug) §11。其设计取舍对标：

| 维度 | Flutter DevTools | React DevTools | Qt Creator / GammaRay | Aurora `aurora::debug` |
|:---|:---|:---|:---|:---|
| 布局可视化 | Layout Explorer | 组件树高亮（无盒模型） | 部件树 + 几何检查 | `DebugPaintFlags`（layout_guides / relayout_boundaries / layer_borders / repaint_highlight / overdraw） |
| 性能 | Performance / Timeline | Profiler（commit 火焰图） | 信号槽探查器 | `frame_phase_timeline`（L / P / R 三相位 + ASCII flamegraph）+ `PerfLog` |
| 因果链 | 无（靠经验） | 无 | 无 | `why_trace`（mark-needs 触发因果链，含 `propagated` 根因 / 传播区分） |
| 远程访问 | DevTools Server（WebSocket） | React DevTools 独立进程 | GammaRay 进程注入 | `InspectorServer` localhost REST（`/api/debug/*`） |
| 平台限制 | Skia / Impeller 后端 | DOM / reconciler | 原生 Qt | 真实窗口截图在 Wayland / Headless 不支持（不破解合成器隐私边界） |

### 10.7 基准读数契约与持续看护

七个基准工具统一落盘结构化结果文件（契约在 `tools/include/bench_result.h`），保留原标准输出；结果按测试环境规格、构建口径、后端与场景分桶，跨桶读数不得互相比较。采样不可信、后端不可用或场景跳过时仍落盘带原因码的结果并判数据缺失，不把跳过当绿灯。阈值登记册 `tools/check/perf_gates.json` 与入库基线仓库 `tools/check/perf_baselines.json` 是两类数据：前者记 G-1 至 G-14 的阈值且读取方不动，后者记跨提交趋势读数且只允许显式写入动作更新。

判定分两层：计数类与确定性指标继续由既有单元测试硬红守护；时间类由 `tools/check/bench_compare.py` 以同机同次双构建交错对照判定——每臂不少于九次有效重复、显式种子决定交错顺序、两臂同码对照标定噪声预算、双样本秩检验并对并行指标族做多重比较校正。入库基线只作趋势，同次对照才作回归判定，任一侧缺失即判数据缺失，不回退静态阈值。编排落在独立工作流 `.github/workflows/nightly-bench.yml`，由 `tools/check/bench_nightly.py` 在同一运行器内构建父提交与当前提交两套产物并产出报告与作业摘要；时间类超阈值只告警，不改动 `ci-matrix.yml` 全量矩阵的通过失败语义。权威口径见 `specification/08-tooling.md`（工具规格章节）。

**热路径改动的读数纪律**：只接受同机同构建（`AURORA_ENABLE_PROFILING=ON`）的实测改善，`perf_gates.json` 阈值仅在实测稳定通过后才收紧；拿不到稳定读数时把该项列为未完成交付，不以估算或单次读数代替，也不放宽既有阈值。

**原语均值与整帧分位数两套读数口径的分工**：渲染原语级改动（羽化带、渐变分段、描边平方剔除、录制态合成快照）用 `tools/bench/bench_render.cpp` 的单原语场景看**均值**与绘制分项——同码重复测量的波动区间即噪声预算，只接受稳定压过波动的改善；整帧成本（滚动滑窗、离屏缓存复用）用同一文件的 `ScrollBenchHarness` 300 帧 scroll 场景看 **p99 / jitter / full_redraw_frames** 分位数。两套读数不可互相折算，也不得以单原语均值代整帧分位数作结论；扇形、宽描边等无既有基准场景的原语须先增补场景再申报性能，否则只申报逐位一致与变异自证。

---

## 11 设计不变量

任何改动都不得破坏以下不变量（违反会导致挂起、闪烁或行为不确定）。

1. **观察边与来源成对**：每个终端运行记录与派生节点按本轮读取集合替换依赖边；取消、析构、构造失败都须成对解边。重复读取同源只保留一条边，否则图与通知关系不一致并随轮次累积。
2. **根挂载唯一**：`Window::present_root` 对同一根只 mount 一次。
3. **命中测试用局部坐标**：`Rect{Point{0,0}, bounds.size}.contains(local)`（非 `bounds.contains`）。
4. **事件冒泡协议**：`Widget::on_pointer_event` 写 `e.handled = true` 即停止冒泡；纯展示控件不拦截以放行父级点击。
5. **确定性渲染**：相同 widget 树 + 尺寸 → 相同像素输出（`HeadlessSurface` 快照可比对）。
6. **降级而非中止**：非法输入产出 `Diagnostics` 并降级到安全默认，不抛异常。
7. **单线程 UI**：widget 树 / 状态订阅 / 重绘调度只在主线程；`State::set` 仅限主线程。
8. **头文件尾置返回类型**：所有函数声明 / 定义用 `auto f(...) -> Ret`。
9. **强类型几何**：尺寸 / 颜色 / 长度使用 `Length` / `Color` / `px()` 等强类型，禁止裸整数隐式转换。
10. **`RelayoutBoundary` 语义**：`set_relayout_boundary(true)` 的控件成为显式重排边界——布局脏标记（`needs_layout_`）冒泡在边界处截断，且 `on_dirty(true)` 走局部重排而非整树重排；**布局缓存的向上失效却一路到根**（`Widget::invalidate_layout_ancestors`），因为整树重排分支只调根侧 `layout`、下探靠「缓存有效 ⇒ 子树无脏」短路，若边界标脏时把祖先缓存留旧，同一帧的整树 pass 就在中间边界处被截断，本帧重排请求随后被收尾清空（见 [`specification/03-layout-render.md`](specification/03-layout-render.md#51-缓存一致性不变量) §5.1）。**`Scroll` 不得无条件置此标志**：骨架 → 真实内容的切换逻辑位于 `Scroll` 之上的祖先（由下方 `mark_needs_layout` 驱动），若 `Scroll` 成为边界会截断该脏冒泡，使内容切换永不触发（离屏缓冲恒为骨架）。仅在确有「子树自包含、且切换由本控件自身驱动」的语义时才置位。
11. **几何权威在 `Node`**：`Widget` 不持有任何几何缓存。
12. **原生子视图不被合成**：`NativeViewHost` 管理的原生子视图（系统 WebView 等）由窗口系统直接叠加显示，**不参与** `Painter` / `RhiBackend` 的帧录制与回放；aurora 侧只下发几何 / 可见性并按需读取快照像素。命中 / 裁剪 / 重叠一律以宿主窗口系统的实际叠加为准，库内不得假设其被合成进 aurora 帧缓冲。
13. **平台 socket 头唯一落点不放宽**：`net/socket.cpp` 是 Winsock2 / BSD socket 头的仓内唯一适配 TU——其他 TU（含链路态采集腿这类新增的 OS 查询）不得包含平台 socket 头，也不得为一条查询新增线程。链路态的 Windows 腿（`GetIfTable2` / `GetIpForwardTable2`）因此住在 `socket.cpp`，Linux 腿只读伪文件与 `sysfs`；「多一条 OS 事实要读」不是放宽这条边界的理由。
14. **动画时间轴的 dt 只有单一漏斗入口**：帧步长到动画步长的折算只经 `scaled_frame_dt`（或 `Animator::scale_frame_dt`）**一次**——`Animator::tick` 折算后推进控制器并把折算值交给 `add_frame_binding`，各控件自驱路径在自己的 `tick` / `tick_gestures` 入口折算一次，下游求解器（`ScrollGlide::tick`、`SpringSimulation::value`、`AnimationController::tick`）保持纯时序、不感知倍率。两层都乘 ⇒ 倍率变平方。`Animator::current()` 为空时漏斗恒等返回（无头 / golden 的确定性基线据此不破），漏斗**只做乘法、不夹取**。缩放为 `0.0`（冻结）不得产生常驻帧：控制器不置脏、绑定不写回、`has_active()` 转假、控件侧不标脏不请求帧。
15. **循环模式不改写既有一次性语义**：`PlaybackMode::Repeat` 只改变「到达端点之后怎么办」，不改单次播放的进度方程、曲线、终值，也不新增 `completed` 触发——`on_completed` 仍只在控制器被置为 `Completed` / `Dismissed` 终态那一帧触发一次，无限循环全程不触发；`reset()` / `stop()` 把模式清回 `Once`。`reduce_motion` 优先于循环：无障碍档单帧落本次目标端点即止，不进入往复。
16. **`set_progress` 不改状态语义**：外部定位只写进度（越界夹入 `[0,1]`），**不改 `status_`、不清 `PlaybackMode`**；它与 `reset(v)`（按值改写 `status_`）是两条不同语义，不得互相代偿。外部脏位与推进脏分离：`tick()` 入口只清推进脏，外部脏活到 `Animator` 帧末 `clear_dirty()` 一并清——否则「手势在帧边界前写入、同一帧绑定阶段写回」与「空闲帧不写回」两条既有语义会同时失真。
17. **风格轴与明暗轴正交，明暗三态不可折平**：`ThemeStyle{Material, Windows, MacOs, Gnome, Kde}` 表「用哪套设计语言」，`ColorScheme{Unspecified, Light, Dark}` 表「这套语言的明暗呈现」，二者不得折成一枚枚举（否则要么丢档、要么给每档造 `*Light` / `*Dark` 两枚风格名，命名面即违规）。`Unspecified` 是**三态**而非 Dark 的别名：它只在根注入解算处取一次「明色基准列」，主题实例内仍只持一列取值。任何新增的中间解算层都不得把 `Unspecified` 提前折成具体档——折平会让三级优先链（显式样式 > `scheme` > OS 偏好）失去「本层不表态」的表达力。锚点：`itest_theme_root_injection` 的两轴三格。
18. **主题兜底三点同源 ≡ Material 基线**：`inherit_theme(ctx)` 无注入时、`resolve_theme` 找不到目标时、DFS 种子处，兜底**恒等于** `Theme::with_defaults()`（Material 明色列），**不读**风格档探测结果。平台风格只能经 `Window` 根注入或树内 `ThemeScope` 进入——兜底读探测值会让「无主题」与「探测到 KDE」两种状态给出同一观感，把「探测失效」这个事实变得不可观测。三处各有断言（`itest_theme_root_injection` 钉根注入、`utest_theme_query` 钉查询、控件侧以裸 `BuildContext` 调 `resolve_*` 的基线用例钉构建上下文），改任一兜底取值须三处同批改。
19. **确定性渲染优先于观感跟随**：风格档改的是取值表（配色 / 度量 / 字阶族名），不改字形来源——测试进程的默认链首恒为框架随仓注册的 Noto Sans 测试资产（`tests/fixtures/fonts/`，与 golden 基线生成时的字形逐字节同源），golden 与无头 CI 逐位不变；生产真机的默认链首随平台偏好族表落到系统 UI 字体（见 [`specification/03-layout-render.md`](specification/03-layout-render.md#82-fontengine) §8.2「默认字体」）。控件文本族名统一经 `inherit_font_family(ctx)` 消费该字阶族名（未表态随主题、显式覆盖、无上下文路径走布局期缓存），消费面扩大不改变本条确定性结论。因此**绝对像素或绝对宽度判据必须先钉 Material 档**（或注入同一份 TTF），不得依赖真机所装字体；同理，探测到的风格档在进程内只解算一次（`Theme::default_style()` 的静态局部量），换外壳须重启，不得为了「实时跟随外壳」把每次读取都变成 `getenv`。
20. **根主题解算不在帧路径重建 `Theme`**：`Window::resolved_root_theme()` 按**解析后的（风格档 × 明暗档）对**缓存整份 `Theme`（尺寸读数见 `CHANGELOG.md` 的 Notes 节），命中即返回引用。`prepare_context` 每帧调用它，直接 `Theme::from_style` 等于每帧两次整份构造。缓存键取**解析后**的取值而非三枚输入，故 setter 侧不需要失效钩子；显式 `set_theme` 在缓存之前短路。判据：删掉缓存键里的 `scheme` 比较必须让三格注入用例变红——否则缓存退化成只认风格档，判据空转。
21. **换档要同时关掉两条独立的复用通道，缺一半就出现「逻辑对了、屏幕没变」**：脏标记只**向上**溯达到重排边界，改主题这种「整棵子树的取值表都换」的事件必须另外显式**向下**失效（`Widget::invalidate_subtree_caches()`），否则下游读到旧档的排版 / 度量缓存；而增量脏区只覆盖「本帧画过的像素」，令牌换档改的是整窗配色与度量，故还须 `force_full_redraw()` 把整帧标脏。两半各自充分、合起来才完整：只失效不标脏，重排读新值但屏幕不重绘；只标脏不失效，重绘仍按旧缓存出图。三枚主题 setter（`set_theme` / `set_theme_style` / `set_os_color_scheme`）因此成对做这两件事，宿主层不得再补置脏（会重复标脏、掩盖漏做的那一半）。**同值重推两半都不做**：宿主 `attach_surface` 会原样再推一次当前 OS 档，短路分支让它不触发整帧重绘——没有短路，每次新建窗口都白白全窗重绘一次。锚点：`itest_theme_root_injection` 的两格（关脏追踪钉「向下失效」侧、开脏追踪钉「整帧标脏」侧，后者含同值重推不置脏的反向断言）。完整口径见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#52-默认根注入与-os-跟随) §5.2。
22. **效果命令区域级、单命令内自足、不回采**：效果原语（`color_matrix_region` / `backdrop_filter_region` / `refract_region` / `noise_region` 等）是**区域级**操作——只改写指定矩形内的已绘像素，不把效果后的像素读回来参与后续几何计算（不回采）。需要读取缓冲内容的效果（模糊 / 折射）**必须在同一条命令内以效果前快照为源**，不得读自己刚写出的像素——这既是「脏区重绘 == 整帧重绘」的前提，也是双端回放逐位一致的前提。同一命令在录制与直绘两条路径上的解释点唯一（`SoftwareRhi::submit`），参数经 `float_pool` / `color_pool` 整体编码、不做混合编码拆分；`PaintKind` / `CmdKind` 枚举只追加不改值，契约与像素语义见 [`specification/03-layout-render.md`](specification/03-layout-render.md#11-效果命令与参数契约specfeatrendermaterial-effects001) §11。像素级效果缓存不得破坏「脏区重绘 == 整帧重绘」，属后续提案的独立设计。
23. **资产身份是逻辑路径，内容哈希只做完整性与去重**：`AssetPath` 是唯一公共身份，整数索引只在内部使用；同一逻辑路径在合并视图里只能有一个具体 kind。清单与来源读出的字节必须按期望哈希校验，但哈希不承担「版本号 / 缓存键 / 权限」语义。变体解析按固定权重确定性打分，同分报 `asset-ambiguous`，不取第一个。`AssetReader` / `AssetLease` / `AssetDocument` 不进入值 LRU；租约数量与字节另有独立上限，值缓存淘汰不得释放租约。
24. **纯几何 / 数值类型不读不改全局诊断状态**：如 `Matrix2D::inverse()` 这类纯值运算不调用 `Diagnostics`、不触发 `StrictMode` 终止，退化输入以返回值（如 `std::nullopt`）表达；降级 / 跳过策略由消费副作用的调用方决定（例如 `Painter` 对奇异变换直接不绘制、命中测试直接不命中）。

---

## 12 错误处理架构

错误处理遵循「**机器可解析的错误**」约束。错误码目录（数据）由 `cmake/aurora_gen_error_codes.cmake` 在 CMake configure 阶段自动生成并维护于 [`ERROR_CATALOG.md`](ERROR_CATALOG.md)，**请勿手改**。编码层面的写法规则见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#1-错误处理) §1。

### 12.1 设计目标

每个错误同时服务于两类受众：

- **进程外**（JSON / 日志 / IDE 工具 / AI 编码助手）：只认冻结 `slug`（如 `"nav-depth-exceeded"`，改名标识符也不变）与 `code_enum`。
- **进程内**：用 `code_enum` 做类型安全分支，用 `severity` / `domain` / `kind` / `retryable` 等元数据做策略判断。

失败路径统一：可恢复失败经 `Result<T>` 沿调用链返回，不靠异常横跨业务边界。

### 12.2 类型模型

`Error`（`core/result.h`）采用紧凑布局（`sizeof(Error) <= 72`，64 位平台基线上限；新增 `static_hint_` 静态候选视图），公开字段只有 `message` / `code_enum` / `severity`：`code()` / `domain()` / `kind()` / `retryable()` 从生成表按 `code_enum` 派生（`code()` 返回冻结 slug 视图，未知 slug 保留原文）；`hint()` 优先级为 `Detail::hint` → `static_hint_` → 表内默认修复提示，移动后源对象的 `static_hint_` 清空且 `hint()` 返回空视图；`where()` 按需格式化调用点 `文件名:行号` 或显式覆写。所有表驱动元数据与默认 `hint` 由 [`errors.toml`](errors.toml) 经生成器产出，经 `make_error`（模板渲染）、`make_error_raw`（调用方给定最终 message + `ErrorOverrides{hint, where}` 具名字段）或 `make_error_static_hint`（无占位符消息 + 静态候选提示，不分配 `Detail`、不复制堆字符串）自动填充，无需手填；可选覆写收进按需分配的私有 `Detail`，常见错误不产生额外堆分配。`format_message` 按 `string_view` 线性匹配参数表，避免临时 `std::string` 分配。修复建议只有 `hint` 单一通道（调用点特化建议经 `make_error` 的 `hint` 参数、`ErrorOverrides.hint` 或 `make_error_static_hint` 覆盖，不再有 `suggestion` / `docs`）。`Diagnostic` 直接继承 `Error` 并复用其访问器与 `to_json()`，`Diagnostics` 的字符串路径与 `Error` 重载（`degraded(const Error&, DiagnosticContext = {})`）共用收尾入口。`find_error_by_slug()` 用生成期按 slug 排序的索引做 O(log N) 查表，供诊断元数据注入与 `explain_diagnostic()` 使用。

**枚举字符串契约**（`SPEC.API.STRONG-TYPES.001`，取代旧宽容线名裁决）：167 个 `enum class` 中 154 个公开枚举在定义处经 `AURORA_ENUM_STRINGIFY` / `AURORA_ENUM_STRINGIFY_FLAGS` 登记 `EnumTraits<E>`，13 个私有 / `detail` 枚举零特化；泛型 `aurora::to_string` / `from_string` 以 C++ 成员名作为唯一线格式（普通枚举 `string_view` 零分配、flags `" | "` 字符串 + JSON 成员名数组双形态），解析失败统一 `ErrorCode::GeneralInvalidEnumValue` 与静态候选 hint（零堆分配）。枚举属性写路径只经 `PropCodec<E>::validate`（`EnumPropCodec<E>` 基座 + `AURORA_PROP_ENUM_CODEC`，22 个特化）失败拒写并上报 `Diagnostics::degraded(error, {.where = key})`，不保留宽容 `from_json`；18 对公开枚举 JSON 函数已删除。`KeyCode` 成员名 `Keypad*` 与 `key_name()` 快捷键线名 `"KP_*"` 分离。`known_enums` 52 个策展键全部由 `EnumTraits` 派生并附 `known_enum_cpp_names()`；代码生成只认 schema `enum`/`enum_cpp`/`flags` 三键，非法枚举值告警省略，默认命名空间前缀 `aurora`。

`Result<T>` 成功持 `T`、失败持结构化 `Error`；`Result<void>` 特化用于只关心「是否出错」的接口（如 `flush` / `reload`），以 `bool` 标记成功态。两种 `Result` 均为 `[[nodiscard]]`。

`unwrap()` 仅在不可恢复场景下把错误转为 `ErrorException`（继承 `std::runtime_error`，`what()` 为 `Error::message`，`error()` 取回完整结构化错误；右值重载 move 出成功值并支持 move-only `T`），业务边界不应依赖它做流程控制。

### 12.3 分类维度

「去哪找」与「坏了什么」是两件事，压进一枚枚举会让调用方靠猜分工，故拆成两枚正交维度各自成表：

| 维度 | 取值 | 用途 |
|:---|:---|:---|
| `ErrorDomain` | 30 枚：`general` / `layout` / `widget` / `render` / `navigation` / `validation` / `generation` / `runtime` / `io` / `json` / `compression` / `storage` / `i18n` / `prefs` / `icon` / `platform` / `window` / `dialog` / `clipboard` / `drag` / `menu` / `notification` / `recent-documents` / `webview` / `audio` / `cli` / `net` / `http` / `ws` / `asset`（逐码声明于 [`errors.toml`](errors.toml)，全量见 [`ERROR_CATALOG.md`](ERROR_CATALOG.md)） | 子系统归属：该去哪一层排查，过滤与聚合 |
| `ErrorKind` | 12 枚按判型优先级声明（先命中者得）：`invalid` / `not-found` / `unsupported` / `unavailable` / `denied` / `conflict` / `exhausted` / `timeout` / `cancelled` / `corrupt` / `io` / `internal` | 故障性质：坏了什么，因此下一步该做什么动作；`internal` 是兜底档 |
| `ErrorSeverity` | `Info` / `Warning` / `Error` / `Fatal` | 严重度分级，决定上报与中断策略 |
| `retryable` | `bool` | 声明性标记：同一输入重跑一次是否可能换到不同结果（如异步超时）。**不**回答「这次该不该重试」——后者由调用方结合幂等性、退避预算与 `error_class_of()` 归因档决定 |

两轴互不派生：`domain` **不由 slug 前缀推导**（`not-restorable`、`recent-documents`、`system-drag-*` 都推不出正确归属），`kind` 也不由 `domain` 映射——同一域铺开在多种性质上，同一性质横跨多个域。两轴各占一个 JSON 键，故 `io` 这枚拼写在两处都出现（`domain = io` 指泛文件系统，`kind = io` 指底层原语调用失败）却不混淆：判读靠枚举类型与键名，不靠字符串。`ErrorKind` 的声明序同时是判型优先级，故新增条目按「先具体后兜底」落第一枚命中的性质，不靠后补者的临场判断。

### 12.4 生成管线

```text
codespec/errors.toml          (源：slug / domain / kind / severity / retryable / 元数据 / message 模板)
        │  cmake/aurora_gen_error_codes.cmake (CMake configure 阶段纯 CMake 脚本)
        ▼
  include/aurora/core/error_codes.gen.h   (ErrorCode 枚举 + 表)
  codespec/ERROR_CATALOG.md               (人类可读目录)
  aurora_api.json                          (error_codes 段，供 AI / 工具消费)
```

- **`slug` 冻结对外契约**：跨语言 / JSON / 日志只认 `slug`；`enum` 为 C++ 标识符可自由改名。
- **条目按 `domain` 分组排列**：`ErrorCode` 的数值就是表行下标，故排序固定了进程内取值（对外契约仍是 `slug`，不受影响）。首行恒为 `general-unknown`——`ErrorCode{}` 是 `Error` / `Diagnostic` 的默认哨兵，生成器按位置硬校验而不信任排序约定。`domain` / `kind` 缺列或取值越界同样判红且不写产物。
- **只增不删**：新增错误码追加，不重用 / 删除已发布 `slug`。
- 三处生成物读现有文件、只写各自段，可任意顺序运行。

### 12.5 传播策略

- **可恢复失败**：沿调用链返回 `Result<T>`，调用方用 `if (result)` / `result.ok()` 检查；所有返回 `Result` 的接口标注 `[[nodiscard]]`，避免吞错。
- **不可恢复错误**（断言边界）：使用 `assert` / 前置条件检查，见 `include/aurora/core/aurora_assert.h` 与 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#1-错误处理) §1。

---

## 13 AI-first 设计原则

本库从立项起就面向「AI 编码助手友好」设计。以下为架构与设计理念层的原则；**编码规则层**的条目（命名 / 错误 / 工具链等）见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md)，跨框架概念映射与核心概念审计见 [`CONCEPTS.md`](CONCEPTS.md)。

1. **Token 经济性**：API 表面保持紧凑，核心概念可枚举、可命名、可映射，使 AI 在有限上下文窗口内即可装载全部概念。
2. **概念可枚举性**：全部 UI 原语可枚举、可命名、可映射。
3. **概念映射透明性**：Aurora 概念与 React / Flutter / Qt 一一对应。
4. **声明式优于命令式**：组件以不可变声明式树表达，状态变更驱动局部刷新；禁止命令式事后改树。
5. **最小正交 API**：布局用 `Column` / `Row` / `Stack` / `Grid` / `Scroll`，装饰用 `Modifier`，状态用 `State` / `ReadOnlyState`（派生 `computed`、副作用 `effect`），互不重叠；避免「多种方式做同一件事」带来的选择困惑。
6. **线程模型**：单线程 UI；`State::set` 仅限主线程（跨线程结果须经 `au::async` 回投 `MainQueue`、由值班循环执行后再写）。在文档与示例中明确标注，避免 AI 误用多线程改树。
7. **显式数据流**：状态经 `State` / `ReadOnlyState` 显式流动，依赖图可静态推导（`StateGraph` 带 `schema: 1`），便于 AI 推断「改 X 会影响哪些 widget」。
8. **单向 / 纯函数**：状态变更单向；`computed` 为纯函数派生值，无副作用，可安全重算。
9. **扁平组合**：以 `Modifier` 包裹 + 容器组合替代深层继承嵌套。
10. **布局代数**：布局以可组合的 `Constraints` + 对齐参数表达，避免魔法数字。
11. **事件模型**：统一事件类型（`MouseEvent` / `KeyEvent` / `ScrollEvent` / `TextInputEvent` / `TextCompositionEvent` / `TouchEvent` / `SystemDropEvent`）+ 冒泡协议；事件坐标在 `e.position` 而非 `e.x` / `e.y`。
12. **状态作用域**：状态作用域显式——局部 `State` 由组件持有，应用级状态由应用持有并通过 `Environment` 注入；只读消费方拿 `ReadOnlyState`，写权限靠类型表达。`shared_ptr<State<T>>` 只是应用级所有权选择，不再是属性接线前提。

---

## 14 测试与 CI 架构

### 14.1 目标

- **可回归**：每次变更可经 `ctest` 全量复跑，失败即阻断。
- **渲染零差异（golden）**：光栅输出像素级稳定，快速路径 / SIMD 路径必须与标量黄金路径逐位一致。
- **跨平台一致**：同一测试矩阵覆盖 Linux / Windows / macOS。

### 14.2 分层

**单元测试（`tests/unit/utest_*.cpp`）**：每个公共源文件对应一个 `utest_*.cpp`（与 `examples/demos/demo_*.cpp` 同构：1 源文件 ↔ 1 测试 ↔ 1 demo）；跨控件 / 端到端集成用例放 `tests/integration/itest_*.cpp`。经 `cmake/AuroraTests.cmake` 收集（`file(GLOB CONFIGURE_DEPENDS)`），**全部用例链入单一可执行 `aurora_test_runner`**：用例用 `AURORA_TEST_CASE(<Case>)` 宏静态自注册（全名 = `<文件 stem>.<Case>`），`main()` 由 `tests/framework/test_main.cpp` 唯一提供。CTest 逐条以 `aurora_test_runner --run=<stem>` 注册（进程隔离），并由 `registry_integrity` 按用例级清单守护漏注册。

**Golden 测试（渲染像素级）**：以 `utest_offscreen` 为主，把 widget 树渲染到 `HeadlessSurface` 内存缓冲，与 golden 基准图逐像素比对。依赖相对路径，须从**仓库根**运行（`ctest` 已为其把 CWD 设为仓库根），可用 `AURORA_GOLDEN_DIR` 覆盖解析基准。逐位红线唯一属软件路径；GPU 侧为**容差 golden 双层**——`itest_wgpu_golden`（wgpu）与 `itest_gl_golden`（GL，需 GLFW + GPU_GL 配置）把同一场景 DisplayList 经离屏后端重放读回，与同一张软件基线按**场景级申报**的容差带比对（场景与帧装配单一来源 `tests/support/gpu_golden_scenes.h`；`golden::compare_gpu_tolerance`，不读全局放松旋钮、不回写基线），见 [`specification/03-layout-render.md` §8.4.2](specification/03-layout-render.md#842-golden-测试的共享设施) / §8.8。

**真实后端 E2E（`tests/e2e/etest_*.cpp`）**：在真实 OS 窗口 + 真实上屏链路上验证（`AURORA_BUILD_TESTS=ALL` 时纳入，Emscripten 下排除；CTest 侧打 `LABELS e2e` 供 `ctest -L e2e` 分层编排）。架构三层：**场景层**（`examples/demos/scenes/` header-only 场景头，与 demo 同源单一来源，禁止复制 demo UI）→ **进程内驱动内核**（`tools/include/e2e/harness.h`：建窗 / 帧推进 / 像素读回 / 事件派发，系既有真实后端测试代码的抽取与统一）→ **进程外客户端**（`tools/e2e/e2e_client.cpp` 经 `InspectorServer` REST 驱动任意 demo）。可用后端面按编译面逐环境声明（`AURORA_E2E_EXPECT`，CI 逐作业口径见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)）。**真机增强层**（OS 级输入注入，`AURORA_E2E_OS_INPUT` opt-in）必须独占执行：注入劫持的是 OS 全局输入与前台焦点，与一切并发 UI 测试互斥——独占由真机会话人工保证、不进 CI，也不为此恢复 `RUN_SERIAL`（进程隔离 + 用例边界资源虚拟化的并行模型不回退，见 §14.3）。契约、判据与逐作业期望集表见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)。

**异步等待与测试替身（`tests/framework/`）**：被测对象在别的线程或别的时钟上时，用例经四件共用设施等待，而不是各文件自写轮询圈——`async_wait.h`（条件等待与超时自报）、`net_wait.h`（宿主驱动的就绪泵：`HostDriven` / `EngineGuard` / `pump_once` / `drive_until` / `pump_idle`）、`fake_engine.h`（脚本化时钟的 `net::Engine` 替身）、`scripted_peer.h`（按脚本应答的回环监听口）。三类职责互不重叠：**时间**归替身时钟、**对端字节**归脚本化监听口、**就绪泵**归 `net_wait.h`；把故障现场（超时、取消、半关闭、分帧边界错位、超大帧、代理不可达、慢连接）做成可脚本化的输入，是网络栈「CI 内零出站」的前提。交换钩子（`net/http_hook.h` 的 `Client::use()`）是这一格设施之外的**第四把武器**，边界与前三类互不重叠：替身时钟管时间、脚本化监听口管线上字节、就绪泵管等待，钩子管「这次到底要不要触网」与「起手补哪一组静态字段」——一枚纯内存的 `Response` 替身由此不必再起一座桩。它不进 `tests/framework/`（那是共用设施，钩子是公共 API），用例只在自己文件里定义实现；短路交付不进缓存、不更新 Cookie Jar、不发进度、不跟随重定向，故不能用它冒充缓存命中或一跳重定向（判据见 [`06-app-platform/088-net-observe-3.md`](specification/06-app-platform/088-net-observe-3.md#8840-交换钩子客户端级登记链与-send-上的短路交付exchangehook--exchangerequestview--exchangeleg--exchangehookregistration) §8.8.40）。等待纪律见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#37-异步等待与测试替身口径) §3.7，形态与理由见 [`06-app-platform/088-net-core-6.md`](specification/06-app-platform/088-net-core-6.md#8817-测试替身与等待辅助脚本化时钟脚本化对端与共用泵测试替身切片) §8.8.17。

**网络可观测性与 Inspector 暴露面**：`utest_route_match` 以合成重叠表钉住注册表匹配器的两趟次序（精确项整体优先、前缀项按登记次序、整段前缀相等）；`utest_inspector_server` 以全量端点对照承担注册表等价性、405 文案整段比对与两枚 network 端点的过滤 / 展开 / 400 / 404 分流；`utest_net_observability` 在 `AURORA_ENABLE_DEBUG` 的 ON / OFF 两种构建下同名分流——ON 断言存储、总线、时间线与四出口脱敏，OFF 断言 `available:false` 的确定形态；发起侧阶段语义（复用连接首枚 `ConnectionAcquired` 偏移 0、体失败保留状态码、`hop` / `pass` 展开）由 `utest_net_http_client` 覆盖；MCP 24 枚工具与两枚网络工具往返由 `itest_mcp` 覆盖。判据不靠新增 CI 作业：`toggles` 的 DEBUG 强制开腿覆盖可用面，`core` 的 Release 腿（`AUTO`→OFF）覆盖 Release 裁切面，两种构建的用例均须全绿（Release 腿不得把「不可用」读成 SKIP 以外的空过）。契约见 [`06-app-platform/088-net-observe.md`](specification/06-app-platform/088-net-observe.md#8836-网络事件总线与进程级活动存储neteventsink--activityoptions--七枚配置与查询口) §8.8.36–§8.8.39。

**性能基准**：见 §10 与 [`06-app-platform/10-perf-observation.md`](specification/06-app-platform/10-perf-observation.md#10-性能观测) §10。

### 14.3 组织约定

- **命名**：测试文件以 `utest`（单元，`tests/unit/`）/ `itest`（集成，`tests/integration/`）/ `etest`（真实后端端到端，`tests/e2e/`）为**前缀**（非 `_test` 后缀），与源文件同名主体；每个测试 TU 包裹在 `namespace aurora::test_cases::utest_<名>`（集成用例为 `itest_<名>`，端到端用例为 `etest_<名>`）内。
- **运行**：`ctest -R <名>` 逐条拉起 `aurora_test_runner --run=<stem>`；从仓库根运行以保证相对路径解析；本地全量复跑推荐 `ctest --preset ninja-test`（`CMakePresets.json` testPresets，等价固定 `ctest -j 16`）。并行模型为「CTest 进程隔离 + 框架用例边界资源虚拟化」（tmpdir / cwd / 单例 / 剪贴板注入，见 `tests/framework/isolation.h`），不使用 `RUN_SERIAL` 串行白名单。
- **耗时观测**：`tools/check/build_baseline.py`（手动跑、非门禁）解析构建目录的 `.ninja_log` 与 ctest `LastTest.log`，输出编译边耗时分布 / top-N 慢边与测试串行耗时合计 / top-N 慢测（并行关键路径），`--json` 落基线供跨次对照。
- **新增约束**：新增公共 API / widget / 核心逻辑须配套单测并接入 CTest。

### 14.4 CI 执行层

CI 配置位于 `.github/workflows/`：

| 工作流 | 作用 |
|:---|:---|
| `ci-matrix.yml` | 可复用全量 / 快车道矩阵（`workflow_call`，输入 `mode: full\|fast`、`ref`、`skip_macos`），由 `ci-full.yml` / `ci-fast.yml` / `ci-weekly.yml` 调用；`legs` 准备作业校验 `mode` 并输出静态枚举的腿清单 JSON 与 `artifact_suffix`（按 `ref` 归一的分支后缀，避免同一周遍 run 内多分支的工件与 tidy 结果缓存重名），full 模式 = 20 组功能 job + legs + 1 个收尾 housekeeping 作业；所有 `cmake --build` 带 `--parallel` 取满 runner 核数（`lint` 目标内部按 `--jobs` 并行，口径相同）。full 模式（PR / master 推送 / 周遍 / 手动统一调用，不再按 `event_name` 跳过重腿）包含：**core**（linux/gcc + linux/clang + windows/msvc + windows-msvc-debug + windows/mingw + windows/llvm（clang-cl），Release 与 Debug 覆盖 `AUTO` 三态的两个分支——Debug 覆盖 linux/gcc、windows-msvc-debug 与 windows/llvm；windows/msvc 两腿走默认 VS 多配置生成器、不接 sccache，Release 与 Debug 拆成两个并行矩阵项（此前串行两遍在慢 runner 上实测 Release 39.7 + Debug 14.8 min，把关键路径钉在 ~57 min）；linux-gcc-release 每次 push 构建全量 `demos`（每周 schedule 亦为全量兜底腿），windows-llvm 与 macos (clang, unified) 作业的 unified 构建阶段只构建 `demos-smoke` 选集（十枚代表，见 [`BUILD_OPTIONS.md` §2.1](BUILD_OPTIONS.md#21-demo-构建方式)）；linux-gcc-release 另承载 format-check 与 AUTO 极性 configure-only 断言两道平台无关门禁（原独立 job `fmt` 与 toggles 的 `debug-auto-polarity` 腿）。macOS 侧按阶段拆为 5 组功能 job：`macos`（unified 构建阶段把原 core 默认装配、backends 真实后端/探针与 TLS provider 两遍合并为一次配置/构建/全量 ctest/探针：AppKit + GLFW + WGPU、DEBUG、能力全开、VERIFY_TOOLS 与 SecureTransport + Homebrew OpenSSL provider 共存）、`macos-asan`、`macos-coverage`、`macos-tsan` 与 `macos-lint`（矩阵两遍 `debug-off` / `debug-on`），各作业在 full 模式并行、独立超时与重跑（周遍与手动入口同样覆盖；并发位不足时由 CI Retry 白名单重试失败腿）；**backends**（X11/Wayland/GLFW、D3D11/GLFW 各编译一次**toggles**（ubuntu/gcc 单 job 内顺序执行的四个开关极性阶段，共享一次 checkout、网络能力串与 ccache 目录，各阶段独立 continue-on-error、末尾汇总：图像编解码+Inspector+WebView+音频+SQLite 全开 / PROFILING+TRACING+DEBUG 强制开 / TLS provider 反极性（内置 mbedTLS 为全作业公共前缀，`tls-openssl-shared` 阶段改动态 OpenSSL）/ 加速旋钮组合（unity + 测试 -O1）。DEBUG 的 AUTO 解析 configure-only 断言已并入 core(linux-gcc-release) 末步；显式 `OFF` 的全量构建腿早已删除——它与 core 的 Release 腿编译边逐条相同，全量 ctest 只是把 core 跑第二遍）；**toggles-windows**（Windows 侧 unity ON/OFF 对照矩阵：MinGW 与 MSVC 两腿各自显式 `-DAURORA_UNITY_BUILD=ON` 与 `=OFF` 两遍配置 + 构建 + 全量 ctest，逐遍独立 continue-on-error、末尾汇总；Windows 侧匿名命名空间 ODR / Win32 宏泄漏修复与默认 ON 口径在此得到真实编译与运行验证）；**asan**（ASan+UBSan 全量 ctest，`-LE e2e` 排除真实后端 E2E）；**asan-graphics**（ASan+UBSan 且编入 X11+GLFW 两个真实后端，xvfb 下**只跑** `-L e2e`，把 X11Surface 的建窗/上屏/输入回投与 GlfwSurface 的 GLX 上下文第一次送进插桩面；`ASAN_OPTIONS=detect_leaks=0` 仅限本作业——GLX/llvmpipe 与 Xlib 未被插桩，其退出期分配属噪声，泄漏检测仍由纯 Headless 的 asan 承担）；**tsan**（全局编译标志注入 `-fsanitize=thread`，只跑四个网络用例的竞态定点红线，判定看落盘报告正文与 ctest 退出码的组合；full 模式无条件运行，fast 模式不设 TSan 腿；不装配网络能力公共前缀，理由见下文）；**coverage**（`coverage` 聚合目标：ctest + gcov 摘要，CSV/HTML 入 artifact，`-LE e2e` 同上）；**wasm**（emcmake + `AURORA_BACKEND_WASM=ON`，构建库与测试 runner 并全量 ctest，能力缺失用例走 SKIP 路径；单 job 两遍——默认单线程 + `-pthread` 真并行（`AURORA_ENABLE_WASM_PTHREADS=ON`），共享 emsdk 安装，一并编出 Inspector Server——浏览器口径没有 TLS provider 安装根，故不给 provider）；**tls-providers**（`AURORA_NET_TLS_PROVIDERS` 与 `AURORA_ENABLE_NET_TLS_SYSTEM` 的构建面：Windows 动态 OpenSSL（作业自建 vcpkg 安装根）与系统栈 Schannel 共存；Windows 腿 `AURORA_BUILD_TESTS=OFF`（动态库不落测试可执行旁）；macOS 的 SecureTransport 系统栈 + Homebrew OpenSSL provider（keg-only 根）共生判定已并入 `macos` 作业 unified 构建阶段的一次配置与全量 ctest；Linux 的双引擎共存（内置源码 mbedTLS + `shared:/usr` provider）不单列腿——与 toggles 的 TLS 反极性阶段同一份 cache 值，由该阶段的全量 ctest 承担，单列只会把同一个库重编一遍）；**install-consumer**（`cmake --install` + `find_package(Aurora)` 最小消费端冒烟，GUIDELINE §1 配方；单 job 顺序两阶段：默认配置与 Release 下强制 `AURORA_ENABLE_DEBUG=ON` 的「非默认宏一致性」，共享 checkout/网络能力串/ccache 目录、各阶段独立判定）；**lint**（clang-tidy 门禁，主遍把 DEBUG 钉 ON 并追加 OpenSSL provider，按 TU 分片 6 片 = 6 个作业，去重后 0 finding 才过；编译库显式打开除 Windows / macOS 特有宏外的全部后端与能力开关，含 `AURORA_BACKEND_GPU_WGPU` 与 GLFW GPU 通道，其 wgpu 的 configure 期工具链探测由作业的 `libclang1-22` 安装与 `Ensure Rust toolchain` 步骤满足，`lint` 目标不 `DEPENDS` `wgpu_native_build` 故不触发真正的 cargo 编译）；**lint-polarity** / **lint-aux**（辅助定向遍：DEBUG=OFF 与 wasm 两份编译库各按宏 token 用 `git grep` 定向选集，共 2 个单 job、不分片、只补极性差集；`schedule` 事件改跑全量 `lint` 兜底 token 漏选；wasm 仍只 configure 不构建，跑 `--emscripten` 口径。分支推送增量 lint 改由快车道 `fast-tidy` 单独承担：单 job 顺序跑 native(DEBUG OFF/ON) 与 wasm 三套编译库上「本次改动本身即 TU」的那批，`--changed-only` 不展开 include 闭包，`.tidy-cache-*` 带分支后缀隔离；闭包级与间接宏覆盖仍由 full 全量 tidy 兜底）；**lint-windows**（平台子作业：用 `git grep` 按平台 token 现场选集**只扫平台相关 TU**，另在每周定时跑一遍全量；macOS 的 clang-tidy 两遍为 `macos-lint` 矩阵作业的 `debug-off` / `debug-on` 两腿（`AURORA_ENABLE_DEBUG=OFF` / `ON`，`build-lint` / `build-lint-dbg`），与 Windows 同形态按平台 token 定向选集只扫 macOS 平台相关 TU、每周定时跑全量兜底共享代码里的 `__APPLE__` / 平台宏分支；只构建 `lint-prereq` 生成头、不编业务 TU，故显式关 PCH `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON` 并显式关 ccache；能力串并补齐 GLFW 与其 GPU 特性、wgpu 宿主、Profiling + Tracing、内置 mbedTLS）；排版门禁（`format-check` 全量校验）已并入 core(linux-gcc-release) 的 Configure 后一步，不再单列 job。full 模式 11 个 lint 覆盖面与排版门禁均为**必过**位（分支推送由 `fast-tidy` 增量单 job 必过兜底），各自清单逐片入 artifact（周遍多分支调用时工件名追加分支后缀）；静态检查为什么按 TU 分片、分片改了判据没有，见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy) §4.5。core、backends 与 `macos` 作业的 Test 步骤按实际编译的后端面逐作业声明 E2E 期望集（`AURORA_E2E_EXPECT`；asan / coverage 以 `-LE e2e` 排除、asan-graphics 反向只跑 `-L e2e`，wasm 在 CMake 层即无 E2E 面），逐作业期望集表与边界结论见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2「CI 作业口径」 |
| `ci-full.yml` | 全量入口（工作流 `name: CI Full`，跨文件契约：`ci-retry.yml` 按此名监听，改名即静默失效）。触发：`pull_request`（**不设 branches 过滤**，任意目标分支的 PR 都跑全量）、`push` 仅 `master`、`workflow_dispatch`（任意 ref）。调用方 job 名固定 `full`（检查名形如 `full / <job>`，是分支保护必需项；改名等同破坏保护），显式 `permissions: contents: read` + `actions: write`（供子工作流 `housekeeping` 清理缓存）。并发组：PR `full-pr-<PR号>`（`cancel-in-progress: true`）、master `full-master`（false）、手动 `full-manual-<ref>`（false）。调用 `ci-matrix.yml` 的 `mode: full` |
| `ci-fast.yml` | 快车道入口：`push`（`branches-ignore: [master]`）与非 master 的 `workflow_dispatch`（master 上 dispatch 为空操作）；并发组 `fast-<ref>`（`cancel-in-progress: true`）。调用方 job 名固定 `fast`（`permissions: contents: read` + `actions: write`），调 `ci-matrix.yml` 的 `mode: fast`。前置 `mac-dedup` 作业用 `gh api` 查同一 SHA 是否已有 open PR（`pull-requests: read`，API 失败 fail-open 放行），命中则通过 `skip_macos` 跳过 `fast-macos`，避免与 PR full 的 macOS 作业双排队。fast = 6 腿（`fast-linux-gcc`、`fast-linux-backends`、`fast-windows-mingw`、`fast-windows-clang-cl`、`fast-macos`、`fast-tidy`）+ legs + housekeeping，每腿镜像对应全量腿的 configure 旗标、缓存 key 家族与 `max-size` 以复用暖缓存；前 5 腿跑全量 ctest（demos 改 smoke），`fast-tidy` 跑三套编译库的 `--changed-only` 增量 lint（公共头改动记 `idle` 留痕，由 full 全量 tidy 兜底）；不覆盖的 MSVC VS 两腿、`windows-d3d11-glfw` 真后端腿、wasm 两遍、sanitizers、coverage、install-consumer、toggles、tls-providers 与全量 lint 由 full 车道兜底（`fast-windows-d3d11` 与 `fast-wasm` 因热缓存实测 35.6 / 11.1 min 且缓存命中低，已从快车道裁出） |
| `ci-weekly.yml` | 周遍全量：`schedule` cron `0 18 * * 5` UTC（北京时间周六 02:00；schedule 只从默认分支的工作流文件触发，故本文件落在 master）与 `workflow_dispatch`（输入 `max_dev_branches` 默认 5）；并发组 `weekly`（`cancel-in-progress: false`）。`prepare` 作业用 `git ls-remote --heads origin 'refs/heads/dev-*'` 判空后 `git fetch --depth=1` 再 `git for-each-ref --sort=-committerdate` 枚举分支（不直接用远端 `ls-remote --sort`），取 master 恒在首位 + 最近 ≤5 个 `dev-*` 分支输出 JSON 矩阵；`weekly` 矩阵作业 `name: weekly (${{ matrix.branch }})`、`max-parallel: 1`、`fail-fast: false`，显式 `actions: write`，逐项调 `ci-matrix.yml` 的 `mode: full` 并传 `ref`（工件与 tidy 缓存带分支后缀隔离）；`report` 作业（`always() && !cancelled()`）按 `weekly (<branch>) / <leg>` 分组失败 job，对 `failure` / `timed_out` 的分支创建 / 更新 / 重开带 `weekly-ci` 标签的 issue（标题 `[weekly-ci] <branch> 全量矩阵失败`，含失败 job、首失败步骤与 run 链接），转绿自动关闭并评论，分支已删除也关闭，`cancelled` 不通报；需 `issues: write`、`actions: read` |
| `ci-retry.yml` | 自动重试看门狗：`workflow_run`（`workflows: ["CI Full"]`，`types: [completed]`）按工作流名监听 full 失败；**无 checkout、不执行任何 PR 代码**，只经 GitHub REST 读 run/job 元数据并在满足条件时调 `POST .../rerun-failed-jobs` 一次：`conclusion == failure` 且 `run_attempt == 1` 且全部失败 job 剥去 `full / ` 前缀后均落在 flaky 白名单（macOS 作业组六腿（`macos (clang, unified)` / `macos (clang, asan)` / `macos (clang, coverage)` / `macos (clang, tsan)` / `macos (clang-tidy, debug-off)` / `macos (clang-tidy, debug-on)`）与含网络安装步的 core / backends / toggles / tls-providers / asan / asan-graphics / coverage / wasm / clang-tidy 腿；Linux `tsan`、`install + find_package`、`housekeeping`、`legs` 不在白名单）。失败列表为空或含白名单外腿（含未知前缀 / 新腿）→ 不重跑、直接红；`run_attempt != 1` 防止循环；权限 `actions: write` + `contents: read` |
| `fuzz.yml` | 覆盖引导模糊测试短跑（独立工作流，按周 / 手动 / fuzz 资产变更 PR 触发；Clang 独立构建目录，不进 CTest，不改 `ci-matrix.yml` 的全量矩阵与四类出口） |
| `nightly-bench.yml` | 运行时持续基准（独立工作流，仅手动触发；同一运行器构建父提交与当前提交两套产物，先同码标定噪声预算再交错采样，机器可读报告与作业摘要入 artifact）。纯观测作业：时间类超阈值只告警，不注册 CTest、不进现役一票否决声明清单、不改 `ci-matrix.yml` 全量矩阵与四类出口 |
| `release.yml` | 发布流程（构建产物 / 版本标签） |

**三车道与公共契约**：`ci-full.yml` 承担合并门禁（PR 任意目标分支、push master、手动），`ci-fast.yml` 承担非 master 分支推送的分钟级早信号（6 腿 + 轻量 housekeeping，并发取消旧运行），`ci-weekly.yml` 在周末错峰对 master 与最近 `dev-*` 分支串行补跑 full（提前暴露长期分支与 master 的组合漂移）；三车道共用 `ci-matrix.yml` 这一份矩阵定义。检查名带调用方 job 前缀（`full / <job>`、`fast / <job>`、`weekly (<branch>) / <job>`），分支保护必需项登记 `full / …` 全量；旧的 push/PR 同 SHA 单次 `gate` 查重已删除（不再有 full 双跑，open PR 分支 push 与 full 并行仅 `fast-macos` 查重跳过）。跨文件契约：`ci-full.yml` 的 `name: CI Full` 必须与 `ci-retry.yml` 的 `workflow_run.workflows` 字面一致；调用方 job 名 `full` / `fast` / `weekly` 固定不改；重试白名单里的 job 名须与 `ci-matrix.yml` 中的显示名逐字同步。缓存共享：fast 镜像腿复用对应 full 腿的 ccache / sccache key 家族（不另开桶），分支推送预热的缓存被 PR full 直接命中；`housekeeping` 在 full 与 fast 两种模式都执行 timing 汇总与 `--keep 2` 清理。

矩阵按「每个 feature 宏分支至少被一个 job 编译一次」设计；选项语义见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md)。CI 只负责「拉起构建 + 跑 CTest」，不承载测试设计。

- **动画域不变量的单测没有 1:1 载体可对齐**：`include/aurora/widget/scroll_viewport.h` 不是 widget 单元头（widget spec 第 4 篇不收录它），其单测 `utest_scroll_viewport` 没有属性键 / 序列化 schema 可对账，故不进 [`CODING_STANDARDS.md` §3.1](CODING_STANDARDS.md#31-注册式测试-runner)「源—示例—测试 1:1」映射，也不受 §3.2 `TEST-R3`（一个单元头至多被一个 `tests/unit/` 测试声明）约束。该反向不变量由本条文本守住，与 `check_test_registry` 的孤儿 / 重名校验并列；新增此类「非单元头单测」时按同一条目登记，不要为凑齐 1:1 而给它造一个 demo。
- **`tools/include/known_enums.h` 的入表判据**（该表注释就地写明，此处留存口径；52 个策展键与 `known_enum_cpp_names()` 现全部由 `EnumTraits<E>::entries()` / `cpp_qualifier()` 派生，禁止手抄成员表）：只在「工具链需要能填这个值」时入表——widget 属性键 / MCP 入参 / LSP 补全的取值域。仅经 getter 读出、既不作为任何属性类型也不作为工具入参出现的公共枚举（`AnimationStatus`、`PlaybackMode` 同族）不入表：入表会把「读出来的状态」提示成「填进去的值」，而后者编译不过。`itest_known_enums.cpp` 只对账「表里的枚举 ↔ 属性类型」，不检查公共枚举覆盖率，故新增枚举无须全量入表。

**网络能力面（Inspector 服务器 + TLS provider）是流水线的公共前缀**，不是某一个作业的职责：由 `.github/actions/setup-net-capability-flags` 复合动作按 runner OS 装配开关串——Linux 侧开内置源码 mbedTLS（`AURORA_ENABLE_NET_TLS_MBEDTLS=ON`，源码在 `third_party/mbedtls`、随 checkout 就位、断网可构建，不再需要外部安装根或 `/opt` 引导；需要 OpenSSL 的一侧直接在 `AURORA_NET_TLS_PROVIDERS` 追加 `shared:/usr`），Windows / macOS 走系统栈缺省装配（Schannel / SecureTransport，不给 provider 即已开启），Emscripten 只取 Inspector。core / backends / macos / toggles / toggles-windows / tls-providers / asan / coverage / install-consumer / wasm 引用同一份串。例外是独立的 `tsan` 定点作业与 `macos-tsan` 作业：只跑四个纯网络竞态用例，实证基线是在不含该前缀的配置下取得的，装配它会同步扩大插桩面与第三方未插桩库的噪声来源，削弱判据的信噪比。集中一处的原因是这两枚开关控制的是**运行面**而非编译面：`utest_inspector_server` 在 `AURORA_BUILD_INSPECTOR_SERVER` 关闭时整文件降级 SKIP，`utest_net_tls` 在无 provider 时大半 SKIP，任一作业漏开即少一处别人补不上的覆盖。

**编译缓存与执行口径**：

- 全部 Test 步骤并行执行（`ctest -j "$(nproc)"`；coverage 聚合目标内的 ctest 除外——gcda 并发写在非加锁平台有损坏风险）。
- 编译缓存接入 `hendrikmuhs/ccache-action`（key 按 job / 矩阵名分桶）：core（Linux / windows-mingw / windows-llvm）、backends（Linux / Windows）、macos（`macos-unified` 家族，4G）、macos-asan / macos-coverage / macos-tsan（各自独立 key，1.5G）、toggles（单 job 一个 key 家族，4G）、toggles-windows（MinGW 腿 `toggles-windows-mingw`，2G）、asan / asan-graphics、tsan、coverage、install-consumer（单 job 一个 key 家族，4G）、wasm；缓存口径（SLOPPINESS / BASEDIR / NOHASHDIR / 压缩）由 `cmake/AuroraCcache.cmake` 的编译器启动器统一注入，与本地构建共享同一语义，避免「本地命中、CI 全 miss」。插桩腿（asan / asan-graphics / tsan / coverage 及 macOS 的 asan / coverage / tsan 三腿）另经 `-DAURORA_CCACHE_MAX_SIZE=1.5G` 按腿封顶（不能走 `AURORA_CCACHE_ARGS` 传 `--max-size`：它是 ccache 特殊选项，会让每条编译边不产出目标文件，见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md#43-aurora_enable_ccache) §4.3）：这些腿的插桩对象复用率最低，却曾以单份 6.70 GB 吃穿仓库 10 GB 配额，把 macOS 腿的缓存挤出 LRU，使最长腿每跑必冷。三方库 TU 无需单独缓存——`AuroraCcache` 在 `add_subdirectory(third_party)` 之前就设了目录作用域启动器，zlib / HarfBuzz / FreeType 等编译边逐条带 `${LAUNCHER}`。sccache 侧的能力边界在本机取证（16 核、MSVC 14.52、`Ninja Multi-Config`、`aurora` 目标 656 条边）：PCH 关闭时首次 644 条请求全执行、同目录 `--clean-first` 重编 0.4 min、644/644 命中；PCH 开启时 `/Yc` / `/Fp` 边被 sccache 拒（本机最小复现 `Non-cacheable reasons: /Fp 2, /Yc 1`），可缓存面退回不带 PCH 的三方边。两条 MSVC 腿因此保留 PCH，只吃三方边命中。
- MSVC 腿（core 的 `windows-msvc` 与 backends 的 `windows-d3d11-glfw`）的缓存走 sccache，不走 ccache：ccache 不支持 `cl` 的 `/Yu + /FI + /Fp` PCH 组合（`AuroraCcache` 在 MSVC 下整体禁用），而两条腿此前用 VS 生成器，`<LANG>_COMPILER_LAUNCHER` 在 VS 生成器下被静默忽略，等于每次 push 重编全部三方边（394 条）。MSVC 的两条腿最终结论不同，都留了实测账：`backends (windows-d3d11-glfw)` 保留 `Ninja Multi-Config` + `cl` + `ilammy/msvc-dev-cmd` + `mozilla-actions/sccache-action`（多配置语义不变，缓存挂上 sccache，PCH 保留），整腿 43.3 → 27.3 min，收益成立；`core (windows-msvc)` **回退到 VS 生成器**——同口径接 sccache 后 Release 建 26.2 → 32.7 min，因为 PCH 打开时 1470 条 `/Yc`、`/Yu` 边被 sccache 判不可缓存却仍要逐条付包装与判定成本，可缓存的只剩 316 条三方边（158 命中，省 2–3 min）；关 PCH 换全腿命中更糟（冷建 48 min 以上，run 49009676147）。该腿回退后 38.6 min、整轮 45.0 min（run 49031737838，基线 78.1）。调试信息格式 `/Z7`（`CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded` 配 `CMAKE_POLICY_DEFAULT_CMP0141=NEW`）是这条试错线上验证过的一环：它消掉了 sccache 包装下 `/Zi` 的 C1041，但没能改变「PCH 边不可缓存」这个更大的约束，随回退一并撤下。`windows-llvm` 相反：clang-cl 关 PCH 的冷建代价只有 +2.1 min（22.8 → 24.9），可缓存面从 17% 升到 100%，实测下一轮 Build 步 42 s、894 命中 / 0 miss。
- macOS 腿的 ccache 另有两个按轮取证的坑：① `hendrikmuhs/ccache-action` 的 `max-size` 默认 500M 会写进 runner 的 `ccache.conf`，盖过 `AuroraCcache` 经 env 注入的 `CCACHE_MAXSIZE`——macOS 腿约 1.2 GB 的对象被压在 0.5 GB 上反复清理（`1.3 / 0.5 GB`、命中 35%）；workflow 现给每处 Setup ccache 显式 `max-size`（普通腿 2G、插桩腿 1.5G）。② 容量放开后命中率仍恒定在 36%，且 413 次命中与 394 条不带 PCH 的三方编译边同量级、720 次 miss 全是带 PCH 的库 / 测试边：Clang PCH 内嵌时间戳，消费边哈希每轮变化。`cmake/AuroraPCH.cmake` 据此对 Clang/AppleClang 且 PCH 开启的构建统一注入 `-Xclang -fno-pch-timestamp`（cc1 选项须经 `-Xclang` 转发，直接传驱动在 linux-clang / wasm 腿报 unknown argument；PCH 生成边 `aurora` / `aurora_consumer_pch` 与全部 `REUSE_FROM` 消费边都带），依据 ccache 手册「Precompiled headers」对 Clang 的要求；GCC 已整体关 PCH，不受影响。③ **代际治理**：ccache-action 每轮以带时间戳的新 key 存一份缓存，旧代不自动回收；仓库 10 GB 配额被多代占满后（实测 235 个条目约 9.4 GiB），LRU 会先淘汰体积最小的 macOS 腿（原多作业时两腿仅 128–151 MB；现统一为 `macos-unified` 家族并给 4G 上限，拆出的插桩三腿各自独立 1.5G 家族）。`ci-matrix.yml` 尾部的 `housekeeping` 作业在全部 ccache 腿跑完后调用 `tools/ci/prune_actions_caches.py --keep 2 --apply`，只保留每个 `ccache-*` 家族最新 2 代（full 与 fast 均执行），删掉更早的条目；不带 ISO 时间戳后缀的 `cargo-*` / `sccache/*` 不动。该作业 `continue-on-error`，清理失败不影响流水线结论。
- windows 侧 Test 步骤显式 `shell: bash` 并设 `PYTHONUTF8=1`（默认 pwsh 无 `nproc`；cp1252 控制台无法编码 CJK 诊断输出）。
- **编译耗时观测**：full 的 `core`、`backends` 与 `macos` 作业（上传 `build-timing-macos-unified`）以及 fast 的 6 条镜像腿（`build-timing-fast-*`）在 Build/Test 之后调用 `tools/check/build_baseline.py`（解析 `.ninja_log` 与 `LastTest.log`，总计 `ccache --show-stats --verbose` 的命中率与缓存占用，纯观测、恒退出 0、不进门禁），把 `.ninja_log` / `LastTest.log` / `build-baseline.json` 作为 artifact 上传（`include-hidden-files: true`——该参数缺省时 `upload-artifact` 不收 `.ninja_log`，此前工件里只有 JSON 与 ctest 日志），并把摘要写入 step summary。JSON 的 `wall` 段取 `.ninja_log` 首边起点到末边终点的跨度（新建构建目录下与秒表实测一致），`ccache` 段给出 hit / miss / 命中率 / `缓存大小 ÷ 上限` / PCH 拒绝计数——把「缓存未命中」与「编译变慢」分开，避免把冷构建误读成回归。
- **耗时汇总**：收尾 `housekeeping` 作业的 timing report 步骤下载全部 `build-timing-*` 工件，由 `tools/check/ci_time_report.py` 汇总成「腿 / 墙钟 / 编译边总秒 / p95 / 缓存命中率」一张表写入该次运行的 summary，并给出矩阵 p50 / p90。**预算口径（观测不红）**：单腿 ≤ 35 min、矩阵 p50 ≤ 40 min；超预算只体现在表里，不设硬门禁——同一腿在两次 push 间实测 24.4 ↔ 48.0 min，硬阈值会长期假红。

### 14.5 本地验证的目标平台与真机探针

⚠️ `ctest --preset ninja-test` **只覆盖 Windows Release 一个目标平台**。改动一旦触及公共头，必须补跑其余两个目标平台（wasm、Linux X11 / Wayland），否则 MinGW / clang / gcc 之间的严格度差异会一直拖到 CI 才暴露；推送后由 CI 的功能 job 全矩阵兜底（§14.4）。

| 目标平台 | 入口 | 出口判据 |
|:---|:---|:---|
| Windows Release 全量 | `ctest --preset ninja-test`（逐条复跑用 `ctest -R <stem>`） | 全绿，含全部静态门禁 |
| wasm 配置（Emscripten） | wasm 配置下全量 ctest | 该配置全绿 |
| Linux X11 / Wayland 配置 | 对应后端配置下全量 ctest | 该配置全绿 |
| 推送后 CI 全矩阵 | `.github/workflows/`（§14.4） | 非 master 分支推送的 `CI Fast` 6 腿与 housekeeping 全绿（lint 收窄为 `fast-tidy` 增量单 job），PR / master 推送与周遍走 `CI Full` / `CI Weekly` 全量矩阵全绿 |

**真机验收探针不进 CTest**（`AURORA_BUILD_VERIFY_TOOLS` 默认 OFF、`EXCLUDE_FROM_ALL`，聚合目标 `aurora_verify`）：`--target aurora_verify_win32_dpi` 在 100% DPI 环境下判据恒真并记 SKIP，其自动段注入 `WM_DPICHANGED` 造变化故任何 DPI 环境均可跑，人工段做真跨屏拖动、未做记 PENDING MANUAL；`--target aurora_verify_glfw_dpi` 同构，Wayland 验证需 Linux 合成器环境。契约与判据见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2。

**供应链审计不进全量 CI 矩阵**：`.github/workflows/sca.yml` 独立按周 / 手动触发，并在依赖清单或相关脚本变更时随 PR 触发，跑两枚静态门禁、生成 CycloneDX 物料清单与上游版本滞后报告。它**不修改 `ci-matrix.yml`**，不改全量四类出口；上游报告是人工复核输入而非自动漏洞裁决（OSV 对 vendored C++ 无包版本映射）。新增扫描面须沿用「独立工作流 + 本地门禁」这条编排约束，不得反向削弱全量矩阵。版本真值源见 `codespec/third_party_versions.json`。

**模糊测试目标不进 CTest**：`AURORA_BUILD_FUZZ` 默认 OFF、目标全部 `EXCLUDE_FROM_ALL`，由 `.github/workflows/fuzz.yml` 在独立 Clang 构建目录里构建并直跑二进制；不注册 CTest 用例，故不改 `declared_gates.txt` 与 `AuroraTests.cmake`。每周定时、手动与 fuzz 资产变更的 PR 触发，沿用上一条「独立工作流 + 本地判定」的编排约束，不改全量四类出口。有效性自证目标故意含缺陷，必须转红才算消毒链路接上；判据见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2。

### 14.6 按改动类型的门禁矩阵

`ctest --preset ninja-test` 已含全部 `check_*`；`check_gen_api_merge` / `check_api_schema_sync` 须先构建生成器。门禁脚本实现见 `tools/check/`，注册见 `cmake/AuroraTests.cmake`。下表是完整矩阵，仓库根目录 `AGENTS.md` §3.1 只保留高频四类并指向本表。

> ⚠️ **门禁与用例全部挂在 `AURORA_BUILD_TESTS` 之下**：`enable_testing()` 与 `include(AuroraTestGates)` 都在该枚举非 `OFF` 时执行。该开关是产物类开关、**默认 `OFF`**（对下游消费无意义，见 [`BUILD_OPTIONS.md` §1.3](BUILD_OPTIONS.md#13-默认值的三个来源显式优先与全量开关日志)），因此**任何要跑门禁的构建目录都必须显式带 `-DAURORA_BUILD_TESTS=UNIT` 或 `=ALL`**——本仓的 `CMakePresets.json` 各预设与 CI 各流水线已显式置 `ALL`。开关为 `OFF` 时 configure 期会打一条 WARNING 明示「门禁与用例未注册、`ctest` 将空跑（空跑不是通过）」，避免把「没有用例」读成「全部通过」。

| 改了什么 | 必跑门禁（CTest 名 / 目标） | 回写落点 |
|:---|:---|:---|
| 公共 API：签名、类 / 类型、信号、属性键、枚举 | `check_api_schema_sync`（先 `--target aurora_api_json`）、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`lint`、`format-check` | `specification/NN-*.md`（按模块域）+ [`CODING_STANDARDS.md` §6](CODING_STANDARDS.md#6-ai-友好性) + 必要时 `CONCEPTS.md` |
| 控件属性面（`XxxProps` 的字段、权威表行、读写件、控件接线） | `check_props_table_coverage`（三方计数 / 回落与必填二选一 / 读面每行恰一件 / 写件转调对号 / 表外名字）、`check_widget_bind_pattern`（属性基类须为末位公有基类 + 非转调构造尾部恰一次 `bind(*this)`）、`check_no_optional_in_public_signature`（公共签名裸 T / 裸句柄，`std::optional` 与 `PropRow` 不外泄）；三枚共用 `tools/check/props_scan.py` 的解析件，`check_naming_conventions` 另带属性公共面白名单一腿（链上类的 public 区不得出现机制件 `assign` / `rebind` / `resolve` / `stated` / `get` / `read` / `present` / `bind` / `props_*`，也不得经 `using 基类::机制件;` 再暴露；只许 `clear` 与 `rows`） | [`specification/04-widget.md` §2.5](specification/04-widget.md#25-双模-api-与-props-约定) / §4.1 |
| 主题令牌登记表（五组 `AURORA_TOKENS` / `token_name` / `theme_token_groups`）与令牌显示串 | `check_theme_token_registry`（T1 表 ↔ 字段集合相等、T2 短名前缀规则、T3 发射 `value_type` 与字段实型对号、T4 反向覆盖：登记了 `AURORA_TOKENS` 却没进 `theme_token_groups()` 亦红、T5 登记序 == 声明序）、`check_no_theme_display_literals`（源码手抄 `"theme.` 归零，裸串 / 转义串 / raw-string 三种拼法各自清点（带定界符的 raw-string 与裸 raw-string 同档）；豁免四类为登记表自身短名、`theme_token_groups()` 前缀串、就地 `THEME-LITERAL:` 标记行、名案文件）；两枚的发射面另由 `--target aurora_api_json` 的顶层 `theme_tokens` 块与逐行回落点派生 | [`specification/07-environment-modifier.md` §5.1](specification/07-environment-modifier.md#51-主题值对象与角色集) + [`specification/08-tooling.md` §10.3](specification/08-tooling.md#103-specfeattoolingapi-schema001-机器可读-api-schema) + [`CODING_STANDARDS.md` §11.5](CODING_STANDARDS.md#115-specapisensible-defaults001-合理默认值声明处可见) |
| 控件层色字面量与主题消费面（`include/aurora/widget` / `src/aurora/widget` / CSD 预设表） | `check_no_theme_color_literals`（L1 未登记构造式、L2 登记次数漂移、L3 缺文件或缺理由、L4 重复登记、L5 `shaded(` 残留、C1 未消费组与 `theme_tokens.consumed` 及 `07` §5.1 等集、E1 豁免登记表与 schema `theme_tokens.exemptions.files` 等集） | [`specification/07-environment-modifier.md` §5.1](specification/07-environment-modifier.md#51-主题值对象与角色集) + [`specification/04-widget.md` §4.2](specification/04-widget.md#42-状态反馈与禁用态) |
| 色角色对比度归档与预设豁免（`include/aurora/theming/detail/contrast_audit.h` 三张表、`core/color.h` 的亮度与比值实现、`Theme::from_style` / `Theme::with_accessibility` 各档取值） | `check_theme_contrast`（比值取自构建产物 `gen_contrast_tools`，门禁自身不写 WCAG：C0 产物缺失 / 非 JSON、C1 表声明枚数 ↔ 头内实际行数 ↔ 产物读数三方对号、C2 列面穷举 `enum class ThemeStyle` × 明暗 × 对比度两档、C3 色角色令牌表的 38 枚枚枚被工具读出且枚枚被审（期望集取自头内 `AURORA_TOKENS`，不取产物读数）、配对任一侧须是真角色、C4 档位下限仍是 WCAG 4.5 / 3.0 那两条 SC、C5 逐格达标（该格有登记豁免即按豁免判）、C6 豁免双向（仍须 < 档位下限、且低于下限的格不得漏登）、C7 理由逐条非空 ASCII、C8 §5.1 与表等集（比值与 SC 编号须同句在场）、C9 派生列不享豁免且「派生只在原生未达标时才动手」双向对号；十腿各有变异注入自证；先 `--target gen_contrast_tools`） | [`specification/07-environment-modifier.md` §5.1](specification/07-environment-modifier.md#51-主题值对象与角色集) |
| `include/aurora/aurora.h` 伞头 | `check_umbrella_header`（直连集合不得相对 `tools/check/umbrella_manifest.txt` 缩减） | `tools/check/umbrella_manifest.txt` 基线 |
| `core/` 层依赖、模块边界、目录 | `check_core_layer_boundary`、`check_arch_module_map` | 本文件 §2 / §4 |
| 平台后端公共头（Surface / 窗口宿主：`include/aurora/window/*_surface.h`、`*_host.h`） | `check_pimpl_isolation`（P1 重型 SDK `#include` / P2 非注释原生类型 token / P3 非注释内联 SDK 调用；逐文件豁免须带理由，过期豁免与空扫描集均硬失败） | [`CODING_STANDARDS.md` §6.7](CODING_STANDARDS.md#67-平台后端头必须-pimpl-隔离硬规则) |
| 平台 / 后端分支、feature 宏 | `check_platform_macros` + CI `toggles` 作业 + **扩面后的 `lint`**（主 Linux 遍开全部非 Windows / macOS 特有宏；`lint-polarity` 补极性差集、`lint-aux` 补浏览器面、`fast-tidy` 承担分支推送增量面，`lint-windows` 只扫平台相关 TU，`macos-lint` 矩阵两遍（debug-off / debug-on）按平台 token 定向选集 + 每周全量兜底） | [`BUILD_OPTIONS.md` §3](BUILD_OPTIONS.md#3-aurora_backend_后端开关-feature-宏) / §4 |
| 经后端 / 能力宏门控的模块代码（`window/`、`media/`、`storage/`、`inspector/`、`tools/verify/`） | **扩面后的 `lint`**（CI 主遍 6 片 + `lint-polarity` / `lint-aux` 两个定向单 job + `lint-windows` + `macos-lint` 作业（矩阵两遍 debug-off / debug-on）；分支推送由 `fast-tidy` 增量单 job 承担）——默认 OFF 的宏若不显式打开，其代码在分析面上是「不存在」而非「干净」（`window/` 下的 wgpu RHI 与 GPU 表面亦含在内：`AURORA_BACKEND_GPU_WGPU` 已入矩阵（GLFW GPU 通道随 GLFW 后端恒编入），判据与覆盖面自述见 [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy)） | [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy) / §4.6 |
| Win32 宿主的 DPI / dp↔物理换算 | `check_dpi_single_source`（换算只许在 `to_physical` / `to_logical`，DPI 只许在 `refresh_scale()` 读）；建窗尺寸那一项另跑真机探针 `aurora_verify_win32_dpi` | [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) |
| GLFW / Wayland 的缩放变化上报 | 真机探针 `aurora_verify_glfw_dpi`（自动段注入 `WM_DPICHANGED`，人工段未做记 PENDING MANUAL） | [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)「缩放变化上报的跨后端现状」 |
| 字符串字面量 | `check_no_cjk_literals` | [`CODING_STANDARDS.md` §14](CODING_STANDARDS.md#14-字面量语言规范控制台可读性) |
| i18n 词表数据（`codespec/i18n_builtin.json`、`gen_i18n` 及其 fixture、`AUM1` 布局） | `check_i18n_gen_golden`（先 `--target gen_i18n`；确定性 / 参数序无关 / golden 逐字节 / 内置同源锁 / 错误类不落盘 / warn-only / 非空转 / XLIFF 往返八条腿）+ `itest_i18n_pipeline` | `specification/08-tooling.md`（CLI 与校验）、[`specification/07-environment-modifier.md` §6](specification/07-environment-modifier.md#6-国际化)（值模型与 bin 布局） |
| NOLINT 豁免排版 | `check_nolint_layout` | [`CODING_STANDARDS.md` §5.2](CODING_STANDARDS.md#52-nolint-抑制规则) |
| `third_party/` vendored 依赖升级 / `codespec/third_party_versions.json` | `check_third_party_versions`（清单为版本唯一真值源：逐条以声明正则从源码解析版本并比对；清单为空、缺字段、名字重复、源文件缺失、正则 0 命中或多命中、版本漂移、覆盖不全、libjpeg-turbo CMake 镜像不一致均硬失败；输出全 ASCII） | `specification/08-tooling.md`、`THIRD_PARTY_LICENSES.md`、本文件 §14.6 |
| `.github/workflows/` 的 `env:` 折叠标量 | `check_workflow_yaml`（只查 `env:` 下折叠标量的 `#` 行与含 `#` 的值——字面块 `run: \|` 内的 `#` 是合法 shell 注释不受影响；另做不依赖第三方解析库的结构自检：顶层键 / tab 缩进 / 重复键 / 零命中守卫，PyYAML 可用时追加 `safe_load`） | `specification/08-tooling.md`、[`CODING_STANDARDS.md` §10.5](CODING_STANDARDS.md#105-编写要求) |
| 测试文件 | `registry_integrity`、`check_test_temp_hygiene`、`framework_selftest` | [`CODING_STANDARDS.md` §3](CODING_STANDARDS.md#3-文档与示例) |
| Clang-Tidy runner 记账判据 | `check_lint_runner_accounting`（`run_clang_tidy.py --self-test`：注入干净 / 有诊断 / 前端报错 / 崩溃 / 超时 / 起不来六种形态的 (输出, 退出码)，断言只有拿到结论才计干净且可入缓存，防被杀 / OOM 子进程假绿） | [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy) |
| 在文档 / CI 里声明为「现役一票否决」的 CTest 名 | `check_declared_gates`（以 `tools/check/declared_gates.txt` 的显式审定清单核对本构建 `CTestTestfile.cmake` 的 `add_test()` 集合；清单为空 / 解析不到注册名 / 声明名未注册 / 名字同时进豁免表均硬失败，分片名 `<stem>_s<N>` 亦算命中）；`utest_simd_parity` 另跑逐位比对 | [`specification/08-tooling.md` §7.4.3](specification/08-tooling.md#743-现役门禁声明的注册核对check_declared_gates)、[`BUILD_OPTIONS.md` §4.2](BUILD_OPTIONS.md#42-simd恒开无开关)、[`CODING_STANDARDS.md` §6.8](CODING_STANDARDS.md#68-simd-双实现同步修改硬规则)；新增声明时同步清单与豁免表 |
| `codespec/` 文档与交叉引用 | `check_codespec_xref`、`check_code_doc_sync` | 本文件 §14 / §15 |
| `codespec/manual-test/*.md` | `check_manual_test_format` | — |
| 仓库入口 `AGENTS.md` 本身 | `check_agents_size`（> 8 KiB 红灯；超限时把细节下沉 `codespec/`，不得放宽阈值） | 本表（把细则搬回这里） |
| 版本号 / `CHANGELOG.md` | `check_version_consistency` | [`CODING_STANDARDS.md` §7](CODING_STANDARDS.md#7-版本与变更管理) |
| 运行时基准结果契约、入库基线、比较载体与夜间编排 | `bench_compare_selftest`（普通 CTest 用例，非一票否决声明）、`utest_bench_result`、`check_workflow_yaml`（标准解析器完整读入且 `env:` 折叠标量值不含注释字符）、`check_declared_gates`（声明数与注册集合无差异）；夜间作业自身不进 CTest | `specification/08-tooling.md`（工具规格章节）、本文件 §10.7 / §14.4、[`GUIDELINE.md` §14](GUIDELINE.md#14-渲染性能测量确定性基准) |
| 渲染原语（羽化带 / 渐变分段 / 描边平方剔除 / 录制态合成快照） | golden 逐位回归（`utest_painter_primitives` / `utest_offscreen` / `utest_simd_parity`）；**无既有 golden 的原语须在测试内自建逐像素正交基准**（`count_diff_pixels` 必须为 0，见 [`CODING_STANDARDS.md` §6.14](CODING_STANDARDS.md#614-热路径分配纪律)）；每项至少注入一次会改变输出的变异并确认转红（「退回逐像素」一类等价改写不算有效变异）；性能申报另跑 `bench_render` 同机实测（均值口径，见本文件 §10.7） | [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter) / §8.6 + [`CODING_STANDARDS.md` §6.14](CODING_STANDARDS.md#614-热路径分配纪律) + 本文件 §10.7 |
| 效果命令族（`effects.h` 契约、`CmdKind` 效果命令、`PaintKind` 11–16、`RhiCapabilities` 效果位、八枚原语像素路径） | `check_change_proposals`、`check_api_schema_sync`（先 `--target aurora_api_json`，差异必须仅新增项）、`check_umbrella_header`、`check_no_cjk_literals`、`check_doc_comments`；golden 逐位回归（软件路径为唯一像素基准，效果族基线 `material_effect_primitives.png`）；`utest_render_effects`（恒等逐位不变 / 双端回放一致 / 参数池布局 / 退化档与既有原语逐位等价 / 形状内外判据 / 噪声确定性 / 椭圆距离场正交基准）+ `utest_modifier_base`（枚举数值 0–16 稳定）+ GPU 容差 golden `material_color_matrix` / `material_noise` / `material_backdrop_filter` / `material_refraction`（GL / wgpu 共用软件基线，实测 0 px、预算 64）与几何效果族 `material_shadow_sdf` / `material_border_gradient` / `material_ellipse`（GL 实测过带、预算 320 / 256 / 256）+ `utest_rhi` / `utest_wgpu_rhi`（已兑现的效果命令不再计入 `skipped_cmds`、参数池缺失仍计入；无独立能力位的几何效果族随管线消费） | [`specification/03-layout-render.md` §11](specification/03-layout-render.md#11-效果命令与参数契约specfeatrendermaterial-effects001)、[`specification/04-widget.md` §6.4](specification/04-widget.md#64-specfeatrendermaterial-effects001-材质效果节点绘制管线归属与命中不变)、[`specification/07-environment-modifier.md` §7](specification/07-environment-modifier.md#7-modifier-修饰系统)、本文件 §11（不变量 22） |
| 任何代码行为 | 相关 `ctest -R <stem>`、`--target docs` | 本文件 §15 流程表「回写」阶段 |
| `tests/fuzz/`、模糊测试构建模块与独立工作流 | `check_workflow_yaml`（新增工作流的结构自检与完整解析）、`check_code_doc_sync`（设施目录白名单）、`check_no_cjk_literals`、`format-check`；夜间作业另跑判定脚本与有效性自证，不注册 CTest | [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)、[`BUILD_OPTIONS.md` §2](BUILD_OPTIONS.md#2-aurora_build_构建产物开关) / §4 |
| CI 静态检查编排（`tools/check/select_lint_tus.py`、`tools/check/run_clang_tidy.py`、`.github/workflows/`） | `check_change_proposals`、`check_no_cjk_literals`、`check_no_hardcoded_paths`；且**全量出口不得被削弱**——PR / master(+main) 推送 / 每周定时 / 手动触发四类事件下经 `ci-full.yml` / `ci-weekly.yml` 调 `ci-matrix.yml` 的 `mode: full` 仍须走全量 lint 矩阵（主遍 `lint` 6 片 + `lint-aux` wasm 全量 + `lint-polarity` + `lint-windows` + `macos-lint` 矩阵两遍，共 11 个覆盖面）；非 master 分支推送改由 `ci-fast.yml` 的 `fast-tidy` 增量单 job（`--changed-only`，不展开 include 闭包）覆盖，**不得反向把全量事件降级为增量**（判据见 [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy)；载体 job 名：`legs`、`core`、`backends`、`macos`、`macos-asan`、`macos-coverage`、`macos-tsan`、`macos-lint`、`toggles`、`toggles-windows`、`tls-providers`、`asan`、`asan-graphics`、`tsan`、`coverage`、`wasm`、`install-consumer`、`lint`、`lint-aux`、`lint-polarity`、`lint-windows`、`housekeeping`、`fast-*`，入口与语义见 §14.4） | [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy) |

门禁自身的两条纪律：凡「扫文档 / 目录做核对」的检查必须有**「0 命中即硬失败」守卫**（`check_arch_module_map` 曾因定位正则不匹配而空扫恒真 PASS，见其源码注释）；门禁输出必须全 ASCII，否则日志读不清。

## 15 <试行>变更落地的端到端流程

本节是**流程路由**，不是细则本身：每一步只回答「做什么 / 去哪读 / 什么算完」，细则一律在「去哪读」列指向的权威文档里，不在本节复制一份，避免双份真相漂移。对人（维护者）与 AI（协作助手）同样适用；AI 侧另受根目录 `AGENTS.md` 的硬规则与反例清单约束。**疑问未消不动手**——需要人拍板的取舍（为性能违反既有设计原则、越界操作等）先问清，不靠猜补全。

**主线**：定位 → 提案 → 落码 → 本地验证 → 回写 → 跨平台与 CI → 归档。

**代码、注释、文档不得出现提案编号和语义短名（因为提案可能被删除）**。

| 阶段 | 动作 | 去哪读 | 出口判据 |
|:---|:---|:---|:---|
| 定位 | 确定改动落在哪个域，找到该域的唯一权威文档 | `AGENTS.md` §4 导航表 | 能指出要改的文件与要回写的文档 |
| 定位 | 动手前先读，确认契约与设计不变量不被破坏 | [`SPECIFICATIONS.md`](SPECIFICATIONS.md#5-特性清单需求-id-体系52-条) §5、本文件 §11 | 不变量清单未被违反 |
| 提案 | 触及公共 API / 分层边界 / 后端矩阵 / 性能门槛 → 先落变更提案（`codespec/changes/` 下每件一个目录，按本文件 §15.1 判定是否落提案） | 本文件 §15.1 | 提案存在且状态 `已提议`；评审达成共识后转 `实施中` |
| 落码 | 按编码规则落码；API 以头文件与 `aurora_api.json` 为唯一事实，不凭记忆假设 | [`CODING_STANDARDS.md`](CODING_STANDARDS.md#1-错误处理) §1–§8、§15 | 编译零 error |
| 落码 | 新增公共 API / widget / 核心逻辑必配单测；demo 与公共源一对一 | [`CODING_STANDARDS.md` §3](CODING_STANDARDS.md#3-文档与示例) | `utest_*` 存在并经 GLOB 接入 CTest |
| 落码 | 新增或改动 widget / 类型 / 属性键 → 刷新 API schema | [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md#36-aurora_apijson-的生成三段-merge-only互不截断) §3.6 | `check_api_schema_sync` 绿 |
| 验证 | 跑全量测试与全部静态门禁、lint、format-check | `AGENTS.md` §3 | 全绿；多目标平台与真机探针口径见本文件 §14.5 |
| 回写 | 按改动类型回写 `codespec/` 文档 | 本节 §14.6 第三列 | `check_codespec_xref` / `check_code_doc_sync` 绿 |
| 回写 | 版本与变更记录更新；破坏性变更给出迁移路径 | `CHANGELOG.md` SemVer 规则、[`SPECIFICATIONS.md`](SPECIFICATIONS.md#12-版本与稳定性门禁) §12 | `check_version_consistency` 绿 |
| 回写 | 按 Conventional Commits 写提交信息 | [`CODING_STANDARDS.md` §10](CODING_STANDARDS.md#10-提交信息规范) | `git log` 可归类、无任务编号词 |
| 归档 | 提案状态转 `已归档`，并核对提案列出的回写落点确已落地 | 本节 §14.6 第三列 | 状态 `已归档`；落点文档与代码现状一致 |

### 15.1 什么可以跳过

流程的价值在拦住真正会漂的东西，不在制造仪式。下表之外的情形一律走完整流程；**判断不了是否触及，就按触及处理**。

| 可跳过 | 前提 | 依据 |
|:---|:---|:---|
| 变更提案 | 不触及公共 API / 分层边界 / 后端矩阵 / 性能门槛的日常小修 | 无需提案，按本文件 §15 主线直接落码与回写 |
| 跨平台三个目标平台 | 本次未改动任何公共头 | 本文件 §14.5 |
| 回写文档 | 改动类型在 `AGENTS.md` §3.1 表第三列标注为「—」 | `AGENTS.md` §3.1 |
| 配套单测 | 一次性示例 / 演示，且已在说明里标注「无单测」 | [`CODING_STANDARDS.md` §3](CODING_STANDARDS.md#3-文档与示例) |
