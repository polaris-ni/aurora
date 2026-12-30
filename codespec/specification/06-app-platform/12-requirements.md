# 06-app-platform / 需求规格

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

## 12 需求规格

### 12.1 SPEC.PLATFORM.ZERO-IFDEF.001 零 \#ifdef 跨平台 + 插件式平台扩展

**核心目标：** AI 无需处理平台分支。

```cpp
// 应用代码 100% 跨平台，零 #ifdef
au::App().title("My App").size(640, 480).view(std::move(root)).run();

// 平台差异封装在内部，提供显式运行时查询
if (au::platform().is_mobile()) { /* 移动端适配 */ }
```

**关键约束：**

- 应用层代码**绝不出现** `#ifdef _WIN32`。
- 平台差异通过**运行时查询**而非编译期宏。
- 所有平台差异封装在平台抽象层，对外暴露统一接口。
- 平台特定能力通过可选 trait / 插件显式启用。

**库内部无法回避的编译期剪裁**：平台 / 架构 / 位宽 / 编译器 / 能力分支一律使用 `core/platform.h` 的规范化目标宏（`AURORA_PLATFORM_*` / `AURORA_ARCH_*` / `AURORA_BIT_*` / `AURORA_COMPILER_*` / `AURORA_CAP_*`），**禁止直接书写 `_WIN32` / `__linux__` 等原生平台宏**。例外：该头自身、`third_party/`、CMake 脚本、`_WIN32_WINNT` 等 SDK 版本旋钮。

**自动化守护**：`tools/check/check_platform_macros.py`（CTest 用例 `check_platform_macros`）扫描 `include/` 与 `src/` 全部预处理条件（含续行），命中原生平台/架构/位宽宏即红灯；`core/platform.h` 自身按例外豁免，`_WIN32_WINNT` / `_WIN32_IE` 等 SDK 旋钮不在禁用集合。规范化宏（`AURORA_PLATFORM_*` / `AURORA_ARCH_*` / `AURORA_BIT_*` / `AURORA_BACKEND_*` / `AURORA_COMPILER_*` / `AURORA_CAP_*`）的分支密度仅打印报告、不设门槛，供平台抽象层演进时追踪趋势。编译器特性宏已收敛：`core/platform.h` 现提供 `AURORA_COMPILER_*`（GCC / CLANG / MSVC 三个 base 加 APPLE_CLANG / CLANG_CL / MINGW / EMSCRIPTEN 精化），库内原生 `__GNUC__` / `__clang__` / `_MSC_VER` / `__MINGW*` / `__apple_build_version__` 一律映射为后者，分支统一经 `AURORA_COMPILER_*`；原生编译器宏仅允许出现在 `core/platform.h` 自身（检查豁免）。**编译期能力宏已独立成族**：`core/platform.h` 提供**恒定义**的 `AURORA_CAP_*`（取值 0/1，回答「本 TU 可用什么能力」而非「目标是什么平台」），现仅 `AURORA_CAP_THREADS`——Emscripten 未开 `-pthread` 时为 0、其余目标为 1；原先散落的 `__EMSCRIPTEN_PTHREADS__` 直用一并归入该宏。

**版本常量**（`core/version.h`）：`AURORA_VERSION_MAJOR` / `MINOR` / `PATCH`（数字分量，CMake `project(VERSION)` 注入）、`AURORA_VERSION_SUFFIX_STR` + `AURORA_HAS_VERSION_SUFFIX`（semver 预发布后缀，来自 CMake 缓存变量 `AURORA_VERSION_SUFFIX`）、合成宏 `AURORA_VERSION_STRING`（完整 semver 串）。**库发布版本的单一事实来源是根 `CHANGELOG.md` 的 `currentVersion`**；`currentVersion`、`core/version.h` 兜底后缀与 `CMakeLists.txt` 的 `AURORA_VERSION_SUFFIX` 三处必须一致，由 `check_version_consistency` 门禁同时校验。

**平台扩展点（第二类：宿主管理的原生子视图）：** 除 `Surface`（图形后端）外，本层新增**第二类平台扩展点** `NativeViewHost`，用于嵌入**系统原生视图**——首例为 `WebView` 控件：把系统 WebView 引擎的窗口作为**原生子视图**挂进 aurora 窗口，其像素**不经 `Painter` 合成**。契约：

