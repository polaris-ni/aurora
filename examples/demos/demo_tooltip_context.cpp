// Tooltip / ContextMenu / blur modifiers (expanded):
//   1 Default      - original hover 500ms tooltip, right-click menu, blurred "This text is blurred" block preserved
//   verbatim on top. 2 Options      - tooltip delays 150 / 500 / 1200 ms; context_menu basic, separator +
//   shortcut_text, nested submenu;
//                    blur radius parameter samples.
//   3 Combinations - tooltip + context menu on the same target, nested submenu with checkable/disabled/shortcut
//   metadata.
#include "demo_common.h"

namespace {

auto menu_item(const std::string &label, const std::string &shortcut = {}) -> au::MenuItem {
    // NOLINTNEXTLINE(bugprone-exception-escape)
    au::MenuItem it{label, [label]() -> void { AURORA_LOG_INFO("demo", "[menu] ", label); }};
    it.shortcut_text = shortcut;
    return it;
}

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: exact original first-screen nodes.
    au::Text hover_me{"Hover me 500ms for tooltip"};
    hover_me.set_modifier(au::Modifier{}.tooltip("This is a Tooltip bubble"));

    au::Text right_click_me{"Right-click me for context menu"};
    right_click_me.set_modifier(au::Modifier{}.context_menu({
        au::MenuItem{"Copy", []() -> void { AURORA_LOG_INFO("demo", "Copy"); }},
        au::MenuItem{"Paste", []() -> void { AURORA_LOG_INFO("demo", "Paste"); }},
        au::MenuItem::separator_item(),
        au::MenuItem{"Delete", []() -> void { AURORA_LOG_INFO("demo", "Delete"); }},
    }));

    au::Text blurred{"This text is blurred"};
    blurred.set_modifier(au::Modifier{}.background(au::Color(255, 235, 190, 255)).blur(2.0F));

