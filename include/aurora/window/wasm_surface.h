#pragma once
#include "aurora/core/platform.h"  // NOLINT

/// @brief WASM/Canvas Surface（ARCHITECTURE.md §8.4）：仅在 defined(AURORA_PLATFORM_WASM) 时提供。
/// @file wasm_surface.h
/// 渲染到 HTML5 Canvas 的 ImageData。其他平台降级为 HeadlessSurface。
///
/// 设计要点：
/// - 上屏路径：软件 Painter RGBA 帧缓冲 → EM_ASM 拷贝到 Canvas 2D ImageData → putImageData。
///   无需 WebGL；Canvas 2D 在浏览器中由 GPU 加速合成，性能足够 UI 场景。
/// - 事件翻译：Emscripten HTML5 API（emscripten_set_*_callback）翻译鼠标/键盘/触摸/resize。
/// - 线程模型：无 pthreads 构建下 ThreadPool 为 deferred 排空模式（见 thread_pool.h 类头），
///   排空点是 `Application::step_frame()` 的帧尾（步骤 7）而非本 Surface 的 `present()`——
///   空闲帧被脏区决策跳过就没有 present，挂在这儿会饿死 `au::async` / 协程续体（同下方 ARIA 条）。
///   以 `-pthread` 构建（`AURORA_ENABLE_WASM_PTHREADS`）则回到普通 worker 池真并行，但浏览器要求
///   宿主页面先跨源隔离（`crossOriginIsolated`），故该构建选项默认关闭、服务器头由宿主自担。
/// - 帧循环：浏览器主线程不可阻塞，`Application::run()` 经 `emscripten_request_animation_frame_loop`
///   把统一帧循环挂到 rAF/vsync（蹦床 `Application::raf_tick`，见 application.h）；本 Surface 的
///   `wait_events` 因此无需实现（保持空体，rAF 模式下帧循环根本不调用它）。
/// - 关闭语义：window 级 beforeunload 回调（全局注册一次）置位页面级关闭请求，所有
///   Surface 的 `should_close()` 同时为真——浏览器整页卸载即全部窗口关闭，语义天然一致。
/// - 多窗口路由（specification/06-app-platform/02-application-scene-2.md §2.4 已知限制收口）：新建窗口即接管键盘
///   焦点（同桌面「新建即激活」）；`focus_window()` 切路由指针；`raise()` 经「把本 canvas 移到
///   其父节点末子」实现——浏览器无 z 序 API，**DOM 顺序即层叠顺序**（末位在上）。
/// - 页面标题（同 §2.4）：`document.title` 是**页面单值**，而每窗口各有一份标题，故按桌面
///   口径折算——「焦点窗口的标题即页面标题」：`set_title` 先落本窗口缓存，仅当自己是焦点
///   窗口时才写 DOM；焦点易主（构造接管 / `focus_window()` / 鼠标按下 / 焦点窗口析构回落）
///   即把新焦点窗口的缓存重播到 `document.title`。从未声明过标题的窗口不动页面标题
///   （宿主自己的 `<title>` 不归库管），声明过空串则如实写空——「声明」与否才分水岭。
///   ⚠️ 一处**如实申报的契约偏差**：基类 `focus_window()` 的桌面语义是「置顶 + 取键盘焦点」，
///   WASM 只做后者。因为「置顶」在此只能靠改写宿主 DOM 顺序实现，隐式重排别人家的节点是
///   越权行为（正常流下会让画布换位跳动），故层序变更只在宿主**显式**调 `raise()` 时发生。
/// - 无障碍（ARIA 镜像桥）：首帧 `set_accessibility_root` 即构造并激活 `WasmAriaBridge`
///   （浏览器无读屏探测面，惰性激活的既定例外，见 wasm_aria.h 申报）；镜像同步
///   （拉取式重投影）与读屏反向动作排水由桥**自持的 rAF 自驱拍**每帧执行——不经
///   `present()` 帧尾，因静止页面没有脏帧就没有 present，反向通道会被饿死（见 wasm_aria.h）。
///
/// 实现落位：Emscripten/JS 交互、键表与事件分发全部收在 src/aurora/window/wasm_surface.cpp，
/// 本公共头零 `<emscripten.h>` 依赖（私有状态经不透明 Impl 指针持有）。

#if defined(AURORA_PLATFORM_WASM) && defined(AURORA_BACKEND_WASM)

