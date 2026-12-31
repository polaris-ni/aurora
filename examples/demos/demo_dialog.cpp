// Dialog widget demo (three sections):
//   1 Default    - Dialog starts closed; open alert(title, message, on_ok) and close from OK.
//   2 Properties - set_content, alert vs confirm factories, Yes/No result, dialog_button_order
//                  conventions, dialog_title_alignment snapshot, callback getters.
//   3 Linkages   - alert OK flow, confirm Yes/No result wiring, Esc dismiss + Enter default action
//                  + on_close counters on a full-featured dialog.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto dialog_stage(au::Node dialog, float height = 190.0F) -> au::Node {
    auto host = std::make_shared<au::Column>(std::vector<au::Node>{std::move(dialog)});
    host->set_modifier(au::Modifier{}
                           .width(430.0F)
                           .height(height)
                           .background(au::Color{226, 232, 240})
                           .border(1.0F, au::Color{148, 163, 184}));
    return au::Node{host};
}

auto open_stage(const std::shared_ptr<au::Dialog> &dialog, float height = 190.0F) -> au::Node {
    return dialog_stage(au::Node{dialog}, height);
}

auto state_text(const std::shared_ptr<au::State<au::LocalizedString>> &state) -> au::Node {
    return au::Text{au::TextProps().set_content(*state)};
}

auto button(const char *label, std::function<void()> cb) -> std::shared_ptr<au::Button> {
    auto btn = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    btn->on_click = std::move(cb);
    return btn;
}

