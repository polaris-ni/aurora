// Shortcut system demo (non-control, three sections):
//   1 Default    - ShortcutRegistry with Alt+1; focused capture panel feeds KeyEvent to handle(), counter + action name
//   shown. 2 Options    - KeyCombo modifiers/KeyCode construction, from()/to_string() round-trip, invalid parse;
//   ShortcutScope Global/Focus;
//                  set_enabled; add/remove/clear lifecycle; handle(e, has_focus_widget) return semantics.
//   3 Combinations - 5 bindings auto help table from bindings() + live hit counts + enable/disable toggle; same Alt+K
//   registered
//                  in Focus vs Global scopes to show routing priority when focus inside/outside region; TextInput
//                  coexistence boundary with unmodified single-letter action hijack warning and modifier combo
//                  pass-through.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/shortcuts.h"
#include "aurora/event/event.h"
#include "aurora/event/focus.h"
#include "aurora/event/keycode.h"
#include "demo_common.h"

namespace {

class ShortcutPanel : public au::Widget {
  public:
    ShortcutPanel(std::string caption) : caption_(std::move(caption)) { set_focusable(true); }
    std::function<void(const au::KeyEvent &)> on_key_cb;
    [[nodiscard]] auto type_name() const -> const char * override { return "ShortcutPanel"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 360.0F, .height = 76.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_PRIMARY_SOFT);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 12.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 20.0F}},
                    caption_, au::Font{.size_pt = 12.0F}, pal::AURORA_TEXT);
    }
    auto on_key_event(au::KeyEvent &e) -> void override {
        if (on_key_cb) {
            on_key_cb(e);
        }
        e.is_handled = true;
    }
    [[nodiscard]] auto wants_activation_keys() const -> bool override { return true; }
    [[nodiscard]] auto wants_tab_keys() const -> bool override { return true; }

  private:
    std::string caption_;
};

