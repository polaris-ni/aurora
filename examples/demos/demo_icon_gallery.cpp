// Icon / IconButton 控件 demo（图标组件）：应用侧注册语义名 → SVG 资产，展示尺寸档位、
// 显式着色与明暗两套主题下的取色；库不内置任何图标资产，全部资产由本示例自行提供。
// manual-test anchors: TC-WIDGET-011 (legacy gallery text and fallback PNG name preserved)
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

/// 目标 SVG 画布边长（与 IconData 的光栅目标尺寸解耦：由控件按 set_size 重光栅化）。
constexpr int AURORA_SVG_BOX = 32;

/// 以只含 `<rect>` 的最小 SVG 描述一个图标（内置 SVG 子集光栅器支持）。
/// @param size 画布边长。
/// @param rects 若干 [x, y, w, h] 矩形（黑色填充，最终由控件着色覆盖）。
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

/// 注册示例图标集（应用侧语义名 → IconData），库侧不预置任何条目。
auto register_sample_icons() -> void {
    au::icon::IconRegistry::clear();
    au::icon::IconRegistry::register_icon(
        "square", au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{4, 4, 24, 24}}), "square"));
    au::icon::IconRegistry::register_icon(
        "plus", au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{12, 4, 8, 24}, {4, 12, 24, 8}}), "plus"));
    au::icon::IconRegistry::register_icon(
        "minus", au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{6, 14, 20, 4}}), "minus"));
    au::icon::IconRegistry::register_icon(
        "frame",
        au::icon::IconData::svg(
            svg_from_rects(AURORA_SVG_BOX, {{4, 4, 24, 3}, {4, 25, 24, 3}, {4, 4, 3, 24}, {25, 4, 3, 24}}), "frame"));
}

/// 一行尺寸档位演示：同一 SVG 资产在 16 / 20 / 24 / 32 dp 下的绘制。
auto sizes_row(const au::Color &accent) -> au::Node {
    au::Icon s16{"square"};
    s16.set_size(au::IconSize::S16);
    au::Icon s20{"plus"};
    s20.set_size(au::IconSize::S20).set_color(accent);
    au::Icon s24{"minus"};
    s24.set_size(au::IconSize::S24);
    au::Icon s32{"frame"};
    s32.set_size(au::IconSize::S32).set_color(accent);
    return au::Row({std::move(s16), std::move(s20), std::move(s24), std::move(s32)}, au::RowProps().set_gap(24.0F));
}

/// 一行 IconButton 演示：常态 + 禁用态，覆盖四态取色的静态可见部分。
auto buttons_row() -> au::Node {
    au::IconButton normal{"plus"};
    normal.set_on_click([] {});
    normal.set_semantic_label("Add");
    au::IconButton disabled{"minus"};
    disabled.set_on_click([] {}).set_enabled(false).set_semantic_label("Remove");
    au::IconButton framed{"frame"};
    framed.set_on_click([] {}).set_semantic_label("Frame");
    return au::Row({std::move(normal), std::move(disabled), std::move(framed)}, au::RowProps().set_gap(16.0F));
}

/// 单侧（明或暗）主题下的整段图廊正文。
auto gallery_body(const au::Color &accent) -> au::Node {
    return au::Column(
        {
            au::Text{"Sizes: 16 / 20 / 24 / 32 dp"},
            sizes_row(accent),
            au::Text{"IconButton: normal / disabled / frame"},
            buttons_row(),
        },
        au::ColumnProps().set_gap(16.0F));
}

/// 把一段正文包进指定主题作用域。
auto themed(const au::Theme &theme, au::Node child) -> au::Node {
    return au::Node{std::make_shared<au::ThemeScope>(theme, std::move(child))};
}

auto make_row(std::vector<au::Node> children, float spacing) -> au::Node {
    au::Row row{std::move(children)};
    row.set_gap(spacing);
    return au::Node{std::move(row)};
}

template <typename Configure>
auto make_icon_button(const std::string &icon, const Configure &configure) -> au::Node {
    au::IconButton button{icon};
    configure(button);
    return au::Node{std::move(button)};
}