auto theme_with(au::DialogButtonOrder order, au::DialogTitleAlignment align) -> au::Theme {
    au::Theme theme = au::Theme::light();
    theme.conventions.dialog_button_order = order;
    theme.conventions.dialog_title_alignment = align;
    return theme;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto default_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"is_open() = false"});
    auto default_dialog = std::make_shared<au::Dialog>();
    const std::weak_ptr<au::Dialog> default_weak = default_dialog;
    default_dialog->set_content(
        au::alert("Default alert", "Dialog opens with alert(title, message, on_ok).", [default_weak]() -> void {
            if (const auto dlg = default_weak.lock()) {
                dlg->close();
            }
        }));
    default_dialog->set_on_close([default_status, weak = std::weak_ptr<au::Dialog>(default_dialog)]() -> void {
        const auto open = weak.lock() && weak.lock()->is_open();
        default_status->set(
            au::LocalizedString{std::string{"is_open() = "} + (open ? "true" : "false") + " | on_close fired"});
    });
    auto default_open = button("Open default alert", [default_dialog, default_status]() -> void {
        default_dialog->show();
        default_status->set(au::LocalizedString{"is_open() = true"});
    });
    au::Node default_body = au::Column{
        GradientTitle{"Dialog widget"},
        gap(12),
        state_text(default_status),
        au::Row{au::Node{default_open}},
        open_stage(default_dialog),
        demo_prop_label("Dialog() defaults closed (0x0); show() fills the stage and centers alert content"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;

    // 2.1 alert default vs confirm default (both statically opened in their own stages).
    auto alert_dlg = std::make_shared<au::Dialog>(au::alert("Alert", "Title + message + OK button."));
    alert_dlg->show();
    props.push_back(
        demo_prop_specimen("alert(title, message, on_ok): default theme, single OK action", open_stage(alert_dlg)));

    auto confirm_result =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"confirm result = (none yet)"});
    auto confirm_dlg = std::make_shared<au::Dialog>();
    confirm_dlg->set_content(
        au::confirm("Confirm", "Apply the pending change?",
                    [confirm_result, weak = std::weak_ptr<au::Dialog>(confirm_dlg)](bool yes) -> void {
                        confirm_result->set(
                            au::LocalizedString{yes ? "confirm result = true (Yes)" : "confirm result = false (No)"});
                        if (const auto dlg = weak.lock()) {
                            dlg->close();
                        }
                    }));
    confirm_dlg->show();
    props.push_back(
        demo_prop_specimen("confirm(title, message, on_result): Yes -> true, No -> false; callbacks call close()",
                           au::Column{state_text(confirm_result), open_stage(confirm_dlg)}));

    // 2.2 set_content custom node + dialog_button_order conventions.
    auto custom_dlg = std::make_shared<au::Dialog>();
    au::Column custom_body{
        au::Text{
            au::TextProps().set_content(au::LocalizedString{"Custom content"}).set_font_weight(au::FontWeight::Bold)},
        au::Text{"set_content(Node) replaces the single centered child."}};
    custom_body.set_gap(8.0F);
    custom_dlg->set_content(au::Node{std::move(custom_body)});
    custom_dlg->show();
    props.push_back(
        demo_prop_specimen("set_content(Node): replaces the single centered child box", open_stage(custom_dlg)));

    auto order_first = std::make_shared<au::Dialog>(
        au::confirm("AcceptFirst", "Yes then No", {},
                    theme_with(au::DialogButtonOrder::AcceptFirst, au::DialogTitleAlignment::Leading)));
    order_first->show();
    auto order_last = std::make_shared<au::Dialog>(
        au::confirm("AcceptLast", "No then Yes", {},
                    theme_with(au::DialogButtonOrder::AcceptLast, au::DialogTitleAlignment::Leading)));
    order_last->show();
    auto order_vertical = std::make_shared<au::Dialog>(
        au::confirm("VerticalRightAligned", "Yes above No, right aligned", {},
                    theme_with(au::DialogButtonOrder::VerticalRightAligned, au::DialogTitleAlignment::Leading)));
    order_vertical->show();
    props.push_back(demo_prop_specimen(
        "Theme snapshot conventions.dialog_button_order: AcceptFirst | AcceptLast | VerticalRightAligned",
        au::Column{open_stage(order_first), open_stage(order_last), open_stage(order_vertical)}));

    auto centered = std::make_shared<au::Dialog>(
        au::alert("Centered title", "Theme snapshot conventions.dialog_title_alignment = Centered", {},
                  theme_with(au::DialogButtonOrder::AcceptFirst, au::DialogTitleAlignment::Centered)));
    centered->show();
    props.push_back(demo_prop_specimen(
        "conventions.dialog_title_alignment = Centered (theme snapshot passed to factory at build time)",
        open_stage(centered)));

    // 2.3 callbacks documented: on_close / on_dismiss / default_action wiring.
    auto cb_log = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"callbacks idle"});
    auto cb_dlg =
        std::make_shared<au::Dialog>(au::Text{"Full-featured dialog: buttons wire the same callbacks as Esc/Enter."});
    const std::weak_ptr<au::Dialog> cb_weak = cb_dlg;
    cb_dlg->set_on_close([cb_log]() -> void { cb_log->set(au::LocalizedString{"on_close fired"}); });
    cb_dlg->set_on_dismiss([cb_log, cb_weak]() -> void {
        cb_log->set(au::LocalizedString{"on_dismiss fired (Esc) -> close() follows"});
        if (const auto dlg = cb_weak.lock()) {
            dlg->close();
        }
    });
    cb_dlg->set_default_action([cb_log, cb_weak]() -> void {
        cb_log->set(au::LocalizedString{"default_action fired (Enter)"});
        if (const auto dlg = cb_weak.lock()) {
            dlg->close();
        }
    });
    cb_dlg->show();
    props.push_back(demo_prop_specimen("set_on_close / set_on_dismiss / set_default_action callbacks",
                                       au::Column{state_text(cb_log), open_stage(cb_dlg)}));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: alert flow with on_ok closing through weak_ptr.
    auto alert_state = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"closed"});
    auto alert_count = std::make_shared<au::State<int>>(0);
    auto alert_flow = std::make_shared<au::Dialog>();
    alert_flow->set_content(
        au::alert("Saved", "Project saved successfully.", [alert_flow]() -> void { alert_flow->close(); }));
    alert_flow->set_on_close([alert_state, alert_count]() -> void {
        alert_state->set(au::LocalizedString{"closed (on_close fired)"});
        alert_count->set(alert_count->get() + 1);
    });
    auto open_alert = button("Open alert", [alert_flow, alert_state]() -> void {
        alert_flow->show();
        alert_state->set(au::LocalizedString{"open: click OK inside the dialog"});
    });
    const auto alert_count_line = au::computed([alert_count]() -> au::LocalizedString {
        return au::LocalizedString{"on_close count = " + std::to_string(alert_count->get())};
    });
    linkages.push_back(
        demo_group({demo_prop_label("alert(title, message, on_ok): OK runs on_ok -> Dialog::close() -> on_close"),
                    au::Row{au::Node{open_alert}}, state_text(alert_state),
                    au::Text{au::TextProps().set_content(alert_count_line)}, open_stage(alert_flow)},
                   8.0F));

    // Linkage 2: confirm Yes/No result wired to a shared State + close.
    auto confirm_state = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"choice = (none)"});
    auto confirm_flow = std::make_shared<au::Dialog>();
    confirm_flow->set_content(au::confirm(
        "Delete file?", "This action cannot be undone.",
        [confirm_state, weak = std::weak_ptr<au::Dialog>(confirm_flow)](bool yes) -> void {
            confirm_state->set(au::LocalizedString{yes ? "choice = Yes (confirmed)" : "choice = No (cancelled)"});
            if (const auto dlg = weak.lock()) {
                dlg->close();
            }
        }));
    auto open_confirm = button("Open confirm", [confirm_flow, confirm_state]() -> void {
        confirm_flow->show();
        confirm_state->set(au::LocalizedString{"choice = pending"});
    });
    linkages.push_back(demo_group(
        {demo_prop_label("confirm(title, message, on_result): Yes/No write shared State and close the dialog"),
         au::Row{au::Node{open_confirm}}, state_text(confirm_state), open_stage(confirm_flow)},
        8.0F));

    // Linkage 3: full-featured dialog with close button, Esc dismiss, Enter default action counters.
    auto close_count = std::make_shared<au::State<int>>(0);
    auto dismiss_count = std::make_shared<au::State<int>>(0);
    auto default_count = std::make_shared<au::State<int>>(0);
    auto full_flow = std::make_shared<au::Dialog>();
    const std::weak_ptr<au::Dialog> full_weak = full_flow;
    auto close_button = button("Close (calls close())", [full_weak]() -> void {
        if (const auto dlg = full_weak.lock()) {
            dlg->close();
        }
    });
    au::Column full_body{au::Text{au::TextProps()
                                      .set_content(au::LocalizedString{"Full-featured Dialog"})
                                      .set_font_weight(au::FontWeight::Bold)},
                         au::Text{"Press Esc -> on_dismiss then close; Enter -> default_action."},
                         au::Node{close_button}};
    full_body.set_gap(8.0F);
    full_flow->set_content(au::Node{std::move(full_body)});
    full_flow->set_on_close([close_count]() -> void { close_count->set(close_count->get() + 1); });
    full_flow->set_on_dismiss([dismiss_count]() -> void { dismiss_count->set(dismiss_count->get() + 1); });
    full_flow->set_default_action([default_count, full_weak]() -> void {
        default_count->set(default_count->get() + 1);
        if (const auto dlg = full_weak.lock()) {
            dlg->close();
        }
    });
    auto open_full = button("Open full-featured dialog", [full_flow]() -> void { full_flow->show(); });
    const auto counts_line = au::computed([close_count, dismiss_count, default_count]() -> au::LocalizedString {
        return au::LocalizedString{"on_close = " + std::to_string(close_count->get()) +
                                   ", on_dismiss = " + std::to_string(dismiss_count->get()) +
                                   ", default_action = " + std::to_string(default_count->get())};
    });
    linkages.push_back(demo_group(
        {demo_prop_label("Esc dismiss / Enter default action / backdrop absorbs click without on_close"),
         au::Row{au::Node{open_full}}, au::Text{au::TextProps().set_content(counts_line)}, open_stage(full_flow)},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    default_open.reset();
    default_dialog.reset();
    default_status.reset();
    alert_dlg.reset();
    confirm_result.reset();
    confirm_dlg.reset();
    custom_dlg.reset();
    order_first.reset();
    order_last.reset();
    order_vertical.reset();
    centered.reset();
    cb_log.reset();
    cb_dlg.reset();
    alert_state.reset();
    alert_count.reset();
    alert_flow.reset();
    open_alert.reset();
    confirm_state.reset();
    confirm_flow.reset();
    open_confirm.reset();
    close_count.reset();
    dismiss_count.reset();
    default_count.reset();
    full_flow.reset();
    close_button.reset();
    open_full.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Dialog · Aurora Demo", 660.0F, 540.0F, "dialog");
}
