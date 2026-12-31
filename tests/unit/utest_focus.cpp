/// 测试类型: unit
/// 目标单元: include/aurora/event/focus.h
/// 测试说明: FocusManager 的 set_focus/request_focus/clear 与获失焦通知、on_change 回调新旧对、Tab 序按 tabIndex
/// 稳定排序前进后退循环、跳过隐藏与不可聚焦控件、停点分级默认（容器/展示件让位、有输入语义者入序）、
/// 无根/无候选失败、方向键几何导航与 current_focus_manager 槽位配对

#include <memory>
#include <utility>
#include <vector>

#include "aurora/event/focus.h"
#include "aurora/modifier/modifier.h"
#include "aurora/widget/button.h"
#include "aurora/widget/containers.h"
#include "aurora/widget/dialog.h"
#include "aurora/widget/divider.h"
#include "aurora/widget/spacer.h"
#include "aurora/widget/text.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_focus {

namespace m = aurora::testing::matchers;

namespace {

class FocusProbe final : public LeafWidget {
  public:
    int gained = 0;
    int lost = 0;

    auto type_name() const -> const char * override { return "FocusProbe"; }

    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        size_ = c.constrain(Size{.width = 10.0F, .height = 10.0F});
        return size_;
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}

    auto on_focus_change(bool focused) -> void override {
        if (focused) {
            ++gained;
        } else {
            ++lost;
        }
        Widget::on_focus_change(focused);
    }
};

class FocusRow final : public Container {
  public:
    auto type_name() const -> const char * override { return "FocusRow"; }

    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        size_ = c.constrain(Size{.width = 100.0F, .height = 100.0F});
        return size_;
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
};

/// 认领 Tab 的布局容器：用来验证 has_input_semantics() 把 wants_tab_keys() 计入输入语义。
class TabClaimRow final : public Container {
  public:
    bool tab_claim = false;

    auto type_name() const -> const char * override { return "TabClaimRow"; }

    [[nodiscard]] auto wants_tab_keys() const -> bool override { return tab_claim; }

    /// has_input_semantics() 是 protected，按仓规不改访问区，故在派生类开一个转发面供用例断言。
    [[nodiscard]] auto input_semantics() const -> bool { return has_input_semantics(); }

    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        size_ = c.constrain(Size{.width = 100.0F, .height = 100.0F});
        return size_;
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
};

/// 构造带 n 个探针子控件的根行；根自身不可聚焦，候选集恰为全部探针。
auto make_row(int kids) -> std::pair<std::shared_ptr<FocusRow>, std::vector<std::shared_ptr<FocusProbe>>> {
    auto row = std::make_shared<FocusRow>();
    row->set_focusable(false);
    std::vector<std::shared_ptr<FocusProbe>> probes;
    probes.reserve(static_cast<std::size_t>(kids));
    for (int i = 0; i < kids; ++i) {
        auto probe = std::make_shared<FocusProbe>();
        row->add(Node{probe});
        probes.push_back(std::move(probe));
    }
    return {row, probes};
}

}  // namespace

AURORA_TEST_CASE(set_focus_request_and_clear_notify) {
    auto [row, probes] = make_row(2);
    FocusManager fm;
    fm.set_root(row.get());
    FocusProbe &a = *probes[0];
    FocusProbe &b = *probes[1];

    AURORA_TEST_CHECK(fm.focused() == nullptr);
    AURORA_TEST_CHECK_FALSE(fm.has_focus(&a));

    fm.set_focus(&a);
    AURORA_TEST_CHECK(fm.focused() == &a);
    AURORA_TEST_CHECK_TRUE(fm.has_focus(&a));
    AURORA_TEST_CHECK_TRUE(a.is_focused());
    AURORA_TEST_CHECK_EQ(a.gained, 1);
    AURORA_TEST_CHECK_EQ(a.lost, 0);

    // 重复 set_focus 同一控件：无重复通知
    fm.set_focus(&a);
    AURORA_TEST_CHECK_EQ(a.gained, 1);
    AURORA_TEST_CHECK_EQ(a.lost, 0);

    fm.request_focus(&b);
    AURORA_TEST_CHECK(fm.focused() == &b);
    AURORA_TEST_CHECK_EQ(a.lost, 1);
    AURORA_TEST_CHECK_FALSE(a.is_focused());
    AURORA_TEST_CHECK_EQ(b.gained, 1);

    fm.clear();
    AURORA_TEST_CHECK(fm.focused() == nullptr);
    AURORA_TEST_CHECK_EQ(b.lost, 1);
    AURORA_TEST_CHECK_FALSE(fm.has_focus(&b));
}

