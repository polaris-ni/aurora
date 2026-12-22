#include "aurora/icon/icon_svg.h"

#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "aurora/core/log.h"
#include "aurora/core/result.h"

namespace aurora::icon {
namespace {
/// @brief 把 SVG 源字节经 FNV-1a 折叠成 64 位摘要，作为缓存键。
/// @param src SVG 源字节。
/// @return 64 位内容摘要。
auto source_hash(const std::vector<std::uint8_t> &src) -> std::uint64_t {
    constexpr std::uint64_t fnv_offset = 1469598103934665603ULL;
    constexpr std::uint64_t fnv_prime = 1099511628211ULL;
    std::uint64_t h = fnv_offset;
    for (const std::uint8_t c : src) {
        h ^= static_cast<std::uint64_t>(c);
        h *= fnv_prime;
    }
    return h;
}

/// @brief 解析产物的近似字节口径：形状表按每形状固定簿记 + 点列浮点累计。
/// @param doc 解析产物。
/// @return 近似占用字节。
auto doc_bytes(const SvgShapeDoc &doc) -> std::size_t {
    std::size_t bytes = 64U;  // viewBox 与向量簿记
    for (const SvgShape &s : doc.shapes) {
        bytes += 96U + (s.pts.size() * sizeof(float));
    }
    return bytes;
}
}  // namespace

auto validate_svg_whitelist(std::string_view src) -> Result<void> {
    const bool empty = src.empty();
    const bool wraps_svg = src.find("<svg") != std::string_view::npos ||
                           (src.find("<?xml") != std::string_view::npos && src.find("svg") != std::string_view::npos);
    if (empty || !wraps_svg) {
        return make_error(ErrorCode::IconSvgUnsupported,
                          ErrorParams{{"detail", "source is empty or not an SVG document"}});
    }
    // 内置解析器不实现的特性：内嵌位图 / 外部对象 / 滤镜 / 脚本。
    const char *const unsupported[] = {"<image", "<foreignObject", "<filter", "<script", "<style"};
    for (const char *token : unsupported) {
        if (src.find(token) != std::string_view::npos) {
            return make_error(ErrorCode::IconSvgUnsupported,
                              ErrorParams{{"detail", std::string{"unsupported SVG feature: "} + token}});
        }
    }
    return Result<void>{};
}

auto SvgIconCache::instance() -> SvgIconCache & {
    static SvgIconCache cache;
    return cache;
}

auto SvgIconCache::get_or_parse(const std::vector<std::uint8_t> &source) -> Result<SvgShapeDoc> {
    const std::uint64_t key = source_hash(source);
    auto &self = instance();
    // 命中：移到 LRU 表头并复用。
    if (const auto hit = self.map_.find(key); hit != self.map_.end()) {
        self.lru_.splice(self.lru_.begin(), self.lru_, hit->second.lru_it);
        return hit->second.doc;
    }
    // 未命中：先白名单校验，再解析。
    const std::string_view src_view{
        reinterpret_cast<const char *>(source.data()),  // NOLINT(*-pro-type-reinterpret-cast)
        source.size()};
    if (const auto v = validate_svg_whitelist(src_view); !v.ok()) {
        return v.error();
    }
    auto doc = detail::parse_svg_shapes(source);
    if (!doc.ok()) {
        return doc.error();
    }

    Entry e{.doc = std::move(doc.value()), .bytes = 0U};
    e.bytes = doc_bytes(e.doc);
    self.lru_.push_front(key);
    e.lru_it = self.lru_.begin();
    const auto [it, ok] = self.map_.emplace(key, std::move(e));
    (void)ok;
    self.bytes_ += it->second.bytes;

    // 超字节上限：从 LRU 表尾淘汰最久未用项。
    while (self.bytes_ > AURORA_ICON_SVG_CACHE_MAX_BYTES && self.lru_.size() > 1U) {
        const std::uint64_t victim = self.lru_.back();
        const auto vit = self.map_.find(victim);
        if (vit == self.map_.end()) {
            self.lru_.pop_back();
            continue;
        }
        self.bytes_ -= vit->second.bytes;
        self.map_.erase(vit);
        self.lru_.pop_back();
        AURORA_LOG_WARN("icon.svg", "svg icon cache evicted entry (budget exceeded)");
    }
    return it->second.doc;
}

auto SvgIconCache::clear() -> void {
    map_.clear();
    lru_.clear();
    bytes_ = 0U;
}

auto SvgIconCache::size_bytes() const -> std::size_t { return bytes_; }

auto SvgIconCache::size() const -> std::size_t { return map_.size(); }
}  // namespace aurora::icon