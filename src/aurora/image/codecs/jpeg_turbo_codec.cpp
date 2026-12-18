#include <algorithm>
#include <vector>

#include "aurora/image/image_codec.h"

// libjpeg-turbo 提供 jpeg_mem_src / jpeg_mem_dest（内存源/目标管理器）。
#ifdef AURORA_ENABLE_IMAGE_JPEG

// libjpeg-turbo 为 C 库，须 C 链接；jpeglib.h 内部已自带 extern "C" 保护，
// 此处外层包裹为防御性冗余，确保任何包含路径下符号链接正确。
extern "C" {
#include <jpeglib.h>
}

#include "aurora/core/image.h"

namespace aurora::image {

namespace {

// libjpeg 的错误恢复不走返回值：ERREXIT 宏调用 error_exit 后假定其不返回。
// 标准做法是回调里 longjmp 回 setjmp 点，但 MSVC 的 longjmp 会对中间帧做 SEH
// 展开（__FrameHandler4::FrameUnwindToState），libjpeg 的 C 帧与其展开状态不
// 一致时会直接段错误（Debug CRT 实锤：喂垃圾字节 ⇒ 解码失败路径崩进程）。改
// 用 C++ 异常穿越 libjpeg 的 C 帧：MSVC x64 / MinGW x64（SEH）与 Linux x64
// （C 代码默认带 unwind 表）三条工具链均可正常展开，且局部对象的析构随之
// 正确执行。注册中心的兜底解码会把任意非图像字节喂进来，因此失败路径必须
// 对任何输入都安全。
struct JpegError {};

void jpeg_error_exit(j_common_ptr /*cinfo*/) { throw JpegError{}; }

class JpegTurboCodec : public ImageCodec {
  public:
    [[nodiscard]] auto name() const -> std::string_view override { return "jpeg-turbo"; }
    [[nodiscard]] auto format() const -> ImageFormat override { return ImageFormat::JPEG; }
    [[nodiscard]] auto can_decode() const -> bool override { return true; }
    [[nodiscard]] auto can_encode() const -> bool override { return true; }

    [[nodiscard]] auto sniff(std::span<const std::uint8_t> h) const -> bool override {
        return h.size() >= 3 && h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF;
    }

    [[nodiscard]] auto decode(std::span<const std::uint8_t> data, const DecodeOptions & /*opt*/) const
        -> Result<Image> override {
        Image img;
        jpeg_decompress_struct cinfo{};
        jpeg_error_mgr err{};
        cinfo.err = jpeg_std_error(&err);
        cinfo.err->error_exit = jpeg_error_exit;
        try {
            jpeg_create_decompress(&cinfo);
            jpeg_mem_src(&cinfo, data.data(), static_cast<unsigned long>(data.size()));
            jpeg_read_header(&cinfo, TRUE);
            cinfo.out_color_space = JCS_EXT_RGBA;
            jpeg_start_decompress(&cinfo);

            const int w = static_cast<int>(cinfo.output_width);
            const int h = static_cast<int>(cinfo.output_height);
            const unsigned int row_stride = cinfo.output_width * static_cast<unsigned int>(cinfo.output_components);
            img.width = w;
            img.height = h;
            img.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);

            std::vector<std::uint8_t *> rows(static_cast<std::size_t>(h));
            for (int y = 0; y < h; ++y) {
                rows[static_cast<std::size_t>(y)] =
                    img.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(row_stride));  // NOLINT
            }
            while (cinfo.output_scanline < cinfo.output_height) {
                jpeg_read_scanlines(&cinfo, &rows[cinfo.output_scanline], cinfo.output_height - cinfo.output_scanline);
            }
            jpeg_finish_decompress(&cinfo);
            jpeg_destroy_decompress(&cinfo);
            return img;
        } catch (const JpegError &) {
            // create 之后任意时刻 destroy 都是文档化安全的（内部内存池统一回收）。
            jpeg_destroy_decompress(&cinfo);
            return make_error_raw(ErrorCode::IOImageDecodeFailed, "jpeg-turbo: decode failed");
        }
    }

    [[nodiscard]] auto encode(const Image &img, const EncodeOptions &opt) const
        -> Result<std::vector<std::uint8_t>> override {
        const int quality = opt.quality > 0 ? opt.quality : 90;
        jpeg_compress_struct cinfo{};
        unsigned char *out_buf = nullptr;
        unsigned long out_size = 0;
        try {
            jpeg_error_mgr err{};
            cinfo.err = jpeg_std_error(&err);
            cinfo.err->error_exit = jpeg_error_exit;
            jpeg_create_compress(&cinfo);
            jpeg_mem_dest(&cinfo, &out_buf, &out_size);

            cinfo.image_width = static_cast<JDIMENSION>(img.width);
            cinfo.image_height = static_cast<JDIMENSION>(img.height);
            cinfo.input_components = 4;
            cinfo.in_color_space = JCS_EXT_RGBA;
            jpeg_set_defaults(&cinfo);
            jpeg_set_quality(&cinfo, quality, TRUE);

            jpeg_start_compress(&cinfo, TRUE);
            const unsigned int row_stride = static_cast<unsigned int>(img.width) * 4U;
            std::vector<std::uint8_t *> rows(static_cast<std::size_t>(img.height));
            for (int y = 0; y < img.height; ++y) {
                rows[static_cast<std::size_t>(y)] =
                    const_cast<std::uint8_t *>(img.pixels.data()) +  // NOLINT
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(row_stride));
            }
            while (cinfo.next_scanline < cinfo.image_height) {
                jpeg_write_scanlines(&cinfo, &rows[cinfo.next_scanline], cinfo.image_height - cinfo.next_scanline);
            }
            jpeg_finish_compress(&cinfo);
            jpeg_destroy_compress(&cinfo);

            std::vector<std::uint8_t> out(out_size);
            std::copy_n(out_buf, out_size, out.data());
            free(out_buf);  // NOLINT(*-no-malloc)
            return out;
        } catch (const JpegError &) {
            jpeg_destroy_compress(&cinfo);
            // mem dest 的输出缓冲归调用方释放：错误路径已写入的部分同样要交还。
            free(out_buf);  // NOLINT(*-no-malloc)
            return make_error_raw(ErrorCode::IOImageEncodeFailed, "jpeg-turbo: encode failed");
        }
    }
};

}  // namespace

auto create_jpeg_turbo_codec() -> std::shared_ptr<ImageCodec> { return std::make_shared<JpegTurboCodec>(); }

}  // namespace aurora::image

#endif  // AURORA_ENABLE_IMAGE_JPEG
