/// @file utest_x11_surface.cpp
/// 测试类型: unit
/// 目标单元: include/aurora/window/x11_surface.h
/// 测试说明: X11/Xlib 后端类型契约（Surface 派生、final、不可复制/移动/默认构造，#if 分支内
/// static_assert）；真实 X 连接与窗口上屏默认不触碰。头整体被 AURORA_PLATFORM_LINUX &&
/// AURORA_BACKEND_X11 门控，非 Linux / 未开后端时用例恒注册并 SKIP。
///
/// 另含两个**显式选择加入**的真机用例：置 `AURORA_LIVE_X11=1` 时连接真实 X server、创建真实
/// 窗口——① 光标收尾：对 11 个 `CursorShape` 走两轮 `set_cursor`，并以进程级 X 错误处理器断言
/// 服务器未拒绝任何 `XCreateFontCursor`/`XDefineCursor`（不依赖指针 hover，故在 Wayland/
/// Xwayland 会话下同样可判定）；② IME 桥观测面：`ime_state()` 一致性不变量、provider 接线零
/// 副作用、（有 XIM 服务器时）FocusIn/Out → `X{Set,Unset}ICFocus` 焦点宣告往返。
///
/// 注：Xlib 头按仓库约定放在文件级 `#if` 内（非 Linux / 未开后端时不能引入 X11 依赖）；
/// 而**用例本身必须无条件注册**（`TEST-R6` / `check_test_registry`：`runner --list` 的用例集
/// 必须与测试源字面量一致），故守卫写在**用例体内**。

#include "aurora/core/platform.h"  // 守卫求值前必须先有平台宏（TU 自包含，不依赖 PCH 伞头带入）
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
#include <type_traits>

#include "aurora/window/cursor_map.h"
#include "aurora/window/x11_surface.h"
#endif

#include "framework/aurora_test.h"

#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)

// Xlib 头必须在所有 aurora 头之后引入：Xlib 会把 None/Bool/Status/True/False 等通用词定义为
// 宏，先引入会污染 core/enums.h（例如 ModifierKey::None）。本 TU 已在文件开头引入 aurora 头。
#include <X11/Xlib.h>

#include <cstdlib>
#include <utility>

// <X11/X.h>（经 Xlib.h 引入）**无条件**定义 `#define CursorShape 0`，与本项目公共类型名
// `aurora::CursorShape` 硬碰撞：不解除时任何 `CursorShape` 记号都被展开为 `0`，报出
// `expected ')' before 'shape'`。src/aurora/window/x11_surface.cpp 有同款处置。
// 同族通用词宏（None / Bool / Status / Success / True / False）在 unity 批次里会泄漏到
// 后续测试文件（`json.h` 的枚举项 `Bool` 被替换成 `int`），本文件代码不使用它们，一并解除。
#undef CursorShape
#undef None
#undef Bool
#undef Status
#undef Success
#undef True
#undef False

#endif  // AURORA_BACKEND_X11 / AURORA_PLATFORM_LINUX

