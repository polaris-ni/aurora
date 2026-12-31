// =============================================================================
// Aurora 组件 Demo 共享基础设施 (examples/demos/demo_common.h)
// -----------------------------------------------------------------------------
// 各组件 demo 通过 #include "demo_common.h" 复用：
//   * namespace pal  —— 统一调色板与排版常量
//   * gap(float)     —— 固定高度间距
//   * Card / BrandBadge / GradientTitle —— 与 showcase 一致的本地复用控件
//   * run_demo(...)  —— 统一窗口启动器（Win32 + 事件派发；非 Windows 回退 PNG）
//   * make_demo_sections / run_sections_demo —— 三段式 demo（1 Default / 2 Properties /
//     3 Linkages）的组装与启动辅助；建窗失败时按节分别量高整幅渲染三张 PNG
//
// 该头为 header-only，每个 demo 为独立可执行文件，故跨 TU 的 inline/static
// 定义不会触发 ODR 问题。
// =============================================================================

#pragma once

#include <aurora/aurora.h>

#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/render/font_engine.h"
#include "aurora/window/window.h"

#ifdef AURORA_BUILD_INSPECTOR_SERVER
// 远程检视 opt-in（随链接注入的 feature 宏裁切）：AURORA_BUILD_INSPECTOR_SERVER=ON 时
// demo 目标链接 aurora_inspector_server，run_demo 可经环境变量选择启动 InspectorServer。
#include <cstdint>
#include <cstdlib>
#include <memory>

#include "aurora/inspector/inspector_server.h"
#endif

namespace au = aurora;

// ---------------------------------------------------------------------------
// 调色板与排版常量
// ---------------------------------------------------------------------------
namespace pal {
constexpr au::Color AURORA_BG{245, 247, 250};
constexpr au::Color AURORA_SURFACE{255, 255, 255};
constexpr au::Color AURORA_BORDER{222, 226, 232};
constexpr au::Color AURORA_PRIMARY{37, 99, 235};
constexpr au::Color AURORA_PRIMARY_SOFT{224, 231, 250};
constexpr au::Color AURORA_ACCENT{236, 72, 153};
constexpr au::Color AURORA_TEXT{17, 24, 39};
constexpr au::Color AURORA_MUTED{107, 114, 128};
constexpr au::Color AURORA_OK{22, 163, 74};
constexpr au::Color AURORA_WARN{217, 119, 6};
constexpr au::Color AURORA_DANGER{220, 38, 38};
constexpr float AURORA_RADIUS = 14.0F;
constexpr float AURORA_GUTTER = 16.0F;
}  // namespace pal

// 固定高度间距（Spacer 只吸收剩余空间，这里用空 Text 加 height 修饰实现）
[[maybe_unused]] static auto gap(float h) -> au::Node {
    au::Text t{" "};
    t.set_modifier(au::Modifier{}.height(h));
    return t;
}

// ---------------------------------------------------------------------------
// 卡片容器：继承 Column（获得 on_layout），用修饰画背景/边框/内边距
// ---------------------------------------------------------------------------
class Card : public au::Column {
  public:
    explicit Card(au::Node child, au::Color fill = pal::AURORA_SURFACE) : Column({std::move(child)}) { decorate(fill); }

    /// @brief 便捷构造：扁平罗列子项（Card{ a, b, c }），免写 Node{} 包裹。
    Card(std::initializer_list<au::Node> kids, au::Color fill = pal::AURORA_SURFACE) : Column{kids} { decorate(fill); }

