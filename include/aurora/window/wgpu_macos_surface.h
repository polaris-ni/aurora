#pragma once
#include "aurora/core/platform.h"  // 门控依赖 AURORA_PLATFORM_MACOS，须在守卫求值前可见

/// @brief wgpu_macos_surface.h — AppKit 宿主 + WgpuRhi GPU 栅格上屏后端
/// （仅当 AURORA_BACKEND_GPU_WGPU 且 AURORA_BACKEND_MACOS 定义时编译）。
///
/// 与 X11 / Wayland 的组合内嵌宿主同族、同帧调度契约：`Window::present_root` 经
/// `gpu_backend()` 把帧级 DisplayList 回放至 `rhi::WgpuRhi`，GPU 端光栅化并经 Metal
/// layer（`WGPUSurfaceSourceMetalLayer`）present 上屏。
/// 宿主复用：组合内嵌 `MacOSSurface`（窗口创建/事件泵/光标/IME/几何全走它），本类只做
/// 「GPU 帧路径 + 软件回退分流」，不复制 AppKit 逻辑，公共头零 AppKit 依赖。
/// Metal 层装配：本类构造期在宿主内容视图上挂一枚**专用 Metal 子视图**（wantsLayer +
/// CAMetalLayer，不拦截鼠标事件、随父视图自动缩放），层指针经 `WgpuRhiOptions::metal_layer`
/// 交给 RHI——宿主自身的 drawRect 软件上屏路径不动，回退时隐藏金属子视图即恢复软件路径。
/// 软件回退：WgpuRhi 不可用（构造期）或运行期 `begin_frame` 失败（永久回退）时，
/// present 委托内嵌 MacOSSurface 的 CGImage 路径。
/// 与 X11 版差异（如实申报）：macOS 无 `set_present_dirty` 脏区概念（CGImage 整帧合成），
/// 本类与宿主同口径不覆写该槽。

#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_PLATFORM_MACOS) && defined(AURORA_BACKEND_MACOS)

#include <memory>
#include <string>

#include "aurora/core/result.h"
#include "aurora/core/types.h"
#include "aurora/render/painter.h"
#include "aurora/render/rhi/rhi_frame_sink.h"
#include "aurora/render/rhi/wgpu_rhi.h"
#include "aurora/window/macos_surface.h"
#include "aurora/window/surface.h"

namespace aurora {

/// @brief macOS + wgpu GPU 栅格表面：帧级 DisplayList 经 `rhi::WgpuRhi` 光栅并 Metal 上屏。
///
/// 帧调度契约（`RhiFrameSink`）与 X11 / Win32 版完全一致：`Window::present_gpu_frame` 以
/// **逻辑 dp** 尺寸调 `sink.begin_frame`，本类内置适配器按内嵌宿主 scale 折算设备像素。
///
/// 失败分层（对齐 X11 版）：
/// - 构造期：AppKit 窗口或 adapter/device/surface 任一失败 → `is_available()` false；
/// - 运行期：swapchain 重建失败/设备丢失 → `begin_frame` false → Window 永久回退，
///   本类 present() 委托 `MacOSSurface::present()`（CGImage 软件上屏）并隐藏金属子视图。
class WgpuMacOSSurface final : public Surface {
  public:
    /// @brief 构造：创建内嵌 `MacOSSurface` 宿主，再初始化 wgpu adapter/device/Metal surface（失败不抛异常）。
    /// @param width 窗口初始宽度（逻辑像素）。
    /// @param height 窗口初始高度（逻辑像素）。
    /// @param title 窗口标题（UTF-8）。
    /// @param style 窗口样式选项（置顶/无边框/尺寸限制等）。
    /// @param vsync 是否启用 FIFO（vsync）呈现（swapchain 配置期定，见 `set_vsync`）。
    /// @param visibility 初始可见性（Normal/Hidden 等）。
    WgpuMacOSSurface(int width, int height, const std::string &title, const WindowStyleOptions &style,
                     bool vsync = true, WindowVisibility visibility = WindowVisibility::Normal);
    /// @brief 析构：释放 wgpu 资源与金属子视图，窗口由内嵌宿主自行销毁。
    ~WgpuMacOSSurface() override;

