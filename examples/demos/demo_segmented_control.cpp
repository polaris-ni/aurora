// SegmentedControl 控件 demo（三段式）：
//   1 Default    —— 默认三段分段条与 on_change 回调读数。
//   2 Properties —— selected / active_color / text_color / selected_text_color / border_color /
//                   font_size / box_height / corner_radius / enabled / segments 逐项样件。
//   3 Linkages   —— set_selected 外部受控 × 点击分段 × on_change 联动内容卡片；
//                   不同 segments 规模 × 固定窄容器 × font_size 档位；
//                   enabled 开关 × 点击 / set_selected × on_change 计数。
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto default_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected = 0"});
    auto default_count = std::make_shared<int>(0);
    au::SegmentedControl default_seg{std::vector<std::string>{"Day", "Week", "Month"}, 0};
    default_seg.set_on_change([default_readout, default_count](int i) -> void {
        ++(*default_count);
        default_readout->set(au::LocalizedString{"selected = " + std::to_string(i) +
                                                 " | on_change count = " + std::to_string(*default_count)});
    });

    au::Row default_row{std::move(default_seg)};
    au::Node default_body = au::Column{
        GradientTitle{"SegmentedControl widget"},
        gap(12),
        std::move(default_row),
        au::Text{au::TextProps().set_content(*default_readout)},
    };

    // =================== 2 Properties ===================
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 12.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
    const auto make_seg = [](std::vector<std::string> segments, int selected, auto &&configure) -> au::Node {
        au::SegmentedControl widget{std::move(segments), selected};
        configure(widget);
        return au::Node{std::move(widget)};
    };
    const auto seg_plain = [](au::SegmentedControl &) -> void {};

    std::vector<au::Node> props;

    props.push_back(
        demo_prop_specimen("selected: 0 | 1 | 2 (via set_selected(int))",
                           make_row({make_seg({"A", "B", "C"}, 0, [](au::SegmentedControl &s) { s.set_selected(0); }),
                                     make_seg({"A", "B", "C"}, 0, [](au::SegmentedControl &s) { s.set_selected(1); }),
                                     make_seg({"A", "B", "C"}, 0, [](au::SegmentedControl &s) { s.set_selected(2); })},
                                    16.0F)));

    props.push_back(demo_prop_pair(
        "active_color: inherited (theme primary) / explicit orange (with selected=1)",
        make_seg({"On", "Off"}, 1, seg_plain),
        make_seg({"On", "Off"}, 1, [](au::SegmentedControl &s) { s.set_active_color(au::Color{234, 88, 12}); })));

    props.push_back(demo_prop_pair(
        "text_color: inherited (theme on_surface) / explicit red (with selected=0)",
        make_seg({"On", "Off"}, 0, seg_plain),
        make_seg({"On", "Off"}, 0, [](au::SegmentedControl &s) { s.set_text_color(au::Color{185, 28, 28}); })));

    props.push_back(
        demo_prop_pair("selected_text_color: inherited (theme on_primary) / explicit yellow (with selected=0)",
                       make_seg({"On", "Off"}, 0, seg_plain), make_seg({"On", "Off"}, 0, [](au::SegmentedControl &s) {
                           s.set_selected_text_color(au::Color{254, 240, 138});
                       })));

    props.push_back(demo_prop_pair(
        "border_color: inherited (theme outline_variant) / explicit accent", make_seg({"On", "Off"}, 0, seg_plain),
        make_seg({"On", "Off"}, 0, [](au::SegmentedControl &s) { s.set_border_color(pal::AURORA_ACCENT); })));

    props.push_back(demo_prop_pair(
        "font_size: inherited (theme body_medium) / explicit 16", make_seg({"Small", "Big"}, 0, seg_plain),
        make_seg({"Small", "Big"}, 0, [](au::SegmentedControl &s) { s.set_font_size(16.0F); })));

    props.push_back(demo_prop_pair(
        "box_height: inherited (theme control_height) / explicit 48", make_seg({"On", "Off"}, 0, seg_plain),
        make_seg({"On", "Off"}, 0, [](au::SegmentedControl &s) { s.set_box_height(48.0F); })));

    props.push_back(demo_prop_specimen(
        "corner_radius: 0 (square) | 6 (default) | 16 (pill-like)",
        make_row({make_seg({"Square", "Mode"}, 0, [](au::SegmentedControl &s) { s.set_corner_radius(0.0F); }),
                  make_seg({"Default", "Mode"}, 0, seg_plain),
                  make_seg({"Round", "Mode"}, 0, [](au::SegmentedControl &s) { s.set_corner_radius(16.0F); })},
                 12.0F)));

    props.push_back(demo_prop_pair("enabled: true (default) / false (greyed out, ignores clicks)",
                                   make_seg({"On", "Off"}, 0, seg_plain),
                                   make_seg({"On", "Off"}, 0, [](au::SegmentedControl &s) { s.set_enabled(false); })));

    props.push_back(demo_prop_specimen(
        "segments: 2 / 3 / 4 segments via ctor (no set_segments)",
        make_row({make_seg({"On", "Off"}, 1, seg_plain), make_seg({"One", "Two", "Three"}, 0, seg_plain),
                  make_seg({"One", "Two", "Three", "Four"}, 3, seg_plain)},
                 12.0F)));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：set_selected 外部受控 × 点击分段 on_change × 外部内容卡片同步。
    auto stage_seg =
        std::make_shared<au::SegmentedControl>(std::vector<std::string>{"Overview", "Details", "Settings"}, 0);
    auto stage_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto stage_content = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Overview content"});
    auto stage_count = std::make_shared<int>(0);
    auto stage_last = std::make_shared<int>(-1);
    const auto refresh_stage = [widget = stage_seg.get(), stage_count, stage_last, stage_readout]() -> void {
        const std::string last = *stage_last < 0 ? "(none)" : std::to_string(*stage_last);
        stage_readout->set(au::LocalizedString{"selected() = " + std::to_string(widget->selected()) +
                                               " | on_change count = " + std::to_string(*stage_count) +
                                               " | last param = " + last});
    };
    stage_seg->set_on_change([stage_count, stage_last, stage_content, refresh_stage](int i) -> void {
        ++(*stage_count);
        *stage_last = i;
        static constexpr std::array<const char *, 3> AURORA_CONTENT = {"Overview content", "Details content",
                                                                       "Settings content"};
        if (i >= 0 && static_cast<std::size_t>(i) < AURORA_CONTENT.size()) {
            // NOLINTNEXTLINE(*-pro-bounds-constant-array-index)
            stage_content->set(au::LocalizedString{AURORA_CONTENT.at(static_cast<std::size_t>(i))});
        }
        refresh_stage();
    });
    refresh_stage();
    const auto select_from_outside = [widget = stage_seg.get(), stage_content, refresh_stage](
                                         int index, const char *text) -> void {
        // set_selected 只改选中态，不触发 on_change；外部受控方需同步自己的内容源。
        widget->set_selected(index);
        stage_content->set(au::LocalizedString{std::string{text}});
        refresh_stage();
    };
    au::Button sel0{au::ButtonProps().set_label("set_selected(0)")};
    sel0.on_click = [select_from_outside]() -> void { select_from_outside(0, "Overview content"); };
    au::Button sel1{au::ButtonProps().set_label("set_selected(1)")};
    sel1.on_click = [select_from_outside]() -> void { select_from_outside(1, "Details content"); };
    au::Button sel2{au::ButtonProps().set_label("set_selected(2)")};
    sel2.on_click = [select_from_outside]() -> void { select_from_outside(2, "Settings content"); };
    au::Node stage_card = au::Node{Card{au::Column{au::Text{au::TextProps().set_content(*stage_content)}}}};
    linkages.push_back(demo_group(
        {demo_prop_label("set_selected(int) outside control x click segment on_change x shared index content card"),
         make_row({au::Node{stage_seg}}, 8.0F), make_row({std::move(sel0), std::move(sel1), std::move(sel2)}, 8.0F),
         std::move(stage_card), au::Text{au::TextProps().set_content(*stage_readout)}},
        8.0F));

    // 联动 2：segments 规模与标签长度 × 固定窄容器宽度 × font_size 大小两档。
    const auto narrow_box = [](au::Node child, float width) -> au::Node {
        au::Column box{std::move(child)};
        box.set_modifier(au::Modifier{}.width(width).clip());
        return au::Node{std::move(box)};
    };
    au::Node short_narrow =
        narrow_box(au::Node{au::SegmentedControl{std::vector<std::string>{"On", "Off"}, 0}}, 160.0F);
    au::Node long_narrow = narrow_box(
        au::Node{au::SegmentedControl{std::vector<std::string>{"Overview", "Analytics", "Reports", "Archive"}, 0}},
        240.0F);
    au::Node small_font =
        make_seg({"Small", "Medium", "Large"}, 1, [](au::SegmentedControl &s) { s.set_font_size(11.0F); });
    au::Node large_font =
        make_seg({"Small", "Medium", "Large"}, 1, [](au::SegmentedControl &s) { s.set_font_size(16.0F); });
    linkages.push_back(
        demo_group({demo_prop_label("segments scale x fixed narrow width (clip) x font_size small vs large"),
                    make_row({demo_prop_specimen("2 short in width=160", std::move(short_narrow)),
                              demo_prop_specimen("4 long in width=240", std::move(long_narrow))},
                             16.0F),
                    make_row({demo_prop_specimen("font_size=11", std::move(small_font)),
                              demo_prop_specimen("font_size=16", std::move(large_font))},
                             16.0F)},
                   10.0F));

    // 联动 3：enabled 开关 × 点击分段 / set_selected × on_change 计数。
    auto gate_seg = std::make_shared<au::SegmentedControl>(std::vector<std::string>{"Zero", "One", "Two"}, 1);
    auto gate_enabled = std::make_shared<bool>(true);
    auto gate_count = std::make_shared<int>(0);
    auto gate_last = std::make_shared<int>(-1);
    auto gate_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_gate = [widget = gate_seg.get(), gate_enabled, gate_count, gate_last, gate_readout]() -> void {
        const std::string last = *gate_last < 0 ? "(none)" : std::to_string(*gate_last);
        gate_readout->set(au::LocalizedString{"enabled = " + std::string{*gate_enabled ? "true" : "false"} +
                                              " | selected() = " + std::to_string(widget->selected()) +
                                              " | on_change count = " + std::to_string(*gate_count) +
                                              " | last param = " + last});
    };
    gate_seg->set_on_change([gate_count, gate_last, refresh_gate](int i) -> void {
        ++(*gate_count);
        *gate_last = i;
        refresh_gate();
    });
    refresh_gate();
    au::Button gate_toggle{au::ButtonProps().set_label("toggle enabled")};
    gate_toggle.on_click = [widget = gate_seg.get(), gate_enabled, refresh_gate]() -> void {
        *gate_enabled = !(*gate_enabled);
        widget->set_enabled(*gate_enabled);
        refresh_gate();
    };
    au::Button gate_set0{au::ButtonProps().set_label("set_selected(0)")};
    gate_set0.on_click = [widget = gate_seg.get(), refresh_gate]() -> void {
        widget->set_selected(0);
        refresh_gate();
    };
    au::Button gate_set2{au::ButtonProps().set_label("set_selected(2)")};
    gate_set2.on_click = [widget = gate_seg.get(), refresh_gate]() -> void {
        widget->set_selected(2);
        refresh_gate();
    };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "enabled toggle x click segment (blocked when disabled) x set_selected (still moves) x on_change"),
         make_row({au::Node{gate_seg}}, 8.0F),
         make_row({std::move(gate_toggle), std::move(gate_set0), std::move(gate_set2)}, 8.0F),
         au::Text{au::TextProps().set_content(*gate_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    stage_seg.reset();
    gate_seg.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "SegmentedControl · Aurora Demo", 720.0F, 460.0F, "segmented_control");
}