#include <cstdint>
#include <memory>
#include <string>

#include "aurora/window/surface.h"

namespace aurora {

class WasmAriaBridge;

/// @brief WASM/Canvas Surface（ARCHITECTURE.md §8.4）：仅在 defined(AURORA_PLATFORM_WASM) 时提供。
/// 渲染到 HTML5 Canvas 的 ImageData。其他平台降级为 HeadlessSurface。
/// 窗口可见性策略（WindowVisibility）不在此落地：浏览器 canvas 无窗口可见性概念。
class WasmSurface : public Surface {
  public:
    /// @brief 以画布尺寸与 canvas 元素 id 构造：注册本 canvas 的鼠标回调，接管键盘焦点，
    ///        并在全局首次建窗时挂上 document/window 级键盘、resize 与 beforeunload 分发器。
    /// @param w 初始画布宽（设备像素，随后由 CSS 尺寸查询刷新）。
    /// @param h 初始画布高（设备像素）。
    /// @param canvas_id DOM id（可带 '#' 前缀，两种写法等价；默认与 `WasmOptions::canvas_id`
    ///        一致为 `aurora-canvas`）：上屏走 getElementById，事件注册/尺寸查询走 CSS 选择器，
    ///        内部派生两种形态分别使用。
    WasmSurface(int w, int h, const char *canvas_id = "aurora-canvas");

    /// @brief 析构：注销本 canvas 的鼠标回调、清算 ARIA 桥与实例表；焦点窗口销毁时把路由
    ///        指针回落到最早创建的存活实例并重播其页面标题。
    ~WasmSurface() override;

    // 禁复制/移动**早已是既成事实**（成员含 unique_ptr 且声明析构又抑制了隐式移动），本处只是
    // 把隐式结果写成显式契约；实例持有 canvas 与全局分发器注册的所有权，语义上也不该被搬走。
    WasmSurface(const WasmSurface &) = delete;
    WasmSurface(WasmSurface &&) = delete;
    auto operator=(const WasmSurface &) -> WasmSurface & = delete;
    auto operator=(WasmSurface &&) -> WasmSurface & = delete;

    /// @brief 重置一帧画布：按给定尺寸重建 Painter 缓冲并更新逻辑尺寸。
    /// @param w 画布宽（设备像素）。
    /// @param h 画布高（设备像素）。
    /// @return 恒为成功（软件缓冲分配，无失败路径）。
    [[nodiscard]] auto begin_frame(int w, int h) -> Result<bool> override;
    /// @brief 取当前帧绘制器（绘制目标）。
    /// @return Painter 引用，生命周期同本 Surface。
    [[nodiscard]] auto painter() -> Painter & override;

    /// @brief 呈现当前帧：经 EM_ASM 把 Painter 的 RGBA 帧缓冲拷入 Canvas 2D ImageData 并
    ///        putImageData 上屏（尺寸不符时先对齐 canvas 宽高；无 WebGL 依赖）。
    /// @return 恒为成功；尺寸非正时跳过拷贝直接返回。
    [[nodiscard]] auto present() -> Result<bool> override;

    /// @brief 当前表面尺寸（设备像素）。
    /// @return 最近 begin_frame/resize 确定的 Size。
    [[nodiscard]] auto size() const -> Size override;
    /// @brief 平台是否已请求关闭（页面 beforeunload 置位，整页卸载即全部窗口关闭）。
    /// @return 收到关闭请求时 true。
    [[nodiscard]] auto should_close() const -> bool override;
    /// @brief 撤销关闭请求（页面级）：把 beforeunload 置位的 static 标志写回 false。
    ///
    /// **降级申报**：该标志是**全部实例共享**的页面级单标志 ⇒ 否决任一窗口的关闭即否决全部；
    /// 且浏览器可在 beforeunload 之后强制卸载，本后端不保证「不退到满载档」。
    /// 留空实现反而更差（每次卸载刷一条 fail-open WARN 且窗必然被收），故给真实实现。
    auto cancel_close() -> void override;

    /// @brief 程序化关闭窗口：置位页面级关闭请求标志（与 beforeunload 同源，等效于用户点 ×；
    ///        浏览器整页卸载即全部窗口关闭，故该标志为全部实例共享）。
    auto close() -> void override;

