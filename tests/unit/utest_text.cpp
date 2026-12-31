/// 测试类型: unit
/// 目标单元: include/aurora/widget/text.h
/// 测试说明: 覆盖 Text——默认属性不变量、链式 setter 落盘、非正字号降级与 validate_props、
/// 布局尺寸来自文本度量（折行填满、行高倍数、max_lines 截断、紧约束钳制）、序列化往返与 describe

#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "aurora/environment/environment.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/rhi/rhi_backend.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/widget/serialization.h"
#include "aurora/widget/text.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"

namespace aurora::test_cases::utest_text {
using aurora::testing::require_child;
using aurora::testing::require_child_at;
using aurora::testing::require_field;

using aurora::testing::require_value;

namespace {

using TextWeightSetter = TextProps &(TextProps::*)(FontWeight);
static_assert(std::is_same_v<decltype(&TextProps::set_font_weight), TextWeightSetter>);
static_assert(std::is_invocable_v<TextWeightSetter, TextProps &, FontWeight>);
static_assert(!std::is_invocable_v<TextWeightSetter, TextProps &, int>);

auto bounded(float w, float h) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = w, .height = h}};
}

/// 多词长句：在 80~100px 约束宽度下必然折成多行。
constexpr const char *AURORA_LONG_WORDS = "aaa bbb ccc ddd eee fff ggg hhh iii jjj";

}  // namespace

/// 探针：把只在库内消费的表态位提到可读位置（`present` 不升公共面）。
class TextProbe final : public Text {
  public:
    using Text::current_font;
    using Text::present;
};

AURORA_TEST_CASE(default_text_state_and_type_name) {
    const Text t;
    AURORA_TEST_CHECK_EQ(std::string{t.type_name()}, "Text");

    Json props = Json::object();
    t.serialize_props(props);
    // 必填行恒写；可空行只在表态时写——未表态与「显式写入同一生效值」在盘上第一次可区分。
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "content"), "");
    AURORA_TEST_CHECK_FALSE(props.contains("font_size"));
    AURORA_TEST_CHECK_FALSE(props.contains("max_lines"));
    AURORA_TEST_CHECK_FALSE(props.contains("soft_wrap"));
    AURORA_TEST_CHECK_FALSE(props.contains("line_height"));
    // 默认未显式设色 ⇒ 跟随主题 on_surface，「显式才输出」语义下 color 键不落盘。
    AURORA_TEST_CHECK_FALSE(props.contains("color"));
    // 文本溢出键已与基类 `overflow` 解耦：未表态时只落基类 OverflowStrategy 成员名，不落 `text_overflow`。
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "overflow"), std::string{"Visible"});
    AURORA_TEST_CHECK_FALSE(props.contains("text_overflow"));
    // 未表态行读回落点，与旧「恒写默认值」的生效值逐项相同。
    // 字号回落点是派生档（作用域主题的 `type_scale.body_medium`）：无作用域时取进程级明色基线 = 14pt。
    AURORA_TEST_CHECK_NEAR(t.font_size(BuildContext{}), 14.0F, 1e-4F);
    AURORA_TEST_CHECK_EQ(t.max_lines(), 0);
    AURORA_TEST_CHECK_TRUE(t.soft_wrap());
    AURORA_TEST_CHECK_NEAR(t.line_height(), 1.0F, 1e-4F);
}

AURORA_TEST_CASE(chain_setters_update_serialized_props) {
    Text t("hi");
    t.set_content("hello")
        .font_size(18.0F)
        .color(Color(10, 20, 30, 40))
        .bold()
        .set_align(TextAlign::Center)
        .set_max_lines(3)
        .set_soft_wrap(false)
        .set_line_height(1.5F);

    Json props = Json::object();
    t.serialize_props(props);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "content"), "hello");
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "font_size"), 18.0F, 1e-4F);
    const auto &color = *require_child(props, "color");
    AURORA_TEST_CHECK_EQ(require_child_at(color, 0)->as_or<int>(-1), 10);
    AURORA_TEST_CHECK_EQ(require_child_at(color, 3)->as_or<int>(-1), 40);
    AURORA_TEST_CHECK_EQ(require_field<int>(props, "max_lines"), 3);
    AURORA_TEST_CHECK_EQ(require_field<bool>(props, "soft_wrap"), false);
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "line_height"), 1.5F, 1e-4F);
}

