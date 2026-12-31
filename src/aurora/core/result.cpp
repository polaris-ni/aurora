#include "aurora/core/result.h"

#include <utility>

#include "aurora/core/enum_traits.h"
#include "json/escape.h"

namespace aurora {

struct Error::Detail {
    std::string hint;
    std::string where;
    std::string code;
};

Error::Error() = default;

Error::Error(const Error &other)
    : message(other.message), location_file_(other.location_file_),
      detail_(other.detail_ ? std::make_unique<Detail>(*other.detail_) : nullptr), static_hint_(other.static_hint_),
      location_line_(other.location_line_), code_enum(other.code_enum), severity(other.severity),
      has_code_(other.has_code_) {}

Error::Error(Error &&other) noexcept
    : message(std::move(other.message)), location_file_(other.location_file_), detail_(std::move(other.detail_)),
      static_hint_(other.static_hint_), location_line_(other.location_line_), code_enum(other.code_enum),
      severity(other.severity), has_code_(other.has_code_) {
    other.message.clear();
    other.location_file_ = nullptr;
    other.static_hint_ = {};
    other.location_line_ = 0;
    other.code_enum = ErrorCode::GeneralUnknown;
    other.severity = ErrorSeverity::Error;
    other.has_code_ = false;
}

auto Error::operator=(const Error &other) -> Error & {
    if (this == &other) {
        return *this;
    }
    message = other.message;
    location_file_ = other.location_file_;
    detail_ = other.detail_ ? std::make_unique<Detail>(*other.detail_) : nullptr;
    static_hint_ = other.static_hint_;
    location_line_ = other.location_line_;
    code_enum = other.code_enum;
    severity = other.severity;
    has_code_ = other.has_code_;
    return *this;
}

auto Error::operator=(Error &&other) noexcept -> Error & {
    if (this == &other) {
        return *this;
    }
    message = std::move(other.message);
    location_file_ = other.location_file_;
    detail_ = std::move(other.detail_);
    static_hint_ = other.static_hint_;
    location_line_ = other.location_line_;
    code_enum = other.code_enum;
    severity = other.severity;
    has_code_ = other.has_code_;
    other.message.clear();
    other.location_file_ = nullptr;
    other.static_hint_ = {};
    other.location_line_ = 0;
    other.code_enum = ErrorCode::GeneralUnknown;
    other.severity = ErrorSeverity::Error;
    other.has_code_ = false;
    return *this;
}

Error::~Error() = default;

auto Error::ensure_detail() -> Detail & {
    if (!detail_) {
        detail_ = std::make_unique<Detail>();
    }
    return *detail_;
}

void Error::set_hint_override(std::string hint) {
    if (hint.empty()) {
        if (detail_) {
            detail_->hint.clear();
        }
        return;
    }
    ensure_detail().hint = std::move(hint);
}

void Error::set_where_override(std::string where) {
    if (where.empty()) {
        if (detail_) {
            detail_->where.clear();
        }
        return;
    }
    ensure_detail().where = std::move(where);
}

void Error::set_code_override(std::string code) {
    if (code.empty()) {
        if (detail_) {
            detail_->code.clear();
        }
        return;
    }
    ensure_detail().code = std::move(code);
}

auto Error::code() const -> std::string_view {
    if (detail_ && !detail_->code.empty()) {
        return detail_->code;
    }
    if (has_code_ || code_enum != ErrorCode::GeneralUnknown) {
        return slug(code_enum);
    }
    return {};
}

auto Error::domain() const -> ErrorDomain { return aurora::domain(code_enum); }

auto Error::kind() const -> ErrorKind { return aurora::kind(code_enum); }

auto Error::retryable() const -> bool { return aurora::retryable(code_enum); }

auto Error::hint() const -> std::string_view {
    if (detail_ && !detail_->hint.empty()) {
        return detail_->hint;
    }
    if (!static_hint_.empty()) {
        return static_hint_;
    }
    if (has_code_ || code_enum != ErrorCode::GeneralUnknown) {
        return hint_of(code_enum);
    }
    return {};
}

auto Error::where() const -> std::string {
    if (detail_ && !detail_->where.empty()) {
        return detail_->where;
    }
    if (location_file_ == nullptr || location_line_ == 0) {
        return {};
    }
    std::string_view file(location_file_);
    const std::size_t slash = file.find_last_of("/\\");
    if (slash != std::string_view::npos) {
        file.remove_prefix(slash + 1);
    }
    std::string out;
    out.reserve(file.size() + 1 + 10);
    out.append(file);
    out.push_back(':');
    out += std::to_string(location_line_);
    return out;
}

auto Error::to_json() const -> std::string {
    const std::string_view slug_text = code();
    const std::string_view hint_text = hint();
    const std::string location = where();
    std::string out;
    out.reserve(96 + slug_text.size() + message.size() + location.size() + hint_text.size());
    out += "{\"code\":";
    json::detail::write_string(slug_text, out, false);
    out += ",\"message\":";
    json::detail::write_string(message, out, false);
    if (!location.empty()) {
        out += ",\"where\":";
        json::detail::write_string(location, out, false);
    }
    if (!hint_text.empty()) {
        out += ",\"hint\":";
        json::detail::write_string(hint_text, out, false);
    }
    out += ",\"code_enum\":";
    json::detail::write_string(aurora::to_string(code_enum), out, false);
    out += ",\"severity\":";
    json::detail::write_string(severity_slug(severity), out, false);
    out += ",\"domain\":";
    json::detail::write_string(domain_slug(domain()), out, false);
    out += ",\"kind\":";
    json::detail::write_string(kind_slug(kind()), out, false);
    out += ",\"retryable\":";
    out += retryable() ? "true" : "false";
    out += '}';
    return out;
}

auto make_error(ErrorCode code, const ErrorParams &params, std::string hint, std::source_location loc) -> Error {
    const auto &meta = AURORA_ERROR_TABLE.at(static_cast<std::size_t>(code));
    Error error;
    error.message = format_message(meta.message_tpl, params);
    error.code_enum = code;
    error.severity = meta.severity;
    error.has_code_ = true;
    error.location_file_ = loc.file_name();
    error.location_line_ = static_cast<std::uint32_t>(loc.line());
    if (!hint.empty()) {
        error.set_hint_override(std::move(hint));
    }
    return error;
}

auto make_error_raw(ErrorCode code, std::string message, ErrorOverrides overrides, std::source_location loc) -> Error {
    const auto &meta = AURORA_ERROR_TABLE.at(static_cast<std::size_t>(code));
    Error error;
    error.message = std::move(message);
    error.code_enum = code;
    error.severity = meta.severity;
    error.has_code_ = true;
    if (overrides.where.empty()) {
        error.location_file_ = loc.file_name();
        error.location_line_ = static_cast<std::uint32_t>(loc.line());
    } else {
        error.set_where_override(std::move(overrides.where));
    }
    if (!overrides.hint.empty()) {
        error.set_hint_override(std::move(overrides.hint));
    }
    return error;
}

auto make_error_static_hint(ErrorCode code, std::string_view static_hint, std::source_location loc) -> Error {
    const auto &meta = AURORA_ERROR_TABLE.at(static_cast<std::size_t>(code));
    Error error;
    error.message = std::string{meta.message_tpl};
    error.code_enum = code;
    error.severity = meta.severity;
    error.has_code_ = true;
    error.location_file_ = loc.file_name();
    error.static_hint_ = static_hint;
    error.location_line_ = static_cast<std::uint32_t>(loc.line());
    return error;
}

}  // namespace aurora