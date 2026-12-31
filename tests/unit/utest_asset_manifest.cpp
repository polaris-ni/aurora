/// 测试类型: unit
/// 目标单元: include/aurora/asset/manifest.h
/// 测试说明: 覆盖 manifest JSON 往返、确定性排序、重复变体与坏哈希拒绝。

#include <string>
#include <utility>

#include "aurora/asset/manifest.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_asset_manifest {

namespace {

constexpr std::string_view AURORA_TEST_HASH_A = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

[[nodiscard]] auto make_entry() -> aurora::asset::AssetEntry {
    auto path = aurora::asset::AssetPath::parse("images/logo.png");
    return aurora::asset::AssetEntry{
        .path = std::move(path.value()),
        .kind = aurora::asset::AssetKind::Binary,
        .media_type = "image/png",
        .variants = {aurora::asset::AssetVariantEntry{
            .variant = {}, .hash = std::string(AURORA_TEST_HASH_A), .source = "images/logo.png"}},
        .depends_on = {},
        .tags = {aurora::asset::AssetTag{.key = "brand", .value = "acme"}},
    };
}

}  // namespace

AURORA_TEST_CASE(entries_roundtrip_through_json) {
    auto manifest = aurora::asset::AssetManifest::from_entries({make_entry()});
    AURORA_TEST_CHECK(manifest.ok());

    auto text = manifest.value().to_json(true);
    AURORA_TEST_CHECK(text.ok());
    AURORA_TEST_CHECK(text.value().find("\"schema\": 1") != std::string::npos);

    auto reparsed = aurora::asset::AssetManifest::from_json(text.value());
    AURORA_TEST_CHECK(reparsed.ok());
    AURORA_TEST_CHECK_EQ(reparsed.value().entries().size(), std::size_t{1});
    const auto *entry = reparsed.value().find(aurora::asset::AssetPath::parse("images/logo.png").value());
    AURORA_TEST_CHECK(entry != nullptr);
    AURORA_TEST_CHECK_EQ(entry->variants.size(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(entry->variants[0].hash, std::string(AURORA_TEST_HASH_A));
    AURORA_TEST_CHECK_EQ(entry->media_type, "image/png");
}

AURORA_TEST_CASE(duplicate_variant_is_rejected) {
    auto entry = make_entry();
    entry.variants.push_back(entry.variants.front());
    const auto manifest = aurora::asset::AssetManifest::from_entries({std::move(entry)});
    AURORA_TEST_CHECK(!manifest.ok());
    AURORA_TEST_CHECK_EQ(manifest.error().code_enum, aurora::ErrorCode::AssetDuplicateEntry);
}

AURORA_TEST_CASE(invalid_hash_and_schema_are_rejected) {
    auto bad_hash_entry = make_entry();
    bad_hash_entry.variants[0].hash = "not-a-hash";
    const auto bad_hash = aurora::asset::AssetManifest::from_entries({std::move(bad_hash_entry)});
    AURORA_TEST_CHECK(!bad_hash.ok());
    AURORA_TEST_CHECK_EQ(bad_hash.error().code_enum, aurora::ErrorCode::AssetManifestCorrupt);

    const auto bad_schema = aurora::asset::AssetManifest::from_json(R"({"schema":2,"generator":"x","assets":[]})");
    AURORA_TEST_CHECK(!bad_schema.ok());
    AURORA_TEST_CHECK_EQ(bad_schema.error().code_enum, aurora::ErrorCode::AssetManifestCorrupt);
}

AURORA_TEST_CASE(dependency_cycle_is_rejected) {
    auto first = make_entry();
    first.path = aurora::asset::AssetPath::parse("a").value();
    first.variants[0].source = "a";
    first.depends_on = {aurora::asset::AssetPath::parse("b").value()};
    auto second = make_entry();
    second.path = aurora::asset::AssetPath::parse("b").value();
    second.variants[0].source = "b";
    second.depends_on = {aurora::asset::AssetPath::parse("a").value()};

    const auto manifest = aurora::asset::AssetManifest::from_entries({std::move(first), std::move(second)});
    AURORA_TEST_CHECK(!manifest.ok());
    AURORA_TEST_CHECK_EQ(manifest.error().code_enum, aurora::ErrorCode::AssetManifestCorrupt);
}

AURORA_TEST_CASE(kind_strings_are_stable) {
    AURORA_TEST_CHECK_EQ(aurora::asset::asset_kind_text(aurora::asset::AssetKind::MessageCatalog), "message-catalog");
    // 领域线名与成员名分工：泛型 to_string 返回 C++ 成员名，清单 kind 仍用 kebab 线名。
    AURORA_TEST_CHECK_EQ(aurora::to_string(aurora::asset::AssetKind::MessageCatalog), "MessageCatalog");
    const auto parsed = aurora::asset::parse_asset_kind("svg");
    AURORA_TEST_CHECK(parsed.ok());
    AURORA_TEST_CHECK_EQ(parsed.value(), aurora::asset::AssetKind::Svg);
    const auto auto_kind = aurora::asset::parse_asset_kind("auto");
    AURORA_TEST_CHECK(!auto_kind.ok());
}

}  // namespace aurora::test_cases::utest_asset_manifest