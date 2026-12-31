// Gradients, border details and shadows demo (non-control, three sections):
//   1 Default    - gradient card (linear primary->accent 0deg) with soft outer shadow.
//   2 Options    - gradient_linear 2-colour & multi-stop overloads; gradient_radial; BorderSpec all fields (solid vs
//   gradient);
//                  ShadowSpec all fields (outer default vs non-default hard/dispersed/inner); inner shadow note.
//   3 Combinations - 5 sliders drive offset_x/offset_y/blur/spread/corner_radius on one card; outer vs inner material
//   swap;
//                  gradient angle (0/45/90/135/180) x border gradient direction linked/reversed.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/modifier/modifier.h"
#include "aurora/render/effects.h"
#include "demo_common.h"

namespace {

auto card_node(const std::string &label, const au::Modifier &m) -> std::shared_ptr<au::Text> {
    auto t = std::make_shared<au::Text>(label);
    t->set_modifier(m);
    return t;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto default_card =
        card_node("Gradient + soft shadow",
                  au::Modifier{}
                      .size(180.0F, 96.0F)
                      .padding(10.0F)
                      .gradient_linear(pal::AURORA_PRIMARY, pal::AURORA_ACCENT, 0.0F)
                      .shadow(au::ShadowSpec{
                          .offset_x = 0.0F, .offset_y = 2.0F, .blur = 4.0F, .spread = 0.0F, .corner_radius = 10.0F}));
    au::Node default_body = au::Column{
        GradientTitle{"Gradients & shadows"},
        au::Text{"1 Default - linear gradient card + soft outer shadow (offset_y=2 blur=4 corner_radius=10)"},
        au::Node{default_card},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "gradient_linear: 2-colour overload (from,to,angle) and multi-stop overload (colors,stops,angle)"));
    props.emplace_back(au::Row{
        au::Node{card_node(
            "linear 2c 0deg",
            au::Modifier{}.size(130.0F, 50.0F).gradient_linear(pal::AURORA_PRIMARY, pal::AURORA_ACCENT, 0.0F))},
        au::Node{card_node(
            "linear 2c 90deg",
            au::Modifier{}.size(130.0F, 50.0F).gradient_linear(pal::AURORA_PRIMARY, pal::AURORA_ACCENT, 90.0F))},
        au::Node{card_node(
            "stops even 0,.5,1",
            au::Modifier{}
                .size(150.0F, 50.0F)
                .gradient_linear(std::vector<au::Color>{pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_DANGER},
                                 std::vector<float>{0.0F, 0.5F, 1.0F}, 0.0F))},
        au::Node{card_node(
            "stops dense 0,.15,.8",
            au::Modifier{}
                .size(150.0F, 50.0F)
                .gradient_linear(std::vector<au::Color>{pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_DANGER},
                                 std::vector<float>{0.0F, 0.15F, 0.8F}, 0.0F))},
    });
    props.push_back(demo_prop_label("gradient_radial(center_color, edge_color)"));
    props.emplace_back(au::Row{
        au::Node{card_node(
            "radial center light",
            au::Modifier{}.size(150.0F, 56.0F).gradient_radial(au::Color(255, 255, 255), pal::AURORA_PRIMARY))},
        au::Node{
            card_node("radial center accent",
                      au::Modifier{}.size(150.0F, 56.0F).gradient_radial(pal::AURORA_ACCENT, au::Color(20, 30, 60)))},
    });
    props.push_back(demo_prop_label(
        "border(BorderSpec): width, radius, color vs colors/stops/angle_deg (gradient wins when colors non-empty)"));
    props.emplace_back(au::Row{
        au::Node{card_node("solid border w2 r8",
                           au::Modifier{}
                               .size(140.0F, 48.0F)
                               .padding(8.0F)
                               .background(pal::AURORA_BG)
                               .border(au::BorderSpec{.width = 2.0F, .radius = 8.0F, .color = pal::AURORA_PRIMARY}))},
        au::Node{card_node("gradient border w3 r10 0deg",
                           au::Modifier{}
                               .size(170.0F, 48.0F)
                               .padding(8.0F)
                               .background(pal::AURORA_BG)
                               .border(au::BorderSpec{.width = 3.0F,
                                                      .radius = 10.0F,
                                                      .color = pal::AURORA_TEXT,
                                                      .colors = {pal::AURORA_PRIMARY, pal::AURORA_ACCENT},
                                                      .stops = {0.0F, 1.0F},
                                                      .angle_deg = 0.0F}))},
        au::Node{card_node(
            "gradient border 3c 90deg",
            au::Modifier{}
                .size(170.0F, 48.0F)
                .padding(8.0F)
                .background(pal::AURORA_BG)
                .border(au::BorderSpec{.width = 4.0F,
                                       .radius = 10.0F,
                                       .color = pal::AURORA_TEXT,
                                       .colors = {pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_DANGER},
                                       .stops = {0.0F, 0.5F, 1.0F},
                                       .angle_deg = 90.0F}))},
    });
    props.push_back(demo_prop_label(
        "ShadowSpec fields: offset_x/offset_y/blur/spread/corner_radius/color + shadow vs inner_shadow"));
    props.emplace_back(au::Row{
        au::Node{card_node("default spec", au::Modifier{}
                                               .size(130.0F, 60.0F)
                                               .background(pal::AURORA_PRIMARY_SOFT)
                                               .shadow(au::ShadowSpec{.corner_radius = 8.0F}))},
        au::Node{card_node("offset 10,12 blur 0", au::Modifier{}
                                                      .size(150.0F, 60.0F)
                                                      .background(pal::AURORA_PRIMARY_SOFT)
                                                      .shadow(au::ShadowSpec{.offset_x = 10.0F,
                                                                             .offset_y = 12.0F,
                                                                             .blur = 0.0F,
                                                                             .spread = 0.0F,
                                                                             .corner_radius = 6.0F,
                                                                             .color = au::Color(0, 0, 0, 110)}))},
        au::Node{card_node("blur 24 spread 6 colored",
                           au::Modifier{}
                               .size(160.0F, 60.0F)
                               .background(pal::AURORA_BG)
                               .shadow(au::ShadowSpec{.offset_x = 0.0F,
                                                      .offset_y = 8.0F,
                                                      .blur = 24.0F,
                                                      .spread = 6.0F,
                                                      .corner_radius = 12.0F,
                                                      .color = au::Color(37, 99, 235, 96)}))},
        au::Node{card_node("inner_shadow r12", au::Modifier{}
                                                   .size(140.0F, 60.0F)
                                                   .background(pal::AURORA_PRIMARY_SOFT)
                                                   .inner_shadow(au::ShadowSpec{.offset_x = 4.0F,
                                                                                .offset_y = 5.0F,
                                                                                .blur = 10.0F,
                                                                                .spread = 0.0F,
                                                                                .corner_radius = 12.0F,
                                                                                .color = au::Color(0, 0, 0, 120)}))},
    });
    props.emplace_back(
        au::Text{"ShadowSpec.inner: shadow() forces inner=false, inner_shadow() forces inner=true; default color "
                 "{0,0,0,64}; default blur=4 offset_y=2 spread=0."});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations
    auto sx = std::make_shared<au::State<double>>(20.0);
    auto sy = std::make_shared<au::State<double>>(20.0);
    auto sblur = std::make_shared<au::State<double>>(20.0);
    auto sspread = std::make_shared<au::State<double>>(50.0);
    auto sradius = std::make_shared<au::State<double>>(34.0);
    auto shadow_card = std::make_shared<au::Text>("Live shadow card");
    auto shadow_summary = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto apply_shadow = [sx, sy, sblur, sspread, sradius, shadow_card, shadow_summary]() -> void {
        const float ox = -10.0F + (static_cast<float>(sx->get()) * 0.4F);
        const float oy = -10.0F + (static_cast<float>(sy->get()) * 0.4F);
        const float bl = static_cast<float>(sblur->get()) * 0.4F;
        const float sp = -10.0F + (static_cast<float>(sspread->get()) * 0.3F);
        const float cr = static_cast<float>(sradius->get()) * 0.3F;
        const au::ShadowSpec spec{.offset_x = ox,
                                  .offset_y = oy,
                                  .blur = bl,
                                  .spread = sp,
                                  .corner_radius = cr,
                                  .color = au::Color(0, 0, 0, 96)};
        shadow_card->set_modifier(
            au::Modifier{}.size(180.0F, 92.0F).padding(10.0F).background(pal::AURORA_PRIMARY_SOFT).shadow(spec));
        shadow_summary->set(au::LocalizedString{
            "offset_x=" + std::to_string(static_cast<int>(ox)) + " offset_y=" + std::to_string(static_cast<int>(oy)) +
            " blur=" + std::to_string(static_cast<int>(bl)) + " spread=" + std::to_string(static_cast<int>(sp)) +
            " corner_radius=" + std::to_string(static_cast<int>(cr))});
    };
    auto mk_slider = [](const std::shared_ptr<au::State<double>> &st, const std::function<void()> &apply) -> au::Node {
        auto sl = std::make_shared<au::Slider>(*st, [apply](double) -> void { apply(); });
        sl->set_modifier(au::Modifier{}.width(190.0F));
        return au::Node{sl};
    };
    auto presets = std::make_shared<au::Button>(au::ButtonProps().set_label("preset: hard / glow / tight"));
    presets->on_click = [sx, sy, sblur, sspread, sradius, apply_shadow]() -> void {
        static int mode = 0;
        mode = (mode + 1) % 3;
        if (mode == 0) {
            sx->set(20.0);
            sy->set(20.0);
            sblur->set(20.0);
            sspread->set(50.0);
            sradius->set(34.0);
        } else if (mode == 1) {
            sx->set(35.0);
            sy->set(30.0);
            sblur->set(0.0);
            sspread->set(50.0);
            sradius->set(10.0);
        } else if (mode == 2) {
            sx->set(20.0);
            sy->set(30.0);
            sblur->set(55.0);
            sspread->set(85.0);
            sradius->set(30.0);
        } else {
            sx->set(20.0);
            sy->set(25.0);
            sblur->set(12.0);
            sspread->set(42.0);
            sradius->set(40.0);
        }
        apply_shadow();
    };

