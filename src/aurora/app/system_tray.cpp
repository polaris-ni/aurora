// system_tray.cpp — 系统托盘实现（公共方法全平台同一份）。
// - AURORA_PLATFORM_WINDOWS：真实 Shell_NotifyIcon + 隐藏消息窗口（见 Impl 方法）。
// - AURORA_PLATFORM_MACOS：NSStatusItem 状态栏项（AppKit 细节在 `detail/macos_tray.cpp`）。
// - 其余平台：SystemTray 所有方法为 no-op（impl_ 恒为 null），仅记录 last_balloon_message。
// 公共方法定义始终编译（避免非平台链接失败）；平台专有代码用内部 #ifdef 隔离。
//
// 注意：Win32 分支的 _WIN32_WINNT / _WIN32_IE 必须在任何 aurora 头文件之前定义
// （见 file_dialog_win32.cpp 注释）。
#include "aurora/core/platform.h"
#ifdef AURORA_PLATFORM_WINDOWS
#ifndef _WIN32_WINNT
// Windows SDK 版本旋钮，不可改名（见 platform.h 例外说明）
// NOLINTNEXTLINE(*-macro-usage, *-reserved-identifier, *-identifier-naming)
#define _WIN32_WINNT 0x0601
#endif
#ifndef _WIN32_IE
// Windows SDK 版本旋钮，不可改名
// NOLINTNEXTLINE(*-macro-usage, *-reserved-identifier, *-identifier-naming)
#define _WIN32_IE 0x0600
#endif
#define WIN32_LEAN_AND_MEAN  // NOLINT(*-identifier-naming): Windows SDK 宏，不可改名
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on
#endif
#include <cstdint>
#include <string>

#include "aurora/app/detail/tray_events.h"
#include "aurora/app/system_tray.h"
#include "aurora/core/log.h"
#include "aurora/core/utf8.h"
#ifdef AURORA_PLATFORM_MACOS
#include "aurora/app/detail/macos_tray.h"
#endif

namespace aurora {

#ifdef AURORA_PLATFORM_WINDOWS
// 内部头里的常量副本必须与 SDK 取值一致，漂移即编译失败（`tray_events.h` 不引 windows.h，无法自证）。
static_assert(internal::AURORA_TRAY_WM_CONTEXTMENU == static_cast<std::uint32_t>(WM_CONTEXTMENU));
static_assert(internal::AURORA_TRAY_WM_LBUTTONUP == static_cast<std::uint32_t>(WM_LBUTTONUP));
static_assert(internal::AURORA_TRAY_WM_LBUTTONDBLCLK == static_cast<std::uint32_t>(WM_LBUTTONDBLCLK));
static_assert(internal::AURORA_TRAY_WM_RBUTTONUP == static_cast<std::uint32_t>(WM_RBUTTONUP));
static_assert(internal::AURORA_TRAY_NIN_SELECT == static_cast<std::uint32_t>(NIN_SELECT));
static_assert(internal::AURORA_TRAY_NIN_KEYSELECT == static_cast<std::uint32_t>(NIN_KEYSELECT));
static_assert(internal::AURORA_TRAY_NIN_BALLOONUSERCLICK == static_cast<std::uint32_t>(NIN_BALLOONUSERCLICK));
#endif

struct SystemTray::Impl {
    SystemTray *owner = nullptr;
#ifdef AURORA_PLATFORM_MACOS
    /// @brief AppKit 状态栏项桥（构造失败时为 null，公共方法据此降级为 no-op）。
    std::unique_ptr<detail::MacOSTrayBridge> bridge;
#endif
#ifdef AURORA_PLATFORM_WINDOWS
    HWND hwnd = nullptr;
    NOTIFYICONDATAW nid{};
    HICON hicon = nullptr;
    bool visible = false;
    bool version4 = false;  ///< NIM_SETVERSION 是否生效：决定回调 lParam 按版本 4 打包值还是旧版整值解读
    UINT taskbar_created = 0;

