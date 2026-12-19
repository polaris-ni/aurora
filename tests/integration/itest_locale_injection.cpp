/// 测试类型: integration
/// 目标单元: include/aurora/window/window.h
/// 测试说明: 集成——locale 的帧级根注入与换档落地：`Window::set_locale` 只存值、自下一帧起进入
///           根 BuildContext，未设定时不注入（子树读空指针，控件据此回落缺省档，口径不变）；
///           子树 LocaleProvider 按「最近祖先优先」覆盖窗口级默认；换档那一帧整子树缓存失效，
///           故按环境解析的文本（布局期 resolve）在下一帧即按新档重解析——Provider 换值与窗口
///           级换档两条路径同口径，且不依赖后代自身标脏

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/aurora.h"
#include "aurora/core/directionality.h"
#include "aurora/i18n/locale.h"
#include "aurora/i18n/localized_string.h"
#include "aurora/i18n/message_catalog.h"
#include "aurora/i18n/message_id.h"
#include "aurora/state/state.h"
#include "aurora/widget/node.h"
#include "aurora/widget/provider.h"
#include "aurora/widget/text.h"
#include "aurora/widget/widget.h"
#include "aurora/window/window.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::itest_locale_injection {

namespace {

// 静态初始化期构造短字符串，唯一抛出路径是 bad_alloc；测试进程对内存耗尽没有恢复语义
// （既有同类件按同口径豁免，见 src/aurora/render/font_discovery.cpp）。
// NOLINTBEGIN(bugprone-throwing-static-initialization)
const Locale AURORA_WINDOW_LOCALE{.language = "zh", .script = "Hans", .region = "CN"};
const Locale AURORA_SUBTREE_LOCALE{.language = "en"};
// NOLINTEND(bugprone-throwing-static-initialization)

/// Headless 窗口：固定尺寸 + 关闭脏追踪（否则无脏的下一帧被整帧跳过，根注入无从复评）。
auto make_window(const std::string &name) -> std::unique_ptr<Window> {
    HeadlessOptions opts;
    opts.size = Size{.width = 400.0F, .height = 200.0F};
    opts.title = name;
    opts.png_path = (std::filesystem::path(testing::isolation::temp_dir()) / (name + ".png")).string();
    auto created = create_window(opts);
    AURORA_TEST_REQUIRE_MSG(created.ok(), "create_window(HeadlessOptions) failed");
    std::unique_ptr<Window> win = std::move(created.value());
    win->enable_dirty_tracking(false);
    return win;
}

/// 逐帧记录本控件读到的 locale 注入值（未注入记 nullopt）的叶子探针。
///
/// 用自建控件而非 `LayoutBuilder`：后者只在约束变化 / 闭包替换时重跑 builder，同一棵树连投
/// 两帧观察不到「第二帧才生效」。探针不禁布局缓存——「换档那帧整子树重排」正是本文件要钉的
/// 行为之一（见 `Window::set_locale` 的子树缓存失效），缓存若短路则第二帧读不到新注入。
class LocaleObserver final : public Widget {
  public:
    std::vector<std::optional<Locale>> seen;  ///< 每帧一条：布局阶段读到的环境 locale。

    [[nodiscard]] auto type_name() const -> const char * override { return "LocaleObserver"; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const auto *loc = ctx.environment<Locale>();
        seen.push_back(loc != nullptr ? std::optional<Locale>{*loc} : std::nullopt);
        return c.max;  // 撑满父约束（无子节点，尺寸不参与断言）
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
};

/// 逐帧记录「按环境词表解析出的显示串」的叶子探针（未登记 / 未命中时读回空串）。
class CatalogObserver final : public Widget {
  public:
    explicit CatalogObserver(MessageId id) : id_(id) {}

    std::vector<std::string> seen;  ///< 每帧一条：布局阶段解析出的显示串。

    [[nodiscard]] auto type_name() const -> const char * override { return "CatalogObserver"; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const auto *lp = ctx.environment<Locale>();
        LocalizedString s = LocalizedString::tr(id_);
        seen.push_back(s.resolve(&catalog_of(ctx), (lp != nullptr) ? *lp : Locale{}));
        return c.max;
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}

