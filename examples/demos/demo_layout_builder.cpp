// LayoutBuilder widget demo (three sections):
//   1 Default    - LayoutBuilder without builder yields an empty child.
//   2 Properties - BuilderFn with constraints readout, set_builder replacement, set_builder_source,
//                  builder_source() and constrained widths.
//   3 Linkages   - live WidthBox constraint changes (1/2/3 columns), external State hot-swap,
//                  TextInput text retention across small/large width changes.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

using BuilderFn = au::LayoutBuilder::BuilderFn;

// Demo-only fixed-width host: changes actual layout constraints so LayoutBuilder reacts.
class WidthBox : public au::SingleChild {
  public:
    explicit WidthBox(au::Node child, float width = 320.0F) : au::SingleChild(std::move(child)), width_(width) {}

    auto set_width(float width) -> void {
        width_ = width;
        mark_needs_layout();
        mark_needs_paint();
    }

    auto type_name() const -> const char * override { return "DemoWidthBox"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        float w = width_;
        if (c.max.has_finite_width()) {
            w = std::min(w, c.max.width);
        }
        au::Constraints inner = c;
        inner.min.width = w;
        inner.max.width = w;
        const au::Size child_size = child_.widget().layout(inner, ctx);
        return c.constrain(au::Size{.width = w, .height = child_size.height});
    }

    auto on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext &ctx) -> void override {
        child_.widget().paint(p, bounds, ctx);
    }

  private:
    float width_;
};

auto width_sample(float width, au::Node child) -> au::Node {
    au::Column box{std::move(child)};
    box.set_modifier(au::Modifier{}.width(width).padding(8.0F).background(au::Color{241, 245, 249}));
    return au::Node{std::move(box)};
}

auto constraint_builder() -> BuilderFn {
    return [](const au::BuildContext &ctx, const au::Constraints &c) -> au::Node {
        (void)ctx;
        const float max_w = c.max.has_finite_width() ? c.max.width : 0.0F;
        const int cols = max_w < 360.0F ? 1 : max_w < 520.0F ? 2 : 3;
        std::vector<au::Node> cards;
        for (int i = 0; i < cols; ++i) {
            au::Column card{au::Text{"card " + std::to_string(i + 1)}};
            card.set_modifier(au::Modifier{}.width(88.0F).padding(8.0F).background(au::Color{226, 232, 240}));
            cards.push_back(au::Node{std::move(card)});
        }
        au::Row row{std::move(cards)};
        row.set_gap(8.0F);
        return au::Column{
            au::Text{"constraints.max.width = " + std::to_string(static_cast<int>(max_w)) + " -> " +
                     std::to_string(cols) + " column(s)"},
            au::Node{std::move(row)},
        };
    };
}

auto card_node(const std::string &text, au::Color background) -> au::Node {
    au::Column card{au::Text{text}};
    card.set_modifier(au::Modifier{}.width(110.0F).padding(8.0F).background(background));
    return au::Node{std::move(card)};
}

