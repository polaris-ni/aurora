#include "aurora/window/win32_surface.h"

#ifdef AURORA_BACKEND_WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
/// @brief Windows SDK 精简包含宏：阻断 Winsock/DDE 等旧子系统头文件，缩减 windows.h 包含面。
/// @param naming 非真实形参：门禁解析把本宏行尾行内豁免标记中的括号误当参数表；宏本身无参数。
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "aurora/core/accessibility.h"
#include "aurora/environment/media_query.h"
#include "aurora/window/swizzle.h"
#include "aurora/window/win32_capture.h"
#include "aurora/window/win32_cursor.h"

namespace aurora {

// 注意：begin_frame/present 仅做 GDI 上屏；窗口创建/消息泵/事件翻译/DPI/同步重渲染
// 全部由共享 Win32Host 宿主负责（与本类共用宿主，行为与原 Win32Surface 逐位等价）。

// GDI 上屏资源与实现：公共头零 <windows.h> / HDC / HBITMAP 依赖，全部收敛在此。
struct Win32Surface::Impl {
    HDC mem_dc = nullptr;  ///< 内存 DC（DIB 选入其中，BitBlt 源）。
    HBITMAP dib = nullptr;  ///< 常驻 BGRA DIB section。
    HGDIOBJ dib_old = nullptr;  ///< 选入前的旧位图（释放时换回）。
    std::uint32_t *dib_bits = nullptr;  ///< DIB 像素内存（BGRA，top-down，行跨 = 宽×4）。
    int dib_w = 0;  ///< DIB 当前宽（物理像素）。
    int dib_h = 0;  ///< DIB 当前高（物理像素）。

    /// @brief 释放常驻 DIB section 与内存 DC（析构/尺寸变化重建时）。
    auto release() -> void {
        if (mem_dc != nullptr) {
            if (dib_old != nullptr) {
                SelectObject(mem_dc, dib_old);
                dib_old = nullptr;
            }
            DeleteDC(mem_dc);
            mem_dc = nullptr;
        }
        if (dib != nullptr) {
            DeleteObject(dib);
            dib = nullptr;
        }
        dib_bits = nullptr;
        dib_w = 0;
        dib_h = 0;
    }