    /// @brief 禁用拷贝构造：持有唯一 wgpu device 与内嵌宿主，拷贝会产生双重所有者。
    WgpuMacOSSurface(const WgpuMacOSSurface &) = delete;
    /// @brief 禁用拷贝赋值：同拷贝构造，唯一 GPU/宿主资源不可复制。
    /// @return 已删除重载，不存在实际返回路径。
    auto operator=(const WgpuMacOSSurface &) -> WgpuMacOSSurface & = delete;
    /// @brief 禁用移动构造：sink 回指本对象地址，移动会使帧路由失效。
    WgpuMacOSSurface(WgpuMacOSSurface &&) = delete;
    /// @brief 禁用移动赋值：同移动构造，对象地址必须稳定。
    /// @return 已删除重载，不存在实际返回路径。
    auto operator=(WgpuMacOSSurface &&) -> WgpuMacOSSurface & = delete;

    /// @brief 内嵌 AppKit 宿主与 wgpu 后端均就绪（false 时工厂应报错/改选其他后端）。
    /// @return 宿主可用且 adapter/device/surface 全部就绪为 true。
    [[nodiscard]] auto is_available() const -> bool;

    /// @brief GPU 栅格路径当前是否生效（回退观测点，语义同 X11 WgpuX11Surface::gpu_active）。
    /// @return GPU 栅格路径生效为 true。
    [[nodiscard]] auto gpu_active() const -> bool { return gpu_ != nullptr && !gpu_dead_; }

    /// @brief 经软件路径（内嵌宿主 CGImage）上屏的帧数——**GPU 生效期间应为 0**
    /// （口径同 WgpuX11Surface / WgpuWaylandSurface，白闪缺陷的观测签名）。
    /// @return 软件路径累计上屏帧数。
    [[nodiscard]] auto software_present_count() const -> int { return software_present_; }

    /// @brief GPU 帧调度挂点：wgpu 后端可用时返回帧 sink 适配器（恒非空于 is_available）。
    /// @return 内部 `Sink` 适配器指针（本对象拥有，调用方不得释放）。
    [[nodiscard]] auto gpu_backend() -> rhi::RhiFrameSink * override;

    /// @brief 开始一帧：底色缓冲与软件上屏准备全委托内嵌宿主（其 begin_frame 已含 set_scale + 铺底色）。
    /// @param width 窗口逻辑宽（dp）。
    /// @param height 窗口逻辑高（dp）。
    /// @return 转发宿主结果（宿主恒返回 true；GPU 帧失败经 sink 反馈并触发永久回退）。
    [[nodiscard]] auto begin_frame(int width, int height) -> Result<bool> override;
    /// @brief 取软件绘制器：转发内嵌宿主的 Painter（软件回退帧的绘制目标）。
    /// @return 宿主内部 Painter 的引用。
    [[nodiscard]] auto painter() -> Painter & override { return host_->painter(); }
    /// @brief 结束并上屏当前帧：GPU 帧已由 `WgpuRhi::end_frame` 内 `wgpuSurfacePresent` 完成（空操作计数）；
    /// 软件回退帧委托内嵌宿主的 CGImage 路径。
    /// @return 恒返回 true（内嵌宿主 present 无失败路径）。
    [[nodiscard]] auto present() -> Result<bool> override;

