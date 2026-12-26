/// 测试类型: unit
/// 目标单元: include/aurora/window/native_surfaces.h
/// 测试说明: 聚合包含入口的类型可见性与 Surface 抽象契约，窗口样式默认值、
/// DecorationPolicy/WindowResizeEdge 枚举值序的跨后端映射契约

#include <cstdint>
#include <type_traits>

#include "aurora/window/native_surfaces.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_native_surfaces {

AURORA_TEST_CASE(window_style_options_defaults) {
    constexpr WindowStyleOptions opts;
    AURORA_TEST_CHECK_FALSE(opts.always_on_top);
    AURORA_TEST_CHECK_FALSE(opts.frameless);
    AURORA_TEST_CHECK(opts.decoration == DecorationPolicy::Auto);
    AURORA_TEST_CHECK_FALSE(opts.transparent);
    AURORA_TEST_CHECK_TRUE(opts.resizable);
    // 0 = 不限（最小/最大尺寸默认不限）。
    AURORA_TEST_CHECK_NEAR(opts.min_size.width, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(opts.min_size.height, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(opts.max_size.width, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(opts.max_size.height, 0.0F, 1e-4F);
    // CSD 标题栏样式默认 36dp 高。
    AURORA_TEST_CHECK_NEAR(opts.title_bar.height, 36.0F, 1e-4F);
}

AURORA_TEST_CASE(decoration_policy_enum_order_contract) {
    // surface.h 契约：枚举值序是各后端映射表的公共契约，不得重排。
    static_assert(static_cast<std::uint8_t>(DecorationPolicy::Auto) == 0);
    static_assert(static_cast<std::uint8_t>(DecorationPolicy::ServerSide) == 1);
    static_assert(static_cast<std::uint8_t>(DecorationPolicy::ClientSide) == 2);
    static_assert(static_cast<std::uint8_t>(DecorationPolicy::Borderless) == 3);
    static_assert(static_cast<std::uint8_t>(DecorationPolicy::Frameless) == 4);
    AURORA_TEST_CHECK_EQ(static_cast<std::uint8_t>(DecorationPolicy::Frameless), 4);
}

AURORA_TEST_CASE(window_resize_edge_enum_order_contract) {
    // 契约：None 为下标 0 哨兵（后端据此拒绝），其余按 上/下/左/右/四角 排列。
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::None) == 0);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::Top) == 1);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::Bottom) == 2);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::Left) == 3);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::Right) == 4);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::TopLeft) == 5);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::TopRight) == 6);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::BottomLeft) == 7);
    static_assert(static_cast<std::uint8_t>(WindowResizeEdge::BottomRight) == 8);
    AURORA_TEST_CHECK_EQ(static_cast<std::uint8_t>(WindowResizeEdge::BottomRight), 8);
}

