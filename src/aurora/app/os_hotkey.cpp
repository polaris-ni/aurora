// os_hotkey.cpp — OS 级全局热键注册表。
// - AURORA_PLATFORM_WINDOWS：`RegisterHotKey` / `UnregisterHotKey` + 隐藏消息窗口接 `WM_HOTKEY`。
// - AURORA_PLATFORM_MACOS：Carbon `RegisterEventHotKey` + 应用事件目标上的
//   `kEventHotKeyPressed` 处理器（签名 + 进程内 ID 路由回注册表队列）。
// - Linux + AURORA_BACKEND_X11：自开一条 X 连接，`XGrabKey` 在根窗口上抓组合（含锁定态变体），
//   命中在泵里读成 `KeyPress` 后只入队；与任何 `Surface` 的连接无关（同 Win32 自持隐藏窗口、
//   macOS 自挂事件目标的形态）。
// - 其它平台（Wayland / GLFW / WASM 等）：`enabled()` 恒 false，`add()` 恒返回
//   `OsHotkeyRegisterFailed`，`remove()` 恒 false——降级是显式失败，不是静默 no-op。
// 与 `system_tray.cpp` 同口径：公共方法在所有目标上都定义，平台专有代码用内部
// #ifdef（只用 `AURORA_PLATFORM_*` / `AURORA_BACKEND_*`，不写原生平台宏，见 core/platform.h）。
//
// 命中不就地回调：`WM_HOTKEY` 到达时只把 ID 推入队列，等帧循环调 `drain_pending()` 再执行动作。
// 消息泵内重入用户回调（重建页面 / 触发重排）会撞上半途的布局状态，故一律排队。
#include "aurora/app/os_hotkey.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/detail/platform_shell_win32.h"
#ifdef AURORA_PLATFORM_MACOS
#include "aurora/app/detail/macos_hotkey.h"
#endif
#include "aurora/core/log.h"
#include "aurora/core/platform.h"
#include "aurora/core/result.h"

// X11 后端的门控：平台宏 ∧ 后端宏（与 `detail/x11_modifiers.h` 同款）。后端关闭时本 TU
// 不得引入任何 X11 依赖，故此处只算一个布尔，不做包含。
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
// NOLINTNEXTLINE(*-macro-usage)
#define AURORA_OS_HOTKEY_X11 1
#endif

#ifdef AURORA_OS_HOTKEY_X11
#include "aurora/event/event.h"
#include "aurora/event/keycode.h"
#include "aurora/window/detail/x11_modifiers.h"
#include "aurora/window/keysym_map.h"

// aurora 头必须先于 Xlib：Xlib 会把 None / Bool / Status / True / False 定义成宏，先包含会污染
// aurora 的枚举与类型名。本 TU 只用 Xlib 的少量符号，取值后立即解除这些通用词宏。
#include <X11/Xlib.h>

#undef None
#undef Bool
#undef Status
#undef True
#undef False
#endif

#ifdef AURORA_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming): Windows SDK 宏，不可改名
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
// clang-format on
#endif

#ifdef AURORA_PLATFORM_MACOS
// Carbon 热键 API 自 10.8 起标记 deprecated，但仍是唯一无需辅助功能授权、可注册系统级
// 热键的公开入口（`NSEvent` 全局监听需要用户授予辅助功能权限）。本 TU 内局部豁免。
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
// clang-format off
#include <Carbon/Carbon.h>
// clang-format on
#endif

#ifdef AURORA_ENABLE_DEBUG
// NOLINTNEXTLINE(*-macro-usage)
#define AURORA_OS_HOTKEY_TEST_BACKEND 1
#endif

