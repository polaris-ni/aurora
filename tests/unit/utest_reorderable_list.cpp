/// 测试类型: unit
/// 目标单元: include/aurora/widget/reorderable_list.h
/// 测试说明: 覆盖可拖拽重排列表的数据与几何内核——数据改写正确性（前移/后移/边界/单项/空表）、
///           可变行高 y 累计表、内建滚动的夹取与滚轮语义、restore_key 恢复与写回、
///           可见范围与命中索引换算、自绘滚动控件的缓存声明语义，以及键盘重排替代路径
///           （方向键光标 + 抓取/落位/取消 + 滚入视口 + 读屏播报 + i18n 键 + 开关让路）
/// 覆盖说明: 拖拽识别 / 让位 / 落位动画 / 近边缘 auto-scroll（触发带缺省取共享常量
///           AURORA_AUTO_SCROLL_THRESHOLD_DP，与跨进程系统拖放同一手感）见同文件后续用例；
///           应用内全局时间缩放对自驱路径的作用面见文末三枚用例（落位弹簧吃折算 dt 帧数折半 /
///           冻结停帧不请求重绘 / 自动滚边增量不随倍率变化的反向例外）；
///           落位弹簧收口到公共 SpringAnimation 后的符号级核对与「写位移不触发重建」两枚用例收尾

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/app/scroll_storage.h"
#include "aurora/core/accessibility.h"
#include "aurora/event/dispatcher.h"
#include "aurora/event/event.h"
#include "aurora/event/focus.h"
#include "aurora/event/keycode.h"
#include "aurora/i18n/message_catalog.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/widget/reorderable_list.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"
#include "support/animation_fixture.h"
#include "support/paths.h"

namespace aurora::test_cases::utest_reorderable_list {
using aurora::testing::require_field;

namespace {

auto bounded(float w, float h) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = w, .height = h}};
}

/// 无障碍设置的用例级守卫：`reduce_motion` 是进程级全局，用例结束必须还原。
class ScopedAccessibility {
  public:
    explicit ScopedAccessibility(AccessibilitySettings s) : saved_(current_accessibility_settings()) {
        set_accessibility_settings(s);
    }
    ~ScopedAccessibility() { set_accessibility_settings(saved_); }
    ScopedAccessibility(const ScopedAccessibility &) = delete;
    auto operator=(const ScopedAccessibility &) -> ScopedAccessibility & = delete;
    ScopedAccessibility(ScopedAccessibility &&) = delete;
    auto operator=(ScopedAccessibility &&) -> ScopedAccessibility & = delete;

  private:
    AccessibilitySettings saved_;
};

/// 以 16ms 步进驱动 tick 直到落位动画结束（上限 200 帧 ≈ 3.2s 虚拟时间）。
/// @return 结束时刻（供后续 tick 继续使用同一条虚拟时间轴）
auto drive_until_settled(ReorderableList<int> &list, std::chrono::steady_clock::time_point now, int max_ticks = 200)
    -> std::chrono::steady_clock::time_point {
    for (int i = 0; i < max_ticks; ++i) {
        if (!list.is_settling()) {
            break;
        }
        now += std::chrono::milliseconds(16);
        list.tick(now);
    }
    return now;
}

/// 指针事件（走真实派发器：全局坐标 → 命中链 → 本地坐标本地化）。
auto mouse(MouseAction action, float x, float y) -> MouseEvent {
    MouseEvent e;
    e.action = action;
    e.button = MouseButton::Left;
    e.position = Point{.x = x, .y = y};
    return e;
}

/// 命中链中是否包含指定控件（链的层次顺序不作为断言目标）。
auto chain_hits(const std::vector<HitNode> &chain, const Widget *w) -> bool {
    return std::ranges::any_of(chain, [w](const HitNode &n) { return n.ptr == w; });
}

/// 读取仓库根下的文本文件。读不到即**致命**失败而非跳过：符号级核对一旦静默空转，
/// 删掉被测符号也不会转红（照 utest_gesture 的口径）。
auto read_repo_text(const char *relative) -> std::string {
    const std::string path = aurora::testing::paths::under_repo(relative);
    std::ifstream in{path, std::ios::binary};
    AURORA_TEST_REQUIRE_MSG(in.good(), "source text must be readable: " + path);
    std::ostringstream sink;
    sink << in.rdbuf();
    return sink.str();
}

/// 截出 reorderable_list.h 里 ReorderableList 的类体：自 `class ReorderableList` 起，到其后
/// 首个**顶格** `};` 止（类内嵌套类型的收尾带缩进，故顶格 `};` 即本类终点）。
auto reorderable_list_class_body() -> std::string {
    const std::string text = read_repo_text("include/aurora/widget/reorderable_list.h");
    const std::size_t begin = text.find("class ReorderableList");
    const std::size_t end = begin == std::string::npos ? std::string::npos : text.find("\n};", begin);
    AURORA_TEST_REQUIRE_MSG(begin != std::string::npos && end != std::string::npos,
                            "reorderable_list.h must declare the ReorderableList class body");
    return text.substr(begin, end - begin);
}

/// 类体内是否出现某片段（文本粒度：声明与注释同样计入，故负向项只挑「只有实现才会写」的符号）。
auto class_body_has(const std::string &body, std::string_view needle) -> bool {
    return body.find(needle) != std::string::npos;
}

/// 便捷派发：`dispatch` 取非 const 引用，故在函数内建栈上事件（临时值无法绑定）。
template <typename T>
auto send(T &root, MouseAction action, float x, float y) -> bool {
    MouseEvent e = mouse(action, x, y);
    return EventDispatcher::dispatch(root, e, nullptr);
}

/// 固定高度哑控件：让行高可精确预期（不依赖文本测量）。
/// 覆写 `on_hit_test` 使其成为可命中的叶控件（默认叶控件返回 nullptr，命中链会跳过它）。
class FixedBox final : public Widget {
  public:
    FixedBox(float w, float h) : w_(w), h_(h) {}

