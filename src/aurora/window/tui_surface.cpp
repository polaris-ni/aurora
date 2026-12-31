#include "aurora/window/tui_surface.h"

#ifdef AURORA_BACKEND_TUI

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "aurora/core/log.h"
#include "aurora/core/platform.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/render/painter.h"
#include "aurora/render/rhi/tui_rhi.h"
#include "aurora/window/detail/tui_input_translate.h"

#ifdef AURORA_PLATFORM_WINDOWS
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace aurora {

namespace {

/// @brief 活动终端表面标志：单终端会话仅支持单窗口（第二实例 create 返回错误）。
/// @return 进程内唯一的活动标志引用。
auto active_flag() -> std::atomic<bool> & {
    static std::atomic<bool> flag{false};
    return flag;
}

#ifdef AURORA_PLATFORM_WINDOWS
// 无 POSIX 信号：resize 由轮询控制台尺寸发现。
#else
/// @brief SIGWINCH 置位的异步安全标志（信号处理器只写它）。
volatile std::sig_atomic_t g_tui_resized = 0;

// SIGWINCH 处理器：仅置位，不做任何非异步安全操作。
extern "C" void tui_on_sigwinch(int signo) {
    (void)signo;
    g_tui_resized = 1;
}
#endif

/// @brief 终端颜色能力档位。
enum class ColorMode : std::uint8_t {
    Mono,  ///< 单色：不输出颜色序列
    Ansi16,  ///< 16 色
    Ansi256,  ///< 256 色
    TrueColor,  ///< 24 位真彩
};

#ifdef AURORA_PLATFORM_WINDOWS
/// @brief 追加一个 Unicode 码点的 UTF-8 编码。
/// @param out 目标字节流。
/// @param cp 待编码码点。
auto append_utf8(std::string &out, char32_t cp) -> void {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/// @brief 把无 UnicodeChar 的功能键转换为 ANSI 序列（供输入折算层统一解析）。
/// @param out 目标字节流。
/// @param vk 虚拟键码。
/// @param ctrl Ctrl 是否按下。
/// @param alt Alt 是否按下。
/// @param shift Shift 是否按下。
auto append_special_key(std::string &out, WORD vk, bool ctrl, bool alt, bool shift) -> void {
    const int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    const auto modifier = std::to_string(mod);
    switch (vk) {
        case VK_UP:
            out += mod > 1 ? "\x1b[1;" + modifier + "A" : "\x1b[A";
            break;
        case VK_DOWN:
            out += mod > 1 ? "\x1b[1;" + modifier + "B" : "\x1b[B";
            break;
        case VK_RIGHT:
            out += mod > 1 ? "\x1b[1;" + modifier + "C" : "\x1b[C";
            break;
        case VK_LEFT:
            out += mod > 1 ? "\x1b[1;" + modifier + "D" : "\x1b[D";
            break;
        case VK_HOME:
            out += mod > 1 ? "\x1b[1;" + modifier + "H" : "\x1b[H";
            break;
        case VK_END:
            out += mod > 1 ? "\x1b[1;" + modifier + "F" : "\x1b[F";
            break;
        case VK_INSERT:
            out += mod > 1 ? "\x1b[2;" + modifier + "~" : "\x1b[2~";
            break;
        case VK_DELETE:
            out += mod > 1 ? "\x1b[3;" + modifier + "~" : "\x1b[3~";
            break;
        case VK_PRIOR:
            out += mod > 1 ? "\x1b[5;" + modifier + "~" : "\x1b[5~";
            break;
        case VK_NEXT:
            out += mod > 1 ? "\x1b[6;" + modifier + "~" : "\x1b[6~";
            break;
        case VK_F1:
            out += mod > 1 ? "\x1b[1;" + modifier + "P" : "\x1bOP";
            break;
        case VK_F2:
            out += mod > 1 ? "\x1b[1;" + modifier + "Q" : "\x1bOQ";
            break;
        case VK_F3:
            out += mod > 1 ? "\x1b[1;" + modifier + "R" : "\x1bOR";
            break;
        case VK_F4:
            out += mod > 1 ? "\x1b[1;" + modifier + "S" : "\x1bOS";
            break;
        case VK_F5:
            out += mod > 1 ? "\x1b[15;" + modifier + "~" : "\x1b[15~";
            break;
        case VK_F6:
            out += mod > 1 ? "\x1b[17;" + modifier + "~" : "\x1b[17~";
            break;
        case VK_F7:
            out += mod > 1 ? "\x1b[18;" + modifier + "~" : "\x1b[18~";
            break;
        case VK_F8:
            out += mod > 1 ? "\x1b[19;" + modifier + "~" : "\x1b[19~";
            break;
        case VK_F9:
            out += mod > 1 ? "\x1b[20;" + modifier + "~" : "\x1b[20~";
            break;
        case VK_F10:
            out += mod > 1 ? "\x1b[21;" + modifier + "~" : "\x1b[21~";
            break;
        case VK_F11:
            out += mod > 1 ? "\x1b[23;" + modifier + "~" : "\x1b[23~";
            break;
        case VK_F12:
            out += mod > 1 ? "\x1b[24;" + modifier + "~" : "\x1b[24~";
            break;
        default:
            break;
    }
}
#endif

/// @brief 把 Win32 鼠标事件转换为 SGR 1006 序列（供输入折算层统一解析）。
/// @param out 目标字节流。
/// @param mouse Win32 鼠标事件。
auto append_sgr_mouse(std::string &out, const MOUSE_EVENT_RECORD &mouse) -> void {
    const DWORD buttons = mouse.dwButtonState;
    int code = 3;  // 释放
    if ((buttons & FROM_LEFT_1ST_BUTTON_PRESSED) != 0) {
        code = 0;
    } else if ((buttons & FROM_LEFT_2ND_BUTTON_PRESSED) != 0) {
        code = 1;
    } else if ((buttons & RIGHTMOST_BUTTON_PRESSED) != 0) {
        code = 2;
    }
    if (mouse.dwEventFlags == MOUSE_WHEELED) {
        code = static_cast<short>(HIWORD(buttons)) > 0 ? 64 : 65;
    } else if (mouse.dwEventFlags == MOUSE_MOVED && code == 3) {
        code = 35;  // 无按键移动
    }
    if ((mouse.dwControlKeyState & SHIFT_PRESSED) != 0) {
        code += 4;
    }
    if ((mouse.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0) {
        code += 8;
    }
    if ((mouse.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0) {
        code += 16;
    }
    out += "\x1b[<";
    out += std::to_string(code);
    out += ';';
    out += std::to_string(static_cast<int>(mouse.dwMousePosition.X) + 1);
    out += ';';
    out += std::to_string(static_cast<int>(mouse.dwMousePosition.Y) + 1);
    out += code == 3 ? 'm' : 'M';
}

/// @brief 探测终端颜色能力（环境变量 + 平台默认）。
/// @return 颜色档位。
auto detect_color_mode() -> ColorMode {
    const char *color_term = std::getenv("COLORTERM");
    if (color_term != nullptr &&
        (std::strstr(color_term, "truecolor") != nullptr || std::strstr(color_term, "24bit") != nullptr)) {
        return ColorMode::TrueColor;
    }
    const char *term = std::getenv("TERM");
    if (term != nullptr && std::strstr(term, "256color") != nullptr) {
        return ColorMode::Ansi256;
    }
#ifdef AURORA_PLATFORM_WINDOWS
    return ColorMode::TrueColor;  // Windows Terminal / 现代 conhost 支持 24 位色
#else
    return (term != nullptr && std::strcmp(term, "dumb") != 0) ? ColorMode::Ansi16 : ColorMode::Mono;
#endif
}

/// @brief 真彩 → 256 色立方索引。
/// @param c 颜色。
/// @return 0~255 的近似索引。
auto to_ansi256(const Color &c) -> int {
    if (c.r == c.g && c.g == c.b) {
        return 232 + (static_cast<int>(c.r) * 23 / 255);
    }
    const int r = static_cast<int>(c.r) * 5 / 255;
    const int g = static_cast<int>(c.g) * 5 / 255;
    const int b = static_cast<int>(c.b) * 5 / 255;
    return 16 + (36 * r) + (6 * g) + b;
}

/// @brief 真彩 → 16 色最近邻索引。
/// @param c 颜色。
/// @return 0~15 的近似索引。
auto to_ansi16(const Color &c) -> int {
    static const std::array<Color, 16> AURORA_PALETTE = {
        Color{0, 0, 0, 255},       Color{128, 0, 0, 255},   Color{0, 128, 0, 255},   Color{128, 128, 0, 255},
        Color{0, 0, 128, 255},     Color{128, 0, 128, 255}, Color{0, 128, 128, 255}, Color{192, 192, 192, 255},
        Color{128, 128, 128, 255}, Color{255, 0, 0, 255},   Color{0, 255, 0, 255},   Color{255, 255, 0, 255},
        Color{0, 0, 255, 255},     Color{255, 0, 255, 255}, Color{0, 255, 255, 255}, Color{255, 255, 255, 255},
    };
    int best = 0;
    long best_dist = -1;
    for (int i = 0; i < 16; ++i) {
        const long dr = static_cast<long>(c.r) - AURORA_PALETTE.at(static_cast<std::size_t>(i)).r;
        const long dg = static_cast<long>(c.g) - AURORA_PALETTE.at(static_cast<std::size_t>(i)).g;
        const long db = static_cast<long>(c.b) - AURORA_PALETTE.at(static_cast<std::size_t>(i)).b;
        const long dist = (dr * dr) + (dg * dg) + (db * db);
        if (best_dist < 0 || dist < best_dist) {
            best_dist = dist;
            best = i;
        }
    }
    return best;
}

/// @brief 追加前景色 SGR 序列（`a == 0` 表示终端默认前景）。
/// @param out 输出缓冲。
/// @param c 颜色。
/// @param mode 颜色档位。
auto append_fg(std::string &out, const Color &c, ColorMode mode) -> void {
    if (c.a == 0 || mode == ColorMode::Mono) {
        return;
    }
    switch (mode) {
        case ColorMode::TrueColor:
            out += "\x1b[38;2;";
            out += std::to_string(c.r);
            out += ';';
            out += std::to_string(c.g);
            out += ';';
            out += std::to_string(c.b);
            out += 'm';
            break;
        case ColorMode::Ansi256:
            out += "\x1b[38;5;";
            out += std::to_string(to_ansi256(c));
            out += 'm';
            break;
        case ColorMode::Ansi16: {
            const int idx = to_ansi16(c);
            out += idx < 8 ? "\x1b[3" : "\x1b[9";
            out += std::to_string(idx < 8 ? idx : idx - 8);
            out += 'm';
            break;
        }
        case ColorMode::Mono:
            break;
    }
}

/// @brief 追加背景色 SGR 序列（`a == 0` 表示终端默认背景）。
/// @param out 输出缓冲。
/// @param c 颜色。
/// @param mode 颜色档位。
auto append_bg(std::string &out, const Color &c, ColorMode mode) -> void {
    if (c.a == 0 || mode == ColorMode::Mono) {
        return;
    }
    switch (mode) {
        case ColorMode::TrueColor:
            out += "\x1b[48;2;";
            out += std::to_string(c.r);
            out += ';';
            out += std::to_string(c.g);
            out += ';';
            out += std::to_string(c.b);
            out += 'm';
            break;
        case ColorMode::Ansi256:
            out += "\x1b[48;5;";
            out += std::to_string(to_ansi256(c));
            out += 'm';
            break;
        case ColorMode::Ansi16: {
            const int idx = to_ansi16(c);
            out += idx < 8 ? "\x1b[4" : "\x1b[10";
            out += std::to_string(idx < 8 ? idx : idx - 8);
            out += 'm';
            break;
        }
        case ColorMode::Mono:
            break;
    }
}

}  // namespace

/// @brief 终端表面的平台资源与帧状态（pimpl：公共头零平台依赖）。
struct TuiSurface::Impl {
    Options options;  ///< 构造选项
    rhi::TuiRhi rhi;  ///< 语义单元格命令汇
    Painter painter;  ///< 占位绘制器（GPU 路径不消费像素缓冲）
    window::detail::TuiInputTranslator translator;  ///< 字节流 → 事件
    Surface::EventHandler handler;  ///< 事件上抛处理器
    ColorMode color_mode = ColorMode::Mono;  ///< 终端颜色能力
    int cols = 80;  ///< 终端列数
    int rows = 24;  ///< 终端行数
    bool close_requested = false;  ///< 关闭请求（Ctrl+C / 程序化 close）
    bool owned = false;  ///< 是否已成功取得终端资源（析构恢复的前提）
    bool modes_set = false;  ///< 终端模式是否已切换（恢复的前提）
    bool screen_entered = false;  ///< 初始化序列是否已写出（退出序列的前提）
    std::vector<rhi::TuiCell> last;  ///< 上一帧网格（差分刷新基准）

#ifdef AURORA_PLATFORM_WINDOWS
    HANDLE in = INVALID_HANDLE_VALUE;  ///< stdin 控制台句柄
    HANDLE out = INVALID_HANDLE_VALUE;  ///< stdout 控制台句柄
    HANDLE wake = nullptr;  ///< 自唤醒事件（wait_events 立即返回）
    DWORD old_in_mode = 0;  ///< 原 stdin 控制台模式
    DWORD old_out_mode = 0;  ///< 原 stdout 控制台模式
    UINT old_out_cp = 0;  ///< 原输出代码页
    UINT old_in_cp = 0;  ///< 原输入代码页
#else
    termios old_termios{};  ///< 原终端属性
    int wake_pipe[2] = {-1, -1};  ///< 自唤醒管道
    struct sigaction old_sigwinch{};  ///< 原 SIGWINCH 处理器
    bool sig_installed = false;  ///< 是否已安装 SIGWINCH 处理器
#endif

    /// @brief 构造：仅初始化成员，终端探测/切换在 `init()` 内完成。
    /// @param opts 终端表面选项。
    explicit Impl(Options opts)
        : options(opts), rhi(opts.cell_width, opts.cell_height), translator(opts.cell_width, opts.cell_height) {}

    /// @brief 析构：恢复终端原模式。
    ~Impl() { shutdown(); }  // NOLINT(bugprone-exception-escape)

    /// @brief 禁止拷贝：Impl 持有独占终端资源。
    Impl(const Impl &) = delete;
    /// @brief 禁止拷贝赋值（理由同拷贝构造）。
    /// @return 删除声明无运行期返回值。
    auto operator=(const Impl &) -> Impl & = delete;
    /// @brief 禁止移动：终端模式恢复绑定 this。
    Impl(Impl &&) = delete;
    /// @brief 禁止移动赋值（理由同移动构造）。
    /// @return 删除声明无运行期返回值。
    auto operator=(Impl &&) -> Impl & = delete;

    /// @brief 探测控制台尺寸。
    /// @param out_cols 输出列数。
    /// @param out_rows 输出行数。
    /// @return 探测成功为 true。
    [[nodiscard]] auto probe_size(int &out_cols, int &out_rows) const -> bool {
#ifdef AURORA_PLATFORM_WINDOWS
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (GetConsoleScreenBufferInfo(out, &info) == 0) {
            return false;
        }
        out_cols = info.srWindow.Right - info.srWindow.Left + 1;
        out_rows = info.srWindow.Bottom - info.srWindow.Top + 1;
#else
        winsize ws{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0) {
            return false;
        }
        out_cols = ws.ws_col > 0 ? static_cast<int>(ws.ws_col) : 0;
        out_rows = ws.ws_row > 0 ? static_cast<int>(ws.ws_row) : 0;
#endif
        return out_cols > 0 && out_rows > 0;
    }

    /// @brief 终端资源初始化：TTY 探测、尺寸、raw 模式与初始化序列。
    /// @return 成功为空；失败为结构化 `platform-unavailable`。
    auto init() -> Result<void> {
#ifdef AURORA_PLATFORM_WINDOWS
        // 先取标准句柄：probe_size 依赖 stdout 句柄，放在探测之后会误判真实控制台为非 TTY。
        in = GetStdHandle(STD_INPUT_HANDLE);
        out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (in == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface requires stdin/stdout to be attached to a console");
        }
#endif
        if (!probe_size(cols, rows)) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface requires a readable terminal size (stdout is not a console)");
        }
#ifdef AURORA_PLATFORM_WINDOWS
        if (GetConsoleMode(in, &old_in_mode) == 0 || GetConsoleMode(out, &old_out_mode) == 0) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface requires stdin/stdout to be attached to a console");
        }
        DWORD in_mode = ENABLE_EXTENDED_FLAGS;
        if (options.enable_mouse) {
            in_mode |= ENABLE_MOUSE_INPUT | ENABLE_WINDOW_INPUT;
        }
        const DWORD out_mode = old_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_PROCESSED_OUTPUT;
        if (SetConsoleMode(in, in_mode) == 0 || SetConsoleMode(out, out_mode) == 0) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface failed to switch the console into virtual-terminal mode");
        }
        old_out_cp = GetConsoleOutputCP();
        old_in_cp = GetConsoleCP();
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
        modes_set = true;
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (wake == nullptr) {
            restore_modes();
            return make_error_raw(ErrorCode::PlatformUnavailable, "TUI surface failed to create the wake event");
        }
#else
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface requires stdin/stdout to be attached to a terminal");
        }
        if (tcgetattr(STDIN_FILENO, &old_termios) != 0) {
            return make_error_raw(ErrorCode::PlatformUnavailable, "TUI surface failed to read terminal attributes");
        }
        termios raw = old_termios;
        cfmakeraw(&raw);  // 关闭行缓冲/回显/ISIG：Ctrl+C 以 0x03 字节到达应用
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  "TUI surface failed to switch the terminal into raw mode");
        }
        modes_set = true;
        const int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
        if (flags >= 0) {
            (void)fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
        }
        if (pipe(wake_pipe) != 0) {
            restore_modes();
            return make_error_raw(ErrorCode::PlatformUnavailable, "TUI surface failed to create the wake pipe");
        }
        for (const int fd : wake_pipe) {
            const int sflags = fcntl(fd, F_GETFL, 0);
            if (sflags >= 0) {
                (void)fcntl(fd, F_SETFL, sflags | O_NONBLOCK);
            }
        }
        struct sigaction action{};
        action.sa_handler = tui_on_sigwinch;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        sig_installed = sigaction(SIGWINCH, &action, &old_sigwinch) == 0;
