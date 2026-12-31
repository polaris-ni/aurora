#include "aurora/render/font_discovery.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <ranges>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

#include "aurora/core/platform.h"
#include "aurora/render/freetype_library.h"

#include FT_MULTIPLE_MASTERS_H  // FT_Get_MM_Var / FT_Set_Var_Design_Coordinates（可变字体变轴）

namespace aurora::render {

namespace {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables, bugprone-throwing-static-initialization)
// 字体发现模块需要跨调用保持状态的全局可变容器；收敛在匿名命名空间内，不对外暴露。
std::unordered_map<std::string, std::vector<std::shared_ptr<FontFace>>> g_registry;
bool g_initialized = false;
int g_next_id = 1;

// resolve_faces 结果缓存：持有 shared_ptr 保证 FontFace 生命周期，
// 返回的裸指针由缓存的 shared_ptr 引用计数保活，避免每帧重复构造 vector + 去重。
std::unordered_map<std::string, std::vector<std::shared_ptr<FontFace>>> g_resolve_cache;
// 裸指针缓存：命中时直接返回已构造好的 vector<FontFace*>，零分配。
std::unordered_map<std::string, std::vector<FontFace *>> g_resolve_ptr_cache;

// 变轴派生面：键 = 基础面 id 序列 + 轴取值摘要。
//
// 派生面不在 g_registry 里（它没有族名，也不参与按字重排序），故必须先于所在缓存被显式
// 释放 FT_Face：FontFace 本身不拥有 face 句柄（句柄由 registry / 平台字体管理器持有），
// 派生面没有这样的持有者，只能自持一份。
std::unordered_map<std::string, std::vector<std::shared_ptr<FontFace>>> g_variation_cache;
std::unordered_map<std::string, std::vector<FontFace *>> g_variation_ptr_cache;
std::vector<std::shared_ptr<FontFace>> g_variation_owned;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables, bugprone-throwing-static-initialization)

/// @brief 释放全部派生面并清空变轴缓存。
///
/// 释放顺序：先 `FT_Done_Face` 再清容器。派生面的 FT_Face 只由本模块持有，漏掉这一步就是
/// 每换一次轴泄漏一个 face（字体字节共用，face 结构本身几十 KB）。
auto clear_variation_cache() -> void {
    for (auto &ff : g_variation_owned) {
        if (ff && (ff->face != nullptr)) {
            FT_Done_Face(ff->face);
            ff->face = nullptr;
        }
    }
    g_variation_owned.clear();
    g_variation_cache.clear();
    g_variation_ptr_cache.clear();
}

auto invalidate_resolve_cache() -> void {
    g_resolve_cache.clear();
    g_resolve_ptr_cache.clear();
    clear_variation_cache();
}

auto make_face_from_memory(std::vector<std::uint8_t> bytes) -> std::shared_ptr<FontFace> {
    const FT_Library lib = ft_library();  // NOLINT
    if (lib == nullptr) {
        return nullptr;
    }
    auto ff = std::make_shared<FontFace>();
    ff->mem = std::make_shared<std::vector<std::uint8_t>>(std::move(bytes));
    if (FT_New_Memory_Face(lib, ff->mem->data(), static_cast<FT_Long>(ff->mem->size()), 0, &ff->face) != 0) {
        return nullptr;
    }
    if (FT_Select_Charmap(ff->face, FT_ENCODING_UNICODE) != 0) {
        ff->face->charmap = (ff->face->charmaps != nullptr) ? *ff->face->charmaps : nullptr;
    }
    // 按 OS/2 style_flags 判定字重：bold 文件记 700，其余 400。供 resolve_faces 按字重选面。
    ff->weight = (std::cmp_not_equal(ff->face->style_flags & FT_STYLE_FLAG_BOLD, 0U)) ? 700 : 400;
    ff->id = g_next_id++;
    return ff;
}

auto make_face_from_file(const std::string &path) -> std::shared_ptr<FontFace> {
    const FT_Library lib = ft_library();  // NOLINT
    if (lib == nullptr) {
        return nullptr;
    }
    auto ff = std::make_shared<FontFace>();
    const FT_Error err = FT_New_Face(lib, path.c_str(), 0, &ff->face);
    if (err != 0) {
        return nullptr;
    }
    // 记住来源路径：变轴派生需要按同一来源另开一个 face 实例（同 file → 再 FT_New_Face 一次）。
    ff->path = path;
    // 偏好 Unicode 字符映射，确保 FT_Get_Char_Index 对 CJK/Unicode 码点正确命中。
    if (FT_Select_Charmap(ff->face, FT_ENCODING_UNICODE) != 0) {
        ff->face->charmap = (ff->face->charmaps != nullptr) ? *ff->face->charmaps : nullptr;
    }
    ff->weight = (std::cmp_not_equal(ff->face->style_flags & FT_STYLE_FLAG_BOLD, 0U)) ? 700 : 400;
    ff->id = g_next_id++;
    return ff;
}