namespace aurora {

namespace {

/// @brief 进程内 inert 后端状态（test-only）：激活时 add/remove 全部走内存，不触碰 OS。
struct TestBackendState {
    bool active = false;  ///< 后端是否已安装
    bool supported = false;  ///< 模拟的平台支持位（`enabled()` 的返回值）
};

/// @brief 进程唯一后端实例（函数内 static，规避静态初始化顺序问题）。
[[nodiscard]] auto test_backend() -> TestBackendState & {
    static TestBackendState state;
    return state;
}

#ifdef AURORA_OS_HOTKEY_X11
/// @brief 本机是否连得上 X server（进程内探测，只缓存成功）。
///
/// 为什么探测：`enabled()` 的语义是「应用先查询再降级」。只看编译期后端宏会把「编了 X11 但
/// 当前会话没有 X」（纯 Wayland 且无 XWayland、或无桌面会话）报成可用，应用便不会降级，
/// 直到 `add()` 失败才发现——与 `X11Surface` 能力位「未接线的方向不预先声称」同一口径。
///
/// 探测开一条连接后立即关掉，不驻留。缓存形态取「函数局部 bool + 访问前判」而非 lambda
/// 初始化的 `static const bool`（同 `macos_clipboard_ensure_registered` 的口径）：只钉住成功，
/// 连不上时下次调用重试——X server 可能晚于进程起来（嵌套合成器 / 会话逐步就绪），把失败态
/// 粘在 static 上会让后端永久停用。
[[nodiscard]] auto x11_display_reachable() -> bool {
    static bool reachable = false;
    if (!reachable) {
        Display *const dpy = XOpenDisplay(nullptr);
        if (dpy != nullptr) {
            XCloseDisplay(dpy);
            reachable = true;
        }
    }
    return reachable;
}
#endif

/// @brief 本平台的 OS 级全局热键后端是否可用（inert 后端激活时以其模拟值为准）。
[[nodiscard]] auto platform_supported() -> bool {
    if (test_backend().active) {
        return test_backend().supported;
    }
#ifdef AURORA_OS_HOTKEY_X11
    return x11_display_reachable();
#elif defined(AURORA_PLATFORM_WINDOWS) || defined(AURORA_PLATFORM_MACOS)
    return true;
#else
    return false;
#endif
}

/// @brief 组装注册失败错误（`detail` 说明具体成因，供诊断与日志）。
/// @param detail 人类可读的失败成因（ASCII）。
/// @return 带 `OsHotkeyRegisterFailed` 码的结构化错误。
[[nodiscard]] auto register_error(const std::string &detail) -> Error {
    return make_error(ErrorCode::OsHotkeyRegisterFailed, ErrorParams{{"detail", detail}});
}

/// @brief 分配下一个进程内唯一的热键 ID（自 1 起；0 保留为无效句柄）。
[[nodiscard]] auto next_hotkey_id() -> std::uint32_t {
    static std::uint32_t counter = 0;
    ++counter;
    return counter;
}

#ifdef AURORA_PLATFORM_WINDOWS
/// @brief `KeyCode` → Win32 虚拟键码（VK_*）的反向映射。
///
/// 反向表未收录在既有代码里（`window/win32_host.cpp` 只有 VK→KeyCode 的 `from_win32_vk`），
/// 故在此自建，并保持与其逐键互逆。
/// @param key 逻辑键码。
/// @return 对应的虚拟键码；无法映射（含 `Unknown` 与修饰键）时为 0（VK 0 不是合法键）。
[[nodiscard]] auto to_win32_vk(KeyCode key) -> int {
    if ((key >= KeyCode::A) && (key <= KeyCode::Z)) {
        return 'A' + (static_cast<int>(key) - static_cast<int>(KeyCode::A));
    }
    if ((key >= KeyCode::D0) && (key <= KeyCode::D9)) {
        return '0' + (static_cast<int>(key) - static_cast<int>(KeyCode::D0));
    }
    if ((key >= KeyCode::F1) && (key <= KeyCode::F12)) {
        return VK_F1 + (static_cast<int>(key) - static_cast<int>(KeyCode::F1));
    }
    switch (key) {
        case KeyCode::Enter:
            return VK_RETURN;
        case KeyCode::Escape:
            return VK_ESCAPE;
        case KeyCode::Tab:
            return VK_TAB;
        case KeyCode::Backspace:
            return VK_BACK;
        case KeyCode::Delete:
            return VK_DELETE;
        case KeyCode::Space:
            return VK_SPACE;
        case KeyCode::ArrowLeft:
            return VK_LEFT;
        case KeyCode::ArrowRight:
            return VK_RIGHT;
        case KeyCode::ArrowUp:
            return VK_UP;
        case KeyCode::ArrowDown:
            return VK_DOWN;
        case KeyCode::Home:
            return VK_HOME;
        case KeyCode::End:
            return VK_END;
        case KeyCode::PageUp:
            return VK_PRIOR;
        case KeyCode::PageDown:
            return VK_NEXT;
        case KeyCode::Minus:
            return VK_OEM_MINUS;
        case KeyCode::Equal:
            return VK_OEM_PLUS;
        case KeyCode::Semicolon:
            return VK_OEM_1;
        case KeyCode::Quote:
            return VK_OEM_7;
        case KeyCode::Comma:
            return VK_OEM_COMMA;
        case KeyCode::Period:
            return VK_OEM_PERIOD;
        case KeyCode::Slash:
            return VK_OEM_2;
        case KeyCode::Backquote:
            return VK_OEM_3;
        case KeyCode::LeftBracket:
            return VK_OEM_4;
        case KeyCode::RightBracket:
            return VK_OEM_6;
        case KeyCode::Backslash:
            return VK_OEM_5;
        default:
            // 修饰键（Shift/Control/Alt/Meta）不能作热键主键：OS 侧它们只作修饰位。
            return 0;
    }
}

/// @brief 修饰键位掩码 → `RegisterHotKey` 的 `fsModifiers`。
/// @param mods 修饰键位掩码。
/// @return MOD_* 位组合（无修饰键时为 0，但 OS 不允许纯主键热键，由调用方拦截）。
[[nodiscard]] auto to_win32_modifiers(ModifierKey mods) -> UINT {
    UINT out = 0;
    if ((mods & ModifierKey::Control) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= MOD_CONTROL;
    }
    if ((mods & ModifierKey::Shift) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= MOD_SHIFT;
    }
    if ((mods & ModifierKey::Alt) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= MOD_ALT;
    }
    if ((mods & ModifierKey::Meta) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= MOD_WIN;
    }
    return out;
}
#endif

#ifdef AURORA_PLATFORM_MACOS
/// @brief 无法映射到 Carbon 虚拟键码时的哨兵值（Carbon 键码是 UInt16 空间）。
constexpr std::uint32_t AURORA_INVALID_MAC_VIRTUAL_KEY = 0xFFFFFFFFU;

/// @brief `KeyCode` → Carbon 虚拟键码（`kVK_*`）的反向映射。
///
/// 与 `window/detail/macos_keymap.h` 的正向表逐键互逆（同一批物理键位；该头是 Surface 事件
/// 翻译用的，不能在这里反向遍历）。未收录的主键（媒体键、F13+ 等）返回哨兵值。
/// @param key 逻辑键码。
/// @return Carbon 虚拟键码；无法映射（含 `Unknown` 与修饰键）时为 `AURORA_INVALID_MAC_VIRTUAL_KEY`。
[[nodiscard]] auto to_macos_virtual_key(KeyCode key) -> std::uint32_t {
    if ((key >= KeyCode::A) && (key <= KeyCode::Z)) {
        switch (key) {
            case KeyCode::A:
                return kVK_ANSI_A;
            case KeyCode::B:
                return kVK_ANSI_B;
            case KeyCode::C:
                return kVK_ANSI_C;
            case KeyCode::D:
                return kVK_ANSI_D;
            case KeyCode::E:
                return kVK_ANSI_E;
            case KeyCode::F:
                return kVK_ANSI_F;
            case KeyCode::G:
                return kVK_ANSI_G;
            case KeyCode::H:
                return kVK_ANSI_H;
            case KeyCode::I:
                return kVK_ANSI_I;
            case KeyCode::J:
                return kVK_ANSI_J;
            case KeyCode::K:
                return kVK_ANSI_K;
            case KeyCode::L:
                return kVK_ANSI_L;
            case KeyCode::M:
                return kVK_ANSI_M;
            case KeyCode::N:
                return kVK_ANSI_N;
            case KeyCode::O:
                return kVK_ANSI_O;
            case KeyCode::P:
                return kVK_ANSI_P;
            case KeyCode::Q:
                return kVK_ANSI_Q;
            case KeyCode::R:
                return kVK_ANSI_R;
            case KeyCode::S:
                return kVK_ANSI_S;
            case KeyCode::T:
                return kVK_ANSI_T;
            case KeyCode::U:
                return kVK_ANSI_U;
            case KeyCode::V:
                return kVK_ANSI_V;
            case KeyCode::W:
                return kVK_ANSI_W;
            case KeyCode::X:
                return kVK_ANSI_X;
            case KeyCode::Y:
                return kVK_ANSI_Y;
            case KeyCode::Z:
                return kVK_ANSI_Z;
            default:
                break;
        }
    }
    if ((key >= KeyCode::D0) && (key <= KeyCode::D9)) {
        switch (key) {
            case KeyCode::D0:
                return kVK_ANSI_0;
            case KeyCode::D1:
                return kVK_ANSI_1;
            case KeyCode::D2:
                return kVK_ANSI_2;
            case KeyCode::D3:
                return kVK_ANSI_3;
            case KeyCode::D4:
                return kVK_ANSI_4;
            case KeyCode::D5:
                return kVK_ANSI_5;
            case KeyCode::D6:
                return kVK_ANSI_6;
            case KeyCode::D7:
                return kVK_ANSI_7;
            case KeyCode::D8:
                return kVK_ANSI_8;
            case KeyCode::D9:
                return kVK_ANSI_9;
            default:
                break;
        }
    }
    if ((key >= KeyCode::F1) && (key <= KeyCode::F12)) {
        return kVK_F1 + (static_cast<std::uint32_t>(key) - static_cast<std::uint32_t>(KeyCode::F1));
    }
    switch (key) {
        case KeyCode::Enter:
            return kVK_Return;
        case KeyCode::Escape:
            return kVK_Escape;
        case KeyCode::Tab:
            return kVK_Tab;
        case KeyCode::Backspace:
            return kVK_Delete;
        case KeyCode::Delete:
            return kVK_ForwardDelete;
        case KeyCode::Space:
            return kVK_Space;
        case KeyCode::ArrowLeft:
            return kVK_LeftArrow;
        case KeyCode::ArrowRight:
            return kVK_RightArrow;
        case KeyCode::ArrowUp:
            return kVK_UpArrow;
        case KeyCode::ArrowDown:
            return kVK_DownArrow;
        case KeyCode::Home:
            return kVK_Home;
        case KeyCode::End:
            return kVK_End;
        case KeyCode::PageUp:
            return kVK_PageUp;
        case KeyCode::PageDown:
            return kVK_PageDown;
        case KeyCode::Minus:
            return kVK_ANSI_Minus;
        case KeyCode::Equal:
            return kVK_ANSI_Equal;
        case KeyCode::Semicolon:
            return kVK_ANSI_Semicolon;
        case KeyCode::Quote:
            return kVK_ANSI_Quote;
        case KeyCode::Comma:
            return kVK_ANSI_Comma;
        case KeyCode::Period:
            return kVK_ANSI_Period;
        case KeyCode::Slash:
            return kVK_ANSI_Slash;
        case KeyCode::Backquote:
            return kVK_ANSI_Grave;
        case KeyCode::LeftBracket:
            return kVK_ANSI_LeftBracket;
        case KeyCode::RightBracket:
            return kVK_ANSI_RightBracket;
        case KeyCode::Backslash:
            return kVK_ANSI_Backslash;
        case KeyCode::Keypad0:
            return kVK_ANSI_Keypad0;
        case KeyCode::Keypad1:
            return kVK_ANSI_Keypad1;
        case KeyCode::Keypad2:
            return kVK_ANSI_Keypad2;
        case KeyCode::Keypad3:
            return kVK_ANSI_Keypad3;
        case KeyCode::Keypad4:
            return kVK_ANSI_Keypad4;
        case KeyCode::Keypad5:
            return kVK_ANSI_Keypad5;
        case KeyCode::Keypad6:
            return kVK_ANSI_Keypad6;
        case KeyCode::Keypad7:
            return kVK_ANSI_Keypad7;
        case KeyCode::Keypad8:
            return kVK_ANSI_Keypad8;
        case KeyCode::Keypad9:
            return kVK_ANSI_Keypad9;
        case KeyCode::KeypadDecimal:
            return kVK_ANSI_KeypadDecimal;
        case KeyCode::KeypadMultiply:
            return kVK_ANSI_KeypadMultiply;
        case KeyCode::KeypadAdd:
            return kVK_ANSI_KeypadPlus;
        case KeyCode::KeypadDivide:
            return kVK_ANSI_KeypadDivide;
        case KeyCode::KeypadSubtract:
            return kVK_ANSI_KeypadMinus;
        default:
            // 修饰键（Shift/Control/Alt/Meta）不能作热键主键；未知键不猜近义键。
            return AURORA_INVALID_MAC_VIRTUAL_KEY;
    }
}

/// @brief 修饰键位掩码 → Carbon 的 `RegisterEventHotKey` 修饰位。
/// @param mods 修饰键位掩码。
/// @return `cmdKey` / `shiftKey` / `optionKey` / `controlKey` 的并集（无修饰键时为 0）。
[[nodiscard]] auto to_macos_modifiers(ModifierKey mods) -> std::uint32_t {
    std::uint32_t out = 0;
    if ((mods & ModifierKey::Control) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= controlKey;
    }
    if ((mods & ModifierKey::Shift) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= shiftKey;
    }
    if ((mods & ModifierKey::Alt) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= optionKey;
    }
    if ((mods & ModifierKey::Meta) != 0) {  // NOLINT(*-redundant-parentheses)
        out |= cmdKey;
    }
    return out;
}

/// @brief 一条进程级 Carbon 热键绑定：系统热键引用 + 命中时回送注册表的中继。
struct MacHotkeyBinding {
    std::uint32_t id = 0;  ///< 进程内热键 ID（与 EventHotKeyID.id 同值）
    EventHotKeyRef ref = nullptr;  ///< `RegisterEventHotKey` 返回的引用
    std::function<bool(std::uint32_t)> sink;  ///< 命中时把 ID 交回所属注册表（只入队）
};

/// @brief 进程级绑定表（Carbon 事件处理器是进程级回调，只能经此路由回各个注册表）。
[[nodiscard]] auto mac_hotkey_bindings() -> std::vector<MacHotkeyBinding> & {
    static std::vector<MacHotkeyBinding> bindings;
    return bindings;
}

/// @brief Carbon `kEventHotKeyPressed` 处理器：按签名 + ID 找到绑定并入队。
/// @param event 事件引用。
/// @return 命中本库绑定时 `noErr`；否则 `eventNotHandledErr` 交回系统。
auto mac_hotkey_event_handler(EventHandlerCallRef /*call_ref*/, EventRef event, void * /*user_data*/) -> OSStatus {
    EventHotKeyID hotkey{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(hotkey), nullptr,
                          &hotkey) != noErr) {
        return eventNotHandledErr;
    }
    if (hotkey.signature != static_cast<OSType>(detail::AURORA_MACOS_HOTKEY_SIGNATURE)) {
        return eventNotHandledErr;
    }
    for (const auto &binding : mac_hotkey_bindings()) {
        if (binding.id == hotkey.id) {
            (void)binding.sink(hotkey.id);
            return noErr;
        }
    }
    return eventNotHandledErr;
}

/// @brief 首次注册热键时把处理器装到应用事件目标（进程级只装一次）。
auto ensure_mac_hotkey_handler() -> void {
    static bool installed = false;
    if (installed) {
        return;
    }
    static EventHandlerUPP handler_upp = nullptr;
    handler_upp = NewEventHandlerUPP(&mac_hotkey_event_handler);
    const EventTypeSpec type{.eventClass = kEventClassKeyboard, .eventKind = kEventHotKeyPressed};
    EventHandlerRef handler_ref = nullptr;
    const OSStatus status = InstallApplicationEventHandler(handler_upp, 1, &type, nullptr, &handler_ref);
    if (status != noErr) {
        AURORA_LOG_WARN("hotkey", "InstallApplicationEventHandler(kEventHotKeyPressed) failed, status=", status);
        return;
    }
    installed = true;
}
#endif

#ifdef AURORA_OS_HOTKEY_X11
/// @brief 抓键时要覆盖的锁定态变体（无 / CapsLock / NumLock / 两者）。
///
/// X 的被动抓取按修饰态**精确匹配**激活：只抓裸组合时，NumLock 或 CapsLock 开着的那一半
/// 时间热键静默失效。四个变体是把「锁定态不影响命中」这条应用侧语义落到 X 协议上的唯一办法。
constexpr std::array<unsigned int, 4> AURORA_X11_LOCK_VARIANTS = {
    0U,
    detail::x11_state_mask::AURORA_LOCK_MASK,
    detail::x11_state_mask::AURORA_MOD2_MASK,
    detail::x11_state_mask::AURORA_LOCK_MASK | detail::x11_state_mask::AURORA_MOD2_MASK,
};

/// @brief 抓键期间的 X 异步错误暂存槽（`XGrabKey` 被拒只能经错误处理器观测）。
auto x11_grab_error_slot() -> int & {
    static int code = 0;
    return code;
}

/// @brief 抓键期间装上的错误处理器：只记录错误码。
///
/// 必须装：Xlib 的默认处理器对协议错误直接终止进程，一条被别的客户端占住的组合足以让
/// `add()` 变成进程级崩溃。
///
/// 作用域说明：`XSetErrorHandler` 是进程级设置（没有 per-display 形态），故只在「自有连接 +
/// 紧随其后的 `XSync`」这一窄窗口内生效并立即还原。该连接上除这几条 `XGrabKey` 没有别的
/// 请求，窗口期内观察到的错误必属于它。
auto x11_grab_error_handler([[maybe_unused]] Display *display, XErrorEvent *event) -> int {
    x11_grab_error_slot() = (event == nullptr) ? 0 : static_cast<int>(event->error_code);
    return 0;  // 吞掉：成败由调用方读槽判定
}
#endif

}  // namespace

