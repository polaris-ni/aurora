// Undo/Redo demo (non-control, three sections):
//   1 Default    - string model + UndoStack: "append edit", "undo", "redo" closed loop.
//   2 Options    - push executes redo immediately + records; undo()/redo() return bool; can_undo()/can_redo();
//                  undo_description()/redo_description(); set_limit()/limit() trimming oldest.
//   3 Combinations - button enable state bound to can_undo/can_redo + mirrored history list with cursor;
//                  undo then push truncates old redo branch; limit=5 after 8 edits allows only 5 undos.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/state/undo_stack.h"
#include "demo_common.h"

namespace {

struct EditorModel {
    au::State<std::string> text{""};
    au::UndoStack stack;
    std::vector<std::string> history;  // mirror of public descriptions for display
    std::size_t cursor = 0;
    std::shared_ptr<au::State<au::LocalizedString>> info;
    std::shared_ptr<au::Button> b_undo;
    std::shared_ptr<au::Button> b_redo;

    void refresh() const {
        std::string hist = "history=[";
        for (std::size_t i = 0; i < history.size(); ++i) {
            if (i != 0) {
                hist += " | ";
            }
            hist += (i < cursor ? "* " : "  ") + history[i];
        }
        hist += "] cursor=" + std::to_string(cursor) + " count=" + std::to_string(stack.count()) +
                " index=" + std::to_string(stack.index()) + " limit=" + std::to_string(stack.limit()) +
                " can_undo=" + (stack.can_undo() ? "true" : "false") +
                " can_redo=" + (stack.can_redo() ? "true" : "false") + " undo_desc='" + stack.undo_description() +
                "' redo_desc='" + stack.redo_description() + "'";
        info->set(au::LocalizedString{"text='" + text.get() + "' | " + hist});
        if (b_undo) {
            b_undo->set_enabled(stack.can_undo());
        }
        if (b_redo) {
            b_redo->set_enabled(stack.can_redo());
        }
    }

    void push_append(const std::string &part) {
        const std::string prev = text.get();
        const std::string next = prev + part;
        au::UndoCommand cmd;
        const std::string desc = "append '" + part + "'";
        cmd.description = desc;
        // NOLINTNEXTLINE(bugprone-exception-escape)
        cmd.redo = [text = text, next]() -> void { text.set(next); };
        // NOLINTNEXTLINE(bugprone-exception-escape)
        cmd.undo = [text = text, prev]() -> void { text.set(prev); };
        stack.push(std::move(cmd));  // push runs redo immediately
        history.resize(cursor);
        history.push_back(desc);
        ++cursor;
        const std::size_t lim = stack.limit();
        while (history.size() > lim) {
            history.erase(history.begin());
            if (cursor > 0) {
                --cursor;
            }
        }
        refresh();
    }

    auto undo() -> bool {
        const bool ok = stack.undo();
        if (ok && cursor > 0) {
            --cursor;
        }
        refresh();
        return ok;
    }

    auto redo() -> bool {
        const bool ok = stack.redo();
        if (ok && cursor < history.size()) {
            ++cursor;
        }
        refresh();
        return ok;
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def = std::make_shared<EditorModel>();
    def->info = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"text=''"});
    auto def_text = au::Text{au::TextProps().set_content(*def->info)};
    auto def_append = std::make_shared<au::Button>(au::ButtonProps().set_label("append ' A'"));
    def_append->on_click = [def]() -> void { def->push_append(" A"); };
    auto def_undo = std::make_shared<au::Button>(au::ButtonProps().set_label("undo"));
    def_undo->on_click = [def]() -> void { (void)def->undo(); };
    auto def_redo = std::make_shared<au::Button>(au::ButtonProps().set_label("redo"));
    def_redo->on_click = [def]() -> void { (void)def->redo(); };
    def->b_undo = def_undo;
    def->b_redo = def_redo;
    def->refresh();
    au::Node default_body = demo_group(
        {demo_prop_label(
             "1 Default - State<string> model + UndoStack: append pushes command, undo/redo traverse history"),
         au::Row{au::Node{def_append}, au::Node{def_undo}, au::Node{def_redo}}, std::move(def_text)},
        8.0F);

