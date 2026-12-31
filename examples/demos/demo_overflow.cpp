// OverflowStrategy demo (expanded):
//   1 Default      - original four cards (Visible / Hidden / Clip / Scroll) and texts preserved verbatim on top.
//   2 Options      - Widget::overflow_strategy(OverflowStrategy) for all 4 values; Hidden vs Clip programmatic
//                    scroll_by / scroll_offset_y readbacks; Scroll strategy with size constraints and wheel step.
//   3 Combinations - OverflowStrategy::Scroll nested inside fixed constraints, Scroll + overflow_strategy getter,
//                    and mixed Visible/Hidden/Clip/Scroll comparison column.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::enable_dpi_awareness();
    au::init_console();

    // 辅助：创建一个固定尺寸容器，内含超出容器的子内容
    auto make_overflow_box = [](au::OverflowStrategy strategy, const char *label) -> au::Node {
        // 子内容：一个比容器大的红色背景 Text
        const auto txt = std::make_shared<au::Text>();
        txt->set_content(au::LocalizedString{std::string{label}});
        txt->set_modifier(au::Modifier{}.size(260.0F, 120.0F).background(au::Color{220, 50, 50, 255}));

        // 容器：固定 150x60，绿色背景
        au::Column col{std::vector<au::Node>{au::Node{txt}}};
        col.set_modifier(au::Modifier{}
                             .size(150.0F, 60.0F)
                             .background(au::Color{50, 180, 80, 255})
                             .border(1.0F, pal::AURORA_BORDER));
        col.overflow_strategy(strategy);
        return col;
    };

    // 辅助：Scroll 专用载体——上下两块异色内容，使滚轮位移与两端夹取可肉眼判定
    auto make_scroll_box = []() -> au::Node {
        auto top = std::make_shared<au::Text>();
        top->set_content(au::LocalizedString{std::string{"top half"}});
        top->set_modifier(au::Modifier{}.size(150.0F, 60.0F).background(au::Color{220, 50, 50, 255}));
        auto bottom = std::make_shared<au::Text>();
        bottom->set_content(au::LocalizedString{std::string{"bottom half"}});
        bottom->set_modifier(au::Modifier{}.size(150.0F, 60.0F).background(au::Color{50, 90, 220, 255}));

        au::Column col{std::vector<au::Node>{au::Node{top}, au::Node{bottom}}};
        col.set_modifier(au::Modifier{}
                             .size(150.0F, 60.0F)
                             .background(au::Color{50, 180, 80, 255})
                             .border(1.0F, pal::AURORA_BORDER));
        col.overflow_strategy(au::OverflowStrategy::Scroll);
        return col;
    };

    au::Node default_body = au::Column{
        GradientTitle{"OverflowStrategy"},
        gap(12),

        Card{
            au::Text{au::LocalizedString{"Visible (default): overflow child content visible"}},
            gap(8),
            make_overflow_box(au::OverflowStrategy::Visible, "Visible: content overflows"),
        },
        gap(12),

        Card{
            au::Text{au::LocalizedString{"Hidden: overflow part clipped"}},
            gap(8),
            make_overflow_box(au::OverflowStrategy::Hidden, "Hidden: content clipped"),
        },
        gap(12),

        Card{
            au::Text{au::LocalizedString{"Clip: same as Hidden, keeps hit-test (reserved semantics)"}},
            gap(8),
            make_overflow_box(au::OverflowStrategy::Clip, "Clip: clipped + hit-test"),
        },
        gap(12),

        Card{
            au::Text{au::LocalizedString{"Scroll: wheel scrolls content, clamped at both ends"}},
            gap(8),
            make_scroll_box(),
        },
    };

    // 2 Options
    auto options_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"overflow readback: press a button"});
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - OverflowStrategy (core/enums.h) all 4 values"));
    props.emplace_back(
        au::Text{"enum OverflowStrategy { Visible, Hidden, Clip, Scroll }. Widget::overflow_strategy(OverflowStrategy) "
                 "-> Widget& (chainable, marks layout+paint dirty); getter overflow_strategy() const returns current "
                 "policy. Default is Visible."});
    props.emplace_back(au::Text{
        "Visible: child paints outside fixed 150x60 box. Hidden: overflow clipped, not hit-testable outside box. Clip: "
        "same clipping as Hidden with distinct scroll semantics; both leave scroll_offset_y == 0."});
    props.emplace_back(
        au::Text{"Scroll: clips content, becomes wheel scroll target (wants_scroll()==true); scroll_by(delta_y) / "
                 "on_scroll use ScrollViewport with wheel step 16dp; offset clamped to [0, content_h - viewport_h]; "
                 "scroll_offset_y() reads current offset."});
    {
        std::vector<au::Node> row;
        const std::pair<au::OverflowStrategy, const char *> cases[] = {
            {au::OverflowStrategy::Visible, "Visible"},
            {au::OverflowStrategy::Hidden, "Hidden"},
            {au::OverflowStrategy::Clip, "Clip"},
            {au::OverflowStrategy::Scroll, "Scroll"},
        };
        for (const auto &[st, name] : cases) {
            row.push_back(make_overflow_box(st, name));
        }
        props.emplace_back(au::Text{"All four strategies (150x60 green containers with 260x120 red child):"});
        props.emplace_back(au::Row(std::move(row)));
    }
    auto hidden_box = std::make_shared<au::Column>(std::vector<au::Node>{});
    auto clip_box = std::make_shared<au::Column>(std::vector<au::Node>{});
    auto scroll_box = std::make_shared<au::Column>(std::vector<au::Node>{});
    auto fill_box = [](const std::shared_ptr<au::Column> &box, au::OverflowStrategy st) {
        auto top = std::make_shared<au::Text>(au::LocalizedString{"row 1"});
        top->set_modifier(au::Modifier{}.size(150.0F, 60.0F).background(au::Color{220, 50, 50, 255}));
        auto bottom = std::make_shared<au::Text>(au::LocalizedString{"row 2"});
        bottom->set_modifier(au::Modifier{}.size(150.0F, 60.0F).background(au::Color{50, 90, 220, 255}));
        box->set_children({au::Node{top}, au::Node{bottom}});
        box->set_modifier(au::Modifier{}
                              .size(150.0F, 60.0F)
                              .background(au::Color{50, 180, 80, 255})
                              .border(1.0F, pal::AURORA_BORDER));
        box->overflow_strategy(st);
    };
    fill_box(hidden_box, au::OverflowStrategy::Hidden);
    fill_box(clip_box, au::OverflowStrategy::Clip);
    fill_box(scroll_box, au::OverflowStrategy::Scroll);
    props.emplace_back(
        au::Text{"Hidden / Clip / Scroll programmatic scroll_by(-16) readback (negative delta scrolls down):"});
    props.emplace_back(au::Row{
        au::Node{hidden_box},
        au::Node{clip_box},
        au::Node{scroll_box},
    });
    props.emplace_back(au::Row{
        mk_btn("scroll_by(-16) on each",
               [hidden_box, clip_box, scroll_box, options_out]() {
                   const bool h = hidden_box->scroll_by(-16.0F);
                   const bool c = clip_box->scroll_by(-16.0F);
                   const bool s = scroll_box->scroll_by(-16.0F);
                   options_out->set(au::LocalizedString{
                       "scroll_by(-16): Hidden ret=" + std::string{h ? "true" : "false"} +
                       " offset=" + std::to_string(hidden_box->scroll_offset_y()) + "; Clip ret=" +
                       std::string{c ? "true" : "false"} + " offset=" + std::to_string(clip_box->scroll_offset_y()) +
                       "; Scroll ret=" + std::string{s ? "true" : "false"} +
                       " offset=" + std::to_string(scroll_box->scroll_offset_y())});
               }),
        mk_btn("scroll_by(-200) clamp test on Scroll",
               [scroll_box, options_out]() {
                   const bool s = scroll_box->scroll_by(-200.0F);
                   options_out->set(au::LocalizedString{
                       "Scroll scroll_by(-200) ret=" + std::string{s ? "true" : "false"} +
                       " offset=" + std::to_string(scroll_box->scroll_offset_y()) + " (clamped to 60 = 120-60)"});
               }),
        mk_btn("scroll_by(+200) clamp test on Scroll",
               [scroll_box, options_out]() {
                   const bool s = scroll_box->scroll_by(200.0F);
                   options_out->set(au::LocalizedString{
                       "Scroll scroll_by(+200) ret=" + std::string{s ? "true" : "false"} +
                       " offset=" + std::to_string(scroll_box->scroll_offset_y()) + " (clamped to 0)"});
               }),
    });
    props.emplace_back(au::Text{au::TextProps().set_content(*options_out)});
    props.emplace_back(
        au::Text{"Size constraints: container must have a fixed/constrained height smaller than content height for "
                 "Scroll range to exist; with unbounded height content fits and max offset is 0."});

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - strategy switching and nested constrained Scroll"));
    auto switch_box = std::make_shared<au::Column>(std::vector<au::Node>{});
    fill_box(switch_box, au::OverflowStrategy::Visible);
    comb.emplace_back(switch_box);
    comb.emplace_back(au::Row{
        mk_btn("set Visible",
               [switch_box, options_out]() {
                   switch_box->overflow_strategy(au::OverflowStrategy::Visible);
                   options_out->set(au::LocalizedString{"switched to " +
                                                        std::string{au::to_string(switch_box->overflow_strategy())}});
               }),
        mk_btn("set Hidden",
               [switch_box, options_out]() {
                   switch_box->overflow_strategy(au::OverflowStrategy::Hidden);
                   options_out->set(au::LocalizedString{"switched to " +
                                                        std::string{au::to_string(switch_box->overflow_strategy())}});
               }),
        mk_btn("set Clip",
               [switch_box, options_out]() {
                   switch_box->overflow_strategy(au::OverflowStrategy::Clip);
                   options_out->set(au::LocalizedString{"switched to " +
                                                        std::string{au::to_string(switch_box->overflow_strategy())}});
               }),
        mk_btn("set Scroll",
               [switch_box, options_out]() {
                   switch_box->overflow_strategy(au::OverflowStrategy::Scroll);
                   options_out->set(au::LocalizedString{"switched to " +
                                                        std::string{au::to_string(switch_box->overflow_strategy())}});
               }),
    });
    {
        auto inner = std::make_shared<au::Column>(std::vector<au::Node>{});
        fill_box(inner, au::OverflowStrategy::Scroll);
        auto outer = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{inner}});
        outer->set_modifier(
            au::Modifier{}.size(320.0F, 90.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
        outer->overflow_strategy(au::OverflowStrategy::Hidden);
        comb.emplace_back(
            au::Text{"Fixed 320x90 outer (Hidden) wrapping 150x60 Scroll inner: outer constrains width/height; inner "
                     "scroll remains wheel target."});
        comb.emplace_back(outer);
    }

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 6.0F),
                             demo_group(std::move(comb), 8.0F), "OverflowStrategy · Aurora Demo", 520.0F, 680.0F,
                             "overflow");
}
