// Clipboard demo (non-control, three sections):
//   1 Default      - text input "Copy" -> Clipboard::set_text, "Paste" -> get_text displayed with Result status.
//   2 Options      - every clipboard channel sampled one by one: text, image (platform gated), custom MIME payload,
//                    file list, HTML, lazy ClipboardOffer, on_event subscription, available_formats(), clear().
//   3 Combinations - 1) text round-trip and empty-string no-op contract (Ok but old content preserved);
//                    2) multi-format result table + live available_formats() capability probe;
//                    3) lazy offer provide() call count + ContentChanged/OwnershipLost event log.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/clipboard.h"
#include "aurora/app/mime_types.h"
#include "aurora/core/image.h"
#include "aurora/core/result.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto err_text(const au::Error &e) -> std::string { return std::string{e.code()} + ":" + e.message; }

auto bool_res(const au::Result<bool> &r) -> std::string {
    return r.ok() ? (std::string{"Ok("} + (r.value() ? "true" : "false") + ")") : "Err(" + err_text(r.error()) + ")";
}
auto void_res(const au::Result<void> &r) -> std::string { return r.ok() ? "Ok" : "Err(" + err_text(r.error()) + ")"; }

auto test_image() -> au::Image {
    au::Image img;
    img.width = 4;
    img.height = 4;
    img.pixels.resize(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4U);
    for (std::size_t i = 0; i < 16U; ++i) {
        const std::size_t base = i * 4U;
        img.pixels[base] = static_cast<std::uint8_t>(i * 16U);
        img.pixels[base + 1U] = 128;
        img.pixels[base + 2U] = 200;
        img.pixels[base + 3U] = 255;
    }
    return img;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto input = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Hello from Aurora clipboard"));
    input->set_modifier(au::Modifier{}.width(360.0F));
    auto readout = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"clipboard readout: click Copy then Paste"});
    auto copy_btn = mk_btn("Copy -> Clipboard::set_text", [input, readout]() -> void {
        const auto r = au::Clipboard::set_text(input->value());
        readout->set(au::LocalizedString{"set_text result: " + bool_res(r)});
    });
    auto paste_btn = mk_btn("Paste <- Clipboard::get_text", [readout]() -> void {
        const auto r = au::Clipboard::get_text();
        if (r.ok()) {
            readout->set(au::LocalizedString{"get_text Ok: '" + r.value() + "'"});
        } else {
            readout->set(au::LocalizedString{"get_text Err: " + err_text(r.error())});
        }
    });
    au::Node default_body = au::Column{
        GradientTitle{"Clipboard"},
        au::Text{
            "1 Default - top TextInput is copied to the system clipboard, Paste reads it back and shows the Result."},
        au::Node{input},
        au::Row{copy_btn, paste_btn},
        au::Text{au::TextProps().set_content(*readout)},
    };

    // 2 Options
    auto props_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"2 Options log: run a channel below"});
    const auto log = [props_out](const std::string &line) { props_out->set(au::LocalizedString{line}); };
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "2 Options - one button per Clipboard channel; each line prints the real Result returned on this platform"));

    auto opt_text = mk_btn("set_text / get_text", [log]() {
        const auto w = au::Clipboard::set_text("clipboard-option-text");
        const auto r = au::Clipboard::get_text();
        log("text channel: set_text=" + bool_res(w) +
            " get_text=" + (r.ok() ? "Ok('" + r.value() + "')" : "Err(" + err_text(r.error()) + ")"));
    });
    auto opt_image = mk_btn("set_image / get_image", [log]() {
        const auto img = test_image();
        const auto w = au::Clipboard::set_image(img);
        const auto r = au::Clipboard::get_image();
        std::string readback =
            r.ok() ? ("Ok(" + std::to_string(r.value().width) + "x" + std::to_string(r.value().height) + " px)")
                   : ("Err(" + err_text(r.error()) + ")");
#ifdef AURORA_PLATFORM_WINDOWS
        const std::string note = "image channel (Windows CF_DIB supported): ";
#else
        const std::string note = "image channel (non-Windows: image channel unsupported, use set_payload image/png): ";
#endif
        log(note + "set_image=" + bool_res(w) + " get_image=" + readback);
    });
    auto opt_payload = mk_btn("set_payload / get_payload (custom MIME)", [log]() {
        const std::string mime = "application/x-aurora-note";
        const std::string text = "custom-bytes-123";
        const std::vector<std::uint8_t> bytes(text.begin(), text.end());
        const auto w = au::Clipboard::set_payload(mime, bytes);
        const auto r = au::Clipboard::get_payload(mime);
        std::string readback = r.ok() ? ("Ok(" + std::to_string(r.value().size()) + " bytes='" +
                                         std::string(r.value().begin(), r.value().end()) + "')")
                                      : "Err(" + err_text(r.error()) + ")";
        log("payload channel " + mime + ": set_payload=" + bool_res(w) + " get_payload=" + readback);
    });
    auto opt_files = mk_btn("set_files / get_files", [log]() {
        const std::vector<std::string> paths = {"aurora-demo-clipboard.txt", "aurora-demo-readme.md"};
        const auto w = au::Clipboard::set_files(paths);
        const auto r = au::Clipboard::get_files();
        std::string readback =
            r.ok() ? ("Ok(" + std::to_string(r.value().size()) + " paths)") : ("Err(" + err_text(r.error()) + ")");
        log("files channel: set_files=" + bool_res(w) + " get_files=" + readback);
    });
    auto opt_html = mk_btn("set_html / get_html", [log]() {
        const auto w = au::Clipboard::set_html("<b>Aurora</b> rich <i>text</i>");
        const auto r = au::Clipboard::get_html();
        log("html channel: set_html=" + bool_res(w) + " get_html=" +
            (r.ok() ? "Ok(len=" + std::to_string(r.value().size()) + ")" : "Err(" + err_text(r.error()) + ")"));
    });
    auto opt_formats = mk_btn("available_formats()", [log]() {
        const auto r = au::Clipboard::available_formats();
        std::string s = "available_formats=";
        if (r.ok()) {
            s += "Ok([";
            for (std::size_t i = 0; i < r.value().size(); ++i) {
                s += (i == 0 ? "" : ", ") + r.value()[i];
            }
            s += "])";
        } else {
            s += "Err(" + err_text(r.error()) + ")";
        }
        log(s);
    });
    auto opt_clear = mk_btn("clear()", [log]() { log("clear result: " + void_res(au::Clipboard::clear())); });

    auto provide_count = std::make_shared<int>(0);
    auto offer_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"offer log: none"});
    auto event_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"event log: not subscribed"});
    auto events_received = std::make_shared<int>(0);
    auto sub = std::make_shared<std::shared_ptr<au::Subscription>>();
    auto opt_offer = mk_btn("set_offer (lazy ClipboardOffer)", [provide_count, offer_status, log]() {
        au::ClipboardOffer offer;
        offer.formats = {std::string{au::AURORA_MIME_TEXT_PLAIN}, "application/x-aurora-lazy"};
        offer.provide = [provide_count](const std::string &mime) -> au::Result<std::vector<std::uint8_t>> {
            *provide_count += 1;
            std::string s = "lazy:" + mime;
            return std::vector<std::uint8_t>(s.begin(), s.end());
        };
        const auto r = au::Clipboard::set_offer(offer);
        offer_status->set(au::LocalizedString{"set_offer=" + void_res(r) + "; provide calls=" +
                                              std::to_string(*provide_count) + " (not invoked until requested)"});
        log("set_offer formats=2 provide calls before request=" + std::to_string(*provide_count));
    });
    auto opt_events = mk_btn("on_event(ContentChanged|OwnershipLost)", [event_status, events_received, sub, log]() {
        if (*sub != nullptr && (*sub)->active()) {
            event_status->set(au::LocalizedString{"on_event already subscribed; events received=" +
                                                  std::to_string(*events_received)});
            return;
        }
        auto r = au::Clipboard::on_event(
            au::ClipboardEventKind::ContentChanged | au::ClipboardEventKind::OwnershipLost,
            [event_status, events_received](au::ClipboardEventKind k) -> void {
                *events_received += 1;
                event_status->set(au::LocalizedString{"clipboard event: " + std::string{au::to_string(k)} +
                                                      " count=" + std::to_string(*events_received)});
            });
        if (r.ok()) {
            *sub = std::make_shared<au::Subscription>(std::move(r.value()));
            event_status->set(au::LocalizedString{
                "on_event Ok: subscribed ContentChanged|OwnershipLost (change clipboard externally to observe)"});
            log("on_event=Ok subscription active");
        } else {
            event_status->set(au::LocalizedString{"on_event=Err(" + err_text(r.error()) +
                                                  ") - platform has no listener, degraded honestly"});
            log("on_event=Err(" + err_text(r.error()) + ")");
        }
    });

    props.emplace_back(
        au::Text{"Text channel: set_text(const std::string&) -> Result<bool> / get_text() -> Result<std::string>"});
    props.emplace_back(au::Row{opt_text, opt_image});
    props.emplace_back(
        au::Text{"Image channel: set_image(const Image&) / get_image() -> Result<Image>; Windows only, other platforms "
                 "return unsupported"});
    props.emplace_back(au::Row{opt_payload, opt_files});
    props.emplace_back(
        au::Text{"Custom payload: set_payload(mime, bytes) / get_payload(mime); file list: set_files(paths) / "
                 "get_files(); html: set_html/get_html"});
    props.emplace_back(au::Row{opt_html, opt_formats, opt_clear});
    props.emplace_back(
        au::Text{"Lazy offer: ClipboardOffer{formats, provide}; event flags: ContentChanged / OwnershipLost via "
                 "on_event(kinds, cb); clear() empties all formats"});
    props.emplace_back(au::Row{opt_offer, opt_events});
    props.emplace_back(au::Text{au::TextProps().set_content(*offer_status)});
    props.emplace_back(au::Text{au::TextProps().set_content(*event_status)});
    props.emplace_back(
        au::Text{"Platform notes: Linux text requires xclip or xsel; rich formats need an owner window; empty writes "
                 "are no-op while clear() actively empties"});
    props.emplace_back(au::Text{au::TextProps().set_content(*props_out)});

    // 3 Combinations
    std::vector<au::Node> comb;
    auto combo_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"3 Combinations log: run a step"});
    auto setc = [combo_status](const std::string &s) { combo_status->set(au::LocalizedString{s}); };

    comb.push_back(demo_prop_label(
        "3 Combinations 1 - text round-trip + empty string no-op (set_text(\"\") returns Ok but keeps old content)"));
    comb.push_back(mk_btn("1) set_text('old') then read back", [setc]() {
        const auto w = au::Clipboard::set_text("old");
        const auto r = au::Clipboard::get_text();
        setc("step1 set_text('old')=" + bool_res(w) +
             " get_text=" + (r.ok() ? "Ok('" + r.value() + "')" : "Err(" + err_text(r.error()) + ")"));
    }));
    comb.push_back(mk_btn("2) set_text('') empty no-op then read back", [setc]() {
        const auto w = au::Clipboard::set_text("");
        const auto r = au::Clipboard::get_text();
        setc("step2 set_text('')=" + bool_res(w) + " get_text=" +
             (r.ok() ? "Ok('" + r.value() + "')" : "Err(" + err_text(r.error()) + ")") + " (old content must survive)");
    }));
    comb.push_back(mk_btn("3) clear() then read back", [setc]() {
        const auto c = au::Clipboard::clear();
        const auto r = au::Clipboard::get_text();
        setc("step3 clear=" + void_res(c) +
             " get_text=" + (r.ok() ? "Ok('" + r.value() + "')" : "Err(" + err_text(r.error()) + ")"));
    }));

    comb.push_back(
        demo_prop_label("3 Combinations 2 - multi-format write table + live available_formats() capability probe"));
    comb.push_back(mk_btn("multi-format: write text+html+payload then probe formats", [setc]() {
        std::string msg = "multi-format table: ";
        const auto w1 = au::Clipboard::set_text("multi-format text");
        msg += "text=" + bool_res(w1) + " | ";
        const auto w2 = au::Clipboard::set_html("<u>multi</u>");
        msg += "html=" + bool_res(w2) + " | ";
        const std::string mime = "application/x-aurora-note";
        const auto w3 = au::Clipboard::set_payload(mime, {'a', 'b', 'c'});
        msg += "payload=" + bool_res(w3) + " | ";
        const auto f = au::Clipboard::available_formats();
        msg += "available_formats=";
        if (f.ok()) {
            msg += "[";
            for (std::size_t i = 0; i < f.value().size(); ++i) {
                msg += (i == 0 ? "" : ",") + f.value()[i];
            }
            msg += "]";
        } else {
            msg += "Err(" + err_text(f.error()) + ")";
        }
        setc(msg);
    }));
    comb.push_back(mk_btn("probe available_formats() only", [setc]() {
        const auto f = au::Clipboard::available_formats();
        std::string msg = "available_formats=";
        if (f.ok()) {
            msg += "[";
            for (std::size_t i = 0; i < f.value().size(); ++i) {
                msg += (i == 0 ? "" : ",") + f.value()[i];
            }
            msg += "]";
        } else {
            msg += "Err(" + err_text(f.error()) + ")";
        }
        setc(msg);
    }));

    comb.push_back(demo_prop_label("3 Combinations 3 - lazy offer provide() invocation proof + change notifications"));
    comb.push_back(mk_btn("A) register lazy offer (provide calls must stay 0)", [provide_count, setc]() {
        au::ClipboardOffer offer;
        offer.formats = {"application/x-aurora-lazy", std::string{au::AURORA_MIME_TEXT_PLAIN}};
        offer.provide = [provide_count](const std::string &mime) -> au::Result<std::vector<std::uint8_t>> {
            *provide_count += 1;
            std::string s = "lazy-provided-" + mime;
            return std::vector<std::uint8_t>(s.begin(), s.end());
        };
        const auto r = au::Clipboard::set_offer(offer);
        setc("set_offer=" + void_res(r) + " provide_calls=" + std::to_string(*provide_count) +
             " (lazy: nothing generated yet)");
    }));
    comb.push_back(mk_btn("B) request offered MIME via get_payload (provide fires now)", [provide_count, setc]() {
        const auto r = au::Clipboard::get_payload("application/x-aurora-lazy");
        std::string read = r.ok() ? ("Ok(" + std::string(r.value().begin(), r.value().end()) + ")")
                                  : ("Err(" + err_text(r.error()) + ")");
        setc("get_payload offered -> " + read + "; provide_calls=" + std::to_string(*provide_count));
    }));
    comb.push_back(
        mk_btn("C) write new text (triggers ContentChanged if subscribed)", [event_status_ref = event_status, setc]() {
            const auto r = au::Clipboard::set_text("event probe");
            setc("set_text('event probe')=" + bool_res(r) + " | see event log below");
        }));
    comb.push_back(
        mk_btn("D) subscribe on_event now (or report unsupported)", [event_status, events_received, sub, setc]() {
            auto r = au::Clipboard::on_event(
                au::ClipboardEventKind::ContentChanged | au::ClipboardEventKind::OwnershipLost,
                [event_status, events_received](au::ClipboardEventKind k) -> void {
                    *events_received += 1;
                    event_status->set(au::LocalizedString{"event received: " + std::string{au::to_string(k)} +
                                                          " count=" + std::to_string(*events_received)});
                });
            if (r.ok()) {
                *sub = std::make_shared<au::Subscription>(std::move(r.value()));
                setc("on_event=Ok; now paste/write another app or press C, event log will update");
            } else {
                setc("on_event=Err(" + err_text(r.error()) + ") (ClipboardListenUnsupported degraded)");
            }
        }));
    comb.emplace_back(au::Text{au::TextProps().set_content(*event_status)});
    comb.emplace_back(au::Text{au::TextProps().set_content(*combo_status)});
    comb.emplace_back(
        au::Text{"Copy empty string is no-op; clear() erases clipboard; lazy ClipboardOffer::provide only called when "
                 "another app or get_payload requests a format."});

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 6.0F),
                             demo_group(std::move(comb), 5.0F), "Clipboard · Aurora Demo", 980.0F, 1080.0F,
                             "clipboard");
}
