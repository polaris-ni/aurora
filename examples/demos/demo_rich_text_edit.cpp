// RichTextEdit widget demo (three sections):
//   1 Default    - original editor, initial spans, undo stack and shortcut line preserved (TC-APP-012).
//   2 Properties - text (plain_text/to_spans summary; content via load_spans), direction (nullopt/LTR/RTL),
//                  current_color inherited vs explicit; supplements: current_font, current_underline, toggle_*.
//   3 Linkages   - format buttons + selection/caret readout, external UndoStack buttons vs editor undo,
//                  direction x theme color inheritance + on_text_input / on_text_composition override counters.
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto small_editor(float h) -> std::shared_ptr<au::RichTextEdit> {
    auto e = std::make_shared<au::RichTextEdit>();
    std::vector<au::TextSpan> spans;
    au::TextSpan s;
    s.text.text = "Alpha beta gamma delta";
    s.font = au::Font{.size_pt = 14.0F};
    spans.push_back(s);
    e->load_spans(spans);
    e->set_modifier(au::Modifier{}.size(300.0F, h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return e;
}

class CountingEdit : public au::RichTextEdit {
  public:
    std::shared_ptr<au::State<int>> input_count = std::make_shared<au::State<int>>(0);
    std::shared_ptr<au::State<int>> composition_count = std::make_shared<au::State<int>>(0);

    auto on_text_input(au::TextInputEvent &e) -> void override {
        au::RichTextEdit::on_text_input(e);
        input_count->set(input_count->get() + 1);
    }

    auto on_text_composition(au::TextCompositionEvent &e) -> void override {
        au::RichTextEdit::on_text_composition(e);
        composition_count->set(composition_count->get() + 1);
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original RichTextEdit demo preserved.
    au::UndoStack undo_stack;
    auto editor = std::make_shared<au::RichTextEdit>();
    editor->set_undo_stack(&undo_stack);
    std::vector<au::TextSpan> initial;
    au::TextSpan title;
    title.text.text = "Aurora RichTextEdit";
    title.font.size_pt = 20.0F;
    title.font.weight = au::FontWeight::Bold;
    title.color = au::Color::blue();
    initial.push_back(title);
    au::TextSpan body;
    body.text.text = "\nSupports bold (Ctrl+B), italic (Ctrl+I), underline (Ctrl+U), undo (Ctrl+Z), redo (Ctrl+Y).";
    body.font.size_pt = 14.0F;
    initial.push_back(body);
    editor->load_spans(initial);
    au::Column original{
        GradientTitle{"RichTextEdit"}, gap(12),
        au::Text{"Shortcuts: Ctrl+B bold | Ctrl+I italic | Ctrl+U underline | Ctrl+Z undo | Ctrl+Y redo"},
        au::Node{std::static_pointer_cast<au::Widget>(editor)}};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("text: serialization summary only; content loaded with load_spans(vector<TextSpan>), read back "
                        "via plain_text()/to_spans()"));
    auto e_dir_auto = small_editor(64.0F);
    auto e_dir_ltr = small_editor(64.0F);
    e_dir_ltr->set_direction(au::TextDirection::LTR);
    auto e_dir_rtl = small_editor(64.0F);
    e_dir_rtl->set_direction(au::TextDirection::RTL);
    props.push_back(
        demo_prop_label("direction: set_direction(std::optional<TextDirection>) - nullopt (auto inherit), LTR, RTL (no "
                        "Auto enum value)"));
    props.emplace_back(au::Row{demo_prop_specimen("nullopt (auto)", au::Node{e_dir_auto}),
                               demo_prop_specimen("LTR", au::Node{e_dir_ltr}),
                               demo_prop_specimen("RTL", au::Node{e_dir_rtl})});
    auto e_color_inherit = small_editor(64.0F);
    auto e_color_explicit = small_editor(64.0F);
    e_color_explicit->set_current_color(pal::AURORA_ACCENT);
    auto input_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"plain_text = \"Alpha beta gamma delta\""});
    auto e_format = small_editor(74.0F);
    auto bold_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle_bold()"));
    bold_btn->on_click = [e_format]() -> void {
        e_format->toggle_bold();
        e_format->mark_needs_paint();
    };
    auto italic_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle_italic()"));
    italic_btn->on_click = [e_format]() -> void {
        e_format->toggle_italic();
        e_format->mark_needs_paint();
    };
    auto underline_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle_underline()"));
    underline_btn->on_click = [e_format]() -> void {
        e_format->toggle_underline();
        e_format->mark_needs_paint();
    };
    auto font24_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_current_font(22pt)"));
    font24_btn->on_click = [e_format]() -> void { e_format->set_current_font(au::Font{.size_pt = 22.0F}); };
    props.push_back(demo_prop_pair("current_color: inherited theme.on_surface vs explicit accent",
                                   au::Node{e_color_inherit}, au::Node{e_color_explicit}));
    props.push_back(
        demo_prop_label("public supplements: set_current_font(Font), set_current_underline(bool), "
                        "toggle_bold/italic/underline; operations affect subsequently typed text or the selection"));
    props.emplace_back(au::Row{
        demo_prop_specimen("format buttons targeting the small editor", au::Node{e_format}),
        demo_group({au::Row{au::Node{font24_btn}, au::Node{bold_btn}, au::Node{italic_btn}, au::Node{underline_btn}},
                    au::Text{au::TextProps().set_content(*input_label)}},
                   4.0F)});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: format + selection readout.
    auto live = small_editor(96.0F);
    auto sel_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"selection_start=0 selection_end=0 caret=0 | spans=1"});
    auto refresh_sel = [live, sel_state]() -> void {
        const auto spans = live->to_spans();
        sel_state->set(au::LocalizedString{"selection_start=" + std::to_string(live->selection_start()) +
                                           " selection_end=" + std::to_string(live->selection_end()) +
                                           " caret=" + std::to_string(live->caret()) + " | selected_text=\"" +
                                           live->selected_text() + "\" | spans=" + std::to_string(spans.size()) +
                                           " | plain=\"" + live->plain_text() + "\""});
    };
    auto b_bold = std::make_shared<au::Button>(au::ButtonProps().set_label("bold"));
    b_bold->on_click = [live]() -> void { live->toggle_bold(); };
    auto b_italic = std::make_shared<au::Button>(au::ButtonProps().set_label("italic"));
    b_italic->on_click = [live]() -> void { live->toggle_italic(); };
    auto b_under = std::make_shared<au::Button>(au::ButtonProps().set_label("underline"));
    b_under->on_click = [live]() -> void { live->toggle_underline(); };
    auto b_red = std::make_shared<au::Button>(au::ButtonProps().set_label("color red"));
    b_red->on_click = [live]() -> void { live->set_current_color(pal::AURORA_DANGER); };
    auto b_inherit = std::make_shared<au::Button>(au::ButtonProps().set_label("color inherit(nullopt)"));
    b_inherit->on_click = [live]() -> void { live->set_current_color(std::nullopt); };
    auto b_refresh = std::make_shared<au::Button>(au::ButtonProps().set_label("refresh selection readout"));
    b_refresh->on_click = [refresh_sel]() -> void { refresh_sel(); };
    au::Node format_stage =
        demo_group({demo_prop_label("select text in the editor or place caret; toggles affect the active selection or "
                                    "next typed characters; readout shows caret/selection/to_spans summary"),
                    au::Row{au::Node{b_bold}, au::Node{b_italic}, au::Node{b_under}, au::Node{b_red},
                            au::Node{b_inherit}, au::Node{b_refresh}},
                    au::Text{au::TextProps().set_content(*sel_state)}, au::Node{live}},
                   5.0F);

    // 3 Linkages 2: external UndoStack buttons.
    auto ext_stack = std::make_shared<au::UndoStack>();
    auto ext_editor = small_editor(84.0F);
    ext_editor->set_undo_stack(ext_stack.get());
    auto undo_state =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"can_undo=false can_redo=false"});
    auto refresh_undo = [ext_stack, undo_state]() -> void {
        undo_state->set(au::LocalizedString{std::string{"can_undo="} + (ext_stack->can_undo() ? "true" : "false") +
                                            " can_redo=" + (ext_stack->can_redo() ? "true" : "false") +
                                            " | undo_description=\"" + ext_stack->undo_description() + "\""});
    };
    auto undo_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("undo()"));
    undo_btn->on_click = [ext_stack, refresh_undo]() -> void {
        (void)ext_stack->undo();
        refresh_undo();
    };
    auto redo_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("redo()"));
    redo_btn->on_click = [ext_stack, refresh_undo]() -> void {
        (void)ext_stack->redo();
        refresh_undo();
    };
    auto check_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("refresh can_undo/can_redo"));
    check_btn->on_click = [refresh_undo]() -> void { refresh_undo(); };
    au::Node undo_stage = demo_group({demo_prop_label("external UndoStack via set_undo_stack(UndoStack*): editor "
                                                      "Ctrl+Z and these buttons share the same history"),
                                      au::Row{au::Node{undo_btn}, au::Node{redo_btn}, au::Node{check_btn}},
                                      au::Text{au::TextProps().set_content(*undo_state)}, au::Node{ext_editor}},
                                     5.0F);

    // 3 Linkages 3: direction + theme color + event hooks.
    auto counting = std::make_shared<CountingEdit>();
    counting->set_modifier(
        au::Modifier{}.size(300.0F, 84.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    std::vector<au::TextSpan> cs;
    au::TextSpan cspan;
    cspan.text.text = "Type here: hooks count input and composition events";
    cs.push_back(cspan);
    counting->load_spans(cs);
    auto dir_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"direction=nullopt (auto) | is_composing=false"});
    auto dir_auto_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("direction nullopt"));
    dir_auto_btn->on_click = [counting, dir_state]() -> void {
        counting->set_direction(std::nullopt);
        dir_state->set(au::LocalizedString{"direction=nullopt (auto) | is_composing=" +
                                           std::string{counting->is_composing() ? "true" : "false"}});
    };
    auto dir_ltr_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("direction LTR"));
    dir_ltr_btn->on_click = [counting, dir_state]() -> void {
        counting->set_direction(au::TextDirection::LTR);
        dir_state->set(au::LocalizedString{"direction=LTR | is_composing=" +
                                           std::string{counting->is_composing() ? "true" : "false"}});
    };
    auto dir_rtl_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("direction RTL"));
    dir_rtl_btn->on_click = [counting, dir_state]() -> void {
        counting->set_direction(au::TextDirection::RTL);
        dir_state->set(au::LocalizedString{"direction=RTL | is_composing=" +
                                           std::string{counting->is_composing() ? "true" : "false"}});
    };
    auto hook_text = au::computed([counting]() -> au::LocalizedString {
        return au::LocalizedString{"on_text_input=" + std::to_string(counting->input_count->get()) +
                                   " on_text_composition=" + std::to_string(counting->composition_count->get()) +
                                   " is_composing=" + std::string{counting->is_composing() ? "true" : "false"}};
    });
    auto hook_refresh = std::make_shared<au::Button>(au::ButtonProps().set_label("refresh is_composing"));
    hook_refresh->on_click = [counting, dir_state]() -> void {
        dir_state->set(au::LocalizedString{"is_composing=" + std::string{counting->is_composing() ? "true" : "false"}});
    };
    au::Node hook_stage = demo_group(
        {demo_prop_label("virtual hooks on_text_input / on_text_composition (override only, no setter): subclass calls "
                         "base and increments counters; direction switched live"),
         au::Row{au::Node{dir_auto_btn}, au::Node{dir_ltr_btn}, au::Node{dir_rtl_btn}, au::Node{hook_refresh}},
         au::Text{au::TextProps().set_content(*dir_state)}, au::Text{au::TextProps().set_content(hook_text)},
         au::Node{std::static_pointer_cast<au::Widget>(counting)}},
        5.0F);

    au::Node linkages_body = demo_group({std::move(format_stage), std::move(undo_stage), std::move(hook_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "RichTextEdit · Aurora Demo", 640.0F, 400.0F, "rich_text_edit");
}
