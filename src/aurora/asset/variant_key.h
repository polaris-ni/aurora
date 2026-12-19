#pragma once

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/asset/manifest.h"

namespace aurora::asset::detail {

/// @brief Canonical variant key used for duplicate detection and source lookup.
/// @param variant Variant axes.
/// @return Stable string form (sorted tags, fixed scale precision).
[[nodiscard]] inline auto variant_key(const AssetVariantSpec &variant) -> std::string {
    std::ostringstream out;
    out << std::fixed << std::setprecision(6) << variant.scale << '|' << static_cast<int>(variant.appearance) << '|'
        << variant.locale << '|' << static_cast<int>(variant.platform) << '|';
    std::vector<std::pair<std::string, std::string>> tags;
    tags.reserve(variant.tags.size());
    for (const auto &tag : variant.tags) {
        tags.emplace_back(tag.key, tag.value);
    }
    std::sort(tags.begin(), tags.end());
    for (const auto &[key, value] : tags) {
        out << key << '=' << value << ';';
    }
    return out.str();
}

/// @brief Exact variant equality.
/// @param a Left variant.
/// @param b Right variant.
/// @return true when canonical keys match.
[[nodiscard]] inline auto variant_equal(const AssetVariantSpec &a, const AssetVariantSpec &b) -> bool {
    return variant_key(a) == variant_key(b);
}

/// @brief Whether a logical path is inside a prefix.
/// @param path Candidate path.
/// @param prefix Mount prefix (root matches everything).
/// @return true when `path` equals `prefix` or starts with `prefix + "/"`.
[[nodiscard]] inline auto path_has_prefix(const AssetPath &path, const AssetPath &prefix) -> bool {
    if (prefix.is_root()) {
        return true;
    }
    const std::string_view p = path.str();
    const std::string_view q = prefix.str();
    if (p == q) {
        return true;
    }
    return p.size() > q.size() && p.starts_with(q) && p[q.size()] == '/';
}

/// @brief Whether all requested tags appear in the candidate tag set.
/// @param request Requested tags.
/// @param candidate Candidate tags.
/// @return true when request is a subset of candidate (empty request is true).
[[nodiscard]] inline auto tag_subset(const std::vector<AssetTag> &request, const std::vector<AssetTag> &candidate)
    -> bool {
    for (const auto &wanted : request) {
        const bool found = std::any_of(candidate.begin(), candidate.end(), [&](const AssetTag &tag) {
            return tag.key == wanted.key && tag.value == wanted.value;
        });
        if (!found) {
            return false;
        }
    }
    return true;
}

}  // namespace aurora::asset::detail