    static constexpr UINT AURORA_CALLBACK_MAG = WM_APP + 1;

    auto create_window() -> bool;
    void destroy_window();
    auto add_icon() -> bool;
    void remove_icon();
    void update_icon(const std::string &path);
    void update_tip();
    void show_balloon_impl(const std::string &title, const std::string &msg);
    // NOLINTNEXTLINE(modernize-use-trailing-return-type): CALLBACK 调用约定下尾返回类型会改变签名语义
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    /// @brief 递归构建 Win32 HMENU：从 MenuItem 声明式模型转换为原生菜单。
    /// 每个可点击项用 WM_COMMAND (WM_APP+2 + index) 标识，由 show_context_menu 分发。
    static auto build_hmenu(const std::vector<MenuItem> &items, UINT &cmd_id) -> HMENU;
    /// @brief 弹出右键菜单：构建 HMENU → TrackPopupMenu → 分发 WM_COMMAND。
    void show_context_menu() const;
#endif
};

// ---- SystemTray 公共方法（始终定义；无托盘后端的平台上 impl_ 为 null → no-op）----

auto SystemTray::is_supported() -> bool {
#if defined(AURORA_PLATFORM_WINDOWS) || defined(AURORA_PLATFORM_MACOS)
    return true;
#else
    return false;
#endif
}

SystemTray::SystemTray(std::string title, const std::string &icon_path) : tray_title_(std::move(title)) {
#ifdef AURORA_PLATFORM_WINDOWS
    impl_ = std::make_unique<Impl>();
    impl_->owner = this;
    if (impl_->create_window()) {
        impl_->update_icon(icon_path);
        impl_->add_icon();
    }
#elif defined(AURORA_PLATFORM_MACOS)
    impl_ = std::make_unique<Impl>();
    impl_->owner = this;
    impl_->bridge = std::make_unique<detail::MacOSTrayBridge>(tray_title_, icon_path);
    // 捕获 Impl 指针而非 this：Impl 由 unique_ptr 持有，地址在 SystemTray 移动后仍稳定，
    // 回指 owner 由移动构造 / 移动赋值同步。嵌套类可访问私有 fire_activate。
    Impl *self = impl_.get();
    impl_->bridge->set_activate([self] {
        if (self->owner != nullptr) {
            self->owner->fire_activate();
        }
    });
#else
    (void)icon_path;
    // 缺位平台：整套接口是 no-op，建了不会有任何可见结果。打一条一次性诊断，让「托盘没出现」
    // 一眼归因到平台缺位而不是应用代码写错（宿主应先用 `is_supported()` 预判）。
    static bool warned = false;
    if (!warned) {
        warned = true;
        AURORA_LOG_WARN("system_tray",
                        "system tray is not supported on this platform; SystemTray is a no-op "
                        "(query SystemTray::is_supported() first)");
    }
#endif
}

SystemTray::SystemTray(SystemTray &&other) noexcept
    : impl_(std::move(other.impl_)), tray_title_(std::move(other.tray_title_)),
      tray_balloon_msg_(std::move(other.tray_balloon_msg_)), on_activate_cb_(std::move(other.on_activate_cb_)) {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->owner = this;
    }
#elif defined(AURORA_PLATFORM_MACOS)
    if (impl_) {
        impl_->owner = this;  // 激活回调经 Impl 回指 owner，移动后须改指新对象
    }
#endif
}

auto SystemTray::operator=(SystemTray &&other) noexcept -> SystemTray & {
    if (this != &other) {
        impl_ = std::move(other.impl_);
        tray_title_ = std::move(other.tray_title_);
        tray_balloon_msg_ = std::move(other.tray_balloon_msg_);
        on_activate_cb_ = std::move(other.on_activate_cb_);
#ifdef AURORA_PLATFORM_WINDOWS
        if (impl_) {
            impl_->owner = this;
        }
#elif defined(AURORA_PLATFORM_MACOS)
        if (impl_) {
            impl_->owner = this;  // 激活回调经 Impl 回指 owner，移动后须改指新对象
        }
#endif
    }
    return *this;
}

