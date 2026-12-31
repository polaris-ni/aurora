// Chip 控件 demo（三段式）：
//   1 Default    —— 默认 Chip 标签与带文字头像的基础样件。
//   2 Properties —— label / avatar / background / text_color / delete_color / font_size / corner_radius
//                   逐项样件（含回落双例与图标头像对照）。
//   3 Linkages   —— 文本头像 / 图标头像 / 空头像互斥切换与紧凑徽章形态；
//                   corner_radius=-1 胶囊 / 显式圆角 × ThemeProvider 明暗切换；
//                   过滤器 Chip 组 × on_delete × State<vector<string>> 真删除与重排。
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

/// 以只含 `<rect>` 的最小 SVG 描述一枚图标（内置 SVG 子集光栅器支持）。
auto svg_from_rects(int size, const std::vector<std::array<int, 4>> &rects) -> std::vector<std::uint8_t> {
    std::string s = R"(<svg xmlns="http://www.w3.org/2000/svg" width=")" + std::to_string(size) + R"(" height=")" +
                    std::to_string(size) + R"(">)";
    for (const auto &r : rects) {
        s += R"(<rect x=")" + std::to_string(r[0]) + R"(" y=")" + std::to_string(r[1]) + R"(" width=")" +
             std::to_string(r[2]) + R"(" height=")" + std::to_string(r[3]) + R"(" fill="#FFFFFF"/>)";
    }
    s += "</svg>";
    return {s.begin(), s.end()};
}

auto tag_icon() -> au::icon::IconData {
    return au::icon::IconData::svg(svg_from_rects(32, {{12, 4, 8, 24}, {4, 12, 24, 8}}), "chip.plus");
}

/// 由 `State<vector<string>>` 驱动的换行 Chip 容器：数据变化时重建子树，剩余项自动补齐空位。
class ChipFlow : public au::Container {
  public:
    using ItemBuilder = std::function<au::Node(const std::string &, int)>;

    ChipFlow(au::State<std::vector<std::string>> items, ItemBuilder builder)
        : items_(std::move(items)), builder_(std::move(builder)) {}

    [[nodiscard]] auto type_name() const -> const char * override { return "ChipFlow"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "ChipFlow", .children_policy = "multiple"};
    }
    auto collect_signals(au::StateSink &out) -> void override { out.push(items_); }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext &ctx) -> au::Size override {
        rebuild_if_needed();
        for (au::Node &child : children_) {
            child.widget().set_layout_parent(this);
        }
        constexpr float gap = 8.0F;
        const float limit = c.max.width;
        float x = 0.0F;
        float y = 0.0F;
        float row_h = 0.0F;
        float max_row_w = 0.0F;
        for (au::Node &child : children_) {
            const au::Size s = child.widget().layout(c, ctx);
            if (x > 0.0F && (x + s.width) > limit) {
                max_row_w = std::max(max_row_w, x - gap);
                y += row_h + gap;
                x = 0.0F;
                row_h = 0.0F;
            }
            child.set_bounds(au::Rect{.origin = au::Point{.x = x, .y = y}, .size = s});
            x += s.width + gap;
            row_h = std::max(row_h, s.height);
        }
        max_row_w = std::max(max_row_w, x > 0.0F ? x - gap : 0.0F);
        return c.constrain(au::Size{.width = max_row_w, .height = y + row_h});
    }

  private:
    auto rebuild_if_needed() -> void {
        if (!builder_) {
            return;
        }
        const std::vector<std::string> &data = items_.get();
        if (built_ && data == last_items_) {
            return;
        }
        std::vector<au::Node> kids;
        kids.reserve(data.size());
        for (std::size_t i = 0; i < data.size(); ++i) {
            kids.push_back(builder_(data[i], static_cast<int>(i)));
        }
        children_ = std::move(kids);
        last_items_ = data;
        built_ = true;
    }

    au::State<std::vector<std::string>> items_;
    ItemBuilder builder_;
    std::vector<std::string> last_items_;
    bool built_ = false;
};

