#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "aurora/core/result.h"

namespace aurora {

/// @brief Single enum member name and value pair.
/// @tparam E Scoped enumeration type.
template <typename E>
struct EnumEntry {
    std::string_view name;  ///< Exact C++ member identifier spelling.
    E value;  ///< Declared enumerator value.
    bool operator==(const EnumEntry &) const = default;
};

/// @brief Enum string traits primary template (specialized via registration macros).
/// @tparam E Scoped enumeration type.
template <typename E>
struct EnumTraits;

namespace detail {

/// @brief Structural string literal wrapper usable as a C++20 non-type template parameter.
/// @tparam N Character array length including trailing null terminator.
template <std::size_t N>
struct FixedString {
    std::array<char, N> text{};  ///< Null-terminated string contents.
    constexpr FixedString() = default;
    consteval FixedString(const char (&s)[N]) { std::copy_n(s, N, text.begin()); }
    constexpr bool operator==(const FixedString &) const = default;
    /// @brief View of the string contents without the trailing null character.
    /// @return String view over text.
    [[nodiscard]] constexpr auto view() const noexcept -> std::string_view {
        return std::string_view{text.data(), N - 1};
    }
};

/// @brief Count non-empty comma-separated tokens in a stringized list.
/// @param list Stringized macro argument list.
/// @return Token count after ignoring whitespace around commas.
[[nodiscard]] consteval auto count_tokens(std::string_view list) noexcept -> std::size_t {
    std::size_t n = 0;
    bool active = false;
    for (const char c : list) {
        if (c == ',') {
            if (active) {
                ++n;
                active = false;
            }
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            active = true;
        }
    }
    if (active) {
        ++n;
    }
    return n;
}

/// @brief Extract unqualified member names from a stringized list into a fixed array.
/// @tparam N Token count.
/// @param list Stringized list of member names (each optionally prefixed with Scope::).
/// @return Array of trimmed unqualified identifiers.
template <std::size_t N>
[[nodiscard]] consteval auto parse_names(std::string_view list) -> std::array<std::string_view, N> {
    std::array<std::string_view, N> out{};
    std::size_t idx = 0;
    std::size_t start = 0;
    auto push_token = [&](std::size_t end) consteval -> void {
        while (start < end &&
               (list[start] == ' ' || list[start] == '\t' || list[start] == '\n' || list[start] == '\r')) {
            ++start;
        }
        while (end > start &&
               (list[end - 1] == ' ' || list[end - 1] == '\t' || list[end - 1] == '\n' || list[end - 1] == '\r')) {
            --end;
        }
        std::string_view tok = list.substr(start, end - start);
        if (const auto sep = tok.rfind("::"); sep != std::string_view::npos) {
            tok.remove_prefix(sep + 2);
        }
        if (idx < N) {
            out.at(idx) = tok;
            ++idx;
        }
    };
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i] == ',') {
            push_token(i);
            start = i + 1;
        }
    }
    push_token(list.size());
    return out;
}

/// @brief Reusable constexpr implementation backing each specialized EnumTraits.
/// @tparam E Scoped enumeration type.
/// @tparam IsFlags True for bitwise flag enums, false for single-value enums.
/// @tparam Qual Relative-to-aurora C++ qualifier literal (e.g. "FontWeight").
/// @tparam Values std::array of enumerator values in declaration order.
/// @tparam Raw Stringized raw argument list holding names in matching order.
template <typename E, bool IsFlags, FixedString Qual, auto Values, FixedString Raw>
struct EnumTraitsModel {
    using Entry = EnumEntry<E>;

    /// @brief Number of declared members in the registration list.
    static constexpr std::size_t AURORA_ENUM_COUNT = detail::count_tokens(Raw.view());

    /// @brief Unqualified member names in declaration order.
    static constexpr auto AURORA_ENUM_NAMES = detail::parse_names<AURORA_ENUM_COUNT>(Raw.view());

    static_assert(Values.size() == AURORA_ENUM_COUNT, "EnumTraits name and value count mismatch");

    /// @brief Entry table pairing member names with enumerator values.
    static constexpr std::array<Entry, AURORA_ENUM_COUNT> AURORA_ENUM_TABLE =
        []<std::size_t... I>(std::index_sequence<I...>) {
            return std::array<Entry, AURORA_ENUM_COUNT>{Entry{AURORA_ENUM_NAMES[I], Values[I]}...};
        }(std::make_index_sequence<AURORA_ENUM_COUNT>{});

    /// @brief Ordered table of all declared members (name and value).
    /// @return Reference to static constexpr entry table.
    [[nodiscard]] static constexpr auto entries() noexcept -> const std::array<Entry, AURORA_ENUM_COUNT> & {
        return AURORA_ENUM_TABLE;
    }

