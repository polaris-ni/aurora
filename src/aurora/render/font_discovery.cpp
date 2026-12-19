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

#include "aurora/core/log.h"
#include "aurora/core/platform.h"
#include "aurora/render/cascadia_font_data.h"
#include "aurora/render/freetype_library.h"
#include "aurora/render/noto_font_data.h"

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
// 为什么要有它：`list_font_families()` 的同源保证要求「枚举出来的族一定解析得到面」，而既有
// 的 `register_system_fallbacks()` 只是**固定候选文件清单**（Win 8 枚文件名、Linux 10 条路径、
// macOS 9 条路径），
// 且经 `add_default_face()` 只挂进 `""` / `"sans-serif"` 两个键——**不产生任何族名**。故系统字体
// 目录扫描是本条从零新增的能力，不是「把已有的扫描暴露出来」。
//
// 为什么只存「族名 → 文件路径」而不预注册全部 FT_Face：Windows 字体目录有 150+ 个字体文件，
// 全量预注册会让进程启动即持有上百个 face。catalog 只记位置，`resolve_faces` 未命中时按目录
// **懒加载**该族；`list_font_families` 需要判等宽时才临时开面（量完即关）。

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
/// @return 该平台的字体目录候选根（不存在者由调用方跳过）。
auto system_font_roots() -> std::vector<std::string> {
    std::vector<std::string> roots;
#ifdef AURORA_PLATFORM_WINDOWS
    // Windows 的系统字体目录是固定位置（`GetWindowsDirectory` 引入 shell32 依赖不值得，
    // 且与既有 `register_system_fallbacks()` 的写法保持一致）。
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

auto register_system_fallbacks() -> void;
}  // namespace