auto adaptive_builder() -> BuilderFn {
    return [](const au::BuildContext &ctx, const au::Constraints &c) -> au::Node {
        (void)ctx;
        const float max_w = c.max.has_finite_width() ? c.max.width : 0.0F;
        const int cols = max_w < 260.0F ? 1 : max_w < 440.0F ? 2 : 3;
        std::vector<au::Node> cards;
        cards.reserve(static_cast<std::size_t>(cols));
        static constexpr au::Color COLORS[] = {au::Color{219, 234, 254}, au::Color{220, 252, 231},
                                               au::Color{254, 243, 199}};
        for (int i = 0; i < cols; ++i) {
            cards.push_back(card_node("item " + std::to_string(i + 1), COLORS[static_cast<std::size_t>(i)]));
        }
        au::Row row{std::move(cards)};
        row.set_gap(8.0F);
        return au::Column{
            au::Text{"width " + std::to_string(static_cast<int>(max_w)) + " => " + std::to_string(cols) +
                     " column layout"},
            au::Node{std::move(row)},
        };
    };
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"LayoutBuilder widget"},
        gap(12),
        width_sample(300.0F, au::Node{au::LayoutBuilder{}}),
        demo_prop_label("default LayoutBuilder() has an empty builder and renders a 0x0 child"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_specimen("BuilderFn reads Constraints.max.width: 300 -> 1 column, 430 -> 2 columns",
                           au::Column{width_sample(300.0F, au::Node{au::LayoutBuilder{constraint_builder()}}),
                                      width_sample(430.0F, au::Node{au::LayoutBuilder{constraint_builder()}})}));

    auto replaceable =
        std::make_shared<au::LayoutBuilder>(BuilderFn{[](const au::BuildContext &, const au::Constraints &) {
            return au::Node{au::Text{"builder A: compact placeholder"}};
        }});
    auto btn_a = std::make_shared<au::Button>(au::ButtonProps().set_label("set_builder A"));
    btn_a->on_click = [replaceable]() -> void {
        replaceable->set_builder([](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Node{au::Text{"builder A: compact placeholder"}};
        });
    };
    auto btn_b = std::make_shared<au::Button>(au::ButtonProps().set_label("set_builder B"));
    btn_b->on_click = [replaceable]() -> void {
        replaceable->set_builder([](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Column{au::Text{"builder B: replaced subtree"},
                              au::Text{"set_builder installs an owned source"}};
        });
    };
    au::Column replace_box{au::Node{replaceable}};
    replace_box.set_modifier(au::Modifier{}.width(340.0F).padding(8.0F).background(au::Color{241, 245, 249}));
    props.push_back(demo_group({demo_prop_label("set_builder(BuilderFn): rebuild on every replacement"),
                                au::Row{au::Node{btn_a}, au::Node{btn_b}}, au::Node{std::move(replace_box)}},
                               6.0F));

    auto external_source = std::make_shared<au::State<BuilderFn>>(
        BuilderFn{[](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Node{au::Text{"external State source: variant X"}};
        }});
    au::LayoutBuilder from_external_source;
    from_external_source.set_builder_source(*external_source);
    auto src_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle external builder State"));
    auto use_y = std::make_shared<bool>(false);
    src_btn->on_click = [external_source, use_y]() -> void {
        *use_y = !(*use_y);
        const bool y = *use_y;
        external_source->set(BuilderFn{[y](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Node{au::Text{y ? "external State source: variant Y" : "external State source: variant X"}};
        }});
    };
    au::Column source_box{au::Node{std::move(from_external_source)}};
    source_box.set_modifier(au::Modifier{}.width(340.0F).padding(8.0F).background(au::Color{241, 245, 249}));
    props.push_back(
        demo_group({demo_prop_label("set_builder_source(ReadOnlyState<BuilderFn>): external State drives rebuilds"),
                    au::Node{src_btn}, au::Node{std::move(source_box)}},
                   6.0F));

    props.push_back(demo_prop_specimen(
        "builder_source() exposes the installed ReadOnlyState<BuilderFn> for host inspection",
        au::Column{
            au::Text{"LayoutBuilder::builder_source() returns a ReadOnlyState<BuilderFn> copy"},
            width_sample(340.0F,
                         au::Node{au::LayoutBuilder{[](const au::BuildContext &, const au::Constraints &) -> au::Node {
                             return au::Node{au::Text{"builder installed as an owned constant source"}};
                         }}}),
        }));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: live constraint changes through WidthBox.
    auto live_box = std::make_shared<WidthBox>(au::Node{au::LayoutBuilder{adaptive_builder()}}, 220.0F);
    auto width_html = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"WidthBox width = 220"});
    const auto set_width = [live_box, width_html](float width) -> void {
        live_box->set_width(width);
        width_html->set(au::LocalizedString{"WidthBox width = " + std::to_string(static_cast<int>(width))});
    };
    auto w220 = std::make_shared<au::Button>(au::ButtonProps().set_label("width 220"));
    w220->on_click = [set_width]() -> void { set_width(220.0F); };
    auto w360 = std::make_shared<au::Button>(au::ButtonProps().set_label("width 360"));
    w360->on_click = [set_width]() -> void { set_width(360.0F); };
    auto w520 = std::make_shared<au::Button>(au::ButtonProps().set_label("width 520"));
    w520->on_click = [set_width]() -> void { set_width(520.0F); };
    linkages.push_back(
        demo_group({demo_prop_label("constraints are real: changing WidthBox width rebuilds into 1 / 2 / 3 columns"),
                    au::Row{au::Node{w220}, au::Node{w360}, au::Node{w520}},
                    au::Text{au::TextProps().set_content(*width_html)}, au::Node{live_box}},
                   8.0F));

    // Linkage 2: hot-swap builder source with external State.
    auto hot_state = std::make_shared<au::State<BuilderFn>>(
        BuilderFn{[](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Node{au::Text{"hot source: builder ALPHA"}};
        }});
    au::LayoutBuilder hot_target;
    hot_target.set_builder_source(*hot_state);
    auto hot_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("flip external source"));
    auto hot_flag = std::make_shared<bool>(false);
    hot_btn->on_click = [hot_state, hot_flag]() -> void {
        *hot_flag = !(*hot_flag);
        hot_state->set(BuilderFn{[flag = *hot_flag](const au::BuildContext &, const au::Constraints &) -> au::Node {
            return au::Node{au::Text{flag ? "hot source: builder BETA" : "hot source: builder ALPHA"}};
        }});
    };
    au::Column hot_box{au::Node{std::move(hot_target)}};
    hot_box.set_modifier(au::Modifier{}.width(340.0F).padding(8.0F).background(au::Color{236, 253, 245}));
    linkages.push_back(demo_group(
        {demo_prop_label("set_builder_source keeps the external State; constraints are unchanged (width 340)"),
         au::Node{hot_btn}, au::Node{std::move(hot_box)}},
        8.0F));

    // Linkage 3: TextInput text retention across small/large width changes.
    auto shared_text = std::make_shared<au::State<std::string>>("type here");
    const auto input_builder = [shared_text](const au::BuildContext &, const au::Constraints &c) -> au::Node {
        const float max_w = c.max.has_finite_width() ? c.max.width : 0.0F;
        return au::Column{
            au::Text{"width = " + std::to_string(static_cast<int>(max_w))},
            au::TextInput{au::TextInputProps().set_value(*shared_text).set_placeholder("edit me")},
        };
    };
    auto input_box = std::make_shared<WidthBox>(au::Node{au::LayoutBuilder{input_builder}}, 300.0F);
    auto text_readout = au::computed([shared_text]() -> au::LocalizedString {
        return au::LocalizedString{"shared State text = \"" + shared_text->get() + "\""};
    });
    auto narrow_input = std::make_shared<au::Button>(au::ButtonProps().set_label("width 300"));
    narrow_input->on_click = [input_box]() -> void { input_box->set_width(300.0F); };
    auto slightly_wide_input = std::make_shared<au::Button>(au::ButtonProps().set_label("width 306 (small change)"));
    slightly_wide_input->on_click = [input_box]() -> void { input_box->set_width(306.0F); };
    auto wide_input = std::make_shared<au::Button>(au::ButtonProps().set_label("width 500 (large change)"));
    wide_input->on_click = [input_box]() -> void { input_box->set_width(500.0F); };
    linkages.push_back(demo_group(
        {demo_prop_label("TextInput value bound to shared State; resizing constraints preserves the edited text"),
         au::Row{au::Node{narrow_input}, au::Node{slightly_wide_input}, au::Node{wide_input}},
         au::Text{au::TextProps().set_content(text_readout)}, au::Node{input_box}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    replaceable.reset();
    btn_a.reset();
    btn_b.reset();
    external_source.reset();
    src_btn.reset();
    live_box.reset();
    width_html.reset();
    w220.reset();
    w360.reset();
    w520.reset();
    hot_state.reset();
    hot_btn.reset();
    hot_flag.reset();
    shared_text.reset();
    input_box.reset();
    narrow_input.reset();
    slightly_wide_input.reset();
    wide_input.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "LayoutBuilder · Aurora Demo", 660.0F, 540.0F, "layout_builder");
}
