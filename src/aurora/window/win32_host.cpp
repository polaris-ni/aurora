#include "aurora/window/win32_host.h"

#include "aurora/window/detail/clipboard_win32_translate.h"
#include "aurora/window/detail/csd_decoration.h"  // 跨后端共享 CSD 策略/交互/绘制装配层
#include "aurora/window/detail/menu_bar_translate.h"  // 折算层（进程级渲染通路单槽）
#include "aurora/window/detail/win32_clipboard.h"  // 剪贴板惰性提供 / 监听的 owner 窗口承载
#include "aurora/window/detail/win32_dpi.h"
#include "aurora/window/detail/win32_drag.h"
#include "aurora/window/detail/win32_dwm.h"  // DWM composition 探测 / 帧扩展
#include "aurora/window/detail/win32_ime.h"
#include "aurora/window/detail/win32_keymap.h"
#include "aurora/window/detail/win32_menu_bar.h"  // Win32 原生菜单栏桥（宿主唯一持有）
#include "aurora/window/detail/win32_modifiers.h"
#include "aurora/window/detail/win32_recent_documents.h"  // OS 最近文档投影桥（宿主引用守卫）

// Windows SDK 的 rpcndr.h 会把 small 定义为 char，经上面 detail 头引入的 windows.h 带进来；
// 下面 ua.h 链上的主题头有同名成员字段，会被该宏改写。此处撤掉这个 SDK 遗留宏。
#ifdef small
#undef small
#endif

#include "aurora/window/detail/win32_ua.h"

#ifdef AURORA_BACKEND_WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif

// clang-format off
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
// clang-format on

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/app/mime_types.h"
#include "aurora/app/uri_list.h"
#include "aurora/core/image.h"
#include "aurora/core/log.h"
#include "aurora/core/utf8.h"
#include "aurora/event/event.h"
#include "aurora/render/painter.h"
#include "aurora/window/platform.h"
#include "aurora/window/title_bar_geometry.h"
#include "aurora/window/window.h"
#include "aurora/window/window_state.h"

namespace aurora {

// ---- 自由函数：修饰键 / 键码映射 / UTF-8 转换（不依赖实例，纯函数）----
// 派发期的修饰态一律读 `Impl::mods`（随消息流推进的跟踪器），**不再**逐事件异步采样——
// 那会让命中与否取决于「消息被泵到之前修饰键是否仍按着」，见 `detail/win32_modifiers.h`。
// 这里只剩一处合法的异步读数：窗口**获得激活**时取一次物理态基线，用于播种跟踪器
// （覆盖「用户 Alt+Tab 切进来、Alt 在激活之前就已按下」这种跟踪器无从得知的前置态）。
[[nodiscard]] static auto is_async_key_down(int vk) -> bool {
    // GetAsyncKeyState 返回有符号 SHORT；对最高位做位与时应先转无符号，
    // 避免 signed-bitwise 静态检查告警。
    return (static_cast<std::uint16_t>(GetAsyncKeyState(vk)) & 0x8000U) != 0U;
}

[[nodiscard]] static auto async_modifiers() -> ModifierKey {
    auto m = ModifierKey::None;
    if (is_async_key_down(VK_SHIFT)) {
        m = m | ModifierKey::Shift;
    }
    if (is_async_key_down(VK_CONTROL)) {
        m = m | ModifierKey::Control;
    }
    if (is_async_key_down(VK_MENU)) {
        m = m | ModifierKey::Alt;
    }
    if (is_async_key_down(VK_LWIN) || is_async_key_down(VK_RWIN)) {
        m = m | ModifierKey::Meta;
    }
    // NumLock 是切换键、不是瞬时按住态，故读它的**锁定指示**（toggle 位，bit 0）而不是
    // 「是否按住」。它是键盘上唯一的 NumLock 键，不存在左右之分，故无需归并。
    // 读不到（低版本 Windows 的兼容路径）时按「关」处理——不静默假报「开」。
    if ((static_cast<std::uint8_t>(GetKeyState(VK_NUMLOCK)) & 0x01U) != 0U) {
        m = m | ModifierKey::NumLock;
    }
    return m;
}

[[nodiscard]] static auto utf8_to_acp(const std::string &utf8) -> std::string {
    if (utf8.empty()) {
        return std::string{};
    }
    const int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wn <= 0) {
        return utf8;
    }
    std::wstring w(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), w.data(), wn);
    const int an = WideCharToMultiByte(CP_ACP, 0, w.c_str(), wn, nullptr, 0, nullptr, nullptr);
    if (an <= 0) {
        return utf8;
    }
    std::string a(static_cast<size_t>(an), '\0');
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), wn, a.data(), an, nullptr, nullptr);
    return a;
}

/// @brief 请求的物理客户区尺寸 → 窗口矩形尺寸（物理 px）。
///
/// 自绘装饰档（`WM_NCCALCSIZE` 吞框：客户区 == 窗口矩形，且 `DWMWA_EXTENDED_FRAME_BOUNDS`
/// 实测 == 窗口矩形，整窗可见）**不做**非客户区补偿：若按 `WS_THICKFRAME` 外扩，吞框后
/// 客户区反而比请求多出不可见边框带宽（实测 150% DPI 下每边 10px），上层布局视口与真实
/// 客户区错位——帧缓冲按真实客户区铺底色、内容按请求 dp 裁剪，底部/右侧留出一条纯背景
/// 带（拉伸窗口触发 `WM_SIZE` 重新布局后才消失）。
/// 系统装饰档保留 `AdjustWindowRectEx` 补偿：非客户区真占空间，须外扩才能保住客户区。
/// @param physical 请求的逻辑客户区尺寸换算成的物理像素（调用方先过 `to_physical`）。
/// @param win_style 窗口样式（建窗期用构造值，运行期读实值）。
/// @param ex_style 扩展样式。
/// @param has_menu 是否带菜单（`AdjustWindowRectEx` 的菜单形参）。
/// @param csd_frame 自绘装饰档标志（`csd_title || csd_border`）。
/// @return 窗口矩形尺寸（物理像素；建窗期即 `CreateWindowExA` 的宽高，运行期即
///         `SetWindowPos` 的宽高）。
[[nodiscard]] static auto win_rect_size_for_client(const Size &physical, DWORD win_style, DWORD ex_style, BOOL has_menu,
                                                   bool csd_frame) -> Size {
    if (csd_frame) {
        return physical;  // 吞框档：窗口矩形即客户区，零补偿
    }
    RECT rect{.left = 0,
              .top = 0,
              .right = static_cast<int>(std::lround(physical.width)),
              .bottom = static_cast<int>(std::lround(physical.height))};
    AdjustWindowRectEx(&rect, win_style, has_menu, ex_style);
    return Size{.width = static_cast<float>(rect.right - rect.left),
                .height = static_cast<float>(rect.bottom - rect.top)};
}

// ---- 几何态/可见性态分类（创建分族与尺寸分族共用）----
[[nodiscard]] static auto classify_size_mode(WPARAM wp) -> WindowMode {
    switch (wp) {
        case SIZE_MINIMIZED:
            return WindowMode::Minimized;
        case SIZE_MAXIMIZED:
            return WindowMode::Maximized;
        case SIZE_RESTORED:  // NOLINT(*-branch-clone)
            return WindowMode::Normal;
        default:
            return WindowMode::Normal;  // SIZE_MAXHIDE / SIZE_MAXSHOW：不改变几何态
    }
}

// ---- CSD 热区 → Win32 命中码映射（共享层 zone 分类的唯一消费点）----
[[nodiscard]] static auto resize_zone_to_hit_test(csd::CsdResizeZone zone) -> LRESULT {
    switch (zone) {
        case csd::CsdResizeZone::Left:
            return HTLEFT;
        case csd::CsdResizeZone::Right:
            return HTRIGHT;
        case csd::CsdResizeZone::Top:
            return HTTOP;
        case csd::CsdResizeZone::Bottom:
            return HTBOTTOM;
        case csd::CsdResizeZone::TopLeft:
            return HTTOPLEFT;
        case csd::CsdResizeZone::TopRight:
            return HTTOPRIGHT;
        case csd::CsdResizeZone::BottomLeft:
            return HTBOTTOMLEFT;
        case csd::CsdResizeZone::BottomRight:
            return HTBOTTOMRIGHT;
        case csd::CsdResizeZone::None:
            break;
    }
    return HTCLIENT;
}

// pimpl：全部 Win32/GDI 状态与消息处理都在这里；公共头仅持有 unique_ptr<Impl>。
struct Win32Host::Impl {  // NOLINT(clang-analyzer-optin.performance.Padding)
    HWND hwnd = nullptr;
    HINSTANCE hinst = nullptr;
    Size size{.width = 0.0F, .height = 0.0F};
    /// device pixel ratio（dp ↔ 物理像素）。**本成员是宿主内 dp↔物理换算的唯一真值源**：
    /// 句柄就绪后由 `refresh_scale()` 按 `GetDpiForWindow(hwnd)` 求得（`WM_DPICHANGED` 与跨屏
    /// 迁移时更新），其余一律读它——不得再调任何「现调 DPI」的函数，否则逻辑尺寸与上报给
    /// 消费方的 `scale` 会各走一条路径而发散（历史缺口见 `specification/08-tooling.md` §8.2）。
    float scale = 1.0F;
    WindowStyleOptions style{};  ///< 高级样式（置顶/无边框/尺寸限制）。
    bool should_close = false;
    /// @brief 窗口已被 `WM_DESTROY` 销毁：此后拒绝清位（见 `Win32Host::cancel_close`）。
    bool window_gone = false;
    EventHandler handler;
    int present_count = 0;  ///< 已触发同步重渲染次数（WM_SIZE/WM_PAINT 计数）。
    bool minimized = false;  ///< 是否最小化（WM_SIZE SIZE_MINIMIZED）。
    bool tracking_leave = false;  ///< 是否已登记 WM_MOUSELEAVE 通知（TrackMouseEvent 一次性，hover 清除用）。
    bool active = true;  ///< 是否前台激活（WM_ACTIVATE 非 WA_INACTIVE）。初值 true：创建即激活。
    bool maximized = false;  ///< 是否最大化（WM_SIZE SIZE_MAXIMIZED）。
    bool fullscreen = false;  ///< 是否处于 borderless 全屏（覆盖所在显示器整屏，含任务栏带）。
    DWORD saved_style = 0;  ///< 进入全屏前的窗口样式（退出时还原）。
    RECT saved_rect{};  ///< 进入全屏前的窗口矩形（退出时还原几何）。
    WindowMode mode = WindowMode::Normal;  ///< 当前几何态（状态变化时上报）。
    WindowState state = WindowState::Visible;  ///< 当前可见性状态（变化时上报）。
    WindowStateHandler window_state_handler;
    WindowModeHandler window_mode_handler;
    PresentRequest present_request;
    std::function<void(float)> scale_handler;  ///< DPI 缩放变化上报（`WM_DPICHANGED` 后触发）。
    Surface::OsColorSchemeHandler os_scheme_handler;  ///< OS 明暗偏好变化上报（`WM_SETTINGCHANGE` 探测到切换后触发）。
    ColorScheme os_scheme_cache = ColorScheme::Unspecified;  ///< 上次推送的 OS 档位（去重：相同档位不重复上报）。
    /// 上次写进进程级单例的 OS 无障碍偏好（去重：相同档位不重复写；见 `handle_setting_change`）。
    AccessibilitySettings os_accessibility_cache{};
    /// @brief 无障碍桥（由窗口宿主持有，GDI / D3D11 两个 Surface 共用同一实例）。
    std::unique_ptr<detail::Win32UiaBridge> a11y;
    /// @brief 宿主接管 `WM_GETOBJECT` 的钩子（默认空 → 走内置桥）。
    std::function<std::optional<std::intptr_t>(std::uintptr_t, std::intptr_t)> a11y_hook;
    /// @brief 最近一次注入的语义树根（非拥有；桥尚未构造时先由宿主记下）。
    Widget *a11y_root = nullptr;