AURORA_TEST_CASE(font_size_degrade_and_validate_props) {
    // font_size() 的降级路径：非正字号回落 14pt（需求 SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001），降级后属性合法。
    Text zero;
    zero.font_size(0.0F);
    Text neg;
    neg.font_size(-2.5F);
    for (const Text *t : {&zero, &neg}) {
        Json props = Json::object();
        t->serialize_props(props);
        AURORA_TEST_CHECK_NEAR(require_field<float>(props, "font_size"), 14.0F, 1e-4F);
        AURORA_TEST_CHECK_TRUE(t->validate_props().ok());
    }

    // 配置块构造可绕过降级路径，让 validate_props 真正拦截非法值。
    Text const bad{TextProps().set_font_size(0.0F)};
    AURORA_TEST_CHECK_FALSE(bad.validate_props().ok());
    Text const ok{TextProps().set_font_size(14.0F)};
    AURORA_TEST_CHECK_TRUE(ok.validate_props().ok());
}

AURORA_TEST_CASE(layout_width_tracks_text_metrics) {
    const Font f{};  // 默认 sans-serif 14pt，与 Text 默认一致
    Text short_t("x");
    LayoutEngine::layout(short_t, bounded(500.0F, 200.0F));
    // 未折行时宽度 = 文本度量 + 2px 常数；高度 = 单行行高 + 2px。
    AURORA_TEST_CHECK_NEAR(short_t.size().width, render::FontEngine::measure_width("x", f) + 2.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(short_t.size().height, render::FontEngine::measure_height(f) + 2.0F, 1e-4F);

    Text longer("xxxxxxx");
    LayoutEngine::layout(longer, bounded(500.0F, 200.0F));
    AURORA_TEST_CHECK_TRUE(longer.size().width > short_t.size().width);  // 更长文本更宽
    // 单行高度只依赖字号：内容不同同高。
    AURORA_TEST_CHECK_NEAR(longer.size().height, short_t.size().height, 1e-4F);
}

AURORA_TEST_CASE(soft_wrap_fills_width_on_overflow) {
    Text wrap(AURORA_LONG_WORDS);
    LayoutEngine::layout(wrap, bounded(100.0F, 5000.0F));
    // 固有宽度超限且 soft_wrap=true → 填满约束宽度。
    AURORA_TEST_CHECK_NEAR(wrap.size().width, 100.0F, 1e-4F);

    Text nowrap(AURORA_LONG_WORDS);
    nowrap.set_soft_wrap(false);
    LayoutEngine::layout(nowrap, bounded(100.0F, 5000.0F));
    // 不折行 → 单行高度明显低于折行结果。
    AURORA_TEST_CHECK_TRUE(nowrap.size().height < wrap.size().height);
}

AURORA_TEST_CASE(max_lines_limits_wrapped_height) {
    Text all(AURORA_LONG_WORDS);
    LayoutEngine::layout(all, bounded(80.0F, 5000.0F));

    Text one(AURORA_LONG_WORDS);
    one.set_max_lines(1);
    LayoutEngine::layout(one, bounded(80.0F, 5000.0F));

    AURORA_TEST_CHECK_TRUE(one.size().height < all.size().height);  // 截到 1 行更矮
}

AURORA_TEST_CASE(line_height_multiplier_scales_height) {
    Text base("hello");
    LayoutEngine::layout(base, bounded(500.0F, 2000.0F));
    Text tall("hello");
    tall.set_line_height(2.0F);
    LayoutEngine::layout(tall, bounded(500.0F, 2000.0F));
    // h = 行数 * 行高 * 倍数 + 2 → 2 倍行高时 tall = 2*base - 2（精确成立）。
    AURORA_TEST_CHECK_TRUE(tall.size().height > base.size().height);
    AURORA_TEST_CHECK_NEAR(tall.size().height, (2.0F * base.size().height) - 2.0F, 1e-4F);
}

AURORA_TEST_CASE(layout_clamps_into_tight_constraints) {
    Text t(AURORA_LONG_WORDS);
    LayoutEngine::layout(t, bounded(30.0F, 20.0F));
    AURORA_TEST_CHECK_NEAR(t.size().width, 30.0F, 1e-4F);  // 宽度钳到约束
    AURORA_TEST_CHECK_TRUE(t.size().height > 0.0F);
    AURORA_TEST_CHECK_TRUE(t.size().height <= 20.0F);
}

AURORA_TEST_CASE(serialize_deserialize_roundtrip) {
    Text src("source");
    src.font_size(16.0F)
        .color(Color(1, 2, 3, 4))
        .bold()
        .set_align(TextAlign::Center)
        .set_max_lines(2)
        .set_text_overflow(TextOverflow::Ellipsis)
        .set_soft_wrap(false)
        .set_line_height(1.25F)
        .set_decoration(TextDecoration::Underline)
        .set_background_color(Color(9, 8, 7, 6));

    Json props = Json::object();
    src.serialize_props(props);

    Text dst;
    dst.deserialize_props(props);
    AURORA_TEST_CHECK_NEAR(dst.font_size(BuildContext{}), 16.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(dst.text_align() == TextAlign::Center);
    AURORA_TEST_CHECK_EQ(dst.max_lines(), 2);
    AURORA_TEST_CHECK_FALSE(dst.soft_wrap());
    AURORA_TEST_CHECK_NEAR(dst.line_height(), 1.25F, 1e-4F);
    AURORA_TEST_CHECK_EQ(dst.font_weight(), FontWeight::Bold);  // bold() 经 JSON 往返

    // 再序列化比对枚举/颜色字段（不硬编码枚举拼写）。
    Json out = Json::object();
    dst.serialize_props(out);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "content"), "source");
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(out, "color"), 2)->as_or<int>(-1), 3);
    AURORA_TEST_CHECK_EQ(require_child_at(*require_child(out, "background_color"), 0)->as_or<int>(-1), 9);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(out, "text_overflow"),
                         require_field<std::string>(props, "text_overflow"));
    // decoration 按位组合按统一枚举契约序列化为成员名数组（PropCodec），非字符串。
    AURORA_TEST_CHECK_TRUE(*require_child(out, "decoration") == *require_child(props, "decoration"));
}

