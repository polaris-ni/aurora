// i18n formatting / plural rules / named interpolation demo (non-control, three sections):
//   1 Default    - Locale en + count 1/2 localized entry via MessageCatalog, all 6 PluralCategory names listed.
//   2 Options    - fraction_digits 0..3; Currency 5 values x default/explicit digits; format_date Short/Medium/Long;
//                  named {name}/{count} interpolation with normal/empty/special args; plural operands
//                  int/double/decimal.
//   3 Combinations - plural category matrix 8 numbers x 4 languages (en/ru/ar/pl) with live template resolve;
//                  locale (en/de/ja/zh/ru) x currency (USD/EUR/CNY/JPY) x date style synchronized side-by-side;
//                  interpolation edge inputs update live without crashing.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/result.h"
#include "aurora/i18n/format.h"
#include "aurora/i18n/locale.h"
#include "aurora/i18n/localized_string.h"
#include "aurora/i18n/message_catalog.h"
#include "aurora/i18n/plural.h"
#include "demo_common.h"

namespace {

constexpr std::uint32_t AURORA_K_PLURAL_ID = 1024;
constexpr std::uint32_t AURORA_K_GREETING_ID = 1025;

auto locale_of(const char *tag) -> au::Locale { return au::Locale::from_tag(tag); }

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::MessageCatalog catalog;
    (void)catalog.register_vocabulary(AURORA_K_PLURAL_ID, {"demo.plural.items", "demo.greeting"});
    catalog.set_default_locale(locale_of("en"));
    (void)catalog.add(locale_of("en"), "demo.plural.items", "{count, plural, one{# item} other{# items}}");
    (void)catalog.add(locale_of("ru"), "demo.plural.items",
                      "{count, plural, one{# predmet} few{# predmeta} many{# predmetov} other{# predmeta}}");
    (void)catalog.add(
        locale_of("ar"), "demo.plural.items",
        "{count, plural, zero{# unsurved} one{# wahid} two{# ithnan} few{# qalil} many{# kathir} other{# akhar}}");
    (void)catalog.add(locale_of("pl"), "demo.plural.items",
                      "{count, plural, one{# element} few{# elementy} many{# elementow} other{# elementu}}");
    (void)catalog.add(locale_of("en"), "demo.greeting", "Hello {name}, count={count}");
    (void)catalog.add(locale_of("de"), "demo.greeting", "Hallo {name}, Anzahl={count}");
    (void)catalog.add(locale_of("ja"), "demo.greeting", "Konnichiwa {name}, count={count}");
    (void)catalog.add(locale_of("zh"), "demo.greeting", "Ni hao {name}, count={count}");
    (void)catalog.add(locale_of("ru"), "demo.greeting", "Privet {name}, count={count}");

    auto resolve_plural = [&catalog](const char *tag, int n) -> std::string {
        const au::LocalizedString ls = au::LocalizedString::tr(au::MessageId{.value = AURORA_K_PLURAL_ID},
                                                               {au::MessageArg("count", static_cast<std::int64_t>(n))});
        return ls.resolve(&catalog, locale_of(tag));
    };
    auto resolve_greeting = [&catalog](const char *tag, const std::string &name,
                                       const std::string &count_text) -> std::string {
        const au::LocalizedString ls =
            au::LocalizedString::tr(au::MessageId{.value = AURORA_K_GREETING_ID},
                                    {au::MessageArg("name", name), au::MessageArg("count", count_text)});
        return ls.resolve(&catalog, locale_of(tag));
    };

    // 1 Default
    const auto en = locale_of("en");
    const au::PluralCategory six[] = {au::PluralCategory::Zero, au::PluralCategory::One,  au::PluralCategory::Two,
                                      au::PluralCategory::Few,  au::PluralCategory::Many, au::PluralCategory::Other};
    std::string six_names;
    for (const auto c : six) {
        six_names += six_names.empty() ? "" : " ";
        six_names += au::to_string(c);
    }
    au::Node default_body = au::Column{
        GradientTitle{"i18n format"},
        au::Text{"1 Default - Locale en: count 1 and 2 resolved through a MessageCatalog with plural selector"},
        au::Text{"n=1 => " + resolve_plural("en", 1)},
        au::Text{"n=2 => " + resolve_plural("en", 2)},
        au::Text{"PluralCategory (6 values): " + six_names},
        au::Text{"format_number(12345.67, en) = " + au::format_number(12345.67, en)},
        au::Text{"format_currency(12345.67, USD, en) = " + au::format_currency(12345.67, au::Currency::USD, en)},
        au::Text{"format_date(2026, 12, 31, en) = " + au::format_date(2026, 12, 31, en)},
        au::Text{"greeting => " + resolve_greeting("en", "Aurora", "3")},
    };