    [[nodiscard]] auto type_name() const -> const char * override { return "FixedBox"; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = w_, .height = h_});
    }
    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
    auto on_hit_test(const Point & /*local*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/)
        -> Widget * override {
        return this;
    }

  private:
    float w_;
    float h_;
};

/// 可点击条目：入命中链（`wants_click`）且消费指针事件（列表因此在条目正文上收不到 Press）。
class ClickBox final : public Widget {
  public:
    ClickBox(float h) : h_(h) {}

    [[nodiscard]] auto type_name() const -> const char * override { return "ClickBox"; }
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = 100.0F, .height = h_});
    }
    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
    auto on_hit_test(const Point & /*local*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/)
        -> Widget * override {
        return this;
    }

  private:
    float h_;
};

/// 行高表驱动的条目构造器：第 i 项高度 = heights[i]（越界用最后一项）。
/// @param heights 逐项高度表（越界取最后一项）。
/// @param clickable 条目是否自带点击（消费指针事件）——真实列表的常见形态。
auto make_builder(const std::vector<float> &heights, bool clickable = false) -> ReorderableList<int>::ItemBuilder {
    // 返回的条目构造器转入 std::function（ItemBuilder），本检查对可调用对象一律判「不应抛出」；
    // 构造器体内只建控件，抛出即宿主/用例失败，不在回调层面捕获。
    // NOLINTNEXTLINE(bugprone-exception-escape)
    return [heights, clickable](const int &, int index) -> Node {
        const std::size_t i = std::min(static_cast<std::size_t>(index), heights.size() - 1);
        if (clickable) {
            return Node{std::make_shared<ClickBox>(heights[i])};
        }
        return Node{std::make_shared<FixedBox>(100.0F, heights[i])};
    };
}

auto make_items(std::vector<int> values) -> State<std::vector<int>> {
    return State<std::vector<int>>{std::move(values)};
}

/// 用例隔离：注册表是进程级单例。
auto reset_storage() -> ScrollStorage & {
    auto &storage = ScrollStorage::instance();
    storage.clear_all();
    return storage;
}

/// 播报记录守卫：安装无障碍事件处理器收集 `Announcement` 文本，用例结束还原（处理器是进程级单槽）。
class ScopedAnnouncements {
  public:
    ScopedAnnouncements() : saved_(current_accessibility_event_handler()) {
        set_accessibility_event_handler([this](const AccessibilityEvent &e) -> void {
            if (e.kind == AccessibilityEventKind::Announcement) {
                texts.push_back(e.announcement_text);
            }
        });
    }
    ~ScopedAnnouncements() { set_accessibility_event_handler(saved_); }
    ScopedAnnouncements(const ScopedAnnouncements &) = delete;
    auto operator=(const ScopedAnnouncements &) -> ScopedAnnouncements & = delete;
    ScopedAnnouncements(ScopedAnnouncements &&) = delete;
    auto operator=(ScopedAnnouncements &&) -> ScopedAnnouncements & = delete;

    /// @brief 播报历史里是否出现过含 `needle` 的一条。
    [[nodiscard]] auto contains(const std::string &needle) const -> bool {
        return std::ranges::any_of(texts, [&](const std::string &t) { return t.find(needle) != std::string::npos; });
    }

    std::vector<std::string> texts;  ///< 按发生顺序收集的播报文本

  private:
    AccessibilityEventHandler saved_;
};

/// 键盘事件（走真实派发器：快捷键匹配 → 控件优先钩子 → 焦点路由）。
auto send_key(ReorderableList<int> &list, FocusManager &fm, KeyCode key, KeyAction action = KeyAction::Down) -> bool {
    KeyEvent e;
    e.key = static_cast<int>(key);
    e.action = action;
    return EventDispatcher::dispatch(list, e, fm);
}

/// 聚焦到列表本身并回到未布局状态：`set_root` 让方向键候选集可见，`set_focus` 触发控件的获焦初始化。
auto focus_list(ReorderableList<int> &list, FocusManager &fm) -> void {
    fm.set_root(&list);
    fm.set_focus(&list);
}

/// 目录守卫：`default_catalog()` 是进程级单例且无删除接口，用例登记完必须整体还原
/// （否则 `--shuffle` 下会污染同 TU 依赖英文字面量兜底的用例）。
class ScopedCatalogGuard {
  public:
    ScopedCatalogGuard() : saved_(default_catalog()) {}
    // 还原只是一张目录深拷贝赋值，唯一抛出面是 bad_alloc；守卫析构期抛出会盖掉真正的用例失败，故不捕获。
    // NOLINTNEXTLINE(bugprone-exception-escape)
    ~ScopedCatalogGuard() { default_catalog() = saved_; }
    ScopedCatalogGuard(const ScopedCatalogGuard &) = delete;
    auto operator=(const ScopedCatalogGuard &) -> ScopedCatalogGuard & = delete;
    // 守卫对象移动即「两份 saved_ 争着还原同一单例」，故移动一并禁用（Rule of Five 的另一半）。
    ScopedCatalogGuard(ScopedCatalogGuard &&) = delete;
    auto operator=(ScopedCatalogGuard &&) -> ScopedCatalogGuard & = delete;

  private:
    MessageCatalog saved_;
};

}  // namespace

AURORA_TEST_CASE(reorder_moves_item_with_rotate_semantics) {
    auto items = make_items({0, 1, 2, 3});
    ReorderableList<int> list{items, make_builder({20.0F})};
    std::vector<std::pair<int, int>> calls;
    list.set_on_reorder([&calls](int from, int to) -> void { calls.emplace_back(from, to); });

    // 后移：把 0 移到末位（to = 最终下标 3）。
    AURORA_TEST_CHECK_TRUE(list.reorder(0, 3));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 3, 0});
    AURORA_TEST_REQUIRE_EQ(calls.size(), 1U);
    AURORA_TEST_CHECK_EQ(calls[0].first, 0);
    AURORA_TEST_CHECK_EQ(calls[0].second, 3);  // 报告落位后的下标

    // 前移：把末位的 0 移回开头。
    AURORA_TEST_CHECK_TRUE(list.reorder(3, 0));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2, 3});
    AURORA_TEST_REQUIRE_EQ(calls.size(), 2U);
    AURORA_TEST_CHECK_EQ(calls[1].second, 0);

    // 相邻交换：把 1 移到下标 2（等价与 2 互换）。
    AURORA_TEST_CHECK_TRUE(list.reorder(1, 2));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 2, 1, 3});

    // 无变化语义：to == from 不改写数据、不回调。
    AURORA_TEST_CHECK_FALSE(list.reorder(2, 2));
    AURORA_TEST_CHECK_EQ(calls.size(), 3U);

    // 边界：越界 index / 目标下标越界夹取 / 单项 / 空表。
    AURORA_TEST_CHECK_FALSE(list.reorder(-1, 0));
    AURORA_TEST_CHECK_FALSE(list.reorder(9, 0));
    AURORA_TEST_CHECK_TRUE(list.reorder(0, 99));  // 目标下标夹取到 count-1
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{2, 1, 3, 0});

    auto one = make_items({7});
    ReorderableList<int> single{one, make_builder({20.0F})};
    AURORA_TEST_CHECK_FALSE(single.reorder(0, 1));  // 单项无可换位
    AURORA_TEST_CHECK_FALSE(single.reorder(0, 0));

    ReorderableList<int> empty{make_items({}), make_builder({20.0F})};
    AURORA_TEST_CHECK_FALSE(empty.reorder(0, 0));

    ReorderableList<int> no_source;  // 未注入数据源：空操作而非崩溃
    AURORA_TEST_CHECK_FALSE(no_source.reorder(0, 1));
}

AURORA_TEST_CASE(layout_builds_y_table_for_variable_heights) {
    auto items = make_items({10, 20, 30});
    ReorderableList<int> list{items, make_builder({40.0F, 60.0F, 50.0F}), 10.0F};
    AURORA_TEST_CHECK_EQ(list.item_count(), 3U);

    LayoutEngine::layout(list, bounded(120.0F, 100.0F));
    AURORA_TEST_CHECK_NEAR(list.size().height, 100.0F, 1e-4F);  // 撑满父约束
    AURORA_TEST_CHECK_EQ(list.item_count(), 3U);

    // y 表：40 / +10 / 60 / +10 / 50 → tops = {0, 50, 120}，内容高 170。
    AURORA_TEST_CHECK_NEAR(list.item_top(0), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(list.item_top(1), 50.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(list.item_top(2), 120.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(list.item_height(1), 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(list.content_height(), 170.0F, 1e-4F);

    // 子节点 bounds 记的是内容坐标（滚动偏移在绘制/命中期叠加）。
    AURORA_TEST_CHECK_NEAR(list.child_nodes()[2].bounds().origin.y, 120.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(list.child_nodes()[1].bounds().size.height, 60.0F, 1e-4F);

    // 内容坐标 → 索引换算（命中 / 可见范围共用）。
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(0.0F), 0);
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(39.9F), 0);
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(50.0F), 1);
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(119.0F), 1);
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(120.0F), 2);
    AURORA_TEST_CHECK_EQ(list.index_at_content_y(1.0e6F), 2);  // 越界取末项

    // 数据长度变化触发重建（Repeater 先例）。
    items.set({10, 20, 30, 40});
    LayoutEngine::layout(list, bounded(120.0F, 100.0F));
    AURORA_TEST_CHECK_EQ(list.item_count(), 4U);
    AURORA_TEST_CHECK_NEAR(list.item_top(3), 180.0F, 1e-4F);  // 40+10+60+10+50+10
    AURORA_TEST_CHECK_NEAR(list.content_height(), 230.0F, 1e-4F);
}

AURORA_TEST_CASE(scroll_clamps_wheel_and_programmatic_offsets) {
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F, 40.0F, 40.0F}), 0.0F};
    LayoutEngine::layout(list, bounded(100.0F, 100.0F));  // 内容 120 → max offset 20

    AURORA_TEST_CHECK_NEAR(list.max_scroll_offset(), 20.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(list.wants_scroll());
    AURORA_TEST_CHECK_TRUE(list.can_cache_layout() == false);
    AURORA_TEST_CHECK_TRUE(list.can_cache_display_list() == false);

    // 滚轮：delta_y < 0 = 向下滚，offset 增大（共享 ScrollViewport 符号约定）。
    ScrollEvent wheel;
    wheel.delta_y = -1.0F;
    list.on_scroll(wheel);
    AURORA_TEST_CHECK_TRUE(wheel.is_handled);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 20.0F, 1e-4F);  // 40 步长被夹到 20

    // 到底后再滚：偏移不变（幂等），事件仍被消费。
    ScrollEvent again;
    again.delta_y = -1.0F;
    list.on_scroll(again);
    AURORA_TEST_CHECK_TRUE(again.is_handled);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 20.0F, 1e-4F);

    // 向上滚 = offset 减小。
    ScrollEvent up;
    up.delta_y = 1.0F;
    list.on_scroll(up);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    // 程序化设置：夹取到 [0, max]，返回是否变化。
    AURORA_TEST_CHECK_TRUE(list.set_scroll_offset(1.0e6F));
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 20.0F, 1e-4F);
    AURORA_TEST_CHECK_FALSE(list.set_scroll_offset(20.0F));  // 无变化
    AURORA_TEST_CHECK_TRUE(list.set_scroll_offset(-5.0F));
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    // 可见范围随偏移移动（行高 40，视口 100）。
    AURORA_TEST_CHECK_EQ(list.visible_range(), (std::pair<int, int>{0, 3}));
    list.set_scroll_offset(20.0F);
    AURORA_TEST_CHECK_EQ(list.visible_range(), (std::pair<int, int>{0, 3}));
}

AURORA_TEST_CASE(restore_key_restores_and_writes_back_offset) {
    auto &storage = reset_storage();
    storage.write("list.key", 20.0F);

    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F, 40.0F, 40.0F})};
    list.set_restore_key("list.key");
    LayoutEngine::layout(list, bounded(100.0F, 100.0F));
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 20.0F, 1e-4F);  // 首次可滚动布局恢复

    // 用户滚动即写回（仅内存）。
    list.set_scroll_offset(0.0F);
    AURORA_TEST_CHECK_NEAR(storage.read("list.key").value_or(-1.0F), 0.0F, 1e-4F);
    // 恢复只生效一次：再次布局不会把位置拉回 20。
    LayoutEngine::layout(list, bounded(100.0F, 100.0F));
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    // 无键实例不参与恢复、不污染注册表。
    auto items2 = make_items({0, 1, 2});
    ReorderableList<int> plain{items2, make_builder({40.0F, 40.0F, 40.0F})};
    LayoutEngine::layout(plain, bounded(100.0F, 100.0F));
    AURORA_TEST_CHECK_NEAR(plain.scroll_offset(), 0.0F, 1e-4F);

    reset_storage();
}

AURORA_TEST_CASE(descriptor_and_serialization_surface) {
    const WidgetDescriptor d = ReorderableList<int>::describe_static();
    AURORA_TEST_CHECK_EQ(d.name, std::string{"ReorderableList"});
    AURORA_TEST_CHECK_EQ(d.children_policy, std::string{"multiple"});
    AURORA_TEST_REQUIRE_EQ(d.events.size(), 1U);
    AURORA_TEST_CHECK_EQ(d.events[0], std::string{"on_reorder"});

    auto has_prop = [&d](const std::string &key) -> bool {
        return std::ranges::any_of(d.properties, [&key](const PropDescriptor &p) { return p.name == key; });
    };
    AURORA_TEST_CHECK_TRUE(has_prop("gap"));
    AURORA_TEST_CHECK_TRUE(has_prop("scroll_offset"));
    AURORA_TEST_CHECK_TRUE(has_prop("restore_key"));
    AURORA_TEST_CHECK_TRUE(has_prop("drag_handle"));
    AURORA_TEST_CHECK_TRUE(has_prop("auto_scroll_threshold"));
    AURORA_TEST_CHECK_TRUE(has_prop("keyboard_reorder"));

    ReorderableList<int> list{make_items({0, 1}), make_builder({20.0F})};
    list.set_restore_key("k");
    Json props = Json::object();
    list.serialize_props(props);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "restore_key"), std::string{"k"});
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "gap"), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(require_field<bool>(props, "keyboard_reorder"));  // 键盘路径默认开启
    AURORA_TEST_CHECK_TRUE(props.contains("note"));  // 运行时数据不序列化，只留 note
    list.set_keyboard_reorder(false);
    Json disabled = Json::object();
    list.serialize_props(disabled);
    AURORA_TEST_CHECK_FALSE(require_field<bool>(disabled, "keyboard_reorder"));
    AURORA_TEST_CHECK_EQ(std::string{list.type_name()}, std::string{"ReorderableList"});
}

AURORA_TEST_CASE(default_construct_and_empty_data_are_safe) {
    // 默认构造（无数据源 / 无构造器）+ 无界约束退化尺寸：不崩、空表语义明确。
    ReorderableList<int> empty;
    const Constraints unbounded{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size::infinity()};
    LayoutEngine::layout(empty, unbounded);
    AURORA_TEST_CHECK_GT(empty.size().width, 0.0F);
    AURORA_TEST_CHECK_GT(empty.size().height, 0.0F);
    AURORA_TEST_CHECK_EQ(empty.item_count(), 0U);
    AURORA_TEST_CHECK_NEAR(empty.content_height(), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(empty.max_scroll_offset(), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_EQ(empty.visible_range(), (std::pair<int, int>{0, 0}));
    AURORA_TEST_CHECK_EQ(empty.index_at_content_y(0.0F), -1);
    AURORA_TEST_CHECK_TRUE(empty.data().empty());

    // 空数据源：可布局、不可滚动、不可重排。
    ReorderableList<int> no_items{make_items({}), make_builder({20.0F})};
    LayoutEngine::layout(no_items, bounded(100.0F, 100.0F));
    AURORA_TEST_CHECK_EQ(no_items.item_count(), 0U);
    AURORA_TEST_CHECK_NEAR(no_items.max_scroll_offset(), 0.0F, 1e-4F);

    // 负 gap 降级为 0（Diagnostics::degraded，不抛）。
    ReorderableList<int> const neg_gap{make_items({0}), make_builder({20.0F}), -8.0F};
    AURORA_TEST_CHECK_NEAR(neg_gap.gap(), 0.0F, 1e-4F);
}

AURORA_TEST_CASE(slot_geometry_uses_midpoints_with_hysteresis) {
    // 纯逻辑：等高三项（各 40、无间距）→ 压缩序中点 = {20, 60}，插入位 0..2。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(0.0);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    // 拖第 0 项：中心从中点下沿往上越过才换位。
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 0.0F), 0);
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 20.0F), 0);  // 恰在中点：不动
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 22.0F), 0);  // 滞回带内（+2dp）：仍不动
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 23.0F), 1);  // 越过滞回带 → 进一位
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 62.0F), 1);
    AURORA_TEST_CHECK_EQ(list.slot_for_center(0, 63.0F), 2);  // 越过第 2 项中点 → 末位

    // 反向：从末位往回拖同样要求越过滞回带（回退对称：60−2=58 为界）。
    AURORA_TEST_CHECK_EQ(list.slot_for_center(2, 59.0F, 2), 2);
    AURORA_TEST_CHECK_EQ(list.slot_for_center(2, 58.0F, 2), 2);
    AURORA_TEST_CHECK_EQ(list.slot_for_center(2, 57.0F, 2), 1);

    // 边缘夹取：极端值不越界。
    AURORA_TEST_CHECK_EQ(list.slot_for_center(1, -1.0e6F), 0);
    AURORA_TEST_CHECK_EQ(list.slot_for_center(1, 1.0e6F), 2);

    // 目标顶端与插入位一致（落位动画 / auto-scroll 共用同一几何）。
    AURORA_TEST_CHECK_NEAR(list.slot_for_center(0, 63.0F), 2, 0.0F);
    AURORA_TEST_CHECK_NEAR(static_cast<float>(list.slot_for_center(0, 0.0F)), 0.0F, 0.0F);
}

AURORA_TEST_CASE(drag_reorders_item_and_shields_child_pointer_events) {
    // 条目自带点击（常见形态）：手柄带由列表自留，故起拖按键在手柄带内（x >= 200-48）。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F, 40.0F, 40.0F}, /*clickable=*/true)};
    list.set_drag_slop(4.0);
    list.set_drag_handle(true);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));
    const Rect bounds{.origin = Point{}, .size = Size{.width = 200.0F, .height = 200.0F}};
    constexpr BuildContext ctx;

    // 探针：记录每次成功的数据改写（(old,new)）。
    std::vector<std::pair<int, int>> reorder_calls;
    list.set_on_reorder([&reorder_calls](int from, int to) -> void { reorder_calls.emplace_back(from, to); });

    // 未超 slop：不起拖，事件照常冒泡给子项。
    MouseEvent press = mouse(MouseAction::Press, 180.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press, nullptr));
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
    AURORA_TEST_CHECK_FALSE(press.is_handled);

    // 超过 slop：锁定被拖项（第 0 项），跟手 1:1。
    MouseEvent move = mouse(MouseAction::Move, 180.0F, 60.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move, nullptr));
    AURORA_TEST_CHECK_TRUE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drag_index(), 0);
    AURORA_TEST_CHECK_TRUE(move.is_handled);  // 拖拽中消费事件（父级不响应点击）
    AURORA_TEST_CHECK_NEAR(list.drag_follow(), 50.0F, 1e-4F);
    // 中心 = 0 + 20 + 50 = 70 → 越过第 2 项中点 62 → 插入位 2（末位）。
    AURORA_TEST_CHECK_EQ(list.drop_slot(), 2);

    // 让位位移「绘制期生效、命中同步」：第 1 项被上移到 0..40，故 10 处应命中它
    // （bounds 未改动——几何权威在 Node，逐帧改会击穿子控件 DL 缓存）。
    const std::vector<HitNode> chain = list.hit_test_chain(Point{.x = 100.0F, .y = 10.0F}, bounds, ctx);
    AURORA_TEST_CHECK_TRUE(chain_hits(chain, &list.child_nodes()[1].widget()));
    AURORA_TEST_CHECK_FALSE(chain_hits(chain, &list.child_nodes()[0].widget()));  // 原位置的项已让位
    AURORA_TEST_CHECK_NEAR(list.child_nodes()[1].bounds().origin.y, 40.0F, 1e-4F);  // 布局盒未动

    // 被拖项当前绘制区（50..90）不给子项命中：拖拽中子项指针事件被屏蔽（裁决 18），
    // 命中链只剩本控件自身（拖拽事件才能回到列表继续跟手）。
    const std::vector<HitNode> dragged_chain = list.hit_test_chain(Point{.x = 100.0F, .y = 70.0F}, bounds, ctx);
    AURORA_TEST_CHECK_FALSE(chain_hits(dragged_chain, &list.child_nodes()[0].widget()));

    // 松手前数据未被改动（只改 UI 表现）。
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});

    // 松手：进入 spring 落位动画（此时数据仍未提交），动画静止后一次性改写数据。
    MouseEvent release = mouse(MouseAction::Release, 180.0F, 110.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, release, nullptr));
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
    AURORA_TEST_CHECK_TRUE(list.is_settling());
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});

    (void)drive_until_settled(list, std::chrono::steady_clock::now());
    AURORA_TEST_CHECK_FALSE(list.is_settling());
    AURORA_TEST_CHECK_EQ(list.drag_index(), -1);
    AURORA_TEST_CHECK_EQ(reorder_calls.size(), std::size_t{1});
    AURORA_TEST_CHECK_MSG(reorder_calls.empty() || reorder_calls[0].second == 2, "reported new index = 2 (last slot)");
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});
}