    [[nodiscard]] auto type_name() const -> const char * override { return "Card"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override { return describe_static(); }

  private:
    void decorate(au::Color fill) {
        this->set_modifier(au::Modifier{}.padding(14.0F).background(fill).border(1.0F, pal::AURORA_BORDER));
    }
};

// ---------------------------------------------------------------------------
// 品牌徽章（纯绘制叶控件）
// ---------------------------------------------------------------------------
class BrandBadge : public au::LeafWidget {
  public:
    BrandBadge(std::string label, au::Color color) : label_(std::move(label)), color_(color) {}

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "BrandBadge"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "BrandBadge", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        const float w = std::min<float>(c.max.width, 220.0F);
        return c.constrain(au::Size{.width = w, .height = 52.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext & /*ctx*/) override {
        p.fill_rect(bounds, color_);
        const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = 20.0F});
        const float tx = bounds.origin.x + 16.0F;
        const float ty = bounds.origin.y + ((bounds.size.height - th) * 0.5F);
        p.draw_text(au::Rect{.origin = au::Point{.x = tx, .y = ty},
                             .size = au::Size{.width = bounds.size.width - 32.0F, .height = th}},
                    label_, au::Font{.size_pt = 20.0F}, au::Color{255, 255, 255});
    }

  private:
    std::string label_;
    au::Color color_;
};

// ---------------------------------------------------------------------------
// 渐变标题（纯绘制叶控件）
// ---------------------------------------------------------------------------
class GradientTitle : public au::LeafWidget {
  public:
    explicit GradientTitle(std::string t, float size = 34.0F) : text_(std::move(t)), size_(size) {
        // 纯展示标题：自定义叶控件默认参与 Tab 序（Widget::wants_focus() 基类返回 true），故宿主侧显式让位。
        set_focusable(false);
    }

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "GradientTitle"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "GradientTitle", .children_policy = "none"};
    }

  protected:
    // 文字真实行高：必须走 FontEngine（FreeType 字形度量），与 on_paint 里 draw_text 用的是同一套字形，
    // 否则盒高（渐变背景高度）会和实际渲染出的字形高度对不上。
    [[nodiscard]] auto text_height() const -> float {
        return aurora::render::FontEngine::measure_height(au::Font{.size_pt = size_});
    }

    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        // 标题横幅语义：宽度撑满容器可用宽度，高度恒等于文字真实行高（绝不撑满高度）。
        //   - 高度 == 文字真实行高（text_height()）：on_paint 里渐变背景用 bounds.size.height、
        //     文字用 text_height() 居中绘制，二者必须同源才严格同高。
        //   - 宽度：窗口/Column 下 c.max.width 有限 → 撑满整行；Row 等场景下无限 → 回退 520。
        // 单轴有界性一律走 has_finite_width()（避免两轴 is_finite() 被无界高度连带，也避免手写
        // != inf 漏判 NaN）。
        const float th = text_height();
        const float w = c.max.has_finite_width() ? c.max.width : 520.0F;
        return c.constrain(au::Size{.width = w, .height = th});
    }

    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext & /*ctx*/) override {
        constexpr int bands = 24;
        const float bw = bounds.size.width / bands;
        for (int i = 0; i < bands; ++i) {
            const float t = static_cast<float>(i) / (bands - 1);
            const au::Color c{static_cast<uint8_t>(37 + ((236 - 37) * t)), static_cast<uint8_t>(99 + ((72 - 99) * t)),
                              static_cast<uint8_t>(235 + ((153 - 235) * t))};
            p.fill_rect(
                au::Rect{.origin = au::Point{.x = bounds.origin.x + (static_cast<float>(i) * bw), .y = bounds.origin.y},
                         .size = au::Size{.width = bw + 1.0F, .height = bounds.size.height}},
                c);
        }
        const float th = text_height();
        const float tx = bounds.origin.x + 6.0F;
        const float ty = bounds.origin.y + ((bounds.size.height - th) * 0.5F);
        p.draw_text(au::Rect{.origin = au::Point{.x = tx, .y = ty},
                             .size = au::Size{.width = bounds.size.width - 12.0F, .height = th}},
                    text_, au::Font{.size_pt = size_}, au::Color{255, 255, 255});
    }

  private:
    std::string text_;
    float size_;
};