    /// @brief IMM32 组合输入桥（与窗口同生命周期；无输入法激活时零消息、零成本）。
    std::unique_ptr<detail::Win32ImeBridge> ime;
    /// @brief OLE 拖入桥（与窗口同生命周期；由本 Impl **唯一持有**，Win32 / D3D11 / WgpuWin32
    /// 三个 Surface 转发同一实例，避免多份 HWND → 窗口映射分裂）。
    ///
    /// 注册失败时对象仍在（`installed() == false`），供真机探针与自检观测器区分「未注册」与
    /// 「未构造」两种失败。
    std::unique_ptr<detail::Win32DragBridge> drag;
    /// @brief OS 最近文档投影桥的**宿主引用守卫**（Win32 / D3D11 / WgpuWin32 各持一份，进程级
    /// 引用计数归零才注销通路——先关的窗口不会把仍在世的窗口的通路一起拆掉）。
    ///
    /// 与拖放桥的差别：`SHAddToRecentDocs` 与 HWND 无关，故本守卫的意义是**生命周期接线**
    /// （窗口在 ⇒ 通路在），不是「投影必须有窗口」；无宿主进程由 `RecentDocuments::project_to_os()`
    /// 自举同一条通路（见 `win32_recent_documents.h`）。
    std::unique_ptr<detail::Win32RecentDocumentsBridge> recent_docs;
    /// @brief 原生菜单栏桥（与窗口同生命周期；由本 Impl **唯一持有**，Win32 / D3D11 / WgpuWin32
    /// 三个 Surface 转发同一实例，避免多份 HWND → 窗口映射分裂；窗口销毁期先拆桥再放窗口）。
    ///
    /// 进程级渲染通路单槽由本桥在构造期登记（覆盖式）、析构期注销——与原生菜单栏「同一进程只认
    /// 一份」的语义一致（见 `native_menu_bar.h`）。多窗口场景下第一个存活窗口持有该单槽。
    std::unique_ptr<detail::Win32MenuBarBridge> menu_bar;

    /// @brief 剪贴板桥的**宿主引用守卫**（同款引用计数：进程级桥状态只有一份，先关的窗口不拆
    /// 仍在世的窗口的能力）。
    ///
    /// 与最近文档桥的差别恰好相反：剪贴板的惰性提供（`WM_RENDERFORMAT`）、所有权丢失与变更监听
    /// **都以 owner 窗口为投递目标**，故本守卫的意义是「窗口在 ⇒ owner 在」——窗口销毁即触发一次
    /// 所有权丢失并让三件如实不可用，不是「能力常在」。
    std::unique_ptr<detail::Win32ClipboardBridge> clipboard;
    /// @brief 修饰键跟踪器：随 `WM_KEY*` / `WM_SYSKEY*` 推进，失焦清空、重新激活播种。
    detail::ModifierKeyTracker mods;
    /// @brief 焦点控件的候选窗定位盒查询（由 `WindowHost` 注入；空 = 无定位，走系统默认）。
    std::function<Rect()> composition_caret_provider;

    // ---- 自绘装饰（CSD）：`WindowStyleOptions::decoration` 五档策略的 Win32 语义 ----
    //
    // Win32 几何模型与 Wayland 的根本差异：吞掉非客户区后**客户区 = 整窗**（无外延
    // margin 带），故绘制态 margin_dp 恒 0（投影由 DWM 在窗外缘合成，不进帧缓冲），
    // 缩放热区是**内容区内缘带**（口径同 X11 参考实现：`classify_resize_zone` 缩进
    // margin 后的外延环判定式），带宽 = `frame_margin_dp(frame, dwm_capable)`。
    std::string title;  ///< 窗口标题（UTF-8；自绘标题栏文字源，随 set_title 更新）。
    bool csd_title = false;  ///< 自绘标题栏（CsdMode::title；ClientSide）。
    bool csd_border = false;  ///< 内缘八向缩放热区（title/border 任一开启即激活）。
    bool csd_mod_move = false;  ///< 无标题栏时的兜底：Alt/Meta 拖拽任意处移动（Borderless/Frameless）。
    TitleBarStyle tb_style{};  ///< 自绘标题栏样式（栏高/配色/按钮语言/显隐开关）。
    WindowFrameStyle frame_style{};  ///< 自绘窗框样式（投影基色/模糊；厚度即热区带宽）。
    std::shared_ptr<Image> tb_icon;  ///< 标题栏图标（nullptr = 留白，几何位保留）。
    csd::DecorationInteraction csd_ui{};  ///< 交互状态（悬停/按压/全屏揭示）。
    bool dwm_capable = false;  ///< DWM composition 可用（投影/圆角能力，构造期探测一次）。
    int resize_margin_dp = 0;  ///< 缩放热区带宽（逻辑 dp；= `frame_margin_dp` 折算值，降级归零）。
    /// @brief 装饰录制专用 Painter（GPU 路径）：不复用任何帧缓冲 Painter——app 帧录制期间
    /// 其录制栈非空，嵌套会污染帧 DL（口径同 `WaylandSurface::Impl::deco_recorder`）。
    Painter deco_recorder;

    inline static bool class_registered = false;
    inline static HBRUSH bg_brush = nullptr;  ///< 浅色背景擦除刷（消除最大化黑屏），注册时创建一次。
    static constexpr auto AURORA_CLASS_NAME = "AuroraWin32Surface";

    Impl(int w, int h, const std::string &title, const WindowStyleOptions &style,
         WindowVisibility visibility = WindowVisibility::Normal);
    ~Impl();
    Impl(const Impl &) = delete;
    auto operator=(const Impl &) -> Impl & = delete;
    Impl(Impl &&) = delete;
    auto operator=(Impl &&) -> Impl & = delete;

    // 事件翻译（输入分族内部调用）
    auto on_mouse(MouseAction action, MouseButton button, int x, int y) const -> void;
    auto on_wheel(int delta, int x, int y) const -> void;
    /// @brief 翻译一条键盘消息并派发；`WM_SYSKEY*` 依此判定是否回落 `DefWindowProcA`。
    /// @return 该 `KeyEvent` 是否被消费（`is_handled`）；无 handler 时恒 false（不消费）。
    [[nodiscard]] auto on_key(KeyAction action, int vk, LPARAM lp) const -> bool;
    auto on_char(std::uint32_t ch) const -> void;

    /// @brief 由最小化/激活标志重算可见性状态，仅实际改变时上报（避免重复通知）。
    auto update_window_state() -> void;

    // ---- 消息分族处理函数（wnd_proc 按消息族分发到此处）----
    static auto handle_create() -> LRESULT;
    auto handle_mouse(HWND hwnd_in, UINT msg, LPARAM lp) -> LRESULT;
    auto handle_wheel(HWND hwnd_in, WPARAM wp, LPARAM lp) const -> LRESULT;
    [[nodiscard]] auto handle_key(UINT msg, WPARAM wp, LPARAM lp) -> LRESULT;
    [[nodiscard]] auto handle_syskey(UINT msg, WPARAM wp, LPARAM lp) -> LRESULT;
    [[nodiscard]] auto handle_char(WPARAM wp) const -> LRESULT;
    auto handle_size(HWND hwnd_in, WPARAM wp, LPARAM lp) -> LRESULT;
    auto handle_paint(HWND hwnd_in) -> LRESULT;
    auto handle_activate(WPARAM wp) -> LRESULT;
    /// @brief DPI 变化：先按系统给出的新矩形就位，再按 wParam 的新 DPI 更新缩放并上报。
    /// 非 static：`WM_DPICHANGED` 需要回写本窗口的 `scale` 并通知其 handler。
    auto handle_dpi_changed(HWND hwnd_in, WPARAM wp, LPARAM lp) -> LRESULT;
    /// @brief 上报当前 DPI 缩放（由 `handle_dpi_changed` 调用）。
    auto notify_scale_changed() const -> void;
    /// @brief `WM_SETTINGCHANGE`：系统外观（深浅色）变更时重读注册表并上报新 OS 档位。
    /// 非 static：需读本宿主的 `os_scheme_cache` 去重、触发 `os_scheme_handler`。
    auto handle_setting_change(WPARAM wp, LPARAM lp) -> LRESULT;
    [[nodiscard]] auto handle_getminmaxinfo(LPARAM lp) const -> LRESULT;
    auto handle_close() -> LRESULT;
    auto handle_destroy() -> LRESULT;
    /// @brief `WM_GETOBJECT`：仅应答 UIA 根请求（`UiaRootObjectId`），其余交 `DefWindowProc`
    ///        （MSAA / 系统代理兜底，非目标）。返回 nullopt = 未处理。
    [[nodiscard]] auto handle_get_object(WPARAM wp, LPARAM lp) -> std::optional<LRESULT>;
    /// @brief `WM_IME_*` 分族：交 IMM32 桥翻译组合；桥不认领（含 `WM_KILLFOCUS` 的取消侧路径）
    ///        时回落 `DefWindowProc`。
    [[nodiscard]] auto handle_ime(UINT msg, WPARAM wp, LPARAM lp) const -> LRESULT;

    // ---- 自绘装饰（CSD）消息分族与状态装配 ----
    /// @brief `WM_NCCALCSIZE`：吞掉非客户区使客户区 = 整窗（最大化时拉回可见工作区）。
    /// 仅自绘装饰档（ClientSide/Borderless）走本路径；Auto/ServerSide/Frameless 交系统默认。
    auto handle_nccalcsize(HWND hwnd_in, WPARAM wp, LPARAM lp) const -> LRESULT;
    /// @brief `WM_NCHITTEST`：标题栏按钮 → HTCLIENT、标题带空白 → HTCAPTION（系统白给
    /// 拖拽/双击最大化/Aero Snap）、内缘八向 → HTLEFT/...（判定复用共享层分类器）。
    auto handle_nchittest(HWND hwnd_in, LPARAM lp) const -> LRESULT;
    /// @brief CSD 标题栏指针拦截（客户区坐标）：按压置态、释放结算动作、悬停跟踪。
    /// @return 事件被装饰层消费时 true（调用方不得再转发应用）。
    [[nodiscard]] auto csd_handle_pointer(UINT msg, int x, int y) -> bool;
    /// @brief 装饰态变化（悬停/按压/揭示）后请求同步重渲染：经 present_request 走
    /// Window 的整帧重上屏（软件路径全量 blit，GPU 路径整帧重录），装饰带立即跟手。
    auto csd_band_repaint() const -> void;
    /// @brief 装配本帧装饰绘制状态（软件光栅与 GPU 录制两条路径共用的唯一装配点）。
    [[nodiscard]] auto decoration_state() const -> csd::TitleBarPaintState;
    /// @brief 重算缩放热区带宽（`frame_margin_dp` 三路归零：样式关闭/负值/DWM 不可用）。
    auto refresh_resize_margin() -> void;
    /// @brief CSD 标题栏按钮释放结算的平台动作（关窗/最大化切换/最小化）。
    auto csd_trigger_button(int button) const -> void;

    auto register_class() const -> void;
    /// @brief 重算 `scale`（宿主内**唯一**读 DPI 处），并返回本次读到的缩放因子。
    /// @param desired 建窗期的期望落位矩形（主显示器工作区）；句柄已就绪时传 nullptr 走按窗口那一级。
    /// @return 本次求得的缩放因子（供建窗期与建窗后的纠正逻辑比较）。
    auto refresh_scale(const RECT *desired = nullptr) -> float;
    /// @brief 物理像素 → 逻辑 dp。宿主内唯一的「除 scale」入口。
    [[nodiscard]] auto to_logical(int px, int py) const -> Point;
    /// @brief 逻辑 dp → 物理像素。宿主内唯一的「乘 scale」入口。
    [[nodiscard]] auto to_physical(Size dp) const -> Size;

