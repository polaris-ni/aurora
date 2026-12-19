#pragma once

#include <string_view>

#include "aurora/asset/asset.h"

namespace aurora::icon {

/// @brief Register every `.svg` asset under a logical prefix with `IconRegistry`.
/// @param manager Asset manager that owns the mounted source.
/// @param prefix Logical prefix; root scans the whole merged view.
/// @return Success, or a source/read/duplicate error.
/// @note Thread: main-thread only (`IconRegistry` is a process-wide table).
/// @note Side-effects: registers icon names; existing names are not overwritten.
[[nodiscard]] auto register_icon_assets(asset::AssetManager &manager,
                                        const asset::AssetPath &prefix = asset::AssetPath::root()) -> Result<void>;

}  // namespace aurora::icon