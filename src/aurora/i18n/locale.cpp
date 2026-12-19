// Aurora — 区域设置解析与协商（见 locale.h）。
//
// 纯函数实现：只做 ASCII 判定与子标签归并，不经 <cctype> / std::tolower——后者受进程
// locale 影响（CODING_STANDARDS.md 对 HTTP 字段名的同类口径），而语言标签本就只含 ASCII。
#include "aurora/i18n/locale.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace aurora {
namespace {

/// @brief 是否为 ASCII 字母。
/// @param c 待判定字符。
/// @return 是字母时为 true。
auto is_alpha(char c) -> bool { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/// @brief 是否为 ASCII 数字。
/// @param c 待判定字符。
/// @return 是数字时为 true。
auto is_digit(char c) -> bool { return c >= '0' && c <= '9'; }

/// @brief ASCII 小写化。
/// @param c 待转换字符。
/// @return 大写字母转小写，其余原样返回。
auto to_lower(char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

/// @brief ASCII 大写化。
/// @param c 待转换字符。
/// @return 小写字母转大写，其余原样返回。
auto to_upper(char c) -> char { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }

/// @brief 去除首尾空白（空格与制表符，含行尾 CR/LF）。
/// @param s 待裁剪视图。
/// @return 裁剪后的视图（指向原串）。
auto trim(std::string_view s) -> std::string_view {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

/// @brief 整串是否全为 ASCII 字母。
/// @param s 待判定视图。
/// @return 非空且全为字母时为 true。
auto all_alpha(std::string_view s) -> bool {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) -> bool { return is_alpha(c); });
}

/// @brief 整串是否全为 ASCII 数字。
/// @param s 待判定视图。
/// @return 非空且全为数字时为 true。
auto all_digit(std::string_view s) -> bool {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) -> bool { return is_digit(c); });
}

/// @brief 按 ASCII 小写化整串。
/// @param s 源视图。
/// @return 小写化后的新串。
auto lower_copy(std::string_view s) -> std::string {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(to_lower(c));
    }
    return out;
}

/// @brief 把语言标签切成子标签（`-` 与 `_` 同义；`.` 后编码与 `@` 后修饰符先截断）。
/// @param tag 原始标签。
/// @return 依出现顺序的子标签视图（指向原串；空段被跳过）。
auto split_tag(std::string_view tag) -> std::vector<std::string_view> {
    const std::size_t cut = tag.find_first_of(".@");
    if (cut != std::string_view::npos) {
        tag = tag.substr(0, cut);
    }
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= tag.size(); ++i) {
        if (i == tag.size() || tag[i] == '-' || tag[i] == '_') {
            if (i > start) {
                parts.push_back(tag.substr(start, i - start));
            }
            start = i + 1;
        }
    }
    return parts;
}

/// @brief 解析 q 权重（`0.8` / `1` / `.5` 形态），不做 locale 相关浮点解析。
/// @param s 权重文本。
/// @param out 解析结果写入处。
/// @return 解析成功时为 true；空串或含非数字字符时为 false。
auto parse_q(std::string_view s, double &out) -> bool {
    std::size_t i = 0;
    bool any = false;
    double value = 0.0;
    while (i < s.size() && is_digit(s[i])) {
        value = (value * 10.0) + static_cast<double>(s[i] - '0');
        ++i;
        any = true;
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < s.size() && is_digit(s[i])) {
            value += static_cast<double>(s[i] - '0') * scale;
            scale *= 0.1;
            ++i;
            any = true;
        }
    }
    if (!any || i != s.size()) {
        return false;
    }
    out = value;
    return true;
}

/// @brief 规范化一个区域设置（标签经解析后再拼装）。
/// @param loc 待规范化值。
/// @return 规范化副本。
auto normalize(const Locale &loc) -> Locale { return Locale::from_tag(loc.tag()); }

}  // namespace