    // 窗口过程：仅在最早时机（WM_NCCREATE/WM_CREATE）把 Impl* 存入 GWLP_USERDATA，
    // 随后按消息族分发到对应 handle_* 处理函数（创建/输入/尺寸/绘制/关闭 等）。
    static auto WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT;
};

// ---- Impl 构造：窗口创建 + DPI 适配 + 类注册 + 显示 ----
Win32Host::Impl::Impl(int w, int h, const std::string &title, const WindowStyleOptions &style,
                      WindowVisibility visibility)
    : style(style), os_scheme_cache(detail::win32_os_color_scheme()), title(title) {
    // OS 无障碍偏好基线（去重基准）：本窗口建立前的单例播种由 `window_factory` 的
    // `make_window` 统一做（进程内一次，见该处注释）；这里只把同一份读数记成基线，供
    // `WM_SETTINGCHANGE` 判「相对基线变了没」。构造期读而不每帧读：三条读取各是一次系统调用 /
    // 开键查询，帧路径不该付这笔钱。
    os_accessibility_cache = detail::win32_os_accessibility_settings();

    // OS 明暗偏好基线（见上方注释）：构造期读一次注册表，之后 WM_SETTINGCHANGE 只上报
    // 「相对本基线的变化」——否则首条消息会把 attach_surface 已推入的档位当新变化重复上报。
    // DPI 感知必须早于**任何**窗口创建：`create_window` 路径已由 `make_window` 前移启用；
    // 直接构造 `Win32Host` 的消费者（不经工厂）由这处兜底。函数幂等（进程级 static 守卫），
    // 两条路径都过不会重复设置。建窗尺寸的换算基准（`scale`）在建窗前由 `refresh_scale(&wa)`
    // 按「落位显示器」求得，建窗后再按窗口真实值刷新一次——两处都走同一个 `refresh_scale()`。
    enable_dpi_awareness();

    // 建窗期：**句柄尚未创建**，故不能按窗口取 DPI（此时 `GetDpiForWindow(nullptr)` 恒回 0，
    // 旧代码把它当成有效读数 ⇒ scale 恒 1.0 ⇒ 请求 dp 被原样当物理像素消费）。改按「窗口即将
    // 落位的显示器」取：落位信息此刻只有主显示器工作区 `wa`（`CreateWindowEx` 传 `CW_USEDEFAULT`，
    // 系统就在该工作区内层叠放置）。建窗成功后还会再取一次按窗口的真实值并按需纠正尺寸。
    RECT wa{};
    const bool have_work_area = SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0) != 0;
    const float creation_scale = refresh_scale(have_work_area ? &wa : nullptr);

    // 适配工作区，保证窗口在屏幕内可见。`w/h` 是逻辑 dp、`SPI_GETWORKAREA` 给的是**物理像素**：
    // 必须先按同一 `creation_scale` 折回逻辑再比，否则 150% 下「逻辑 1000 dp 对物理 1280 px」
    // 会误判为放得下（实占 1500 px），100% 下又会把本来就放得下的请求砍掉。
    if (have_work_area && (creation_scale > 0.0F)) {
        const int max_w = static_cast<int>(std::floor(static_cast<float>(wa.right - wa.left) / creation_scale));
        const int max_h = static_cast<int>(std::floor(static_cast<float>(wa.bottom - wa.top) / creation_scale));
        w = std::min(w, max_w);
        h = std::min(h, max_h);
    }
    if (w <= 0) {
        w = 320;
    }
    if (h <= 0) {
        h = 240;
    }

    hinst = GetModuleHandleA(nullptr);
    register_class();

    // 装饰策略映射（共享层 resolve_mode；Win32 的服务端装饰 = 系统非客户区，恒可用）：
    // Auto/ServerSide → 三项全 false（保留系统装饰，现状路径零改动）；
    // ClientSide → 自绘标题栏；Borderless → 无标题栏保留缩放热区 + 修饰键移动；
    // Frameless → 完全无装饰（移动同样靠修饰键拖拽）。
    const DecorationPolicy policy = csd::normalize_policy(style.frameless, style.decoration);
    const csd::CsdMode csd_mode = csd::resolve_mode(policy, /*ssd_available=*/true);
    csd_title = csd_mode.title;
    csd_border = csd_mode.border;
    csd_mod_move = csd_mode.mod_move;
    tb_style = style.title_bar;
    frame_style = style.frame;

    // 高级样式映射：Frameless 用 WS_POPUP（完全无装饰）；自绘装饰档撤 WS_CAPTION（无系统
    // 标题栏）但保留 WS_THICKFRAME（可缩放边框：OS 缩放模态循环经 WM_NCHITTEST 的热区码
    // 驱动，去掉它 HTLEFT 一族无从生效）；不可调大小再去 WS_THICKFRAME/WS_MAXIMIZEBOX。
    DWORD win_style = WS_OVERLAPPEDWINDOW;
    if (policy == DecorationPolicy::Frameless) {
        win_style = WS_POPUP;
    } else {
        if (csd_title || csd_border) {
            win_style = static_cast<DWORD>(WS_OVERLAPPEDWINDOW) & ~static_cast<DWORD>(WS_CAPTION);
        }
        if (!style.resizable) {
            win_style &= ~(static_cast<DWORD>(WS_THICKFRAME) | static_cast<DWORD>(WS_MAXIMIZEBOX));
        }
    }
    const DWORD ex_style = (style.always_on_top ? WS_EX_TOPMOST : 0U) | (style.transparent ? WS_EX_LAYERED : 0U);

    // 建窗期取到的基准已在上面用于工作区裁剪（`creation_scale`）。

    // DPI 感知下窗口坐标即物理像素：物理窗口尺寸 = 逻辑 dp × scale。
    // 吞框档（CSD）窗口矩形即客户区，不做非客户区补偿（`win_rect_size_for_client` 内裁决）。
    const Size logical_size{.width = static_cast<float>(w), .height = static_cast<float>(h)};
    const Size win_size =
        win_rect_size_for_client(to_physical(logical_size), win_style, ex_style, FALSE, csd_title || csd_border);
    const int win_w = static_cast<int>(std::lround(win_size.width));
    const int win_h = static_cast<int>(std::lround(win_size.height));

    // 标题为 UTF-8；CreateWindowExA 按进程 ANSI 代码页解释字节，故先转 UTF-8 → ACP 再传 ANSI API。
    const std::string ansi_title = utf8_to_acp(title);
    // 把 Impl* 作为 lpParam 传入，WM_NCCREATE 时存入 GWLP_USERDATA（wnd_proc 取回）。
    hwnd = CreateWindowExA(ex_style, AURORA_CLASS_NAME, ansi_title.c_str(), win_style, CW_USEDEFAULT, CW_USEDEFAULT,
                           win_w, win_h, nullptr, nullptr, hinst, this);

    if (hwnd != nullptr) {
        // 句柄就绪：换成**按窗口**的真实 DPI（跨显示器时与所在屏一致），此后 `scale` 全程只读
        // 这一个成员。这是「帧 / 逻辑 / scale 三方同源」的起点。
        refresh_scale();
        // DWM composition 能力探测（投影/圆角与缩放热区带宽的唯一判据）：自绘装饰档在能力
        // 确认后把整窗标记为 DWM 帧区；不可用则投影厚度经共享层 `frame_margin_dp` 三路归零。
        dwm_capable = detail::dwm_composition_enabled();
        if ((csd_title || csd_border) && dwm_capable) {
            (void)detail::extend_frame_into_client_area(hwnd);
        }
        refresh_resize_margin();
        if (frame_style.shadow_enabled && frame_style.shadow_margin_dp > 0 && !dwm_capable) {
            AURORA_LOG_INFO("win32-host", "DWM composition unavailable; shadow margin degraded to 0");
        }
        // 建窗期的落位屏只是**最佳猜测**（`CW_USEDEFAULT` 下系统也可能把窗口放到另一块屏）。
        // 若真实 DPI 与建窗期不同，客户区逻辑尺寸会偏离请求的 dp，故按真实 scale **重设一次尺寸**。
        // 这一步发生在 `ShowWindow` 之前、窗口尚未进入用户视野，因此不存在「首帧与第二帧不一致」
        // 的观感——它修正的是尚未被看见的那一帧。代价是一次 `SetWindowPos`（附带一条 WM_SIZE）。
        if (scale != creation_scale) {
            const Size fix_size = win_rect_size_for_client(to_physical(logical_size), win_style, ex_style, FALSE,
                                                           csd_title || csd_border);
            SetWindowPos(hwnd, nullptr, 0, 0, static_cast<int>(std::lround(fix_size.width)),
                         static_cast<int>(std::lround(fix_size.height)), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (style.always_on_top) {
            // `SWP_NOACTIVATE`：置顶是 z 序属性，不该顺带激活窗口（与运行期 `set_always_on_top` 同口径）。
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        // 可见性策略：构造期一次定档，避免「先可见后隐藏」造成的一帧闪烁。
        // 窗口本就以无 WS_VISIBLE 的 WS_OVERLAPPEDWINDOW 创建，Hidden 档显式隐藏以固化语义。
        switch (visibility) {
            case WindowVisibility::NoActivate:
                ShowWindow(hwnd, SW_SHOWNA);  // 显示但不激活：不抢焦点
                break;
            case WindowVisibility::Hidden:
                ShowWindow(hwnd, SW_HIDE);  // 不显示：窗口不进入用户视野
                break;
            case WindowVisibility::Normal:
                ShowWindow(hwnd, SW_SHOW);
                break;
        }
        // 状态基线按**真实可见性**播种（不是上报——此刻 handler 尚未安装，播种不产生任何通知，
        // 故既有上报序列逐位不变）。以 `Visible` 起步而窗口其实 `SW_HIDE`，则第一次真实变化会被
        // 「与上次相同」的去重吞掉；`NoActivate` 档同理：显示但未激活，初值应为 `Occluded`。
        // 运行期 `set_visible(false)` 与建窗 `Hidden` 档因此读回同一个值。
        active = visibility == WindowVisibility::Normal;
        state = compute_window_state(false, active, visibility != WindowVisibility::Hidden);
        UpdateWindow(hwnd);
        // IMM32 组合桥：桥自身只吃 WM_IME_*，无输入法时一条也不来，故随窗口直接构造。
        ime = std::make_unique<detail::Win32ImeBridge>(
            hwnd, detail::Win32ImeBridge::Hooks{.emit = [this](Event &e) -> void {
                                                    if (handler) {
                                                        handler(e);
                                                    }
                                                },
                                                .caret_bounds = [this]() -> Rect {
                                                    return composition_caret_provider ? composition_caret_provider()
                                                                                      : Rect{};
                                                },
                                                .scale_factor = [this]() -> float { return scale; }});
        // OLE 拖入桥：注册后 OS **直接回调本桥**、不经过 wnd_proc，故它取代了原「落放 + 路径清单」
        // 窄通路（后者无四态 / 格式清单 / 动作协商，是 OLE 的真子集）。
        // 注册失败（OLE 初始化失败或该 HWND 已被注册）时如实不接管：该窗口即没有系统拖入能力，
        // 不保留一条语义更弱的备胎（与「PNG 不可用即如实不可得」同条纪律）。
        drag = std::make_unique<detail::Win32DragBridge>(
            hwnd, detail::Win32DragBridge::Hooks{.emit = [this](Event &e) -> void {
                                                     if (handler) {
                                                         handler(e);
                                                     }
                                                 },
                                                 .scale_factor = [this]() -> float { return scale; }});
        if (!drag->install()) {
            AURORA_LOG_WARN("system-drag", "drag-in backend not registered on this window");
        }
        // 拖出后端（进程级单槽）：与拖入桥解耦——拖入随窗口走（OS 按 HWND 回调），拖出与窗口
        // 句柄无关（会话跑在库自管拖拽线程上），故每个窗口的构造期都调一次，由事件层
        // 「先到者优先」去重。注册失败无回路可走：真实后端缺失时 `system_drag::begin` 落
        // not-supported，不谎报有通路。
        detail::register_win32_drag_out_backend();
        // OS 最近文档投影桥：本窗口持一份进程级引用（通路登记与 HWND 无关，计数纪律见成员注记）。
        recent_docs = std::make_unique<detail::Win32RecentDocumentsBridge>();
        // 原生菜单栏桥：随窗口构造；进程级渲染通路单槽在构造期登记（覆盖式），析构期注销。
        // 单槽只认一份菜单栏：多窗口时第一个存活窗口持有它（见成员注记）；菜单项的点击经
        // wnd_proc 的 WM_COMMAND 转 `menu_bar->on_command`，再按模型 id 回投命令注册表。
        menu_bar = std::make_unique<detail::Win32MenuBarBridge>(hwnd);
        menu_bar_translate::register_menu_bar_backend(menu_bar_translate::MenuBarBackend{
            .install = [this](const std::vector<menu_bar_translate::FlatMenuItem> &items,
                              std::function<void(std::string)> on_click) -> Result<void> {
                return menu_bar->install(items, std::move(on_click));
            },
            .uninstall = [this]() -> void { menu_bar->uninstall(); },
            .is_installed = [this]() -> bool { return menu_bar->is_installed(); },
        });
        // 剪贴板桥：本窗口登记为剪贴板 owner（覆盖式，最近登记者生效）。与最近文档桥相反，
        // 它的三件能力（延迟渲染 / 所有权通知 / 变更监听）**必须**有 owner 窗口才能兑现，
        // 故此处登记的 HWND 就是它们唯一的投递目标。
        clipboard = std::make_unique<detail::Win32ClipboardBridge>();
        clipboard->attach(hwnd);
    }
    size = Size{.width = static_cast<float>(w), .height = static_cast<float>(h)};  // 逻辑 dp（布局用）
}

Win32Host::Impl::~Impl() {
    // 先断开全部上层回调再销毁窗口：DestroyWindow 会**同步**派发 WM_ACTIVATE/WM_KILLFOCUS/
    // WM_MOUSELEAVE 等消息，而此刻 Window 的其他成员（dirty_ 等，按声明逆序已先于
    // surface_ 析构）与上层 Application 状态可能已亡——回调链（事件派发 → hover 清除 →
    // mark_needs_paint → wire_dirty 捕获的 Window*）会触发 use-after-free
    // （关闭窗口时 0xC0000005，-O0/coverage 构建下稳定复现）。
    handler = nullptr;
    window_state_handler = nullptr;
    window_mode_handler = nullptr;
    present_request = nullptr;
    scale_handler = nullptr;  // 兜底：不经 teardown 的析构路径，WM_DPICHANGED 仍可同步到达
    composition_caret_provider = nullptr;
    ime = nullptr;  // 桥的 hooks 捕获本 Impl，须在 DestroyWindow 前先散
    // OLE 拖入桥同理：RevokeDragDrop 需要**有效 HWND**，故必须在 DestroyWindow 之前卸载
    // （放到析构末尾会在窗口已毁后调 Revoke，那条路径上句柄已失效）。
    drag = nullptr;
    // 投影桥守卫同理先散（它不持 HWND，但通路登记随最后一个宿主窗口一起注销，与窗口销毁同批收口）。
    recent_docs = nullptr;
    // 原生菜单栏桥：先注销进程级渲染通路单槽（否则槽里还指着即将销毁的桥），再散桥（析构会摘菜单）。
    menu_bar_translate::unregister_menu_bar_backend();
    menu_bar = nullptr;
    // 剪贴板桥必须更早散：owner 窗口一旦销毁，延迟渲染的 `WM_RENDERFORMAT` 就再无投递目标，
    // 故在 DestroyWindow 之前先让本窗口退位（refs 归零则连进程级后端一并注销）。
    clipboard = nullptr;
    if (hwnd != nullptr) {
        DestroyWindow(hwnd);
        hwnd = nullptr;
        // 排干残留 WM_QUIT（历史防御）：本后端已不再投递 WM_QUIT（见 handle_destroy），
        // 但若宿主代码/系统经 PostQuitMessage 主动请求退出，残留的 WM_QUIT 仍会让同线程
        // 后续新建窗口的消息循环首次 poll 就误判 should_close（顺序创建多窗口时立即退出）。
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) != 0) {
        }
    }
}

