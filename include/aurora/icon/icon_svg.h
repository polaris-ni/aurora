#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "aurora/core/image.h"
#include "aurora/core/result.h"

namespace aurora::icon {

/// @brief SVG 图标解析缓存：按源字节内容摘要为键的 LRU，缓存 `parse_svg_shapes` 的解析产物。
///
/// 矢量直绘与目标尺寸 / 着色 / 设备像素比解耦——这三者不再进缓存键（旧位图缓存按
/// 「内容 + 尺寸 + 着色」三维缓存光栅位图，任一变化即整张重栅）。键为 64 位内容摘要，
/// 值为 `SvgShapeDoc`（用户坐标形状表），字节口径按形状点数近似。不与 `ImageCache`
/// 合并——后者以路径字符串为键、经 `Image::load` 解码，合并会污染其 64 MB 预算口径
/// 与命中统计。满时按字节封顶淘汰最久未用项并写诊断日志。
/// @note Thread: main-thread only
/// @note Side-effects: 写进程级缓存单例
class SvgIconCache {
  public:
    /// @brief 默认字节上限：4 MB，独立于 `ImageCache` 的 64 MB 预算。
    static constexpr std::size_t AURORA_ICON_SVG_CACHE_MAX_BYTES = std::size_t{4U} * 1024U * 1024U;

    /// @brief 进程级单例。
    /// @return 缓存单例引用。
    [[nodiscard]] static auto instance() -> SvgIconCache &;

    /// @brief 取解析产物：命中则直接复用，未命中则校验白名单后解析并入缓存。
    /// @param source SVG 源字节；空源判定为不支持。
    /// @return 命中或新解析的形状文档；特性不支持返回 `icon-svg-unsupported`，解析失败返回其源错误。
    [[nodiscard]] static auto get_or_parse(const std::vector<std::uint8_t> &source) -> Result<SvgShapeDoc>;

    /// @brief 清空全部缓存项。
    auto clear() -> void;

    /// @brief 当前缓存占用的字节数（形状几何与簿记开销的近似）。
    /// @return 已占用字节。
    [[nodiscard]] auto size_bytes() const -> std::size_t;

    /// @brief 当前缓存条目数。
    /// @return 条目数。
    [[nodiscard]] auto size() const -> std::size_t;

  private:
    struct Entry {
        SvgShapeDoc doc;
        std::size_t bytes = 0;
        std::list<std::uint64_t>::iterator lru_it;
    };

    SvgIconCache() = default;

    std::list<std::uint64_t> lru_;
    std::unordered_map<std::uint64_t, Entry> map_;
    std::size_t bytes_ = 0;
};

/// @brief 按特性白名单校验 SVG 源：内置解析只支持 SVG 子集。
///
/// 拒绝内嵌位图（`<image`）、外部对象（`<foreignObject`）、滤镜（`<filter`）、脚本（`<script`）
/// 等本库解析器不实现的特性；空源或非法包装同样拒绝。
/// @param src SVG 源字节。
/// @return 通过校验为空 `Result`；不通过返回 `icon-svg-unsupported`。
[[nodiscard]] auto validate_svg_whitelist(std::string_view src) -> Result<void>;

}  // namespace aurora::icon
