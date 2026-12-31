// Accessibility (a11y) non-control mechanisms demo:
//   1 Default      - simulated screen-reader inspector over real controls + custom drawn swatches.
//   2 Options      - explicit label override vs derived name, semantic_label on Icon, modal flag,
//                    labelled_by stable_key association, a11y::ProviderRegistry register/unregister/broadcast/announce.
//   3 Combinations - public a11y action execution (Invoke/Toggle/Value/replace text), custom widget semantic
//                    completion before/after comparison, and live-region announce.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/a11y_provider.h"
#include "aurora/widget/button.h"
#include "aurora/widget/checkbox.h"
#include "aurora/widget/icon_widget.h"
#include "aurora/widget/slider.h"
#include "aurora/widget/text_input.h"
#include "demo_common.h"

namespace {

using namespace aurora;

auto mk_btn(const std::string &label, std::function<void()> fn) -> Node {
    auto b = std::make_shared<Button>(ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return Node{b};
}

auto actions_text(AccessibilityAction a) -> std::string {
    std::string s;
    auto add = [&](AccessibilityAction bit, const char *name) {
        if ((static_cast<unsigned>(a) & static_cast<unsigned>(bit)) != 0U) {
            if (!s.empty()) {
                s += "|";
            }
            s += name;
        }
    };
    add(AccessibilityAction::Focus, "Focus");
    add(AccessibilityAction::Click, "Click");
    add(AccessibilityAction::Invoke, "Invoke");
    add(AccessibilityAction::Toggle, "Toggle");
    add(AccessibilityAction::Value, "Value");
    add(AccessibilityAction::Select, "Select");
    add(AccessibilityAction::ScrollUp, "ScrollUp");
    add(AccessibilityAction::ScrollDown, "ScrollDown");
    add(AccessibilityAction::ScrollIntoView, "ScrollIntoView");
    return s.empty() ? "None" : s;
}

auto describe_widget(const Widget &w, const std::string &tag) -> std::string {
    const auto st = w.accessibility_state();
    std::string s = "selected=" + tag;
    s += "\nrole=" + std::string{to_string(w.accessibility_role())};
    s += "\nlabel=\"" + w.accessibility_label() + "\" value=\"" + w.accessibility_value() + "\" hint=\"" +
         w.accessibility_hint() + "\"";
    s += "\nstate: focused=" + std::string{st.focused ? "1" : "0"} +
         " checkable=" + std::string{st.checkable ? "1" : "0"} + " checked=" + std::string{st.checked ? "1" : "0"} +
         " disabled=" + std::string{st.disabled ? "1" : "0"} + " read_only=" + std::string{st.read_only ? "1" : "0"} +
         " modal=" + std::string{w.is_accessibility_modal() ? "1" : "0"};
    s += "\nactions=" + actions_text(w.accessibility_actions());
    if (const auto r = w.accessibility_range(); r.has_value()) {
        s += "\nrange: min=" + std::to_string(r->min) + " max=" + std::to_string(r->max) +
             " step=" + std::to_string(r->step) + " value=" + std::to_string(r->value);
    }
    if (const auto sc = w.accessibility_scroll(); sc.has_value()) {
        s += "\nscroll: pos=" + std::to_string(sc->position) + " max=" + std::to_string(sc->max);
    }
    if (const auto sel = w.accessibility_selection(); sel.has_value()) {
        s += "\nselection: " + std::to_string(sel->start) + ".." + std::to_string(sel->end);
    }
    return s;
}

class ColorSwatch : public Widget {
  public:
    explicit ColorSwatch(Color c, std::string text = {}) : color_(c), text_(std::move(text)) {}
    [[nodiscard]] auto type_name() const -> const char * override { return "ColorSwatch"; }
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = 120.0F, .height = 40.0F});
    }
    auto on_paint(Painter &p, const Rect &b, const BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 8.0F, color_);
        if (!text_.empty()) {
            p.draw_text(Rect{.origin = Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 12.0F},
                             .size = Size{.width = b.size.width - 16.0F, .height = 18.0F}},
                        text_, Font{.size_pt = 11.0F}, Color::white());
        }
    }

  private:
    Color color_;
    std::string text_;
};

