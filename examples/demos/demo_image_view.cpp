// ImageView 控件 demo：位图走 Image::load（内置 BMP 解码，失败降级占位）；SVG 矢量图两路
// 展示——Image::load_svg 按目标边长重光栅化（图像资产解码语义），以及 Icon 注册表 +
// 矢量直绘通道（形状表解析缓存，不经位图重采样，DPR / 缩放天然锐利）。
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "demo_common.h"

namespace {

/// 演示用 SVG 矢量图：一枚「照片」图标（圆角框 + 太阳 + 山形），只含内置光栅器支持的基元。
constexpr std::string_view AURORA_DEMO_PHOTO_SVG = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">)"
                                                   R"(<rect x="4" y="8" width="56" height="48" rx="8" fill="#E0E7F6"/>)"
                                                   R"(<circle cx="20" cy="24" r="6" fill="#2563EB"/>)"
                                                   R"(<polygon points="10,50 26,32 38,44 46,36 56,50" fill="#2563EB"/>)"
                                                   R"(</svg>)";

/// @brief 把内联 SVG 文档写到临时文件：公共入口只收路径（内存入口 `load_image_svg` 是 detail）。
/// @param doc SVG 文档字节。
/// @return 临时文件路径；写失败返回空路径。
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

/// @brief 把 SVG 按目标边长光栅化并包成节点；失败降级为占位文字。
/// @param path SVG 文件路径。
/// @param edge 目标边长（px）：同一份矢量资产按该尺寸重新光栅化。
/// @return ImageView 节点，或加载失败的占位文字。
auto svg_tile(const std::filesystem::path &path, int edge) -> au::Node {
    auto img = au::Image::load_svg(path.string(), edge, edge);
    if (!img) {
        return au::Node{au::Text{au::LocalizedString{"[svg placeholder]"}}};
    }
    return au::Node{au::ImageView{std::move(img.value())}};
}

/// @brief 产出同一份 SVG 的矢量直绘 Icon 节点（48/96/192 三档）。
///
/// 与上方 `svg_tile` 的重光栅化路径对照：Icon 走 `paint_icon_data` 矢量直绘——解析产物按
/// 内容摘要缓存一次，绘制尺寸只是 viewBox→目标盒的映射，放大 / 高 DPI 不经位图重采样。
/// 显式白色着色为乘法直通，保留 SVG 自带的多彩色。
/// @param doc SVG 文档字节。
/// @return 三档 Icon 的 Row 节点。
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

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    auto img_res = au::Image::load("test.bmp");
    au::Node hero = img_res ? au::Node{au::ImageView{img_res.value()}}
                            : au::Node{au::Text{au::TextProps()
                                                    .set_content(au::LocalizedString{"[image placeholder]"})
                                                    .set_color(pal::AURORA_MUTED)}};

    // SVG 矢量图：同一份资产在 48 / 96 / 192 三档边长下重光栅化；`Image::load("x.svg")` 与
    // `ImageView::from_file("x.svg")` 也走同一光栅器（按扩展名 / 内容嗅探选解码器）。
    const auto svg_path = write_temp_svg(AURORA_DEMO_PHOTO_SVG);
    au::Row svg_row{svg_tile(svg_path, 48), svg_tile(svg_path, 96), svg_tile(svg_path, 192)};
    svg_row.set_gap(16);
    svg_row.set_cross_axis_alignment(au::CrossAxisAlignment::Center);
    if (!svg_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(svg_path, ec);  // 已按三档解码进内存，临时文件即可清理
    }

    au::Node root = au::Column{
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
    return run_demo(Card{std::move(root)}, "ImageView · Aurora Demo", 560.0F, 600.0F);
}
