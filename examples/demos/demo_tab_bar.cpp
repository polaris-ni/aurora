// TabBar widget demo (three sections):
//   1 Default    - original Home / Edit / closable Preview TabBar preserved.
//   2 Properties - all 10 keys: selected_index (selected_index()/select/ctor initial), tab_labels
//   (tabs/add_tab/close_tab derived),
//                  tab_height, active_color (theme.primary fallback vs explicit), bar_background, tab_background,
//                  text_color, indicator_thickness, font_size, tab_padding.
//   3 Linkages   - dynamic closable add/close tab stage with on_change/on_close, 12-tab overflow x padding/font_size,
//                  indicator_thickness x active/bar color comparison.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_tabs(int count, bool closable) -> std::vector<au::Tab> {
    std::vector<au::Tab> tabs;
    tabs.reserve(count);
    for (int i = 0; i < count; ++i) {
        tabs.push_back(
            au::Tab{.label = "Tab " + std::to_string(i),
                    .content = au::Node{au::Text{au::LocalizedString{"Content of tab " + std::to_string(i)}}},
                    .closable = closable});
    }
    return tabs;
}

auto styled_bar(int n, int initial, float height, float indicator, float font, float padding, bool explicit_colors)
    -> std::shared_ptr<au::TabBar> {
    auto bar = std::make_shared<au::TabBar>(make_tabs(n, false), initial);
    bar->set_tab_height(height);
    bar->set_indicator_thickness(indicator);
    bar->set_font_size(font);
    bar->set_tab_padding(padding);
    if (explicit_colors) {
        bar->set_active_color(pal::AURORA_ACCENT);
        bar->set_bar_background(pal::AURORA_PRIMARY_SOFT);
        bar->set_tab_background(pal::AURORA_SURFACE);
        bar->set_text_color(pal::AURORA_TEXT);
    }
    bar->set_modifier(au::Modifier{}.width(460.0F));
    return bar;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original tabs preserved.
    std::vector<au::Tab> tabs;
    tabs.push_back(au::Tab{.label = "Home", .content = au::Node{au::Text{"Home content"}}, .closable = false});
    tabs.push_back(au::Tab{.label = "Edit", .content = au::Node{au::Text{"Edit content"}}, .closable = false});
    tabs.push_back(
        au::Tab{.label = "Preview", .content = au::Node{au::Text{"Preview content (closable)"}}, .closable = true});
    au::TabBar tab_bar{std::move(tabs)};
    tab_bar.set_on_change([](int i) -> void { AURORA_LOG_INFO("demo", "Switch to tab ", i); });
    au::Column original{GradientTitle{"TabBar widget"}, gap(12), std::move(tab_bar)};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    auto p_sel = styled_bar(3, 1, 36.0F, 2.0F, 14.0F, 12.0F, false);
    p_sel->select(2);
    props.push_back(demo_prop_specimen(
        "selected_index: ctor initial=1 then select(2) (no setter; selected_index() returns State<int>&)",
        au::Node{p_sel}));
    props.push_back(demo_prop_specimen(
        "tab_labels: derived from vector<Tab> labels; 2 tabs vs 4 tabs (add_tab/close_tab change the list)",
        au::Row{au::Node{styled_bar(2, 0, 36.0F, 2.0F, 14.0F, 12.0F, false)},
                au::Node{styled_bar(4, 0, 36.0F, 2.0F, 14.0F, 12.0F, false)}}));
    props.push_back(demo_prop_label(
        "tab_height 28 vs 48; active_color / bar_background / tab_background / text_color explicit vs theme fallback"));
    auto p_small = styled_bar(3, 0, 28.0F, 1.0F, 12.0F, 8.0F, false);
    auto p_tall = styled_bar(3, 0, 48.0F, 4.0F, 18.0F, 18.0F, true);
    props.emplace_back(au::Row{
        demo_prop_specimen("tab_height=28 thickness=1 font=12 padding=8 theme fallback colors", au::Node{p_small}),
        demo_prop_specimen("tab_height=48 thickness=4 font=18 padding=18 explicit colors", au::Node{p_tall})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: closable dynamic tabs.
    auto dyn = std::make_shared<au::TabBar>(make_tabs(3, true), 0);
    dyn->set_on_change([](int) -> void {});
    auto dyn_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected=0 | tabs=3"});
    auto tab_count = std::make_shared<au::State<int>>(3);
    std::function<void()> refresh;
    refresh = [dyn, dyn_label, tab_count]() -> void {
        dyn_label->set(au::LocalizedString{"selected=" + std::to_string(dyn->selected()) +
                                           " | tabs=" + std::to_string(tab_count->get())});
    };
    dyn->set_on_change([refresh](int) -> void { refresh(); });
    dyn->set_on_close([refresh](int) -> void { refresh(); });
    auto add_tab = std::make_shared<au::Button>(au::ButtonProps().set_label("add_tab"));
    add_tab->on_click = [dyn, tab_count, refresh]() -> void {
        const int n = tab_count->get();
        dyn->add_tab(
            au::Tab{.label = "New " + std::to_string(n),
                    .content = au::Node{au::Text{au::LocalizedString{"Content of new tab " + std::to_string(n)}}},
                    .closable = true});
        tab_count->set(n + 1);
        refresh();
    };
    auto close_last = std::make_shared<au::Button>(au::ButtonProps().set_label("close_tab(last)"));
    close_last->on_click = [dyn, tab_count, refresh]() -> void {
        const int n = tab_count->get();
        if (n > 1) {
            dyn->close_tab(n - 1);
            tab_count->set(n - 1);
            refresh();
        }
    };
    au::Node dynamic_stage =
        demo_group({demo_prop_label("closable dynamic tabs: add_tab appends, close_tab(last) fires on_close and keeps "
                                    "selected index in range; on_change reports selected"),
                    au::Row{au::Node{add_tab}, au::Node{close_last}}, au::Text{au::TextProps().set_content(*dyn_label)},
                    au::Node{dyn}},
                   5.0F);

    // 3 Linkages 2: 12-tab overflow x padding/font.
    auto many_small = styled_bar(12, 0, 34.0F, 2.0F, 12.0F, 4.0F, false);
    auto many_big = styled_bar(12, 0, 46.0F, 2.0F, 18.0F, 16.0F, false);
    au::Node overflow_stage =
        demo_group({demo_prop_label("12-tab overflow: small tab_padding=4 / font_size=12 versus large padding=16 / "
                                    "font_size=18; labels clip or wrap at bar bounds"),
                    demo_prop_specimen("12 tabs padding 4 font 12", au::Node{many_small}),
                    demo_prop_specimen("12 tabs padding 16 font 18", au::Node{many_big})},
                   5.0F);

    // 3 Linkages 3: indicator thickness x colors.
    auto i1 = styled_bar(3, 1, 40.0F, 1.0F, 14.0F, 12.0F, false);
    auto i4 = styled_bar(3, 1, 40.0F, 4.0F, 14.0F, 12.0F, true);
    au::Node indicator_stage = demo_group(
        {demo_prop_label("indicator_thickness 1 vs 4 and explicit active/bar/tab/text colors vs theme fallback"),
         demo_prop_specimen("thickness=1 theme colors", au::Node{i1}),
         demo_prop_specimen("thickness=4 explicit accent colors", au::Node{i4})},
        5.0F);

    au::Node linkages_body =
        demo_group({std::move(dynamic_stage), std::move(overflow_stage), std::move(indicator_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "TabBar · Aurora Demo", 520.0F, 400.0F, "tab_bar");
}