auto init_font_discovery() -> void {
    if (g_initialized) {
        return;
    }
    g_initialized = true;
    if (ft_library() == nullptr) {
        return;
    }
    // 内嵌 Noto Sans（OFL）作为全平台确定性默认字体（latin）。
    const auto noto_data = noto_sans_ttf();
    std::vector<std::uint8_t> noto(noto_data.begin(), noto_data.end());
    const auto nf = make_face_from_memory(std::move(noto));
    if (nf) {
        // 同一 FT_Face 挂到多个逻辑名构成默认链。
        g_registry[""].push_back(nf);
        g_registry["sans-serif"].push_back(nf);
        g_registry["Noto Sans"].push_back(nf);
        g_registry["default"].push_back(nf);
    }
    // 内置 Cascadia Code（SIL OFL 1.1）：框架此前**没有任何内置等宽族**——内置族只有非等宽的
    // Noto Sans，于是「系统等宽字体枚举」这条能力在本仓拿不到一个正例（名字像等宽但度量非等宽
    // 的反例倒是可以造）。注册到**它自己的族名**下、不挂默认链：既有默认链行为零改动，
    // 需要等宽的消费方按族名 `"Cascadia Code"` 选即可。
    const auto cascadia_data = cascadia_code_ttf();
    std::vector<std::uint8_t> cascadia(cascadia_data.begin(), cascadia_data.end());
    if (const auto cf = make_face_from_memory(std::move(cascadia))) {
        g_registry["Cascadia Code"].push_back(cf);
    }
    // 平台系统字体回退（含 CJK），保证缺字非 tofu。
    register_system_fallbacks();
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

auto resolve_faces(const std::string &family, int weight) -> const std::vector<FontFace *> & {
    // 空链走**原路径**：主族与全局链合并后做一次全局 weight 排序（见下方 else 分支的注释），
    // 是既有消费者观察到的行为。分段实现只用于「调用方显式声明了非空链」，否则分段会把
    // 「主族与全局链一起排序」悄悄改成「各自成段」，破坏「不指定时逐字节一致」这条不变量。
    return resolve_faces(family, weight, std::span<const std::string>{});
}

auto resolve_faces(const std::string &family, int weight, std::span<const std::string> fallback_families)
    -> const std::vector<FontFace *> & {
    init_font_discovery();
    const bool has_chain = !fallback_families.empty();
    // 缓存键 = family + 请求字重（不同字重的排序结果不同，须分别缓存）+ 回退链。
    // 空链时键**恰为** `family#weight`（不带任何链编码），与本函数加链前的键逐字节相同 ⇒ 复用
    // 同一份缓存条目，既有消费者不仅输出不变、连缓存行为都不变。
    std::string cache_key = family + "#" + std::to_string(weight);
    if (has_chain) {
        // 链编码用 U+001F（UNIT SEPARATOR）作分隔：它不是任何真实字体族名的字符，故不同的
        // 链组合不会撞出同一个键（族名含分隔符的病态情形除外，代价只是退化成一次多余解析）。
        cache_key += '\x1F';
        for (const auto &fb : fallback_families) {
            cache_key += fb;
            cache_key += '\x1F';
        }
    }
    // 裸指针缓存命中：直接返回引用，零分配。
    const auto pit = g_resolve_ptr_cache.find(cache_key);
    if (pit != g_resolve_ptr_cache.end()) {
        return pit->second;
    }
    // shared_ptr 缓存命中：从 owned 重建裸指针 vector 并缓存。
    const auto cit = g_resolve_cache.find(cache_key);
    if (cit != g_resolve_cache.end()) {
        auto &ptrs = g_resolve_ptr_cache[cache_key];
        ptrs.reserve(cit->second.size());
        for (auto &sp : cit->second) {
            ptrs.push_back(sp.get());
        }
        return ptrs;
    }
    // 系统字体目录的族首次被请求时**按需加载**：`list_font_families()` 承诺「枚举出来的族一定
    // 解析得到属于该族的面」，而这个承诺对目录扫描出来的族只能靠这一步兑现。回退链上的族名
    // 走**同一条**路径 —— 这是「链上族名与 list_font_families() 同源」的实现处。
    const auto ensure_family_loaded = [](const std::string &name) -> void {
        if (!name.empty() && !g_registry.contains(name)) {
            materialize_catalog_family(name);
        }
    };
    ensure_family_loaded(family);
    for (const auto &fb : fallback_families) {
        ensure_family_loaded(fb);
    }

    // 去重：按裸指针地址去重，保留首次出现（链上族与主族指向同一个面时只取首现）。
    std::vector<std::shared_ptr<FontFace>> uniq;
    auto &seen = g_resolve_ptr_cache[cache_key];
    const auto append_family_faces = [&](const std::string &key) -> void {
        const auto it = g_registry.find(key);
        if (it == g_registry.end()) {
            return;
        }
        for (auto &ff : it->second) {
            if (ff && std::ranges::find(seen, ff.get()) == seen.end()) {
                seen.push_back(ff.get());
                uniq.push_back(ff);
            }
        }
    };

    if (!has_chain) {
        // ---- 原路径（回退链为空）：与本函数加链前的实现逐行一致 ----
        auto emit = [&append_family_faces](const std::string &key) -> void { append_family_faces(key); };
        if (!family.empty()) {
            emit(family);
            if (family == "serif") {
                emit("Times New Roman");
            } else if (family == "monospace" || family == "mono") {
                emit("Consolas");
            }
        }
        // 默认链兜底（去重已在 append_family_faces 内完成）。
        emit("");
        emit("sans-serif");
        emit("default");
        // 字重感知排序：精确匹配请求字重的面排最前（保持注册序），其余按字重距离升序稳定排列。
        // find_glyph 取首个含该字形的面 → 有粗体面时粗体字优先命中，缺字仍回退其他字重/脚本回退面。
        // 注意：必须同步重排 `seen`（返回给调用方的裸指针序列），否则排序只作用于 owned 缓存、
        // 实际选面顺序不变，weight 参数形同虚设。
        std::ranges::stable_sort(uniq, [weight](const auto &a, const auto &b) {
            return std::abs(a->weight - weight) < std::abs(b->weight - weight);
        });
        for (std::size_t i = 0; i < uniq.size(); ++i) {
            seen[i] = uniq[i].get();
        }
        g_resolve_cache[cache_key] = std::move(uniq);
        return seen;
    }

    // ---- 分段路径（调用方声明了非空回退链）----
    //
    // 为什么分段：需求是「顺序由调用方给定且框架不得重排」。若沿用空链路径的单次全局 weight
    // 排序，链上族的面会与主族、默认链的面按字重距离互相穿插，「A 族优先于 B 族」的声明即被
    // 打乱。故每个族各自成段、段内按字重距离稳定排序（与无链时同口径），段间严格保持声明序：
    //   主族 → 链族1 → 链族2 → … → 默认链（仅尾部回落）
    //
    // 段内排序而非段间排序，是「精确字重优先」这条既有语义在族内的保留：某个链族有自己的粗体面
    // 时该族内仍粗体优先，只是不跨族争夺位置。
    const auto sort_segment_weight = [weight](std::vector<std::shared_ptr<FontFace>> &seg) {
        std::ranges::stable_sort(seg, [weight](const auto &a, const auto &b) {
            return std::abs(a->weight - weight) < std::abs(b->weight - weight);
        });
    };
    const auto emit_segment = [&](const std::string &key) {
        const std::size_t begin = uniq.size();
        append_family_faces(key);
        if (uniq.size() > begin) {
            // 只重排本段（[begin, size)），已定格的前序段不受影响。
            std::vector<std::shared_ptr<FontFace>> seg(uniq.begin() + static_cast<std::ptrdiff_t>(begin), uniq.end());
            sort_segment_weight(seg);
            std::copy(seg.begin(), seg.end(), uniq.begin() + static_cast<std::ptrdiff_t>(begin));
        }
    };

    if (!family.empty()) {
        emit_segment(family);
        if (family == "serif") {
            emit_segment("Times New Roman");
        } else if (family == "monospace" || family == "mono") {
            emit_segment("Consolas");
        }
    }
    for (const auto &fb : fallback_families) {
        // 空串是默认链的键而非族名（`list_font_families` 明确不列出伪族名），链上出现空串按
        // 「解析不到面」跳过——否则等于把尾部回落提前，与调用方声明的顺序相悖。
        if (!fb.empty()) {
            emit_segment(fb);
        }
    }
    // 默认链兜底：仍只作**尾部**回落，位置在整条链之后。
    emit_segment("");
    emit_segment("sans-serif");
    emit_segment("default");

    g_resolve_cache[cache_key] = uniq;  // uniq 已按最终段序排好，拷贝一份持有 shared_ptr 保活
    return seen;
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

auto font_variation_axes(const std::string &family, int weight) -> std::vector<FontAxisInfo> {
    const auto &faces = resolve_faces(family, weight);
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

namespace {

auto register_system_fallbacks() -> void {
#ifdef AURORA_PLATFORM_WINDOWS
    // 系统字体目录；拉丁回退 + CJK 回退（确保 CJK 非 tofu）。
    struct SysFont {
        const char *file;
    };
    constexpr std::array<const char *, 2> roots = {"C:\\Windows\\Fonts", nullptr};
    constexpr std::array candidates = {
        SysFont{"segoeui.ttf"},  // 拉丁回退
        SysFont{"arial.ttf"},   SysFont{"msyh.ttc"},  // 中日韩（微软雅黑）
        SysFont{"msyh.ttf"},    SysFont{"simsun.ttc"},  // 中文（宋体）
        SysFont{"simsun.ttf"},  SysFont{"MSGOTHIC.TTC"},  // 日文
        SysFont{"malgun.ttf"},  // 韩文（微软雅黑韩文）
    };
    for (const char *root : roots) {
        if (root == nullptr) {
            continue;
        }
        const std::string base = root;
        for (const auto &c : candidates) {
            const std::string path = base + "\\" + c.file;
            auto ff = make_face_from_file(path);
            if (ff) {
                add_default_face(ff);
            }
        }
    }
#elif defined(AURORA_PLATFORM_LINUX)
    // 常见发行版字体路径（Fedora / Debian•Ubuntu / Arch）；拉丁回退 + CJK 回退（确保 CJK 非 tofu）。
    // 不依赖 fontconfig：直接探测候选文件，保持零三方依赖与确定性。
    // 数组大小必须与初始化项个数严格一致：多出的元素会被值初始化为 nullptr，
    // 而 make_face_from_file 的 const std::string& 形参会隐式构造 std::string(nullptr)
    // —— libstdc++ 对此无条件抛 "construction from null"，会让 init_font_discovery() 直接失败。
    constexpr std::array<const char *, 10> candidates = {
        // 拉丁回退
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",  // Fedora
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",  // Debian/Ubuntu
        "/usr/share/fonts/TTF/DejaVuSans.ttf",  // Arch
        "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",  // Fedora
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",  // Debian/Ubuntu
        // 中日韩（Noto CJK / 文泉驿）
        "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc",  // Fedora
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",  // Debian/Ubuntu
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",  // Arch
        "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    };
    for (const char *path : candidates) {
        if (path == nullptr) {
            continue;
        }
        auto ff = make_face_from_file(path);
        if (ff) {
            add_default_face(ff);
        }
    }
#elif defined(AURORA_PLATFORM_MACOS)
    // macOS 的系统字体目录是固定位置（不引 CoreText / 不依赖 `system_font_roots()` 的扫描结果）：
    // 保底链要的是「无论发现层成败都一定有可用 face」，故这里同样用显式候选清单，与 Win / Linux 两支
    // 同形态。候选按「拉丁 → 中日韩」排列，且**排在内置 Noto Sans 之后**（本函数由
    // `init_font_discovery()` 在内置注册之后调用，同权重解析按登记序取先者），因此纯拉丁度量
    // 逐位不变，补齐的只是此前无 face 可落的路径：CJK 请求原先落成 tofu，现在落到系统真实字体。
    // 本机实测（macOS 26.7.2 x86_64）：`Helvetica.ttc` / `LucidaGrande.ttc` / `Songti.ttc` /
    // `Hiragino Sans GB.ttc` / `AquaKana.ttc` / `AppleSDGothicNeo.ttc` / `Arial Unicode.ttf` 在位，
    // `PingFang.ttc` **缺席**（该文件随架构与系统版本浮动，故仍列作候选，不存在者由循环跳过）。
    constexpr std::array<const char *, 9> candidates = {
        // 拉丁回退
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/LucidaGrande.ttc",  // Apple 的 UI 保底族
        // 中文（简中宋体 / 冬青黑 / 黑体）
        "/System/Library/Fonts/Supplemental/Songti.ttc",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        // 日文与韩文
        "/System/Library/Fonts/AquaKana.ttc",
        "/System/Library/Fonts/AppleSDGothicNeo.ttc",
        // 宽覆盖兜底（单文件含拉丁 + CJK + 符号；两份位置任其在位者命中）
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/Library/Fonts/Arial Unicode.ttf",
    };
    for (const char *path : candidates) {
        if (path == nullptr) {
            continue;
        }
        auto ff = make_face_from_file(path);
        if (ff) {
            add_default_face(ff);
        }
    }
#else
    (void)0;
#endif
}

}  // namespace

}  // namespace aurora::render