auto Win32Host::Impl::on_mouse(MouseAction action, MouseButton button, int x, int y) const -> void {
    if (!handler) {
        return;
    }
    // 指针捕获：按下即把整个窗口捕获，使拖拽/拖选时光标移出窗口仍能收到 Move/Release。
    if (action == MouseAction::Press) {
        ::SetCapture(hwnd);
    } else if (action == MouseAction::Release) {
        ::ReleaseCapture();
    }
    MouseEvent e;
    e.action = action;
    e.button = button;
    e.position = to_logical(x, y);
    // 修饰态取自 `ModifierKeyTracker`——与 `KeyEvent` 同一份队列相对状态（同一个 `get()`）。
    // 不读鼠标消息 `wParam` 的 `MK_LBUTTON` 一类位：按 Win32 约定那几位不携带 Alt，走它就得
    // 为 Alt 另接一个来源，同一字段两个真值源不可取。tracker 的生命周期策略（失激活清空、
    // 重激活播种一次异步读数、指针捕获变化**不**清空）保证 Shift+拖选跨出窗口仍保住 Shift。
    e.modifiers = mods.get();
    handler(e);
}

auto Win32Host::Impl::on_wheel(int delta, int x, int y) const -> void {
    if (!handler) {
        return;
    }
    ScrollEvent e;
    e.position = to_logical(x, y);
    e.delta_y = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    e.modifiers = mods.get();  // 真值源同 `on_mouse` / `on_key`：一份 tracker，队列相对。
    handler(e);
}

[[nodiscard]] auto Win32Host::Impl::on_key(KeyAction action, int vk, LPARAM lp) const -> bool {
    if (!handler) {
        return false;
    }
    KeyEvent e;
    e.action = action;
    // 导航区在 Win32 上与小键盘共用 VK，来处只在 lParam 的扫描码里，且六个键里只有 Home
    // 真的可分（详见 `is_numpad_nav_scan` 的实测对照表），故映射带这个判据。
    const bool from_numpad = detail::is_numpad_nav_scan(vk, detail::scan_code_of(lp));
    e.key = static_cast<int>(detail::from_win32_vk(vk, from_numpad));
    e.modifiers = mods.get();
    handler(e);
    return e.is_handled;
}

auto Win32Host::Impl::on_char(std::uint32_t ch) const -> void {
    if (!handler) {
        return;
    }
    if (ch < 0x20) {
        return;  // 控制字符交给 KeyEvent 处理。
    }
    TextInputEvent e;
    e.text = utf8_encode(ch);
    handler(e);
}

auto Win32Host::Impl::update_window_state() -> void {
    // 「是否在屏上」是第三枚输入：`SW_HIDE`（运行期 `set_visible(false)`）与最小化一样属
    // `WindowState::Hidden` 的定义域。更关键的是 Win32 在 `SW_HIDE` 时会同步派发
    // `WM_ACTIVATE(WA_INACTIVE)`，只按 minimized/active 推导会把「隐藏」改写成「被遮挡」。
    // 读 `IsWindowVisible` 而非自维护一份意图位：本函数与 setter 改的是同一个 OS 状态，
    // 读它就等于读自己刚写下的值，不需要第二份真值源（最小化窗口仍返回 TRUE，旧口径不受影响）。
    const bool on_screen = hwnd != nullptr && IsWindowVisible(hwnd) != FALSE;
    const WindowState want = compute_window_state(minimized, active, on_screen);
    if (want != state) {
        state = want;
        if (window_state_handler) {
            window_state_handler(want);
        }
    }
}

// ---- 创建分族 ----
auto Win32Host::Impl::handle_create() -> LRESULT { return 0; }