    /// @brief Whether this enum is a bitwise flag combination enum.
    /// @return True for flags enums, false otherwise.
    [[nodiscard]] static constexpr auto is_flags() noexcept -> bool { return IsFlags; }

    /// @brief Enum type qualifier path relative to namespace aurora.
    /// @return Stringized first macro argument (e.g. "webview::WebViewMode").
    [[nodiscard]] static constexpr auto cpp_qualifier() noexcept -> std::string_view { return Qual.view(); }

    /// @brief Flat enum short name used for props[].type (last segment of cpp_qualifier).
    /// @return Unqualified type name view.
    [[nodiscard]] static constexpr auto short_name() noexcept -> std::string_view {
        std::string_view q = Qual.view();
        const auto sep = q.rfind("::");
        if (sep != std::string_view::npos) {
            q.remove_prefix(sep + 2);
        }
        return q;
    }
};

/// @brief Storage size (including trailing NUL) of the candidate-list hint for enum E.
/// @tparam E Registered enum type.
/// @return Total characters reserved in the static hint buffer.
template <typename E>
[[nodiscard]] consteval auto hint_storage_size() noexcept -> std::size_t {
    const auto &tbl = EnumTraits<E>::entries();
    std::size_t n = std::string_view{"Expected one of: "}.size() + 1;
    bool first = true;
    for (const auto &entry : tbl) {
        n += entry.name.size() + (first ? 0 : 2);
        first = false;
    }
    return n;
}

// NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
/// @brief Build the static candidate-list hint literal for enum E.
/// @tparam E Registered enum type.
/// @tparam M Storage size in characters including trailing NUL.
/// @note 字符总数由 hint_storage_size 在编译期精确预留，pos 不会越过 M-1；此处刻意用
///       operator[]（不抛）而非 at()，以满足 noexcept 契约（at() 的越界抛出会触发
///       bugprone-exception-escape）。
template <typename E, std::size_t M>
[[nodiscard]] consteval auto make_hint_literal() noexcept -> FixedString<M> {
    FixedString<M> out{};
    constexpr std::string_view prefix = "Expected one of: ";
    const auto &tbl = EnumTraits<E>::entries();
    std::size_t pos = 0;
    for (const char ch : prefix) {
        out.text[pos++] = ch;
    }
    bool first = true;
    for (const auto &entry : tbl) {
        if (!first) {
            out.text[pos++] = ',';
            out.text[pos++] = ' ';
        }
        first = false;
        for (const char ch : entry.name) {
            out.text[pos++] = ch;
        }
    }
    out.text[pos] = '\0';
    return out;
}
// NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)

/// @brief Compile-time candidate hint literal storage for enum E (static storage duration).
/// @tparam E Registered enum type.
template <typename E>
struct EnumHintStorage {
    static constexpr auto AURORA_ENUM_HINT = make_hint_literal<E, hint_storage_size<E>()>();
};

/// @brief Return the static candidate-list hint view for enum E.
/// @tparam E Registered enum type.
/// @return String view over static storage hint text (never dangles).
template <typename E>
[[nodiscard]] constexpr auto enum_hint_view() noexcept -> std::string_view {
    return EnumHintStorage<E>::AURORA_ENUM_HINT.view();
}

/// @brief Return all declared member short names for PropCodec / schema projection.
/// @tparam E Registered enum type.
/// @return Vector of member short names in declaration order.
template <typename E>
[[nodiscard]] auto enum_names_list() -> std::vector<std::string_view> {
    std::vector<std::string_view> out;
    out.reserve(EnumTraits<E>::entries().size());
    for (const auto &entry : EnumTraits<E>::entries()) {
        out.push_back(entry.name);
    }
    return out;
}

/// @brief Return all declared member short names as owning strings for PropDescriptor::enum_values.
/// @tparam E Registered enum type.
/// @return Vector of owning member name strings in declaration order.
template <typename E>
[[nodiscard]] auto enum_name_strings() -> std::vector<std::string> {
    std::vector<std::string> out;
    out.reserve(EnumTraits<E>::entries().size());
    for (const auto &entry : EnumTraits<E>::entries()) {
        out.emplace_back(entry.name);
    }
    return out;
}

/// @brief Trim ASCII spaces and tabs from both ends of a string view.
/// @param s Input string view.
/// @return Trimmed view into s.
[[nodiscard]] constexpr auto trim_space_tab(std::string_view s) noexcept -> std::string_view {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

}  // namespace detail

/// @brief Concept for scoped enum types with a completed EnumTraits specialization.
/// @tparam E Candidate enumeration type.
template <typename E>
concept HasEnumTraits = std::is_enum_v<E> && requires { EnumTraits<E>::is_flags(); };

/// @brief Concept for registered single-value enums.
/// @tparam E Candidate enumeration type.
template <typename E>
concept StringifiableEnum = HasEnumTraits<E> && !EnumTraits<E>::is_flags();