#endif
        color_mode = detect_color_mode();
        enter_screen();
        owned = true;
        return {};
    }

    /// @brief 恢复终端模式（不恢复屏幕内容；幂等）。
    auto restore_modes() -> void {
        if (!modes_set) {
            return;
        }
#ifdef AURORA_PLATFORM_WINDOWS
        if (in != INVALID_HANDLE_VALUE) {
            (void)SetConsoleMode(in, old_in_mode);
        }
        if (out != INVALID_HANDLE_VALUE) {
            (void)SetConsoleMode(out, old_out_mode);
        }
        if (old_out_cp != 0) {
            (void)SetConsoleOutputCP(old_out_cp);
        }
        if (old_in_cp != 0) {
            (void)SetConsoleCP(old_in_cp);
        }
        if (wake != nullptr) {
            CloseHandle(wake);
            wake = nullptr;
        }
#else
        (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &old_termios);
        for (int &fd : wake_pipe) {
            if (fd >= 0) {
                (void)close(fd);
                fd = -1;
            }
        }
        if (sig_installed) {
            (void)sigaction(SIGWINCH, &old_sigwinch, nullptr);
            sig_installed = false;
        }
#endif
        modes_set = false;
    }

    /// @brief 恢复终端原状态并释放资源（析构与 init 失败路径共用）。
    auto shutdown() -> void {
        if (!owned) {
            restore_modes();
            return;
        }
        leave_screen();
        restore_modes();
        owned = false;
        active_flag().store(false, std::memory_order_relaxed);
    }

    /// @brief 把控制台视口钉到缓冲区顶部（仅 Windows）。
    ///
    /// conhost 的大缓冲区（默认 9001 行）在脚本提示符后通常停在底部；ANSI `ESC[H` 只移动
    /// 光标、不保证视口跟随，表现为「首屏空白、向上滚动才看到内容」。进入终端模式后显式
    /// 把窗口滚到顶部并归位光标，保证首帧立即可见。
    auto pin_viewport_to_top() const -> void {
#ifdef AURORA_PLATFORM_WINDOWS
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (GetConsoleScreenBufferInfo(out, &info) == 0) {
            return;
        }
        SMALL_RECT top{.Left = 0,
                       .Top = 0,
                       .Right = static_cast<SHORT>(info.srWindow.Right - info.srWindow.Left),
                       .Bottom = static_cast<SHORT>(info.srWindow.Bottom - info.srWindow.Top)};
        (void)SetConsoleWindowInfo(out, TRUE, &top);
        const COORD home{.X = 0, .Y = 0};
        (void)SetConsoleCursorPosition(out, home);
#endif
    }

    /// @brief 写终端初始化序列（备用屏幕 / 隐藏光标 / 鼠标 / 清屏）。
    auto enter_screen() -> void {
        std::string seq;
        if (options.alternate_screen) {
            seq += "\x1b[?1049h";
        }
        seq += "\x1b[?25l";
        if (options.enable_mouse) {
            seq += "\x1b[?1000h\x1b[?1006h";
        }
        seq += "\x1b[2J\x1b[H";
        write_raw(seq);
        pin_viewport_to_top();
        screen_entered = true;
    }

    /// @brief 写终端退出序列（关鼠标 / 显示光标 / 退出备用屏幕）。
    auto leave_screen() -> void {
        if (!screen_entered) {
            return;
        }
        std::string seq;
        if (options.enable_mouse) {
            seq += "\x1b[?1006l\x1b[?1000l";
        }
        seq += "\x1b[0m\x1b[?25h";
        if (options.alternate_screen) {
            seq += "\x1b[?1049l";
        }
        write_raw(seq);
        screen_entered = false;
    }

    /// @brief 经产品输出通道写原始字节并立即 flush（`Logger::raw` 默认 sink 不 flush）。
    /// @param data 待写字节。
    static auto write_raw(std::string_view data) -> void {
        if (data.empty()) {
            return;
        }
        AURORA_LOG_RAW("tui", data);
        std::fflush(stdout);
    }

    /// @brief 探测终端尺寸变化；变化时更新并清差分基准。
    /// @return 尺寸发生变化为 true。
    auto refresh_size_if_changed() -> bool {
        int new_cols = cols;
        int new_rows = rows;
        if (!probe_size(new_cols, new_rows)) {
            AURORA_LOG_WARN("tui", "terminal size probe failed; keeping the previous ", cols, "x", rows, " grid");
            return false;
        }
        if (new_cols == cols && new_rows == rows) {
            return false;
        }
        cols = new_cols;
        rows = new_rows;
        last.clear();  // 尺寸变化 ⇒ 下一帧整屏重写
        return true;
    }

    /// @brief 读取 stdin 当前可读字节（非阻塞）。
    /// @param out 追加写入的字节缓冲。
    auto read_available(std::string &out) const -> void {
#ifdef AURORA_PLATFORM_WINDOWS
        // 逐条读 INPUT_RECORD：ReadFile 只应在「确有按键」时调用，否则队列里只有
        // 窗口/焦点事件时会阻塞在等待按键上（表现为首帧永不渲染）。
        DWORD pending = 0;
        while (GetNumberOfConsoleInputEvents(in, &pending) != 0 && pending > 0) {
            INPUT_RECORD record{};
            DWORD got = 0;
            if (ReadConsoleInputW(in, &record, 1, &got) == 0 || got == 0) {
                break;
            }
            if (record.EventType == MOUSE_EVENT) {
                append_sgr_mouse(out, record.Event.MouseEvent);  // NOLINT(cppcoreguidelines-pro-type-union-access)
                continue;
            }
            if (record.EventType != KEY_EVENT) {
                continue;  // 窗口尺寸/焦点事件：输入折算层不消费
            }
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): Win32 INPUT_RECORD 的事件体在 Event 联合中
            const KEY_EVENT_RECORD &key = record.Event.KeyEvent;
            if (key.bKeyDown == 0) {
                continue;
            }
            const bool ctrl = (key.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
            const bool alt = (key.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
            const bool shift = (key.dwControlKeyState & SHIFT_PRESSED) != 0;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): Win32 KEY_EVENT_RECORD 的字符在 uChar 联合中
            const wchar_t unicode = key.uChar.UnicodeChar;
            if (unicode != 0) {
                if (alt) {
                    out.push_back('\x1b');  // Alt+字符按 ESC 前缀交给折算层
                }
                append_utf8(out, static_cast<char32_t>(unicode));
                continue;
            }
            append_special_key(out, key.wVirtualKeyCode, ctrl, alt, shift);
        }
#else
        char buf[4096];
        for (;;) {
            const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n > 0) {
                out.append(buf, static_cast<std::size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            break;  // EAGAIN 或 EOF
        }
#endif
    }

    /// @brief 把网格与上一帧差分编码为 ANSI 序列（无变化时返回空串）。
    /// @return ANSI 字节串。
    [[nodiscard]] auto encode_frame() -> std::string {
        const std::vector<rhi::TuiCell> &grid = rhi.cells();
        const int grid_cols = rhi.cols();
        const int grid_rows = rhi.rows();
        const bool full = last.size() != grid.size();
        std::string out;
        if (full) {
            out += "\x1b[2J\x1b[H";
        }
        bool changed_any = false;
        for (int row = 0; row < grid_rows; ++row) {
            int col = 0;
            while (col < grid_cols) {
                const auto index = (static_cast<std::size_t>(row) * static_cast<std::size_t>(grid_cols)) +
                                   static_cast<std::size_t>(col);
                const bool differs = full || !(last[index] == grid[index]);
                if (!differs) {
                    ++col;
                    continue;
                }
                bool emitted_cursor = false;
                Color prev_fg{};
                Color prev_bg{};
                bool has_fg = false;
                bool has_bg = false;
                while (col < grid_cols) {
                    const auto idx = (static_cast<std::size_t>(row) * static_cast<std::size_t>(grid_cols)) +
                                     static_cast<std::size_t>(col);
                    const bool cell_differs = full || !(last[idx] == grid[idx]);
                    if (!cell_differs && !grid[idx].continuation) {
                        break;
                    }
                    if (!emitted_cursor) {
                        out += "\x1b[";
                        out += std::to_string(row + 1);
                        out += ';';
                        out += std::to_string(col + 1);
                        out += 'H';
                        emitted_cursor = true;
                        changed_any = true;
                    }
                    const rhi::TuiCell &cell = grid[idx];
                    if (!cell.continuation) {
                        if (!has_fg || !(cell.fg == prev_fg)) {
                            append_fg(out, cell.fg, color_mode);
                            prev_fg = cell.fg;
                            has_fg = true;
                        }
                        if (!has_bg || !(cell.bg == prev_bg)) {
                            append_bg(out, cell.bg, color_mode);
                            prev_bg = cell.bg;
                            has_bg = true;
                        }
                        out += cell.text.empty() ? " " : cell.text;
                    }
                    ++col;
                }
            }
        }
        if (changed_any) {
            out += "\x1b[0m";
        }
        last = grid;
        return out;
    }
};