AURORA_TEST_CASE(on_change_callback_receives_old_and_new) {
    auto [row, probes] = make_row(2);
    FocusManager fm;
    fm.set_root(row.get());

    std::vector<std::pair<Widget *, Widget *>> transitions;
    fm.set_on_change([&transitions](Widget *old_w, Widget *new_w) -> void { transitions.emplace_back(old_w, new_w); });

    fm.set_focus(probes[0].get());
    fm.set_focus(probes[1].get());
    fm.clear();

    AURORA_TEST_REQUIRE_THAT(transitions, m::size_is(3));
    AURORA_TEST_CHECK(transitions[0].first == nullptr);
    AURORA_TEST_CHECK(transitions[0].second == probes[0].get());
    AURORA_TEST_CHECK(transitions[1].first == probes[0].get());
    AURORA_TEST_CHECK(transitions[1].second == probes[1].get());
    AURORA_TEST_CHECK(transitions[2].first == probes[1].get());
    AURORA_TEST_CHECK(transitions[2].second == nullptr);
}

AURORA_TEST_CASE(move_focus_cycles_forward_and_backward_by_tab_index) {
    auto [row, probes] = make_row(3);
    probes[0]->set_tab_index(1);
    probes[1]->set_tab_index(0);
    probes[2]->set_tab_index(1);

    FocusManager fm;
    fm.set_root(row.get());

    // 候选按 (tabIndex, 遍历序) 稳定排序：[probes[1](0), probes[0](1), probes[2](1)]
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[1].get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[0].get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[2].get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[1].get());  // 循环回绕

    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Backward));
    AURORA_TEST_CHECK(fm.focused() == probes[2].get());
}

AURORA_TEST_CASE(move_focus_skips_hidden_and_unfocusable_widgets) {
    auto [row, probes] = make_row(3);
    probes[1]->set_show(false);  // 隐藏控件不参与焦点序
    probes[2]->set_focusable(false);  // 不可聚焦控件不参与

    FocusManager fm;
    fm.set_root(row.get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[0].get());

    // 全部不可聚焦（含根）→ 无候选，移动失败且焦点保持
    probes[0]->set_focusable(false);
    AURORA_TEST_CHECK_FALSE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK(fm.focused() == probes[0].get());
}

AURORA_TEST_CASE(move_focus_fails_without_root_or_candidates) {
    FocusManager fm;
    AURORA_TEST_CHECK_FALSE(fm.move_focus(FocusDirection::Forward));  // 未设置根

    auto [row, probes] = make_row(0);
    AURORA_TEST_CHECK_TRUE(probes.empty());
    fm.set_root(row.get());
    AURORA_TEST_CHECK_FALSE(fm.move_focus(FocusDirection::Backward));  // 树内无可聚焦控件
    AURORA_TEST_CHECK(fm.focused() == nullptr);
}

AURORA_TEST_CASE(directional_move_focus_uses_focus_bounds) {
    auto [row, probes] = make_row(3);
    const std::vector<Rect> boxes = {
        Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 10.0F, .height = 10.0F}},
        Rect{.origin = Point{.x = 20.0F, .y = 0.0F}, .size = Size{.width = 10.0F, .height = 10.0F}},
        Rect{.origin = Point{.x = 40.0F, .y = 0.0F}, .size = Size{.width = 10.0F, .height = 10.0F}},
    };
    for (std::size_t i = 0; i < probes.size(); ++i) {
        probes[i]->set_focus_bounds(boxes[i]);
    }

    FocusManager fm;
    fm.set_root(row.get());
    fm.set_focus(probes[1].get());  // 中间

    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Right));
    AURORA_TEST_CHECK(fm.focused() == probes[2].get());

    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Left));
    AURORA_TEST_CHECK(fm.focused() == probes[1].get());

    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Left));
    AURORA_TEST_CHECK(fm.focused() == probes[0].get());

    // 同一水平线上没有上方候选：移动失败且焦点保持
    AURORA_TEST_CHECK_FALSE(fm.move_focus(FocusDirection::Up));
    AURORA_TEST_CHECK(fm.focused() == probes[0].get());
}

AURORA_TEST_CASE(widget_request_focus_uses_current_manager_slot) {
    auto [row, probes] = make_row(1);
    FocusProbe &probe = *probes[0];

    set_current_focus_manager(nullptr);
    AURORA_TEST_CHECK(current_focus_manager() == nullptr);
    probe.request_focus();  // 无管理器：静默 no-op

    FocusManager fm;
    set_current_focus_manager(&fm);
    probe.request_focus();
    AURORA_TEST_CHECK(fm.focused() == &probe);
    AURORA_TEST_CHECK_EQ(probe.gained, 1);

    set_current_focus_manager(nullptr);  // 复原槽位，避免泄漏到后续用例
    AURORA_TEST_CHECK(current_focus_manager() == nullptr);
}