namespace aurora::test_cases::utest_x11_surface {

AURORA_TEST_CASE(x11_surface_type_contract) {
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
    static_assert(std::is_base_of_v<aurora::Surface, aurora::X11Surface>);
    static_assert(std::is_final_v<aurora::X11Surface>);
    static_assert(!std::is_copy_constructible_v<aurora::X11Surface>);
    static_assert(!std::is_move_constructible_v<aurora::X11Surface>);
    static_assert(!std::is_default_constructible_v<aurora::X11Surface>);
    // 四枚运行期开关必须真覆写：`&X11Surface::set_visible` 的类型只在类内声明过成员时才是
    // `X11Surface::*`，漏写即继承基类空实现、类型退回 `Surface::*`——能力位声称已接线而
    // `is_visible()` 却恒真，就是这个断言该拦住的情形。
    using VisibilitySetter = void (aurora::X11Surface::*)(bool);
    using VisibilityGetter = bool (aurora::X11Surface::*)() const;
    static_assert(std::is_same_v<decltype(&aurora::X11Surface::set_visible), VisibilitySetter>);
    static_assert(std::is_same_v<decltype(&aurora::X11Surface::is_visible), VisibilityGetter>);
    static_assert(std::is_same_v<decltype(&aurora::X11Surface::set_always_on_top), VisibilitySetter>);
    static_assert(std::is_same_v<decltype(&aurora::X11Surface::is_always_on_top), VisibilityGetter>);
    AURORA_TEST_CHECK_TRUE(std::is_base_of_v<aurora::Surface, aurora::X11Surface>);
#else
    AURORA_TEST_SKIP("AURORA_BACKEND_X11 is not enabled (non-Linux platform); the header is compiled out");
#endif
}

AURORA_TEST_CASE(x11_surface_window_creation_skipped) {
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
    // 默认不触碰真实 X 资源（事件翻译 / XPutImage 上屏依赖真实 X server，属集成层范围）；
    // 需要在真机上验证窗口与光标时，改用 `x11_surface_live_real_window_and_cursor_sweep`。
    AURORA_TEST_SKIP(
        "X11Surface construction needs an X server connection; by default it touches no OS "
        "resources (live check: AURORA_LIVE_X11=1)");
#else
    AURORA_TEST_SKIP("AURORA_BACKEND_X11 is not enabled (non-Linux platform); the header is compiled out");
#endif
}

#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)

namespace {

/// Xlib 的错误处理器是**进程全局**的 C 回调，与连接无关；借此捕获 aurora 自身 X 连接上的
/// BadCursor / BadWindow 等错误——无需指针 hover，在 Wayland/Xwayland 会话下同样可判定
/// 「光标资源是否被真实服务器接受」。可变状态收进函数局部静态、经访问器读写，避免
/// 命名空间级可变全局量。
auto x_error_count() -> int & {
    static int count = 0;
    return count;
}

auto x_last_error_code() -> unsigned char & {
    static unsigned char code = 0;
    return code;
}

auto count_x_error(::Display * /*display*/, XErrorEvent *event) -> int {
    ++x_error_count();
    x_last_error_code() = event->error_code;
    return 0;  // 已处理：不打印、不终止（默认处理器会打印后 exit）
}

}  // namespace

#endif  // AURORA_BACKEND_X11 / AURORA_PLATFORM_LINUX

AURORA_TEST_CASE(x11_surface_live_real_window_and_cursor_sweep) {
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
    const char *opt_in = std::getenv("AURORA_LIVE_X11");
    if (opt_in == nullptr || *opt_in == '\0') {
        AURORA_TEST_SKIP("set AURORA_LIVE_X11=1 explicitly: connects to a real X server and creates a real window");
    }

    const XErrorHandler previous = XSetErrorHandler(count_x_error);
    x_error_count() = 0;
    x_last_error_code() = 0;

    {
        // 构造即建立真实 X 连接 + 创建真实窗口。
        aurora::X11Surface surface(160, 120, "aurora-live-i1-cursor");
        AURORA_TEST_REQUIRE_TRUE(surface.is_available());

        ::Display *dpy = XOpenDisplay(nullptr);
        AURORA_TEST_REQUIRE_TRUE(dpy != nullptr);

        // 独立连接也认得该 XID ⇒ 它确实是 X 服务器侧的真实窗口（而非客户端假象）。
        // native_handle 契约返回 void *，X11 的 XID 本是整数：void* → uintptr_t → Window 的
        // 身份折算只用于喂给独立连接的 Xlib 调用，从不解引用。就地豁免。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const auto win = static_cast<::Window>(reinterpret_cast<std::uintptr_t>(surface.native_handle()));
        AURORA_TEST_CHECK_TRUE(win != 0);
        XWindowAttributes attrs{};
        AURORA_TEST_CHECK_EQ(XGetWindowAttributes(dpy, win, &attrs), 1);
        AURORA_TEST_CHECK_TRUE(attrs.width > 0);
        AURORA_TEST_CHECK_TRUE(attrs.height > 0);

        // 两轮全形状：第 2 轮命中 Impl 的「按形状缓存句柄」分支（首轮才 XCreateFontCursor）。
        for (int round = 0; round < 2; ++round) {
            for (int i = 0; std::cmp_less(i, aurora::AURORA_CURSOR_SHAPE_COUNT); ++i) {
                surface.set_cursor(static_cast<aurora::CursorShape>(i));
            }
        }
        // wait_events 阻塞在 X 连接 fd 上：给服务器处理请求、并让 Xlib 读回异步错误的窗口。
        surface.wait_events(50.0);
        AURORA_TEST_CHECK_EQ(x_error_count(), 0);

        // 光标下发后窗口仍可用（标题、几何未受影响）。
        AURORA_TEST_CHECK_TRUE(surface.size().width > 0.0F);
        surface.set_title("aurora-live-i1-cursor");
        surface.wait_events(20.0);
        AURORA_TEST_CHECK_EQ(x_error_count(), 0);

        XCloseDisplay(dpy);
    }

    XSetErrorHandler(previous);
#else
    AURORA_TEST_SKIP("AURORA_BACKEND_X11 is not enabled (non-Linux platform); the header is compiled out");
#endif
}

AURORA_TEST_CASE(x11_surface_live_ime_bridge_invariants) {
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_ANDROID) && defined(AURORA_BACKEND_X11)
    const char *opt_in = std::getenv("AURORA_LIVE_X11");
    if (opt_in == nullptr || *opt_in == '\0') {
        AURORA_TEST_SKIP("set AURORA_LIVE_X11=1 explicitly: connects to a real X server and creates a real window");
    }

