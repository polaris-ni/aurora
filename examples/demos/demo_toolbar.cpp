// ToolBar / StatusBar demo (three sections):
//   1 Default    - original ToolBar (Run/Stop) + StatusBar (Ready/UTF-8/Ln 1, Col 1 right-aligned）classic layout
//   preserved. 2 Properties - ToolBar all 6 keys: bar_height 32/58, gap 0/18, padding default {12,0,12,0} vs
//   {24,8,24,8},
//                  background_color inherited vs explicit, divider_thickness 0 vs 2 with divider_color fallback vs
//                  explicit.
//   3 Linkages   - tool buttons switch selected tool via ButtonVariant Filled/Text + toolbar background;
//                  divider thickness 0/2/3 + color preset only visible when thickness > 0; compact/roomy density
//                  toggles bar_height/gap/padding with mixed-size children centered.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto tool_button(const std::string &label, au::ButtonVariant variant = au::ButtonVariant::Tonal)
    -> std::shared_ptr<au::Button> {
    return std::make_shared<au::Button>(au::ButtonProps().set_label(label).set_variant(variant));
}

auto sample_toolbar(float height, float gap, au::EdgeInsets pad, bool explicit_bg, float divider,
                    bool explicit_divider_color) -> std::shared_ptr<au::ToolBar> {
    std::vector<au::Node> kids;
    kids.push_back(au::Node{tool_button("Open")});
    kids.push_back(au::Node{tool_button("Save")});
    kids.push_back(au::Node{tool_button("Run")});
    auto bar = std::make_shared<au::ToolBar>(std::move(kids));
    bar->set_bar_height(height);
    bar->set_gap(gap);
    bar->set_padding(pad);
    if (explicit_bg) {
        bar->set_background_color(pal::AURORA_PRIMARY_SOFT);
    }
    bar->set_divider_thickness(divider);
    if (explicit_divider_color) {
        bar->set_divider_color(pal::AURORA_ACCENT);
    }
    bar->set_modifier(au::Modifier{}.width(440.0F));
    return bar;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original toolbar + statusbar layout preserved.
    au::Button run_btn{au::ButtonProps().set_label("Run")};
    run_btn.on_click = []() -> void { AURORA_LOG_INFO("demo", "Run"); };
    au::Button stop_btn{au::ButtonProps().set_label("Stop")};
    std::vector<au::Node> tool_kids;
    tool_kids.emplace_back(std::move(run_btn));
    tool_kids.emplace_back(std::move(stop_btn));
    au::ToolBar toolbar{std::move(tool_kids)};
    std::vector<au::Node> status_kids;
    status_kids.emplace_back(au::Text{"Ready"});
    status_kids.emplace_back(au::Text{"UTF-8"});
    status_kids.emplace_back(au::Text{"Ln 1, Col 1"});
    au::StatusBar statusbar{std::move(status_kids)};
    au::Node default_body = au::Column{
        std::move(toolbar),
        gap(8),
        GradientTitle{"ToolBar / StatusBar"},
        au::Text{"Top toolbar + bottom status bar"},
        gap(8),
        std::move(statusbar),
    };

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("bar_height: set_bar_height 32 (compact) vs 58 (roomy) dp; default 48"));
    props.push_back(demo_prop_specimen(
        "bar_height=32",
        au::Node{sample_toolbar(32.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 0.0F, false)}));
    props.push_back(demo_prop_specimen(
        "bar_height=58",
        au::Node{sample_toolbar(58.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 0.0F, false)}));
    props.push_back(demo_prop_label("gap: 0 vs 18 dp between child actions"));
    props.push_back(demo_prop_specimen(
        "gap=0",
        au::Node{sample_toolbar(44.0F, 0.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 0.0F, false)}));
    props.push_back(demo_prop_specimen(
        "gap=18", au::Node{sample_toolbar(44.0F, 18.0F,
                                          au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                          false, 0.0F, false)}));
    props.push_back(
        demo_prop_label("padding: default EdgeInsets{left:12, top:0, right:12, bottom:0} vs EdgeInsets{24,8,24,8} "
                        "(top/bottom inset shrinks available height)"));
    props.push_back(demo_prop_specimen(
        "padding default {12,0,12,0}",
        au::Node{sample_toolbar(52.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 0.0F, false)}));
    props.push_back(demo_prop_specimen(
        "padding {24,8,24,8}",
        au::Node{sample_toolbar(52.0F, 8.0F, au::EdgeInsets{.left = 24.0F, .top = 8.0F, .right = 24.0F, .bottom = 8.0F},
                                false, 0.0F, false)}));
    props.push_back(
        demo_prop_label("background_color: inherited theme.surface vs explicit primary_soft; divider_thickness 0 "
                        "(none) vs 2 with divider_color inherited theme.outline_variant vs explicit accent"));
    props.push_back(demo_prop_specimen(
        "inherited background, no divider",
        au::Node{sample_toolbar(44.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 0.0F, false)}));
    props.push_back(demo_prop_specimen(
        "explicit background primary_soft, divider_thickness=2 inherited color",
        au::Node{sample_toolbar(44.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                true, 2.0F, false)}));
    props.push_back(demo_prop_specimen(
        "divider_thickness=2 explicit accent divider_color",
        au::Node{sample_toolbar(44.0F, 8.0F, au::EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F},
                                false, 2.0F, true)}));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: tool mode switching.
    auto mode_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"current tool: select"});
    auto sel_btn = tool_button("Select", au::ButtonVariant::Filled);
    auto pan_btn = tool_button("Pan", au::ButtonVariant::Text);
    auto zoom_btn = tool_button("Zoom", au::ButtonVariant::Text);
    std::vector<au::Node> link_kids{
        au::Node{sel_btn}, au::Node{pan_btn}, au::Node{zoom_btn},
        au::Node{std::make_shared<au::Divider>(au::DividerProps().set_orientation(au::Orientation::Vertical))},
        au::Node{tool_button("More", au::ButtonVariant::Tonal)}};
    auto link_bar = std::make_shared<au::ToolBar>(std::move(link_kids));
    link_bar->set_divider_thickness(2.0F);
    link_bar->set_modifier(au::Modifier{}.width(460.0F));
    auto select_tool = [sel_btn, pan_btn, zoom_btn, link_bar, mode_status](
                           const std::string &name, au::ButtonVariant selected_variant_pan) -> void {
        const bool is_sel = name == "select";
        const bool is_pan = name == "pan";
        sel_btn->set_variant(is_sel ? au::ButtonVariant::Filled : au::ButtonVariant::Text);
        pan_btn->set_variant(is_pan ? au::ButtonVariant::Filled : selected_variant_pan);
        zoom_btn->set_variant(name == "zoom" ? au::ButtonVariant::Filled : au::ButtonVariant::Text);
        link_bar->set_background_color(name == "pan" ? pal::AURORA_PRIMARY_SOFT
                                                     : (name == "zoom" ? pal::AURORA_SURFACE : pal::AURORA_SURFACE));
        mode_status->set(
            au::LocalizedString{"current tool: " + name + " (selected button variant=Filled, others Text)"});
    };
    sel_btn->set_on_click([select_tool]() -> void { select_tool("select", au::ButtonVariant::Text); });
    pan_btn->set_on_click([select_tool]() -> void { select_tool("pan", au::ButtonVariant::Text); });
    zoom_btn->set_on_click([select_tool]() -> void { select_tool("zoom", au::ButtonVariant::Text); });

    auto div_status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"divider_thickness=2 color=inherited color active"});
    auto b_div0 = std::make_shared<au::Button>(au::ButtonProps().set_label("thickness 0"));
    b_div0->on_click = [link_bar, div_status]() -> void {
        link_bar->set_divider_thickness(0.0F);
        div_status->set(au::LocalizedString{"divider_thickness=0: divider not drawn, divider_color irrelevant"});
    };
    auto b_div2 = std::make_shared<au::Button>(au::ButtonProps().set_label("thickness 2 + accent color"));
    b_div2->on_click = [link_bar, div_status]() -> void {
        link_bar->set_divider_thickness(2.0F);
        link_bar->set_divider_color(pal::AURORA_ACCENT);
        div_status->set(au::LocalizedString{"divider_thickness=2, divider_color=accent: visible bottom edge line"});
    };
    auto b_div3 = std::make_shared<au::Button>(au::ButtonProps().set_label("thickness 3 + danger color"));
    b_div3->on_click = [link_bar, div_status]() -> void {
        link_bar->set_divider_thickness(3.0F);
        link_bar->set_divider_color(pal::AURORA_DANGER);
        div_status->set(au::LocalizedString{"divider_thickness=3, divider_color=danger: thick visible bottom line"});
    };
    auto b_density = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle density compact/roomy"));
    b_density->on_click = [link_bar, div_status]() -> void {
        static bool roomy = false;
        roomy = !roomy;
        link_bar->set_bar_height(roomy ? 62.0F : 40.0F);
        link_bar->set_gap(roomy ? 18.0F : 4.0F);
        link_bar->set_padding(roomy ? au::EdgeInsets{.left = 24.0F, .top = 10.0F, .right = 24.0F, .bottom = 10.0F}
                                    : au::EdgeInsets{.left = 8.0F, .top = 0.0F, .right = 8.0F, .bottom = 0.0F});
        div_status->set(au::LocalizedString{std::string{"density="} + (roomy ? "roomy height=62 gap=18 padding=24/10"
                                                                             : "compact height=40 gap=4 padding=8/0")});
    };
    au::Node linkages_body =
        demo_group({demo_prop_label("ToolBar linkage: clicking a tool sets its ButtonVariant to Filled, others Text, "
                                    "and updates shared tool mode status"),
                    au::Text{au::TextProps().set_content(*mode_status)}, au::Node{link_bar},
                    demo_prop_label("divider condition: thickness 0 hides line; changing color only visible when "
                                    "thickness > 0 (2 or 3 dp at bottom edge)"),
                    au::Row{au::Node{b_div0}, au::Node{b_div2}, au::Node{b_div3}, au::Node{b_density}},
                    au::Text{au::TextProps().set_content(*div_status)}},
                   6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "ToolBar · Aurora Demo", 560.0F, 360.0F, "toolbar");
}
