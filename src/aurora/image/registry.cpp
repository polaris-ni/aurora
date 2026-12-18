#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include "aurora/core/platform.h"  // AURORA_CAP_THREADS（无线程能力构建的惰性解码分支）
#include "aurora/image/image_codec.h"
#include "codecs/codecs_internal.h"

namespace aurora::image {

// ---------------------------------------------------------------------------
// 格式辅助函数（自由函数）
// ---------------------------------------------------------------------------

auto format_name(ImageFormat f) -> std::string_view {
    switch (f) {
        case ImageFormat::PNG:
            return "png";
        case ImageFormat::JPEG:
            return "jpeg";
        case ImageFormat::GIF:
            return "gif";
        case ImageFormat::BMP:
            return "bmp";
        case ImageFormat::WebP:
            return "webp";
        case ImageFormat::SVG:
            return "svg";
        case ImageFormat::Unknown:
            return "unknown";
    }
    return "unknown";
}

auto detect_format(std::span<const std::uint8_t> header) -> ImageFormat {
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    if (header.size() >= 8 && header[0] == 0x89 && header[1] == 0x50 && header[2] == 0x4E && header[3] == 0x47 &&
        header[4] == 0x0D && header[5] == 0x0A && header[6] == 0x1A && header[7] == 0x0A) {
        return ImageFormat::PNG;
    }
    if (header.size() >= 3) {
        if (header[0] == 0xFF && header[1] == 0xD8 && header[2] == 0xFF) {
            return ImageFormat::JPEG;
        }
        if (header[0] == 'G' && header[1] == 'I' && header[2] == 'F') {
            return ImageFormat::GIF;
        }
        if (header[0] == '#') {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): 字节流转字符串视图属预期类型双关
            const std::string_view head(reinterpret_cast<const char *>(header.data()),
                                        header.size() < 10 ? header.size() : 10);
            if (head.starts_with("#?RADIANCE") || head.starts_with("#?RGBE")) {
                // HDR 当前枚举未单列；交由 StbCodec 兜底解码（其嗅探覆盖 HDR 魔数）。
                return ImageFormat::Unknown;
            }
        }
    }
    if (header.size() >= 2 && header[0] == 'B' && header[1] == 'M') {
        return ImageFormat::BMP;
    }
    if (header.size() >= 4 && header[0] == 'R' && header[1] == 'I' && header[2] == 'F' && header[3] == 'F') {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): 字节流转字符串视图属预期类型双关
        const std::string_view head(reinterpret_cast<const char *>(header.data()),
                                    header.size() < 12 ? header.size() : 12);
        if (head.find("WEBP") != std::string_view::npos) {
            return ImageFormat::WebP;
        }
    }
    // NOLINTEND(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return ImageFormat::Unknown;
}

auto format_from_path(std::filesystem::path const &p) -> ImageFormat {
    std::string ext = p.extension().string();
    std::ranges::transform(ext, ext.begin(),
                           [](unsigned char c) -> char { return static_cast<char>(std::tolower(c)); });
    if (ext == ".png") {
        return ImageFormat::PNG;
    }
    if (ext == ".jpg" || ext == ".jpeg") {
        return ImageFormat::JPEG;
    }
    if (ext == ".gif") {
        return ImageFormat::GIF;
    }
    if (ext == ".bmp") {
        return ImageFormat::BMP;
    }
    if (ext == ".webp") {
        return ImageFormat::WebP;
    }
    if (ext == ".svg") {
        return ImageFormat::SVG;
    }
    return ImageFormat::Unknown;
}

// ---------------------------------------------------------------------------
// 内部辅助（文件级）
// ---------------------------------------------------------------------------

