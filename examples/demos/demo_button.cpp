// Button 控件 demo（三段式：1 Default / 2 Properties / 3 Linkages）：
//   1 Default    既有默认形态演示：点击计数 + variant 四档 + Small 档 + SVG 图标槽；
//                原文案、原初值、原段落顺序与相对排版原样保留。
//   2 Properties 20 项可调属性逐项样件：枚举全值、回落双例（inherited / explicit）与前置依赖标注。
//   3 Linkages   三条多属性联动：variant × 回落/显式 × ThemeProvider、enabled × 禁用色 × on_click、
//                图标单钮 × min 宽高 × 图标 size/gap 对带文字按钮排版的影响。
// manual-test anchors: TC-WIDGET-011 (keep default section text and coordinates)
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

/// 目标 SVG 画布边长：与图标槽的边长解耦（控件按槽边长重光栅化）。
constexpr int AURORA_SVG_BOX = 32;

/// @brief 以只含 `<rect>` 的最小 SVG 描述一个图标（内置 SVG 子集光栅器支持）。
/// @param size 画布边长。
/// @param rects 若干 [x, y, w, h] 矩形（白色填充，绘制时按按钮文字色重新着色）。
/// @return SVG 源字节。
auto svg_from_rects(int size, const std::vector<std::array<int, 4>> &rects) -> std::vector<std::uint8_t> {
    std::string s = R"(<svg xmlns="http://www.w3.org/2000/svg" width=")" + std::to_string(size) + R"(" height=")" +
                    std::to_string(size) + R"(">)";
    for (const auto &r : rects) {
        s += R"(<rect x=")" + std::to_string(r[0]) + R"(" y=")" + std::to_string(r[1]) + R"(" width=")" +
             std::to_string(r[2]) + R"(" height=")" + std::to_string(r[3]) + R"(" fill="#FFFFFF"/>)";
    }
    s += "</svg>";
    return {s.begin(), s.end()};
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto counter = std::make_shared<au::State<int>>(0);
    // 计数显示与计数器共享同一响应式 State：点击事件里更新它，每帧重绘即反映最新值，
    // 否则计数文本在建树时一次性求值后永不更新，点击看似「没有反应」。
    auto count_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"count = 0"});

    const auto apply = [counter, count_text](int next) -> void {
        counter->set(next);
        count_text->set(au::LocalizedString{"count = " + std::to_string(next)});
        AURORA_LOG_INFO("demo_button", "count = " + std::to_string(next));
    };

    au::Button b_minus{au::ButtonProps().set_label(au::LocalizedString{"-1"})};
    b_minus.on_click = [counter, apply]() -> void { apply(counter->get() - 1); };
    au::Button b_plus{au::ButtonProps().set_label(au::LocalizedString{"+1"})};
    b_plus.on_click = [counter, apply]() -> void { apply(counter->get() + 1); };
    au::Button b_reset{au::ButtonProps().set_label(au::LocalizedString{"reset"})};
    b_reset.on_click = [apply]() -> void { apply(0); };

    au::Row btn_row{
        std::move(b_minus),
        std::move(b_plus),
        std::move(b_reset),
        au::Text{au::TextProps().set_content(*count_text)},
    };
    btn_row.set_gap(12);  // 相邻按钮间的水平间距（主轴为水平，真正的 gap）

    // 视觉档位：同一枚控件按 variant 取四组回落点（底色 / 文字色 / 描边），不再每个调用点手抄色值。
    au::Button v_filled{au::ButtonProps().set_label(au::LocalizedString{"Filled"})};
    au::Button v_tonal{au::ButtonProps().set_label(au::LocalizedString{"Tonal"}).set_variant(au::ButtonVariant::Tonal)};
    au::Button v_outlined{
        au::ButtonProps().set_label(au::LocalizedString{"Outlined"}).set_variant(au::ButtonVariant::Outlined)};
    au::Button v_text{au::ButtonProps().set_label(au::LocalizedString{"Text"}).set_variant(au::ButtonVariant::Text)};
    au::Row variant_row{std::move(v_filled), std::move(v_tonal), std::move(v_outlined), std::move(v_text)};
    variant_row.set_gap(12);

    // 尺寸档与字重：Small 档换一组间距 / 字阶回落点，字重单独表态（标题行口径）。
    au::Button compact{au::ButtonProps()
                           .set_label(au::LocalizedString{"Small tier"})
                           .set_size_tier(au::ButtonSizeTier::Small)
                           .set_font_weight(au::FontWeight::Medium)};
    au::Row metric_row{std::move(compact)};

    // SVG 图标：应用侧先把资产注册进 IconRegistry（语义名 → IconData），按钮只引用名字；
    // 控件按槽边长重光栅化，并以本帧文字色着色。
    au::icon::IconRegistry::register_icon(
        "plus", au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{12, 4, 8, 24}, {4, 12, 24, 8}}), "plus"));
    au::icon::IconRegistry::register_icon(
        "minus", au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{6, 14, 20, 4}}), "minus"));

    // 前导槽走语义名：可入 JSON，重建后仍生效；size / gap 不表态则按文字高度与 spacing.small 兜底。
    au::Button icon_leading{au::ButtonProps()
                                .set_label(au::LocalizedString{"Add"})
                                .set_leading_icon(au::IconSlot{.name = "plus", .size = 16.0F, .gap = 6.0F})};
    // 尾随槽直接给 IconData 字面：代码侧资产不入 JSON，重建后该槽为空（与 Icon 控件同口径）。
    au::Button icon_trailing{
        au::ButtonProps()
            .set_label(au::LocalizedString{"Remove"})
            .set_trailing_icon(
                au::IconSlot{.data = au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{6, 14, 20, 4}}), "minus"),
                             .size = 16.0F,
                             .gap = 6.0F})};
    // 空标签 + 单槽：图标钮形态，槽自身在按钮盒内居中。
    au::Button icon_only{au::ButtonProps()
                             .set_label(au::LocalizedString{""})
                             .set_leading_icon(au::IconSlot{.name = "plus", .size = 18.0F})};
    au::Row icon_row{std::move(icon_leading), std::move(icon_trailing), std::move(icon_only)};
    icon_row.set_gap(12);

    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"Button widget"},
        au::Text{au::LocalizedString{"Click button to change counter (visible in run log)"}},
        std::move(btn_row),
        std::move(variant_row),
        std::move(metric_row),
        au::Text{au::LocalizedString{"SVG icons: leading / trailing / icon-only"}},
        std::move(icon_row),
    };

    // =================== 2 Properties ===================
    const auto make_button = [](au::ButtonProps props) -> au::Node { return au::Button{std::move(props)}; };
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 8.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };

    std::vector<au::Node> props;

    props.push_back(
        demo_prop_specimen("label: custom button text", make_button(au::ButtonProps().set_label("Custom label"))));

    props.push_back(demo_prop_specimen(
        "variant: Filled | Tonal | Outlined | Text",
        make_row({make_button(au::ButtonProps().set_label("Filled").set_variant(au::ButtonVariant::Filled)),
                  make_button(au::ButtonProps().set_label("Tonal").set_variant(au::ButtonVariant::Tonal)),
                  make_button(au::ButtonProps().set_label("Outlined").set_variant(au::ButtonVariant::Outlined)),
                  make_button(au::ButtonProps().set_label("Text").set_variant(au::ButtonVariant::Text))})));

    props.push_back(demo_prop_specimen(
        "size_tier: Small | Medium (default)",
        make_row({make_button(au::ButtonProps().set_label("Small").set_size_tier(au::ButtonSizeTier::Small)),
                  make_button(au::ButtonProps().set_label("Medium").set_size_tier(au::ButtonSizeTier::Medium))})));

    props.push_back(demo_prop_pair("color: inherited (by_variant Filled) / explicit",
                                   make_button(au::ButtonProps().set_label("Inherited")),
                                   make_button(au::ButtonProps().set_label("Explicit").set_color(pal::AURORA_ACCENT))));

    props.push_back(demo_prop_pair(
        "on_color: inherited (by_variant Filled) / explicit", make_button(au::ButtonProps().set_label("Inherited")),
        make_button(au::ButtonProps().set_label("Explicit").set_on_color(au::Color{250, 204, 21}))));

    props.push_back(demo_prop_pair(
        "disabled_color: inherited (by_variant Filled) / explicit (with enabled=false)",
        make_button(au::ButtonProps().set_label("Disabled").set_enabled(false)),
        make_button(
            au::ButtonProps().set_label("Disabled").set_enabled(false).set_disabled_color(au::Color{253, 164, 175}))));

    props.push_back(demo_prop_pair("font_size: inherited (type_scale body_medium) / explicit 20",
                                   make_button(au::ButtonProps().set_label("Inherited")),
                                   make_button(au::ButtonProps().set_label("Explicit 20").set_font_size(20.0F))));

    props.push_back(demo_prop_specimen(
        "font_weight: Thin | ExtraLight | Light | Normal | Medium | SemiBold | Bold | ExtraBold | Black",
        demo_group(
            {make_row(
                 {make_button(au::ButtonProps().set_label("Thin").set_font_weight(au::FontWeight::Thin)),
                  make_button(au::ButtonProps().set_label("ExtraLight").set_font_weight(au::FontWeight::ExtraLight)),
                  make_button(au::ButtonProps().set_label("Light").set_font_weight(au::FontWeight::Light)),
                  make_button(au::ButtonProps().set_label("Normal").set_font_weight(au::FontWeight::Normal)),
                  make_button(au::ButtonProps().set_label("Medium").set_font_weight(au::FontWeight::Medium))}),
             make_row({make_button(au::ButtonProps().set_label("SemiBold").set_font_weight(au::FontWeight::SemiBold)),
                       make_button(au::ButtonProps().set_label("Bold").set_font_weight(au::FontWeight::Bold)),
                       make_button(au::ButtonProps().set_label("ExtraBold").set_font_weight(au::FontWeight::ExtraBold)),
                       make_button(au::ButtonProps().set_label("Black").set_font_weight(au::FontWeight::Black))})},
            8.0F)));

    props.push_back(
        demo_prop_specimen("corner_radius: inherited (6, theme shapes.small) | explicit 0 | explicit 22",
                           make_row({make_button(au::ButtonProps().set_label("inherited")),
                                     make_button(au::ButtonProps().set_label("r=0").set_corner_radius(0.0F)),
                                     make_button(au::ButtonProps().set_label("r=22").set_corner_radius(22.0F))})));

    props.push_back(demo_prop_pair(
        "padding: inherited (Medium {12, 6, 12, 6}) / explicit symmetric {24, 12, 24, 12}",
        make_button(au::ButtonProps().set_label("Inherited")),
        make_button(au::ButtonProps()
                        .set_label("Explicit")
                        .set_padding(au::EdgeInsets{.left = 24.0F, .top = 12.0F, .right = 24.0F, .bottom = 12.0F}))));

    props.push_back(demo_prop_specimen(
        "padding: explicit asymmetric {left 32, top 4, right 8, bottom 12}",
        make_button(au::ButtonProps()
                        .set_label("Asymmetric")
                        .set_padding(au::EdgeInsets{.left = 32.0F, .top = 4.0F, .right = 8.0F, .bottom = 12.0F}))));

    props.push_back(demo_prop_specimen(
        "leading_icon.name: semantic name (IconRegistry pre-registered \"plus\")",
        make_button(au::ButtonProps().set_label("leading name").set_leading_icon(au::IconSlot{.name = "plus"}))));

    props.push_back(demo_prop_specimen(
        "leading_icon.data: direct IconData (minus SVG, not registered)",
        make_button(
            au::ButtonProps()
                .set_label("leading data")
                .set_leading_icon(au::IconSlot{
                    .data = au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{6, 14, 20, 4}}), "minus")}))));

    props.push_back(demo_prop_specimen(
        "leading_icon.size: 0 (fallback to text height) | explicit 24",
        make_row({make_button(au::ButtonProps().set_label("size=0").set_leading_icon(au::IconSlot{.name = "plus"})),
                  make_button(au::ButtonProps().set_label("size=24").set_leading_icon(
                      au::IconSlot{.name = "plus", .size = 24.0F}))})));

    props.push_back(demo_prop_specimen(
        "leading_icon.gap: 0 (fallback theme spacing.small) | explicit 16",
        make_row({make_button(au::ButtonProps().set_label("gap=0").set_leading_icon(au::IconSlot{.name = "plus"})),
                  make_button(au::ButtonProps().set_label("gap=16").set_leading_icon(
                      au::IconSlot{.name = "plus", .gap = 16.0F}))})));

    props.push_back(
        demo_prop_specimen("leading_icon: empty slot (name=\"\", data=nullopt -> no icon)",
                           make_button(au::ButtonProps().set_label("Empty slot").set_leading_icon(au::IconSlot{}))));

    props.push_back(demo_prop_specimen(
        "trailing_icon.name: semantic name (IconRegistry pre-registered \"plus\")",
        make_button(au::ButtonProps().set_label("trailing name").set_trailing_icon(au::IconSlot{.name = "plus"}))));

    props.push_back(demo_prop_specimen(
        "trailing_icon.data: direct IconData (minus SVG, not registered)",
        make_button(
            au::ButtonProps()
                .set_label("trailing data")
                .set_trailing_icon(au::IconSlot{
                    .data = au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{6, 14, 20, 4}}), "minus")}))));

    props.push_back(demo_prop_specimen(
        "trailing_icon.size: 0 (fallback to text height) | explicit 24",
        make_row({make_button(au::ButtonProps().set_label("size=0").set_trailing_icon(au::IconSlot{.name = "plus"})),
                  make_button(au::ButtonProps().set_label("size=24").set_trailing_icon(
                      au::IconSlot{.name = "plus", .size = 24.0F}))})));

    props.push_back(demo_prop_specimen(
        "trailing_icon.gap: 0 (fallback theme spacing.small) | explicit 16",
        make_row({make_button(au::ButtonProps().set_label("gap=0").set_trailing_icon(au::IconSlot{.name = "plus"})),
                  make_button(au::ButtonProps().set_label("gap=16").set_trailing_icon(
                      au::IconSlot{.name = "plus", .gap = 16.0F}))})));

    props.push_back(
        demo_prop_specimen("trailing_icon: empty slot (name=\"\", data=nullopt -> no icon)",
                           make_button(au::ButtonProps().set_label("Empty slot").set_trailing_icon(au::IconSlot{}))));

    props.push_back(
        demo_prop_specimen("enabled: true (default) | false",
                           make_row({make_button(au::ButtonProps().set_label("Enabled")),
                                     make_button(au::ButtonProps().set_label("Disabled").set_enabled(false))})));

    props.push_back(demo_prop_pair(
        "hover_color: inherited (theme hover) / explicit (hover to preview)",
        make_button(au::ButtonProps().set_label("Inherited")),
        make_button(au::ButtonProps().set_label("Explicit").set_hover_color(au::Color{236, 72, 153, 110}))));

    props.push_back(demo_prop_pair(
        "pressed_color: inherited (theme pressed) / explicit (press and hold to preview)",
        make_button(au::ButtonProps().set_label("Inherited")),
        make_button(au::ButtonProps().set_label("Explicit").set_pressed_color(au::Color{22, 163, 74, 120}))));

    props.push_back(demo_prop_specimen(
        "border_color: explicit with border_width=1",
        make_button(
            au::ButtonProps().set_label("Bordered").set_border_width(1.0F).set_border_color(pal::AURORA_ACCENT))));

    props.push_back(demo_prop_specimen(
        "border_width: 0 | 1 | 3 (with explicit border_color)",
        make_row({make_button(
                      au::ButtonProps().set_label("w=0").set_border_width(0.0F).set_border_color(pal::AURORA_ACCENT)),
                  make_button(
                      au::ButtonProps().set_label("w=1").set_border_width(1.0F).set_border_color(pal::AURORA_ACCENT)),
                  make_button(au::ButtonProps().set_label("w=3").set_border_width(3.0F).set_border_color(
                      pal::AURORA_ACCENT))})));

    props.push_back(demo_prop_pair(
        "disabled_text_color: inherited (theme outline) / explicit (with enabled=false)",
        make_button(au::ButtonProps().set_label("Disabled").set_enabled(false)),
        make_button(
            au::ButtonProps().set_label("Disabled").set_enabled(false).set_disabled_text_color(pal::AURORA_ACCENT))));

    props.push_back(
        demo_prop_specimen("min_width: inherited (content width) | explicit 200",
                           make_row({make_button(au::ButtonProps().set_label("OK")),
                                     make_button(au::ButtonProps().set_label("OK").set_min_width(200.0F))})));

    props.push_back(
        demo_prop_specimen("min_height: inherited (content height) | explicit 56",
                           make_row({make_button(au::ButtonProps().set_label("OK")),
                                     make_button(au::ButtonProps().set_label("OK").set_min_height(56.0F))})));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：variant 四档切换 × 未表态项随档位/主题换组 vs 显式项锁死（ThemeProvider 切换明暗）。
    auto variant_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"variant = Filled"});
    auto theme_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto dark_mode = std::make_shared<bool>(false);
    auto live_inherited = std::make_shared<au::Button>(au::ButtonProps().set_label("inherited"));
    auto live_explicit = std::make_shared<au::Button>(
        au::ButtonProps()
            .set_label("explicit")
            .set_color(pal::AURORA_ACCENT)
            .set_on_color(au::Color{255, 255, 255})
            .set_padding(au::EdgeInsets{.left = 24.0F, .top = 12.0F, .right = 24.0F, .bottom = 12.0F}));
    auto live_disabled_inherited =
        std::make_shared<au::Button>(au::ButtonProps().set_label("disabled inherited").set_enabled(false));
    auto live_disabled_explicit = std::make_shared<au::Button>(au::ButtonProps()
                                                                   .set_label("disabled explicit")
                                                                   .set_enabled(false)
                                                                   .set_disabled_color(au::Color{254, 202, 202}));

    const auto switch_variant = [variant_readout, live_in = live_inherited.get(), live_exp = live_explicit.get(),
                                 disabled_in = live_disabled_inherited.get(),
                                 disabled_exp = live_disabled_explicit.get()](au::ButtonVariant variant,
                                                                              const char *name) -> void {
        live_in->set_variant(variant);
        live_exp->set_variant(variant);
        disabled_in->set_variant(variant);
        disabled_exp->set_variant(variant);
        variant_readout->set(au::LocalizedString{"variant = " + std::string{name}});
    };

    au::Button switch_filled{au::ButtonProps().set_label("Filled")};
    switch_filled.on_click = [switch_variant]() -> void { switch_variant(au::ButtonVariant::Filled, "Filled"); };
    au::Button switch_tonal{au::ButtonProps().set_label("Tonal")};
    switch_tonal.on_click = [switch_variant]() -> void { switch_variant(au::ButtonVariant::Tonal, "Tonal"); };
    au::Button switch_outlined{au::ButtonProps().set_label("Outlined")};
    switch_outlined.on_click = [switch_variant]() -> void { switch_variant(au::ButtonVariant::Outlined, "Outlined"); };
    au::Button switch_text{au::ButtonProps().set_label("Text")};
    switch_text.on_click = [switch_variant]() -> void { switch_variant(au::ButtonVariant::Text, "Text"); };

    au::Button theme_toggle{au::ButtonProps().set_label("Toggle light / dark theme")};
    theme_toggle.on_click = [theme_state, theme_readout, dark_mode]() -> void {
        *dark_mode = !(*dark_mode);
        theme_state->set(*dark_mode ? au::Theme::dark() : au::Theme::light());
        theme_readout->set(au::LocalizedString{*dark_mode ? "theme = dark" : "theme = light"});
    };

    au::Column live_column{
        make_row({au::Node{live_inherited}, au::Node{live_explicit}}, 10.0F),
        make_row({au::Node{live_disabled_inherited}, au::Node{live_disabled_explicit}}, 10.0F),
        std::move(theme_toggle),
    };
    live_column.set_gap(8.0F);
    au::Node theme_box = au::ThemeProvider{*theme_state, std::move(live_column)};

    linkages.push_back(demo_group(
        {demo_prop_label("variant switch x fallback colors/padding vs explicit locks + ThemeProvider light/dark"),
         make_row(
             {std::move(switch_filled), std::move(switch_tonal), std::move(switch_outlined), std::move(switch_text)}),
         std::move(theme_box), au::Text{au::TextProps().set_content(*variant_readout)},
         au::Text{au::TextProps().set_content(*theme_readout)}},
        8.0F));

    // 联动 2：enabled 开关 × disabled_color / disabled_text_color 视觉 × on_click 计数是否增加（禁用拦截）。
    auto click_count = std::make_shared<int>(0);
    auto enabled_flag = std::make_shared<bool>(true);
    auto click_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"enabled = true | on_click count = 0"});
    const auto refresh_click_readout = [click_count, enabled_flag, click_readout]() -> void {
        click_readout->set(au::LocalizedString{"enabled = " + std::string{*enabled_flag ? "true" : "false"} +
                                               " | on_click count = " + std::to_string(*click_count)});
    };
    auto click_target = std::make_shared<au::Button>(au::ButtonProps()
                                                         .set_label("Click target")
                                                         .set_disabled_color(au::Color{229, 231, 235})
                                                         .set_disabled_text_color(au::Color{156, 163, 175}));
    click_target->on_click = [click_count, refresh_click_readout]() -> void {
        ++(*click_count);
        refresh_click_readout();
    };
    au::Button toggle_enabled{au::ButtonProps().set_label("Toggle enabled")};
    toggle_enabled.on_click = [target = click_target.get(), enabled_flag, refresh_click_readout]() -> void {
        *enabled_flag = !(*enabled_flag);
        target->set_enabled(*enabled_flag);
        refresh_click_readout();
    };
    au::Button hover_preview{au::ButtonProps()
                                 .set_label("Hover / press preview")
                                 .set_hover_color(au::Color{236, 72, 153, 110})
                                 .set_pressed_color(au::Color{22, 163, 74, 140})};

    linkages.push_back(
        demo_group({demo_prop_label("enabled toggle x disabled colors x on_click interception (disabled blocks count)"),
                    make_row({au::Node{click_target}, std::move(toggle_enabled), std::move(hover_preview)}, 10.0F),
                    au::Text{au::TextProps().set_content(*click_readout)},
                    demo_prop_label("hover_color / pressed_color explicit preview: hover or press the last button")},
                   8.0F));

    // 联动 3：图标单钮形态 × min_width / min_height 档位 × leading_icon size/gap 对带文字按钮排版的影响。
    auto icon_only_live = std::make_shared<au::Button>(
        au::ButtonProps().set_label("").set_leading_icon(au::IconSlot{.name = "plus", .size = 18.0F}));
    auto min_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"min_width / min_height = auto (0)"});
    const auto apply_min = [icon_live = icon_only_live.get(), min_readout](float edge) -> void {
        icon_live->set_min_width(edge);
        icon_live->set_min_height(edge);
        if (edge > 0.0F) {
            const std::string px = std::to_string(static_cast<int>(edge));
            min_readout->set(au::LocalizedString{"min_width / min_height = " + px + " x " + px});
        } else {
            min_readout->set(au::LocalizedString{"min_width / min_height = auto (0)"});
        }
    };
    au::Button preset_auto{au::ButtonProps().set_label("auto")};
    preset_auto.on_click = [apply_min]() -> void { apply_min(0.0F); };
    au::Button preset_32{au::ButtonProps().set_label("32 x 32")};
    preset_32.on_click = [apply_min]() -> void { apply_min(32.0F); };
    au::Button preset_48{au::ButtonProps().set_label("48 x 48")};
    preset_48.on_click = [apply_min]() -> void { apply_min(48.0F); };
    au::Button preset_64{au::ButtonProps().set_label("64 x 64")};
    preset_64.on_click = [apply_min]() -> void { apply_min(64.0F); };

    au::Button glyph_fallback{
        au::ButtonProps().set_label("size=0 gap=0").set_leading_icon(au::IconSlot{.name = "plus"})};
    au::Button glyph_explicit{au::ButtonProps()
                                  .set_label("size=24 gap=16")
                                  .set_leading_icon(au::IconSlot{.name = "plus", .size = 24.0F, .gap = 16.0F})};

    linkages.push_back(demo_group(
        {demo_prop_label("icon-only button x min_width / min_height presets x leading_icon size/gap on text buttons"),
         make_row({au::Node{icon_only_live}, std::move(preset_auto), std::move(preset_32), std::move(preset_48),
                   std::move(preset_64)},
                  10.0F),
         au::Text{au::TextProps().set_content(*min_readout)},
         demo_prop_label("text button leading_icon size/gap: fallback (0 / 0) vs explicit (24 / 16)"),
         make_row({std::move(glyph_fallback), std::move(glyph_explicit)}, 10.0F)},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    live_inherited.reset();
    live_explicit.reset();
    live_disabled_inherited.reset();
    live_disabled_explicit.reset();
    click_target.reset();
    icon_only_live.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Button · Aurora Demo", 520.0F, 440.0F, "button");
}
