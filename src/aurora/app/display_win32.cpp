#include <algorithm>
#include <cmath>

#include "aurora/app/display.h"
#include "aurora/core/platform.h"
#include "aurora/window/window.h"

#ifdef AURORA_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming): Windows SDK 宏，不可改名
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace aurora::app {

namespace {

// MDT_EFFECTIVE_DPI == 0：要「系统实际用于缩放的那个值」，不是原始角点值
// （MinGW 的 shellscalingapi.h 未必给该枚举，故按官方文档数值写死）。
constexpr int AURORA_MDT_EFFECTIVE_DPI = 0;
// GetDpiForMonitor 声明在此头里；老 SDK 缺该枚举时上面按数值写死，避免依赖枚举名。
using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
using GetDpiForSystemFn = UINT(WINAPI *)();

/// @brief 运行时解析 `shcore!GetDpiForMonitor`（Win8.1+）。
///
/// 必须 `LoadLibraryA` 而不是 `GetModuleHandleA`：进程启动时 `shcore.dll` 通常尚未加载，
/// 只查已加载模块会拿到空指针 ⇒ 建窗期退回系统 DPI，混合缩放的多屏机器上窗口按主屏比例
/// 建出来再被纠正（一帧尺寸抖动的来源）。解析结果进程内缓存，库句柄常驻（不卸载）。
/// @return 函数指针；系统版本不支持时为 nullptr。
[[nodiscard]] auto resolve_get_dpi_for_monitor() -> GetDpiForMonitorFn {
    static const GetDpiForMonitorFn GET_DPI_FOR_MONITOR_FN = []() -> GetDpiForMonitorFn {
        const HMODULE shcore = LoadLibraryA("shcore.dll");
        if (shcore == nullptr) {
            return nullptr;
        }
        // NOLINTBEGIN(*-pro-type-reinterpret-cast, *-casting-through-void)
        return reinterpret_cast<GetDpiForMonitorFn>(
            reinterpret_cast<void *>(GetProcAddress(shcore, "GetDpiForMonitor")));
        // NOLINTEND(*-pro-type-reinterpret-cast, *-casting-through-void)
    }();
    return GET_DPI_FOR_MONITOR_FN;
}

/// @brief 运行时解析 `user32!GetDpiForSystem`（Win10 1607+）。
/// @return 函数指针；系统版本不支持时为 nullptr。
[[nodiscard]] auto resolve_get_dpi_for_system() -> GetDpiForSystemFn {
    static const GetDpiForSystemFn GET_DPI_FOR_SYSTEM_FN = []() -> GetDpiForSystemFn {
        const HMODULE user32 = GetModuleHandleA("user32.dll");
        if (user32 == nullptr) {
            return nullptr;
        }
        // NOLINTBEGIN(*-pro-type-reinterpret-cast, *-casting-through-void)
        return reinterpret_cast<GetDpiForSystemFn>(reinterpret_cast<void *>(GetProcAddress(user32, "GetDpiForSystem")));
        // NOLINTEND(*-pro-type-reinterpret-cast, *-casting-through-void)
    }();
    return GET_DPI_FOR_SYSTEM_FN;
}

/// @brief 取指定显示器的有效 DPI（96 = 100%，144 = 150%）。
///
/// 降级链：`GetDpiForMonitor(MDT_EFFECTIVE_DPI)`（按屏，多屏混合缩放的正确来源）→
/// `GetDpiForSystem`（系统级）→ `GetDeviceCaps(LOGPIXELSX)`（老系统）。
/// 每一级都要求「取到 > 0 才算成功」：句柄缺失时 `GetDpiForMonitor` 返回失败码、
/// `GetDpiForSystem` 在非 DPI 感知进程里返回 96，取到 0 一律继续往下一级。
/// @param hmon 目标显示器；nullptr 表示只走系统级及以下。
/// @return DPI；各级均不可得时返回 96。
[[nodiscard]] auto monitor_dpi(HMONITOR hmon) -> int {
    if (const auto get_dpi = resolve_get_dpi_for_monitor(); (get_dpi != nullptr) && (hmon != nullptr)) {
        UINT dpi_x = 0;
        UINT dpi_y = 0;
        if (get_dpi(hmon, AURORA_MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y) == S_OK) {
            if (dpi_y > 0) {
                return static_cast<int>(dpi_y);
            }
            if (dpi_x > 0) {
                return static_cast<int>(dpi_x);
            }
        }
    }
    if (const auto get_system = resolve_get_dpi_for_system(); get_system != nullptr) {
        const UINT dpi = get_system();
        if (dpi > 0) {
            return static_cast<int>(dpi);
        }
    }
    // 老系统兜底：进程已 DPI 感知（见 list_displays 的前置调用），此处读到的是真实 DPI。
    const HDC dc = GetDC(nullptr);
    if (dc != nullptr) {
        const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
        if (dpi > 0) {
            return dpi;
        }
    }
    return 96;
}

auto to_display(HMONITOR hmon) -> Display {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(MONITORINFOEXW);
    GetMonitorInfoW(hmon, &mi);

    Display d;
    // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
    d.id = static_cast<int>(reinterpret_cast<std::intptr_t>(hmon));  // HMONITOR 句柄作稳定 id
    // 名称（UTF-16 → UTF-8）。
    {
        const int n = WideCharToMultiByte(CP_UTF8, 0, mi.szDevice, -1, nullptr, 0, nullptr, nullptr);
        if (n > 0) {
            std::string s(static_cast<std::size_t>(n) - 1U, '\0');
            WideCharToMultiByte(CP_UTF8, 0, mi.szDevice, -1, s.data(), n, nullptr, nullptr);
            d.name = std::move(s);
        }
    }
    const RECT &r = mi.rcMonitor;
    d.bounds = Rect{
        .origin = Point{.x = static_cast<float>(r.left), .y = static_cast<float>(r.top)},
        .size = Size{.width = static_cast<float>(r.right - r.left), .height = static_cast<float>(r.bottom - r.top)}};
    const RECT &w = mi.rcWork;
    d.work_area = Rect{
        .origin = Point{.x = static_cast<float>(w.left), .y = static_cast<float>(w.top)},
        .size = Size{.width = static_cast<float>(w.right - w.left), .height = static_cast<float>(w.bottom - w.top)}};
    // 按显示器取有效 DPI：`GetDeviceCaps(hdcMonitor)` 在 Per-Monitor V2 进程里由 user32 虚拟化，
    // 混合缩放的多屏机器上会给所有屏同一个值（旧实现即踩这一条）。
    const int dpi = monitor_dpi(hmon);
    d.scale_factor = static_cast<float>(dpi) / 96.0F;
    d.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    return d;
}

/// @brief 查询前确保进程已启用 DPI 感知。
///
/// 未感知进程的 `GetDpiForMonitor` / `GetMonitorInfoW` 都被系统按「96 DPI + 逻辑坐标」虚拟化，
/// 于是「窗口创建前查一次真实 DPI」永远拿到 1.0——这正是应用侧在 `primary_display()` 上看到
/// 的假读数。本函数幂等（框架级进程一次性守卫），因此提前到首个查询点调用是安全的。
auto ensure_dpi_aware() -> void { aurora::enable_dpi_awareness(); }

}  // namespace

auto list_displays() -> std::vector<Display> {
    // 先开 DPI 感知：否则枚举结果与 DPI 读数都被虚拟化（见 `ensure_dpi_aware`）。
    ensure_dpi_aware();
    std::vector<Display> out;
    // EnumDisplayMonitors 回调只按句柄构造；DPI 走 `GetDpiForMonitor`（不信 hdcMonitor 的
    // `GetDeviceCaps`，PMv2 下它被虚拟化）。
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR h_mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            // NOLINTNEXTLINE(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
            auto *displays = reinterpret_cast<std::vector<Display> *>(lp);
            displays->push_back(to_display(h_mon));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));  // NOLINT(*-pro-type-reinterpret-cast)
    if (out.empty()) {
        out.push_back(primary_display());
    }
    return out;
}

