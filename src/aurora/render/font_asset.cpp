#include "aurora/render/font_asset.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "aurora/render/font_discovery.h"

namespace aurora::render {

auto register_font_asset(asset::AssetManager &manager, std::string_view family, const asset::AssetRequest &request)
    -> Result<void> {
    auto reader = manager.open(request);
    if (!reader) {
        return reader.error();
    }
    const auto size = reader.value()->size();
    if (size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(request.path.str())}});
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::size_t total = 0;
    while (total < bytes.size()) {
        auto remaining = std::span<std::uint8_t>(bytes).subspan(total);
        auto read = reader.value()->read(std::span<std::byte>(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): byte buffer view for the generic reader
            reinterpret_cast<std::byte *>(remaining.data()), remaining.size()));
        if (!read) {
            return read.error();
        }
        if (read.value() == 0) {
            break;
        }
        total += read.value();
    }
    bytes.resize(total);
    register_font_memory(std::string(family), std::move(bytes));
    return {};
}

}  // namespace aurora::render