AURORA_TEST_CASE(describe_metadata_signals_and_resolved_text) {
    const auto d = Text::describe_static();
    AURORA_TEST_CHECK_EQ(std::string{d.name}, "Text");
    AURORA_TEST_CHECK_EQ(std::string{d.children_policy}, "none");
    bool has_content = false;
    for (const auto &p : d.properties) {
        if (std::string{p.name} == "content") {
            has_content = true;
        }
    }
    AURORA_TEST_CHECK_TRUE(has_content);

    // 自有信号：仅 content 一个。
    Text t("hi");
    StateSink signals;
    t.collect_signals(signals);
    AURORA_TEST_CHECK_EQ(signals.sources().size(), 1U);

    // resolved_text 在默认字符串表下原样返回。
    const BuildContext ctx;
    AURORA_TEST_CHECK_EQ(t.resolved_text(ctx), "hi");
}

AURORA_TEST_CASE(text_direction_serialize_and_unset_omitted) {
    // 显式 direction 序列化为 "RTL"/"LTR"；未设置（继承环境）时不输出键。
    Text rtl("مرحبا");
    rtl.set_direction(TextDirection::RTL);
    Json props = Json::object();
    rtl.serialize_props(props);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props, "direction"), std::string{"RTL"});

    TextProbe back;
    back.deserialize_props(props);
    AURORA_TEST_CHECK_TRUE(back.present(TextProps::direction_row()));
    AURORA_TEST_CHECK_TRUE(back.direction() == TextDirection::RTL);

    Text const inherit("inherit");
    Json plain = Json::object();
    inherit.serialize_props(plain);
    AURORA_TEST_CHECK_TRUE(!plain.contains("direction"));  // 继承语义不落盘
}

