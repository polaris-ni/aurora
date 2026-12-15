#pragma once

#include <string_view>

#include "aurora/asset/asset.h"

namespace aurora::render {

/// @brief Register a font asset as a logical family through `AssetManager`.
/// @param manager Asset manager that owns the mounted source.
/// @param family Logical font family; empty registers the default chain head.
/// @param request Asset request resolved by the manager.
/// @return Success or a source/read error.
/// @note Thread: caller thread; registration follows `register_font_memory`.
/// @note Side-effects: registers the decoded font bytes with the font engine.
[[nodiscard]] auto register_font_asset(asset::AssetManager &manager, std::string_view family,
                                       const asset::AssetRequest &request) -> Result<void>;

}  // namespace aurora::render