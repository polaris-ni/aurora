#include "aurora/icon/icon_asset.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "aurora/asset/source.h"
#include "aurora/icon/icon.h"

namespace aurora::icon {

namespace {

[[nodiscard]] auto read_asset(asset::AssetManager &manager, const asset::AssetRequest &request)
    -> Result<std::vector<std::uint8_t>> {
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
    return bytes;
}

[[nodiscard]] auto icon_name(const asset::AssetPath &path, const asset::AssetPath &prefix) -> std::string {
    std::string_view relative = path.str();
    if (!prefix.is_root()) {
        const std::string_view base = prefix.str();
        if (relative.size() <= base.size() || !relative.starts_with(base) || relative[base.size()] != '/') {
            return {};
        }
        relative.remove_prefix(base.size() + 1);
    }
    if (!relative.ends_with(".svg")) {
        return {};
    }
    relative.remove_suffix(4);
    std::string name(relative);
    std::replace(name.begin(), name.end(), '/', '_');
    return name;
}

}  // namespace

auto register_icon_assets(asset::AssetManager &manager, const asset::AssetPath &prefix) -> Result<void> {
    auto listed = manager.list(prefix);
    if (!listed) {
        return listed.error();
    }
    for (const auto &entry : listed.value()) {
        auto name = icon_name(entry.path, prefix);
        if (name.empty()) {
            continue;
        }
        if (IconRegistry::lookup(name).ok()) {
            return make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", name}},
                              "icon name is already registered");
        }
        auto bytes = read_asset(manager, asset::AssetRequest{entry.path});
        if (!bytes) {
            return bytes.error();
        }
        IconRegistry::register_icon(std::move(name),
                                    IconData::svg(std::move(bytes.value()), std::string(entry.path.str())));
    }
    return {};
}

}  // namespace aurora::icon