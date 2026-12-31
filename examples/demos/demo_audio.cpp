// Audio graph demo (non-control, three sections):
//   1 Default      - AudioContext destination, stream source -> gain -> destination, synth 440Hz push, master volume,
//   render_block RMS. 2 Options      - AudioParam automation methods, node factories, silence mode,
//   suspend/resume/close, microphone. 3 Combinations - 1) synth 2s sine + gain slider + fade envelope preset + live
//   buffered/dropped/current_time;
//                    2) offline render_block RMS: gain=0 ~0 vs gain=1 >0 (works without sound card);
//                    3) device_state/silent state card + suspend/resume/close + connection_count; mic request shows Err
//                    code.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "aurora/media/audio.h"
#include "demo_common.h"

namespace {

constexpr double AURORA_K_PI = std::numbers::pi;

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto ctx = std::make_shared<au::AudioContext>();
    auto dest = ctx->destination();
    auto gain = ctx->create_gain();
    auto src = ctx->create_stream_source();
    (void)ctx->connect(gain, dest);
    (void)ctx->connect(src, gain);

    // 1 Default
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"audio: graph gain -> destination, stream -> gain; ready"});
    au::Node default_body = au::Column{
        GradientTitle{"Audio"},
        au::Text{"1 Default - AudioContext (media/audio.h): destination(), create_gain(), create_stream_source(), "
                 "connect()"},
        au::Row{
            mk_btn("push 0.25s 440Hz sine",
                   [ctx, src, def_out]() {
                       const int rate = ctx->sample_rate();
                       const int n = rate / 4;
                       std::vector<std::int16_t> pcm(static_cast<std::size_t>(n));
                       for (int i = 0; i < n; ++i) {
                           pcm[static_cast<std::size_t>(i)] = static_cast<std::int16_t>(
                               12000.0 * std::sin(2.0 * AURORA_K_PI * 440.0 * static_cast<double>(i) /
                                                  static_cast<double>(rate)));
                       }
                       const auto r = src->push(pcm, rate, 1);
                       def_out->set(au::LocalizedString{std::string{"push 0.25s sine: "} + (r.ok() ? "Ok" : "Err") +
                                                        " buffered_frames=" + std::to_string(src->buffered_frames()) +
                                                        " dropped=" + std::to_string(src->dropped_frames()) +
                                                        " conns=" + std::to_string(ctx->connection_count()) +
                                                        " rate=" + std::to_string(ctx->sample_rate()) +
                                                        " ch=" + std::to_string(ctx->channel_count())});
                   }),
            mk_btn("render_block 1024 + RMS",
                   [ctx, src, def_out]() {
                       const int frames = 1024;
                       std::vector<float> buf(static_cast<std::size_t>(frames * ctx->channel_count()), 0.0F);
                       ctx->render_block(buf.data(), frames);
                       double sum = 0.0;
                       for (const float v : buf) {
                           sum += static_cast<double>(v) * static_cast<double>(v);
                       }
                       const double rms = buf.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(buf.size()));
                       def_out->set(au::LocalizedString{"render_block 1024 frames -> RMS=" + std::to_string(rms) +
                                                        " buffered_frames=" + std::to_string(src->buffered_frames()) +
                                                        " dropped=" + std::to_string(src->dropped_frames()) +
                                                        " current_time=" + std::to_string(ctx->current_time())});
                   }),
            mk_btn("set_master_volume 0.5",
                   [ctx, def_out]() {
                       ctx->set_master_volume(0.5F);
                       def_out->set(au::LocalizedString{"master_volume=" + std::to_string(ctx->master_volume())});
                   }),
            mk_btn("clear stream buffer",
                   [src, def_out]() {
                       src->clear();
                       def_out->set(au::LocalizedString{"stream cleared buffered_frames=" +
                                                        std::to_string(src->buffered_frames())});
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
        au::Text{"Graph works even with no sound card: AudioContext defaults to Silent device (render_block manually "
                 "driven)."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - AudioContext topology & lifecycle"));
    props.emplace_back(
        au::Text{"AudioContext is non-copyable/non-movable (unique owner of nodes/edges/device thread); hold it in "
                 "shared_ptr or member. Constructor takes optional device_backend and capture_backend; nullptr uses "
                 "compile-time default or Silent."});
    props.emplace_back(au::Text{
        "connect(src,dst)->Result<void>; disconnect(src,dst)->Result<void> (missing edge -> audio-edge-not-found); "
        "connection_count(). Validates ownership, duplicate edges, cycles (DAG), closed context."});
    props.emplace_back(
        au::Text{"Node factories: create_destination() | create_stream_source(ring_capacity_frames=16384) | "
                 "create_gain() | create_buffer_source() | create_panner() | create_analyser() | "
                 "create_recording_destination() | create_microphone_source()->Result<shared_ptr>"});
    props.emplace_back(au::Text{
        "AudioStreamSourceNode: push(span<const int16_t> pcm, sample_rate, channels), clear(), buffered_frames(), "
        "dropped_frames(); linear-interpolation SRC when sample rate differs from device."});
    props.emplace_back(
        au::Text{"AudioBufferSourceNode: one-shot/loop AudioBuffer{sample_rate, channels, interleaved float samples}; "
                 "valid() checks sample_rate>0, channels 1/2, non-empty multiple."});
    props.emplace_back(
        au::Text{"suspend()->Result | resume() | close(); suspended() | closed(); "
                 "device_state()->AudioDeviceState{Active, Silent}; silent(); sample_rate() | channel_count() | "
                 "current_time(); set_master_volume / master_volume; render_block(float* interleaved, frames)."});
    props.push_back(demo_prop_label("AudioParam automation timeline (schematic)"));
    props.emplace_back(
        au::Text{"value() / set_value(v): immediate intrinsic value (thread-safe atomic); used by volume slider"});
    props.emplace_back(
        au::Text{"set_value_at_time(v, t): step event at context time t (must be non-negative, finite, monotonic "
                 "scheduling order)"});
    props.emplace_back(au::Text{
        "linear_ramp_to_value_at_time(v, t): linear ramp from previous event to value v at time t ->  ___/‾‾‾"});
    props.emplace_back(
        au::Text{"exponential_ramp_to_value_at_time(v, t): exponential ramp; target and previous must be non-zero ->  "
                 "___/⌒⌒ (target 0 invalid)"});
    props.emplace_back(
        au::Text{"set_target_at_time(target, t, time_constant): approaches target with exponential time constant tau "
                 "->  ___/⌒---"});
    props.emplace_back(
        au::Text{"cancel_scheduled_values(): clears scheduled future events; has_automation() reports whether "
                 "automation timeline is active"});
    props.emplace_back(
        au::Text{"Source types: stream source = ring buffer of int16 PCM chunks pushed by app/media/video AudioSink; "
                 "buffer source = whole decoded AudioBuffer scheduled once or looped."});
    {
        auto g2 = ctx->create_gain();
        auto &ap = g2->gain();
        ap.cancel_scheduled_values();
        const double t0 = ctx->current_time();
        (void)ap.set_value_at_time(0.0F, t0 + 0.01);
        (void)ap.linear_ramp_to_value_at_time(0.8F, t0 + 0.5);
        const auto exp_zero = ap.exponential_ramp_to_value_at_time(0.0F, t0 + 1.0);
        const bool has_auto = ap.has_automation();
        const auto exp_ok = ap.exponential_ramp_to_value_at_time(0.01F, t0 + 2.0);
        props.emplace_back(au::Text{"live AudioParam probe: schedule set/linear/exponential -> negative-target-0 ok=" +
                                    std::string{exp_zero.ok() ? "true" : "false"} +
                                    " valid-exp ok=" + std::string{exp_ok.ok() ? "true" : "false"} +
                                    " has_automation=" + std::string{has_auto ? "true" : "false"}});
    }
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label(
        "3 Combinations 1 - synth 440Hz 2s PCM -> stream source -> GainNode -> destination with envelope automation"));
    auto synth_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"synth: idle"});
    auto synth_refresh = [ctx, src, gain, synth_out]() {
        synth_out->set(au::LocalizedString{"buffered_frames=" + std::to_string(src->buffered_frames()) +
                                           " dropped_frames=" + std::to_string(src->dropped_frames()) +
                                           " current_time=" + std::to_string(ctx->current_time()) +
                                           " gain.value=" + std::to_string(gain->gain().value()) + " has_automation=" +
                                           std::string{gain->gain().has_automation() ? "true" : "false"}});
    };
    comb.emplace_back(au::Row{
        mk_btn("play 440Hz sine 2s (push int16 PCM)",
               [ctx, src, gain, synth_refresh]() {
                   const int rate = ctx->sample_rate();
                   const int n = rate * 2;
                   std::vector<std::int16_t> pcm(static_cast<std::size_t>(n));
                   for (int i = 0; i < n; ++i) {
                       pcm[static_cast<std::size_t>(i)] = static_cast<std::int16_t>(
                           14000.0 *
                           std::sin(2.0 * AURORA_K_PI * 440.0 * static_cast<double>(i) / static_cast<double>(rate)));
                   }
                   (void)src->push(pcm, rate, 1);
                   gain->gain().cancel_scheduled_values();
                   gain->gain().set_value(1.0F);
                   synth_refresh();
               }),
        mk_btn("fade preset: set 0(t0) -> linear 0.8(t0+0.5) -> exp 0.01(t0+2.0)",
               [ctx, gain, synth_refresh]() {
                   auto &p = gain->gain();
                   p.cancel_scheduled_values();
                   const double t0 = ctx->current_time();
                   (void)p.set_value_at_time(0.0F, t0);
                   (void)p.linear_ramp_to_value_at_time(0.8F, t0 + 0.5);
                   const auto r = p.exponential_ramp_to_value_at_time(0.01F, t0 + 2.0);
                   (void)r;
                   synth_refresh();
               }),
        mk_btn("cancel_scheduled_values",
               [gain, synth_refresh]() {
                   gain->gain().cancel_scheduled_values();
                   synth_refresh();
               }),
        mk_btn("render 1024 frames + refresh stats",
               [ctx, src, gain, synth_refresh]() {
                   std::vector<float> buf(static_cast<std::size_t>(1024 * ctx->channel_count()), 0.0F);
                   ctx->render_block(buf.data(), 1024);
                   synth_refresh();
               }),
    });
    {
        au::State<double> vol{static_cast<double>(gain->gain().value())};
        comb.emplace_back(au::Row{
            au::Node{
                std::make_shared<au::Slider>(vol, [gain](double v) { gain->gain().set_value(static_cast<float>(v)); })},
            au::Text{"volume slider -> GainNode.gain().set_value(v); exponential_ramp target 0 is invalid: use 0.01 "
                     "then set_value(0) to mute"},
        });
    }
    comb.emplace_back(au::Text{au::TextProps().set_content(*synth_out)});

    // 3.2 RMS offline
    comb.push_back(
        demo_prop_label("3 Combinations 2 - offline render_block RMS proves graph math works without speakers"));
    auto rms_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"RMS: press test"});
    comb.emplace_back(au::Row{
        mk_btn("measure RMS gain=0",
               [ctx, gain, rms_out]() {
                   gain->gain().cancel_scheduled_values();
                   gain->gain().set_value(0.0F);
                   const int frames = 1024;
                   std::vector<float> buf(static_cast<std::size_t>(frames * ctx->channel_count()), 0.0F);
                   ctx->render_block(buf.data(), frames);
                   double sum = 0.0;
                   for (float v : buf) {
                       sum += static_cast<double>(v) * v;
                   }
                   const double rms = std::sqrt(sum / static_cast<double>(buf.size()));
                   rms_out->set(au::LocalizedString{"gain=0 -> RMS=" + std::to_string(rms) + " (approximately 0)"});
               }),
        mk_btn("measure RMS gain=1",
               [ctx, gain, rms_out]() {
                   gain->gain().cancel_scheduled_values();
                   gain->gain().set_value(1.0F);
                   const int frames = 1024;
                   std::vector<float> buf(static_cast<std::size_t>(frames * ctx->channel_count()), 0.0F);
                   ctx->render_block(buf.data(), frames);
                   double sum = 0.0;
                   for (float v : buf) {
                       sum += static_cast<double>(v) * v;
                   }
                   const double rms = std::sqrt(sum / static_cast<double>(buf.size()));
                   rms_out->set(au::LocalizedString{"gain=1 -> RMS=" + std::to_string(rms) +
                                                    " (greater than 0 when stream has samples; push sine above if 0)"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*rms_out)});

    // 3.3 state machine + microphone
    comb.push_back(
        demo_prop_label("3 Combinations 3 - device_state / silent / suspend-resume-close / microphone error"));
    auto state_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"state: ready"});
    auto state_refresh = [ctx, state_out]() {
        state_out->set(au::LocalizedString{
            std::string{"device_state="} + std::string{au::to_string(ctx->device_state())} +
            " silent=" + (ctx->silent() ? "true" : "false") + " suspended=" + (ctx->suspended() ? "true" : "false") +
            " closed=" + (ctx->closed() ? "true" : "false") +
            " connection_count=" + std::to_string(ctx->connection_count())});
    };
    state_refresh();
    comb.emplace_back(au::Row{
        mk_btn("suspend()",
               [ctx, state_refresh]() {
                   (void)ctx->suspend();
                   state_refresh();
               }),
        mk_btn("resume()",
               [ctx, state_refresh]() {
                   (void)ctx->resume();
                   state_refresh();
               }),
        mk_btn("close()",
               [ctx, state_refresh]() {
                   (void)ctx->close();
                   state_refresh();
               }),
        mk_btn("disconnect src->gain (no-op if closed)",
               [ctx, src, gain, state_refresh]() {
                   (void)ctx->disconnect(src, gain);
                   state_refresh();
               }),
        mk_btn("request microphone source",
               [ctx, state_out, state_refresh]() {
                   const auto r = ctx->create_microphone_source();
                   if (r.ok()) {
                       state_out->set(au::LocalizedString{"microphone source created (capture backend available)"});
                   } else {
                       state_out->set(au::LocalizedString{"microphone Err code=" + std::string{r.error().code()} +
                                                          " message=" + r.error().message +
                                                          " (handled without crash)"});
                   }
                   (void)state_refresh;
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*state_out)});
    comb.emplace_back(
        au::Text{"In Silent state (CI / VM without sound card) the graph still builds and render_block advances sample "
                 "clock, discarding device output."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Audio · Aurora Demo", 1040.0F, 1160.0F, "audio");
}
