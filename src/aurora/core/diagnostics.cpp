#include "aurora/core/diagnostics.h"

#include <utility>

#include "aurora/core/json.h"
#include "aurora/core/strict_mode.h"

namespace aurora {

void Diagnostics::record(Diagnostic &&diagnostic, bool is_degraded) {
    if (diagnostic.code_enum == ErrorCode::GeneralUnknown) {
        diagnostic.severity = is_degraded ? ErrorSeverity::Error : ErrorSeverity::Warning;
    }

    const bool severe = diagnostic.severity == ErrorSeverity::Error || diagnostic.severity == ErrorSeverity::Fatal;
    const LogLevel level = severe ? LogLevel::Error : LogLevel::Warn;
    Logger &logger = Logger::instance();
    if (logger.is_enabled() && level >= logger.level()) {
        logger.log(AURORA_FILE_NAME, __LINE__, level, "diagnostics", diagnostic.to_json());
    }

    Diagnostics &self = instance();
    self.log_.push_back(std::move(diagnostic));
    if (self.recent_.size() >= AURORA_RECENT_CAP) {
        self.recent_.erase(self.recent_.begin());
    }
    self.recent_.push_back(self.log_.back());
}

void Diagnostics::apply_context(Error &error, DiagnosticContext context) {
    if (!context.where.empty()) {
        error.set_where_override(std::string(context.where));
    }
    if (!context.code.empty()) {
        if (const ErrorMeta *meta = find_error_by_slug(context.code)) {
            error.code_enum = meta->code;
            error.severity = meta->severity;
            error.has_code_ = true;
        } else {
            error.set_code_override(std::string(context.code));
        }
    }
}

void Diagnostics::report_string(std::string_view message, DiagnosticContext context, bool is_degraded) {
    Error error;
    error.message = std::string(message);
    apply_context(error, context);
    record(Diagnostic(std::move(error)), is_degraded);
}

void Diagnostics::report(std::string_view message, DiagnosticContext context) {
    report_string(message, context, false);
}

void Diagnostics::report(const Error &error, bool is_degraded) { record(Diagnostic(error), is_degraded); }

void Diagnostics::warn(std::string_view message, DiagnosticContext context) { report_string(message, context, false); }

void Diagnostics::warn(const Error &error) { report(error, false); }

void Diagnostics::degraded(std::string_view message, DiagnosticContext context) {
    report_string(message, context, true);
    // 严格模式：降级即硬失败。不依赖 AURORA_ASSERT（NDEBUG 下会被剥离），
    // 改为 on_strict_failure 保证 Release/CI 构建也能被阻断（默认 std::terminate）。
    if (strict_mode() == StrictMode::On) {
        on_strict_failure("[strict] degraded diagnostic: " + std::string(context.code) + ": " + std::string(message));
    }
}

void Diagnostics::degraded(const Error &error, DiagnosticContext context) {
    Error copy(error);
    apply_context(copy, context);
    report(copy, true);
    if (strict_mode() == StrictMode::On) {
        on_strict_failure("[strict] degraded diagnostic: " + std::string(copy.code()) + ": " + copy.message);
    }
}

auto Diagnostics::take() -> std::vector<Diagnostic> {
    std::vector<Diagnostic> out = std::move(instance().log_);
    instance().log_.clear();
    return out;
}

auto Diagnostics::count() -> std::size_t { return instance().log_.size(); }

auto Diagnostics::get_last_diagnostics() -> std::vector<Diagnostic> { return instance().recent_; }

auto Diagnostics::explain_diagnostic(std::string_view code) -> std::string {
    // 表驱动：诊断码即 errors.toml 的 slug，解释文本取自 ErrorMeta.hint（单一声明源）。
    if (const ErrorMeta *meta = find_error_by_slug(code)) {
        return std::string(meta->hint);
    }
    return std::string("Unknown diagnostic code '") + std::string(code) +
           "'. Available codes are listed in codespec/ERROR_CATALOG.md.";
}

auto Diagnostics::explain_diagnostic(ErrorCode code) -> std::string { return explain_diagnostic(slug(code)); }

auto Diagnostics::instance() -> Diagnostics & {
    static Diagnostics inst;
    return inst;
}

}  // namespace aurora