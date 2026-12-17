#include <memory>
#include <stdexcept>
#include <string>

#include "aurora/core/log.h"
#include "aurora/core/platform.h"  // NOLINT
#include "aurora/window/surface.h"
#include "aurora/window/window.h"

// Win32 分支仅在 AURORA_BACKEND_WIN32 定义时拉入 <windows.h> 等重型头，否则整体剔除。
#ifdef AURORA_BACKEND_WIN32
#include "aurora/window/win32_surface.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
/// @brief Windows SDK 精简包含宏：阻断 Winsock/DDE 等旧子系统头文件，缩减 windows.h 包含面。
/// @param naming 非真实形参：门禁解析把本宏行尾行内豁免标记中的括号误当参数表；宏本身无参数。
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif
#include <windows.h>

// DPI 感知常量（兼容较旧 Windows SDK，避免版本宏依赖）。
// 注：原定义位于 win32_host.h；pimpl 重构后该头不再包含 <windows.h>，
// 故把兼容性垫片移至此文件（本文件使用这些常量，平台头显式包含）。
#ifndef PROCESS_PER_MONITOR_DPI_AWARE
// Windows SDK 版本旋钮，不可改名
// NOLINTNEXTLINE(*-macro-usage, *-identifier-naming)
#define PROCESS_PER_MONITOR_DPI_AWARE 2
#endif
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)(-3))
#endif
#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042  ///< 系统「客户端区动画」开关（旧 SDK 可能缺定义）。
#endif
#endif

// D3D11 分支仅在 AURORA_BACKEND_D3D11 定义时编译（需 d3d11/dxgi/d3dcompiler）。
#ifdef AURORA_BACKEND_D3D11
#include "aurora/window/d3d11_surface.h"
#endif

// wgpu GPU 栅格分支需 AURORA_BACKEND_GPU_WGPU + 宿主（Win32/X11/Wayland，各自平台专属）。
#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_WIN32)
#include "aurora/window/wgpu_win32_surface.h"
#endif
#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_X11)
#include "aurora/window/wgpu_x11_surface.h"
#endif
#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_WAYLAND)
#include "aurora/window/wgpu_wayland_surface.h"
#endif
#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_MACOS)
#include "aurora/window/wgpu_macos_surface.h"
#endif

// 无障碍偏好播种（`os_accessibility_settings`）跨后端共用，故本头必须在下面的条件块之外。
#include "aurora/window/platform.h"

// Glfw 分支仅在 AURORA_BACKEND_GLFW 定义时编译，避免默认构建引入 GLFW/OpenGL 依赖
// （保证零三方依赖的默认库）。
#ifdef AURORA_BACKEND_GLFW
#include "aurora/window/glfw_surface.h"
#endif
#ifdef AURORA_BACKEND_X11
#include "aurora/window/x11_surface.h"
#endif
#ifdef AURORA_BACKEND_WAYLAND
#include <cstdlib>

#include "aurora/window/wayland_surface.h"
#endif
#ifdef AURORA_BACKEND_MACOS
#include "aurora/window/macos_surface.h"
#endif
#ifdef AURORA_BACKEND_WASM
#include "aurora/window/wasm_surface.h"
#endif

