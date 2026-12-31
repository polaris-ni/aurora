// Provider<T> widget demo (three sections):
//   1 Default    - original ThemeProvider / LocaleProvider / MediaQueryProvider Column (4 items in order) preserved
//                  (TC-STATE-006).
//   2 Properties - props [] (no table keys): Provider(ReadOnlyState<T> value, Node child) + value() read API,
//                  child subtree reads ctx.environment<T>(); independent int and string providers.
//   3 Linkages   - reactive State<int> payload refresh, lexical inner override vs outer, Show remount reads latest
//   value.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

class IntReader : public au::LeafWidget {
  public:
    explicit IntReader(std::string prefix) : prefix_(std::move(prefix)) {}
    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "IntReader"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "IntReader", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 240.0F, .height = 36.0F});
    }
    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *v = ctx.environment<int>();
        const std::string text = prefix_ + (v != nullptr ? std::to_string(*v) : std::string{"<none>"});
        p.fill_rect(b, pal::AURORA_SURFACE);
        p.draw_rect(b, pal::AURORA_BORDER);
        p.draw_text({.origin = {.x = b.origin.x + 8.0F, .y = b.origin.y + 8.0F},
                     .size = {.width = b.size.width - 16.0F, .height = 20.0F}},
                    text, au::Font{.size_pt = 14.0F}, pal::AURORA_TEXT);
    }

  private:
    std::string prefix_;
};

class StringReader : public au::LeafWidget {
  public:
    explicit StringReader(std::string prefix) : prefix_(std::move(prefix)) {}
    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "StringReader"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "StringReader", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 240.0F, .height = 36.0F});
    }
    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *v = ctx.environment<std::string>();
        const std::string text = prefix_ + (v != nullptr ? *v : std::string{"<none>"});
        p.fill_rect(b, pal::AURORA_PRIMARY_SOFT);
        p.draw_rect(b, pal::AURORA_BORDER);
        p.draw_text({.origin = {.x = b.origin.x + 8.0F, .y = b.origin.y + 8.0F},
                     .size = {.width = b.size.width - 16.0F, .height = 20.0F}},
                    text, au::Font{.size_pt = 14.0F}, pal::AURORA_TEXT);
    }

  private:
    std::string prefix_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original four-item Column and provider trio preserved.
    const auto light = au::Theme::light();
    const auto zh = au::Locale{.language = "zh", .region = "CN"};
    const auto mq = au::MediaQuery::of(2.0);
    au::Node content = au::Column{
        GradientTitle{"Provider trio"},
        gap(12),
        au::Text{au::LocalizedString{"ThemeProvider / LocaleProvider / MediaQueryProvider"}},
        BrandBadge{"brand badge", pal::AURORA_PRIMARY},
        au::Text{au::LocalizedString{"scale = 2.0 (from MediaQuery)"}},
    };
    au::Node default_body =
        Card{au::MediaQueryProvider{mq, au::LocaleProvider{zh, au::ThemeProvider{light, std::move(content)}}}};

    // 2 Properties: constructor payload + value() + environment reads.
    au::State<int> int_payload{7};
    au::State<std::string> string_payload{"admin"};
    au::Provider<int> int_provider{au::ReadOnlyState<int>{int_payload},
                                   au::Node{IntReader{"ctx.environment<int>() = "}}};
    au::Provider<std::string> string_provider{au::ReadOnlyState<std::string>{string_payload},
                                              au::Node{StringReader{"ctx.environment<string>() = "}}};
    au::Node props_body = demo_group(
        {demo_prop_label("props: [] - template Provider<T>(ReadOnlyState<T> value, Node child); value() returns the "
                         "ReadOnlyState<T> payload"),
         demo_prop_label("two independent Provider types (int spacing and string role) wrap separate subtrees; "
                         "consumers read ctx.environment<T>()"),
         au::Node{std::move(int_provider)}, au::Node{std::move(string_provider)},
         au::Text{au::LocalizedString{
             "Provider<int>::value() and Provider<string>::value() are the injected ReadOnlyState handles"}}},
        6.0F);

    // 3 Linkages 1: reactive payload.
    auto counter = std::make_shared<au::State<int>>(0);
    auto child_a = std::make_shared<IntReader>("deep grandchild A sees = ");
    auto child_b = std::make_shared<IntReader>("deep grandchild B sees = ");
    auto inc = std::make_shared<au::Button>(au::ButtonProps().set_label("payload +1"));
    inc->on_click = [counter]() -> void { counter->set(counter->get() + 1); };
    auto provider_node = std::make_shared<au::Provider<int>>(au::ReadOnlyState<int>{*counter},
                                                             au::Node{au::Row{au::Node{child_a}, au::Node{child_b}}});
    au::Column reactive_col{au::Node{inc}, au::Node{provider_node}};
    au::Node reactive_stage =
        demo_group({demo_prop_label("reactive payload: State<int> drives Provider payload; descendants reading "
                                    "environment<int>() update without rebuilding the static sibling Text"),
                    au::Text{"static sibling Text stays untouched"}, au::Node{std::move(reactive_col)}},
                   4.0F);

    // 3 Linkages 2: lexical override.
    au::State<std::string> outer_val{"outer"};
    au::State<std::string> inner_val{"inner"};
    auto inner_provider = std::make_shared<au::Provider<std::string>>(au::ReadOnlyState<std::string>{inner_val},
                                                                      au::Node{StringReader{"inner subtree reads = "}});
    au::Column outer_col{au::Node{StringReader{"outer sibling reads = "}}, au::Node{inner_provider},
                         au::Node{StringReader{"outer sibling 2 reads = "}}};
    au::Provider<std::string> outer_provider{au::ReadOnlyState<std::string>{outer_val}, au::Node{std::move(outer_col)}};
    au::Node override_stage = demo_group({demo_prop_label("lexical shadowing: nested Provider<string> overrides only "
                                                          "its own subtree; outer siblings keep outer value"),
                                          au::Node{std::move(outer_provider)}},
                                         4.0F);

    // 3 Linkages 3: Show remount reads latest value.
    auto latest = std::make_shared<au::State<int>>(1);
    auto shown = std::make_shared<au::State<bool>>(true);
    auto reader = std::make_shared<IntReader>("remounted consumer reads = ");
    auto mounted = std::make_shared<au::Provider<int>>(au::ReadOnlyState<int>{*latest}, au::Node{reader});
    auto bump = std::make_shared<au::Button>(au::ButtonProps().set_label("outer State +10"));
    bump->on_click = [latest]() -> void { latest->set(latest->get() + 10); };
    auto toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle Show mount"));
    toggle->on_click = [shown]() -> void { shown->set(!shown->get()); };
    au::Column remount_col{au::Row{au::Node{bump}, au::Node{toggle}}, au::Show{*shown, au::Node{mounted}}};
    au::Node remount_stage =
        demo_group({demo_prop_label("Show remount: hide consumer, change outer State<int> while unmounted, reopen -> "
                                    "newly mounted subtree reads latest value"),
                    au::Node{std::move(remount_col)}},
                   4.0F);

    au::Node linkages_body =
        demo_group({std::move(reactive_stage), std::move(override_stage), std::move(remount_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Provider · Aurora Demo", 520.0F, 420.0F, "provider");
}
