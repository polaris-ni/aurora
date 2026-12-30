#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "aurora/asset/path.h"
#include "aurora/core/enum_traits.h"
#include "aurora/core/result.h"

namespace aurora::asset {

/// @brief Asset classification and loader selector.
///
/// `Auto` is request-only; every manifest entry names a concrete kind.
enum class AssetKind : std::uint8_t {
    Auto = 0,  ///< request-only: use the manifest entry kind
    Image = 1,  ///< raster image (PNG/JPEG/WebP/...)
    Svg = 2,  ///< SVG document decoded through the SVG loader
    Font = 3,  ///< font byte stream
    MessageCatalog = 4,  ///< AUM1 message catalog
    Binary = 5,  ///< opaque bytes
};

/// @brief Appearance axis used by asset variants.
enum class AssetAppearance : std::uint8_t {
    Any = 0,  ///< matches light and dark requests
    Light = 1,  ///< light appearance
    Dark = 2,  ///< dark appearance
};

/// @brief Platform axis used by asset variants.
enum class AssetPlatform : std::uint8_t {
    Any = 0,  ///< matches every platform
    Windows = 1,  ///< Windows
    MacOs = 2,  ///< macOS
    Linux = 3,  ///< Linux
    Wasm = 4,  ///< WebAssembly
};

/// @brief ASCII key/value tag used for ad-hoc variant selection.
struct AssetTag {
    std::string key;  ///< tag key
    std::string value;  ///< tag value

    /// @brief Compare key and value.
    /// @return true when both fields match.
    [[nodiscard]] friend auto operator==(const AssetTag &, const AssetTag &) -> bool = default;
};

/// @brief Variant request axes.
///
/// Scale defaults to 1.0, appearance/platform default to `Any`, locale empty
/// means "no locale preference", and an empty tag list disables the tag axis.
struct AssetVariant {
    float scale = 1.0F;  ///< requested scale factor
    AssetAppearance appearance = AssetAppearance::Any;  ///< requested appearance
    std::string locale;  ///< BCP 47 locale (ASCII), empty = any
    AssetPlatform platform = AssetPlatform::Any;  ///< requested platform
    std::vector<AssetTag> tags;  ///< requested tags (subset match)
};

/// @brief Variant axis attached to a manifest entry.
using AssetVariantSpec = AssetVariant;

/// @brief Immutable metadata attached to a loaded asset value.
struct AssetMeta {
    AssetPath path;  ///< logical asset path
    AssetKind kind = AssetKind::Binary;  ///< concrete kind
    AssetVariantSpec variant;  ///< resolved variant
    std::string hash;  ///< lowercase SHA-256 hex
    std::uint64_t size = 0;  ///< payload size in bytes
    std::string media_type;  ///< MIME type, may be empty
    std::string source;  ///< source name (for diagnostics)
};

/// @brief One concrete variant of a manifest entry.
struct AssetVariantEntry {
    AssetVariantSpec variant;  ///< variant axes
    std::string hash;  ///< lowercase SHA-256 hex
    std::string source;  ///< source-relative path
};

/// @brief One logical asset entry.
struct AssetEntry {
    AssetPath path;  ///< logical path
    AssetKind kind = AssetKind::Binary;  ///< concrete kind
    std::string media_type;  ///< MIME type
    std::vector<AssetVariantEntry> variants;  ///< concrete variants
    std::vector<AssetPath> depends_on;  ///< dependency paths
    std::vector<AssetTag> tags;  ///< entry-level tags
};

/// @brief Blob metadata for pack-backed manifests.
struct AssetBlob {
    std::uint64_t size = 0;  ///< payload size in bytes
    std::uint64_t offset = 0;  ///< offset relative to the pack blob area
    std::string codec = "store";  ///< "store" only in AUPK v1
};

/// @brief Parsed and validated asset manifest (JSON schema 1).
///
/// The manifest is the single authority for logical path -> kind -> variant ->
/// content hash -> blob. It is immutable after construction; `find` is O(1)
/// through an index built during parsing.
///
/// @note Thread: immutable value, thread-safe for const access
/// @note Side-effects: none
class AssetManifest {  // NOLINT(bugprone-exception-escape): value type of move-only containers
  public:
    /// @brief Empty manifest.
    AssetManifest() = default;

