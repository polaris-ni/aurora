// Layout / appearance / clip Modifiers + Widget base sizing demo (non-control, three sections):
//   1 Default    - a card layered with padding -> background -> border.
//   2 Options    - padding float/EdgeInsets; background(color,radius); border(width,color) & BorderSpec;
//   clip/clip_rounded;
//                  size/width/height; fill_max_width/height/size; align; offset; expand (flex_weight getter note);
//                  then(Padding) node append; Widget base width/height Length vs Modifier sizing side-by-side.
//   3 Combinations - chain order (padding/background swap, clip_rounded at head vs tail); align().size() vs
//   size().align();
//                  base Length width vs Modifier size vs expand(1)/expand(2).
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/modifier/modifier.h"
#include "aurora/modifier/modifier_layout.h"
#include "demo_common.h"

namespace {

auto mk_text(const std::string &s, const au::Modifier &m) -> std::shared_ptr<au::Text> {
    auto t = std::make_shared<au::Text>(s);
    t->set_modifier(m);
    return t;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_box = mk_text(
        "classic card",
        au::Modifier{}.padding(16.0F).background(pal::AURORA_PRIMARY_SOFT, 6.0F).border(1.0F, pal::AURORA_PRIMARY));
    au::Node default_body = au::Column{
        GradientTitle{"Modifier layout"},
        au::Text{"1 Default - one card: padding -> background -> border"},
        au::Node{def_box},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - padding(float / EdgeInsets), background(color, radius), border overloads"));
    props.push_back(au::Row{
        au::Node{mk_text("padding 12", au::Modifier{}.padding(12.0F).background(pal::AURORA_PRIMARY_SOFT))},
        au::Node{mk_text("EdgeInsets L20 T4 R6 B12",
                         au::Modifier{}
                             .padding(au::EdgeInsets{.left = 20.0F, .top = 4.0F, .right = 6.0F, .bottom = 12.0F})
                             .background(pal::AURORA_BG))}});
    props.push_back(au::Row{
        au::Node{mk_text("bg radius 0", au::Modifier{}.padding(8.0F).background(pal::AURORA_ACCENT))},
        au::Node{mk_text("bg radius 14", au::Modifier{}.padding(8.0F).background(pal::AURORA_ACCENT, 14.0F))},
        au::Node{mk_text("border(width,color)", au::Modifier{}.padding(8.0F).border(2.0F, pal::AURORA_PRIMARY))},
        au::Node{mk_text("border(BorderSpec)", au::Modifier{}.padding(8.0F).border(au::BorderSpec{
                                                   .width = 2.0F, .radius = 8.0F, .color = pal::AURORA_ACCENT}))}});
    auto overflow_child = mk_text("this overflowing label exceeds its 110x34 box",
                                  au::Modifier{}.size(160.0F, 24.0F).background(pal::AURORA_PRIMARY_SOFT));
    props.push_back(demo_prop_label("clip / clip_rounded: overflowing child inside 110x34 box"));
    auto clip_plain = mk_text("clip() plain: long overflowing text is cut at box edge",
                              au::Modifier{}.size(110.0F, 34.0F).background(pal::AURORA_BG).clip());
    auto clip_round = mk_text("clip_rounded(12) cut at rounded edge",
                              au::Modifier{}.size(110.0F, 34.0F).background(pal::AURORA_BG).clip_rounded(12.0F));
    (void)overflow_child;
    props.push_back(au::Row{au::Node{clip_plain}, au::Node{clip_round}});
    props.push_back(demo_prop_label("size / width / height; offset; align inside fixed frame"));
    props.push_back(au::Row{
        au::Node{mk_text("size(120,36)", au::Modifier{}.size(120.0F, 36.0F).background(pal::AURORA_PRIMARY_SOFT))},
        au::Node{mk_text("width(90)", au::Modifier{}.width(90.0F).background(pal::AURORA_PRIMARY_SOFT))},
        au::Node{mk_text("height(48)", au::Modifier{}.height(48.0F).background(pal::AURORA_PRIMARY_SOFT))},
        au::Node{mk_text("offset(12,4)", au::Modifier{}.offset(12.0F, 4.0F).background(pal::AURORA_BG))}});
    auto frame = std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{mk_text(
        "aligned Center size(120,40)",
        au::Modifier{}.align(au::Alignment::Center).size(120.0F, 40.0F).background(pal::AURORA_PRIMARY_SOFT))}});
    frame->width(au::Length::fixed(300.0F));
    frame->height(au::Length::fixed(64.0F));
    props.push_back(au::Node{frame});
    props.push_back(demo_prop_label("fill_max_width / fill_max_height / fill_max_size inside 240-wide container"));
    auto fill_parent = std::make_shared<au::Column>(std::initializer_list<au::Node>{
        au::Node{mk_text("fill_max_width", au::Modifier{}.fill_max_width().background(pal::AURORA_PRIMARY_SOFT))}});
    fill_parent->width(au::Length::fixed(240.0F));
    props.push_back(au::Node{fill_parent});
    auto fill_h = std::make_shared<au::Column>(std::initializer_list<au::Node>{
        au::Node{mk_text("fill_max_height", au::Modifier{}.fill_max_height().background(pal::AURORA_BG))}});
    fill_h->width(au::Length::fixed(240.0F));
    fill_h->height(au::Length::fixed(50.0F));
    props.push_back(au::Node{fill_h});
    auto fill_s = std::make_shared<au::Column>(std::initializer_list<au::Node>{
        au::Node{mk_text("fill_max_size", au::Modifier{}.fill_max_size().background(pal::AURORA_PRIMARY_SOFT))}});
    fill_s->width(au::Length::fixed(240.0F));
    fill_s->height(au::Length::fixed(50.0F));
    props.push_back(au::Node{fill_s});
    props.push_back(demo_prop_label("expand(1)/expand(2) + then(Padding node); flex_weight() is a read-only getter"));
    auto exp_row = std::make_shared<au::Row>(std::initializer_list<au::Node>{
        au::Node{mk_text("e1", au::Modifier{}.expand(1.0F).background(pal::AURORA_PRIMARY_SOFT))},
        au::Node{mk_text("e2", au::Modifier{}.expand(2.0F).background(pal::AURORA_ACCENT))}});
    exp_row->width(au::Length::fixed(320.0F));
    props.push_back(au::Node{exp_row});
    props.push_back(au::Text{"flex_weight inspect: expand(2).flex_weight()=" +
                             std::to_string(au::Modifier{}.expand(2.0F).flex_weight())});
    au::Modifier then_m;
    then_m.then(au::Padding{10.0F});
    then_m = then_m.background(pal::AURORA_PRIMARY_SOFT);
    props.push_back(au::Node{mk_text("then(Padding{10}) appended node", then_m)});
    props.push_back(
        demo_prop_label("Widget base properties: width/height Length::fixed vs Modifier size (two layers)"));
    auto base_t = std::make_shared<au::Text>("base width/height Fixed 190x40");
    base_t->width(au::Length::fixed(190.0F)).height(au::Length::fixed(40.0F));
    base_t->set_modifier(au::Modifier{}.background(pal::AURORA_BG).padding(6.0F));
    auto mod_t = mk_text("Modifier size(190,40) + padding 6",
                         au::Modifier{}.size(190.0F, 40.0F).padding(6.0F).background(pal::AURORA_PRIMARY_SOFT));
    props.push_back(au::Row{au::Node{base_t}, au::Node{mod_t}});
    props.push_back(
        au::Text{"base width/height sets the outer widget Length intent; Modifier nodes wrap content one by one "
                 "(padding enlarges the outside of the 190x40 content box)."});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    auto box_a =
        mk_text("A: padding(16).background(c)", au::Modifier{}.padding(16.0F).background(pal::AURORA_PRIMARY_SOFT));
    auto box_b = mk_text("B: background(c).padding(16)", au::Modifier{}.background(pal::AURORA_ACCENT).padding(16.0F));
    auto stage_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "A padding->bg (bg fills including padding) | B bg->padding (bg wraps inner content only)"});
    auto swap_chain =
        std::make_shared<au::Button>(au::ButtonProps().set_label("swap chain order (padding/background)"));
    swap_chain->on_click = [box_a, box_b, stage_text]() -> void {
        static bool swapped = false;
        swapped = !swapped;
        if (!swapped) {
            box_a->set_modifier(au::Modifier{}.padding(16.0F).background(pal::AURORA_PRIMARY_SOFT));
            box_b->set_modifier(au::Modifier{}.background(pal::AURORA_ACCENT).padding(16.0F));
            stage_text->set(au::LocalizedString{
                "A padding->bg: background includes padding box | B bg->padding: background only inner content box"});
        } else {
            box_a->set_modifier(au::Modifier{}.background(pal::AURORA_PRIMARY_SOFT).padding(16.0F));
            box_b->set_modifier(au::Modifier{}.padding(16.0F).background(pal::AURORA_ACCENT));
            stage_text->set(
                au::LocalizedString{"SWAPPED A bg->padding: background only inner content box | B padding->bg: "
                                    "background includes padding box"});
        }
    };
    auto clip_head = mk_text("clip_rounded head then background then padding",
                             au::Modifier{}.clip_rounded(16.0F).background(pal::AURORA_BG).padding(12.0F));
    auto clip_tail = mk_text("background then padding then clip_rounded tail",
                             au::Modifier{}.background(pal::AURORA_PRIMARY_SOFT).padding(12.0F).clip_rounded(16.0F));
    auto align_size =
        mk_text("align->size",
                au::Modifier{}.align(au::Alignment::Center).size(120.0F, 40.0F).background(pal::AURORA_PRIMARY_SOFT));
    auto size_align = mk_text(
        "size->align", au::Modifier{}.size(120.0F, 40.0F).align(au::Alignment::Center).background(pal::AURORA_ACCENT));
    auto align_frame =
        std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{align_size}, au::Node{size_align}});
    align_frame->width(au::Length::fixed(300.0F));
    align_frame->height(au::Length::fixed(110.0F));
    auto align_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"align(Center).size(120,40) inside 300dp frame vs size(120,40).align(Center)"});
    auto swap_align = std::make_shared<au::Button>(au::ButtonProps().set_label("swap align/size order"));
    swap_align->on_click = [align_size, size_align, align_state]() -> void {
        static bool flipped = false;
        flipped = !flipped;
        if (!flipped) {
            align_size->set_modifier(
                au::Modifier{}.align(au::Alignment::Center).size(120.0F, 40.0F).background(pal::AURORA_PRIMARY_SOFT));
            size_align->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).align(au::Alignment::Center).background(pal::AURORA_ACCENT));
        } else {
            align_size->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).align(au::Alignment::Center).background(pal::AURORA_PRIMARY_SOFT));
            size_align->set_modifier(
                au::Modifier{}.align(au::Alignment::Center).size(120.0F, 40.0F).background(pal::AURORA_ACCENT));
        }
        align_state->set(au::LocalizedString{
            "swapped: who is inner/outer changed; observe left edge vs centered inside 300dp frame"});
    };
    auto base_child = std::make_shared<au::Text>("base Length width 90");
    base_child->width(au::Length::fixed(90.0F)).height(au::Length::fixed(34.0F));
    base_child->set_modifier(au::Modifier{}.background(pal::AURORA_BG).padding(4.0F));
    auto mod_child = mk_text("Modifier size 90x34", au::Modifier{}.size(90.0F, 34.0F).background(pal::AURORA_ACCENT));
    auto flex1 = mk_text("expand 1", au::Modifier{}.expand(1.0F).background(pal::AURORA_PRIMARY_SOFT));
    auto flex2 = mk_text("expand 2", au::Modifier{}.expand(2.0F).background(pal::AURORA_PRIMARY));
    auto flex_row = std::make_shared<au::Row>(
        std::initializer_list<au::Node>{au::Node{base_child}, au::Node{mod_child}, au::Node{flex1}, au::Node{flex2}});
    flex_row->width(au::Length::fixed(520.0F));
    flex_row->height(au::Length::fixed(48.0F));
    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - chain order: padding/background swap + clip_rounded position"),
        au::Row{au::Node{box_a}, au::Node{box_b}},
        au::Node{swap_chain},
        au::Text{au::TextProps().set_content(*stage_text)},
        au::Row{au::Node{clip_head}, au::Node{clip_tail}},
        demo_prop_label("3 Combinations 2 - align and size order swap inside 300dp x 110dp frame"),
        au::Node{align_frame},
        au::Node{swap_align},
        au::Text{au::TextProps().set_content(*align_state)},
        demo_prop_label(
            "3 Combinations 3 - Widget base width/height vs Modifier size vs expand(1)/expand(2) in one Row"),
        au::Node{flex_row},
        au::Text{"base child uses base Length::fixed(90) and padding modifier; mod child Modifier::size(90,34); "
                 "flex1/flex2 share remaining Row width in 1:2 ratio"},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Modifier layout · Aurora Demo", 900.0F, 800.0F, "modifier_layout");
}