AURORA_TEST_CASE(wheel_is_swallowed_while_dragging) {
    // 6 项 × 40 = 内容 240 > 视口 200：本可滚动 40。
    auto items = make_items({0, 1, 2, 3, 4, 5});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));
    AURORA_TEST_CHECK_NEAR(list.max_scroll_offset(), 40.0F, 1e-4F);

    // 非拖拽：滚轮生效。
    ScrollEvent idle_wheel;
    idle_wheel.delta_y = -1.0F;
    list.on_scroll(idle_wheel);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 40.0F, 1e-4F);
    list.set_scroll_offset(0.0F);

    MouseEvent press = mouse(MouseAction::Press, 100.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press, nullptr));
    MouseEvent move = mouse(MouseAction::Move, 100.0F, 40.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move, nullptr));
    AURORA_TEST_REQUIRE_TRUE(list.is_dragging());

    // 拖拽中：滚轮被吞且偏移不变（内建滚动只由 auto-scroll 驱动，避免叠加）。
    ScrollEvent wheel;
    wheel.delta_y = -1.0F;
    list.on_scroll(wheel);
    AURORA_TEST_CHECK_TRUE(wheel.is_handled);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    list.set_scroll_offset(0.0F);
}

AURORA_TEST_CASE(plain_items_support_whole_item_drag) {
    // 条目不吃指针事件（纯展示型 Row/Text）：整项按下即起拖，无需手柄。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F, 40.0F, 40.0F})};
    list.set_drag_slop(4.0);
    AURORA_TEST_CHECK_FALSE(list.drag_handle());
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    MouseEvent press = mouse(MouseAction::Press, 100.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press, nullptr));
    MouseEvent move = mouse(MouseAction::Move, 100.0F, 60.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move, nullptr));
    AURORA_TEST_CHECK_TRUE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drop_slot(), 2);

    MouseEvent release = mouse(MouseAction::Release, 100.0F, 110.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, release, nullptr));
    AURORA_TEST_CHECK_TRUE(list.is_settling());
    (void)drive_until_settled(list, std::chrono::steady_clock::now());
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});
    AURORA_TEST_CHECK_FALSE(list.is_settling());
}

