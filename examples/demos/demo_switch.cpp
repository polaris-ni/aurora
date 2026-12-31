// Switch 控件 demo（三段式）：
//   1 Default    —— 默认关闭态与 State 绑定回调读数。
//   2 Properties —— checked / active_color / inactive_color / thumb_color / track_width / track_height /
//                   thumb_inset / border_color / border_width / enabled 逐项样件（回落双例、成对 setter 标注）。
//   3 Linkages   —— track 尺寸 × thumb_inset × checked 翻转；边框 × inactive_color × checked 显隐；
//                   enabled × 外部 set_value × on_changed 计数。
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto on = std::make_shared<au::State<bool>>(false);
    auto label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Off"});

    au::Switch sw{*on, [on, label](bool v) -> void {
                      on->set(v);
                      label->set(au::LocalizedString{v ? "On" : "Off"});
                  }};

    au::Node default_body = au::Column{
        GradientTitle{"Switch widget"},
        gap(12),
        au::Row{std::move(sw), au::Text{au::TextProps().set_content(*label)}},
    };

    // =================== 2 Properties ===================
    const auto noop = [](au::Switch &) -> void {};
    const auto make_switch = [](bool checked_state, auto &&configure) -> au::Node {
        au::Switch widget{checked_state};
        configure(widget);
        return au::Node{std::move(widget)};
    };
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 10.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };

    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen("checked: false (default) | true via State<bool> binding / set_value(bool)",
                                       make_row({make_switch(false, noop), make_switch(true, noop)}, 24.0F)));

    props.push_back(demo_prop_pair("active_color: inherited (theme primary) / explicit (with checked=true)",
                                   make_switch(true, noop),
                                   make_switch(true, [](au::Switch &s) { s.set_active_color(pal::AURORA_OK); })));

    props.push_back(
        demo_prop_pair("inactive_color: inherited (theme surface_container_highest) / explicit (with checked=false)",
                       make_switch(false, noop),
                       make_switch(false, [](au::Switch &s) { s.set_inactive_color(au::Color{253, 164, 175}); })));

    props.push_back(demo_prop_pair(
        "thumb_color: default white / explicit yellow (with checked=true, active_color=primary)",
        make_switch(true, noop), make_switch(true, [](au::Switch &s) { s.set_thumb_color(au::Color{250, 204, 21}); })));

    props.push_back(demo_prop_pair(
        "track_width: default 44 / explicit 72 (via set_track_size(72, 24), with checked=true)",
        make_switch(true, noop), make_switch(true, [](au::Switch &s) { s.set_track_size(72.0F, 24.0F); })));

    props.push_back(demo_prop_pair(
        "track_height: default 24 / explicit 36 (via set_track_size(44, 36), with checked=true)",
        make_switch(true, noop), make_switch(true, [](au::Switch &s) { s.set_track_size(44.0F, 36.0F); })));

    props.push_back(demo_prop_pair(
        "thumb_inset: default 2 / explicit 6 (with checked=true to see smaller thumb and wider edge gap)",
        make_switch(true, noop), make_switch(true, [](au::Switch &s) { s.set_thumb_inset(6.0F); })));

    props.push_back(demo_prop_pair("border_color: default none / explicit (via set_border(color), with checked=false)",
                                   make_switch(false, noop),
                                   make_switch(false, [](au::Switch &s) { s.set_border(pal::AURORA_ACCENT); })));

    props.push_back(
        demo_prop_specimen("border_width: 0 (default) | 1 | 2.5 (via set_border(color, width), all checked=false)",
                           make_row({make_switch(false, [](au::Switch &s) { s.set_border(pal::AURORA_ACCENT, 0.0F); }),
                                     make_switch(false, [](au::Switch &s) { s.set_border(pal::AURORA_ACCENT, 1.0F); }),
                                     make_switch(false, [](au::Switch &s) { s.set_border(pal::AURORA_DANGER, 2.5F); })},
                                    16.0F)));

    props.push_back(demo_prop_pair("enabled: true (default) | false (with checked=true to show greyed track and thumb)",
                                   make_switch(true, noop),
                                   make_switch(true, [](au::Switch &s) { s.set_enabled(false); })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：track 宽高比例 × thumb_inset × checked 翻转（读数实时记录轨道与滑块边距）。
    auto live_state = std::make_shared<au::State<bool>>(true);
    auto live_w = std::make_shared<float>(44.0F);
    auto live_h = std::make_shared<float>(24.0F);
    auto live_inset = std::make_shared<float>(2.0F);
    auto track_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_track = [live_w, live_h, live_inset, live_state, track_readout]() -> void {
        track_readout->set(au::LocalizedString{"track = " + std::to_string(static_cast<int>(*live_w)) + " x " +
                                               std::to_string(static_cast<int>(*live_h)) +
                                               " | thumb_inset = " + std::to_string(static_cast<int>(*live_inset)) +
                                               " | checked = " + std::string{live_state->get() ? "true" : "false"}});
    };
    auto live_sw = std::make_shared<au::Switch>(*live_state, [refresh_track](bool) -> void { refresh_track(); });
    refresh_track();
    const auto apply_track = [widget = live_sw.get(), live_w, live_h, live_inset, refresh_track](float w, float h,
                                                                                                 float inset) -> void {
        widget->set_track_size(w, h);
        widget->set_thumb_inset(inset);
        *live_w = w;
        *live_h = h;
        *live_inset = inset;
        refresh_track();
    };
    au::Button preset_default{au::ButtonProps().set_label("44x24/inset2")};
    preset_default.on_click = [apply_track]() -> void { apply_track(44.0F, 24.0F, 2.0F); };
    au::Button preset_wide{au::ButtonProps().set_label("72x24/inset3")};
    preset_wide.on_click = [apply_track]() -> void { apply_track(72.0F, 24.0F, 3.0F); };
    au::Button preset_tall{au::ButtonProps().set_label("44x36/inset4")};
    preset_tall.on_click = [apply_track]() -> void { apply_track(44.0F, 36.0F, 4.0F); };
    linkages.push_back(demo_group(
        {demo_prop_label("set_track_size(w, h) x thumb_inset presets x checked flip (thumb travel and edge gap)"),
         make_row({au::Node{live_sw}, std::move(preset_default), std::move(preset_wide), std::move(preset_tall)}, 6.0F),
         au::Text{au::TextProps().set_content(*track_readout)}},
        8.0F));

    // 联动 2：set_border(color, width) 边框样式 × 显式 inactive_color × checked=false 显隐（描边只在关闭态绘制）。
    auto border_sw = std::make_shared<au::Switch>(au::State<bool>{false});
    border_sw->set_inactive_color(au::Color{254, 202, 202});
    auto border_name = std::make_shared<std::string>("none (width 0)");
    auto border_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_border = [widget = border_sw.get(), border_name, border_readout]() -> void {
        border_readout->set(au::LocalizedString{"border = " + *border_name +
                                                " | checked = " + std::string{widget->value() ? "true" : "false"} +
                                                " | inactive_color = explicit pale red"});
    };
    border_sw->set_on_changed([refresh_border](bool) -> void { refresh_border(); });
    refresh_border();
    au::Button border_none{au::ButtonProps().set_label("no border")};
    border_none.on_click = [widget = border_sw.get(), border_name, refresh_border]() -> void {
        widget->set_border(pal::AURORA_ACCENT, 0.0F);
        *border_name = "none (width 0)";
        refresh_border();
    };
    au::Button border_accent{au::ButtonProps().set_label("1.5 accent")};
    border_accent.on_click = [widget = border_sw.get(), border_name, refresh_border]() -> void {
        widget->set_border(pal::AURORA_ACCENT, 1.5F);
        *border_name = "accent / width 1.5";
        refresh_border();
    };
    au::Button border_blue{au::ButtonProps().set_label("2.5 blue")};
    border_blue.on_click = [widget = border_sw.get(), border_name, refresh_border]() -> void {
        widget->set_border(pal::AURORA_PRIMARY, 2.5F);
        *border_name = "primary / width 2.5";
        refresh_border();
    };
    au::Button border_toggle{au::ButtonProps().set_label("toggle checked")};
    border_toggle.on_click = [widget = border_sw.get()]() -> void { widget->set_value(!widget->value()); };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "set_border(color, width) x explicit inactive_color x checked=false (outline is off-state only)"),
         make_row({au::Node{border_sw}, std::move(border_none), std::move(border_accent)}, 8.0F),
         make_row({std::move(border_blue), std::move(border_toggle)}, 8.0F),
         au::Text{au::TextProps().set_content(*border_readout)}},
        8.0F));

    // 联动 3：enabled 开关 × 共享 State<bool> 外部 set_value × 点击切换 × on_changed 计数。
    auto bound_state = std::make_shared<au::State<bool>>(false);
    auto bound_enabled = std::make_shared<bool>(true);
    auto bound_count = std::make_shared<int>(0);
    auto external_write = std::make_shared<bool>(false);
    auto last_source = std::make_shared<std::string>("(none)");
    auto bound_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_bound = [bound_enabled, bound_count, last_source, bound_readout](bool current) -> void {
        bound_readout->set(au::LocalizedString{"enabled = " + std::string{*bound_enabled ? "true" : "false"} +
                                               " | checked = " + std::string{current ? "true" : "false"} +
                                               " | on_changed count = " + std::to_string(*bound_count) +
                                               " | last = " + *last_source});
    };
    auto bound_sw = std::make_shared<au::Switch>(
        *bound_state, [bound_count, external_write, last_source, refresh_bound](bool v) -> void {
            ++(*bound_count);
            *last_source = *external_write ? "external set_value" : "user click / Toggle";
            refresh_bound(v);
        });
    refresh_bound(bound_state->get());
    au::Button bound_external{au::ButtonProps().set_label("external set_value")};
    bound_external.on_click = [widget = bound_sw.get(), bound_state, external_write]() -> void {
        *external_write = true;
        widget->set_value(!bound_state->get());
        *external_write = false;
    };
    au::Button bound_toggle_enabled{au::ButtonProps().set_label("toggle enabled")};
    bound_toggle_enabled.on_click = [widget = bound_sw.get(), bound_enabled, refresh_bound]() -> void {
        *bound_enabled = !(*bound_enabled);
        widget->set_enabled(*bound_enabled);
        refresh_bound(widget->value());
    };
    linkages.push_back(
        demo_group({demo_prop_label("enabled x shared State<bool> external set_value x click toggle x on_changed count "
                                    "(both paths fire on_changed)"),
                    make_row({au::Node{bound_sw}, std::move(bound_external), std::move(bound_toggle_enabled)}, 8.0F),
                    au::Text{au::TextProps().set_content(*bound_readout)}},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    live_sw.reset();
    border_sw.reset();
    bound_sw.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Switch · Aurora Demo", 480.0F, 320.0F, "switch");
}