namespace aurora {
// 通用：用已构造的 Surface 组装 Window，并套用跨后端共享的尺寸/标题。
//
// DPI 感知在这里启用（而非在 `Win32Host::Impl` 构造体内）：本函数是**所有** `create_window`
// 重载的公共出口，而各重载在调用它**之前**就已经把 Surface 构造出来了——`Win32Surface` 的
// 构造即 `CreateWindowExA`。放到 `Impl` 构造里就必然晚于首个窗口，进程在该时刻的 DPI 感知
// 尚未生效，`GetDeviceCaps` 只能回 96（= scale 1.0）。此处是「任何窗口创建之前」的最后可用
// 落点，与 `specification/03-layout-render.md` 的承诺一致。函数自身幂等（进程级 static 守卫），
// 直接构造 `Win32Host` 的消费者仍由 `Impl` 构造体内那处兜底。
/// @brief 首次真实窗口建立时把 OS 无障碍偏好播种进进程级单例（进程内一次）。
///
/// 播种的是什么：高对比 / 减弱动效 / 字号缩放三档（`os_accessibility_settings()`）。本库的窗口
/// 每帧拿这份单例比对（`Window::sync_accessibility_fold()`），故播一次即让「启动时系统已开高对比
/// 或调过字号」生效，不必等用户先动一次开关；运行期变化由各后端推送（Win32 `WM_SETTINGCHANGE`、
/// macOS `NSWorkspace` 通知）继续更新。
///
/// 为什么只播一次、且只对真实后端播：单例同时是**应用与测试的注入点**（`set_accessibility_settings`）。
/// 每次建窗都写会覆盖应用在首个窗口之后设置的自定义档；无头 Surface 则是单测注入的固定接缝，
/// 一旦播种就再也测不了「开关置位后如何表现」。两个约束合起来的口径是「OS 只在第一次有机会
/// 说话」——此后的真值来源是显式设置或后端推送。
static auto seed_os_accessibility_once() -> void {
    static bool seeded = false;
    if (seeded) {
        return;
    }
    seeded = true;
    set_accessibility_settings(os_accessibility_settings());
}

static auto make_window(std::unique_ptr<Surface> surf, const WindowOptions &o) -> std::unique_ptr<Window> {
    enable_dpi_awareness();
    // 无头 Surface 不播种：它是测试注入无障碍档位的接缝（见上）。
    if (dynamic_cast<const HeadlessSurface *>(surf.get()) == nullptr) {
        seed_os_accessibility_once();
    }
    auto w = std::make_unique<Window>(std::move(surf));
    w->set_title(o.title);
    return w;
}

// 自定义 Surface：仅一个稳定入口，注入任意已构造的 Surface（含第三方/自定义实现）。
// 空 surface 返回 Error（不崩溃），错误归属调用方（其持有本 Result）。
auto create_window(std::unique_ptr<Surface> surface, const WindowOptions &opts) -> Result<std::unique_ptr<Window>> {
    if (!surface) {
        return make_error(ErrorCode::PlatformUnavailable, "create_window(Surface): null surface provided.",
                          "Pass a valid Surface (e.g. au::HeadlessSurface) or use App().surface(...).",
                          "aurora/window/window.h");
    }
    return make_window(std::move(surface), opts);
}

// ---- Surface 专属工厂：每个重载只认识自己 Surface 的选项，无被忽略的字段 ----

auto create_window(const HeadlessOptions &opts) -> Result<std::unique_ptr<Window>> {
    auto surf = std::make_unique<HeadlessSurface>(opts.png_path, opts.size);
    return make_window(std::move(surf), opts);
}

#ifdef AURORA_BACKEND_WIN32
auto create_window(const Win32Options &opts) -> Result<std::unique_ptr<Window>> {
// 渲染后端偏好：统一的硬件加速可选开关。
#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_WIN32)
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // wgpu GPU 栅格路径（DisplayList 直接在 GPU 端光栅化，非 CPU 像素上传）。
        // Auto 不隐式选择本路径（保持既有 D3D11 优先序），仅显式强制时启用。
        auto gpu =
            std::make_unique<WgpuWin32Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                               opts.title, opts.style, true, opts.visibility);
        if (!gpu->is_available()) {
            // 强制 GPU 栅格：设备创建失败不静默降级，错误归属调用方（对齐 GpuD3D11 口径）。
            return make_error(ErrorCode::RendererUnavailable,
                              "create_window: RendererPreference::GpuWgpu requested but WgpuWin32Surface init failed.",
                              "Use RendererPreference::Auto to fall back to D3D11/GDI presenters.",
                              "aurora/window/window.h");
        }
        return make_window(std::move(gpu), opts);
    }
#else
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // 未编译 wgpu 后端（或缺 Win32 宿主）：强制 GPU 栅格时报错（Auto 不会隐式选它）。
        return make_error(
            ErrorCode::RendererUnavailable,
            "create_window: RendererPreference::GpuWgpu requested but AURORA_BACKEND_GPU_WGPU (with Win32/X11 host) "
            "is not compiled in.",
            "Rebuild with -DAURORA_BACKEND_GPU_WGPU=ON, or use RendererPreference::Auto/Software.",
            "aurora/window/window.h");
    }