- 应用代码零 `#ifdef`：控件与宿主均无平台宏；平台差异全在 `src/aurora/webview/` 下的引擎实现源文件中：Windows / Linux 腿经运行期 `LoadLibrary` / `dlopen` 绑定（缺引擎只降级、不改链接面），macOS WKWebView 腿直链系统 WebKit 框架（Apple 无「构建机缺 dev 包」问题，取 CoreAudio 直链先例；运行期仍判类一次，缺类报 `MissingRuntime`）。能力经 `WebViewCapabilities` 与 `feature_flags().webview` / `.webview_webview2` / `.webview_webkitgtk` / `.webview_wkwebview` **运行期查询**（相关 `AURORA_ENABLE_WEBVIEW*` 宏 `SCOPE PRIVATE`，公共头零宏引用）。
- 几何：宿主在**非 idle 帧**按「控件窗口逻辑盒 × scale + CSD 内缩」换算后下发原生矩形（换算唯一落点 `to_native_rect`，先加内缩再乘 scale）。原生子视图**不参与** `Painter` 帧流，也不受 aurora 裁剪 / 重叠影响（由窗口系统叠加）。
- 可见性：交互模式经宿主授予原生可见（映射上屏并接收输入）；快照模式**恒不映射**，仅作像素来源。
- Linux 事件泵：引擎（GLib 主上下文）的 fd 经 `Surface::set_extra_event_source` 并入 `X11Surface` / `WaylandSurface` 的 `wait_events` poll 集合；未装原生视图时为空操作。宿主访问口是**线程局部**的（形态仿 `current_focus_manager()`），由 `WindowHost` 在渲染入口 `set_current`、帧尾置空。

**WebView 可用性矩阵（运行期归因）：** `UnsupportedPlatform`（如 Linux **Wayland**：不能把另一客户端的 GTK surface 作定位子 surface 附到宿主 `wl_surface`）→ 诊断 slug `webview-unsupported-mode`；`Disabled`（宏关闭）与 `MissingRuntime`（无 WebView2 运行时 / 无 WebKitGTK / WKWebView 类缺席）→ `webview-runtime-missing`。两者修复动作相反，**不得混报**。macOS 腿的几何下发以 `backingScaleFactor` 把宿主物理像素除回 point（内容视图 flipped，左上原点直用）；`pageZoom` / `allowsContentJavaScript` 的功能下限为 macOS 11（`@available` 守卫，11 以下如实空操作），js 开关作用于后续导航。

**Web / WASM 平台适配：**