    aurora::X11Surface surface(160, 120, "aurora-live-x11-ime");
    AURORA_TEST_REQUIRE_TRUE(surface.is_available());

    // 观测面一致性：IC 只可能随 IM 出现、preedit 回调风格只可能随 IC 出现（不可能倒挂）。
    auto st = surface.ime_state();
    AURORA_TEST_CHECK(!st.ic_created || st.im_open);
    AURORA_TEST_CHECK(!st.preedit_callbacks || st.ic_created);

    // provider 接线本身不得产生任何协议副作用（锚点只在组合期有意义）。
    surface.set_composition_caret_provider([] {
        return aurora::Rect{.origin = aurora::Point{.x = 24.0F, .y = 40.0F},
                            .size = aurora::Size{.width = 6.0F, .height = 16.0F}};
    });
    for (int i = 0; i < 8; ++i) {
        surface.poll_platform_events();
        surface.wait_events(15.0);
    }
    st = surface.ime_state();
    if (!st.im_open) {
        // 无 XIM 服务器（WSLg 常态）：桥必须完全静默并留在 keysym 路径——降级即本用例断言本体。
        AURORA_TEST_CHECK(st.ic_created == false && st.draw_callbacks == 0 && st.spot_updates == 0 &&
                          st.preedit.empty());
        AURORA_TEST_SKIP(
            "no local XIM server (XOpenIM failed): focus announcements/composition callbacks cannot be driven; "
            "full acceptance lives in the aurora_verify_x11_ime probe");
    } else {
        AURORA_TEST_CHECK_TRUE(st.ic_created);
        // 焦点宣告接线：独立连接拉起/切走输入焦点 → FocusIn/Out 经事件循环驱动 X{Set,Unset}ICFocus。
        ::Display *obs = XOpenDisplay(nullptr);
        AURORA_TEST_REQUIRE_TRUE(obs != nullptr);
        // 同上：void* 身份折算喂独立连接的 Xlib 焦点调用（理由见上方同款豁免）。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const auto win = static_cast<::Window>(reinterpret_cast<std::uintptr_t>(surface.native_handle()));
        XMapWindow(obs, win);
        XRaiseWindow(obs, win);
        XSetInputFocus(obs, win, RevertToParent, CurrentTime);
        XFlush(obs);
        bool focused_in = false;
        for (int i = 0; i < 20 && !focused_in; ++i) {
            surface.poll_platform_events();
            surface.wait_events(15.0);
            focused_in = surface.ime_state().focused;
        }
        AURORA_TEST_CHECK_TRUE(focused_in);
        XSetInputFocus(obs, DefaultRootWindow(obs), RevertToParent, CurrentTime);
        XFlush(obs);
        bool focused_out = false;
        for (int i = 0; i < 20 && !focused_out; ++i) {
            surface.poll_platform_events();
            surface.wait_events(15.0);
            focused_out = !surface.ime_state().focused;
        }
        AURORA_TEST_CHECK_TRUE(focused_out);
        XCloseDisplay(obs);
        // 未组合 ⇒ 无 preedit 事件、无锚点请求（回调内容段需真实输入法，见探针 --interactive）。
        const auto idle = surface.ime_state();
        AURORA_TEST_CHECK(idle.draw_callbacks == 0 && idle.preedit.empty());
    }
#else
    AURORA_TEST_SKIP("AURORA_BACKEND_X11 is not enabled (non-Linux platform); the header is compiled out");
#endif
}

}  // namespace aurora::test_cases::utest_x11_surface
