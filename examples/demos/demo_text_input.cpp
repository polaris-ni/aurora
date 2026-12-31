// TextInput 控件 demo（三段式：1 Default / 2 Properties / 3 Linkages）：
//   1 Default    既有默认形态演示：空值占位输入框 + 预填 "Ada Lovelace" 输入框（原文案/顺序/坐标原样保留）。
//   2 Properties 20 项可调属性逐项样件：回落双例（inherited / explicit）、聚焦与选区前置说明。
//   3 Linkages   三条多属性联动：焦点舞台 × 聚焦配色 × on_focus_change 派生钩子、
//                编辑约束组合（obscure_text / read_only / max_length）、键盘提交与 direction / enabled 切换。
// manual-test anchors: TC-RENDER-013, TC-EVENT-011, TC-WIDGET-012, TC-WIDGET-013 (keep default section text and
// coordinates)
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

// 聚焦钩子观察用派生输入框：覆写真实 on_focus_change(bool) 并让 on_changed 计数分开上报。
class FocusProbeTextInput : public au::TextInput {
  public:
    FocusProbeTextInput(au::TextInputProps props, std::shared_ptr<au::State<au::LocalizedString>> focus_readout,
                        std::shared_ptr<au::State<au::LocalizedString>> change_readout)
        : au::TextInput(std::move(props)), focus_readout_(std::move(focus_readout)),
          change_readout_(std::move(change_readout)) {
        set_on_changed([this](const std::string &) -> void {
            ++change_events_;
            if (change_readout_) {
                change_readout_->set(au::LocalizedString{"on_changed events = " + std::to_string(change_events_)});
            }
        });
    }

    auto on_focus_change(bool focused) -> void override {
        au::TextInput::on_focus_change(focused);
        ++focus_events_;
        if (focus_readout_) {
            focus_readout_->set(au::LocalizedString{"on_focus_change events = " + std::to_string(focus_events_) +
                                                    (focused ? " (focused=true)" : " (focused=false)")});
        }
    }

