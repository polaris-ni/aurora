// ImageView widget demo (three sections):
//   1 Default    - original raster + SVG re-raster + vector Icon rows preserved (TC-IMAGE-001 smoke).
//   2 Properties - source (metadata only, set_source does not decode/swap bitmap), image_width/image_height
//                  derived read-only from bitmap via set_bitmap; public supplements: set_bitmap, from_file, load_state.
//   3 Linkages   - set_bitmap swaps update derived size readout; from_file success/failure load_state;
//                  from_url fetcher priority (no fetcher -> Placeholder, explicit failure -> Failed, default fetcher).
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "demo_common.h"

namespace {

constexpr std::string_view AURORA_DEMO_PHOTO_SVG = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">)"
                                                   R"(<rect x="4" y="8" width="56" height="48" rx="8" fill="#E0E7F6"/>)"
                                                   R"(<circle cx="20" cy="24" r="6" fill="#2563EB"/>)"
                                                   R"(<polygon points="10,50 26,32 38,44 46,36 56,50" fill="#2563EB"/>)"
                                                   R"(</svg>)";

auto write_temp_svg(std::string_view doc) -> std::filesystem::path {
    std::error_code ec;
    const auto path = std::filesystem::temp_directory_path(ec) / "aurora_demo_image_view.svg";
    if (ec) {
        return {};
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return {};
    }
    out.write(doc.data(), static_cast<std::streamsize>(doc.size()));
    return out.good() ? path : std::filesystem::path{};
}

auto svg_tile(const std::filesystem::path &path, int edge) -> au::Node {
    auto img = au::Image::load_svg(path.string(), edge, edge);
    if (!img) {
        return au::Node{au::Text{au::LocalizedString{"[svg placeholder]"}}};
    }
    return au::Node{au::ImageView{std::move(img.value())}};
}

auto vector_paint_row(std::string_view doc) -> au::Node {
    const std::vector<std::uint8_t> bytes{doc.begin(), doc.end()};
    const auto make = [&] {
        return au::Icon{au::icon::IconData::svg(bytes, "demo-photo")}.set_color(au::Color{255, 255, 255, 255});
    };
    au::Row row{au::Node{make().set_size(48.0F)}, au::Node{make().set_size(96.0F)}, au::Node{make().set_size(192.0F)}};
    row.set_gap(16);
    row.set_cross_axis_alignment(au::CrossAxisAlignment::Center);
    return au::Node{std::move(row)};
}

auto solid_image(int w, int h, au::Color c) -> au::Image {
    au::Image img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) + static_cast<std::size_t>(x)) * 4U;
            const bool band = ((x / 8) + (y / 8)) % 2 == 0;
            img.pixels[i + 0] = band ? c.r : static_cast<std::uint8_t>(255 - c.r);
            img.pixels[i + 1] = band ? c.g : static_cast<std::uint8_t>(255 - c.g);
            img.pixels[i + 2] = band ? c.b : static_cast<std::uint8_t>(255 - c.b);
            img.pixels[i + 3] = 255;
        }
    }
    return img;
}

