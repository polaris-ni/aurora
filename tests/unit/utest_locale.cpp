/// 测试类型: unit
/// 目标单元: include/aurora/i18n/locale.h
/// 测试说明: Locale 默认值、language-script-region 标签实时合成与纯值语义拷贝

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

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

AURORA_TEST_CASE(from_tag_parses_bcp47) {
    // 三子标签齐备时逐槽落到 language / script / region。
    const aurora::Locale loc = aurora::Locale::from_tag("zh-Hans-CN");
    AURORA_TEST_CHECK_EQ(loc.language, std::string("zh"));
    AURORA_TEST_CHECK_EQ(loc.script, std::string("Hans"));
    AURORA_TEST_CHECK_EQ(loc.region, std::string("CN"));
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("zh-Hans-CN"));
}

AURORA_TEST_CASE(from_tag_normalizes_subtag_case) {
    // 标签大小写不敏感：语言小写、script 首字母大写、region 大写。
    const aurora::Locale loc = aurora::Locale::from_tag("ZH-hans-cn");
    AURORA_TEST_CHECK_EQ(loc.tag(), std::string("zh-Hans-CN"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("PT-br").tag(), std::string("pt-BR"));
}

AURORA_TEST_CASE(from_tag_accepts_posix_forms) {
    // POSIX 的 `_` 分隔、`.` 编码后缀与 `@` 修饰符都要能吃下。
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("zh_CN.UTF-8").tag(), std::string("zh-CN"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("sr_RS@latin").tag(), std::string("sr-RS"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("en_US").tag(), std::string("en-US"));
}

AURORA_TEST_CASE(from_tag_drops_extension_and_private_use) {
    // `-u-` 扩展与 `x-` 私有段不参与区域设置表达。
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("zh-CN-u-nu-hanidec").tag(), std::string("zh-CN"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("en-x-private").tag(), std::string("en"));
}

AURORA_TEST_CASE(from_tag_rejects_unknown_and_empty) {
    // 空串 / `und` / POSIX 单字母 / 纯数字语言段一律回落缺省 `en`。
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("").tag(), std::string("en"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("und").tag(), std::string("en"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("C").tag(), std::string("en"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("12").tag(), std::string("en"));
}

AURORA_TEST_CASE(from_tag_supports_three_letter_language) {
    // ISO 639-2/3 的三字母语言与数字地区（es-419 形态）都要保留。
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("fil-PH").tag(), std::string("fil-PH"));
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag("es-419").tag(), std::string("es-419"));
}

AURORA_TEST_CASE(preferred_locales_sorts_by_weight) {
    // q 降序排列；缺 q 视为 1.0。
    const auto list = aurora::parse_preferred_locales("zh-CN,zh;q=0.9,en-US;q=0.8");
    AURORA_TEST_CHECK_EQ(list.size(), std::size_t(3));
    AURORA_TEST_CHECK_EQ(list[0].tag(), std::string("zh-CN"));
    AURORA_TEST_CHECK_EQ(list[1].tag(), std::string("zh"));
    AURORA_TEST_CHECK_EQ(list[2].tag(), std::string("en-US"));
}

AURORA_TEST_CASE(preferred_locales_drops_unacceptable_and_wildcard) {
    // `*` 通配无法映射到具体区域，`q=0` 表示不可接受，两者都不进列表。
    const auto list = aurora::parse_preferred_locales("*,fr;q=0,de;q=0.5");
    AURORA_TEST_CHECK_EQ(list.size(), std::size_t(1));
    AURORA_TEST_CHECK_EQ(list[0].tag(), std::string("de"));
}

AURORA_TEST_CASE(preferred_locales_stable_on_equal_weight) {
    // 同权重保持出现顺序（稳定排序）。
    const auto list = aurora::parse_preferred_locales("fr,de,en");
    AURORA_TEST_CHECK_EQ(list.size(), std::size_t(3));
    AURORA_TEST_CHECK_EQ(list[0].tag(), std::string("fr"));
    AURORA_TEST_CHECK_EQ(list[1].tag(), std::string("de"));
    AURORA_TEST_CHECK_EQ(list[2].tag(), std::string("en"));
}

AURORA_TEST_CASE(preferred_locales_tolerates_spaces_and_posix_tags) {
    // 前后空白与 POSIX 标签在权重排序中同样成立。
    const auto list = aurora::parse_preferred_locales(" zh_CN ; q=0.9 , en ; q=0.5 ");
    AURORA_TEST_CHECK_EQ(list.size(), std::size_t(2));
    AURORA_TEST_CHECK_EQ(list[0].tag(), std::string("zh-CN"));
    AURORA_TEST_CHECK_EQ(list[1].tag(), std::string("en"));
}

AURORA_TEST_CASE(match_locale_walks_script_ladder) {
    // zh-Hans-CN 的完整 tag 落空后，下一档 language-script 命中。
    const std::array<aurora::Locale, 2> available{aurora::Locale{.language = "zh", .script = "Hans"},
                                                  aurora::Locale{.language = "zh"}};
    const auto hit =
        aurora::match_locale(aurora::Locale{.language = "zh", .script = "Hans", .region = "CN"}, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::testing::require_value(hit).tag(), std::string("zh-Hans"));
}

AURORA_TEST_CASE(match_locale_walks_region_ladder) {
    // 完整 tag 相同即直接命中，且返回的是 available 中的原元素。
    const std::array<aurora::Locale, 2> available{aurora::Locale{.language = "zh", .script = "Hans"},
                                                  aurora::Locale{.language = "zh", .region = "CN"}};
    const auto hit = aurora::match_locale(aurora::Locale{.language = "zh", .region = "CN"}, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::testing::require_value(hit).tag(), std::string("zh-CN"));
}

AURORA_TEST_CASE(match_locale_falls_back_to_same_language) {
    // 四档阶梯全落空时，同语言任意变体兜底（fr-CA 偏好 → fr-FR）。
    const std::array<aurora::Locale, 1> available{aurora::Locale{.language = "fr", .region = "FR"}};
    const auto hit = aurora::match_locale(aurora::Locale{.language = "fr", .region = "CA"}, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::testing::require_value(hit).tag(), std::string("fr-FR"));
}

AURORA_TEST_CASE(match_locale_prefers_same_script_on_language_fallback) {
    // 语言级兜底里 script 相同优先于地区相同（zh-Hant-HK → zh-Hant-TW 而非 zh-CN）。
    const std::array<aurora::Locale, 2> available{aurora::Locale{.language = "zh", .region = "CN"},
                                                  aurora::Locale{.language = "zh", .script = "Hant", .region = "TW"}};
    const auto hit =
        aurora::match_locale(aurora::Locale{.language = "zh", .script = "Hant", .region = "HK"}, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::testing::require_value(hit).tag(), std::string("zh-Hant-TW"));
}

AURORA_TEST_CASE(match_locale_returns_empty_for_unknown_language) {
    // 没有同语言候选时返回空，绝不静默取 available 首项。
    const std::array<aurora::Locale, 2> available{aurora::Locale{.language = "fr"}, aurora::Locale{.language = "en"}};
    const auto hit = aurora::match_locale(aurora::Locale{.language = "de"}, available);
    AURORA_TEST_CHECK(!hit.has_value());
}

AURORA_TEST_CASE(match_locale_normalizes_candidate_tags) {
    // 候选侧大小写不规范时按解析口径归一后比较，不做字面比较；返回的是 available 里的原元素。
    const std::array<aurora::Locale, 1> available{aurora::Locale{.language = "ZH", .script = "hans", .region = "cn"}};
    const auto hit =
        aurora::match_locale(aurora::Locale{.language = "zh", .script = "Hans", .region = "CN"}, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::Locale::from_tag(aurora::testing::require_value(hit).tag()).tag(),
                         std::string("zh-Hans-CN"));
}

AURORA_TEST_CASE(match_locales_uses_first_satisfied_preference) {
    // 按偏好顺序逐个试，命中即停（ja 无候选，落到第二项）。
    const std::array<aurora::Locale, 3> preferred{aurora::Locale{.language = "ja"},
                                                  aurora::Locale{.language = "zh", .script = "Hans", .region = "CN"},
                                                  aurora::Locale{.language = "en"}};
    const std::array<aurora::Locale, 2> available{aurora::Locale{.language = "en"},
                                                  aurora::Locale{.language = "zh", .region = "CN"}};
    const auto hit = aurora::match_locales(preferred, available);
    AURORA_TEST_CHECK(hit.has_value());
    AURORA_TEST_CHECK_EQ(aurora::testing::require_value(hit).tag(), std::string("zh-CN"));
}

AURORA_TEST_CASE(match_locales_returns_empty_when_nothing_fits) {
    // 全部偏好都无同语言候选时返回空。
    const std::array<aurora::Locale, 2> preferred{aurora::Locale{.language = "ja"}, aurora::Locale{.language = "ko"}};
    const std::array<aurora::Locale, 1> available{aurora::Locale{.language = "de"}};
    const auto hit = aurora::match_locales(preferred, available);
    AURORA_TEST_CHECK(!hit.has_value());
}

}  // namespace aurora::test_cases::utest_locale