// ---------------------------------------------------------------------------
// 远程检视 opt-in（同一口径供「不经 run_demo」的载体复用）
// ---------------------------------------------------------------------------
#ifdef AURORA_BUILD_INSPECTOR_SERVER
/// @brief 设了 `AURORA_INSPECTOR_PORT` 即在回环端口起 InspectorServer，未设/起不来返回 nullptr。
/// @param get_root   取当前 UI 树根（HTTP 工作线程内调用，实现方须自证安全——稳定根最安全）。
/// @param get_surface 可选，取后端 Surface（`"/api/debug/*"` 与截图端点需要）。
/// @param get_windows 可选，枚举窗口 id（多窗口载体用，注册后 `/api/windows` 与 `?window=` 可用）。
/// @param get_window_root 可选，按窗口 id 取该窗树根（无效 id 返回空 Node）。
/// @note 端口解析与客户端侧同口径：值须全串十进制 1..65535，脏值回落默认 6280（BUILD_OPTIONS.md §5）。
inline auto start_demo_inspector(std::function<au::Node()> get_root,
                                 std::function<au::Surface *()> get_surface = nullptr,
                                 std::function<std::vector<std::uint32_t>()> get_windows = nullptr,
                                 std::function<au::Node(std::uint32_t)> get_window_root = nullptr)
    -> std::unique_ptr<au::InspectorServer> {
    const char *port_env = std::getenv("AURORA_INSPECTOR_PORT");
    if (port_env == nullptr || *port_env == '\0') {
        return nullptr;  // 未 opt-in：demo 默认安静
    }
    std::uint16_t port = 6280;  // 与 InspectorServer::start() 默认值一致
    char *end = nullptr;
    const long long parsed = std::strtoll(port_env, &end, 10);
    if (end != nullptr && *end == '\0' && parsed >= 1 && parsed <= 65535) {
        port = static_cast<std::uint16_t>(parsed);
    }
    auto server = std::make_unique<au::InspectorServer>(std::move(get_root));
    if (get_surface) {
        server->set_surface_getter(std::move(get_surface));
    }
    if (get_windows) {
        server->set_window_ids_getter(std::move(get_windows));
    }
    if (get_window_root) {
        server->set_window_tree_getter(std::move(get_window_root));
    }
    if (!server->start(port)) {
        AURORA_LOG_ERROR("demo", "[demo] inspector server failed to start on port ", port);
        return nullptr;
    }
    AURORA_LOG_INFO("demo", "[demo] inspector server listening on 127.0.0.1:", port);
    return server;
}
#endif

// ---------------------------------------------------------------------------
// 统一窗口启动器：构建 UI 树并打开真实平台窗口（事件经 EventDispatcher 派发）。
// 后端由 create_native_window 按平台自动选择（Win32/X11/Cocoa/GLFW）；无真实后端或窗口
// 创建失败则回退无头 PNG 渲染，保证各 demo 均可编译可验证。
// 返回 0 表示正常结束。
// ---------------------------------------------------------------------------
inline auto run_demo(const au::Node &root, const std::string &title, float w, float h,
                     std::function<void()> on_ready = nullptr) -> int {
    au::enable_dpi_awareness();  // 必须在 AllocConsole/建窗前，否则 DPI 感知失败（scale=1.0，高分屏发虚）
    au::init_console();  // 最早设置 UTF-8 控制台代码页，避免中文乱码

    au::WindowOptions wopts;
    wopts.size = au::Size{.width = w, .height = h};
    wopts.title = title;

    auto win_res = au::create_native_window(wopts);
    if (!win_res) {
        AURORA_LOG_ERROR("demo", "[run_demo] window creation failed: ", win_res.error().message,
                         ", falling back to headless render");
        std::error_code ec;
        std::filesystem::create_directories("build", ec);
        au::Scene scene{root};
        auto r = scene.render_to_png(("build/" + title + ".png").c_str(), static_cast<int>(w), static_cast<int>(h));
        if (r) {
            AURORA_LOG_INFO("demo", "[run_demo] rendered build/", title, ".png");
        } else {
            AURORA_LOG_ERROR("demo", "[run_demo] headless render failed: ", r.error().message);
        }
        return r ? 0 : -1;
    }

    auto win = std::move(win_res.value());

    // `Window` 不再自带帧循环。统一交 `Application` 驱动——它接管事件派发、焦点管理、
    // 帧序（tick/动画/调度/呈现）与跨线程回投排空，静态 demo 空闲时经 wait_events 深睡、CPU 趋近 0。
    au::Application app{au::Scene{root}, std::move(win), wopts};
    if (on_ready) {
        // 首帧值班后一次性回调：`async` / `Resource::from()` 的发起要捕获 MainQueue 世代号，
        // 在 main 里（值班循环起来之前）发起会被发起闸门判为编程错误并硬失败。
        app.set_on_frame([cb = std::move(on_ready)]() mutable -> void {
            if (!cb) {
                return;
            }
            auto one_shot = std::move(cb);
            cb = nullptr;
            one_shot();
        });
    }
#ifdef AURORA_BUILD_INSPECTOR_SERVER
    // 远程检视 opt-in：设置 AURORA_INSPECTOR_PORT 环境变量即随 demo 启动 InspectorServer，
    // 供 aurora_e2e_client / aurora_mcp 经回环 REST 驱动本窗口；未设置则不启动（demo 默认安静）。
    // 端口解析与回调接线统一走 `start_demo_inspector`（自建 Application 的载体同源复用）。
    auto inspector = start_demo_inspector([&root]() -> au::Node { return au::Node{root}; },
                                          [&app]() -> au::Surface * { return &app.window()->surface(); });
#endif

    AURORA_LOG_INFO("demo", "[run_demo] window shown: ", title, "(close window to exit)");
    app.run();
    return 0;
}