auto primary_display() -> Display {
    // 查询前开 DPI 感知（幂等）：否则这里恒取到 1.0，应用无法在建窗前算逻辑尺寸。
    ensure_dpi_aware();
    const HMONITOR hmon = MonitorFromPoint(POINT{.x = 0, .y = 0}, MONITOR_DEFAULTTOPRIMARY);
    if (hmon != nullptr) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(MONITORINFO);
        if (GetMonitorInfoW(hmon, &mi) != 0) {
            return to_display(hmon);
        }
    }
    // 无显示器/枚举失败：合成默认屏（1920x1080, scale 1），保持「至少一项」的契约。
    Display d;
    d.id = -1;
    d.name = "default";
    d.bounds = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1080.0F}};
    d.work_area = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1080.0F}};
    d.scale_factor = 1.0F;
    d.is_primary = true;
    return d;
}

auto move_window_to_display(Window &win, int display_id) -> void {
    const std::vector<Display> ds = list_displays();
    const Display *target = nullptr;
    for (const auto &d : ds) {
        if (d.id == display_id) {
            target = &d;
            break;
        }
    }
    Display fallback;
    if (target == nullptr) {
        fallback = primary_display();
        target = &fallback;
    }
    auto *const hwnd = static_cast<HWND>(win.surface().native_handle());
    if (hwnd == nullptr) {
        return;  // 无头/未知后端：no-op
    }
    // 以目标显示器中心（物理像素）定位其 HMONITOR。
    const float cx = target->bounds.origin.x + (target->bounds.size.width * 0.5F);
    const float cy = target->bounds.origin.y + (target->bounds.size.height * 0.5F);
    const POINT phys{.x = static_cast<LONG>(std::lround(cx)), .y = static_cast<LONG>(std::lround(cy))};
    const HMONITOR hmon = MonitorFromPoint(phys, MONITOR_DEFAULTTONEAREST);
    if (hmon == nullptr) {
        return;
    }
    MONITORINFO mi{};
    mi.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfo(hmon, &mi)) {
        return;
    }
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    const int w = wr.right - wr.left;
    const int h = wr.bottom - wr.top;
    const RECT &wa = mi.rcWork;  // 目标显示器工作区（物理像素）
    const int nx = wa.left + static_cast<int>(std::max(0L, (wa.right - wa.left - w) / 2L));
    const int ny = wa.top + static_cast<int>(std::max(0L, (wa.bottom - wa.top - h) / 2L));
    SetWindowPos(hwnd, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

auto display_containing(Point p) -> Display {
    for (const auto &d : list_displays()) {
        const Rect &b = d.bounds;
        if (p.x >= b.origin.x && p.x < b.right() && p.y >= b.origin.y && p.y < b.bottom()) {
            return d;
        }
    }
    return primary_display();
}

}  // namespace aurora::app

#elif !(defined(AURORA_PLATFORM_MACOS) && defined(AURORA_BACKEND_MACOS))

// macOS 带窗口后端的构建由 `display_macos.cpp`（NSScreen）提供同一组符号；
// 该组合下本文件的通用回退不参与编译，避免重复定义。

namespace aurora::app {

auto list_displays() -> std::vector<Display> { return {primary_display()}; }

auto primary_display() -> Display {
    Display d;
    d.id = -1;
    d.name = "default";
    d.bounds = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1080.0F}};
    d.work_area = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 1920.0F, .height = 1080.0F}};
    d.scale_factor = 1.0F;
    d.is_primary = true;
    return d;
}

auto move_window_to_display(Window & /*win*/, int /*display_id*/) -> void {}

auto display_containing(Point /*p*/) -> Display { return primary_display(); }

}  // namespace aurora::app

#endif
