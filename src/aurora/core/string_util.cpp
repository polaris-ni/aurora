#include "aurora/core/string_util.h"

#include <cstdarg>
#include <cstdio>
#include <vector>

#include "aurora/core/log.h"

namespace aurora::internal {

// 故意保留 printf 风格 C 可变参实现（见 string_util.h 声明处的豁免说明）。
// NOLINTNEXTLINE(*-avoid-variadic-functions)
auto string_format(const char *fmt, ...) -> std::string {
    if (fmt == nullptr) {
        AURORA_LOG_WARN("string_util", "string_format received null format string; returning empty");
        return {};
    }

    va_list args;  // NOLINT(*-init-variables)
    va_start(args, fmt);
    va_list args_copy;  // NOLINT(*-init-variables)
    va_copy(args_copy, args);

    // 使用 args_copy 做第一次测长，避免在第一次调用后丢失 args 的状态
    const int needed = std::vsnprintf(nullptr, 0, fmt, args_copy);
    va_end(args_copy);

    if (needed < 0) {
        va_end(args);
        AURORA_LOG_WARN("string_util", "string_format: vsnprintf encoding failure; returning empty");
        return {};
    }
    if (needed == 0) {
        va_end(args);
        return {};
    }

    std::vector<char> buf(static_cast<std::size_t>(needed) + 1);
    std::vsnprintf(buf.data(), buf.size(), fmt, args);
    va_end(args);

    return std::string{buf.data(), static_cast<std::size_t>(needed)};
}

}  // namespace aurora::internal
