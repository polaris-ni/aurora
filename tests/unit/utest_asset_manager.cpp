/// 测试类型: unit
/// 目标单元: include/aurora/asset/asset.h
/// 测试说明: 覆盖内存源挂载、变体打分、类型化加载、租约预算与文档保存。

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/asset/asset.h"
#include "aurora/asset/sha256.h"
#include "aurora/asset/source.h"
#include "aurora/core/platform.h"
#include "aurora/environment/environment.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_asset_manager {

namespace {

[[nodiscard]] auto bytes_of(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(std::byte{static_cast<unsigned char>(c)});
    }
    return out;
}

[[nodiscard]] auto text_of(const aurora::asset::AssetBytes &bytes) -> std::string {
    std::string out;
    out.reserve(bytes.data.size());
    for (const std::byte b : bytes.data) {
        out.push_back(static_cast<char>(std::to_integer<unsigned char>(b)));
    }
    return out;
}

[[nodiscard]] auto path_of(std::string_view text) -> aurora::asset::AssetPath {
    return aurora::asset::AssetPath::parse(text).value();
}

auto write_text(const std::filesystem::path &file, std::string_view text) -> void {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

}  // namespace

AURORA_TEST_CASE(memory_source_loads_binary_and_caches) {
    auto manager = aurora::asset::AssetManager::create();
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = path_of("text/hello.txt");
    auto added = source->add(path, aurora::asset::AssetKind::Binary, {}, bytes_of("hello"), "text/plain");
    AURORA_TEST_CHECK(added.ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());

    const aurora::asset::AssetRequest request{path};
    auto loaded = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(loaded.ok());
    AURORA_TEST_CHECK_EQ(text_of(*loaded.value().value), "hello");
    AURORA_TEST_CHECK_EQ(loaded.value().meta.media_type, "text/plain");

    auto again = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(again.ok());
    const auto stats = manager->debug_cache_stats();
#ifdef AURORA_ENABLE_DEBUG
    AURORA_TEST_CHECK(stats.available);
    AURORA_TEST_CHECK_EQ(stats.entries, std::size_t{1});
    AURORA_TEST_CHECK_EQ(stats.hits, std::size_t{1});
#else
    AURORA_TEST_CHECK(!stats.available);
    AURORA_TEST_CHECK_EQ(stats.entries, std::size_t{0});
    AURORA_TEST_CHECK_EQ(stats.hits, std::size_t{0});
#endif
}

AURORA_TEST_CASE(scale_falls_back_to_smallest_above_request) {
    auto manager = aurora::asset::AssetManager::create();
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = path_of("images/icon.png");

    aurora::asset::AssetVariantSpec one;
    one.scale = 1.0F;
    aurora::asset::AssetVariantSpec two;
    two.scale = 2.0F;
    AURORA_TEST_CHECK(source->add(path, aurora::asset::AssetKind::Binary, one, bytes_of("1x"), "image/png").ok());
    AURORA_TEST_CHECK(source->add(path, aurora::asset::AssetKind::Binary, two, bytes_of("2x"), "image/png").ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());

    aurora::asset::AssetVariant requested;
    requested.scale = 1.8F;
    auto loaded = manager->load<aurora::asset::AssetBytes>(
        aurora::asset::AssetRequest{path, aurora::asset::AssetKind::Auto, requested});
    AURORA_TEST_CHECK(loaded.ok());
    AURORA_TEST_CHECK_EQ(text_of(*loaded.value().value), "2x");
}

AURORA_TEST_CASE(appearance_merges_across_sources_by_priority) {
    auto manager = aurora::asset::AssetManager::create();
    auto light_source = std::make_shared<aurora::asset::MemorySource>("light");
    auto dark_source = std::make_shared<aurora::asset::MemorySource>("dark");
    const auto path = path_of("images/button.png");

    aurora::asset::AssetVariantSpec light;
    light.appearance = aurora::asset::AssetAppearance::Light;
    aurora::asset::AssetVariantSpec dark;
    dark.appearance = aurora::asset::AssetAppearance::Dark;
    AURORA_TEST_CHECK(
        light_source->add(path, aurora::asset::AssetKind::Binary, light, bytes_of("light"), "image/png").ok());
    AURORA_TEST_CHECK(
        dark_source->add(path, aurora::asset::AssetKind::Binary, dark, bytes_of("dark"), "image/png").ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), light_source, 0).ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), dark_source, 1).ok());

    aurora::asset::AssetVariant request_dark;
    request_dark.appearance = aurora::asset::AssetAppearance::Dark;
    auto loaded_dark = manager->load<aurora::asset::AssetBytes>(
        aurora::asset::AssetRequest{path, aurora::asset::AssetKind::Auto, request_dark});
    AURORA_TEST_CHECK(loaded_dark.ok());
    AURORA_TEST_CHECK_EQ(text_of(*loaded_dark.value().value), "dark");

    aurora::asset::AssetVariant request_light;
    request_light.appearance = aurora::asset::AssetAppearance::Light;
    auto loaded_light = manager->load<aurora::asset::AssetBytes>(
        aurora::asset::AssetRequest{path, aurora::asset::AssetKind::Auto, request_light});
    AURORA_TEST_CHECK(loaded_light.ok());
    AURORA_TEST_CHECK_EQ(text_of(*loaded_light.value().value), "light");
}

