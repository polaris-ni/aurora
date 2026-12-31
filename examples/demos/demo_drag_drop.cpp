// Drag and drop demo (non-control, three sections):
//   1 Default      - pointer-drag stage with 4 drag sources (text/plain, application/json, custom MIME, broken payload)
//                    and 3 drop targets using DropTargetCallbacks + DragSession; matching target highlights, drop logs
//                    position.
//   2 Options      - DragData factories/fields, DragSession begin/end probes, DropTargetCallbacks contract,
//   SystemDropEvent
//                    fields + DragPayload text reading, DragOffer fields and provide() bytes.
//   3 Combinations - MIME admission matrix + JSON payload validation with malformed fallback; SystemDropEvent delivery
//   to
//                    a Widget override (Enter/Over/Leave/Drop) and drag-out offer introspection.
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/app/mime_types.h"
#include "aurora/core/json.h"
#include "aurora/event/drag_drop.h"
#include "aurora/event/event.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

struct SourceItem {
    std::string label;
    au::DragData data;
};

class DragStage : public au::Widget {
  public:
    DragStage() {
        sources_.push_back({.label = "text: Hello Aurora", .data = au::DragData::text("Hello Aurora")});
        au::Json card = au::Json::object();
        card.set("id", au::Json(7));
        card.set("title", "Card A");
        au::DragData json;
        json.mime_type = "application/json";
        json.payload = card;
        sources_.push_back({.label = "json: Card A", .data = json});
        au::Json custom_card = au::Json::object();
        custom_card.set("id", au::Json(3));
        custom_card.set("title", "Custom B");
        au::DragData custom;
        custom.mime_type = "application/x-aurora-card";
        custom.payload = custom_card;
        sources_.push_back({.label = "custom: Custom B", .data = custom});
        au::Json broken = au::Json::object();
        broken.set("id", au::Json(99));
        au::DragData bad;
        bad.mime_type = "application/json";
        bad.payload = broken;
        sources_.push_back({.label = "broken json: no title", .data = bad});

        targetA_.mime = "text/plain";
        targetA_.title = "Target A accepts text/plain";
        targetB_.mime = "application/json";
        targetB_.title = "Target B accepts application/json";
        targetC_.mime = "application/x-aurora-card";
        targetC_.title = "Target C accepts custom MIME";
        set_focusable(false);
    }

    [[nodiscard]] auto type_name() const -> const char * override { return "DragStage"; }

    std::shared_ptr<std::vector<std::string>> log = std::make_shared<std::vector<std::string>>();
    std::shared_ptr<au::State<au::LocalizedString>> status;

    // Structured validation used by target B (bad payload should not crash).
    static auto describe_drop(const au::DragData &data, au::Point local) -> std::string {
        const std::string pos = " at local(" + std::to_string(static_cast<int>(local.x)) + "," +
                                std::to_string(static_cast<int>(local.y)) + ")";
        if (data.mime_type == "text/plain") {
            const auto text = data.payload.as_string();
            return "Target A accepted text/plain: '" + std::string{text.value_or("<non-string payload>")} + "'" + pos;
        }
        if (data.mime_type == "application/json") {
            if (!data.payload.is_object()) {
                return "Target B rejected: JSON payload is not an object (malformed payload tolerated, no crash)" + pos;
            }
            const auto title = data.payload.get<std::string>("title");
            const auto id = data.payload.get<std::int64_t>("id");
            if (!title.ok() || !id.ok()) {
                return "Target B rejected: missing required field 'title' or 'id' (format mismatch notice shown)" + pos;
            }
            return "Target B accepted JSON: id=" + std::to_string(id.value()) + " title='" + title.value() +
                   "' rendered as card" + pos;
        }
        if (data.mime_type == "application/x-aurora-card") {
            const auto title = data.payload.get<std::string>("title");
            return "Target C accepted custom MIME application/x-aurora-card: '" + title.value_or("?") + "'" + pos;
        }
        return "no target accepts mime '" + data.mime_type + "'" + pos;
    }

