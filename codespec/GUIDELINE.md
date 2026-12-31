# Aurora 使用指南

> 面向 AI 编码助手与人类开发者的「复制即用配方集」。每个配方都是最小可编译片段。
> 头文件只需 `#include "aurora/aurora.h"`，命名空间别名 `namespace au = aurora;`。
>
> **片段约定**：本文所有片段统一使用 `au::` 前缀。复制任意单段时，请确保该别名（或 `using namespace aurora;`）已在所处编译单元声明，否则 `au::Xxx` 编译失败。
>
> API 契约见 `specification/` 十份子系统文档；架构见 [`ARCHITECTURE.md`](ARCHITECTURE.md)；状态选择见 [`CONCEPTS.md`](CONCEPTS.md#2-状态作用域决策树) §2；常见坑见本文 §26；运行时调试见本文 §27；JSON 读写见本文 §42。

---

## 1 最小可用界面

```cpp
#include "aurora/aurora.h"
namespace au = aurora;
int main() {
    au::Node root = au::Text("Hello, Aurora!").font_size(20);
    au::Scene scene{ std::move(root) };
    scene.render_to_png("hello.png", 200, 60);
}
```

---

## 2 弹出真实窗口（GLFW 后端）

GLFW 依赖经仓库内置 `third_party/glfw` 源码构建，开启开关即可，无需安装或指定任何路径：

```powershell
cmake -S . -B build -DAURORA_BACKEND_GLFW=ON
```

最小可编译配方（完整版见 `examples/demos/demo_glfw_surface.cpp`）：

```cpp
#include "aurora/aurora.h"
namespace au = aurora;
int main() {
    au::enable_dpi_awareness();                 // 必须在建窗前（进程级 DPI 感知）
    au::Node root = au::Text("Hello GLFW!");

    au::GlfwOptions opts;                       // size/title 继承自 WindowOptions，逐字段赋值
    opts.size = au::Size{480.0F, 320.0F};
    opts.title = "Hello";
    // 类型安全工厂强制走 GLFW（绕过 create_native_window 的平台优先级）
    auto win_res = au::create_window(opts);
    if (!win_res)
        return 1;

    // 帧循环由 Application 统一驱动：事件派发 / 焦点 / 帧节流 / 跨线程回投排空都在其中；
    // Window 不再自带 run()（关闭窗口即退出）。
    au::Application app{au::Scene{root}, std::move(win_res.value()), opts};
    app.run();
}
```

要点：`GlfwSurface` 渲染仍是软件 `Painter` 光栅，每帧把整幅上传为一张 OpenGL 纹理上屏（立即模式，零 GL 加载器依赖）；鼠标 / 键盘 / 滚轮 / 文本输入由后端翻译为 `aurora::Event` 后统一派发。

---

## 3 布局：纵向 / 横向排列

```cpp
au::Node root = au::Node{ au::Column({
    au::Node{ au::Text("标题").font_size(24) },
    au::Node{ au::Text("副标题") },
    au::Node{ au::Button(au::ButtonProps().set_label("点我")) },
}) };

au::Node row = au::Node{ au::Row({
    au::Node{ au::Text("左") },
    au::Node{ au::Spacer() },          // 吸收剩余空间，把两侧推开
    au::Node{ au::Text("右") },
}) };
```

> 对齐语义：主轴对齐（`Center` / `SpaceBetween` 等）只有在父约束强制容器更大时才可见。若想让 `SpaceBetween` 生效，给父容器一个固定尺寸或 `Expand`（见 §9）。

> 「固定尺寸 + 居中」要写 `Modifier{}.align(Alignment::Center).size(120.0F, 40.0F)`：链上**先压入者靠外**，Align 在 `size` 之外才把色块本身摆到父容器交叉轴中央；反过来写只定位色块内部的内容。Align 逐轴展开，Flex 主轴那轴（只是「剩余空间」）不展开，故居中不会挤走同列兄弟——详见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#71-概述) §7.1 与 §7.4。

---

## 4 层叠（浮层 / 徽章）

```cpp
au::Node overlay = au::Stack(std::vector<au::Node>{
    au::ImageView(logo),
    au::Text("NEW"),          // 默认叠在左上角
}, au::Alignment::TopRight);
```

---

## 5 图像

```cpp
auto img = au::Image::load("logo.png");   // Result<Image>
if (img) {
    au::Node n = au::ImageView(std::move(img.value()));
}
// 便捷：失败返回占位框
au::Node n = au::ImageView::from_file("logo.png");
```

---

## 6 自定义绘制（Canvas）

```cpp
au::Node chart = au::Canvas(160, 90, [](au::Painter &p, au::Rect b) {
    p.draw_rect(b, au::colors::AURORA_WHITE);
    p.fill_rect(au::Rect{ au::Point{ b.origin.x, b.origin.y }, au::Size{ 40, 40 } }, au::colors::AURORA_BLUE);
});
```

---

## 7 条件显示（Show）

```cpp
au::State<bool> visible{true};
au::Node n = au::Show(visible, au::Text("仅条件为真时可见"));   // 句柄按值传入，共享同一来源
visible.set(false);   // 触发刷新，widget 消失
```

---

## 8 动态列表（Repeater）

```cpp
au::State<std::vector<std::string>> items{std::vector<std::string>{"A", "B", "C"}};
au::Node list = au::Repeater<std::string>{ items, [](const std::string &s, int i) {
    return au::Text(s);
}};
items.set(std::vector<std::string>{"X", "Y"});   // 列表自动重建
```

---

## 9 响应式状态（细粒度信号）

```cpp
// 值本身：State<T> 可写；交给只读消费方时隐式降级为 ReadOnlyState<T>
au::State<int> count{0};

// 跟随变化：effect 调用即首跑，读取的来源自动成为依赖；返回值持有即生效
int observed = 0;
auto watch = au::effect([&]() -> void { observed = count.get(); });  // 首跑 observed = 0
count.set(42);                                                       // 重跑 observed = 42
// watch 析构（或 watch.reset()）即取消；无全树 diff，只重跑读取过该来源的回调

// 需要逐值回调而不做派生计算：直接向来源订阅（立即交付当前值一次，此后逐次送达）
int seen = 0;
au::Subscription sub = count.subscribe([&](int v) { seen = v; });  // 立即 seen = 42
count.set(7);                                                       // → seen = 7
// sub 离开作用域即取消；回调内读取其他句柄不会扩充本订阅
```

> **注意**：仅在构造时读取 `count.get()` **不会**建立响应式依赖——`.get()` 只取值。要跟随变化，要么在 `effect` 内读取，要么把句柄交给接受 `ReadOnlyState<T>` 的控件（`Show` / `TextProps::content` 等）。

> **从 `connect` / `bind` 迁移**：旧版 `connect(state, fn)`（首值立即回调）已并入 `subscribe`（同为立即首值）。`bind` 改名 `connect` 的历史（`std::enable_shared_from_this` 使 `std` 进入 ADL 关联命名空间，`std::bind` 会劫持无限定调用）随该入口一并归档。

---

## 10 显式尺寸与主题

```cpp
auto wide = au::Text("宽 200");          // 派生类型变量
wide.width(au::px(200));                 // width() 返回 Widget&，不能内联进 Node
au::Node fixed = std::move(wide);        // Node 仅移动派生对象（Widget 拷贝被删除）

au::Theme theme = au::Theme::light();
theme.roles.primary = au::colors::AURORA_BLUE;   // 覆写色角色
auto themed = au::ThemeProvider{ theme, au::Button(au::ButtonProps().set_label("主题按钮")) };
```

### 10.1 色角色与类型安全扩展

控件经 `inherit_theme(ctx)` 读主题：返回 `const Theme &`（注入存储本身，本次布局 / 绘制遍历内有效），快照按引用取用、字段直读，唯一一次间接在注入层的映射查表——无哈希查找、无堆分配；控件未显式设色时回落对应角色（各控件契约见 [`specification/04-widget.md`](specification/04-widget.md)）。应用可整体覆写角色基准值，或以类型为键挂自定义令牌面：

```cpp
au::Theme theme = au::Theme::dark();
theme.roles.primary = au::Color{ 90, 120, 240, 255 };   // 覆写主色角色（其余角色不变）

// 应用自定义令牌面：类型安全扩展（对标 Flutter ThemeExtension<T>，无字符串回落）
struct BrandAccent { au::Color gradient_start; au::Color gradient_end; };
theme.extensions.set<BrandAccent>({ au::Color::red(), au::Color::blue() });
if (const auto *brand = theme.extensions.get<BrandAccent>()) {  // 未注册返回 nullptr
    // 用 brand->gradient_start / gradient_end 绘制
}
```

窗口装饰配色（标题栏 / 窗框）另走组件级角色组 `CsdRoles` 与 `title_bar_style_from_theme` 派生通道，明暗档位与默认根注入口径见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#5-主题) §5。

### 10.2 Checkbox 样式定制

默认即现代样式（圆角方框 + 抗锯齿勾号 + hover / 按下反馈，勾选色跟随主题 `primary`），链式可定制：

```cpp
au::Checkbox cb{ true };   // 字面量即建自有来源；也可传外部 au::State<bool> 共享
cb.set_active_color(au::Color{ 46, 160, 67, 255 })   // 勾选填充色（不设则跟随主题 primary）
  .set_check_color(au::colors::AURORA_WHITE)                // 勾号颜色
  .set_border_color(au::Color{ 140, 140, 146, 255 }) // 未勾选描边色
  .set_size(28.0F)                                   // 方框边长 dp
  .set_corner_radius(9.0F)                           // 圆角（<0 自动 = 边长 ×0.2）
  .set_border_width(2.0F)                            // 描边宽
  .set_enabled(false);                               // 禁用：灰化且不响应点击
```

> 全部交互控件的可定制性契约见 [`specification/04-widget.md`](specification/04-widget.md#4-控件可定制性契约) §4。

---

## 11 异步任务

回调式（`au::async` 底层经有界 `aurora::ThreadPool::default_pool()` 执行）：

```cpp
au::State<int> out{0};             // 由 UI 侧持有，句柄可按值抄给回调
au::async([]() -> int {            // 后台线程执行
    int s = 0; for (int i = 1; i <= 100; ++i) s += i;
    return s;                       // 或返回 Result<int>
}).with_timeout(std::chrono::seconds(5))   // opt-in 超时
 .then([out](const au::Result<int> &r) {   // 装好主线程投递器后回 UI 线程
    if (r) out.set(r.value());      // 回写 State 触发刷新
    else   au::Diagnostics::report(r.error());
});
```

协程式（`co_await` 在后台执行，续体回主线程）：

```cpp
auto load = [out]() -> au::CoroTask<void> {   // 捕获句柄：与上方回调同一枚 State
    au::Result<int> r = co_await au::co_async([]() -> int {
        int s = 0; for (int i = 1; i <= 100; ++i) s += i;
        return s;
    });
    if (r) out.set(r.value());
};
au::launch(load());                // 启动顶层协程
```

可复用线程池（公开 API）：

```cpp
au::ThreadPool &pool = au::ThreadPool::default_pool();
auto fut = pool.submit([] { return heavy_compute(); });   // 返回 std::future<R>
```

---

## 12 定时任务（Scheduler / Timer）

应用级命令式（由帧循环驱动、主线程触发）：

```cpp
auto win_res = au::create_window(au::Win32Options{ .title = "Timer Demo" });
au::Application app{ build_ui(), win_res ? std::move(win_res.value()) : nullptr };
auto &sched = app.scheduler();
au::TimerHandle poll_h = sched.set_interval(1s, [&] { poll(); });   // 周期
sched.set_timeout(5s, [&] { poll_h.cancel(); });                    // 5s 后停止
app.run();
```

组件级声明式（响应式为主 + 可选回调）：

```cpp
// 时钟：子 UI 经 ticks() 只读句柄派生刷新
au::Node clock = au::Timer(1s, [](au::ReadOnlyState<int> tick) {
    auto label = au::computed([tick]() -> au::LocalizedString {
        return au::LocalizedString{ "tick: " + std::to_string(tick.get()) };
    });
    return au::Text(au::TextProps().set_content(label));
});

// 自动显现：2s 后 on_tick 置位 shown
au::State<bool> shown{ false };
au::Node reveal = au::Timer(2s,
    [shown](au::ReadOnlyState<int>) {
        return au::Show(shown, au::Text(au::LocalizedString{ "revealed!" })); },
    [shown](int) { shown.set(true); });
```

- `set_timeout(d, cb)` 一次性；`set_interval(period, cb)` 周期；返回值 `TimerHandle` 可 `cancel()`、`active()` 查询。
- `Timer` 挂载时向 `Scheduler::current()` 注册，析构自动取消；无运行中 App 时降级（记 `Diagnostics::warn`）不崩溃。

> **`au::LocalizedString`**：`au::LocalizedString{ "revealed!" }` 由 `const char*` 构造，持有字面文本，未启用本地化时直接显示（查表失败也回退为 `text`）。需按 `Locale` 查 `MessageCatalog` 解析时用 `au::LocalizedString::tr(id)`——`id` 是构建期 `gen_i18n` 生成头里的 `constexpr au::MessageId` 常量（用法见 [`codespec/specification/07-environment-modifier.md` §6.3](specification/07-environment-modifier.md#63-构建期词表管线与-aum1-布局)），控件层（如 `Button` 的 `label`）统一吃 `LocalizedString`，`TextProps::set_content` 另收 `const char*` 与 `std::string` 并隐式转 `LocalizedString`。最小配方三行：
>
> ```cpp
> // 构建期：aurora_i18n_generate(TARGET myapp NAMESPACE myapp::msg BASE messages_en.json
> //         LOCALES messages_zh-Hans-CN.json OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/i18n)
> (void)au::default_catalog().load_binary(std::span<const std::byte>{read_whole_file("messages_en.bin")});
> au::default_catalog().set_default_locale(au::Locale{.language = "en"});
> au::Text(au::TextProps().set_content(myapp::msg::demo::greeting(3, "Ada")));   // 具名强类型生成 API
> ```
>
> 切语言有两条通道：子树 `au::LocaleProvider{locale, child}`（`locale` 为宿主持有的 `au::State<au::Locale>` 句柄；响应式，换值即整子树重解析），或窗口级默认 `window.set_locale(loc)`（自下一帧起根注入）。两者换值都会向下清子树缓存，整屏文案同帧重解析；子树 Provider 优先于窗口级。

---

## 13 CPU 节能与硬件加速上屏

帧循环默认已是「事件驱动 + 帧节流」：静态界面 idle 时自动阻塞等待事件（CPU 趋近 0），**无需任何额外代码**。仅在特殊需求时调整：

```cpp
au::WindowOptions opts;
opts.title = "My App";
opts.max_fps = 120;       // 活跃帧（动画/脏区）帧率上限；0 = 不限帧率
opts.power_saving = true; // 默认开；false = 忙轮询（持续自驱动重绘场景才需）
opts.renderer = au::RendererPreference::Auto;  // 有 D3D11 则 GPU 上屏，否则软件 GDI
auto win_res = au::create_window(au::Win32Options{ opts });
au::Application app{ build_ui(), win_res ? std::move(win_res.value()) : nullptr, opts };
app.run();                // idle 均深睡，输入 / 定时器 / 后台回投均可即时唤醒
```

强制 GPU 上屏（需 CMake `-DAURORA_BACKEND_D3D11=ON`）：

```cpp
opts.renderer = au::RendererPreference::GpuD3D11;  // 不可用时 create_window 返回 renderer-unavailable 错误
// 或 RendererPreference::Software 强制软件 GDI
```

- 持续重绘场景（如自定义每帧动画）可 `opts.power_saving = false` 或 `app.window()->enable_dirty_tracking(false)` 退回不限速重绘。
- `RendererPreference` 仅影响「像素如何上屏」；所有绘制仍由软件 `Painter` 完成，widget 层不感知后端。

### 13.1 GPU 栅格（GLFW 窗口，整条管线 GPU 化）

上一节的 D3D11 偏置只加速「上屏」，绘制仍走软件 `Painter`。若要**栅格管线本身**走 GPU（帧级 DisplayList 经 OpenGL 3.3 core 批渲染进 MSAA 帧缓冲，跳过每帧全屏像素上传），用 GLFW 窗口的 GPU 模式（需 CMake `-DAURORA_BACKEND_GLFW=ON`；GPU 通道随 GLFW 后端恒编入）：

```cpp
au::GlfwOptions opts;
opts.size = au::Size{.width = 560.0F, .height = 380.0F};
opts.title = "GPU raster";
opts.gpu = true;  // GPU 栅格模式；初始化失败（驱动过老 / 无 GL）自动回退软件纹理路径

auto win_res = au::create_window(opts);
if (win_res) {
    auto win = std::move(win_res.value());
    // win->surface().gpu_backend() 非空即 GPU 路径生效（name() 恒 "gpu-gl"）；
    // nullptr 表示未编译 GPU_GL 或已回退软件纹理路径。
}
```

- widget 层与绘制代码**完全无感知**——同一棵控件树无需任何改动即可在 GPU / 软件路径间切换；GPU 实现与软件路径逐公式对齐（渐变 LUT / PMA 图像 / 字形图集共用软件光栅化 / 效果 pass）。
- 完整契约（管线模型、语义同源承诺、初始化失败链）见 [`specification/03-layout-render.md` §8.7](specification/03-layout-render.md#87-gpu-gl-栅格后端gpuglrhi)；可运行示例见 `examples/demos/demo_gpu.cpp`。

### 13.2 GPU 栅格（wgpu 窗口，跨平台 GPU 主力路径）

§13.1 的 GLFW 模式依赖 OpenGL 3.3 上下文；若要走**同一套 WGSL 管线覆盖 Vulkan / D3D12 / Metal / GLES** 的跨平台 GPU 栅格，用 wgpu 窗口（需 CMake `-DAURORA_BACKEND_GPU_WGPU=ON` 再叠宿主：Win32 加 `-DAURORA_BACKEND_WIN32=ON`、Linux 加 `-DAURORA_BACKEND_X11=ON` 或 `-DAURORA_BACKEND_WAYLAND=ON`，构建期需 Rust 工具链 + libclang，见 [`BUILD_OPTIONS.md` §3.8](BUILD_OPTIONS.md#38-wgpu-gpu-栅格后端cargo-源码构建--rust-工具链探测)）：

```cpp
au::WgpuOptions opts;
opts.size = au::Size{.width = 560.0F, .height = 380.0F};
opts.title = "wgpu raster";
opts.vsync = true;  // FIFO 呈现节拍

auto win_res = au::create_window(opts);
if (!win_res) {
    // 无可用 adapter / 开窗失败：返回 renderer-unavailable 错误——该工厂不静默降级
}
// win->surface().gpu_backend() 非空且 name() 恒 "gpu-wgpu" = GPU 栅格路径挂点就绪；
// 首帧运行期失效后整窗永久回退软件上传路径（Win32 宿主回 GDI、X11 宿主回 XPutImage、
// Wayland 宿主回 wl_shm；Wgpu*Surface 的 gpu_active() 转 false）。
```

也可经宿主工厂强制路由：`Win32Options{}.renderer = au::RendererPreference::GpuWgpu`（Linux 下 `X11Options` / `WaylandOptions` 同款；`Auto` 优先序不含 wgpu，避免改变既有默认行为）。Linux 两宿主宏并开时 `create_window(WgpuOptions)` 编译期取 X11，Wayland 宿主经 `WaylandOptions` + `GpuWgpu` 直达，或 `WindowOptions.renderer = GpuWgpu` 走 `create_native_window` 运行期按 `WAYLAND_DISPLAY` 会话择路。widget 层同样零感知——同一棵控件树在 GPU / 软件回退路径间切换，语义与 §8.7 同源。完整契约见 [`specification/03-layout-render.md` §8.8](specification/03-layout-render.md#88-gpu-wgpu-栅格后端wgpurhi与-wgpuwin32surface)；真机验收探针 `aurora_verify_win32_wgpu` / `aurora_verify_x11_wgpu` / `aurora_verify_wayland_wgpu`。

---

## 14 渲染性能测量（确定性基准）

> 硬规则：**时间类**门槛一律在 `Release + PROFILING=OFF` 下测量；**计数类**门槛（`RenderCounters` 各字段、脏区面积、整帧重绘帧数）在 `Release + PROFILING=ON` 下测量。Debug 默认开 PROFILING，禁止拿 Debug 数据填基线表。

**原语 / 整帧光栅基准**（`tools/bench/bench_render.cpp`，输出 markdown 表到 stdout）：

```bash
cmake --build build --target bench_render
./build/bench_render.exe          # 场景 × 分辨率 × scale 的 ms/帧矩阵
```

**滚动场景基准**（`tools/bench/bench_scroll.cpp`，用 `ScrollBenchHarness` 对业务树确定性采样）：

```bash
cmake --build build --target bench_scroll
# 时间口径（Release + PROFILING=OFF）：独立进程多次取最小，抵消离屏缓冲堆碎片噪声
for i in 1 2 3; do ./build/bench_scroll.exe --scene app --format csv; done

# 计数口径（Release + PROFILING=ON）：确定性，可直接锁基线
cmake -S . -B build-prof -DCMAKE_BUILD_TYPE=Release -DAURORA_ENABLE_PROFILING=ON
cmake --build build-prof --target bench_scroll
./build-prof/bench_scroll.exe --scene app --format csv
```

**在代码里直接用 `ScrollBenchHarness` 做自证采样**（先查 `trustworthy()` 再读性能指标）：

```cpp
#include "aurora/perf/scroll_bench.h"

au::ScrollBenchHarness::Config cfg{};
cfg.name = "my-scroll-tree";
cfg.frames = 300;
cfg.warmup_frames = 30;
cfg.delta_per_frame = 12.0F;   // 单位 dp；harness 运行期标定 dp_per_unit 后换算下发
const auto r = au::ScrollBenchHarness::run(build_my_tree(), au::Size{ 1100, 760 }, cfg);
if (!r.trustworthy()) {
    AURORA_LOG_ERROR("bench", "采样不可信：", r.to_markdown());
    return;
}
// 验收只看三项，不看 avg：
AURORA_LOG_RAW("bench", r.p99_ms(), " ", r.jitter_ms(), " ", r.full_redraw_frames(), "\n");
// 计数器锚点（须 Release + PROFILING=ON 构建）：Scroll 离屏缓冲字节数峰值
AURORA_LOG_RAW("bench", "scroll_buffer_bytes peak=", r.counters_max().scroll_buffer_bytes, "\n");
```

**统一结果文件**（六个基准工具每次运行都额外落盘一份 JSON，标准输出不变）：

```bash
# 指定本次运行的落盘目录与元数据；不指定时默认 bench-results/
AURORA_BENCH_RESULT_DIR=bench-results/run-01 \
AURORA_BENCH_TESTBED=win-release-headless \
AURORA_BENCH_COMMIT="$(git rev-parse HEAD)" \
./build/bench_scroll.exe --scene app --format csv
# 产物：bench-results/run-01/bench_scroll.app.json
```

采样不可信、后端不可用或场景跳过时同样落盘，但 `status` 与 `data_status` 会带原因码，比较载体判数据缺失而非通过。契约字段见 `tools/include/bench_result.h`。

**入库基线与统计判定**（`tools/check/bench_compare.py`，零第三方依赖）：

```bash
# 只有这个显式动作可以改写入库基线；普通比较永不改写
python3 tools/check/bench_compare.py write-baseline \
  --results bench-results/run-01 \
  --baseline tools/check/perf_baselines.json \
  --commit "$(git rev-parse HEAD)" --fingerprint release-headless

# 同一份代码两臂同码对照标定噪声预算，再对两臂做判定
python3 tools/check/bench_compare.py calibrate \
  --base bench-results/aa-base --head bench-results/aa-head \
  --out bench-results/noise-budget.json
python3 tools/check/bench_compare.py compare \
  --base bench-results/base --head bench-results/head \
  --seed 20261109 --noise-budget bench-results/noise-budget.json \
  --baseline tools/check/perf_baselines.json --out bench-results/verdict.json
```

`compare` 每臂有效重复不少于九次、交错顺序由 `--seed` 决定；结论为「通过 / 回归 / 噪声不足 / 数据缺失」四选一，非「通过」时退出码为 1。入库基线只作跨提交趋势，同次双构建交错对照才作回归判定。`tools/check/bench_nightly.py selftest` 可本地复验注入变异自证；夜间编排见 `.github/workflows/nightly-bench.yml`。

**下游应用的最小监控配方**（恒开门面，预编译 Release 库直接可用，不需要 `AURORA_ENABLE_PROFILING`）：

```cpp
#include "aurora/aurora.h"

const auto sub = au::FrameMonitor::subscribe([](const au::FrameBatch &batch) {
    for (std::size_t i = 0; i < batch.count; ++i) {
        AURORA_LOG_RAW("bench", batch.samples[i].index, " ", batch.samples[i].frame_delta, "\n");
    }
});
const auto metric = au::FrameMonitor::register_metric("my-view-render-ms");
au::FrameMonitor::set_metric(metric, 1.25);
AURORA_LOG_RAW("bench", au::FrameMonitor::snapshot_json(), "\n");
au::FrameMonitor::unregister_metric(metric);
au::FrameMonitor::unsubscribe(sub);
```

零订阅者时 `au::FrameMonitor::diagnostics()` 的四项采集计数恒为零，`begin_scope` 返回空句柄且不读时钟。完整示例见 `examples/demos/demo_frame_monitor.cpp`，预编译库消费探针见 `tools/verify/installed_consumer/`。

---

## 15 序列化：树 ⇄ JSON

```cpp
au::Json j = au::serialization::to_json(root.widget());   // 结构快照
auto back = au::serialization::from_json(j);               // 重建真实 widget

// 差异补丁
auto patch = au::serialization::diff(a_json, b_json);
au::serialization::apply_patch(a_json, patch);             // a 变为 b
```

---

## 16 树 ⇄ 源码

```cpp
std::string code = au::serialization::to_code(root.widget());
// 输出等效的 au::Column({...}, au::ColumnProps().set_gap(...)) 源码，可反贴回项目

// 指定风格
std::string step = au::serialization::to_code(j, au::serialization::CodeStyle::StepByStep);
```

---

## 17 树 → YAML

```cpp
// 1) Widget 树 → YAML 字符串
std::string yaml = au::serialization::to_yaml(root.widget());
// 输出示例：
// type: Column
// props:
//   gap: 12
// children:
//   - type: Text
//     props:
//       content: Hello
//       font_size: 24
//   - type: Button
//     props:
//       label: Click

// 2) Json 值 → YAML 字符串（底层 API）
au::Json j = au::serialization::to_json(root.widget());
std::string yaml2 = au::serialization::to_yaml(j);

// 3) CLI 用法
// $ aurora to-yaml tree.json
```

> `to_yaml` 仅输出方向，无 `from_yaml`。内部经 `widget/yaml.h` 的递归下降发射器把 JSON 转为 YAML，与 `to_code` 平行作为输出格式适配层。

---

## 18 生成 API 描述

```bash
cmake --build build --target aurora_api_json   # 推荐：内部跑 gen_api_tools 直写 aurora_api.json
# 或等价手动：gen_api_tools "aurora_api.json"
```

输出包含全部已注册 widget 类型、属性键，以及核心枚举（Color 调色板 / `LengthKind` / `Alignment` / `KeyCode` / `Curve`），供 LSP、文档生成器、设计工具使用。

---

## 19 持久化配置（Preferences）

轻量键值配置，以单个 JSON 文件为后端（对标 `SharedPreferences` / `UserDefaults`）。初始化时**显式指定文件位置**；未指定则仅存内存。`set` 只写内存与只读句柄，落盘由 `flush()` 主动触发。

```cpp
#include "aurora/aurora.h"
using namespace aurora;
using namespace aurora::preferences;

// 1) 单例（推荐，应用级全局配置）：初始化时显式指定文件位置，同名全局唯一、线程安全
Preferences &prefs = Preferences::instance("app", Preferences::default_config_dir());
//    或显式绝对路径：Preferences &prefs = Preferences::instance_at("app", "C:/data/settings.json");
//    （普通构造器仍可用：内存模式 Preferences mem; 文件模式 Preferences p{ "C:/data/settings.json" };）

// 2) 可编辑控件：本地 State 供控件读写，提交时经 prefs 命令落内存、flush 落盘
au::State<bool> dark_mode{ prefs.get("dark_mode", false) };
au::Switch sw{ dark_mode,
    [&prefs](bool v) { prefs.set("dark_mode", v); prefs.flush(); } };

// 3) 只读展示：watch 返回 ReadOnlyState<T>，存储写入自动推送；控件不能经它写回
au::Text hint{ au::TextProps().set_content(au::computed([persisted = prefs.watch<bool>("dark_mode", false)]() {
    return au::LocalizedString{ "persisted = " + std::string{ persisted.get() ? "true" : "false" } };
})) };

// 4) 读取：类型不匹配或缺失回退默认值
int volume = prefs.get("volume", 5);

// 5) 主动刷新到文件（进程锁 + 原子写）；重新启动后构造即加载，reload 可从文件恢复
if (auto r = prefs.flush(); !r.ok()) { /* r.error() */ }
```

- **单例粒度**：`instance(name)` 按名注册表，每个 `name` 唯一；首次调用按参数创建，后续忽略路径参数。
- **并发安全**：实例内部 `std::mutex` 保护（独占锁；不用 `std::shared_mutex`，因 MinGW-w64 winpthreads 的 rwlock 在并发写锁竞争下会触发 `__shared_mutex_pthread::lock()` 断言）。`flush` / `reload` 经跨平台文件锁（`<file>.lock`）+ 原子 `rename` 保证多进程安全。可多线程并发 `set` / `get` / `flush`。
- 支持值类型：`bool` / 整数 / 浮点 / `std::string` / `std::vector` / JSON 对象。
- `watch<T>` 返回 `ReadOnlyState<T>`：可订阅、可交给只读控件（如 `TextProps::content`）；**没有写入口**，修改配置只走 `set` / `remove` / `clear`，落盘仍须 `flush`。表单草稿由应用自己的 `State` 保存（见上方第 2 步），本类不做读写双向绑定。

### 19.1 分组（group）

`group(name)` 返回作用域子视图，把相关配置组织到嵌套 JSON 对象里持久化；根 API 不变，分组与扁平键可共存。

```cpp
// 把界面偏好分组到 "ui"：文件内表现为 {"ui":{"theme":"dark","font_size":14}}
auto ui = prefs.group("ui");
ui.set("theme", std::string("dark"));
ui.set("font_size", 14);

// 控件绑定分组内的键：草稿 State 驱动绘制，提交回分组（删除走分组墓碑路径）
au::State<bool> grouped{ ui.get("dark_mode", false) };
au::Switch sw{ grouped, [&prefs](bool v) { prefs.group("ui").set("dark_mode", v); prefs.flush(); } };

// 链式嵌套分组
prefs.group("ui").group("editor").set("font", std::string("Mono"));

// 仅清空 ui 分组子树（不影响其他分组与顶层键）
ui.clear();
```

- 分组键以复合点号路径索引（`"ui.theme"`、`"ui.editor.font"`），旧版扁平文件仍可正确加载（向后兼容）。
- `Group::remove` / `Group::clear` 沿用版本化 LWW + 墓碑 + 清空纪元，随 `flush` 多进程最终一致；`Group` 是轻量视图，须在其所属 `Preferences` 存活期内使用。

---

## 20 视频播放器（VideoPlayer）

`media/` 子系统以抽象 `VideoSource` 为解码扩展点，内置零依赖 `ImageSequenceSource`（图片序列 / 动画）作为自包含样例。播放由 `Application::tick` 自动驱动；控件与 UI 经只读播放信号（`playing_signal()` / `progress_signal()` / `volume_signal()` / `muted_signal()`，均为 `ReadOnlyState<T>`）跟随状态，播放控制仍走命令（`toggle_play()` / `seek_fraction()` / `set_volume()`）。

```cpp
#include "aurora/aurora.h"
using namespace au;

// 1) 内置零依赖源：把若干已解码帧当作定帧率动画
auto src = std::make_shared<au::ImageSequenceSource>();
src->set_fps(24.0);
src->set_frames({ au::Image{ 160, 90 }, au::Image{ 160, 90 } });

// 2) 播放器（继承 Container，可叠加控件叠层）；默认带底部 VideoControls
auto player = std::make_unique<au::VideoPlayer>();
player->set_source(src);
player->width(au::px(640));
player->height(au::px(360));

// 3) 播放控制 / 响应式状态
player->toggle_play();
player->seek_fraction(0.5);          // 跳到一半
player->set_volume(0.8);
```

**四类扩展点：**

```cpp
// 4a) 在 on_paint 中读取当前帧并叠加水印
class WatermarkPlayer : public au::VideoPlayer {
  protected:
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) -> void override {
        au::VideoPlayer::on_paint(p, b, ctx);   // 先画默认帧
        p.fill_rect(au::Rect{ { b.origin.x + 8, b.origin.y + 8 }, au::Size{ 120, 24 } },
                    au::Color{ 0, 0, 0, 120 });
        p.draw_text(au::Rect{ { b.origin.x + 12, b.origin.y + 12 }, au::Size{ 80, 18 } },
                    "Aurora", au::Font{ .size_pt = 14 }, au::Color::white());
    }
};

// 4b) 替换默认控件叠层：子类化 VideoPlayer，覆写 create_default_controls()（挂载期生效）
class MinimalPlayer : public au::VideoPlayer {
  protected:
    [[nodiscard]] auto create_default_controls() -> std::unique_ptr<au::Widget> override {
        return std::make_unique<au::VideoControls>(this);   // 或返回自定义控件条
    }
};

// 4c) 换肤 / 重排底部控件条：子类化 VideoControls，访问 play_button()/time_text()/mute_button()
class ThemedControls : public au::VideoControls {
  public:
    explicit ThemedControls(au::VideoController *c) : au::VideoControls(c) {
        if (play_button()) play_button()->color(au::Color::blue());
    }
  protected:
    auto build_children() -> void override {
        au::VideoControls::build_children();        // 先建默认子控件
        if (time_text()) time_text()->color(au::Color::yellow());
    }
};
```

其余扩展点（可插拔源、可插拔手势）与完整 API 见 [`specification/03-layout-render.md`](specification/03-layout-render.md#92-videoplayer) §9.2。

---

## 21 字体与文本渲染

Aurora 以 **FreeType** 为字体内核（栅格化）、**HarfBuzz** 为文本 shaping（均经 `third_party/` 源码构建编入静态库）。**库本体不内置任何字体**：默认字体来自统一跨平台字体发现（系统字体目录扫描 + 平台偏好族表，Windows 桌面即 Segoe UI 系），CJK 缺字沿默认链尾段回退；无任何可用字体（如 WASM）时回退内置 `BitmapFont` 保底。桌面开箱即用；WASM / 自包含场景需自行注册字体。

```cpp
#include "aurora/render/font_engine.h"

// 1) 使用默认字体（无需注册；桌面 = 系统 UI 字体，CJK 走默认链尾段回退）
au::Text("Hello, 世界").font_size(16);          // Windows 上拉丁落 Segoe UI、中文落微软雅黑

// 2) 从文件注册（按 family 名引用）
au::FontEngine::register_font("MyBrand", "C:/Fonts/Brand-Regular.ttf");
au::Text("Branded").family("MyBrand");

// 3) 从内存字节注册（跨平台自包含、无外部文件依赖）
std::vector<std::uint8_t> ttf = load_embedded_font();
au::FontEngine::register_font_from_memory("Embedded", ttf);
au::Text("Embedded font").family("Embedded");

// 4) 设为默认 sans-serif（family 留空 "" 即默认链）
au::FontEngine::set_default_font("C:/Fonts/Fallback.ttf");

// 5) 抗锯齿策略（默认 Supersample = FT_RENDER_MODE_NORMAL A8 灰度）
au::FontEngine::set_text_aa_mode(au::TextAAMode::ClearType);
```

- `family` 为空字符串 / `"sans-serif"` / `"default"` 是默认链的键；`"serif"` / `"monospace"` / `"mono"` 是通用别名，各按平台偏好族表展开。
- 缺字自动沿默认链尾段的平台 CJK 覆盖族回退（Windows 微软雅黑 / SimSun / MS Gothic 等；Linux Noto CJK 系、文泉驿；macOS PingFang SC / Hiragino Sans GB / Songti SC 等），避免豆腐块；表条目来自系统字体目录扫描，未安装的族跳过。
- 度量（`measure_width` / `caret_x` / `hit_test_char`）与绘制（`draw_text`）在逻辑 dp 空间一致；`display_*` 系列按物理像素尺寸折算，用于缩放屏下的实显命中校正（见 [`specification/03-layout-render.md`](specification/03-layout-render.md#82-fontengine) §8.2）。

---

## 22 Inspector 面板与远程接口

### 22.1 InspectorPanel

`InspectorPanel` 提供类似 Chrome DevTools / Flutter Inspector 的控件树检视能力：左侧树形浏览器展示层级，右侧属性面板展示选中控件的类型与属性值，支持「Export Code」按钮一键导出当前树为 C++ 源码。

```cpp
#include "aurora/aurora.h"
using namespace au;

// 1) 构建目标 UI 树
auto target_tree = []() -> au::Node {
    return au::Node{ au::Column({
        au::Node{ au::Text("Hello") },
        au::Node{ au::Button(au::ButtonProps().set_label("Click")) },
    }) };
};

// 2) 创建 InspectorPanel（接受目标树获取函数 + 左侧占比）
au::InspectorPanel inspector{ target_tree, 0.35f };

// 3) 监听选中事件
inspector.on_select_widget = [](au::Widget *w) {
    AURORA_LOG_INFO("app", "选中: ", w->type_name());
};

// 4) 监听导出代码事件
inspector.on_export_code = [](const std::string &code) {
    AURORA_LOG_INFO("app", "导出代码:\n", code);
};

// 5) 手动导出代码
std::string code = inspector.export_code();

// 6) 使用 inspect.h 扩展函数
au::Node root = target_tree();
auto items = au::widget_tree_to_items(root);      // 控件树 → TreeItem 树
auto json  = au::dump_tree_json_full(root);       // 含属性的完整 JSON 快照
auto node  = au::find_node_by_path(root, "0/1");  // 按路径定位节点
auto props = au::get_widget_props(root.widget()); // 属性快照
au::set_widget_prop(root.widget(), "gap", au::Json(12.0F)); // 属性回写
```

### 22.2 InspectorServer

`InspectorServer` 提供 localhost-only HTTP 服务器，暴露 REST 端点供外部工具远程访问运行时控件树。跨平台（Windows 走 Winsock2、Linux / macOS 走 BSD sockets），须开启 CMake 开关 `AURORA_BUILD_INSPECTOR_SERVER`。

```cpp
#include "aurora/aurora.h"
#include "aurora/inspector/inspector_server.h"
using namespace au;

au::InspectorServer server{ target_tree };
if (server.start(6280)) {   // 默认端口 6280，后台线程运行
    AURORA_LOG_INFO("app", "InspectorServer running on port ", server.port());
}

// REST 端点（可用 curl 测试）：
//   GET  http://localhost:6280/api/tree           — 完整控件树 JSON
//   GET  http://localhost:6280/api/widget/0/1     — 路径 0/1 的控件属性
//   PUT  http://localhost:6280/api/widget/0/1/gap — 回写属性（请求体为 JSON 值）
//   GET  http://localhost:6280/api/components     — 全部组件 schema
//   GET  http://localhost:6280/api/yaml           — 当前树的 YAML
//   POST http://localhost:6280/api/to_code        — UI 树 → C++ 代码

server.stop();
```

`root_getter` 回调在 HTTP 工作线程中被调用，内部以 `std::mutex` 保护控件树访问。完整端点清单（含 `/api/debug/*`）见 [`specification/08-tooling.md`](specification/08-tooling.md#5-inspectorserver远程-http) §5。

---

## 23 声明式工厂层与滚动容器

### 23.1 `aurora::ui` 工厂

`aurora::ui`（别名 `au::ui`，头 `include/aurora/ui/factories.h`）提供一组**声明式工厂函数**：每个接受父 `Container&` 与内容 / 属性，**自动把新建控件加入父容器**并返回**强类型指针**，免去手动 `add`，压缩 token 与出错面。

```cpp
#include "aurora/ui/factories.h"
using namespace aurora::ui;

au::Column root;
auto *title = label(root, "标题");                         // Text*，自动加为 root 子节点
auto *ok    = button(root, "确定", {}, []{ /* 回调 */ });   // Button*；第四参 on_click 可选
auto *name  = input(root, "默认值");                        // TextInput*
auto *flag  = checkbox(root, true);                          // Checkbox*；字面量即建自有 State
auto *vol   = slider(root, 0.5);                             // Slider*；也可传外部 au::State<bool> / au::State<double> 共享
auto *box   = vbox(root);   // Column*；hbox → Row*，stack → Stack*，grid → Grid*，scroll → Scroll*
```

工厂返回的裸指针生命周期由父树 `shared_ptr` 持有，**父树销毁后即失效**，勿长期持有。容器类工厂第二参数为既有 `XxxProps`（默认 `{}`）；`label` / `button` 首参为主文案，覆盖对应 Props 字段；`scroll` 例外——内容节点占第二参数，属性块后移一位（`scroll(parent, Node, ScrollProps = {})`）。

### 23.2 Scroll

单子垂直滚动容器：固定视口裁切内容、滚轮增量滚动；内容量再大也只缓冲「视口 ×(1 + 2 × overscan)」的有界离屏窗口，纯滚动帧整页仅一次平移合成、不重栅。

```cpp
au::Column list({
    au::Text("行 1"), au::Text("行 2"), /* …长列表… */ });

// 方式 1：内容 + 属性块构造（内容走构造首参，属性经链式写件表态）
au::Scroll scroll{ au::Node{std::move(list)}, au::ScrollProps().set_step(16.0F) };

// 方式 2：便捷构造（取首项为唯一子节点）
au::Node n = au::Scroll{ au::Column{ au::Text("A"), au::Text("B") } };
```

- `ScrollProps` 属性面六行（已迁到属性单一声明形态，见 [`specification/04-widget.md`](specification/04-widget.md#25-双模-api-与-props-约定) §2.5）：`step`（每单位滚轮增量的滚动像素，默认 16）、`overscan`（视口上下各留 overscan 屏缓冲，默认 1；缓冲内存不随内容量增长）、`restore_key`（空 = 不参与位置保存）、吸附三件套 `snap_extent` / `snap_paging` / `snap_alignment`。取值走无参读件（`scroll.step()`），写入走链式写件（`ScrollProps().set_step(24.0F)`），撤表态走 `clear(ScrollProps::step_row())`；六行里只有 `overscan` 是绘制档（它决定离屏缓冲的逻辑高度）。
- 内容子节点不入属性表：只能随构造移入（`Scroll{ Column{...} }` 或 `Scroll(Node, ScrollProps)`），构造后换内容走容器自身的 `set_child`。
- 工厂层等价：`au::ui::scroll(parent, child, props)`。

> 凡靠自身偏移平移内容的容器（`Scroll` / `LazyList` / `GridView`），**偏移变化必须 `mark_needs_paint()`** 把视口标脏，否则只有自驱动动画控件会跟随滚动。

---

## 24 测试原语（`aurora::test`）

`aurora::test` 薄封装（头 `tests/support/test_helpers.h`，**仓库私有设施**：不进 `include/`、不进 `aurora.h`、不构成公共 API 兼容承诺）提供 `HeadlessSurface` 驱动的无头测试环境与 `expect_*` 断言家族，用于编写**确定性、可文本验证**的测试。断言宏 `AURORA_TEST_CHECK*` 由框架唯一入口 `tests/framework/aurora_test.h` 提供（注册式 runner 用法见 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#31-注册式测试-runner) §3.1）；`tests/` 已在测试目标包含路径上，两个头均按裸名包含。

```cpp
#include "framework/aurora_test.h"   // 断言宏 + 用例注册（测试 TU 唯一框架入口）
#include "support/test_helpers.h"    // aurora::test 无头环境与 expect_* 家族
#include "aurora/aurora.h"
#include "aurora/ui/factories.h"

namespace aurora::test_cases::utest_demo {

AURORA_TEST_CASE(button_click_smoke) {
    bool clicked = false;
    auto env = test::init_headless(320, 240);            // 无头环境（确定性，无需 GUI 后端）
    auto *b  = button(*env.root_widget, "Go", {}, [&]{ clicked = true; });
    test::pump(env);                                     // 推进一帧：mount + layout
    test::expect_text(env.root, "Go");                   // 断言树中存在含该文本的控件
    test::expect_tree_contains(env.root, "Button");
    test::expect_count(env.root, "Text", 0);
    test::expect_visible(env.root);
    test::tap(env, *b);                                  // 在控件中心合成 press + release → 触发 on_click
    AURORA_TEST_CHECK_TRUE(clicked);
    // type_text(env, <已聚焦的 TextInput>, "abc");       // 逐字符喂入已聚焦输入控件
}

}  // namespace aurora::test_cases::utest_demo
```

富格式文本化：`dump_tree_rich(node)`（`include/aurora/widget/inspect.h`）输出 `#id` / `bounds` / `visible` / `text` / `style` / `listeners` 及 `├─ └─` 树形符，供 AI 断言 / diff / 定位。给节点命名：`node.set_id("my-id")`。

---

## 25 控件样式定制与继承

全部交互控件遵循统一的可定制性契约（主题回退 + 状态反馈 + protected 绘制分阶段钩子），完整定义见 [`specification/04-widget.md`](specification/04-widget.md#4-控件可定制性契约) §4。

**链式样式定制（组合方式）**：

```cpp
// Outlined 风格按钮：透明背景 + 描边 + 自定义悬停/按下色 + 最小尺寸
auto btn = au::Button("Save");
btn.set_color(au::colors::AURORA_TRANSPARENT)
   .set_on_color(au::Color{ 0, 90, 200, 255 })
   .set_border_color(au::Color{ 0, 90, 200, 255 }).set_border_width(1.5f)
   .set_hover_color(au::Color{ 0, 90, 200, 24 })   // 不设则由背景色自动调暗
   .set_min_width(96.0F).set_min_height(36.0F);

// 步进滑块 + 自定义轨道 / 滑块；active_color 不设则跟随主题 primary
auto sl = au::Slider();
sl.set_range(0, 100).set_step(5).set_track_height(8.0F).set_thumb_size(22.0F);

// 密码输入框：掩码 + 限长 + 提交回调
auto pwd = au::TextInput();
pwd.set_placeholder("Password").set_obscure_text(true).set_max_length(32)
   .set_on_submit([](const std::string &v) { /* login */ });
```

**继承方式（单点覆盖绘制阶段）**：

```cpp
// 自定义滑块外观的 Slider：只改滑块，轨道 / 填充沿用基类
class DiamondSlider : public au::Slider {
  protected:
    auto paint_thumb(au::Painter &p, const au::Rect &bounds,
                     const au::Rect &track, au::Color c) -> void override {
        const float cx = track.origin.x + value_fraction() * track.size.width;
        const float cy = bounds.origin.y + bounds.size.height * 0.5f;
        p.fill_rounded_rect({ { cx - 6.0F, cy - 6.0F }, { 12.0F, 12.0F } }, 3.0F, c);
    }
};

// 自定义背景的 Button：只改背景（如渐变），文字 / 边框 / 状态色逻辑不变
class GradientButton : public au::Button {
  protected:
    auto paint_background(au::Painter &p, const au::Rect &b, au::Color bg) -> void override {
        p.draw_linear_gradient(b, b.origin, { b.right(), b.bottom() },
                               { bg, bg.shaded(0.7f) }, { 0.0F, 1.0F });
    }
};
```

**可用钩子速查**：Button `resolve_background` / `resolve_text_color` / `paint_background` / `paint_border`（收本帧生效色与线宽，`Outlined` 档的主题描边已由 `on_paint` 解算） / `paint_label`（首个 `Rect` 是标签盒：无图标槽时即按钮区域）；Slider `paint_track` / `paint_active_track` / `paint_thumb`；Switch `paint_track` / `paint_thumb`；ProgressIndicator `paint_track` / `paint_fill`；RadioGroup `paint_option`；SpinBox `paint_box` / `paint_value` / `paint_arrows`；Dropdown `paint_box` / `paint_item`；TabBar `paint_tab`；SegmentedControl `paint_segment`；Chip `paint_background` / `paint_content`；TextInput `paint_frame`。

状态色派生用 `Color::shaded(k)`（调暗）与 `Color::with_alpha(a)`（淡色底）。

---

## 26 常见坑

- **链式调用必须用 `std::move`**：`std::move(au::Text("x").font_size(14))`。链式返回基类引用会丢失派生类型，直接进 `Node` 会切片。
- **多数情况无需写 `Node{...}`**：`Node(W&&)` 是非 explicit 转换构造函数，值类型控件（`au::Text{...}`、`au::Column{...}`、`std::move(w)` 等）可隐式转为 `Node`。仅当两分支类型不同的 `?:` 三元、或 `std::make_shared<Widget>(...)` 这类需连续两次用户转换的场景，才显式包 `Node{...}`。
- **`ImageView` 而非 `Image`**：`au::Image` 是解码后的像素数据，`au::ImageView` 是控件（序列化类型名为 `Image`）。
- **强类型尺寸**：`width(au::px(100))` 合法；`width(100)` 编译失败（无 `Length(int)` 隐式转换）。
- **子类新增与基类同名方法会静默 override 基类虚函数**：新增方法前须确认基类中不存在同名虚函数。

> 状态选择指南（`State` / `ReadOnlyState` / `computed` / `effect`）与生命周期速查见 [`CONCEPTS.md`](CONCEPTS.md#2-状态作用域决策树) §2。

---

## 27 调试能力（真实后端 DEBUG）

真实后端的运行时画面与状态抓取能力，弥补 golden 测试只能覆盖 `HeadlessSurface` 的盲区。全部门控 `AURORA_ENABLE_DEBUG`（Debug / RelWithDebInfo 自动注入，Release / MinSizeRel 不注入）；头经 `aurora/aurora.h` 暴露，消费端调用始终可编译，关闭时 API 返回 `disabled` / `{"available":false,...}`，**零开销**。

开启 `AURORA_BUILD_INSPECTOR_SERVER` 时，下列能力经 `InspectorServer` 的 `/api/debug/*` REST 端点远程暴露（§22.2）。

### 27.1 帧缓冲 / 真实窗口截图

```cpp
au::debug::set_output_directory("./debug_shots");   // 相对文件名落入此目录；空串复位默认 ./aurora_debug
au::debug::capture(surface, "frame.png");           // 软件帧缓冲 → ./debug_shots/frame.png
au::debug::capture(surface, "win.png",
                   au::debug::CaptureSource::OnScreenWindow); // 真实屏幕窗口（含标题栏）
// 显式带目录的路径原样使用（不落入输出目录）
au::debug::capture(surface, "/abs/path/frame.png");
```

`OnScreenWindow` 在 Wayland / Headless 不支持。Release（`AURORA_ENABLE_DEBUG=OFF`）下 `capture` 返回「不支持」错误，不写盘。

### 27.2 可视化调试叠层

```cpp
au::debug::set_flags({
    .layout_guides       = true,  // render box 边框 / 对齐参考
    .relayout_boundaries = true,  // 重排边界框（复用 Widget::is_relayout_boundary()）
    .layer_borders       = true,  // 离屏缓存层（含 cache_layer() 修饰）边框
    .repaint_highlight   = true,  // 本帧实际重绘的控件循环色高亮
    .overdraw            = true,  // 控件粒度过度绘制热力图
});
au::debug::set_flags({});         // 全部复位为 false
```

叠层由 `Window::present_root` 在全树 `paint` 之后统一绘制（**不侵入** `Widget::paint`，避免 Display List replay 漏画）；任一 flag 开启才进入叠加分支。Release 下 `set_flags` 为 no-op、`any_flag_enabled()` 恒 false。

### 27.3 控件拾取

```cpp
auto res = au::debug::widget_picker(root_widget, root_bounds, au::BuildContext{}, au::Point{ x, y });
if (res.hit) {
    for (auto &node : res.chain) { /* node.type_name, node.bounds —— chain[0]=根，末元素=最深命中控件 */ }
}
```

`root_widget` 须为**非 const** `Widget&`（命中测试经 `hit_test_chain` 进入各控件非 const 虚函数链）；`root_bounds` 为根全局盒（通常 `Rect{Point{0,0}, surface.size()}`），`Point{x,y}` 取窗口逻辑 dp。Release 下返回 `{ {}, false }`。

### 27.4 运行时信息导出（JSON）

```cpp
au::Json tree = au::debug::widget_tree(root_node);        // 控件树完整结构
au::Json perf = au::debug::perf_snapshot();               // FPS / 帧时间 / 掉帧 / PerfLog 快照
au::Json tl   = au::debug::frame_phase_timeline(64);      // layout/paint/present 相位均值 + 近帧 + ASCII flamegraph
au::Json why  = au::debug::why_trace(64);                 // 重排 / 重绘因果链（propagated 区分根因与父链传播）
au::Json dg   = au::debug::diagnostics();                 // 运行时诊断只读快照
au::Json st   = au::debug::surface_state(surface);        // Surface 状态
```

上述均为 `aurora::debug` 门面对既有引擎（`Inspector` / `FrameStats` / `PerfLog` / `Diagnostics`）的**薄封装 / 聚合**，生产子系统留原地、公共契约不变。Release 下各 API 返回 `{"available":false, "reason": ...}`。

### 27.5 渲染纯度守卫

`Widget::paint()` 首行自动挂接渲染纯度检查：进入 paint 时 `g_paint_depth` 深度计数器 +1，paint 结束后归零。`current_timestamp()` 等全局可变时钟访问器内建 `AURORA_ASSERT(!g_paint_depth)` 守卫——若控件在 `on_paint` 中读取全局时钟（反模式：让绘制结果依赖每帧时刻，破坏脏区重绘与 Display List 录播一致性），**Debug 构建立即触发断言**。

```cpp
// ❌ 反例（Debug 下断言触发）：在 on_paint 内读全局时钟
auto MyWidget::on_paint(au::Painter &p, const au::Rect &r, const au::BuildContext &ctx) -> void {
    uint64_t now = current_timestamp();   // 绘制结果随每帧时刻变化 → 脏区 / 录播失真
    p.fill_rect(r, color_with_alpha(now % 255));
}

// ✅ 正例：时间源由外部帧驱动，on_paint 只负责绘制
auto MyWidget::on_paint(au::Painter &p, const au::Rect &r, const au::BuildContext &ctx) -> void {
    p.fill_rect(r, ctx.theme().accent);
}
```

纯度机制全程 `AURORA_ENABLE_DEBUG` 门控：Release 构建编译剥离，零运行时开销。

### 27.6 调试 API 目录（自动生成）

`aurora::debug` 命名空间下的全部公共自由函数由 `cmake/aurora_gen_debug_api.cmake` 从声明源 [`debug_api.toml`](debug_api.toml) 自动生成到 `aurora_api.json` 的 `"debug"` 段（**单一权威目录**）。新增 / 改名调试函数时，**只改 `debug_api.toml`** 再重跑 configure：

```bash
cmake --preset ninja                                    # configure 阶段读 debug_api.toml → 更新 aurora_api.json 的 debug 段
python tools/check/check_gen_api_merge.py build         # 回归：损坏现有文件不截断、merge 保留其它段
```

生成器为 merge-only：读现有 `aurora_api.json` 的全部其它段（`widgets` / `enums` / `error_codes` / …），仅覆盖 `debug` 段写回；现有文件损坏时直接报错退出、绝不写空对象。`cmake/aurora_gen_error_codes.cmake` / `gen_api_tools` 亦已加固同样的防护并保留 `debug` 段。

### 27.7 运行时 feature 宏查询

编译期 feature 宏（后端 / 优化 / SIMD / 插桩 / 编解码）的取值已单点收口为运行时查询，**应用代码零 `#ifdef`**（需求 SPEC.PLATFORM.ZERO-IFDEF.001）：

```cpp
au::debug::FeatureFlags flags = au::debug::feature_flags();
if (flags.backend_glfw) { /* GLFW 后端已编译进库 */ }

au::Json j = au::debug::feature_flags_json();
// {"AURORA_BACKEND_WIN32": true, "AURORA_ENABLE_DEBUG": true, ...}  键 = 完整宏名
```

全配置可用（不受 `AURORA_ENABLE_DEBUG` 门控）；结果反映链接进来的 aurora 静态库的编译期取值。禁止再散写 `#ifdef AURORA_*` 探测能力——宏镜像只在 `src/aurora/debug/feature_flags.cpp` 单点维护。

---

## 28 自绘标题栏配方（TitleBar）

```cpp
au::WindowOptions opts;
opts.size  = au::Size{ 720, 480 };
opts.title = "文档";
opts.style.decoration = au::DecorationPolicy::Borderless;   // 移除系统标题栏，保留可拖拽缩放边框

au::TitleBar bar;
bar.set_title("文档")                                       // 主标题
   .set_subtitle("自动保存于 12:00")                         // 副标题（可选）
   .add_action({ "设置", []() -> void { /* … */ } })         // 动作区按钮
   .add_snap_action({ "左半屏", []() -> void { /* … */ } }); // 追加进 Snap 弹窗的自定义项

au::Node root = au::Column{
    au::Node{ std::move(bar) },                  // 标题栏置于首行
    au::Text{ "正文…" },
};
```

控制钮（最小化 / 最大化还原 / 关闭）、拖拽移动与双击最大化经 Environment 注入的 `WindowChrome` 服务自动生效（headless 下安全 no-op）；悬停最大化钮 ≥400ms 触发 Snap 动作弹窗。风格经 `TitleBarStyle` 三预设（`adwaita_dark()` / `adwaita_light()` / `windows_dark()`）或 `Surface::set_title_bar_style()` 调整。

`WindowChrome` 由 `Window::present_root` 在挂载根树时**自动注入根环境**，无需手动提供；子树控件在事件派发栈内经 `ctx.environment<WindowChrome>()` 同步取用：

```cpp
auto *chrome = ctx.environment<au::WindowChrome>();
if (chrome && chrome->valid()) {
    chrome->toggle_maximize();   // 经 Surface 驱动真实窗口动作（Wayland serial 时效约束：仅事件栈内调用）
}
```

**边缘缩放由谁承担随后端不同**：Wayland / X11 / Win32 上 `Borderless` 的缩放热区由应用自绘，拖拽须经 `chrome->begin_resize(edge)` 把按下交给 OS（Win32 回报 `HT*`、Wayland 发 `xdg_toplevel.resize`）；macOS 无此必要——该档落 `FullSizeContentView` 组合掩码，边缘缩放由原生窗框视图直接承担。本配方**当前不给控件级边缘命中测试**：`TitleBar` 只消费 `begin_move`，`begin_resize` 尚无调用方，跨后端的自绘缩放整链属未落地缺口（登记见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#41-decorationpolicy) §4.1「控件侧消费现状」）；需要该行为的形态请暂用 `ServerSide` 或 macOS 的 `Borderless`。

---

## 29 Timeline 编排（多段交错动画）

`TimelineSpec` 声明区间树（`sequence()` 子段首尾相接 / `parallel()` 同起点 / `staggered(时长, 间隔, 数量)` 交错糖），`build()` 自动计算各槽位归一化区间——无需手算 Flutter `Interval` 端点；`TimelinePlayer` 用单主控制器驱动全部轨道（槽位 → `Tween` → 目标 `State`）：

```cpp
au::State<double> slide{0.0}, fade{0.0};

auto tl = au::TimelineSpec::sequence()
              .add(0.3)                                        // 槽位 0：先滑入 0.3s
              .add(au::TimelineSpec::staggered(0.2, 0.05, 3))  // 槽位 1..3：3 项 0.2s 交错入场
              .build();                                        // 总时长 0.75s

au::TimelinePlayer player{tl};
player.track<double>(0, au::Tween<double>{0.0, 1.0}, slide);
player.track<double>(1, au::Tween<double>{0.0, 1.0, au::Curves::ease_out()}, fade);
player.attach(app.animator());   // app 为 au::Application（建窗见配方 2）；attach 后句柄可离开作用域
player.forward();                // 正放；到达终点触发一次 on_completed
player.on_completed([]() -> void { /* … */ });
```

要点：`reverse()` 从当前进度沿同一时间轴严格逆序镜像倒放；`stop()` / 方向切换都从当前进度续播（中断续播，手势接管的基础）；`reduce_motion` 开启时全轨道一步落端点（编排层零特判）；同槽位重复 `track` 覆盖前值；轨道目标 `State<T>` 为非拥有引用，必须比播放器存活更久。

## 30 拖动消除（Dismissible）

`Dismissible` 包住任意子树：水平 / 垂直拖出消除（跟手 1:1 映射 + 途中渐隐），松手按阈值（默认 0.5）裁决——过半程 spring 飞出并从树上摘除，未过半程 spring 回位（对标 Flutter `Dismissible`）：

```cpp
auto make_card = [](const char *label, bool custom_cb) -> au::Node {
    au::Text title{label};
    title.modifier.set(au::Modifier{}.size(280.0F, 56.0F));
    auto dis = std::make_shared<au::Dismissible>(au::Node{std::move(title)});
    if (custom_cb) {
        dis->on_dismissed([]() -> void { /* 覆盖默认摘除：删除列表数据后重建子树 */ });
    }
    return au::Node{dis};   // 未注册回调时：飞出后自动从最近 Container 祖先摘除并重排
};

au::Node root = au::Node{ au::Column({
    make_card("swipe me ->", false),
    make_card("custom callback", true),
}) };

au::Scene scene{ std::move(root) };
au::Application app{ std::move(scene), 520, 420 };  // 无头便捷构造；真实窗口见配方 2
app.run();  // spring 阶段由 Application 帧循环的 gesture tick 推进（跟手由指针事件驱动）
```

要点：构造第二参选主轴 `au::DragAxis::Vertical` 可纵向拖出；行程默认 200 逻辑 dp，首次布局后自动按主轴向尺寸校准（`travel_distance` 字段可手动覆写）；拖动 / 飞出进行中该子树消费指针事件，父级不响应点击；`progress()` / `is_animating()` 供诊断与联动绑定。可编译样例见 `examples/demos/demo_dismissible.cpp`。

---

## 31 命令系统（命令注册 + 三源统一 + 命令面板）

`CommandRegistry`（`commands.h`）是命令的**唯一真源**：`bind_shortcuts()` 把它投影到快捷键表、`to_menu_items()` 投影到菜单数据层，`CommandPalette`（`widget/command_palette.h`）是第三个消费方。同一动作只定义一次，启用条件与「无动作体」判定单点生效。

```cpp
#include "aurora/aurora.h"

using namespace au;

au::Command greet;
greet.id = "demo.greet";
greet.title = "Say Hello";
greet.icon = "chat";
greet.category = "Demo";
greet.default_binding = au::KeyCombo{au::ModifierKey::Control, au::KeyCode::H};  // 默认快捷键（可选；Control 读作平台主修饰键：Windows/Linux 为 Ctrl、macOS 为 ⌘）
greet.action = []() -> void { /* 执行体 */ };

au::Command unavailable;
unavailable.id = "demo.unavailable";
unavailable.title = "Unavailable Action";
unavailable.when_label = "never";                                    // 仅展示 / 序列化标签，不参与求值
unavailable.enabled = []() -> bool { return false; };                // 运行期启用条件（空 = 恒启用）

app.commands().add(std::move(greet));
app.commands().add(std::move(unavailable));
app.commands().bind_shortcuts(app.shortcuts());  // ① 默认快捷键接入（必须显式调用一次）

// ② 菜单投影：交给 MenuBar 的数据层
for (const au::MenuItem &item : app.commands().to_menu_items()) {
    // item.label / item.icon / item.shortcut_text / item.enabled / item.on_click
}

// ③ 命令面板：主修饰键+K 唤出（macOS 为 ⌘K），模糊检索 + ↑/↓ 导航 + Enter 执行
auto palette = std::make_shared<au::CommandPalette>(&app.commands());
app.shortcuts().add(au::KeyCombo{au::ModifierKey::Control, au::KeyCode::K},  // Control = 平台主修饰键
                    [palette]() -> void { palette->toggle(); });
// 面板须进 widget 树（例如 `Stack{ content, palette }` + `StackFit::Expand`）才会渲染与参与命中。
```

要点：`bind_shortcuts()` 必须**显式**调用（`run()` 不会自动绑定，否则 `run()` 之后注册的命令会静默失效），且面板的 Esc / ↑ / ↓ 键位依赖它——未接线时面板仍可鼠标操作与 Enter 执行，但键盘导航不可用并会记一条 WARN。`invoke(id)` 求值启用条件后才执行，未启用 / 无 `action` 时返回 `false` 而不静默成功；`remove(id)` / `clear()` 会**连带撤销**对应的快捷键绑定。检索用 `command_fuzzy_score`（不区分大小写的子序列匹配，词首命中与连续命中加权），与 MCP `list_commands` 工具共用同一打分与排序，故 AI 侧检索次序与面板一致。`to_json()` 产出 `{"commands":[…]}` 自描述信封供 AI 工具面枚举。这里的快捷键是**应用内**的（需窗口有焦点、经键盘派发命中）——若需要**应用无焦点时也触发**，用 OS 级全局热键（§43），不要把本节的绑定当全局热键用。`Control` 申报按**平台主修饰键**读：Windows / Linux 为 Ctrl、macOS 为 ⌘（折算口径见 [`specification/05-event-navigation.md` §2.2](specification/05-event-navigation.md#22-具体事件)），故 macOS 上物理 Ctrl 与 ⌘ 在应用内组合键中不可区分；OS 级热键按物理位申报，要 ⌘ 就写 `Meta`。可编译样例见 `examples/demos/demo_command_palette.cpp`。

---

## 32 多窗口

一个 `Application` 可同时驱动多个窗口：每个窗口是一个 `WindowHost`（自带 `Scene` + `FocusManager` + 帧统计），由**单一帧循环**统一驱动，**焦点与捕获不跨窗口**。

```cpp
#include "aurora/aurora.h"

using namespace au;

auto main() -> int {
    enable_dpi_awareness();  // 必须在建窗前

    auto pings = State<int>{0};  // 共享状态：多窗口共用一个来源即可
    auto ping_label = computed([pings]() -> LocalizedString {
        return LocalizedString{"pings = " + std::to_string(pings.get())};
    });
    auto root = Column({
        Text{"Main window"},
        Text{TextProps().set_content(ping_label)},
        Button{ButtonProps().set_label("Broadcast")},
    });

    WindowOptions opts;
    opts.size = Size{.width = 800.0F, .height = 600.0F};
    opts.title = "Main";
    auto win = create_native_window(opts);
    if (!win) {
        return -1;
    }

    Application app{Scene{std::move(root)}, std::move(win.value()), opts};

    // 跨窗通信：`bus()` 承载**一次性通知/命令**；共享**状态**直接传同一枚 State 句柄。
    auto sub = app.bus().on<std::string>([](const std::string &msg, WindowId from) -> void {
        AURORA_LOG_INFO("demo", "msg from window ", from, ": ", msg);
    });
    (void)sub;  // RAII：保持存活即订阅，离开作用域自动取消

    // 追加独立顶层窗口（Auxiliary：关闭只影响自己）。
    WindowOptions aux_opts;
    aux_opts.size = Size{.width = 480.0F, .height = 320.0F};
    aux_opts.title = "Auxiliary";
    aux_opts.role = WindowRole::Auxiliary;
    if (auto aux = create_native_window(aux_opts)) {
        Node aux_root = Column({
            Text{"Auxiliary window"},
            Text{TextProps().set_content(ping_label)},
        });
        (void)app.open_window(std::move(aux.value()), Scene{std::move(aux_root)}, aux_opts);
    }

    app.bus().post(std::string{"hello"}, app.main_window());
    app.run();  // 默认 ExitPolicy::LastWindowClosed：关掉最后一个窗口即退出
    return 0;
}
```

要点：

- **角色与退出策略**：`WindowRole{Main, Auxiliary, Transient}` 决定连带关闭（`Transient` 随 `owner` 关闭）；`ExitPolicy{LastWindowClosed（默认）, MainWindowClosed, ExplicitOnly}` 决定何时结束 `run()`，`quit()` 在任何策略下都生效。
- **模态与父子**：`WindowOptions` 的 `owner` + `modal = true` → 打开时建立 OS 层从属关系并**屏蔽 owner 输入**，关闭后自动恢复；无需焦点陷阱（焦点本就不跨窗）。
- **每窗口 DPI / 显示器 / z 序**：`WindowHost::display_id()` / `move_to_display(id)` / `raise()` / `focus_window()`；DPI 变化由后端上报并触发整帧重排重绘。
- **几何持久化**：`preferences::Preferences` + `WindowOptions::persist_id`，`app.set_window_geometry_store(&prefs)` 之后**打开自动恢复、关闭自动保存**（非法/越界几何自动回退默认布局）；窗口组用 `prefs.group("windows")` 分组建键。
- **调试枚举**：`InspectorServer::set_window_ids_getter(...)` 注册后 `GET /api/windows` 可枚举全部窗口 id。
- 可编译样例见 `examples/demos/demo_multi_window.cpp`。

---

## 33 图表控件

五图（`BarChart` / `LineChart` / `Sparkline` / `PieChart` / `ScatterChart`）均为「`XxxProps` 属性 + `class Xxx : public LeafWidget, public XxxProps` + `defaults()`」形态；数据进序列化面，AI 可经 `aurora_api.json` schema + `from_json` 生成带真实数据的图表。五图的 `XxxProps` 现在**全部**迁到属性单一声明形态（字段私有、只经 `set_<键>()` 写入、只经同名读件取值，契约见 [`specification/04-widget.md`](specification/04-widget.md#25-双模-api-与-props-约定) §2.5），写法见下面样例；**数组与结构体实参内部的指定初始化器不受影响**（`PieSection` / `ChartSeries` / `ChartAxisSpec` / `ChartLegendSpec` / `ScatterSeries` / `ChartPoint` 本身仍是聚合类型）。

```cpp
#include "aurora/aurora.h"

using namespace au;

auto main() -> int {
    BarChart chart{BarChartProps()  // 已迁形态：链式装入，一行一次整值表态
                       .set_series({ChartSeries{.name = "cpu",
                                                 .values = {12.0, 18.0, 9.0, 24.0},
                                                 .color = Color{0x2D, 0x9B, 0xFD, 255}},  // 元素内仍是聚合写法
                                      ChartSeries{.name = "mem", .values = {8.0, 10.0, 14.0, 12.0}}})
                       .set_categories({"Mon", "Tue", "Wed", "Thu"})
                       .set_legend(ChartLegendSpec{.visible = true, .position = LegendPosition::Top})};
    chart.set_stacked(true);  // 分组并排 / 堆叠切换（链式 setter）
    chart.on_point_tapped = [](int si, int pi) -> void {  // 回调旁挂，不进序列化面
        AURORA_LOG_INFO("chart", "tapped series ", si, " point ", pi);
    };

    PieChart donut{PieChartProps()  // 已迁形态：链式装入，扇区数组按整值表态
                       .set_sections({PieSection{.name = "mobile", .value = 45.0},
                                      PieSection{.name = "desktop", .value = 30.0},
                                      PieSection{.name = "tablet", .value = 15.0}})  // 元素内仍是聚合写法
                       .set_center_space_ratio(0.45F)  // > 0 ⇒ 环形
                       .set_show_percentage_labels(true)};

    LineChart trend{LineChartProps()
        .set_series({ChartSeries{.name = "latency", .values = {4.0, 6.0, 3.0, 8.0, 5.0}}})  // 元素内仍是聚合写法
        .set_show_dots(true)
        .set_axis_x(ChartAxisSpec{.tick_count = 4})};  // 已迁形态：链式装入，结构化行整值表态

    ScatterChart pts{ScatterChartProps()  // 已迁形态：链式装入，散点数组按整值表态
                        .set_series({ScatterSeries{.name = "samples",
                                                   .points = {ChartPoint{.x = 1.0, .y = 2.0},  // 元素内仍是聚合写法
                                                              ChartPoint{.x = 3.0, .y = 4.0}}}})};

    Sparkline spark{SparklineProps().set_values({4.0, 6.0, 3.0, 8.0, 5.0}).set_line_width(2.0F)};  // 已迁形态：链式装入

    Application app{Scene{Column{Node{chart}, Node{donut}, Node{trend},
                                 Node{pts}, Node{spark}}}};
    return app.run();
}
```

要点：

- **数据进序列化面**：`series` / `sections` / `values` / `points` 都是属性键（值经 `to_json` / `from_json` 往返，畸形元素逐项跳过、绝不抛异常）；交互回调（`on_point_tapped` / `on_section_tapped`）是 `std::function` 成员，**不进序列化面**，Inspector PUT 与 `from_json` 都不会重建它们。
- **取色三级优先**：系列显式 `color` > `Theme` 命名令牌 `chart.palette.N`（N = 系列序号取模 8）> 内置 Material 风 8 色板（`chart_palette(i)`）。
- **轴域与命中同源**：渲染、刻度、hover 命中都消费同一份 `LinearScale` / `BandScale`，不要各算一遍；`axis_x`/`axis_y` 的 `min`/`max` 显式指定即锁定域，否则按数据 nice 化（含 0 基线由 `include_zero` 控制）。
- **绘制不得越出 `bounds`**：控件自身的绘制越界不会被擦除（残影），脏区按 `Widget::dirty_bounds()`（= 自身绘制盒 ∪ 盒外装饰，基类统一焦点环即靠此外扩）标记；悬浮值框 / 十字准线 / 百分比标签都按可用区夹取或翻转。
- **无头渲染 golden**：`render_to_png` 无 `Application` ⇒ `Animator::current() == nullptr` ⇒ grow-in 动画进度恒为 1（终态），故 golden 基线稳定可复现。
- 可编译样例见 `examples/demos/demo_bar_chart.cpp` / `demo_line_chart.cpp` / `demo_pie_chart.cpp` / `demo_scatter_chart.cpp` / `demo_sparkline.cpp`；控件契约见 [`specification/04-widget.md` §3.8](specification/04-widget.md#38-图表控件)，矢量原语（`Polyline` / `Sector`）见 [`specification/03-layout-render.md` §8.1](specification/03-layout-render.md#81-painter)。

---

## 34 基线对齐（CrossAxisAlignment::Baseline）

`Row` 内各子项按**首行文本基线**对齐：不同字号的文字、图标、按钮同行时视觉下沿不再参差。几何契约见 [`specification/03-layout-render.md`](specification/03-layout-render.md#38-交叉轴对齐) §3.8。

```cpp
#include "aurora/aurora.h"

using namespace au;

auto main() -> int {
    // ① 不同字号：小字号整体下移，首行基线共线。
    Row mixed;
    mixed.add(Node{Text{"12pt"}.font_size(12.0F)});
    mixed.add(Node{Text{"28pt"}.font_size(28.0F)});
    mixed.set_cross_axis_alignment(CrossAxisAlignment::Baseline);
    mixed.set_gap(12.0F);

    // ② 无基线子项（如图标：任何未覆写 baseline_distance 的控件）按 CSS 式合成基线 =
    //    自身交叉轴底边参与对齐，不会 assert 崩溃。
    Column icon;  // Column 无基线钩子 ⇒ nullopt
    icon.modifier.set(Modifier{}.size(20.0F, 20.0F).background(Color{37, 99, 235, 255}));

    // ③ 内边距与按钮：Modifier 的内边距把内容盒下移，容器会补入该位移；
    //    Button 的钩子与 paint_label 同源（标签居中偏移 + ascent）。
    Row with_button;
    auto padded = Text{"padded"};
    padded.modifier.set(Modifier{}.padding(10.0F));
    with_button.add(Node{padded});
    with_button.add(Node{Button{"OK"}});
    with_button.set_cross_axis_alignment(CrossAxisAlignment::Baseline);

    Application app{Scene{Column{Node{mixed}, Node{icon}, Node{with_button}}}};
    return app.run();
}
```

要点：

- **仅水平主轴有意义**：`Column` 的交叉轴是水平的，`Baseline` 在 `Column` 上按 `Start` 处理，并每实例发一次 `Diagnostics::degraded`（不逐帧刷屏）。
- **无基线子项宽容降级**：钩子返回 `std::nullopt` 即走合成基线（自身底边）；全部子项都无基线时整体退化为 `End` 对齐。
- **自定义控件接入**：覆写 `Widget::baseline_distance(const BuildContext &) const -> std::optional<float>`，返回**内容盒顶 → 首行基线**的距离（含自身内边距/居中偏移）；**不要**在其中做整像素 `floor` snap——容器按 `max_above - baseline` 定位后，绘制侧 pen_y 的 ascent 与之相消，各子项实绘基线才能像素一致。
- **可编译样例**：`examples/demos/demo_baseline.cpp`。

---

## 35 滚动位置保存/恢复

滚动容器的位置默认随控件销毁而消失（标签页切换、详情页返回、热重载、进程重启）。给容器一个 `restore_key` 即接入 `app::ScrollStorage`：重建或重启后回到原位置。

```cpp
#include "aurora/app/scroll_storage.h"
#include "aurora/preferences/preferences.h"
#include "aurora/aurora.h"

using namespace au;

auto main() -> int {
    // ① 绑定持久化后端（文件模式 = 跨进程；内存模式 = 仅会话内）。
    auto &prefs = preferences::Preferences::instance("app");
    ScrollStorage::instance().attach(prefs);

    // ② 容器声明 restore_key：同 key 的新实例会恢复位置（不同 key 互不干扰）。
    auto list = std::make_shared<LazyList>(
        1000, [](int i) -> Node { return Node{Text(std::to_string(i))}; }, 48.0F);
    list->set_restore_key("feed");

    // ③ 位置变化（滚轮 / 拖拽 / set_scroll_offset）自动写回注册表。
    Application app{Scene{Node{list}}};
    const int rc = app.run();

    // ④ 退出前批量落盘（运行中亦可随时 sync + flush）。
    ScrollStorage::instance().sync();
    (void)prefs.flush();
    ScrollStorage::instance().detach();
    return rc;
}
```

要点：

- **四个控件同一契约**：`Scroll` / `LazyList` / `LazyRow` / `GridView` 都支持 `restore_key`（空 = 不参与）；恢复只在**首次可滚动布局**生效一次，用户主动滚动不会再被回拉。程序化跳转另有 `Scroll::set_offset(offset) -> bool`。
- **写回是内存操作**：滚动帧只更新内存 map（零 JSON / 零磁盘），`sync()` 批量写穿 `Preferences` 内存，落盘时机由 `flush()` 决定——与窗口几何持久化同一哲学。
- **多窗口不串味**：`WindowHost::render_frame` 每帧建立本窗口作用域（键 = `scope + 0x1f + key`）；无头 / 无宿主路径退化为全局单桶。
- **重复键**：同一 `restore_key` 被两个控件认领时按「后写覆盖」工作并在认领路径提示一次（不在滚动热路径刷屏）；确需两处独立记忆请用不同 key。
- **可编译样例**：`examples/demos/demo_scroll_restore.cpp`。

---

## 36 列表拖拽重排

需要用户手动排序的列表（任务、播放队列、仪表盘卡片）用 `ReorderableList<T>`：按住条目拖动换位，跟手 + 其余项实时让位 + 松手弹簧落位，数据顺序由控件自己改写。

```cpp
#include "aurora/widget/reorderable_list.h"
#include "aurora/aurora.h"

using namespace au;

auto main() -> int {
    auto items = State<std::vector<std::string>>{
        std::vector<std::string>{"需求评审", "接口联调", "写回归用例"}};

    auto list = std::make_shared<ReorderableList<std::string>>(
        items,
        [](const std::string &value, int index) -> Node {
            auto row = std::make_shared<Row>();                 // 条目自带背景与内边距
            row->modifier.set(Modifier{}.background(pal::AURORA_SURFACE, 6.0F).padding(10.0F));
            row->add(Node{Text(value)});
            return Node{std::shared_ptr<Widget>(row)};
        },
        8.0F);
    list->set_drag_handle(true);   // 条目含可点击控件时**必须**：手柄带留给列表（见下）

    // 数据已由控件改写，这里只做持久化 / 派生状态刷新。
    list->set_on_reorder([items](int from, int to) -> void {
        save_order(items.get());   // from → to（下标均为改写后的语义）
    });

    auto viewport = std::make_shared<Column>();                 // 给明确高度 ⇒ 列表按父约束取视口
    viewport->modifier.set(Modifier{}.size(360.0F, 420.0F));
    viewport->add(Node{std::shared_ptr<Widget>(list)});

    Application app{Scene{Node{viewport}}};
    return app.run();
}
```

要点：

- **控件改写数据**：松手落位后控件把 `State<std::vector<T>>` 旋转到新顺序再触发 `on_reorder(from, new_index)`；宿主要复用顺序请读 `items.get()`，别在回调里再改一次（会重复换位）。程序化重排用 `list->reorder(from, to)`，`to` 是**落位后的最终下标**。
- **手柄带 vs 整项拖**：条目若自带 `Clickable` / `Button`，其 Press 会被子项消费（冒泡 stop-on-handled），列表收不到按下 ⇒ 只能 `set_drag_handle(true)`（右侧 48dp 手柄带由列表自留）；条目是纯展示（`Row`/`Text`，无点击）时整项可拖（默认）。
- **落位与让位**：让位是**绘制期偏移**（`Node::bounds` 不动，命中链同步补偿），松手 spring 落位后才提交数据；`reduce_motion` 下直接落位。换位判定带 ±2dp 滞回。
- **近边缘自动滚动**：被拖项进入视口上下 `auto_scroll_threshold`（默认 48dp）带内按比例滚动，且滚动量吃进跟手位移（被拖项屏幕位置守恒）；拖拽期间滚轮被吞。
- **虚拟化列表不重排**：长列表请用 `LazyList`（只读滚动）；重排是全量实例化（适合 <500 项）。
- **键盘也能排**（默认开启，无需接线）：Tab 焦点进列表（光标落在**首个可见项**，不改滚动位置），`↑`/`↓` 移光标、`Home`/`End` 跳首尾、`Space`/`Enter` 抓取与落位、`Esc` 取消；落位走同一条 `reorder` 通道，故 `on_reorder` 与数据改写和拖拽完全一致。四个节点（位置/抓取/落位/取消）各播报一次给读屏，文案按 `aurora.reorder.*` 五条规范名登记到 `default_catalog()` 即可本地化（未登记回落控件内英文串）。禁用或改开关用 `set_keyboard_reorder(false)`，观测点 `keyboard_index()` / `is_keyboard_grabbed()`。
- **可编译样例**：`examples/demos/demo_reorderable_list.cpp`。

---

## 37 无障碍：让读屏读出你的界面

Aurora 的无障碍**默认在跑**——你不需要为「让 NVDA 读出界面」写任何接线代码。桥在首个读屏查询到达时才构造，无读屏在线时零开销（不建语义树、不发平台事件）。

### 37.1 开箱即得的默认行为

```cpp
au::State<double> volume{0.6};   // 可编辑模型：控件写回这里
au::State<bool> agreed{false};

au::Scene build_ui() {
    return au::Column{
        au::Text(au::TextProps().set_content("订单总额")),
        au::Button{au::ButtonProps().set_label("提交")},
        au::TextInput{au::TextInputProps().set_value("abc").set_placeholder("请输入")},
        au::Slider{volume},
        au::Checkbox{agreed},
    };
}

au::WindowOptions wopts;
wopts.title = "我的应用";
wopts.size = au::Size{ .width = 520.0F, .height = 420.0F };
auto win = au::create_native_window(wopts);
au::Application app{ build_ui(), std::move(win.value()) };
app.run();          // 读屏（讲述人 / NVDA / Inspect.exe）此时已能读出控件
```

跑起来后打开 Windows 自带的「讲述人」或 Inspect.exe，即可看到树形结构与各控件的 Name / ControlType / 可用 pattern。**角色、状态、取值域与文本都从控件自身读出**：

| 你用的控件 | 读屏看到 |
|:---|:---|
| `Button` | ControlType=Button，Name=标签文本，可用 `Invoke` 动作（读屏可「按下」它，走真实点击路径） |
| `TextInput` | ControlType=Edit，Name=placeholder，Value=当前文本，可用 `Value` 动作；选区 / 逐字导航经 TextPattern |
| `Slider` | ControlType=Slider，可用 `RangeValue`（可读写当前值、最小/最大/步长）与 `Value` |
| `Checkbox` / `Switch` | ControlType=CheckBox，状态位 `checkable` + `checked`，可用 `Toggle` |
| `Text` | ControlType=Text，Name=内容文本 |
| 图表族（`BarChart` 等） | ControlType=Image |
| `Scroll` | `Scroll` / `ScrollItem` pattern（含滚动到指定偏移） |

### 37.2 补一个可访问名

首选**声明式**接口 `set_accessibility_label()`——它与布局无关、可链式调用、随 props 序列化往返，
适用于任何控件（尤其是没有内置文字的 `Checkbox` / `Switch` / `Slider` / 纯图形按钮）：

```cpp
au::Slider volume;
volume.set_accessibility_label("音量");        // 读屏念「音量 60%」而非无名

au::Column{
    au::Text{"音量"},                          // 纵向堆叠的标签不会被自动关联
    au::Slider{}.set_accessibility_label("音量"),   // ⇒ 在此显式声明
};
```

空串 = **撤除**声明（回落下面的回退链），不是「把名字设为空」。同名重复设置不重复上报，
名字真变化时上报 `AccessibilityEventKind::NameChanged`，三桥在下次投影发出 Name 属性变更。

只有当**控件自带**的可读文本需要参与覆写（自定义控件、可见文字不是合适读法）时才子类化覆写钩子：

```cpp
class IconButton : public au::LeafWidget {
  public:
    [[nodiscard]] auto accessibility_label() const -> std::string override { return "关闭"; }
    // ...
};
```

**名称回退链**（`a11y_tree.h`，与实现逐字同序）：

1. **引用式标签关联**：`set_labelled_by(key)` 指向同树内 `set_stable_key(key)` 的控件 → 用**它的**名字
   （对标 `aria-labelledby`；整树建完后由 `detail::apply_labelled_by_relations` 后置解析，见下）；
2. `explicit_accessibility_label()`（即 `set_accessibility_label()` 的声明）非空 → 用它；
3. `accessibility_label()` 覆写返回非空 → 用它（`Button` 取 label、`Text` 取内容…）；
4. 角色是 `Text` / `TextInput` → 用控件文本（`accessibility_text()`），再退到 `accessibility_value()`；
5. **兄弟标签关联**：同容器直接子节点中，与本控件**垂直重叠 + 水平相邻**（间隙 ≤ 12 DIP）且几何最近的
   `Text` / `RichText` / `Label` 兄弟，仅对 `Checkbox` / `Switch` / `Slider` 角色生效；
6. 否则看**唯一文本子节点**：子树里恰有 1 个 `Text` / `RichText` / `Label` 子节点时取它的标签。

> ⚠️ 第 5 条是**几何启发式**，两个方向都会漏：纵向堆叠（`Column { Slider, Text }`）不命中（判据要求同行），
> 未绘制/无父也不命中（宁可不念，也不猜错）。这正是 `set_accessibility_label()` 存在的理由——
> 布局无关、结果确定。

标签文案在别处（标题、表头、相邻说明）、或名字要随它动态变化时，用**引用式关联**——它是第 1 优先级，
压制显式声明与控件自带文案（与 ARIA 一致）：

```cpp
auto caption = std::make_shared<au::Text>(au::TextProps().set_content(au::LocalizedString{"季度汇总"}));
caption->set_stable_key("sum-caption");            // 对标 HTML `id`：宿主命名、跨重建不变

au::State<bool> checked{false};
auto agree = std::make_shared<au::Checkbox>(checked);
agree->set_labelled_by("sum-caption");             // 对标 `aria-labelledby`：名字是引用，非拷贝
                                                   // ⇒ caption 文案变了，agree 的读屏名跟着变
```

要点：① 键是**跨重建**身份，`runtime_id()`（`AccessibilityNode::id`）不是——重建后 id 全变而键不变，
所以引用只认键；② 引用方向任意（可指向树序更靠前的控件），链式（A→B→C）逐层解析，环与自引用在闭合处
断掉；③ 未命中、目标自身无名 ⇒ **保留本控件原名**并降级申报一次，绝不念空；④ 同树重名取先序第一个；
⑤ 三桥都吃这个解析结果：Windows 投 `UIA_LabeledByPropertyId`、浏览器投 `aria-labelledby`、
Linux 投 `GetRelationSet` 的 `LABELLED_BY` 与 `LABEL_FOR` 两向（签名 `a(ua(so))`；反向关系由
模型在快照同步时建的目标 → 引用方索引应答）；⑥ 跟随发生在下一次语义树投影，而投影是
惰性的——若目标经 `set_accessibility_label()` 改名会即时上报 `NameChanged` 触发投影，若只改 `Text`
自带文案则等下一次脏源（见 `01-core.md` §7.2 的动态性边界）。

### 37.3 描述状态与取值（自定义控件）

```cpp
class Rating : public au::LeafWidget {
  public:
    [[nodiscard]] auto accessibility_role() const -> au::AccessibilityRole override {
        return au::AccessibilityRole::Slider;   // 借用平台既有语义
    }
    [[nodiscard]] auto accessibility_label() const -> std::string override { return "评分"; }
    [[nodiscard]] auto accessibility_state() const -> au::AccessibilityState override {
        auto s = au::Widget::accessibility_state();   // 先取基类（含 focused）
        s.read_only = false;
        return s;
    }
    [[nodiscard]] auto accessibility_range() const -> std::optional<au::AccessibilityRange> override {
        return au::AccessibilityRange{ .min = 0.0, .max = 5.0, .step = 1.0, .value = value_ };
    }
    auto perform_accessibility_action(const au::AccessibilityActionRequest &req) -> bool override {
        if (req.action == au::AccessibilityAction::Value) {
            value_ = std::clamp(req.number, 0.0, 5.0);
            mark_needs_paint();
            return true;
        }
        return au::Widget::perform_accessibility_action(req);   // 其余交基类默认路由
    }
  private:
    double value_ = 0.0;
};
```

`perform_accessibility_action` 的**基类默认实现**把动作路由到真实事件路径（聚焦 / 点击 / 调用 / 滚动经 `EventDispatcher`），所以「读屏按下按钮」与「鼠标按下按钮」走同一条码路——不覆写即正确。

未覆写 `accessibility_role()` 的自定义控件恒为 `AccessibilityRole::Generic`（不按 `type_name()` 推断）；具按钮 / 滑块 / 列表等语义的自定义控件必须显式覆写返回对应角色（上面 `Rating` 即覆写为 `Slider`），派生控件未覆写时沿虚继承链继承父控件角色。

### 37.4 动态播报（toast / 异步结果）

焦点不变、取值不变的临时文本只会被忽略。用 `announce` 显式请求朗读：

```cpp
save_button.set_on_click([&] {
    const auto ok = do_save();
    save_button.announce(ok ? "已保存" : "保存失败，请重试");
});

// 无控件归属的全局提示（如后台任务完成）
au::notify_accessibility_announcement("导出完成，共 128 条", nullptr);
```

播报走**独立事件通道**，不经语义树 diff，因此不受「无焦点/取值变化」限制。对应平台映射：UIA `UiaRaiseNotificationEvent`（老系统回退 `LiveRegionChanged`）、macOS `announcementRequested`、AT-SPI2 `object:announcement`、Wasm `aria-live`。

### 37.5 排除装饰性控件

纯装饰的图形 / 分隔线不该被读屏逐个念出来。覆写 `accessibility_is_semantic()` 返回 `false` 即把它（及其标记含义）从语义树里摘掉：

```cpp
class Divider : public au::LeafWidget {
  public:
    [[nodiscard]] auto accessibility_is_semantic() const -> bool override { return false; }
};
```

无 label 的 `Image` 与「无名 + 无交互」的纯布局容器无需你动手：共享层已按同一规则把前者标记为非控件、把后者排除出内容视图（避免读屏不停念「pane」）。

### 37.6 想验证时用什么

| 手段 | 看什么 |
|:---|:---|
| **讲述人**（Win+Ctrl+Enter） | 端到端朗读体验；Tab 走焦点、空格/回车激活 |
| **Inspect.exe**（Windows SDK） | UIA 元素树、属性清单、可用 pattern；`FrameworkId` 应显示 `Aurora` |
| `tools/verify/win32_ua_live_probe` | 真机自动化验收：以 COM UIA 客户端（与读屏同路径）遍历控件视图并与期望表比对（见 [`specification/08-tooling.md`](specification/08-tooling.md#75-真机验收探针toolsverify) §7.5） |
| 单元测试 | 平台中立层：快照 / diff / 偏移映射 / 动作路由；`utest_a11y_*` 四个套件 |

### 37.7 常见坑

- **只读钩子别有副作用**：`accessibility_*()` 会在任意平台查询时刻被调用（可能远多于你的绘制次数），其间不要改控件状态、不要发布局请求、不要触发事件。
- **别把语义树当性能热点**：重建是**拉取式**的（平台查询到达才做全量重投影），不进帧循环；但若你有上千节点的大列表，请优先用虚拟化容器，别让读屏一次拉全量。
- **`runtime_id` 不是 `Node::id`**：前者是进程级原子自增的无障碍身份（构造时分配、生命周期恒定），后者是树内定位标识。桥用前者保证「同一控件跨事件可比」。

---

## 38 滚动增强：吸附分页 / 下拉刷新 / 吸顶头部 / 滚动驱动动画

轮播与卡片流要**整页对齐**、分组列表要**头部钉顶**、信息流要**下拉刷新**、视差与进度条要**跟着滚动偏移走**。这四件事共用同一套滚动内核（`ScrollSnap` + `ScrollGlide` + `ScrollEvent::remaining_y` + `offset_signal()`），不需要第三方组件。

### 38.1 整页翻页与条目吸附

```cpp
#include "aurora/aurora.h"

using namespace au;

// 整页：周期取视口高，配 Start / Center / End 对齐方位
au::Scroll pager{au::Node{build_pages()},
                 au::ScrollProps().set_snap_paging(true).set_snap_alignment(ScrollSnapAlignment::Start)};

// 条目吸附：按固定周期（= 行高 / 格高）收位，居中展示
auto list = std::make_shared<LazyList>(200, [](int i) -> Node { return Node{Text(std::to_string(i))}; },
                                       48.0F);
list->set_snap(ScrollSnap{.extent = 48.0F, .alignment = ScrollSnapAlignment::Center});
```

收位不是跳变：滚轮落点后 150ms easeOutCubic 短滑动收敛到对齐点（自驱动 `tick_gestures`，不占 `Animator`，但步长仍经 `scaled_frame_dt` 折算——`Animator::set_time_scale` 的缩放与冻结对它生效，见 [`specification/05-event-navigation.md` §6.2](specification/05-event-navigation.md#62-animator-与生命周期)）。程序化滚动用 `scroll_to(offset, animate)`（`LazyList` 另有 `scroll_to_item(index, animate)`），`animate = false` 即时落位；`set_offset` / `set_scroll_offset` 会**作废进行中的滑动**。观测点 `is_gliding()`。

### 38.2 下拉刷新

```cpp
auto scroll = std::make_shared<Scroll>(Node{build_feed()});
auto pull = std::make_shared<PullToRefresh>(
    Node{std::move(scroll)},
    PullToRefreshProps().set_threshold(64.0F).set_max_pull(128.0F));  // 子树是构造首参，属性链式

std::weak_ptr<PullToRefresh> weak_pull = pull;   // 回调可能晚于控件析构
pull->on_refresh([weak_pull]() -> void {
    fetch_remote([weak_pull]() -> void {
        if (auto p = weak_pull.lock()) {
            p->finish_refresh();                 // 收拢指示器；不调用则 spinner 常驻
        }
    });
});
```

指示器是覆盖层（顶部半透明带 + 弧线 spinner），不改布局盒、不推挤内容。`state()` / `pull_distance()` / `progress()` 供宿主联动（例如把 `progress()` 绑到文案或图标旋转）。

### 38.3 吸顶分组头部

```cpp
au::Scroll grouped{au::Node{au::Column{
    au::Node{au::StickyHeader{au::Node{au::Text{"今天"}}}},
    au::Node{message_row(1)},  // ...
    au::Node{au::StickyHeader{au::Node{au::Text{"昨天"}}}},
    au::Node{message_row(2)},  // ...
}}};
```

`StickyHeader` 正常参与布局（占自身高度、随内容滚），滚过视口顶部后由宿主按 pin 位压顶重绘；下一条头部逼近时把本条**顶出**（CSS `position: sticky` 同语义）。宿主为 `Scroll`（多个头部依次堆叠）或 `LazyList`（粘性项作为普通行实例化）。

### 38.4 滚动驱动动画与嵌套滚动

```cpp
auto scroll = std::make_shared<Scroll>(Node{build_hero()});

// 偏移信号：任何滚动通道（滚轮 / 拖拽 / 收位滑动帧 / 程序化）落位即发布
au::State<float> fade{1.0F};
auto drive = au::effect([&]() -> void {
    const float offset = scroll->offset_signal().get();   // effect 回调内读取即登记依赖
    fade.set(std::clamp(1.0F - offset / 200.0F, 0.0F, 1.0F));
});   // drive 持有即生效；离开作用域自动取消
```

嵌套滚动无需接线：滚轮判给**最近可滚动祖先**，内层滚到端点后未消费的量经 `ScrollEvent::remaining_y` 上冒给外层（故 `PullToRefresh{Scroll{...}}` 到顶即下拉、外层 `Scroll` 内嵌 `LazyList` 内层先滚）。路由细节见 [`specification/05-event-navigation.md`](specification/05-event-navigation.md#33-嵌套滚动协调滚轮余量上冒) §3.3。

要点：

- **吸附三属性同一套键**：`snap_extent` / `snap_paging` / `snap_alignment` 在 `Scroll` / `LazyList` / `GridView` 上语义与序列化一致（`LazyRow` 暂无吸附）；`snap_extent <= 0` 且非分页 = 关闭。
- **分页末尾停在整页对齐点**：剩余内容不足一整页时结果夹到 `max_scroll_offset`，不会停在半页。
- **`reduce_motion` 全程短路**：收位滑动、`scroll_to(…, true)`、下拉回弹在系统「减少动态效果」下直落端点，不产生中间帧（与 `Dismissible` / `ReorderableList` 一致）。
- **回调属运行时接线**：`on_refresh` 不进序列化，UI 重建 / 热重载后须重挂（`threshold` / `max_pull` 会随属性还原）。
- **可编译样例**：`examples/demos/demo_scroll_snap.cpp`、`examples/demos/demo_pull_to_refresh.cpp`、`examples/demos/demo_sticky_header.cpp`。

---

## 39 输入法组合输入（CJK / IME）

拼音 / 五笔 / 假名输入的本质是「有一段**还没定下来**的文字要显示，但不能进数据模型」。Aurora 把它收敛成一条事件 `TextCompositionEvent`：`preedit` 管显示，`committed` 管落字，`value()` 全程干净。

### 39.1 用现成文本控件：零接线

```cpp
#include "aurora/aurora.h"

using namespace au;

au::TextInput field{au::TextInputProps().set_placeholder("请输入姓名")};
field.on_changed([](const std::string &s) -> void { /* 只收到已上屏文本 */ });
```

`TextInput` / `RichTextEdit` 已内置：preedit 下划线 + 待转换选区高亮、组合光标落在候选插入点、preedit 参与宽度测量（组合中的中文会撑开输入框，不被裁切）、失焦自动取消未上屏的组合。**应用侧一行都不用写。**

⚠️ 「零接线」的前提是事件已抵达控件：`Application`（`WindowHost::dispatch`）与 `run_demo` 两个内置载体都转发了 `TextCompositionEvent`，**自行手写 `set_event_handler` 分发的载体必须补上这一支**——只认 `MouseEvent` / `KeyEvent` / `TextInputEvent` 的派发链会把组合事件静默丢掉，外在表现与「输入法失效」无异（真机排查见 `manual-test/11-widget.md` TC-WIDGET-013）。

### 39.2 自定义文本控件：两个钩子

```cpp
class MyEditor : public Widget {
  public:
    // ① 收组合态：先落 committed，再更新 preedit 显示态
    auto on_text_composition(TextCompositionEvent &e) -> void override {
        if (!e.committed.empty()) {
            insert_at_caret(e.committed);          // 上屏：唯一写数据模型的时机
        }
        preedit_ = e.preedit;                      // 空串 = 组合结束 / 取消
        preedit_cursor_ = e.cursor_index;          // preedit 内「码点」下标
        mark_dirty();
    }

    // ② 候选窗定位盒：preedit 光标处的零宽竖盒（窗口逻辑 dp）
    [[nodiscard]] auto composition_caret_bounds() const -> Rect override {
        return caret_box_in_window_coords(preedit_cursor_);
    }
};
```

只读 / 禁用的编辑器应**吞掉**事件（不落字、不显示 preedit），别让它半进半退。

### 39.3 无头测试里模拟一段拼音

```cpp
TextCompositionEvent e;
e.preedit = "你好";
e.cursor_index = 2;              // 码点，不是字节
e.sel_start = 0;
e.sel_end = 2;                   // 含尾；AURORA_NO_SELECTION = 无待转换选区
ti.on_text_composition(e);       // 组合期：preedit 显示，value() 不变
AURORA_TEST_CHECK_EQ(ti.preedit(), std::string{"你好"});
AURORA_TEST_CHECK_EQ(ti.value(), std::string{""});

e.preedit.clear();
e.committed = "你好";            // 上屏：value() 才落字
ti.on_text_composition(e);
AURORA_TEST_CHECK_EQ(ti.value(), std::string{"你好"});
```

完整三段序列（preedit → 候选替换 → 上屏）、`max_length` 截断、只读吞输入、失焦取消、preedit 参与测量均由 `tests/unit/utest_text_input.cpp` 守住。

### 39.4 真机验收（Win32 / X11 / Wayland）

```powershell
cmake --preset ninja                     # 如未配置
cmake -S . -B build -DAURORA_BUILD_VERIFY_TOOLS=ON   # 探针不在默认构建、也不进 CTest
cmake --build build --target aurora_verify_win32_ime
build\aurora_verify_win32_ime.exe --interactive
```

用微软拼音输入「你好世界」，目视：① preedit 带下划线且随拼音更新；② 候选窗出现在插入点旁而非屏幕左上角；③ 选字后只上一次屏；④ Esc 取消后无残留；⑤ 切走焦点再回来无半截拼音。

Linux 桌面同形（探针按后端条件构建，各跑各的）：

```bash
cmake -S . -B build -DAURORA_BACKEND_X11=ON -DAURORA_BACKEND_WAYLAND=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build --target aurora_verify_x11_ime aurora_verify_wayland_ime   # Wayland 探针另需协议门 AURORA_HAVE_WL_TEXT_INPUT=1
./build/aurora_verify_x11_ime --interactive       # 配 XMODIFIERS 用真实 XIM 进程组合
./build/aurora_verify_wayland_ime --interactive   # 需发布 text-input-v3 的合成器（KDE/mutter 级）
```

X11 自动段已覆盖焦点宣告往返与 XTEST 假键落字；Wayland 自动段覆盖 enable 判据与「合成器无 v3 ⇒ 零请求优雅降级」。两路的组合期内容（preedit/上屏）都需真实输入法进程，交 `--interactive`。

要点：

- **preedit 绝不进 `value()`**：数据模型、序列化与 golden 因此始终不含半截拼音；显示与测量走 `composed_text()`。
- **下标是码点**：`cursor_index` / `sel_*` 按码点折算，代理对不会被切半。
- **组合事件只到焦点控件**：不经命中链、不冒泡，故容器不会误吞。
- **只有 `Application` 驱动才有 IME**：裸 `Window` + `present_root` 没有任何事件处理器（连 Tab 焦点都不通），详见 [`06-app-platform/08-platform-shell-4.md`](specification/06-app-platform/08-platform-shell-4.md#85-输入法桥win32-imm32--x11-xim--wayland-text-input-v3) §8.5。
- **平台桥覆盖**：Win32（IMM32）、X11（XIM）、Wayland（text-input-v3，门 `AURORA_HAVE_WL_TEXT_INPUT`）与 macOS（`NSTextInputClient`）已接；GLFW / Wasm 仍只有契约——写了钩子也收不到事件，接线状态见 [`specification/05-event-navigation.md`](specification/05-event-navigation.md#24-输入法组合ime契约) §2.4。

---

## 40 命名记录仓储（Storage）

命名记录仓储：`id → Json / 原生二进制`，后端可插拔（Memory / Filesystem / SQLite），门面负责信封化、类型化、异步卸载与变更通知。

```cpp
#include "aurora/aurora.h"
using namespace aurora;
using namespace aurora::storage;

// 1) 默认文件系统后端（零依赖，始终可用）：每记录一个 JSON 信封文件
auto s = Storage::create(FilesystemOptions{.root = "C:/data/myapp_store"});
if (!s) { /* s.error() = StorageBackendUnavailable */ }
Storage &store = s.value();

// 2) JSON 记录 + 二进制记录（sidecar `<id>.bin`，零 base64 膨胀）
store.put("profile", Json{{"name", "ada"}, {"age", 36}});
auto profile = store.get("profile");        // Result<Json>
store.put("avatar", StorageBytes{std::byte{0x89}, std::byte{0x50}});
auto bytes = store.get_bytes("avatar");     // Result<StorageBytes>

// 3) SQLite 后端（需 CMake 开启 AURORA_ENABLE_STORAGE_SQLITE，默认 OFF）：真事务 + 内联 BLOB
#ifdef AURORA_ENABLE_STORAGE_SQLITE
auto db = Storage::create(SqliteOptions{.path = "C:/data/myapp.db"});  // 或 {.in_memory = true}
db.value().transaction([](Storage &tx) -> Result<void> {
    tx.put("k1", Json{1});
    tx.put("k2", Json{2});
    return {};                              // 返回错误 → 整体 ROLLBACK
});
#endif

// 4) 变更通知（主线程发射），Subscription RAII 退订
auto sub = store.on_change([](const StorageChange &ch) { /* ch.op / ch.id */ });
```

- **三后端契约统一**：Memory（内存，测试用，`Storage::create(std::make_unique<MemoryBackend>())`）/ Filesystem（默认）/ SQLite（可选编译），后端只认 `StorageRecord` 信封，见 [`06-app-platform/09-preferences-storage.md`](specification/06-app-platform/09-preferences-storage.md#92-storage) §9.2。
- **事务语义随后端**：SQLite 是真事务（BEGIN IMMEDIATE/COMMIT/ROLLBACK，嵌套并入外层）；Filesystem 顺序执行尽力而为，单条失败不撤销已完成的写。
- **类型化与迁移**：实现 `to_storage_json` / `from_storage_json`（或二进制版）的 `StorageStorable` 类型可直接 `put<T>` / `get<T>`，`version` 落后时自动走 `migrate_storage`。
- **异步**：`async_put` / `async_get` / `async_list` 等经 worker 线程卸载，返回 `Task<T>`。

---

## 41 命令行参数解析（cli）

`au::cli` 是声明表驱动的 argv 解析器：唯一的输入是一棵 `CommandSpec`，解析产出强类型取值，`--help` / `usage` /
`schema_json` 全部从同一份声明派生。零异常——一切失败经 `Result` + `cli-*` 错误码返回。

```cpp
#include <string>
#include "aurora/aurora.h"

namespace au = aurora;

auto build_spec() -> const au::cli::CommandSpec & {
    static const au::cli::CommandSpec ROOT = [] {
        au::cli::CommandSpec root;
        root.name = "gallery";
        root.about = "Aurora gallery tool";
        root.version = "1.0.0";  // 非空 -> 该层自动支持 --version
        root.options = {
            au::cli::OptionSchema{
                .long_name = "width", .short_name = 'w', .kind = au::cli::ValueKind::Int,
                .help = "Canvas width in px", .default_text = "800", .minimum = 1, .maximum = 8192,
            },
            au::cli::OptionSchema{
                .long_name = "tint", .kind = au::cli::ValueKind::Color,
                .help = "Overlay tint", .default_text = "#fff",
            },
            au::cli::OptionSchema{
                .long_name = "dry-run", .kind = au::cli::ValueKind::Bool, .arity = au::cli::Arity::flag(),
                .help = "Print only",
            },
        };
        root.positionals = {
            au::cli::PositionalSchema{
                .name = "SCENE", .kind = au::cli::ValueKind::String,
                .arity = au::cli::Arity::zero_or_more(), .help = "Scenes to render",
            },
        };
        return root;
    }();
    return ROOT;
}

auto main(int argc, char **argv) -> int {
    const au::cli::CommandSpec &root = build_spec();
    if (const auto checked = au::cli::validate(root); !checked) {
        AURORA_LOG_ERROR("gallery", "spec: ", checked.error().message);
        return 1;  // 声明表自身的错误，先于任何 argv 解析
    }
    const auto parsed = au::cli::parse(root, argc, argv);  // 程序名取 argv[0] 的 basename
    if (!parsed) {
        std::string detail = parsed.error().message;  // 用法错误：回显 token + 命令名
        if (!parsed.error().hint().empty()) {
            detail += " — " + std::string{parsed.error().hint()};  // 如 "Did you mean --width?"
        }
        AURORA_LOG_ERROR("gallery", detail);
        return 2;  // 用法错误
    }
    const au::cli::Invocation &invocation = parsed.value();
    if (invocation.shows_display()) {
        AURORA_LOG_RAW("gallery", invocation.display_text);  // --help / --version / 自标通道已预渲染
        return 0;
    }
    const au::cli::Arguments &args = invocation.arguments;
    const auto width = args.get<int>("width");
    if (!width) {
        AURORA_LOG_ERROR("gallery", width.error().message);
        return 1;
    }
    const std::string tint_text = args.values("tint").front().raw_text();  // 原文回显，默认值同样带原文
    AURORA_LOG_RAW("gallery", "scenes=", std::to_string(args.positionals().size()),
                   " width=", std::to_string(width.value()), " tint=", tint_text,
                   " dry=", args.flag("dry-run") ? "1" : "0", "\n");
    return 0;
}
```

同一份声明直接取项目强类型，不必先取字符串再手工 parse：

```cpp
const auto margin = args.get<au::Length>("margin");      // "25%"  -> Length{Fraction, 0.25}
const auto level  = args.get<au::LogLevel>("level");     // "wrn"  -> LogLevel::Warn
const auto ms     = args.get<std::int64_t>("timeout");   // "2s"   -> 2000（Duration 以毫秒计）
const auto tint   = args.get<au::Color>("tint");         // "#f00" -> Color
if (tint) paint(tint.value());                           // 失败只可能是跨类读取，错误在 Result 上可见
```

取值处有三个易混出口，语义各不重叠：

```cpp
args.count("verbose");            // -vv -> 2；默认值不计
args.explicitly_given("width");   // 区分「用户真写过」与「回落 default_text」
args.values("tag");               // 可重复选项的全部值——此处勿用 get<T>()，多值即 cli-arity-violated
args.rest();                      // `--` 之后的原始 token，未经任何转换
```

要点：
- **生命周期**：`Invocation` / `Arguments` 以指针借用声明表，不拷贝 `CommandSpec`，故声明表必须活得更久（全局 /
  `static` / 同作用域栈对象）。
- **展示请求是一等结果**：`Invocation::view` 取 `EarlyView::Help` / `Version` / `Schema`，文本已在 `display_text`
  预渲染，`shows_display()` 为真即打印后返回、不进业务。自己加一类出口只需给 `OptionSchema` 标 `early_view`
  （须是 `Arity::flag()` 的 `Bool`），不必改库。
- **`--help` 优先于报错**：必填项缺失时用户仍拿到说明书，不会被 `cli-missing-required` 顶回去。
- **短名可让位**：内建 `-h` / `-V` 是惰性注入，本层把短名用作它途时内建自动降级为仅长名（无需改名避让），
  `CommandSpec::builtins` 还能逐层关掉它们。
- **语法边界可枚举**：`--name=v` / `-w80` / `-w 80` / `-vf` 集群 / `--` 终止符成立；**前缀缩写不支持**，未知形态一律
  `cli-unknown-option`（`suggestion` 给 `Did you mean --width?`）。
- **变长选项是贪心 span**（`--tag a b c` 吞到下一个 `-` 为止），所以位置参数要写在它前面，或放到 `--` 之后。
- **退出码约定**属调用方：`0` 成功或说明书、`2` 用法错误、`1` 应用自身失败。

完整载体（含子命令树、互斥、`--dump-schema`）见 `examples/demos/demo_cli.cpp`；契约见
[`specification/09-cli.md`](specification/09-cli.md)。

---

## 42 JSON 值容器（`au::json`）

> 头文件**不随伞头导出**，用前须显式 `#include "aurora/core/json.h"`。`widget/` 层收敛到本类型后，
> 伞头用户将经 `widget/props_io.h` 传递获得；在此之前这行不能省。

### 42.1 值容器读写（DOM）

```cpp
#include "aurora/core/json.h"
namespace au = aurora;

// ---- 解析：唯一出口是 Result，无抛出式重载、无 discarded 双模式 ----
auto doc = au::json::parse(R"({"name":"aurora","count":3,"tags":["a","b"]})");
if (!doc.ok()) {
    // doc.error() 持 code / message / hint；语法失败已含 line / column / offset
    return;
}
const au::json::Value &root = doc.value();

// ---- 宽容读：缺键 / 类型不符 / 容器不符一律回退默认值（空安全，无解引用风险）----
const auto name  = root.as_or<std::string_view>("name", "");
const auto count = root.as_or<std::int64_t>("count", 0);
const auto first = root.as_or_at<std::string_view>(0, "");   // 索引族用 as_or_at

// ---- 指针读：需要区分「缺失」与「类型不符」时才用；at 不抛，缺失返回 nullptr ----
if (const auto *tags = root.at("tags"); tags != nullptr && tags->is_array()) {
    for (const auto &tag : *tags) {          // Array 迭代直接用 begin() / end()
        (void)tag.as_or<std::string_view>("");
    }
}

// ---- 严格读：必须成功、且需要结构化错误 ----
if (auto n = root.get<std::int64_t>("count"); n.ok()) {
    (void)n.value();
}

// ---- 构造与写入 ----
au::json::Value res = au::json::Value::object();
res.set("total", 3);                          // 算术值隐式入向构造（按类型精确落域）
res.set("label", "ready");                    // 字符串隐式入向

au::json::Value list = au::json::Value::array();
list.reserve(2);                              // 批量构造先预留，避免反复扩容
list.push_back("first");
list.push_back("second");
res.set("items", std::move(list));            // 移动入容器

// ---- 对象迭代：entries() 产出 {key, value} 只读视图 ----
for (auto entry : res.entries()) {
    (void)entry.key;
    (void)entry.value;
}

// ---- 序列化：返回 Result；dump_into 复用缓冲，适合响应帧热路径 ----
const auto compact = au::json::dump(res);                            // 紧凑单行
const auto pretty  = au::json::dump(res, {.indent = 2});             // 缩进

std::string out;
au::json::dump_into(res, out, {.indent = 2});                        // 追加式，避免每帧分配
```

要点：

- **读写分离，读不变更 DOM**：读只有 `as_or` / `as_or_at` / `at` / `find` / `as<T>` / `get`，写只有
  `set` / `push_back` / `erase` / `clear`。**没有 `operator[]`**——读缺失键绝不会静默插入 `null`。
- **`at` 不抛异常**：键缺失、索引越界、容器类型不符一律返回 `nullptr`（`noexcept`），刻意区别于
  STL `at` 的 `std::out_of_range`；`find(key)` / `contains(key)` 是 `at(key)` 的等价入口。
- **优先用宽容族**：语义是「取不到就用默认」时一律 `as_or` / `as_or_at`，不要先判空再解引用。
- **写操作使引用与指针失效**：`set` / `push_back` / `erase` / `clear` 之后，先前取得的 `Value&`
  与指针都不可再用（容器由 `std::vector` 承载）；嵌套写入须重新取指针。
- **视图别名内部存储**：`as<string_view>()` / `as_string()` / `as_raw_number()` 与 `Entry::key` 都
  别名容器内部数据，仅在该 `Value` 存活且未被修改期间有效；对临时 `Value` 取视图立即悬垂。
- **严格相等**：同 `Type` 才相等（`Int(1) != Double(1.0)`）；`RawNumber` 按文本比较。
- **`RawNumber` 不参与数值转换**：超 int64/uint64 域、或与 double 最短往返不一致的字面量原样保真
  存储，唯一读出口是 `as_raw_number()`。
- **非有限值不可序列化**：`dump` 遇 `NaN` / `Inf` 返回失败（`json-value-not-serializable`），
  不宽容转 `null`。

### 42.2 JSON Pointer（路径寻址）

键路径需要跨层寻址、或要按一条路径同时读写 / 删除时用 Pointer 族，不要手写逐层 `at` 链。

```cpp
#include "aurora/core/json.h"
namespace au = aurora;

auto parsed = au::json::parse(R"({"a":{"b":[10,20,30]},"c":{"d":1}})");
au::json::Value root = std::move(parsed.value());  // 写路径需要非 const root

// ---- 只读：命中返回指针，未命中 / 语法非法一律 nullptr（不抛异常）----
if (const auto *v = au::json::find_pointer(root, "/a/b/1"); v != nullptr) {
    (void)v->as_or<std::int64_t>(0);               // 20
}
(void)au::json::find_pointer(root, "");            // 空串 = 文档自身
(void)au::json::find_pointer(root, "/a/missing");  // nullptr
(void)au::json::find_pointer(root, "a/b");         // nullptr（非空且不以 '/' 开头 = 语法非法）

// ---- 写路径：自动补齐缺失的中间容器；取指针后立即写，别跨写持有 ----
auto slot = au::json::resolve_for_write(root, "/c/e/0");
if (slot.ok()) {
    *slot.value() = "created";                     // 若无 c.e 则已按段形态建为 Array
}

// ---- 路径删除：成功时 bool = 是否命中（未命中不是错误）----
auto removed = au::json::erase_pointer(root, "/c/d");
if (removed.ok() && removed.value()) { /* 命中并已删除 */ }
```

要点：

- **段语法**：`~1` 还原为 `/`、`~0` 还原为 `~`；**空串指根**；**非空且不以 `/` 开头即语法非法**
  （无相对路径宽容形式）。
- **错误归属二分**：语法非法 → `json-parse-error`；段类型不符 / 对非容器取子项 / 索引越界 →
  `json-type-mismatch`。只读族把两者统一压成 `nullptr`，需要区分时才用写路径族。
- **写路径补齐**：中间遇 `null` 占位时按本段形态建容器（本段像下标或为 `-` → Array，否则 Object）；
  已存在的成员不覆盖。末段落数组时 `-` 或「等于长度的索引」按追加处理；**两者都只能出现在末段**。
- **根不可删**：`erase_pointer(root, "")` 恒失败。
- **补齐也触发引用失效**：`resolve_for_write` 会调 `set` / `push_back`，返回的指针在后续任何写操作
  后失效——「取指针 → 立即写」成对使用。

### 42.3 SAX 流式解析（`parse_sax`）

只关心文档中的少数片段、或文档大到不值得建整棵 DOM 时，用 SAX 出口：自己实现 `SaxHandler`，
逐事件消费，命中目标后返回 `false` 提前收工。

```cpp
#include "aurora/core/json.h"
namespace au = aurora;

/// @brief 只取顶层 "id" 字段，其余事件一律忽略。
class IdOnly : public au::json::SaxHandler {
  public:
    auto on_null() -> bool override { return true; }
    auto on_bool(bool) -> bool override { return true; }
    auto on_int(std::int64_t) -> bool override { return true; }
    auto on_uint(std::uint64_t) -> bool override { return true; }
    auto on_double(double) -> bool override { return true; }
    auto on_raw_number(std::string_view) -> bool override { return true; }
    auto on_string(std::string_view decoded) -> bool override {
        if (pending_) {
            id_.assign(decoded);      // 视图仅在本次回调期间有效，必须拷贝留存
            return false;             // 提前终止：parse_sax 随即停止并返回「成功」
        }
        return true;
    }
    auto on_array_start() -> bool override { return true; }
    auto on_array_end(std::size_t) -> bool override { return true; }
    auto on_object_start() -> bool override { return true; }
    auto on_object_key(std::string_view key) -> bool override {
        pending_ = key == "id";
        return true;
    }
    auto on_object_end(std::size_t) -> bool override { return true; }

    [[nodiscard]] auto id() const -> const std::string & { return id_; }

  private:
    std::string id_;
    bool pending_ = false;
};

IdOnly sink;
const auto r = au::json::parse_sax(text, sink);   // 与 parse 同一引擎，失败口径逐字一致
if (r.ok()) {
    (void)sink.id();                              // 已拷贝，可安全使用
}
```

要点：

- **提前终止即成功**：回调返回 `false` 表示消费者主动停止，`parse_sax` 立即停止解析并返回**成功**
  ——不是错误，不要按失败分支处理。
- **视图只在回调期间有效**：`on_string` / `on_object_key` / `on_raw_number` 收到的 `string_view`
  别名引擎内部复用缓冲，下一次回调即被覆写；**需要留存必须当场拷贝**。
- **字符串事件已解码**：转义与 `\uXXXX`（含代理对）在派发前已还原成 UTF-8，不需要二次解码。
- **数字按域分派**：`on_int` / `on_uint` / `on_double` 按三判别落域回调，超域或往返失真落
  `on_raw_number`（载荷为原字面量文本）。
- **闭合事件带计数**：`on_array_end(count)` / `on_object_end(count)` 的载荷是该层元素 / 成员个数。
- **失败口径与 DOM 完全一致**：非法文档的 `Error`（code / message）与 `parse` 逐字相同；DOM 出口
  本身就是「同一引擎 + 内置装配器」。
- **`ParseOptions` 同样生效**：`max_depth` / `validate_utf8` 与 `parse` 共用。

契约见 [`specification/01-core.md`](specification/01-core.md#9-json-值容器corejsonh) §9。

### 42.4 合规验收（改动 `core/json` 必跑）

解析与序列化的正确性由**外部权威语料**背书，快照位于 `tests/fixtures/json_test_suite/`（MIT，
来源与 commit 锚点见该目录 `README.md`）。任何触及 `core/json` 的改动都应当跑：

```powershell
ctest --test-dir build -R "^utest_json" --output-on-failure
```

该正则一次覆盖三个套件：`utest_json`（模块自产用例）、`utest_json_sax`（SAX 出口）、
`utest_json_conformance`（外部语料合规验收）。

合规套件分三层口径，理解它才知道失败时该改哪一边：

| 语料 | 失败含义 | 处置 |
|:---|:---|:---|
| `y_` / `n_` | 实现偏离 RFC 8259 | 改实现——这是缺陷，不是期望值问题 |
| `i_` | 实现策略变了（规范对此不作要求） | 先确认变更是否**有意**：有意则改测试内的处置表，否则改实现 |
| `test_transform` | 往返丢信息或 `dump` 不幂等 | 改实现 |

处置表与语料清单双向比对：同步语料时漏改表一定失败；反过来表也不会自动跟随实现漂移——这正是它
要拦住的事。契约见 [`specification/01-core.md`](specification/01-core.md#912-rfc-8259-合规验收) §9.12。

---

## 43 OS 级全局热键（无焦点时也触发）

`OsHotkeyRegistry`（`app/os_hotkey.h`）把键组合注册到**操作系统**，焦点在别的进程里也照样触发；经 `app.os_hotkeys()` 取用。它与 `app.shortcuts()`（§31 的应用内 `ShortcutRegistry`）是两套能力，不重叠、也不互相接管。

```cpp
#include "aurora/aurora.h"
namespace au = aurora;

auto grab_hotkey(au::Application &app) -> void {
    auto &hotkeys = app.os_hotkeys();              // 或自建：au::OsHotkeyRegistry hotkeys;

    // 1) 注册前先看平台后端：Wayland / GLFW 无 OS 级热键接口（X11 构建下还要求连得上 X server）
    if (!hotkeys.enabled()) {
        return;                                    // 降级：改走应用内提示，不要静默跳过
    }

    // 2) 注册：修饰键位掩码 + 主键（主键为 KeyCode::Unknown 会被拒）
    const auto res = hotkeys.add(
        au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Alt | au::ModifierKey::Shift,
                     au::KeyCode::K},
        []() -> void { /* 唤起窗口 / 切换面板 */ });
    if (!res) {
        return;                                    // OsHotkeyRegisterFailed；res.error().message 可直接展示
    }
    const au::OsHotkeyHandle handle = res.value();

    // 3) 用 app.run() 时无需自己排空：其帧循环每帧已调 os_hotkeys().drain_pending()
    app.run();

    // 自己写主循环时**必须**显式排空 —— 命中只入队，不排空就是「按了没反应」：
    // while (!should_exit()) {
    //     static_cast<void>(hotkeys.drain_pending());
    //     ...
    // }

    static_cast<void>(hotkeys.remove(handle));     // 单条注销；整批撤掉用 hotkeys.clear()
}
```

要点：

- **触发不在消息泵内同步回调**：`WM_HOTKEY` 到达时只把命中的 ID 推进内部队列，`drain_pending()` 才在主线程执行动作（最坏延迟一帧）。理由：动作可能重建页面 / 触发重排，在窗口过程帧内重入会把布局与绘制切到半途的状态。
- **与 `ShortcutRegistry` 的分工**：后者是应用内快捷键（需窗口有焦点、经键盘事件派发命中）；本类是 OS 级，应用无焦点也触发。`ShortcutScope::Global` 仍是「应用内跨焦点」的标记，不因本节改写成 OS 级。
- **平台矩阵**：Windows（`RegisterHotKey` + `WM_HOTKEY`）、macOS（Carbon `RegisterEventHotKey`）、X11（自开连接在根窗口 `XGrabKey`，`enabled()` 另要求连得上 X server）支持；Wayland / GLFW 运行时降级——`enabled()==false`，`add()` 恒返回错误。X11 在 Wayland 会话下经 XWayland 生效范围有限（只有 X11 窗口持焦点时收得到键），属平台事实，见 §8.6。
- **失败一律机器可见**：主键无法映射到原生虚拟键、未指定主键、同一组合在本注册表内重复注册、被别的进程抢占，统一为 `ErrorCode::OsHotkeyRegisterFailed`（`detail` 给出成因）。判 `Result` 并给用户看得见的反馈，不要当静默 no-op 吞掉；`remove()` 对无效 / 非本表句柄返回 `false`（不抛、不报错）。
- **句柄是值语义**：`OsHotkeyHandle`（`id == 0` 恒为无效句柄，有效 ID 自 1 起），与 `ShortcutRegistry::add()` 返回的 `int` 是不同类型，传错编译期即报错。
- **测试**：`install_test_backend(bool)` 装进程内 inert 后端（不真的抢占系统热键），受 `AURORA_ENABLE_DEBUG` 双宏裁切，Release 下自动失效。
- 注册 / 注销 / 排空须在**建窗与跑消息泵的同一线程**；注册表析构会注销本表全部热键，退出前的 `clear()` 用于换一批组合重建。

可编译样例见 `examples/demos/demo_os_hotkey.cpp`；契约见 [`06-app-platform/08-platform-shell-4.md`](specification/06-app-platform/08-platform-shell-4.md#86-os-级全局热键无焦点时也触发) §8.6。

---

## 44 跨平台系统通知

`NotificationCenter`（`app/notification.h`）发系统通知，`Application::notify()` 与 `Application::set_on_notification_activated()` 是它的转发入口（该头不依赖 `application.h`，可单独包含）。

```cpp
#include "aurora/aurora.h"
namespace au = aurora;

// 1) 激活回调收到的是 tag：按它分流回自己的业务对象
app.set_on_notification_activated([](std::string tag) -> void {
    if (tag == "build") { /* 聚焦构建面板 */ }
});

// 2) 发一条：聚合初始化的字段顺序须与 Notification 一致
//    （title / body / tag / urgency / timeout_ms）；timeout_ms == 0 表示交给平台默认策略
const auto res = app.notify(au::Notification{
    .title = "Build finished",
    .body = "42 targets, 0 errors",
    .tag = "build",
    .urgency = au::NotificationUrgency::Normal,
    .timeout_ms = 5000,
});
if (!res) {
    // NotificationPostFailed（永久失败、不可重试）：res.error().message 指出缺哪个库 / 哪个调用失败。
    // 处置：退化为自己 UI 内的提示条，不要当成「发了但可能没显示」。
}
```

要点：

- **`tag` 双重身份**：既是去重 / 替换标识（同一 tag 的后续通知在支持去重的服务器上替换前一条），也是激活回调回传的键；空 tag 由实现层换成稳定占位键，回调里收到空串。
- **激活回调依赖宿主排空**：Win32 依附宿主消息泵（`PeekMessage` 天然覆盖，`pump_events()` 在那里是 no-op）；Linux 必须靠 `NotificationCenter::pump_events()` 驱动 GLib 主循环迭代 / libdbus 套接字读取，建议每帧一次——用 `Application::run()` 时框架已在帧循环里做了，自己写主循环要显式调。**不排空 ⇒ 通知照常显示、回调不到**（不会虚假成功）。
- **失败口径**：一切失败统一为 `ErrorCode::NotificationPostFailed`（`detail` 指出缺失哪个库 / 哪个系统调用失败），永久失败、不可重试；不抛异常、不静默 no-op。Linux 走 `libnotify` → `libdbus` → `notify-send` 三层运行时降级链（全部 `dlopen` / `popen`，无构建期依赖），**全部**缺失才返回该错误，第三层没有激活回调。
- **平台矩阵**：Windows（`Shell_NotifyIconW` 气球）支持激活回调；Linux 前两层支持；macOS 经 `NSUserNotificationCenter`（legacy API）支持（`tag` → `identifier` 原位替换、点击经 delegate 回传；只对 `.app` 包可得，裸可执行文件返回 `NotificationPostFailed`；`timeout_ms` 与 `urgency` 样式不受支持，后者折算为提示音）；Headless 只记录 `last_notification()` 且返回成功；其余平台本轮不支持，`notify()` 返回错误。
- **Win32 的可见副作用**：应用本身没有托盘图标时，发通知会在通知区域**短暂出现一个图标**（气球必须依附图标），气球消失后实现会 `NIM_DELETE` 撤掉，不长期占位；已有 `SystemTray` 时复用其图标。
- **无桌面 / 测试友好**：`last_notification()` 在**所有**平台上维护（含投递失败的调用），是无桌面环境的主动观测面；`install_recording_backend()` 可强制只记录、不触达系统通知服务，供开发机上的字段往返测试。

可编译样例见 `examples/demos/demo_notification.cpp`；契约见 [`06-app-platform/08-platform-shell-4.md`](specification/06-app-platform/08-platform-shell-4.md#87-跨平台系统通知) §8.7。

---

## 45 网络请求与三态渲染（Resource 三态绑定）

把一次 HTTP 交换直接接成 widget 可读的三态信号：`Loading / Ready(T) / Failed(Error)`。读取即登记依赖，落定即定点刷新，对位业界 `FutureBuilder`。取消（`reload()` 或宿主卸载）会真掐掉在途连接，而不只是丢掉结果。

```cpp
#include "aurora/aurora.h"
#include "aurora/net/http_client.h"
#include "aurora/net/http_binding.h"
#include "aurora/state/resource.h"
namespace au = aurora;
namespace net_http = aurora::net::http;

struct Quote { std::string text; int seq; std::uint16_t status; };

// 应答投影：把 Response 折成你要的值类型。非 2xx 在这里自己判——
// bind_resource 只把传输 / 协议层失败走错误侧（见下方「要点」）。
[[nodiscard]] auto project(const net_http::Response &response) -> au::Result<Quote> {
    if (response.status() / 100 != 2) {
        return au::Result<Quote>{au::make_error_raw(
            au::ErrorCode::HttpRequestInvalid, "unexpected status " + std::to_string(response.status()))};
    }
    // 真实场景在此解析 response.body()（如 aurora::json::parse）→ Quote；解析失败同样 return 错误。
    return au::Result<Quote>{Quote{
        .text = std::string{response.body().begin(), response.body().end()},
        .seq = 0,
        .status = response.status(),
    }};
}

net_http::Client client;  // 配置（超时 / 代理 / TLS）一次设好，复用
const std::string url = "https://api.example.com/quote";

// 一行绑成三态资源：发出即 Loading，落定即定点刷新；reload() 会取消前序在途连接并重发。
auto quote = net_http::bind_resource<Quote>(client, net_http::Request::get(url), project);

// 三分支读取即订阅：资源每次落定（或重发回到 Loading）时重算，只刷这块文本。
// phase() / value() / error() 都读同一份快照来源，故一次落定只触发一次重算。
auto line = au::computed([quote]() -> au::LocalizedString {
    if (quote.phase() == au::ResourcePhase::Loading) {
        return au::LocalizedString{"加载中…"};
    }
    if (const auto *value = quote.value()) {
        return au::LocalizedString{value->text};
    }
    return au::LocalizedString{"失败：" + quote.error().value_or(au::Error{}).message};
});

aurora::Button reload{aurora::ButtonProps().set_label(au::LocalizedString{"reload"})};
reload.on_click = [quote]() mutable -> void { quote.reload(); };  // 掐在途连接 + 重发

// widget 直接读派生值：au::Text(au::TextProps().set_content(line))
```

要点：

- **`bind_resource` 是 `Resource<T>::from(producer)` 的网络特化**：它把 `Client::send` 的协程出口折算成 `Task<T>`，交给既有的 `Resource` 三态机。`state/` 不认识网络，这条通道不被 HTTP 独占（文件读取、进程间调用同样能产出 `Resource`）。
- **取消是真的取消**：`reload()` 与宿主卸载走 `Task::cancel()`，经 `Cancellation` 掐掉在途那条连接；对端看到的是一次中断，不是一条被读完的连接。没有本绑定件时，`Resource` 装 HTTP 只丢结果、连接照跑完。
- **非 2xx 不是失败**：`bind_resource` 把 4xx / 5xx 作为成功的 `Response` 交出，状态码归调用方在投影里判（上方 `project` 内的 `response.status()`）。只有传输与协议层失败才走 `Result` 的错误侧。
- **widget 不读 Resource 本身**：`au::Show` / `au::Text` 等消费的是 `ReadOnlyState<X>`（见 §9）。上方把三态经 `computed` 折成一枚 `ReadOnlyState<LocalizedString>` `line`，widget 直接读它——这就是「异步结果 → 派生显示文本 → UI 是状态的纯函数」的标准接法。
- **取图一行版**：图片走 `au::set_default_image_fetcher(au::net::http::image_fetcher())`（`image_fetcher()` 返回的形态与 `au::ImageFetcher` 别名同构），`ImageView` 的 URL 入口即被这条通道接住，无需手写 `bind_resource`。

全部形态（流式 `deliver_stream`、事件流 `deliver_sse`、WebSocket `deliver_ws`、回调式 `deliver`）见 [`include/aurora/net/http_binding.h`](include/aurora/net/http_binding.h) 与 [`specification/02-state.md`](specification/02-state.md#54-三态资源绑定-resourcet-与-streamresourcet) §5.4；可编译样例见 `examples/demos/demo_net_http.cpp`。
---

## 46 动画进阶配方（循环 / 全局缩放 / 手势定位 / 弹簧 / 分段曲线）

五个配方只依赖 `animation/` 的四个公共头（`animator.h` / `timeline.h` / `easing.h` / `spring.h`）与 `Application` 的帧循环；片段里的 `app` 指既有 `au::Application`（建窗见配方 2），照 §29 的省略口径；权威语义见 [`specification/05-event-navigation.md`](specification/05-event-navigation.md#61-核心类型) §6.1–§6.7。

### 46.1 循环与往复：`repeat` 取代手写端点翻转

```cpp
au::AnimationController breathe{1.6};   // 背景呼吸：同向重启（到 1 回 0 续跑）
au::AnimationController pingpong{1.2};  // 来回缩放：往复（到端点翻方向）
au::AnimationController thrice{0.5};    // 有限计数：到达端点 3 次后置终态停住
au::State<au::Color> tinted{au::Color{59, 130, 246}};
au::State<float> scale_v{0.6F};

au::Application app{std::move(scene), 520, 520};
app.animator().bind(breathe, au::Tween<au::Color>{au::Color{59, 130, 246}, au::Color{236, 72, 153}}, tinted);
app.animator().bind(pingpong, au::Tween<float>{0.6F, 1.4F}, scale_v);
// 无需再每帧判 `is_completed()` / `is_dismissed()` 后手动翻方向——端点行为由 repeat 登记。
thrice.repeat(3, /*alternate=*/true);
thrice.forward();
breathe.repeat();  // count <= 0（含缺省 -1 与 0）= 无限循环
breathe.forward();
pingpong.repeat(-1, /*alternate=*/true);
pingpong.forward();
```

要点：`repeat` **只登记模式、不起播也不改方向**（起播仍要 `forward()` / `reverse()`，与方向正交）；有限计数只在耗尽那一帧产生 `Completed`，所以 `AnimatedValue::on_completed` 这类一次性回调在循环全程不触发；`reset()` / `stop()` 把模式清回 `Once`（无限循环的退出方式就是这两个）。代价要写明：`repeat(-1, ...)` 在途期间 `Animator::has_active()` 恒真，应用不会进入空闲深睡——这是「常驻动效」本身的语义，不是缺陷。`reduce_motion` 开启时单帧落本次目标端点并置终态，**不进入循环**。

### 46.2 调试慢放与冻结：`set_time_scale`

```cpp
app.animator().set_time_scale(0.35);  // 全场慢放（动画时间轴按 0.35 倍推进）
app.animator().set_time_scale(0.0);   // 冻结：不推进、不写回、不再钉住帧循环
app.animator().set_time_scale(1.0);   // 还原；解冻自动送一帧使在途自驱动动画续跑
const double now_scale = app.animator().time_scale();  // 读当前倍率（缺省 1.0）
```

要点：这是**调试 / 演示 / 降速**入口，不是业务动画 API——业务要快慢请改 `duration` 或换曲线。它只缩放动画时间轴：不改 `duration`、不改曲线、不改目标 `State` 终值，也**不缩放事件、布局、输入与 `Scheduler` 定时任务**；近边缘自动滚边（`DragAutoScroll` / `ReorderableList` 滚边）与媒体播放钟（`VideoPlayer`）是有意的例外（前者是速度型手感，后者是内容时钟）。与 Flutter `timeDilation` 互为倒数（`timeDilation = 2` ⇔ `time_scale = 0.5`）。负值与 NaN / inf 一律夹取为 `0.0`（冻结）。同一倍率覆盖所有动画路径：`Animator` 登记控制器、`AnimatedValue` / `TweenAnimation` / `TimelinePlayer` 的 `tick`、控件自驱的收位滑动与弹簧——同一条帧步长**至多折算一次**，业务侧不需要也不应该自己再乘。

### 46.3 手势直接定位进度：`set_progress`

```cpp
au::AnimationController drawer{0.3};
au::State<double> progress{0.0};
au::State<float> translate{0.0F};
app.animator().bind(drawer, au::Tween<double>{0.0, 1.0}, progress);

au::Modifier grab = au::Modifier{}
                        .size(320.0F, 56.0F)
                        .draggable(
                            [&drawer, &translate](au::Point delta, au::Point /*pos*/) -> void {
                                translate.set(translate.get() + static_cast<float>(delta.x));  // 跟手位移
                                drawer.set_progress(static_cast<double>(translate.get()) / 320.0);  // 只定位
                            },
                            /*on_start=*/[&drawer]() -> void { drawer.stop(); },  // 打断在途播放，交给人手
                            /*on_end=*/[&drawer]() -> void {
                                // 松手接管：过半程正向收尾，否则反向回位（都从当前进度续播）
                                drawer.value() >= 0.5 ? drawer.forward() : drawer.reverse();
                            });
```

要点：`set_progress(t)` 越界夹入 `[0,1]`，写回经**外部脏位**送达——手势发生在帧边界之前时，同一帧的绑定阶段就把新进度插值写回目标 `State`，跟手不掉帧。它与 `reset(v)` 是两条语义：`reset` 会按值改写 `status_`（`>=1` → `Completed`，否则 `Dismissed`）并把循环模式清回 `Once`，`set_progress` 两者都不碰，因此静止态调用不会让 `has_active()` 变真、播放中调用等于重定位后续跑。缩放为 `0.0`（冻结）时 `set_progress` **仍然生效**：冻结停的是推进步长，不是定位。

### 46.4 弹簧即插到 `State`：`SpringAnimation`

```cpp
au::State<double> offset{0.0};
au::SpringAnimation spring{offset};              // 写回目标是一枚 State<double> 句柄
spring.set_range(0.0, 1.0);                       // 值域受限的目标才夹取（欠阻尼会回弹越界）
spring.on_settled([]() -> void { /* 定格一次：每次 animate_to 至多触发一回 */ });
spring.animate_to(1.0, au::SpringDescription{.stiffness = 170.0, .damping = 22.0, .mass = 1.0},
                  /*initial_velocity=*/240.0,     // 拖拽速度交接
                  /*tolerance=*/0.01);            // 收敛容差：与目标值同单位域，不是归一化时间
spring.attach(app.animator());                    // 接入帧循环；句柄离开作用域也安全
```

要点：`SpringSimulation` 仍是**纯求解器**（`value` / `velocity` / `is_settled` / `target`），本封装只补驱动层——逐帧写 `State`、`is_settled` 后定格于目标值并停帧（不再增长内部时间、不再写 `State`、`has_active()` 转假）。漏掉收敛判定是这类手写最常见的缺陷（表现为「定格前多写几帧」或「永不停帧的空转」），所以判定收在原语一处，调用方不再复刻。没有 `Application` 在跑时改用手驱动：`spring.tick(raw_dt)`（入参是裸帧间隔，内部经同一漏斗折算）。`attach` 走 `Animator::add_frame_binding(fn, owner)`，归属弹簧自持的登记时钟，故注销方式是 `app.animator().remove(spring.clock())`——把弹簧作为控件成员注册进全局 `Animator` 时，仍须在控件析构前注销。只做标量 `double`：向量 / 矩形 / 颜色由调用方组合多个实例（各写一枚 `State<double>`），框架不做泛化。`reduce_motion` 下单帧落目标并结束。

### 46.5 关键帧分段曲线：每段各取该段起点的曲线

```cpp
au::Keyframes<double> kf{std::vector<au::Keyframes<double>::Stop>{
    {.time = 0.0, .value = 0.0, .curve = au::Curves::ease_in_quad()},   // 段 [0, 0.5] 起慢终快
    {.time = 0.5, .value = 10.0, .curve = au::Curves::ease_out_quad()}, // 段 [0.5, 1] 起快终慢
    {.time = 1.0, .value = 20.0},                                       // 末点的曲线不参与求值
}};
au::State<double> v{0.0};
au::AnimationController ctrl{0.6};
app.animator().bind(ctrl, kf, v);  // bind 有 Keyframes 重载，脏帧按段曲线写回
ctrl.forward();
```

要点：段 `[stop_i, stop_{i+1}]` 的整形曲线取**第 *i* 个 `Stop`** 的 `curve`，末个 `Stop` 的曲线不参与任何取值；缺省 `curve` 为线性，所以既有 `Stop{time, value}` 写法逐位不变。同时刻的相邻停靠点（零宽段）取该段起点值；停靠点经稳定排序，同时刻保持插入次序、`curve` 随所属 `Stop` 一起移动。跨槽位的「每段不同缓动」不归 `Keyframes` 管——那是 §29 `TimelinePlayer` 的每轨道一条带曲线的 `Tween`。