    au::Node default_body = au::Column{
        GradientTitle{"Tooltip / ContextMenu / Blur"},
        gap(12),
        std::move(hover_me),
        gap(8),
        std::move(right_click_me),
        gap(8),
        std::move(blurred),
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - tooltip(text, delay_ms=500.0F) delays"));
    {
        au::Text t150{"Hover: tooltip delay 150 ms"};
        t150.set_modifier(au::Modifier{}.tooltip("Fast tooltip (150 ms)", 150.0F));
        au::Text t500{"Hover: tooltip delay 500 ms (default)"};
        t500.set_modifier(au::Modifier{}.tooltip("Default tooltip (500 ms)", 500.0F));
        au::Text t1200{"Hover: tooltip delay 1200 ms"};
        t1200.set_modifier(au::Modifier{}.tooltip("Slow tooltip (1200 ms)", 1200.0F));
        props.emplace_back(std::move(t150));
        props.emplace_back(std::move(t500));
        props.emplace_back(std::move(t1200));
    }
    props.push_back(demo_prop_label("context_menu(vector<MenuItem>) forms"));
    {
        au::Text basic{"Right-click: basic context menu (2 items)"};
        basic.set_modifier(au::Modifier{}.context_menu({
            menu_item("Copy"),
            menu_item("Paste"),
        }));
        props.emplace_back(std::move(basic));
    }
    {
        au::Text sep_more{"Right-click: separators + shortcut_text + disabled/checkable metadata"};
        au::MenuItem checked = menu_item("Word Wrap", "Alt+Z");
        checked.checkable = true;
        checked.checked = true;
        au::MenuItem disabled = menu_item("Sync Now");
        disabled.enabled = false;
        au::MenuItem cut = menu_item("Cut", "Ctrl+X");
        cut.icon = "cut";
        sep_more.set_modifier(au::Modifier{}.context_menu({
            cut,
            menu_item("Copy", "Ctrl+C"),
            menu_item("Paste", "Ctrl+V"),
            au::MenuItem::separator_item(),
            checked,
            disabled,
            au::MenuItem::separator_item(),
            menu_item("Select All", "Ctrl+A"),
        }));
        props.emplace_back(std::move(sep_more));
    }
    {
        au::Text nested{"Right-click: 3-level nested submenu (File > Export > Format)"};
        au::MenuItem pdf = menu_item("PDF...", "Ctrl+P");
        au::MenuItem png = menu_item("PNG...");
        au::MenuItem svg = menu_item("SVG...");
        svg.checkable = true;
        svg.checked = true;
        au::MenuItem export_menu = menu_item("Export");
        export_menu.children = {pdf, png, svg};
        au::MenuItem recent = menu_item("Recent Files");
        recent.children = {menu_item("report.pdf"), menu_item("diagram.svg")};
        au::MenuItem file = menu_item("File");
        file.children = {recent, au::MenuItem::separator_item(), export_menu};
        au::MenuItem edit = menu_item("Edit");
        edit.children = {menu_item("Undo", "Ctrl+Z"), menu_item("Redo", "Ctrl+Y")};
        au::MenuItem root_item = menu_item("More");
        root_item.children = {file, edit};
        nested.set_modifier(au::Modifier{}.context_menu({file, edit, au::MenuItem::separator_item(), root_item}));
        props.emplace_back(std::move(nested));
    }
    props.emplace_back(
        au::Text{"MenuItem static factory separator_item() sets separator=true; is_submenu() true when children "
                 "non-empty; context_menu accepts nested children recursively."});
    props.push_back(demo_prop_label("blur(float radius) supplemental samples (content blur vs backdrop)"));
    {
        au::Text b0{"blur(0.0) crisp text"};
        b0.set_modifier(au::Modifier{}.background(au::Color{255, 235, 190, 255}).blur(0.0F));
        au::Text b1{"blur(1.0) slightly soft"};
        b1.set_modifier(au::Modifier{}.background(au::Color{255, 235, 190, 255}).blur(1.0F));
        au::Text b4{"blur(4.0) strongly blurred"};
        b4.set_modifier(au::Modifier{}.background(au::Color{255, 235, 190, 255}).blur(4.0F));
        props.emplace_back(std::move(b0));
        props.emplace_back(std::move(b1));
        props.emplace_back(std::move(b4));
    }

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(demo_prop_label("3 Combinations - tooltip and context menu on one target"));
    {
        au::Text both{"Hover for tooltip (300 ms) and right-click for nested menu"};
        au::MenuItem open_with = menu_item("Open With");
        open_with.children = {menu_item("Text Editor", "Ctrl+E"), menu_item("Image Viewer"),
                              au::MenuItem::separator_item(), menu_item("Other...")};
        au::MenuItem pin = menu_item("Pin to Top");
        pin.checkable = true;
        pin.checked = true;
        both.set_modifier(
            au::Modifier{}
                .tooltip("Tooltip delay 300 ms, shown after hovering", 300.0F)
                .context_menu({open_with, pin, au::MenuItem::separator_item(), menu_item("Properties", "Alt+Enter")}));
        comb.emplace_back(std::move(both));
    }
    {
        au::Text combo{"Tooltip explaining the menu + disabled root action"};
        au::MenuItem archive = menu_item("Archive");
        archive.enabled = false;
        comb.emplace_back(std::make_shared<au::Text>(au::LocalizedString{
            "Handlers log via AURORA_LOG_INFO under tag demo; nested children render submenu arrows."}));
        au::MenuItem open_with2 = menu_item("Open With");
        open_with2.children = {menu_item("Text Editor", "Ctrl+E"), menu_item("Image Viewer")};
        auto target = std::make_shared<au::Text>(au::LocalizedString{"Right-click: menu with disabled item + submenu"});
        target->set_modifier(
            au::Modifier{}
                .tooltip("Context menu includes a disabled Archive item", 500.0F)
                .context_menu({archive, menu_item("Restore"), au::MenuItem::separator_item(), open_with2}));
        comb.emplace_back(target);
        (void)combo;
    }

    return run_sections_demo(std::move(default_body), demo_group(std::move(props), 6.0F),
                             demo_group(std::move(comb), 8.0F), "TooltipMenu · Aurora Demo", 480.0F, 400.0F,
                             "tooltip_context");
}
