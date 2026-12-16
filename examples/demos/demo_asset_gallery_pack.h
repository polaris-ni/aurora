#pragma once

#include <cstdint>
#include <span>

namespace aurora::demo {

/// @brief 返回构建期嵌入的资产包字节视图。
/// @return 只读字节视图；由构建期 pack + embed 生成的桥接单元提供。
[[nodiscard]] auto asset_gallery_pack_bytes() -> std::span<const std::uint8_t>;

}  // namespace aurora::demo