    /// @brief 窗口当前逻辑尺寸（转发内嵌宿主）。
    /// @return 窗口尺寸（设备无关像素）。
    [[nodiscard]] auto size() const -> Size override { return host_->size(); }
    /// @brief 设置窗口逻辑尺寸（转发内嵌宿主；含尺寸缓存同步与 swapchain 下一帧重建）。
    /// @param s 目标逻辑尺寸（设备无关像素）。
    auto set_size(Size s) -> void override { host_->set_size(s); }
    /// @brief 窗口当前 DPI 缩放因子（转发内嵌宿主，Retina 下为 2.0）。
    /// @return 缩放因子，1.0 表示无缩放。
    [[nodiscard]] auto scale_factor() const -> float override { return host_->scale_factor(); }
    /// @brief 是否已收到关闭窗口请求（转发内嵌宿主；windowShouldClose: 置位）。
    /// @return 收到关闭请求为 true，主循环据此退出。
    [[nodiscard]] auto should_close() const -> bool override { return host_->should_close(); }
    /// @brief 撤销关闭请求：转发内嵌宿主（窗口壳已不存在时宿主拒绝清位）。
    auto cancel_close() -> void override { host_->cancel_close(); }
    /// @brief 程序化关闭窗口：转发内嵌 `MacOSSurface::close()`（置关闭标志，不销毁窗口）。
    auto close() -> void override { host_->close(); }
    /// @brief 非阻塞抽取并派发 AppKit 事件（转发内嵌宿主）。
    auto poll_platform_events() -> void override { host_->poll_platform_events(); }
    /// @brief 阻塞等待 AppKit 事件/唤醒/超时（转发内嵌宿主）。
    /// @param timeout_ms 最长等待毫秒数；负值表示无限等待，0 表示立即返回。
    auto wait_events(double timeout_ms) -> void override { host_->wait_events(timeout_ms); }
    /// @brief 跨线程唤醒主循环（转发内嵌宿主）。
    auto request_wake() -> void override { host_->request_wake(); }
    /// @brief 本后端抽干进程级 `NSApplication` 事件队列（转发内嵌宿主，恒 true）。
    /// @return 与内嵌宿主 `pumps_thread_queue()` 同值。
    [[nodiscard]] auto pumps_thread_queue() const -> bool override { return host_->pumps_thread_queue(); }
    /// @brief 本后端等待通道覆盖任意窗口（转发内嵌宿主，恒 true）。
    /// @return 与内嵌宿主 `waits_thread_queue()` 同值。
    [[nodiscard]] auto waits_thread_queue() const -> bool override { return host_->waits_thread_queue(); }
    /// @brief 事件处理器（转发内嵌宿主；AppKit 事件翻译在其事件泵内完成）。
    /// @param h 事件回调，接收翻译后的归一化事件。
    auto set_event_handler(EventHandler h) -> void override { host_->set_event_handler(std::move(h)); }
    /// @brief 注册窗口可见性状态上报句柄（转发内嵌宿主）。
    /// @param h 可见性状态回调，参数为计算后的窗口可见态。
    auto set_window_state_handler(WindowStateHandler h) -> void override {
        host_->set_window_state_handler(std::move(h));
    }
    /// @brief 注册窗口几何态上报句柄（转发内嵌宿主）。
    /// @param h 几何态回调，参数为计算后的窗口模式。
    auto set_window_mode_handler(WindowModeHandler h) -> void override { host_->set_window_mode_handler(std::move(h)); }

    /// @brief 程序化最小化：转发内嵌宿主（`miniaturize:`）。
    auto minimize() -> void override { host_->minimize(); }
    /// @brief 程序化切换最大化：转发内嵌宿主（macOS「缩放」语义）。
    auto toggle_maximize() -> void override { host_->toggle_maximize(); }
    /// @brief 程序化设置全屏：转发内嵌宿主（`toggleFullScreen:`）。
    /// @param on true 进入全屏，false 退出全屏。
    auto set_fullscreen(bool on) -> void override { host_->set_fullscreen(on); }
    /// @brief 程序化设定几何态（幂等）：转发内嵌宿主，几何恢复腿的驱动点。
    /// @param m 目标几何态。
    auto set_window_mode(WindowMode m) -> void override { host_->set_window_mode(m); }

    /// @brief 同步重渲染请求（由 Window 注入 present_root；转发内嵌宿主）。
    /// @param h 重渲染请求回调，宿主在系统几何变化时同步调用。
    auto set_present_request(PresentRequest h) -> void override { host_->set_present_request(std::move(h)); }
    /// @brief 运行时更新窗口标题（转发内嵌宿主）。
    /// @param title 新窗口标题（UTF-8）。
    auto set_title(const std::string &title) -> void override { host_->set_title(title); }

