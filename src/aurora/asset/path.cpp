#include "aurora/asset/path.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace aurora::asset {

namespace {

[[nodiscard]] auto invalid_path(std::string_view text) -> Error {
    return make_error(ErrorCode::AssetPathInvalid, ErrorParams{{"path", std::string(text)}});
}

[[nodiscard]] auto is_lower_ascii(std::string_view text) -> bool {
    return std::all_of(text.begin(), text.end(), [](char c) {
        const bool digit = c >= '0' && c <= '9';
        const bool lower = c >= 'a' && c <= 'z';
        return digit || lower || c == '.' || c == '_' || c == '-';
    });
}

}  // namespace

auto AssetPath::parse(std::string_view text) -> Result<AssetPath> {
    if (text.empty() || text.size() > 255 || text.front() == '/' || text.back() == '/') {
        return invalid_path(text);
    }
    if (text.find("//") != std::string_view::npos) {
        return invalid_path(text);
    }
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t slash = text.find('/', start);
        const std::size_t end = slash == std::string_view::npos ? text.size() : slash;
        const std::string_view segment = text.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == ".." || !is_lower_ascii(segment)) {
            return invalid_path(text);
        }
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return AssetPath(std::string(text), false);
}

auto AssetPath::root() -> AssetPath { return {std::string{}, true}; }

auto AssetPath::segment_count() const -> std::size_t {
    if (root_ || path_.empty()) {
        return 0;
    }
    std::size_t count = 1;
    for (const char c : path_) {
        if (c == '/') {
            ++count;
        }
    }
    return count;
}

}  // namespace aurora::asset