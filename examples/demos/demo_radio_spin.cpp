// RadioGroup / SpinBox 控件 demo（三段式）：
//   1 Default    —— 保留 manual-test TC-RENDER-002 锚点原有的默认单选组与数字调节框。
//   2 Properties —— RadioGroup 10 项（options/selected_index/horizontal/颜色三态/dot_size/
//                   row_height/font_size/enabled）；SpinBox 14 项（value/min/max/step/prefix/
//                   suffix/decimals/颜色四态/corner_radius/font_size/enabled）。
//   3 Linkages   —— options 缩短 × 旧 selected_index；疏密组合（horizontal × row_height ×
//                   dot_size × font_size）；enabled × 点击 / select(int) × on_change；
//                   decimals × step 精度错配；prefix/suffix × 边界夹取 × on_change；
//                   set_value 超界夹取 × value_of() × decimals 格式化。
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::RadioGroup size_group{std::vector<std::string>{"Small", "Medium", "Large"}, 1};
    size_group.set_on_change([](int i) -> void { AURORA_LOG_INFO("demo", "Selected: ", i); });

    au::SpinBox quantity{1.0, 1.0, 99.0, 1.0};
    quantity.set_suffix(" items");
    quantity.set_on_change([](double v) -> void { AURORA_LOG_INFO("demo", "Quantity: ", v); });

    au::SpinBox price{9.9, 0.0, 999.0, 0.1};
    price.set_prefix("$").set_decimals(1);

    au::Node default_body = au::Column{
        GradientTitle{"RadioGroup / SpinBox"},
        gap(12),
        au::Text{"Size (radio group):"},
        std::move(size_group),
        gap(12),
        au::Text{"Quantity / price (number input):"},
        au::Row{std::move(quantity), std::move(price)},
    };

    // =================== 2 Properties ===================
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 14.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
    const auto make_radio = [](std::vector<std::string> options, int initial, bool horizontal,
                               auto &&configure) -> au::Node {
        au::RadioGroup group{std::move(options), initial, horizontal};
        configure(group);
        return au::Node{std::move(group)};
    };
    const auto radio_plain = [](au::RadioGroup &) -> void {};
    const auto make_spin = [](double initial, double min_v, double max_v, double step, auto &&configure) -> au::Node {
        au::SpinBox spin{initial, min_v, max_v, step};
        configure(spin);
        return au::Node{std::move(spin)};
    };
    const auto spin_plain = [](au::SpinBox &) -> void {};

    std::vector<au::Node> props;

    // --- RadioGroup: 10 项属性 ---
    props.push_back(demo_prop_specimen("options (ctor): 2 items | 4 items",
                                       make_row({make_radio({"A", "B"}, 0, false, radio_plain),
                                                 make_radio({"One", "Two", "Three", "Four"}, 1, false, radio_plain)})));

    props.push_back(demo_prop_specimen(
        "selected_index: select(0) | select(1) middle | select(2) last",
        make_row({make_radio({"A", "B", "C"}, 0, false, radio_plain),
                  make_radio({"A", "B", "C"}, 0, false, [](au::RadioGroup &g) -> void { g.select(1); }),
                  make_radio({"A", "B", "C"}, 2, false, radio_plain)})));

    props.push_back(demo_prop_pair("horizontal (ctor 3rd arg): false (vertical) / true",
                                   make_radio({"A", "B", "C"}, 1, false, radio_plain),
                                   make_radio({"A", "B", "C"}, 1, true, radio_plain)));

    props.push_back(demo_prop_pair("active_color: inherited theme primary / explicit (selected row shade)",
                                   make_radio({"A", "B", "C"}, 1, false, radio_plain),
                                   make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void {
                                       g.set_active_color(pal::AURORA_ACCENT);
                                   })));

    props.push_back(demo_prop_pair("border_color: inherited theme outline / explicit (unselected ring)",
                                   make_radio({"A", "B", "C"}, 1, false, radio_plain),
                                   make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void {
                                       g.set_border_color(pal::AURORA_ACCENT);
                                   })));

    props.push_back(demo_prop_pair(
        "text_color: inherited theme on_surface / explicit", make_radio({"A", "B", "C"}, 1, false, radio_plain),
        make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void { g.set_text_color(pal::AURORA_OK); })));

    props.push_back(demo_prop_pair(
        "dot_size: 16 (default) / explicit 24", make_radio({"A", "B", "C"}, 1, false, radio_plain),
        make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void { g.set_dot_size(24.0F); })));

    props.push_back(demo_prop_pair(
        "row_height: 28 (default) / explicit 44", make_radio({"A", "B", "C"}, 1, false, radio_plain),
        make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void { g.set_row_height(44.0F); })));

    props.push_back(demo_prop_pair(
        "font_size: inherited body_medium / explicit 18", make_radio({"A", "B", "C"}, 1, false, radio_plain),
        make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void { g.set_font_size(18.0F); })));

    props.push_back(
        demo_prop_pair("enabled: true (default) / false", make_radio({"A", "B", "C"}, 1, false, radio_plain),
                       make_radio({"A", "B", "C"}, 1, false, [](au::RadioGroup &g) -> void { g.set_enabled(false); })));

    // --- SpinBox: 14 项属性 ---
    props.push_back(demo_prop_specimen(
        "value: ctor initial 1 | set_value(42) (range 0..99)",
        make_row({make_spin(1.0, 0.0, 99.0, 1.0, spin_plain),
                  make_spin(1.0, 0.0, 99.0, 1.0, [](au::SpinBox &s) -> void { s.set_value(42.0); })})));

    props.push_back(demo_prop_specimen(
        "min (ctor): init -5 with min=0 clamps to 0 | min=-10 stays -5",
        make_row({make_spin(-5.0, 0.0, 10.0, 1.0, spin_plain), make_spin(-5.0, -10.0, 10.0, 1.0, spin_plain)})));

    props.push_back(demo_prop_specimen(
        "max (ctor): init 99 with max=10 clamps to 10 | max=999 stays 42",
        make_row({make_spin(99.0, 0.0, 10.0, 1.0, spin_plain), make_spin(42.0, 0.0, 999.0, 1.0, spin_plain)})));

    props.push_back(demo_prop_specimen(
        "step (ctor): 1.0 | 0.5 with decimals=1 (click arrows to test)",
        make_row({make_spin(1.0, 0.0, 10.0, 1.0, spin_plain),
                  make_spin(1.0, 0.0, 10.0, 0.5, [](au::SpinBox &s) -> void { s.set_decimals(1); })})));

    props.push_back(
        demo_prop_specimen("prefix: default (none) | explicit \"$\" (both value 9.9, decimals=1)",
                           make_row({make_spin(9.9, 0.0, 99.0, 0.1, [](au::SpinBox &s) -> void { s.set_decimals(1); }),
                                     make_spin(9.9, 0.0, 99.0, 0.1, [](au::SpinBox &s) -> void {
                                         s.set_decimals(1);
                                         s.set_prefix("$");
                                     })})));

    props.push_back(demo_prop_specimen(
        "suffix: default (none) | explicit \" items\" (both value 3)",
        make_row({make_spin(3.0, 0.0, 99.0, 1.0, spin_plain),
                  make_spin(3.0, 0.0, 99.0, 1.0, [](au::SpinBox &s) -> void { s.set_suffix(" items"); })})));

    props.push_back(
        demo_prop_specimen("decimals: 0 | 1 | 3 (same stored value 1.6)",
                           make_row({make_spin(1.6, 0.0, 10.0, 0.1, [](au::SpinBox &s) -> void { s.set_decimals(0); }),
                                     make_spin(1.6, 0.0, 10.0, 0.1, [](au::SpinBox &s) -> void { s.set_decimals(1); }),
                                     make_spin(1.6, 0.0, 10.0, 0.1, [](au::SpinBox &s) -> void { s.set_decimals(3); })},
                                    10.0F)));

    props.push_back(demo_prop_pair(
        "background: inherited surface_container_lowest / explicit", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
        make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_background(pal::AURORA_PRIMARY_SOFT); })));

    props.push_back(demo_prop_pair(
        "border_color: inherited outline_variant / explicit", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
        make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_border_color(pal::AURORA_ACCENT); })));

    props.push_back(demo_prop_pair(
        "text_color: inherited on_surface / explicit", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
        make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_text_color(pal::AURORA_DANGER); })));

    props.push_back(demo_prop_pair(
        "arrow_color: inherited on_surface_variant / explicit", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
        make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_arrow_color(pal::AURORA_ACCENT); })));

    props.push_back(
        demo_prop_pair("corner_radius: 4 (default) / explicit 12", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
                       make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_corner_radius(12.0F); })));

    props.push_back(
        demo_prop_pair("font_size: inherited body_medium / explicit 18", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
                       make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_font_size(18.0F); })));

    props.push_back(
        demo_prop_pair("enabled: true (default) / false", make_spin(5.0, 0.0, 10.0, 1.0, spin_plain),
                       make_spin(5.0, 0.0, 10.0, 1.0, [](au::SpinBox &s) -> void { s.set_enabled(false); })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;
    const auto format_number = [](double value) -> std::string {
        std::string text = std::to_string(value);
        if (text.find('.') != std::string::npos) {
            text.erase(text.find_last_not_of('0') + 1);
            if (!text.empty() && text.back() == '.') {
                text.pop_back();
            }
        }
        return text == "-0" ? std::string{"0"} : text;
    };
    const auto options_json = [](std::initializer_list<const char *> items) -> au::Json {
        au::Json arr = au::Json::array();
        for (const char *item : items) {
            arr.push_back(std::string{item});
        }
        return arr;
    };

    // 联动 1：deserialize_props 缩短 options × 旧 selected_index 保留（越界无行高亮）。
    auto shrink_rg =
        std::make_shared<au::RadioGroup>(std::vector<std::string>{"One", "Two", "Three", "Four", "Five"}, 4);
    auto shrink_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_shrink = [ptr = shrink_rg.get(), shrink_readout]() -> void {
        const int idx = ptr->selected_index();
        const auto count = static_cast<int>(ptr->option_count());
        const bool out_of_range = idx < 0 || idx >= count;
        shrink_readout->set(au::LocalizedString{
            "options = " + std::to_string(count) + " | selected_index = " + std::to_string(idx) +
            (out_of_range ? " | out of range: no row highlighted" : " | in range: row highlighted")});
    };
    shrink_rg->set_on_change([refresh_shrink](int) -> void { refresh_shrink(); });
    refresh_shrink();
    au::Button shrink_btn{au::ButtonProps().set_label("options -> 2")};
    shrink_btn.on_click = [ptr = shrink_rg.get(), refresh_shrink, options_json]() -> void {
        au::Json props_json = au::Json::object();
        props_json.set("options", options_json({"Opt A", "Opt B"}));
        ptr->deserialize_props(props_json);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_shrink();
    };
    au::Button shrink_select{au::ButtonProps().set_label("select(1)")};
    shrink_select.on_click = [ptr = shrink_rg.get(), refresh_shrink]() -> void {
        ptr->select(1);
        refresh_shrink();
    };
    au::Button shrink_restore{au::ButtonProps().set_label("restore 5")};
    shrink_restore.on_click = [ptr = shrink_rg.get(), refresh_shrink, options_json]() -> void {
        au::Json props_json = au::Json::object();
        props_json.set("options", options_json({"One", "Two", "Three", "Four", "Five"}));
        ptr->deserialize_props(props_json);
        ptr->mark_needs_layout();
        ptr->mark_needs_paint();
        refresh_shrink();
    };
    linkages.push_back(demo_group(
        {demo_prop_label("options shrink 5->2 via deserialize_props x stale selected_index (no clamp on options swap)"),
         au::Node{shrink_rg},
         make_row({std::move(shrink_btn), std::move(shrink_select), std::move(shrink_restore)}, 8.0F),
         au::Text{au::TextProps().set_content(*shrink_readout)}},
        8.0F));

    // 联动 2：horizontal false/true × row_height/dot_size/font_size 疏密组合。
    const auto density_group = [&](const char *label, bool horizontal, float row_h, float dot, float font) -> au::Node {
        return demo_group({demo_prop_label(label), make_radio({"A", "B", "C"}, 1, horizontal,
                                                              [row_h, dot, font](au::RadioGroup &g) -> void {
                                                                  g.set_row_height(row_h);
                                                                  g.set_dot_size(dot);
                                                                  g.set_font_size(font);
                                                              })},
                          4.0F);
    };
    au::Node vertical_density = make_row({density_group("v compact (rh22 d12 f12)", false, 22.0F, 12.0F, 12.0F),
                                          density_group("v spacious (rh44 d24 f18)", false, 44.0F, 24.0F, 18.0F)},
                                         24.0F);
    au::Node horizontal_density = make_row({density_group("h compact (rh22 d12 f12)", true, 22.0F, 12.0F, 12.0F),
                                            density_group("h spacious (rh44 d24 f18)", true, 44.0F, 24.0F, 18.0F)},
                                           24.0F);
    linkages.push_back(demo_group({demo_prop_label("horizontal false/true x row_height/dot_size/font_size "
                                                   "(rh/d/f) density combos"),
                                   std::move(vertical_density), std::move(horizontal_density)},
                                  8.0F));

    // 联动 3：enabled 开关 × 点击选项 / select(int) × on_change 次数。
    auto toggle_rg = std::make_shared<au::RadioGroup>(std::vector<std::string>{"One", "Two", "Three"}, 0);
    auto toggle_enabled = std::make_shared<bool>(true);
    auto toggle_count = std::make_shared<int>(0);
    auto toggle_last = std::make_shared<int>(-1);
    auto toggle_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_toggle = [ptr = toggle_rg.get(), toggle_enabled, toggle_count, toggle_last,
                                 toggle_readout]() -> void {
        const std::string last = *toggle_count > 0 ? std::to_string(*toggle_last) : std::string{"none"};
        toggle_readout->set(au::LocalizedString{"enabled=" + std::string(*toggle_enabled ? "true" : "false") +
                                                " | selected_index=" + std::to_string(ptr->selected_index()) +
                                                " | calls=" + std::to_string(*toggle_count) + " last=" + last});
    };
    toggle_rg->set_on_change([toggle_count, toggle_last, refresh_toggle](int index) -> void {
        ++*toggle_count;
        *toggle_last = index;
        refresh_toggle();
    });
    refresh_toggle();
    au::Button toggle_enabled_btn{au::ButtonProps().set_label("toggle enabled")};
    toggle_enabled_btn.on_click = [ptr = toggle_rg.get(), toggle_enabled, refresh_toggle]() -> void {
        *toggle_enabled = !*toggle_enabled;
        ptr->set_enabled(*toggle_enabled);
        ptr->mark_needs_paint();
        refresh_toggle();
    };
    au::Button toggle_select0{au::ButtonProps().set_label("select(0)")};
    toggle_select0.on_click = [ptr = toggle_rg.get(), refresh_toggle]() -> void {
        ptr->select(0);
        refresh_toggle();
    };
    au::Button toggle_select2{au::ButtonProps().set_label("select(2)")};
    toggle_select2.on_click = [ptr = toggle_rg.get(), refresh_toggle]() -> void {
        ptr->select(2);
        refresh_toggle();
    };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "enabled toggle x click / select(int) x on_change (disabled swallows clicks; select() still works)"),
         au::Node{toggle_rg},
         make_row({std::move(toggle_enabled_btn), std::move(toggle_select0), std::move(toggle_select2)}, 8.0F),
         au::Text{au::TextProps().set_content(*toggle_readout)}},
        8.0F));

    // 联动 4：decimals 与 step 精度错配（显示文本 vs 存储值）。
    auto step_a = std::make_shared<au::SpinBox>(1.0, 0.0, 5.0, 0.5);
    step_a->set_decimals(0);
    auto readout_a = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_a = [ptr = step_a.get(), readout_a, format_number]() -> void {
        readout_a->set(au::LocalizedString{"value_of=" + format_number(ptr->value_of()) + " | display=\"" +
                                           ptr->display_text() + "\""});
    };
    step_a->set_on_change([refresh_a](double) -> void { refresh_a(); });
    refresh_a();
    au::Button inc_a{au::ButtonProps().set_label("+ step")};
    inc_a.on_click = [ptr = step_a.get()]() -> void { ptr->increment(); };
    au::Button dec_a{au::ButtonProps().set_label("- step")};
    dec_a.on_click = [ptr = step_a.get()]() -> void { ptr->decrement(); };

    auto step_b = std::make_shared<au::SpinBox>(1.0, 0.0, 5.0, 0.25);
    step_b->set_decimals(2);
    auto readout_b = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_b = [ptr = step_b.get(), readout_b, format_number]() -> void {
        readout_b->set(au::LocalizedString{"value_of=" + format_number(ptr->value_of()) + " | display=\"" +
                                           ptr->display_text() + "\""});
    };
    step_b->set_on_change([refresh_b](double) -> void { refresh_b(); });
    refresh_b();
    au::Button inc_b{au::ButtonProps().set_label("+ step")};
    inc_b.on_click = [ptr = step_b.get()]() -> void { ptr->increment(); };
    au::Button dec_b{au::ButtonProps().set_label("- step")};
    dec_b.on_click = [ptr = step_b.get()]() -> void { ptr->decrement(); };

    au::Row mismatch_row{
        demo_group(
            {demo_prop_label("mismatch d=0 step=0.5"), au::Node{step_a},
             make_row({std::move(inc_a), std::move(dec_a)}, 6.0F), au::Text{au::TextProps().set_content(*readout_a)}},
            6.0F),
        demo_group(
            {demo_prop_label("aligned d=2 step=0.25"), au::Node{step_b},
             make_row({std::move(inc_b), std::move(dec_b)}, 6.0F), au::Text{au::TextProps().set_content(*readout_b)}},
            6.0F),
    };
    mismatch_row.set_gap(20.0F);
    linkages.push_back(
        demo_group({demo_prop_label("decimals x step mismatch: increment()/decrement() display vs value_of()"),
                    au::Node{std::move(mismatch_row)}},
                   8.0F));

    // 联动 5：prefix/suffix × min/max 边界夹取 × on_change 静默（起始即 max）。
    auto bound_spin = std::make_shared<au::SpinBox>(5.0, 0.0, 5.0, 1.0);
    bound_spin->set_prefix("$").set_suffix(" max5");
    auto bound_count = std::make_shared<int>(0);
    auto bound_last = std::make_shared<double>(0.0);
    auto bound_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_bound = [ptr = bound_spin.get(), bound_count, bound_last, bound_readout,
                                format_number]() -> void {
        const std::string last = *bound_count > 0 ? format_number(*bound_last) : std::string{"none"};
        bound_readout->set(au::LocalizedString{"value=" + format_number(ptr->value_of()) + " | display=\"" +
                                               ptr->display_text() + "\" | calls=" + std::to_string(*bound_count) +
                                               " last=" + last});
    };
    bound_spin->set_on_change([bound_count, bound_last, refresh_bound](double v) -> void {
        ++*bound_count;
        *bound_last = v;
        refresh_bound();
    });
    refresh_bound();
    au::Button bound_inc{au::ButtonProps().set_label("increment()")};
    bound_inc.on_click = [ptr = bound_spin.get()]() -> void { ptr->increment(); };
    au::Button bound_dec{au::ButtonProps().set_label("decrement()")};
    bound_dec.on_click = [ptr = bound_spin.get()]() -> void { ptr->decrement(); };
    linkages.push_back(demo_group(
        {demo_prop_label("range [0,5] step 1, start at max=5: +step stays clamped and on_change stays silent"),
         au::Node{bound_spin}, make_row({std::move(bound_inc), std::move(bound_dec)}, 8.0F),
         au::Text{au::TextProps().set_content(*bound_readout)}},
        8.0F));

    // 联动 6：set_value 超界写入 × value_of() 夹取 × decimals 格式化一致性。
    auto clamp_spin = std::make_shared<au::SpinBox>(1.0, 0.0, 10.0, 0.25);
    clamp_spin->set_decimals(2).set_prefix("$");
    auto clamp_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_clamp = [ptr = clamp_spin.get(), clamp_readout, format_number]() -> void {
        clamp_readout->set(au::LocalizedString{"value_of()=" + format_number(ptr->value_of()) + " | display_text()=\"" +
                                               ptr->display_text() + "\" | range [0,10] decimals=2"});
    };
    clamp_spin->set_on_change([refresh_clamp](double) -> void { refresh_clamp(); });
    refresh_clamp();
    au::Button clamp_high{au::ButtonProps().set_label("set_value(99)")};
    clamp_high.on_click = [ptr = clamp_spin.get()]() -> void { ptr->set_value(99.0); };
    au::Button clamp_low{au::ButtonProps().set_label("set_value(-5)")};
    clamp_low.on_click = [ptr = clamp_spin.get()]() -> void { ptr->set_value(-5.0); };
    au::Button clamp_mid{au::ButtonProps().set_label("set_value(2.346)")};
    clamp_mid.on_click = [ptr = clamp_spin.get()]() -> void { ptr->set_value(2.346); };
    linkages.push_back(demo_group(
        {demo_prop_label("set_value out-of-range clamp x value_of() x display formatting (display rounds to decimals)"),
         au::Node{clamp_spin}, make_row({std::move(clamp_high), std::move(clamp_low), std::move(clamp_mid)}, 8.0F),
         au::Text{au::TextProps().set_content(*clamp_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    shrink_rg.reset();
    toggle_rg.reset();
    step_a.reset();
    step_b.reset();
    bound_spin.reset();
    clamp_spin.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "RadioSpin · Aurora Demo", 480.0F, 400.0F, "radio_spin");
}