// ---------------------------------------------------------------------------
// 三段式 demo 共享辅助（1 Default / 2 Properties / 3 Linkages）
//   * demo_section_title / demo_prop_label —— 节标题与属性样件小标签
//   * demo_group / demo_prop_specimen / demo_prop_pair —— 最小分组容器与样件（回落双例并排）
//   * demo_section_block —— 节标题 + Card 的一节分组块
//   * make_demo_sections —— 三段组装为 Scroll 包裹的可滚动页面
//   * run_sections_demo   —— 三段式窗口启动器；建窗失败时按节分别量高并整幅渲染 PNG
// ---------------------------------------------------------------------------

// 节标题：三段统一 ASCII 文案（1 Default / 2 Properties / 3 Linkages），固定用 pal::AURORA_PRIMARY 主色。
inline auto demo_section_title(const std::string &text) -> au::Node {
    return au::Text{au::TextProps()
                        .set_content(au::LocalizedString{text})
                        .set_font_size(20.0F)
                        .set_font_weight(au::FontWeight::Bold)
                        .set_color(pal::AURORA_PRIMARY)};
}

// 属性样件小标签：格式 <prop_name>: <value_or_case>；前置依赖写 with <prereq>。
inline auto demo_prop_label(const std::string &text) -> au::Node {
    return au::Text{
        au::TextProps().set_content(au::LocalizedString{text}).set_font_size(12.0F).set_color(pal::AURORA_MUTED)};
}

// 最小分组容器：竖向排列子节点并按 spacing 设置相邻间距。
// 外层 Row 隔离 Scroll 传给内容页的紧宽约束：Flex 测量会把父级 min 交叉轴宽度传给子项，
// 直接暴露裸 Column 会让单列里的 Button 等撑满整行；经 Row 的主轴（min=0）测量后恢复按内容宽收紧。
inline auto demo_group(std::vector<au::Node> children, float spacing = 8.0F) -> au::Node {
    au::Column column{std::move(children)};
    column.set_gap(spacing);
    return au::Node{au::Row{std::move(column)}};
}

// 属性样件：属性标签 + 样件控件。
inline auto demo_prop_specimen(const std::string &label, au::Node node) -> au::Node {
    return demo_group({demo_prop_label(label), std::move(node)}, 4.0F);
}