auto push_face(const std::string &family, const std::shared_ptr<FontFace> &ff) -> void {
    if (ff) {
        g_registry[family].push_back(ff);
    }
}

// ---- 系统字体目录 catalog（族名 → 字体文件）----
//
// 为什么要有它：默认链与 generic 族（`serif` / `monospace`）的解析都以本 catalog 为唯一
// 事实来源——`list_font_families()` 的同源保证要求「枚举出来的族一定解析得到面」，默认链
// 的平台偏好族与 CJK 覆盖族也取自同一次扫描。catalog 只记位置，`resolve_faces` 未命中时
// 按目录懒物化该族；`list_font_families` 需要判等宽时才临时开面（量完即关）。

/// @brief 一个字体族的来源（文件 + face 下标）。
struct FontSource {
    std::string path;  ///< 字体文件绝对路径。
    int index = 0;  ///< 文件内的 face 下标（`.ttc` 集合字体；首版只取 0，见 scan 处注释）。
};

// 静态存储期的容器构造若抛出，进程无法恢复；同`software_rhi.cpp` / `debug_runtime.cpp`
// 的既有取舍：进程级缓存不值得为「构造失败」建一套恢复路径，分配失败即终止。
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables, bugprone-throwing-static-initialization)
std::unordered_map<std::string, std::vector<FontSource>> g_catalog;
bool g_catalog_scanned = false;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables, bugprone-throwing-static-initialization)

/// @brief 等宽判定的度量像素尺寸：只用于比较 advance 是否相等，取值本身无语义。
constexpr int AURORA_MONOSPACE_PROBE_PX = 16;

/// @brief 系统字体目录（按平台）。三平台同口径：目录扫描 + `FT_Face::family_name`。
/// @return 该平台的字体目录候选根（不存在者由调用方跳过）；WASM / 其余平台为空表。
auto system_font_roots() -> std::vector<std::string> {
    std::vector<std::string> roots;
#ifdef AURORA_PLATFORM_WINDOWS
    // Windows 的系统字体目录是固定位置（`GetWindowsDirectory` 引入 shell32 依赖不值得）。
    roots.emplace_back("C:\\Windows\\Fonts");
#elif defined(AURORA_PLATFORM_LINUX)
    roots.emplace_back("/usr/share/fonts");
    roots.emplace_back("/usr/local/share/fonts");
    if (const char *home = std::getenv("HOME"); (home != nullptr) && (*home != '\0')) {
        roots.emplace_back(std::string(home) + "/.fonts");
        roots.emplace_back(std::string(home) + "/.local/share/fonts");
    }
#elif defined(AURORA_PLATFORM_MACOS)
    roots.emplace_back("/System/Library/Fonts");
    roots.emplace_back("/Library/Fonts");
    if (const char *home = std::getenv("HOME"); (home != nullptr) && (*home != '\0')) {
        roots.emplace_back(std::string(home) + "/Library/Fonts");
    }
#endif
    return roots;
}

// ---- generic 族偏好表（按平台；三平台同机制、仅数据不同）----
//
// 默认链与 `serif` / `monospace` 不再持硬编码候选文件清单：本处只声明「该 generic 族在本
// 平台依次偏好哪些族名」，表条目经与 `list_font_families()` 同一条 catalog 懒物化路径解析
// （同源不变量），未安装的族跳过（无害）；全部落空时默认链为空，上层回退内置 BitmapFont。
// WASM（浏览器无文件系统可扫）与其余未知平台给空表。族名取 `FT_Face::family_name` 口径，
// Windows 条目以本机实测定名，其余平台按发行版惯例列出、由 CI 与真机补证。

/// @brief `sans-serif`（含默认链首段）在该平台的偏好族序列。
auto sans_preference_families() -> std::span<const char *const> {
#ifdef AURORA_PLATFORM_WINDOWS
    static constexpr std::array FAMILIES{"Segoe UI", "Segoe UI Variable", "Arial", "Tahoma"};
#elif defined(AURORA_PLATFORM_LINUX)
    static constexpr std::array FAMILIES{"Noto Sans", "DejaVu Sans", "Liberation Sans", "FreeSans"};
#elif defined(AURORA_PLATFORM_MACOS)
    static constexpr std::array FAMILIES{"Helvetica Neue", "Helvetica", "Arial"};
#else
    static constexpr std::array<const char *, 0> FAMILIES{};
#endif
    return FAMILIES;
}

/// @brief `serif` 在该平台的偏好族序列。
auto serif_preference_families() -> std::span<const char *const> {
#ifdef AURORA_PLATFORM_WINDOWS
    static constexpr std::array FAMILIES{"Times New Roman", "Cambria", "Georgia"};
#elif defined(AURORA_PLATFORM_LINUX)
    static constexpr std::array FAMILIES{"Noto Serif", "DejaVu Serif", "Liberation Serif", "FreeSerif"};
#elif defined(AURORA_PLATFORM_MACOS)
    static constexpr std::array FAMILIES{"Times New Roman", "Georgia", "Palatino"};
#else
    static constexpr std::array<const char *, 0> FAMILIES{};
#endif
    return FAMILIES;
}

