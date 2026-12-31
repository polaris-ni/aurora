// Command palette demo (three sections):
//   1 Default    - original Application wiring / Ctrl+H Ctrl+T Ctrl+K Esc / status card anchors preserved untouched.
//                  New demonstrations appended below inside a bounded Scroll and use ordinary buttons only (no new
//                  global shortcuts); extension palette is a separate CommandPalette on its own CommandRegistry.
//   2 Properties - set_commands, max_results=5 over 20 commands, placeholder/key, empty_message/key, six color setters
//                  (surface/scrim/divider/selected/text/muted), on_execute/on_close callbacks; stage buttons for open/
//                  close/toggle/move_selection/execute_selected (buttons are behind the modal scrim, so
//                  movement/execute buttons script the actions through Scheduler timeouts after opening).
//   3 Linkages   - 20-command filter truncated to 5, move_selection(1)+execute_selected updates shared result State and
//                  auto-closes -> on_execute/on_close chain refreshes external open-state lamp; empty-message
//                  literal/key switching when typing unmatched query.
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/application.h"
#include "aurora/app/scheduler.h"
#include "aurora/commands.h"
#include "aurora/widget/command_palette.h"
#include "aurora/widget/scroll.h"
#include "aurora/widget/stack.h"
#include "aurora/widget/text.h"
#include "demo_common.h"

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto palette = std::make_shared<au::CommandPalette>();
    auto status = std::make_shared<au::Text>("No command executed yet.");

    // ---------------------------------------------------------------------
    // Extension palette (independent registry/state; never touches original palette/status).
    // ---------------------------------------------------------------------
    au::CommandRegistry ext_commands;
    auto ext_action_count = std::make_shared<int>(0);
    auto ext_last = std::make_shared<au::Text>("Ext palette: last action = (none), action_count=0");
    for (int i = 1; i <= 20; ++i) {
        au::Command c;
        const std::string suffix = i < 10 ? "0" + std::to_string(i) : std::to_string(i);
        c.id = "ext.cmd." + suffix;
        c.title = "Demo Command " + suffix;
        c.icon = "star";
        c.category = "Bulk";
        // NOLINTNEXTLINE(bugprone-exception-escape)
        c.action = [ext_action_count, ext_last, suffix]() -> void {
            *ext_action_count += 1;
            ext_last->set_content("Ext palette: last action = Demo Command " + suffix +
                                  ", action_count=" + std::to_string(*ext_action_count));
        };
        ext_commands.add(std::move(c));
    }

    auto ext_palette = std::make_shared<au::CommandPalette>(&ext_commands);
    auto ext_log = std::make_shared<au::Text>("Ext log: no command executed yet.");
    auto ext_state = std::make_shared<au::Text>("Ext open=false, close_count=0");
    auto ext_close_count = std::make_shared<int>(0);
    auto ext_exec_count = std::make_shared<int>(0);

    ext_palette->set_commands(&ext_commands);
    ext_palette->set_max_results(5);
    ext_palette->surface_color(pal::AURORA_SURFACE)
        .scrim_color(pal::AURORA_TEXT.with_alpha(120))
        .divider_color(pal::AURORA_BORDER)
        .selected_color(pal::AURORA_PRIMARY)
        .text_color(pal::AURORA_TEXT)
        .muted_color(pal::AURORA_MUTED);
    ext_palette->set_on_execute([ext_log, ext_exec_count](const std::string &id) -> void {
        *ext_exec_count += 1;
        ext_log->set_content("Ext log: on_execute fired id=" + id +
                             " (on_execute_count=" + std::to_string(*ext_exec_count) + ")");
    });
    ext_palette->set_on_close([ext_state, ext_close_count]() -> void {
        *ext_close_count += 1;
        ext_state->set_content("Ext open=false, close_count=" + std::to_string(*ext_close_count) +
                               " (on_close refreshed external state)");
    });
    auto update_ext_config = std::make_shared<au::Text>(
        "Ext config: placeholder=Search 20 commands... | empty=Custom empty: no match | max_results=5 | colors=custom "
        "6/6");

    auto b_open = std::make_shared<au::Button>(au::ButtonProps().set_label("open()"));
    b_open->on_click = [ext_palette, ext_state]() -> void {
        ext_palette->open();
        ext_state->set_content("Ext open=true (scrim blocks stage buttons until closed with Esc)");
    };
    auto b_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle()"));
    b_toggle->on_click = [ext_palette, ext_state]() -> void {
        ext_palette->toggle();
        ext_state->set_content(ext_palette->is_open() ? "Ext open=true (after toggle)"
                                                      : "Ext open=false (after toggle)");
    };
    auto b_close = std::make_shared<au::Button>(au::ButtonProps().set_label("close()"));
    b_close->on_click = [ext_palette]() -> void { ext_palette->close(); };
    auto b_move = std::make_shared<au::Button>(au::ButtonProps().set_label("open + move_selection(1)"));
    b_move->on_click = [ext_palette, ext_log]() -> void {
        ext_palette->open();
        auto step = [ext_palette, ext_log]() -> void {
            ext_palette->move_selection(1);
            ext_log->set_content("Ext log: move_selection(+1) moved highlight to second match (max_results=5)");
        };
        if (auto *sch = au::Scheduler::current()) {
            (void)sch->set_timeout(std::chrono::milliseconds(700), step);
        } else {
            step();
        }
    };
    auto b_exec = std::make_shared<au::Button>(au::ButtonProps().set_label("open + move + execute_selected()"));
    b_exec->on_click = [ext_palette, ext_log]() -> void {
        ext_palette->open();
        auto step_move = [ext_palette]() -> void { ext_palette->move_selection(1); };
        auto step_exec = [ext_palette, ext_log]() -> void {
            const bool ok = ext_palette->execute_selected();
            ext_log->set_content(std::string{"Ext log: execute_selected() "} +
                                 (ok ? "ran selected command and auto-closed" : "found nothing to execute"));
        };
        if (auto *sch = au::Scheduler::current()) {
            (void)sch->set_timeout(std::chrono::milliseconds(500), step_move);
            (void)sch->set_timeout(std::chrono::milliseconds(1200), step_exec);
        } else {
            step_move();
            step_exec();
        }
    };
    auto b_ph_literal = std::make_shared<au::Button>(au::ButtonProps().set_label("placeholder literal"));
    b_ph_literal->on_click = [ext_palette, update_ext_config]() -> void {
        ext_palette->set_placeholder("Search 20 commands...");
        update_ext_config->set_content(
            "Ext config: placeholder=Search 20 commands... (literal override) | empty=Custom empty: no match | "
            "max_results=5 | colors=custom 6/6");
    };
    auto b_ph_key = std::make_shared<au::Button>(au::ButtonProps().set_label("placeholder_key default"));
    b_ph_key->on_click = [ext_palette, update_ext_config]() -> void {
        ext_palette->set_placeholder_key(au::CommandPalette::AURORA_DEFAULT_PLACEHOLDER_KEY);
        update_ext_config->set_content(
            "Ext config: placeholder=" + ext_palette->placeholder() +
            " (resolved from builtin key) | empty=Custom empty: no match | max_results=5 | colors=custom 6/6");
    };
    auto b_empty_literal = std::make_shared<au::Button>(au::ButtonProps().set_label("empty_message literal"));
    b_empty_literal->on_click = [ext_palette, update_ext_config]() -> void {
        ext_palette->set_empty_message("No matches - try another keyword");
        update_ext_config->set_content(
            "Ext config: placeholder=" + ext_palette->placeholder() +
            " | empty=No matches - try another keyword (literal override) | max_results=5 | colors=custom 6/6");
    };
    auto b_empty_key = std::make_shared<au::Button>(au::ButtonProps().set_label("empty_message_key default"));
    b_empty_key->on_click = [ext_palette, update_ext_config]() -> void {
        ext_palette->set_empty_message_key(au::CommandPalette::AURORA_DEFAULT_EMPTY_MESSAGE_KEY);
        update_ext_config->set_content("Ext config: placeholder=" + ext_palette->placeholder() +
                                       " | empty=" + ext_palette->empty_message() +
                                       " (resolved from builtin key) | max_results=5 | colors=custom 6/6");
    };

    au::Node ext_sections = au::Column{
        demo_prop_label(
            "2 Properties - independent CommandPalette on own CommandsRegistry; all config APIs demonstrated below"),
        au::Text{"set_commands(&ext_commands) | set_max_results(5) | surface/scrim/divider/selected/text/muted colors "
                 "set | on_execute + on_close wired"},
        au::Row{au::Node{b_open}, au::Node{b_toggle}, au::Node{b_close}},
        au::Row{au::Node{b_move}, au::Node{b_exec}},
        au::Row{au::Node{b_ph_literal}, au::Node{b_ph_key}},
        au::Row{au::Node{b_empty_literal}, au::Node{b_empty_key}},
        au::Node{update_ext_config},
        au::Node{ext_state},
        au::Node{ext_log},
        au::Node{ext_last},
        demo_prop_label("3 Linkages - 20 commands (max_results=5 truncates query 'Demo'); move_selection(+1) + "
                        "execute_selected() update shared result and auto-close -> on_execute/on_close chain"),
    };
    auto ext_scroll = std::make_shared<au::Scroll>(au::Node{std::move(ext_sections)});
    ext_scroll->set_modifier(au::Modifier{}.width(680.0F).height(250.0F));

    au::Node content = au::Column({
        GradientTitle{"Command Palette"},
        gap(12),
        au::Text{"Ctrl+K opens the palette; Ctrl+H / Ctrl+T run commands directly."},
        au::Text{"Type to filter, Up/Down to move, Enter to run, Esc to close."},
        gap(16),
        Card{au::Node{status}},
        gap(8),
        au::Node{ext_scroll},
    });

    // 面板铺满窗口（遮罩覆盖全屏）：栈 + Expand 让根按窗口约束撑开。
    auto stack = std::make_shared<au::Stack>(
        std::vector<au::Node>{std::move(content), au::Node{ext_palette}, au::Node{palette}});
    stack->set_fit(au::StackFit::Expand);
    au::Scene scene{au::Node{stack}};

    au::WindowOptions opts;
    opts.size = au::Size{.width = 720.0F, .height = 480.0F};
    opts.title = "Command Palette · Aurora Demo";
    auto win_res = create_native_window(opts);
    au::Application app{std::move(scene), win_res ? std::move(win_res.value()) : nullptr, opts};

    // ---- 命令注册（唯一真源）----
    au::Command greet;
    greet.id = "demo.greet";
    greet.title = "Say Hello";
    greet.icon = "chat";
    greet.category = "Demo";
    greet.default_binding = au::KeyCombo{au::ModifierKey::Control, au::KeyCode::H};
    greet.action = [status]() -> void { status->set_content("Executed: Say Hello"); };
    app.commands().add(std::move(greet));

    au::Command invert;
    invert.id = "demo.invert";
    invert.title = "Invert Theme";
    invert.icon = "palette";
    invert.category = "View";
    invert.default_binding = au::KeyCombo{au::ModifierKey::Control, au::KeyCode::T};
    invert.action = [status]() -> void { status->set_content("Executed: Invert Theme"); };
    app.commands().add(std::move(invert));

    au::Command hidden;
    hidden.id = "demo.hidden";
    hidden.title = "Unavailable Action";
    hidden.category = "Demo";
    hidden.when_label = "never";
    hidden.enabled = []() -> bool { return false; };  // 由启用条件隐藏：不出现在面板/菜单投影里
    app.commands().add(std::move(hidden));

    au::Command placeholder;
    placeholder.id = "demo.placeholder";
    placeholder.title = "Placeholder Command";
    placeholder.category = "Demo";  // 无 action：可列出但不可调用（面板内以弱色显示）
    app.commands().add(std::move(placeholder));

    // ---- 三源接线 ----
    app.commands().bind_shortcuts(app.shortcuts());  // ① 默认快捷键
    palette->set_commands(&app.commands());  // ③ 命令面板
    // 可见证人：这条绑定带**两个**修饰键，故旧口径（整字节相等比较）在 NumLock 开着时恒不命中。
    // 试法：开 NumLock 后按 Ctrl+Shift+P，仍应打开面板——`KeyCombo::matches` 只比可按住的位，
    // 锁定态位（NumLock）两侧屏蔽。
    app.shortcuts().add(
        au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Shift, au::KeyCode::P},
        [palette]() -> void { palette->toggle(); }, au::ShortcutScope::Global, "Open command palette (Ctrl+Shift+P)");
    app.shortcuts().add(
        au::KeyCombo{au::ModifierKey::Control, au::KeyCode::K}, [palette]() -> void { palette->toggle(); },
        au::ShortcutScope::Global, "Open command palette");

    // ② 菜单投影：把命令转成菜单项数据（真实应用交给 MenuBar；此处打印以示意同一真源）。
    std::string menu_preview = "Menu projection:";
    for (const au::MenuItem &item : app.commands().to_menu_items()) {
        menu_preview += " [" + item.label + (item.enabled ? "" : " (disabled)") + "]";
    }
    status->set_content(menu_preview);

    app.run();
    return 0;
}
