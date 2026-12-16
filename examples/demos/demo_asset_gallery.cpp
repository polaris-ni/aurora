// Asset pipeline gallery demo: one code path reads assets either from a
// development DirectorySource (source tree) or from an EmbeddedSource compiled
// from the deterministic .aupak pack generated at build time.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "asset_gallery_pack.hpp"
#include "aurora/asset/asset.h"
#include "aurora/asset/loader.h"
#include "aurora/asset/manifest.h"
#include "aurora/asset/path.h"
#include "aurora/asset/source.h"
#include "demo_common.h"

namespace {

auto bytes_of(std::span<const std::uint8_t> data) -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(data.size());
    for (const std::uint8_t value : data) {
        out.push_back(static_cast<std::byte>(value));
    }
    return out;
}

auto text_of(const aurora::asset::AssetBytes &bytes) -> std::string {
    std::string out;
    out.reserve(bytes.data.size());
    for (const std::byte b : bytes.data) {
        out.push_back(static_cast<char>(std::to_integer<unsigned char>(b)));
    }
    return out;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::asset::register_builtin_asset_loaders();
    auto manager = au::asset::AssetManager::create();

    std::string mode = "embedded";
    std::shared_ptr<au::asset::AssetSource> source;
    auto dev = au::asset::DirectorySource::create(AURORA_DEMO_ASSET_GALLERY_ROOT);
    if (dev.ok()) {
        source = dev.value();
        mode = "directory (development tree)";
    } else {
        auto embedded = au::asset::EmbeddedSource::from_memory(bytes_of(std::span<const std::uint8_t>{
            au::asset::generated::asset_gallery_pack, au::asset::generated::asset_gallery_pack_size}));
        if (embedded.ok()) {
            source = embedded.value();
        }
    }
    if (source) {
        (void)manager->mount(au::asset::AssetPath::root(), std::move(source));
    }

    const auto icon_path = au::asset::AssetPath::parse("images/gallery_icon.svg");
    au::Node icon_node{au::Text{au::LocalizedString{"[icon placeholder]"}}};
    if (icon_path.ok()) {
        au::asset::AssetLoadOptions options;
        options.target_width = 128;
        options.target_height = 128;
        const au::asset::AssetRequest request{icon_path.value(), au::asset::AssetKind::Auto, au::asset::AssetVariant{},
                                              options};
        icon_node = au::Node{au::ImageView::from_asset(*manager, request)};
    }

    std::string hello = "[hello placeholder]";
    const auto hello_path = au::asset::AssetPath::parse("text/hello.txt");
    if (hello_path.ok()) {
        auto loaded = manager->load<au::asset::AssetBytes>(au::asset::AssetRequest{hello_path.value()});
        if (loaded.ok()) {
            hello = text_of(*loaded.value().value);
        }
    }

    auto listed = manager->list();
    const auto entry_count = listed.ok() ? listed.value().size() : 0U;

    au::Node root = au::Column{
        GradientTitle{"Asset pipeline gallery"},
        gap(12),
        au::Text{au::LocalizedString{"Source: " + mode}},
        au::Text{au::LocalizedString{"Mounted entries: " + std::to_string(entry_count)}},
        gap(8),
        std::move(icon_node),
        gap(8),
        au::Text{au::LocalizedString{"text/hello.txt: " + hello}},
        gap(8),
        au::Text{au::LocalizedString{"Same code: DirectorySource (dev) -> EmbeddedSource (release)"}},
    };
    return run_demo(Card{std::move(root)}, "Asset Gallery - Aurora Demo", 640.0F, 520.0F);
}