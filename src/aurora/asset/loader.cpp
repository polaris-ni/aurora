#include "aurora/asset/loader.h"

#include <cstring>
#include <mutex>
#include <utility>

#include "aurora/core/image.h"

namespace aurora::asset {

namespace {

[[nodiscard]] auto unsupported_kind(AssetKind kind) -> Error {
    return make_error(ErrorCode::AssetUnsupportedKind, ErrorParams{{"kind", std::string(asset_kind_text(kind))}});
}

[[nodiscard]] auto decode_failed(const AssetMeta &meta, const Error &cause) -> Error {
    return make_error_raw(ErrorCode::AssetDecodeFailed,
                          "Asset decode failed: '" + std::string(meta.path.str()) + "': " + cause.message);
}

[[nodiscard]] auto to_uint8_vector(std::span<const std::byte> bytes) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> out(bytes.size());
    if (!bytes.empty()) {
        std::memcpy(out.data(), bytes.data(), bytes.size());
    }
    return out;
}

[[nodiscard]] auto load_raster(const AssetLoadContext &context) -> Result<std::shared_ptr<const void>> {
    const auto buffer = to_uint8_vector(context.bytes);
    auto image = detail::load_image_stb(buffer, std::string(context.meta.path.str()));
    if (!image) {
        return decode_failed(context.meta, image.error());
    }
    return std::static_pointer_cast<const void>(std::make_shared<Image>(std::move(image.value())));
}

[[nodiscard]] auto load_svg(const AssetLoadContext &context) -> Result<std::shared_ptr<const void>> {
    const auto buffer = to_uint8_vector(context.bytes);
    auto image = detail::load_image_svg(buffer, context.options.target_width, context.options.target_height);
    if (!image) {
        return decode_failed(context.meta, image.error());
    }
    return std::static_pointer_cast<const void>(std::make_shared<Image>(std::move(image.value())));
}

[[nodiscard]] auto load_binary(const AssetLoadContext &context) -> Result<std::shared_ptr<const void>> {
    auto bytes = std::make_shared<AssetBytes>();
    bytes->data.assign(context.bytes.begin(), context.bytes.end());
    return std::static_pointer_cast<const void>(bytes);
}

}  // namespace

auto AssetLoaderRegistry::instance() -> AssetLoaderRegistry & {
    static AssetLoaderRegistry registry;
    return registry;
}

auto AssetLoaderRegistry::register_loader(AssetKind kind, AssetLoader loader) -> void {
    if (kind == AssetKind::Auto || !loader.load || loader.result_type == typeid(void)) {
        return;
    }
    std::scoped_lock const lock(mutex_);
    loaders_[kind].push_back(std::move(loader));
    ++version_;
}

auto AssetLoaderRegistry::clear() -> void {
    std::scoped_lock const lock(mutex_);
    loaders_.clear();
    ++version_;
}

auto AssetLoaderRegistry::version() const -> std::uint64_t {
    std::scoped_lock const lock(mutex_);
    return version_;
}

auto AssetLoaderRegistry::has_loader(AssetKind kind) const -> bool {
    std::scoped_lock const lock(mutex_);
    const auto it = loaders_.find(kind);
    return it != loaders_.end() && !it->second.empty();
}

auto AssetLoaderRegistry::loader_count(AssetKind kind) const -> std::size_t {
    std::scoped_lock const lock(mutex_);
    const auto it = loaders_.find(kind);
    return it == loaders_.end() ? 0 : it->second.size();
}

auto AssetLoaderRegistry::load(const AssetLoadContext &context, std::type_index expected) const
    -> Result<std::shared_ptr<const void>> {
    std::vector<AssetLoader> candidates;
    {
        std::scoped_lock const lock(mutex_);
        const auto it = loaders_.find(context.meta.kind);
        if (it == loaders_.end()) {
            return unsupported_kind(context.meta.kind);
        }
        for (const auto &loader : it->second) {
            if (loader.result_type == expected) {
                candidates.push_back(loader);
            }
        }
    }
    if (candidates.empty()) {
        return make_error(ErrorCode::AssetUnsupportedKind,
                          ErrorParams{{"kind", std::string(asset_kind_text(context.meta.kind))}},
                          "no loader returns the requested result type");
    }
    Error last_error =
        make_error(ErrorCode::AssetDecodeFailed, ErrorParams{{"path", std::string(context.meta.path.str())}});
    for (const auto &loader : candidates) {
        auto loaded = loader.load(context);
        if (loaded) {
            return loaded;
        }
        last_error = loaded.error();
    }
    return last_error;
}

auto register_builtin_asset_loaders() -> void {
    static std::mutex once_mutex;
    std::scoped_lock const lock(once_mutex);
    auto &registry = AssetLoaderRegistry::instance();
    if (registry.loader_count(AssetKind::Image) == 0) {
        registry.register_loader(AssetKind::Image,
                                 AssetLoader{.id = "image.stb", .result_type = typeid(Image), .load = load_raster});
    }
    if (registry.loader_count(AssetKind::Svg) == 0) {
        registry.register_loader(AssetKind::Svg,
                                 AssetLoader{.id = "image.svg", .result_type = typeid(Image), .load = load_svg});
    }
    if (registry.loader_count(AssetKind::Binary) == 0) {
        registry.register_loader(AssetKind::Binary,
                                 AssetLoader{.id = "binary", .result_type = typeid(AssetBytes), .load = load_binary});
    }
}

}  // namespace aurora::asset