    /// @brief 委托宿主：装饰样式热更与安全区口径均以 AppKit 宿主为准（GPU 层只换上屏路径）。
    /// @param style 新的标题栏样式。
    auto set_title_bar_style(const TitleBarStyle &style) -> void override { host_->set_title_bar_style(style); }
    /// @brief 委托宿主：投影配置由 AppKit 宿主持有（本层只换上屏路径）。
    /// @param style 新的窗框样式。
    auto set_window_frame_style(const WindowFrameStyle &style) -> void override {
        host_->set_window_frame_style(style);
    }
    /// @brief 委托宿主：安全区口径与 AppKit 宿主逐值一致。
    /// @return 四向内边距（逻辑 dp）。
    [[nodiscard]] auto content_inset() const -> EdgeInsets override { return host_->content_inset(); }
    /// @brief 运行时更新悬停光标形状（转发内嵌宿主；句柄缓存与释放均在宿主）。
    /// @param shape 光标语义形状，按 MacOSSurface 映射表转为 NSCursor。
    auto set_cursor(CursorShape shape) -> void override { host_->set_cursor(shape); }
    /// @brief IME 桥 provider 转发（候选窗定位全在内嵌宿主的事件泵里生效）。
    /// @param provider 返回插入点客户区矩形（物理像素）的回调。
    auto set_composition_caret_provider(std::function<Rect()> provider) -> void override {
        host_->set_composition_caret_provider(std::move(provider));
    }

    /// @brief vsync 开启且 GPU 路径可用时，FIFO present 阻塞到 vblank 自带帧节拍。
    /// @return 生效为 true（帧调度据此跳过 CPU 端 sleep 节流）。
    [[nodiscard]] auto paces_frames() const -> bool override { return gpu_ != nullptr && vsync_; }
    /// @brief 启用/关闭垂直同步（口径同 X11 版：swapchain 重配置时生效）。
    /// @param on true 启用 FIFO/vsync，false 关闭。
    auto set_vsync(bool on) -> void;
    /// @brief 当前 vsync 选项。
    /// @return 开启为 true。
    [[nodiscard]] auto vsync() const -> bool { return vsync_; }

    /// @brief begin_frame 铺的浅色底色（与内嵌 MacOSSurface 同色）。
    /// @return 底色 RGBA（245,245,247,255）。
    [[nodiscard]] auto clear_color() const -> Color override { return Color{245, 245, 247, 255}; }

    /// @brief GPU 帧的 CPU 读回 v1 未接：GPU 模式返回 nullptr（save_snapshot 报 unsupported）；
    /// 软件回退帧委托内嵌 MacOSSurface（DEBUG 下返回 Painter 缓冲）。
    /// @return GPU 模式或未开 DEBUG 时为 nullptr；软件回退帧为宿主 Painter RGBA 缓冲首指针。
    [[nodiscard]] auto data() const -> const std::uint8_t * override;

    /// @brief 真实窗口截图：委托内嵌 MacOSSurface 的自绘缓存路径（GPU 生效时抓不到 Metal 层内容，
    /// 与 X11 / Wayland 版「GPU 模式截图口径」同源，见 `WgpuX11Surface::capture_window`）。
    /// @param path 输出 PNG 文件路径。
    /// @return 转发宿主结果：抓取并写盘成功返回 true；Release 下返回 unsupported 错误。
    [[nodiscard]] auto capture_window(const std::string &path) -> Result<bool> override;

    /// @brief 已呈现帧数（GPU 帧与软件回退帧均计数）。
    /// @return 迄今上屏（GPU 或软件路径）的总帧数。
    [[nodiscard]] auto frame_count() const -> int override { return frame_; }

    /// @brief 原生窗口句柄：内嵌 MacOSSurface 的 `NSWindow *`。
    [[nodiscard]] auto native_handle() const -> void * override { return host_->native_handle(); }

    /// @brief 无障碍桥：落在内嵌宿主（NSAccessibility 桥由 MacOSSurface 承接，GPU/软件路径共用）。
    /// @return 宿主持有的桥指针（未建桥/降级时为 nullptr；宿主拥有生命周期）。
    [[nodiscard]] auto accessibility_provider() const -> a11y::Provider * override {
        return host_->accessibility_provider();
    }
    /// @brief 注入语义树根（转发内嵌宿主；首帧注入触发建桥）。
    /// @param root 语义树根控件指针。
    auto set_accessibility_root(Widget *root) -> void override { host_->set_accessibility_root(root); }

