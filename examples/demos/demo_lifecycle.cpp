// Lifecycle widget demo (three sections):
//   1 Default    - original mount/unmount hook example preserved verbatim (Show hides without remounting; header docs
//                  confirm both Show and Widget::set_show are non-structural hides that keep the subtree alive).
//   2 Properties - constructor signature Lifecycle(Node, MountCb, UnmountCb = {}) demonstrated twice:
//                  full dual callbacks (on_mount + on_unmount) vs on_mount-only safe null unmount callback;
//                  collect_signals is empty so unrelated State reads never rerun the mount hook.
//   3 Linkages   - lifecycle counters: Show hide/show vs Widget::set_show(false/true) both preserve mount/unmount and
//                  inner counter; structural removal through Repeater shrink destroys the Lifecycle -> on_unmount
//                  fires, re-add creates new child -> on_mount fires again and inner counter resets; sibling insertion
//                  mounts only the new row; external State mutation leaves mount count unchanged (no auto rerun).
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

// Shared probe bundle for lifecycle counters used by section 3 stages.
struct Probe {
    au::State<int> mounts{0};
    au::State<int> unmounts{0};
    au::State<int> inner{0};
    au::State<au::LocalizedString> readout{au::LocalizedString{"mounts=0 unmounts=0 inner=0"}};

    auto refresh() const -> void {
        readout.set(au::LocalizedString{"mounts=" + std::to_string(mounts.get()) + " unmounts=" +
                                        std::to_string(unmounts.get()) + " inner=" + std::to_string(inner.get())});
    }

