// Net HTTP client demo (non-control, three sections):
//   1 Default      - loopback stub /ok: Client + Request::get + deliver<Response> + then (MainQueue) updates UI State.
//   2 Options      - Client chain config (tls_context, retry_policy, max_body_bytes, proxy, policy, cache, pool, sse),
//                    Request method/header/body, http_binding deliver/bind_resource, MultipartWriter, TLS capability
//                    card.
//   3 Combinations - 1) /ok /not-found /slow+cancel /close-early; 2) /flaky retry 2x vs off + /large max_body 256B vs
//   64KB;
//                    3) MultipartWriter mixed fields + temp png file upload to /upload; bind_resource search
//                    loading/ready/failed.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "aurora/net/blocking.h"
#include "aurora/net/cancellation.h"
#include "aurora/net/http.h"
#include "aurora/net/http_binding.h"
#include "aurora/net/http_client.h"
#include "aurora/net/http_multipart.h"
#include "aurora/net/policy.h"
#include "aurora/state/resource.h"
#include "demo_common.h"

namespace net_http = au::net::http;

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto lower(std::string s) -> std::string {
    for (auto &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

auto make_client(bool retry, std::uint64_t max_body) -> net_http::Client {
    net_http::Client c;
    au::net::NetPolicy p;
    p.allow_cleartext_hosts = {"127.0.0.1"};
    c.policy(std::move(p));
    c.max_body_bytes(max_body);
    if (retry) {
        net_http::RetryPolicy rp;
        rp.attempts = 3;  // 1 initial + 2 retries
        rp.base = std::chrono::milliseconds{10};
        rp.jitter = 0.0;
        c.retry_policy(rp);
    }
    return c;
}

// Sequential loopback stub for demo routes: /ok /not-found /slow /close-early /flaky /large /upload /search
class Stub {
  public:
    Stub() {
        auto bound = au::net::blocking::Listener::listen_loopback(0, 32);
        if (!bound) {
            return;
        }
        listener_ = std::move(bound.value());
        port_ = listener_.port();
        running_.store(true);
        worker_ = std::thread([this]() { serve(); });
    }
    ~Stub() { stop(); }
    Stub(const Stub &) = delete;
    auto operator=(const Stub &) -> Stub & = delete;
    Stub(Stub &&) = delete;
    auto operator=(Stub &&) -> Stub & = delete;
    [[nodiscard]] auto port() const -> std::uint16_t { return port_; }
    [[nodiscard]] auto flaky_hits() const -> int { return flaky_hits_.load(); }

  private:
    auto serve() -> void {
        while (running_.load()) {
            auto ready = listener_.wait_readable(std::chrono::milliseconds{50});
            if (!ready || !ready.value()) {
                continue;
            }
            auto acc = listener_.accept();
            if (acc) {
                handle(acc.value());
            }
        }
    }
    auto send_reply(au::net::blocking::StreamSocket &sock, const std::string &status, const std::string &ctype,
                    const std::string &body) -> void {
        const std::string reply = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype +
                                  "\r\nContent-Length: " + std::to_string(body.size()) +
                                  "\r\nConnection: close\r\n\r\n" + body;
        (void)sock.write_all(std::span<const char>{reply});
    }
    auto handle(au::net::blocking::StreamSocket &sock) -> void {
        (void)sock.set_io_timeout(std::chrono::milliseconds{1500});
        std::string req;
        std::vector<char> buf(4096);
        std::size_t header_end = std::string::npos;
        std::size_t content_length = 0;
        for (;;) {
            const auto r = sock.read_some(std::span<char>{buf});
            if (!r || r.value() == 0) {
                break;
            }
            req.append(buf.data(), r.value());
            if (header_end == std::string::npos) {
                header_end = req.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    const auto head = lower(req.substr(0, header_end));
                    const auto pos = head.find("content-length:");
                    if (pos != std::string::npos) {
                        const std::string digits{std::string_view{head}.substr(pos + 15U)};
                        content_length = static_cast<std::size_t>(std::strtoull(digits.c_str(), nullptr, 10));
                    }
                }
            }
            if (header_end != std::string::npos && req.size() >= header_end + 4 + content_length) {
                break;
            }
        }
        const auto sp1 = req.find(' ');
        const auto sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
        const std::string path =
            sp1 == std::string::npos || sp2 == std::string::npos ? "/" : req.substr(sp1 + 1, sp2 - sp1 - 1);
        const std::string body = header_end == std::string::npos ? std::string{} : req.substr(header_end + 4);
        if (path == "/ok") {
            send_reply(sock, "200 OK", "application/json", R"({"ok":true,"message":"hello from loopback"})");
        } else if (path == "/not-found") {
            send_reply(sock, "404 Not Found", "text/plain", "missing resource");
        } else if (path == "/slow") {
            std::this_thread::sleep_for(std::chrono::milliseconds{2000});
            send_reply(sock, "200 OK", "application/json", R"({"slow":true,"note":"arrived after 2s"})");
        } else if (path == "/close-early") {
            const std::string half =
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 9999\r\n\r\n{\"partial\":";
            (void)sock.write_all(std::span<const char>{half});
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        } else if (path.starts_with("/flaky")) {
            const int hit = ++flaky_hits_;
            if (hit % 3 == 0) {
                send_reply(sock, "200 OK", "application/json", R"({"flaky":"recovered","attempt":3})");
            } else {
                send_reply(sock, "503 Service Unavailable", "text/plain", "try again");
            }
        } else if (path == "/large") {
            send_reply(sock, "200 OK", "text/plain", std::string(4096, 'L'));
        } else if (path == "/upload") {
            std::string summary =
                "{\"boundary_seen\":" +
                std::string{body.find("AuroraDemoBoundary123") != std::string::npos ? "true" : "false"};
            summary += ",\"has_username\":" + std::string{body.find("polaris") != std::string::npos ? "true" : "false"};
            summary += ",\"has_note\":" + std::string{body.find("hello") != std::string::npos ? "true" : "false"};
            summary += ",\"has_avatar_part\":" +
                       std::string{body.find("name=\"avatar\"") != std::string::npos ? "true" : "false"};
            summary += ",\"body_bytes\":" + std::to_string(body.size()) + "}";
            send_reply(sock, "200 OK", "application/json", summary);
        } else if (path.starts_with("/search")) {
            if (path.find("fail=1") != std::string::npos) {
                send_reply(sock, "500 Internal Server Error", "text/plain", "search failed");
            } else {
                send_reply(sock, "200 OK", "application/json", R"({"users":["polaris","aurora-dev"]})");
            }
        } else {
            send_reply(sock, "404 Not Found", "text/plain", "unknown route");
        }
    }
    auto stop() -> void {
        running_.store(false);
        listener_.close();
        if (worker_.joinable()) {
            worker_.join();
        }
    }
    au::net::blocking::Listener listener_{};
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<int> flaky_hits_{0};
    std::uint16_t port_{0};
};

auto url_of(const Stub &stub, const std::string &path) -> std::string {
    return "http://127.0.0.1:" + std::to_string(stub.port()) + path;
}

auto describe_result(const au::Result<net_http::Response> &r) -> std::string {
    if (!r.ok()) {
        return std::string{"ERR code="} + std::string{r.error().code()} + " msg=" + r.error().message;
    }
    const auto &resp = r.value();
    return "status=" + std::to_string(resp.status()) + " body_bytes=" + std::to_string(resp.body().size());
}

void launch(const net_http::Client &client, net_http::Request req, const au::net::Cancellation &cancel,
            const std::shared_ptr<au::State<au::LocalizedString>> &out, const std::string &prefix,
            const std::function<std::string(const au::Result<net_http::Response> &)> &extra = {}) {
    auto task = std::make_shared<au::Task<net_http::Response>>(net_http::deliver<net_http::Response>(
        client, std::move(req),
        [](const net_http::Response &r) -> au::Result<net_http::Response> { return au::Result<net_http::Response>{r}; },
        cancel));
    // NOLINTNEXTLINE(bugprone-exception-escape)
    task->then([task, out, prefix, extra](const au::Result<net_http::Response> &r) -> void {
        std::string text = prefix + " -> " + describe_result(r);
        if (extra) {
            text += " | " + extra(r);
        }
        out->set(au::LocalizedString{text});
    });
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    Stub stub;
    auto default_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"net: press GET /ok"});
    auto client = make_client(false, 65536);
    std::vector<au::Node> props;
    std::vector<au::Node> comb;
    auto comb_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"net combinations: press a route"});
    auto slow_cancel = std::make_shared<au::net::Cancellation>();

    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"Net HTTP Client"},
        au::Text{"1 Default - aurora::net::http::Client (net/http_client.h) + Request::get + deliver<Response> + then "
                 "on MainQueue"},
        au::Row{
            mk_btn("GET /ok (local loopback stub)",
                   [&stub, client, default_out]() {
                       default_out->set(au::LocalizedString{"GET /ok -> loading..."});
                       launch(client, net_http::Request::get(url_of(stub, "/ok")), au::net::Cancellation{}, default_out,
                              "GET /ok");
                   }),
        },
        au::Text{au::TextProps().set_content(*default_out)},
        au::Text{"Zero remote network: stub listens only on 127.0.0.1 with an OS-assigned port; NetPolicy explicitly "
                 "allows cleartext 127.0.0.1."},
    };

    // 2 Options
    props.push_back(demo_prop_label("2 Options - Client chain configuration (net/http_client.h)"));
    props.emplace_back(
        au::Text{"Client& tls_context(TlsContext) - TLS minimum version / ALPN / custom provider; "
                 "policy(NetPolicy{allow_cleartext_hosts, min_tls_version, require_proxy}) gates every hop"});
    props.emplace_back(
        au::Text{"Client& retry_policy(RetryPolicy{attempts(includes first, 1=off), base backoff, max_backoff, "
                 "jitter[0,1], budget}) - retries retryable conditions within budget"});
    props.emplace_back(
        au::Text{"Client& max_body_bytes(optional<uint64_t>) - materialized response body cap (exceeding -> body too "
                 "large error); max_decompressed_bytes separate knob"});
    props.emplace_back(
        au::Text{"Client& proxy(ProxyEnvironment) - per-target proxy decision + NO_PROXY; policy(NetPolicy) "
                 "require_proxy; cache(CacheOptions) RFC 9111 minimal in-memory cache (off by default)"});
    props.emplace_back(
        au::Text{"Client& pool(PoolOptions) - connection pool size/idle policy; sse(SseOptions) - SSE reconnect / "
                 "Last-Event-ID / idle options"});
    props.push_back(demo_prop_label("Request / binding / multipart"));
    props.emplace_back(
        au::Text{"Request::get(url) / Request::post(url), header/set_header(name,value), body(vector<char>) or "
                 "body(BodySource&), timeout(...), max_redirects(...); Request::method(Method::Post) etc."});
    props.emplace_back(au::Text{
        "http_binding.h: deliver<T>(client, request, projection, cancellation) -> Task<T>; deliver(client, request, "
        "cancel) -> Task<Response>; non-2xx is still successful Response (status inspected by caller)"});
    props.emplace_back(
        au::Text{"bind_resource<T>(client, request, projection, ResourceOptions) / bind_resource(client, request) -> "
                 "Resource<T>: constructs and sends immediately; must be called while MainQueue is on duty (on_ready / "
                 "button callback); reload() truly cancels prior connection"});
    props.emplace_back(au::Text{
        "net/http_multipart.h: class MultipartWriter final : public BodySource (non-copyable); .field(name,value) text "
        "part, .file(name,path) file part, .boundary(value) custom boundary; pass writer to Request::body(source)"});
    props.push_back(demo_prop_label("Current build network capability (read-only, compile-time macros)"));