namespace {

auto read_file_bytes(const std::filesystem::path &p) -> Result<std::vector<std::uint8_t>> {
    // 目录必须先拦：POSIX 下 open(O_RDONLY) 对目录会**成功**，读取时才报 EISDIR，而 libstdc++
    // 的 basic_filebuf::underflow 对此无条件抛出 ios_base::failure（不检查流的异常掩码）。
    // 若不提前拦掉，「把目录当图片加载」这类非法输入会让异常逃出 Image::load。
    // （Windows 上 ifstream 打开目录直接失败，故该差异只在 Linux/WSL 上暴露。）
    std::error_code dir_ec;
    if (std::filesystem::is_directory(p, dir_ec)) {
        return make_error_raw(ErrorCode::IOFileNotFound, std::string("image decode: not a regular file ") + p.string());
    }
    std::ifstream f(p, std::ios::binary);
    if (!f.is_open()) {
        return make_error_raw(ErrorCode::IOFileNotFound, std::string("image decode: cannot open ") + p.string());
    }
    std::vector<std::uint8_t> buf;
    try {
        buf.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    } catch (const std::ios_base::failure &) {
        // 读到一半的 I/O 失败（EISDIR / EIO / EACCES 等）同样降级为 Result 错误，不外抛。
        return make_error_raw(ErrorCode::IOFileNotFound, std::string("image decode: cannot read ") + p.string());
    }
    if (buf.empty()) {
        return make_error_raw(ErrorCode::IOFileNotFound, std::string("image decode: empty file ") + p.string());
    }
    return buf;
}

/// @brief 本构建里是否存在能解该容器格式的通路（专用编解码器或通用兜底）。
/// @param codecs 已注册的编解码器序列。
/// @param fmt 嗅探得到的容器格式（Unknown 时调用方不应询问）。
/// @return 任一可解码器主责该格式、或兜底解码器覆盖该格式时为 true。
auto format_has_decoder(const std::vector<std::shared_ptr<ImageCodec>> &codecs, ImageFormat fmt) -> bool {
    for (const auto &c : codecs) {
        if (c->can_decode() && c->format() == fmt) {
            return true;
        }
    }
    return stb_covers_format(fmt);
}

auto decode_bytes(const std::vector<std::shared_ptr<ImageCodec>> &codecs, std::span<const std::uint8_t> data,
                  const DecodeOptions &opt) -> Result<Image> {
    // 第一遍：按嗅探匹配的解码器优先
    for (const auto &c : codecs) {
        if (c->can_decode() && c->sniff(data)) {
            if (auto r = c->decode(data, opt)) {
                return r;
            }
        }
    }
    // 兜底：未嗅探命中的解码器逐个尝试（如嗅探不可靠的格式）
    for (const auto &c : codecs) {
        if (c->can_decode() && !c->sniff(data)) {
            if (auto r = c->decode(data, opt)) {
                return r;
            }
        }
    }
    // 全部候选都解不出来时，必须把「本构建没有该格式的解码通路」与「字节本身坏了」分开报：
    // 前者宿主补一个构建开关即可挽回，后者只能换文件。两者报同一句话会让宿主把「没编 WebP」
    // 误判成「图片损坏」，进而去查数据而不是查构建配置（默认构建三个 AURORA_ENABLE_IMAGE_* 全 OFF，
    // WebP 正是唯一会走到这条分支的格式）。
    const ImageFormat sniffed = detect_format(data);
    if (sniffed != ImageFormat::Unknown && !format_has_decoder(codecs, sniffed)) {
        return make_error_raw(ErrorCode::GeneralNotSupported,
                              std::string("no decoder for ") + std::string(format_name(sniffed)) +
                                  " in this build (enable the matching AURORA_ENABLE_IMAGE_* option)");
    }
    return make_error_raw(ErrorCode::IOImageDecodeFailed, "no registered codec could decode the image");
}

auto decode_animated_bytes(const std::vector<std::shared_ptr<ImageCodec>> &codecs, std::span<const std::uint8_t> data,
                           const DecodeOptions &opt) -> Result<AnimatedImage> {
    for (const auto &c : codecs) {
        if (c->can_decode() && c->sniff(data)) {
            if (auto r = c->decode_animated(data, opt)) {
                return r;
            }
        }
    }
    // 无动图解码器时，回退到单帧静态图
    auto img = decode_bytes(codecs, data, opt);
    if (!img) {
        return img.error();
    }
    AnimatedImage anim;
    anim.width = img.value().width;
    anim.height = img.value().height;
    anim.frames.emplace_back(ImageFrame{.image = std::make_shared<Image>(std::move(img.value())),
                                        .duration = std::chrono::milliseconds(0),
                                        .blend = 0,
                                        .dispose = 0});
    return anim;
}  // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks) 误报：std::shared_ptr/std::optional 移动后控制块由 RAII 管理，_Rep
   // 无泄漏

}  // namespace

// ---------------------------------------------------------------------------
// 注册表实现（PIMPL）
// ---------------------------------------------------------------------------

struct ImageCodecRegistry::Impl {
    std::vector<std::shared_ptr<ImageCodec>> codecs;
};

ImageCodecRegistry::ImageCodecRegistry() : impl_(std::make_shared<Impl>()) {
    // 基础编解码器（始终可用）
    register_codec(create_bmp_codec());
    register_codec(create_svg_codec());
    register_codec(create_stb_codec());
    register_codec(create_png_write_codec());

    // 外部编解码器（按构建开关条件接入）
#ifdef AURORA_ENABLE_IMAGE_JPEG
    register_codec(create_jpeg_turbo_codec());
#endif
#ifdef AURORA_ENABLE_IMAGE_WEBP
    register_codec(create_webp_codec());
#endif
#ifdef AURORA_ENABLE_IMAGE_PNG
    register_codec(create_png_wuffs_codec());
    register_codec(create_gif_wuffs_codec());
#endif
}

auto ImageCodecRegistry::instance() -> ImageCodecRegistry & {
    static ImageCodecRegistry reg;
    return reg;
}

auto ImageCodecRegistry::register_codec(std::shared_ptr<ImageCodec> codec) const -> void {
    if (codec) {
        impl_->codecs.push_back(std::move(codec));
    }
}

