/// @brief JSON 字符串转义共享实现（dump.cpp 与 core/result.cpp 共用，避免两套转义口径）。
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace aurora::json::detail {

/// @brief 追加 `\uXXXX`（小写十六进制，4 位）。
/// @param out 输出缓冲。
/// @param cp 待写入的 Unicode 码点。
inline auto write_u_escape(std::string &out, std::uint32_t cp) -> void {
    static constexpr std::string_view HEX_DIGITS{"0123456789abcdef"};
    out += "\\u";
    out.push_back(HEX_DIGITS[(cp >> 12U) & 0xFU]);
    out.push_back(HEX_DIGITS[(cp >> 8U) & 0xFU]);
    out.push_back(HEX_DIGITS[(cp >> 4U) & 0xFU]);
    out.push_back(HEX_DIGITS[cp & 0xFU]);
}

/// @brief 解码 `s[i]` 起始的 UTF-8 序列；非法则按单字节返回（保底不崩）。
/// @param s 输入字符串。
/// @param i 序列起始字节下标。
/// @return 码点与消耗字节数。
[[nodiscard]] inline auto decode_utf8(std::string_view s, std::size_t i) noexcept
    -> std::pair<std::uint32_t, std::size_t> {
    const auto c0 = static_cast<unsigned char>(s[i]);
    std::size_t len = 0;
    std::uint32_t cp = 0;
    if ((c0 & 0xE0U) == 0xC0U) {
        len = 2;
        cp = c0 & 0x1FU;
    } else if ((c0 & 0xF0U) == 0xE0U) {
        len = 3;
        cp = c0 & 0x0FU;
    } else if ((c0 & 0xF8U) == 0xF0U) {
        len = 4;
        cp = c0 & 0x07U;
    } else {
        return {c0, 1};
    }
    if (i + len > s.size()) {
        return {c0, 1};
    }
    for (std::size_t k = 1; k < len; ++k) {
        const auto ck = static_cast<unsigned char>(s[i + k]);
        if ((ck & 0xC0U) != 0x80U) {
            return {c0, 1};
        }
        cp = (cp << 6U) | (ck & 0x3FU);
    }
    return {cp, len};
}

/// @brief 该字节是否需要单独处理（转义 / 控制字符 / ASCII 化）。
/// @param c 待检查字节。
/// @param ensure_ascii 是否把非 ASCII 字节转为 `\u` 转义。
/// @return 需要单独处理时返回 true。
[[nodiscard]] inline auto needs_escape(unsigned char c, bool ensure_ascii) noexcept -> bool {
    return c == '"' || c == '\\' || c < 0x20U || (ensure_ascii && c >= 0x80U);
}

/// @brief 转义写入字符串字面量（含引号）。`/` 不转义（RFC 惯例）。
/// @param s 原始字符串。
/// @param out 输出缓冲（追加写入）。
/// @param ensure_ascii 是否把非 ASCII 字符转为 `\uXXXX`。
/// @note 连续无需转义的字节按整段追加，避免逐字节 `push_back`；输出与逐字节写法逐字节一致。
inline auto write_string(std::string_view s, std::string &out, bool ensure_ascii) -> void {
    out.push_back('"');
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (!needs_escape(c, ensure_ascii)) {
            const std::size_t run = i;
            do {
                ++i;
            } while (i < s.size() && !needs_escape(static_cast<unsigned char>(s[i]), ensure_ascii));
            out.append(s.substr(run, i - run));
            continue;
        }
        switch (c) {
            case '"':
                out += "\\\"";
                ++i;
                continue;
            case '\\':
                out += "\\\\";
                ++i;
                continue;
            case '\b':
                out += "\\b";
                ++i;
                continue;
            case '\f':
                out += "\\f";
                ++i;
                continue;
            case '\n':
                out += "\\n";
                ++i;
                continue;
            case '\r':
                out += "\\r";
                ++i;
                continue;
            case '\t':
                out += "\\t";
                ++i;
                continue;
            default:
                break;
        }
        if (c < 0x20U) {
            write_u_escape(out, c);
            ++i;
            continue;
        }
        // 余下唯一情形：ensure_ascii 下的非 ASCII 字节，按码点转义（含代理对）。
        const auto [cp, len] = decode_utf8(s, i);
        if (cp > 0xFFFFU) {
            const std::uint32_t v = cp - 0x10000U;
            write_u_escape(out, 0xD800U + (v >> 10U));
            write_u_escape(out, 0xDC00U + (v & 0x3FFU));
        } else {
            write_u_escape(out, cp);
        }
        i += len;
    }
    out.push_back('"');
}

}  // namespace aurora::json::detail