auto state_name(au::ImageLoadState s) -> const char * {
    switch (s) {
        case au::ImageLoadState::Placeholder:
            return "Placeholder";
        case au::ImageLoadState::Loading:
            return "Loading";
        case au::ImageLoadState::Loaded:
            return "Loaded";
        case au::ImageLoadState::Failed:
            return "Failed";
    }
    return "Unknown";
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original ImageView demo preserved.
    auto img_res = au::Image::load("test.bmp");
    au::Node hero = img_res ? au::Node{au::ImageView{img_res.value()}}
                            : au::Node{au::Text{au::TextProps()
                                                    .set_content(au::LocalizedString{"[image placeholder]"})
                                                    .set_color(pal::AURORA_MUTED)}};
    const auto svg_path = write_temp_svg(AURORA_DEMO_PHOTO_SVG);
    au::Row svg_row{svg_tile(svg_path, 48), svg_tile(svg_path, 96), svg_tile(svg_path, 192)};
    svg_row.set_gap(16);
    svg_row.set_cross_axis_alignment(au::CrossAxisAlignment::Center);
    if (!svg_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(svg_path, ec);
    }
    au::Column original{
        GradientTitle{"ImageView widget"},
        gap(12),
        au::Text{au::LocalizedString{"Raster: Image::load(\"test.bmp\"); placeholder on failure"}},
        std::move(hero),
        gap(8),
        au::Text{au::LocalizedString{"Vector: same SVG rasterized at 48 / 96 / 192 px"}},
        std::move(svg_row),
        gap(8),
        au::Text{au::LocalizedString{"Vector direct-paint: same SVG via Icon at 48 / 96 / 192 dp (no resampling)"}},
        vector_paint_row(AURORA_DEMO_PHOTO_SVG),
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "source: serialization/source metadata only - set_source does NOT decode or change the bitmap"));
    auto src_a = std::make_shared<au::ImageView>(solid_image(48, 32, pal::AURORA_PRIMARY));
    src_a->set_source("metadata-a.png");
    auto src_b = std::make_shared<au::ImageView>(solid_image(48, 32, pal::AURORA_PRIMARY));
    src_b->set_source("different-source-name.svg");
    props.push_back(demo_prop_pair(
        R"(set_source("metadata-a.png") vs set_source("different-source-name.svg") - both display same bitmap)",
        au::Node{src_a}, au::Node{src_b}));
    props.push_back(demo_prop_label(
        "image_width / image_height: derived read-only from bitmap (no setter); swap via set_bitmap(Image)"));
    auto small = std::make_shared<au::ImageView>();
    small->set_bitmap(solid_image(32, 32, pal::AURORA_ACCENT));
    auto wide = std::make_shared<au::ImageView>();
    wide->set_bitmap(solid_image(240, 60, pal::AURORA_OK));
    props.emplace_back(
        au::Row{demo_prop_specimen("set_bitmap(32x32) -> image_width=32 image_height=32", au::Node{small}),
                demo_prop_specimen("set_bitmap(240x60) -> image_width=240 image_height=60", au::Node{wide})});
    props.push_back(demo_prop_label(
        "public supplements: from_file(path) sniff/decodes BMP/PNG/SVG, from_url(url, fetcher), load_state() enum"));
    auto loaded = std::make_shared<au::ImageView>(au::ImageView::from_file("test.bmp"));
    auto failed = std::make_shared<au::ImageView>(au::ImageView::from_file("missing-file-for-demo.bmp"));
    auto placeholder = std::make_shared<au::ImageView>();
    props.emplace_back(
        au::Row{demo_prop_specimen("from_file(\"test.bmp\") state=Loaded", au::Node{loaded}),
                demo_prop_specimen("from_file(missing) state=Failed (placeholder drawing)", au::Node{failed}),
                demo_prop_specimen("default ctor state=Placeholder", au::Node{placeholder})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: set_bitmap swap and derived size readout.
    auto live = std::make_shared<au::ImageView>();
    live->set_bitmap(solid_image(32, 32, pal::AURORA_PRIMARY));
    auto size_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"derived image_width=32 image_height=32 | state=Loaded"});
    auto set_size = [live, size_label](int w, int h, au::Color c, const std::string &who) -> void {
        live->set_bitmap(solid_image(w, h, c));
        size_label->set(au::LocalizedString{"derived image_width=" + std::to_string(w) +
                                            " image_height=" + std::to_string(h) +
                                            " | state=" + state_name(live->load_state()) + " (" + who + ")"});
    };
    auto b32 = std::make_shared<au::Button>(au::ButtonProps().set_label("32x32"));
    b32->on_click = [set_size]() -> void { set_size(32, 32, pal::AURORA_PRIMARY, "set_bitmap"); };
    auto b240 = std::make_shared<au::Button>(au::ButtonProps().set_label("240x60 banner"));
    b240->on_click = [set_size]() -> void { set_size(240, 60, pal::AURORA_OK, "set_bitmap"); };
    auto bsrc = std::make_shared<au::Button>(au::ButtonProps().set_label("change source only"));
    bsrc->on_click = [live, set_size]() -> void {
        const int w = live->bitmap.width;
        const int h = live->bitmap.height;
        live->set_source("renamed/metadata-only-" + std::to_string(w) + ".png");
        set_size(w, h, pal::AURORA_PRIMARY, "set_source only: bitmap untouched");
    };
    au::Node swap_stage = demo_group({demo_prop_label("set_bitmap updates the bitmap AND marks paint dirty; set_source "
                                                      "only mutates metadata, derived size and pixels stay identical"),
                                      au::Row{au::Node{b32}, au::Node{b240}, au::Node{bsrc}},
                                      au::Text{au::TextProps().set_content(*size_label)}, au::Node{live}},
                                     5.0F);

    // 3 Linkages 2: from_file state machine.
    auto success_view = std::make_shared<au::ImageView>(au::ImageView::from_file("test.bmp"));
    auto fail_view = std::make_shared<au::ImageView>(au::ImageView::from_file("no-such-file.bmp"));
    auto ok_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{std::string{"from_file(test.bmp) load_state = "} + state_name(success_view->load_state())});
    auto fail_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        std::string{"from_file(no-such-file.bmp) load_state = "} + state_name(fail_view->load_state())});
    auto check_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("refresh load_state readouts"));
    check_btn->on_click = [success_view, fail_view, ok_label, fail_label]() -> void {
        ok_label->set(au::LocalizedString{std::string{"from_file(test.bmp) load_state = "} +
                                          state_name(success_view->load_state())});
        fail_label->set(au::LocalizedString{std::string{"from_file(no-such-file.bmp) load_state = "} +
                                            state_name(fail_view->load_state())});
    };
    au::Node state_stage = demo_group({demo_prop_label("file load success/failure: existing test.bmp enters Loaded; "
                                                       "missing path enters Failed and draws placeholder"),
                                       au::Row{au::Node{success_view}, au::Node{fail_view}},
                                       au::Row{au::Node{check_btn}, au::Text{au::TextProps().set_content(*ok_label)}},
                                       au::Text{au::TextProps().set_content(*fail_label)}},
                                      5.0F);

    // 3 Linkages 3: URL fetcher priority.
    auto no_fetcher = au::ImageView::from_url("https://example.invalid/demo.png");
    auto fail_fetcher = au::ImageView::from_url("https://example.invalid/fail.png",
                                                [](std::string_view) -> au::Task<std::vector<std::uint8_t>> {
                                                    return au::async([]() -> std::vector<std::uint8_t> { return {}; });
                                                });
    auto url_stage =
        demo_group({demo_prop_label("from_url priority: explicit fetcher > set_default_image_fetcher > Environment; "
                                    "without any fetcher stays Placeholder"),
                    au::Row{demo_prop_specimen("no fetcher -> Placeholder", au::Node{no_fetcher}),
                            demo_prop_specimen("explicit failing fetcher -> Failed", au::Node{fail_fetcher})},
                    au::Text{au::LocalizedString{"explicit fetcher returning empty bytes rejects decode -> Failed; "
                                                 "without injected fetcher no network request is made"}}},
                   5.0F);

    au::Node linkages_body = demo_group({std::move(swap_stage), std::move(state_stage), std::move(url_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "ImageView · Aurora Demo", 560.0F, 600.0F, "image_view");
}