  private:
    /// @brief 帧 sink 适配器：逻辑 dp × 宿主 scale → 设备像素转发 `WgpuRhi`，
    /// 并记录本帧是否走 GPU 路径（present 据此分流）。同 X11 版 WgpuX11Surface::Sink。
    class Sink final : public rhi::RhiFrameSink {
      public:
        /// @brief 构造：绑定 wgpu 后端与所属 Surface（两者生命周期由 Surface 保证）。
        /// @param rhi wgpu RHI 实例引用。
        /// @param owner 所属 WgpuMacOSSurface 引用（记录本帧 GPU 状态）。
        Sink(rhi::WgpuRhi &rhi, WgpuMacOSSurface &owner) : rhi_(&rhi), owner_(&owner) {}

        /// @brief 后端名字（诊断/日志标识）。
        /// @return 固定字符串视图 "gpu-wgpu"。
        [[nodiscard]] auto name() const -> std::string_view override { return "gpu-wgpu"; }
        /// @brief 取底层 RHI 后端引用（供上层录制帧命令）。
        /// @return 绑定的 WgpuRhi 的基类引用。
        [[nodiscard]] auto backend() -> rhi::RhiBackend & override { return *rhi_; }
        /// @brief 开始 GPU 帧：逻辑 dp 尺寸 ×scale 折算设备像素后转发 `WgpuRhi::begin_frame`。
        /// 失败置 owner 的永久回退标志（gpu_dead_）。
        /// @param width 帧逻辑宽（dp）。
        /// @param height 帧逻辑高（dp）。
        /// @param scale DPI 缩放因子（非正按 1.0 兜底）。
        /// @return GPU 帧开始成功为 true；失败为 false（本帧转软件回退）。
        [[nodiscard]] auto begin_frame(int width, int height, float scale) -> bool override;
        /// @brief 结束 GPU 帧：转发 `WgpuRhi::end_frame`（内部 `wgpuSurfacePresent` 上屏）。
        auto end_frame() -> void override { rhi_->end_frame(); }

      private:
        rhi::WgpuRhi *rhi_;
        WgpuMacOSSurface *owner_;
    };

    /// @brief 隐藏/恢复金属子视图（软件回退与 GPU 生效间的可见性切换；幂等）。
    /// @param hidden true 隐藏（软件回退路径接管绘制），false 恢复（GPU 路径生效）。
    auto set_metal_view_hidden(bool hidden) -> void;
    /// @brief 把设备像素密度同步进 CAMetalLayer（`contentsScale`，幂等）。
    ///
    /// Retina 下 swapchain 的 drawable 尺寸 = bounds × contentsScale，须与 RHI configure 的
    /// 设备像素尺寸一致；由 `Sink::begin_frame` 以宿主上报的 `scale_factor` 每帧同步。
    /// @param scale 设备像素密度（非正按 1.0 兜底）。
    auto sync_metal_layer_scale(float scale) -> void;

    std::unique_ptr<MacOSSurface> host_;  ///< 内嵌 AppKit 宿主（窗口/事件/软件回退上屏）
    std::unique_ptr<rhi::WgpuRhi> gpu_;  ///< wgpu 后端（nullptr = 初始化失败，纯软件回退）
    std::unique_ptr<Sink> sink_;  ///< 帧 sink 适配器（与 gpu_ 同生命周期）
    void *metal_view_ = nullptr;  ///< 专用 Metal 子视图（NSView *，void * 承载；公共头零 AppKit 依赖）

    bool vsync_ = true;
    bool gpu_frame_active_ = false;  ///< 本帧 sink.begin_frame 成功（present 时消费）
    bool gpu_dead_ = false;  ///< 运行期 GPU 失效（永久软件回退）
    int frame_ = 0;  ///< 已呈现帧计数
    int software_present_ = 0;  ///< 软件路径上屏帧数（见 software_present_count()）
};

}  // namespace aurora

#endif  // AURORA_BACKEND_GPU_WGPU && AURORA_BACKEND_MACOS