TuiSurface::TuiSurface(Options options) : impl_(std::make_unique<Impl>(options)) {}

TuiSurface::~TuiSurface() = default;

auto TuiSurface::create() -> Result<std::unique_ptr<TuiSurface>> { return create(Options{}); }

auto TuiSurface::create(Options options) -> Result<std::unique_ptr<TuiSurface>> {
    bool expected = false;
    if (!active_flag().compare_exchange_strong(expected, true)) {
        return make_error_raw(ErrorCode::PlatformUnavailable,
                              "TUI surface already active: one terminal session supports a single window");
    }
    auto surface = std::unique_ptr<TuiSurface>(new TuiSurface(options));
    const Result<void> status = surface->impl_->init();
    if (!status) {
        const Error &err = status.error();
        surface.reset();  // 释放 Impl（init 失败路径已自行恢复已改动的终端状态）
        active_flag().store(false, std::memory_order_relaxed);
        return err;
    }
    return surface;
}

auto TuiSurface::begin_frame(int width, int height) -> Result<bool> {
    (void)width;  // 终端尺寸是几何基准；窗口提示值不参与
    (void)height;
    if (impl_->refresh_size_if_changed() && present_request_) {
        present_request_();
    }
    // 命令路径不消费像素，但 Painter 的宽高/裁剪栈是布局与绘制的几何基准：
    // 不初始化会让裁剪范围退化为 0×0，整棵树被裁空（与 D3D11/WGPU 路径同源）。
    // 终端像素恒不被读取，故允许同尺寸帧跳过整缓冲清零。
    const Size sz = size();
    detail::begin_frame(impl_->painter, static_cast<int>(sz.width), static_cast<int>(sz.height),
                        detail::FrameBase{.color = Color{0, 0, 0, 255}});
    return true;
}

