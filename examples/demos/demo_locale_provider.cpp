// LocaleProvider widget demo (three sections):
//   1 Default    - default Locale injection (English) read through BuildContext.
//   2 Properties - Locale fields (language/script/region), text direction, State vs constant payload.
//   3 Linkages   - live locale switch with in-memory MessageCatalog, nested override, localized vs literal.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

class LocaleProbe : public au::LeafWidget {
  public:
    explicit LocaleProbe(std::string heading) : heading_(std::move(heading)) {}

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "LocaleProbe"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "LocaleProbe", .children_policy = "none"};
    }
    [[nodiscard]] auto can_cache_layout() const -> bool override { return false; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 360.0F, .height = 30.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *loc = ctx.environment<au::Locale>();
        const std::string tag = loc != nullptr ? loc->tag() : std::string{"(no LocaleProvider)"};
        const std::string dir = loc != nullptr && loc->text_direction() == au::TextDirection::RTL ? "RTL" : "LTR";
        const auto *theme = ctx.environment<au::Theme>();
        const au::Color fg = theme != nullptr ? theme->roles.on_surface : au::Color{17, 24, 39};
        const au::Color bg = theme != nullptr ? theme->roles.surface : au::Color{255, 255, 255};
        p.fill_rect(b, bg);
        p.draw_rect(b, au::Color{203, 213, 225});
        const std::string line = heading_ + " tag=" + tag + " direction=" + dir;
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 7.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 18.0F}},
                    line, au::Font{.size_pt = 13.0F}, fg);
    }

  private:
    std::string heading_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"LocaleProvider widget"},
        gap(12),
        au::LocaleProvider{au::Locale{}, LocaleProbe{"default LocaleProvider:"}},
        au::Text{R"(default Locale{language="en", script="", region=""} -> tag en)"},
    };

    // =================== 2 Properties ===================
    const au::Locale en{.language = "en"};
    const au::Locale zh{.language = "zh", .script = "Hans", .region = "CN"};
    const au::Locale ar{.language = "ar", .region = "EG"};
    const auto locale_state = std::make_shared<au::State<au::Locale>>(en);

    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen(
        "Locale payload fields: en | zh-Hans-CN | ar-EG (language + script + region)",
        au::Column{au::LocaleProvider{en, LocaleProbe{"en:"}}, au::LocaleProvider{zh, LocaleProbe{"zh-Hans-CN:"}},
                   au::LocaleProvider{ar, LocaleProbe{"ar-EG:"}}}));

    props.push_back(demo_prop_specimen("text_direction derived: LTR (en/zh) vs RTL (ar-EG)",
                                       au::Column{au::LocaleProvider{ar, LocaleProbe{"RTL sample:"}}}));

    props.push_back(demo_prop_specimen("payload ReadOnlyState<Locale>: constant value | reactive State<Locale>",
                                       au::Column{au::LocaleProvider{en, LocaleProbe{"constant:"}},
                                                  au::LocaleProvider{*locale_state, LocaleProbe{"reactive State:"}}}));

    props.push_back(demo_prop_specimen(
        "child may be arbitrary subtree: single Text | Column of locale-aware texts",
        au::LocaleProvider{zh, au::Column{au::Text{"child = Text"}, au::Text{"child = Column row"}}}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // In-memory catalog with two test messages, independent of external .bin files.
    au::MessageCatalog catalog;
    constexpr std::uint32_t base_id = 700000U;
    au::Result<void> reg = catalog.register_vocabulary(base_id, {"locale_demo.greeting", "locale_demo.action"});
    if (!reg) {
        return 1;
    }
    const au::Locale fr{.language = "fr", .region = "FR"};
    const au::Locale de{.language = "de", .region = "DE"};
    catalog.set_default_locale(en);
    auto add_entry = [&catalog](const au::Locale &loc, std::string_view name, std::string tmpl) -> bool {
        return static_cast<bool>(catalog.add(loc, name, std::move(tmpl)));
    };
    if (!add_entry(en, "locale_demo.greeting", "Hello, {name}!") ||
        !add_entry(en, "locale_demo.action", "Switch language") ||
        !add_entry(fr, "locale_demo.greeting", "Bonjour, {name}!") ||
        !add_entry(fr, "locale_demo.action", "Changer de langue") ||
        !add_entry(de, "locale_demo.greeting", "Hallo, {name}!") ||
        !add_entry(de, "locale_demo.action", "Sprache wechseln")) {
        return 3;
    }
    const au::MessageId k_greeting{base_id};
    const au::MessageId k_action{base_id + 1U};
    const auto localized_greeting = [k_greeting]() -> au::LocalizedString {
        return au::LocalizedString::tr(k_greeting, {au::MessageArg{"name", "Ada"}});
    };

    // Linkage 1: live locale switch across the whole subtree (State<Locale>).
    auto locale_state_live = std::make_shared<au::State<au::Locale>>(en);
    auto switch_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle en / fr / de"));
    switch_btn->on_click = [locale_state_live]() -> void {
        const std::string lang = locale_state_live->get().language;
        locale_state_live->set(lang == "en"   ? au::Locale{.language = "fr", .region = "FR"}
                               : lang == "fr" ? au::Locale{.language = "de", .region = "DE"}
                                              : au::Locale{.language = "en"});
    };
    auto live_content = std::make_shared<au::Text>(au::TextProps().set_content(localized_greeting()));
    au::Node live_tree = au::MessageCatalogProvider{
        &catalog,
        au::LocaleProvider{*locale_state_live,
                           au::Column{LocaleProbe{"live:"}, au::Node{live_content},
                                      au::Button{au::ButtonProps().set_label(au::LocalizedString::tr(k_action))}}}};
    linkages.push_back(demo_group(
        {demo_prop_label("State<Locale> + in-memory MessageCatalog: toggle en/fr/de updates all localized texts"),
         au::Row{au::Node{switch_btn}, au::Text{"switch locale -> localized content below changes"}},
         std::move(live_tree)},
        8.0F));

    // Linkage 2: nested LocaleProvider override (outer en, inner fr, return to outer).
    au::Node nested = au::MessageCatalogProvider{
        &catalog, au::LocaleProvider{
                      en, au::Column{
                              au::Row{LocaleProbe{"outer:"}, au::Text{localized_greeting()}},
                              au::LocaleProvider{fr, au::Column{LocaleProbe{"inner:"}, au::Text{localized_greeting()}}},
                              au::Row{LocaleProbe{"back to outer:"}, au::Text{localized_greeting()}},
                          }}};
    linkages.push_back(
        demo_group({demo_prop_label("nested LocaleProvider: outer en | inner fr override | sibling back to outer en"),
                    std::move(nested)},
                   8.0F));

    // Linkage 3: LocalizedString source vs plain literal string under locale switch.
    auto compare_locale = std::make_shared<au::State<au::Locale>>(en);
    auto compare_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle en / fr"));
    // NOLINTNEXTLINE(bugprone-exception-escape)
    compare_btn->on_click = [compare_locale, en, fr]() -> void {
        compare_locale->set(compare_locale->get().language == "en" ? fr : en);
    };
    au::Node compare = au::MessageCatalogProvider{
        &catalog,
        au::LocaleProvider{*compare_locale,
                           au::Column{
                               au::Row{au::Text{"LocalizedString:"}, au::Text{localized_greeting()}},
                               au::Row{au::Text{"plain literal string:"}, au::Text{"Hello, {name}! (hard-coded)"}},
                               au::Row{au::Text{"LocalizedString button:"},
                                       au::Button{au::ButtonProps().set_label(au::LocalizedString::tr(k_action))}},
                               au::Row{au::Text{"literal button:"},
                                       au::Button{au::ButtonProps().set_label("Switch language (literal)")}},
                           }}};
    linkages.push_back(demo_group(
        {demo_prop_label("LocalizedString (catalog-backed) x plain literal: only localized labels follow Locale"),
         au::Node{compare_btn}, std::move(compare)},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    switch_btn.reset();
    live_content.reset();
    compare_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "LocaleProvider · Aurora Demo", 660.0F, 520.0F, "locale_provider");
}