    // 2 Options
    auto opt = std::make_shared<EditorModel>();
    opt->info = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"options model"});
    auto opt_push = std::make_shared<au::Button>(au::ButtonProps().set_label("push edit (redo runs inside push)"));
    opt_push->on_click = [opt]() -> void {
        static int n = 0;
        ++n;
        opt->push_append(" " + std::to_string(n));
    };
    auto opt_undo = std::make_shared<au::Button>(au::ButtonProps().set_label("undo() -> bool"));
    opt_undo->on_click = [opt]() -> void { (void)opt->undo(); };
    auto opt_redo = std::make_shared<au::Button>(au::ButtonProps().set_label("redo() -> bool"));
    opt_redo->on_click = [opt]() -> void { (void)opt->redo(); };
    auto opt_limit3 = std::make_shared<au::Button>(au::ButtonProps().set_label("set_limit(3)"));
    opt_limit3->on_click = [opt]() -> void {
        opt->stack.set_limit(3);
        while (opt->history.size() > 3) {
            opt->history.erase(opt->history.begin());
            if (opt->cursor > 0) {
                --opt->cursor;
            }
        }
        opt->refresh();
    };
    auto opt_limit_big = std::make_shared<au::Button>(au::ButtonProps().set_label("set_limit(100)"));
    opt_limit_big->on_click = [opt]() -> void {
        opt->stack.set_limit(100);
        opt->refresh();
    };
    auto opt_clear = std::make_shared<au::Button>(au::ButtonProps().set_label("clear()"));
    opt_clear->on_click = [opt]() -> void {
        opt->stack.clear();
        opt->history.clear();
        opt->cursor = 0;
        opt->refresh();
    };
    opt->b_undo = opt_undo;
    opt->b_redo = opt_redo;
    opt->refresh();
    au::Node props_body = demo_group({demo_prop_label("2 Options - push = execute redo + record; undo/redo return "
                                                      "bool; can_undo/can_redo; descriptions; set_limit/limit"),
                                      au::Row{au::Node{opt_push}, au::Node{opt_undo}, au::Node{opt_redo}},
                                      au::Row{au::Node{opt_limit3}, au::Node{opt_limit_big}, au::Node{opt_clear}},
                                      au::Text{au::TextProps().set_content(*opt->info)}},
                                     6.0F);

    // 3 Combinations
    auto link = std::make_shared<EditorModel>();
    link->info = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"linkages"});
    auto b_push = std::make_shared<au::Button>(au::ButtonProps().set_label("push edit"));
    b_push->on_click = [link]() -> void {
        static int n = 0;
        ++n;
        link->push_append(" " + std::to_string(n));
    };
    auto b_undo = std::make_shared<au::Button>(au::ButtonProps().set_label("undo"));
    b_undo->on_click = [link]() -> void { (void)link->undo(); };
    auto b_redo = std::make_shared<au::Button>(au::ButtonProps().set_label("redo"));
    b_redo->on_click = [link]() -> void { (void)link->redo(); };
    auto b_limit5 = std::make_shared<au::Button>(au::ButtonProps().set_label("set_limit(5)"));
    b_limit5->on_click = [link]() -> void {
        link->stack.set_limit(5);
        while (link->history.size() > 5) {
            link->history.erase(link->history.begin());
            if (link->cursor > 0) {
                --link->cursor;
            }
        }
        link->refresh();
    };
    auto b_eight = std::make_shared<au::Button>(au::ButtonProps().set_label("push 8 edits in a row"));
    b_eight->on_click = [link]() -> void {
        link->stack.set_limit(5);
        link->history.clear();
        link->cursor = 0;
        for (int i = 1; i <= 8; ++i) {
            link->push_append(" " + std::to_string(i));
        }
    };
    link->b_undo = b_undo;
    link->b_redo = b_redo;
    link->refresh();
    au::Node linkages_body = demo_group(
        {demo_prop_label("3 Combinations - buttons enabled by computed can_undo/can_redo; history list shows executed "
                         "(*) vs redo branch and cursor"),
         au::Row{au::Node{b_push}, au::Node{b_undo}, au::Node{b_redo}}, au::Row{au::Node{b_limit5}, au::Node{b_eight}},
         demo_prop_label("undo then push truncates old redo branch (redo button disables); set_limit(5) + 8 edits "
                         "allows only 5 undos"),
         au::Text{au::TextProps().set_content(*link->info)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Undo / Redo · Aurora Demo", 760.0F, 640.0F, "undo_redo");
}
