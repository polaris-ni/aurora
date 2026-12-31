// OS 级全局热键 demo：注册 / 注销 / 命中计数。
//
// 真实实现（Windows `RegisterHotKey` + 隐藏消息窗口接 `WM_HOTKEY`）仅在
// `AURORA_PLATFORM_WINDOWS` 下生效，其余平台 `OsHotkeyRegistry::enabled()` 为 false、
// `add()` 返回 OsHotkeyRegisterFailed，界面上回显这条失败原因——降级是可见的，不是静默 no-op。
//
// 命中不就地回调：`WM_HOTKEY` 到达时只把 ID 入队，帧循环里的 `drain_pending()` 才执行动作，
// 故回调里改状态（本 demo 即自增计数 + 回显）不会在消息泵中途打乱布局与绘制。
#include <functional>
#include <memory>
#include <string>

#include "aurora/app/os_hotkey.h"
#include "demo_common.h"

namespace {

/// @brief 生成一个点击即执行 fn 的按钮节点（免写 Node{} 包裹）。
auto action_button(const char *label, std::function<void()> fn) -> au::Node {
    au::Button button{au::ButtonProps().set_label(label)};
    button.on_click = std::move(fn);
    return au::Node{std::move(button)};
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::enable_dpi_awareness();  // 必须在建窗前，否则 DPI 感知失败（scale=1.0，高分屏发虚）
    au::init_console();

    au::WindowOptions opts;
    opts.size = au::Size{.width = 560.0F, .height = 400.0F};
    opts.title = "OS hotkey · Aurora Demo";
    auto win_res = au::create_native_window(opts);
    if (!win_res) {
        AURORA_LOG_ERROR("demo", "[hotkey] window creation failed: ", win_res.error().message);
        return -1;
    }
    au::Application app{au::Scene{au::Column{}}, std::move(win_res.value()), opts};

    // 三条回显：平台支持位 / 最近一次操作结果 / 命中次数。
    auto status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"(idle)"});
    auto hits = std::make_shared<au::State<int>>(0);
    auto hits_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"hits = 0"});

    au::OsHotkeyRegistry hotkeys;
    au::OsHotkeyHandle registered{};

    auto log_status = [&status](const std::string &text) -> void {
        status->set(au::LocalizedString{text});
        AURORA_LOG_INFO("demo", "[hotkey] ", text);
    };
    auto refresh_hits = [&hits, &hits_text](int next) -> void {
        hits->set(next);
        hits_text->set(au::LocalizedString{"hits = " + std::to_string(next)});
    };

    log_status(au::OsHotkeyRegistry::enabled() ? "backend available; press Register to grab Ctrl+Shift+K"
                                               : "no OS global hotkey backend on this platform");

    // 帧循环里排空：命中在这里才转成状态变更，不在窗口过程内执行。
    app.set_on_frame([&hotkeys, &hits, &refresh_hits, &log_status]() -> void {
        const std::size_t fired = hotkeys.drain_pending();
        if (fired == 0U) {
            return;
        }
        refresh_hits(hits->get() + static_cast<int>(fired));
        log_status("hotkey triggered");
    });

    au::OsHotkeyRegistry hotkeys2;
    auto opt_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"hotkey options: press a button"});

    au::Node original_root = au::Column({
        GradientTitle{"OS hotkey"},
        gap(8),
        au::Text{au::TextProps().set_content(*status)},
        gap(8),
        au::Text{au::TextProps().set_content(*hits_text)},
        gap(12),
        action_button("Register Ctrl+Shift+K",
                      [&hotkeys, &registered, &log_status]() -> void {
                          if (registered != au::OsHotkeyHandle{}) {
                              log_status("already registered; unregister first");
                              return;
                          }
                          auto res = hotkeys.add(
                              au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Shift, au::KeyCode::K},
                              []() -> void {});
                          if (!res) {
                              log_status("register failed: " + res.error().message);
                              return;
                          }
                          registered = res.value();
                          log_status("registered; switch focus away and press Ctrl+Shift+K");
                      }),
        gap(8),
        action_button("Unregister",
                      [&hotkeys, &registered, &log_status]() -> void {
                          if (!hotkeys.remove(registered)) {
                              log_status("nothing to unregister");
                              return;
                          }
                          registered = au::OsHotkeyHandle{};
                          log_status("unregistered");
                      }),
        gap(12),
        au::Text{"Focus another window and press the combination: the hit is queued by the "
                 "message pump and drained once per frame."},
        gap(8),
        au::Text{"Unregister on exit is automatic: the registry releases every OS hotkey in "
                 "its destructor."},
    });

    au::Node extras = au::Column({
        gap(16),
        demo_prop_label("2 Options - OsHotkeyRegistry (app/os_hotkey.h) parameters"),
        au::Text{"KeyCombo{ModifierKey modifiers, KeyCode key}: ModifierKey flags None, Shift, Control, Alt, Meta, "
                 "NumLock combined with operator|. KeyCode letters (K..), function keys (F1..F12), etc.; Unknown key "
                 "or missing modifiers rejected with ErrorCode::OsHotkeyRegisterFailed."},
        au::Text{"OsHotkeyHandle{uint32 id}: default id==0 is invalid; valid ids start at 1, compare via !=/==; "
                 "remove(Handle) returns true only if that registry released it; clear() removes all; count() reports "
                 "registered count; drain_pending() runs queued actions per frame and returns count executed."},
        au::Row{
            action_button("enabled() precheck + registry count",
                          [&hotkeys2, opt_out]() {
                              opt_out->set(
                                  au::LocalizedString{std::string{"OsHotkeyRegistry::enabled()="} +
                                                      (au::OsHotkeyRegistry::enabled() ? "true" : "false") +
                                                      "; second registry count=" + std::to_string(hotkeys2.count())});
                          }),
            action_button("add Ctrl+Alt+J in second registry",
                          [&hotkeys2, opt_out]() {
                              auto res = hotkeys2.add(
                                  au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Alt, au::KeyCode::J},
                                  []() -> void {});
                              if (!res) {
                                  opt_out->set(au::LocalizedString{
                                      "add failed: code=" + std::string{res.error().code()} +
                                      " detail=" + res.error().message + " count=" + std::to_string(hotkeys2.count())});
                                  return;
                              }
                              const au::OsHotkeyHandle h = res.value();
                              opt_out->set(au::LocalizedString{
                                  std::string{"add Ok handle valid="} + (h != au::OsHotkeyHandle{} ? "true" : "false") +
                                  " id=" + std::to_string(h.id) + " count=" + std::to_string(hotkeys2.count())});
                          }),
            action_button(
                "duplicate add (expect failure)",
                [&hotkeys2, opt_out]() {
                    auto res = hotkeys2.add(
                        au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Alt, au::KeyCode::J}, []() -> void {});
                    opt_out->set(au::LocalizedString{res.ok() ? "duplicate unexpectedly Ok"
                                                              : "duplicate rejected: " + res.error().message +
                                                                    " count=" + std::to_string(hotkeys2.count())});
                }),
            action_button("clear second registry",
                          [&hotkeys2, opt_out]() {
                              hotkeys2.clear();
                              opt_out->set(
                                  au::LocalizedString{"hotkeys2.clear() -> count=" + std::to_string(hotkeys2.count())});
                          }),
        },
        au::Row{
            action_button(
                "F-key combo: Ctrl+F2",
                [&hotkeys2, opt_out]() {
                    auto res = hotkeys2.add(au::KeyCombo{au::ModifierKey::Control, au::KeyCode::F2}, []() -> void {});
                    opt_out->set(au::LocalizedString{res.ok() ? "Ctrl+F2 add Ok id=" + std::to_string(res.value().id) +
                                                                    " count=" + std::to_string(hotkeys2.count())
                                                              : "Ctrl+F2 add failed: " + res.error().message});
                }),
            action_button(
                "scoped registry RAII auto-release",
                [opt_out]() {
                    std::size_t before = 0;
                    {
                        au::OsHotkeyRegistry scope_reg;
                        before = scope_reg.count();
                        const auto r = scope_reg.add(
                            au::KeyCombo{au::ModifierKey::Control | au::ModifierKey::Shift, au::KeyCode::F9},
                            []() -> void {});
                        opt_out->set(au::LocalizedString{std::string{"scoped registry add="} +
                                                         (r.ok() ? "Ok" : "failed (backend unsupported/unavailable)") +
                                                         " count_before_destroy=" + std::to_string(scope_reg.count())});
                    }
                    opt_out->set(au::LocalizedString{"scoped registry destroyed -> OS hotkey auto-released (before=" +
                                                     std::to_string(before) + "), main registry unaffected"});
                }),
        },
        au::Text{au::TextProps().set_content(*opt_out)},
        demo_prop_label("3 Combinations - custom combo registration + failure handling"),
        au::Text{"Combination: enabled() precheck -> add custom KeyCombo (Control+Alt+J / Ctrl+F2) -> inspect handle "
                 "validity and count -> duplicate add demonstrates deterministic OsHotkeyRegisterFailed -> clear() "
                 "releases all; separate scoped OsHotkeyRegistry destroys and auto-releases via RAII. "
                 "Disabled/unsupported backend reports failure in status instead of silently succeeding."},
    });

    au::Node root = au::Scroll{au::Column{std::move(original_root), std::move(extras)}};
    app.scene().root_node() = std::move(root);
    app.focus().set_root(&app.scene().root());

    AURORA_LOG_INFO("demo", "[hotkey] window shown; hotkey backend enabled=", hotkeys.enabled());
    app.run();
    return 0;
}
