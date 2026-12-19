// ============================================================
// wgpu_macos_surface.cpp — AppKit 宿主 + WgpuRhi GPU 栅格上屏后端实现
// 见 include/aurora/window/wgpu_macos_surface.h 的设计说明（宿主组合 / Metal 子视图 / 失败分层）。
// ============================================================

#include "aurora/window/wgpu_macos_surface.h"

#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_PLATFORM_MACOS) && defined(AURORA_BACKEND_MACOS)

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "aurora/core/log.h"

// 专用 Metal 子视图：wantsLayer + CAMetalLayer，只承载 GPU 上屏。
// - hitTest 返回 nil：不拦截鼠标/键盘事件（事件仍由宿主内容视图处理）；
// - autoresizing 尺寸随父视图：宿主内容视图默认 autoresizesSubviews，窗口缩放自动跟随；
// - 与宿主软件路径完全解耦：宿主 drawRect 画在父视图，金属子视图盖在其上；GPU 失效时
//   隐藏本子视图即恢复 CGImage 软件路径（wgpu_macos_surface.h 设计说明）。
@interface AuroraMacMetalView : NSView
@end

@implementation AuroraMacMetalView
+ (Class)layerClass {
    return [CAMetalLayer class];
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        // 非不透明：透明窗口语义与 GPU 层共存时不强行铺黑底（透明 + wgpu 组合未申报支持）。
        self.layer.opaque = NO;
        // 宽高随父视图缩放：宿主内容视图 autoresizesSubviews 默认开，无需逐帧同步。
        self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    }
    return self;
}

- (NSView *)hitTest:(NSPoint)point {
    (void)point;
    return nil;  // 纯渲染层：事件穿透给宿主内容视图
}
@end

namespace aurora {

// ---- 帧 sink 适配（口径同 X11 WgpuX11Surface::Sink） ----

auto WgpuMacOSSurface::Sink::begin_frame(int width, int height, float scale) -> bool {
    // `Window::present_gpu_frame` 传逻辑 dp 尺寸；`RhiFrameSink` 契约要求设备像素。
    const float s = scale > 0.0F ? scale : 1.0F;
    const int dev_w = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * s)));
    const int dev_h = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * s)));
    // drawable 尺寸 = bounds × contentsScale，须先于 RHI configure（按设备像素）同步到位。
    owner_->sync_metal_layer_scale(s);
    const bool ok = rhi_->begin_frame(dev_w, dev_h, s);
    owner_->gpu_frame_active_ = ok;
    if (!ok) {
        owner_->gpu_dead_ = true;  // 运行期失效：此后 data() 可读软件回退帧缓冲
        owner_->set_metal_view_hidden(true);  // 金属层不再上屏，软件路径接管绘制
    }
    return ok;
}

// ---- 构造 / 析构 ----

WgpuMacOSSurface::WgpuMacOSSurface(int width, int height, const std::string &title, const WindowStyleOptions &style,
                                   bool vsync, WindowVisibility visibility)
    : vsync_(vsync) {
    host_ = std::make_unique<MacOSSurface>(width, height, title, style, visibility);
    // MacOSSurface 无 is_available()（AppKit 宿主构造不设失败位），以窗口壳存在性为准：
    // native_handle() 为 NSWindow*，无桌面会话/壳失败时为空。
    if (host_->native_handle() == nullptr) {
        AURORA_LOG_ERROR("wgpu-macos-surface", "MacOSSurface host creation failed");
        return;
    }
    // Metal 层装配：宿主内容视图上挂专用子视图，层指针交 RHI（WGPUSurfaceSourceMetalLayer）。
    auto *content_view = static_cast<NSView *>(host_->content_view());
    if (content_view == nil) {
        AURORA_LOG_ERROR("wgpu-macos-surface", "host content view unavailable");
        return;
    }
    const NSRect bounds = [content_view bounds];
    auto *metal_view = [[AuroraMacMetalView alloc] initWithFrame:bounds];
    [content_view addSubview:metal_view];
    metal_view_ = metal_view;  // alloc 的 +1 转给 superview 持有（随宿主析构整体回收）

    rhi::WgpuRhiOptions opts;
    opts.metal_layer = (__bridge void *)metal_view.layer;
    opts.vsync = vsync_;
    auto rhi = std::make_unique<rhi::WgpuRhi>(opts);
    if (rhi->valid()) {
        gpu_ = std::move(rhi);
        sink_ = std::make_unique<Sink>(*gpu_, *this);
    } else {
        // 构造期失败：is_available() false，工厂按 RendererPreference 报错/改选后端；
        // 若被直接注入使用，则本类隐藏金属子视图、以 CGImage 路径纯软件上屏。
        AURORA_LOG_WARN("wgpu-macos-surface", "WgpuRhi init failed; falling back to software CGImage presentation");
        set_metal_view_hidden(true);
    }
}

