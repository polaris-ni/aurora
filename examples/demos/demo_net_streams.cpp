// Net streams / SSE / WebSocket demo (non-control, three sections):
//   1 Default      - DataSink three callbacks (on_head/on_data/on_end) and StreamOutcome fields, exercised with a probe
//   sink. 2 Options      - SseEvent/SseSink/SseOutcome/SseOptions, WebSocketSink/WebSocketOptions/WsCloseInfo, SinkFlow
//   Continue vs Stop. 3 Combinations - simulated route traces for stream early Stop, SSE events+comment, WebSocket
//   text/binary/close via exact sink interfaces.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/net/http.h"
#include "aurora/net/http_client.h"
#include "aurora/net/http_sse.h"
#include "aurora/net/http_stream.h"
#include "aurora/net/websocket.h"
#include "demo_common.h"

namespace nh = au::net::http;
namespace nws = au::net;

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

class ProbeDataSink final : public nh::DataSink {
  public:
    explicit ProbeDataSink(std::shared_ptr<std::string> log) : log_(std::move(log)) {}
    auto on_head(const nh::Response &head) -> nh::SinkFlow override {
        *log_ += "on_head status=" + std::to_string(head.status()) + "; ";
        return nh::SinkFlow::Continue;
    }
    auto on_data(std::span<const char> body) -> nh::SinkFlow override {
        chunks_ += body.size();
        *log_ += "on_data(" + std::to_string(body.size()) + " bytes); ";
        if (stop_after > 0 && chunks_ >= stop_after) {
            *log_ += "-> Stop; ";
            return nh::SinkFlow::Stop;
        }
        return nh::SinkFlow::Continue;
    }
    auto on_end() -> void override { *log_ += "on_end; "; }
    std::size_t stop_after{0};

  private:
    std::shared_ptr<std::string> log_;
    std::size_t chunks_{0};
};

class ProbeSseSink final : public nh::SseSink {
  public:
    explicit ProbeSseSink(std::shared_ptr<std::string> log) : log_(std::move(log)) {}
    auto on_open(const nh::Response &head) -> nh::SinkFlow override {
        *log_ += "on_open status=" + std::to_string(head.status()) + "; ";
        return nh::SinkFlow::Continue;
    }
    auto on_event(const nh::SseEvent &event) -> nh::SinkFlow override {
        *log_ += "on_event type=" + std::string{event.type} + " id=" + std::string{event.id} +
                 " data=" + std::string{event.data} + "; ";
        ++events_;
        return nh::SinkFlow::Continue;
    }
    auto on_comment(std::string_view text) -> void override { *log_ += "on_comment(" + std::string{text} + "); "; }
    auto on_end() -> void override { *log_ += "on_end; "; }

  private:
    std::shared_ptr<std::string> log_;
    int events_{0};
};

class ProbeWsSink final : public nws::WebSocketSink {
  public:
    explicit ProbeWsSink(std::shared_ptr<std::string> log) : log_(std::move(log)) {}
    auto on_message(nws::WsMessageKind kind, std::string_view payload) -> nh::SinkFlow override {
        *log_ += std::string{"on_message kind="} + std::string{au::to_string(kind)} +
                 " payload=" + std::string{payload} + "; ";
        return nh::SinkFlow::Continue;
    }
    auto on_ping(std::string_view payload) -> void override { *log_ += "on_ping(" + std::string{payload} + "); "; }
    auto on_pong(std::string_view payload) -> void override { *log_ += "on_pong(" + std::string{payload} + "); "; }
    auto on_closed(const nws::WsCloseInfo &close) -> void override {
        *log_ += "on_closed code=" + (close.code ? std::to_string(*close.code) : "<none>") +
                 " by_peer=" + (close.by_peer ? "true" : "false") + " reason=" + close.reason + "; ";
    }

