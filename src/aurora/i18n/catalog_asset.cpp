#include "aurora/i18n/catalog_asset.h"

#include <memory>
#include <mutex>
#include <string>
#include <typeindex>

#include "aurora/asset/loader.h"
#include "aurora/i18n/message_catalog.h"

namespace aurora {

namespace {

[[nodiscard]] auto load_catalog(const asset::AssetLoadContext &context) -> Result<std::shared_ptr<const void>> {
    auto catalog = std::make_shared<MessageCatalog>();
    auto loaded = catalog->load_binary(context.bytes);
    if (!loaded) {
        return make_error_raw(
            ErrorCode::AssetDecodeFailed,
            "Asset decode failed: '" + std::string(context.meta.path.str()) + "': " + loaded.error().message);
    }
    return std::static_pointer_cast<const void>(catalog);
}

}  // namespace

auto register_catalog_loader(asset::AssetManager &manager) -> void {
    (void)manager;
    static std::mutex mutex;
    std::scoped_lock const lock(mutex);
    auto &registry = asset::AssetLoaderRegistry::instance();
    if (registry.loader_count(asset::AssetKind::MessageCatalog) != 0) {
        return;
    }
    registry.register_loader(
        asset::AssetKind::MessageCatalog,
        asset::AssetLoader{
            .id = "i18n.catalog", .result_type = std::type_index(typeid(MessageCatalog)), .load = load_catalog});
}

}  // namespace aurora