/// @brief `monospace` / `mono` 在该平台的偏好族序列。
auto mono_preference_families() -> std::span<const char *const> {
#ifdef AURORA_PLATFORM_WINDOWS
    static constexpr std::array FAMILIES{"Cascadia Code", "Cascadia Mono", "Consolas", "Courier New"};
#elif defined(AURORA_PLATFORM_LINUX)
    static constexpr std::array FAMILIES{"Noto Sans Mono", "DejaVu Sans Mono", "Liberation Mono", "FreeMono"};
#elif defined(AURORA_PLATFORM_MACOS)
    static constexpr std::array FAMILIES{"Menlo", "Monaco", "Courier New"};
#else
    static constexpr std::array<const char *, 0> FAMILIES{};
#endif
    return FAMILIES;
}

/// @brief CJK 覆盖族序列（默认链尾段，保中日韩请求非 tofu；覆盖拉丁之外的全部 CJK 码位由
///        `find_glyph` 的缺字回退语义自行命中，序列仅决定先看哪一族）。
auto cjk_preference_families() -> std::span<const char *const> {
#ifdef AURORA_PLATFORM_WINDOWS
    static constexpr std::array FAMILIES{"Microsoft YaHei", "Microsoft YaHei UI", "SimSun",
                                         "MS Gothic",       "Malgun Gothic",      "Yu Gothic UI"};
#elif defined(AURORA_PLATFORM_LINUX)
    static constexpr std::array FAMILIES{"Noto Sans CJK SC",   "Noto Sans CJK JP",    "Noto Sans CJK TC",
                                         "Noto Sans CJK KR",   "WenQuanYi Micro Hei", "WenQuanYi Zen Hei",
                                         "Droid Sans Fallback"};
#elif defined(AURORA_PLATFORM_MACOS)
    static constexpr std::array FAMILIES{"PingFang SC",         "Hiragino Sans GB", "Songti SC",
                                         "Apple SD Gothic Neo", "Aqua Kana",        "Arial Unicode MS"};
#else
    static constexpr std::array<const char *, 0> FAMILIES{};
#endif
    return FAMILIES;
}

/// @brief 是否是可扫描的字体文件扩展名。
/// @param path 文件路径。
/// @return 是 `.ttf` / `.ttc` / `.otf`（小写后比较）时返回 true。
[[nodiscard]] auto is_font_file(const std::filesystem::path &path) -> bool {
    const std::string ext = path.extension().string();
    return (ext == ".ttf") || (ext == ".ttc") || (ext == ".otf");
}

/// @brief 扫描系统字体目录，填 `g_catalog`（族名 → 来源）。幂等：只扫一次。
///
/// 只取每个文件的 **face 0**：`.ttc` 集合字体里同一族的 Regular / Bold / Italic 各占一个 face，
/// 全量遍历会把同一个族名重复登记多次且显著拉长扫描；首版取首面即够用（族名与等宽性都由它决定），
/// 需要按字重分裂时再扩。扫描失败（权限 / 目录不存在）静默跳过——字体目录不可读不是致命错误。
auto ensure_catalog_scanned() -> void {
    if (g_catalog_scanned) {
        return;
    }
    g_catalog_scanned = true;
    const FT_Library lib = ft_library();
    if (lib == nullptr) {
        return;
    }
    for (const std::string &root : system_font_roots()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec)) {
            continue;
        }
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root, ec)) {
            if (ec || !entry.is_regular_file(ec) || !is_font_file(entry.path())) {
                continue;
            }
            FT_Face probe = nullptr;
            if (FT_New_Face(lib, entry.path().string().c_str(), 0, &probe) != 0) {
                continue;
            }
            // 解引用取首字符而非 `family_name[0]`：后者是下标运算（指针算术），门禁拦。
            if ((probe->family_name != nullptr) && (*probe->family_name != '\0')) {
                g_catalog[probe->family_name].push_back(FontSource{.path = entry.path().string(), .index = 0});
            }
            FT_Done_Face(probe);
        }
    }
}

/// @brief 以**度量**判定一个面是否等宽。
///
/// 判据：同一像素尺寸下，代表性码点 `'i'`（窄）/ `'W'`（宽）/ `'0'`（数字）的 advance **全等**。
/// 只比 `'0'` 会把「数字等宽但字母不等宽」的比例字体误判成等宽，故三个码点都要量。
/// @param face 待判定的 FT_Face（须已可用）。
/// @return 度量可得且三者全等时 true；度量不可得时 false（由调用方决定要不要用族名兜底）。
[[nodiscard]] auto advances_are_uniform(FT_Face face) -> bool {
    if (FT_Set_Pixel_Sizes(face, 0, AURORA_MONOSPACE_PROBE_PX) != 0) {
        return false;
    }
    int reference = -1;
    for (const FT_ULong cp : {static_cast<FT_ULong>('i'), static_cast<FT_ULong>('W'), static_cast<FT_ULong>('0')}) {
        if (FT_Load_Char(face, cp, FT_LOAD_NO_HINTING) != 0) {
            return false;
        }
        const int advance = static_cast<int>(face->glyph->metrics.horiAdvance);
        if (reference < 0) {
            reference = advance;
        } else if (advance != reference) {
            return false;
        }
    }
    return reference >= 0;
}

