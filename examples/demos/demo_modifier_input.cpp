// Input / cursor / basic gesture modifiers demo (non-control, three sections):
//   1 Default    - clickable colour block increments counter and toggles colour per click.
//   2 Options    - clickable; long_press threshold 300/500/1000ms; draggable on_drag only vs on_start/on_drag/on_end;
//                  touch raw event readout; cursor(shape) all 11 CursorShape cells labelled.
//   3 Combinations - clickable + long_press competition on same target with separate control cards; draggable clamped
//                  within 360x220 stage with start/end highlight; 11-shape cursor grid with PointingHand click counter.
#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/enums.h"
#include "aurora/event/event.h"
#include "aurora/modifier/modifier.h"
#include "demo_common.h"

namespace {

auto now_ms() -> long long {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

auto mask_text(const std::string &s, const au::Modifier &m) -> std::shared_ptr<au::Text> {
    auto t = std::make_shared<au::Text>(s);
    t->set_modifier(m);
    return t;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_count = std::make_shared<int>(0);
    auto def_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"clicks = 0"});
    auto def_block = std::make_shared<au::Text>("click me");
    auto def_apply = std::make_shared<std::function<void()>>();
    *def_apply = [def_count, def_label, def_block, def_apply]() -> void {
        const au::Color c = (*def_count % 2 == 0) ? pal::AURORA_PRIMARY : pal::AURORA_ACCENT;
        def_block->set_modifier(
            au::Modifier{}.size(160.0F, 64.0F).background(c).clickable([def_count, def_label, def_apply]() -> void {
                *def_count += 1;
                def_label->set(au::LocalizedString{"clicks = " + std::to_string(*def_count)});
                (*def_apply)();
            }));
    };
    (*def_apply)();
    au::Node default_body = au::Column{
        GradientTitle{"Modifier input"},
        au::Text{"1 Default - clickable block: each click increments counter and alternates colour"},
        au::Node{def_block},
        au::Text{au::TextProps().set_content(*def_label)},
    };