struct OsHotkeyRegistry::Impl {
    /// @brief 一条已注册热键：ID + 组合 + 动作。
    struct Entry {
        std::uint32_t id = 0;  ///< 热键 ID（进程内唯一，自 1 起）
        KeyCombo combo;  ///< 注册的键组合
        std::function<void()> action;  ///< 命中时执行的动作（可空）
    };

    std::vector<Entry> entries;  ///< 已注册热键（按注册序）
    std::vector<std::uint32_t> pending;  ///< 已命中、待帧循环排空的 ID（单线程，无锁）
    std::uint32_t hook_id = 0;  ///< 挂在隐藏消息窗口上的钩子 ID（0 = 未挂上）

#ifdef AURORA_OS_HOTKEY_X11
    /// @brief 一条已抓的组合（注销时按原 keycode + 修饰态逐个 `XUngrabKey`）。
    struct X11Grab {
        std::uint32_t id = 0;  ///< 热键 ID
        unsigned int keycode = 0;  ///< `XKeysymToKeycode` 换算出的物理键码
        unsigned int mods = 0;  ///< `mods_to_x11_state` 产出的修饰态（不含锁定态变体）
    };

    Display *dpy = nullptr;  ///< 自有的 X 连接（首次注册时懒打开；与任何 Surface 的连接无关）
    Window root = 0;  ///< 抓键的根窗口（`DefaultRootWindow`）
    std::vector<X11Grab> grabs;  ///< 已抓的组合（按注册序）