AURORA_TEST_CASE(clickable_item_body_does_not_start_drag_but_handle_band_does) {
    // 条目自带点击时，其 Press 被条目消费（`is_handled=true`）⇒ 事件冒不到列表 ⇒
    // 条目正文无法起拖；手柄带由列表自留（命中链不下降给条目）⇒ `set_drag_handle(true)`
    // 在「条目可点击」的常见形态下依然可用。这是文档化的交互边界。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F}, /*clickable=*/true)};
    list.set_drag_slop(4.0);
    list.set_drag_handle(true);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    // 正文（非手柄带）：Press 被条目消费 → 不起拖，数据不变。
    MouseEvent press_body = mouse(MouseAction::Press, 60.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press_body, nullptr));
    AURORA_TEST_CHECK_TRUE(press_body.is_handled);
    MouseEvent move_body = mouse(MouseAction::Move, 60.0F, 60.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move_body, nullptr));
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
    MouseEvent release_body = mouse(MouseAction::Release, 60.0F, 60.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, release_body, nullptr));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});

    // 手柄带：列表自己收到 Press/Move → 起拖并落位（下拖 40dp 越过相邻中点 → 下标 1）。
    MouseEvent press_handle = mouse(MouseAction::Press, 180.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press_handle, nullptr));
    AURORA_TEST_CHECK_FALSE(press_handle.is_handled);
    MouseEvent move_handle = mouse(MouseAction::Move, 180.0F, 50.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move_handle, nullptr));
    AURORA_TEST_CHECK_TRUE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drag_index(), 0);
    AURORA_TEST_CHECK_EQ(list.drop_slot(), 1);
    MouseEvent release_handle = mouse(MouseAction::Release, 180.0F, 50.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, release_handle, nullptr));
    (void)drive_until_settled(list, std::chrono::steady_clock::now());
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 0, 2});
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
}