AURORA_TEST_CASE(lease_uses_independent_budget) {
    auto manager =
        aurora::asset::AssetManager::create(aurora::asset::AssetOptions{.lease_limit = 1, .lease_bytes_limit = 8});
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = path_of("device/texture");
    AURORA_TEST_CHECK(source->add(path, aurora::asset::AssetKind::Binary, {}, bytes_of("rgba"), "image/png").ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());

    const auto factory = [](const aurora::asset::AssetMeta &, std::span<const std::byte>) {
        return aurora::Result<aurora::asset::LeasePayload<int>>{aurora::asset::LeasePayload<int>{
            .handle = std::make_shared<int>(7), .release = [](int &) {}, .cost_bytes = 4}};
    };  // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks): analyzer misses the release in acquire test below
    auto lease = manager->acquire<int>(aurora::asset::AssetRequest{path}, factory);
    AURORA_TEST_CHECK(lease.ok());
    AURORA_TEST_CHECK_EQ(*lease.value(), 7);
    AURORA_TEST_CHECK_EQ(lease.value().cost_bytes(), std::size_t{4});

    auto second = manager->acquire<int>(aurora::asset::AssetRequest{path}, factory);
    AURORA_TEST_CHECK(!second.ok());
    AURORA_TEST_CHECK_EQ(second.error().code_enum, aurora::ErrorCode::AssetLeaseExhausted);

    lease.value().release();
    const auto stats = manager->debug_cache_stats();
    AURORA_TEST_CHECK_EQ(stats.leases, std::size_t{0});
}

AURORA_TEST_CASE(document_save_updates_source_hash) {
    auto manager = aurora::asset::AssetManager::create();
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = path_of("text/note.txt");
    AURORA_TEST_CHECK(source->add(path, aurora::asset::AssetKind::Binary, {}, bytes_of("old")).ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());

    auto document = manager->open_document(aurora::asset::AssetRequest{path});
    AURORA_TEST_CHECK(document.ok());
    auto writable = document.value().bytes();
    AURORA_TEST_CHECK_EQ(writable.size(), std::size_t{3});
    writable[0] = std::byte{'n'};
    auto saved = document.value().save();
    AURORA_TEST_CHECK(saved.ok());
    AURORA_TEST_CHECK_EQ(saved.value().size, std::size_t{3});

    auto reread = source->read(path, {}, {});
    AURORA_TEST_CHECK(reread.ok());
    AURORA_TEST_CHECK_EQ(std::to_integer<unsigned char>(reread.value()[0]), static_cast<unsigned char>('n'));
}

AURORA_TEST_CASE(memory_document_save_refreshes_manifest) {
    auto manager = aurora::asset::AssetManager::create();
    auto source = std::make_shared<aurora::asset::MemorySource>("memory");
    const auto path = path_of("doc.txt");
    auto added = source->add(path, aurora::asset::AssetKind::Binary, {}, bytes_of("old"), "text/plain");
    AURORA_TEST_CHECK(added.ok());
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source).ok());
    auto request = aurora::asset::AssetRequest{path};
    auto first = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(first.ok());
    AURORA_TEST_CHECK_EQ(text_of(*first.value().value), "old");

    auto document = manager->open_document(request);
    AURORA_TEST_CHECK(document.ok());
    const auto new_bytes = bytes_of("new");
    auto writable = document.value().bytes();
    std::copy(new_bytes.begin(), new_bytes.end(), writable.begin());
    auto saved = document.value().save();
    AURORA_TEST_CHECK(saved.ok());
    AURORA_TEST_CHECK_EQ(saved.value().hash, aurora::asset::detail::sha256_hex(new_bytes));

    auto refreshed = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(refreshed.ok());
    AURORA_TEST_CHECK_EQ(text_of(*refreshed.value().value), "new");
}

