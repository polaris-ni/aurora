// Stack widget demo (three sections):
//   1 Default    - original top-left / Center overlay examples preserved.
//   2 Properties - alignment via constructor all 9 Alignment values; fit Loose / Expand / Passthrough.
//   3 Linkages   - alignment docking grid, fit x intrinsic child size, layered hit priority with Button.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto align_stage(au::Alignment align, const std::string &name) -> au::Node {
    auto child = demo_tile("-", pal::AURORA_PRIMARY, 28.0F, 16.0F);
    std::vector<au::Node> kids{std::move(child)};
    au::Stack st(std::move(kids), align);
    return demo_prop_specimen(name, demo_frame(au::Node{std::move(st)}, 78.0F, 54.0F));
}

auto fit_stage(au::StackFit fit, const std::string &name) -> au::Node {
    std::vector<au::Node> kids;
    kids.push_back(demo_tile("bg", au::Color{226, 232, 240}, 92.0F, 48.0F, au::Color{51, 65, 85}, 10.0F));
    kids.push_back(demo_tile("fg", pal::AURORA_ACCENT, 26.0F, 16.0F));
    au::Stack st(std::move(kids), au::Alignment::TopLeft);
    st.set_fit(fit);
    return demo_prop_specimen("fit = " + name, demo_frame(au::Node{std::move(st)}, 100.0F, 58.0F));
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Node bottom =
        au::Stack{au::Text{au::LocalizedString{"Bottom text"}}, au::Text{au::LocalizedString{"Top overlay text"}}};
    au::Node centered =
        au::Stack{std::vector<au::Node>{au::Text{au::LocalizedString{"Center overlay"}}}, au::Alignment::Center};
    au::Column default_col{GradientTitle{"Stack widget"},
                           gap(12.0F),
                           au::Text{au::LocalizedString{"Default top-left overlay"}},
                           std::move(bottom),
                           gap(12.0F),
                           au::Text{au::LocalizedString{"Alignment::Center overlay"}},
                           std::move(centered)};
    au::Node default_body{std::move(default_col)};

    std::vector<au::Node> props;
    props.push_back(demo_prop_label("alignment (ctor parameter): all 9 Alignment values in a 3x3 grid"));
    props.emplace_back(au::Row{align_stage(au::Alignment::TopLeft, "TopLeft"),
                               align_stage(au::Alignment::TopCenter, "TopCenter"),
                               align_stage(au::Alignment::TopRight, "TopRight")});
    props.emplace_back(au::Row{align_stage(au::Alignment::CenterLeft, "CenterLeft"),
                               align_stage(au::Alignment::Center, "Center"),
                               align_stage(au::Alignment::CenterRight, "CenterRight")});
    props.emplace_back(au::Row{align_stage(au::Alignment::BottomLeft, "BottomLeft"),
                               align_stage(au::Alignment::BottomCenter, "BottomCenter"),
                               align_stage(au::Alignment::BottomRight, "BottomRight")});
    props.push_back(
        demo_prop_label("fit: set_fit(StackFit) Loose / Expand / Passthrough with big background + small foreground"));
    props.emplace_back(au::Row{fit_stage(au::StackFit::Loose, "Loose"), fit_stage(au::StackFit::Expand, "Expand"),
                               fit_stage(au::StackFit::Passthrough, "Passthrough")});
    au::Node props_body = demo_group(std::move(props), 8.0F);

    auto taps = std::make_shared<au::State<int>>(0);
    auto tap_label = au::computed([taps]() -> au::LocalizedString {
        return au::LocalizedString{"top Button clicks = " + std::to_string(taps->get())};
    });
    auto top_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("top layer Button"));
    top_btn->on_click = [taps]() -> void { taps->set(taps->get() + 1); };
    std::vector<au::Node> layered;
    layered.push_back(
        demo_tile("bottom illustration block", pal::AURORA_PRIMARY, 260.0F, 96.0F, au::Color{255, 255, 255}, 13.0F));
    layered.push_back(
        demo_tile("semi-transparent scrim", au::Color{15, 23, 42, 96}, 260.0F, 96.0F, au::Color{255, 255, 255}, 12.0F));
    layered.emplace_back(top_btn);
    au::Stack layered_stack(std::move(layered), au::Alignment::Center);

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group(
        {demo_prop_label(
             "same 9 Alignment values as a live docking grid (foreground tile moves to each corner/edge/center)"),
         au::Row{align_stage(au::Alignment::TopLeft, "TopLeft"), align_stage(au::Alignment::TopCenter, "TopCenter"),
                 align_stage(au::Alignment::TopRight, "TopRight")},
         au::Row{align_stage(au::Alignment::CenterLeft, "CenterLeft"), align_stage(au::Alignment::Center, "Center"),
                 align_stage(au::Alignment::CenterRight, "CenterRight")},
         au::Row{align_stage(au::Alignment::BottomLeft, "BottomLeft"),
                 align_stage(au::Alignment::BottomCenter, "BottomCenter"),
                 align_stage(au::Alignment::BottomRight, "BottomRight")}},
        8.0F));
    linkages.push_back(
        demo_group({demo_prop_label("fit x child intrinsic size: Loose keeps child size, Expand forces fill, "
                                    "Passthrough passes parent constraints"),
                    au::Row{fit_stage(au::StackFit::Loose, "Loose"), fit_stage(au::StackFit::Expand, "Expand"),
                            fit_stage(au::StackFit::Passthrough, "Passthrough")}},
                   8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("layered stacking x hit priority: bottom block, translucent scrim, top centered Button"),
         demo_frame(au::Node{std::move(layered_stack)}, 300.0F, 110.0F),
         au::Text{au::TextProps().set_content(tap_label)}},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Stack · Aurora Demo", 520.0F, 440.0F, "stack");
}
