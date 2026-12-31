#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "aurora/core/json.h"
#include "escape.h"

namespace aurora::json {

namespace {

/// @brief 追加换行 + 缩进（indent < 0 为紧凑模式，不换行）。
auto write_indent(std::string &out, int indent, std::size_t depth) -> void {
    if (indent < 0) {
        return;
    }
    out.push_back('\n');
    out.append(static_cast<std::size_t>(indent) * depth, ' ');
}

/// @brief 写入 Double：域外（NaN/Inf）硬失败；shortest round-trip；整值补 `.0` 后缀保类型可辨。
[[nodiscard]] auto write_double(std::string &out, double d) -> Result<void> {
    if (std::isnan(d) || std::isinf(d)) {
        ErrorParams params;
        params["detail"] = std::isnan(d) ? "NaN" : "Infinity";
        return make_error(ErrorCode::JsonValueNotSerializable, params);
    }
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, std::end(buf), d);
    if (ec != std::errc{}) {
        ErrorParams params;
        params["detail"] = "unrepresentable double";
        return make_error(ErrorCode::JsonValueNotSerializable, params);
    }
    const std::string_view text(buf, static_cast<std::size_t>(ptr - buf));
    out.append(text);
    if (text.find_first_of(".eE") == std::string_view::npos) {
        out += ".0";
    }
    return {};
}

[[nodiscard]] auto dump_value(const Value &v, std::string &out, const DumpOptions &opts, std::size_t depth)
    -> Result<void> {
    switch (v.type()) {
        case JsonType::Null:
            out += "null";
            return {};
        case JsonType::Bool:
            out += v.as_or<bool>(false) ? "true" : "false";
            return {};
        case JsonType::Int: {
            char buf[32];
            const auto [ptr, ec] = std::to_chars(buf, std::end(buf), v.as_or<std::int64_t>(0));
            (void)ec;
            out.append(buf, static_cast<std::size_t>(ptr - buf));
            return {};
        }
        case JsonType::UInt: {
            char buf[32];
            const auto [ptr, ec] = std::to_chars(buf, std::end(buf), v.as_or<std::uint64_t>(0));
            (void)ec;
            out.append(buf, static_cast<std::size_t>(ptr - buf));
            return {};
        }
        case JsonType::Double:
            return write_double(out, v.as_or<double>(0.0));
        case JsonType::RawNumber:
            // 外层 switch 已按 JsonType 分派，该 optional 在本分支恒有值；检查器无法建模这一约束。
            out.append(
                v.as_raw_number().value());  // NOLINT(bugprone-unchecked-optional-access) 保真：原样输出存储字面量
            return {};
        case JsonType::String:
            // 同上：JsonType::String 分派保证 as_string() 恒有值。
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
            detail::write_string(v.as_string().value(), out, opts.ensure_ascii);
            return {};
        case JsonType::Array: {
            if (v.empty()) {
                out += "[]";
                return {};
            }
            out.push_back('[');
            bool first = true;
            for (const Value &elem : v) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                write_indent(out, opts.indent, depth + 1);
                if (auto r = dump_value(elem, out, opts, depth + 1); !r.ok()) {
                    return r;
                }
            }
            write_indent(out, opts.indent, depth);
            out.push_back(']');
            return {};
        }
        case JsonType::Object: {
            if (v.empty()) {
                out += "{}";
                return {};
            }
            out.push_back('{');
            bool first = true;
            for (const Entry &e : v.entries()) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                write_indent(out, opts.indent, depth + 1);
                detail::write_string(e.key, out, opts.ensure_ascii);
                out.push_back(':');
                if (opts.indent >= 0) {
                    out.push_back(' ');
                }
                if (auto r = dump_value(e.value, out, opts, depth + 1); !r.ok()) {
                    return r;
                }
            }
            write_indent(out, opts.indent, depth);
            out.push_back('}');
            return {};
        }
    }
    return {};
}

}  // namespace

auto dump_into(const Value &v, std::string &out, DumpOptions opts) -> Result<void> {
    return dump_value(v, out, opts, 0);
}

auto dump(const Value &v, DumpOptions opts) -> Result<std::string> {
    std::string out;
    if (auto r = dump_value(v, out, opts, 0); !r.ok()) {
        return r.error();
    }
    return out;
}

}  // namespace aurora::json