AURORA_TEST_CASE(aggregate_header_exposes_surface_contract) {
    // 聚合头至少暴露抽象层：Surface 抽象、不可拷贝/移动。
    static_assert(std::is_abstract_v<Surface>);
    static_assert(!std::is_copy_constructible_v<Surface>);
    static_assert(!std::is_move_constructible_v<Surface>);
    AURORA_TEST_CHECK_TRUE(std::is_abstract_v<Surface>);

    // 聚合头注释契约：Headless 零三方依赖、默认可用。
    HeadlessSurface const surface;
    AURORA_TEST_CHECK_EQ(surface.frame_count(), 0);
    AURORA_TEST_CHECK_NEAR(surface.size().width, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(surface.size().height, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NULL(surface.data());
}

AURORA_TEST_CASE(backend_surface_set_cursor_contract) {
    // 各真实窗口后端须覆写 Surface::set_cursor（平台光标 API）。
    // 判定为类型级、无须创建真实窗口：T 自身声明 set_cursor 时 `&T::set_cursor` 的类型是
    // `void (T::*)(CursorShape)`；仅继承基类默认空实现时是 `void (Surface::*)(CursorShape)`。
    // （不用「成员函数指针比较」——虚函数取址比较结果未指定，见 [expr.eq]。）
    // 后端专属：本仓库默认无头构建下无任何真实后端宏 → 整例 SKIP；真机构建由 static_assert 守门。
#if defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_GLFW) || defined(AURORA_BACKEND_X11) || \
    defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_MACOS) || defined(AURORA_BACKEND_D3D11)
#ifdef AURORA_BACKEND_WIN32
    static_assert(!std::is_same_v<decltype(&Win32Surface::set_cursor), void (Surface::*)(CursorShape)>,
                  "Win32Surface must override set_cursor");
#endif
#ifdef AURORA_BACKEND_D3D11
    static_assert(!std::is_same_v<decltype(&D3D11Surface::set_cursor), void (Surface::*)(CursorShape)>,
                  "D3D11Surface must override set_cursor (reuses detail::set_win32_cursor)");
#endif
#ifdef AURORA_BACKEND_GLFW
    static_assert(!std::is_same_v<decltype(&GlfwSurface::set_cursor), void (Surface::*)(CursorShape)>,
                  "GlfwSurface must override set_cursor");
#endif
#ifdef AURORA_BACKEND_X11
    static_assert(!std::is_same_v<decltype(&X11Surface::set_cursor), void (Surface::*)(CursorShape)>,
                  "X11Surface must override set_cursor");
#endif
#ifdef AURORA_BACKEND_WAYLAND
    static_assert(!std::is_same_v<decltype(&WaylandSurface::set_cursor), void (Surface::*)(CursorShape)>,
                  "WaylandSurface must override set_cursor");
#endif
#ifdef AURORA_BACKEND_MACOS
    static_assert(!std::is_same_v<decltype(&MacOSSurface::set_cursor), void (Surface::*)(CursorShape)>,
                  "MacOSSurface must override set_cursor");
#endif
#ifdef AURORA_BACKEND_GPU_WGPU
#ifdef AURORA_BACKEND_WIN32
    static_assert(!std::is_same_v<decltype(&WgpuWin32Surface::set_cursor), void (Surface::*)(CursorShape)>,
                  "WgpuWin32Surface must override set_cursor (forwards to the Win32Host host)");
#endif
#ifdef AURORA_BACKEND_X11
    static_assert(!std::is_same_v<decltype(&WgpuX11Surface::set_cursor), void (Surface::*)(CursorShape)>,
                  "WgpuX11Surface must override set_cursor (forwards to the embedded X11Surface host)");
#endif
#ifdef AURORA_BACKEND_MACOS
    static_assert(!std::is_same_v<decltype(&WgpuMacOSSurface::set_cursor), void (Surface::*)(CursorShape)>,
                  "WgpuMacOSSurface must override set_cursor (forwards to the embedded MacOSSurface host)");
#endif
#endif
    AURORA_TEST_CHECK_TRUE(true);
#else
    AURORA_TEST_SKIP(
        "no real window backend is enabled (default headless build), the set_cursor override contract is undecided");
#endif
}

AURORA_TEST_CASE(windows_family_native_handle_contract) {
    // Win32 家族（GDI 上屏与 D3D11 GPU 上屏）共用同一个 `Win32Host` 宿主，故「原生窗口
    // 句柄」访问器必须两路都覆写：`Surface::native_handle()` 的默认实现恒返回 nullptr，
    // 一旦漏覆写，`aurora::debug::surface_state()`（src/aurora/debug/debug_backend.cpp）的
    // `has_native_window` 就会对**真实窗口后端**误报 false（`D3D11Surface` 曾如此）。
    // 判定为类型级（同 set_cursor 契约用法），无须创建真实窗口。
    // 后端专属：默认无头构建下两个宏皆未定义 → 整例 SKIP；真机构建由 static_assert 守门。
#if defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_D3D11)
#ifdef AURORA_BACKEND_WIN32
    static_assert(!std::is_same_v<decltype(&Win32Surface::native_handle), void *(Surface::*)() const>,
                  "Win32Surface must override native_handle() (returns the host HWND)");
    static_assert(std::is_same_v<decltype(&Win32Surface::hwnd), void *(Win32Surface::*)() const>,
                  "Win32Surface::hwnd() must be const and return void*");
#endif
#ifdef AURORA_BACKEND_D3D11
    static_assert(!std::is_same_v<decltype(&D3D11Surface::native_handle), void *(Surface::*)() const>,
                  "D3D11Surface must override native_handle() (same host as Win32Surface)");
    static_assert(std::is_same_v<decltype(&D3D11Surface::hwnd), void *(D3D11Surface::*)() const>,
                  "D3D11Surface::hwnd() must be const and return void*");
#endif
    AURORA_TEST_CHECK_TRUE(true);
#else
    AURORA_TEST_SKIP(
        "neither Win32 nor D3D11 is enabled (default headless build), the Win32 family native_handle "
        "contract is undecided");
#endif
}

AURORA_TEST_CASE(windows_family_capture_window_contract) {
    // Win32 家族（GDI 上屏与 D3D11 GPU 上屏）共用同一个 `Win32Host` 宿主，须都覆写
    // `Surface::capture_window` 走共享 `detail::capture_window_by_hwnd` 的 PrintWindow 路径；
    // 漏覆写会回落基类默认（unsupported）错误，导致 Ctrl+Shift+S 窗口截图在 D3D11 后端失效。
    // 判定为类型级（同 native_handle 契约），无须创建真实窗口。
    // 后端专属：默认无头构建下两宏未定义 → 整例 SKIP；真机构建由 static_assert 守门。
#if defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_D3D11)
#ifdef AURORA_BACKEND_WIN32
    static_assert(
        !std::is_same_v<decltype(&Win32Surface::capture_window), Result<bool> (Surface::*)(const std::string &)>,
        "Win32Surface must override capture_window (via detail::capture_window_by_hwnd)");
#endif
#ifdef AURORA_BACKEND_D3D11
    static_assert(
        !std::is_same_v<decltype(&D3D11Surface::capture_window), Result<bool> (Surface::*)(const std::string &)>,
        "D3D11Surface must override capture_window (shares the Win32Host host with Win32Surface)");
#endif
    AURORA_TEST_CHECK_TRUE(true);
#else
    AURORA_TEST_SKIP(
        "neither Win32 nor D3D11 is enabled (default headless build), the Win32 family capture_window "
        "contract is undecided");
#endif
}

AURORA_TEST_CASE(backend_surface_close_contract) {
    // 各真实窗口后端须覆写 Surface::close()（程序化关闭），否则内置标题栏关闭钮 /
    // Window::close() 在该后端上静默 no-op。判定为类型级（同 set_cursor 契约），不建窗。
    // 后端专属：默认构建仅 Win32 等已编译后端由 static_assert 守门，其余按宏裁剪。
#if defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_D3D11) || defined(AURORA_BACKEND_GLFW) ||  \
    defined(AURORA_BACKEND_X11) || defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_MACOS) || \
    defined(AURORA_BACKEND_WASM) || defined(AURORA_BACKEND_TUI) || defined(AURORA_BACKEND_GPU_WGPU)
#ifdef AURORA_BACKEND_WIN32
    static_assert(!std::is_same_v<decltype(&Win32Surface::close), void (Surface::*)()>,
                  "Win32Surface must override close() (forwards to Win32Host::close)");
#endif
#ifdef AURORA_BACKEND_D3D11
    static_assert(!std::is_same_v<decltype(&D3D11Surface::close), void (Surface::*)()>,
                  "D3D11Surface must override close() (forwards to Win32Host::close)");
    static_assert(std::is_final_v<D3D11Surface>, "D3D11Surface must be final");
#endif
#ifdef AURORA_BACKEND_GLFW
    static_assert(!std::is_same_v<decltype(&GlfwSurface::close), void (Surface::*)()>,
                  "GlfwSurface must override close() (glfwSetWindowShouldClose)");
    static_assert(std::is_final_v<GlfwSurface>, "GlfwSurface must be final");
#endif
#ifdef AURORA_BACKEND_X11
    static_assert(!std::is_same_v<decltype(&X11Surface::close), void (Surface::*)()>,
                  "X11Surface must override close() (WM_DELETE_WINDOW ClientMessage)");
#endif
#ifdef AURORA_BACKEND_WAYLAND
    static_assert(!std::is_same_v<decltype(&WaylandSurface::close), void (Surface::*)()>,
                  "WaylandSurface must override close()");
#endif
#ifdef AURORA_BACKEND_MACOS
    static_assert(!std::is_same_v<decltype(&MacOSSurface::close), void (Surface::*)()>,
                  "MacOSSurface must override close()");
    static_assert(std::is_final_v<MacOSSurface>, "MacOSSurface must be final");
#endif
#if defined(AURORA_BACKEND_WASM) && defined(AURORA_PLATFORM_WASM)
    static_assert(!std::is_same_v<decltype(&WasmSurface::close), void (Surface::*)()>,
                  "WasmSurface must override close() (page-level close flag)");
#endif
#ifdef AURORA_BACKEND_TUI
    static_assert(!std::is_same_v<decltype(&TuiSurface::close), void (Surface::*)()>,
                  "TuiSurface must override close()");
#endif
#ifdef AURORA_BACKEND_GPU_WGPU
#ifdef AURORA_BACKEND_WIN32
    static_assert(!std::is_same_v<decltype(&WgpuWin32Surface::close), void (Surface::*)()>,
                  "WgpuWin32Surface must override close() (forwards to Win32Host)");
#endif
#ifdef AURORA_BACKEND_X11
    static_assert(!std::is_same_v<decltype(&WgpuX11Surface::close), void (Surface::*)()>,
                  "WgpuX11Surface must override close() (forwards to X11Surface)");
#endif
#ifdef AURORA_BACKEND_WAYLAND
    static_assert(!std::is_same_v<decltype(&WgpuWaylandSurface::close), void (Surface::*)()>,
                  "WgpuWaylandSurface must override close() (forwards to WaylandSurface)");
#endif
#ifdef AURORA_BACKEND_MACOS
    static_assert(!std::is_same_v<decltype(&WgpuMacOSSurface::close), void (Surface::*)()>,
                  "WgpuMacOSSurface must override close() (forwards to MacOSSurface)");
#endif
#endif
    AURORA_TEST_CHECK_TRUE(true);
#else
    AURORA_TEST_SKIP(
        "no real window backend is enabled (default headless build), the close() override contract is undecided");
#endif
}

}  // namespace aurora::test_cases::utest_native_surfaces