auto key_event(au::ModifierKey mods, au::KeyCode code) -> au::KeyEvent {
    au::KeyEvent e;
    e.key = static_cast<int>(code);
    e.action = au::KeyAction::Down;
    e.modifiers = mods;
    return e;
}

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto reg = std::make_shared<au::ShortcutRegistry>();
    auto def_hits = std::make_shared<int>(0);
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"Alt+1 presses = 0 (focus the panel and press Alt+1, or use the button)"});
    const int id1 = reg->add(
        au::KeyCombo(au::ModifierKey::Alt, au::KeyCode::D1),
        [def_hits, def_out]() -> void {
            *def_hits += 1;
            def_out->set(au::LocalizedString{"action 'Increment counter' fired via Alt+1; presses = " +
                                             std::to_string(*def_hits)});
        },
        au::ShortcutScope::Global, "Increment counter");
    (void)id1;
    auto def_panel = std::make_shared<ShortcutPanel>("Shortcut capture panel (focus me, then press Alt+1)");
    def_panel->on_key_cb = [reg](const au::KeyEvent &e) -> void { (void)reg->handle(e, true); };
    auto def_focus = mk_btn("focus capture panel", [def_panel]() -> void {
        if (auto *fm = au::resolve_focus_manager(*def_panel); fm != nullptr) {
            fm->request_focus(def_panel.get());
        }
    });
    auto def_sim = mk_btn("simulate Alt+1 key event", [reg]() -> void {
        (void)reg->handle(key_event(au::ModifierKey::Alt, au::KeyCode::D1), true);
    });
    au::Node default_body = au::Column{
        GradientTitle{"Shortcut registry"},
        au::Text{"1 Default - one Global binding Alt+1 -> Increment counter; action name and count echoed in State"},
        au::Node{def_panel},
        au::Row{def_focus, def_sim},
        au::Text{au::TextProps().set_content(*def_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "2 Options - KeyCombo(modifiers, key) | KeyCode integers | from(string) / to_string() round-trip"));
    const char *samples[] = {"Ctrl+Shift+P", "Alt+1", "Shift+Ctrl+P", "F5", "Alt+K", "Ctrl+"};
    for (const char *s : samples) {
        const auto parsed = au::KeyCombo::from(s);
        if (parsed.has_value()) {
            props.emplace_back(au::Text{"KeyCombo::from(\"" + std::string{s} +
                                        "\") => modifiers mask=" + std::to_string(static_cast<int>(parsed->modifiers)) +
                                        " key=" + std::string{au::key_name(parsed->key)} + " to_string()=\"" +
                                        parsed->to_string() + "\""});
        } else {
            props.emplace_back(au::Text{"KeyCombo::from(\"" + std::string{s} +
                                        "\") => nullopt (malformed; never falls back to a fake valid combo)"});
        }
    }
    props.emplace_back(
        au::Text{"ModifierKey bits: None Shift Control Alt Meta NumLock (matches ignores NumLock lock bit); KeyCode: "
                 "A..Z, D0..D9, Enter, Escape, F keys"});
    props.push_back(
        demo_prop_label("ShortcutScope: Global (always responds) | Focus (only with focused widget); set_enabled / "
                        "remove / clear lifecycle"));
    au::ShortcutRegistry lifecycle;
    int lc_hits = 0;
    const int a = lifecycle.add(
        au::KeyCombo(au::ModifierKey::Alt, au::KeyCode::D1), [&lc_hits]() { ++lc_hits; }, au::ShortcutScope::Global,
        "one");
    const int b = lifecycle.add(
        au::KeyCombo(au::ModifierKey::Alt, au::KeyCode::D2), [&lc_hits]() { lc_hits += 10; }, au::ShortcutScope::Focus,
        "two");
    lifecycle.set_enabled(a, false);
    (void)lifecycle.handle(key_event(au::ModifierKey::Alt, au::KeyCode::D1), true);
    (void)lifecycle.handle(key_event(au::ModifierKey::Alt, au::KeyCode::D2), true);
    lifecycle.remove(b);
    (void)lifecycle.handle(key_event(au::ModifierKey::Alt, au::KeyCode::D2), true);
    lifecycle.clear();
    props.emplace_back(
        au::Text{"lifecycle trace: add#1 add#2 -> set_enabled(#1,false) -> handle(Alt+1)=skip, "
                 "handle(Alt+2,has_focus)=+10 -> remove(#2) -> handle(Alt+2)=false -> clear(); count=" +
                 std::to_string(lifecycle.count()) + " lc_hits=" + std::to_string(lc_hits)});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations
    // Part 1: help table live
    auto reg_table = std::make_shared<au::ShortcutRegistry>();
    auto hit_counts = std::make_shared<std::vector<int>>(5, 0);
    auto action_names = std::make_shared<std::vector<std::string>>(
        std::vector<std::string>{"Action One", "Action Two", "Command Palette", "Refresh View", "Reset Counter"});
    auto table_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    auto last_action = std::make_shared<std::string>("none");
    struct BindDef {
        au::ModifierKey mods;
        au::KeyCode key;
        const char *desc;
    };
    const BindDef defs[] = {
        {.mods = au::ModifierKey::Alt, .key = au::KeyCode::D1, .desc = "Action One"},
        {.mods = au::ModifierKey::Alt, .key = au::KeyCode::D2, .desc = "Action Two"},
        {.mods = au::ModifierKey::Control | au::ModifierKey::Shift, .key = au::KeyCode::P, .desc = "Command Palette"},
        {.mods = au::ModifierKey::Alt, .key = au::KeyCode::F1, .desc = "Refresh View"},
        {.mods = au::ModifierKey::Alt, .key = au::KeyCode::D0, .desc = "Reset Counter"},
    };
    std::vector<int> table_ids;
    auto refresh_table = [=]() -> void {
        std::string out = "auto help table from registry.bindings():\n";
        const auto binds = reg_table->bindings();
        for (std::size_t i = 0; i < binds.size(); ++i) {
            out += binds[i].combo.to_string() + "  " + binds[i].description +
                   "  hits=" + std::to_string((*hit_counts)[i]) + (binds[i].enabled ? "  [enabled]" : "  [DISABLED]") +
                   "\n";
        }
        out += "last action: " + *last_action;
        table_out->set(au::LocalizedString{out});
    };
    std::size_t i = 0;
    for (const BindDef &def : defs) {
        const int id = reg_table->add(
            au::KeyCombo(def.mods, def.key),
            [=]() -> void {
                (*hit_counts)[i] += 1;
                *last_action = (*action_names)[i];
                refresh_table();
            },
            au::ShortcutScope::Global, (*action_names)[i]);
        table_ids.push_back(id);
        ++i;
    }
    auto table_panel = std::make_shared<ShortcutPanel>("Shortcut table capture panel (focus + press bound combo)");
    table_panel->on_key_cb = [reg_table](const au::KeyEvent &e) -> void { (void)reg_table->handle(e, true); };
    auto table_focus = mk_btn("focus table panel", [table_panel]() -> void {
        if (auto *fm = au::resolve_focus_manager(*table_panel); fm != nullptr) {
            fm->request_focus(table_panel.get());
        }
    });
    auto sim_alt2 = mk_btn("simulate Alt+2", [reg_table]() -> void {
        (void)reg_table->handle(key_event(au::ModifierKey::Alt, au::KeyCode::D2), true);
    });
    auto toggle_enable =
        mk_btn("toggle Alt+2 enabled/disabled (set_enabled)", [reg_table, table_ids, refresh_table]() -> void {
            static bool en = true;
            en = !en;
            reg_table->set_enabled(table_ids[1], en);
            refresh_table();
        });
    refresh_table();

    // Part 2: Global vs Focus
    auto reg_scope = std::make_shared<au::ShortcutRegistry>();
    auto focus_fired = std::make_shared<int>(0);
    auto global_fired = std::make_shared<int>(0);
    auto in_region = std::make_shared<bool>(true);
    auto scope_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"Alt+K result: Focus=0 Global=0 (in_region=true)"});
    auto refresh_scope = [focus_fired, global_fired, in_region, scope_out]() -> void {
        scope_out->set(au::LocalizedString{"Alt+K result: Focus=" + std::to_string(*focus_fired) +
                                           " Global=" + std::to_string(*global_fired) +
                                           " (in_region=" + (*in_region ? "true" : "false") + ")"});
    };
    const auto combo_k = au::KeyCombo(au::ModifierKey::Alt, au::KeyCode::K);
    // Focus registered first: when in region it wins; outside region Focus skipped, Global fires.
    (void)reg_scope->add(
        combo_k,
        [focus_fired, refresh_scope]() -> void {
            *focus_fired += 1;
            refresh_scope();
        },
        au::ShortcutScope::Focus, "Focus Alt+K");
    (void)reg_scope->add(
        combo_k,
        [global_fired, refresh_scope]() -> void {
            *global_fired += 1;
            refresh_scope();
        },
        au::ShortcutScope::Global, "Global Alt+K");
    auto scope_panel = std::make_shared<ShortcutPanel>("Scope capture panel (press Alt+K)");
    scope_panel->on_key_cb = [reg_scope, in_region](const au::KeyEvent &e) -> void {
        (void)reg_scope->handle(e, *in_region);
    };
    auto scope_focus = mk_btn("focus scope panel", [scope_panel]() -> void {
        if (auto *fm = au::resolve_focus_manager(*scope_panel); fm != nullptr) {
            fm->request_focus(scope_panel.get());
        }
    });
    auto toggle_region =
        mk_btn("toggle in_region (has_focus_widget false/true)", [in_region, scope_panel, refresh_scope]() -> void {
            *in_region = !*in_region;
            if (auto *fm = au::resolve_focus_manager(*scope_panel); fm != nullptr) {
                if (*in_region) {
                    fm->request_focus(scope_panel.get());
                } else {
                    fm->clear();
                }
            }
            refresh_scope();
        });
    auto sim_altk = mk_btn("simulate Alt+K", [reg_scope, in_region]() -> void {
        (void)reg_scope->handle(key_event(au::ModifierKey::Alt, au::KeyCode::K), *in_region);
    });

    // Part 3: coexistence boundary
    auto reg_text = std::make_shared<au::ShortcutRegistry>();
    auto hijack = std::make_shared<bool>(false);
    auto letter_hits = std::make_shared<int>(0);
    auto combo_hits = std::make_shared<int>(0);
    auto coexist_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "coexistence: type in TextInput or focus panel; plain 'A' never hijacks when hijack=false"});
    (void)reg_text->add(
        au::KeyCombo(au::KeyCode::A),
        [letter_hits, coexist_out]() -> void {
            *letter_hits += 1;
            coexist_out->set(au::LocalizedString{"HIJACKED: unmodified 'A' consumed as shortcut! count=" +
                                                 std::to_string(*letter_hits) + " (bad practice for text inputs)"});
        },
        au::ShortcutScope::Global, "Unmodified A hijack demo");
    (void)reg_text->add(
        au::KeyCombo(au::ModifierKey::Control | au::ModifierKey::Shift, au::KeyCode::P),
        [combo_hits, coexist_out]() -> void {
            *combo_hits += 1;
            coexist_out->set(au::LocalizedString{"modifier combo Ctrl+Shift+P fired normally; count=" +
                                                 std::to_string(*combo_hits)});
        },
        au::ShortcutScope::Global, "Ctrl+Shift+P");
    auto text_panel = std::make_shared<ShortcutPanel>("Text input coexistence panel (press A or Ctrl+Shift+P)");
    text_panel->on_key_cb = [reg_text, hijack, coexist_out](const au::KeyEvent &e) -> void {
        const bool has_mod = e.modifiers != au::ModifierKey::None;
        if (!has_mod && !*hijack) {
            coexist_out->set(au::LocalizedString{"plain key '" +
                                                 std::string{au::key_name(static_cast<au::KeyCode>(e.key))} +
                                                 "' routed to text editing; shortcut skipped (safe)"});
            return;
        }
        if (!reg_text->handle(e, true)) {
            coexist_out->set(au::LocalizedString{"key not bound to any shortcut; routed to text editing"});
        }
    };
    auto text_input = std::make_shared<au::TextInput>(
        au::TextInputProps().set_value("").set_placeholder("TextInput: plain letters land here"));
    text_input->set_modifier(au::Modifier{}.width(280.0F));
    auto text_focus = mk_btn("focus text panel", [text_panel]() -> void {
        if (auto *fm = au::resolve_focus_manager(*text_panel); fm != nullptr) {
            fm->request_focus(text_panel.get());
        }
    });
    auto toggle_hijack = mk_btn("toggle hijack unmodified 'A' shortcut (ON/OFF)", [hijack, coexist_out]() -> void {
        *hijack = !*hijack;
        coexist_out->set(au::LocalizedString{
            *hijack ? "hijack ON: warning - unmodified letter steals typing from TextInput"
                    : "hijack OFF: plain letters pass to text editing, modifier combos still dispatch"});
    });
    auto sim_a = mk_btn("simulate plain A", [reg_text, hijack, coexist_out]() -> void {
        if (!*hijack) {
            coexist_out->set(au::LocalizedString{"plain 'A' routed to text input; shortcut not fired (safe)"});
        } else {
            (void)reg_text->handle(key_event(au::ModifierKey::None, au::KeyCode::A), true);
        }
    });
    auto sim_ctrl_shift_p = mk_btn("simulate Ctrl+Shift+P", [reg_text]() -> void {
        (void)reg_text->handle(key_event(au::ModifierKey::Control | au::ModifierKey::Shift, au::KeyCode::P), true);
    });

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - auto help table from bindings(): 5 bindings + live hits + disable toggle"),
        au::Node{table_panel},
        au::Row{table_focus, sim_alt2, toggle_enable},
        au::Text{au::TextProps().set_content(*table_out)},
        demo_prop_label("3 Combinations 2 - Global vs Focus scope routing for same Alt+K (Focus registered first)"),
        au::Node{scope_panel},
        au::Row{scope_focus, toggle_region, sim_altk},
        au::Text{au::TextProps().set_content(*scope_out)},
        demo_prop_label("3 Combinations 3 - TextInput coexistence: modifier combos dispatch; unmodified letters must "
                        "not be hijacked"),
        au::Row{au::Node{text_input}, au::Node{text_panel}},
        au::Row{text_focus, toggle_hijack, sim_a, sim_ctrl_shift_p},
        au::Text{au::TextProps().set_content(*coexist_out)},
        au::Text{"Cross-platform note: KeyCombo folds primary modifier (Ctrl/Command) on macOS before matching; avoid "
                 "Ctrl+C/V/A/X reserved shortcuts."},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 5.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Shortcut registry · Aurora Demo", 960.0F, 920.0F, "shortcuts");
}