    /// @brief Parse a JSON manifest.
    /// @param text UTF-8 JSON text.
    /// @return Parsed manifest or `asset-manifest-corrupt`.
    [[nodiscard]] static auto from_json(std::string_view text) -> Result<AssetManifest>;

    /// @brief Build a manifest from already-validated entries (no blobs).
    /// @param assets Entries to validate, sort and index.
    /// @return Manifest or a duplicate/conflict error.
    [[nodiscard]] static auto from_entries(std::vector<AssetEntry> assets) -> Result<AssetManifest>;

    /// @brief Serialize deterministically (sorted blobs, assets and variants).
    /// @param pretty true for two-space indentation; false for compact JSON.
    /// @return JSON text or a serialization error.
    [[nodiscard]] auto to_json(bool pretty = false) const -> Result<std::string>;

    /// @brief Find an entry by logical path.
    /// @param path Logical path.
    /// @return Entry pointer owned by this manifest, or nullptr.
    [[nodiscard]] auto find(const AssetPath &path) const -> const AssetEntry *;

    /// @brief All entries in deterministic order.
    /// @return Entry vector.
    [[nodiscard]] auto entries() const -> const std::vector<AssetEntry> & { return assets_; }

    /// @brief Blob table (hash -> metadata).
    /// @return Blob map.
    [[nodiscard]] auto blobs() const -> const std::unordered_map<std::string, AssetBlob> & { return blobs_; }

    /// @brief Manifest schema version.
    /// @return Schema number (1 for this implementation).
    [[nodiscard]] auto schema() const -> int { return schema_; }

    /// @brief Generator identifier written by the scanner.
    /// @return Generator string.
    [[nodiscard]] auto generator() const -> const std::string & { return generator_; }

    /// @brief Whether the manifest contains no entries.
    /// @return true when `entries()` is empty.
    [[nodiscard]] auto empty() const -> bool { return assets_.empty(); }

  private:
    friend class DirectorySource;
    auto rebuild_index() -> void;

    int schema_ = 1;  ///< schema version
    std::string generator_;  ///< generator identifier
    std::unordered_map<std::string, AssetBlob> blobs_;  ///< content hash -> blob
    std::vector<AssetEntry> assets_;  ///< entries, sorted by path
    std::unordered_map<std::string, std::size_t> index_;  ///< path -> assets_ index
};

/// @brief Stable lowercase line name of `AssetKind` (manifest JSON `"kind"` field).
/// @param kind Kind to render.
/// @return "auto", "image", "svg", "font", "message-catalog" or "binary"; empty for an out-of-range value.
[[nodiscard]] auto asset_kind_text(AssetKind kind) noexcept -> std::string_view;

/// @brief Parse a manifest kind string.
/// @param text Kind text.
/// @return Concrete kind, or `asset-manifest-corrupt` for unknown/"auto".
[[nodiscard]] auto parse_asset_kind(std::string_view text) -> Result<AssetKind>;

}  // namespace aurora::asset

namespace aurora {
AURORA_ENUM_STRINGIFY(asset::AssetKind, asset::AssetKind::Auto, asset::AssetKind::Image, asset::AssetKind::Svg,
                      asset::AssetKind::Font, asset::AssetKind::MessageCatalog, asset::AssetKind::Binary);
AURORA_ENUM_STRINGIFY(asset::AssetAppearance, asset::AssetAppearance::Any, asset::AssetAppearance::Light,
                      asset::AssetAppearance::Dark);
AURORA_ENUM_STRINGIFY(asset::AssetPlatform, asset::AssetPlatform::Any, asset::AssetPlatform::Windows,
                      asset::AssetPlatform::MacOs, asset::AssetPlatform::Linux, asset::AssetPlatform::Wasm);
}  // namespace aurora
