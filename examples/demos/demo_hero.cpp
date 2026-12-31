// Hero shared element transition demo.
//   1 Default    - home page Hero("logo") small Aurora box and detail page big green Aurora box preserved exactly
//                  (home positions/sizes/button text untouched; initial push home -> detail fade auto-plays).
//   2 Properties - Hero tag (ctor / set_tag / tag() readout), radius (set_radius / radius() readout) + geometry.
//   3 Linkages   - detail page gains an extra "Open Hero labs" button that pushes a lab route without touching
//                  original anchors; lab route offers paired tag+radius flight (same tag/radius differ sizes) and
//                  mismatched tag fallback; all driven by the same NavigatorHost + Animator frame tick.
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "aurora/animation/animator.h"
#include "aurora/app/application.h"
#include "aurora/navigation/hero.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/navigation/route.h"
#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    aurora::Animator anim;
    auto host = std::make_shared<aurora::NavigatorHost>(anim);

    aurora::RouteTransition fade;
    fade.animated = true;
    fade.kind = aurora::TransitionKind::Fade;
    fade.duration_seconds = 0.6;

    std::function<aurora::Node()> make_lab_page;
    auto make_detail = [host, &make_lab_page, &fade]() -> aurora::Node {
        aurora::Text lbl{"Aurora"};
        lbl.set_modifier(aurora::Modifier{}.background(pal::AURORA_OK).size(160.0F, 120.0F));
        aurora::Hero logo{"logo", aurora::Node{std::move(lbl)}};
        auto btn = aurora::Button{"Back"};
        btn.set_on_click([host]() -> void { (void)host->pop(); });
        auto labs_btn = std::make_shared<aurora::Button>("Open Hero labs");
        // Detail page extension: appended after the original Back button, original logo/back untouched.
        labs_btn->set_on_click([host, make_lab_page, fade]() -> void {
            (void)host->push(aurora::Route{make_lab_page(), "hero-labs", fade});
        });
        return aurora::Column({std::move(logo), gap(12.0F), std::move(btn), gap(8.0F), au::Node{labs_btn}});
    };

    auto make_home = [host, make_detail, fade]() -> aurora::Node {
        aurora::Text lbl{"Aurora"};
        lbl.set_modifier(aurora::Modifier{}.background(pal::AURORA_ACCENT).size(64.0F, 48.0F));
        aurora::Hero logo{"logo", aurora::Node{std::move(lbl)}};
        auto btn = aurora::Button{"Go to detail"};
        btn.set_on_click(
            [host, make_detail, fade]() -> void { host->push(aurora::Route{make_detail(), "detail", fade}); });
        return aurora::Column({std::move(logo), gap(12.0F), std::move(btn)});
    };

    auto make_lab_detail = [host, fade](bool paired) -> au::Node {
        aurora::Text big{"Target"};
        big.set_modifier(
            aurora::Modifier{}.background(paired ? pal::AURORA_OK : pal::AURORA_WARN).size(180.0F, 120.0F));
        auto target = std::make_shared<aurora::Hero>(paired ? "labs-logo" : "mismatched-tag", au::Node{std::move(big)});
        target->set_radius(paired ? 28.0F : 0.0F);
        auto back = std::make_shared<aurora::Button>("Back");
        back->set_on_click([host]() -> void { (void)host->pop(); });
        au::Column col{
            au::Text{au::LocalizedString{paired ? "Paired target: same tag labs-logo, radius=28, size 180x120"
                                                : "Mismatched target: tag mismatched-tag (no shared element flight)"}},
            gap(8.0F), au::Node{target}, gap(8.0F), au::Node{back}};
        (void)fade;
        return au::Node{std::move(col)};
    };

    make_lab_page = [host, fade, make_lab_detail]() -> au::Node {
        // 2 Properties specimens (tag / radius readout).
        auto radius_hero = std::make_shared<aurora::Hero>("radius-sample", au::Node{au::Text{"R"}});
        radius_hero->set_radius(20.0F);
        auto renamed = std::make_shared<aurora::Hero>("old-tag", au::Node{au::Text{"tag"}});
        renamed->set_tag("renamed-tag");
        au::Node props_stage =
            demo_group({demo_prop_label("Hero.tag: ctor Hero(tag, child) vs set_tag; readback via tag(): \"" +
                                        radius_hero->tag() + "\" and \"" + renamed->tag() + "\""),
                        demo_prop_label("Hero.radius: default=0 vs set_radius(20); readback radius()=" +
                                        std::to_string(radius_hero->radius()) +
                                        " (interpolated with geometry during shared flight)")},
                       4.0F);

        // 3 Linkages: source Hero paired with target route.
        aurora::Text small{"Labs"};
        small.set_modifier(aurora::Modifier{}.background(pal::AURORA_ACCENT).size(72.0F, 52.0F));
        auto source_hero = std::make_shared<aurora::Hero>("labs-logo", au::Node{std::move(small)});
        source_hero->set_radius(6.0F);
        auto paired_btn = std::make_shared<aurora::Button>("push paired (tag labs-logo, radius 6 -> 28)");
        paired_btn->set_on_click([host, make_lab_detail, fade]() -> void {
            (void)host->push(aurora::Route{make_lab_detail(true), "lab-paired", fade});
        });
        auto mismatch_btn = std::make_shared<au::Button>("push mismatched (different tag)");
        mismatch_btn->set_on_click([host, make_lab_detail, fade]() -> void {
            (void)host->push(aurora::Route{make_lab_detail(false), "lab-mismatch", fade});
        });
        auto back_btn = std::make_shared<au::Button>("Back");
        back_btn->set_on_click([host]() -> void { (void)host->pop(); });
        auto linkages_stage = demo_group(
            {demo_prop_label("Paired vs mismatched: source Hero tag=labs-logo radius=6 (72x52) pushes target 180x120 "
                             "radius=28 -> rect lerp + cross-fade; mismatched tag falls back to normal fade"),
             au::Row{au::Node{source_hero}, au::Node{paired_btn}, au::Node{mismatch_btn}, au::Node{back_btn}}},
            4.0F);
        au::Node props_body = demo_group({GradientTitle{"Hero labs"}, demo_prop_label("2 Properties"), props_stage,
                                          demo_prop_label("3 Linkages"), linkages_stage},
                                         6.0F);
        return props_body;
    };

    host->push(aurora::Route{make_home(), "home"});
    host->push(aurora::Route{make_detail(), "detail", fade});

    aurora::Scene scene{aurora::Node{host}};
    aurora::WindowOptions opts;
    opts.size = aurora::Size{.width = 420.0F, .height = 320.0F};
    opts.title = "Hero shared element transition";
    auto win_res = create_native_window(opts);
    aurora::Application app{std::move(scene), win_res ? std::move(win_res.value()) : nullptr, opts};
    app.set_on_frame([&anim]() -> void { anim.tick(1.0 / 60.0); });
    app.run();
    return 0;
}