/// @brief 族名是否像等宽族（**仅**作度量不可得时的补充命中）。
/// @param family 族名。
/// @return 名字含等宽线索时 true。
[[nodiscard]] auto family_name_looks_monospace(const std::string &family) -> bool {
    const std::string lower = [&] {
        std::string s = family;
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }();
    return lower.find("mono") != std::string::npos;
}

/// @brief 判定一个族是否等宽：**以度量为准，族名只在度量不可得时补充命中**。
/// @param family 族名（量不到时的兜底依据）。
/// @param face 该族的一个面；nullptr 表示无面可用。
/// @return 是否等宽。
[[nodiscard]] auto family_is_monospace(const std::string &family, FT_Face face) -> bool {
    if (face == nullptr) {
        return family_name_looks_monospace(family);
    }
    // 度量可得即**只看度量**：名字叫 Mono 但度量非等宽的族必须判 false，否则测试只覆盖到名字表。
    return advances_are_uniform(face);
}

/// @brief 按 catalog 把一个系统字体族的面加载并注册进 `g_registry`。
/// @param family 族名。
/// @return 是否至少注册了一个面。
auto materialize_catalog_family(const std::string &family) -> bool {
    ensure_catalog_scanned();
    const auto it = g_catalog.find(family);
    if (it == g_catalog.end()) {
        return false;
    }
    bool any = false;
    for (const FontSource &src : it->second) {
        auto ff = make_face_from_file(src.path);
        if (ff) {
            push_face(family, ff);
            any = true;
        }
    }
    if (any) {
        invalidate_resolve_cache();
    }
    return any;
}
}  // namespace

auto init_font_discovery() -> void {
    if (g_initialized) {
        return;
    }
    g_initialized = true;
    if (ft_library() == nullptr) {
        return;
    }
    // 本函数不再注册任何内置字体：默认链 = 用户显式注册的默认键 → sans-serif 偏好族 →
    // CJK 覆盖族，全部按需经 catalog 懒物化（见 `resolve_faces` 的兜底段）。库零内置字体，
    // 无字体环境由上层回退内置 BitmapFont 保底。
}

auto shutdown_font_discovery() -> void {
    for (auto &item : g_registry | std::views::values) {
        for (const auto &ff : item) {
            if (ff && (ff->face != nullptr)) {
                FT_Done_Face(ff->face);
                ff->face = nullptr;
            }
        }
    }
    g_registry.clear();
    // 派生面先于注册表释放：它们的 FT_Face 只由本模块持有，注册表里没有它们的条目。
    clear_variation_cache();
    g_resolve_cache.clear();
    g_resolve_ptr_cache.clear();
    // 目录 catalog 的**自然失效点**：与注册表一起清空，下次调用重新扫描。调用方无需手动刷新。
    g_catalog.clear();
    g_catalog_scanned = false;
    g_initialized = false;
    ft_shutdown();
}

auto register_font_memory(const std::string &family, std::vector<std::uint8_t> bytes) -> void {
    init_font_discovery();
    push_face(family, make_face_from_memory(std::move(bytes)));
    invalidate_resolve_cache();
}

auto register_font_file(const std::string &family, const std::string &path) -> void {
    init_font_discovery();
    push_face(family, make_face_from_file(path));
    invalidate_resolve_cache();
}

auto set_default_font_file(const std::string &path) -> void {
    init_font_discovery();
    g_registry[""].clear();
    g_registry["sans-serif"].clear();
    const auto ff = make_face_from_file(path);
    if (ff) {
        g_registry[""].push_back(ff);
        g_registry["sans-serif"].push_back(ff);
    }
    invalidate_resolve_cache();
}

auto add_default_face(const std::shared_ptr<FontFace> &ff) -> void {
    init_font_discovery();
    if (ff) {
        g_registry[""].push_back(ff);
        g_registry["sans-serif"].push_back(ff);
    }
    invalidate_resolve_cache();
}

namespace {

/// @brief 分段解析的共享机械（`resolve_faces` / `resolve_family_faces` 复用）：
///        注册表去重追加、段内按请求字重稳定排序、裸指针序列与 owned 缓存同步。
struct SegmentBuilder {
    int weight = 0;  ///< 请求字重（段内排序的距离基准）。
    std::vector<std::shared_ptr<FontFace>> uniq;  ///< owned 序列（段序即最终序）。
    std::vector<FontFace *> *seen = nullptr;  ///< 裸指针序列（append 时同步积累，末尾 `sync_seen`）。