    [[nodiscard]] auto make_node(const std::string &label) const -> au::Node {
        Probe self = *this;
        auto btn = std::make_shared<au::Button>(au::ButtonProps().set_label("increment inner"));
        btn->on_click = [self]() -> void {
            self.inner.set(self.inner.get() + 1);
            self.refresh();
        };
        auto row = std::make_shared<au::Column>();
        row->add(au::Node{std::make_shared<au::Text>(au::LocalizedString{label})});
        row->add(au::Node{btn});
        return au::Lifecycle(
            au::Node{row},
            [self](const au::BuildContext &) -> void {
                self.mounts.set(self.mounts.get() + 1);
                self.inner.set(0);
                self.refresh();
            },
            [self]() -> void {
                self.unmounts.set(self.unmounts.get() + 1);
                self.refresh();
            });
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // ---------------------------------------------------------------------
    // 1 Default: original mount/unmount hook example preserved.
    // ---------------------------------------------------------------------
    auto mount_count = au::State<int>{0};
    auto status = au::State<au::LocalizedString>{au::LocalizedString{"Not mounted"}};
    auto count_label = au::State<au::LocalizedString>{au::LocalizedString{"on_mount trigger count: 0"}};
    auto visible = au::State<bool>{true};

    au::Node subtree = au::Lifecycle(
        au::Text{au::LocalizedString{"This subtree is wrapped by Lifecycle"}},
        [mount_count, status, count_label](const au::BuildContext &) -> void {
            mount_count.set(mount_count.get() + 1);
            const int n = mount_count.get();
            status.set(au::LocalizedString{"Mounted (#" + std::to_string(n) + ")"});
            count_label.set(au::LocalizedString{"on_mount trigger count: " + std::to_string(n)});
            AURORA_LOG_INFO("demo", "[Lifecycle] on_mount #", n);
        },
        [status]() -> void {
            status.set(au::LocalizedString{"Unmounted"});
            AURORA_LOG_INFO("demo", "[Lifecycle] on_unmount");
        });

    au::Button toggle{au::ButtonProps().set_label(au::LocalizedString{"Show/hide subtree (Show)"})};
    toggle.on_click = [visible]() -> void { visible.set(!visible.get()); };

    au::Node default_root = au::Column{
        GradientTitle{"Lifecycle widget"},
        gap(12),
        std::move(toggle),
        gap(8),
        au::Show{visible, std::move(subtree)},
        gap(8),
        au::Text{au::TextProps().set_content(status)},
        au::Text{au::TextProps().set_content(count_label)},
        au::Text{au::LocalizedString{"Tip: showing/hiding subtree with Show does not remount (count stays 1); "
                                     "on_unmount triggers only when window closes"}},
    };
    au::Node default_body = Card{std::move(default_root)};

    // ---------------------------------------------------------------------
    // 2 Properties.
    // ---------------------------------------------------------------------
    auto dual_mounts = std::make_shared<au::State<int>>(0);
    auto dual_unmounts = std::make_shared<au::State<int>>(0);
    auto dual_text =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"dual callbacks: mount=0 unmount=0"});
    auto sync_dual = [dual_mounts, dual_unmounts, dual_text]() -> void {
        dual_text->set(au::LocalizedString{"dual callbacks: mount=" + std::to_string(dual_mounts->get()) +
                                           " unmount=" + std::to_string(dual_unmounts->get())});
    };
    auto dual_node = au::Lifecycle(
        au::Text{"wrapped subtree with both callbacks"},
        [dual_mounts, dual_unmounts, sync_dual](const au::BuildContext &) -> void {
            dual_mounts->set(dual_mounts->get() + 1);
            sync_dual();
        },
        [dual_unmounts, sync_dual]() -> void {
            dual_unmounts->set(dual_unmounts->get() + 1);
            sync_dual();
        });

    auto only_mount = std::make_shared<au::State<int>>(0);
    auto only_text = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"on_mount only: mount=0 (on_unmount omitted => safe no-op)"});
    auto only_node = au::Lifecycle(
        au::Text{"wrapped subtree with on_mount only"}, [only_mount, only_text](const au::BuildContext &) -> void {
            only_mount->set(only_mount->get() + 1);
            only_text->set(au::LocalizedString{"on_mount only: mount=" + std::to_string(only_mount->get()) +
                                               " (on_unmount omitted => safe no-op)"});
        });

    au::Node props_body = demo_group(
        {demo_prop_label("2 Properties - Lifecycle(Node child, MountCb on_mount, UnmountCb on_unmount = {})"),
         demo_prop_specimen("dual callbacks on_mount + on_unmount", au::Node{std::move(dual_node)}),
         au::Text{au::TextProps().set_content(*dual_text)},
         demo_prop_specimen("on_mount only (unmount callback nullable)", au::Node{std::move(only_node)}),
         au::Text{au::TextProps().set_content(*only_text)},
         demo_prop_label("collect_signals is empty: reading/writing State in on_mount never reschedules or rebuilds "
                         "the wrapped subtree; cleanup belongs in on_unmount"),
         au::Text{"Tip: static Lifecycle nodes above remain mounted for window lifetime; structural unmount is "
                  "demonstrated in section 3 via Repeater shrink"}},
        6.0F);

    // ---------------------------------------------------------------------
    // 3 Linkages.
    // ---------------------------------------------------------------------
    // Stage A: Show condition hide/show preserves lifecycle (non-structural hide).
    Probe show_probe;
    auto show_vis = std::make_shared<au::State<bool>>(true);
    auto show_holder =
        std::make_shared<au::Show>(au::ReadOnlyState<bool>{*show_vis}, show_probe.make_node("Show-wrapped subtree"));
    auto b_show = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle Show condition"));
    b_show->on_click = [show_vis, show_probe]() -> void {
        show_vis->set(!show_vis->get());
        show_probe.refresh();
    };
    // Stage B: Widget::set_show(false/true) hides without destructing child.
    Probe setshow_probe;
    auto setshow_widget = std::make_shared<au::Lifecycle>(
        au::Node{std::make_shared<au::Text>(au::LocalizedString{"Widget::set_show subtree"})},
        [setshow_probe](const au::BuildContext &) -> void {
            setshow_probe.mounts.set(setshow_probe.mounts.get() + 1);
            setshow_probe.inner.set(0);
            setshow_probe.refresh();
        },
        [setshow_probe]() -> void {
            setshow_probe.unmounts.set(setshow_probe.unmounts.get() + 1);
            setshow_probe.refresh();
        });
    auto b_setshow = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle base Widget::set_show"));
    b_setshow->on_click = [setshow_widget, setshow_probe]() -> void {
        static bool shown = true;
        shown = !shown;
        setshow_widget->set_show(shown);
        setshow_probe.refresh();
    };

    // Stage C: structural removal through Repeater shrink destroys Lifecycle => unmount; re-add mounts again, inner
    // reset.
    Probe rep_probe;
    auto rows = std::make_shared<au::State<std::vector<int>>>(std::vector<int>{1});
    auto rep = std::make_shared<au::Repeater<int>>(*rows, [rep_probe](const int &id, int /*index*/) -> au::Node {
        return rep_probe.make_node("row " + std::to_string(id));
    });
    auto b_add_row = std::make_shared<au::Button>(au::ButtonProps().set_label("add sibling row"));
    b_add_row->on_click = [rows, rep_probe]() -> void {
        rows->update([](std::vector<int> next) -> std::vector<int> {
            next.push_back(static_cast<int>(next.size()) + 1);
            return next;
        });
        rep_probe.refresh();
    };
    auto b_pop_row = std::make_shared<au::Button>(au::ButtonProps().set_label("remove last row"));
    b_pop_row->on_click = [rows, rep_probe]() -> void {
        rows->update([](std::vector<int> next) -> std::vector<int> {
            if (!next.empty()) {
                next.pop_back();
            }
            return next;
        });
        rep_probe.refresh();
    };
    auto b_reset_rows = std::make_shared<au::Button>(au::ButtonProps().set_label("reset one fresh row"));
    b_reset_rows->on_click = [rows, rep_probe]() -> void {
        rows->set(std::vector<int>{1});
        rep_probe.refresh();
    };

    // External State churn must not rerun Lifecycle mount hook (no auto rerun).
    auto external_state = std::make_shared<au::State<int>>(0);
    auto external_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"external State=0 (mount count must not change)"});
    auto b_external = std::make_shared<au::Button>(au::ButtonProps().set_label("mutate unrelated external State"));
    b_external->on_click = [external_state, external_label]() -> void {
        external_state->set(external_state->get() + 1);
        external_label->set(au::LocalizedString{"external State=" + std::to_string(external_state->get()) +
                                                " (Lifecycle mount/unmount counters unchanged)"});
    };

    auto linkage_col = std::make_shared<au::Column>();
    linkage_col->add(au::Node{demo_prop_label(
        "Show hide/show (non-structural): mount/unmount counts stay unchanged, inner clicks preserved while hidden")});
    linkage_col->add(au::Node{b_show});
    linkage_col->add(au::Node{show_holder});
    linkage_col->add(au::Node{std::make_shared<au::Text>(au::TextProps().set_content(show_probe.readout))});
    linkage_col->add(au::Node{
        demo_prop_label("Widget::set_show(false/true): also non-structural hide; on_unmount/on_mount unchanged")});
    linkage_col->add(au::Node{b_setshow});
    linkage_col->add(au::Node{setshow_widget});
    linkage_col->add(au::Node{std::make_shared<au::Text>(au::TextProps().set_content(setshow_probe.readout))});
    linkage_col->add(au::Node{demo_prop_label(
        "Structural removal via Repeater shrink: removing row destroys Lifecycle -> unmounts+1; adding row creates new "
        "child -> mounts+1 and inner resets to 0; adding sibling mounts only new row")});
    linkage_col->add(au::Row{au::Node{b_add_row}, au::Node{b_pop_row}, au::Node{b_reset_rows}});
    linkage_col->add(au::Node{rep});
    linkage_col->add(au::Node{std::make_shared<au::Text>(au::TextProps().set_content(rep_probe.readout))});
    linkage_col->add(
        au::Node{demo_prop_label("No auto rerun: unrelated external State mutation updates only its label; Lifecycle "
                                 "mount count does not change")});
    linkage_col->add(au::Node{b_external});
    linkage_col->add(au::Node{std::make_shared<au::Text>(au::TextProps().set_content(*external_label))});

    return run_sections_demo(std::move(default_body), std::move(props_body), au::Node{linkage_col},
                             "Lifecycle · Aurora Demo", 560.0F, 760.0F, "lifecycle");
}