    auto outer_mat = std::make_shared<au::Text>("outer shadow");
    auto inner_mat = std::make_shared<au::Text>("inner shadow");
    auto apply_material = [outer_mat, inner_mat]() -> void {
        outer_mat->set_modifier(au::Modifier{}
                                    .size(150.0F, 76.0F)
                                    .padding(10.0F)
                                    .gradient_linear(pal::AURORA_PRIMARY, pal::AURORA_PRIMARY_SOFT, 0.0F)
                                    .shadow(au::ShadowSpec{.offset_x = 0.0F,
                                                           .offset_y = 8.0F,
                                                           .blur = 16.0F,
                                                           .corner_radius = 14.0F,
                                                           .color = au::Color(0, 0, 0, 90)}));
        inner_mat->set_modifier(au::Modifier{}
                                    .size(150.0F, 76.0F)
                                    .padding(10.0F)
                                    .gradient_linear(pal::AURORA_PRIMARY_SOFT, pal::AURORA_BG, 0.0F)
                                    .inner_shadow(au::ShadowSpec{.offset_x = 3.0F,
                                                                 .offset_y = 4.0F,
                                                                 .blur = 10.0F,
                                                                 .corner_radius = 14.0F,
                                                                 .color = au::Color(0, 0, 0, 110)}));
    };
    auto swap_mat = std::make_shared<au::Button>(au::ButtonProps().set_label("regenerate material shadows"));
    swap_mat->on_click = [apply_material]() -> void { apply_material(); };