    auto simulate_drop(std::size_t source_index, std::size_t target_index) -> void {
        if (source_index >= sources_.size() || target_index >= 3) {
            return;
        }
        Target &t = *targets_mut().at(target_index);
        const bool accepted = t.enter ? t.enter(sources_[source_index].data) : false;
        if (!accepted) {
            push_log("simulated drop rejected by " + t.title + " (mime " + sources_[source_index].data.mime_type + ")");
            notify();
            return;
        }
        if (t.drop) {
            t.drop(sources_[source_index].data, au::Point{.x = 12.0F, .y = 20.0F});
        }
        notify();
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 860.0F, .height = 360.0F});
    }

    auto source_rect(std::size_t i) const -> au::Rect {
        return au::Rect{.origin = au::Point{.x = 8.0F, .y = 38.0F + (static_cast<float>(i) * 62.0F)},
                        .size = au::Size{.width = 210.0F, .height = 48.0F}};
    }
    auto target_rect(std::size_t i) const -> au::Rect {
        return au::Rect{.origin = au::Point{.x = 248.0F + (static_cast<float>(i) * 200.0F), .y = 38.0F},
                        .size = au::Size{.width = 190.0F, .height = 150.0F}};
    }

    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 10.0F, pal::AURORA_BG);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 10.0F},
                             .size = au::Size{.width = 500.0F, .height = 20.0F}},
                    "Drag source (press, move over a target, release)", au::Font{.size_pt = 12.0F}, pal::AURORA_MUTED);
        for (std::size_t i = 0; i < sources_.size(); ++i) {
            au::Rect r = source_rect(i);
            r.origin.x += b.origin.x;
            r.origin.y += b.origin.y;
            p.fill_rounded_rect(r, 6.0F, pal::AURORA_PRIMARY_SOFT);
            p.draw_rounded_border(r, 6.0F, 1.0F, pal::AURORA_PRIMARY);
            p.draw_text(au::Rect{.origin = au::Point{.x = r.origin.x + 8.0F, .y = r.origin.y + 14.0F},
                                 .size = au::Size{.width = r.size.width - 16.0F, .height = 20.0F}},
                        sources_[i].label, au::Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
        }
        const std::array<const Target *, 3> ts = {&targetA_, &targetB_, &targetC_};
        for (std::size_t i = 0; i < 3; ++i) {
            au::Rect r = target_rect(i);
            r.origin.x += b.origin.x;
            r.origin.y += b.origin.y;
            au::Color fill = pal::AURORA_SURFACE;
            au::Color border = pal::AURORA_BORDER;
            if (session_.is_active() && std::cmp_equal(hover_, i)) {
                if (hover_accept_) {
                    fill = pal::AURORA_PRIMARY_SOFT;
                    border = (i == 1) ? pal::AURORA_ACCENT : pal::AURORA_OK;
                } else {
                    border = pal::AURORA_DANGER;
                }
            }
            p.fill_rounded_rect(r, 8.0F, fill);
            p.draw_rounded_border(r, 8.0F, 2.0F, border);
            p.draw_text(au::Rect{.origin = au::Point{.x = r.origin.x + 8.0F, .y = r.origin.y + 10.0F},
                                 .size = au::Size{.width = r.size.width - 16.0F, .height = 34.0F}},
                        ts.at(i)->title, au::Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
            const char *state = "idle";
            if (session_.is_active() && std::cmp_equal(hover_, i)) {
                state = hover_accept_ ? "ACCEPT (highlight)" : "REJECT (blocked)";
            }
            p.draw_text(au::Rect{.origin = au::Point{.x = r.origin.x + 8.0F, .y = r.origin.y + 62.0F},
                                 .size = au::Size{.width = r.size.width - 16.0F, .height = 20.0F}},
                        state, au::Font{.size_pt = 10.0F}, pal::AURORA_MUTED);
        }
        std::string tail = "recent log:";
        const std::size_t start = log->size() > 4 ? log->size() - 4 : 0;
        for (std::size_t i = start; i < log->size(); ++i) {
            tail += "\n  " + (*log)[i];
        }
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 204.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 120.0F}},
                    tail, au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
    }

    auto on_pointer_event(au::MouseEvent &me_ref) -> void override {
        au::MouseEvent *me = &me_ref;
        const au::Point pos = me->local_position;
        if (me->action == au::MouseAction::Press) {
            for (std::size_t i = 0; i < sources_.size(); ++i) {
                if (contains(source_rect(i), pos)) {
                    session_.begin(sources_[i].data, pos);
                    push_log("session.begin: mime=" + session_.data().mime_type +
                             " active=" + (session_.is_active() ? "1" : "0"));
                    notify();
                    me->is_handled = true;
                    return;
                }
            }
        }
        if (!session_.is_active()) {
            return;
        }
        if (me->action == au::MouseAction::Move || me->action == au::MouseAction::Press) {
            const int idx = target_at(pos);
            if (idx != hover_) {
                if (hover_ >= 0) {
                    target_mut(hover_).leave();
                }
                hover_ = idx;
                hover_accept_ = false;
                if (hover_ >= 0) {
                    auto &t = target_mut(hover_);
                    hover_accept_ = t.enter ? t.enter(session_.data()) : false;
                    push_log("drag_enter " + t.title + " -> " + (hover_accept_ ? "true" : "false"));
                } else {
                    push_log("drag_leave (outside targets)");
                }
            }
            notify();
            me->is_handled = true;
        } else if (me->action == au::MouseAction::Release) {
            if (hover_ >= 0 && hover_accept_) {
                auto &t = target_mut(hover_);
                const au::Point local{.x = pos.x - target_rect(static_cast<std::size_t>(hover_)).origin.x,
                                      .y = pos.y - target_rect(static_cast<std::size_t>(hover_)).origin.y};
                if (t.drop) {
                    t.drop(session_.data(), local);
                }
            } else {
                push_log("released outside accepting target -> drag_leave, no drop");
                if (hover_ >= 0) {
                    target_mut(hover_).leave();
                }
            }
            session_.end();
            hover_ = -1;
            hover_accept_ = false;
            notify();
            me->is_handled = true;
        }
    }

  private:
    struct Target {
        std::string title;
        std::string mime;
        std::function<bool(const au::DragData &)> enter;
        std::function<void()> leave;
        std::function<void(const au::DragData &, au::Point)> drop;
    };

    auto targets_mut() -> std::array<Target *, 3> { return {&targetA_, &targetB_, &targetC_}; }
    auto target_mut(int idx) -> Target & { return *targets_mut().at(static_cast<std::size_t>(idx)); }
    auto target_at(au::Point pos) const -> int {
        for (int i = 0; i < 3; ++i) {
            if (contains(target_rect(static_cast<std::size_t>(i)), pos)) {
                return i;
            }
        }
        return -1;
    }
    static auto contains(const au::Rect &r, au::Point p) -> bool {
        return p.x >= r.origin.x && p.y >= r.origin.y && p.x <= r.origin.x + r.size.width &&
               p.y <= r.origin.y + r.size.height;
    }
    auto push_log(const std::string &s) const -> void {
        log->push_back(s);
        if (log->size() > 12) {
            log->erase(log->begin());
        }
    }
    auto notify() -> void {
        if (status) {
            status->set(au::LocalizedString{log->empty() ? "idle" : log->back()});
        }
        mark_needs_paint();
    }

    std::vector<SourceItem> sources_;
    Target targetA_;
    Target targetB_;
    Target targetC_;
    au::DragSession session_;
    int hover_ = -1;
    bool hover_accept_ = false;

  public:
    void wire_targets() {
        auto bind = [this](Target &t) -> void {
            const std::string mime = t.mime;
            // NOLINTNEXTLINE(bugprone-exception-escape)
            t.enter = [mime](const au::DragData &d) -> bool { return d.mime_type == mime; };
            // NOLINTNEXTLINE(bugprone-exception-escape)
            t.leave = [this, mime]() -> void { push_log("drag_leave " + mime + " -> border restored"); };
            // NOLINTNEXTLINE(bugprone-exception-escape)
            t.drop = [this, mime](const au::DragData &d, au::Point local) -> void {
                const std::string msg = describe_drop(d, local);
                push_log(msg);
            };
        };
        bind(targetA_);
        bind(targetB_);
        bind(targetC_);
    }
};