// Custom switch-like card: `complete_ == false` shows what a naive custom widget exposes (generic,
// no name, no toggle action). `complete_ == true` opts into full semantics + handles Toggle action.
class ToggleCard : public Widget {
  public:
    ToggleCard(bool complete, std::string label) : complete_(complete), label_(std::move(label)) {
        set_focusable(true);
    }
    [[nodiscard]] auto type_name() const -> const char * override { return "ToggleCard"; }
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override {
        return complete_ ? AccessibilityRole::Switch : Widget::accessibility_role();
    }
    [[nodiscard]] auto accessibility_label() const -> std::string override {
        return complete_ ? label_ : Widget::accessibility_label();
    }
    [[nodiscard]] auto accessibility_value() const -> std::string override {
        return complete_ ? (checked_ ? "on" : "off") : Widget::accessibility_value();
    }
    [[nodiscard]] auto accessibility_state() const -> AccessibilityState override {
        auto st = Widget::accessibility_state();
        if (complete_) {
            st.checkable = true;
            st.checked = checked_;
        }
        return st;
    }
    [[nodiscard]] auto accessibility_actions() const -> AccessibilityAction override {
        if (!complete_) {
            return Widget::accessibility_actions();
        }
        return AccessibilityAction::Toggle | AccessibilityAction::Focus;
    }
    auto perform_accessibility_action(const AccessibilityActionRequest &req) -> bool override {
        if (complete_ && (req.action == AccessibilityAction::Toggle || req.action == AccessibilityAction::Click ||
                          req.action == AccessibilityAction::Invoke)) {
            checked_ = !checked_;
            mark_needs_paint();
            return true;
        }
        return Widget::perform_accessibility_action(req);
    }
    [[nodiscard]] auto checked() const -> bool { return checked_; }
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = 190.0F, .height = 56.0F});
    }
    auto on_paint(Painter &p, const Rect &b, const BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 10.0F, checked_ ? pal::AURORA_PRIMARY_SOFT : pal::AURORA_SURFACE);
        p.draw_rounded_border(b, 10.0F, 1.5F, checked_ ? pal::AURORA_PRIMARY : pal::AURORA_BORDER);
        p.draw_text(Rect{.origin = Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 10.0F},
                         .size = Size{.width = b.size.width - 24.0F, .height = 18.0F}},
                    label_ + (checked_ ? "  ON" : "  OFF"), Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
        p.draw_text(Rect{.origin = Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 32.0F},
                         .size = Size{.width = b.size.width - 24.0F, .height = 16.0F}},
                    complete_ ? "semantic Switch + Toggle action" : "bare Widget: Generic, no name/actions",
                    Font{.size_pt = 9.0F}, pal::AURORA_MUTED);
    }

  private:
    bool complete_ = false;
    bool checked_ = false;
    std::string label_;
};

class LocalProvider : public a11y::Provider {
  public:
    auto activate() -> void override { active_ = true; }
    auto deactivate() -> void override { active_ = false; }
    auto sync_if_dirty() -> void override {
        if (dirty_) {
            sync_count_++;
            dirty_ = false;
        }
    }
    auto mark_dirty() -> void override {
        dirty_ = true;
        dirty_marks_++;
    }
    [[nodiscard]] auto is_active() const -> bool override { return active_; }
    [[nodiscard]] auto name() const -> std::string override { return "demo-recording-provider"; }
    auto on_event(const AccessibilityEvent &e) -> void override {
        event_count_++;
        last_kind_ = std::string{to_string(e.kind)};
    }
    auto on_announcement(const std::string &text, const Widget * /*target*/) -> void override {
        announcement_ = text;
        announcement_count_++;
    }
    [[nodiscard]] auto dirty() const -> bool { return dirty_; }
    [[nodiscard]] auto dirty_marks() const -> int { return dirty_marks_; }
    [[nodiscard]] auto sync_count() const -> int { return sync_count_; }
    [[nodiscard]] auto event_count() const -> int { return event_count_; }
    [[nodiscard]] auto last_kind() const -> const std::string & { return last_kind_; }
    [[nodiscard]] auto announcement() const -> const std::string & { return announcement_; }

  private:
    bool active_ = false;
    bool dirty_ = false;
    int dirty_marks_ = 0;
    int sync_count_ = 0;
    int event_count_ = 0;
    int announcement_count_ = 0;
    std::string last_kind_;
    std::string announcement_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // Shared sample controls (real interactive widgets).
    auto btn = std::make_shared<Button>(ButtonProps().set_label("Save changes"));
    auto btn_clicks = std::make_shared<State<int>>(0);
    auto check_state = std::make_shared<State<bool>>(false);
    auto slider_state = std::make_shared<State<double>>(50.0);
    auto text_input =
        std::make_shared<TextInput>(TextInputProps().set_value("hello world").set_placeholder("Search..."));
    text_input->set_accessibility_label("Search query");
    auto slider = std::make_shared<Slider>(*slider_state);
    slider->set_range(0.0, 100.0);
    slider->set_step(1.0);
    slider->set_value(50.0);
    auto check = std::make_shared<Checkbox>(*check_state);
    check->set_accessibility_label("Enable notifications");
    auto deco_icon = std::make_shared<Icon>();
    auto sem_icon = std::make_shared<Icon>();
    sem_icon->set_semantic_label("Search icon");
    auto swatch = std::make_shared<ColorSwatch>(pal::AURORA_ACCENT, "no label");
    auto naive_card = std::make_shared<ToggleCard>(false, "Wi-Fi");
    auto full_card = std::make_shared<ToggleCard>(true, "Wi-Fi");