    /// @brief 把一个注册表键的面去重追加进序列（按裸指针地址去重，保留首现：链上族与主族
    ///        指向同一个面时只取首现）。
    auto append_family_faces(const std::string &key) -> void {
        const auto it = g_registry.find(key);
        if (it == g_registry.end()) {
            return;
        }
        for (auto &ff : it->second) {
            if (ff && std::ranges::find(*seen, ff.get()) == seen->end()) {
                seen->push_back(ff.get());
                uniq.push_back(ff);
            }
        }
    }

    /// @brief 追加一族并对其段内做字重稳定排序（精确字重优先、保持注册序），段间严格保序
    ///        ——「顺序即语义，框架不重排」。
    auto emit_segment(const std::string &key) -> void {
        const std::size_t begin = uniq.size();
        append_family_faces(key);
        if (uniq.size() > begin) {
            // 只重排本段（[begin, size)），已定格的前序段不受影响。
            std::vector<std::shared_ptr<FontFace>> seg(uniq.begin() + static_cast<std::ptrdiff_t>(begin), uniq.end());
            std::ranges::stable_sort(seg, [w = weight](const auto &a, const auto &b) {
                return std::abs(a->weight - w) < std::abs(b->weight - w);
            });
            std::copy(seg.begin(), seg.end(), uniq.begin() + static_cast<std::ptrdiff_t>(begin));
        }
    }

    /// @brief 排序结束后以 owned 缓存的最终序重建裸指针序列：返回给调用方的序列与
    ///        `g_resolve_cache` 严格同序（weight 参数因此对真实选面生效）。
    auto sync_seen() -> void {
        for (std::size_t i = 0; i < uniq.size(); ++i) {
            (*seen)[i] = uniq[i].get();
        }
    }
};

/// @brief 两级解析缓存查询（裸指针 → owned）：命中返回裸指针条目引用，未命中返回 nullptr。
///        owned 命中时从 shared_ptr 重建裸指针序列并写入裸指针缓存。
auto probe_resolve_cache(const std::string &cache_key) -> const std::vector<FontFace *> * {
    const auto pit = g_resolve_ptr_cache.find(cache_key);
    if (pit != g_resolve_ptr_cache.end()) {
        return &pit->second;
    }
    const auto cit = g_resolve_cache.find(cache_key);
    if (cit != g_resolve_cache.end()) {
        auto &ptrs = g_resolve_ptr_cache[cache_key];
        ptrs.reserve(cit->second.size());
        for (auto &sp : cit->second) {
            ptrs.push_back(sp.get());
        }
        return &ptrs;
    }
    return nullptr;
}

/// @brief 系统字体目录族的按需物化（已在注册表的族跳过）。目录扫描的族首次被请求时按目录
///        懒加载——这是「枚举出来的族一定解析得到面」这一同源保证的实现处。
auto ensure_family_loaded(const std::string &name) -> void {
    if (!name.empty() && !g_registry.contains(name)) {
        materialize_catalog_family(name);
    }
}

/// @brief generic 族名 → 平台偏好表：`serif` / `monospace` 是通用别名，按平台声明依次展开；
///        其余族名无 generic 表（空表）。
auto generic_table_for(const std::string &family) -> std::span<const char *const> {
    if (family == "serif") {
        return serif_preference_families();
    }
    if (family == "monospace" || family == "mono") {
        return mono_preference_families();
    }
    return {};
}

}  // namespace

auto resolve_faces(const std::string &family, FontWeight weight) -> const std::vector<FontFace *> & {
    // 空链与显式链共用同一条分段实现：主族 → 链族 → 默认链，段内按字重、段间严格保序。
    // 缓存键仍按「空链不带链编码」区分，与既有消费者观察到的缓存行为保持一致。
    return resolve_faces(family, weight, std::span<const std::string>{});
}