// 成员逆序析构：sink_/gpu_（wgpu surface 引用 CAMetalLayer）先于 metal_view_/host_ 销毁。
// metal_view_ 的内存随宿主内容视图释放（ARC 下 superview 持有 subview），此处不直接触碰。
WgpuMacOSSurface::~WgpuMacOSSurface() = default;

// ---- 能力与帧调度挂点 ----

auto WgpuMacOSSurface::is_available() const -> bool {
    return host_ != nullptr && host_->native_handle() != nullptr && gpu_ != nullptr && gpu_->valid();
}

auto WgpuMacOSSurface::gpu_backend() -> rhi::RhiFrameSink * { return sink_.get(); }

auto WgpuMacOSSurface::set_vsync(bool on) -> void {
    // v1 口径同 X11 版：swapchain 配置后不改，运行期设置下次重配置时生效。
    vsync_ = on;
}

auto WgpuMacOSSurface::set_metal_view_hidden(bool hidden) -> void {
    auto *metal_view = static_cast<NSView *>(metal_view_);
    if (metal_view != nil) {
        metal_view.hidden = hidden;
    }
}

auto WgpuMacOSSurface::sync_metal_layer_scale(float scale) -> void {
    auto *metal_view = static_cast<NSView *>(metal_view_);
    if (metal_view == nil || metal_view.window == nil) {
        return;
    }
    auto *layer = static_cast<CAMetalLayer *>(metal_view.layer);
    const CGFloat s = scale > 0.0F ? static_cast<CGFloat>(scale) : 1.0;
    if (layer.contentsScale != s) {
        layer.contentsScale = s;
    }
}

// ---- 帧生命周期 ----

auto WgpuMacOSSurface::begin_frame(int width, int height) -> Result<bool> {
    // 底色缓冲与软件上屏全在内嵌宿主（其 begin_frame 已含 set_scale + fill 底色）。
    return host_->begin_frame(width, height);
}

auto WgpuMacOSSurface::present() -> Result<bool> {
    if (gpu_frame_active_) {
        // GPU 帧：WgpuRhi::end_frame 已 wgpuSurfacePresent，无需二次上屏。
        gpu_frame_active_ = false;
        ++frame_;
        return Result<bool>{true};
    }
    auto r = host_->present();  // 软件回退帧：CGImage 上屏
    if (r) {
        ++frame_;
        ++software_present_;  // GPU 生效期间本分支不应到达（见 software_present_count()）
    }
    return r;
}

// ---- 诊断与截图 ----

auto WgpuMacOSSurface::data() const -> const std::uint8_t * {
#ifdef AURORA_ENABLE_DEBUG
    // GPU 模式：CPU 侧无帧内容（v1 未接 swapchain 读回）→ nullptr（同 X11 版口径）；
    // 真实窗口画面用 capture_window（GPU 生效时抓不到 Metal 层内容，如实申报）。
    if (gpu_ != nullptr && !gpu_dead_) {
        return nullptr;
    }
    return host_->data();
#else
    return nullptr;
#endif
}

auto WgpuMacOSSurface::capture_window(const std::string &path) -> Result<bool> { return host_->capture_window(path); }

}  // namespace aurora

#endif  // AURORA_BACKEND_GPU_WGPU && AURORA_BACKEND_MACOS