// 回落双例并排：属性标签 + inherited（未表态，走回落）与 explicit（显式设置）左右并排。
inline auto demo_prop_pair(const std::string &label, au::Node inherited, au::Node explicit_node) -> au::Node {
    au::Row row{
        demo_prop_specimen("inherited", std::move(inherited)),
        demo_prop_specimen("explicit", std::move(explicit_node)),
    };
    row.set_gap(16.0F);
    return demo_group({demo_prop_label(label), au::Node{std::move(row)}}, 4.0F);
}

// 一枚带底色的文字色块：供布局/样式类 demo 快速构造可辨识子项。
inline auto demo_tile(const std::string &label, au::Color bg, float w = 54.0F, float h = 22.0F,
                      au::Color fg = au::Color{255, 255, 255}, float font_pt = 12.0F) -> au::Node {
    au::Text t{au::TextProps().set_content(au::LocalizedString{label}).set_font_size(font_pt).set_color(fg)};
    t.set_modifier(au::Modifier{}.width(w).height(h).background(bg));
    return t;
}

// 固定尺寸画框：给布局样件提供有限宽高约束并显示浅灰边框，便于肉眼核对对齐/尺寸。
class DemoFrame : public au::SingleChild {
  public:
    DemoFrame(au::Node child, float w, float h, au::Color bg = au::Color{248, 250, 252})
        : SingleChild(std::move(child)), w_(w), h_(h), bg_(bg) {
        set_focusable(false);
    }
    [[nodiscard]] auto type_name() const -> const char * override { return "DemoFrame"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "DemoFrame", .children_policy = "single"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        if (child_) {
            au::Constraints inner;
            inner.min = au::Size{.width = 0.0F, .height = 0.0F};
            inner.max = au::Size{.width = w_, .height = h_};
            child_.widget().layout(inner, ctx);
        }
        return c.constrain(au::Size{.width = w_, .height = h_});
    }
    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext &ctx) override {
        p.fill_rect(bounds, bg_);
        const au::Color border{203, 213, 225};
        p.fill_rect(au::Rect{.origin = bounds.origin, .size = au::Size{.width = bounds.size.width, .height = 1.0F}},
                    border);
        p.fill_rect(
            au::Rect{.origin = au::Point{.x = bounds.origin.x, .y = bounds.origin.y + bounds.size.height - 1.0F},
                     .size = au::Size{.width = bounds.size.width, .height = 1.0F}},
            border);
        p.fill_rect(au::Rect{.origin = bounds.origin, .size = au::Size{.width = 1.0F, .height = bounds.size.height}},
                    border);
        p.fill_rect(au::Rect{.origin = au::Point{.x = bounds.origin.x + bounds.size.width - 1.0F, .y = bounds.origin.y},
                             .size = au::Size{.width = 1.0F, .height = bounds.size.height}},
                    border);
        au::SingleChild::on_paint(p, bounds, ctx);
    }

  private:
    float w_;
    float h_;
    au::Color bg_;
};

inline auto demo_frame(au::Node child, float w, float h, au::Color bg = au::Color{248, 250, 252}) -> au::Node {
    return au::Node{std::make_shared<DemoFrame>(std::move(child), w, h, bg)};
}

// 一节分组块：节标题 + 分组卡片 Card（Card 自带 padding 14 与边框），整块横向撑满。
inline auto demo_section_block(const std::string &title, au::Node body) -> au::Node {
    au::Column block{demo_section_title(title), Card{std::move(body)}};
    block.set_gap(6.0F);
    block.set_cross_axis_alignment(au::CrossAxisAlignment::Stretch);
    return au::Node{std::move(block)};
}

// 无头渲染单节：先按 width 量高（高度不限），再以测得高度整幅渲染成 PNG（不放进 Scroll 截断）。
inline auto demo_render_section_png(au::Node section, float width, const std::string &path) -> au::Result<bool> {
    constexpr au::BuildContext ctx;
    section->mount(ctx);
    au::Constraints constraints;
    constraints.min = au::Size{.width = 0.0F, .height = 0.0F};
    constraints.max = au::Size{.width = width, .height = std::numeric_limits<float>::infinity()};
    section->layout(constraints, ctx);
    const float measured = section->size().height;
    const float safe_height = (std::isfinite(measured) && measured > 0.0F) ? measured : 1.0F;
    const int canvas_w = std::max(1, static_cast<int>(width));
    const int canvas_h = std::max(1, static_cast<int>(std::ceil(safe_height)));
    au::Scene scene{std::move(section)};
    return scene.render_to_png(path.c_str(), canvas_w, canvas_h, pal::AURORA_BG);
}

