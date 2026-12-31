// Splitter widget demo (three sections):
//   1 Default    - original HSplitter sidebar/main with min 80/120 and title preserved (TC-LAYOUT-001/009).
//   2 Properties - orientation (Horizontal/Vertical ctor), ratio (set_ratio / ratio() / ratio_value),
//                  min_first + min_second (set_min_sizes), handle_size (set_handle_size), HSplitter/VSplitter
//                  factories.
//   3 Linkages   - minimum size guard with live ratio callback, ratio across outer widths, nested splitters and
//   handle_size.
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto pane(const std::string &name, au::Color fill) -> au::Node {
    auto t = std::make_shared<au::Text>(name);
    t->set_modifier(au::Modifier{}.padding(8.0F).background(fill));
    return au::Node{t};
}

auto demo_split(au::SplitterOrientation orient, float ratio, float min1, float min2, float handle, float w, float h)
    -> au::Node {
    auto s = std::make_shared<au::Splitter>(orient, pane("first", pal::AURORA_PRIMARY_SOFT),
                                            pane("second", pal::AURORA_OK), ratio);
    s->set_min_sizes(min1, min2);
    s->set_handle_size(handle);
    s->set_modifier(au::Modifier{}.size(w, h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return au::Node{s};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original splitter preserved.
    auto splitter = au::HSplitter(au::Node{au::Column{au::Text{"Sidebar"}, au::Text{"Drag divider to adjust"}}},
                                  au::Node{au::Column{au::Text{"Main content area"}}}, 0.3F);
    splitter.set_min_sizes(80.0F, 120.0F);
    splitter.set_on_ratio_change([](float r) -> void { AURORA_LOG_INFO("demo", "Ratio: ", r); });
    au::Column default_col{GradientTitle{"Splitter"}, gap(12), std::move(splitter)};
    au::Node default_body{std::move(default_col)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("orientation: SplitterOrientation::Horizontal vs Vertical (ctor only, no set_orientation)"));
    props.emplace_back(au::Row{
        demo_prop_specimen("Horizontal (460x110)",
                           demo_split(au::SplitterOrientation::Horizontal, 0.5F, 40.0F, 40.0F, 6.0F, 460.0F, 100.0F)),
        demo_prop_specimen("Vertical (460x110)",
                           demo_split(au::SplitterOrientation::Vertical, 0.5F, 30.0F, 30.0F, 6.0F, 200.0F, 110.0F))});
    props.push_back(demo_prop_label(
        "ratio: initial 0.25 vs 0.75 via ctor, runtime set_ratio(0.6), ratio() State<float>&, ratio_value() read"));
    auto ratio_split =
        au::HSplitter(pane("ratio 0.25", pal::AURORA_PRIMARY_SOFT), pane("0.75", pal::AURORA_PRIMARY_SOFT), 0.25F);
    ratio_split.set_modifier(au::Modifier{}.size(220.0F, 70.0F));
    auto ratio_val =
        au::HSplitter(pane("set_ratio(0.75)", pal::AURORA_PRIMARY_SOFT), pane("0.25", pal::AURORA_PRIMARY_SOFT), 0.5F);
    ratio_val.set_ratio(0.75F);
    ratio_val.set_modifier(au::Modifier{}.size(220.0F, 70.0F));
    props.emplace_back(au::Row{demo_prop_specimen("ctor initial_ratio = 0.25", au::Node{std::move(ratio_split)}),
                               demo_prop_specimen("set_ratio(0.75) + ratio_value()", au::Node{std::move(ratio_val)})});
    props.push_back(demo_prop_label(
        "min_first / min_second via set_min_sizes(min_first, min_second) dp and handle_size via set_handle_size(dp)"));
    props.emplace_back(au::Row{
        demo_prop_specimen("min 40/40 handle 2",
                           demo_split(au::SplitterOrientation::Horizontal, 0.5F, 40.0F, 40.0F, 2.0F, 220.0F, 70.0F)),
        demo_prop_specimen("min 80/140 handle 14", demo_split(au::SplitterOrientation::Horizontal, 0.5F, 80.0F, 140.0F,
                                                              14.0F, 220.0F, 70.0F))});
    props.push_back(demo_prop_label(
        "factories: au::HSplitter(first, second, initial_ratio) and au::VSplitter(...) inline wrappers"));
    auto h_f = au::HSplitter(pane("HSplitter", pal::AURORA_ACCENT), pane("second", pal::AURORA_ACCENT), 0.4F);
    h_f.set_modifier(au::Modifier{}.size(220.0F, 60.0F));
    auto v_f = au::VSplitter(pane("VSplitter", pal::AURORA_ACCENT), pane("second", pal::AURORA_ACCENT), 0.4F);
    v_f.set_modifier(au::Modifier{}.size(100.0F, 110.0F));
    props.emplace_back(au::Row{demo_prop_specimen("HSplitter(0.4)", au::Node{std::move(h_f)}),
                               demo_prop_specimen("VSplitter(0.4)", au::Node{std::move(v_f)})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto ratio_text =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"ratio = 0.50 | dragging = false"});
    auto live_split = std::make_shared<au::Splitter>(au::SplitterOrientation::Horizontal,
                                                     pane("min_first=80", pal::AURORA_PRIMARY_SOFT),
                                                     pane("min_second=120", pal::AURORA_OK), 0.5F);
    live_split->set_min_sizes(80.0F, 120.0F);
    live_split->set_handle_size(8.0F);
    live_split->set_on_ratio_change(
        [ratio_text](float r) -> void { ratio_text->set(au::LocalizedString{"ratio = " + std::to_string(r)}); });
    live_split->set_modifier(
        au::Modifier{}.size(440.0F, 90.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto tight_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("min 80/120"));
    tight_btn->on_click = [live_split]() -> void { live_split->set_min_sizes(80.0F, 120.0F); };
    auto wide_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("min 180/60"));
    wide_btn->on_click = [live_split]() -> void { live_split->set_min_sizes(180.0F, 60.0F); };
    au::Node guard_stage = demo_group({demo_prop_label("min-size guard: drag handle to both ends; pane widths stop at "
                                                       "min_first / min_second, callback updates readout"),
                                       au::Row{au::Node{tight_btn}, au::Node{wide_btn}},
                                       au::Text{au::TextProps().set_content(*ratio_text)}, au::Node{live_split}},
                                      5.0F);

    au::Node width_stage = demo_group(
        {demo_prop_label(
             "ratio preserved across outer widths 400dp vs 640dp; minimum sizes still take priority when narrow"),
         au::Row{demo_prop_specimen(
                     "outer 400 x ratio 0.4 min 80/120",
                     demo_split(au::SplitterOrientation::Horizontal, 0.4F, 80.0F, 120.0F, 6.0F, 400.0F, 70.0F)),
                 demo_prop_specimen(
                     "outer 640 x ratio 0.4 min 80/120",
                     demo_split(au::SplitterOrientation::Horizontal, 0.4F, 80.0F, 120.0F, 6.0F, 640.0F, 70.0F))}},
        5.0F);

    auto inner = std::make_shared<au::Splitter>(
        au::SplitterOrientation::Vertical, pane("top", pal::AURORA_PRIMARY_SOFT), pane("bottom", pal::AURORA_OK), 0.4F);
    auto outer = std::make_shared<au::Splitter>(au::SplitterOrientation::Horizontal, pane("left", pal::AURORA_ACCENT),
                                                au::Node{inner}, 0.35F);
    outer->set_handle_size(8.0F);
    outer->set_modifier(
        au::Modifier{}.size(440.0F, 140.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Node nested_stage =
        demo_group({demo_prop_label("nested Horizontal (handle 8) + Vertical splitter; handle_size 4/8/14 changes grab "
                                    "width and usable space"),
                    au::Row{demo_prop_specimen("handle 4", demo_split(au::SplitterOrientation::Horizontal, 0.5F, 20.0F,
                                                                      20.0F, 4.0F, 150.0F, 60.0F)),
                            demo_prop_specimen("handle 8", demo_split(au::SplitterOrientation::Horizontal, 0.5F, 20.0F,
                                                                      20.0F, 8.0F, 150.0F, 60.0F)),
                            demo_prop_specimen("handle 14", demo_split(au::SplitterOrientation::Horizontal, 0.5F, 20.0F,
                                                                       20.0F, 14.0F, 150.0F, 60.0F))},
                    au::Node{outer}},
                   5.0F);
    au::Node linkages_body =
        demo_group({std::move(guard_stage), std::move(width_stage), std::move(nested_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Splitter · Aurora Demo", 560.0F, 400.0F, "splitter");
}