auto Locale::from_tag(std::string_view tag) -> Locale {
    tag = trim(tag);
    const std::vector<std::string_view> parts = split_tag(tag);
    if (parts.empty()) {
        return Locale{};
    }
    const std::string_view language = parts.front();
    // 语言子标签：2–8 个 ASCII 字母（含 ISO 639-1/-3 与注册子标签）；`und` 是「未知」。
    if (!all_alpha(language) || language.size() < 2 || language.size() > 8) {
        return Locale{};
    }
    const std::string lang_lower = lower_copy(language);
    if (lang_lower == "und") {
        return Locale{};
    }

    Locale out;
    out.language = lang_lower;
    bool script_seen = false;
    bool region_seen = false;
    for (std::size_t k = 1; k < parts.size(); ++k) {
        const std::string_view part = parts[k];
        if (part.empty()) {
            continue;
        }
        // 单字符子标签（`x` 私有段、`u` 扩展段）之后整段不参与区域设置表达。
        if (part.size() == 1) {
            break;
        }
        // 4 字母 → 文字子标签（首字母大写）。
        if (!script_seen && part.size() == 4 && all_alpha(part)) {
            std::string script = lower_copy(part);
            script.front() = to_upper(script.front());
            out.script = std::move(script);
            script_seen = true;
            continue;
        }
        // 2 字母或 3 数字 → 地区子标签（大写）。
        if (!region_seen && ((part.size() == 2 && all_alpha(part)) || (part.size() == 3 && all_digit(part)))) {
            std::string region = lower_copy(part);
            for (char &c : region) {
                c = to_upper(c);
            }
            out.region = std::move(region);
            region_seen = true;
            continue;
        }
        // 变体（5–8 字母 / 4 位数字开头）与其余子标签：区域设置不表达，跳过。
    }
    return out;
}

auto parse_preferred_locales(std::string_view header) -> std::vector<Locale> {
    struct Weighted {
        Locale loc;
        double weight;
    };
    std::vector<Weighted> weighted;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= header.size(); ++i) {
        if (i != header.size() && header[i] != ',') {
            continue;
        }
        const std::string_view item = trim(header.substr(start, i - start));
        start = i + 1;
        if (item.empty()) {
            continue;
        }
        std::string_view tag = item;
        double weight = 1.0;
        const std::size_t semi = item.find(';');
        if (semi != std::string_view::npos) {
            tag = trim(item.substr(0, semi));
            // 参数段按 `;` 再拆，只认以 `q=` 打头的项（避免误命中 `xq=` 一类名字）。
            std::size_t param_start = semi + 1;
            while (param_start < item.size()) {
                std::size_t param_end = item.find(';', param_start);
                if (param_end == std::string_view::npos) {
                    param_end = item.size();
                }
                const std::string_view param = trim(item.substr(param_start, param_end - param_start));
                if (param.size() >= 2 && param[0] == 'q' && param[1] == '=') {
                    double parsed = 1.0;
                    if (parse_q(trim(param.substr(2)), parsed)) {
                        weight = parsed;
                    }
                }
                param_start = param_end + 1;
            }
        }
        if (tag.empty() || tag == "*") {
            continue;
        }
        if (weight <= 0.0) {
            continue;
        }
        weighted.push_back(Weighted{.loc = Locale::from_tag(tag), .weight = weight});
    }
    std::stable_sort(weighted.begin(), weighted.end(),
                     [](const Weighted &a, const Weighted &b) -> bool { return a.weight > b.weight; });
    std::vector<Locale> out;
    out.reserve(weighted.size());
    for (auto &entry : weighted) {
        out.push_back(std::move(entry.loc));
    }
    return out;
}

auto match_locale(const Locale &desired, std::span<const Locale> available) -> std::optional<Locale> {
    if (available.empty()) {
        return std::nullopt;
    }
    const Locale want = normalize(desired);

    std::vector<std::string> ladder;
    ladder.reserve(4);
    ladder.push_back(want.tag());
    if (!want.script.empty()) {
        ladder.push_back(want.language + '-' + want.script);
    }
    if (!want.region.empty()) {
        ladder.push_back(want.language + '-' + want.region);
    }
    ladder.push_back(want.language);

    for (const std::string &candidate_tag : ladder) {
        for (const Locale &candidate : available) {
            if (normalize(candidate).tag() == candidate_tag) {
                return candidate;
            }
        }
    }

    // 语言级兜底：script 相同 > region 相同 > 同语言任意变体；保持 available 的先后顺序。
    const Locale *script_hit = nullptr;
    const Locale *region_hit = nullptr;
    const Locale *any_hit = nullptr;
    for (const Locale &candidate : available) {
        const Locale norm = normalize(candidate);
        if (norm.language != want.language) {
            continue;
        }
        if (any_hit == nullptr) {
            any_hit = &candidate;
        }
        if (script_hit == nullptr && !want.script.empty() && norm.script == want.script) {
            script_hit = &candidate;
        }
        if (region_hit == nullptr && !want.region.empty() && norm.region == want.region) {
            region_hit = &candidate;
        }
    }
    if (script_hit != nullptr) {
        return *script_hit;
    }
    if (region_hit != nullptr) {
        return *region_hit;
    }
    if (any_hit != nullptr) {
        return *any_hit;
    }
    return std::nullopt;
}

auto match_locales(std::span<const Locale> preferred, std::span<const Locale> available) -> std::optional<Locale> {
    for (const Locale &want : preferred) {
        if (auto hit = match_locale(want, available)) {
            return hit;
        }
    }
    return std::nullopt;
}

}  // namespace aurora