    /// @brief 懒打开自有 X 连接并缓存根窗口。
    /// @return 连接可用时为 `true`（打不开时保留 `dpy == nullptr`，下次注册会重试）。
    auto ensure_display() -> bool;
#endif

    /// @brief 把热键注册到 OS（inert 后端激活时调用方不走到这里）。
    /// @param id 待注册的热键 ID（同时是 `WM_HOTKEY` 的 wParam / Carbon `EventHotKeyID.id`）。
    /// @param combo 键组合。
    /// @return 注册成功为真。
    auto register_native(std::uint32_t id, const KeyCombo &combo) -> bool;
    /// @brief 从 OS 注销热键（与 `register_native` 成对）。
    /// @param id 热键 ID。
    auto unregister_native(std::uint32_t id) -> void;

    /// @brief 取走平台侧已到达的命中，只入队、不执行动作（`drain_pending()` 在排空前调用）。
    ///
    /// X11 之前，命中由系统主动投递（Win32 消息钩子 / Carbon 事件处理器），本函数无事可做；
    /// X11 的被动抓取没有回调入口，只能由本库在自己的连接上轮询 `KeyPress`，故该平台在此读。
    auto pump_native() -> void;

    /// @brief 收到一条热键命中：只做「确认归属 + 入队」，不执行动作。
    /// @param id 命中 ID（`wParam`）。
    /// @return ID 属于本注册表（消息已消费）时为真。
    auto on_hotkey(std::uint32_t id) -> bool;
    /// @brief 查已注册项（供排空时取动作）。
    /// @param id 热键 ID。
    /// @return 命中的条目；未注册时为 nullptr（条目地址在动作执行期间可能被改，故只即时取值）。
    [[nodiscard]] auto find(std::uint32_t id) const -> const Entry *;
    /// @brief 键组合是否已被本注册表占用。
    /// @param combo 待查组合。
    /// @return 已占用为真。
    [[nodiscard]] auto has_combo(const KeyCombo &combo) const -> bool;
};

