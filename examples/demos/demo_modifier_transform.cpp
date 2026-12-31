// Transform modifiers demo (non-control, three sections):
//   1 Default    - 80x80 colour block rotated 30 degrees.
//   2 Options    - rotate 0/30/45/90; scale(s) uniform & scale(sx,sy); transform(Matrix2D) translate/scale/rotate/skew.
//   3 Combinations - rotate(45).scale(1.5,.8) vs swapped order; scale(1.6) beyond reference layout box + click/touch
//   hit readout;
//                  clip_rounded(20).rotate(20) vs rotate(20).clip_rounded(20) order swap.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/transform.h"
#include "aurora/event/event.h"
#include "aurora/modifier/modifier.h"
#include "demo_common.h"

namespace {

auto block(const std::string &label, const au::Modifier &m) -> std::shared_ptr<au::Text> {
    auto t = std::make_shared<au::Text>(label);
    t->set_modifier(m);
    return t;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def = block("30deg", au::Modifier{}.size(80.0F, 80.0F).background(pal::AURORA_PRIMARY).rotate(30.0F));
    au::Node default_body = au::Column{
        GradientTitle{"Modifier transform"},
        au::Text{"1 Default - 80x80 colour block rotated 30 degrees clockwise around its centre"},
        au::Node{def},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - rotate(degrees): 0 / 30 / 45 / 90"));
    props.emplace_back(au::Row{
        au::Node{block("0", au::Modifier{}.size(70.0F, 70.0F).background(pal::AURORA_PRIMARY).rotate(0.0F))},
        au::Node{block("30", au::Modifier{}.size(70.0F, 70.0F).background(pal::AURORA_PRIMARY_SOFT).rotate(30.0F))},
        au::Node{block("45", au::Modifier{}.size(70.0F, 70.0F).background(pal::AURORA_ACCENT).rotate(45.0F))},
        au::Node{block("90", au::Modifier{}.size(70.0F, 70.0F).background(pal::AURORA_DANGER).rotate(90.0F))},
    });
    props.push_back(demo_prop_label("scale(s) uniform vs scale(sx,sy) non-uniform"));
    props.emplace_back(au::Row{
        au::Node{
            block("scale(1.35)", au::Modifier{}.size(70.0F, 46.0F).background(pal::AURORA_PRIMARY_SOFT).scale(1.35F))},
        au::Node{block("scale(1.5,0.7)",
                       au::Modifier{}.size(90.0F, 50.0F).background(pal::AURORA_ACCENT).scale(1.5F, 0.7F))},
    });
    props.push_back(
        demo_prop_label("transform(Matrix2D): origin-based row convention x'=m11*x+m12*y+tx, y'=m21*x+m22*y+ty"));
    auto skew = au::Matrix2D{.m11 = 1.0F, .m12 = 0.35F, .m21 = 0.0F, .m22 = 1.0F};
    props.emplace_back(au::Row{
        au::Node{block("from_translate(18,6)", au::Modifier{}
                                                   .size(140.0F, 44.0F)
                                                   .background(pal::AURORA_BG)
                                                   .border(1.0F, pal::AURORA_BORDER)
                                                   .transform(au::Matrix2D::from_translate(18.0F, 6.0F)))},
        au::Node{block("from_scale(1.15,0.85)", au::Modifier{}
                                                    .size(130.0F, 44.0F)
                                                    .background(pal::AURORA_PRIMARY_SOFT)
                                                    .transform(au::Matrix2D::from_scale(1.15F, 0.85F)))},
        au::Node{block("from_rotate(20)", au::Modifier{}
                                              .size(120.0F, 44.0F)
                                              .background(pal::AURORA_ACCENT)
                                              .transform(au::Matrix2D::from_rotate(20.0F)))},
        au::Node{
            block("skew m12=0.35", au::Modifier{}.size(120.0F, 44.0F).background(pal::AURORA_DANGER).transform(skew))},
    });
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations
    auto order_a =
        block("A rotate(45)->scale(1.5,.8)",
              au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_PRIMARY).rotate(45.0F).scale(1.5F, 0.8F));
    auto order_b =
        block("B scale(1.5,.8)->rotate(45)",
              au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_ACCENT).scale(1.5F, 0.8F).rotate(45.0F));
    auto order_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "A: rotate then scale vs B: scale then rotate - 2D matrix multiplication is not commutative"});
    auto swap_order = std::make_shared<au::Button>(au::ButtonProps().set_label("swap transform order"));
    swap_order->on_click = [order_a, order_b, order_label]() -> void {
        static bool swapped = false;
        swapped = !swapped;
        if (!swapped) {
            order_a->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_PRIMARY).rotate(45.0F).scale(1.5F, 0.8F));
            order_b->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_ACCENT).scale(1.5F, 0.8F).rotate(45.0F));
            order_label->set(au::LocalizedString{"restored: A rotate->scale, B scale->rotate"});
        } else {
            order_a->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_PRIMARY).scale(1.5F, 0.8F).rotate(45.0F));
            order_b->set_modifier(
                au::Modifier{}.size(120.0F, 40.0F).background(pal::AURORA_ACCENT).rotate(45.0F).scale(1.5F, 0.8F));
            order_label->set(au::LocalizedString{"SWAPPED: A scale->rotate, B rotate->scale"});
        }
    };

    auto hit_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"click/touch the scaled block (including overhang beyond 70x40 layout box): hits=0"});
    auto hit_count = std::make_shared<int>(0);
    auto hit_block = block("scale 1.6", au::Modifier{}.size(66.0F, 40.0F).background(pal::AURORA_PRIMARY).scale(1.6F));
    au::Modifier hit_mod = hit_block->modifier();
    hit_mod = hit_mod.clickable([hit_count, hit_label]() -> void {
        *hit_count += 1;
        hit_label->set(au::LocalizedString{"clickable hit #" + std::to_string(*hit_count) +
                                           " received (layout box 66x40, drawn 1.6x larger)"});
    });
    hit_mod = hit_mod.touch([hit_count, hit_label](const au::TouchEvent &e) -> void {
        if (!e.points.empty()) {
            const auto &pt = e.points.front().position;
            hit_label->set(au::LocalizedString{"touch at x=" + std::to_string(static_cast<int>(pt.x)) +
                                               " y=" + std::to_string(static_cast<int>(pt.y)) +
                                               " | clickable hits=" + std::to_string(*hit_count)});
        }
    });
    hit_block->set_modifier(hit_mod);
    auto ref_box = block("ref 66x40", au::Modifier{}.size(66.0F, 40.0F).border(1.0F, pal::AURORA_MUTED));
    au::Stack hit_stage{au::Node{ref_box}, au::Node{hit_block}};
    auto hit_frame = std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{std::move(hit_stage)}});
    hit_frame->width(au::Length::fixed(170.0F));
    hit_frame->height(au::Length::fixed(100.0F));

    auto clip_a =
        block("clip_rounded(20)->rotate(20)",
              au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_PRIMARY).clip_rounded(20.0F).rotate(20.0F));
    auto clip_b =
        block("rotate(20)->clip_rounded(20)",
              au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_ACCENT).rotate(20.0F).clip_rounded(20.0F));
    auto swap_clip = std::make_shared<au::Button>(au::ButtonProps().set_label("swap clip / rotate order"));
    swap_clip->on_click = [clip_a, clip_b]() -> void {
        static bool swapped = false;
        swapped = !swapped;
        if (!swapped) {
            clip_a->set_modifier(
                au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_PRIMARY).clip_rounded(20.0F).rotate(20.0F));
            clip_b->set_modifier(
                au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_ACCENT).rotate(20.0F).clip_rounded(20.0F));
        } else {
            clip_a->set_modifier(
                au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_PRIMARY).rotate(20.0F).clip_rounded(20.0F));
            clip_b->set_modifier(
                au::Modifier{}.size(150.0F, 56.0F).background(pal::AURORA_ACCENT).clip_rounded(20.0F).rotate(20.0F));
        }
    };

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - rotate/scale non-commutative order"),
        au::Row{au::Node{order_a}, au::Node{order_b}},
        au::Node{swap_order},
        au::Text{au::TextProps().set_content(*order_label)},
        demo_prop_label("3 Combinations 2 - scale(1.6) overhangs the 66x40 dashed reference layout box (Stack overlay) "
                        "+ hit readout"),
        au::Node{hit_frame},
        au::Text{au::TextProps().set_content(*hit_label)},
        demo_prop_label("3 Combinations 3 - clip_rounded/rotate order: clip-before-rotate rounded window rotates; "
                        "rotate-before-clip gets diagonal cut"),
        au::Row{au::Node{clip_a}, au::Node{clip_b}},
        au::Node{swap_clip},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Modifier transform · Aurora Demo", 920.0F, 820.0F, "modifier_transform");
}