AURORA_TEST_CASE(push_scope_traps_tab_and_restores_focus_on_pop) {
    auto tree = make_row(2);
    FocusManager fm;
    fm.set_root(tree.first.get());

    fm.request_focus(tree.second[0].get());
    AURORA_TEST_REQUIRE_TRUE(fm.has_focus(tree.second[0].get()));

    // 作用域只含 probes[1]：压栈即把焦点移入；Tab 前后循环都不逃出
    fm.push_scope(tree.second[1].get());
    AURORA_TEST_CHECK_EQ(fm.scope_depth(), 1);
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[1].get()));
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[1].get()));  // scope 内回卷
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Backward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[1].get()));

    // 弹栈恢复打开前焦点
    fm.pop_scope();
    AURORA_TEST_CHECK_EQ(fm.scope_depth(), 0);
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[0].get()));
}

AURORA_TEST_CASE(scope_limits_candidates_to_subtree) {
    // 根行: [p0, inner(row){p1, p2}]，scope = inner → 候选 {p1, p2}，循环不外泄到 p0
    auto root = std::make_shared<FocusRow>();
    root->set_focusable(false);
    auto p0 = std::make_shared<FocusProbe>();
    auto inner = std::make_shared<FocusRow>();
    inner->set_focusable(false);
    auto p1 = std::make_shared<FocusProbe>();
    auto p2 = std::make_shared<FocusProbe>();
    inner->add(Node{p1});
    inner->add(Node{p2});
    root->add(Node{p0});
    root->add(Node{inner});

    FocusManager fm;
    fm.set_root(root.get());
    fm.request_focus(p0.get());

    fm.push_scope(inner.get());
    AURORA_TEST_CHECK_TRUE(fm.has_focus(p1.get()));  // 自动移入 scope 内首个
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(p2.get()));
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(p1.get()));  // 回卷，不逃到 p0
    fm.pop_scope();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(p0.get()));
}

AURORA_TEST_CASE(nested_scopes_restore_in_reverse_order) {
    auto tree = make_row(3);
    FocusManager fm;
    fm.set_root(tree.first.get());
    fm.request_focus(tree.second[0].get());

    fm.push_scope(tree.second[1].get());  // 层 1 → 焦点 p1
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[1].get()));
    fm.push_scope(tree.second[2].get());  // 层 2 → 焦点 p2
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[2].get()));
    AURORA_TEST_CHECK_EQ(fm.scope_depth(), 2);

    fm.pop_scope();  // 恢复层 2 压入前的焦点（p1）
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[1].get()));
    fm.pop_scope();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[0].get()));
    AURORA_TEST_CHECK_EQ(fm.scope_depth(), 0);
}

AURORA_TEST_CASE(layout_and_display_widgets_are_not_tab_stops_by_default) {
    // 分级默认（§4.2）：基类默认可入序，纯布局容器与纯展示件覆写为「有输入语义才入序」。
    auto label = std::make_shared<Text>("label");
    auto inner = std::make_shared<Row>();
    auto rule = std::make_shared<Divider>();
    auto gapper = std::make_shared<Spacer>();
    Column const col{Node{label}, Node{inner}, Node{rule}, Node{gapper}};

    AURORA_TEST_CHECK_FALSE(col.wants_focus());
    AURORA_TEST_CHECK_FALSE(label->wants_focus());
    AURORA_TEST_CHECK_FALSE(inner->wants_focus());
    AURORA_TEST_CHECK_FALSE(rule->wants_focus());
    AURORA_TEST_CHECK_FALSE(gapper->wants_focus());

    // 基类默认仍是 true：自定义叶控件与交互控件不需任何声明即可 Tab 到。
    FocusProbe const probe;
    Button const btn{"Go"};
    AURORA_TEST_CHECK_TRUE(probe.wants_focus());
    AURORA_TEST_CHECK_TRUE(btn.wants_focus());
}

AURORA_TEST_CASE(input_semantics_on_a_container_put_it_back_in_the_order) {
    Column col{};
    AURORA_TEST_CHECK_FALSE(col.wants_focus());  // 裸容器不是停点

    // 挂上点击即回到焦点序：谓词动态求值，不按类型一刀切。
    col.set_modifier(Modifier{}.clickable([]() -> void {}));
    AURORA_TEST_CHECK_TRUE(col.wants_focus());

    // 宿主否决位一票否决，优先于输入语义。
    col.set_focusable(false);
    AURORA_TEST_CHECK_FALSE(col.focusable());
}

