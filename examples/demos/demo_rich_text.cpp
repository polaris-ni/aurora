// RichText widget demo (three sections):
//   1 Default    - original styled span showcase preserved.
//   2 Properties - text (summary only), text_color (no set_ prefix) inherited vs explicit, set_spans by value
//                  and by ReadOnlyState, TextSpan fields: text / font (size, weight, style) / color optional.
//   3 Linkages   - color precedence span.color > text_color > theme.on_surface, keyword highlight, mixed-size inline
//   layout.
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/widget/rich_text.h"
#include "aurora/widget/text_span.h"
#include "demo_common.h"

using au::TextSpan;

namespace {

auto normal_spans() -> std::vector<TextSpan> {
    return {
        TextSpan{.text = au::LocalizedString{"Rich text title "},
                 .font = au::Font{.size_pt = 20.0F, .weight = au::FontWeight::Bold},
                 .color = pal::AURORA_PRIMARY},
        TextSpan{
            .text = au::LocalizedString{"Normal body text, supports "}, .font = au::Font{}, .color = pal::AURORA_TEXT},
        TextSpan{.text = au::LocalizedString{"red emphasis"},
                 .font = au::Font{.size_pt = 16.0F},
                 .color = au::Color{200, 0, 0, 255}},
        TextSpan{.text = au::LocalizedString{" and muted color at the end."},
                 .font = au::Font{.size_pt = 14.0F},
                 .color = pal::AURORA_MUTED},
    };
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default.
    au::State<std::vector<TextSpan>> const state{normal_spans()};
    au::RichText rt{state};
    au::Column default_col{GradientTitle{"RichText widget"}, gap(12), std::move(rt)};
    au::Node default_body{std::move(default_col)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("text: summary-only serialization key; real content is supplied by set_spans / TextSpan list"));
    au::RichText by_value;
    by_value.set_spans(normal_spans());
    auto spans_state = std::make_shared<au::State<std::vector<TextSpan>>>(normal_spans());
    au::RichText by_state;
    by_state.set_spans(au::ReadOnlyState<std::vector<TextSpan>>{*spans_state});
    props.push_back(demo_prop_specimen("set_spans(vector<TextSpan>) value overload", au::Node{std::move(by_value)}));
    props.push_back(demo_prop_specimen("set_spans(ReadOnlyState<vector<TextSpan>>) reactive state overload",
                                       au::Node{std::move(by_state)}));

    au::RichText inherited;
    inherited.set_spans({TextSpan{.text = au::LocalizedString{"text_color unset -> inherits theme.on_surface"},
                                  .font = {},
                                  .color = std::nullopt}});
    au::RichText explicit_color;
    explicit_color.set_spans({TextSpan{.text = au::LocalizedString{"text_color explicit accent (no set_ prefix)"},
                                       .font = {},
                                       .color = std::nullopt}});
    explicit_color.text_color(pal::AURORA_ACCENT);
    props.push_back(demo_prop_pair("text_color: inherited theme.on_surface vs explicit accent",
                                   au::Node{std::move(inherited)}, au::Node{std::move(explicit_color)}));

    au::RichText fields;
    fields.set_spans({
        TextSpan{.text = au::LocalizedString{"TextSpan.text "},
                 .font = au::Font{.size_pt = 12.0F},
                 .color = pal::AURORA_TEXT},
        TextSpan{.text = au::LocalizedString{"font size 22 bold "},
                 .font = au::Font{.size_pt = 22.0F, .weight = au::FontWeight::Bold},
                 .color = pal::AURORA_PRIMARY},
        TextSpan{
            .text = au::LocalizedString{"italic 16 "}, .font = au::Font{.size_pt = 16.0F}, .color = pal::AURORA_ACCENT},
        TextSpan{
            .text = au::LocalizedString{"color optional (nullopt -> falls back) "}, .font = {}, .color = std::nullopt},
    });
    props.push_back(demo_prop_specimen("TextSpan fields: text, font(size/weight/style), optional color",
                                       au::Node{std::move(fields)}));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    au::RichText precedence;
    precedence.set_spans({
        TextSpan{.text = au::LocalizedString{"A: explicit span.color (always red) "},
                 .font = {},
                 .color = pal::AURORA_DANGER},
        TextSpan{.text = au::LocalizedString{"B: nullopt color -> text_color if set, else theme.on_surface "},
                 .font = {},
                 .color = std::nullopt},
        TextSpan{.text = au::LocalizedString{"C: explicit span.color overrides text_color too"},
                 .font = {},
                 .color = pal::AURORA_OK},
    });
    precedence.text_color(pal::AURORA_PRIMARY);
    au::RichText fallback_theme;
    fallback_theme.set_spans({
        TextSpan{.text = au::LocalizedString{"A: span.color red | "}, .font = {}, .color = pal::AURORA_DANGER},
        TextSpan{.text = au::LocalizedString{"B: nullopt + no text_color -> theme.on_surface"},
                 .font = {},
                 .color = std::nullopt},
    });
    au::Node precedence_stage =
        demo_group({demo_prop_label("priority: TextSpan.color > RichText::text_color > theme.on_surface"),
                    demo_prop_specimen("text_color(primary) set: B follows primary, A/C keep explicit colors",
                                       au::Node{std::move(precedence)}),
                    demo_prop_specimen("no text_color: B follows theme.on_surface, A keeps explicit red",
                                       au::Node{std::move(fallback_theme)})},
                   4.0F);

    // Keyword highlight: computed text split around the word "fox".
    auto query = std::make_shared<au::State<std::string>>("fox");
    auto source =
        std::make_shared<au::State<std::string>>("The quick brown fox jumps over the lazy fox near the river bank.");
    auto spans_src = std::make_shared<au::State<std::vector<TextSpan>>>(normal_spans());
    auto highlighted = std::make_shared<au::RichText>();
    auto rebuild = [source, query, spans_src, highlighted]() -> void {
        std::vector<TextSpan> out;
        const std::string text = source->get();
        const std::string key = query->get();
        std::size_t pos = 0;
        while (pos < text.size()) {
            const std::size_t hit = key.empty() ? std::string::npos : text.find(key, pos);
            if (hit == std::string::npos) {
                const std::string tail = text.substr(pos);
                out.push_back(
                    TextSpan{.text = au::LocalizedString{tail}, .font = au::Font{}, .color = pal::AURORA_TEXT});
                break;
            }
            if (hit > pos) {
                out.push_back(TextSpan{.text = au::LocalizedString{text.substr(pos, hit - pos)},
                                       .font = au::Font{},
                                       .color = pal::AURORA_TEXT});
            }
            out.push_back(TextSpan{.text = au::LocalizedString{key},
                                   .font = au::Font{.weight = au::FontWeight::Bold},
                                   .color = pal::AURORA_ACCENT});
            pos = hit + key.size();
        }
        spans_src->set(out);
    };
    rebuild();
    auto prev_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("highlight 'lazy'"));
    prev_btn->on_click = [query, rebuild]() -> void {
        query->set("lazy");
        rebuild();
    };
    auto next_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("highlight 'river'"));
    next_btn->on_click = [query, rebuild]() -> void {
        query->set("river");
        rebuild();
    };
    au::Node highlight_stage = demo_group(
        {demo_prop_label("keyword highlighter: computed span list splits text on the active keyword (bold + accent)"),
         au::Row{au::Node{prev_btn}, au::Node{next_btn}}, au::Node{highlighted}},
        4.0F);

    au::RichText mixed;
    mixed.set_spans({
        TextSpan{
            .text = au::LocalizedString{"12pt body "}, .font = au::Font{.size_pt = 12.0F}, .color = pal::AURORA_TEXT},
        TextSpan{.text = au::LocalizedString{"22pt emphasis "},
                 .font = au::Font{.size_pt = 22.0F, .weight = au::FontWeight::Bold},
                 .color = pal::AURORA_PRIMARY},
        TextSpan{.text = au::LocalizedString{"16pt italic tail"},
                 .font = au::Font{.size_pt = 16.0F},
                 .color = pal::AURORA_MUTED},
    });
    au::Node mixed_stage =
        demo_prop_specimen("mixed 12 / 22 / 16pt inline baseline and line height", au::Node{std::move(mixed)});

    au::Node linkages_body =
        demo_group({std::move(precedence_stage), std::move(highlight_stage), std::move(mixed_stage)}, 10.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "RichText · Aurora Demo", 520.0F, 360.0F, "rich_text");
}
