// Document output / printing demo (non-control, three sections):
//   1 Default      - PageSpec A4 default -> page_content_raster sizes; export_pdf 2 pages to temp PDF and report bytes.
//   2 Options      - PageMargins/PageSpec fields (A4/A5/landscape/dpi/background), PageDrawer callback contract,
//   PrintSession lifecycle, print_targets. 3 Combinations - 1) DPI 72/150/300 raster + PDF size tradeoff; 2) custom
//   margins + colored background multi-page export;
//                    3) print_targets probe and PrintSession::open error/success handling without printing.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/document_output.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto temp_pdf(const std::string &name) -> std::string {
    return (std::filesystem::temp_directory_path() / name).string();
}

auto pdf_size(const std::string &path) -> std::uintmax_t {
    std::error_code ec;
    return std::filesystem::exists(path, ec) ? std::filesystem::file_size(path, ec) : 0;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"document: press compute"});
    au::PageSpec a4{};
    au::Node default_body = au::Column{
        GradientTitle{"Document Output"},
        au::Text{"1 Default - PageSpec default A4 210x297mm margins 12.7mm all sides dpi 300 background white; "
                 "page_content_raster returns Painter-readback pixel sizes"},
        au::Row{
            mk_btn("page_content_raster(default A4)",
                   [def_out, a4]() {
                       const auto r = au::page_content_raster(a4);
                       if (r.ok()) {
                           def_out->set(au::LocalizedString{
                               "A4 300dpi raster: px=" + std::to_string(r.value().width_px) + "x" +
                               std::to_string(r.value().height_px) + " dp=" + std::to_string(r.value().width_dp) + "x" +
                               std::to_string(r.value().height_dp) + " scale=" + std::to_string(r.value().scale)});
                       } else {
                           def_out->set(au::LocalizedString{"Err " + std::string{r.error().code()}});
                       }
                   }),
            mk_btn(
                "export 2-page PDF to temp",
                [def_out, a4]() {
                    const std::string path = temp_pdf("aurora_demo_document_output.pdf");
                    const auto r = au::export_pdf(path, a4, 2, [](std::size_t page, au::Painter &p) {
                        p.fill_rect(au::Rect{.origin = {.x = 40.0F, .y = 40.0F + (static_cast<float>(page) * 160.0F)},
                                             .size = {.width = 480.0F, .height = 120.0F}},
                                    pal::AURORA_PRIMARY_SOFT);
                        p.draw_text(au::Rect{.origin = {.x = 60.0F, .y = 70.0F + (static_cast<float>(page) * 160.0F)},
                                             .size = {.width = 440.0F, .height = 40.0F}},
                                    "Aurora PDF page " + std::to_string(page + 1), au::Font{.size_pt = 20.0F},
                                    pal::AURORA_TEXT);
                    });
                    def_out->set(au::LocalizedString{r.ok() ? "export_pdf Ok -> " + path +
                                                                  " bytes=" + std::to_string(pdf_size(path))
                                                            : "export_pdf Err " + std::string{r.error().code()}});
                }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
        au::Text{"Raster-in-PDF limitations: text not selectable/searchable, zoom is blurry, file size grows linearly "
                 "with pages (each page one DeviceRGB image XObject)."},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - PageMargins / PageSpec / PageDrawer / export_pdf"));
    props.emplace_back(
        au::Text{"PageMargins{top_mm=12.7, right_mm=12.7, bottom_mm=12.7, left_mm=12.7} in millimetres; all physical "
                 "geometry uses mm, not dp"});
    props.emplace_back(
        au::Text{"PageSpec{width_mm=210, height_mm=297, margins=PageMargins{}, dpi=300, background=Color::white()} "
                 "presets: A4 210x297 portrait; A5 148x210; landscape swap 297x210"});
    props.emplace_back(
        au::Text{"dpi>0 is raster density only, does not change paper size: 72 draft / 150 preview / 300 print "
                 "typical; scale = dpi/96; physical pixels read back from Painter::begin (single source of truth)"});
    props.emplace_back(
        au::Text{"page_content_raster(spec)->Result<PageRaster{width_px,height_px,width_dp,height_dp,scale}>; invalid "
                 "size/margins/dpi -> general-invalid-argument"});
    props.emplace_back(
        au::Text{"PageDrawer = std::function<void(size_t page_index, Painter&)>: painter already begin()'ed at dpi "
                 "scale, origin is content-area top-left excluding margins, page_index 0..page_count-1 ascending"});
    props.emplace_back(
        au::Text{"export_pdf(path, spec, page_count>=1, draw)->Result<void>: fills background + draws via callback + "
                 "composites RGBA onto opaque background before embedding PDF 1.4 FlateDecode; overwrites path"});
    props.push_back(demo_prop_label("Printing - print_targets / PrintSession"));
    props.emplace_back(
        au::Text{"print_targets()->Result<vector<PrintTarget{id,name,is_default}>>: empty list with Ok when no printer "
                 "installed; print-session-unsupported on platform without session mechanism; print-session-failed on "
                 "enumeration failure"});
    props.emplace_back(au::Text{
        "PrintSession::open(target_id, spec)->Result<PrintSession>; submit_page(const Image&) requires page bitmap "
        "size == page_content_raster(spec), composites RGBA onto background; finish() idempotent commits print; "
        "abort() idempotent discards submitted pages; is_open(); destructor aborts unfinished session"});
    props.emplace_back(
        au::Text{"PrintSession is move-only, main-thread only; open/submit/finish may block; no native print dialog "
                 "provided (application draws its own target picker and preview)"});
    props.emplace_back(
        au::Text{"Validation: page_content_raster rejects zero/negative size, negative margins or margins exceeding "
                 "page, dpi<=0 with general-invalid-argument; export_pdf rejects page_count=0"});
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto comb_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"document combinations: press"});
    comb.push_back(demo_prop_label("3 Combinations 1 - DPI vs raster size vs PDF file size tradeoff (A4 single page)"));
    comb.emplace_back(au::Row{
        mk_btn("72 dpi",
               [comb_out]() {
                   au::PageSpec s{};
                   s.dpi = 72;
                   const auto r = au::page_content_raster(s);
                   const std::string path = temp_pdf("aurora_demo_doc_72.pdf");
                   const auto e = au::export_pdf(path, s, 1, [](std::size_t, au::Painter &p) {
                       p.fill_rect({.origin = {.x = 40, .y = 40}, .size = {.width = 240, .height = 80}},
                                   pal::AURORA_PRIMARY_SOFT);
                   });
                   comb_out->set(au::LocalizedString{"72dpi raster=" + std::to_string(r.ok() ? r.value().width_px : 0) +
                                                     "x" + std::to_string(r.ok() ? r.value().height_px : 0) +
                                                     " export=" + std::string{e.ok() ? "Ok" : "Err"} +
                                                     " pdf_bytes=" + std::to_string(pdf_size(path))});
               }),
        mk_btn("150 dpi",
               [comb_out]() {
                   au::PageSpec s{};
                   s.dpi = 150;
                   const auto r = au::page_content_raster(s);
                   const std::string path = temp_pdf("aurora_demo_doc_150.pdf");
                   const auto e = au::export_pdf(path, s, 1, [](std::size_t, au::Painter &p) {
                       p.fill_rect({.origin = {.x = 40, .y = 40}, .size = {.width = 240, .height = 80}},
                                   pal::AURORA_PRIMARY_SOFT);
                   });
                   comb_out->set(au::LocalizedString{
                       "150dpi raster=" + std::to_string(r.ok() ? r.value().width_px : 0) + "x" +
                       std::to_string(r.ok() ? r.value().height_px : 0) + " export=" +
                       std::string{e.ok() ? "Ok" : "Err"} + " pdf_bytes=" + std::to_string(pdf_size(path))});
               }),
        mk_btn("300 dpi",
               [comb_out]() {
                   au::PageSpec s{};
                   s.dpi = 300;
                   const auto r = au::page_content_raster(s);
                   const std::string path = temp_pdf("aurora_demo_doc_300.pdf");
                   const auto e = au::export_pdf(path, s, 1, [](std::size_t, au::Painter &p) {
                       p.fill_rect({.origin = {.x = 40, .y = 40}, .size = {.width = 240, .height = 80}},
                                   pal::AURORA_PRIMARY_SOFT);
                   });
                   comb_out->set(au::LocalizedString{
                       "300dpi raster=" + std::to_string(r.ok() ? r.value().width_px : 0) + "x" +
                       std::to_string(r.ok() ? r.value().height_px : 0) + " export=" +
                       std::string{e.ok() ? "Ok" : "Err"} + " pdf_bytes=" + std::to_string(pdf_size(path))});
               }),
    });

    comb.push_back(demo_prop_label("3 Combinations 2 - A5 landscape, custom margins, colored background, multi-page"));
    comb.emplace_back(au::Row{
        mk_btn("A5 landscape 2 pages custom margins + bg",
               [comb_out]() {
                   au::PageSpec s{};
                   s.width_mm = 210.0;
                   s.height_mm = 148.0;
                   s.margins = au::PageMargins{.top_mm = 20.0, .right_mm = 10.0, .bottom_mm = 20.0, .left_mm = 25.0};
                   s.dpi = 150;
                   s.background = au::Color{245, 250, 255};
                   const auto r = au::page_content_raster(s);
                   const std::string path = temp_pdf("aurora_demo_doc_a5_landscape.pdf");
                   const auto e = au::export_pdf(path, s, 2, [](std::size_t page, au::Painter &p) {
                       p.fill_rect({.origin = {.x = 20, .y = 20}, .size = {.width = 220, .height = 60}},
                                   page == 0 ? pal::AURORA_PRIMARY_SOFT : pal::AURORA_BG);
                       p.draw_text({.origin = {.x = 24, .y = 34}, .size = {.width = 200, .height = 30}},
                                   "custom background page " + std::to_string(page + 1), au::Font{.size_pt = 14.0F},
                                   pal::AURORA_TEXT);
                   });
                   comb_out->set(au::LocalizedString{
                       "A5 landscape: raster=" + std::to_string(r.ok() ? r.value().width_px : 0) + "x" +
                       std::to_string(r.ok() ? r.value().height_px : 0) + " export=" +
                       std::string{e.ok() ? "Ok" : "Err"} + " pdf_bytes=" + std::to_string(pdf_size(path))});
               }),
        mk_btn("invalid spec margin>page -> Err",
               [comb_out]() {
                   au::PageSpec s{};
                   s.width_mm = 10.0;
                   s.margins.left_mm = 50.0;
                   const auto r = au::page_content_raster(s);
                   comb_out->set(au::LocalizedString{r.ok() ? "unexpected Ok"
                                                            : "invalid spec Err code=" + std::string{r.error().code()} +
                                                                  " message=" + r.error().message});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});

    comb.push_back(demo_prop_label("3 Combinations 3 - print targets & PrintSession probe (no physical print)"));
    comb.emplace_back(au::Row{
        mk_btn("enumerate print_targets()",
               [comb_out]() {
                   const auto r = au::print_targets();
                   if (!r.ok()) {
                       comb_out->set(au::LocalizedString{"print_targets Err code=" + std::string{r.error().code()} +
                                                         " message=" + r.error().message});
                       return;
                   }
                   std::string text = "targets=" + std::to_string(r.value().size());
                   for (const auto &t : r.value()) {
                       text += " [" + t.name + " default=" + (t.is_default ? "true" : "false") + "]";
                   }
                   comb_out->set(au::LocalizedString{text});
               }),
        mk_btn("PrintSession::open(first target) then abort()",
               [comb_out]() {
                   const auto targets = au::print_targets();
                   if (!targets.ok() || targets.value().empty()) {
                       comb_out->set(
                           au::LocalizedString{"no print target available (empty list Ok or Err) -> skip open"});
                       return;
                   }
                   au::PageSpec spec{};
                   spec.dpi = 72;
                   auto session = au::PrintSession::open(targets.value().front().id, spec);
                   if (!session.ok()) {
                       comb_out->set(au::LocalizedString{"open Err code=" + std::string{session.error().code()} +
                                                         " message=" + session.error().message});
                       return;
                   }
                   const bool was_open = session.value().is_open();
                   session.value().abort();
                   comb_out->set(au::LocalizedString{
                       "opened target='" + targets.value().front().name + "' is_open=" + (was_open ? "true" : "false") +
                       " -> abort() done is_open=" + (session.value().is_open() ? "true" : "false")});
               }),
    });
    comb.emplace_back(
        au::Text{"Session open/abort only: nothing is sent to printer; submit_page expects exact "
                 "page_content_raster(spec) bitmap."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Document Output · Aurora Demo", 1040.0F, 1120.0F, "document_output");
}
