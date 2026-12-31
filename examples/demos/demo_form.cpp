// Form / FormField 控件 demo（三段式：Form 与 FormField 各自独立小节）：
//   旧版表单验证演示保留为参考区；
//   Form       —— gap 属性、公开方法 validate_all/submit/clear_errors 与三段联动（注册表单、
//                 清错后重验、gap 滑块实时改间距）；
//   FormField  —— error_text 派生只读属性、三种校验结果样件与三段联动（实时输入拉取时机、
//                 clear_error 后重验、运行期替换 validator）。
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_row(std::vector<au::Node> children, float spacing) -> au::Node {
    au::Row row{std::move(children)};
    row.set_gap(spacing);
    return au::Node{std::move(row)};
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== Legacy reference ===================
    auto legacy_name_input = std::make_shared<au::TextInput>();
    auto legacy_email_input = std::make_shared<au::TextInput>();

    au::FormField legacy_name_field{au::Node{std::shared_ptr<au::Widget>(legacy_name_input)},
                                    [legacy_name_input]() -> std::string { return legacy_name_input->value(); },
                                    au::validators::required("Name cannot be empty")};
    au::FormField legacy_email_field{au::Node{std::shared_ptr<au::Widget>(legacy_email_input)},
                                     [legacy_email_input]() -> std::string { return legacy_email_input->value(); },
                                     au::validators::combine({au::validators::required("Email cannot be empty"),
                                                              au::validators::email("Email format invalid")})};

    std::vector<au::Node> legacy_fields;
    legacy_fields.emplace_back(std::move(legacy_name_field));
    legacy_fields.emplace_back(std::move(legacy_email_field));
    auto legacy_form = std::make_shared<au::Form>(std::move(legacy_fields),
                                                  []() -> void { AURORA_LOG_INFO("demo", "Submit success!"); });

    au::Button legacy_submit{au::ButtonProps().set_label("Submit")};
    legacy_submit.on_click = [legacy_form]() -> void {
        AURORA_LOG_INFO("demo", legacy_form->submit() ? "Pass" : "Validation failed");
    };

    au::Node legacy_root = au::Column{
        GradientTitle{"Form validation"}, gap(12), au::Node{std::shared_ptr<au::Widget>(legacy_form)}, gap(12),
        std::move(legacy_submit),
    };
    au::Node legacy_card = au::Node{Card{std::move(legacy_root)}};

    // =================== Form ===================
    std::vector<au::Node> form_sections;

    // ---- Form 1 Default ----
    auto default_name = std::make_shared<au::TextInput>(au::TextInputProps().set_placeholder("Name"));
    auto default_email = std::make_shared<au::TextInput>(au::TextInputProps().set_placeholder("Email"));
    auto default_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"submit not called"});
    auto default_submits = std::make_shared<au::State<int>>(0);
    au::FormField default_name_field{au::Node{std::shared_ptr<au::Widget>(default_name)},
                                     [default_name]() -> std::string { return default_name->value(); },
                                     au::validators::required("Name is required")};
    au::FormField default_email_field{au::Node{std::shared_ptr<au::Widget>(default_email)},
                                      [default_email]() -> std::string { return default_email->value(); },
                                      au::validators::combine({au::validators::required("Email is required"),
                                                               au::validators::email("Email format invalid")})};
    std::vector<au::Node> default_fields;
    default_fields.emplace_back(std::move(default_name_field));
    default_fields.emplace_back(std::move(default_email_field));
    auto default_form =
        std::make_shared<au::Form>(std::move(default_fields), [default_submits, default_status]() -> void {
            default_submits->set(default_submits->get() + 1);
            default_status->set(
                au::LocalizedString{"on_submit fired, count = " + std::to_string(default_submits->get())});
        });
    au::Button default_submit{au::ButtonProps().set_label("Submit")};
    default_submit.on_click = [default_form, default_status, default_submits]() -> void {
        const bool ok = default_form->submit();
        default_status->set(au::LocalizedString{std::string{"submit() = "} + (ok ? "true" : "false") +
                                                " | on_submit count = " + std::to_string(default_submits->get())});
    };
    au::Node form_default_body = demo_group(
        {demo_prop_label("default Form: gap 8 dp, constructor with two FormFields, on_submit callback, submit()"),
         au::Node{std::shared_ptr<au::Widget>(default_form)}, std::move(default_submit),
         au::Text{au::TextProps().set_content(*default_status)}},
        8.0F);

    // ---- Form 2 Properties ----
    std::vector<au::Node> form_props;
    {
        const auto gap_form = [](float gap_value) -> au::Node {
            std::vector<au::Node> fields;
            for (int i = 1; i <= 3; ++i) {
                au::FormField field{au::Text{"Field " + std::to_string(i)}, []() -> std::string { return "ok"; },
                                    au::validators::required()};
                fields.emplace_back(std::move(field));
            }
            auto form = std::make_shared<au::Form>(std::move(fields));
            form->set_gap(gap_value);
            return au::Node{std::shared_ptr<au::Widget>(form)};
        };
        form_props.push_back(demo_group(
            {demo_prop_label("gap: set_gap(float) -> 0 dp / 12 dp / 28 dp with three FormFields (default 8 dp)"),
             make_row({demo_prop_specimen("gap=0", gap_form(0.0F)), demo_prop_specimen("gap=12", gap_form(12.0F)),
                       demo_prop_specimen("gap=28", gap_form(28.0F))},
                      16.0F)},
            6.0F));
    }
    {
        auto method_input = std::make_shared<au::TextInput>(au::TextInputProps().set_placeholder("Required text"));
        auto method_status =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"method lab: choose an action"});
        au::FormField method_field{au::Node{std::shared_ptr<au::Widget>(method_input)},
                                   [method_input]() -> std::string { return method_input->value(); },
                                   au::validators::required("Required text is missing")};
        std::vector<au::Node> method_fields;
        method_fields.emplace_back(std::move(method_field));
        auto method_form = std::make_shared<au::Form>(std::move(method_fields), [method_status]() -> void {
            method_status->set(au::LocalizedString{"on_submit fired: submit() returned true"});
        });
        au::Button validate_btn{au::ButtonProps().set_label("validate_all()")};
        validate_btn.on_click = [method_form, method_status]() -> void {
            const bool ok = method_form->validate_all();
            method_status->set(au::LocalizedString{std::string{"validate_all() = "} + (ok ? "true" : "false")});
        };
        au::Button submit_btn{au::ButtonProps().set_label("submit()")};
        submit_btn.on_click = [method_form, method_status]() -> void {
            const bool ok = method_form->submit();
            method_status->set(au::LocalizedString{std::string{"submit() = "} + (ok ? "true" : "false")});
        };
        au::Button clear_btn{au::ButtonProps().set_label("clear_errors()")};
        clear_btn.on_click = [method_form, method_status]() -> void {
            method_form->clear_errors();
            method_status->set(au::LocalizedString{"clear_errors() called: field errors cleared"});
        };
        form_props.push_back(demo_group(
            {demo_prop_label(
                 "public supplement: Form(children, on_submit) / validate_all() / submit() / clear_errors()"),
             au::Node{std::shared_ptr<au::Widget>(method_form)},
             make_row({std::move(validate_btn), std::move(submit_btn), std::move(clear_btn)}, 10.0F),
             au::Text{au::TextProps().set_content(*method_status)}},
            8.0F));
    }

    // ---- Form 3 Linkages ----
    std::vector<au::Node> form_linkages;

    // 联动 1：登录/注册小表单闭环（3 个 FormField + submit + validate_all + on_submit 计数）。
    {
        auto name_state = std::make_shared<au::State<std::string>>("");
        auto email_state = std::make_shared<au::State<std::string>>("");
        auto password_state = std::make_shared<au::State<std::string>>("");
        auto submit_count = std::make_shared<au::State<int>>(0);
        auto banner =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"banner: not submitted yet"});
        auto count_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"on_submit count = 0"});

        au::FormField name_field{
            au::TextInput{au::TextInputProps().set_value(*name_state).set_placeholder("Name (min 3)")},
            [name_state]() -> std::string { return name_state->get(); },
            au::validators::combine(
                {au::validators::required("Name is required"), au::validators::min_length(3, "Name too short")})};
        au::FormField email_field{
            au::TextInput{au::TextInputProps().set_value(*email_state).set_placeholder("Email (a@b.c)")},
            [email_state]() -> std::string { return email_state->get(); },
            au::validators::combine(
                {au::validators::required("Email is required"), au::validators::email("Email format invalid")})};
        au::FormField password_field{
            au::TextInput{au::TextInputProps().set_value(*password_state).set_placeholder("Password (min 6)")},
            [password_state]() -> std::string { return password_state->get(); },
            au::validators::combine({au::validators::required("Password is required"),
                                     au::validators::min_length(6, "Password too short")})};
        std::vector<au::Node> fields;
        fields.emplace_back(std::move(name_field));
        fields.emplace_back(std::move(email_field));
        fields.emplace_back(std::move(password_field));
        auto form = std::make_shared<au::Form>(
            std::move(fields), [name_state, email_state, submit_count, banner, count_text]() -> void {
                submit_count->set(submit_count->get() + 1);
                count_text->set(au::LocalizedString{"on_submit count = " + std::to_string(submit_count->get())});
                banner->set(au::LocalizedString{"banner: submitted name=" + name_state->get() +
                                                " email=" + email_state->get()});
            });
        au::Button submit_btn{au::ButtonProps().set_label("Submit (form.submit())")};
        submit_btn.on_click = [form, submit_count, banner]() -> void {
            if (!form->submit()) {
                banner->set(au::LocalizedString{"banner: submit() = false, errors shown, on_submit calls = " +
                                                std::to_string(submit_count->get())});
            }
        };
        au::Button validate_btn{au::ButtonProps().set_label("Validate all (validate_all())")};
        validate_btn.on_click = [form, submit_count, banner]() -> void {
            const bool ok = form->validate_all();
            banner->set(au::LocalizedString{std::string{"banner: validate_all() = "} + (ok ? "true" : "false") +
                                            ", on_submit calls = " + std::to_string(submit_count->get())});
        };
        form_linkages.push_back(demo_group(
            {demo_prop_label(
                 "register form: 3 FormFields (value_provider + validators) x submit() x validate_all() x on_submit"),
             au::Node{std::shared_ptr<au::Widget>(form)},
             make_row({std::move(submit_btn), std::move(validate_btn)}, 10.0F),
             au::Text{au::TextProps().set_content(*banner)}, au::Text{au::TextProps().set_content(*count_text)}},
            8.0F));
    }

    // 联动 2：clear_errors() 清掉错误但保留输入文本 × validate_all() 错误重现。
    {
        auto email_state = std::make_shared<au::State<std::string>>("bad-email");
        auto status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
        auto email_field = std::make_shared<au::FormField>(
            au::TextInput{au::TextInputProps().set_value(*email_state).set_placeholder("Email")},
            [email_state]() -> std::string { return email_state->get(); },
            au::validators::combine(
                {au::validators::required("Email is required"), au::validators::email("Email format invalid")}));
        au::FormField *email_raw = email_field.get();
        std::vector<au::Node> fields;
        fields.emplace_back(std::shared_ptr<au::Widget>(email_field));
        email_field.reset();
        auto form = std::make_shared<au::Form>(std::move(fields));
        au::Form *form_raw = form.get();
        const auto refresh_clear = [email_state, email_raw, status]() -> void {
            const std::string err = email_raw->error_text();
            status->set(au::LocalizedString{"input value = " + email_state->get() + " | error_text = \"" + err +
                                            "\" | has_error = " + (email_raw->has_error() ? "true" : "false")});
        };
        (void)form_raw->validate_all();
        refresh_clear();
        au::Button clear_btn{au::ButtonProps().set_label("clear_errors()")};
        clear_btn.on_click = [form_raw, refresh_clear]() -> void {
            form_raw->clear_errors();
            refresh_clear();
        };
        au::Button validate_btn{au::ButtonProps().set_label("validate_all() again")};
        validate_btn.on_click = [form_raw, refresh_clear]() -> void {
            (void)form_raw->validate_all();
            refresh_clear();
        };
        form_linkages.push_back(demo_group(
            {demo_prop_label(
                 "clear_errors() clears error_text but keeps input; validate_all() brings the same error back"),
             au::Node{std::shared_ptr<au::Widget>(form)},
             make_row({std::move(clear_btn), std::move(validate_btn)}, 10.0F),
             au::Text{au::TextProps().set_content(*status)}},
            8.0F));
    }

    // 联动 3：gap 间距滑块实时改变 Form::set_gap。
    {
        auto gap_state = std::make_shared<au::State<double>>(8.0);
        auto gap_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"gap = 8 dp"});
        std::vector<au::Node> fields;
        for (int i = 1; i <= 4; ++i) {
            au::FormField field{au::Text{"Row " + std::to_string(i)}, []() -> std::string { return "ok"; },
                                au::validators::required()};
            fields.emplace_back(std::move(field));
        }
        auto form = std::make_shared<au::Form>(std::move(fields));
        form->set_gap(8.0F);
        au::Form *form_raw = form.get();
        auto slider = std::make_shared<au::Slider>(*gap_state, [gap_state, gap_text, form_raw](double v) -> void {
            gap_state->set(v);
            form_raw->set_gap(static_cast<float>(v));
            form_raw->mark_needs_layout();
            gap_text->set(au::LocalizedString{"gap = " + std::to_string(static_cast<int>(v)) + " dp"});
        });
        slider->set_range(0.0, 40.0);
        slider->set_value(8.0);
        au::Node slider_node{std::shared_ptr<au::Widget>(slider)};
        slider.reset();
        form_linkages.push_back(demo_group(
            {demo_prop_label("gap x Slider on_changed: set_gap(v) + mark_needs_layout() reflows the Form live"),
             std::move(slider_node), au::Text{au::TextProps().set_content(*gap_text)},
             au::Node{std::shared_ptr<au::Widget>(form)}},
            8.0F));
    }

    // =================== FormField ===================
    std::vector<au::Node> field_sections;

    // ---- FormField 1 Default ----
    {
        auto input = std::make_shared<au::TextInput>(au::TextInputProps().set_placeholder("Type a value"));
        auto field = std::make_shared<au::FormField>(
            au::Node{std::shared_ptr<au::Widget>(input)}, [input]() -> std::string { return input->value(); },
            au::validators::required("This field is required"));
        au::FormField *field_raw = field.get();
        auto readout = std::make_shared<au::State<au::LocalizedString>>(
            au::LocalizedString{"validate() not called | error_text = \"\""});
        const auto refresh = [field_raw, readout]() -> void {
            const std::string err = field_raw->error_text();
            readout->set(au::LocalizedString{"validate() = " + std::string{field_raw->has_error() ? "false" : "true"} +
                                             " | error_text = \"" + err + "\""});
        };
        au::Button validate_btn{au::ButtonProps().set_label("validate()")};
        validate_btn.on_click = [field_raw, refresh]() -> void {
            (void)field_raw->validate();
            refresh();
        };
        field_sections.push_back(demo_section_block(
            "FormField - 1 Default",
            demo_group({demo_prop_label("default FormField(TextInput, value_provider, validators::required())"),
                        au::Node{std::shared_ptr<au::Widget>(field)}, std::move(validate_btn),
                        au::Text{au::TextProps().set_content(*readout)}},
                       8.0F)));
    }

    // ---- FormField 2 Properties ----
    {
        std::vector<au::Node> field_props;
        auto make_error_specimen = [](const std::string &label, const std::string &value,
                                      au::Validator validator) -> au::Node {
            auto field = std::make_shared<au::FormField>(
                au::Text{"input: " + value},
                // Demo value provider returns the captured string; allocation failure is not caught in demos.
                // NOLINTNEXTLINE(bugprone-exception-escape)
                [value]() -> std::string { return value; }, std::move(validator));
            (void)field->validate();
            const std::string err = field->error_text();
            std::string shown = label + " -> error_text() = \"" + err + "\"";
            return demo_prop_specimen(shown, au::Node{std::shared_ptr<au::Widget>(field)});
        };
        field_props.push_back(demo_group(
            {demo_prop_label("error_text (derived read-only): valid / required() empty / custom validator"),
             make_error_specimen("passing", "Ada", au::validators::required("This field is required")),
             make_error_specimen("validators::required()", "", au::validators::required("This field is required")),
             make_error_specimen("custom validator", "abc",
                                 [](const std::string &) -> std::string { return "Must be at least 4 characters"; })},
            8.0F));
        field_props.push_back(demo_prop_label(
            "public supplement: ctor(child, value_provider, validator) / set_value_provider / set_validator / "
            "validate() / clear_error() are exercised in the linkages below"));
        field_sections.push_back(
            demo_section_block("FormField - 2 Properties", demo_group(std::move(field_props), 12.0F)));
    }

    // ---- FormField 3 Linkages ----
    {
        std::vector<au::Node> field_linkages;

        // 联动 1：实时输入源 × 按需校验时机 × 包装 validator 计数。
        {
            auto input_state = std::make_shared<au::State<std::string>>("");
            auto live = std::make_shared<bool>(false);
            auto calls = std::make_shared<au::State<int>>(0);
            auto last_snapshot = std::make_shared<std::string>("(none)");
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            au::Validator wrapped = [calls, last_snapshot](const std::string &v) -> std::string {
                calls->set(calls->get() + 1);
                *last_snapshot = v;
                if (v.empty()) {
                    return "This field is required";
                }
                if (v.size() < 4) {
                    return "Must be at least 4 characters";
                }
                return {};
            };
            auto input = std::make_shared<au::TextInput>(
                au::TextInputProps().set_value(*input_state).set_placeholder("Type here (min 4)"));
            auto field = std::make_shared<au::FormField>(
                au::Node{std::shared_ptr<au::Widget>(input)},
                [input_state]() -> std::string { return input_state->get(); }, wrapped);
            au::FormField *field_raw = field.get();
            const auto refresh = [field_raw, live, calls, last_snapshot, readout]() -> void {
                readout->set(au::LocalizedString{
                    "validate() calls = " + std::to_string(calls->get()) + " | live = " + (*live ? "on" : "off") +
                    " | last input = \"" + *last_snapshot + "\" | error_text = \"" + field_raw->error_text() + "\""});
            };
            input->set_on_changed([live, field_raw, refresh](const std::string &) -> void {
                if (*live) {
                    (void)field_raw->validate();
                    refresh();
                }
            });
            const auto do_validate = [field_raw, refresh]() -> void {
                (void)field_raw->validate();
                refresh();
            };
            refresh();
            au::Button live_btn{au::ButtonProps().set_label("toggle live validation")};
            live_btn.on_click = [live, do_validate, refresh]() -> void {
                *live = !*live;
                if (*live) {
                    do_validate();
                } else {
                    refresh();
                }
            };
            au::Button validate_btn{au::ButtonProps().set_label("validate() now")};
            validate_btn.on_click = [do_validate]() -> void { do_validate(); };
            au::Node field_node{std::shared_ptr<au::Widget>(field)};
            field.reset();
            field_linkages.push_back(
                demo_group({demo_prop_label("value_provider pulls live State<string> x on-demand validate() timing x "
                                            "wrapped validator counter"),
                            field_node, make_row({std::move(live_btn), std::move(validate_btn)}, 10.0F),
                            au::Text{au::TextProps().set_content(*readout)}},
                           8.0F));
        }

        // 联动 2：clear_error() 手动清错 × validate() 再校验（输入不变）。
        {
            auto value_state = std::make_shared<au::State<std::string>>("bad-email");
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            auto field = std::make_shared<au::FormField>(
                au::TextInput{au::TextInputProps().set_value(*value_state).set_placeholder("Email")},
                [value_state]() -> std::string { return value_state->get(); },
                au::validators::combine(
                    {au::validators::required("Email is required"), au::validators::email("Email format invalid")}));
            au::FormField *field_raw = field.get();
            const auto refresh = [field_raw, value_state, readout]() -> void {
                readout->set(au::LocalizedString{"input value = " + value_state->get() + " | error_text = \"" +
                                                 field_raw->error_text() + "\""});
            };
            (void)field_raw->validate();
            refresh();
            au::Button clear_btn{au::ButtonProps().set_label("clear_error()")};
            clear_btn.on_click = [field_raw, refresh]() -> void {
                field_raw->clear_error();
                refresh();
            };
            au::Button validate_btn{au::ButtonProps().set_label("validate() again")};
            validate_btn.on_click = [field_raw, refresh]() -> void {
                (void)field_raw->validate();
                refresh();
            };
            au::Node field_node{std::shared_ptr<au::Widget>(field)};
            field.reset();
            field_linkages.push_back(demo_group(
                {demo_prop_label("clear_error() hides error without touching input value; validate() shows it again"),
                 field_node, make_row({std::move(clear_btn), std::move(validate_btn)}, 10.0F),
                 au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        // 联动 3：运行期 set_validator 切换规则（required vs digits-only）。
        {
            auto value_state = std::make_shared<au::State<std::string>>("abc");
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            auto rule = std::make_shared<std::string>("required");
            auto field = std::make_shared<au::FormField>(
                au::TextInput{au::TextInputProps().set_value(*value_state).set_placeholder("Value")},
                [value_state]() -> std::string { return value_state->get(); },
                au::validators::required("This field is required"));
            au::FormField *field_raw = field.get();
            const auto refresh = [field_raw, value_state, rule, readout]() -> void {
                readout->set(au::LocalizedString{"rule = " + *rule + " | input = \"" + value_state->get() +
                                                 "\" | error_text = \"" + field_raw->error_text() + "\""});
            };
            au::Button required_btn{au::ButtonProps().set_label("required()")};
            required_btn.on_click = [field_raw, rule, refresh]() -> void {
                *rule = "required";
                field_raw->set_validator(au::validators::required("This field is required"));
                (void)field_raw->validate();
                refresh();
            };
            au::Button digits_btn{au::ButtonProps().set_label("digits only")};
            digits_btn.on_click = [field_raw, rule, refresh]() -> void {
                *rule = "digits only";
                field_raw->set_validator(au::Validator{[](const std::string &v) -> std::string {
                    if (v.empty()) {
                        return "Value is required";
                    }
                    for (const char ch : v) {
                        if (ch < '0' || ch > '9') {
                            return "Digits only";
                        }
                    }
                    return {};
                }});
                (void)field_raw->validate();
                refresh();
            };
            au::Button validate_btn{au::ButtonProps().set_label("validate()")};
            validate_btn.on_click = [field_raw, refresh]() -> void {
                (void)field_raw->validate();
                refresh();
            };
            refresh();
            au::Node field_node{std::shared_ptr<au::Widget>(field)};
            field.reset();
            field_linkages.push_back(demo_group(
                {demo_prop_label("set_validator(required) vs set_validator(digits only) on the same input value"),
                 field_node, make_row({std::move(required_btn), std::move(digits_btn), std::move(validate_btn)}, 10.0F),
                 au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        field_sections.push_back(
            demo_section_block("FormField - 3 Linkages", demo_group(std::move(field_linkages), 14.0F)));
    }

    // =================== Assemble ===================
    au::Column page{
        std::move(legacy_card),
        gap(16.0F),
        demo_section_block("Form - 1 Default", std::move(form_default_body)),
        gap(16.0F),
        demo_section_block("Form - 2 Properties", demo_group(std::move(form_props), 14.0F)),
        gap(16.0F),
        demo_section_block("Form - 3 Linkages", demo_group(std::move(form_linkages), 14.0F)),
        gap(16.0F),
        std::move(field_sections[0]),
        gap(16.0F),
        std::move(field_sections[1]),
        gap(16.0F),
        std::move(field_sections[2]),
    };
    page.set_cross_axis_alignment(au::CrossAxisAlignment::Stretch);

    return run_demo(au::Node{au::Scroll{std::move(page)}}, "Form · Aurora Demo", 560.0F, 640.0F);
}