SystemTray::~SystemTray() {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->remove_icon();
        impl_->destroy_window();
        if (impl_->hicon != nullptr) {
            DestroyIcon(impl_->hicon);
        }
    }
#endif
}

void SystemTray::set_title(std::string t) {
    tray_title_ = std::move(t);
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->update_tip();
    }
#elif defined(AURORA_PLATFORM_MACOS)
    if (impl_ && impl_->bridge) {
        impl_->bridge->set_title(tray_title_);
    }
#endif
}

void SystemTray::set_icon(const std::string &path) const {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->update_icon(path);
    }
#elif defined(AURORA_PLATFORM_MACOS)
    if (impl_ && impl_->bridge) {
        impl_->bridge->set_icon(path);
    }
#else
    (void)path;
#endif
}

void SystemTray::show_balloon(const std::string &title, const std::string &msg) {
    tray_balloon_msg_ = msg;
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->show_balloon_impl(title, msg);
    }
#elif defined(AURORA_PLATFORM_MACOS)
    // macOS 无「托盘气泡」：以系统通知等价表达（标题 + 正文）。
    if (impl_ && impl_->bridge) {
        impl_->bridge->show_notification(title, msg);
    }
#else
    (void)title;
#endif
}

void SystemTray::show() const {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->add_icon();
    }
#elif defined(AURORA_PLATFORM_MACOS)
    if (impl_ && impl_->bridge) {
        impl_->bridge->show();
    }
#endif
}

void SystemTray::hide() const {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_) {
        impl_->remove_icon();
    }
#elif defined(AURORA_PLATFORM_MACOS)
    if (impl_ && impl_->bridge) {
        impl_->bridge->hide();
    }
#endif
}

void SystemTray::on_activate(std::function<void()> cb) { on_activate_cb_ = std::move(cb); }

void SystemTray::set_context_menu(std::vector<MenuItem> items) {
    context_menu_items_ = std::move(items);
#ifdef AURORA_PLATFORM_MACOS
    if (impl_ && impl_->bridge) {
        impl_->bridge->set_menu(context_menu_items_);  // 整体替换；空列表卸下菜单、恢复点击激活
    }
#endif
}

namespace {

/// @brief 递归把持词条源的托盘菜单项按给定目录 / locale 解析为展示文案。
auto resolve_tray_items(std::vector<MenuItem> &items, const MessageCatalog &catalog, const Locale &locale) -> void {
    for (auto &item : items) {
        if (item.has_label_source) {
            item.label = item.label_source.resolve(&catalog, locale);
        }
        resolve_tray_items(item.children, catalog, locale);
    }
}

}  // namespace

void SystemTray::set_context_menu(std::vector<MenuItem> items, const MessageCatalog &catalog, const Locale &locale) {
    // 投影时解析：持词条源的项按给定 locale 落成 label 后再走同一存储路径（托盘菜单无布局期可刷新）。
    resolve_tray_items(items, catalog, locale);
    set_context_menu(std::move(items));
}

#ifdef AURORA_PLATFORM_WINDOWS
// 【豁免说明】Win32 托盘接线：句柄/字符串按字节搬运，且须以 reinterpret_cast 在 WCHAR 与
// char、LPARAM 与指针之间往返，C 数组变址与联合体赋值同样是 API 形状所定 —— 逐点抑制不成
// 比例，故按区间豁免。名单 = 去掉本区间后 clang-tidy 实测报出的检查集（通配写法已用探针
// 验证为「按名匹配」，不会退化成豁免一切，盲点记录见 codespec/CODING_STANDARDS.md §5.2）。
// NOLINTBEGIN(*-pro-bounds-*, *-pro-type-*, performance-no-int-to-ptr)

