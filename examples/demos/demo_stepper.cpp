// Stepper 控件 demo（三段式）：
//   1 Default    —— 默认三步向导（Account / Profile / Confirm）。
//   2 Properties —— current / active_color / inactive_color / step_count（派生只读）与
//                   StepperStep 字段（label / label_source / validate）逐项样件。
//   3 Linkages   —— validate 校验门禁 × next()/prev() × on_complete/on_cancel 舞台；
//                   3 步短标题 vs 7 步长标题 × 固定窄容器；label_source × LocaleProvider 热切换。
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_step(std::string label, std::function<bool()> validate = nullptr) -> au::StepperStep {
    au::StepperStep step;
    step.label = std::move(label);
    step.validate = std::move(validate);
    return step;
}

auto make_steps(std::initializer_list<const char *> labels) -> std::vector<au::StepperStep> {
    std::vector<au::StepperStep> steps;
    steps.reserve(labels.size());
    for (const char *label : labels) {
        steps.push_back(make_step(label));
    }
    return steps;
}

auto localized_step(const char *fallback, std::uint32_t id) -> au::StepperStep {
    au::LocalizedString text = au::LocalizedString::tr(au::MessageId{.value = id});
    text.text = fallback;
    return au::StepperStep::localized(text);
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Stepper default_stepper{make_steps({"Account", "Profile", "Confirm"}), 0};
    au::Node default_body = au::Column{
        GradientTitle{"Stepper widget"},
        gap(12),
        au::Node{std::move(default_stepper)},
    };

    // =================== 2 Properties ===================
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 12.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
    const auto width_node = [](au::Node node, float width) -> au::Node {
        node->set_modifier(au::Modifier{}.width(width));
        return node;
    };
    const auto make_stepper = [](std::vector<au::StepperStep> steps, int current, auto &&configure) -> au::Node {
        au::Stepper widget{std::move(steps), current};
        configure(widget);
        return au::Node{std::move(widget)};
    };
    const auto stepper_plain = [](au::Stepper &) -> void {};
    const auto pair_block = [&](const std::string &label, au::Node inherited, au::Node explicit_node) -> au::Node {
        au::Row row{
            demo_prop_specimen("inherited", std::move(inherited)),
            demo_prop_specimen("explicit", std::move(explicit_node)),
        };
        row.set_gap(12.0F);
        return demo_group({demo_prop_label(label), au::Node{std::move(row)}}, 4.0F);
    };

    std::vector<au::Node> props;

    props.push_back(demo_group(
        {demo_prop_label("current: 0 | 1 | 2 (via set_current(int)); next()/prev() return bool"),
         make_stepper(make_steps({"Account", "Profile", "Done"}), 0, [](au::Stepper &s) { s.set_current(0); }),
         make_stepper(make_steps({"Account", "Profile", "Done"}), 0, [](au::Stepper &s) { s.set_current(1); }),
         make_stepper(make_steps({"Account", "Profile", "Done"}), 0, [](au::Stepper &s) { s.set_current(2); })},
        10.0F));

    props.push_back(
        pair_block("active_color: inherited (theme primary) / explicit orange (current step title color)",
                   width_node(make_stepper(make_steps({"Step A", "Step B"}), 0, stepper_plain), 320.0F),
                   width_node(make_stepper(make_steps({"Step A", "Step B"}), 0,
                                           [](au::Stepper &s) { s.set_active_color(au::Color{234, 88, 12}); }),
                              320.0F)));

    props.push_back(pair_block(
        "inactive_color: inherited (theme on_surface_variant) / explicit teal (non-current step title color)",
        width_node(make_stepper(make_steps({"Step A", "Step B"}), 0, stepper_plain), 320.0F),
        width_node(make_stepper(make_steps({"Step A", "Step B"}), 0,
                                [](au::Stepper &s) { s.set_inactive_color(au::Color{15, 118, 110}); }),
                   320.0F)));

    props.push_back(demo_group(
        {demo_prop_label("step_count: derived read-only from steps length (3 vs 5); steps().size() readout"),
         demo_prop_specimen("ctor 3 steps -> steps().size() = 3",
                            make_stepper(make_steps({"One", "Two", "Three"}), 1, stepper_plain)),
         demo_prop_specimen("ctor 5 steps -> steps().size() = 5",
                            make_stepper(make_steps({"One", "Two", "Three", "Four", "Five"}), 1, stepper_plain))},
        10.0F));

    au::StepperStep label_only = make_step("Label only");
    au::StepperStep source_step = au::StepperStep::localized(au::LocalizedString{"Label source"});
    au::StepperStep validate_step = make_step("Validate closure", []() -> bool { return true; });
    props.push_back(demo_group(
        {demo_prop_label(
             "StepperStep fields: label / label_source via localized() / validate closure; steps() accessor"),
         make_stepper({std::move(label_only), std::move(source_step), std::move(validate_step)}, 0, stepper_plain)},
        8.0F));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：validate 校验门禁 × TextInput 外部 State × next()/prev() × on_complete/on_cancel。
    auto input_text = std::make_shared<au::State<std::string>>("");
    auto blocked = std::make_shared<int>(0);
    auto completed = std::make_shared<int>(0);
    auto cancelled = std::make_shared<int>(0);
    auto gate_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto gate_banner = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"banner: in progress"});
    std::vector<au::StepperStep> gate_steps;
    gate_steps.push_back(make_step("Account", [input_text]() -> bool { return !input_text->get().empty(); }));
    gate_steps.push_back(make_step("Profile", [input_text]() -> bool { return input_text->get().size() >= 3; }));
    gate_steps.push_back(make_step("Confirm"));
    auto gate_stepper = std::make_shared<au::Stepper>(std::move(gate_steps), 0);
    const auto refresh_gate = [widget = gate_stepper.get(), input_text, blocked, completed, cancelled,
                               gate_readout]() -> void {
        gate_readout->set(au::LocalizedString{
            "current() = " + std::to_string(widget->current()) +
            " | is_last_step() = " + std::string{widget->is_last_step() ? "true" : "false"} + " | input length = " +
            std::to_string(input_text->get().size()) + " | blocked = " + std::to_string(*blocked) +
            " | complete = " + std::to_string(*completed) + " | cancel = " + std::to_string(*cancelled)});
    };
    refresh_gate();
    gate_stepper->set_on_complete([completed, gate_banner, refresh_gate]() -> void {
        ++(*completed);
        gate_banner->set(au::LocalizedString{"banner: completed! all validation passed"});
        refresh_gate();
    });
    gate_stepper->set_on_cancel([widget = gate_stepper.get(), cancelled, gate_banner, refresh_gate]() -> void {
        ++(*cancelled);
        widget->set_current(0);
        gate_banner->set(au::LocalizedString{"banner: cancelled -> reset to step 0"});
        refresh_gate();
    });
    au::TextInput gate_input{au::TextInputProps()
                                 .set_value(*input_text)
                                 .set_placeholder("Type account name (step 1 non-empty, step 2 >= 3)")};
    gate_input.set_on_changed([refresh_gate](const std::string &) -> void { refresh_gate(); });
    au::Button gate_next{au::ButtonProps().set_label("next()")};
    gate_next.on_click = [widget = gate_stepper.get(), blocked, refresh_gate]() -> void {
        const bool was_last = widget->is_last_step();
        const bool moved = widget->next();
        if (!moved && !was_last) {
            ++(*blocked);
        }
        refresh_gate();
    };
    au::Button gate_prev{au::ButtonProps().set_label("prev()")};
    gate_prev.on_click = [widget = gate_stepper.get(), refresh_gate]() -> void {
        widget->prev();
        refresh_gate();
    };
    au::Button gate_reset{au::ButtonProps().set_label("set_current(0)")};
    gate_reset.on_click = [widget = gate_stepper.get(), gate_banner, refresh_gate]() -> void {
        widget->set_current(0);
        gate_banner->set(au::LocalizedString{"banner: in progress"});
        refresh_gate();
    };
    linkages.push_back(demo_group(
        {demo_prop_label("StepperStep.validate x TextInput State<string> x next()/prev() x on_complete/on_cancel "
                         "(built-in Cancel/Next also work)"),
         au::Node{gate_stepper}, std::move(gate_input),
         make_row({std::move(gate_next), std::move(gate_prev), std::move(gate_reset)}, 8.0F),
         au::Text{au::TextProps().set_content(*gate_banner)}, au::Text{au::TextProps().set_content(*gate_readout)}},
        8.0F));

    // 联动 2：3 步短标题 vs 7 步长标题 × 固定窄容器宽度裁剪。
    au::Node short_three = make_stepper(make_steps({"One", "Two", "Done"}), 1, stepper_plain);
    au::Node long_seven =
        make_stepper(make_steps({"Account details", "Team profile", "Billing address", "Shipping address",
                                 "Payment method", "Review order", "Confirmation"}),
                     2, stepper_plain);
    long_seven->set_modifier(au::Modifier{}.width(320.0F).clip());
    linkages.push_back(demo_group(
        {demo_prop_label("steps scale x label length x fixed narrow width (clip): 3 short in 400 vs 7 long in 320"),
         make_row({demo_prop_specimen("3 short steps (steps().size()=3)", std::move(short_three)),
                   demo_prop_specimen("7 long steps in width=320 (steps().size()=7, clip)", std::move(long_seven))},
                  16.0F)},
        8.0F));

    // 联动 3：label_source（LocalizedString 词条源）× MessageCatalogProvider + LocaleProvider 热切换。
    au::MessageCatalog catalog;
    const au::Locale locale_en{.language = "en"};
    const au::Locale locale_fr{.language = "fr"};
    constexpr std::uint32_t base_id = 1000000U;
    const au::Result<void> registered =
        catalog.register_vocabulary(base_id, std::vector<std::string>{"demo.stepper.account", "demo.stepper.profile"});
    if (registered) {
        (void)catalog.add(locale_en, "demo.stepper.account", "Account");
        (void)catalog.add(locale_en, "demo.stepper.profile", "Profile");
        (void)catalog.add(locale_fr, "demo.stepper.account", "Compte");
        (void)catalog.add(locale_fr, "demo.stepper.profile", "Profil");
    }
    catalog.set_default_locale(locale_en);
    auto locale_state = std::make_shared<au::State<au::Locale>>(locale_en);
    auto locale_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"locale = en"});
    std::vector<au::StepperStep> localized_steps;
    localized_steps.push_back(localized_step("Account", base_id));
    localized_steps.push_back(localized_step("Profile", base_id + 1U));
    localized_steps.push_back(make_step("Confirm"));
    au::Stepper localized_stepper{std::move(localized_steps), 0};
    au::Node localized_provider = au::Node{au::MessageCatalogProvider{
        &catalog,
        au::Node{au::LocaleProvider{*locale_state, au::Node{Card{std::move(localized_stepper)}}}},
    }};
    au::Button locale_toggle{au::ButtonProps().set_label("switch locale (en / fr)")};
    locale_toggle.on_click = [locale_state, locale_readout]() -> void {
        const bool is_en = locale_state->get().language == "en";
        locale_state->set(is_en ? au::Locale{.language = "fr"} : au::Locale{.language = "en"});
        locale_readout->set(au::LocalizedString{is_en ? "locale = fr" : "locale = en"});
    };
    linkages.push_back(demo_group(
        {demo_prop_label("StepperStep::localized(label_source) x MessageCatalogProvider + LocaleProvider hot switch"),
         make_row({std::move(localized_provider), std::move(locale_toggle)}, 12.0F),
         au::Text{au::TextProps().set_content(*locale_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    gate_stepper.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Stepper · Aurora Demo", 820.0F, 520.0F, "stepper");
}