    /// @brief 把键盘事件路由指针切到本窗口并重播页面标题（页面级焦点无法用 JS 之外的方式
    ///        抢占，路由即 WASM 上「激活窗口」的忠实映射；鼠标按下同一效果）。
    /// @note 基类契约里的「置顶」一半在浏览器里**故意不做**：置顶只能靠改写宿主 DOM 顺序
    ///       实现，隐式重排别人的节点属越权（正常流下画布会换位跳动），故需要层序提升请显式
    ///       调 `raise()`。类头「页面标题」条同步申报此偏差。
    auto focus_window() -> void override;

    /// @brief 把本窗口提到页面层叠顶部——浏览器无 z 序 API，**DOM 顺序即层叠顺序**，
    ///        故实现是把本 canvas 移到其父节点的末子位（末位压前位）。
    /// @note 同一元素 `appendChild` 是**移动**而非重建：节点身份保留，故已注册的
    ///       Emscripten 鼠标回调、Canvas 2D 上下文与 ARIA 镜像容器（挂在 body 上、按
    ///       canvas id 索引）全部随迁不失效，无需重注册。
    /// @note 不改变激活状态（与基类契约一致）：路由指针与 `document.title` 一律不动。
    auto raise() -> void override;

    /// @brief 当前键盘路由目标的 canvas id（无焦点窗口时为空串）——多窗口路由的只读观测口，
    ///        供真机探针/自动化断言「点击/ focus_window 后路由确实切换」。
    /// @return 当前持有键盘路由的窗口的 canvas id；无焦点窗口时为空串。
    [[nodiscard]] static auto focused_canvas_id() -> std::string;
    /// @brief 当前帧像素（仅供测试/抓帧）。
    /// @return Painter RGBA8 帧缓冲首像素只读指针。
    [[nodiscard]] auto data() const -> const std::uint8_t * override;
    /// @brief 已呈现帧数（诊断/测试用）。
    /// @return present() 成功计数。
    [[nodiscard]] auto frame_count() const -> int override;
    /// @brief 脏区裁剪重绘时 begin_frame 所铺的底色（浅灰白，与窗口后端视觉一致）。
    /// @return 底色 Color{245,245,247,255}。
    [[nodiscard]] auto clear_color() const -> Color override;

    /// @brief 注册事件处理器：后端把原生事件翻译为 aurora::Event 后经此回调上抛。
    /// @param h 事件接收器；document/window 级分发器路由到本窗口后同步调用。
    auto set_event_handler(EventHandler h) -> void override;

    /// @brief 内部拖放桥回投系统拖放事件（经本 Surface 的宿主处理器派发）。
    /// @param e 已折算好的事件；桥在 `system_drag::ingress::dispatch` 的槽里调用本入口。
    auto dispatch_wasm_drop(SystemDropEvent &e) -> void;

    /// @brief 声明本窗口标题：**先落每窗口缓存**，仅当本窗口是焦点窗口时才写 `document.title`
    ///        （页面标题是单值，多窗口下由焦点窗口代表——同桌面「活动窗口标题在标题栏」）。
    /// @param title 新标题串；空串也是显式声明，会如实写空。
    /// @note 非焦点窗口改标题只更新缓存，等它下次成为焦点窗口时自动重播，无需宿主协调。
    auto set_title(const std::string &title) -> void override;

    /// @brief 本窗口缓存的标题（多窗口观测口：非焦点窗口的标题只活在这里，不上页面）。
    /// @return 标题缓存的常量引用。
    [[nodiscard]] auto title() const -> const std::string &;

    /// @brief WASM 下 no-op：浏览器 rAF 驱动帧循环，无需阻塞等待。
    /// @param timeout_ms 忽略（rAF 驱动，不阻塞等待）。
    auto wait_events(double timeout_ms) -> void override;

    /// @brief 本窗口的 ARIA 镜像桥（首帧根注入前为 nullptr —— 桥随 `present_root` 诞生）。
    /// @return 桥实例裸指针（所有权归本 Surface）；未构造时 nullptr。
    [[nodiscard]] auto accessibility_provider() const -> a11y::Provider * override;

    /// @brief 语义树根注入（`Window::present_root` 每帧调用）：首次构造桥（容器 id 按
    ///        canvas id 隔离，多窗口各挂各的镜像树），随后交由桥做幂等判定。
    /// @param root 语义树根 widget 指针（非拥有）。
    auto set_accessibility_root(Widget *root) -> void override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace aurora

#endif  // AURORA_BACKEND_WASM / AURORA_PLATFORM_WASM