  private:
    MessageId id_;  ///< 待解析词条 Id。
};

/// 按树形取本控件的直接子控件（const 遍历，取首个；无子则 nullptr）。
[[nodiscard]] auto first_child(const Widget &w) -> const Widget * {
    const Widget *found = nullptr;
    w.for_each_child([&found](const Widget &child) -> void {
        if (found == nullptr) {
            found = &child;
        }
    });
    return found;
}

/// 逐帧记录本控件读到的根级方向注入（未注入记 nullopt）的叶子探针。
class DirectionObserver final : public Widget {
  public:
    std::vector<std::optional<TextDirection>> seen;  ///< 每帧一条：布局阶段读到的环境方向。

    [[nodiscard]] auto type_name() const -> const char * override { return "DirectionObserver"; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const auto *dir = ctx.environment<Directionality>();
        seen.push_back(dir != nullptr ? std::optional<TextDirection>{dir->direction} : std::nullopt);
        return c.max;
    }

    auto on_paint(Painter & /*p*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/) -> void override {}
};

/// 宿主显式方向的现场还原：`set_directionality` 是进程级状态，用例结束后必须复位，
/// 否则会污染同进程内按内容 guess 的其他用例（`Environment` 无撤销接口，故只能改回来）。
class ScopedHostDirection {
  public:
    explicit ScopedHostDirection(TextDirection dir) { set_directionality(Directionality{.direction = dir}); }
    ~ScopedHostDirection() { current_directionality() = Directionality{}; }
    ScopedHostDirection(const ScopedHostDirection &) = delete;
    auto operator=(const ScopedHostDirection &) -> ScopedHostDirection & = delete;
    ScopedHostDirection(ScopedHostDirection &&) = delete;
    auto operator=(ScopedHostDirection &&) -> ScopedHostDirection & = delete;
};

}  // namespace

AURORA_TEST_CASE(window_locale_reaches_the_tree_from_the_next_frame) {
    auto win = make_window("locale_inject");
    auto probe = std::make_shared<LocaleObserver>();
    Node node{probe};

    // 未设定：不注入，子树读到空指针（控件据此回落缺省档）。
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_CHECK_FALSE(probe->seen[0].has_value());

    // setter 只存值：窗口侧已读到新档，注入却要等下一次 prepare_context（即下一帧）才进树。
    win->set_locale(AURORA_WINDOW_LOCALE);
    AURORA_TEST_CHECK_EQ(testing::require_value(win->locale()).tag(), std::string("zh-Hans-CN"));

    // 换档自带动作：`set_locale` 在注入那帧清整子树缓存，故探针无需手工标脏即可重读环境。
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 2U);
    AURORA_TEST_REQUIRE_MSG(probe->seen[1].has_value(), "window locale is root-injected from the next frame");
    const Locale window_locale = testing::require_value(probe->seen[1]);
    AURORA_TEST_CHECK_EQ(window_locale.language, std::string("zh"));
    AURORA_TEST_CHECK_EQ(window_locale.script, std::string("Hans"));
    AURORA_TEST_CHECK_EQ(window_locale.region, std::string("CN"));
}

AURORA_TEST_CASE(locale_provider_subtree_still_overrides_window_locale) {
    auto win = make_window("locale_override");
    win->set_locale(AURORA_WINDOW_LOCALE);

    auto probe = std::make_shared<LocaleObserver>();
    Node node{LocaleProvider{AURORA_SUBTREE_LOCALE, Node{probe}}};
    (void)win->present_root(node);

    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_REQUIRE_MSG(probe->seen[0].has_value(), "subtree reads an injected locale");
    const Locale subtree_locale = testing::require_value(probe->seen[0]);
    AURORA_TEST_CHECK_EQ(subtree_locale.tag(), std::string("en"));
}

AURORA_TEST_CASE(provider_state_switch_reresolves_message_text) {
    auto win = make_window("locale_switch_text");
    MessageCatalog &catalog = default_catalog();
    // 词条由本用例自建（两档 ASCII 模板），既避开把译文写进源码，也让断言可读回字面值。
    AURORA_TEST_REQUIRE(catalog.register_vocabulary(1024U, std::vector<std::string>{"itest.items"}).ok());
    AURORA_TEST_REQUIRE(catalog.add(Locale{.language = "en"}, "itest.items", "count {n}").ok());
    AURORA_TEST_REQUIRE(catalog.add(Locale{.language = "de"}, "itest.items", "anzahl {n}").ok());
    catalog.set_default_locale(Locale{.language = "en"});
    const MessageId id = catalog.find_by_name("itest.items");
    AURORA_TEST_REQUIRE_MSG(id != AURORA_INVALID_MESSAGE_ID, "registered name resolves to a vocabulary Id");

    State<Locale> const locale_state{Locale{.language = "en"}};
    Node const text_node{Text{TextProps().set_content(LocalizedString::tr(id, {MessageArg{"n", std::int64_t{3}}}))}};
    Node node{LocaleProvider{locale_state, text_node}};
    (void)win->present_root(node);

    const Widget *rendered = first_child(node.widget());  // Provider 的直接子控件即那条 Text
    AURORA_TEST_REQUIRE_MSG(rendered != nullptr, "provider holds its child");
    AURORA_TEST_CHECK_EQ(rendered->accessibility_label(), std::string("count 3"));

    // 换档 = 只改外部 State：子树无任何自身脏标记，靠 Provider 的向下缓存失效整片重排重录。
    locale_state.set(Locale{.language = "de"});
    (void)win->present_root(node);
    AURORA_TEST_CHECK_EQ(rendered->accessibility_label(), std::string("anzahl 3"));

    // 再换回来：失效不是一次性的（否则第二次切换会停在上一档）。
    locale_state.set(Locale{.language = "en"});
    (void)win->present_root(node);
    AURORA_TEST_CHECK_EQ(rendered->accessibility_label(), std::string("count 3"));
}

AURORA_TEST_CASE(window_locale_drives_root_text_direction) {
    // 未设 locale 且宿主未表态：不注入方向，shaping 保持按内容 guess（默认行为不变）。
    auto win = make_window("locale_direction");
    auto probe = std::make_shared<DirectionObserver>();
    Node node{probe};
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_CHECK_FALSE(probe->seen[0].has_value());

    // 换成 RTL 语言：自下一帧起根级方向为 RTL。
    win->set_locale(Locale{.language = "ar"});
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 2U);
    AURORA_TEST_REQUIRE_MSG(probe->seen[1].has_value(), "locale drives root text direction from the next frame");
    AURORA_TEST_CHECK_EQ(testing::require_value(probe->seen[1]), TextDirection::RTL);

    // 再换回 LTR 语言：方向必须跟着回落（`Environment` 无撤销接口，靠每帧覆盖而非注入/撤注）。
    win->set_locale(Locale{.language = "en"});
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 3U);
    AURORA_TEST_REQUIRE_MSG(probe->seen[2].has_value(), "direction follows the locale back to LTR");
    AURORA_TEST_CHECK_EQ(testing::require_value(probe->seen[2]), TextDirection::LTR);
}

AURORA_TEST_CASE(explicit_host_direction_wins_over_locale) {
    // 宿主显式 set_directionality 后，即便 locale 是 LTR 语言也以宿主为准。
    const ScopedHostDirection guard{TextDirection::RTL};
    auto win = make_window("locale_direction_host");
    win->set_locale(Locale{.language = "en"});

    auto probe = std::make_shared<DirectionObserver>();
    Node node{probe};
    (void)win->present_root(node);

    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_REQUIRE_MSG(probe->seen[0].has_value(), "host direction is injected as the root value");
    AURORA_TEST_CHECK_EQ(testing::require_value(probe->seen[0]), TextDirection::RTL);

    // 宿主中途改口：下一帧即生效（两路都每帧写同一槽位）。
    {
        const ScopedHostDirection flip{TextDirection::LTR};
        (void)win->present_root(node);
        AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 2U);
        AURORA_TEST_REQUIRE_MSG(probe->seen[1].has_value(), "host switch takes effect on the next frame");
        AURORA_TEST_CHECK_EQ(testing::require_value(probe->seen[1]), TextDirection::LTR);
    }
}

AURORA_TEST_CASE(window_catalog_reaches_the_tree_from_the_next_frame) {
    auto win = make_window("catalog_inject");
    MessageCatalog custom;
    AURORA_TEST_REQUIRE(custom.register_vocabulary(6144U, std::vector<std::string>{"itest.scoped"}).ok());
    AURORA_TEST_REQUIRE(custom.add(Locale{.language = "en"}, "itest.scoped", "Scoped text").ok());
    const MessageId id{6144U};

    auto probe = std::make_shared<CatalogObserver>(id);
    Node node{probe};

    // 未设定：回落 default_catalog()，该 Id 未登记 → 查表 miss，读回 text（空串）。
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_CHECK_EQ(probe->seen[0], std::string(""));

    // setter 只存值；注入自下一次 prepare_context（即下一帧）生效。
    win->set_catalog(&custom);
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 2U);
    AURORA_TEST_CHECK_EQ(probe->seen[1], std::string("Scoped text"));

    // nullptr 是有效入参：覆盖成空指针后回落缺省目录（等于撤销此前设定的作用域）。
    win->set_catalog(nullptr);
    (void)win->present_root(node);
    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 3U);
    AURORA_TEST_CHECK_EQ(probe->seen[2], std::string(""));
}

AURORA_TEST_CASE(catalog_provider_subtree_still_overrides_window_catalog) {
    auto win = make_window("catalog_override");
    // 同一 Id / 同一规范名在两个目录里各登记一条不同模板：命中哪条即证明选中的是哪个目录。
    MessageCatalog window_catalog;
    AURORA_TEST_REQUIRE(window_catalog.register_vocabulary(7168U, std::vector<std::string>{"itest.scope2"}).ok());
    AURORA_TEST_REQUIRE(window_catalog.add(Locale{.language = "en"}, "itest.scope2", "Window text").ok());
    MessageCatalog subtree_catalog;
    AURORA_TEST_REQUIRE(subtree_catalog.register_vocabulary(7168U, std::vector<std::string>{"itest.scope2"}).ok());
    AURORA_TEST_REQUIRE(subtree_catalog.add(Locale{.language = "en"}, "itest.scope2", "Subtree text").ok());
    const MessageId id{7168U};

    win->set_catalog(&window_catalog);
    auto probe = std::make_shared<CatalogObserver>(id);
    Node node{MessageCatalogProvider{&subtree_catalog, Node{probe}}};
    (void)win->present_root(node);

    AURORA_TEST_REQUIRE_EQ(probe->seen.size(), 1U);
    AURORA_TEST_CHECK_EQ(probe->seen[0], std::string("Subtree text"));
}

AURORA_TEST_CASE(window_catalog_drives_rich_text_layout) {
    // RichText 在布局期按环境词表解析（`&catalog_of(ctx)`）：换窗口级目录后，同一片段源
    // 落出不同译文，宽度随之改变——证明布局路径确实走了作用域而非缺省目录。
    auto win = make_window("catalog_rich_text");
    MessageCatalog short_catalog;
    AURORA_TEST_REQUIRE(short_catalog.register_vocabulary(10240U, std::vector<std::string>{"itest.rt"}).ok());
    AURORA_TEST_REQUIRE(short_catalog.add(Locale{.language = "en"}, "itest.rt", "ok").ok());
    MessageCatalog long_catalog;
    AURORA_TEST_REQUIRE(long_catalog.register_vocabulary(10240U, std::vector<std::string>{"itest.rt"}).ok());
    AURORA_TEST_REQUIRE(long_catalog.add(Locale{.language = "en"}, "itest.rt", "a much longer scoped sentence").ok());
    const MessageId id{10240U};

    const std::vector<TextSpan> spans{TextSpan{.text = LocalizedString::tr(id), .font = Font{.size_pt = 18.0F}}};
    Node node{RichText{spans}};

    win->set_catalog(&short_catalog);
    (void)win->present_root(node);
    const float short_width = node.widget().size().width;

    win->set_catalog(&long_catalog);
    (void)win->present_root(node);
    const float long_width = node.widget().size().width;

    AURORA_TEST_CHECK_TRUE(short_width > 0.0F);
    AURORA_TEST_CHECK_TRUE(long_width > short_width);
}

}  // namespace aurora::test_cases::itest_locale_injection