auto resolve_faces(const std::string &family, FontWeight weight, std::span<const std::string> fallback_families)
    -> const std::vector<FontFace *> & {
    init_font_discovery();
    const int weight_value = static_cast<int>(weight);
    const bool has_chain = !fallback_families.empty();
    // 缓存键 = family + 请求字重（不同字重的排序结果不同，须分别缓存）+ 回退链。
    // 空链时键**恰为** `family#weight`（不带任何链编码），与分段化之前的键逐字节相同 ⇒ 复用
    // 同一份缓存条目，既有消费者的缓存行为不变。
    std::string cache_key = family + "#" + std::to_string(weight_value);
    if (has_chain) {
        // 链编码用 U+001F（UNIT SEPARATOR）作分隔：它不是任何真实字体族名的字符，故不同的
        // 链组合不会撞出同一个键（族名含分隔符的病态情形除外，代价只是退化成一次多余解析）。
        cache_key += '\x1F';
        for (const auto &fb : fallback_families) {
            cache_key += fb;
            cache_key += '\x1F';
        }
    }
    if (const auto *hit = probe_resolve_cache(cache_key)) {
        return *hit;
    }

    // 按需物化主族、链上族、generic 表与默认链的 sans / CJK 表——全部走**同一条**目录懒加载
    // 路径（「表条目与链上族名同源于 list_font_families()」的实现处）。物化会整体失效解析缓存
    // （含下方将取的 seen 引用），故必须先于 seen 引用全部完成。
    const auto generic_table = generic_table_for(family);
    ensure_family_loaded(family);
    for (const auto &fb : fallback_families) {
        ensure_family_loaded(fb);
    }
    for (const char *f : generic_table) {
        ensure_family_loaded(f);
    }
    for (const char *f : sans_preference_families()) {
        ensure_family_loaded(f);
    }
    for (const char *f : cjk_preference_families()) {
        ensure_family_loaded(f);
    }

    SegmentBuilder builder{.weight = weight_value, .seen = &g_resolve_ptr_cache[cache_key]};

    // 分段排序的段序：主族 → generic 表 → 链族1 → … → 用户默认键（""/"sans-serif"/"default"）
    // → sans 表 → CJK 表。默认链只作尾部回落；「用户默认键优先于平台偏好族」是 `set_default_font`
    // 的覆盖语义所在，也是测试框架把确定性字体钉在链首的机制（平台真机与无头 CI 因此同一份字形）。
    if (!family.empty()) {
        builder.emit_segment(family);
        for (const char *f : generic_table) {
            builder.emit_segment(f);
        }
    }
    for (const auto &fb : fallback_families) {
        // 空串是默认链的键而非族名（`list_font_families` 明确不列出伪族名），链上出现空串按
        // 「解析不到面」跳过——否则等于把尾部回落提前，与调用方声明的顺序相悖。
        if (!fb.empty()) {
            builder.emit_segment(fb);
        }
    }
    // 默认链兜底：仍只作**尾部**回落，位置在整条链之后。
    builder.emit_segment("");
    builder.emit_segment("sans-serif");
    builder.emit_segment("default");
    for (const char *f : sans_preference_families()) {
        builder.emit_segment(f);
    }
    for (const char *f : cjk_preference_families()) {
        builder.emit_segment(f);
    }

    builder.sync_seen();
    g_resolve_cache[cache_key] = std::move(builder.uniq);
    return *builder.seen;
}

auto resolve_family_faces(const std::string &family, FontWeight weight) -> const std::vector<FontFace *> & {
    init_font_discovery();
    const int weight_value = static_cast<int>(weight);
    // 缓存键带 "#own" 后缀：与完整链解析（默认链兜底尾段参与）区分开。
    std::string cache_key = family + "#" + std::to_string(weight_value) + "#own";
    if (const auto *hit = probe_resolve_cache(cache_key)) {
        return *hit;
    }

    // 族自身语义只物化主族与 generic 表（sans / CJK 表属于默认链兜底，不属于「族自身」）。
    const auto generic_table = generic_table_for(family);
    ensure_family_loaded(family);
    for (const char *f : generic_table) {
        ensure_family_loaded(f);
    }

    SegmentBuilder builder{.weight = weight_value, .seen = &g_resolve_ptr_cache[cache_key]};
    // 伪族名（"" / "sans-serif" / "default"）的「族自身」= 对应注册键里用户显式注册的面
    // （emit_segment 对空键同样生效）；generic 族名再接偏好表展开——与完整链解析的主族段
    // 同构，仅去掉默认链兜底尾段。
    builder.emit_segment(family);
    for (const char *f : generic_table) {
        builder.emit_segment(f);
    }
    builder.sync_seen();
    g_resolve_cache[cache_key] = std::move(builder.uniq);
    return *builder.seen;
}

namespace {
/// @brief 按四字符标签在轴表里定位轴下标。
/// @param mm 轴表。
/// @param tag 四字符标签（如 "wght"）。
/// @return 轴下标；标签长度不为 4 或该轴上不存在时为 -1。
auto axis_index_of(const FT_MM_Var &mm, const std::string &tag) -> int {
    if (tag.size() != 4) {
        return -1;
    }
    const FT_ULong want = FT_MAKE_TAG(tag[0], tag[1], tag[2], tag[3]);
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic): `FT_MM_Var::axis` 是受
    // `num_axis` 约束的 C 侧定长数组（同 `derive_variable_face` 处的口径）。
    for (FT_UInt i = 0; i < mm.num_axis; ++i) {
        if (mm.axis[i].tag == want) {
            return static_cast<int>(i);
        }
    }
    // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return -1;
}