    // 2 Options
    auto opt_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto digits_state = std::make_shared<au::State<int>>(2);
    auto cur_state = std::make_shared<au::State<int>>(0);
    auto style_state = std::make_shared<au::State<int>>(1);
    auto arg_state = std::make_shared<au::State<int>>(0);
    auto refresh_opt = [opt_out, digits_state, cur_state, style_state, arg_state, &catalog,
                        &resolve_greeting]() -> void {
        const auto loc = locale_of("de");
        const int digits = digits_state->get();
        const au::Currency curs[] = {au::Currency::USD, au::Currency::EUR, au::Currency::JPY, au::Currency::CNY,
                                     au::Currency::GBP};
        const au::Currency cur = curs[cur_state->get() % 5];
        const au::DateStyle styles[] = {au::DateStyle::Short, au::DateStyle::Medium, au::DateStyle::Long};
        const au::DateStyle style = styles[style_state->get() % 3];
        std::string name = "Aurora";
        std::string count_text = "5";
        if (arg_state->get() == 1) {
            name = "";
            count_text = "";
        } else if (arg_state->get() == 2) {
            name = "A<B>&\"\\'<> {brace}";
            count_text = "-42.5";
        }
        const std::string greeting = resolve_greeting("de", name, count_text);
        const std::string summary =
            "locale=de digits=" + std::to_string(digits) + " | number=" + au::format_number(12345.678, loc, digits) +
            " | currency=" + std::string{au::to_string(cur)} +
            " default(-1)=" + au::format_currency(12345.678, cur, loc) + " explicit(" + std::to_string(digits) +
            ")=" + au::format_currency(12345.678, cur, loc, digits) + " | date=" + std::string{au::to_string(style)} +
            " " + au::format_date(2026, 12, 31, loc, style) + " | greeting=" + greeting;
        opt_out->set(au::LocalizedString{summary});
    };
    auto mk_cycle = [](const std::shared_ptr<au::State<int>> &st, int mod,
                       std::shared_ptr<au::State<au::LocalizedString>> out, std::function<void()> refresh,
                       const char *label) -> au::Node {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        b->on_click = [st, mod, out = std::move(out), refresh = std::move(refresh)]() -> void {
            st->set((st->get() + 1) % mod);
            refresh();
        };
        return au::Node{b};
    };
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "2 Options - format_number fraction_digits; format_currency Currency x fraction digits; format_date style"));
    props.push_back(mk_cycle(digits_state, 4, opt_out, refresh_opt, "cycle fraction_digits (0..3)"));
    props.push_back(mk_cycle(cur_state, 5, opt_out, refresh_opt, "cycle Currency (USD EUR JPY CNY GBP)"));
    props.push_back(mk_cycle(style_state, 3, opt_out, refresh_opt, "cycle DateStyle (Short Medium Long)"));
    props.push_back(
        mk_cycle(arg_state, 3, opt_out, refresh_opt, "cycle interpolation args (normal / empty / special chars)"));
    props.emplace_back(au::Text{au::TextProps().set_content(*opt_out)});
    const auto ops_i = au::plural_operands_from_int(21);
    const auto ops_d = au::plural_operands_from_double(21.50);
    const auto ops_s = au::plural_operands_from_decimal("21.500");
    props.emplace_back(au::Text{"operands int21: n=" + std::to_string(ops_i.n) + " i=" + std::to_string(ops_i.i) +
                                " v=" + std::to_string(ops_i.v) + " | double21.50: n=" + std::to_string(ops_d.n) +
                                " v=" + std::to_string(ops_d.v) + " f=" + std::to_string(ops_d.f) +
                                " | decimal21.500: v=" + std::to_string(ops_s.v) + " w=" + std::to_string(ops_s.w) +
                                " f=" + std::to_string(ops_s.f) + " t=" + std::to_string(ops_s.t)});
    props.emplace_back(
        au::Text{"ordinal plural_category_ordinal(1..4) en: " +
                 std::string{au::to_string(au::plural_category_ordinal(au::plural_operands_from_int(1), en))} + "," +
                 std::string{au::to_string(au::plural_category_ordinal(au::plural_operands_from_int(2), en))} + "," +
                 std::string{au::to_string(au::plural_category_ordinal(au::plural_operands_from_int(3), en))} + "," +
                 std::string{au::to_string(au::plural_category_ordinal(au::plural_operands_from_int(4), en))}});
    props.emplace_back(
        au::Text{"Currency enum: USD EUR JPY CNY GBP; DateStyle enum: Short Medium Long; PluralCategory: Zero One Two "
                 "Few Many Other"});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    const char *langs[] = {"en", "ru", "ar", "pl"};
    const int nums[] = {0, 1, 2, 3, 5, 11, 21, 101};
    std::vector<au::Node> link;
    link.push_back(
        demo_prop_label("3 Combinations 1 - plural category matrix (rows n, columns en/ru/ar/pl) with resolved entry"));
    for (const int n : nums) {
        std::string line = "n=" + std::to_string(n);
        for (const char *lang : langs) {
            const auto cat = au::plural_category(static_cast<double>(n), locale_of(lang));
            line +=
                " | " + std::string{lang} + ":" + std::string{au::to_string(cat)} + " => " + resolve_plural(lang, n);
        }
        link.emplace_back(au::Text{line});
    }

    auto loc_state = std::make_shared<au::State<int>>(0);
    auto comb_cur = std::make_shared<au::State<int>>(0);
    auto comb_style = std::make_shared<au::State<int>>(1);
    auto comb_count = std::make_shared<au::State<int>>(1);
    auto comb_name = std::make_shared<au::State<int>>(0);
    auto comb_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto refresh_comb = [loc_state, comb_cur, comb_style, comb_count, comb_name, comb_out, &catalog]() -> void {
        const char *tags[] = {"en", "de", "ja", "zh", "ru"};
        const au::Currency curs[] = {au::Currency::USD, au::Currency::EUR, au::Currency::CNY, au::Currency::JPY};
        const au::DateStyle styles[] = {au::DateStyle::Short, au::DateStyle::Medium, au::DateStyle::Long};
        const char *tag = tags[loc_state->get() % 5];
        const auto loc = locale_of(tag);
        const auto cur = curs[comb_cur->get() % 4];
        const auto style = styles[comb_style->get() % 3];
        const int n = comb_count->get();
        const std::string name = comb_name->get() == 0 ? "Aurora" : "A&B <tag> \"quoted\"";
        au::LocalizedString ls =
            au::LocalizedString::tr(au::MessageId{.value = AURORA_K_GREETING_ID},
                                    {au::MessageArg("name", name), au::MessageArg("count", std::to_string(n))});
        const std::string greeting = ls.resolve(&catalog, loc);
        comb_out->set(
            au::LocalizedString{"locale=" + std::string{tag} + " currency=" + std::string{au::to_string(cur)} +
                                " date_style=" + std::string{au::to_string(style)} + " count=" + std::to_string(n) +
                                "\nformat_number(12345.67)=" + au::format_number(12345.67, loc) +
                                " | currency=" + au::format_currency(12345.67, cur, loc) +
                                " | JPY explicit 2=" + au::format_currency(12345.67, au::Currency::JPY, loc, 2) +
                                " explicit 0=" + au::format_currency(12345.67, au::Currency::JPY, loc, 0) +
                                "\ndate=" + au::format_date(2026, 12, 31, loc, style) + " | greeting=" + greeting});
    };
    auto mk_btn = [](const char *label, std::function<void()> fn) -> au::Node {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        b->on_click = std::move(fn);
        return au::Node{b};
    };
    link.push_back(
        demo_prop_label("3 Combinations 2 - locale x currency x date style synchronized + live interpolation"));
    link.push_back(mk_btn("cycle locale (en de ja zh ru)", [loc_state, refresh_comb]() {
        loc_state->set((loc_state->get() + 1) % 5);
        refresh_comb();
    }));
    link.push_back(mk_btn("cycle currency (USD EUR CNY JPY)", [comb_cur, refresh_comb]() {
        comb_cur->set((comb_cur->get() + 1) % 4);
        refresh_comb();
    }));
    link.push_back(mk_btn("cycle date style (Short Medium Long)", [comb_style, refresh_comb]() {
        comb_style->set((comb_style->get() + 1) % 3);
        refresh_comb();
    }));
    link.push_back(mk_btn("cycle count (0 1 2 5 21)", [comb_count, refresh_comb]() {
        const int vals[] = {0, 1, 2, 5, 21};
        int cur = comb_count->get();
        int next = 0;
        for (int i = 0; i < 5; ++i) {
            if (vals[i] == cur) {
                next = vals[(i + 1) % 5];
                break;
            }
        }
        comb_count->set(next);
        refresh_comb();
    }));
    link.push_back(mk_btn("toggle name (plain / special chars)", [comb_name, refresh_comb]() {
        comb_name->set(comb_name->get() == 0 ? 1 : 0);
        refresh_comb();
    }));
    link.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});
    au::Node linkages_body = demo_group(std::move(link), 5.0F);

    digits_state->set(2);
    cur_state->set(0);
    style_state->set(1);
    arg_state->set(0);
    refresh_opt();
    loc_state->set(0);
    comb_cur->set(0);
    comb_style->set(1);
    comb_count->set(1);
    comb_name->set(0);
    refresh_comb();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "i18n format · Aurora Demo", 860.0F, 760.0F, "i18n_format");
}
