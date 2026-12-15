#pragma once

#include "aurora/asset/asset.h"

namespace aurora {

/// @brief Register the built-in `MessageCatalog` loader with the asset manager.
/// @param manager Asset manager used to observe the registration lifetime.
/// @note Thread: main-thread; registration is process-wide and idempotent.
/// @note Side-effects: writes the process-wide loader registry.
auto register_catalog_loader(asset::AssetManager &manager) -> void;

}  // namespace aurora