AURORA_TEST_CASE(settle_animation_approaches_slot_without_jump) {
    // 落位动画：位移单调逼近目标槽位，终点等于提交后的自然位置（无跳变）。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    list.set_drag_handle(true);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Press, 180.0F, 10.0F));
    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Move, 180.0F, 60.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drop_slot(), 2);
    const float follow_at_release = list.drag_follow();
    AURORA_TEST_CHECK_NEAR(follow_at_release, 50.0F, 1e-4F);

    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Release, 180.0F, 60.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_settling());

    // 逐帧推进：位移单调不减、且不超过目标（80 = 末位顶端）。
    auto now = std::chrono::steady_clock::now();
    float prev = follow_at_release;
    int frames = 0;
    while (list.is_settling() && frames < 200) {
        now += std::chrono::milliseconds(16);
        list.tick(now);
        ++frames;
        if (list.is_settling()) {
            const float cur = list.drag_follow();
            AURORA_TEST_CHECK_GE(cur, prev - 1e-3F);
            AURORA_TEST_CHECK_LE(cur, 80.0F + 1e-3F);
            prev = cur;
        }
    }
    AURORA_TEST_CHECK_FALSE(list.is_settling());
    AURORA_TEST_CHECK_GT(frames, 0);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});
    AURORA_TEST_CHECK_NEAR(list.drag_follow(), 0.0F, 1e-4F);
    // 提交只标布局脏（与真实帧循环一致：tick 在 layout 之前，同帧即落定）。
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));
    // 被拖项（数据值 0）现在落在末位，其顶端 = 动画终点 ⇒ 无缝衔接（无跳变）。
    AURORA_TEST_CHECK_EQ(items.get()[2], 0);
    AURORA_TEST_CHECK_NEAR(list.item_top(2), 80.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(prev, list.item_top(2), 0.5F);
}

AURORA_TEST_CASE(reduce_motion_commits_without_frame_animation) {
    // reduce_motion：跳过逐帧动画，松手即落位（同 DragToDismiss / AnimationController 的短路语义）。
    const ScopedAccessibility a11y{AccessibilitySettings{.reduce_motion = true}};
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    list.set_drag_handle(true);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Press, 180.0F, 10.0F));
    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Move, 180.0F, 60.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drop_slot(), 2);

    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Release, 180.0F, 60.0F));
    AURORA_TEST_CHECK_FALSE(list.is_settling());  // 无动画阶段
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});  // 已提交
    AURORA_TEST_CHECK_NEAR(list.drag_follow(), 0.0F, 1e-4F);

    // 落位动画中途开启 reduce_motion：下一帧直接落定（不等 spring 收敛）。
    auto items2 = make_items({0, 1, 2});
    ReorderableList<int> list2{items2, make_builder({40.0F})};
    list2.set_drag_slop(4.0);
    list2.set_drag_handle(true);
    LayoutEngine::layout(list2, bounded(200.0F, 200.0F));
    {
        const ScopedAccessibility off{AccessibilitySettings{}};
        AURORA_TEST_CHECK_TRUE(send(list2, MouseAction::Press, 180.0F, 10.0F));
        AURORA_TEST_CHECK_TRUE(send(list2, MouseAction::Move, 180.0F, 60.0F));
        AURORA_TEST_CHECK_TRUE(send(list2, MouseAction::Release, 180.0F, 60.0F));
        AURORA_TEST_REQUIRE_TRUE(list2.is_settling());
    }
    list2.tick(std::chrono::steady_clock::now() + std::chrono::milliseconds(16));
    AURORA_TEST_CHECK_FALSE(list2.is_settling());
    AURORA_TEST_CHECK_EQ(items2.get(), std::vector<int>{1, 2, 0});
}