#endif
#ifdef AURORA_BACKEND_D3D11
    if (opts.renderer == RendererPreference::Auto || opts.renderer == RendererPreference::GpuD3D11) {
        auto gpu = std::make_unique<D3D11Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                                  opts.title, opts.style, opts.visibility);
        if (gpu->is_available()) {
            return make_window(std::move(gpu), opts);
        }
        if (opts.renderer == RendererPreference::GpuD3D11) {
            // 强制 GPU：设备创建失败不静默降级，错误归属调用方。
            return make_error(ErrorCode::RendererUnavailable,
                              "create_window: RendererPreference::GpuD3D11 requested but D3D11 device init failed.",
                              "Use RendererPreference::Auto to fall back to software GDI.", "aurora/window/window.h");
        }
        AURORA_LOG_INFO("window", "D3D11 device unavailable; falling back to software GDI presenter.");
    }
#else
    if (opts.renderer == RendererPreference::GpuD3D11) {
        // 未编译 D3D11 后端：强制 GPU 时报错（Auto 静默走软件）。
        return make_error(
            ErrorCode::RendererUnavailable,
            "create_window: RendererPreference::GpuD3D11 requested but AURORA_BACKEND_D3D11 is not compiled in.",
            "Rebuild with -DAURORA_BACKEND_D3D11=ON, or use RendererPreference::Auto/Software.",
            "aurora/window/window.h");
    }
#endif
    auto surf = std::make_unique<Win32Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                               opts.title, opts.style, opts.visibility);
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_D3D11
auto create_window(const D3D11Options &opts) -> Result<std::unique_ptr<Window>> {
    auto surf = std::make_unique<D3D11Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                               opts.title, opts.style, opts.visibility);
    surf->set_vsync(opts.vsync);  // vsync 可选（false 交还 CPU 端帧预算节流）
    return make_window(std::move(surf), opts);
}
#endif

#if defined(AURORA_BACKEND_GPU_WGPU) && (defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_X11) || \
                                         defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_MACOS))
auto create_window(const WgpuOptions &opts) -> Result<std::unique_ptr<Window>> {
    // 宿主编译期择一：Win32 → X11 → macOS → Wayland（Linux 两宏并开时取 X11，经 XWayland 亦可跑；
    // 直达 Wayland 宿主走 create_window(WaylandOptions)+GpuWgpu 或本函数下方的运行期口径——
    // WindowOptions 侧由 create_native_window 按会话选择）。
#ifdef AURORA_BACKEND_WIN32
    auto surf =
        std::make_unique<WgpuWin32Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                           opts.title, opts.style, opts.vsync, opts.visibility);
#elif defined(AURORA_BACKEND_X11)
    auto surf = std::make_unique<WgpuX11Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                                 opts.title, opts.style, opts.vsync, opts.visibility);
#elif defined(AURORA_BACKEND_MACOS)
    auto surf =
        std::make_unique<WgpuMacOSSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                           opts.title, opts.style, opts.vsync, opts.visibility);
#else
    auto surf =
        std::make_unique<WgpuWaylandSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                             opts.title, opts.style, opts.vsync, opts.visibility);