auto SystemTray::Impl::create_window() -> bool {
    static constexpr auto AURORA_TRAY_CLASS = L"AuroraSystemTrayClass";
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &SystemTray::Impl::wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = AURORA_TRAY_CLASS;
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            AURORA_LOG_WARN("system_tray", "RegisterClassExW failed");
        }
        registered = true;
    }
    hwnd = CreateWindowExW(0, AURORA_TRAY_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                           this);
    if (hwnd == nullptr) {
        AURORA_LOG_WARN("system_tray", "CreateWindowExW(HWND_MESSAGE) failed");
        return false;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    return true;
}

void SystemTray::Impl::destroy_window() {
    if (hwnd != nullptr) {
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }
}

auto SystemTray::Impl::add_icon() -> bool {
    if (hwnd == nullptr) {
        return false;
    }
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = hwnd;
    nid.uID = internal::AURORA_TRAY_ICON_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = AURORA_CALLBACK_MAG;
    nid.hIcon = (hicon != nullptr) ? hicon : LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    nid.uVersion = NOTIFYICON_VERSION_4;
    update_tip();
    const BOOL ok = Shell_NotifyIconW(NIM_ADD, &nid);
    if (ok != 0) {
        version4 = Shell_NotifyIconW(NIM_SETVERSION, &nid) != FALSE;
        visible = true;
    } else {
        AURORA_LOG_WARN("system_tray", "Shell_NotifyIconW(NIM_ADD) failed (possibly no shell session)");
    }
    return ok != FALSE;
}

void SystemTray::Impl::remove_icon() {
    if ((hwnd != nullptr) && visible) {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        visible = false;
    }
}

