// Dismissible widget demo (three sections):
//   1 Default    - protected E2E scene aurora::demo_scenes::build_dismissible() reused unchanged (520x420).
//   2 Properties - axis (DragAxis Horizontal / Vertical / None via ctor only), travel_distance public field
//                  and its first-layout auto calibration note, on_dismissed custom callback extension point.
//   3 Linkages   - horizontal vs vertical dismiss callback + reset, travel threshold auto calibration by card size,
//                  dismiss compaction of a 3-row todo list with remaining count and below-threshold spring return.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"
#include "scenes/scene_dismissible.h"

namespace {

auto dismiss_card(const std::string &label, au::Color fill, au::DragAxis axis, float w, float h) -> au::Node {
    au::Text t{label};
    t.set_modifier(au::Modifier{}.background(fill).size(w, h));
    auto d = std::make_shared<au::Dismissible>(au::Node{std::move(t)}, axis);
    return au::Node{d};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: E2E protected scene reused unchanged.
    au::Node default_body = aurora::demo_scenes::build_dismissible();

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "axis: ctor parameter only (no setter). DragAxis::Horizontal / Vertical dismiss along the main axis"));
    props.push_back(demo_prop_pair(
        "axis=Horizontal (drag sideways)",
        dismiss_card("drag horizontally", pal::AURORA_PRIMARY_SOFT, au::DragAxis::Horizontal, 180.0F, 40.0F),
        dismiss_card("drag vertically", pal::AURORA_OK, au::DragAxis::Vertical, 180.0F, 40.0F)));
    props.push_back(demo_prop_label(
        "axis=None: no dismissal axis resolved by DragToDismiss; card stays in place (documented edge value)"));
    props.push_back(demo_prop_specimen(
        "axis=None (no direction, gesture cannot pass threshold)",
        dismiss_card("axis None: does not dismiss", pal::AURORA_BORDER, au::DragAxis::None, 180.0F, 40.0F)));
    props.push_back(
        demo_prop_label("travel_distance: public float field default 200dp; first on_layout recalibrates it from the "
                        "card main-axis size"));
    auto td_small = std::make_shared<au::Dismissible>(au::Node{au::Text{"travel_distance field (160dp card)"}},
                                                      au::DragAxis::Horizontal);
    td_small->travel_distance = 80.0;
    td_small->set_modifier(au::Modifier{}.size(160.0F, 40.0F));
    auto td_large = std::make_shared<au::Dismissible>(au::Node{au::Text{"travel_distance field (300dp card)"}},
                                                      au::DragAxis::Horizontal);
    td_large->travel_distance = 80.0;
    td_large->set_modifier(au::Modifier{}.size(300.0F, 40.0F));
    props.emplace_back(
        au::Row{demo_prop_specimen("160dp card: calibrated travel ~= main-axis width", au::Node{td_small}),
                demo_prop_specimen("300dp card: calibrated travel ~= main-axis width", au::Node{td_large})});
    props.push_back(demo_prop_label(
        "on_dismissed(cb): method without set_ prefix, returns void; registering it REPLACES default child removal"));
    auto cb_count = std::make_shared<au::State<int>>(0);
    auto cb_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"custom on_dismissed fired: 0"});
    auto cb_card = std::make_shared<au::Dismissible>(au::Node{au::Text{"custom callback card (stays mounted)"}},
                                                     au::DragAxis::Horizontal);
    cb_card->set_modifier(au::Modifier{}.size(260.0F, 44.0F).background(pal::AURORA_ACCENT));
    cb_card->on_dismissed([cb_count, cb_label]() -> void {
        cb_count->set(cb_count->get() + 1);
        cb_label->set(au::LocalizedString{"custom on_dismissed fired: " + std::to_string(cb_count->get())});
    });
    props.push_back(demo_group({au::Text{au::TextProps().set_content(*cb_label)}, au::Node{cb_card}}, 4.0F));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: horizontal vs vertical + reset via Show remount.
    auto result = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"last dismissed: none"});
    auto build_axis_pair = [result]() -> au::Node {
        auto h = std::make_shared<au::Dismissible>(au::Node{au::Text{"Horizontal drag -> dismiss"}},
                                                   au::DragAxis::Horizontal);
        h->set_modifier(au::Modifier{}.size(200.0F, 44.0F).background(pal::AURORA_PRIMARY_SOFT));
        h->on_dismissed([result]() -> void { result->set(au::LocalizedString{"last dismissed: Horizontal"}); });
        auto v =
            std::make_shared<au::Dismissible>(au::Node{au::Text{"Vertical drag -> dismiss"}}, au::DragAxis::Vertical);
        v->set_modifier(au::Modifier{}.size(200.0F, 44.0F).background(pal::AURORA_OK));
        v->on_dismissed([result]() -> void { result->set(au::LocalizedString{"last dismissed: Vertical"}); });
        return au::Row{au::Node{h}, au::Node{v}};
    };
    auto remount = std::make_shared<au::State<bool>>(true);
    auto reset_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("reset axis demo"));
    reset_btn->on_click = [remount, result]() -> void {
        remount->set(false);
        remount->set(true);
        result->set(au::LocalizedString{"last dismissed: none (reset)"});
    };
    auto axis_stage = demo_group({demo_prop_label("axis compare: horizontal and vertical instances; custom "
                                                  "on_dismissed records direction, reset remounts fresh cards"),
                                  au::Row{au::Node{reset_btn}, au::Text{au::TextProps().set_content(*result)}},
                                  au::Show{*remount, build_axis_pair()}},
                                 5.0F);

    // 3 Linkages 2: travel threshold by card size.
    auto small_result =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"160dp card: not dismissed"});
    auto large_result =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"300dp card: not dismissed"});
    auto make_demo_card = [](float w, const std::string &label, au::Color fill,
                             const std::shared_ptr<au::State<au::LocalizedString>> &out) -> au::Node {
        auto d = std::make_shared<au::Dismissible>(au::Node{au::Text{label}}, au::DragAxis::Horizontal);
        d->set_modifier(au::Modifier{}.size(w, 40.0F).background(fill));
        d->on_dismissed([out, w]() -> void {
            out->set(au::LocalizedString{std::to_string(static_cast<int>(w)) +
                                         "dp card: dismissed (travel passed calibrated threshold)"});
        });
        return au::Node{d};
    };
    auto travel_stage = demo_group({demo_prop_label("travel_distance is auto-calibrated on first layout to main-axis "
                                                    "size: drag 160dp card vs 300dp card, labels update on dismiss"),
                                    au::Text{au::TextProps().set_content(*small_result)},
                                    make_demo_card(160.0F, "160dp wide card", pal::AURORA_PRIMARY_SOFT, small_result),
                                    au::Text{au::TextProps().set_content(*large_result)},
                                    make_demo_card(300.0F, "300dp wide card", pal::AURORA_OK, large_result)},
                                   4.0F);

    // 3 Linkages 3: todo list compaction with remaining count.
    auto remaining = std::make_shared<au::State<int>>(3);
    auto remaining_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"remaining todos: 3"});
    auto visible0 = std::make_shared<au::State<bool>>(true);
    auto visible1 = std::make_shared<au::State<bool>>(true);
    auto visible2 = std::make_shared<au::State<bool>>(true);
    auto make_todo = [remaining, remaining_label](const std::string &text, const std::shared_ptr<au::State<bool>> &vis,
                                                  au::Color fill) -> au::Node {
        auto d = std::make_shared<au::Dismissible>(au::Node{au::Text{text}}, au::DragAxis::Horizontal);
        d->set_modifier(au::Modifier{}.size(280.0F, 36.0F).background(fill));
        d->on_dismissed([remaining, remaining_label, vis]() -> void {
            vis->set(false);
            remaining->set(std::max(0, remaining->get() - 1));
            remaining_label->set(au::LocalizedString{"remaining todos: " + std::to_string(remaining->get())});
        });
        return au::Show{*vis, au::Node{d}};
    };
    au::Column todo_col{make_todo("todo 1: swipe right to dismiss", visible0, pal::AURORA_PRIMARY_SOFT),
                        make_todo("todo 2: swipe right to dismiss", visible1, pal::AURORA_OK),
                        make_todo("todo 3: swipe right to dismiss", visible2, pal::AURORA_ACCENT)};
    auto remount_todos = std::make_shared<au::State<bool>>(true);
    auto reset_todos = std::make_shared<au::Button>(au::ButtonProps().set_label("reset todo list"));
    reset_todos->on_click = [remount_todos, visible0, visible1, visible2, remaining, remaining_label]() -> void {
        visible0->set(true);
        visible1->set(true);
        visible2->set(true);
        remaining->set(3);
        remaining_label->set(au::LocalizedString{"remaining todos: 3"});
        remount_todos->set(false);
        remount_todos->set(true);
    };
    auto todo_stage =
        demo_group({demo_prop_label("list compaction: custom callback hides the row and decrements remaining count; "
                                    "subsequent rows move up; below-threshold release springs back"),
                    au::Row{au::Node{reset_todos}, au::Text{au::TextProps().set_content(*remaining_label)}},
                    au::Show{*remount_todos, au::Node{std::move(todo_col)}}},
                   5.0F);

    au::Node linkages_body = demo_group({std::move(axis_stage), std::move(travel_stage), std::move(todo_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Dismissible · Aurora Demo", 520.0F, 420.0F, "dismissible");
}