// ---- 输入分族（鼠标按钮 / 移动 / 离开 / 滚轮 / 键 / 字符）----
auto Win32Host::Impl::handle_mouse(HWND hwnd_in, UINT msg, LPARAM lp) -> LRESULT {
    // CSD 自绘标题栏指针拦截（策略未激活时零开销直返）：被装饰层消费的事件不得再进
    // 应用事件链（与 X11 参考实现的 break 语义一致）。捕获语义对齐 X11 隐式抓取：
    // 按钮按下期间 SetCapture，保证「拖到窗外松手」的释放仍回到本窗口结算（拖开取消）。
    if (csd_handle_pointer(msg, GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
        if (msg == WM_LBUTTONDOWN) {
            ::SetCapture(hwnd_in);
        } else if (msg == WM_LBUTTONUP) {
            ::ReleaseCapture();
        }
        return 0;
    }
    switch (msg) {
        case WM_LBUTTONDOWN:
            on_mouse(MouseAction::Press, MouseButton::Left, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_LBUTTONUP:
            on_mouse(MouseAction::Release, MouseButton::Left, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_RBUTTONDOWN:
            on_mouse(MouseAction::Press, MouseButton::Right, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_RBUTTONUP:
            on_mouse(MouseAction::Release, MouseButton::Right, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_MOUSEMOVE:
            // 悬停追踪（hover 基础设施）：首次 Move 时登记 WM_MOUSELEAVE 通知，
            // 光标离开窗口时能清除控件悬停态（否则 hover 高亮永久残留）。
            if (!tracking_leave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(TRACKMOUSEEVENT);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_in;
                if (TrackMouseEvent(&tme) != 0) {
                    tracking_leave = true;
                }
            }
            on_mouse(MouseAction::Move, MouseButton::Left, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_MOUSELEAVE:
            // 光标离开客户区：合成一次远离窗口的 Move，使派发器命中空链 → 清除全部悬停态。
            tracking_leave = false;  // 下次 Move 重新登记（TME_LEAVE 为一次性通知）
            on_mouse(MouseAction::Move, MouseButton::Left, -10000, -10000);
            return 0;
        default: {
            return DefWindowProcA(hwnd_in, msg, 0, lp);
        }
    }
}

auto Win32Host::Impl::handle_wheel(HWND hwnd_in, WPARAM wp, LPARAM lp) const -> LRESULT {
    POINT pt{.x = GET_X_LPARAM(lp), .y = GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd_in, &pt);
    on_wheel(GET_WHEEL_DELTA_WPARAM(wp), pt.x, pt.y);
    return 0;
}

auto Win32Host::Impl::handle_key(UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
    const auto action = (msg == WM_KEYUP) ? KeyAction::Up : KeyAction::Down;
    // 先推进修饰态再派发：本条消息若正是修饰键自身，它应当计入本事件的 `modifiers`
    // （Windows 的常规语义是「Ctrl 按下的那条 KeyEvent 就带 Control」，热键匹配依赖它）。
    mods.apply(static_cast<int>(wp), action == KeyAction::Down);
    // 常规键恒由 Aurora 消费：派发结果在此无关紧要（不走 DefWindowProcA），故显式弃置。
    (void)on_key(action, static_cast<int>(wp), lp);
    return 0;
}

// `WM_SYSKEY*` = 按住 Alt 期间的按键（Alt 自身也算）。与常规键**同路进派发链**：
// 先推进修饰态（与 `handle_key` 同口径，故「按下 Alt 的那条 KeyEvent 自身就带 Alt 位」），
// 再经同一个 `on_key` 通道产出 `KeyEvent`；被消费则 `return 0`（Aurora 侧认领），
// 未消费则原样回落 `DefWindowProcA`——`Alt+F4` 关闭、`Alt+Tab` 切换与菜单助记键都由系统
// 实现，只有在「无人认领」时才发生，不会被无条件掐死。
//
// 例外（`VK_MENU` 左右与 `VK_F10`）：只推进修饰态、不派发。它们分别是修饰键与系统菜单键，
// 发出的键码无语义且会污染紧随其后的快捷键匹配（见 `detail::syskey_dispatches`）。
// 文本通道不受影响：Alt 系本就不产 `TextInputEvent`（Windows 不为 Alt 组合发 `WM_CHAR`），
// 故不存在同一字符两条通道重复上屏。
auto Win32Host::Impl::handle_syskey(UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
    const int vk = static_cast<int>(wp);
    mods.apply(vk, msg != WM_SYSKEYUP);
    if (detail::syskey_dispatches(vk) && on_key(msg == WM_SYSKEYUP ? KeyAction::Up : KeyAction::Down, vk, lp)) {
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

auto Win32Host::Impl::handle_char(WPARAM wp) const -> LRESULT {
    // 组合期残余 WM_CHAR 整条丢弃：IME 上屏结果统一走 `GCS_RESULTSTR`（见 win32_ime 桥），
    // 两条通道并存即「同一汉字上屏两次」。
    if (ime != nullptr && ime->is_composing()) {
        return 0;
    }
    on_char(static_cast<std::uint32_t>(wp));
    return 0;
}

// ---- 尺寸分族（WM_SIZE）----
auto Win32Host::Impl::handle_size(HWND hwnd_in, WPARAM wp, LPARAM lp) -> LRESULT {
    // DPI 感知下 lParam 为物理像素；换算回逻辑 dp 供布局使用。
    const int pw = static_cast<int>(LOWORD(lp));
    const int ph = static_cast<int>(HIWORD(lp));
    if (pw > 0 && ph > 0) {
        // 读缓存的 `scale`（不现调 DPI）：这是「帧 / 逻辑 / scale 三方同源」的关键一处。
        // 现调 DPI 会与上报给消费方的 `scale` 各走一条路径，在 ≠100% DPI 显示器上发散。
        const Point logical = to_logical(pw, ph);
        size = Size{.width = logical.x, .height = logical.y};
    }
    // 几何态变化（最小化/最大化/还原）上报，仅模式实际改变时通知。
    // borderless 全屏改样式后 WM_SIZE 仍按 SIZE_RESTORED 定档，故全屏态以 `fullscreen` 标志覆盖，
    // 避免被 classify_size_mode 误报成 Normal。
    WindowMode want = classify_size_mode(wp);
    if (fullscreen) {
        want = WindowMode::FullScreen;
    }
    if (want != mode) {
        mode = want;
        minimized = (want == WindowMode::Minimized);
        maximized = (want == WindowMode::Maximized);
        if (window_mode_handler) {
            window_mode_handler(want);
        }
        update_window_state();
    }
    // 几何变化当下同步重渲染：让帧缓冲在 DWM 合成最大化/缩放动画前已为新尺寸内容。
    if (present_request) {
        present_request();
        ++present_count;  // 观测器：统计已触发同步重渲染次数
        // 同步重渲染已把新尺寸内容上屏：验证客户区，免去紧跟的 WM_PAINT 再整窗
        // 重推一次（最大化连发 WM_SIZE+WM_PAINT 时双重全量上屏是卡顿放大器）。
        ValidateRect(hwnd_in, nullptr);
    }
    return 0;
}

// ---- 绘制分族（WM_PAINT）----
auto Win32Host::Impl::handle_paint(HWND hwnd_in) -> LRESULT {
    // 最大化/缩放时 OS 要求重绘：立即把已就绪的帧缓冲呈现到窗口，填平空档，避免黑屏与旧内容残留。
    // 未被覆盖的扩展区域由浅色背景刷擦除（非纯黑）。present_request_ 即 Window 的同步重渲染
    // （present_root 内含 present），已把缓冲上屏；此处仅触发一次。
    PAINTSTRUCT ps{};
    BeginPaint(hwnd_in, &ps);
    if (present_request) {
        present_request();  // 必要时按当前尺寸刷新帧缓冲并上屏
        ++present_count;
    }
    EndPaint(hwnd_in, &ps);
    return 0;
}

// ---- 激活分族（WM_ACTIVATE）----
auto Win32Host::Impl::handle_activate(WPARAM wp) -> LRESULT {
    const bool new_active = (LOWORD(wp) != WA_INACTIVE);
    if (new_active != active) {
        active = new_active;
        // 修饰态与前台状态同步：拿到前台时用物理读数播种一次（「Alt+Tab 切进来」的那条 Alt
        // 按下属于别的窗口，跟踪器无从得知）；交出前台时整体清空（未送达的抬起消息不可追，
        // 留着就是幻影位）。二者都只在状态真翻转时做一次，不是逐事件采样。
        if (new_active) {
            mods.seed(async_modifiers());
        } else {
            mods.clear();
        }
        update_window_state();
    }
    return 0;
}

// ---- DPI 变化分族（WM_DPICHANGED）----
auto Win32Host::Impl::handle_dpi_changed(HWND hwnd_in, [[maybe_unused]] WPARAM wp, LPARAM lp) -> LRESULT {
    const auto *pr = reinterpret_cast<RECT *>(lp);  // NOLINT(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
    SetWindowPos(hwnd_in, nullptr, pr->left, pr->top, pr->right - pr->left, pr->bottom - pr->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    // 缩放更新与上报表层：由 `Window` 强制全量重排重绘（否则 logical↔physical 换算失配会内容
    // 错位 / 发虚）。取值走 `refresh_scale()`（`GetDpiForWindow`）而非 `wParam` 的 HIWORD——
    // 两者在正常路径上同值，但前者是**按窗口**的权威读数，与构造期、跨屏迁移共用同一条路径，
    // 不会因某次消息的 wParam 异常而与其它换算点脱钩。
    const float before = scale;
    refresh_scale();
    if (scale != before) {
        notify_scale_changed();
    }
    return 0;
}

auto Win32Host::Impl::notify_scale_changed() const -> void {
    if (scale_handler) {
        scale_handler(scale);
    }
}

// ---- OS 明暗偏好变化分族（WM_SETTINGCHANGE）----
auto Win32Host::Impl::handle_setting_change([[maybe_unused]] WPARAM wp, LPARAM lp) -> LRESULT {
    // 系统广播的设置变化里，明暗外观切换以 `ImmersiveColorSet` 标识（lParam 指向该宽串）；
    // lParam 为空表示未指明哪项变化，保守重读。注册表成本仅一次开键+查询，可忽略，
    // 而「错过一次切换」的代价（界面停在旧档直到重建窗口）远大于多重读。
    // 无障碍三档（高对比 / 减弱动效 / 字号缩放）走同一族广播：高对比与明暗共用
    // `ImmersiveColorSet`，字号缩放的广播区名是 `Accessibility`（Win10 1709+ 实测）。两者放行，
    // 其余区域名的变化与本文两族无关，仍早退。
    bool relevant = lp == 0;  // lParam 为空 = 未指明哪项变化，保守重读
    if (lp != 0) {
        const auto *area =
            reinterpret_cast<const wchar_t *>(lp);  // NOLINT(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
        relevant = std::wcscmp(area, L"ImmersiveColorSet") == 0 || std::wcscmp(area, L"Accessibility") == 0;
        if (!relevant) {
            return 0;  // 与明暗 / 无障碍都无关的设置变化：不重读、不上报
        }
    }
    const ColorScheme fresh = detail::win32_os_color_scheme();
    if (fresh != os_scheme_cache) {
        os_scheme_cache = fresh;
        if (os_scheme_handler) {
            os_scheme_handler(fresh);
        }
    }
    if (relevant) {
        // 三档一次读全（成本三次系统调用）后按**整体**比较：只改字号也要写回，故不能逐位短路。
        // 写的是进程级单例——多窗口共享同一份真值，各窗下一帧的 `sync_accessibility_fold()` 自行
        // 差量标脏，本层不必逐窗口上报。
        const AccessibilitySettings fold = detail::win32_os_accessibility_settings();
        if (fold.high_contrast != os_accessibility_cache.high_contrast ||
            fold.reduce_motion != os_accessibility_cache.reduce_motion ||
            fold.resolved_font_scale() != os_accessibility_cache.resolved_font_scale()) {
            os_accessibility_cache = fold;
            set_accessibility_settings(fold);
        }
    }
    return 0;
}

// ---- 尺寸限制分族（WM_GETMINMAXINFO）----
auto Win32Host::Impl::handle_getminmaxinfo(LPARAM lp) const -> LRESULT {
    // 尺寸限制：逻辑 dp → 物理像素。与 `set_size` 走**同一个** `to_physical`，否则 150% 屏上
    // 「按 1.5 放大上报 → OS 最大化到物理 3840 → WM_SIZE 再除回 1.5」会产生往返漂移。
    auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);  // NOLINT(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
    const WindowStyleOptions &st = style;
    const Size min_px = to_physical(st.min_size);
    const Size max_px = to_physical(st.max_size);
    if (st.min_size.width > 0.0F) {
        mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(min_px.width));
    }
    if (st.min_size.height > 0.0F) {
        mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(min_px.height));
    }
    if (st.max_size.width > 0.0F) {
        mmi->ptMaxTrackSize.x = static_cast<LONG>(std::lround(max_px.width));
    }
    if (st.max_size.height > 0.0F) {
        mmi->ptMaxTrackSize.y = static_cast<LONG>(std::lround(max_px.height));
    }
    return 0;
}

// ---- 关闭分族（WM_CLOSE / WM_DESTROY）----
auto Win32Host::Impl::handle_close() -> LRESULT {
    should_close = true;
    return 0;
}

auto Win32Host::Impl::handle_destroy() -> LRESULT {
    should_close = true;
    window_gone = true;  // 窗口已销毁：此后 cancel_close 必须拒绝清位
    // 窗口销毁：先全量断连 UIA provider 再置空 hwnd —— 否则 UIA 侧缓存的 provider 会
    // 在窗口已销毁后回调进来（Chromium / Qt 已知崩溃源，R1）。
    if (a11y != nullptr) {
        a11y->disconnect_all();
        a11y.reset();
    }
    hwnd = nullptr;
    // 多窗口：**不再** `PostQuitMessage(0)`。
    // `WM_QUIT` 是**线程级**的：任一个窗口销毁都投递它，会让同线程内所有窗口
    // （乃至之后新建的窗口）在首次 poll 时被误判为「已请求关闭」——这正是
    // 「关掉一个窗口整个应用退出」以及「顺序创建多窗口时立即退出」的根因。
    // 现在关闭语义完全收敛到**本窗口**的 should_close，是否退出进程由
    // `Application` 的退出策略（`ExitPolicy`）决定。
    return 0;
}

// ---- 无障碍分族（WM_GETOBJECT → UIA 桥）----
auto Win32Host::Impl::handle_get_object(WPARAM wp, LPARAM lp) -> std::optional<LRESULT> {
    if (a11y_hook) {
        // 公共签名用指针宽度整数（避免公共头引入 <windows.h>），此处还原为原生类型。
        if (const auto answered = a11y_hook(static_cast<std::uintptr_t>(wp), static_cast<std::intptr_t>(lp));
            answered.has_value()) {
            return static_cast<LRESULT>(*answered);  // 宿主接管
        }
    }
    constexpr LONG uia_root_object_id = -25;
    // UIA 根请求的 lParam = UiaRootObjectId(-25)：按 Win32 惯例两侧都截断到 DWORD 比较。
    // 不可用混合符号的安全比较（cmp_not_equal 按数学值判等，0xFFFFFFE7 与 -25 永不命中，
    // 曾致内置桥无法经 WM_GETOBJECT 激活）；UIA 协议本身就是 (DWORD)lParam == (DWORD)id。
    if (static_cast<DWORD>(lp) != static_cast<DWORD>(uia_root_object_id)) {
        return std::nullopt;  // 非 UIA 根请求：交 DefWindowProc（MSAA 兜底）
    }
    if (hwnd == nullptr) {
        return std::nullopt;
    }
    if (a11y == nullptr) {
        // 惰性构造：无读屏在线时连桥对象都不存在 ⇒ 零开销。
        a11y = std::make_unique<detail::Win32UiaBridge>(hwnd);
        a11y->set_root(a11y_root);  // 补喂：宿主在桥存在前已记下的根
    }
    return a11y->handle_get_object(wp, lp);
}

// ---- 输入法分族（WM_IME_* → IMM32 组合桥）----
auto Win32Host::Impl::handle_ime(UINT msg, WPARAM wp, LPARAM lp) const -> LRESULT {
    if (ime != nullptr) {
        if (const std::optional<LRESULT> answered = ime->handle(msg, lp); answered.has_value()) {
            return *answered;
        }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

auto Win32Host::accessibility_provider() const -> a11y::Provider * { return pimpl_->a11y.get(); }

auto Win32Host::set_accessibility_hook(
    std::function<std::optional<std::intptr_t>(std::uintptr_t, std::intptr_t)> h) const -> void {
    pimpl_->a11y_hook = std::move(h);
}

auto Win32Host::set_accessibility_root(Widget *root) const -> void {
    pimpl_->a11y_root = root;
    if (pimpl_->a11y != nullptr) {
        pimpl_->a11y->set_root(root);
    }
}

auto Win32Host::set_composition_caret_provider(std::function<Rect()> provider) const -> void {
    pimpl_->composition_caret_provider = std::move(provider);
}

auto Win32Host::ime_composing() const -> bool { return pimpl_->ime != nullptr && pimpl_->ime->is_composing(); }

// ---- 系统拖放（OLE）：不走 wnd_proc，由 Win32DragBridge 的四态回调直接承接 ----
//
// 原「落放后一次性给路径清单」的窄通路（窗口级注册开启、在 `wnd_proc` 里收一条落放消息并解析
// 路径清单）已在 OLE 桥落地后移除：它无四态 / 格式清单 / 动作协商，是 OLE 的真子集；保留即双
// 真源（同一 HWND 两套拖入语义、两份坐标换算与格式解析），故不留 fallback——git 历史即归档。

// ---- 自绘装饰分族（WM_NCCALCSIZE / WM_NCHITTEST / 指针拦截）----

auto Win32Host::Impl::handle_nccalcsize(HWND hwnd_in, WPARAM wp, LPARAM lp) const -> LRESULT {
    // 非自绘装饰档（Auto/ServerSide/Frameless）：系统非客户区语义原样保留（零改动）。
    if (!(csd_title || csd_border)) {
        return DefWindowProcA(hwnd_in, WM_NCCALCSIZE, wp, lp);
    }
    if (wp == TRUE) {
        // 尺寸调整/创建形态：把客户区设为「整个窗口矩形」，系统 caption 与边框带被吞掉
        // （不改窗口 style 二次猜测——style 仍保留 WS_THICKFRAME 供 OS 缩放模态使用）。
        // lParam 重解为结构指针是 WM_NCCALCSIZE 协议约定；整数到指针的宽度转换是
        // 消息参数的固有形态，无法用intptr_t 中转改善。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(lp);
        if (IsZoomed(hwnd_in) != 0) {
            // 最大化时 Windows 会把窗口外扩到工作区之外（经典 -8dp 边框问题）：不夹取的话
            // CSD 标题栏会被切出屏外。客户区拉回**可见工作区**（扣除任务栏），实测与
            // rcWork 逐值一致。显示器信息不可得时退回窗口自身矩形（不猜）。
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoA(MonitorFromWindow(hwnd_in, MONITOR_DEFAULTTONEAREST), &mi) != 0) {
                params->rgrc[0] = mi.rcWork;
            } else {
                const WINDOWPOS &pos = *params->lppos;
                params->rgrc[0] = RECT{.left = pos.x, .top = pos.y, .right = pos.x + pos.cx, .bottom = pos.y + pos.cy};
            }
        } else {
            const WINDOWPOS &pos = *params->lppos;
            params->rgrc[0] = RECT{.left = pos.x, .top = pos.y, .right = pos.x + pos.cx, .bottom = pos.y + pos.cy};
        }
        return 0;
    }
    // wParam=FALSE（创建期等）：lParam 即窗口矩形，不改写 = 整窗为客户区。
    return 0;
}

auto Win32Host::Impl::handle_nchittest(HWND hwnd_in, LPARAM lp) const -> LRESULT {
    // 非自绘装饰档：系统自判（含系统 caption 拖拽与边框缩放）。
    if (!(csd_title || csd_border || csd_mod_move)) {
        return DefWindowProcA(hwnd_in, WM_NCHITTEST, 0, lp);
    }
    POINT pt{.x = GET_X_LPARAM(lp), .y = GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd_in, &pt);
    const Point local = to_logical(pt.x, pt.y);
    const bool sizable = (mode != WindowMode::Maximized) && (mode != WindowMode::FullScreen);

    // 修饰键拖拽兜底（Borderless/Frameless 无标题栏）：Alt 或 Meta 按住时任意处可移动。
    if (csd_mod_move) {
        const ModifierKey m = mods.get();
        if ((m & (ModifierKey::Alt | ModifierKey::Meta)) != 0U) {  // NOLINT(*-redundant-parentheses)
            return HTCAPTION;
        }
    }
    // 内缘八向缩放热区：判定式与 Wayland 外延 margin、X11 内缘覆盖带同源
    // （内容坐标缩进 margin 后的外延环口径），不另写第二份八向逻辑。激活口径与 X11
    // 参考实现逐值一致（`csd_zones = title || border`：ClientSide 撤掉系统 caption 后
    // 同样要能八向缩放）；最大化/全屏不可缩放，跳过（否则屏幕边缘会吞掉本属应用的
    // 指针事件）。
    if ((csd_title || csd_border) && sizable) {
        const int m = resize_margin_dp;
        if (m > 0 && size.width > 2.0F * static_cast<float>(m) && size.height > 2.0F * static_cast<float>(m)) {
            const csd::CsdResizeZone zone =
                csd::classify_resize_zone(static_cast<double>(local.x) - static_cast<double>(m),
                                          static_cast<double>(local.y) - static_cast<double>(m),
                                          static_cast<double>(size.width) - (2.0 * static_cast<double>(m)),
                                          static_cast<double>(size.height) - (2.0 * static_cast<double>(m)), m);
            if (zone != csd::CsdResizeZone::None) {
                return resize_zone_to_hit_test(zone);
            }
        }
    }
    // 标题栏带（全屏时标题栏退化为揭示覆盖层，不抢占指针——与 X11 参考实现同口径：
    // 除全屏外均回报热区；最大化下空白带回报 HTCAPTION，由系统承接「拖拽还原」手势）。
    if (csd_title && mode != WindowMode::FullScreen &&
        csd::point_in_title_bar(static_cast<double>(local.y), tb_style.height)) {
        const TitleBarGeometry g =
            title_bar_geometry(size.width, tb_style, mode == WindowMode::Maximized, style.resizable);
        if (csd::hit_button(g, static_cast<double>(local.x), static_cast<double>(local.y)) !=
            csd::AURORA_CSD_BUTTON_NONE) {
            return HTCLIENT;  // 按钮交互留给自绘层（客户区消息，按压/释放结算走共享状态机）
        }
        return HTCAPTION;  // 空白带：系统白给拖拽移动/双击最大化/Aero Snap
    }
    return HTCLIENT;
}

auto Win32Host::Impl::refresh_resize_margin() -> void {
    // 三路归零集中在共享层：shadow_enabled=false / 厚度<=0 / DWM 不可用 → 0。
    resize_margin_dp = csd::frame_margin_dp(frame_style, dwm_capable);
}

auto Win32Host::Impl::csd_band_repaint() const -> void {
    // 装饰态变化（悬停/按压/揭示）：经 Window 的同步重渲染通道立即重上屏。软件路径
    // （set_present_dirty({}) = 全量 blit）与 GPU 路径（整帧重录回放）都由该通道内部
    // 按 system_redraw_ 语义保证装饰带被推到屏上，无需后端各写一条上屏路径。
    if (present_request) {
        present_request();
    }
}

[[nodiscard]] auto Win32Host::Impl::decoration_state() const -> csd::TitleBarPaintState {
    // 装配口径与 Wayland/X11 参考实现逐字段对齐；唯一差异是 margin_dp 恒 0——
    // Win32 客户区 = 整窗（无外延 margin 带），投影由 DWM 在窗外缘合成。
    csd::DecorationInput in;
    in.size = size;
    in.mode = mode;
    in.active = active;
    in.resizable = style.resizable;
    in.margin_dp = 0;
    in.csd_title = csd_title;
    in.fullscreen_revealed = csd_ui.fullscreen_revealed;
    in.hovered_button = csd_ui.hovered_button;
    in.pressed_button = csd_ui.pressed_button;
    in.title = title;
    in.icon = tb_icon;
    in.style = tb_style;
    in.frame = frame_style;
    return csd::make_paint_state(std::move(in));
}

auto Win32Host::Impl::csd_trigger_button(int button) const -> void {
    // 释放结算的平台动作（契约：动作在释放触发，勿按 Win32 直觉改成按下触发）。
    if (hwnd == nullptr) {
        return;
    }
    if (button == csd::AURORA_CSD_BUTTON_CLOSE) {
        // 与系统关闭按钮同路径：WM_CLOSE → handle_close 置 should_close，
        // 是否退出进程由 Application 的退出策略决定。
        PostMessageA(hwnd, WM_CLOSE, 0, 0);
    } else if (button == csd::AURORA_CSD_BUTTON_MAXIMIZE) {
        PostMessageA(hwnd, WM_SYSCOMMAND, mode == WindowMode::Maximized ? SC_RESTORE : SC_MAXIMIZE, 0);
    } else if (button == csd::AURORA_CSD_BUTTON_MINIMIZE) {
        PostMessageA(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    }
}

[[nodiscard]] auto Win32Host::Impl::csd_handle_pointer(UINT msg, int x, int y) -> bool {
    if (!csd_title) {
        return false;  // 无自绘标题栏：指针全部归应用（Borderless 的热区由 NC 侧承担）
    }
    const Point local = to_logical(x, y);
    const auto lx = static_cast<double>(local.x);
    const auto ly = static_cast<double>(local.y);
    switch (msg) {
        case WM_MOUSEMOVE: {
            // 悬停跟踪 + 全屏揭示条状态机（与 X11 MotionNotify 分支同口径：先更新态、
            // 变化才重绘；按压期间吞噬移动，拖开取消由释放结算）。
            const int hov =
                csd::resolve_hover(tb_style, size.width, mode == WindowMode::Maximized, style.resizable, true, lx, ly);
            const bool reveal = csd::update_fullscreen_reveal(csd_ui.fullscreen_revealed, mode, ly, tb_style.height);
            if (hov != csd_ui.hovered_button || reveal != csd_ui.fullscreen_revealed) {
                csd_ui.hovered_button = hov;
                csd_ui.fullscreen_revealed = reveal;
                csd_band_repaint();
            }
            if (csd_ui.grab) {
                return true;  // 按钮按压期间：拖开取消由释放结算，移动不转发应用
            }
            return false;  // 悬停态不吞事件：标题栏带外的移动仍归应用
        }
        case WM_LBUTTONDOWN: {
            // 全屏标题栏不抢占（与 X11 同口径）；标题带外的按下归应用。
            if (mode == WindowMode::FullScreen || !csd::point_in_title_bar(ly, tb_style.height)) {
                return false;
            }
            const TitleBarGeometry g =
                title_bar_geometry(size.width, tb_style, mode == WindowMode::Maximized, style.resizable);
            const int btn = csd::hit_button(g, lx, ly);
            if (btn == csd::AURORA_CSD_BUTTON_NONE) {
                return false;  // 空白带：WM_NCHITTEST 已回报 HTCAPTION，走不到此处（兜底）
            }
            csd::begin_press(csd_ui, btn);  // 只置按压态；动作在释放结算
            csd_band_repaint();
            return true;
        }
        case WM_LBUTTONUP: {
            if (!csd_ui.grab) {
                return false;  // 按压不在标题栏按钮上发起：与普通客户区抬起同路
            }
            const TitleBarGeometry g =
                title_bar_geometry(size.width, tb_style, mode == WindowMode::Maximized, style.resizable);
            const int hovered_now = csd::hit_button(g, lx, ly);
            const int act = csd::consume_press(csd_ui, hovered_now);  // 拖开即取消
            csd_band_repaint();
            if (act != csd::AURORA_CSD_BUTTON_NONE) {
                csd_trigger_button(act);
            }
            return true;
        }
        default:
            return false;
    }
}

auto Win32Host::Impl::register_class() const -> void {
    if (class_registered) {
        return;
    }
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(WNDCLASSEXA);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Impl::wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = AURORA_CLASS_NAME;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    if (bg_brush == nullptr) {
        bg_brush = CreateSolidBrush(RGB(245, 245, 247));  // 浅色擦除刷，消除最大化黑屏
    }
    wc.hbrBackground = bg_brush;
    if (RegisterClassExA(&wc) != 0U) {
        class_registered = true;
    }
}

// ---- DPI：唯一真值源与两处换算 ----
//
// `refresh_scale()` 是宿主内**唯一**读 DPI 的地方，取值实现在可单测的内部头
// `detail/win32_dpi.h`（`read_dpi`）。降级链为：
//   `GetDpiForWindow(hwnd)` → `GetDpiForMonitor(落位显示器)` → `GetDpiForSystem` →
//   `GetDeviceCaps(LOGPIXELSY)` → 96（= 1.0）。
//
// **判据是「取到 > 0 才算成功」，不是「函数指针非空」**：此前降级挂在 `else if`（函数指针为空）
// 上，而 Win10+ 的 `GetDpiForWindow` 恒已导出 ⇒ `GetDpiForSystem` 那一支**结构上不可达**；
// 更糟的是建窗期 `hwnd == nullptr` 时 `GetDpiForWindow(nullptr)` 返回 0，0 被当成有效读数落到
// `dpi > 0 ? dpi/96 : 1.0` ⇒ scale 恒 1.0 ⇒ 请求的逻辑 dp 被原样当物理像素消费（≠100% DPI 上
// 窗口偏小）。现在任一级取到 0 即继续往下一级，且建窗期多出「按落位显示器」这一级。
auto Win32Host::Impl::refresh_scale(const RECT *desired) -> float {
    const detail::DpiReading reading = detail::read_dpi(hwnd, desired, detail::resolve_dpi_api());
    scale = detail::dpi_to_scale(reading.dpi);
    // 拖出影像热点折算的进程级缩放提示：本函数是宿主内唯一写 `scale` 的点，故在此顺带推送
    // （`SystemDragOutBackend::begin` 拿不到发起窗口上下文，理由见 `win32_drag.h` 注记）。
    detail::win32_drag_out_note_scale(scale);
    return scale;
}

// dp ↔ 物理像素的**唯一**两个换算点。宿主内任何地方都不得再裸写 `* scale` / `/ scale`——
// 那样等于把换算复制到各处，某一处漏改就重现 §8.2 那种「帧 / 逻辑 / scale 三方记账发散」。
auto Win32Host::Impl::to_logical(int px, int py) const -> Point {
    return Point{.x = static_cast<float>(px) / scale, .y = static_cast<float>(py) / scale};
}

auto Win32Host::Impl::to_physical(Size dp) const -> Size {
    return Size{.width = dp.width * scale, .height = dp.height * scale};
}

// ---- 窗口过程：仅在最早时机（WM_NCCREATE/WM_CREATE）把 Impl* 存入 GWLP_USERDATA，
//      随后按消息族分发到对应 handle_* 处理函数（创建/输入/尺寸/绘制/关闭 等）。----
auto WINAPI Win32Host::Impl::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
    // NOLINTBEGIN(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
    if (msg == WM_NCCREATE || msg == WM_CREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTA *>(lp);
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        if (msg == WM_NCCREATE) {
            return DefWindowProcA(hwnd, msg, wp, lp);
        }
    }

    auto *self = reinterpret_cast<Impl *>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    // NOLINTEND(*-pro-type-reinterpret-cast, *-no-int-to-ptr)
    if (self == nullptr) {
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
    switch (msg) {
        case WM_NCCALCSIZE:
            return self->handle_nccalcsize(hwnd, wp, lp);
        case WM_NCHITTEST:
            return self->handle_nchittest(hwnd, lp);
        case WM_CANCELMODE:
            // 系统模态（Alt+Tab / 系统菜单弹出）中断指针交互：清装饰按压态并解除捕获，
            // 否则 pressed/grab 残留会让后续指针移动被无限吞噬（按钮永远高亮）。
            if (self->csd_ui.grab || self->csd_ui.pressed_button != csd::AURORA_CSD_BUTTON_NONE) {
                self->csd_ui.pressed_button = csd::AURORA_CSD_BUTTON_NONE;
                self->csd_ui.grab = false;
                ::ReleaseCapture();
                self->csd_band_repaint();
            }
            return 0;
        case WM_CREATE:
            return handle_create();
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            return self->handle_mouse(hwnd, msg, lp);
        case WM_MOUSEWHEEL:
            return self->handle_wheel(hwnd, wp, lp);
        case WM_KEYDOWN:
        case WM_KEYUP:
            return self->handle_key(msg, wp, lp);
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
            return self->handle_syskey(msg, wp, lp);
        case WM_CHAR:
            return self->handle_char(wp);
        case WM_IME_STARTCOMPOSITION:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION:
        case WM_IME_CHAR:
            return self->handle_ime(msg, wp, lp);
        case WM_KILLFOCUS:
            // 焦点交出即清空修饰态：抬起消息可能落到新获得焦点的窗口，本窗口的跟踪器再也收不到
            self->mods.clear();
            return self->handle_ime(msg, wp, lp);
        case WM_SIZE:
            return self->handle_size(hwnd, wp, lp);
        case WM_PAINT:
            return self->handle_paint(hwnd);
        case WM_ACTIVATE:
            return self->handle_activate(wp);
        case WM_DPICHANGED:
            return self->handle_dpi_changed(hwnd, wp, lp);
        case WM_SETTINGCHANGE:
            return self->handle_setting_change(wp, lp);
        case WM_GETMINMAXINFO:
            return self->handle_getminmaxinfo(lp);
        case WM_RENDERFORMAT:
            // 延迟渲染索取：剪贴板此刻由请求方持有，本方不再 OpenClipboard，只提交数据。
            if (self->clipboard != nullptr && detail::win32_clipboard_render_format(hwnd, static_cast<unsigned>(wp))) {
                return 0;
            }
            return DefWindowProcA(hwnd, msg, wp, lp);
        case WM_DESTROYCLIPBOARD:
            detail::win32_clipboard_destroy_clipboard();
            return 0;
        case WM_CLIPBOARDUPDATE:
            detail::win32_clipboard_clipboard_update();
            return 0;
        case WM_CLOSE:
            return self->handle_close();
        case WM_DESTROY:
            return self->handle_destroy();
        case WM_GETOBJECT: {
            const std::optional<LRESULT> answered = self->handle_get_object(wp, lp);
            return answered.has_value() ? *answered : DefWindowProcA(hwnd, msg, wp, lp);
        }
        case WM_COMMAND: {
            // 原生菜单项点击：转发给菜单栏桥；桥只认自己派发的命令 id 区间（其余消息交 DefWindowProc）。
            if (self->menu_bar != nullptr && self->menu_bar->on_command(wp)) {
                return 0;  // 已由原生菜单栏桥消费（菜单项点击的路由在桥内完成）
            }
            return DefWindowProcA(hwnd, msg, wp, lp);
        }
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

// ===== Win32Host 公共 API：全部委托给 pimpl_ =====
Win32Host::Win32Host(int w, int h, const std::string &title, const WindowStyleOptions &style,
                     WindowVisibility visibility)
    : pimpl_(std::make_unique<Impl>(w, h, title, style, visibility)) {}

Win32Host::~Win32Host() = default;

auto Win32Host::set_event_handler(EventHandler h) const -> void { pimpl_->handler = std::move(h); }
auto Win32Host::set_window_state_handler(WindowStateHandler h) const -> void {
    pimpl_->window_state_handler = std::move(h);
}
auto Win32Host::set_window_mode_handler(WindowModeHandler h) const -> void {
    pimpl_->window_mode_handler = std::move(h);
}
auto Win32Host::set_present_request(PresentRequest h) const -> void { pimpl_->present_request = std::move(h); }

auto Win32Host::set_title(const std::string &title) const -> void {
    if (pimpl_->hwnd != nullptr) {
        SetWindowTextA(pimpl_->hwnd, utf8_to_acp(title).c_str());
    }
    pimpl_->title = title;  // 自绘标题栏文字源与系统标题同步更新
}

// ---- 自绘装饰（CSD）公共 API：全部委托给 pimpl_ ----

auto Win32Host::set_title_bar_style(const TitleBarStyle &style) const -> void {
    pimpl_->tb_style = style;
    // 标脏 → 下一帧重绘装饰带（经 Window 的同步重渲染通道；非自绘档无装饰可绘，
    // present_request 仍安全——surface 的 paint_decoration 对未激活档零开销直返）。
    if (pimpl_->present_request) {
        pimpl_->present_request();
    }
}

auto Win32Host::set_window_frame_style(const WindowFrameStyle &style) const -> void {
    pimpl_->frame_style = style;
    // 投影厚度 = 缩放热区带宽：样式变化只重算热区（Win32 无外延 margin 带，
    // 表面尺寸口径不随 margin 变化，故不触发整幅重排）。
    pimpl_->refresh_resize_margin();
    if (pimpl_->frame_style.shadow_enabled && pimpl_->frame_style.shadow_margin_dp > 0 && !pimpl_->dwm_capable) {
        AURORA_LOG_INFO("win32-host", "DWM composition unavailable; shadow margin degraded to 0");
    }
}

auto Win32Host::set_title_bar_icon(const std::shared_ptr<Image> &icon) const -> void {
    pimpl_->tb_icon = icon;
    if (pimpl_->present_request) {
        pimpl_->present_request();
    }
}

auto Win32Host::content_inset() const -> EdgeInsets {
    // 口径与 X11 逐值一致：只报标题栏带高度（top = 栏高 dp，其余 0）；最大化保留栏高，
    // 全屏由共享层归零（揭示条不回流布局）；Auto/ServerSide 档恒零。
    return csd::content_inset(pimpl_->csd_title, pimpl_->tb_style.height, 0, pimpl_->mode);
}

auto Win32Host::paint_decoration(Painter &p) const -> void {
    const Impl &d = *pimpl_;
    if (!d.csd_title || p.data() == nullptr) {
        return;  // 策略未激活 / 缓冲未就绪：零开销直返
    }
    const csd::TitleBarPaintState s = d.decoration_state();
    if (!s.paints_title_bar()) {
        return;  // 全屏默认隐藏标题栏；揭示态由指针悬停顶边置位后重绘
    }
    csd::paint_title_bar(p, s);
}

auto Win32Host::record_client_decoration(DisplayList &dl) const -> bool {
    Impl &d = *pimpl_;
    if (!d.csd_title) {
        return false;  // 无自绘标题栏：无回放内容（Borderless 的阴影由 DWM 合成，不进 DL）
    }
    const csd::TitleBarPaintState s = d.decoration_state();
    if (!s.paints_title_bar()) {
        return false;
    }
    // 独立录制 Painter：调用点在外层 app 帧录制栈之上，二者互不干扰（口径同
    // WaylandSurface::record_client_decoration）。
    d.deco_recorder.record(dl);
    csd::paint_title_bar(d.deco_recorder, s);
    d.deco_recorder.stop();
    return true;
}

[[nodiscard]] auto Win32Host::hwnd() const -> void * { return pimpl_->hwnd; }
[[nodiscard]] auto Win32Host::size() const -> Size { return pimpl_->size; }
[[nodiscard]] auto Win32Host::scale_factor() const -> float { return pimpl_->scale; }
[[nodiscard]] auto Win32Host::should_close() const -> bool { return pimpl_->should_close; }
auto Win32Host::cancel_close() -> void {
    // 已销毁路径拒绝清位：调用方经后置复验走 fail-open（记 WARN、当帧完成回收）。
    if (!pimpl_->window_gone) {
        pimpl_->should_close = false;
    }
}

auto Win32Host::close() const -> void {
    if (pimpl_ == nullptr || pimpl_->hwnd == nullptr || pimpl_->window_gone) {
        return;
    }
    // 与系统关闭钮同路径：WM_CLOSE → handle_close 置 should_close（不 DestroyWindow，
    // 窗口由宿主析构销毁；关闭闸门否决时可经 cancel_close 清位）。
    PostMessageA(pimpl_->hwnd, WM_CLOSE, 0, 0);
}

auto Win32Host::set_fullscreen(bool on) -> void {
    if (pimpl_ == nullptr || pimpl_->hwnd == nullptr) {
        return;
    }
    Impl &d = *pimpl_;
    if (d.fullscreen == on) {
        return;  // 幂等：重复进入/退出不闪动、不冗余上报
    }
    if (on) {
        // 存档还原几何：进入前样式与窗口矩形（退出时原样还原）。
        d.saved_style = static_cast<DWORD>(GetWindowLongPtrA(d.hwnd, GWL_STYLE));
        GetWindowRect(d.hwnd, &d.saved_rect);
        // 枚举窗口所在显示器，取整屏目标矩形（rcMonitor 覆盖任务栏带，达成真全屏）。
        HMONITOR mon = MonitorFromWindow(d.hwnd, MONITOR_DEFAULTTONEAREST);
        RECT target = d.saved_rect;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoA(mon, &mi) != FALSE) {
            target = mi.rcMonitor;
        }
        // Borderless 全屏：去标题/可调边框/系统菜单可见性，转 WS_POPUP 覆盖整屏。
        const DWORD new_style = (d.saved_style | WS_POPUP) & ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME);
        SetWindowLongPtrA(d.hwnd, GWL_STYLE, static_cast<LONG_PTR>(new_style));
        SetWindowPos(d.hwnd, HWND_TOP, target.left, target.top, target.right - target.left, target.bottom - target.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
        d.fullscreen = true;
    } else {
        // 还原样式与几何（不抢前台：HWND_TOPMOST 不用于还原）。
        SetWindowLongPtrA(d.hwnd, GWL_STYLE, static_cast<LONG_PTR>(d.saved_style));
        SetWindowPos(d.hwnd, nullptr, d.saved_rect.left, d.saved_rect.top, d.saved_rect.right - d.saved_rect.left,
                     d.saved_rect.bottom - d.saved_rect.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
        d.fullscreen = false;
    }
    // 定档上报：handle_size 因 fullscreen 标志会收敛到同值，此处显式收口（size 已随 WM_SIZE 更新）。
    const WindowMode want = on ? WindowMode::FullScreen : WindowMode::Normal;
    if (d.mode != want) {
        d.mode = want;
        if (d.window_mode_handler) {
            d.window_mode_handler(want);
        }
        d.update_window_state();
    }
    if (d.present_request) {
        d.present_request();
        ++d.present_count;
    }
}

auto Win32Host::set_window_mode(WindowMode m) -> void {
    if (pimpl_ == nullptr || pimpl_->hwnd == nullptr) {
        return;
    }
    // 非 FullScreen 目标态若当前处于全屏，先退出全屏还原样式/几何，再走各自的 SC_* 通道，
    // 避免全屏样式下 SC_MAXIMIZE/SC_RESTORE 语义错乱（saved_rect 在退出时还原）。
    if (m != WindowMode::FullScreen && pimpl_->fullscreen) {
        set_fullscreen(false);
    }
    // SC_* 是请求语义：结果由 WM_SIZE → handle_size 定档（IsZoomed / SIZE_MINIMIZED）并上报，
    // 与用户操作系统菜单同路径。
    switch (m) {
        case WindowMode::Normal:
            PostMessageA(pimpl_->hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
            break;
        case WindowMode::Maximized:
            PostMessageA(pimpl_->hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
            break;
        case WindowMode::Minimized:
            PostMessageA(pimpl_->hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            break;
        case WindowMode::FullScreen:
            set_fullscreen(true);
            break;
    }
}
[[nodiscard]] auto Win32Host::present_count() const -> int { return pimpl_->present_count; }
[[nodiscard]] auto Win32Host::background_brush() -> void * { return static_cast<void *>(Impl::bg_brush); }

auto Win32Host::poll_platform_events() const -> void {
    MSG msg{};
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE) != 0) {
        if (msg.message == WM_QUIT) {
            pimpl_->should_close = true;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

auto Win32Host::wait_events(double timeout_ms) const -> void {
    if (timeout_ms == 0.0 || pimpl_->should_close) {
        return;  // 无需等待 / 已请求关闭：立即回到循环退出判定
    }
    // 无限等待按 1000ms 分段兜底：即便个别唤醒渠道丢失（如窗口重建后句柄失效），
    // 主循环最迟 1s 自然醒一次重查状态，不死等；空转成本约 1 次/秒，可忽略。
    const double capped = (timeout_ms < 0.0 || timeout_ms > 1000.0) ? 1000.0 : timeout_ms;
    const auto dw = static_cast<DWORD>(std::ceil(capped));
    // QS_ALLINPUT：任意队列消息（含 PostMessage 的 WM_NULL 唤醒）即返回；
    // MWMO_INPUTAVAILABLE：队列里已有未处理消息（上次 Peek 后新到/未抽完）时立即返回，
    // 避免「只等新输入」把已排队消息睡过去。
    MsgWaitForMultipleObjectsEx(0, nullptr, dw, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

auto Win32Host::request_wake() const -> void {
    if (pimpl_->hwnd != nullptr) {
        PostMessageA(pimpl_->hwnd, WM_NULL, 0, 0);  // 线程安全；空消息仅用于打断 wait_events
    }
}

// ---- 父子窗口与模态 ----

auto Win32Host::set_owner(void *owner_hwnd) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    // `GWLP_HWNDPARENT` 改变的是 **owner**（不是子窗口 parent）：子窗恒浮于 owner 之上、
    // 随 owner 最小化、不产生独立任务栏条目。传 nullptr 解除从属关系。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): Win32 要求 HWND 以 LONG_PTR 传入 GWLP_*，属 API 约定
    SetWindowLongPtrA(pimpl_->hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner_hwnd));
}

auto Win32Host::set_enabled(bool on) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    EnableWindow(pimpl_->hwnd, on ? TRUE : FALSE);  // 模态窗口屏蔽其 owner 的输入
}

// ---- z 序、显示器与 DPI ----

auto Win32Host::raise() const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    BringWindowToTop(pimpl_->hwnd);  // 仅提 z 序，不改变激活状态
}

auto Win32Host::focus_window() const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    SetForegroundWindow(pimpl_->hwnd);
    SetFocus(pimpl_->hwnd);
}

auto Win32Host::display_id() const -> int {
    if (pimpl_->hwnd == nullptr) {
        return -1;
    }
    const HMONITOR hmon = MonitorFromWindow(pimpl_->hwnd, MONITOR_DEFAULTTONEAREST);
    if (hmon == nullptr) {
        return -1;
    }
    // 与 `app::Display::id` 同源：`display_win32.cpp` 以 HMONITOR 句柄值作稳定 id。
    // HMONITOR 为不透明句柄，取其句柄值是与 display_win32 的既定契约。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return static_cast<int>(reinterpret_cast<std::intptr_t>(hmon));
}

auto Win32Host::set_scale_change_handler(std::function<void(float)> h) const -> void {
    pimpl_->scale_handler = std::move(h);
}

auto Win32Host::set_os_color_scheme_handler(Surface::OsColorSchemeHandler h) const -> void {
    pimpl_->os_scheme_handler = std::move(h);
}

// ---- 窗口几何（多窗口：几何持久化的读写端）----

auto Win32Host::position() const -> Point {
    if (pimpl_->hwnd == nullptr) {
        return Point{};
    }
    RECT r{};
    if (GetWindowRect(pimpl_->hwnd, &r) == 0) {
        return Point{};
    }
    return Point{.x = static_cast<float>(r.left), .y = static_cast<float>(r.top)};
}

auto Win32Host::set_position(Point p) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    SetWindowPos(pimpl_->hwnd, nullptr, static_cast<int>(std::lround(p.x)), static_cast<int>(std::lround(p.y)), 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

auto Win32Host::set_size(Size s) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    // 逻辑 dp → 物理客户区 → 物理外框：× scale 换算后做非客户区补偿（与构造路径同一
    // 口径），保证 set_size 后客户区尺寸 == 请求的逻辑尺寸。若把逻辑值直接当外框尺寸
    // 传 SetWindowPos，客户区会被 chrome 挤占（标题栏随 DPI 放大时尤甚），几何漂移。
    // 吞框档（CSD）例外：窗口矩形即客户区，零补偿（与构造路径同一助手裁决）。
    const auto win_style = static_cast<DWORD>(GetWindowLongPtrA(pimpl_->hwnd, GWL_STYLE));
    const auto ex_style = static_cast<DWORD>(GetWindowLongPtrA(pimpl_->hwnd, GWL_EXSTYLE));
    const Size win_size = win_rect_size_for_client(pimpl_->to_physical(s), win_style, ex_style,
                                                   GetMenu(pimpl_->hwnd) != nullptr ? TRUE : FALSE,
                                                   pimpl_->csd_title || pimpl_->csd_border);
    SetWindowPos(pimpl_->hwnd, nullptr, 0, 0, static_cast<int>(std::lround(win_size.width)),
                 static_cast<int>(std::lround(win_size.height)), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

auto Win32Host::set_visible(bool on) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    // 幂等：先读 OS 实值，同值不再发第二次 `ShowWindow`——重复 `SW_HIDE` / `SW_SHOWNA` 会各自
    // 带一条 `WM_WINDOWPOSCHANGED`（进而一条多余的同步重渲染），而语义上没有任何东西要变。
    if ((IsWindowVisible(pimpl_->hwnd) != FALSE) == on) {
        return;
    }
    // 显示档取 `SW_SHOWNA`（显示但不激活）：热键呼出面板不该打断用户当前输入，
    // 需要焦点由调用方另调 `focus_window()`（与建窗期 NoActivate 档同口径）。
    ShowWindow(pimpl_->hwnd, on ? SW_SHOWNA : SW_HIDE);
    // 状态经同一条推导上报：隐藏 ⇒ Hidden，显示 ⇒ 按当时 minimized/active 重算。
    pimpl_->update_window_state();
}

auto Win32Host::is_visible() const -> bool { return pimpl_->hwnd != nullptr && IsWindowVisible(pimpl_->hwnd) != FALSE; }

auto Win32Host::set_always_on_top(bool on) const -> void {
    if (pimpl_->hwnd == nullptr) {
        return;
    }
    const bool now = (GetWindowLongPtrA(pimpl_->hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (now == on) {
        return;  // 同值幂等，理由见 `set_visible`
    }
    // `SWP_NOACTIVATE`：置顶属 z 序属性，不该顺带激活窗口；`SWP_NOMOVE | SWP_NOSIZE` 保证
    // 切换不改几何（否则「置顶一下」会把窗口拽回原位或改尺寸）。
    SetWindowPos(pimpl_->hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

auto Win32Host::is_always_on_top() const -> bool {
    return pimpl_->hwnd != nullptr && (GetWindowLongPtrA(pimpl_->hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

}  // namespace aurora

#endif  // AURORA_BACKEND_WIN32