void SystemTray::Impl::update_tip() {
    if (hwnd == nullptr) {
        return;
    }
    const std::wstring tip = aurora::internal::utf8_to_wstr((owner != nullptr) ? owner->tray_title_ : std::string{});
    constexpr size_t k_max = (sizeof(nid.szTip) / sizeof(wchar_t)) - 1;
    // 有界拷贝，避免 wcsncpy 的 MSVC 弃用告警；保证以 null 结尾。
    const wchar_t *src = tip.c_str();
    size_t i = 0;
    for (; i < k_max && src[i] != L'\0'; ++i) {
        nid.szTip[i] = src[i];
    }
    nid.szTip[i] = L'\0';
    if (visible) {
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

void SystemTray::Impl::update_icon(const std::string &path) {
    if (hicon != nullptr) {
        DestroyIcon(hicon);
        hicon = nullptr;
    }
    if (!path.empty()) {
        hicon = static_cast<HICON>(LoadImageW(nullptr, aurora::internal::utf8_to_wstr(path).c_str(), IMAGE_ICON, 0, 0,
                                              LR_LOADFROMFILE | LR_DEFAULTSIZE));
    }
    if (visible) {
        nid.hIcon = (hicon != nullptr) ? hicon : LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

void SystemTray::Impl::show_balloon_impl(const std::string &title, const std::string &msg) {
    if (hwnd == nullptr) {
        return;
    }
    const std::wstring wtitle = aurora::internal::utf8_to_wstr(title);
    const std::wstring wmsg = aurora::internal::utf8_to_wstr(msg);
    constexpr size_t k_max_title = (sizeof(nid.szInfoTitle) / sizeof(wchar_t)) - 1;
    constexpr size_t k_max_msg = (sizeof(nid.szInfo) / sizeof(wchar_t)) - 1;
    // 有界拷贝，避免 wcsncpy 的 MSVC 弃用告警；保证以 null 结尾。
    const wchar_t *ts = wtitle.c_str();
    size_t it = 0;
    for (; it < k_max_title && ts[it] != L'\0'; ++it) {
        nid.szInfoTitle[it] = ts[it];
    }
    nid.szInfoTitle[it] = L'\0';
    const wchar_t *ms = wmsg.c_str();
    size_t im = 0;
    for (; im < k_max_msg && ms[im] != L'\0'; ++im) {
        nid.szInfo[im] = ms[im];
    }
    nid.szInfo[im] = L'\0';
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout = 0;  // 0 → 系统默认超时
    if (visible) {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    } else {
        add_icon();
    }
}

// NOLINTNEXTLINE(modernize-use-trailing-return-type): CALLBACK 调用约定下尾返回类型会改变签名语义
LRESULT CALLBACK SystemTray::Impl::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *impl = reinterpret_cast<SystemTray::Impl *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == SystemTray::Impl::AURORA_CALLBACK_MAG) {
        if (impl != nullptr) {
            // lParam 有两种编码（版本 4 打包 / 旧版整值），见 `detail/tray_events.h`。
            const auto ev = internal::classify_tray_callback(static_cast<std::uint32_t>(LOWORD(lp)),
                                                             static_cast<std::uint32_t>(HIWORD(lp)), impl->version4);
            if (ev.context_menu) {
                impl->show_context_menu();
            } else if (ev.activate) {
                impl->owner->fire_activate();
            }
        }
        return 0;
    }
    if ((impl != nullptr) && (impl->taskbar_created != 0U) && msg == impl->taskbar_created) {
        impl->add_icon();  // 资源管理器重启后重新添加图标
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

auto SystemTray::Impl::build_hmenu(const std::vector<MenuItem> &items, UINT &cmd_id) -> HMENU {
    const HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return nullptr;
    }
    for (const auto &item : items) {
        if (item.separator) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        UINT flags = MF_STRING;
        if (!item.enabled) {
            flags |= MF_GRAYED;
        }
        if (item.checkable) {
            flags |= (item.checked ? MF_CHECKED : MF_UNCHECKED);
        }
        if (item.is_submenu()) {
            const HMENU sub = build_hmenu(item.children, cmd_id);
            const std::wstring wlabel = aurora::internal::utf8_to_wstr(item.label);
            AppendMenuW(menu, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(sub), wlabel.c_str());
        } else {
            const std::wstring wlabel = aurora::internal::utf8_to_wstr(item.label);
            AppendMenuW(menu, flags, cmd_id, wlabel.c_str());
        }
        ++cmd_id;
    }
    return menu;
}

void SystemTray::Impl::show_context_menu() const {
    if ((hwnd == nullptr) || (owner == nullptr) || owner->context_menu_items_.empty()) {
        return;
    }

    // 扁平化菜单项以便按 cmd_id 索引回调
    std::vector<const MenuItem *> flat;
    std::function<void(const std::vector<MenuItem> &)> flatten;
    flatten = [&](const std::vector<MenuItem> &items) -> void {
        for (const auto &item : items) {
            if (item.separator) {
                continue;
            }
            if (item.is_submenu()) {
                flatten(item.children);
            } else {
                flat.push_back(&item);
            }
        }
    };
    flatten(owner->context_menu_items_);

    UINT cmd_id = WM_APP + 2;
    const HMENU menu = build_hmenu(owner->context_menu_items_, cmd_id);
    if (menu == nullptr) {
        return;
    }

    // TrackPopupMenu 需要屏幕坐标
    POINT pt{};
    GetCursorPos(&pt);

    // 必要：让菜单在失去焦点后正确关闭
    SetForegroundWindow(hwnd);
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);  // 修复已知 TrackPopupMenu 焦点问题

    DestroyMenu(menu);

    // 分发点击回调
    if (cmd >= WM_APP + 2) {
        const auto idx = static_cast<std::size_t>(cmd - WM_APP - 2);
        if (idx < flat.size() && flat[idx]->on_click) {
            flat[idx]->on_click();
        }
    }
}

#endif  // AURORA_PLATFORM_WINDOWS
// NOLINTEND(*-pro-bounds-*, *-pro-type-*, performance-no-int-to-ptr)

}  // namespace aurora