auto format_list(const std::vector<std::string> &items) -> std::string {
    if (items.empty()) {
        return "(empty)";
    }
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += items[i];
    }
    return out;
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Chip default_chip{"Tag"};
    au::Chip avatar_chip{"Label"};
    avatar_chip.set_avatar("A");
    au::Row default_row{std::vector<au::Node>{std::move(default_chip), std::move(avatar_chip)},
                        au::RowProps().set_gap(12.0F)};
    au::Node default_body = au::Column{
        GradientTitle{"Chip widget"},
        gap(12),
        std::move(default_row),
    };

    // =================== 2 Properties ===================
    const auto make_row = [](std::vector<au::Node> kids, float spacing = 12.0F) -> au::Node {
        au::Row row{std::move(kids)};
        row.set_gap(spacing);
        return row;
    };
    const auto make_chip = [](const std::string &label, auto &&configure) -> au::Node {
        au::Chip widget{label};
        configure(widget);
        return au::Node{std::move(widget)};
    };
    const auto chip_plain = [](au::Chip &) -> void {};

    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen(
        "label: Draft / Release (via set_label)",
        make_row({make_chip("Draft", chip_plain), make_chip("Draft", [](au::Chip &c) { c.set_label("Release"); })},
                 12.0F)));

    props.push_back(
        demo_prop_specimen("avatar: set_avatar(\"A\") / set_avatar(\"AB\") / set_avatar_icon(IconData) (text vs icon "
                           "are mutually exclusive)",
                           make_row({make_chip("Single", [](au::Chip &c) { c.set_avatar("A"); }),
                                     make_chip("Double", [](au::Chip &c) { c.set_avatar("AB"); }),
                                     make_chip("Icon", [](au::Chip &c) { c.set_avatar_icon(tag_icon()); })},
                                    12.0F)));

    props.push_back(demo_prop_pair("background: inherited (theme surface_variant) / explicit soft blue",
                                   make_chip("Auto", chip_plain),
                                   make_chip("Blue", [](au::Chip &c) { c.set_background(au::Color{219, 234, 254}); })));

    props.push_back(demo_prop_pair("text_color: inherited (theme on_surface) / explicit deep red (with explicit bg)",
                                   make_chip("Auto", chip_plain), make_chip("Red", [](au::Chip &c) {
                                       c.set_background(au::Color{254, 226, 226});
                                       c.set_text_color(au::Color{153, 27, 27});
                                   })));

    props.push_back(demo_prop_pair("delete_color: inherited / explicit danger red (with on_delete set)",
                                   make_chip("Auto", [](au::Chip &c) { c.set_on_delete([]() {}); }),
                                   make_chip("Red", [](au::Chip &c) {
                                       c.set_on_delete([]() {});
                                       c.set_delete_color(pal::AURORA_DANGER);
                                   })));

    props.push_back(demo_prop_pair("font_size: inherited (theme body_medium) / explicit 20",
                                   make_chip("Default", chip_plain),
                                   make_chip("Large", [](au::Chip &c) { c.set_font_size(20.0F); })));

    props.push_back(demo_prop_specimen(
        "corner_radius: -1 (default capsule) | 4 (small) | 14 (large)",
        make_row(
            {make_chip("Capsule", chip_plain), make_chip("Small 4", [](au::Chip &c) { c.set_corner_radius(4.0F); }),
             make_chip("Large 14", [](au::Chip &c) { c.set_corner_radius(14.0F); })},
            14.0F)));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // 联动 1：文本头像 / 图标头像 / 空头像互斥切换 + 空 label 紧凑圆形徽章形态。
    auto mode_chip = std::make_shared<au::Chip>("Ada");
    mode_chip->set_avatar("A");
    auto mode_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_mode = [widget = mode_chip.get(), mode_readout]() -> void {
        std::string mode = "none";
        if (widget->avatar_icon().has_value()) {
            mode = "icon";
        } else if (!widget->avatar().empty()) {
            mode = "text";
        }
        mode_readout->set(au::LocalizedString{
            "avatar mode = " + mode + " | avatar() = \"" + widget->avatar() +
            "\" | avatar_icon set = " + std::string{widget->avatar_icon().has_value() ? "true" : "false"}});
    };
    refresh_mode();
    au::Button mode_text{au::ButtonProps().set_label("set_avatar(\"AB\")")};
    mode_text.on_click = [widget = mode_chip.get(), refresh_mode]() -> void {
        widget->set_avatar("AB");
        refresh_mode();
    };
    au::Button mode_icon{au::ButtonProps().set_label("set_avatar_icon")};
    mode_icon.on_click = [widget = mode_chip.get(), refresh_mode]() -> void {
        widget->set_avatar_icon(tag_icon());
        refresh_mode();
    };
    au::Button mode_none{au::ButtonProps().set_label("clear avatar")};
    mode_none.on_click = [widget = mode_chip.get(), refresh_mode]() -> void {
        widget->set_avatar("");
        refresh_mode();
    };
    au::Chip compact_chip{""};
    compact_chip.set_avatar("A");
    au::Chip compact_two{""};
    compact_two.set_avatar("AB");
    linkages.push_back(demo_group(
        {demo_prop_label(
             "set_avatar / set_avatar_icon mutual exclusion x live mode readout; empty label compact badge"),
         make_row({au::Node{mode_chip}, std::move(mode_text), std::move(mode_icon), std::move(mode_none)}, 8.0F),
         make_row({demo_prop_specimen("empty label + A", std::move(compact_chip)),
                   demo_prop_specimen("empty label + AB", std::move(compact_two))},
                  16.0F),
         au::Text{au::TextProps().set_content(*mode_readout)}},
        8.0F));

    // 联动 2：corner_radius 哨兵 / 显式圆角 × ThemeProvider 明暗主题切换。
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_dark = std::make_shared<bool>(false);
    auto theme_name = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
    au::Chip radius_capsule{"Capsule (-1)"};
    radius_capsule.set_avatar("R");
    au::Chip radius_four{"Radius 4"};
    radius_four.set_corner_radius(4.0F);
    au::Chip radius_fourteen{"Radius 14"};
    radius_fourteen.set_corner_radius(14.0F);
    au::Node themed_row = make_row({demo_prop_specimen("corner_radius=-1", std::move(radius_capsule)),
                                    demo_prop_specimen("corner_radius=4", std::move(radius_four)),
                                    demo_prop_specimen("corner_radius=14", std::move(radius_fourteen))},
                                   16.0F);
    au::Node provider = au::Node{au::ThemeProvider{*theme_state, au::Node{Card{std::move(themed_row)}}}};
    au::Button theme_toggle{au::ButtonProps().set_label("toggle light / dark")};
    theme_toggle.on_click = [theme_state, theme_dark, theme_name]() -> void {
        *theme_dark = !(*theme_dark);
        theme_state->set(*theme_dark ? au::Theme::dark() : au::Theme::light());
        theme_name->set(au::LocalizedString{*theme_dark ? "theme = dark" : "theme = light"});
    };
    linkages.push_back(demo_group(
        {demo_prop_label("corner_radius=-1 capsule vs explicit 4/14 x ThemeProvider light/dark (inherited bg/text "
                         "follow theme; radius stays fixed)"),
         make_row({std::move(provider), std::move(theme_toggle)}, 12.0F),
         au::Text{au::TextProps().set_content(*theme_name)}},
        8.0F));

    // 联动 3：过滤器 Chip 组 × on_delete × State<vector<string>> 移除项后自动重排。
    auto filter_items = std::make_shared<au::State<std::vector<std::string>>>(
        std::vector<std::string>{"Feature", "Bug", "Docs", "Urgent"});
    auto filter_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
    const auto refresh_filters = [filter_items, filter_readout]() -> void {
        const auto &items = filter_items->get();
        filter_readout->set(
            au::LocalizedString{"remaining (" + std::to_string(items.size()) + ") = " + format_list(items)});
    };
    refresh_filters();
    ChipFlow flow{*filter_items, [filter_items, refresh_filters](const std::string &text, int) -> au::Node {
                      au::Chip chip{text};
                      chip.set_background(au::Color{224, 231, 255});
                      chip.set_delete_color(pal::AURORA_DANGER);
                      // 演示回调内的容器/字符串分配若异常会直接终止进程，demo 不捕获。
                      // NOLINTNEXTLINE(bugprone-exception-escape)
                      chip.set_on_delete([filter_items, refresh_filters, text]() -> void {
                          std::vector<std::string> next = filter_items->get();
                          next.erase(std::remove(next.begin(), next.end(), text), next.end());
                          filter_items->set(std::move(next));
                          refresh_filters();
                      });
                      return au::Node{std::move(chip)};
                  }};
    au::Button filter_reset{au::ButtonProps().set_label("reset filters")};
    filter_reset.on_click = [filter_items, refresh_filters]() -> void {
        filter_items->set(std::vector<std::string>{"Feature", "Bug", "Docs", "Urgent"});
        refresh_filters();
    };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "filter chips x on_delete x State<vector<string>> removal and automatic reflow (click the x on "
             "a chip)"),
         au::Node{std::move(flow)}, std::move(filter_reset), au::Text{au::TextProps().set_content(*filter_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    mode_chip.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Chip · Aurora Demo", 680.0F, 460.0F, "chip");
}