/// @brief Concept for registered bitwise flags enums.
/// @tparam E Candidate enumeration type.
template <typename E>
concept FlagsEnum = HasEnumTraits<E> && EnumTraits<E>::is_flags();

/// @brief Concept for any registered enum handled by from_string.
/// @tparam E Candidate enumeration type.
template <typename E>
concept StringifiableOrFlagsEnum = StringifiableEnum<E> || FlagsEnum<E>;

/// @brief Convert a registered single-value enum to its exact C++ member name.
/// @tparam E Registered single-value enum type.
/// @param v Enumerator value.
/// @return Member name view, or empty string_view if v is not a declared enumerator.
template <StringifiableEnum E>
[[nodiscard]] constexpr auto to_string(E v) noexcept -> std::string_view {
    for (const auto &entry : EnumTraits<E>::entries()) {
        if (entry.value == v) {
            return entry.name;
        }
    }
    return {};
}

/// @brief Convert a registered flags enum to "None" or "A | B" member names.
/// @tparam E Registered flags enum type.
/// @param v Bitwise flag value.
/// @return Joined names, or empty std::string if v has unknown dirty bits.
template <FlagsEnum E>
[[nodiscard]] inline auto to_string(E v) -> std::string {
    using U = std::underlying_type_t<E>;
    const U bits = static_cast<U>(v);
    if (bits == 0) {
        for (const auto &entry : EnumTraits<E>::entries()) {
            if (static_cast<U>(entry.value) == 0) {
                return std::string{entry.name};
            }
        }
        return {};
    }
    U mask = 0;
    for (const auto &entry : EnumTraits<E>::entries()) {
        const U m = static_cast<U>(entry.value);
        if (m != 0) {
            mask |= m;
        }
    }
    if ((bits & ~mask) != 0) {
        return {};
    }
    std::string out;
    for (const auto &entry : EnumTraits<E>::entries()) {
        const U m = static_cast<U>(entry.value);
        if (m != 0 && (bits & m) == m) {
            if (!out.empty()) {
                out += " | ";
            }
            out.append(entry.name.data(), entry.name.size());
        }
    }
    return out;
}

/// @brief Parse a single-value or flags enum string using exact member names.
/// @tparam E Registered enum type (StringifiableOrFlagsEnum).
/// @param s Candidate string.
/// @return Parsed enum value, or GeneralInvalidEnumValue with static candidate hint.
template <StringifiableOrFlagsEnum E>
[[nodiscard]] inline auto from_string(std::string_view s) -> Result<E> {
    using U = std::underlying_type_t<E>;
    auto fail = []() -> Result<E> {
        return make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>());
    };
    if constexpr (StringifiableEnum<E>) {
        for (const auto &entry : EnumTraits<E>::entries()) {
            if (entry.name == s) {
                return entry.value;
            }
        }
        return fail();
    } else {
        if (s.empty()) {
            return fail();
        }
        U acc = 0;
        std::size_t pos = 0;
        for (;;) {
            const std::size_t bar = s.find('|', pos);
            const std::size_t end = (bar == std::string_view::npos) ? s.size() : bar;
            const std::string_view seg = detail::trim_space_tab(s.substr(pos, end - pos));
            if (seg.empty()) {
                return fail();
            }
            const EnumEntry<E> *hit = nullptr;
            for (const auto &entry : EnumTraits<E>::entries()) {
                if (entry.name == seg) {
                    hit = &entry;
                    break;
                }
            }
            if (hit == nullptr) {
                return fail();
            }
            const U m = static_cast<U>(hit->value);
            if (m == 0) {
                if (pos != 0 || bar != std::string_view::npos) {
                    return fail();
                }
                return hit->value;
            }
            acc |= m;
            if (bar == std::string_view::npos) {
                break;
            }
            pos = bar + 1;
        }
        return static_cast<E>(acc);
    }
}

/// @brief Register member names and values of a single-value enum beside its declaration.
/// @param TYPE Enum type path relative to namespace aurora.
/// @param ... Enumerators in declaration order (e.g. FontWeight::Thin).
#define AURORA_ENUM_STRINGIFY(TYPE, ...) \
    template <>                          \
    struct EnumTraits<TYPE>              \
        : aurora::detail::EnumTraitsModel<TYPE, false, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}

/// @brief Register member names and values of a flags enum beside its declaration.
/// @param TYPE Flags enum type path relative to namespace aurora.
/// @param ... Flag enumerators in declaration order.
#define AURORA_ENUM_STRINGIFY_FLAGS(TYPE, ...) \
    template <>                                \
    struct EnumTraits<TYPE>                    \
        : aurora::detail::EnumTraitsModel<TYPE, true, #TYPE, std::to_array<TYPE>({__VA_ARGS__}), #__VA_ARGS__> {}

}  // namespace aurora

#include "aurora/core/enum_traits.gen.h"
