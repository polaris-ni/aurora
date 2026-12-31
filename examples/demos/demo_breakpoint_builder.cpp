// BreakpointBuilder widget demo (three sections):
//   1 Default    - default Compact builder result.
//   2 Properties - medium_max_width/expanded_min_width thresholds, builder/builder_source,
//                  default empty builder, width constraints.
//   3 Linkages   - MediaQueryProvider width source, default vs custom thresholds, live width slider.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    const auto label_builder = [](au::Breakpoint bp) -> au::Node {
        const std::string name = bp == au::Breakpoint::Compact  ? "Compact"
                                 : bp == au::Breakpoint::Medium ? "Medium"
                                                                : "Expanded";
        return au::Node{au::Text{"breakpoint = " + name}};
    };
    const auto boxed = [](au::Node child, float width) -> au::Node {
        au::Column box{std::move(child)};
        box.set_modifier(au::Modifier{}.width(width).padding(6.0F).background(au::Color{241, 245, 249}));
        return au::Node{std::move(box)};
    };
    const auto mq_provider = [](float width, au::Node child) -> au::Node {
        au::MediaQuery mq;
        mq.size = au::Size{.width = width, .height = 800.0F};
        mq.screen_size = mq.size;
        mq.orientation = width >= 800.0F ? au::ScreenOrientation::Landscape : au::ScreenOrientation::Portrait;
        return au::Node{au::MediaQueryProvider{mq, std::move(child)}};
    };

    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"BreakpointBuilder widget"},
        gap(12),
        boxed(au::Node{au::BreakpointBuilder{label_builder}}, 480.0F),
        demo_prop_label("default thresholds 600/840; width 480 resolves Compact"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("medium_max_width/expanded_min_width defaults 600/840: widths 480 | 700 | 900",
                                       au::Column{boxed(au::Node{au::BreakpointBuilder{label_builder}}, 480.0F),
                                                  boxed(au::Node{au::BreakpointBuilder{label_builder}}, 700.0F),
                                                  boxed(au::Node{au::BreakpointBuilder{label_builder}}, 900.0F)}));

    auto custom_low = std::make_shared<au::BreakpointBuilder>(label_builder);
    custom_low->medium_max_width = 400.0F;
    custom_low->expanded_min_width = 700.0F;
    auto custom_high = std::make_shared<au::BreakpointBuilder>(label_builder);
    custom_high->medium_max_width = 800.0F;
    custom_high->expanded_min_width = 1000.0F;
    props.push_back(
        demo_prop_specimen("thresholds custom 400/700 vs 800/1000 at width 600",
                           au::Row{boxed(au::Node{custom_low}, 600.0F), boxed(au::Node{custom_high}, 600.0F)}));

    props.push_back(demo_prop_specimen("builder: default custom labels | alternate compact-only builder",
                                       au::Row{boxed(au::Node{au::BreakpointBuilder{label_builder}}, 300.0F),
                                               boxed(au::Node{au::BreakpointBuilder{[](au::Breakpoint) -> au::Node {
                                                         return au::Node{au::Text{"compact phone layout"}};
                                                     }}},
                                                     300.0F)}));

    au::BreakpointBuilder empty_builder;
    au::BreakpointBuilder::BuilderFn fn = label_builder;
    au::ReadOnlyState<au::BreakpointBuilder::BuilderFn> fn_source{fn};
    au::BreakpointBuilder from_source;
    from_source.set_builder_source(fn_source);
    props.push_back(demo_prop_specimen(
        "default ctor empty builder (0 size) | builder_source(ReadOnlyState<BuilderFn>)",
        au::Row{demo_prop_specimen("empty builder", boxed(au::Node{std::move(empty_builder)}, 200.0F)),
                demo_prop_specimen("builder_source", boxed(au::Node{std::move(from_source)}, 300.0F))}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: MediaQueryProvider width source (Compact/Medium/Expanded).
    linkages.push_back(demo_group(
        {demo_prop_label("MediaQueryProvider width 360 | 720 | 1000 -> Breakpoint Compact | Medium | Expanded"),
         au::Row{
             demo_prop_specimen("width=360",
                                mq_provider(360.0F, boxed(au::Node{au::BreakpointBuilder{label_builder}}, 110.0F))),
             demo_prop_specimen("width=720",
                                mq_provider(720.0F, boxed(au::Node{au::BreakpointBuilder{label_builder}}, 110.0F))),
             demo_prop_specimen("width=1000",
                                mq_provider(1000.0F, boxed(au::Node{au::BreakpointBuilder{label_builder}}, 110.0F)))}},
        8.0F));

    // Linkage 2: same width 640 under default vs shifted thresholds.
    auto shifted = std::make_shared<au::BreakpointBuilder>(label_builder);
    shifted->medium_max_width = 700.0F;
    shifted->expanded_min_width = 900.0F;
    linkages.push_back(demo_group(
        {demo_prop_label("width=640 via MediaQuery x default thresholds (Medium) vs 700/900 (Compact)"),
         au::Row{demo_prop_specimen("default 600/840",
                                    mq_provider(640.0F, boxed(au::Node{au::BreakpointBuilder{label_builder}}, 150.0F))),
                 demo_prop_specimen("custom 700/900", mq_provider(640.0F, boxed(au::Node{shifted}, 150.0F)))}},
        8.0F));

    // Linkage 3: live width slider drives State<MediaQuery> provider.
    auto mq_state = std::make_shared<au::State<au::MediaQuery>>();
    au::MediaQuery initial;
    initial.size = au::Size{.width = 720.0F, .height = 800.0F};
    initial.screen_size = initial.size;
    mq_state->set(initial);
    auto slider = std::make_shared<au::Slider>();
    slider->set_range(300.0, 1100.0);
    slider->set_value(720.0);
    auto width_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"width = 720"});
    slider->set_on_changed([mq_state, width_label](double value) -> void {
        au::MediaQuery next;
        next.size = au::Size{.width = static_cast<float>(value), .height = 800.0F};
        next.screen_size = next.size;
        mq_state->set(next);
        width_label->set(au::LocalizedString{"width = " + std::to_string(static_cast<int>(value))});
    });
    auto adaptive_readout = std::make_shared<au::BreakpointBuilder>(label_builder);
    au::Node live_panel = au::MediaQueryProvider{
        *mq_state,
        au::Column{boxed(au::Node{adaptive_readout}, 360.0F), au::Text{au::TextProps().set_content(*width_label)}}};
    linkages.push_back(
        demo_group({demo_prop_label("live width slider (300..1100) x State<MediaQuery> x BreakpointBuilder rebuilds"),
                    au::Node{slider}, std::move(live_panel)},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    custom_low.reset();
    custom_high.reset();
    shifted.reset();
    slider.reset();
    adaptive_readout.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "BreakpointBuilder · Aurora Demo", 660.0F, 520.0F, "breakpoint_builder");
}
