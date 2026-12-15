// Button 控件 demo：点击按钮触发 on_click 回调，修改共享 State 并实时刷新计数显示；
// 图标一节演示把 SVG 资产装进按钮的前导 / 尾随图标槽（语义名与 IconData 两条通道）。
#include <array>
#include <cstdint>
#include <string>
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

    au::Node root = au::Column{
        GradientTitle{"Button widget"},
        au::Text{au::LocalizedString{"Click button to change counter (visible in run log)"}},
        std::move(btn_row),
        std::move(variant_row),
        std::move(metric_row),
        au::Text{au::LocalizedString{"SVG icons: leading / trailing / icon-only"}},
        std::move(icon_row),
    };
    return run_demo(Card{std::move(root)}, "Button · Aurora Demo", 520.0F, 440.0F);
}