    auto inspector =
        std::make_shared<State<LocalizedString>>(LocalizedString{describe_widget(*btn, "Button 'Save changes'")});
    auto inspect = [inspector](const Widget &w, const std::string &tag) {
        inspector->set(LocalizedString{describe_widget(w, tag)});
    };

    btn->on_click = [btn_clicks, inspector, b = btn.get()]() {
        btn_clicks->set(btn_clicks->get() + 1);
        inspector->set(LocalizedString{
            describe_widget(*b, "Button 'Save changes' (clicked " + std::to_string(btn_clicks->get()) + "x)")});
    };
    check->set_on_changed(
        [inspector, c = check.get()](bool) { inspector->set(LocalizedString{describe_widget(*c, "Checkbox")}); });
    slider->set_on_changed(
        [inspector, s = slider.get()](double) { inspector->set(LocalizedString{describe_widget(*s, "Slider")}); });
    text_input->set_on_changed([inspector, t = text_input.get()](const std::string &) {
        inspector->set(LocalizedString{describe_widget(*t, "TextInput")});
    });

    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"Accessibility (a11y)"},
        au::Text{"1 Default - simulated screen reader: click any sample to inspect role/label/value/state/actions; "
                 "toggling Checkbox or dragging Slider refreshes the readout live."},
        au::Row{
            Node{btn},
            Node{check},
        },
        au::Row{
            au::Text{"Range 0..100:"},
            Node{slider},
        },
        au::Row{
            au::Text{"TextInput (explicit set_accessibility_label 'Search query'):"},
            Node{text_input},
        },
        au::Row{
            au::Text{"Decorative Icon (no semantic_label):"},
            Node{deco_icon},
            au::Text{"Icon with set_semantic_label('Search icon'):"},
            Node{sem_icon},
            au::Text{"Plain ColorSwatch:"},
            Node{swatch},
        },
        au::Row{
            mk_btn("inspect Button", [inspect, b = btn.get()]() { inspect(*b, "Button"); }),
            mk_btn("inspect Checkbox", [inspect, c = check.get()]() { inspect(*c, "Checkbox"); }),
            mk_btn("inspect Slider", [inspect, s = slider.get()]() { inspect(*s, "Slider"); }),
            mk_btn("inspect TextInput",
                   [inspect, t = text_input.get()]() { inspect(*t, "TextInput (explicit label)"); }),
            mk_btn("inspect decorative Icon", [inspect, i = deco_icon.get()]() { inspect(*i, "decorative Icon"); }),
            mk_btn("inspect semantic Icon", [inspect, i = sem_icon.get()]() { inspect(*i, "Icon semantic_label"); }),
            mk_btn("inspect ColorSwatch", [inspect, s = swatch.get()]() { inspect(*s, "ColorSwatch"); }),
        },
        Card{
            au::Text{"Simulated screen-reader output:"},
            au::Text{au::TextProps().set_content(*inspector)},
        },
    };

    // 2 Options
    auto options_out = std::make_shared<State<LocalizedString>>(LocalizedString{"options: press a button"});
    LocalProvider provider;
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - accessibility semantics & provider registry"));
    props.emplace_back(au::Text{
        "set_accessibility_label(string) sets explicit name (highest priority except set_labelled_by reference). "
        "Button derives name from its label text when not explicit; Checkbox default has no text label; Icon uses "
        "semantic_label when set, otherwise empty Image (decorative, pruned from semantics)."});
    props.emplace_back(
        au::Text{"set_accessibility_modal(bool) / is_accessibility_modal(): semantic modal flag (e.g. Dialog); read by "
                 "accessibility_state/is_accessibility_modal and platform bridges."});
    props.emplace_back(
        au::Text{"set_labelled_by(stable_key): reference label association (aria-labelledby). Set "
                 "stable_key('lbl_email') on a Text label and set_labelled_by('lbl_email') on the input; the projected "
                 "semantics tree resolves the input's name from the referenced control's name."});
    props.emplace_back(
        au::Text{"a11y::Provider (platform accessibility backend interface: "
                 "activate/deactivate/sync_if_dirty/mark_dirty/is_active/set_root/set_rtl/on_event/on_announcement/"
                 "on_widget_destroying/name) is NOT au::Provider<T> (UI environment dependency injection). Bridged on "
                 "Windows UIA, macOS NSAccessibility, WASM WasmAriaBridge (window/wasm_aria.h)."});
    props.emplace_back(
        au::Text{"aurora::a11y::detail::ProviderRegistry::instance() / free functions register_provider(Provider&), "
                 "unregister_provider(Provider&), registered_provider_count(), "
                 "broadcast_to_providers(AccessibilityEvent), set_accessibility_broadcast_hook / "
                 "set_accessibility_widget_destroy_hook. Registry holds raw pointers (non-owning), broadcasts only to "
                 "active providers, first register installs global hooks, last unregister uninstalls them."});
    props.emplace_back(au::Row{
        mk_btn("set explicit label on Button",
               [btn, inspector]() {
                   btn->set_accessibility_label("Commit all pending edits");
                   inspector->set(LocalizedString{describe_widget(*btn, "Button (explicit label override)")});
               }),
        mk_btn("reset Button label",
               [btn, inspector]() {
                   btn->set_accessibility_label("");
                   inspector->set(LocalizedString{describe_widget(*btn, "Button (derived from label)")});
               }),
        mk_btn("toggle modal on ColorSwatch",
               [swatch, inspector]() {
                   swatch->set_accessibility_modal(!swatch->is_accessibility_modal());
                   inspector->set(LocalizedString{describe_widget(
                       *swatch,
                       "ColorSwatch modal=" + std::string{swatch->is_accessibility_modal() ? "true" : "false"})});
               }),
        mk_btn("label association: text_input.set_labelled_by('lbl_search')",
               [text_input, inspector]() {
                   text_input->set_labelled_by("lbl_search");
                   inspector->set(
                       LocalizedString{describe_widget(*text_input,
                                                       "TextInput labelled_by='lbl_search' (stable_key of a Text "
                                                       "label; projection resolves name in full tree)")});
               }),
    });
    props.emplace_back(au::Row{
        mk_btn("register_provider + activate",
               [&provider, options_out]() {
                   a11y::register_provider(provider);
                   provider.activate();
                   options_out->set(LocalizedString{
                       "registered_provider_count=" + std::to_string(a11y::registered_provider_count()) +
                       " active=" + (provider.is_active() ? "true" : "false")});
               }),
        mk_btn("broadcast StructureChanged + focus_changed on Button",
               [&provider, btn, options_out]() {
                   notify_accessibility_structure_changed(btn.get());
                   notify_accessibility_focus_changed(btn.get());
                   provider.sync_if_dirty();
                   options_out->set(LocalizedString{
                       "broadcast done: count=" + std::to_string(a11y::registered_provider_count()) + " dirty_marks=" +
                       std::to_string(provider.dirty_marks()) + " events=" + std::to_string(provider.event_count()) +
                       " last=" + provider.last_kind() + " syncs=" + std::to_string(provider.sync_count())});
               }),
        mk_btn("unregister_provider + deactivate",
               [&provider, options_out]() {
                   a11y::unregister_provider(provider);
                   provider.deactivate();
                   options_out->set(LocalizedString{
                       "unregistered: registered_provider_count=" + std::to_string(a11y::registered_provider_count()) +
                       " active=" + (provider.is_active() ? "true" : "false")});
               }),
    });
    props.emplace_back(au::Text{au::TextProps().set_content(*options_out)});
    props.emplace_back(au::Text{
        "Playground for provider registration (a11y::Provider subclass in this demo, safe recording-only backend)."});
    auto props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    auto action_out = std::make_shared<State<LocalizedString>>(LocalizedString{"a11y actions: press a button"});
    std::vector<au::Node> comb;
    comb.push_back(
        demo_prop_label("3 Combinations - public accessibility actions, custom widget semantic completion, announce"));
    comb.emplace_back(au::Row{
        mk_btn("Invoke Button via perform_accessibility_action",
               [btn, btn_clicks, action_out, inspector]() {
                   const bool ok = btn->perform_accessibility_action(
                       AccessibilityActionRequest{.action = AccessibilityAction::Invoke, .number = 0.0, .text = {}});
                   action_out->set(
                       LocalizedString{"perform_accessibility_action(Invoke) returned " +
                                       std::string{ok ? "true" : "false (needs live focus manager/dispatch context)"} +
                                       ", clicks=" + std::to_string(btn_clicks->get())});
                   inspector->set(LocalizedString{describe_widget(*btn, "Button after Invoke action")});
               }),
        mk_btn("Toggle Checkbox via action",
               [check, check_state, action_out, inspector]() {
                   const bool ok = check->perform_accessibility_action(
                       AccessibilityActionRequest{.action = AccessibilityAction::Toggle, .number = 0.0, .text = {}});
                   action_out->set(LocalizedString{"perform_accessibility_action(Toggle) returned " +
                                                   std::string{ok ? "true" : "false"} +
                                                   ", state=" + (check_state->get() ? "true" : "false") +
                                                   " value=" + check->accessibility_value()});
                   inspector->set(LocalizedString{describe_widget(*check, "Checkbox after Toggle")});
               }),
        mk_btn("Slider +10 via Value action",
               [slider, slider_state, action_out, inspector]() {
                   const double next = slider_state->get() + 10.0 > 100.0 ? 0.0 : slider_state->get() + 10.0;
                   const bool ok = slider->perform_accessibility_action(
                       AccessibilityActionRequest{.action = AccessibilityAction::Value, .number = next, .text = {}});
                   action_out->set(LocalizedString{"perform_accessibility_action(Value number=" + std::to_string(next) +
                                                   ") returned " + std::string{ok ? "true" : "false"} +
                                                   " value=" + slider->accessibility_value()});
                   inspector->set(LocalizedString{describe_widget(*slider, "Slider after Value action")});
               }),
        mk_btn("TextInput replace text via Value action",
               [text_input, action_out, inspector]() {
                   const bool ok = text_input->perform_accessibility_action(AccessibilityActionRequest{
                       .action = AccessibilityAction::Value, .number = 0.0, .text = "Read accessibility"});
                   action_out->set(LocalizedString{
                       "perform_accessibility_action(Value text='Read accessibility') returned " +
                       std::string{ok ? "true" : "false"} + " value=" + text_input->accessibility_value()});
                   inspector->set(LocalizedString{describe_widget(*text_input, "TextInput after replace text")});
               }),
    });
    comb.emplace_back(au::Row{
        mk_btn("inspect naive ToggleCard (no semantic overrides)",
               [naive_card, inspector]() {
                   inspector->set(
                       LocalizedString{describe_widget(*naive_card, "custom ToggleCard incomplete semantics")});
               }),
        mk_btn("inspect complete ToggleCard (Role Switch + Toggle)",
               [full_card, inspector]() {
                   inspector->set(LocalizedString{describe_widget(*full_card, "custom ToggleCard complete semantics")});
               }),
        mk_btn("perform Toggle action on complete ToggleCard",
               [full_card, action_out, inspector]() {
                   const bool ok = full_card->perform_accessibility_action(
                       AccessibilityActionRequest{.action = AccessibilityAction::Toggle, .number = 0.0, .text = {}});
                   action_out->set(LocalizedString{"custom card Toggle action returned " +
                                                   std::string{ok ? "true" : "false"} +
                                                   " checked=" + (full_card->checked() ? "true" : "false")});
                   inspector->set(
                       LocalizedString{describe_widget(*full_card, "custom ToggleCard after Toggle action")});
               }),
    });
    comb.emplace_back(au::Row{Node{naive_card}, Node{full_card}});
    comb.emplace_back(au::Row{
        mk_btn("announce('Saved') from Button",
               [btn, action_out]() {
                   btn->announce("Saved");
                   action_out->set(LocalizedString{"announced 'Saved' (live region; non-focus-change notification)"});
               }),
        mk_btn("notify_accessibility_announcement('Upload complete')",
               [action_out]() {
                   notify_accessibility_announcement("Upload complete", nullptr);
                   action_out->set(
                       LocalizedString{"notify_accessibility_announcement('Upload complete', nullptr) sent"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*action_out)});
    comb.emplace_back(au::Text{"Simulated screen-reader output (custom widget comparison):"});
    comb.emplace_back(au::Text{au::TextProps().set_content(*inspector)});
    comb.emplace_back(
        au::Text{"Platform bridges translate announce() into Windows UIA live region (UIA_LiveRegionChanged / Notify), "
                 "macOS NSAccessibility announcement (NSAccessibilityPostNotificationWithUserInfo), and WASM "
                 "WasmAriaBridge aria-live region. Custom widgets must override accessibility_* hooks and "
                 "perform_accessibility_action to be operable by screen readers."});

    const int rc = run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                                     "Accessibility · Aurora Demo", 1060.0F, 1180.0F, "accessibility");
    // Cleanup: ensure demo provider is not left registered after the window exits.
    if (provider.is_active() || a11y::registered_provider_count() > 0) {
        a11y::unregister_provider(provider);
        provider.deactivate();
    }
    return rc;
}
