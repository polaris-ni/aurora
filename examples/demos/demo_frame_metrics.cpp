// FrameMonitor demo (non-control, three sections):
//   1 Default      - subscribe to frame batches while app renders; show latest frame_delta/index/idle and snapshot_json
//   summary. 2 Options      - register_metric/set_metric/metric_value/unregister_metric, duplicate & invalid names,
//   begin_scope/end_scope timing, snapshot_json structure, unsubscribe. 3 Combinations - fake custom metrics updated
//   every frame via Timer, RAII unsubscribe toggle, snapshot JSON readback parsed.
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/json.h"
#include "aurora/perf/frame_monitor.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto last_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"frames: waiting for subscription"});
    auto sub_handle = std::make_shared<std::uint64_t>(0);
    auto batch_count = std::make_shared<int>(0);

    // 1 Default
    au::Node default_body = au::Column{
        GradientTitle{"FrameMonitor"},
        au::Text{"1 Default - FrameMonitor::subscribe(cb) receives FrameBatch{FrameSample{samples,count}} at frame end "
                 "while subscribers exist"},
        au::Text{"Zero subscribers: facade hooks nothing, no clock reads, no allocations in frame path (diagnostics "
                 "counts stay 0)."},
        au::Row{
            mk_btn("unsubscribe",
                   [sub_handle, last_out]() {
                       const bool removed = au::FrameMonitor::unsubscribe(*sub_handle);
                       *sub_handle = 0;
                       last_out->set(au::LocalizedString{
                           "unsubscribe -> removed=" + std::string{removed ? "true" : "false"} +
                           " subscriber_count=" + std::to_string(au::FrameMonitor::diagnostics().subscriber_count)});
                   }),
            mk_btn("show diagnostics",
                   [last_out]() {
                       const auto d = au::FrameMonitor::diagnostics();
                       last_out->set(au::LocalizedString{
                           "diag: hook_registrations=" + std::to_string(d.hook_registrations) + " heap_allocations=" +
                           std::to_string(d.heap_allocations) + " clock_reads=" + std::to_string(d.clock_reads) +
                           " bytes_emitted=" + std::to_string(d.bytes_emitted) + " dropped=" +
                           std::to_string(d.dropped_batches) + " subscribers=" + std::to_string(d.subscriber_count)});
                   }),
        },
        au::Text{au::TextProps().set_content(*last_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - FrameMonitor (perf/frame_monitor.h) static facade"));
    props.emplace_back(
        au::Text{"subscribe(std::function<void(const FrameBatch&)>)->uint64 handle (zero if empty callback); "
                 "unsubscribe(handle)->bool (idempotent for zero/stale handles); callbacks snapshot subscriber list at "
                 "dispatch, unsubscribing inside callback affects next batch"});
    props.emplace_back(au::Text{
        "FrameSample: frame_delta seconds (same as FrameStats::record), index monotonic frame number, idle bool (no "
        "actual render); FrameBatch: samples pointer + count (max_batch_frames), valid only during callback"});
    props.emplace_back(
        au::Text{"register_metric(name)->uint64 handle: unique name, non-empty and no control chars; duplicate returns "
                 "0 and keeps old reading; last_metric_error() -> MetricError{None,DuplicateName,InvalidName}; "
                 "unregister_metric(handle)->bool; metric_value(handle)->double (0 if invalid); "
                 "set_metric(handle,value)->bool"});
    props.emplace_back(
        au::Text{"begin_scope(name)->uint64 + end_scope(handle): downstream named timing; zero subscribers -> "
                 "immediate 0 handle (no clock read); same-name scopes aggregate total time and call count in "
                 "snapshot; end_scope is idempotent"});
    props.emplace_back(
        au::Text{"snapshot_json()->std::string: JSON object containing subscriber count, named metrics, scope "
                 "aggregates and diagnostics counters; diagnostics() returns MonitorDiagnostics fields copy; "
                 "max_batch_frames() fixed capacity"});
    props.emplace_back(
        au::Text{"Release builds always available (independent of AURORA_ENABLE_PROFILING); all entry points called on "
                 "UI thread only (no locks)."});
    {
        auto dup_out =
            std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"metrics: none registered"});
        auto metric = std::make_shared<std::uint64_t>(0);
        props.emplace_back(au::Row{
            mk_btn("register custom.metric + duplicate + invalid",
                   [dup_out, metric]() {
                       *metric = au::FrameMonitor::register_metric("custom.metric");
                       const auto dup = au::FrameMonitor::register_metric("custom.metric");
                       const std::string dup_err{au::to_string(au::FrameMonitor::last_metric_error())};
                       const auto bad = au::FrameMonitor::register_metric("");
                       const std::string bad_err{au::to_string(au::FrameMonitor::last_metric_error())};
                       dup_out->set(au::LocalizedString{"first handle=" + std::to_string(*metric) +
                                                        " duplicate=" + std::to_string(dup) + " err=" + dup_err +
                                                        " empty-name=" + std::to_string(bad) + " err=" + bad_err});
                   }),
            mk_btn("set_metric(7.5) + read",
                   [dup_out, metric]() {
                       const bool ok = au::FrameMonitor::set_metric(*metric, 7.5);
                       dup_out->set(au::LocalizedString{
                           "set_metric(7.5) ok=" + std::string{ok ? "true" : "false"} +
                           " metric_value=" + std::to_string(au::FrameMonitor::metric_value(*metric))});
                   }),
            mk_btn("unregister metric",
                   [dup_out, metric]() {
                       const bool removed = au::FrameMonitor::unregister_metric(*metric);
                       *metric = 0;
                       dup_out->set(
                           au::LocalizedString{"unregister_metric -> " + std::string{removed ? "true" : "false"}});
                   }),
            mk_btn("scope timing probe",
                   [dup_out]() {
                       const auto h = au::FrameMonitor::begin_scope("demo.scope");
                       au::FrameMonitor::end_scope(h);
                       dup_out->set(au::LocalizedString{"begin_scope/end_scope handle=" + std::to_string(h) +
                                                        " (0 when no subscribers: zero-overhead path)"});
                   }),
        });
        props.emplace_back(au::Text{au::TextProps().set_content(*dup_out)});
    }
    props.emplace_back(
        au::Text{"Snapshot JSON keys include subscribers, metrics, scopes, diagnostics "
                 "(hook_registrations/heap_allocations/clock_reads/bytes_emitted/dropped_batches/subscriber_count)."});
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(
        demo_prop_label("3 Combinations - live frame subscription + per-frame metric updates + JSON snapshot"));
    auto comb_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"snapshot: press refresh"});
    auto custom = std::make_shared<std::uint64_t>(au::FrameMonitor::register_metric("demo.frame_counter"));
    comb.emplace_back(au::Row{
        mk_btn("refresh snapshot_json",
               [comb_out]() {
                   const std::string js = au::FrameMonitor::snapshot_json();
                   comb_out->set(au::LocalizedString{"snapshot_json bytes=" + std::to_string(js.size()) + " : " +
                                                     js.substr(0, 620)});
               }),
        mk_btn("begin_scope around work",
               [comb_out]() {
                   const auto h = au::FrameMonitor::begin_scope("demo.work");
                   volatile int sum = 0;
                   for (int i = 0; i < 1000; ++i) {
                       sum += i;
                   }
                   (void)sum;
                   au::FrameMonitor::end_scope(h);
                   comb_out->set(au::LocalizedString{"demo.work scope ended handle=" + std::to_string(h)});
               }),
        mk_btn("set custom metric 100",
               [custom, comb_out]() {
                   (void)au::FrameMonitor::set_metric(*custom, 100.0);
                   comb_out->set(au::LocalizedString{
                       "demo.frame_counter=100; next app frame batch updates it automatically in subscriber callback"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});

    auto ready = [sub_handle, last_out, batch_count, custom]() {
        *sub_handle =
            au::FrameMonitor::subscribe([sub_handle, last_out, batch_count, custom](const au::FrameBatch &batch) {
                if (batch.samples == nullptr || batch.count == 0) {
                    return;
                }
                const au::FrameSample &last = std::span<const au::FrameSample>{batch.samples, batch.count}.back();
                *batch_count += static_cast<int>(batch.count);
                const auto t = au::FrameMonitor::begin_scope("demo.callback");
                au::FrameMonitor::end_scope(t);
                (void)au::FrameMonitor::set_metric(*custom, static_cast<double>(*batch_count));
                last_out->set(au::LocalizedString{
                    "batch count=" + std::to_string(batch.count) + " last index=" + std::to_string(last.index) +
                    " delta=" + std::to_string(last.frame_delta) + "s idle=" +
                    std::string{last.idle ? "true" : "false"} + " total samples=" + std::to_string(*batch_count)});
            });
        last_out->set(au::LocalizedString{"subscribed handle=" + std::to_string(*sub_handle) +
                                          " waiting for rendered frames..."});
    };

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "FrameMonitor · Aurora Demo", 1000.0F, 1020.0F, "frame_metrics", ready);
}