/// @brief 由基础面派生一个带设计坐标的同源 face。
/// @param base 基础面（须为可变字体）。
/// @param variations 请求的轴取值。
/// @return 派生面；非可变字体 / 无一条轴匹配 / 重开或设坐标失败时为空（调用方按原面直通）。
auto derive_variable_face(const FontFace &base, std::span<const FontVariation> variations)
    -> std::shared_ptr<FontFace> {
    if (base.face == nullptr || !FT_HAS_MULTIPLE_MASTERS(base.face)) {
        return nullptr;
    }
    FT_MM_Var *mm = nullptr;
    if (FT_Get_MM_Var(base.face, &mm) != 0 || mm == nullptr) {
        return nullptr;
    }
    const FT_UInt axis_count = mm->num_axis;
    // 未指定的轴取字体默认值而不是 0：0 对多数轴（如 wght）是越界值，会得到与「不指定」不同的结果。
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic): `FT_MM_Var::axis` 是 C 侧的
    // `axis[num_axis]`，下标由 `axis_count` 界内约束；FreeType 没有给出带边界的容器形态可换。
    std::vector<FT_Fixed> coords(axis_count);
    for (FT_UInt i = 0; i < axis_count; ++i) {
        coords[i] = mm->axis[i].def;
    }
    bool matched = false;
    int weight_axis_value = -1;
    for (const FontVariation &v : variations) {
        const int idx = axis_index_of(*mm, v.tag);
        if (idx < 0) {
            continue;
        }
        const auto &axis = mm->axis[static_cast<std::size_t>(idx)];
        const auto fixed = static_cast<FT_Fixed>(std::lround(static_cast<double>(v.value) * 65536.0));
        // 越界夹到轴声明范围：与 FT_Set_Var_Design_Coordinates 的容错口径一致，且不让调用方
        // 因「滑杆拖过头」拿到一个静默失效的坐标。
        coords[static_cast<std::size_t>(idx)] = std::clamp(fixed, axis.minimum, axis.maximum);
        if (v.tag == "wght") {
            weight_axis_value = static_cast<int>(std::lround(static_cast<double>(v.value)));
        }
        matched = true;
    }
    // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    const FT_Library lib = ft_library();  // NOLINT
    FT_Done_MM_Var(lib, mm);
    if (!matched) {
        return nullptr;  // 请求的轴这根字体一条都没有：不派生，调用方直通
    }
    auto ff = std::make_shared<FontFace>();
    ff->mem = base.mem;
    ff->path = base.path;
    const FT_Error err =
        (base.mem != nullptr)
            ? FT_New_Memory_Face(lib, base.mem->data(), static_cast<FT_Long>(base.mem->size()), 0, &ff->face)
            : FT_New_Face(lib, base.path.c_str(), 0, &ff->face);
    if (err != 0) {
        return nullptr;
    }
    if (FT_Select_Charmap(ff->face, FT_ENCODING_UNICODE) != 0) {
        ff->face->charmap = (ff->face->charmaps != nullptr) ? *ff->face->charmaps : nullptr;
    }
    if (FT_Set_Var_Design_Coordinates(ff->face, axis_count, coords.data()) != 0) {
        FT_Done_Face(ff->face);
        ff->face = nullptr;
        return nullptr;
    }
    // 字重：请求了 `wght` 轴时按轴取值记（该面此时**就是**目标字重），否则沿用基础面。
    // 上层用它判断「是否已有粗体面」以决定要不要叠合成粗体——若这里仍记基础面（多为 400），
    // 请求 weight>=600 的可变字体就会被「真实字重 + 合成加粗」双重加粗。
    ff->weight = (weight_axis_value >= 0) ? weight_axis_value : base.weight;
    ff->id = g_next_id++;
    return ff;
}
}  // namespace

auto resolve_variable_faces(const std::vector<FontFace *> &base, std::span<const FontVariation> variations)
    -> const std::vector<FontFace *> & {
    if (base.empty() || variations.empty()) {
        // 返回的就是上游 `resolve_faces` 的缓存条目本身（调用方传左值引用），生命周期由那份缓存
        // 保证；直通语义要求「同指针同序」，故不能按值返回一份拷贝。
        // NOLINTNEXTLINE(bugprone-return-const-ref-from-parameter)
        return base;
    }
    // 键 = 基础面 id 序列 + 轴取值摘要。id 由本模块单调分配、不复用，故「同来源同轴取值」
    // 必然命中同一条目；不同轴取值得到不同 id 序列之外的摘要，各自成条。
    std::string key;
    for (const FontFace *fc : base) {
        key += std::to_string(fc->id);
        key += ',';
    }
    key += '|';
    for (const FontVariation &v : variations) {
        key += v.tag;
        key += '=';
        key += std::to_string(v.value);
        key += ';';
    }
    const auto pit = g_variation_ptr_cache.find(key);
    if (pit != g_variation_ptr_cache.end()) {
        return pit->second;
    }
    std::vector<std::shared_ptr<FontFace>> owned;
    std::vector<FontFace *> ptrs;
    owned.reserve(base.size());
    ptrs.reserve(base.size());
    for (FontFace *fc : base) {
        auto derived = derive_variable_face(*fc, variations);
        if (derived) {
            ptrs.push_back(derived.get());
            g_variation_owned.push_back(derived);  // 自持引用：派生面没有别的持有者
            owned.push_back(std::move(derived));
        } else {
            ptrs.push_back(fc);  // 静态字体 / 无匹配轴：原样直通，不改任何输出
        }
    }
    if (owned.empty()) {
        // 一条轴都没匹配上：不建条目，直接返回上游列表——与「根本没请求变轴」逐位一致，
        // 也避免为每种无效请求各留一份缓存；生命周期同样由上游缓存保证。
        // NOLINTNEXTLINE(bugprone-return-const-ref-from-parameter)
        return base;
    }
    g_variation_cache.emplace(key, std::move(owned));
    auto &slot = g_variation_ptr_cache[key];
    slot = std::move(ptrs);
    return slot;
}

