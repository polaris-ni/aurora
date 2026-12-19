#include "aurora/window/detail/tui_input_translate.h"

#ifdef AURORA_BACKEND_TUI

#include <algorithm>
#include <string_view>
#include <vector>

#include "aurora/core/utf8.h"

namespace aurora::window::detail {

namespace {

/// @brief 把 CSI 修饰参数（xterm 口径 `1 + 位掩码`）折算为修饰位。
/// @param param 修饰参数（1 = 无修饰）。
/// @return 修饰位组合。
auto modifiers_from_param(int param) -> ModifierKey {
    if (param <= 1) {
        return ModifierKey::None;
    }
    const int bits = param - 1;
    auto mods = ModifierKey::None;
    if ((bits & 1) != 0) {
        mods = mods | ModifierKey::Shift;
    }
    if ((bits & 2) != 0) {
        mods = mods | ModifierKey::Alt;
    }
    if ((bits & 4) != 0) {
        mods = mods | ModifierKey::Control;
    }
    return mods;
}

/// @brief 拆分 `;` 分隔的 CSI 参数串。
/// @param payload 参数字节。
/// @return 整数参数表（无法解析的段被跳过）。
auto split_params(const std::string &payload) -> std::vector<int> {
    std::vector<int> out;
    std::size_t start = 0;
    while (start <= payload.size()) {
        const std::size_t sep = payload.find(';', start);
        const std::string_view part =
            std::string_view{payload}.substr(start, sep == std::string::npos ? std::string::npos : sep - start);
        int value = 0;
        bool any = false;
        for (const char ch : part) {
            if (ch < '0' || ch > '9') {
                any = false;
                break;
            }
            value = (value * 10) + (ch - '0');
            any = true;
        }
        out.push_back(any ? value : 0);
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    return out;
}

/// @brief `~` 类功能键码 → 逻辑键码。
/// @param code 功能键数字码。
/// @return 对应键码；未收录为 `KeyCode::Unknown`。
auto function_key(int code) -> KeyCode {
    switch (code) {
        case 1:
        case 7:
            return KeyCode::Home;
        case 2:
            return KeyCode::Insert;
        case 3:
            return KeyCode::Delete;
        case 4:
        case 8:
            return KeyCode::End;
        case 5:
            return KeyCode::PageUp;
        case 6:
            return KeyCode::PageDown;
        case 11:
            return KeyCode::F1;
        case 12:
            return KeyCode::F2;
        case 13:
            return KeyCode::F3;
        case 14:
            return KeyCode::F4;
        case 15:
            return KeyCode::F5;
        case 17:
            return KeyCode::F6;
        case 18:
            return KeyCode::F7;
        case 19:
            return KeyCode::F8;
        case 20:
            return KeyCode::F9;
        case 21:
            return KeyCode::F10;
        case 23:
            return KeyCode::F11;
        case 24:
            return KeyCode::F12;
        default:
            return KeyCode::Unknown;
    }
}

/// @brief 方向/导航类 CSI 终止字节 → 逻辑键码。
/// @param final_byte CSI 终止字节。
/// @return 对应键码；未收录为 `KeyCode::Unknown`。
auto navigation_key(char final_byte) -> KeyCode {
    switch (final_byte) {
        case 'A':
            return KeyCode::ArrowUp;
        case 'B':
            return KeyCode::ArrowDown;
        case 'C':
            return KeyCode::ArrowRight;
        case 'D':
            return KeyCode::ArrowLeft;
        case 'H':
            return KeyCode::Home;
        case 'F':
            return KeyCode::End;
        default:
            return KeyCode::Unknown;
    }
}

/// @brief 可打印 ASCII → 逻辑键码与「需 Shift」标志。
/// @param c ASCII 字节（0x20~0x7E）。
/// @param key 输出键码。
/// @param shifted 输出是否需要 Shift。
/// @return 可映射为 true；否则 false。
auto map_printable(unsigned char c, KeyCode &key, bool &shifted) -> bool {
    shifted = false;
    if (c >= 'a' && c <= 'z') {
        key = static_cast<KeyCode>(static_cast<int>(KeyCode::A) + (c - 'a'));
        return true;
    }
    if (c >= 'A' && c <= 'Z') {
        key = static_cast<KeyCode>(static_cast<int>(KeyCode::A) + (c - 'A'));
        shifted = true;
        return true;
    }
    if (c >= '0' && c <= '9') {
        key = static_cast<KeyCode>(static_cast<int>(KeyCode::D0) + (c - '0'));
        return true;
    }
    switch (c) {
        case ' ':
            key = KeyCode::Space;
            return true;
        case '-':
            key = KeyCode::Minus;
            return true;
        case '=':
            key = KeyCode::Equal;
            return true;
        case '[':
            key = KeyCode::LeftBracket;
            return true;
        case ']':
            key = KeyCode::RightBracket;
            return true;
        case '\\':
            key = KeyCode::Backslash;
            return true;
        case ';':
            key = KeyCode::Semicolon;
            return true;
        case '\'':
            key = KeyCode::Quote;
            return true;
        case ',':
            key = KeyCode::Comma;
            return true;
        case '.':
            key = KeyCode::Period;
            return true;
        case '/':
            key = KeyCode::Slash;
            return true;
        case '`':
            key = KeyCode::Backquote;
            return true;
        case '_':
            key = KeyCode::Minus;
            shifted = true;
            return true;
        case '+':
            key = KeyCode::Equal;
            shifted = true;
            return true;
        case '{':
            key = KeyCode::LeftBracket;
            shifted = true;
            return true;
        case '}':
            key = KeyCode::RightBracket;
            shifted = true;
            return true;
        case '|':
            key = KeyCode::Backslash;
            shifted = true;
            return true;
        case ':':
            key = KeyCode::Semicolon;
            shifted = true;
            return true;
        case '"':
            key = KeyCode::Quote;
            shifted = true;
            return true;
        case '<':
            key = KeyCode::Comma;
            shifted = true;
            return true;
        case '>':
            key = KeyCode::Period;
            shifted = true;
            return true;
        case '?':
            key = KeyCode::Slash;
            shifted = true;
            return true;
        case '~':
            key = KeyCode::Backquote;
            shifted = true;
            return true;
        case '!':
            key = KeyCode::D1;
            shifted = true;
            return true;
        case '@':
            key = KeyCode::D2;
            shifted = true;
            return true;
        case '#':
            key = KeyCode::D3;
            shifted = true;
            return true;
        case '$':
            key = KeyCode::D4;
            shifted = true;
            return true;
        case '%':
            key = KeyCode::D5;
            shifted = true;
            return true;
        case '^':
            key = KeyCode::D6;
            shifted = true;
            return true;
        case '&':
            key = KeyCode::D7;
            shifted = true;
            return true;
        case '*':
            key = KeyCode::D8;
            shifted = true;
            return true;
        case '(':
            key = KeyCode::D9;
            shifted = true;
            return true;
        case ')':
            key = KeyCode::D0;
            shifted = true;
            return true;
        default:
            return false;
    }
}

}  // namespace

TuiInputTranslator::TuiInputTranslator(int cell_width, int cell_height)
    : cell_w_(std::max(1, cell_width)), cell_h_(std::max(1, cell_height)) {}

auto TuiInputTranslator::set_cell_size(int cell_width, int cell_height) -> void {
    cell_w_ = std::max(1, cell_width);
    cell_h_ = std::max(1, cell_height);
}

auto TuiInputTranslator::emit_key(KeyCode key, ModifierKey mods, const Emit &emit) -> void {
    KeyEvent e;
    e.key = static_cast<int>(key);
    e.action = KeyAction::Down;
    e.modifiers = mods;
    emit(e);
}

auto TuiInputTranslator::emit_text(std::string text, const Emit &emit) -> void {
    TextInputEvent e;
    e.text = std::move(text);
    emit(e);
}

auto TuiInputTranslator::feed(const std::uint8_t *data, std::size_t size, const Emit &emit) -> void {
    if (data != nullptr && size > 0) {
        pending_.append(reinterpret_cast<const char *>(data),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
                        size);
    }
    std::size_t pos = 0;
    while (pos < pending_.size()) {
        const auto c = static_cast<unsigned char>(pending_[pos]);
        if (c == 0x1bU) {
            if (!parse_escape(pos, emit)) {
                break;  // 残缺转义序列：保留待补
            }
            continue;
        }
        if (c == 0x03U) {
            emit_key(KeyCode::C, ModifierKey::Control, emit);  // Ctrl+C：TuiSurface 据此置关闭位
            ++pos;
            continue;
        }
        if (c == 0x0DU || c == 0x0AU) {
            emit_key(KeyCode::Enter, ModifierKey::None, emit);
            ++pos;
            continue;
        }
        if (c == 0x09U) {
            emit_key(KeyCode::Tab, ModifierKey::None, emit);
            ++pos;
            continue;
        }
        if (c == 0x7FU) {
            emit_key(KeyCode::Backspace, ModifierKey::None, emit);
            ++pos;
            continue;
        }
        if (c >= 0x01U && c <= 0x1AU) {
            const int index = static_cast<int>(c) - 1;  // 0x01 → A
            if (index >= 0 && index < 26) {
                const auto key = static_cast<KeyCode>(static_cast<int>(KeyCode::A) + index);
                emit_key(key, ModifierKey::Control, emit);
            }
            ++pos;
            continue;
        }
        if (c >= 0x20U && c < 0x7FU) {
            auto key = KeyCode::Unknown;
            bool shifted = false;
            if (map_printable(c, key, shifted)) {
                const ModifierKey mods = shifted ? ModifierKey::Shift : ModifierKey::None;
                emit_key(key, mods, emit);
                emit_text(std::string(1, static_cast<char>(c)), emit);
            }
            ++pos;
            continue;
        }
        if (c >= 0x80U) {
            const int want = utf8_cp_len(c);
            if (want <= 0 || static_cast<std::size_t>(want) > pending_.size() - pos) {
                break;  // 残缺 UTF-8：保留待补
            }
            emit_text(pending_.substr(pos, static_cast<std::size_t>(want)), emit);
            pos += static_cast<std::size_t>(want);
            continue;
        }
        ++pos;  // 其余控制字节（NUL 等）无事件语义，直接丢弃
    }
    pending_.erase(0, pos);
}

auto TuiInputTranslator::parse_escape(std::size_t &pos, const Emit &emit) -> bool {
    if (pos + 1 >= pending_.size()) {
        return false;  // 仅有 ESC：可能是残缺序列的起点
    }
    const auto next = static_cast<unsigned char>(pending_[pos + 1]);
    if (next == '[') {
        std::size_t final_at = pos + 2;
        while (final_at < pending_.size()) {
            const auto b = static_cast<unsigned char>(pending_[final_at]);
            if (b >= 0x40U && b <= 0x7EU) {
                break;
            }
            ++final_at;
        }
        if (final_at >= pending_.size()) {
            return false;  // CSI 体未完结
        }
        const std::string payload = pending_.substr(pos + 2, final_at - (pos + 2));
        parse_csi(payload, pending_[final_at], emit);
        pos = final_at + 1;
        return true;
    }
    if (next == 'O') {
        if (pos + 2 >= pending_.size()) {
            return false;
        }
        const char final_byte = pending_[pos + 2];
        switch (final_byte) {
            case 'P':
                emit_key(KeyCode::F1, ModifierKey::None, emit);
                break;
            case 'Q':
                emit_key(KeyCode::F2, ModifierKey::None, emit);
                break;
            case 'R':
                emit_key(KeyCode::F3, ModifierKey::None, emit);
                break;
            case 'S':
                emit_key(KeyCode::F4, ModifierKey::None, emit);
                break;
            default: {
                const KeyCode nav = navigation_key(final_byte);
                if (nav != KeyCode::Unknown) {
                    emit_key(nav, ModifierKey::None, emit);
                }
                break;
            }
        }
        pos += 3;
        return true;
    }
    if (next == 0x1bU) {
        emit_key(KeyCode::Escape, ModifierKey::None, emit);
        pos += 1;
        return true;
    }
    // ESC + 可打印字节：Alt 组合（不注入 Alt 文本，保持「Alt+键」语义）。
    auto key = KeyCode::Unknown;
    bool shifted = false;
    if (map_printable(next, key, shifted)) {
        auto mods = ModifierKey::Alt;
        if (shifted) {
            mods = mods | ModifierKey::Shift;
        }
        emit_key(key, mods, emit);
    }
    pos += 2;
    return true;
}

auto TuiInputTranslator::parse_csi(const std::string &payload, char final_byte, const Emit &emit) -> void {
    if (!payload.empty() && payload.front() == '<') {
        parse_mouse(payload.substr(1), final_byte, emit);
        return;
    }
    const std::vector<int> params = split_params(payload);
    if (final_byte == '~') {
        const int code = params.empty() ? 0 : params.front();
        const KeyCode key = function_key(code);
        if (key == KeyCode::Unknown) {
            return;
        }
        auto mods = ModifierKey::None;
        if (params.size() >= 2) {
            mods = modifiers_from_param(params.back());
        }
        emit_key(key, mods, emit);
        return;
    }
    if (final_byte == 'Z') {
        emit_key(KeyCode::Tab, ModifierKey::Shift, emit);
        return;
    }
    const KeyCode nav = navigation_key(final_byte);
    if (nav == KeyCode::Unknown) {
        return;
    }
    auto mods = ModifierKey::None;
    if (params.size() >= 2) {
        mods = modifiers_from_param(params.back());
    }
    emit_key(nav, mods, emit);
}

auto TuiInputTranslator::parse_mouse(const std::string &payload, char final_byte, const Emit &emit) const -> void {
    const std::vector<int> params = split_params(payload);
    if (params.size() < 3) {
        return;
    }
    const int bits = params[0];
    const int col = std::max(0, params[1] - 1);
    const int row = std::max(0, params[2] - 1);
    const Point position{.x = static_cast<float>(col * cell_w_), .y = static_cast<float>(row * cell_h_)};
    auto mods = ModifierKey::None;
    if ((bits & 4) != 0) {
        mods = mods | ModifierKey::Shift;
    }
    if ((bits & 8) != 0) {
        mods = mods | ModifierKey::Alt;
    }
    if ((bits & 16) != 0) {
        mods = mods | ModifierKey::Control;
    }
    if ((bits & 64) != 0) {
        // 滚轮：64 = 上滚 / 65 = 下滚 / 66 = 左 / 67 = 右。
        ScrollEvent e;
        e.position = position;
        e.modifiers = mods;
        switch (bits & 3) {
            case 0:
                e.delta_y = 1.0F;
                break;
            case 1:
                e.delta_y = -1.0F;
                break;
            case 2:
                e.delta_x = -1.0F;
                break;
            default:
                e.delta_x = 1.0F;
                break;
        }
        emit(e);
        return;
    }
    MouseEvent e;
    e.position = position;
    e.local_position = position;
    e.modifiers = mods;
    switch (bits & 3) {
        case 1:
            e.button = MouseButton::Middle;
            break;
        case 2:
            e.button = MouseButton::Right;
            break;
        default:
            e.button = MouseButton::Left;
            break;
    }
    if (final_byte == 'm') {
        e.action = MouseAction::Release;
    } else if ((bits & 32) != 0) {
        e.action = MouseAction::Move;
    } else {
        e.action = MouseAction::Press;
    }
    emit(e);
}

}  // namespace aurora::window::detail

#endif  // AURORA_BACKEND_TUI