AURORA_TEST_CASE(auto_scroll_follows_dragged_item_near_viewport_edge) {
    // 6 × 40 = 240 内容 / 200 视口 → 可滚 40；近下边缘拖动时按比例持续滚动，
    // 且「被拖项屏幕位置守恒」（滚动量吃进跟手位移，不叠加）。
    auto items = make_items({0, 1, 2, 3, 4, 5});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    list.set_auto_scroll_threshold(48.0F);
    AURORA_TEST_CHECK_NEAR(list.auto_scroll_threshold(), 48.0F, 1e-4F);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));
    AURORA_TEST_REQUIRE_NEAR(list.max_scroll_offset(), 40.0F, 1e-4F);

    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Press, 100.0F, 10.0F));
    // 拖到视口底部之外（跟手位移被夹在内容范围内）：进入下边缘带。
    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Move, 100.0F, 190.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_dragging());
    const float follow_before = list.drag_follow();
    const float local_before = list.item_top(0) - list.scroll_offset() + follow_before;

    auto now = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) {
        now += std::chrono::milliseconds(16);
        list.tick(now);
        AURORA_TEST_CHECK_TRUE(list.is_dragging());  // 自动滚动期间拖拽状态保持
    }
    AURORA_TEST_CHECK_GT(list.scroll_offset(), 0.0F);  // 已向下自动滚动
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 40.0F, 1e-4F);
    // 屏幕位置守恒：内容坐标下的跟手位移补偿了滚动量。
    AURORA_TEST_CHECK_NEAR(list.item_top(0) - list.scroll_offset() + list.drag_follow(), local_before, 1e-3F);
    AURORA_TEST_CHECK_GT(list.drag_follow(), follow_before);

    // 手指移回顶部内侧：反向滚动回 0 后停下。
    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Move, 100.0F, 20.0F));
    for (int i = 0; i < 20; ++i) {
        now += std::chrono::milliseconds(16);
        list.tick(now);
    }
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    // 停止拖拽（松手落位）后不再自动滚动。
    AURORA_TEST_CHECK_TRUE(send(list, MouseAction::Release, 100.0F, 20.0F));
    (void)drive_until_settled(list, now);
    const float offset_after = list.scroll_offset();
    list.tick(now + std::chrono::milliseconds(16));
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), offset_after, 1e-4F);
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
}

AURORA_TEST_CASE(auto_scroll_threshold_defaults_to_the_shared_constant) {
    // 近边缘自动滚动的触发带缺省取共享常量：进程内拖拽（本控件）与跨进程系统拖放
    // （`Widget::on_system_drag_auto_scroll` 链上滚动祖先）共用一套手感。显式设置仍可
    // 各自调参，负值夹到 0（关闭）。
    auto items = make_items({0, 1, 2});
    const ReorderableList<int> list{items, make_builder({40.0F})};
    AURORA_TEST_CHECK_NEAR(list.auto_scroll_threshold(), AURORA_AUTO_SCROLL_THRESHOLD_DP, 1e-4F);

    ReorderableList<int> tuned{items, make_builder({40.0F})};
    tuned.set_auto_scroll_threshold(12.0F);
    AURORA_TEST_CHECK_NEAR(tuned.auto_scroll_threshold(), 12.0F, 1e-4F);
    tuned.set_auto_scroll_threshold(-5.0F);
    AURORA_TEST_CHECK_NEAR(tuned.auto_scroll_threshold(), 0.0F, 1e-4F);
}

AURORA_TEST_CASE(horizontal_drag_does_not_start_reorder) {
    // 本控件只做垂直重排：横向拖过 slop 不接管（轴锁定后不再改轴）。
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    MouseEvent press = mouse(MouseAction::Press, 40.0F, 10.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, press, nullptr));
    MouseEvent move = mouse(MouseAction::Move, 180.0F, 12.0F);  // |dx| > |dy|
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, move, nullptr));
    AURORA_TEST_CHECK_FALSE(list.is_dragging());
    AURORA_TEST_CHECK_EQ(list.drag_index(), -1);

    MouseEvent release = mouse(MouseAction::Release, 180.0F, 12.0F);
    AURORA_TEST_CHECK_TRUE(EventDispatcher::dispatch(list, release, nullptr));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});
}

AURORA_TEST_CASE(keyboard_cursor_moves_and_rolls_items_into_view) {
    auto items = make_items({0, 1, 2, 3, 4});
    ReorderableList<int> list{items, make_builder({40.0F})};
    LayoutEngine::layout(list, bounded(100.0F, 100.0F));  // 视口 100 / 内容 200：需滚动才看得见后段
    ScopedAnnouncements const ann;
    FocusManager fm;
    focus_list(list, fm);

    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 0);  // 获焦即落到首项并播报
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_TRUE(ann.contains("Position 1 of 5"));

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 1);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);  // 第 2 项本就在视口内

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 2);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 20.0F, 1e-4F);  // 项 2 底边 120 > 100 → 滚 20
    AURORA_TEST_CHECK_TRUE(ann.contains("Position 3 of 5"));

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::End));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 4);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 100.0F, 1e-4F);  // 到底：offset = 200 - 100

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Home));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 0);
    AURORA_TEST_CHECK_NEAR(list.scroll_offset(), 0.0F, 1e-4F);

    // 纯浏览光标不改数据；滚动经 restore_key 写回的语义与滚轮一致（此处未设 key，只验偏移）。
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2, 3, 4});
    AURORA_TEST_CHECK_TRUE(list.is_focused());
}

AURORA_TEST_CASE(keyboard_grab_move_drop_commits_the_reorder) {
    auto items = make_items({0, 1, 2, 3, 4});
    ReorderableList<int> list{items, make_builder({40.0F})};
    std::vector<std::pair<int, int>> calls;
    list.set_on_reorder([&calls](int from, int to) -> void { calls.emplace_back(from, to); });
    LayoutEngine::layout(list, bounded(300.0F, 300.0F));  // 全项可见：排除滚动干扰
    ScopedAnnouncements const ann;
    FocusManager fm;
    focus_list(list, fm);

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 2);

    // 抓取：数据未动，只记录原始位。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));
    AURORA_TEST_CHECK_TRUE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(list.keyboard_grab_index(), 2);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2, 3, 4});
    AURORA_TEST_CHECK_TRUE(ann.contains("Item grabbed"));

    // 挪到目标位后落位：与拖拽同一 `reorder` 插入位语义。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowUp));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 1);
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Enter));
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 2, 1, 3, 4});
    AURORA_TEST_REQUIRE_EQ(calls.size(), 1U);
    AURORA_TEST_CHECK_EQ(calls[0].first, 2);
    AURORA_TEST_CHECK_EQ(calls[0].second, 1);
    AURORA_TEST_CHECK_TRUE(ann.contains("from position 3 to position 2"));

    // 原位落位：清抓取态但不改数据、不回调。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Enter));
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(calls.size(), 1U);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 2, 1, 3, 4});
    AURORA_TEST_CHECK_TRUE(ann.contains("dropped at position 2"));
}

AURORA_TEST_CASE(keyboard_escape_and_focus_loss_cancel_the_grab) {
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    LayoutEngine::layout(list, bounded(300.0F, 300.0F));
    ScopedAnnouncements const ann;
    FocusManager fm;
    focus_list(list, fm);

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));  // 光标 → 1
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));  // 抓取 1
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));  // 末项夹取
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 2);

    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Escape));  // 取消：回原位，数据不变
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 1);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});
    AURORA_TEST_CHECK_TRUE(ann.contains("cancelled"));

    // 未抓取时的 Esc 不认领（留给页面级返回）。
    AURORA_TEST_CHECK_FALSE(send_key(list, fm, KeyCode::Escape));

    // 失焦撤销未落位的抓取。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowUp));
    fm.clear();
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 1);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});
    AURORA_TEST_CHECK_FALSE(list.is_focused());
}