AURORA_TEST_CASE(directory_document_save_then_poll_updates_value) {
#ifdef AURORA_PLATFORM_WASM
    AURORA_TEST_SKIP("directory sources are unavailable on wasm");
#endif
    const auto root = std::filesystem::path{aurora::testing::isolation::temp_dir()} / "asset_document";
    std::filesystem::create_directories(root);
    const auto path = path_of("doc.txt");
    const auto old_bytes = bytes_of("old");
    const auto old_hash = aurora::asset::detail::sha256_hex(old_bytes);
    write_text(root / "doc.txt", "old");
    write_text(root / "aurora.assets.json",
               R"({"schema":1,"generator":"test","assets":[{"path":"doc.txt","kind":"binary","variants":[{"hash":")" +
                   old_hash + R"(","source":"doc.txt"}]}]})");

    auto source = aurora::asset::DirectorySource::create(root);
    AURORA_TEST_CHECK(source.ok());
    auto manager = aurora::asset::AssetManager::create();
    AURORA_TEST_CHECK(manager->mount(aurora::asset::AssetPath::root(), source.value()).ok());
    auto request = aurora::asset::AssetRequest{path};
    auto first = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(first.ok());
    AURORA_TEST_CHECK_EQ(text_of(*first.value().value), "old");

    auto document = manager->open_document(request);
    AURORA_TEST_CHECK(document.ok());
    const auto new_bytes = bytes_of("new");
    auto writable = document.value().bytes();
    std::copy(new_bytes.begin(), new_bytes.end(), writable.begin());
    auto saved = document.value().save();
    AURORA_TEST_CHECK(saved.ok());
    AURORA_TEST_CHECK_EQ(saved.value().hash, aurora::asset::detail::sha256_hex(new_bytes));

    auto stale = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(!stale.ok());
    AURORA_TEST_CHECK(manager->poll().ok());
    auto refreshed = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(refreshed.ok());
    AURORA_TEST_CHECK_EQ(text_of(*refreshed.value().value), "new");
}

AURORA_TEST_CASE(poll_reports_logical_path_for_prefixed_mount) {
#ifdef AURORA_PLATFORM_WASM
    AURORA_TEST_SKIP("directory sources are unavailable on wasm");
#endif
    const auto root = std::filesystem::path{aurora::testing::isolation::temp_dir()} / "asset_prefix_poll";
    std::filesystem::create_directories(root);
    const auto old_bytes = bytes_of("old");
    const auto old_hash = aurora::asset::detail::sha256_hex(old_bytes);
    write_text(root / "doc.txt", "old");
    write_text(root / "aurora.assets.json",
               R"({"schema":1,"generator":"test","assets":[{"path":"doc.txt","kind":"binary","variants":[{"hash":")" +
                   old_hash + R"(","source":"doc.txt"}]}]})");

    auto source = aurora::asset::DirectorySource::create(root);
    AURORA_TEST_CHECK(source.ok());
    auto manager = aurora::asset::AssetManager::create();
    AURORA_TEST_CHECK(manager->mount(path_of("ui"), source.value()).ok());
    auto request = aurora::asset::AssetRequest{path_of("ui/doc.txt")};
    auto first = manager->load<aurora::asset::AssetBytes>(request);
    AURORA_TEST_CHECK(first.ok());

    std::vector<std::string> seen;
    auto subscription =
        manager->on_changed([&](const aurora::asset::AssetChange &change) { seen.emplace_back(change.path.str()); });
    write_text(root / "doc.txt", "new");
    AURORA_TEST_CHECK(manager->poll().ok());
    AURORA_TEST_CHECK(std::find(seen.begin(), seen.end(), "ui/doc.txt") != seen.end());
}

AURORA_TEST_CASE(default_asset_manager_round_trips_through_environment) {
    auto &first = aurora::asset::default_asset_manager();
    auto &second = aurora::asset::default_asset_manager();
    AURORA_TEST_CHECK(&first == &second);

    const aurora::Environment root;
    AURORA_TEST_CHECK(root.get<aurora::asset::AssetManager *>() == nullptr);
    const auto child = root.with<aurora::asset::AssetManager *>(&first);
    const auto *found = child.get<aurora::asset::AssetManager *>();
    AURORA_TEST_CHECK(found != nullptr);
    AURORA_TEST_CHECK(*found == &first);
}

}  // namespace aurora::test_cases::utest_asset_manager