auto OsHotkeyRegistry::Impl::find(std::uint32_t id) const -> const OsHotkeyRegistry::Impl::Entry * {
    for (const auto &e : entries) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

auto OsHotkeyRegistry::Impl::has_combo(const KeyCombo &combo) const -> bool {
    const auto matches = [&](const auto &e) {
        return (static_cast<std::uint8_t>(e.combo.modifiers) == static_cast<std::uint8_t>(combo.modifiers)) &&
               (e.combo.key == combo.key);
    };
    return std::ranges::any_of(entries, matches);
}

auto OsHotkeyRegistry::Impl::on_hotkey(std::uint32_t id) -> bool {
    if (find(id) == nullptr) {
        return false;  // 同一消息窗上别的注册表的热键：不归本实例管
    }
    pending.push_back(id);
    return true;
}

#ifdef AURORA_OS_HOTKEY_X11
auto OsHotkeyRegistry::Impl::ensure_display() -> bool {
    if (dpy != nullptr) {
        return true;
    }
    dpy = XOpenDisplay(nullptr);
    if (dpy == nullptr) {
        AURORA_LOG_WARN("hotkey", "XOpenDisplay(nullptr) failed: no reachable X server");
        return false;
    }
    root = DefaultRootWindow(dpy);
    // 刻意**不**在根窗口选 `KeyPressMask`：被动抓取激活后事件按「主动键盘抓取」的语义直接
    // 报给发起抓取的客户端，与抓取窗口的事件掩码无关（X11 协议 GrabKey 一节即如此）。
    // 选上掩码反而会在焦点落在根窗口时把**全部**普通按键也拉到本连接上，纯属噪声。
    // 该判据经真机（WSLg/XWayland + XTEST）实测：不选掩码时抓来的组合照样收得到。
    XSync(dpy, 0);
    return true;
}
#endif

auto OsHotkeyRegistry::Impl::pump_native() -> void {
#ifdef AURORA_OS_HOTKEY_X11
    if (dpy == nullptr) {
        return;
    }
    // `XPending` 只冲刷待发的输出、不阻塞，故每帧调用无往返代价。
    while (XPending(dpy) > 0) {
        XEvent event{};
        XNextEvent(dpy, &event);
        if ((event.type != KeyPress) || (event.xkey.window != root)) {
            continue;  // 自有连接上只会有抓来的键事件；意外类型直接丢弃
        }
        const KeyCode key = detail::keysym_to_keycode(static_cast<unsigned long>(XLookupKeysym(&event.xkey, 0)));
        if (key == KeyCode::Unknown) {
            continue;
        }
        // 用 `KeyCombo::matches` 匹配而非自写位比较：它是「组合相等」的唯一口径
        // （可按住位掩码 + macOS 折叠），在此另写一份就会与该口径漂移。
        KeyEvent synthesized;
        synthesized.key = static_cast<int>(key);
        synthesized.action = KeyAction::Down;
        synthesized.modifiers = detail::mods_from_x11_state(event.xkey.state);
        for (const auto &entry : entries) {
            if (entry.combo.matches(synthesized)) {
                pending.push_back(entry.id);
                break;
            }
        }
    }
#else
    // 其余平台：命中由系统在消息泵内投递（Win32 消息钩子 / Carbon 事件处理器），无需轮询。
#endif
}

auto OsHotkeyRegistry::Impl::register_native(std::uint32_t id, const KeyCombo &combo) -> bool {
#ifdef AURORA_PLATFORM_MACOS
    const std::uint32_t virtual_key = to_macos_virtual_key(combo.key);
    if (virtual_key == AURORA_INVALID_MAC_VIRTUAL_KEY) {
        return false;
    }
    ensure_mac_hotkey_handler();
    EventHotKeyID hotkey{};
    hotkey.signature = static_cast<OSType>(detail::AURORA_MACOS_HOTKEY_SIGNATURE);
    hotkey.id = id;
    EventHotKeyRef ref = nullptr;
    const OSStatus status = RegisterEventHotKey(virtual_key, to_macos_modifiers(combo.modifiers), hotkey,
                                                GetApplicationEventTarget(), 0, &ref);
    if (status != noErr) {
        AURORA_LOG_WARN("hotkey", "RegisterEventHotKey failed, id=", id, ", status=", status);
        return false;
    }
    // sink 只入队（不执行动作）：碳事件处理器在主运行循环里，重入用户回调会撞上半途布局。
    mac_hotkey_bindings().push_back(
        MacHotkeyBinding{.id = id, .ref = ref, .sink = [this](std::uint32_t hit) -> bool { return on_hotkey(hit); }});
    return true;
#elif defined(AURORA_PLATFORM_WINDOWS)
    auto *hwnd = static_cast<HWND>(internal::ensure_message_window());
    if (hwnd == nullptr) {
        return false;
    }
    const int vk = to_win32_vk(combo.key);
    if (vk == 0) {
        return false;
    }
    if (RegisterHotKey(hwnd, static_cast<int>(id), to_win32_modifiers(combo.modifiers), static_cast<UINT>(vk)) == 0) {
        AURORA_LOG_WARN("hotkey", "RegisterHotKey failed, id=", id, ", GetLastError=", GetLastError());
        return false;
    }
    return true;
#elif defined(AURORA_OS_HOTKEY_X11)
    if (!ensure_display()) {
        return false;
    }
    const unsigned long keysym = detail::keycode_to_keysym(combo.key);
    if (keysym == 0UL) {
        return false;  // Unknown / 修饰键：X 侧只认它们作修饰位，不成主键
    }
    const auto keycode = static_cast<unsigned int>(XKeysymToKeycode(dpy, static_cast<KeySym>(keysym)));
    if (keycode == 0U) {
        return false;  // 当前键盘映射里没有该 keysym（非常见布局 / 键位不存在）
    }
    const unsigned int mods = detail::mods_to_x11_state(combo.modifiers);
    auto &grab_error = x11_grab_error_slot();
    grab_error = 0;
    auto *const previous_handler = XSetErrorHandler(&x11_grab_error_handler);
    for (const unsigned int lock : AURORA_X11_LOCK_VARIANTS) {
        // owner_events 传 0（即 Xlib 的 `False`，本 TU 已解除该宏）：键事件报给抓取窗口
        // 而不是焦点窗口，故本客户端在自己的连接上收得到，无需另选输入掩码。
        XGrabKey(dpy, static_cast<int>(keycode), mods | lock, root, 0, GrabModeAsync, GrabModeAsync);
    }
    XSync(dpy, 0);
    (void)XSetErrorHandler(previous_handler);
    if (grab_error != 0) {
        // 已被别的客户端占用（BadAccess）或组合非法：撤掉本次已抓到的变体，如实报失败。
        for (const unsigned int lock : AURORA_X11_LOCK_VARIANTS) {
            XUngrabKey(dpy, static_cast<int>(keycode), mods | lock, root);
        }
        XSync(dpy, 0);
        AURORA_LOG_WARN("hotkey", "XGrabKey rejected, id=", id, ", x_error=", grab_error,
                        ", combo=", combo.to_string());
        return false;
    }
    grabs.push_back(X11Grab{.id = id, .keycode = keycode, .mods = mods});
    return true;
#else
    (void)id;
    (void)combo;
    return false;
#endif
}

void OsHotkeyRegistry::Impl::unregister_native(std::uint32_t id) {
#ifdef AURORA_PLATFORM_WINDOWS
    auto *hwnd = static_cast<HWND>(internal::ensure_message_window());
    if (hwnd == nullptr) {
        return;
    }
    UnregisterHotKey(hwnd, static_cast<int>(id));
#elif defined(AURORA_PLATFORM_MACOS)
    auto &bindings = mac_hotkey_bindings();
    for (auto it = bindings.begin(); it != bindings.end(); ++it) {
        if (it->id == id) {
            UnregisterEventHotKey(it->ref);
            bindings.erase(it);
            return;
        }
    }
#elif defined(AURORA_OS_HOTKEY_X11)
    for (auto it = grabs.begin(); it != grabs.end(); ++it) {
        if (it->id != id) {
            continue;
        }
        const unsigned int keycode = it->keycode;
        const unsigned int mods = it->mods;
        grabs.erase(it);
        if (dpy == nullptr) {
            return;
        }
        for (const unsigned int lock : AURORA_X11_LOCK_VARIANTS) {
            XUngrabKey(dpy, static_cast<int>(keycode), mods | lock, root);
        }
        XSync(dpy, 0);  // 让释放立刻到达服务器：紧接着的重新注册不该撞上自己刚放的组合
        return;
    }
#else
    (void)id;
#endif
}

// ---- OsHotkeyRegistry 公共方法 ----

OsHotkeyRegistry::OsHotkeyRegistry() : impl_(std::make_unique<Impl>()) {
#ifdef AURORA_PLATFORM_WINDOWS
    // 挂消息钩子：本实例只认自己注册过的 ID，同一消息窗上可以有别的注册表实例。
    // 捕获 Impl 指针（而非 this）：Impl 由 unique_ptr 持有，地址在注册表移动后仍稳定。
    Impl *self = impl_.get();
    impl_->hook_id =
        internal::add_message_hook([self](std::uint32_t message, const internal::ShellMessage &payload) -> bool {
            if (message != WM_HOTKEY) {
                return false;
            }
            return self->on_hotkey(static_cast<std::uint32_t>(payload.wparam));
        });
#endif
}

OsHotkeyRegistry::~OsHotkeyRegistry() {
    if (impl_ == nullptr) {
        return;
    }
    clear();
#ifdef AURORA_PLATFORM_WINDOWS
    internal::remove_message_hook(impl_->hook_id);
#endif
#ifdef AURORA_OS_HOTKEY_X11
    if (impl_->dpy != nullptr) {
        XCloseDisplay(impl_->dpy);
        impl_->dpy = nullptr;
    }
#endif
}

auto OsHotkeyRegistry::add(const KeyCombo &combo, std::function<void()> action) const -> Result<OsHotkeyHandle> {
    if (!platform_supported()) {
        return register_error("no OS global hotkey backend on this platform");
    }
    if (combo.key == KeyCode::Unknown) {
        return register_error("no primary key in the combination");
    }
    if (impl_->has_combo(combo)) {
        return register_error("combination already registered: " + combo.to_string());
    }
    const std::uint32_t id = next_hotkey_id();
    if (!test_backend().active && !impl_->register_native(id, combo)) {
        return register_error("OS rejected the combination: " + combo.to_string());
    }
    impl_->entries.push_back(Impl::Entry{.id = id, .combo = combo, .action = std::move(action)});
    return OsHotkeyHandle{id};
}

auto OsHotkeyRegistry::remove(OsHotkeyHandle h) const -> bool {
    if ((impl_ == nullptr) || (h.id == 0U)) {
        return false;
    }
    for (auto it = impl_->entries.begin(); it != impl_->entries.end(); ++it) {
        if (it->id != h.id) {
            continue;
        }
        if (!test_backend().active) {
            impl_->unregister_native(it->id);
        }
        impl_->entries.erase(it);
        // 已命中但尚未排空的同 ID 一并丢弃：热键已不存在，再排空等于执行已撤销的动作。
        std::vector<std::uint32_t> kept;
        kept.reserve(impl_->pending.size());
        for (const std::uint32_t pending_id : impl_->pending) {
            if (pending_id != h.id) {
                kept.push_back(pending_id);
            }
        }
        impl_->pending = std::move(kept);
        return true;
    }
    return false;
}

auto OsHotkeyRegistry::clear() const -> void {
    if (impl_ == nullptr) {
        return;
    }
    const bool inert = test_backend().active;
    for (const auto &e : impl_->entries) {
        if (!inert) {
            impl_->unregister_native(e.id);
        }
    }
    impl_->entries.clear();
    impl_->pending.clear();
}

auto OsHotkeyRegistry::drain_pending() const -> std::size_t {
    if (impl_ == nullptr) {
        return 0;
    }
    impl_->pump_native();  // X11：先取走自有连接上已到的 KeyPress（其余平台为空操作）
    // 先把队列整体搬走：动作里可能再次命中（入队）或注销热键，边遍历边改容器都不安全。
    std::vector<std::uint32_t> batch;
    batch.swap(impl_->pending);
    std::size_t fired = 0;
    for (const std::uint32_t id : batch) {
        // 动作在条目外执行：回调可能增删注册表，持引用跨调用会悬垂。
        std::function<void()> action;
        if (const Impl::Entry *e = impl_->find(id); e != nullptr) {
            action = e->action;
        }
        if (action) {
            action();
            ++fired;
        }
    }
    return fired;
}

auto OsHotkeyRegistry::enabled() -> bool { return platform_supported(); }

auto OsHotkeyRegistry::count() const -> std::size_t { return (impl_ == nullptr) ? 0U : impl_->entries.size(); }

auto OsHotkeyRegistry::install_test_backend(bool simulated_platform_supported) -> bool {
#ifdef AURORA_OS_HOTKEY_TEST_BACKEND
    auto &backend = test_backend();
    backend.supported = simulated_platform_supported;
    backend.active = true;
    return true;
#else
    (void)simulated_platform_supported;
    return false;
#endif
}

auto OsHotkeyRegistry::remove_test_backend() -> bool {
#ifdef AURORA_OS_HOTKEY_TEST_BACKEND
    auto &backend = test_backend();
    if (!backend.active) {
        return false;
    }
    backend.active = false;
    backend.supported = false;
    return true;
#else
    return false;
#endif
}

}  // namespace aurora

#ifdef AURORA_PLATFORM_MACOS
#pragma clang diagnostic pop
#endif