auto font_variation_axes(const std::string &family, FontWeight weight) -> std::vector<FontAxisInfo> {
    // 族自身面（不含默认链兜底尾段）：默认链的 sans / CJK 偏好族可含可变字体（如 Segoe UI
    // Variable），若走完整链解析，静态族的轴查询会被链尾可变面污染、返回错误的轴集合。
    const auto &faces = resolve_family_faces(family, weight);
    std::vector<FontAxisInfo> out;
    for (const FontFace *fc : faces) {
        if (fc == nullptr || fc->face == nullptr || !FT_HAS_MULTIPLE_MASTERS(fc->face)) {
            continue;  // 首个可变面即足够：同族各字重文件的轴集合通常相同
        }
        FT_MM_Var *mm = nullptr;
        if (FT_Get_MM_Var(fc->face, &mm) != 0 || mm == nullptr) {
            continue;
        }
        out.reserve(mm->num_axis);
        // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic): 同 `derive_variable_face`
        // 处的口径——`FT_MM_Var::axis` 是受 `num_axis` 约束的 C 侧定长数组。
        for (FT_UInt i = 0; i < mm->num_axis; ++i) {
            const auto &axis = mm->axis[i];
            FontAxisInfo info;
            info.tag =
                std::string{static_cast<char>((axis.tag >> 24) & 0xFFU), static_cast<char>((axis.tag >> 16) & 0xFFU),
                            static_cast<char>((axis.tag >> 8) & 0xFFU), static_cast<char>(axis.tag & 0xFFU)};
            info.name = (axis.name != nullptr) ? axis.name : "";
            info.min_value = static_cast<float>(axis.minimum) / 65536.0F;
            info.default_value = static_cast<float>(axis.def) / 65536.0F;
            info.max_value = static_cast<float>(axis.maximum) / 65536.0F;
            out.push_back(std::move(info));
        }
        // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        FT_Done_MM_Var(ft_library(), mm);
        break;
    }
    return out;
}

auto list_font_families(bool monospace_only) -> std::vector<FontFamilyInfo> {
    init_font_discovery();
    ensure_catalog_scanned();

    // 伪族名：默认链的键，不是族名（三者指向同一个 Noto Sans 面，列出来只会让下拉里出现
    // 三个等价项，其中一个还是空串）。
    const auto is_pseudo_family = [](const std::string &name) -> bool {
        return name.empty() || (name == "sans-serif") || (name == "default");
    };

    // 候选族 = 已注册族 ∪ 目录扫描到的族。后者此时尚未开面，等宽判定需要临时开一次。
    std::vector<std::string> names;
    names.reserve(g_registry.size() + g_catalog.size());
    for (const auto &key : g_registry | std::views::keys) {
        if (!is_pseudo_family(key)) {
            names.push_back(key);
        }
    }
    for (const auto &key : g_catalog | std::views::keys) {
        if (!is_pseudo_family(key) && !g_registry.contains(key)) {
            names.push_back(key);
        }
    }
    std::ranges::sort(names);
    names.erase(std::ranges::unique(names).begin(), names.end());

    std::vector<FontFamilyInfo> out;
    out.reserve(names.size());
    const FT_Library lib = ft_library();
    for (const std::string &name : names) {
        // 已注册族直接取面；目录扫描到的族临时开一个面量完即关（不常驻，避免持有上百个 face）。
        FT_Face probe = nullptr;
        int count = 0;
        const auto reg = g_registry.find(name);
        if (reg != g_registry.end()) {
            count = static_cast<int>(reg->second.size());
            if (!reg->second.empty()) {
                probe = reg->second.front()->face;
            }
        } else {
            const auto cat = g_catalog.find(name);
            if ((cat != g_catalog.end()) && (lib != nullptr) && !cat->second.empty() &&
                (FT_New_Face(lib, cat->second.front().path.c_str(), 0, &probe) == 0)) {
                count = static_cast<int>(cat->second.size());
            }
        }
        const bool monospace = family_is_monospace(name, probe);
        if ((reg == g_registry.end()) && (probe != nullptr)) {
            FT_Done_Face(probe);
        }
        if ((count <= 0) || (monospace_only && !monospace)) {
            continue;
        }
        out.push_back(FontFamilyInfo{.family = name, .monospace = monospace, .face_count = count});
    }
    return out;
}

}  // namespace aurora::render