auto inline_plus_data() -> au::icon::IconData {
    return au::icon::IconData::svg(svg_from_rects(AURORA_SVG_BOX, {{12, 4, 8, 24}, {4, 12, 24, 8}}), "inline_plus");
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做 try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    register_sample_icons();

    const au::Color light_accent{37, 99, 235};
    const au::Color dark_accent{147, 197, 253};

    // =================== Legacy gallery reference ===================
    au::Node light_side = themed(au::Theme::light(), gallery_body(light_accent));
    au::Node dark_side = themed(au::Theme::dark(), gallery_body(dark_accent));

    au::Node legacy_root = au::Column(
        {
            GradientTitle{"Icon gallery"},
            gap(8),
            au::Text{"Light theme"},
            std::move(light_side),
            gap(12),
            au::Text{"Dark theme"},
            std::move(dark_side),
        },
        au::ColumnProps().set_gap(12.0F));
    au::Node legacy_card = au::Node{Card{std::move(legacy_root)}};

    // =================== 1 Default ===================
    auto click_count = std::make_shared<au::State<int>>(0);
    auto click_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"on_click count = 0"});
    const auto bump = [click_count, click_text]() -> void {
        click_count->set(click_count->get() + 1);
        click_text->set(au::LocalizedString{"on_click count = " + std::to_string(click_count->get())});
    };

    au::IconButton default_button{"plus"};
    default_button.set_on_click(bump);
    default_button.set_semantic_label("Add");
    au::Node default_body = demo_group(
        {demo_prop_label("default IconButton(\"plus\"): size 24 dp, padding 8 dp, inherited color, enabled"),
         make_row({au::Node{std::move(default_button)}, au::Text{au::TextProps().set_content(*click_text)}}, 12.0F)},
        8.0F);

    // =================== 2 Properties ===================
    const au::Color explicit_accent{236, 72, 153};
    std::vector<au::Node> props;

    {
        au::IconButton by_name{"plus"};
        by_name.set_on_click([] {});
        au::IconButton by_data{inline_plus_data()};
        by_data.set_on_click([] {});
        au::IconButton missing{"missing_icon"};
        missing.set_on_click([] {});
        au::IconButton empty{""};
        empty.set_on_click([] {});
        props.push_back(
            demo_group({demo_prop_label("icon: set_icon(string) / set_icon(IconData) / unknown name / empty name"),
                        make_row({demo_prop_specimen("name \"plus\"", au::Node{std::move(by_name)}),
                                  demo_prop_specimen("IconData direct", au::Node{std::move(by_data)}),
                                  demo_prop_specimen("unknown \"missing_icon\"", au::Node{std::move(missing)}),
                                  demo_prop_specimen("empty \"\"", au::Node{std::move(empty)})},
                                 12.0F)},
                       6.0F));
    }

    props.push_back(demo_group(
        {demo_prop_label("size: IconSize S16 / S20 / S24 / S32 and custom float 28 dp"),
         make_row(
             {demo_prop_specimen(
                  "S16", make_icon_button(
                             "plus", [](au::IconButton &b) { b.set_size(au::IconSize::S16).set_on_click([] {}); })),
              demo_prop_specimen(
                  "S20", make_icon_button(
                             "plus", [](au::IconButton &b) { b.set_size(au::IconSize::S20).set_on_click([] {}); })),
              demo_prop_specimen(
                  "S24", make_icon_button(
                             "plus", [](au::IconButton &b) { b.set_size(au::IconSize::S24).set_on_click([] {}); })),
              demo_prop_specimen(
                  "S32", make_icon_button(
                             "plus", [](au::IconButton &b) { b.set_size(au::IconSize::S32).set_on_click([] {}); })),
              demo_prop_specimen(
                  "float 28",
                  make_icon_button("plus", [](au::IconButton &b) { b.set_size(28.0F).set_on_click([] {}); }))},
             12.0F)},
        6.0F));

    props.push_back(demo_group(
        {demo_prop_label("padding: small 2 dp vs large 12 dp (outer hit box = size + 2 * padding)"),
         make_row({demo_prop_specimen(
                       "padding=2 -> 28 x 28",
                       make_icon_button("plus", [](au::IconButton &b) { b.set_padding(2.0F).set_on_click([] {}); })),
                   demo_prop_specimen(
                       "padding=12 -> 48 x 48",
                       make_icon_button("plus", [](au::IconButton &b) { b.set_padding(12.0F).set_on_click([] {}); }))},
                  16.0F)},
        6.0F));

    props.push_back(demo_prop_pair(
        "color: inherited (set_color(std::nullopt)) / explicit pink",
        make_icon_button("plus", [](au::IconButton &b) { b.set_color(std::nullopt).set_on_click([] {}); }),
        make_icon_button("plus",
                         [explicit_accent](au::IconButton &b) { b.set_color(explicit_accent).set_on_click([] {}); })));

    {
        au::IconButton labeled{"plus"};
        labeled.set_on_click([] {});
        labeled.set_semantic_label("Add item");
        const std::string resolved = labeled.accessibility_label();
        props.push_back(demo_prop_specimen(
            "semantic_label: set_semantic_label(\"Add item\") -> accessibility_label() = " + resolved,
            au::Node{std::move(labeled)}));
    }

    props.push_back(demo_group(
        {demo_prop_label("enabled: true / false (disabled dims and swallows clicks)"),
         make_row({demo_prop_specimen(
                       "enabled=true",
                       make_icon_button("plus", [](au::IconButton &b) { b.set_enabled(true).set_on_click([] {}); })),
                   demo_prop_specimen(
                       "enabled=false",
                       make_icon_button("plus", [](au::IconButton &b) { b.set_enabled(false).set_on_click([] {}); }))},
                  16.0F)},
        6.0F));

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：size × padding 对外盒命中面积的影响 + 点击反馈。
    {
        auto hit_readout =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"click a size/padding sample"});
        const auto set_hit = [hit_readout](const std::string &name) -> void {
            hit_readout->set(au::LocalizedString{"last hit: " + name});
        };
        au::Node small = make_icon_button("plus", [set_hit](au::IconButton &b) {
            b.set_size(au::IconSize::S16).set_padding(4.0F).set_on_click([set_hit] {
                set_hit("size=16 dp padding=4 dp -> hit box 24 x 24");
            });
        });
        au::Node medium = make_icon_button("plus", [set_hit](au::IconButton &b) {
            b.set_size(au::IconSize::S24).set_padding(8.0F).set_on_click([set_hit] {
                set_hit("size=24 dp padding=8 dp -> hit box 40 x 40");
            });
        });
        au::Node large = make_icon_button("plus", [set_hit](au::IconButton &b) {
            b.set_size(au::IconSize::S32).set_padding(12.0F).set_on_click([set_hit] {
                set_hit("size=32 dp padding=12 dp -> hit box 56 x 56");
            });
        });
        linkages.push_back(demo_group(
            {demo_prop_label(
                 "size dp x padding dp -> outer clickable box (labels show computed outer size; click each)"),
             make_row({demo_prop_specimen("size=16 padding=4 -> 24 x 24", std::move(small)),
                       demo_prop_specimen("size=24 padding=8 -> 40 x 40", std::move(medium)),
                       demo_prop_specimen("size=32 padding=12 -> 56 x 56", std::move(large))},
                      12.0F),
             au::Text{au::TextProps().set_content(*hit_readout)}},
            8.0F));
    }

    // 联动 2：enabled 开关 × on_click 计数 × 同步切换 semantic_label。
    {
        auto enabled_flag = std::make_shared<bool>(true);
        auto enabled_clicks = std::make_shared<au::State<int>>(0);
        auto enabled_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
        auto button = std::make_shared<au::IconButton>("plus");
        button->set_semantic_label("Add (enabled)");
        const auto refresh_enabled = [enabled_flag, enabled_clicks, enabled_readout]() -> void {
            const std::string state = *enabled_flag ? "enabled" : "disabled";
            const std::string label = *enabled_flag ? "Add (enabled)" : "Add (disabled)";
            enabled_readout->set(au::LocalizedString{"enabled = " + state + " | semantic_label = " + label +
                                                     " | on_click count = " + std::to_string(enabled_clicks->get())});
        };
        button->set_on_click([enabled_clicks, refresh_enabled]() -> void {
            enabled_clicks->set(enabled_clicks->get() + 1);
            refresh_enabled();
        });
        refresh_enabled();
        au::IconButton *button_raw = button.get();
        au::Node button_node{std::shared_ptr<au::Widget>(button)};
        button.reset();
        au::Button toggle{au::ButtonProps().set_label("toggle enabled / disabled")};
        toggle.on_click = [enabled_flag, button_raw, refresh_enabled]() -> void {
            *enabled_flag = !*enabled_flag;
            button_raw->set_enabled(*enabled_flag);
            button_raw->set_semantic_label(*enabled_flag ? "Add (enabled)" : "Add (disabled)");
            refresh_enabled();
        };
        linkages.push_back(demo_group(
            {demo_prop_label("enabled switch x on_click count x semantic_label suffix (disabled swallows clicks)"),
             make_row({std::move(button_node), std::move(toggle)}, 12.0F),
             au::Text{au::TextProps().set_content(*enabled_readout)}},
            8.0F));
    }

    // 联动 3：icon 语义名 / IconData 切换 × ThemeProvider 明暗切换（color 回落 vs 显式色）。
    {
        auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
        auto dark_mode = std::make_shared<bool>(false);
        auto icon_mode = std::make_shared<bool>(false);
        auto theme_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
        auto icon_readout =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"icon = semantic \"plus\""});
        auto inherited = std::make_shared<au::IconButton>("plus");
        inherited->set_color(std::nullopt).set_semantic_label("Inherited").set_on_click([] {});
        auto explicit_btn = std::make_shared<au::IconButton>("plus");
        explicit_btn->set_color(explicit_accent).set_semantic_label("Explicit").set_on_click([] {});
        au::IconButton *inherited_raw = inherited.get();
        au::IconButton *explicit_raw = explicit_btn.get();
        au::Node inherited_node{std::shared_ptr<au::Widget>(inherited)};
        au::Node explicit_node{std::shared_ptr<au::Widget>(explicit_btn)};
        inherited.reset();
        explicit_btn.reset();
        au::Node pair = make_row({demo_prop_specimen("color=nullopt (follows theme)", std::move(inherited_node)),
                                  demo_prop_specimen("color=explicit pink (stays fixed)", std::move(explicit_node))},
                                 16.0F);
        au::Node provider = au::Node{au::ThemeProvider{*theme_state, std::move(pair)}};
        au::Button theme_toggle{au::ButtonProps().set_label("toggle light / dark")};
        theme_toggle.on_click = [theme_state, dark_mode, theme_readout]() -> void {
            *dark_mode = !*dark_mode;
            theme_state->set(*dark_mode ? au::Theme::dark() : au::Theme::light());
            theme_readout->set(au::LocalizedString{*dark_mode ? "theme = dark" : "theme = light"});
        };
        au::Button icon_toggle{au::ButtonProps().set_label("toggle icon channel")};
        icon_toggle.on_click = [icon_mode, icon_readout, inherited_raw, explicit_raw]() -> void {
            *icon_mode = !*icon_mode;
            if (*icon_mode) {
                const au::icon::IconData data = inline_plus_data();
                inherited_raw->set_icon(data);
                explicit_raw->set_icon(data);
                icon_readout->set(au::LocalizedString{"icon = IconData direct (inline_plus)"});
            } else {
                inherited_raw->set_icon("square");
                explicit_raw->set_icon("square");
                icon_readout->set(au::LocalizedString{"icon = semantic \"square\""});
            }
        };
        linkages.push_back(demo_group(
            {demo_prop_label(
                 "icon channel switch x ThemeProvider light/dark: inherited color follows theme, explicit fixed"),
             std::move(provider), make_row({std::move(theme_toggle), std::move(icon_toggle)}, 12.0F),
             au::Text{au::TextProps().set_content(*icon_readout)},
             au::Text{au::TextProps().set_content(*theme_readout)}},
            8.0F));
    }

    // =================== Assemble ===================
    au::Column page{
        std::move(legacy_card),
        gap(16.0F),
        demo_section_block("1 Default", std::move(default_body)),
        gap(16.0F),
        demo_section_block("2 Properties", demo_group(std::move(props), 14.0F)),
        gap(16.0F),
        demo_section_block("3 Linkages", demo_group(std::move(linkages), 14.0F)),
    };
    page.set_cross_axis_alignment(au::CrossAxisAlignment::Stretch);

    return run_demo(au::Node{au::Scroll{std::move(page)}}, "Icon gallery - Aurora Demo", 640.0F, 560.0F);
}