    /// @brief 确保常驻 BGRA DIB section 与帧缓冲同尺寸（不同则重建）；失败返回 false。
    [[nodiscard]] auto ensure(int w, int h) -> bool {
        if ((dib != nullptr) && dib_w == w && dib_h == h) {
            return true;
        }
        release();
        // BI_RGB 32bpp = GDI 原生 BGRA 序：BitBlt 到窗口 DC 无需逐像素格式转换（快路径）。
        // 若用 RGBA 掩码（BI_BITFIELDS）则 GDI 在 blit 时逐像素慢速转换，与旧
        // SetDIBitsToDevice 一样慢（bench ④ 变体 B 实测 87ms vs 变体 A 5ms）。
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;  // top-down，与 Painter 一致
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        mem_dc = CreateCompatibleDC(nullptr);
        dib = CreateDIBSection(mem_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if ((mem_dc == nullptr) || (dib == nullptr) || (bits == nullptr)) {
            release();
            return false;
        }
        dib_old = SelectObject(mem_dc, dib);
        dib_bits = static_cast<std::uint32_t *>(bits);
        dib_w = w;
        dib_h = h;
        return true;
    }
};

Win32Surface::Win32Surface(int w, int h, const std::string &title, const WindowStyleOptions &style,
                           WindowVisibility visibility)
    : impl_(std::make_unique<Impl>()), win_(std::make_unique<Win32Host>(w, h, title, style, visibility)) {}

Win32Surface::~Win32Surface() { impl_->release(); }

auto Win32Surface::begin_window_move() -> void {
    PostMessageW(static_cast<HWND>(win_->hwnd()), WM_NCLBUTTONDOWN, HTCAPTION, 0);
}

auto Win32Surface::begin_window_resize(WindowResizeEdge edge) -> void {
    // 序对应 WindowResizeEdge 枚举值序：None/Top/Bottom/Left/Right/TopLeft/TopRight/BottomLeft/BottomRight。
    static constexpr std::array<int, 9> HT = {HTNOWHERE, HTTOP,      HTBOTTOM,     HTLEFT,       HTRIGHT,
                                              HTTOPLEFT, HTTOPRIGHT, HTBOTTOMLEFT, HTBOTTOMRIGHT};
    const auto idx = static_cast<std::size_t>(edge);
    if (idx != 0 && idx < HT.size()) {
        PostMessageW(static_cast<HWND>(win_->hwnd()), WM_NCLBUTTONDOWN, static_cast<WPARAM>(HT.at(idx)), 0);
    }
}

auto Win32Surface::toggle_maximize() -> void {
    const bool zoomed = IsZoomed(static_cast<HWND>(win_->hwnd())) != FALSE;
    win_->set_window_mode(zoomed ? WindowMode::Normal : WindowMode::Maximized);
}

auto Win32Surface::set_cursor(CursorShape shape) -> void { detail::set_win32_cursor(shape); }

auto Win32Surface::begin_frame(int width, int height) -> Result<bool> {
    // 新帧从零绘制：上一帧残留的增量脏区对本帧无效（低阶调用方 begin+present 手动拼装时
    // 若沿用旧脏区会漏上屏全量重绘的像素），清空后本帧默认全量 blit；
    // present_root 路径每帧都会在 present 前重新 set_present_dirty，不受影响。
    present_dirty_.clear();
    const float scale = win_->scale_factor();  // 当前窗口所在显示器 DPI（支持跨屏移动）
    painter_.set_scale(scale);

    // 始终以窗口真实客户区（物理像素）为准来分配缓冲与设定逻辑尺寸：
    // WM_SIZE 之后调用方的 size 可能滞后一帧（见 Window::begin_frame 同步时机），
    // 直接查询真实客户区可保证缓冲与屏幕 1:1 吻合，避免最大化/还原后出现黑色区域。
    int phys_w = width > 0 ? static_cast<int>(std::lround(static_cast<float>(width) * scale)) : 0;
    int phys_h = height > 0 ? static_cast<int>(std::lround(static_cast<float>(height) * scale)) : 0;
    auto *const hwnd = static_cast<HWND>(win_->hwnd());
    if (hwnd != nullptr) {
        RECT cr{};
        if (GetClientRect(hwnd, &cr) != 0) {
            const int cw = cr.right - cr.left;
            const int ch = cr.bottom - cr.top;
            if (cw > 0) {
                phys_w = cw;
            }
            if (ch > 0) {
                phys_h = ch;
            }
        }
    }
    if (phys_w <= 0) {
        phys_w = 1;
    }
    if (phys_h <= 0) {
        phys_h = 1;
    }
    // 软件帧缓冲按物理分辨率分配：几何绘制把 dp 坐标 × scale，1:1 贴窗口避免发虚。
    if (phys_w != painter_.width() || phys_h != painter_.height()) {
        const int w = static_cast<int>(std::lround(static_cast<float>(phys_w) / scale));
        const int h = static_cast<int>(std::lround(static_cast<float>(phys_h) / scale));
        painter_.begin(w, h);
    }
    // 浅色背景：默认文字为黑色，需浅色底才可见（详见 glfw_surface.h 注释）。
    painter_.fill_rect(Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                            .size = Size{.width = static_cast<float>(painter_.width()),
                                         .height = static_cast<float>(painter_.height())}},
                       Color{245, 245, 247, 255});
    return Result<bool>{true};
}

auto Win32Surface::present() -> Result<bool> {
    auto *const hwnd = static_cast<HWND>(win_->hwnd());
    if ((hwnd != nullptr) && (painter_.data() != nullptr)) {
        const int w = painter_.width();
        const int h = painter_.height();
        // CSD 自绘标题栏带（幂等覆绘；未激活时零开销直返）：在应用内容之上、上屏之前
        // 绘进帧缓冲，与 X11 参考实现 present 内的 paint_decoration 同一时序——应用内容
        // 溢出安全区的像素（阴影/浮层）被装饰带覆盖，热区与像素不会分家。
        win_->paint_decoration(painter_);
        if (const HDC hdc = GetDC(hwnd); hdc != nullptr) {
            if (impl_->ensure(w, h)) {
                // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
                const auto *src = reinterpret_cast<const std::uint32_t *>(painter_.data());
                if (present_dirty_.empty()) {
                    // 全量：整幅 swizzle + 整窗 BitBlt（首帧/尺寸变化/布局帧/低阶调用方）。
                    // 旧 SetDIBitsToDevice(RGBA 掩码) 全量 87ms → swizzle+BitBlt ~9ms（最大化卡顿主因）。
                    swizzle_rgba_to_bgra(src, impl_->dib_bits,
                                         static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
                    BitBlt(hdc, 0, 0, w, h, impl_->mem_dc, 0, 0, SRCCOPY);
                } else {
                    // 增量：逐脏矩形仅 swizzle + BitBlt 变化区（拖选帧）。脏矩形向外取整，
                    // 覆盖裁剪绘制触及的全部像素（变化像素 ⊆ 同一组矩形构成的裁剪区）。
                    for (const Rect &r : present_dirty_) {
                        const int x0 = std::max(0, static_cast<int>(std::floor(r.origin.x)));
                        const int y0 = std::max(0, static_cast<int>(std::floor(r.origin.y)));
                        const int x1 = std::min(w, static_cast<int>(std::ceil(r.right())));
                        const int y1 = std::min(h, static_cast<int>(std::ceil(r.bottom())));
                        if (x0 >= x1 || y0 >= y1) {
                            continue;
                        }
                        for (int y = y0; y < y1; ++y) {
                            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                                                    static_cast<std::size_t>(x0);
                            // NOLINTNEXTLINE(*-pro-bounds-pointer-arithmetic)
                            swizzle_rgba_to_bgra(src + off, impl_->dib_bits + off, static_cast<std::size_t>(x1 - x0));
                        }
                        BitBlt(hdc, x0, y0, x1 - x0, y1 - y0, impl_->mem_dc, x0, y0, SRCCOPY);
                    }
                }
                ++presented_frames_;  // 只计真正上屏的帧（与其他后端 present() 内自增同口径）
            }
            ReleaseDC(hwnd, hdc);
        }
    }
    // 脏区一次性消费：下一帧未重新设置则回到全量 blit（行为安全兜底）。
    present_dirty_.clear();
    return Result<bool>{true};
}

auto win32_media_query(const Surface &s) -> MediaQuery {
    MediaQuery mq;
    const float scale = s.scale_factor();
    mq.scale_factor = scale;
    mq.size = s.size();  // 逻辑尺寸（设备无关像素）
    const int phys_w = GetSystemMetrics(SM_CXSCREEN);
    const int phys_h = GetSystemMetrics(SM_CYSCREEN);
    mq.screen_size = Size{
        .width = scale > 0.0F ? static_cast<float>(phys_w) / scale : static_cast<float>(phys_w),
        .height = scale > 0.0F ? static_cast<float>(phys_h) / scale : static_cast<float>(phys_h),
    };
    mq.orientation =
        (mq.screen_size.width >= mq.screen_size.height) ? ScreenOrientation::Landscape : ScreenOrientation::Portrait;
    mq.platform = PlatformKind::Windows;
    mq.device = DeviceKind::Desktop;
    mq.prefer_reduced_motion = current_accessibility_settings().reduce_motion;
    return mq;
}

auto Win32Surface::capture_window(const std::string &path) -> Result<bool> {
#ifdef AURORA_ENABLE_DEBUG
    return detail::capture_window_by_hwnd(static_cast<HWND>(native_handle()), path);
#else
    (void)path;
    return Result<bool>{
        make_error_raw(ErrorCode::GeneralNotSupported, "capture_window: disabled (AURORA_ENABLE_DEBUG not enabled)")};
#endif
}

}  // namespace aurora

#endif  // AURORA_BACKEND_WIN32