AURORA_TEST_CASE(keyboard_path_yields_when_disabled_and_for_unclaimed_keys) {
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    LayoutEngine::layout(list, bounded(300.0F, 300.0F));
    FocusManager fm;

    // 关闭开关：不认领方向键，也不设光标（按键交回焦点导航 / 激活语义）。
    list.set_keyboard_reorder(false);
    AURORA_TEST_CHECK_FALSE(list.keyboard_reorder());
    focus_list(list, fm);
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), -1);
    AURORA_TEST_CHECK_FALSE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), -1);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});

    // 重新开启：按键释放（KeyAction::Up）与本控件不认领的方向均不改状态。
    list.set_keyboard_reorder(true);
    AURORA_TEST_CHECK_FALSE(send_key(list, fm, KeyCode::ArrowDown, KeyAction::Up));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), -1);
    AURORA_TEST_CHECK_FALSE(send_key(list, fm, KeyCode::ArrowLeft));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), -1);
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());

    // 未认领按键不被消费 → 由派发器回落焦点导航（此处无右侧候选，故最终返回 false）。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), 0);

    // 空表：键盘路径整体空转（无光标、无崩溃）。
    ReorderableList<int> empty{make_items({}), make_builder({40.0F})};
    LayoutEngine::layout(empty, bounded(300.0F, 300.0F));
    FocusManager empty_fm;
    empty_fm.set_root(&empty);
    empty_fm.set_focus(&empty);
    AURORA_TEST_CHECK_EQ(empty.keyboard_index(), -1);
    AURORA_TEST_CHECK_FALSE(empty.set_keyboard_index(0));
    AURORA_TEST_CHECK_FALSE(empty.grab_keyboard_item());
    AURORA_TEST_CHECK_FALSE(empty.drop_keyboard_item());
    AURORA_TEST_CHECK_FALSE(empty.cancel_keyboard_grab());
}

AURORA_TEST_CASE(keyboard_announcements_are_localizable_and_switch_off_mid_grab_cancels) {
    ScopedCatalogGuard const table_guard;
    auto &table = default_catalog();
    // 控件在按键路径无 BuildContext，按「默认区域」解析；Locale{} 即该区域未设置时的槽位。
    // CJK-LITERAL: cjk-fixture - Han locale templates registered by this case to prove announcements are localizable
    AURORA_TEST_REQUIRE(table.add(Locale{}, "aurora.reorder.position", "第 {position} 项 / 共 {total} 项").ok());
    AURORA_TEST_REQUIRE(table.add(Locale{}, "aurora.reorder.grabbed", "已抓取第 {position} 项 / 共 {total} 项").ok());
    // CJK-LITERAL: cjk-fixture - Han locale templates with named placeholders, substituted by the announce path
    AURORA_TEST_REQUIRE(
        table.add(Locale{}, "aurora.reorder.dropped", "自第 {from} 项移至第 {to} 项 / 共 {total} 项").ok());
    // CJK-LITERAL: cjk-fixture - cancelled Han template with named placeholders, asserted through the announce path
    AURORA_TEST_REQUIRE(
        table.add(Locale{}, "aurora.reorder.cancelled", "已取消，回到第 {position} 项 / 共 {total} 项").ok());

    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    LayoutEngine::layout(list, bounded(300.0F, 300.0F));
    ScopedAnnouncements const ann;
    FocusManager fm;
    focus_list(list, fm);

    // CJK-LITERAL: cjk-fixture - formatted announcements come back with the Han templates substituted
    AURORA_TEST_CHECK_TRUE(ann.contains("第 1 项 / 共 3 项"));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    AURORA_TEST_CHECK_TRUE(ann.contains("第 2 项 / 共 3 项"));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));
    // CJK-LITERAL: cjk-fixture - grabbed announcement carries the substituted Han template
    AURORA_TEST_CHECK_TRUE(ann.contains("已抓取第 2 项 / 共 3 项"));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowUp));
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Enter));
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 0, 2});
    // CJK-LITERAL: cjk-fixture - dropped announcement carries the substituted Han template
    AURORA_TEST_CHECK_TRUE(ann.contains("自第 2 项移至第 1 项 / 共 3 项"));

    // 抓取中途关掉开关：撤销抓取（数据不变），键盘态清零。
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::Space));
    AURORA_TEST_CHECK_TRUE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_TRUE(send_key(list, fm, KeyCode::ArrowDown));
    list.set_keyboard_reorder(false);
    AURORA_TEST_CHECK_FALSE(list.is_keyboard_grabbed());
    AURORA_TEST_CHECK_EQ(list.keyboard_index(), -1);
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 0, 2});
    AURORA_TEST_CHECK_TRUE(list.reorder(0, 2));  // 数据仍可程序化重排：仅键盘路径被关闭
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 2, 1});
}

// ---- 应用内全局时间缩放：落位弹簧吃折算 dt / 冻结停帧 / 自动滚边为有意例外 ----

// @brief 判据 10 覆盖矩阵落位弹簧行 + 判据 9：`tick_settle` 的 dt 经 `scaled_frame_dt` 单一漏斗，
//        time_scale=2.0 到位帧数约为 1.0 的一半且终值不变。弹簧按累积时间收敛、非等步长整除，
//        故帧数只落在含舍入的上下界内断言（出现 1/4 才说明双层缩放），不硬写等式。
AURORA_TEST_CASE(settle_spring_frame_count_halves_with_time_scale) {
    const auto fake_t0 = std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(1);
    auto settle_frames = [&](double scale) -> int {
        aurora::Animator anim;
        anim.set_time_scale(scale);
        const aurora::testing::ScopedCurrentAnimator scope{anim};
        auto items = make_items({0, 1, 2});
        ReorderableList<int> list{items, make_builder({40.0F})};
        list.set_drag_slop(4.0);
        list.set_drag_handle(true);
        LayoutEngine::layout(list, bounded(200.0F, 200.0F));
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Press, 180.0F, 10.0F));
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Move, 180.0F, 60.0F));
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Release, 180.0F, 60.0F));
        AURORA_TEST_REQUIRE_TRUE(list.is_settling());
        auto now = fake_t0;
        int frames = 0;
        while (list.is_settling() && frames < 400) {
            now += std::chrono::milliseconds(16);
            list.tick(now);
            ++frames;
        }
        AURORA_TEST_CHECK_FALSE(list.is_settling());
        AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});  // 缩放不改终值（判据 9）
        return frames;
    };

    const int n_1x = settle_frames(1.0);
    const int n_2x = settle_frames(2.0);
    AURORA_TEST_REQUIRE_GE(n_1x, 2);  // 保证「减半」关系非平凡
    AURORA_TEST_CHECK_GE(n_2x, (n_1x / 2) - 1);
    AURORA_TEST_CHECK_LE(n_2x, ((n_1x + 1) / 2) + 1);
}