auto TuiSurface::painter() -> Painter & { return impl_->painter; }

auto TuiSurface::present() -> Result<bool> {
    std::string frame = impl_->encode_frame();
    Impl::write_raw(frame);
    return true;
}

auto TuiSurface::size() const -> Size {
    return Size{.width = static_cast<float>(impl_->cols * impl_->options.cell_width),
                .height = static_cast<float>(impl_->rows * impl_->options.cell_height)};
}

auto TuiSurface::scale_factor() const -> float { return 1.0F; }

auto TuiSurface::should_close() const -> bool { return impl_->close_requested; }

auto TuiSurface::cancel_close() -> void { impl_->close_requested = false; }

auto TuiSurface::close() -> void { impl_->close_requested = true; }

auto TuiSurface::poll_platform_events() -> void {
#ifndef AURORA_PLATFORM_WINDOWS
    if (g_tui_resized != 0) {
        g_tui_resized = 0;
        if (impl_->refresh_size_if_changed() && present_request_) {
            present_request_();
        }
    }
#endif
    impl_->refresh_size_if_changed();

    std::string bytes;
    impl_->read_available(bytes);
    if (bytes.empty()) {
        return;
    }
    const auto on_event = [this](Event &event) {
        if (auto *key = dynamic_cast<KeyEvent *>(&event)) {
            if (key->action == KeyAction::Down && key->key == static_cast<int>(KeyCode::C) &&
                (key->modifiers & ModifierKey::Control) != 0U) {
                impl_->close_requested = true;
            }
        }
        if (impl_->handler) {
            impl_->handler(event);
        }
    };
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    impl_->translator.feed(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size(), on_event);
}