#ifdef AURORA_ENABLE_NET
    props.push_back(au::Text{"AURORA_ENABLE_NET = ON (macro observed by this demo translation unit)"});
#else
    props.emplace_back(
        au::Text{"AURORA_ENABLE_NET not defined in this demo TU; HTTP facade headers still compile/run in this build "
                 "(net library always built)."});
#endif
#ifdef AURORA_ENABLE_NET_TLS_SYSTEM
    props.push_back(au::Text{
        "AURORA_ENABLE_NET_TLS_SYSTEM = ON : platform TLS stack (Schannel on Windows / SecureTransport on macOS)"});
#else
    props.emplace_back(
        au::Text{"AURORA_ENABLE_NET_TLS_SYSTEM not defined in this demo TU (CMake defines it PRIVATE to aurora target; "
                 "public headers have zero #ifdef)"});
#endif
    props.emplace_back(
        au::Text{"TLS backends are chosen by build matrix: AURORA_ENABLE_NET_TLS_SYSTEM / "
                 "AURORA_ENABLE_NET_TLS_OPENSSL / AURORA_ENABLE_NET_TLS_MBEDTLS and provider config; see tls_backend.h "
                 "/ cmake/AuroraNetTls.cmake for exact enabled stack"});
    props.emplace_back(
        au::Text{"Connectivity/link change monitoring: see net/connectivity.h and dedicated acceptance probe "
                 "aurora_verify_net_connectivity (not an environment-dependent UI demo)"});
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    comb.push_back(demo_prop_label(
        "3 Combinations 1 - status, error branch and cancellation stage (/ok /not-found /slow /close-early)"));
    comb.emplace_back(au::Row{
        mk_btn("GET /ok",
               [&stub, client, comb_out]() {
                   launch(client, net_http::Request::get(url_of(stub, "/ok")), au::net::Cancellation{}, comb_out,
                          "GET /ok");
               }),
        mk_btn("GET /not-found",
               [&stub, client, comb_out]() {
                   launch(client, net_http::Request::get(url_of(stub, "/not-found")), au::net::Cancellation{}, comb_out,
                          "GET /not-found");
               }),
        mk_btn("GET /slow (2s) + cancel token",
               [&stub, client, comb_out, slow_cancel]() {
                   *slow_cancel = au::net::Cancellation{};
                   comb_out->set(au::LocalizedString{"GET /slow -> loading (2s), click Cancel request now"});
                   launch(client, net_http::Request::get(url_of(stub, "/slow")), *slow_cancel, comb_out, "GET /slow");
               }),
        mk_btn("Cancel request",
               [comb_out, slow_cancel]() {
                   slow_cancel->cancel();
                   comb_out->set(
                       au::LocalizedString{"Cancellation::cancel() called -> late /slow response will not overwrite UI "
                                           "(token cancelled; next slow click makes fresh token)"});
               }),
        mk_btn("GET /close-early",
               [&stub, client, comb_out]() {
                   launch(client, net_http::Request::get(url_of(stub, "/close-early")), au::net::Cancellation{},
                          comb_out, "GET /close-early");
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});
    comb.emplace_back(
        au::Text{"Non-2xx (404) is delivered as successful Response with status 404; /close-early yields protocol "
                 "error slug (Result error side)."});

    comb.push_back(demo_prop_label("3 Combinations 2 - retry_policy x /flaky and max_body_bytes x /large"));
    comb.emplace_back(au::Row{
        mk_btn("retry ON (attempts=3) GET /flaky",
               [&stub, comb_out]() {
                   auto c = make_client(true, 65536);
                   launch(c, net_http::Request::get(url_of(stub, "/flaky")), au::net::Cancellation{}, comb_out,
                          "flaky retry ON", [&stub](const au::Result<net_http::Response> &) {
                              return "stub flaky_hits=" + std::to_string(stub.flaky_hits());
                          });
               }),
        mk_btn("retry OFF GET /flaky",
               [&stub, comb_out]() {
                   auto c = make_client(false, 65536);
                   launch(c, net_http::Request::get(url_of(stub, "/flaky")), au::net::Cancellation{}, comb_out,
                          "flaky retry OFF", [&stub](const au::Result<net_http::Response> &) {
                              return "stub flaky_hits=" + std::to_string(stub.flaky_hits());
                          });
               }),
        mk_btn("max_body=256B GET /large (4KB)",
               [&stub, comb_out]() {
                   auto c = make_client(false, 256);
                   launch(c, net_http::Request::get(url_of(stub, "/large")), au::net::Cancellation{}, comb_out,
                          "large cap 256B");
               }),
        mk_btn("max_body=64KB GET /large (4KB)",
               [&stub, comb_out]() {
                   auto c = make_client(false, 65536);
                   launch(c, net_http::Request::get(url_of(stub, "/large")), au::net::Cancellation{}, comb_out,
                          "large cap 64KB");
               }),
    });
    comb.emplace_back(
        au::Text{"Stub /flaky counts requests: first 2 return 503, 3rd returns 200. Retry ON succeeds with hits "
                 "increased by 3; OFF returns 503 immediately. /large returns 4096 bytes: cap 256B errors, cap 64KB "
                 "returns full body_bytes=4096."});

    comb.push_back(
        demo_prop_label("3 Combinations 3 - MultipartWriter mixed upload + bind_resource search three states"));
    comb.emplace_back(au::Row{
        mk_btn("POST /upload multipart (username/note/avatar file)",
               [&stub, comb_out]() {
                   auto c = make_client(false, 65536);
                   const auto png_path = std::filesystem::temp_directory_path() / "aurora_demo_upload_avatar.png";
                   {
                       std::ofstream f(png_path, std::ios::binary);
                       const char png[] = {
                           static_cast<char>(0x89), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D};
                       f.write(png, static_cast<std::streamsize>(sizeof(png)));
                   }
                   auto writer = std::make_shared<net_http::MultipartWriter>();
                   writer->field("username", "polaris")
                       .field("note", "hello")
                       .file("avatar", png_path.string())
                       .boundary("AuroraDemoBoundary123");
                   auto req = net_http::Request::post(url_of(stub, "/upload"));
                   req.body(*writer);
                   auto task = std::make_shared<au::Task<net_http::Response>>(net_http::deliver<net_http::Response>(
                       c, std::move(req),
                       [](const net_http::Response &r) -> au::Result<net_http::Response> {
                           return au::Result<net_http::Response>{r};
                       },
                       au::net::Cancellation{}));
                   task->then([task, writer, comb_out](const au::Result<net_http::Response> &r) -> void {
                       std::string echo;
                       if (r.ok()) {
                           echo = std::string{r.value().body().begin(), r.value().body().end()};
                       }
                       comb_out->set(
                           au::LocalizedString{"POST /upload -> " + describe_result(r) + " stub parsed: " + echo});
                   });
               }),
        mk_btn("bind_resource GET /search?q=alpha (loading/ready)",
               [&stub, comb_out]() {
                   auto c = make_client(false, 65536);
                   auto res = std::make_shared<au::Resource<net_http::Response>>(
                       net_http::bind_resource(c, net_http::Request::get(url_of(stub, "/search?q=alpha"))));
                   const auto phase = res->phase();
                   if (phase == au::ResourcePhase::Loading) {
                       comb_out->set(au::LocalizedString{
                           "search resource: Loading skeleton shown; click 'inspect search result' shortly"});
                   } else if (const auto *v = res->value()) {
                       comb_out->set(
                           au::LocalizedString{"search resource: Ready status=" + std::to_string(v->status())});
                   }
                   // store in static slot via leaked holder for inspection button through shared pointer callback
                   static std::shared_ptr<au::Resource<net_http::Response>> last;
                   last = res;
               }),
        mk_btn("bind_resource GET /search?q=alpha&fail=1",
               [&stub, comb_out]() {
                   auto c = make_client(false, 65536);
                   static std::shared_ptr<au::Resource<net_http::Response>> last_fail;
                   last_fail = std::make_shared<au::Resource<net_http::Response>>(
                       net_http::bind_resource(c, net_http::Request::get(url_of(stub, "/search?q=alpha&fail=1"))));
                   comb_out->set(
                       au::LocalizedString{"search(fail) resource created: loading -> projection sees non-2xx? ready "
                                           "carries status; reload() retries and cancels prior connection"});
               }),
    });
    comb.emplace_back(
        au::Text{"bind_resource must be called in button/on_ready (MainQueue active); Resource phases: Loading -> "
                 "Ready(value) / Failed(error), reload() re-sends."});
    comb.emplace_back(au::Text{
        "All client instances are configured copies; each request uses local loopback stub only, no remote network."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Net HTTP Client · Aurora Demo", 1060.0F, 1240.0F, "net_client");
}