  private:
    std::shared_ptr<au::State<au::LocalizedString>> focus_readout_;
    std::shared_ptr<au::State<au::LocalizedString>> change_readout_;
    int focus_events_ = 0;
    int change_events_ = 0;
};

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"TextInput widget"},
        gap(12),
        au::Text{au::LocalizedString{"Single-line text input"}},
        au::TextInput{au::TextInputProps().set_value("").set_placeholder("Type your name…")},
        gap(8),
        au::Text{au::LocalizedString{"Pre-filled value example"}},
        au::TextInput{au::TextInputProps().set_value("Ada Lovelace").set_placeholder("placeholder")},
    };

    // =================== 2 Properties ===================
    constexpr float pair_width = 224.0F;
    constexpr float trio_width = 148.0F;

    const auto make_input = [](au::TextInputProps props, float width = 0.0F) -> au::Node {
        auto input = std::make_shared<au::TextInput>(std::move(props));
        if (width > 0.0F) {
            input->set_modifier(au::Modifier{}.width(width));
        }
        return au::Node{input};
    };
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 10.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };

    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen("value: explicit text via set_value",
                                       make_input(au::TextInputProps().set_value("Editable value"))));

    props.push_back(
        demo_prop_specimen("placeholder: Placeholder text (with value=\"\")",
                           make_input(au::TextInputProps().set_value("").set_placeholder("Placeholder text"))));

    props.push_back(
        demo_prop_pair("font_size: inherited (type_scale body_medium) / explicit 20",
                       make_input(au::TextInputProps().set_value("Inherited"), pair_width),
                       make_input(au::TextInputProps().set_value("Explicit 20").set_font_size(20.0F), pair_width)));

    props.push_back(demo_prop_specimen(
        "corner_radius: inherited (0, sharp corners) | explicit 8 | explicit 20",
        make_row({make_input(au::TextInputProps().set_value("r=0"), trio_width),
                  make_input(au::TextInputProps().set_value("r=8").set_corner_radius(8.0F), trio_width),
                  make_input(au::TextInputProps().set_value("r=20").set_corner_radius(20.0F), trio_width)})));

    props.push_back(demo_prop_pair(
        "padding: inherited (12 all sides) / explicit symmetric {left 24, top 8, right 24, bottom 8}",
        make_input(au::TextInputProps().set_value("Inherited"), pair_width),
        make_input(au::TextInputProps()
                       .set_value("Explicit")
                       .set_padding(au::EdgeInsets{.left = 24.0F, .top = 8.0F, .right = 24.0F, .bottom = 8.0F}),
                   pair_width)));

    props.push_back(demo_prop_specimen(
        "padding: explicit asymmetric {left 32, top 6, right 8, bottom 6}",
        make_input(au::TextInputProps()
                       .set_value("Asymmetric padding")
                       .set_padding(au::EdgeInsets{.left = 32.0F, .top = 6.0F, .right = 8.0F, .bottom = 6.0F}))));

    props.push_back(
        demo_prop_pair("box_height: inherited (theme controls.control_height) / explicit 58",
                       make_input(au::TextInputProps().set_value("Inherited"), pair_width),
                       make_input(au::TextInputProps().set_value("Explicit 58").set_box_height(58.0F), pair_width)));

    props.push_back(demo_prop_pair(
        "cursor_color: inherited (theme on_surface) / explicit (with focus, click an input)",
        make_input(au::TextInputProps().set_value("Click to focus"), pair_width),
        make_input(au::TextInputProps().set_value("Click to focus").set_cursor_color(pal::AURORA_ACCENT), pair_width)));

    props.push_back(demo_prop_specimen(
        "enabled: true (default) | false",
        make_row({make_input(au::TextInputProps().set_value("Enabled"), pair_width),
                  make_input(au::TextInputProps().set_value("Disabled").set_enabled(false), pair_width)})));

    props.push_back(demo_prop_pair(
        "text_color: inherited (theme on_surface) / explicit",
        make_input(au::TextInputProps().set_value("Inherited text"), pair_width),
        make_input(au::TextInputProps().set_value("Explicit text").set_text_color(au::Color{180, 35, 24}),
                   pair_width)));

    props.push_back(
        demo_prop_pair("placeholder_color: inherited (theme on_surface_variant) / explicit (with value=\"\")",
                       make_input(au::TextInputProps().set_value("").set_placeholder("Placeholder"), pair_width),
                       make_input(au::TextInputProps()
                                      .set_value("")
                                      .set_placeholder("Placeholder")
                                      .set_placeholder_color(au::Color{37, 99, 235}),
                                  pair_width)));

    props.push_back(demo_prop_pair(
        "background: inherited (theme surface_container) / explicit",
        make_input(au::TextInputProps().set_value("Inherited"), pair_width),
        make_input(au::TextInputProps().set_value("Explicit").set_background(au::Color{238, 242, 255}), pair_width)));

    props.push_back(demo_prop_pair(
        "focused_background: inherited (theme surface_bright) / explicit (with focus, click an input)",
        make_input(au::TextInputProps().set_value("Click to focus"), pair_width),
        make_input(au::TextInputProps().set_value("Click to focus").set_focused_background(au::Color{224, 231, 255}),
                   pair_width)));

    props.push_back(demo_prop_pair(
        "border_color: inherited (theme outline) / explicit (with border_width=2)",
        make_input(au::TextInputProps().set_value("Inherited").set_border_width(2.0F), pair_width),
        make_input(
            au::TextInputProps().set_value("Explicit").set_border_width(2.0F).set_border_color(au::Color{180, 35, 24}),
            pair_width)));

    props.push_back(demo_prop_pair(
        "focused_border_color: inherited (theme primary) / explicit (with focus, click an input)",
        make_input(au::TextInputProps().set_value("Click to focus"), pair_width),
        make_input(au::TextInputProps().set_value("Click to focus").set_focused_border_color(au::Color{180, 35, 24}),
                   pair_width)));

    props.push_back(demo_prop_specimen(
        "border_width: 0 | 1 | 3 (with explicit border_color)",
        make_row({make_input(au::TextInputProps().set_value("w=0").set_border_width(0.0F), trio_width),
                  make_input(au::TextInputProps().set_value("w=1").set_border_width(1.0F), trio_width),
                  make_input(
                      au::TextInputProps().set_value("w=3").set_border_width(3.0F).set_border_color(pal::AURORA_ACCENT),
                      trio_width)})));

    auto sel_inherited = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Select me"));
    sel_inherited->set_modifier(au::Modifier{}.width(pair_width));
    auto sel_explicit = std::make_shared<au::TextInput>(
        au::TextInputProps().set_value("Select me").set_selection_color(au::Color{236, 72, 153, 140}));
    sel_explicit->set_modifier(au::Modifier{}.width(pair_width));
    au::Button select_inherited_btn{au::ButtonProps().set_label("Select all (inherited)")};
    select_inherited_btn.on_click = [input = sel_inherited.get()]() -> void {
        input->accessibility_set_selection(0, input->value().size());
    };
    au::Button select_explicit_btn{au::ButtonProps().set_label("Select all (explicit)")};
    select_explicit_btn.on_click = [input = sel_explicit.get()]() -> void {
        input->accessibility_set_selection(0, input->value().size());
    };
    au::Row sel_row{
        demo_prop_specimen("inherited", demo_group({au::Node{sel_inherited}, std::move(select_inherited_btn)}, 6.0F)),
        demo_prop_specimen("explicit", demo_group({au::Node{sel_explicit}, std::move(select_explicit_btn)}, 6.0F)),
    };
    sel_row.set_gap(16.0F);
    props.push_back(demo_group(
        {demo_prop_label("selection_color: inherited (theme primary, alpha 90) / explicit (click Select all)"),
         au::Node{std::move(sel_row)}},
        4.0F));

    props.push_back(
        demo_prop_pair("max_length: inherited (0, unlimited; 10 chars) / explicit 5 (typing capped at 5 code points)",
                       make_input(au::TextInputProps().set_value("0123456789"), pair_width),
                       make_input(au::TextInputProps().set_value("01234").set_max_length(5U), pair_width)));

    props.push_back(demo_prop_specimen(
        "read_only: false (default) | true (still selectable and copyable)",
        make_row({make_input(au::TextInputProps().set_value("Editable"), pair_width),
                  make_input(au::TextInputProps().set_value("Read only").set_read_only(true), pair_width)})));

    props.push_back(demo_prop_specimen(
        "obscure_text: false (default) | true (masked display)",
        make_row({make_input(au::TextInputProps().set_value("Plain text"), pair_width),
                  make_input(au::TextInputProps().set_value("secret42").set_obscure_text(true), pair_width)})));

    props.push_back(demo_prop_specimen(
        "direction: unstated (inherits environment) | LTR | RTL",
        make_row(
            {make_input(au::TextInputProps().set_value("inherit"), trio_width),
             make_input(au::TextInputProps().set_value("LTR text").set_direction(au::TextDirection::LTR), trio_width),
             make_input(au::TextInputProps().set_value("RTL text").set_direction(au::TextDirection::RTL),
                        trio_width)})));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：焦点舞台 —— FocusManager 真实切换焦点 × 聚焦态背景/边框/光标色 × on_focus_change 派生观察。
    auto focus_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"on_focus_change events = 0"});
    auto change_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"on_changed events = 0"});
    auto probe_input = std::make_shared<FocusProbeTextInput>(
        au::TextInputProps().set_value("Focus here").set_placeholder("Focus me"), focus_readout, change_readout);
    auto other_input = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Elsewhere"));

    const auto focus_widget = [](au::Widget *target) -> void {
        if (target == nullptr) {
            return;
        }
        auto *fm = au::resolve_focus_manager(*target);
        if (fm != nullptr) {
            fm->request_focus(target);
        }
    };
    au::Button focus_probe_btn{au::ButtonProps().set_label("Focus this input")};
    focus_probe_btn.on_click = [target = probe_input.get(), focus_widget]() -> void { focus_widget(target); };
    au::Button focus_other_btn{au::ButtonProps().set_label("Focus elsewhere")};
    focus_other_btn.on_click = [target = other_input.get(), focus_widget]() -> void { focus_widget(target); };

    linkages.push_back(demo_group(
        {demo_prop_label("focus stage: FocusManager switch x focused background/border x on_focus_change override"),
         au::Node{probe_input}, make_row({std::move(focus_probe_btn), std::move(focus_other_btn)}),
         au::Text{au::TextProps().set_content(*focus_readout)}, au::Text{au::TextProps().set_content(*change_readout)},
         demo_prop_label("other focus target: use Focus elsewhere to move focus away and clear the focused frame"),
         au::Node{other_input}},
        8.0F));

    // 联动 2：编辑约束组合 —— obscure_text（掩码）× read_only（只读）× max_length（截断）实控同一输入框。
    auto controlled_value = std::make_shared<au::State<std::string>>(std::string{"abc"});
    auto controlled_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "value = \"abc\" | length = 3 | obscure_text = false | read_only = false | max_length = 0"});
    auto controlled_input = std::make_shared<au::TextInput>(au::TextInputProps().set_value(*controlled_value));
    const auto refresh_controlled = [raw_input = controlled_input.get(), controlled_readout]() -> void {
        const std::string value = raw_input->value();
        const bool obscure = raw_input->obscure_text();
        const std::string preview = obscure ? std::string(value.size(), '*') : value;
        const std::string readout = "value = \"" + preview + "\" | length = " + std::to_string(value.size()) +
                                    " | obscure_text = " + std::string{obscure ? "true" : "false"} +
                                    " | read_only = " + std::string{raw_input->read_only() ? "true" : "false"} +
                                    " | max_length = " + std::to_string(raw_input->max_length());
        controlled_readout->set(au::LocalizedString{readout});
    };
    controlled_input->set_on_changed([refresh_controlled](const std::string &) -> void { refresh_controlled(); });

    au::Button toggle_obscure{au::ButtonProps().set_label("obscure_text")};
    toggle_obscure.on_click = [input = controlled_input.get(), refresh_controlled]() -> void {
        input->set_obscure_text(!input->obscure_text());
        refresh_controlled();
    };
    au::Button toggle_read_only{au::ButtonProps().set_label("read_only")};
    toggle_read_only.on_click = [input = controlled_input.get(), refresh_controlled]() -> void {
        input->set_read_only(!input->read_only());
        refresh_controlled();
    };
    auto max_limit_cycle = std::make_shared<int>(0);  // 0 -> 4 -> 8 -> 0
    au::Button cycle_max_length{au::ButtonProps().set_label("max_length")};
    cycle_max_length.on_click = [input = controlled_input.get(), max_limit_cycle, refresh_controlled]() -> void {
        const int next = (*max_limit_cycle == 0) ? 4 : ((*max_limit_cycle == 4) ? 8 : 0);
        *max_limit_cycle = next;
        input->set_max_length(next > 0 ? static_cast<std::size_t>(next) : std::size_t{0});
        refresh_controlled();
    };
    au::Button reset_controlled{au::ButtonProps().set_label("reset")};
    reset_controlled.on_click = [input = controlled_input.get(), max_limit_cycle, refresh_controlled]() -> void {
        *max_limit_cycle = 0;
        input->set_max_length(0U);
        input->set_obscure_text(false);
        input->set_read_only(false);
        input->set_value(std::string{"abc"});
        refresh_controlled();
    };

    linkages.push_back(demo_group(
        {demo_prop_label("edit constraints: obscure_text x read_only x max_length on one input (toggle with buttons)"),
         au::Node{controlled_input},
         make_row({std::move(toggle_obscure), std::move(toggle_read_only), std::move(cycle_max_length),
                   std::move(reset_controlled)},
                  8.0F),
         au::Text{au::TextProps().set_content(*controlled_readout)}},
        8.0F));

    // 联动 3：键盘提交与编辑通道 —— Enter 触发 on_submit 写入历史 State，direction 切换与 enabled 对照。
    auto submit_input = std::make_shared<au::TextInput>(
        au::TextInputProps().set_value("").set_placeholder("Type text and press Enter"));
    auto history = std::make_shared<std::vector<std::string>>();
    auto history_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"submitted history = (empty)"});
    auto submit_events = std::make_shared<int>(0);
    auto dir_label = std::make_shared<std::string>("inherited");
    auto submit_enabled = std::make_shared<bool>(true);
    auto mode_readout = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"direction = inherited | enabled = true | on_submit events = 0"});
    const auto refresh_mode = [submit_events, dir_label, submit_enabled, mode_readout]() -> void {
        mode_readout->set(au::LocalizedString{"direction = " + *dir_label +
                                              " | enabled = " + std::string{*submit_enabled ? "true" : "false"} +
                                              " | on_submit events = " + std::to_string(*submit_events)});
    };
    const auto refresh_history = [history, history_readout]() -> void {
        std::string joined;
        for (const auto &item : *history) {
            if (!joined.empty()) {
                joined += ", ";
            }
            joined += item;
        }
        history_readout->set(au::LocalizedString{joined.empty() ? std::string{"submitted history = (empty)"}
                                                                : "submitted history = [" + joined + "]"});
    };
    submit_input->set_on_submit(
        [history, submit_events, refresh_mode, refresh_history](const std::string &text) -> void {
            history->push_back(text);
            ++(*submit_events);
            refresh_mode();
            refresh_history();
        });

    au::Button dir_ltr{au::ButtonProps().set_label("direction = LTR")};
    dir_ltr.on_click = [input = submit_input.get(), dir_label, refresh_mode]() -> void {
        input->set_direction(au::TextDirection::LTR);
        *dir_label = "LTR";
        refresh_mode();
    };
    au::Button dir_rtl{au::ButtonProps().set_label("direction = RTL")};
    dir_rtl.on_click = [input = submit_input.get(), dir_label, refresh_mode]() -> void {
        input->set_direction(au::TextDirection::RTL);
        *dir_label = "RTL";
        refresh_mode();
    };
    au::Button toggle_submit_enabled{au::ButtonProps().set_label("enabled toggle")};
    toggle_submit_enabled.on_click = [input = submit_input.get(), submit_enabled, refresh_mode]() -> void {
        *submit_enabled = !(*submit_enabled);
        input->set_enabled(*submit_enabled);
        refresh_mode();
    };

    linkages.push_back(demo_group(
        {demo_prop_label("keyboard submit: press Enter to fire on_submit into history; direction / enabled toggles"),
         au::Node{submit_input},
         make_row({std::move(dir_ltr), std::move(dir_rtl), std::move(toggle_submit_enabled)}, 8.0F),
         au::Text{au::TextProps().set_content(*mode_readout)}, au::Text{au::TextProps().set_content(*history_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    // 树内节点已接管所有权；释放本地 shared_ptr，避免拆树时残留外部持有者触发父链脱落告警。
    sel_inherited.reset();
    sel_explicit.reset();
    probe_input.reset();
    other_input.reset();
    controlled_input.reset();
    submit_input.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "TextInput · Aurora Demo", 520.0F, 380.0F, "text_input");
}
