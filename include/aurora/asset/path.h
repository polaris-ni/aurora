#pragma once

#include <compare>
#include <string>
#include <string_view>

#include "aurora/core/result.h"

namespace aurora::asset {

/// @brief Validated ASCII logical asset path.
///
/// The public identity of an asset is a logical path, never a filesystem path
/// or an integer id. Segments are lowercase ASCII `[a-z0-9._-]`, separated by
/// `/`; absolute paths, drive letters, backslashes, empty segments, `.`, `..`,
/// leading/trailing `/`, `//`, control bytes and paths longer than 255 bytes
/// are rejected at construction time.
///
/// @note Thread: immutable value, thread-safe
/// @note Side-effects: none
class AssetPath {
  public:
    /// @brief Parse and validate a logical path.
    /// @param text Candidate path (ASCII).
    /// @return Valid AssetPath or `asset-path-invalid`.
    [[nodiscard]] static auto parse(std::string_view text) -> Result<AssetPath>;

    /// @brief Explicit root value used as a mount prefix or list root.
    /// @return Root path (`str()` == "/", internal prefix empty).
    [[nodiscard]] static auto root() -> AssetPath;

    /// @brief Path text; root renders as "/".
    /// @return Stable view into this value.
    [[nodiscard]] auto str() const -> std::string_view {
        return root_ ? std::string_view{"/"} : std::string_view{path_};
    }

    /// @brief Whether this is the explicit root value.
    /// @return true for `AssetPath::root()`.
    [[nodiscard]] auto is_root() const -> bool { return root_; }

    /// @brief Whether the logical path has no segments (root only).
    /// @return true for root; false for every parsed path.
    [[nodiscard]] auto empty() const -> bool { return path_.empty(); }

    /// @brief Number of path segments (root has zero).
    /// @return Segment count.
    [[nodiscard]] auto segment_count() const -> std::size_t;

    /// @brief Equality compares logical content (root equals only root).
    /// @return true when both identify the same logical path.
    [[nodiscard]] friend auto operator==(const AssetPath &, const AssetPath &) -> bool = default;

    /// @brief Lexicographic ordering by logical content.
    /// @return Three-way comparison result.
    [[nodiscard]] friend auto operator<=>(const AssetPath &, const AssetPath &) -> std::strong_ordering = default;

  private:
    AssetPath(std::string path, bool root) : path_(std::move(path)), root_(root) {}

    std::string path_;  ///< Normalized logical path; empty for root.
    bool root_ = false;  ///< Explicit root marker (parse never produces it).
};

}  // namespace aurora::asset