AURORA_TEST_CASE(text_start_end_alignment_follows_direction) {
    // End 对齐——LTR 靠右、RTL 靠左（Start 对称）。
    // 用折行文本的可视行验证：End 对齐时短行贴齐端侧，方向翻转后贴齐另一侧。
    const std::string words = "MMMM MMMM MMMM MMMM";
    const Font f{};
    const float natural = render::FontEngine::measure_width(words, f);
    // 取约束 = 固有宽的 60%：必然折行，第二行是短行（对齐偏移可见）。
    const float wrap_w = natural * 0.6F;

    auto leftmost_ink_of_second_line = [&](bool rtl) -> float {
        Text t(words);
        t.set_align(TextAlign::End);
        if (rtl) {
            t.set_direction(TextDirection::RTL);
        }
        LayoutEngine::layout(t, bounded(wrap_w, 500.0F));
        AURORA_TEST_REQUIRE_TRUE(t.size().height > render::FontEngine::measure_height(f));
        Painter p;
        p.begin(static_cast<int>(wrap_w) + 8, static_cast<int>(t.size().height) + 4);
        const BuildContext ctx;
        t.paint(p, Rect{.origin = Point{.x = 2.0F, .y = 2.0F}, .size = t.size()}, ctx);
        const float line_h = render::FontEngine::measure_height(f);
        const int y0 = static_cast<int>(line_h);  // 第二行（0-based 行 1）中部
        for (int x = 0; x < static_cast<int>(wrap_w) + 8; ++x) {
            if (p.get_pixel(x, y0 + static_cast<int>(line_h / 2.0F)) != Color{0, 0, 0, 0}) {
                return static_cast<float>(x);
            }
        }
        return -1.0F;
    };

    const float ltr_left = leftmost_ink_of_second_line(false);
    const float rtl_left = leftmost_ink_of_second_line(true);
    AURORA_TEST_CHECK_TRUE(ltr_left > 0.0F);
    AURORA_TEST_CHECK_TRUE(rtl_left > 0.0F);
    // End 对齐：LTR 短行贴右缘（左侧留白大），RTL 短行贴左缘。用相对断言（LTR 左缘明显
    // 大于 RTL 左缘）表达镜像语义，避免对绝对像素坐标（受字体 hinting/内边距抖动影响）
    // 做零容差约束——对齐项目既有像素测试的跨平台稳健约定。
    AURORA_TEST_CHECK_TRUE(ltr_left > rtl_left + 10.0F);
}

/// 造一个注入了指定主题的构建上下文（根级环境，无父指针）。
/// 返回 holder + ctx：`ctx.env` 指向 holder 内的 Environment，二者须在同作用域内使用
/// （调用方持有 holder 即保证环境存活；BuildContext 本就只供当帧读取）。
auto themed_ctx(const Theme &t) -> std::pair<std::shared_ptr<Environment>, BuildContext> {
    auto env = std::make_shared<Environment>();
    env->set_local(t);
    BuildContext ctx;
    ctx.env = env.get();
    return {std::move(env), ctx};
}

AURORA_TEST_CASE(text_color_follows_theme_when_unset) {
    // 两态语义：未显式设色时 resolve 取主题 on_surface；主题翻转 ⇒ 解析值翻转（换肤生效）。
    const BuildContext bare;  // 无注入：inherit_theme 回落 light（与 OS 未表态同口径）
    Text const t("hello");
    AURORA_TEST_CHECK(t.resolve_text_color(bare) == Color{0, 0, 0});  // light on_surface = 黑

    const auto [env, dark] = themed_ctx(Theme::dark());
    AURORA_TEST_CHECK(t.resolve_text_color(dark) == Color{0xFF, 0xFF, 0xFF});  // dark on_surface = 白
}

AURORA_TEST_CASE(text_explicit_color_overrides_theme) {
    // 对照组：显式设色不被主题覆盖（两态语义的另一半）。
    const auto [env, dark] = themed_ctx(Theme::dark());
    Text t("hello");
    t.color(Color{0xE0, 0x1B, 0x24});  // error 红，刻意区别于两档 on_surface
    AURORA_TEST_CHECK(t.resolve_text_color(dark) == Color{0xE0, 0x1B, 0x24});
}