// 认领 Tab 的控件即重新成为 Tab 停点：has_input_semantics() 必须把 wants_tab_keys() 计入。
// 漏并这一位的后果是「覆写者被当成纯展示件」——它能收到 Tab，却因不在焦点序里而永远拿不到焦点。
AURORA_TEST_CASE(tab_key_opt_in_counts_as_input_semantics) {
    TabClaimRow row{};
    AURORA_TEST_CHECK_FALSE(row.wants_focus());  // 纯布局容器默认不是停点
    AURORA_TEST_CHECK_FALSE(row.wants_tab_keys());

    row.tab_claim = true;
    AURORA_TEST_CHECK_TRUE(row.wants_tab_keys());
    AURORA_TEST_CHECK_TRUE(row.input_semantics());
    AURORA_TEST_CHECK_TRUE(row.wants_focus());
}

AURORA_TEST_CASE(tab_cycle_hits_only_interactive_controls) {
    // 载体同形：Column{ Text, Row{ Button, Button }, Spacer }。默认停点集合恰为两个按钮，
    // 无需宿主逐个 set_focusable(false)（改默认值前该树是 6 个停点）。
    auto a = std::make_shared<Button>("A");
    auto b = std::make_shared<Button>("B");
    auto inner = std::make_shared<Row>(std::vector<Node>{Node{a}, Node{b}});
    auto label = std::make_shared<Text>("label");
    Column root{std::vector<Node>{Node{label}, Node{inner}, Node{Spacer{}}}};

    FocusManager fm;
    fm.set_root(&root);

    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.focused() == a.get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.focused() == b.get());
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.focused() == a.get());  // 一轮两停点，无容器/文本混入
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Backward));
    AURORA_TEST_CHECK_TRUE(fm.focused() == b.get());
}

AURORA_TEST_CASE(dialog_show_traps_focus_and_close_restores) {
    auto tree = make_row(1);
    auto dialog = std::make_shared<Dialog>();
    dialog->set_focusable(false);
    auto inner = std::make_shared<FocusProbe>();
    dialog->set_content(Node{inner});
    tree.first->add(Node{dialog});

    FocusManager fm;
    fm.set_root(tree.first.get());
    fm.request_focus(tree.second[0].get());

    set_current_focus_manager(&fm);  // 模拟派发上下文（show/close 从事件回调内调用）
    dialog->show();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(inner.get()));  // 焦点自动移入弹层
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(inner.get()));  // Tab 不逃出弹层
    dialog->close();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(tree.second[0].get()));  // 关闭恢复打开前焦点
    AURORA_TEST_CHECK_EQ(fm.scope_depth(), 0);
    set_current_focus_manager(nullptr);  // 复原槽位
}

AURORA_TEST_CASE(scope_entry_focus_is_quiet_and_restore_preserves_arrival) {
    auto [row, probes] = make_row(2);
    FocusManager fm;
    fm.set_root(row.get());

    // 鼠标打开弹层：触发控件按 Pointer 获焦（无环），push_scope 入口落点按 ScopeEntry 送达（无环）。
    fm.set_focus(probes[0].get(), FocusDirection::Forward, FocusArrival::Pointer);
    AURORA_TEST_REQUIRE_FALSE(probes[0]->focus_ring_shown());
    fm.push_scope(probes[1].get());
    AURORA_TEST_CHECK_TRUE(fm.has_focus(probes[1].get()));
    AURORA_TEST_CHECK(probes[1]->focus_arrival() == FocusArrival::ScopeEntry);
    AURORA_TEST_CHECK_FALSE(probes[1]->focus_ring_shown());

    // 键盘首导航：ScopeEntry → Keyboard，焦点环出现（单候选回卷到自身）。
    AURORA_TEST_REQUIRE_TRUE(fm.move_focus(FocusDirection::Forward));
    AURORA_TEST_CHECK_TRUE(fm.has_focus(probes[1].get()));
    AURORA_TEST_CHECK(probes[1]->focus_arrival() == FocusArrival::Keyboard);
    AURORA_TEST_CHECK_TRUE(probes[1]->focus_ring_shown());

    // 关闭弹层：恢复打开前焦点并沿用其 Pointer 到达方式（不在触发控件上凭空留环）。
    fm.pop_scope();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(probes[0].get()));
    AURORA_TEST_CHECK(probes[0]->focus_arrival() == FocusArrival::Pointer);
    AURORA_TEST_CHECK_FALSE(probes[0]->focus_ring_shown());

    // 键盘链路：打开前焦点是 Keyboard，关闭恢复后环保持。
    fm.set_focus(probes[0].get(), FocusDirection::Forward, FocusArrival::Keyboard);
    fm.push_scope(probes[1].get());
    fm.pop_scope();
    AURORA_TEST_CHECK_TRUE(fm.has_focus(probes[0].get()));
    AURORA_TEST_CHECK(probes[0]->focus_arrival() == FocusArrival::Keyboard);
    AURORA_TEST_CHECK_TRUE(probes[0]->focus_ring_shown());
}

}  // namespace aurora::test_cases::utest_focus
