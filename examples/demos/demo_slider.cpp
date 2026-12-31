// Slider 控件 demo（三段式）：
//   1 Default    —— 默认 [0, 1] 连续滑块与 State 回调读数。
//   2 Properties —— value / min+max / step / active_color / inactive_color / thumb_color /
//                   track_height / thumb_size / enabled 逐项样件（回落双例与跨属性回落标注）。
//   3 Linkages   —— set_range 收窄区间 × 旧值是否夹取；active_color 切换 × thumb_color 跨属性回落；
//                   step 离散吸附 × set_value/拖动触发的 on_changed 终值序列。
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto val = std::make_shared<au::State<double>>(0.5);
    auto label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Value 0.50"});

    au::Slider sl{*val, [val, label](double v) -> void {
                      val->set(v);
                      label->set(au::LocalizedString{"Value " + std::to_string(v)});
                  }};
    sl.set_active_color(pal::AURORA_PRIMARY);

    au::Node default_body = au::Column{
        GradientTitle{"Slider widget"},
        gap(12),
        std::move(sl),
        au::Text{au::TextProps().set_content(*label)},
    };

    // =================== 2 Properties ===================
    constexpr float pair_width = 208.0F;
    constexpr float trio_width = 136.0F;
    const auto make_slider = [](float width, auto &&configure) -> au::Node {
        auto slider = std::make_shared<au::Slider>();
        configure(*slider);
        if (width > 0.0F) {
            slider->set_modifier(au::Modifier{}.width(width));
        }
        return au::Node{slider};
    };
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 14.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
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

    std::vector<au::Node> props;

    props.push_back(
        demo_prop_specimen("value: set_value(double) via State<double> — 0.0 | 0.5 | 1.0 (default range 0..1)",
                           make_row({make_slider(trio_width, [](au::Slider &s) { s.set_value(0.0); }),
                                     make_slider(trio_width, [](au::Slider &s) { s.set_value(0.5); }),
                                     make_slider(trio_width, [](au::Slider &s) { s.set_value(1.0); })},
                                    10.0F)));

    props.push_back(
        demo_prop_specimen("min / max: via set_range(min, max) — [0, 10] value 7 | [-50, 50] value 25 (default [0, 1])",
                           make_row({make_slider(pair_width,
                                                 [](au::Slider &s) {
                                                     s.set_range(0.0, 10.0);
                                                     s.set_value(7.0);
                                                 }),
                                     make_slider(pair_width,
                                                 [](au::Slider &s) {
                                                     s.set_range(-50.0, 50.0);
                                                     s.set_value(25.0);
                                                 })},
                                    10.0F)));

    props.push_back(
        demo_prop_specimen("step: 0 (continuous) | 10 on range 0..100 — both set_value(37): 37 vs snapped 40",
                           make_row({make_slider(pair_width,
                                                 [](au::Slider &s) {
                                                     s.set_range(0.0, 100.0);
                                                     s.set_value(37.0);
                                                 }),
                                     make_slider(pair_width,
                                                 [](au::Slider &s) {
                                                     s.set_range(0.0, 100.0);
                                                     s.set_step(10.0);
                                                     s.set_value(37.0);
                                                 })},
                                    10.0F)));

    props.push_back(demo_prop_pair("active_color: inherited (theme primary) / explicit (both value=0.6)",
                                   make_slider(pair_width, [](au::Slider &s) { s.set_value(0.6); }),
                                   make_slider(pair_width, [](au::Slider &s) {
                                       s.set_value(0.6);
                                       s.set_active_color(pal::AURORA_ACCENT);
                                   })));

    props.push_back(demo_prop_pair(
        "inactive_color: inherited (theme surface_container_highest) / explicit (both value=0.6)",
        make_slider(pair_width, [](au::Slider &s) { s.set_value(0.6); }), make_slider(pair_width, [](au::Slider &s) {
            s.set_value(0.6);
            s.set_inactive_color(au::Color{253, 164, 175});
        })));

    props.push_back(demo_prop_pair(
        "thumb_color: inherited (follows active_color) / explicit orange (both active_color=primary, value=0.6)",
        make_slider(pair_width,
                    [](au::Slider &s) {
                        s.set_active_color(pal::AURORA_PRIMARY);
                        s.set_value(0.6);
                    }),
        make_slider(pair_width, [](au::Slider &s) {
            s.set_active_color(pal::AURORA_PRIMARY);
            s.set_thumb_color(au::Color{255, 122, 0});
            s.set_value(0.6);
        })));

    props.push_back(demo_prop_pair("track_height: 6 (default) / explicit 14 (both value=0.6)",
                                   make_slider(pair_width, [](au::Slider &s) { s.set_value(0.6); }),
                                   make_slider(pair_width, [](au::Slider &s) {
                                       s.set_value(0.6);
                                       s.set_track_height(14.0F);
                                   })));

    props.push_back(demo_prop_pair("thumb_size: auto (default = height - 6 = 18) / explicit 24 (both value=0.6)",
                                   make_slider(pair_width, [](au::Slider &s) { s.set_value(0.6); }),
                                   make_slider(pair_width, [](au::Slider &s) {
                                       s.set_value(0.6);
                                       s.set_thumb_size(24.0F);
                                   })));

    props.push_back(demo_prop_pair("enabled: true (default) / false (both value=0.6)",
                                   make_slider(pair_width, [](au::Slider &s) { s.set_value(0.6); }),
                                   make_slider(pair_width, [](au::Slider &s) {
                                       s.set_value(0.6);
                                       s.set_enabled(false);
                                   })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：set_range 收窄区间 × 已有 value 是否被夹取（set_range 本身不写值，set_value 才按新边界夹取）。
    auto range_value = std::make_shared<au::State<double>>(80.0);
    auto range_min = std::make_shared<double>(0.0);
    auto range_max = std::make_shared<double>(100.0);
    auto range_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_range = [range_value, range_min, range_max, range_readout, format_number]() -> void {
        const double current = range_value->get();
        const double span = *range_max - *range_min;
        const double fraction = span > 0.0 ? ((current - *range_min) / span) : 0.0;
        const std::string note =
            (fraction < 0.0 || fraction > 1.0) ? " | out of range: set_range does not clamp existing value" : "";
        range_readout->set(au::LocalizedString{"range = [" + format_number(*range_min) + ", " +
                                               format_number(*range_max) + "] | value = " + format_number(current) +
                                               " | fraction = " + format_number(fraction) + note});
    };
    auto range_slider =
        std::make_shared<au::Slider>(*range_value, [refresh_range](double) -> void { refresh_range(); });
    range_slider->set_range(0.0, 100.0);
    // set_range 不夹取旧值：值越界时轨道按 fraction 超出边界绘制，裁剪到控件自身矩形避免溢出卡片。
    range_slider->set_modifier(au::Modifier{}.clip());
    refresh_range();
    au::Button narrow_range{au::ButtonProps().set_label("set_range(0, 30)")};
    narrow_range.on_click = [slider = range_slider.get(), range_max, refresh_range]() -> void {
        *range_max = 30.0;
        slider->set_range(0.0, 30.0);
        slider->mark_needs_paint();
        refresh_range();
    };
    au::Button write_80{au::ButtonProps().set_label("set_value(80)")};
    write_80.on_click = [slider = range_slider.get()]() -> void { slider->set_value(80.0); };
    au::Button reset_range{au::ButtonProps().set_label("reset 0..100/80")};
    reset_range.on_click = [slider = range_slider.get(), range_max]() -> void {
        *range_max = 100.0;
        slider->set_range(0.0, 100.0);
        slider->set_value(80.0);
        slider->mark_needs_paint();
    };
    linkages.push_back(demo_group(
        {demo_prop_label("set_range narrows bounds x existing value 80 clamp check (fraction > 1 means stored value is "
                         "outside bounds)"),
         au::Node{range_slider}, make_row({std::move(narrow_range), std::move(write_80), std::move(reset_range)}, 6.0F),
         au::Text{au::TextProps().set_content(*range_readout)}},
        8.0F));

    // 联动 2：active_color 运行时切换 × thumb_color 跨属性回落（inherited 跟随变色，explicit 锁死橙色）。
    auto fallback_a = std::make_shared<au::Slider>(au::State<double>{0.6});
    auto fallback_b = std::make_shared<au::Slider>(au::State<double>{0.6});
    fallback_a->set_modifier(au::Modifier{}.width(pair_width));
    fallback_b->set_modifier(au::Modifier{}.width(pair_width));
    fallback_a->set_active_color(pal::AURORA_PRIMARY);
    fallback_b->set_active_color(pal::AURORA_PRIMARY);
    fallback_b->set_thumb_color(au::Color{255, 122, 0});
    auto active_name = std::make_shared<std::string>("primary");
    auto fallback_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_fallback = [active_name, fallback_readout]() -> void {
        fallback_readout->set(
            au::LocalizedString{"active_color = " + *active_name +
                                " | inherited thumb = follows active_color | explicit thumb = fixed orange"});
    };
    refresh_fallback();
    const auto apply_active = [a = fallback_a.get(), b = fallback_b.get(), active_name, refresh_fallback](
                                  au::Color color, const char *name) -> void {
        a->set_active_color(color);
        a->mark_needs_paint();
        b->set_active_color(color);
        b->mark_needs_paint();
        *active_name = name;
        refresh_fallback();
    };
    au::Button active_primary{au::ButtonProps().set_label("active_color = primary")};
    active_primary.on_click = [apply_active]() -> void { apply_active(pal::AURORA_PRIMARY, "primary"); };
    au::Button active_magenta{au::ButtonProps().set_label("active_color = magenta")};
    active_magenta.on_click = [apply_active]() -> void { apply_active(pal::AURORA_ACCENT, "magenta"); };
    au::Row fallback_pair{
        demo_prop_specimen("inherited", au::Node{fallback_a}),
        demo_prop_specimen("explicit", au::Node{fallback_b}),
    };
    fallback_pair.set_gap(16.0F);
    linkages.push_back(demo_group(
        {demo_prop_label("active_color switch x thumb_color fallback (inherited follows, explicit stays orange)"),
         make_row({std::move(active_primary), std::move(active_magenta)}, 8.0F), au::Node{std::move(fallback_pair)},
         au::Text{au::TextProps().set_content(*fallback_readout)}},
        8.0F));

    // 联动 3：step 离散步长吸附 × set_value / 拖动触发的 on_changed 终值序列（range 0..100, step 10）。
    auto step_value = std::make_shared<au::State<double>>(20.0);
    auto step_recent = std::make_shared<std::vector<double>>();
    auto step_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_step = [step_value, step_recent, step_readout, format_number]() -> void {
        std::string recent_text = "(none)";
        if (!step_recent->empty()) {
            recent_text = "[";
            for (std::size_t i = 0; i < step_recent->size(); ++i) {
                if (i > 0) {
                    recent_text += ", ";
                }
                recent_text += format_number((*step_recent)[i]);
            }
            recent_text += "]";
        }
        step_readout->set(au::LocalizedString{"step = 10 | value = " + format_number(step_value->get()) +
                                              " | last 3 on_changed = " + recent_text});
    };
    auto step_slider = std::make_shared<au::Slider>(*step_value, [step_recent, refresh_step](double v) -> void {
        step_recent->push_back(v);
        if (step_recent->size() > 3) {
            step_recent->erase(step_recent->begin());
        }
        refresh_step();
    });
    step_slider->set_range(0.0, 100.0);
    step_slider->set_step(10.0);
    refresh_step();
    au::Button step_37{au::ButtonProps().set_label("set 37")};
    step_37.on_click = [slider = step_slider.get()]() -> void { slider->set_value(37.0); };
    au::Button step_44{au::ButtonProps().set_label("set 44")};
    step_44.on_click = [slider = step_slider.get()]() -> void { slider->set_value(44.0); };
    au::Button step_45{au::ButtonProps().set_label("set 45")};
    step_45.on_click = [slider = step_slider.get()]() -> void { slider->set_value(45.0); };
    au::Button step_clear{au::ButtonProps().set_label("clear log")};
    step_clear.on_click = [step_recent, refresh_step]() -> void {
        step_recent->clear();
        refresh_step();
    };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "step snap x set_value / drag on_changed values (range 0..100, step 10; drag to see snapped callback)"),
         au::Node{step_slider},
         make_row({std::move(step_37), std::move(step_44), std::move(step_45), std::move(step_clear)}, 8.0F),
         au::Text{au::TextProps().set_content(*step_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    range_slider.reset();
    fallback_a.reset();
    fallback_b.reset();
    step_slider.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Slider · Aurora Demo", 480.0F, 360.0F, "slider");
}
