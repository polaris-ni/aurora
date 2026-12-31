// ScrollStorage demo (non-control, three sections):
//   1 Default      - Scroll with restore_key + ScrollStorage write/read/clear; rebuild restores offset.
//   2 Options      - attach(Preferences&) cross-process backend, sync/pending_writes, Scope, claim/release/owner_count,
//   clear/clear_all. 3 Combinations - 1) real Repeater rebuild of Scroll same restore_key -> offset restored; clear
//   memory -> top 0;
//                    2) two owners claim same key -> owner_count 2 -> release -> 1 -> 0 plus Scope RAII;
//                    3) two keys independent vs same key overriding counter-example.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/scroll_storage.h"
#include "aurora/preferences/preferences.h"
#include "aurora/widget/repeater.h"
#include "aurora/widget/scroll.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto make_list_scroll(const std::string &key, const std::shared_ptr<std::shared_ptr<au::Scroll>> &slot) -> au::Node {
    std::vector<au::Node> rows;
    for (int i = 1; i <= 40; ++i) {
        rows.emplace_back(au::Text{"row " + std::to_string(i) + " (scroll me with wheel or buttons)"});
    }
    auto sc = std::make_shared<au::Scroll>(au::Column{std::move(rows)}, au::ScrollProps().set_restore_key(key));
    *slot = sc;
    return au::Node{sc};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto &ss = au::ScrollStorage::instance();
    ss.clear_all();

    // 1 Default
    auto slot = std::make_shared<std::shared_ptr<au::Scroll>>();
    auto gen = std::make_shared<au::State<std::vector<int>>>(std::vector<int>{1});
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"offset: (not queried)"});
    auto default_body = au::Column{
        GradientTitle{"ScrollStorage"},
        au::Text{"1 Default - ScrollProps().set_restore_key('demo_scroll_main') stores offset in "
                 "ScrollStorage::instance(); rebuild remounts Scroll and restores"},
        au::Row{
            mk_btn("scroll to 160",
                   [&ss, slot, def_out]() {
                       if (*slot) {
                           (void)(*slot)->set_offset(160.0F);
                           def_out->set(au::LocalizedString{
                               "set_offset(160) -> offset_y=" + std::to_string((*slot)->offset_y()) +
                               " stored=" + std::to_string(ss.read("demo_scroll_main").value_or(-1.0F))});
                       }
                   }),
            mk_btn("rebuild Scroll (new Repeater item)",
                   [gen]() {
                       std::vector<int> items = gen->get();

                       items.push_back(static_cast<int>(items.size()) + 1);
                       gen->set(items);
                   }),
            mk_btn("read restored offset",
                   [&ss, slot, def_out]() {
                       def_out->set(au::LocalizedString{
                           "current Scroll offset_y=" + std::to_string(*slot ? (*slot)->offset_y() : -1.0F) +
                           " storage.read=" + std::to_string(ss.read("demo_scroll_main").value_or(-1.0F))});
                   }),
            mk_btn("clear('demo_scroll_main')",
                   [&ss, def_out]() {
                       ss.clear("demo_scroll_main");
                       def_out->set(au::LocalizedString{
                           "clear key -> storage.read has_value=" +
                           std::string{ss.read("demo_scroll_main").has_value() ? "true" : "false"}});
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
        au::Node{std::make_shared<au::Repeater<int>>(
            *gen, [slot](const int &, int) -> au::Node { return make_list_scroll("demo_scroll_main", slot); })},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - app/scroll_storage.h ScrollStorage (process singleton, main-thread only)"));
    props.emplace_back(
        au::Text{"write(key, offset): updates in-memory map only (hot scroll path, no serialization); "
                 "read(key)->optional<float> memory first, lazy-reads Preferences when attached"});
    props.emplace_back(
        au::Text{"attach(Preferences&) / detach() / attached(): non-owning persistent backend; sync() batches dirty "
                 "values + tombstones into Preferences group 'scroll_positions' (no file IO; caller flush()es)"});
    props.emplace_back(au::Text{
        "pending_writes(): dirty + removed entry count; repeated write to same key coalesces to 1 entry. clear(key) "
        "removes memory value and queues tombstone. clear_all() resets memory/pending/claims/scope/attach"});
    props.emplace_back(
        au::Text{"Scope(scope_string) RAII: sets current scope; internal key = scope + unit-separator + key; nested "
                 "scopes restore previous; same-value construction is allocation-free"});
    props.emplace_back(
        au::Text{"claim(key, owner_ptr) / release(key, owner_ptr) / owner_count(key): diagnostic claim registry; same "
                 "owner repeated claim is idempotent; different owners warn once, runtime semantics last-writer-wins"});
    props.emplace_back(
        au::Text{"Scroll wires restore_key automatically: on first scrollable layout reads ScrollStorage and applies "
                 "offset; scroll changes write back; set_offset() also writes back; empty key excludes restoration"});
    {
        auto probe = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"probe: press buttons"});
        auto prefs = std::make_shared<au::preferences::Preferences>();
        props.emplace_back(au::Row{
            mk_btn("write k=42, read, pending_writes",
                   [probe]() {
                       auto &s = au::ScrollStorage::instance();
                       s.write("probe_key", 42.0F);
                       probe->set(au::LocalizedString{
                           "memory write read=" + std::to_string(s.read("probe_key").value_or(-1.0F)) +
                           " pending=" + std::to_string(s.pending_writes())});
                   }),
            mk_btn("attach prefs + sync -> pending 0, prefs group holds value",
                   [probe, prefs]() {
                       auto &s = au::ScrollStorage::instance();
                       s.attach(*prefs);
                       s.sync();
                       probe->set(au::LocalizedString{
                           "after sync pending=" + std::to_string(s.pending_writes()) +
                           " prefs.scroll_positions.probe_key=" +
                           std::to_string(prefs->group("scroll_positions").get<float>("probe_key", -1.0F))});
                   }),
            mk_btn("detach + clear_all",
                   [probe, prefs]() {
                       auto &s = au::ScrollStorage::instance();
                       s.detach();
                       s.clear_all();
                       probe->set(au::LocalizedString{
                           "detached+clear_all: attached=" + std::string{s.attached() ? "true" : "false"} +
                           " size=" + std::to_string(s.size())});
                   }),
        });
        props.emplace_back(au::Text{au::TextProps().set_content(*probe)});
    }
    props.emplace_back(
        au::Text{"attach() binds Preferences only; file persistence is still explicit: call Preferences::flush() after "
                 "sync() (same philosophy as window geometry persistence)."});
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label(
        "3 Combinations 1 - destroy & rebuild real Scroll -> restored offset; clear memory & rebuild -> 0"));
    auto &s = au::ScrollStorage::instance();
    s.clear_all();
    // use scope to isolate combo keys from default scroll demo
    comb.emplace_back(
        au::Text{"The Default section above already rebuilds a real Scroll through Repeater: set offset 160, click "
                 "rebuild (new Scroll instance mounts), then read restored offset_y."});
    comb.emplace_back(
        au::Text{"The clear button removes the key, so next rebuild mounts a fresh Scroll at offset 0. Scroll's "
                 "maybe_restore_scroll runs on first scrollable layout after mount."});

    comb.push_back(demo_prop_label("3 Combinations 2 - multiple owners claim same key + Scope RAII"));
    auto own_a = std::make_shared<int>(1);
    auto own_b = std::make_shared<int>(2);
    auto own_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"owners: 0"});
    auto own_refresh = [own_out]() {
        own_out->set(au::LocalizedString{"owners of shared_key=" +
                                         std::to_string(au::ScrollStorage::instance().owner_count("shared_key"))});
    };
    comb.emplace_back(au::Row{
        mk_btn("claim by owner A",
               [own_a, own_refresh]() {
                   au::ScrollStorage::instance().claim("shared_key", own_a.get());
                   own_refresh();
               }),
        mk_btn("claim by owner B",
               [own_b, own_refresh]() {
                   au::ScrollStorage::instance().claim("shared_key", own_b.get());
                   own_refresh();
               }),
        mk_btn("release A",
               [own_a, own_refresh]() {
                   au::ScrollStorage::instance().release("shared_key", own_a.get());
                   own_refresh();
               }),
        mk_btn("release B",
               [own_b, own_refresh]() {
                   au::ScrollStorage::instance().release("shared_key", own_b.get());
                   own_refresh();
               }),
        mk_btn("Scope('window_2') read scope name",
               [own_out]() {
                   au::ScrollStorage::Scope sc{"window_2"};
                   own_out->set(au::LocalizedString{"inside Scope: current_scope=" +
                                                    au::ScrollStorage::instance().current_scope()});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*own_out)});
    comb.emplace_back(
        au::Text{"Scope destructor restores previous scope automatically (RAII); nested scopes supported; owner_count "
                 "returns to 0 after both releases."});

    comb.push_back(demo_prop_label(
        "3 Combinations 3 - independent restore keys vs same key counter-example (Scope isolates sandbox)"));
    auto key_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"two lists: write offsets then read"});
    comb.emplace_back(au::Row{
        mk_btn("independent keys: listA=120 listB=320",
               [key_out]() {
                   au::ScrollStorage::Scope sc{"demo_combos"};
                   auto &st = au::ScrollStorage::instance();
                   st.write("listA", 120.0F);
                   st.write("listB", 320.0F);
                   key_out->set(
                       au::LocalizedString{"independent -> listA=" + std::to_string(st.read("listA").value_or(-1.0F)) +
                                           " listB=" + std::to_string(st.read("listB").value_or(-1.0F))});
               }),
        mk_btn("counter-example: both write same key",
               [key_out]() {
                   au::ScrollStorage::Scope sc{"demo_combos"};
                   auto &st = au::ScrollStorage::instance();
                   st.write("shared", 120.0F);
                   st.write("shared", 320.0F);
                   key_out->set(au::LocalizedString{
                       "same key -> last writer wins: shared=" + std::to_string(st.read("shared").value_or(-1.0F)) +
                       " (both lists would share one offset)"});
               }),
        mk_btn("clear_all scoped sandbox keys",
               [key_out]() {
                   au::ScrollStorage::Scope sc{"demo_combos"};
                   auto &st = au::ScrollStorage::instance();
                   st.clear_all();
                   key_out->set(au::LocalizedString{"sandbox cleared via clear_all()"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*key_out)});
    comb.emplace_back(
        au::Text{"Each panel must use a distinct restore_key; ScrollStorage is a flat key map per scope (no structural "
                 "diff of lists)."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "ScrollStorage · Aurora Demo", 960.0F, 1080.0F, "scroll_storage");
}
