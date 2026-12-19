/// 测试类型: unit
/// 目标单元: include/aurora/icon/icon_asset.h
/// 测试说明: 覆盖 SVG 资产注册到 IconRegistry，以及 ImageView 的 asset 工厂。

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/asset/asset.h"
#include "aurora/asset/source.h"
#include "aurora/i18n/catalog_asset.h"
#include "aurora/icon/icon.h"
#include "aurora/icon/icon_asset.h"
#include "aurora/render/font_asset.h"
#include "aurora/widget/image_widget.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_asset_adapters {

namespace {

[[nodiscard]] auto bytes_of(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(std::byte{static_cast<unsigned char>(c)});
    }
    return out;
}

struct IconRegistryGuard {
    IconRegistryGuard() = default;
    IconRegistryGuard(const IconRegistryGuard &) = delete;
    auto operator=(const IconRegistryGuard &) -> IconRegistryGuard & = delete;
    IconRegistryGuard(IconRegistryGuard &&) = delete;
    auto operator=(IconRegistryGuard &&) -> IconRegistryGuard & = delete;
    ~IconRegistryGuard() { aurora::icon::IconRegistry::clear(); }
};

}  // namespace

AURORA_TEST_CASE(adapter_entry_points_are_linked) {
    auto manager = aurora::asset::AssetManager::create();
    aurora::register_catalog_loader(*manager);
    auto missing = aurora::asset::AssetPath::parse("missing.ttf").value();
    auto font = aurora::render::register_font_asset(*manager, "test", aurora::asset::AssetRequest{missing});
    AURORA_TEST_CHECK(!font.ok());
}

AURORA_TEST_CASE(svg_asset_registers_icon_and_image_view) {
    IconRegistryGuard const guard;
    auto manager = aurora::asset::AssetManager::create();
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = aurora::asset::AssetPath::parse("icons/close.svg").value();
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><rect width="4" height="4" fill="#ff0000"/></svg>)";
    auto added = source->add(path, aurora::asset::AssetKind::Svg, {}, bytes_of(svg), "image/svg+xml");
    AURORA_TEST_CHECK(added.ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());

    auto registered = aurora::icon::register_icon_assets(*manager, aurora::asset::AssetPath::parse("icons").value());
    AURORA_TEST_CHECK(registered.ok());
    auto icon = aurora::icon::IconRegistry::lookup("close");
    AURORA_TEST_CHECK(icon.ok());
    AURORA_TEST_CHECK(icon.value().kind() == aurora::icon::IconData::Kind::Svg);

    auto view = aurora::ImageView::from_asset(*manager, aurora::asset::AssetRequest{path});
    AURORA_TEST_CHECK(view.bitmap.width > 0);
    AURORA_TEST_CHECK(view.bitmap.height > 0);
}

}  // namespace aurora::test_cases::utest_asset_adapters