#endif
    if (!surf->is_available()) {
        // 专属工厂不静默降级为软件路径：初始化失败（无 DISPLAY/adapter/device/swapchain）归属调用方。
        return make_error(ErrorCode::RendererUnavailable,
                          "create_window(Wgpu): wgpu device/surface init failed (no adapter or native window?).",
                          "Check GPU driver availability and display session, or use the platform software "
                          "factory with RendererPreference::Auto/Software.",
                          "aurora/window/wgpu_win32_surface.h");
    }
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_GLFW
auto create_window(const GlfwOptions &opts) -> Result<std::unique_ptr<Window>> {
    GlfwSurface::Config cfg;
    cfg.size = opts.size;
    cfg.title = opts.title;
    cfg.gl_major = opts.gl_major;
    cfg.gl_minor = opts.gl_minor;
    cfg.resizable = opts.resizable;
    cfg.render_mode = opts.gpu ? GlfwSurface::RenderMode::HardwareGL : GlfwSurface::RenderMode::SoftwareTexture;
    cfg.visibility = opts.visibility;
    // 无显示环境 / GL 上下文不可用（无头 CI、Basic Render 仅 GL 1.1 等）：构造抛
    // std::runtime_error，转为 PlatformUnavailable 错误，对齐 X11/Wayland 工厂的 Result 契约，
    // 异常不跨公共 API 边界。
    std::unique_ptr<GlfwSurface> surf;
    try {
        surf = std::make_unique<GlfwSurface>(cfg);
    } catch (const std::runtime_error &e) {
        return make_error(ErrorCode::PlatformUnavailable,
                          std::string("create_window(Glfw): ") + e.what() + " (no display or OpenGL context?).",
                          "Run inside a desktop session with an OpenGL-capable display, or fall back to "
                          "create_window(HeadlessOptions).",
                          "aurora/window/window.h");
    }
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_X11
auto create_window(const X11Options &opts) -> Result<std::unique_ptr<Window>> {
#ifdef AURORA_BACKEND_GPU_WGPU
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // wgpu GPU 栅格路径（X11 宿主）：Auto 不隐式选择本路径，仅显式强制时启用（Win32 同口径）。
        auto gpu =
            std::make_unique<WgpuX11Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                             opts.title, opts.style, true, opts.visibility);
        if (!gpu->is_available()) {
            // 强制 GPU 栅格：init 失败不静默降级，错误归属调用方。
            return make_error(ErrorCode::RendererUnavailable,
                              "create_window: RendererPreference::GpuWgpu requested but WgpuX11Surface init failed.",
                              "Use RendererPreference::Auto to fall back to the XPutImage software presenter.",
                              "aurora/window/window.h");
        }
        return make_window(std::move(gpu), opts);
    }
#else
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // 未编译 wgpu 后端：强制 GPU 栅格时报错（Auto 不会隐式选它）。
        return make_error(
            ErrorCode::RendererUnavailable,
            "create_window: RendererPreference::GpuWgpu requested but AURORA_BACKEND_GPU_WGPU is not compiled in.",
            "Rebuild with -DAURORA_BACKEND_GPU_WGPU=ON, or use RendererPreference::Auto/Software.",
            "aurora/window/window.h");
    }
#endif
    auto surf = std::make_unique<X11Surface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                             opts.title, opts.style, opts.visibility);
    if (!surf->is_available()) {
        // 无 DISPLAY（纯 TTY/CI）或连接失败：不崩溃，错误归属调用方（AI 可枚举）。
        return make_error(ErrorCode::PlatformUnavailable, "create_window(X11): cannot open X display (DISPLAY unset?).",
                          "Run inside an X11/Wayland(XWayland) session, or fall back to "
                          "create_window(HeadlessOptions).",
                          "aurora/window/x11_surface.h");
    }
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_WAYLAND
auto create_window(const WaylandOptions &opts) -> Result<std::unique_ptr<Window>> {
#ifdef AURORA_BACKEND_GPU_WGPU
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // wgpu GPU 栅格路径（Wayland 宿主）：Auto 不隐式选择本路径，仅显式强制时启用（Win32/X11 同口径）。
        auto gpu =
            std::make_unique<WgpuWaylandSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                                 opts.title, opts.style, true, opts.visibility);
        if (!gpu->is_available()) {
            // 强制 GPU 栅格：init 失败不静默降级，错误归属调用方。
            return make_error(
                ErrorCode::RendererUnavailable,
                "create_window: RendererPreference::GpuWgpu requested but WgpuWaylandSurface init failed.",
                "Use RendererPreference::Auto to fall back to the wl_shm software presenter.",
                "aurora/window/window.h");
        }
        return make_window(std::move(gpu), opts);
    }
#else
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // 未编译 wgpu 后端：强制 GPU 栅格时报错（Auto 不会隐式选它）。
        return make_error(
            ErrorCode::RendererUnavailable,
            "create_window: RendererPreference::GpuWgpu requested but AURORA_BACKEND_GPU_WGPU is not compiled in.",
            "Rebuild with -DAURORA_BACKEND_GPU_WGPU=ON, or use RendererPreference::Auto/Software.",
            "aurora/window/window.h");
    }
