// =============================================================================
// TUI 终端后端 Demo (examples/demos/demo_tui.cpp)
// -----------------------------------------------------------------------------
// 把同一份组件树投影到终端：语义单元格渲染 + ANSI 差分刷新。
// Ctrl+C 退出并恢复终端原模式；终端 resize 后下一帧自动重排。
// 未开启 AURORA_BACKEND_TUI 时只打印一条提示，保证 OFF 构建可编译。
// =============================================================================

#include "aurora/window/tui_surface.h"
#include "demo_common.h"

#ifdef AURORA_BACKEND_TUI

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::init_console();

    // 关闭鼠标上报：保留终端原生拖选/复制（启用 SGR 鼠标后，拖动会被应用截获）。
    au::TuiSurface::Options options;
    options.enable_mouse = false;
    auto created = au::TuiSurface::create(options);
    if (!created) {
        AURORA_LOG_ERROR("demo", "[demo_tui] TUI surface creation failed: ", created.error().message);
        return 1;
    }

    au::Node root = au::Column{
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Aurora TUI backend"})
                     .set_font_size(22.0F)
                     .set_font_weight(au::FontWeight::Bold)
                     .set_color(pal::AURORA_PRIMARY)},
        gap(12),
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Semantic cell grid rendered from the same declarative tree."})
                     .set_font_size(16.0F)
                     .set_color(pal::AURORA_TEXT)},
        gap(8),
        au::Text{au::TextProps()
                     .set_content(au::LocalizedString{"Press Ctrl+C to quit; resize the terminal to see reflow."})
                     .set_font_size(14.0F)
                     .set_color(pal::AURORA_MUTED)},
    };

    au::WindowOptions wopts;
    wopts.title = "Aurora TUI Demo";
    wopts.size = au::Size{.width = 640.0F, .height = 480.0F};

    au::Application app{au::Scene{std::move(root)}, std::move(created.value()), wopts};
    app.run();
    return 0;
}

#else

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    AURORA_LOG_WARN("demo", "[demo_tui] AURORA_BACKEND_TUI is OFF; rebuild with -DAURORA_BACKEND_TUI=ON");
    return 0;
}

#endif  // AURORA_BACKEND_TUI