AURORA_TEST_CASE(text_family_follows_theme_when_unset) {
    // 族名与字号同口径：未表态随主题 TypeScale 的平台族名，显式 .family() 压过主题且不入属性表。
    const BuildContext bare;
    AURORA_TEST_CHECK_EQ(inherit_font_family(bare), std::string{"sans-serif"});
    AURORA_TEST_CHECK_EQ(TextProbe{}.current_font(bare).family, std::string{"sans-serif"});

    const auto [env_win, win] = themed_ctx(Theme::from_style(ThemeStyle::Windows, ColorScheme::Light));
    (void)env_win;
    AURORA_TEST_CHECK_EQ(inherit_font_family(win), std::string{"Segoe UI Variable Text"});
    AURORA_TEST_CHECK_EQ(TextProbe{}.current_font(win).family, std::string{"Segoe UI Variable Text"});

    const auto [env_macos, macos] = themed_ctx(Theme::from_style(ThemeStyle::MacOs, ColorScheme::Light));
    (void)env_macos;
    AURORA_TEST_CHECK_EQ(TextProbe{}.current_font(macos).family, std::string{"SF Pro Text"});

    TextProbe stated;
    stated.set_content("hello");
    stated.family("Custom Family");
    AURORA_TEST_CHECK_EQ(stated.current_font(win).family, std::string{"Custom Family"});
    AURORA_TEST_CHECK_EQ(stated.current_font(bare).family, std::string{"Custom Family"});
    Json props = Json::object();
    stated.serialize_props(props);
    AURORA_TEST_CHECK_FALSE(props.contains("font_family"));
}

AURORA_TEST_CASE(text_and_base_overflow_schema_and_dual_key_roundtrip) {
    serialization::register_core_widgets();
    const Json schema = serialization::component_schema("Text");
    const auto *props = require_child(schema, "props");
    const auto find_row = [&](std::string_view name) -> const Json * {
        for (const auto &row : *props) {
            if (row.as_or<std::string_view>("name", std::string_view{}) == name) {
                return &row;
            }
        }
        return nullptr;
    };
    const auto *to_row = find_row("text_overflow");
    AURORA_TEST_REQUIRE(to_row != nullptr);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*to_row, "type"), "TextOverflow");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*to_row, "default"), "Clip");
    AURORA_TEST_CHECK_FALSE(to_row->contains("default_expr"));
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*to_row, "enum_cpp"), "TextOverflow");
    AURORA_TEST_CHECK_TRUE(to_row->contains("enum"));

    const auto *base_row = find_row("overflow");
    AURORA_TEST_REQUIRE(base_row != nullptr);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*base_row, "type"), "OverflowStrategy");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*base_row, "default"), "Visible");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*base_row, "enum_cpp"), "OverflowStrategy");
    const auto &enum_vals = *require_child(*base_row, "enum");
    AURORA_TEST_REQUIRE_EQ(enum_vals.size(), 4U);
    AURORA_TEST_CHECK_EQ(require_child_at(enum_vals, 0)->as_or<std::string>(std::string{}), "Visible");
    AURORA_TEST_CHECK_EQ(require_child_at(enum_vals, 1)->as_or<std::string>(std::string{}), "Hidden");
    AURORA_TEST_CHECK_EQ(require_child_at(enum_vals, 2)->as_or<std::string>(std::string{}), "Clip");
    AURORA_TEST_CHECK_EQ(require_child_at(enum_vals, 3)->as_or<std::string>(std::string{}), "Scroll");

    // 两个键互相独立：默认 Text 只写基类 overflow；显式表态后两键并存、往返互不覆盖。
    Text src("x");
    src.overflow_strategy(OverflowStrategy::Hidden);
    src.set_text_overflow(TextOverflow::Ellipsis);
    Json props_json = Json::object();
    src.serialize_props(props_json);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props_json, "overflow"), "Hidden");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(props_json, "text_overflow"), "Ellipsis");
    Text dst;
    dst.deserialize_props(props_json);
    AURORA_TEST_CHECK(dst.overflow_strategy() == OverflowStrategy::Hidden);
    AURORA_TEST_CHECK(dst.text_overflow() == TextOverflow::Ellipsis);
}

}  // namespace aurora::test_cases::utest_text
