// LazyRow widget demo (three sections):
//   1 Default    - default horizontal virtual list.
//   2 Properties - item_count, item_extent, cache_extent, restore_key, padding, offset.
//   3 Linkages   - click index feedback + step scrolling, padding breathing, dynamic item_count.
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    const auto card_builder = [](int index) -> au::Node {
        au::Column card{au::Text{"Card " + std::to_string(index)}, au::Text{index % 2 == 0 ? "even" : "odd"}};
        card.set_modifier(au::Modifier{}.padding(8.0F).background((index % 3) == 0 ? au::Color{224, 231, 250}
                                                                                   : au::Color{241, 245, 249}));
        return au::Node{std::move(card)};
    };
    const auto strip = [](au::LazyRow row, float width, float height = 84.0F) -> au::Node {
        au::Column box{std::move(row)};
        box.set_modifier(au::Modifier{}.width(width).height(height));
        return au::Node{std::move(box)};
    };

    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"LazyRow widget"},
        gap(12),
        strip(au::LazyRow{8, card_builder}, 380.0F),
        demo_prop_label("default item_count=8, item_extent=96; wheel or drag to scroll horizontally"),
    };

    // =================== 2 Properties ===================
    const auto configured = [&card_builder, &strip](int count, float width, float height,
                                                    auto &&configure) -> au::Node {
        au::LazyRow r{count, card_builder};
        configure(r);
        return strip(std::move(r), width, height);
    };
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_specimen("item_count via ctor / set_item_count: 5 | 100",
                           au::Row{demo_prop_specimen("5", strip(au::LazyRow{5, card_builder}, 220.0F)),
                                   demo_prop_specimen("100", strip(au::LazyRow{100, card_builder}, 220.0F))}));

    props.push_back(demo_prop_specimen(
        "item_extent via set_item_extent: 80 | 140",
        au::Row{
            demo_prop_specimen("80", configured(10, 220.0F, 84.0F, [](au::LazyRow &r) { r.set_item_extent(80.0F); })),
            demo_prop_specimen("140",
                               configured(10, 220.0F, 84.0F, [](au::LazyRow &r) { r.set_item_extent(140.0F); }))}));

    props.push_back(demo_prop_specimen(
        "cache_extent via set_cache_extent: 0 | 320",
        au::Row{
            demo_prop_specimen("0", configured(20, 220.0F, 84.0F, [](au::LazyRow &r) { r.set_cache_extent(0.0F); })),
            demo_prop_specimen("320",
                               configured(20, 220.0F, 84.0F, [](au::LazyRow &r) { r.set_cache_extent(320.0F); }))}));

    props.push_back(
        demo_prop_specimen("restore_key via set_restore_key(\"lazy_row_demo\")",
                           configured(10, 260.0F, 84.0F, [](au::LazyRow &r) { r.set_restore_key("lazy_row_demo"); })));

    au::Column padding_cols{
        demo_prop_specimen("zero", strip(au::LazyRow{10, card_builder}, 300.0F, 76.0F)),
        demo_prop_specimen("symmetric 8", configured(10, 300.0F, 92.0F,
                                                     [](au::LazyRow &r) {
                                                         r.set_padding(au::EdgeInsets{
                                                             .left = 8.0F, .top = 8.0F, .right = 8.0F, .bottom = 8.0F});
                                                     })),
        demo_prop_specimen("left/right 32",
                           configured(10, 300.0F, 76.0F,
                                      [](au::LazyRow &r) {
                                          r.set_padding(au::EdgeInsets{
                                              .left = 32.0F, .top = 0.0F, .right = 32.0F, .bottom = 0.0F});
                                      })),
    };
    padding_cols.set_gap(6.0F);
    props.push_back(demo_prop_specimen("padding (EdgeInsets) via set_padding: zero | symmetric 8 | left/right 32",
                                       au::Node{std::move(padding_cols)}));

    au::LazyRow offset_row{12, card_builder, 96.0F};
    offset_row.set_scroll_offset(192.0F);
    props.push_back(demo_prop_specimen("offset: 0 | 192 via set_scroll_offset (no set_offset)",
                                       au::Row{demo_prop_specimen("0", strip(au::LazyRow{12, card_builder}, 220.0F)),
                                               demo_prop_specimen("192", strip(std::move(offset_row), 220.0F))}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: click card -> on_item_click -> detail card + prev/next scroll.
    auto row = std::make_shared<au::LazyRow>(24, card_builder, 96.0F);
    auto detail = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"clicked = (none)"});
    auto offset_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"offset = 0"});
    const auto refresh_offset = [row, offset_text]() -> void {
        offset_text->set(au::LocalizedString{"offset = " + std::to_string(row->scroll_offset())});
    };
    row->set_on_item_click([detail, refresh_offset](int index) -> void {
        detail->set(au::LocalizedString{"clicked = " + std::to_string(index) + " | title = Card " +
                                        std::to_string(index) + (index % 2 == 0 ? " (even)" : " (odd)")});
        refresh_offset();
    });
    auto prev = std::make_shared<au::Button>(au::ButtonProps().set_label("prev card"));
    prev->on_click = [row, refresh_offset]() -> void {
        row->set_scroll_offset(std::max(0.0F, row->scroll_offset() - row->item_extent()));
        refresh_offset();
    };
    auto next = std::make_shared<au::Button>(au::ButtonProps().set_label("next card"));
    next->on_click = [row, refresh_offset]() -> void {
        row->set_scroll_offset(row->scroll_offset() + row->item_extent());
        refresh_offset();
    };
    au::Column row_box{au::Node{row}};
    row_box.set_modifier(au::Modifier{}.width(420.0F).height(84.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("card carousel x on_item_click(index) x detail readout x prev/next by item_extent"),
         au::Node{std::move(row_box)}, au::Row{au::Node{prev}, au::Node{next}},
         au::Text{au::TextProps().set_content(*detail)}, au::Text{au::TextProps().set_content(*offset_text)}},
        8.0F));

    // Linkage 2: padding changes first/last card visibility.
    au::LazyRow padded{10, card_builder};
    padded.set_padding(au::EdgeInsets{.left = 40.0F, .top = 0.0F, .right = 40.0F, .bottom = 0.0F});
    linkages.push_back(
        demo_group({demo_prop_label("padding left/right=40 shifts first and last card inward inside width=280"),
                    au::Row{demo_prop_specimen("default padding", strip(au::LazyRow{10, card_builder}, 260.0F)),
                            demo_prop_specimen("padding 40", strip(std::move(padded), 260.0F))}},
                   8.0F));

    // Linkage 3: dynamic item_count 8 -> 40.
    auto grow_row = std::make_shared<au::LazyRow>(8, card_builder, 88.0F);
    auto grow_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"item_count = 8"});
    auto grow_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_item_count(40)"));
    grow_btn->on_click = [grow_row, grow_label]() -> void {
        grow_row->set_item_count(40);
        grow_label->set(au::LocalizedString{"item_count = 40 (scroll further; click tail items)"});
    };
    grow_row->set_on_item_click([grow_label](int index) -> void {
        grow_label->set(au::LocalizedString{"clicked new index = " + std::to_string(index) +
                                            " | item_count = " + std::to_string(40)});
    });
    au::Column grow_box{au::Node{grow_row}};
    grow_box.set_modifier(au::Modifier{}.width(360.0F).height(84.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("dynamic item_count 8 -> 40 x set_item_count x on_item_click tail index"),
         au::Node{std::move(grow_box)}, au::Node{grow_btn}, au::Text{au::TextProps().set_content(*grow_label)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    row.reset();
    prev.reset();
    next.reset();
    grow_row.reset();
    grow_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "LazyRow · Aurora Demo", 660.0F, 520.0F, "lazy_row");
}