| 方面 | 做法 |
|:---|:---|
| 事件循环 | **已落地（rAF 驱动）**：浏览器主线程不可阻塞，`Application::run()` 在 WASM 构建下不进入同步 while——经 `emscripten_request_animation_frame_loop` 把统一帧循环挂到 rAF/vsync（蹦床 `Application::raf_tick` 每拍执行帧序步骤 1–7，不调 `wait_once`，帧节拍由浏览器承担），`run()` 注册完即返回。生命周期三件套：① `App::run()` 的 `launch` 助手在 WASM 下把 `Application` 交函数级 `static unique_ptr` **堆持至页面生命周期**（main 返回后栈对象必悬空）；② `inline static raf_owner_` 守卫——蹦床先比对 owner 再触碰 `user_data`，实例析构（`~Application` 摘除 owner）即令旧回调下一拍自停；③ 宿主无 `requestAnimationFrame`（如裸 Node）时探测回退同步阻塞循环并 ERROR 申报。`WasmSurface::wait_events` 保持空体（rAF 模式帧循环不调它）。真机验收：`tools/verify/wasm_raf_live_probe.cpp`（渲染/点击/async 续体三项，页面壳 `wasm_raf_shell.html` 提供 `<canvas id="aurora-canvas">`）。**注意**：rAF 模式下 main 立即返回，帧回调引用到的应用侧状态必须活在堆上（`shared_ptr`/`static`），引用捕获 main 局部变量即悬空栈写。 |
| 线程模型 | **已落地（deferred 排空 + 可选真并行）**：Emscripten 无 `-pthread` 构建（未定义 `__EMSCRIPTEN_PTHREADS__`，即 `AURORA_CAP_THREADS == 0`）下 `ThreadPool` 自动进入延迟排空模式（`core/thread_pool.h`，见 [`01-core.md`](../01-core.md) §6.1）——不创建任何 `std::thread`，`au::async` / 协程任务只入队，由 `Application::step_frame()` **帧尾**（步骤 7，见 §2.4）调用 `pump()` 在主线程排空，随帧回写不丢任务；排空点不在 `present()`，故空闲跳帧帧也照排。真并行口径经构建开关 `AURORA_ENABLE_WASM_PTHREADS`（默认 OFF）：开 `-pthread` 后 `__EMSCRIPTEN_PTHREADS__` 与 `AURORA_CAP_THREADS` 同翻，回到普通 worker 池语义——代价是产物要求 SharedArrayBuffer，**宿主页面必须跨源隔离**（COOP `same-origin` + COEP `require-corp`），否则 wasm 实例化即失败（裸 Node 无此约束），故默认关闭。Web Worker + `postMessage` 的无共享内存并行执行仍为需求愿景、无接线。deferred 下 `future.get()` 与 `pump()` 同线程互等会自锁 |
| 渲染 | 渲染目标为 `<canvas>` 元素，内部自动选择。canvas 定位入参统一按 DOM id 理解（`"x"` 与 `"#x"` 等价）：上屏 `getElementById` 用裸 id，事件注册/尺寸查询用 CSS 选择器形态——Emscripten HTML5 事件目标经 `querySelector` 解析，裸 id 不带 `#` 会**静默注册失败** |
| 音频设备后端 | **已落地（Web Audio 推式环）**：浏览器对位后端经 `AURORA_ENABLE_AUDIO_WEBAUDIO` 编入。与桌面的根本差异是**无设备线程**——JS 调不进 wasm，故 C++ 在主线程每 20ms 把图渲染成帧推入线性内存定长环、JS 按头尾地址消费（零链接标志、零导出符号）；协商采样率取 `ctx.sampleRate`，声道契约恒 stereo 由浏览器上混。**自动播放闸门**：`start()` 返回 true 只表示设备在收样，**不等于出声**——未手势时上下文 `suspended`、图时钟如实冻结，有用户交互后由排空拍限速 `resume()` 开闸（真机四判据由 `tools/verify/wasm_audio_cdp_drive.mjs` 派发）。采集已接线（`getUserMedia` 异步授权折中口径：`start()` 发起即返回，`failed()` 观察拒绝/失败、拒绝时不投递样本）——细节见 [`03-layout-render.md`](../03-layout-render.md) §9.4 的 Web Audio 后端段。契约与延迟/欠载口径全文见同节 |
| 限制 | 不支持高频指针直通路；`capabilities()` 声明此限制 |

应用代码使用相同的 `au::async` / `co_await` API，无需 `#ifdef`。

### 12.2 SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001 跨平台一致行为 + 黄金文件验证

**核心目标：** AI 无需考虑平台差异。

- 布局引擎**自研**（不依赖平台布局），保证像素级一致。
- 字体渲染统一（自带文本整形引擎，见 [`03-layout-render.md`](../03-layout-render.md) §8.2）。
- 事件模型统一（触摸 / 鼠标 / 键盘统一抽象）。
- 配套**跨平台布局测试套件**与**黄金文件验证**，确保同布局在各平台结果一致。
- AI 生成的代码无需为不同平台微调。
- **能力缺位以显式令牌表达，不以静默分岔表达**：某条腿未落地或被裁掉时，公共面回能力位 `false` 或状态令牌而不是让形状随平台变化——形状跨平台一致、只有取值不同。链路态监听即此读法的一例（§8.8.41：无腿构建 `source=None`、`state=Unknown`，而 `snapshot()` 的字段集合与调用方式三平台逐字相同）。

**验收标准：** 同一棵树在各后端下产出相同的逻辑快照（Level 1 / Level 2）；黄金文件比对零差异。逻辑快照黄金文件由 `utest_offscreen` 承担（11 个固定尺寸布局场景对 `tests/golden/logical_snapshots.json` 逐字段比对，见 [`03-layout-render.md`](../03-layout-render.md) §10.1）；像素级 golden 由 `itest_image_view` / `utest_offscreen` 对 `tests/golden/*.png` 比对。
