/// 测试类型: unit
/// 目标单元: include/aurora/i18n/locale.h
/// 测试说明: Locale 默认值、language-script-region 标签实时合成与纯值语义拷贝

#include <string>

#include "aurora/i18n/locale.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_locale {

AURORA_TEST_CASE(default_locale_is_english_without_region) {
    // 默认构造：language 为 "en"、script/region 为空。
    const aurora::Locale loc;
    AURORA_TEST_CHECK_EQ(loc.language, std::string("en"));
    AURORA_TEST_CHECK(loc.script.empty());
    AURORA_TEST_CHECK(loc.region.empty());
}

AURORA_TEST_CASE(tag_joins_language_and_region) {
    // 有 region 时 tag 以连字符拼接。
    const aurora::Locale loc{.language = "zh", .region = "CN"};
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("zh-CN"));
    const aurora::Locale pt_br{.language = "pt", .region = "BR"};
    AURORA_TEST_CHECK_EQ(pt_br.tag(), std::string("pt-BR"));
}

AURORA_TEST_CASE(tag_omits_empty_region) {
    // region 为空时 tag 只含 language（查表主键即该形态）。
    const aurora::Locale loc{.language = "fr"};
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("fr"));
    const aurora::Locale explicit_empty{.language = "de", .region = ""};
    AURORA_TEST_CHECK_EQ(explicit_empty.tag(), std::string("de"));
}

AURORA_TEST_CASE(tag_joins_three_subtags) {
    // 三子标签齐备：language-script-region（zh-Hans-CN 形态，繁简分治的载体）。
    const aurora::Locale loc{.language = "zh", .script = "Hans", .region = "CN"};
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("zh-Hans-CN"));
    const aurora::Locale script_only{.language = "zh", .script = "Hant"};
    AURORA_TEST_CHECK_EQ(script_only.tag(), std::string("zh-Hant"));
}

AURORA_TEST_CASE(region_change_retags_immediately) {
    // tag 由当前字段实时合成，修改字段即改变标签。
    aurora::Locale loc{.language = "en"};
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("en"));
    loc.region = "US";
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("en-US"));
}

AURORA_TEST_CASE(value_semantics_copy_is_independent) {
    // 纯值类型：拷贝独立，改动副本不影响原值。
    const aurora::Locale base{.language = "pt", .region = "BR"};
    const aurora::Locale &copy = base;
    AURORA_TEST_CHECK_EQ(copy.language, std::string("pt"));
    AURORA_TEST_CHECK_EQ(copy.region, std::string("BR"));
    AURORA_TEST_CHECK_EQ(copy.tag(), base.tag());
    aurora::Locale mutated = base;
    mutated.region = "PT";
    AURORA_TEST_CHECK_EQ(base.tag(), std::string("pt-BR"));  // 原值不受影响
    AURORA_TEST_CHECK_EQ(mutated.tag(), std::string("pt-PT"));
}

AURORA_TEST_CASE(text_direction_is_rtl_for_rtl_languages) {
    // 判据只收「没有 LTR 书写传统」的语种：RTL 语言推出 RTL，其余一律 LTR。
    const aurora::Locale arabic{.language = "ar"};
    AURORA_TEST_CHECK_EQ(arabic.text_direction(), aurora::TextDirection::RTL);
    const aurora::Locale hebrew{.language = "he"};
    AURORA_TEST_CHECK_EQ(hebrew.text_direction(), aurora::TextDirection::RTL);
    const aurora::Locale persian{.language = "fa"};
    AURORA_TEST_CHECK_EQ(persian.text_direction(), aurora::TextDirection::RTL);
    const aurora::Locale urdu{.language = "ur"};
    AURORA_TEST_CHECK_EQ(urdu.text_direction(), aurora::TextDirection::RTL);
    // 历史子标签 iw（希伯来旧码）同口径。
    const aurora::Locale legacy_hebrew{.language = "iw"};
    AURORA_TEST_CHECK_EQ(legacy_hebrew.text_direction(), aurora::TextDirection::RTL);
}

AURORA_TEST_CASE(text_direction_is_ltr_for_default_and_cjk) {
    AURORA_TEST_CHECK_EQ(aurora::Locale{}.text_direction(), aurora::TextDirection::LTR);
    const aurora::Locale chinese{.language = "zh", .script = "Hans", .region = "CN"};
    AURORA_TEST_CHECK_EQ(chinese.text_direction(), aurora::TextDirection::LTR);
    const aurora::Locale japanese{.language = "ja"};
    AURORA_TEST_CHECK_EQ(japanese.text_direction(), aurora::TextDirection::LTR);
}

AURORA_TEST_CASE(text_direction_prefers_explicit_script_over_language) {
    // az / ku 这类双语种：语言级判定会漏，由 script 显式表态决定方向。
    const aurora::Locale az_arab{.language = "az", .script = "Arab"};
    AURORA_TEST_CHECK_EQ(az_arab.text_direction(), aurora::TextDirection::RTL);
    const aurora::Locale ku_latin{.language = "ku", .script = "Latn"};
    AURORA_TEST_CHECK_EQ(ku_latin.text_direction(), aurora::TextDirection::LTR);
    // 认得的 LTR 文字同样以 script 定档，不会因为语言是 RTL 语种而误判。
    const aurora::Locale ar_latin{.language = "ar", .script = "Latn"};
    AURORA_TEST_CHECK_EQ(ar_latin.text_direction(), aurora::TextDirection::LTR);
}

}  // namespace aurora::test_cases::utest_locale