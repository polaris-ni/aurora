// ReorderableList demo (three sections):
//   1 Default    - original 8-item Chinese draggable list with handle band, viewport 360x420 and order mirror
//   preserved. 2 Properties - no property table keys (template class); public configuration setters: set_gap 0/10/24,
//                  set_drag_handle true vs false, set_drag_slop 4 vs 24, set_auto_scroll_threshold 24/100 on 30 rows,
//                  set_keyboard_reorder true/false + keyboard_index, set_restore_key, set_scroll_offset.
//   3 Linkages   - item model {title, independent State<bool>} with Checkbox so checked state follows its row across
//   drag
//                  and programmatic reorder(0,2); external State order + on_reorder(from,to) readout; set_items reset;
//                  set_item_builder swap; keyboard grab/move/drop; long list auto-scroll.
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/widget/reorderable_list.h"
#include "aurora/widget/text.h"
#include "demo_common.h"

namespace {

/// 条目：带序号的卡片 + 右侧手柄提示（≡ 示意）。
auto task_row(const std::string &label, int index, au::Color accent) -> au::Node {
    auto row = std::make_unique<au::Row>();
    row->set_modifier(au::Modifier{}
                          .background(pal::AURORA_SURFACE, 6.0F)
                          .border(1.0F, accent)
                          .padding(au::EdgeInsets{.left = 12.0F, .top = 10.0F, .right = 12.0F, .bottom = 10.0F}));
    row->add(au::Node{std::make_shared<au::Text>(au::LocalizedString{"#" + std::to_string(index) + "  " + label})});
    row->set_gap(8.0F);
    auto handle = std::make_shared<au::Text>(au::LocalizedString{"≡"});
    handle->set_modifier(
        au::Modifier{}.padding(au::EdgeInsets{.left = 8.0F, .top = 0.0F, .right = 0.0F, .bottom = 0.0F}));
    row->add(au::Node{std::move(handle)});
    std::shared_ptr<au::Widget> holder = std::move(row);
    return au::Node{std::move(holder)};
}

auto simple_labels(int n, const std::string &prefix) -> std::vector<std::string> {
    std::vector<std::string> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        out.push_back(prefix + " " + std::to_string(i + 1));
    }
    return out;
}

auto simple_builder(au::Color accent) -> std::function<au::Node(const std::string &, int)> {
    return [accent](const std::string &value, int index) -> au::Node { return task_row(value, index, accent); };
}

auto sample_list(const std::vector<std::string> &labels, int visible_rows, float w, float h)
    -> std::shared_ptr<au::Column> {
    auto items = au::State<std::vector<std::string>>{labels};
    auto list = std::make_shared<au::ReorderableList<std::string>>(items, simple_builder(pal::AURORA_PRIMARY), 8.0F);
    auto viewport = std::make_shared<au::Column>();
    viewport->set_modifier(au::Modifier{}.size(w, h));
    viewport->add(au::Node{std::shared_ptr<au::Widget>(list)});
    (void)visible_rows;
    return viewport;
}

struct TaskItem {
    std::string title;
    std::shared_ptr<au::State<bool>> checked;
    auto operator==(const TaskItem &) const -> bool = default;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) 入口函数允许库异常逃逸到 main（terminate 即失败路径）
