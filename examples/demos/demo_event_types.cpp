// Event structures, dispatch and consumption demo (non-control, three sections):
//   1 Default    - interactive capture area reporting live MouseEvent fields
//   (position/local_position/button/action/click_count/modifiers). 2 Options    - MouseEvent fields reference; KeyEvent
//   key code + Down/Up + modifiers; TextInputEvent committed text vs
//                  TextCompositionEvent preedit/cursor/selection/committed; event consumption via Event::is_handled.
//   3 Combinations - keyboard focus monitor (last 10 KeyEvents in State, no stderr); pointer capture + drag dx/dy
//   readout;
//                  parent clickable + inner panel consumption toggle showing inner-only vs inner-then-outer order
//                  counters.
#include <algorithm>
#include <deque>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "aurora/event/event.h"
#include "aurora/event/focus.h"
#include "aurora/event/keycode.h"
#include "demo_common.h"

namespace {

auto mods_text(au::ModifierKey m) -> std::string {
    std::string s;
    if ((m & au::ModifierKey::Control) != 0) {
        s += "Ctrl ";
    }
    if ((m & au::ModifierKey::Shift) != 0) {
        s += "Shift ";
    }
    if ((m & au::ModifierKey::Alt) != 0) {
        s += "Alt ";
    }
    if ((m & au::ModifierKey::Meta) != 0) {
        s += "Meta ";
    }
    if ((m & au::ModifierKey::NumLock) != 0) {
        s += "NumLock ";
    }
    if (s.empty()) {
        s = "None";
    }
    return s;
}

class EventPanel : public au::Widget {
  public:
    EventPanel(std::string caption, float w, float h) : caption_(std::move(caption)), w_(w), h_(h) {
        set_focusable(true);
    }
    std::function<void(const au::MouseEvent &)> on_mouse_cb;
    std::function<void(const au::KeyEvent &)> on_key_cb;
    std::function<void(const au::TextInputEvent &)> on_text_cb;
    std::function<void(const au::TextCompositionEvent &)> on_comp_cb;
    bool consume_pointer = false;
    [[nodiscard]] auto type_name() const -> const char * override { return "EventPanel"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = w_, .height = h_});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_PRIMARY_SOFT);
        p.draw_rounded_border(b, 8.0F, 1.0F, pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 8.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 20.0F}},
                    caption_, au::Font{.size_pt = 12.0F}, pal::AURORA_TEXT);
    }
    auto on_pointer_event(au::MouseEvent &e) -> void override {
        if (on_mouse_cb) {
            on_mouse_cb(e);
        }
        if (consume_pointer) {
            e.is_handled = true;
        }
    }
    auto on_key_event(au::KeyEvent &e) -> void override {
        if (on_key_cb) {
            on_key_cb(e);
        }
        e.is_handled = true;
    }
    auto on_text_input(au::TextInputEvent &e) -> void override {
        if (on_text_cb) {
            on_text_cb(e);
        }
        e.is_handled = true;
    }
    auto on_text_composition(au::TextCompositionEvent &e) -> void override {
        if (on_comp_cb) {
            on_comp_cb(e);
        }
        e.is_handled = true;
    }
    [[nodiscard]] auto wants_activation_keys() const -> bool override { return true; }
    [[nodiscard]] auto wants_tab_keys() const -> bool override { return true; }

  private:
    std::string caption_;
    float w_;
    float h_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"move/click inside the panel to inspect MouseEvent fields"});
    auto def_panel = std::make_shared<EventPanel>("Pointer capture area (move / press / release)", 340.0F, 130.0F);
    def_panel->on_mouse_cb = [def_out](const au::MouseEvent &e) -> void {
        def_out->set(au::LocalizedString{
            "MouseEvent: action=" + std::string{au::to_string(e.action)} +
            " button=" + std::string{au::to_string(e.button)} + " pos=(" +
            std::to_string(static_cast<int>(e.position.x)) + "," + std::to_string(static_cast<int>(e.position.y)) +
            ")" + " local=(" + std::to_string(static_cast<int>(e.local_position.x)) + "," +
            std::to_string(static_cast<int>(e.local_position.y)) + ")" +
            " click_count=" + std::to_string(e.click_count) + " modifiers=" + mods_text(e.modifiers)});
    };
    au::Node default_body = au::Column{
        GradientTitle{"Event types"},
        au::Text{"1 Default - interactive capture panel: last MouseEvent fields shown live (State only, no stderr)"},
        au::Node{def_panel},
        au::Text{au::TextProps().set_content(*def_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - MouseEvent public fields: position, local_position, button, action, pointer_id, "
                        "click_count, modifiers, is_handled"));
    props.emplace_back(
        au::Text{"MouseEvent: position (window logical) | local_position (root-relative local) | button "
                 "Left/Right/Middle | action Press/Release/Move | click_count 1..3 | modifiers bitmask | is_handled"});
    props.push_back(demo_prop_label("KeyEvent: key (KeyCode integer), action Down/Up, modifiers"));
    props.emplace_back(au::Text{"KeyCode::Enter = " + std::to_string(static_cast<int>(au::KeyCode::Enter)) +
                                " | KeyCode::Escape = " + std::to_string(static_cast<int>(au::KeyCode::Escape)) +
                                " | KeyCode::Space = " + std::to_string(static_cast<int>(au::KeyCode::Space)) +
                                " | KeyAction: Down | Up"});
    props.push_back(demo_prop_label("TextInputEvent (committed text) vs TextCompositionEvent (IME preedit state)"));
    props.emplace_back(au::Text{"TextInputEvent.text = committed UTF-8 fragment (e.g. after IME commit)"});
    props.emplace_back(
        au::Text{"TextCompositionEvent: preedit | cursor_index | sel_start | sel_end (AURORA_NO_SELECTION = no "
                 "selection) | committed; has_preedit_selection() distinguishes active highlight"});
    props.push_back(
        demo_prop_label("Event consumption: Event::is_handled=true stops bubbling; Widget overrides "
                        "on_pointer_event/on_key_event/on_text_input/on_text_composition"));
    props.emplace_back(
        au::Text{"EventDispatcher dispatches MouseEvent/KeyEvent/TouchEvent to hit chain or focused widget; handled "
                 "event stops propagation"});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations
    auto key_log = std::make_shared<std::deque<std::string>>();
    auto key_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"keyboard monitor: focus the panel then press keys (last 10 records)"});
    auto key_panel = std::make_shared<EventPanel>("Keyboard monitor (focus me, press any key / combo)", 360.0F, 100.0F);
    key_panel->on_key_cb = [key_log, key_out](const au::KeyEvent &e) -> void {
        key_log->push_front("key=" + std::to_string(e.key) + " (" + au::key_name(static_cast<au::KeyCode>(e.key)) +
                            ") action=" + std::string{au::to_string(e.action)} + " modifiers=" +
                            mods_text(e.modifiers) + " mask=" + std::to_string(static_cast<int>(e.modifiers)));
        while (key_log->size() > 10) {
            key_log->pop_back();
        }
        std::string all;
        for (const auto &line : *key_log) {
            all += line + "\n";
        }
        key_out->set(au::LocalizedString{all});
    };
    key_panel->on_text_cb = [key_out](const au::TextInputEvent &e) -> void {
        key_out->set(au::LocalizedString{"TextInputEvent committed text length=" + std::to_string(e.text.size())});
    };
    key_panel->on_comp_cb = [key_out](const au::TextCompositionEvent &e) -> void {
        key_out->set(au::LocalizedString{"TextCompositionEvent preedit length=" + std::to_string(e.preedit.size()) +
                                         " cursor=" + std::to_string(e.cursor_index) +
                                         " has_selection=" + (e.has_preedit_selection() ? "true" : "false")});
    };
    auto focus_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("focus keyboard panel"));
    focus_btn->on_click = [key_panel]() -> void {
        if (auto *fm = au::resolve_focus_manager(*key_panel); fm != nullptr) {
            fm->request_focus(key_panel.get());
        }
    };

    auto drag_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"drag monitor: press inside panel and drag beyond its right edge; dx=0 dy=0"});
    auto drag_dx = std::make_shared<float>(0.0F);
    auto drag_dy = std::make_shared<float>(0.0F);
    auto drag_panel = std::make_shared<EventPanel>("Pointer capture (drag across border)", 300.0F, 90.0F);
    auto drag_mod = au::Modifier{}.draggable(
        [drag_dx, drag_dy, drag_out](au::Point delta, au::Point) -> void {
            *drag_dx += delta.x;
            *drag_dy += delta.y;
            const int bars = std::min(30, static_cast<int>(std::abs(*drag_dx) / 4.0F));
            drag_out->set(
                au::LocalizedString{"pointer capture active: dx=" + std::to_string(static_cast<int>(*drag_dx)) +
                                    " dy=" + std::to_string(static_cast<int>(*drag_dy)) +
                                    " |dx|=" + std::string(static_cast<std::size_t>(bars), '#')});
        },
        [drag_out]() -> void { drag_out->set(au::LocalizedString{"pointer capture started (press + move)"}); },
        [drag_out, drag_dx, drag_dy]() -> void {
            drag_out->set(
                au::LocalizedString{"pointer capture released: final dx=" + std::to_string(static_cast<int>(*drag_dx)) +
                                    " dy=" + std::to_string(static_cast<int>(*drag_dy))});
        });
    drag_panel->set_modifier(drag_mod);

    auto inner_count = std::make_shared<int>(0);
    auto outer_count = std::make_shared<int>(0);
    auto bubble_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"bubble: inner=0 outer=0"});
    auto refresh_bubble = [inner_count, outer_count, bubble_out]() -> void {
        bubble_out->set(au::LocalizedString{"bubble counters: inner=" + std::to_string(*inner_count) +
                                            " outer=" + std::to_string(*outer_count)});
    };
    auto inner_panel = std::make_shared<EventPanel>("inner target (clickable)", 190.0F, 60.0F);
    auto consume_flag = std::make_shared<bool>(false);
    inner_panel->on_mouse_cb = [inner_count, refresh_bubble](const au::MouseEvent &e) -> void {
        if (e.action == au::MouseAction::Press) {
            *inner_count += 1;
            refresh_bubble();
        }
    };
    inner_panel->consume_pointer = false;
    auto outer_root = std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{inner_panel}});
    outer_root->set_modifier(au::Modifier{}
                                 .padding(12.0F)
                                 .background(pal::AURORA_BG)
                                 .border(1.0F, pal::AURORA_BORDER)
                                 .clickable([outer_count, refresh_bubble]() -> void {
                                     *outer_count += 1;
                                     refresh_bubble();
                                 }));
    auto toggle_consume =
        std::make_shared<au::Button>(au::ButtonProps().set_label("toggle inner consume (off: inner then outer)"));
    toggle_consume->on_click = [inner_panel, consume_flag, bubble_out]() -> void {
        *consume_flag = !*consume_flag;
        inner_panel->consume_pointer = *consume_flag;
        bubble_out->set(au::LocalizedString{
            *consume_flag ? "consume ON: inner panel marks is_handled=true, outer clickable must NOT increment"
                          : "consume OFF: unhandled press bubbles to outer clickable"});
    };

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - keyboard monitor: focus panel and press keys (State log, last 10)"),
        au::Node{key_panel},
        au::Node{focus_btn},
        au::Text{au::TextProps().set_content(*key_out)},
        demo_prop_label("3 Combinations 2 - pointer capture drag beyond panel border with dx/dy bar"),
        au::Node{drag_panel},
        au::Text{au::TextProps().set_content(*drag_out)},
        demo_prop_label(
            "3 Combinations 3 - parent clickable + inner panel: consumption toggle changes bubbling order/counts"),
        au::Node{outer_root},
        au::Node{toggle_consume},
        au::Text{au::TextProps().set_content(*bubble_out)},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 5.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Event types · Aurora Demo", 920.0F, 840.0F, "event_types");
}
