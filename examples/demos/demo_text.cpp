// Text widget demo (three sections):
//   1 Default    - original Text showcase lines preserved (manual-test anchors).
//   2 Properties - all 16 TextProps keys: content, font_size, color, text_align (6), direction,
//                  max_lines, overflow (set_text_overflow), soft_wrap, line_height, letter_spacing,
//                  word_spacing, font_weight (9), font_style (2), decoration (4), decoration_color, background_color.
//   3 Linkages   - narrow width x soft_wrap x overflow, LTR/RTL alignment table, decoration color resolution.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto fixed_text(const std::string &label, float w, au::TextProps props) -> au::Node {
    (void)label;
    au::Text t{std::move(props)};
    t.set_modifier(au::Modifier{}.width(w));
    return au::Node{std::move(t)};
}

auto ptext(const std::string &label) -> au::TextProps {
    return au::TextProps().set_content(au::LocalizedString{label});
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    const au::LocalizedString k_para = au::LocalizedString{
        "The quick brown fox jumps over the lazy dog while a silent river flows "
        "beyond the quiet hills and the pale moon rises above the sleeping town."};

    // 1 Default: original showcase preserved.
    au::Column default_root{
        GradientTitle{"Text widget"},
        gap(12),
        au::Text{au::TextProps().set_content(au::LocalizedString{"Default 14pt text"}).set_color(pal::AURORA_TEXT)},
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Bold 22pt blue"})
                     .set_font_size(22.0F)
                     .set_font_weight(au::FontWeight::Bold)
                     .set_color(pal::AURORA_PRIMARY)},
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Muted 16pt"})
                     .set_font_size(16.0F)
                     .set_color(pal::AURORA_MUTED)},
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Accent 18pt"})
                     .set_font_size(18.0F)
                     .set_color(pal::AURORA_ACCENT)},
        gap(8),
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{
                         "Letter spacing 4dp · word spacing 8dp (consistent with cursor/selection/hit)"})
                     .set_font_size(16.0F)
                     .set_color(pal::AURORA_TEXT)
                     .set_letter_spacing(4.0F)
                     .set_word_spacing(8.0F)},
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Italic (FontStyle::Italic)"})
                     .set_font_size(16.0F)
                     .set_color(pal::AURORA_ACCENT)
                     .set_font_style(au::FontStyle::Italic)},
        gap(8),
        au::Text{au::TextProps()
                     .set_content(k_para)
                     .set_font_size(15.0F)
                     .set_color(pal::AURORA_TEXT)
                     .set_text_align(au::TextAlign::Justify)
                     .set_soft_wrap(true)},
    };
    au::Node default_body{std::move(default_root)};

    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("content: LocalizedString set_content (above); font_size and color inherit theme when unset"));
    props.push_back(demo_prop_pair("color: inherited theme.on_surface vs explicit primary",
                                   au::Text{ptext("inherited color fallback")},
                                   au::Text{ptext("explicit primary color").set_color(pal::AURORA_PRIMARY)}));
    props.push_back(demo_prop_pair("font_size: inherited type_scale vs explicit 24pt",
                                   au::Text{ptext("inherited body size")},
                                   au::Text{ptext("explicit 24pt size").set_font_size(24.0F)}));
    // text_align all 6 in a fixed 360dp box.
    std::vector<au::Node> aligns;
    for (auto [name, al] : std::vector<std::pair<const char *, au::TextAlign>>{{"Left", au::TextAlign::Left},
                                                                               {"Right", au::TextAlign::Right},
                                                                               {"Center", au::TextAlign::Center},
                                                                               {"Start", au::TextAlign::Start},
                                                                               {"End", au::TextAlign::End},
                                                                               {"Justify", au::TextAlign::Justify}}) {
        aligns.push_back(fixed_text(
            std::string{"text_align="} + name + ": The quick brown fox jumps over the lazy dog again and again", 340.0F,
            ptext(std::string{"text_align="} + name + ": The quick brown fox jumps over the lazy dog again and again")
                .set_text_align(al)
                .set_soft_wrap(true)));
    }
    props.push_back(demo_group(std::move(aligns), 2.0F));
    props.push_back(
        demo_group({fixed_text("direction=LTR (default inherited): Start aligns left, End aligns right", 340.0F,
                               ptext("direction=LTR: Start aligns left, End aligns right")
                                   .set_direction(au::TextDirection::LTR)
                                   .set_text_align(au::TextAlign::Start)),
                    fixed_text("direction=RTL: Start aligns right, End aligns left", 340.0F,
                               ptext("direction=RTL: Start aligns right, End aligns left")
                                   .set_direction(au::TextDirection::RTL)
                                   .set_text_align(au::TextAlign::Start))},
                   2.0F));
    props.push_back(
        demo_group({demo_prop_label("with narrow width and long content: max_lines / overflow / soft_wrap"),
                    fixed_text("max_lines=1 with Ellipsis", 200.0F,
                               ptext("max_lines=1 long text that should be truncated with an ellipsis at the end")
                                   .set_max_lines(1)
                                   .set_text_overflow(au::TextOverflow::Ellipsis)),
                    fixed_text("overflow=Clip", 200.0F,
                               ptext("overflow=Clip long text that should be clipped at the edge of the box")
                                   .set_max_lines(1)
                                   .set_text_overflow(au::TextOverflow::Clip)),
                    fixed_text("overflow=Fade", 200.0F,
                               ptext("overflow=Fade long text that should fade out toward the edge")
                                   .set_max_lines(1)
                                   .set_text_overflow(au::TextOverflow::Fade)),
                    fixed_text("soft_wrap=true (wraps into multiple lines)", 200.0F,
                               ptext("soft_wrap=true wraps this long sentence into several lines").set_soft_wrap(true)),
                    fixed_text("soft_wrap=false (single line)", 200.0F,
                               ptext("soft_wrap=false keeps this long sentence on one line").set_soft_wrap(false))},
                   3.0F));
    props.push_back(
        demo_group({demo_prop_pair("line_height 1.0 vs 2.0",
                                   fixed_text("line_height=1.0 wraps onto two\nlines", 240.0F,
                                              ptext("line_height=1.0 wraps onto two\nlines").set_line_height(1.0F)),
                                   fixed_text("line_height=2.0 wraps onto two lines", 240.0F,
                                              ptext("line_height=2.0 wraps onto two\nlines").set_line_height(2.0F))),
                    demo_prop_label("letter_spacing 0 vs 4 and word_spacing 0 vs 8"),
                    au::Row{au::Text{ptext("letter spacing default")}, gap(0),
                            au::Text{ptext("letter spacing 4").set_letter_spacing(4.0F)}},
                    au::Row{au::Text{ptext("word spacing default")}, gap(0),
                            au::Text{ptext("word spacing 8 now").set_word_spacing(8.0F)}}},
                   4.0F));
    std::vector<au::Node> weights;
    for (auto [name, w] :
         std::vector<std::pair<const char *, au::FontWeight>>{{"Thin", au::FontWeight::Thin},
                                                              {"ExtraLight", au::FontWeight::ExtraLight},
                                                              {"Light", au::FontWeight::Light},
                                                              {"Normal", au::FontWeight::Normal},
                                                              {"Medium", au::FontWeight::Medium},
                                                              {"SemiBold", au::FontWeight::SemiBold},
                                                              {"Bold", au::FontWeight::Bold},
                                                              {"ExtraBold", au::FontWeight::ExtraBold},
                                                              {"Black", au::FontWeight::Black}}) {
        weights.emplace_back(au::Text{ptext(std::string{"FontWeight="} + name).set_font_weight(w)});
    }
    props.push_back(demo_group(std::move(weights), 1.0F));
    props.emplace_back(au::Row{au::Text{ptext("font_style=Normal")},
                               au::Text{ptext("font_style=Italic").set_font_style(au::FontStyle::Italic)}});
    props.emplace_back(au::Row{au::Text{ptext("decoration=None")},
                               au::Text{ptext("Underline").set_decoration(au::TextDecoration::Underline)},
                               au::Text{ptext("Overline").set_decoration(au::TextDecoration::Overline)},
                               au::Text{ptext("LineThrough").set_decoration(au::TextDecoration::LineThrough)}});
    props.push_back(
        demo_prop_pair("decoration_color: inherited (default) vs explicit red, both with decoration=Underline",
                       au::Text{ptext("inherited decoration color")
                                    .set_decoration(au::TextDecoration::Underline)
                                    .set_color(pal::AURORA_PRIMARY)},
                       au::Text{ptext("explicit red decoration color")
                                    .set_decoration(au::TextDecoration::Underline)
                                    .set_color(pal::AURORA_PRIMARY)
                                    .set_decoration_color(pal::AURORA_DANGER)}));
    props.push_back(demo_prop_pair(
        "background_color: default transparent vs explicit soft yellow", au::Text{ptext("transparent background")},
        au::Text{ptext("explicit background color").set_background_color(au::Color{254, 240, 138})}));
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // Linkages 1: narrow width presets x soft_wrap.
    auto narrow_on = std::make_shared<au::State<bool>>(true);
    auto nowrap_on = std::make_shared<au::State<bool>>(false);
    auto toggle_wrap = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle soft_wrap"));
    toggle_wrap->on_click = [narrow_on, nowrap_on]() -> void {
        narrow_on->set(!narrow_on->get());
        nowrap_on->set(!nowrap_on->get());
    };
    const std::string long_line = "This sentence is intentionally long to demonstrate narrow width overflow behaviour";
    au::Column narrow_stage{
        au::Node{toggle_wrap},
        au::Show{*narrow_on, fixed_text("soft_wrap=true @ 200dp (wraps, max_lines=2, Ellipsis): " + long_line, 200.0F,
                                        au::TextProps()
                                            .set_content(au::LocalizedString{
                                                "wraps at 200dp with max_lines=2 and Ellipsis: " + long_line})
                                            .set_soft_wrap(true)
                                            .set_max_lines(2)
                                            .set_text_overflow(au::TextOverflow::Ellipsis))},
        au::Show{*nowrap_on, fixed_text("soft_wrap=false @ 200dp (single line Ellipsis): " + long_line, 200.0F,
                                        au::TextProps()
                                            .set_content(au::LocalizedString{
                                                "single line at 200dp with max_lines=1 and Ellipsis: " + long_line})
                                            .set_soft_wrap(false)
                                            .set_max_lines(1)
                                            .set_text_overflow(au::TextOverflow::Ellipsis))},
    };
    narrow_stage.set_gap(4.0F);

    // Linkages 2: logical alignment table.
    au::Node align_table = demo_group(
        {demo_prop_label("Left/Right are absolute; Start/End follow direction (LTR -> left/right, RTL -> right/left)"),
         fixed_text("LTR Left  : abcdefghijklmnop", 260.0F,
                    ptext("LTR Left  : abcdefghijklmnop")
                        .set_direction(au::TextDirection::LTR)
                        .set_text_align(au::TextAlign::Left)),
         fixed_text("LTR Start : abcdefghijklmnop", 260.0F,
                    ptext("LTR Start : abcdefghijklmnop")
                        .set_direction(au::TextDirection::LTR)
                        .set_text_align(au::TextAlign::Start)),
         fixed_text("LTR End   : abcdefghijklmnop", 260.0F,
                    ptext("LTR End   : abcdefghijklmnop")
                        .set_direction(au::TextDirection::LTR)
                        .set_text_align(au::TextAlign::End)),
         fixed_text("RTL Left  : abcdefghijklmnop", 260.0F,
                    ptext("RTL Left  : abcdefghijklmnop")
                        .set_direction(au::TextDirection::RTL)
                        .set_text_align(au::TextAlign::Left)),
         fixed_text("RTL Start : abcdefghijklmnop", 260.0F,
                    ptext("RTL Start : abcdefghijklmnop")
                        .set_direction(au::TextDirection::RTL)
                        .set_text_align(au::TextAlign::Start)),
         fixed_text("RTL End   : abcdefghijklmnop", 260.0F,
                    ptext("RTL End   : abcdefghijklmnop")
                        .set_direction(au::TextDirection::RTL)
                        .set_text_align(au::TextAlign::End)),
         fixed_text("Justify: " + std::string{"The quick brown fox jumps over the lazy dog. "} +
                        "The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog.",
                    260.0F,
                    au::TextProps()
                        .set_content(au::LocalizedString{
                            "Justify: The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the "
                            "lazy dog. The quick brown fox jumps over the lazy dog."})
                        .set_text_align(au::TextAlign::Justify)
                        .set_soft_wrap(true))},
        2.0F);

    // Linkages 3: decoration line color resolution.
    auto themed = std::make_shared<au::State<bool>>(false);
    auto theme_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle text color blue/red"));
    theme_btn->on_click = [themed]() -> void { themed->set(!themed->get()); };
    au::Node decor_stage = demo_group({demo_prop_label("decoration=Underline on both: left decoration_color unset "
                                                       "follows current text color; right explicit green stays green"),
                                       au::Node{theme_btn},
                                       au::Row{au::Text{ptext("decoration follows text color")
                                                            .set_decoration(au::TextDecoration::Underline)
                                                            .set_color(pal::AURORA_PRIMARY)},
                                               au::Text{ptext("explicit green decoration")
                                                            .set_decoration(au::TextDecoration::Underline)
                                                            .set_color(pal::AURORA_PRIMARY)
                                                            .set_decoration_color(pal::AURORA_OK)}}},
                                      4.0F);

    au::Node linkages_body =
        demo_group({demo_prop_specimen("narrow width x soft_wrap x overflow", au::Node{std::move(narrow_stage)}),
                    demo_prop_specimen("LTR/RTL x Left/Start/End + Justify", std::move(align_table)),
                    demo_prop_specimen("decoration color: inherited vs explicit", std::move(decor_stage))},
                   12.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Text · Aurora Demo", 520.0F, 460.0F, "text");
}