auto TuiSurface::wait_events(double timeout_ms) -> void {
    if (timeout_ms == 0.0) {
        return;
    }
    const double capped = timeout_ms < 0.0 ? 1000.0 : std::min(timeout_ms, 1000.0);
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_->in == INVALID_HANDLE_VALUE || impl_->wake == nullptr) {
        return;
    }
    HANDLE handles[2] = {impl_->in, impl_->wake};
    const DWORD ms = static_cast<DWORD>(std::max(0.0, capped));
    const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, ms);
    if (wait == WAIT_OBJECT_0 + 1) {
        (void)ResetEvent(impl_->wake);
    }
#else
    struct pollfd fds[2] = {{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0},
                            {.fd = impl_->wake_pipe[0], .events = POLLIN, .revents = 0}};
    const int ms = static_cast<int>(std::max(0.0, capped));
    const int ready = poll(fds, 2, ms);
    if (ready > 0 && (fds[1].revents & POLLIN) != 0) {
        char drain[64];
        while (read(impl_->wake_pipe[0], drain, sizeof(drain)) > 0) {
        }
    }
#endif
}

auto TuiSurface::request_wake() -> void {
#ifdef AURORA_PLATFORM_WINDOWS
    if (impl_->wake != nullptr) {
        (void)SetEvent(impl_->wake);
    }
#else
    if (impl_->wake_pipe[1] >= 0) {
        const char byte = 1;
        const ssize_t ignored = write(impl_->wake_pipe[1], &byte, 1);
        (void)ignored;
    }
#endif
}

auto TuiSurface::set_event_handler(EventHandler h) -> void { impl_->handler = std::move(h); }

auto TuiSurface::gpu_backend() -> rhi::RhiFrameSink * { return &impl_->rhi; }

}  // namespace aurora

#endif  // AURORA_BACKEND_TUI
