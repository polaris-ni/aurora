#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include "aurora/asset/manifest.h"
#include "aurora/core/result.h"

namespace aurora::asset {

/// @brief Opaque byte payload returned by the built-in Binary loader.
struct AssetBytes {
    std::vector<std::byte> data;  ///< payload bytes
};

/// @brief Options that affect a loader's output (and therefore the cache key).
struct AssetLoadOptions {
    int target_width = 0;  ///< raster target width; 0 = intrinsic
    int target_height = 0;  ///< raster target height; 0 = intrinsic

    /// @brief Stable signature used in cache keys.
    /// @return "WxH" form.
    [[nodiscard]] auto signature() const -> std::string {
        return std::to_string(target_width) + "x" + std::to_string(target_height);
    }
};

/// @brief Input passed to a registered loader.
struct AssetLoadContext {
    AssetMeta meta;  ///< resolved metadata
    std::span<const std::byte> bytes;  ///< complete payload
    AssetLoadOptions options;  ///< loader options
};

/// @brief One registered loader.
struct AssetLoader {
    std::string id;  ///< stable loader id (cache key component)
    std::type_index result_type = typeid(void);  ///< C++ type returned by `load`
    std::function<Result<std::shared_ptr<const void>>(const AssetLoadContext &)> load;  ///< decode function
};

/// @brief Process-wide registry of type-erased asset loaders.
///
/// Loaders are selected by `AssetKind` and expected result type. Multiple
/// loaders may be registered for one kind; the first successful one wins.
class AssetLoaderRegistry {
  public:
    /// @brief Process-wide registry.
    /// @return Singleton reference.
    [[nodiscard]] static auto instance() -> AssetLoaderRegistry &;

    /// @brief Register a loader for a concrete kind.
    /// @param kind Concrete kind (Auto is rejected).
    /// @param loader Loader descriptor; `load` and `result_type` must be set.
    auto register_loader(AssetKind kind, AssetLoader loader) -> void;

    /// @brief Remove all registered loaders (tests / tooling).
    auto clear() -> void;

    /// @brief Monotonic registry version used in cache keys.
    /// @return Version incremented by every successful registration or clear.
    [[nodiscard]] auto version() const -> std::uint64_t;

    /// @brief Whether any loader is registered for a kind.
    /// @param kind Concrete kind.
    /// @return true when at least one loader exists.
    [[nodiscard]] auto has_loader(AssetKind kind) const -> bool;

    /// @brief Number of loaders registered for a kind.
    /// @param kind Concrete kind.
    /// @return Loader count.
    [[nodiscard]] auto loader_count(AssetKind kind) const -> std::size_t;

    /// @brief Run the first matching loader.
    /// @param context Resolved asset bytes and metadata.
    /// @param expected Expected C++ result type.
    /// @return Erased decoded value or a structured error.
    [[nodiscard]] auto load(const AssetLoadContext &context, std::type_index expected) const
        -> Result<std::shared_ptr<const void>>;

  private:
    mutable std::mutex mutex_;
    std::unordered_map<AssetKind, std::vector<AssetLoader>> loaders_;
    std::uint64_t version_ = 0;
};

/// @brief Register the built-in Image/Svg/Binary loaders once per process.
void register_builtin_asset_loaders();

}  // namespace aurora::asset