class SystemDropPanel : public au::Widget {
  public:
    std::shared_ptr<au::State<au::LocalizedString>> out;
    [[nodiscard]] auto type_name() const -> const char * override { return "SystemDropPanel"; }
    [[nodiscard]] auto query_system_drag_accept(const std::vector<std::string> &formats) -> au::DragAction override {
        for (const auto &f : formats) {
            if (f == "text/plain") {
                return au::DragAction::Copy;
            }
        }
        return au::DragAction::None;
    }
    [[nodiscard]] auto on_provide_drag() -> std::optional<au::DragOffer> override {
        au::DragOffer offer;
        offer.formats = {"text/plain", "text/uri-list"};
        offer.provide = [](const std::string &mime) -> au::Result<std::vector<std::uint8_t>> {
            std::string s = (mime == "text/plain") ? "drag-out-hello" : "file:///tmp/aurora-demo.txt\r\n";
            return std::vector<std::uint8_t>(s.begin(), s.end());
        };
        offer.default_action = au::DragAction::Copy;
        return offer;
    }
    auto feed(au::SystemDropEvent &e) -> void { on_system_drop(e); }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 360.0F, .height = 44.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        p.fill_rounded_rect(b, 6.0F, pal::AURORA_PRIMARY_SOFT);
        p.draw_rounded_border(b, 6.0F, 1.0F, pal::AURORA_PRIMARY);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 8.0F, .y = b.origin.y + 12.0F},
                             .size = au::Size{.width = b.size.width - 16.0F, .height = 20.0F}},
                    "SystemDropPanel: query accept=Copy for text/plain; on_provide_drag offer ready",
                    au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
    }
    auto on_system_drop(au::SystemDropEvent &e) -> void override {
        std::string text = "<no payload>";
        if (e.payload != nullptr) {
            const auto t = e.text();
            if (t.ok()) {
                text = "'" + t.value() + "'";
            }
        }
        if (out) {
            out->set(au::LocalizedString{"on_system_drop phase=" + std::string{au::to_string(e.phase)} +
                                         " formats=" + std::to_string(e.formats.size()) +
                                         " proposed=" + std::string{au::to_string(e.proposed)} +
                                         " allowed=" + std::string{au::to_string(e.allowed)} +
                                         " files_ok=" + std::to_string(e.files().ok() ? 1 : 0) + " text=" + text});
        }
        e.is_handled = true;
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto stage = std::make_shared<DragStage>();
    stage->status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"drag log: press a source chip on the stage, hover a target, release"});
    stage->wire_targets();
    auto def_body = au::Column{
        GradientTitle{"Drag and drop"},
        au::Text{"1 Default - DragSession + DropTargetCallbacks: drag one of 4 source chips onto A/B/C; matching "
                 "targets accept and highlight."},
        au::Node{stage},
        au::Text{au::TextProps().set_content(*stage->status)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "2 Options - DragData fields & factories | DragSession | DropTargetCallbacks | SystemDropEvent | DragOffer"));
    const au::DragData dt = au::DragData::text("hello");
    const au::DragData dw = au::DragData::widget_tree(au::Json::object());
    const auto dumped = au::json::dump(dt.payload);
    props.emplace_back(au::Text{std::string{"DragData::text -> mime_type=\""} + dt.mime_type +
                                "\" payload=" + (dumped.ok() ? dumped.value() : std::string{"<dump err>"}) +
                                " empty=" + (dt.empty() ? "true" : "false")});
    props.emplace_back(au::Text{std::string{"DragData::widget_tree -> mime_type=\""} + dw.mime_type +
                                "\" (aurora/widget serialized JSON); empty DragData().empty()=true"});
    au::DragSession session;
    session.begin(au::DragData::text("probe"), au::Point{.x = 12.0F, .y = 34.0F});
    const bool active_mid = session.is_active();
    const std::string mid_mime = session.data().mime_type;
    const au::Point org = session.origin();
    session.end();
    props.emplace_back(au::Text{
        std::string{"DragSession probe: begin(12,34) active="} + std::string{active_mid ? "true" : "false"} +
        " data.mime=" + mid_mime + " origin=(" + std::to_string(static_cast<int>(org.x)) + "," +
        std::to_string(static_cast<int>(org.y)) + ") -> end() active=" + (session.is_active() ? "true" : "false") +
        " data.empty=" + (session.data().empty() ? "true" : "false")});
    au::DropTargetCallbacks cb;
    cb.on_drag_enter = [](const au::DragData &d) -> bool { return d.mime_type == "text/plain"; };
    cb.on_drag_leave = []() -> void {};
    cb.on_drop = [](const au::DragData &, au::Point) -> void {};
    props.emplace_back(
        au::Text{std::string{"DropTargetCallbacks: on_drag_enter(bool(const DragData&)) -> accept yes/no; "
                             "on_drag_leave(); on_drop(const DragData&, Point local_pos); enter(text)="} +
                 (cb.on_drag_enter(dt) ? "true" : "false") +
                 " enter(widget_tree)=" + (cb.on_drag_enter(dw) ? "true" : "false")});
    const std::string bytes_src = "hello system drag";
    const auto payload =
        au::DragPayload::from_bytes({{"text/plain", std::vector<std::uint8_t>(bytes_src.begin(), bytes_src.end())}});
    au::SystemDropEvent sev;
    sev.phase = au::SystemDropPhase::Drop;
    sev.position = au::Point{.x = 100.0F, .y = 80.0F};
    sev.formats = {"text/plain"};
    sev.proposed = au::DragAction::Copy;
    sev.allowed = au::DragAction::Copy;
    sev.modifiers = au::ModifierKey::Control;
    sev.payload = payload;
    const auto sev_text = sev.text();
    const auto sev_bytes = payload->bytes("text/plain");
    props.emplace_back(au::Text{"SystemDropEvent: SystemDropPhase::" + std::string{au::to_string(sev.phase)} +
                                " position=(" + std::to_string(static_cast<int>(sev.position.x)) + "," +
                                std::to_string(static_cast<int>(sev.position.y)) + ") formats=[" + sev.formats[0] +
                                "] proposed=" + std::string{au::to_string(sev.proposed)} +
                                " allowed=" + std::string{au::to_string(sev.allowed)} +
                                " payload->text()=" + (sev_text.ok() ? "'" + sev_text.value() + "'" : "err") +
                                " bytes.size=" + std::to_string(sev_bytes.ok() ? sev_bytes.value().size() : 0U)});
    props.emplace_back(
        au::Text{"DragPayload::from_lazy(formats, fetch) declares formats and fetches bytes only on read; has(mime) "
                 "tests availability"});
    au::DragOffer offer;
    offer.formats = {"text/plain", "text/uri-list"};
    offer.provide = [](const std::string &mime) -> au::Result<std::vector<std::uint8_t>> {
        std::string s = "offer:" + mime;
        return std::vector<std::uint8_t>(s.begin(), s.end());
    };
    offer.default_action = au::DragAction::Copy;
    const auto provided = offer.provide("text/plain");
    props.emplace_back(
        au::Text{"DragOffer: formats=[text/plain,text/uri-list] provide(text/plain) -> '" +
                 (provided.ok() ? std::string(provided.value().begin(), provided.value().end()) : std::string{"err"}) +
                 "' default_action=Copy; optional files (DragOfferFile{name,size,contents}) and icon/icon_hotspot, "
                 "on_end move confirm"});
    props.emplace_back(
        au::Text{"SystemDropPhase: Enter -> Over -> Drop | Leave; DragAction: None Copy Move Link; "
                 "ModifierKey::Control underlines copy vs move cursor"});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    auto sys_panel = std::make_shared<SystemDropPanel>();
    auto sys_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"system drop log: none"});
    sys_panel->out = sys_out;
    auto sim_enter = mk_btn("deliver Enter (text/plain, proposed=Copy, allowed=None)", [sys_panel]() -> void {
        auto p = au::DragPayload::from_bytes({});
        au::SystemDropEvent e;
        e.phase = au::SystemDropPhase::Enter;
        e.formats = {"text/plain"};
        e.proposed = au::DragAction::Copy;
        e.allowed = sys_panel->query_system_drag_accept(e.formats);
        e.payload = p;
        sys_panel->feed(e);
    });
    auto sim_drop = mk_btn("deliver Drop (text/plain payload 'dropped text')", [sys_panel]() -> void {
        const std::string s = "dropped text";
        auto p = au::DragPayload::from_bytes({{"text/plain", std::vector<std::uint8_t>(s.begin(), s.end())}});
        au::SystemDropEvent e;
        e.phase = au::SystemDropPhase::Drop;
        e.formats = {"text/plain"};
        e.proposed = au::DragAction::Copy;
        e.allowed = sys_panel->query_system_drag_accept(e.formats);
        e.payload = p;
        sys_panel->feed(e);
    });
    auto sim_leave = mk_btn("deliver Leave (no payload)", [sys_panel]() -> void {
        au::SystemDropEvent e;
        e.phase = au::SystemDropPhase::Leave;
        e.formats = {"text/plain"};
        sys_panel->feed(e);
    });
    auto offer_probe = mk_btn("probe on_provide_drag offer + provide() bytes", [sys_panel]() -> void {
        auto o = sys_panel->on_provide_drag();
        std::string msg = "on_provide_drag -> nullopt";
        if (o.has_value()) {
            auto bytes = o->provide("text/uri-list");
            msg = "on_provide_drag -> formats=" + std::to_string(o->formats.size()) + " provide(uri)= '" +
                  (bytes.ok() ? std::string(bytes.value().begin(), bytes.value().end()) : std::string{"err"}) + "'";
        }
        // Reuse system panel log through a direct widget method.
        if (sys_panel->out) {
            sys_panel->out->set(au::LocalizedString{msg});
        }
    });

    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations 1 - MIME matrix + JSON payload validation fallback"));
    comb.emplace_back(au::Text{
        "MIME admission matrix: Target A text/plain | Target B application/json | Target C application/x-aurora-card | "
        "text/uri-list, image/png, aurora/widget fall through to reject highlight"});
    comb.push_back(mk_btn("simulate text source -> Target A (accept)", [stage]() { stage->simulate_drop(0, 0); }));
    comb.push_back(
        mk_btn("simulate text source -> Target B (mismatch reject)", [stage]() { stage->simulate_drop(0, 1); }));
    comb.push_back(mk_btn("simulate JSON card source -> Target B (accepted, field parsed)",
                          [stage]() { stage->simulate_drop(1, 1); }));
    comb.push_back(mk_btn("simulate custom source -> Target C (accepted)", [stage]() { stage->simulate_drop(2, 2); }));
    comb.push_back(
        mk_btn("simulate custom source -> Target A (mismatch reject)", [stage]() { stage->simulate_drop(2, 0); }));
    comb.push_back(mk_btn("simulate BROKEN JSON payload -> Target B (malformed fallback, no crash)",
                          [stage]() { stage->simulate_drop(3, 1); }));
    comb.push_back(
        demo_prop_label("3 Combinations 2 - SystemDropEvent delivery (Enter/Drop/Leave) and drag-out offer"));
    comb.emplace_back(sys_panel);
    comb.emplace_back(au::Row{sim_enter, sim_drop, sim_leave});
    comb.emplace_back(au::Row{offer_probe});
    comb.emplace_back(au::Text{au::TextProps().set_content(*sys_out)});
    comb.emplace_back(
        au::Text{"Note: on_provide_drag/begin_system_drag runs a real OS drag session only on a live native window; "
                 "this panel simulates the drop side."});

    return run_sections_demo(std::move(def_body), std::move(props_body), demo_group(std::move(comb), 4.0F),
                             "Drag and drop · Aurora Demo", 980.0F, 1040.0F, "drag_drop");
}