    // 2 Options
    std::vector<au::Node> props;
    auto opt_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"status: idle"});
    props.push_back(demo_prop_label("2 Options - clickable(fn) no-arg callback"));
    props.push_back(au::Node{mask_text(
        "clickable",
        au::Modifier{}.size(120.0F, 44.0F).background(pal::AURORA_PRIMARY_SOFT).clickable([opt_label]() -> void {
            opt_label->set(au::LocalizedString{"clickable fired"});
        }))});
    props.push_back(demo_prop_label("long_press(cb, threshold_ms): 300 / 500 / 1000 ms"));
    for (float threshold : {300.0F, 500.0F, 1000.0F}) {
        props.push_back(au::Node{mask_text("hold " + std::to_string(static_cast<int>(threshold)) + "ms",
                                           au::Modifier{}
                                               .size(140.0F, 44.0F)
                                               .background(pal::AURORA_BG)
                                               .border(1.0F, pal::AURORA_BORDER)
                                               .long_press(
                                                   [opt_label, threshold]() -> void {
                                                       opt_label->set(au::LocalizedString{
                                                           "long_press fired at threshold " +
                                                           std::to_string(static_cast<int>(threshold)) + "ms"});
                                                   },
                                                   threshold))});
    }
    props.push_back(demo_prop_label("draggable(on_drag) vs draggable(on_drag,on_start,on_end)"));
    for (int with_start = 0; with_start < 2; ++with_start) {
        auto handler = [opt_label, with_start](au::Point delta, au::Point pos) -> void {
            opt_label->set(au::LocalizedString{"drag(" + std::string{with_start ? "start+end" : "on_drag only"} +
                                               ") delta=(" + std::to_string(static_cast<int>(delta.x)) + "," +
                                               std::to_string(static_cast<int>(delta.y)) + ") pos=(" +
                                               std::to_string(static_cast<int>(pos.x)) + "," +
                                               std::to_string(static_cast<int>(pos.y)) + ")"});
        };
        auto start = [opt_label, with_start]() -> void {
            if (with_start) {
                opt_label->set(au::LocalizedString{"drag start callback"});
            }
        };
        auto end = [opt_label, with_start]() -> void {
            if (with_start) {
                opt_label->set(au::LocalizedString{"drag end callback"});
            }
        };
        props.push_back(au::Node{mask_text(
            with_start ? "drag start/end" : "drag on_drag only",
            au::Modifier{}.size(150.0F, 44.0F).background(pal::AURORA_PRIMARY_SOFT).draggable(handler, start, end))});
    }
    props.push_back(demo_prop_label("touch(cb): raw TouchEvent readout"));
    props.push_back(au::Node{
        mask_text("touch / click here", au::Modifier{}
                                            .size(170.0F, 48.0F)
                                            .background(pal::AURORA_ACCENT)
                                            .touch([opt_label](const au::TouchEvent &e) -> void {
                                                std::string p = "touch active=" + std::to_string(e.active_count());
                                                if (!e.points.empty()) {
                                                    const auto &pt = e.points.front();
                                                    p += " first=(" + std::to_string(static_cast<int>(pt.position.x)) +
                                                         "," + std::to_string(static_cast<int>(pt.position.y)) +
                                                         ") active=" + (pt.is_active ? "true" : "false");
                                                }
                                                opt_label->set(au::LocalizedString{p});
                                            }))});
    props.push_back(au::Text{au::TextProps().set_content(*opt_label)});
    props.push_back(demo_prop_label("cursor(shape): all 11 CursorShape enum values"));
    const au::CursorShape shapes[] = {
        au::CursorShape::Arrow,      au::CursorShape::IBeam,    au::CursorShape::PointingHand,
        au::CursorShape::ResizeNS,   au::CursorShape::ResizeEW, au::CursorShape::ResizeNWSE,
        au::CursorShape::ResizeNESW, au::CursorShape::Move,     au::CursorShape::Crosshair,
        au::CursorShape::NotAllowed, au::CursorShape::Wait};
    std::vector<au::Node> row1;
    std::vector<au::Node> row2;
    int idx = 0;
    for (const auto shape : shapes) {
        const std::string name = std::string{au::to_string(shape)};
        auto node = au::Node{mask_text("hover: " + name, au::Modifier{}
                                                             .size(150.0F, 34.0F)
                                                             .background(pal::AURORA_BG)
                                                             .border(1.0F, pal::AURORA_BORDER)
                                                             .cursor(shape))};
        if (idx < 6) {
            row1.push_back(std::move(node));
        } else {
            row2.push_back(std::move(node));
        }
        ++idx;
    }
    props.push_back(au::Row{std::move(row1)});
    props.push_back(au::Row{std::move(row2)});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    auto click_count = std::make_shared<int>(0);
    auto long_count = std::make_shared<int>(0);
    auto comp_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"competition: taps=0 long_presses=0"});
    auto refresh_comp = [click_count, long_count, comp_label]() -> void {
        comp_label->set(au::LocalizedString{"competition: taps=" + std::to_string(*click_count) +
                                            " long_presses=" + std::to_string(*long_count) +
                                            " last_event_ms=" + std::to_string(now_ms())});
    };
    auto compete = mask_text("both clickable + long_press(500)", au::Modifier{}
                                                                     .size(220.0F, 60.0F)
                                                                     .background(pal::AURORA_PRIMARY_SOFT)
                                                                     .clickable([click_count, refresh_comp]() -> void {
                                                                         *click_count += 1;
                                                                         refresh_comp();
                                                                     })
                                                                     .long_press(
                                                                         [long_count, refresh_comp]() -> void {
                                                                             *long_count += 1;
                                                                             refresh_comp();
                                                                         },
                                                                         500.0F));
    auto tap_only = mask_text(
        "clickable only",
        au::Modifier{}.size(130.0F, 44.0F).background(pal::AURORA_BG).clickable([click_count, refresh_comp]() -> void {
            *click_count += 1;
            refresh_comp();
        }));
    auto hold_only = mask_text("long_press only 500ms", au::Modifier{}
                                                            .size(160.0F, 44.0F)
                                                            .background(pal::AURORA_ACCENT)
                                                            .long_press(
                                                                [long_count, refresh_comp]() -> void {
                                                                    *long_count += 1;
                                                                    refresh_comp();
                                                                },
                                                                500.0F));

    auto drag_pos = std::make_shared<au::Point>(au::Point{.x = 20.0F, .y = 20.0F});
    auto drag_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"drag card inside 360x220 stage; pos=(20,20)"});
    auto drag_block = std::make_shared<au::Text>("drag me");
    auto apply_drag = [drag_pos, drag_state, drag_block](bool dragging) -> void {
        au::Modifier m = au::Modifier{}
                             .size(84.0F, 44.0F)
                             .background(dragging ? pal::AURORA_ACCENT : pal::AURORA_PRIMARY)
                             .offset(drag_pos->x, drag_pos->y);
        if (dragging) {
            m = m.shadow(0.0F, 8.0F, 16.0F, au::Color(0, 0, 0, 96));
        }
        drag_block->set_modifier(m);
        drag_state->set(au::LocalizedString{std::string{dragging ? "dragging | " : "idle | "} + "pos=(" +
                                            std::to_string(static_cast<int>(drag_pos->x)) + "," +
                                            std::to_string(static_cast<int>(drag_pos->y)) + ")"});
    };
    auto drag_mod =
        au::Modifier{}
            .size(84.0F, 44.0F)
            .background(pal::AURORA_PRIMARY)
            .offset(20.0F, 20.0F)
            .draggable(
                [drag_pos, apply_drag](au::Point delta, au::Point) -> void {
                    const float nx = std::clamp(drag_pos->x + delta.x, 0.0F, 360.0F - 84.0F);
                    const float ny = std::clamp(drag_pos->y + delta.y, 0.0F, 220.0F - 44.0F);
                    *drag_pos = au::Point{.x = nx, .y = ny};
                    apply_drag(true);
                },
                [apply_drag]() -> void { apply_drag(true); }, [apply_drag]() -> void { apply_drag(false); });
    drag_block->set_modifier(drag_mod);
    au::Stack drag_stage{au::Node{drag_block}};
    auto drag_frame = std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{std::move(drag_stage)}});
    drag_frame->width(au::Length::fixed(360.0F));
    drag_frame->height(au::Length::fixed(220.0F));
    drag_frame->set_modifier(au::Modifier{}.background(pal::AURORA_BG).border(1.0F, pal::AURORA_BORDER));

    auto hand_clicks = std::make_shared<int>(0);
    auto hand_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"PointingHand cell clicks=0"});
    std::vector<au::Node> grid_rows;
    std::vector<au::Node> grid_row;
    idx = 0;
    for (const auto shape : shapes) {
        const std::string name = std::string{au::to_string(shape)};
        au::Modifier cm = au::Modifier{}.size(156.0F, 38.0F).background(pal::AURORA_PRIMARY_SOFT).cursor(shape);
        if (shape == au::CursorShape::PointingHand) {
            cm = cm.clickable([hand_clicks, hand_label]() -> void {
                *hand_clicks += 1;
                hand_label->set(au::LocalizedString{"PointingHand cell clicks=" + std::to_string(*hand_clicks)});
            });
        }
        grid_row.push_back(au::Node{mask_text("cursor: " + name, cm)});
        ++idx;
        if (idx % 4 == 0) {
            grid_rows.push_back(au::Row{std::move(grid_row)});
            grid_row.clear();
        }
    }
    if (!grid_row.empty()) {
        grid_rows.push_back(au::Row{std::move(grid_row)});
    }

    std::vector<au::Node> link;
    link.push_back(
        demo_prop_label("3 Combinations 1 - clickable + long_press competition on one target with control cards"));
    link.push_back(au::Row{au::Node{compete}, au::Node{tap_only}, au::Node{hold_only}});
    link.push_back(au::Text{au::TextProps().set_content(*comp_label)});
    link.push_back(
        demo_prop_label("3 Combinations 2 - draggable constrained in 360x220 stage; start/end toggles shadow & label"));
    link.push_back(au::Node{drag_frame});
    link.push_back(au::Text{au::TextProps().set_content(*drag_state)});
    link.push_back(demo_prop_label("3 Combinations 3 - 11-shape cursor grid; PointingHand cell also clickable"));
    for (auto &r : grid_rows) {
        link.push_back(std::move(r));
    }
    link.push_back(au::Text{au::TextProps().set_content(*hand_label)});
    au::Node linkages_body = demo_group(std::move(link), 5.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Modifier input · Aurora Demo", 920.0F, 840.0F, "modifier_input");
}
