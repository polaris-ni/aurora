// Checkbox 控件 demo（三段式）：
//   1 Default    —— 默认勾选态、预勾选样式、自定义尺寸/圆角/勾号色与禁用态。
//   2 Properties —— checked / active_color / border_color / check_color / size / corner_radius /
//                   border_width / enabled 逐项样件（主题回落双例、枚举与前置条件标注）。
//   3 Linkages   —— State 绑定 × 外部 set_value × on_changed 计数；禁用拦截与可读性对照；
//                   size × corner_radius × border_width 组合造型预设。
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto checked = std::make_shared<au::State<bool>>(false);
    auto label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Unchecked"});

    au::Checkbox cb{*checked, [checked, label](bool v) -> void {
                        checked->set(v);
                        label->set(au::LocalizedString{v ? "Checked" : "Unchecked"});
                    }};

    au::Checkbox cb2{true};
    cb2.set_active_color(pal::AURORA_OK);

    // 自定义勾号色 + 大尺寸 + 大圆角
    au::Checkbox cb3{true};
    cb3.set_active_color(au::Color{255, 122, 0, 255})
        .set_check_color(au::Color{40, 26, 0, 255})
        .set_size(28.0F)
        .set_corner_radius(9.0F);

    // 禁用态（勾选 / 未勾选各一）
    au::Checkbox cb4{true};
    cb4.set_enabled(false);
    au::Checkbox cb5{false};
    cb5.set_enabled(false);

    au::Node default_body = au::Column{
        GradientTitle{"Checkbox widget"},
        gap(12),
        au::Row{std::move(cb), au::Text{au::TextProps().set_content(*label)}},
        gap(12),
        au::Row{std::move(cb2), au::Text{au::LocalizedString{"Pre-checked + custom active color"}}},
        gap(12),
        au::Row{std::move(cb3), au::Text{au::LocalizedString{"Large size + large radius + custom check color"}}},
        gap(12),
        au::Row{std::move(cb4), std::move(cb5), au::Text{au::LocalizedString{"Disabled state (not clickable)"}}},
    };

    // =================== 2 Properties ===================
    const auto noop = [](au::Checkbox &) -> void {};
    const auto make_checkbox = [](bool checked_state, auto &&configure) -> au::Node {
        au::Checkbox box{checked_state};
        configure(box);
        return au::Node{std::move(box)};
    };
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 10.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };

    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen("checked: false (default) | true via State<bool> binding / set_value(bool)",
                                       make_row({make_checkbox(false, noop), make_checkbox(true, noop)})));

    props.push_back(demo_prop_pair("active_color: inherited (theme primary) / explicit (with checked=true)",
                                   make_checkbox(true, noop),
                                   make_checkbox(true, [](au::Checkbox &b) { b.set_active_color(pal::AURORA_OK); })));

    props.push_back(demo_prop_pair(
        "border_color: inherited (theme outline_variant) / explicit (both checked=false, border_width=2)",
        make_checkbox(false, [](au::Checkbox &b) { b.set_border_width(2.0F); }),
        make_checkbox(false, [](au::Checkbox &b) { b.set_border_color(pal::AURORA_ACCENT).set_border_width(2.0F); })));

    props.push_back(
        demo_prop_pair("check_color: default white / explicit dark (with checked=true, active_color=orange)",
                       make_checkbox(true, [](au::Checkbox &b) { b.set_active_color(au::Color{255, 122, 0}); }),
                       make_checkbox(true, [](au::Checkbox &b) {
                           b.set_active_color(au::Color{255, 122, 0}).set_check_color(au::Color{40, 26, 0});
                       })));

    props.push_back(demo_prop_pair("size: inherited (theme controls.indicator_size) / explicit 32 (with checked=true)",
                                   make_checkbox(true, noop),
                                   make_checkbox(true, [](au::Checkbox &b) { b.set_size(32.0F); })));

    props.push_back(demo_prop_specimen(
        "corner_radius: default auto (-1 = 0.2x size) | explicit 4 | explicit 12 (all size=24, checked=true)",
        make_row({make_checkbox(true, [](au::Checkbox &b) { b.set_size(24.0F); }),
                  make_checkbox(true, [](au::Checkbox &b) { b.set_size(24.0F).set_corner_radius(4.0F); }),
                  make_checkbox(true, [](au::Checkbox &b) { b.set_size(24.0F).set_corner_radius(12.0F); })},
                 16.0F)));

    props.push_back(demo_prop_specimen(
        "border_width: 0 | 1.5 (default) | 3 (with explicit border_color, checked=false)",
        make_row({make_checkbox(false,
                                [](au::Checkbox &b) { b.set_border_color(pal::AURORA_ACCENT).set_border_width(0.0F); }),
                  make_checkbox(false, [](au::Checkbox &b) { b.set_border_color(pal::AURORA_ACCENT); }),
                  make_checkbox(
                      false, [](au::Checkbox &b) { b.set_border_color(pal::AURORA_ACCENT).set_border_width(3.0F); })},
                 16.0F)));

    props.push_back(demo_prop_pair("enabled: true (default) | false (with checked=true to show greyed fill)",
                                   make_checkbox(true, noop),
                                   make_checkbox(true, [](au::Checkbox &b) { b.set_enabled(false); })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：共享 State<bool> 绑定 × 外部 set_value 写入 × on_changed 计数（两条路径都触发回调）。
    auto live_checked = std::make_shared<au::State<bool>>(false);
    auto changed_count = std::make_shared<int>(0);
    auto external_write = std::make_shared<bool>(false);
    auto last_source = std::make_shared<std::string>("(none)");
    auto bound_readout = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"checked = false | on_changed count = 0 | last = (none)"});
    const auto refresh_bound = [changed_count, last_source, bound_readout](bool current) -> void {
        bound_readout->set(au::LocalizedString{"checked = " + std::string{current ? "true" : "false"} +
                                               " | on_changed count = " + std::to_string(*changed_count) +
                                               " | last = " + *last_source});
    };
    auto bound_box = std::make_shared<au::Checkbox>(
        *live_checked, [changed_count, external_write, last_source, refresh_bound](bool v) -> void {
            ++(*changed_count);
            *last_source = *external_write ? "external set_value" : "user click / Toggle";
            refresh_bound(v);
        });
    au::Button external_toggle{au::ButtonProps().set_label("external set_value(!checked)")};
    external_toggle.on_click = [box = bound_box.get(), live_checked, external_write]() -> void {
        *external_write = true;
        box->set_value(!live_checked->get());
        *external_write = false;
    };
    linkages.push_back(demo_group({demo_prop_label("checked State<bool> binding x external set_value x on_changed "
                                                   "count (set_value fires on_changed for both paths)"),
                                   make_row({au::Node{bound_box}, std::move(external_toggle)}, 10.0F),
                                   au::Text{au::TextProps().set_content(*bound_readout)}},
                                  8.0F));

    // 联动 2：enabled=false 禁用拦截 × 显式 active/border 色灰化 → 右侧启用参照件同色对照。
    auto guarded = std::make_shared<au::Checkbox>(au::State<bool>{true});
    guarded->set_active_color(pal::AURORA_WARN).set_border_color(pal::AURORA_PRIMARY).set_enabled(false);
    au::Checkbox guard_reference{true};
    guard_reference.set_active_color(pal::AURORA_WARN).set_border_color(pal::AURORA_PRIMARY);
    auto guard_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_guard = [box = guarded.get(), guard_readout]() -> void {
        guard_readout->set(au::LocalizedString{"enabled = " + std::string{box->enabled() ? "true" : "false"} +
                                               " | checked = " + std::string{box->value() ? "true" : "false"}});
    };
    guarded->set_on_changed([refresh_guard](bool) -> void { refresh_guard(); });
    refresh_guard();
    au::Button toggle_guard_enabled{au::ButtonProps().set_label("Toggle enabled")};
    toggle_guard_enabled.on_click = [box = guarded.get(), refresh_guard]() -> void {
        box->set_enabled(!box->enabled());
        refresh_guard();
    };
    linkages.push_back(
        demo_group({demo_prop_label("enabled=false x click ignored x explicit active/border colors greyed (right "
                                    "checkbox = enabled reference)"),
                    make_row({au::Node{guarded}, std::move(guard_reference), std::move(toggle_guard_enabled)}, 12.0F),
                    au::Text{au::TextProps().set_content(*guard_readout)}},
                   8.0F));

    // 联动 3：size（18 / 24 / 32）× corner_radius（方角 / 圆角）× border_width（1.5 / 3）组合造型预设。
    auto style_box = std::make_shared<au::Checkbox>(au::State<bool>{false});
    style_box->set_active_color(pal::AURORA_ACCENT);
    auto style_name = std::make_shared<std::string>("default 24 / auto / 1.5");
    auto style_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_style = [box = style_box.get(), style_name, style_readout]() -> void {
        style_readout->set(au::LocalizedString{"style = " + *style_name +
                                               " | checked = " + std::string{box->value() ? "true" : "false"}});
    };
    style_box->set_on_changed([refresh_style](bool) -> void { refresh_style(); });
    refresh_style();
    const auto apply_style = [box = style_box.get(), style_name, refresh_style](
                                 float size_value, float radius, float stroke, const char *name) -> void {
        box->set_size(size_value).set_corner_radius(radius).set_border_width(stroke);
        box->mark_needs_layout();
        box->mark_needs_paint();
        *style_name = name;
        refresh_style();
    };
    au::Button preset_small{au::ButtonProps().set_label("18/r2/bw1.5")};
    preset_small.on_click = [apply_style]() -> void { apply_style(18.0F, 2.0F, 1.5F, "18 / r2 / bw1.5"); };
    au::Button preset_large{au::ButtonProps().set_label("32/r16/bw3")};
    preset_large.on_click = [apply_style]() -> void { apply_style(32.0F, 16.0F, 3.0F, "32 / r16 / bw3"); };
    au::Button preset_checked{au::ButtonProps().set_label("toggle checked")};
    preset_checked.on_click = [box = style_box.get()]() -> void { box->set_value(!box->value()); };
    linkages.push_back(demo_group(
        {demo_prop_label("size x corner_radius x border_width presets (toggle checked to compare outline vs fill)"),
         make_row({au::Node{style_box}, std::move(preset_small), std::move(preset_large), std::move(preset_checked)},
                  8.0F),
         au::Text{au::TextProps().set_content(*style_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    bound_box.reset();
    guarded.reset();
    style_box.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Checkbox · Aurora Demo", 480.0F, 400.0F, "checkbox");
}
