// Grid widget demo (three sections):
//   1 Default    - original 3-column 9-cell grid preserved (520x420).
//   2 Properties - columns (1/2/3/4/6) and gap (0/8/24) with 12 numbered cells.
//   3 Linkages   - responsive columns readout, columns x gap squeeze in 480dp, mixed-height row tracks.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto cell(int i) -> au::Node {
    au::Text c{au::LocalizedString{"cell " + std::to_string(i)}};
    c.set_modifier(au::Modifier{}.padding(8.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return c;
}

auto grid_stage(int columns, float gap, float w = 300.0F, int count = 12) -> au::Node {
    std::vector<au::Node> cells;
    cells.reserve(count);
    for (int i = 0; i < count; ++i) {
        cells.push_back(cell(i));
    }
    au::Grid g(std::move(cells), au::GridProps().set_columns(columns).set_gap(gap));
    return demo_frame(au::Node{std::move(g)}, w, 210.0F);
}

auto tall_card(const std::string &title, const std::string &body) -> au::Node {
    auto text = std::make_shared<au::Text>(
        au::TextProps().set_content(au::LocalizedString{title + "\n" + body}).set_font_size(12.0F));
    auto card = std::make_shared<Card>(au::Node{text});
    return au::Node{card};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original 3-column grid preserved.
    std::vector<au::Node> cells;
    for (int i = 0; i < 9; ++i) {
        au::Text c{au::LocalizedString{"cell " + std::to_string(i)}};
        c.set_modifier(au::Modifier{}.padding(14.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
        cells.emplace_back(std::move(c));
    }
    au::Column default_col{GradientTitle{"Grid widget"}, gap(12.0F), au::Text{au::LocalizedString{"3-column grid"}},
                           au::Grid(std::move(cells), au::GridProps().set_columns(3))};
    au::Node default_body{std::move(default_col)};

    std::vector<au::Node> props;
    props.push_back(demo_prop_label("columns: set_columns(1 / 2 / 3 / 4 / 6), 12 numbered cells in a 300dp frame"));
    props.emplace_back(au::Row{demo_prop_specimen("columns = 1", grid_stage(1, 4.0F, 190.0F)),
                               demo_prop_specimen("columns = 2", grid_stage(2, 4.0F, 220.0F)),
                               demo_prop_specimen("columns = 3", grid_stage(3, 4.0F, 250.0F))});
    props.emplace_back(au::Row{demo_prop_specimen("columns = 4", grid_stage(4, 4.0F, 300.0F)),
                               demo_prop_specimen("columns = 6", grid_stage(6, 4.0F, 300.0F))});
    props.push_back(demo_prop_label("gap: set_gap(0 / 8 / 24) row and column spacing"));
    props.emplace_back(au::Row{demo_prop_specimen("gap = 0", grid_stage(3, 0.0F, 210.0F)),
                               demo_prop_specimen("gap = 8", grid_stage(3, 8.0F, 210.0F)),
                               demo_prop_specimen("gap = 24", grid_stage(3, 24.0F, 210.0F))});
    au::Node props_body = demo_group(std::move(props), 8.0F);

    auto count = std::make_shared<au::State<int>>(4);
    auto readout = au::computed([count]() -> au::LocalizedString {
        return au::LocalizedString{"columns = " + std::to_string(count->get()) + ", actual rows = " +
                                   std::to_string((12 + count->get() - 1) / count->get()) + " (12 cells in 480dp)"};
    });
    auto set_cols = [count](int c) -> std::shared_ptr<au::Button> {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label("columns = " + std::to_string(c)));
        b->on_click = [count, c]() -> void { count->set(c); };
        return b;
    };
    auto c1 = set_cols(1);
    auto c3 = set_cols(3);
    auto c6 = set_cols(6);

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group(
        {demo_prop_label(
             "responsive columns: same 12 numbered cells reflow by set_columns(1..6); readout shows columns / rows"),
         au::Row{au::Node{c1}, au::Node{c3}, au::Node{c6}}, au::Text{au::TextProps().set_content(readout)},
         au::Row{demo_prop_specimen("columns = 3 gap = 8", grid_stage(3, 8.0F, 360.0F)),
                 demo_prop_specimen("columns = 6 gap = 4", grid_stage(6, 4.0F, 360.0F))}},
        8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("columns x gap squeeze in fixed 480dp: larger columns and gap shrink each cell net width"),
         au::Row{demo_prop_specimen("columns = 4, gap = 24", grid_stage(4, 24.0F, 400.0F)),
                 demo_prop_specimen("columns = 6, gap = 24", grid_stage(6, 24.0F, 400.0F))}},
        8.0F));
    std::vector<au::Node> mixed{
        tall_card("Row 1 short", "one line"),    tall_card("Row 1 tall", "multi\nline\ncontent\nforces\nrow height"),
        tall_card("Row 1 medium", "two\nlines"), tall_card("Row 2 short", "one line"),
        tall_card("Row 2 medium", "two\nlines"), tall_card("Row 2 short", "one line")};
    au::Grid mixed_grid(std::move(mixed), au::GridProps().set_columns(3).set_gap(10.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("mixed-height children in one grid row: each row track uses the tallest child of that row"),
         demo_frame(au::Node{std::move(mixed_grid)}, 460.0F, 180.0F)},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Grid · Aurora Demo", 520.0F, 420.0F, "grid");
}