// 三段组装：每节 = 节标题 + Card；三节以 16dp 间距竖排，外层 Scroll 承载超出一屏的内容。
inline auto make_demo_sections(au::Node default_node, au::Node props_node, au::Node linkages_node) -> au::Node {
    au::Column page{
        demo_section_block("1 Default", std::move(default_node)),   gap(16.0F),
        demo_section_block("2 Properties", std::move(props_node)),  gap(16.0F),
        demo_section_block("3 Linkages", std::move(linkages_node)),
    };
    page.set_cross_axis_alignment(au::CrossAxisAlignment::Stretch);
    return au::Node{au::Scroll{std::move(page)}};
}

// 三段式窗口启动器：交互态流程与 run_demo 一致（Application 驱动 + 逐字一致的启动日志 +
// InspectorServer opt-in）；建窗失败时对三节分别量高整幅渲染到 build/<slug>_default.png、
// build/<slug>_properties.png、build/<slug>_linkages.png。slug 用小写 ASCII（如 button）。
inline auto run_sections_demo(au::Node default_node, au::Node props_node, au::Node linkages_node,
                              const std::string &title, float w, float h, const std::string &slug,
                              std::function<void()> on_ready = nullptr) -> int {
    au::enable_dpi_awareness();  // 必须在 AllocConsole/建窗前，否则 DPI 感知失败（scale=1.0，高分屏发虚）
    au::init_console();  // 最早设置 UTF-8 控制台代码页，避免中文乱码

    au::WindowOptions wopts;
    wopts.size = au::Size{.width = w, .height = h};
    wopts.title = title;

    auto win_res = au::create_native_window(wopts);
    if (!win_res) {
        AURORA_LOG_ERROR("demo", "[run_demo] window creation failed: ", win_res.error().message,
                         ", falling back to headless render");
        std::error_code ec;
        std::filesystem::create_directories("build", ec);
        bool ok = true;
        const auto render_section = [&slug, &ok, w](const char *heading, const char *suffix, au::Node body) -> void {
            const std::string file = slug + "_" + suffix + ".png";
            au::Node section = demo_section_block(heading, std::move(body));
            auto rendered = demo_render_section_png(std::move(section), w, "build/" + file);
            if (rendered) {
                AURORA_LOG_INFO("demo", "[run_demo] rendered build/", file);
            } else {
                AURORA_LOG_ERROR("demo", "[run_demo] headless render failed: ", rendered.error().message);
                ok = false;
            }
        };
        render_section("1 Default", "default", std::move(default_node));
        render_section("2 Properties", "properties", std::move(props_node));
        render_section("3 Linkages", "linkages", std::move(linkages_node));
        return ok ? 0 : -1;
    }

    au::Node root = make_demo_sections(std::move(default_node), std::move(props_node), std::move(linkages_node));
    auto win = std::move(win_res.value());

    au::Application app{au::Scene{root}, std::move(win), wopts};
    if (on_ready) {
        app.set_on_frame([cb = std::move(on_ready)]() mutable -> void {
            if (!cb) {
                return;
            }
            auto one_shot = std::move(cb);
            cb = nullptr;
            one_shot();
        });
    }
#ifdef AURORA_BUILD_INSPECTOR_SERVER
    auto inspector = start_demo_inspector([&root]() -> au::Node { return au::Node{root}; },
                                          [&app]() -> au::Surface * { return &app.window()->surface(); });
#endif

    AURORA_LOG_INFO("demo", "[run_demo] window shown: ", title, "(close window to exit)");
    app.run();
    return 0;
}
