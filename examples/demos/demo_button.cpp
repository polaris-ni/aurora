// Button 控件 demo：点击按钮触发 on_click 回调，修改共享 State 并实时刷新计数显示。
#include "demo_common.h"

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
        printf("%d", next);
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

    au::Node root = au::Column{
        // GradientTitle{ "Button widget" },
        // gap(100),
        au::Text{au::LocalizedString{"Click button to change counter (visible in run log)"}},
        std::move(btn_row),
        std::move(variant_row),
        std::move(metric_row),
    };
    return run_demo(Card{std::move(root)}, "Button · Aurora Demo", 520.0F, 380.0F);
}