auto ImageCodecRegistry::decode_file(const std::filesystem::path &p, const DecodeOptions &opt) const -> Result<Image> {
    auto buf = read_file_bytes(p);
    if (!buf) {
        return buf.error();
    }
    return decode_bytes(impl_->codecs, buf.value(), opt);
}

auto ImageCodecRegistry::decode_memory(std::span<const std::uint8_t> data, const DecodeOptions &opt) const
    -> Result<Image> {
    return decode_bytes(impl_->codecs, data, opt);
}

auto ImageCodecRegistry::decode(const ImageSource &src, const DecodeOptions &opt) const -> Result<Image> {
    if (src.kind == ImageSource::Kind::File) {
        return decode_file(src.path, opt);
    }
    return decode_memory(src.memory, opt);
}

auto ImageCodecRegistry::decode_animated_file(const std::filesystem::path &p, const DecodeOptions &opt) const
    -> Result<AnimatedImage> {
    auto buf = read_file_bytes(p);
    if (!buf) {
        return buf.error();
    }
    return decode_animated_bytes(impl_->codecs, buf.value(), opt);
}

auto ImageCodecRegistry::decode_animated_memory(std::span<const std::uint8_t> data, const DecodeOptions &opt) const
    -> Result<AnimatedImage> {
    return decode_animated_bytes(impl_->codecs, data, opt);
}

auto ImageCodecRegistry::decode_animated(const ImageSource &src, const DecodeOptions &opt) const
    -> Result<AnimatedImage> {
    if (src.kind == ImageSource::Kind::File) {
        return decode_animated_file(src.path, opt);
    }
    return decode_animated_memory(src.memory, opt);
}

auto ImageCodecRegistry::encode(const Image &img, const EncodeOptions &opt) const -> Result<std::vector<std::uint8_t>> {
    const ImageFormat fmt = opt.format;
    for (const auto &c : impl_->codecs) {
        if (c->can_encode() && c->format() == fmt) {
            return c->encode(img, opt);
        }
    }
    // 未指定格式时，回退到任意可用编码器（默认 PNG）
    if (fmt == ImageFormat::Unknown) {
        for (const auto &c : impl_->codecs) {
            if (c->can_encode()) {
                return c->encode(img, opt);
            }
        }
    }
    return make_error_raw(ErrorCode::GeneralNotSupported, "no encoder available for the requested image format");
}

auto ImageCodecRegistry::save(const Image &img, const std::filesystem::path &p, const EncodeOptions &opt) const
    -> Result<bool> {
    EncodeOptions o = opt;
    if (o.format == ImageFormat::Unknown) {
        o.format = format_from_path(p);
        if (o.format == ImageFormat::Unknown) {
            o.format = ImageFormat::PNG;
        }
    }
    auto bytes = encode(img, o);
    if (!bytes) {
        return bytes.error();
    }
    std::ofstream f(p, std::ios::binary);
    if (!f.is_open()) {
        return make_error_raw(ErrorCode::IOFileNotFound, std::string("image save: cannot open ") + p.string());
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): 字节序列写文件属预期类型双关
    f.write(reinterpret_cast<const char *>(bytes.value().data()), static_cast<std::streamsize>(bytes.value().size()));
    if (!f.good()) {
        return make_error_raw(ErrorCode::IOFileNotFound, "image save: write incomplete");
    }
    return Result<bool>{true};
}

auto ImageCodecRegistry::decode_async(const ImageSource &src, const DecodeOptions &opt) const
    -> std::future<Result<Image>> {
    auto data = std::make_shared<std::vector<std::uint8_t>>();
    if (src.kind == ImageSource::Kind::File) {
        auto b = read_file_bytes(src.path);
        if (!b) {
            return std::async(std::launch::deferred, [err = b.error()]() -> Result<Image> { return err; });
        }
        *data = std::move(b.value());
    } else {
        *data = src.memory;
    }
    auto codecs = impl_->codecs;
    auto job = [codecs, data, opt]() -> Result<Image> { return decode_bytes(codecs, *data, opt); };
#if AURORA_CAP_THREADS == 0
    // 无线程能力构建（Emscripten 未开 `-pthread`）：`std::async(launch::async)` 不是「解码失败」
    // 而是起线程即抛 `std::system_error`——异步承诺在此平台本就不成立。改交惰性 future：
    // 不抛、提交时零开销，首次 `get()`/`wait()` 在调用线程就地解出（单线程宿主的如实语义）。
    return std::async(std::launch::deferred, std::move(job));
#else
    return std::async(std::launch::async, std::move(job));
#endif
}

auto ImageCodecRegistry::registered() const -> std::vector<std::string> {
    std::vector<std::string> names;
    names.reserve(impl_->codecs.size());
    for (const auto &c : impl_->codecs) {
        names.emplace_back(c->name());
    }
    return names;
}

}  // namespace aurora::image