#endif
    auto surf = std::make_unique<WaylandSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                                 opts.title, opts.style, opts.visibility);
    if (!surf->is_available()) {
        // 无 WAYLAND_DISPLAY（纯 TTY/X11 会话/CI）或连接失败：不崩溃，错误归属调用方（AI 可枚举）。
        return make_error(ErrorCode::PlatformUnavailable,
                          "create_window(Wayland): cannot connect to Wayland compositor (WAYLAND_DISPLAY unset?).",
                          "Run inside a Wayland session, or fall back to create_window(X11Options) / "
                          "create_window(HeadlessOptions).",
                          "aurora/window/wayland_surface.h");
    }
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_MACOS
auto create_window(const MacOSOptions &opts) -> Result<std::unique_ptr<Window>> {
#ifdef AURORA_BACKEND_GPU_WGPU
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // wgpu GPU 栅格路径（AppKit 宿主）：Auto 不隐式选择本路径，仅显式强制时启用（X11/Wayland 同口径）。
        auto gpu =
            std::make_unique<WgpuMacOSSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                               opts.title, opts.style, true, opts.visibility);
        if (!gpu->is_available()) {
            // 强制 GPU 栅格：init 失败不静默降级，错误归属调用方。
            return make_error(ErrorCode::RendererUnavailable,
                              "create_window: RendererPreference::GpuWgpu requested but WgpuMacOSSurface init failed.",
                              "Use RendererPreference::Auto to fall back to the CGImage software presenter.",
                              "aurora/window/window.h");
        }
        return make_window(std::move(gpu), opts);
    }
#else
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // 未编译 wgpu 后端：强制 GPU 栅格时报错（Auto 不会隐式选它）。
        return make_error(
            ErrorCode::RendererUnavailable,
            "create_window: RendererPreference::GpuWgpu requested but AURORA_BACKEND_GPU_WGPU is not compiled in.",
            "Rebuild with -DAURORA_BACKEND_GPU_WGPU=ON, or use RendererPreference::Auto/Software.",
            "aurora/window/window.h");
    }
#endif
    auto surf = std::make_unique<MacOSSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                               opts.title, opts.style, opts.visibility);
    return make_window(std::move(surf), opts);
}
#endif

#ifdef AURORA_BACKEND_WASM
auto create_window(const WasmOptions &opts) -> Result<std::unique_ptr<Window>> {
    auto surf = std::make_unique<WasmSurface>(static_cast<int>(opts.size.width), static_cast<int>(opts.size.height),
                                              opts.canvas_id.c_str());
    return make_window(std::move(surf), opts);
}
#endif

