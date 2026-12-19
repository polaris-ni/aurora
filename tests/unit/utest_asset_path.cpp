/// 测试类型: unit
/// 目标单元: include/aurora/asset/path.h
/// 测试说明: 覆盖 AssetPath 的合法段、root 语义与非法输入拒绝。

#include <string>

#include "aurora/asset/path.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_asset_path {

AURORA_TEST_CASE(parse_accepts_lowercase_segments) {
    auto path = aurora::asset::AssetPath::parse("images/icons/logo-2x.png");
    AURORA_TEST_CHECK(path.ok());
    AURORA_TEST_CHECK_EQ(std::string(path.value().str()), "images/icons/logo-2x.png");
    AURORA_TEST_CHECK_EQ(path.value().segment_count(), std::size_t{3});
    AURORA_TEST_CHECK(!path.value().is_root());
    AURORA_TEST_CHECK(!path.value().empty());
}

AURORA_TEST_CASE(root_is_explicit_and_empty) {
    const auto root = aurora::asset::AssetPath::root();
    AURORA_TEST_CHECK(root.is_root());
    AURORA_TEST_CHECK(root.empty());
    AURORA_TEST_CHECK_EQ(root.str(), "/");
    AURORA_TEST_CHECK_EQ(root.segment_count(), std::size_t{0});
}

AURORA_TEST_CASE(parse_rejects_invalid_shapes) {
    for (const std::string text : {"", "/absolute", "trailing/", "double//slash", "./dot", "../up", "UPPER/case",
                                   "space name", "back\\slash", "a/../b"}) {
        const auto path = aurora::asset::AssetPath::parse(text);
        AURORA_TEST_CHECK(!path.ok());
        AURORA_TEST_CHECK_EQ(path.error().code_enum, aurora::ErrorCode::AssetPathInvalid);
    }
}

AURORA_TEST_CASE(parse_rejects_paths_over_255_bytes) {
    const std::string text(256, 'a');
    const auto path = aurora::asset::AssetPath::parse(text);
    AURORA_TEST_CHECK(!path.ok());
    AURORA_TEST_CHECK_EQ(path.error().code_enum, aurora::ErrorCode::AssetPathInvalid);
}

}  // namespace aurora::test_cases::utest_asset_path