// @brief 判据 11(b) 冻结行：落位在途时把 time_scale 置 0，喂固定 8 帧——弹簧值停在冻结前位移、
//        Widget::on_dirty 重绘请求计数为 0；恢复 1.0 后续跑到与不冻结路径相同的终值（进度不丢）。
AURORA_TEST_CASE(frozen_time_scale_pauses_settle_without_frame_requests_and_thaw_resumes) {
    const auto fake_t0 = std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(1);
    aurora::Animator anim;
    anim.set_time_scale(1.0);
    const aurora::testing::ScopedCurrentAnimator scope{anim};

    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F})};
    list.set_drag_slop(4.0);
    list.set_drag_handle(true);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));
    AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Press, 180.0F, 10.0F));
    AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Move, 180.0F, 60.0F));
    AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Release, 180.0F, 60.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_settling());

    // 冻结段：on_tick 拿到 dt<=0 整段早退——不推进、不标脏、不请求帧，只在途标志保留。
    anim.set_time_scale(0.0);
    int dirty_count = 0;
    list.on_dirty = [&dirty_count](bool /*layout*/) -> void { ++dirty_count; };
    const float frozen_follow = list.drag_follow();
    auto now = fake_t0;
    for (int i = 0; i < 8; ++i) {
        now += std::chrono::milliseconds(16);
        list.tick(now);
    }
    AURORA_TEST_CHECK_NEAR(list.drag_follow(), frozen_follow, 0.0F);  // 弹簧停在冻结前位移
    AURORA_TEST_CHECK_EQ(dirty_count, 0);  // 冻结段内零重绘请求
    AURORA_TEST_CHECK_TRUE(list.is_settling());  // 在途标志未丢

    // 解冻续跑：恢复到与不冻结路径相同的终值。
    list.on_dirty = {};
    anim.set_time_scale(1.0);
    int guard = 0;
    while (list.is_settling() && guard < 400) {
        now += std::chrono::milliseconds(16);
        list.tick(now);
        ++guard;
    }
    AURORA_TEST_CHECK_FALSE(list.is_settling());
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{1, 2, 0});
}

// @brief 判据 10 反向项：近边缘自动滚边（`tick_auto_scroll`）属速度型手感、按规格不纳入缩放——
//        同一帧步长下 time_scale 1.0 与 4.0 两档的单帧滚动增量相等（证「有意不缩放」是真例外）。
AURORA_TEST_CASE(auto_scroll_edge_increment_is_excluded_from_time_scale) {
    const auto fake_t0 = std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(1);
    auto single_frame_scroll_delta = [&](double scale) -> float {
        aurora::Animator anim;
        anim.set_time_scale(scale);
        const aurora::testing::ScopedCurrentAnimator scope{anim};
        // 10 × 40 = 内容 400 / 视口 200 → 可滚 200，留出线性段避免夹取干扰单帧增量。
        auto items = make_items({0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
        ReorderableList<int> list{items, make_builder({40.0F})};
        list.set_drag_slop(4.0);
        list.set_auto_scroll_threshold(48.0F);
        LayoutEngine::layout(list, bounded(200.0F, 200.0F));
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Press, 100.0F, 10.0F));
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Move, 100.0F, 190.0F));  // 拖入下边缘带
        AURORA_TEST_REQUIRE_TRUE(list.is_dragging());
        list.tick(fake_t0);  // 首帧登记锚点（步长兜底 1/60），不计入受测增量
        const float before = list.scroll_offset();
        list.tick(fake_t0 + std::chrono::milliseconds(20));  // 受测帧：裸 dt = 0.02s
        return list.scroll_offset() - before;
    };

    const float delta_1x = single_frame_scroll_delta(1.0);
    const float delta_4x = single_frame_scroll_delta(4.0);
    AURORA_TEST_REQUIRE_GT(delta_1x, 0.0F);  // 自动滚边确在推进（非空断言）
    AURORA_TEST_CHECK_NEAR(delta_4x, delta_1x, 1e-4F);  // 滚边增量吃裸 dt，不随倍率变化
}

// ---- 落位弹簧收口到公共 `SpringAnimation` ----

// @brief 类体内持公共弹簧驱动，不再自持求解器 / 收敛判定 / 模拟时间累加（同 `DragToDismiss` 口径）。
AURORA_TEST_CASE(settle_spring_reuses_public_animation_without_private_duplicate) {
    const std::string body = reorderable_list_class_body();

    // 正向：写回目标与驱动都经公共原语（起播 / 逐帧推进 / 收敛观察）。
    AURORA_TEST_CHECK_TRUE(class_body_has(body, "SpringAnimation"));
    AURORA_TEST_CHECK_TRUE(class_body_has(body, "spring_anim_"));
    AURORA_TEST_CHECK_TRUE(class_body_has(body, "animate_to"));
    AURORA_TEST_CHECK_TRUE(class_body_has(body, "is_running"));

    // 负向：自持求解器 / 自持收敛判定 / 自持模拟时间累加，一律不得再出现。
    AURORA_TEST_CHECK_FALSE(class_body_has(body, "SpringSimulation"));
    AURORA_TEST_CHECK_FALSE(class_body_has(body, "is_settled"));
    AURORA_TEST_CHECK_FALSE(class_body_has(body, "settle_t"));
    AURORA_TEST_CHECK_FALSE(class_body_has(body, "spring_active_"));

    // 单一 dt 漏斗：折算只在 `SpringAnimation::tick` 内发生一次；本类只把折算值当「冻结」谓词，
    // 故该符号仍应出现（出现位置是谓词而非步长——由冻结纪律用例反向钉住）。
    AURORA_TEST_CHECK_TRUE(class_body_has(body, "scaled_frame_dt"));
}

// @brief 位移落点进响应式图但不触发重建：拖拽多帧后子项实例地址与数据都不变。
AURORA_TEST_CASE(drag_follow_state_does_not_rebuild_items) {
    auto items = make_items({0, 1, 2});
    ReorderableList<int> list{items, make_builder({40.0F, 40.0F, 40.0F})};
    list.set_drag_slop(4.0);
    LayoutEngine::layout(list, bounded(200.0F, 200.0F));

    const Widget *const first_before = &list.child_nodes()[0].widget();
    AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Press, 100.0F, 10.0F));
    AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Move, 100.0F, 30.0F));
    AURORA_TEST_REQUIRE_TRUE(list.is_dragging());
    // 跟手到 50dp（中心 70 → 插入位 2，目标位移 80dp）：松手时两者不相等，才走逐帧弹簧。
    for (const float y : {45.0F, 60.0F}) {
        AURORA_TEST_REQUIRE_TRUE(send(list, MouseAction::Move, 100.0F, y));
    }

    // 非空断言：逐帧写位移确实生效（否则下面的「未重建」是空转）。
    AURORA_TEST_CHECK_GT(list.drag_follow(), 0.0F);
    // 数据与子项实例均未被触碰：写位移不是重建信号（该状态不进 `collect_signals`）。
    AURORA_TEST_CHECK_EQ(list.item_count(), std::size_t{3});
    AURORA_TEST_CHECK_EQ(items.get(), std::vector<int>{0, 1, 2});
    AURORA_TEST_CHECK_TRUE(&list.child_nodes()[0].widget() == first_before);

    // 落位提交仍能正常收敛（提交走 `reorder` → `invalidate`，届时按新数据序重建子项是**预期**行为，
    // 故地址判据只适用于拖拽期）。
    send(list, MouseAction::Release, 100.0F, 130.0F);
    AURORA_TEST_CHECK_TRUE(list.is_settling());
    (void)drive_until_settled(list, std::chrono::steady_clock::now());
    AURORA_TEST_CHECK_FALSE(list.is_settling());
    AURORA_TEST_CHECK_EQ(list.item_count(), std::size_t{3});
}

}  // namespace aurora::test_cases::utest_reorderable_list