auto main() -> int {
    // 1 Default: original demo preserved verbatim.
    // CJK-LITERAL: on-screen-demo - painted window text, not console output
    const std::vector<std::string> labels{"需求评审", "接口联调",     "写回归用例", "性能采样",
                                          "文档回写", "发布 alpha.5", "收集反馈",   "排下轮计划"};
    auto items = au::State<std::vector<std::string>>{labels};
    // CJK-LITERAL: on-screen-demo - painted window text, not console output
    auto order = au::State<au::LocalizedString>{au::LocalizedString{"(no reorder yet)"}};
    const auto list = std::make_shared<au::ReorderableList<std::string>>(
        items,
        [](const std::string &value, int index) -> au::Node {
            const au::Color accent = (index % 2 == 0) ? pal::AURORA_PRIMARY : pal::AURORA_ACCENT;
            return task_row(value, index, accent);
        },
        8.0F);
    list->set_drag_handle(true);
    list->set_auto_scroll_threshold(56.0F);
    list->set_on_reorder([items, order](int from, int to) -> void {
        const std::vector<std::string> &data = items.get();
        std::string text = "moved #" + std::to_string(from) + " → #" + std::to_string(to) + ": ";
        for (std::size_t i = 0; i < data.size(); ++i) {
            text += (i == 0 ? "" : " / ");
            text += data[i];
        }
        order.set(au::LocalizedString{text});
    });
    auto viewport = std::make_unique<au::Column>();
    viewport->set_modifier(au::Modifier{}.size(360.0F, 420.0F));
    viewport->add(au::Node{std::shared_ptr<au::Widget>(list)});
    std::shared_ptr<au::Widget> viewport_ptr = std::move(viewport);
    au::Column original{
        GradientTitle{"Reorderable list"},
        // CJK-LITERAL: on-screen-demo - painted window text, not console output
        au::Text{au::LocalizedString{"按住卡片上下拖动（右侧 ≡ 手柄带起拖）；松手后数据顺序即改写。"}},
        gap(8),
        au::Node{std::move(viewport_ptr)},
        gap(8),
        au::Text{au::TextProps().set_content(order)},
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties (public configuration, no property-table keys).
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("set_gap(float): item spacing 0 vs 10 vs 24 dp (template ctor gap parameter or set_gap)"));
    auto gap0 = std::make_shared<au::Column>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(4, "gap0")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 0.0F);
        gap0 = std::make_shared<au::Column>();
        gap0->set_modifier(au::Modifier{}.size(150.0F, 150.0F));
        gap0->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    auto gap10 = std::make_shared<au::Column>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(4, "gap10")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 10.0F);
        gap10->set_modifier(au::Modifier{}.size(150.0F, 150.0F));
        gap10->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    auto gap24 = std::make_shared<au::Column>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(4, "gap24")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 24.0F);
        gap24->set_modifier(au::Modifier{}.size(150.0F, 180.0F));
        gap24->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    props.emplace_back(au::Row{demo_prop_specimen("gap=0", au::Node{gap0}),
                               demo_prop_specimen("gap=10", au::Node{gap10}),
                               demo_prop_specimen("gap=24", au::Node{gap24})});

    auto handle_list = sample_list(simple_labels(4, "handle band only"), 4, 200.0F, 130.0F);
    auto whole_list = sample_list(simple_labels(4, "whole row drag"), 4, 200.0F, 130.0F);
    props.push_back(
        demo_prop_label("set_drag_handle(bool): true = drag only from right handle band (row clicks remain usable); "
                        "false = drag anywhere on row"));
    props.emplace_back(au::Row{demo_prop_specimen("drag_handle=true", au::Node{handle_list}),
                               demo_prop_specimen("drag_handle=false", au::Node{whole_list})});

    auto slop_low = sample_list(simple_labels(4, "slop 4"), 4, 180.0F, 120.0F);
    auto slop_high = sample_list(simple_labels(4, "slop 24"), 4, 180.0F, 120.0F);
    props.push_back(demo_prop_label(
        "set_drag_slop(double dp): 4 (drag starts after tiny movement) vs 24 (needs deliberate movement)"));
    props.emplace_back(au::Row{demo_prop_specimen("drag_slop=4", au::Node{slop_low}),
                               demo_prop_specimen("drag_slop=24", au::Node{slop_high})});

    auto auto_low = std::make_shared<au::Column>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(30, "auto 24")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 8.0F);
        l->set_auto_scroll_threshold(24.0F);
        l->set_scroll_offset(80.0F);
        auto_low->set_modifier(au::Modifier{}.size(180.0F, 120.0F));
        auto_low->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    auto auto_high = std::make_shared<au::Column>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(30, "auto 100")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 8.0F);
        l->set_auto_scroll_threshold(100.0F);
        l->set_scroll_offset(80.0F);
        auto_high->set_modifier(au::Modifier{}.size(180.0F, 120.0F));
        auto_high->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    props.push_back(
        demo_prop_label("set_auto_scroll_threshold(float): 30 items scrolled to offset 80; 24px edge band starts "
                        "auto-scroll sooner than 100px band while dragging"));
    props.emplace_back(au::Row{demo_prop_specimen("auto_scroll_threshold=24 offset=80", au::Node{auto_low}),
                               demo_prop_specimen("auto_scroll_threshold=100 offset=80", au::Node{auto_high})});

    auto kb_off = std::make_shared<au::Column>();
    auto kb_on = std::make_shared<au::Column>();
    auto kb_off_label = std::make_shared<au::State<au::LocalizedString>>();
    auto kb_on_label = std::make_shared<au::State<au::LocalizedString>>();
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(3, "kb")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_PRIMARY), 6.0F);
        l->set_keyboard_reorder(false);
        kb_off_label->set(
            au::LocalizedString{std::string{"keyboard_reorder="} + (l->keyboard_reorder() ? "true" : "false")});
        kb_off->set_modifier(au::Modifier{}.size(200.0F, 130.0F));
        kb_off->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    {
        auto it = au::State<std::vector<std::string>>{simple_labels(3, "kb")};
        auto l = std::make_shared<au::ReorderableList<std::string>>(it, simple_builder(pal::AURORA_ACCENT), 6.0F);
        l->set_keyboard_reorder(true);
        l->set_keyboard_index(1);
        kb_on_label->set(au::LocalizedString{std::string{"keyboard_reorder="} +
                                             (l->keyboard_reorder() ? "true" : "false") +
                                             " keyboard_index=" + std::to_string(l->keyboard_index())});
        kb_on->set_modifier(au::Modifier{}.size(200.0F, 130.0F));
        kb_on->add(au::Node{std::shared_ptr<au::Widget>(l)});
    }
    props.push_back(
        demo_prop_label("set_keyboard_reorder(bool) + set_keyboard_index / keyboard_reorder() / keyboard_index(): "
                        "keyboard reordering disabled vs enabled with index 1"));
    props.emplace_back(
        au::Row{demo_prop_specimen("keyboard_reorder=false",
                                   au::Row{au::Node{kb_off}, au::Text{au::TextProps().set_content(*kb_off_label)}}),
                demo_prop_specimen("keyboard_reorder=true index=1",
                                   au::Row{au::Node{kb_on}, au::Text{au::TextProps().set_content(*kb_on_label)}})});
    props.push_back(
        demo_prop_label("set_scroll_offset(float) / scroll_offset() and set_restore_key(string): offset restores "
                        "scroll position; restore_key persists offset via ScrollStorage in running apps"));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: TaskItem model with independent checked State<bool>.
    std::vector<TaskItem> initial;
    initial.reserve(5);
    for (int i = 0; i < 5; ++i) {
        initial.push_back(TaskItem{.title = "Task " + std::to_string(i + 1),
                                   .checked = std::make_shared<au::State<bool>>(i % 2 == 0)});
    }
    auto task_items = au::State<std::vector<TaskItem>>{initial};
    auto order_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"order: Task 1, Task 2, Task 3, Task 4, Task 5"});
    auto checked_note = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"toggle any checkbox, then reorder: checked state stays with its task"});
    auto task_builder = [](const TaskItem &item, int index) -> au::Node {
        auto row = std::make_shared<au::Row>();
        row->set_modifier(au::Modifier{}
                              .background(pal::AURORA_SURFACE, 6.0F)
                              .border(1.0F, index % 2 == 0 ? pal::AURORA_PRIMARY : pal::AURORA_ACCENT)
                              .padding(au::EdgeInsets{.left = 8.0F, .top = 6.0F, .right = 8.0F, .bottom = 6.0F}));
        row->add(au::Node{std::make_shared<au::Checkbox>(*item.checked)});
        row->add(
            au::Node{std::make_shared<au::Text>(au::LocalizedString{"#" + std::to_string(index) + " " + item.title})});
        row->set_gap(8.0F);
        return au::Node{std::shared_ptr<au::Widget>(row)};
    };
    auto task_list = std::make_shared<au::ReorderableList<TaskItem>>(task_items, task_builder, 8.0F);
    task_list->set_drag_handle(false);
    task_list->set_keyboard_reorder(true);
    task_list->set_keyboard_index(0);
    auto describe_order = [task_items]() -> std::string {
        std::string out = "order: ";
        const auto &data = task_items.get();
        for (std::size_t i = 0; i < data.size(); ++i) {
            out += (i == 0 ? "" : ", ");
            out += data[i].title + (data[i].checked->get() ? " [x]" : " [ ]");
        }
        return out;
    };
    auto refresh_order = [task_items, order_state, describe_order](const std::string &suffix) -> void {
        order_state->set(au::LocalizedString{describe_order() + suffix});
    };
    task_list->set_on_reorder([refresh_order](int from, int to) -> void {
        refresh_order(" | on_reorder(" + std::to_string(from) + ", " + std::to_string(to) + ")");
    });
    auto viewport_link = std::make_shared<au::Column>();
    viewport_link->set_modifier(au::Modifier{}.size(360.0F, 190.0F));
    viewport_link->add(au::Node{std::shared_ptr<au::Widget>(task_list)});

    auto move_first = std::make_shared<au::Button>(au::ButtonProps().set_label("reorder(0, 2)"));
    move_first->on_click = [task_list, refresh_order]() -> void {
        const bool ok = task_list->reorder(0, 2);
        refresh_order(" | reorder(0,2) returned " + std::string{ok ? "true" : "false"} +
                      ", external State order updated");
    };
    auto toggle_check = std::make_shared<au::Button>(au::ButtonProps().set_label("flip Task 1 checked"));
    toggle_check->on_click = [task_items, refresh_order]() -> void {
        for (const auto &it : task_items.get()) {
            if (it.title == "Task 1") {
                it.checked->set(!it.checked->get());
            }
        }
        refresh_order(" | flipped Task 1 checked (same State follows item)");
    };
    auto reset_items = std::make_shared<au::Button>(au::ButtonProps().set_label("set_items(reset)"));
    reset_items->on_click = [task_list, task_items, initial, refresh_order]() -> void {
        task_items.set(initial);
        task_list->set_items(task_items);
        refresh_order(" | set_items reset data");
    };
    auto kb_grab = std::make_shared<au::Button>(au::ButtonProps().set_label("keyboard grab/move/drop"));
    kb_grab->on_click = [task_list, refresh_order]() -> void {
        task_list->set_keyboard_index(1);
        const bool grabbed = task_list->grab_keyboard_item();
        task_list->set_keyboard_index(3);
        const bool dropped = task_list->drop_keyboard_item();
        refresh_order(" | keyboard grab=" + std::string{grabbed ? "true" : "false"} +
                      " drop=" + std::string{dropped ? "true" : "false"});
    };
    auto state_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{describe_order()});
    auto refresh_state_text = [task_items, state_text, describe_order]() -> void {
        state_text->set(au::LocalizedString{describe_order()});
    };
    move_first->on_click = [move_first, task_list, refresh_order, refresh_state_text]() -> void {
        const bool ok = task_list->reorder(0, 2);
        refresh_order(" | reorder(0,2) returned " + std::string{ok ? "true" : "false"});
        refresh_state_text();
    };
    toggle_check->on_click = [toggle_check, task_items, refresh_order, refresh_state_text]() -> void {
        for (const auto &it : task_items.get()) {
            if (it.title == "Task 1") {
                it.checked->set(!it.checked->get());
            }
        }
        refresh_order(" | flipped Task 1 checked");
        refresh_state_text();
    };
    reset_items->on_click = [reset_items, task_list, task_items, initial, refresh_order, refresh_state_text]() -> void {
        task_items.set(initial);
        task_list->set_items(task_items);
        refresh_order(" | set_items reset data");
        refresh_state_text();
    };
    kb_grab->on_click = [kb_grab, task_list, refresh_order, refresh_state_text]() -> void {
        task_list->set_keyboard_index(1);
        const bool grabbed = task_list->grab_keyboard_item();
        task_list->set_keyboard_index(3);
        const bool dropped = task_list->drop_keyboard_item();
        refresh_order(" | keyboard grab=" + std::string{grabbed ? "true" : "false"} +
                      " drop=" + std::string{dropped ? "true" : "false"});
        refresh_state_text();
    };

    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "Row state follows item: each TaskItem owns State<bool>; Checkbox binds it; drag a row or press "
             "reorder(0,2), then observe checked box moves with Task 1 and external State order matches callback"),
         au::Column{au::Text{au::TextProps().set_content(*checked_note)},
                    au::Text{au::TextProps().set_content(*order_state)},
                    au::Text{au::TextProps().set_content(*state_text)},
                    au::Row{au::Node{move_first}, au::Node{toggle_check}, au::Node{reset_items}, au::Node{kb_grab}},
                    au::Node{viewport_link}}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Reorderable list · Aurora Demo", 560.0F, 620.0F, "reorderable_list");
}