auto create_native_window(const WindowOptions &opts) -> Result<std::unique_ptr<Window>> {
    // 与 auto_detect_surface() 同序：按当前构建内编译的后端选择真实显示后端，
    // 无任何真实显示后端时回退 Headless（内存帧缓冲，保证 demo/工具跨平台可编译可运行）。
#if defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_X11)
    // Linux 桌面：运行期按会话类型选择——Wayland 会话优先原生 Wayland，
    // 失败（或 X11 会话）再试 X11（Wayland 会话下经 XWayland），最后 Headless 兜底。
#ifdef AURORA_BACKEND_GPU_WGPU
    if (opts.renderer == RendererPreference::GpuWgpu) {
        // 强制 GPU 栅格：运行期按会话选宿主（Wayland 会话优先原生 Wayland 宿主，与下方
        // 软件路径的会话选择同序；X11 会话/兜底走 X11 宿主）。错误归属调用方不静默降级；
        // 宿主专属工厂 init 失败即返回该错误，不再换宿主重试。
#ifdef AURORA_BACKEND_WAYLAND
        if (std::getenv("WAYLAND_DISPLAY") != nullptr) {
            return create_window(WaylandOptions{opts});
        }
#endif
#ifdef AURORA_BACKEND_X11
        return create_window(X11Options{opts});
#else
        // 仅编译了 Wayland 宿主（无 X11）：落到上面的 Wayland 分支或此处专属工厂报错。
        return create_window(WaylandOptions{opts});
#endif
    }
#endif
#ifdef AURORA_BACKEND_WAYLAND
    if (std::getenv("WAYLAND_DISPLAY") != nullptr) {
        if (auto r = create_window(WaylandOptions{opts})) {
            return r;
        }
        AURORA_LOG_WARN("window", "create_native_window: Wayland compositor unavailable; trying next backend.");
    }
#endif
#ifdef AURORA_BACKEND_X11
    if (auto r = create_window(X11Options{opts})) {
        return r;
    }
#endif
    // 真实显示不可用（无 DISPLAY/WAYLAND_DISPLAY 的 CI/SSH 环境）：降级内存帧缓冲，demo/工具仍可跑通。
    AURORA_LOG_WARN("window", "create_native_window: no display available; falling back to HeadlessSurface.");
    return create_window(HeadlessOptions{opts});
#elif defined(AURORA_BACKEND_MACOS)
    return create_window(MacOSOptions{opts});
#elif defined(AURORA_BACKEND_WASM)
    return create_window(WasmOptions{opts});
#elif defined(AURORA_BACKEND_WIN32)
    return create_window(Win32Options{opts});
#elif defined(AURORA_BACKEND_GLFW)
    return create_window(GlfwOptions{opts});
#else
    // 无头后端恒编入：无真实显示后端时回退内存帧缓冲，不需要条件编译。
    return create_window(HeadlessOptions{opts});
#endif
}

auto auto_detect_surface() -> SurfaceKind {
#if defined(AURORA_BACKEND_WAYLAND) && defined(AURORA_BACKEND_X11)
    // 双后端构建：运行期按会话类型选择（Wayland 会话 → 原生 Wayland；否则 X11/XWayland）。
    return std::getenv("WAYLAND_DISPLAY") != nullptr ? SurfaceKind::Wayland : SurfaceKind::X11;
#elif defined(AURORA_BACKEND_WAYLAND)
    return SurfaceKind::Wayland;
#elif defined(AURORA_BACKEND_X11)
    return SurfaceKind::X11;
#elif defined(AURORA_BACKEND_MACOS)
    return SurfaceKind::MacOS;
#elif defined(AURORA_BACKEND_WASM)
    return SurfaceKind::Wasm;
#elif defined(AURORA_BACKEND_WIN32)
    return SurfaceKind::Win32;
#elif defined(AURORA_BACKEND_GLFW)
    return SurfaceKind::Glfw;
#else
    // 无真实显示后端：无头后端恒编入，返回其枚举值（API 稳定）。
    return SurfaceKind::Headless;
#endif
}

auto enable_dpi_awareness() -> void {
#ifdef AURORA_PLATFORM_WINDOWS
    // 进程级一次性启用：优先 Per-Monitor V2，回退 V1，再回退 SetProcessDPIAware
    // （运行时解析函数指针，避免老 SDK 版本宏依赖；兼容常量见 win32_surface.h）。
    // GetProcAddress 返回 FARPROC，先经 void* 中转再转为目标函数指针，规避 GCC 的
    // -Wcast-function-type 误报警告。
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    using SetDpiCtxFn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
    // NOLINTBEGIN(*-pro-type-reinterpret-cast, *-casting-through-void)
    if (const auto f = reinterpret_cast<SetDpiCtxFn>(reinterpret_cast<void *>(
            GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext")))) {
        f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return;
    }
    using SetDpiFn = HRESULT(WINAPI *)(int);
    if (const auto f = reinterpret_cast<SetDpiFn>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("shcore.dll"), "SetProcessDpiAwareness")))) {
        (void)f(PROCESS_PER_MONITOR_DPI_AWARE);
        return;
    }
    // NOLINTEND(*-pro-type-reinterpret-cast, *-casting-through-void)
    SetProcessDPIAware();
#else
    // macOS / Linux：DPI 感知由系统 compositor / Cocoa 自动处理，无需 opt-in；空实现保证跨平台调用安全。
#endif
}
}  // namespace aurora