  private:
    std::shared_ptr<std::string> log_;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto def_log = std::make_shared<std::string>();
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"stream sink: press simulate"});
    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"Net Streams"},
        au::Text{"1 Default - DataSink (net/http_stream.h) via Client::open_stream(Request, DataSink&, Cancellation) "
                 "-> CoroTask<Result<StreamOutcome>>"},
        au::Row{
            mk_btn("simulate DataSink three callbacks",
                   [def_log, def_out]() {
                       def_log->clear();
                       ProbeDataSink sink(def_log);
                       const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\n";
                       const std::string body = "hello world";
                       (void)sink.on_head(nh::Response{200, "OK", {}, {}});
                       const std::span<const char> body_span{body.data(), body.size()};
                       (void)sink.on_data(body_span.first(5));
                       (void)sink.on_data(body_span.subspan(5, 6));
                       sink.on_end();
                       def_out->set(au::LocalizedString{"callback order: " + *def_log +
                                                        "(head text length=" + std::to_string(head.size()) + ")"});
                   }),
            mk_btn("clear log",
                   [def_log, def_out]() {
                       def_log->clear();
                       def_out->set(au::LocalizedString{"log cleared"});
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
        au::Text{"StreamOutcome fields: response (final hop head, body empty), wire_bytes (after framing before "
                 "decompression), delivered_bytes (after decompression to on_data), stopped_by_sink (Stop is "
                 "successful early end)."},
        au::Text{"Failure outcome does NOT call on_end: mid-stream break is reported by Result error; bytes already "
                 "delivered stay delivered (cannot replay)."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - SinkFlow and callback contracts"));
    props.emplace_back(
        au::Text{"SinkFlow: Continue = accept this piece and keep delivering; Stop = stop reading/delivering remaining "
                 "bytes, exchange returns success outcome (not an error). "});
    props.emplace_back(
        au::Text{"DataSink: on_head(const Response&)->SinkFlow (default Continue; head.body() empty; returning Stop "
                 "means on_data never called), on_data(span<const char>)->SinkFlow pure virtual (non-empty plaintext "
                 "chunk), on_end()->void (exactly once for full body or Stop; not called on failure)"});
    props.emplace_back(
        au::Text{"Callbacks are invoked on main thread serially by one coroutine (no concurrency/reentrancy); sink is "
                 "held by reference, lifetime must outlive coroutine completion."});
    props.push_back(demo_prop_label("SSE - http_sse.h / http.h / http_client.h"));
    props.emplace_back(
        au::Text{"SseEvent fields: type (string_view, default 'message' when no event:), data (string_view, multi-line "
                 "data joined by LF, always non-empty), id (string_view, last event id for resume, empty if never "
                 "set). Views valid only during callback."});
    props.emplace_back(
        au::Text{"SseSink order: on_open(const Response&)->SinkFlow (once per stream including each reconnect) -> "
                 "on_comment(string_view)->void (heartbeat comment frames, interleaved) and on_event(const "
                 "SseEvent&)->SinkFlow pure virtual -> on_end()->void (at most once; failure outcome skips on_end)."});
    {
        nh::SseOptions o{};
        props.emplace_back(au::Text{
            "SseOptions defaults: reconnect=" + std::string{o.reconnect ? "true" : "false"} +
            " max_reconnects=" + std::to_string(o.max_reconnects) + " (excludes first; 0=unlimited) retry_default=" +
            std::to_string(o.retry_default.count()) + "ms (server retry: overrides thereafter)"});
    }
    props.emplace_back(au::Text{
        "Client::open_sse(Request, SseSink&, Cancellation) -> CoroTask<Result<SseOutcome>>; main-thread bridge "
        "deliver_sse(client, request, options) -> StreamResource<SseRecord> (http_binding.h) commits each record."});
    props.emplace_back(
        au::Text{"SseOutcome: last event id for resume, reconnect attempts / reconnect_exhausted flag, final response "
                 "status; reconnect exhaustion returns last real failure or flagged clean end."});
    props.push_back(demo_prop_label("WebSocket - websocket.h"));
    props.emplace_back(
        au::Text{"WebSocketSink: on_message(WsMessageKind kind, string_view payload)->SinkFlow pure virtual "
                 "(fragmented message dispatched once after final fragment); on_ping(string_view)->void (auto pong by "
                 "library; observation only); on_pong(string_view)->void (resets pong_timeout); on_closed(const "
                 "WsCloseInfo&)->void exactly once, terminal call."});
    props.emplace_back(
        au::Text{"WsMessageKind: Text | Binary. Returning Stop from on_message stops dispatch only; the session itself "
                 "keeps running."});
    props.emplace_back(
        au::Text{"WsCloseInfo: code optional<uint16_t> (wire close code), reason string, by_peer bool (peer "
                 "initiated), failure Error (GeneralUnknown with empty text = clean close)."});
    props.emplace_back(
        au::Text{"WebSocketOptions: subprotocols vector<string>; require_subprotocol=false; max_frame_bytes=1MiB; "
                 "max_message_bytes=4MiB; max_queued_bytes=1MiB; max_queued_frames=256; heartbeat_interval=nullopt (no "
                 "active ping); pong_timeout=nullopt"});
    props.emplace_back(
        au::Text{"WebSocket handle: move-only, self-driven read loop; default-constructed is empty (calls report "
                 "ws-closed); methods is_open(), subprotocol(), queued_bytes(), send/send_binary with WsSent callback, "
                 "close(); destructor best-effort close(1000) then cuts; close() from inside callback is legal. "
                 "Created by Client::connect_websocket(Request, WebSocketSink&, WebSocketOptions={}, Cancellation={}) "
                 "-> CoroTask<Result<WebSocket>>; bridge deliver_ws also exists."});
    props.emplace_back(
        au::Text{"Cancellation token covers the handshake only; after handshake the session is owned by the WebSocket "
                 "handle (close()/destructor terminates it). Requires engine streaming capability; wasm returns "
                 "net-platform-unavailable."});
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto comb_log = std::make_shared<std::string>();
    auto comb_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"streams combinations: press trace buttons"});
    comb.push_back(demo_prop_label("3 Combinations 1 - DataSink Stop early vs Continue full"));
    comb.emplace_back(au::Row{
        mk_btn("DataSink Continue all chunks",
               [comb_log, comb_out]() {
                   comb_log->clear();
                   ProbeDataSink sink(comb_log);
                   const std::string body = "abcdefghij";
                   (void)sink.on_head(nh::Response{200, "OK", {}, {}});
                   const std::span<const char> body_span{body.data(), body.size()};
                   (void)sink.on_data(body_span.first(4));
                   (void)sink.on_data(body_span.subspan(4, 6));
                   sink.on_end();
                   comb_out->set(au::LocalizedString{"Continue -> " + *comb_log +
                                                     "outcome stopped_by_sink=false delivered_bytes=10"});
               }),
        mk_btn("DataSink Stop after first chunk",
               [comb_log, comb_out]() {
                   comb_log->clear();
                   ProbeDataSink sink(comb_log);
                   sink.stop_after = 4;
                   const std::string body = "abcdefghij";
                   (void)sink.on_head(nh::Response{200, "OK", {}, {}});
                   const std::span<const char> body_span{body.data(), body.size()};
                   const auto flow = sink.on_data(body_span.first(4));
                   if (flow == nh::SinkFlow::Continue) {
                       (void)sink.on_data(body_span.subspan(4, 6));
                   }
                   sink.on_end();
                   comb_out->set(au::LocalizedString{
                       "Stop -> " + *comb_log + "remaining bytes not delivered; outcome success stopped_by_sink=true"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});

    comb.push_back(demo_prop_label("3 Combinations 2 - SSE events + heartbeat comments + end"));
    comb.emplace_back(au::Row{
        mk_btn("simulate SSE trace",
               [comb_log, comb_out]() {
                   comb_log->clear();
                   ProbeSseSink sink(comb_log);
                   (void)sink.on_open(nh::Response{200, "OK", {}, {}});
                   sink.on_comment("keep-alive");
                   nh::SseEvent ev{};
                   ev.type = "price";
                   ev.data = "AAPL 190.25";
                   ev.id = "42";
                   (void)sink.on_event(ev);
                   sink.on_end();
                   comb_out->set(au::LocalizedString{"SSE -> " + *comb_log});
               }),
        mk_btn("deliver_sse / open_sse route notes",
               [comb_out]() {
                   comb_out->set(au::LocalizedString{
                       "open_sse callback order: on_open -> on_comment/on_event interleaved -> on_end; reconnect sends "
                       "Last-Event-ID from last id; deliver_sse turns each event into StreamResource<SseRecord>"});
               }),
    });

    comb.push_back(demo_prop_label("3 Combinations 3 - WebSocket text/binary/ping/pong/closed + options copy"));
    comb.emplace_back(au::Row{
        mk_btn("simulate WebSocket sink trace",
               [comb_log, comb_out]() {
                   comb_log->clear();
                   ProbeWsSink sink(comb_log);
                   (void)sink.on_message(nws::WsMessageKind::Text, "hello ws");
                   (void)sink.on_message(nws::WsMessageKind::Binary, std::string_view{"\x01\x02", 2});
                   sink.on_ping("hb");
                   sink.on_pong("hb");
                   nws::WsCloseInfo info{};
                   info.code = 1000;
                   info.reason = "normal";
                   info.by_peer = true;
                   sink.on_closed(info);
                   comb_out->set(au::LocalizedString{"WS -> " + *comb_log});
               }),
        mk_btn(
            "show WebSocketOptions defaults",
            [comb_out]() {
                nws::WebSocketOptions o{};
                o.subprotocols = {"chat", "json"};
                o.require_subprotocol = true;
                comb_out->set(au::LocalizedString{
                    "WS options: subprotocols=2 require=" + std::string{o.require_subprotocol ? "true" : "false"} +
                    " frame=" + std::to_string(o.max_frame_bytes) + " message=" + std::to_string(o.max_message_bytes) +
                    " queued_bytes=" + std::to_string(o.max_queued_bytes) +
                    " queued_frames=" + std::to_string(o.max_queued_frames) + " heartbeat=unset pong_timeout=unset"});
            }),
    });
    comb.emplace_back(
        au::Text{"This demo exercises sink interfaces directly (deterministic, no remote network). Pair with "
                 "demo_net_client loopback stub for full exchange plumbing."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Net Streams · Aurora Demo", 1040.0F, 1120.0F, "net_streams");
}