    auto angle_idx = std::make_shared<au::State<int>>(0);
    auto border_rev = std::make_shared<au::State<bool>>(false);
    auto angle_card = std::make_shared<au::Text>("angle-linked gradient");
    auto angle_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto apply_angle = [angle_idx, border_rev, angle_card, angle_label]() -> void {
        const float angles[] = {0.0F, 45.0F, 90.0F, 135.0F, 180.0F};
        const float ang = angles[angle_idx->get() % 5];
        const float bang = border_rev->get() ? ang + 180.0F : ang;
        au::BorderSpec bs;
        bs.width = 3.0F;
        bs.radius = 12.0F;
        bs.color = pal::AURORA_TEXT;
        bs.colors = {pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_DANGER};
        bs.stops = {0.0F, 0.5F, 1.0F};
        bs.angle_deg = bang;
        angle_card->set_modifier(
            au::Modifier{}
                .size(230.0F, 96.0F)
                .padding(12.0F)
                .gradient_linear(std::vector<au::Color>{pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_DANGER},
                                 std::vector<float>{0.0F, 0.5F, 1.0F}, ang)
                .border(bs));
        angle_label->set(au::LocalizedString{"gradient angle=" + std::to_string(static_cast<int>(ang)) +
                                             "deg | border angle=" + std::to_string(static_cast<int>(bang)) +
                                             (border_rev->get() ? "deg (reversed)" : "deg (aligned)")});
    };
    auto cycle_angle =
        std::make_shared<au::Button>(au::ButtonProps().set_label("cycle gradient angle (0/45/90/135/180)"));
    cycle_angle->on_click = [angle_idx, apply_angle]() -> void {
        angle_idx->set((angle_idx->get() + 1) % 5);
        apply_angle();
    };
    auto toggle_rev =
        std::make_shared<au::Button>(au::ButtonProps().set_label("toggle border reverse (aligned/reversed)"));
    toggle_rev->on_click = [border_rev, apply_angle]() -> void {
        border_rev->set(!border_rev->get());
        apply_angle();
    };

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - five sliders drive ShadowSpec on one card"),
        au::Row{mk_slider(sx, apply_shadow), au::Node{shadow_card}},
        au::Row{mk_slider(sy, apply_shadow), mk_slider(sblur, apply_shadow), mk_slider(sspread, apply_shadow),
                mk_slider(sradius, apply_shadow)},
        au::Node{presets},
        au::Text{au::TextProps().set_content(*shadow_summary)},
        demo_prop_label("3 Combinations 2 - outer vs inner shadow material side-by-side"),
        au::Row{au::Node{outer_mat}, au::Node{inner_mat}, au::Node{swap_mat}},
        demo_prop_label("3 Combinations 3 - gradient angle x gradient border direction"),
        au::Node{angle_card},
        au::Row{au::Node{cycle_angle}, au::Node{toggle_rev}},
        au::Text{au::TextProps().set_content(*angle_label)},
    };
    apply_shadow();
    apply_material();
    apply_angle();
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Gradients & shadows · Aurora Demo", 920.0F, 800.0F, "gradients_shadows");
}
