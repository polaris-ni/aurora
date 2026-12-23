#include "test_fonts.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "aurora/render/font_discovery.h"
#include "isolation.h"

namespace aurora::testing {

namespace {
constexpr std::string_view AURORA_TEST_FONT_NOTO = "NotoSans-Regular.ttf";
constexpr std::string_view AURORA_TEST_FONT_CASCADIA = "CascadiaCode-Regular.ttf";
constexpr std::string_view AURORA_TEST_FONT_DIR = "tests/fixtures/fonts/";
}  // namespace

auto test_font_path(std::string_view file_name) -> std::string {
    std::string path = isolation::repo_root();
    if (!path.empty()) {
        path += '/';
    }
    path += AURORA_TEST_FONT_DIR;
    path += file_name;
    return path;
}

auto test_font_bytes(std::string_view file_name) -> std::vector<std::uint8_t> {
    std::ifstream in{test_font_path(file_name), std::ios::binary};
    if (!in) {
        return {};
    }
    // 逐字节读取而非迭代器对 / rdbuf 构造容器：GCC 的 dangling-reference 启发式对
    // 「迭代器对构造 + 返回」一律误报（-Werror 下无法落地），逐字节 push_back 语义
    // 直白且体积量级（测试资产 < 0.5 MB）下开销可忽略。
    std::vector<std::uint8_t> bytes;
    char byte = 0;
    while (in.get(byte)) {
        bytes.push_back(static_cast<std::uint8_t>(byte));
    }
    return bytes;
}

auto ensure_test_fonts() -> void {
    const std::string noto_path = test_font_path(AURORA_TEST_FONT_NOTO);

    // 自愈判据：默认链首已经来自测试资产（来源路径一致）时无需重复注册。判据本身会触发
    // 一次默认链解析（首次调用时物化系统字体目录）；注册路径随后整体失效解析缓存，故
    // 判据取到的引用只在拷贝 path 值前有效，注册必须发生在取值之后。
    std::string head_path;
    // 主键用具名实参而非字面量临时：GCC 的 dangling-reference 启发式会对
    // 「引用返回函数 + 临时实参」一律误报（返回的是进程级缓存条目，实际安全）。
    const std::string default_key;
    const auto &faces = aurora::render::resolve_faces(default_key);
    if (!faces.empty() && faces.front() != nullptr) {
        head_path = faces.front()->path;
    }
    if (head_path == noto_path) {
        return;
    }

    std::error_code ec;
    if (!std::filesystem::exists(noto_path, ec) || ec) {
        std::fprintf(stderr, "[test] missing test font asset: %s\n", noto_path.c_str());
        return;
    }
    aurora::render::set_default_font_file(noto_path);
    aurora::render::register_font_file("Noto Sans", noto_path);

    const std::string cascadia_path = test_font_path(AURORA_TEST_FONT_CASCADIA);
    if (std::filesystem::exists(cascadia_path, ec) && !ec) {
        aurora::render::register_font_file("Cascadia Code", cascadia_path);
    } else {
        std::fprintf(stderr, "[test] missing test font asset: %s\n", cascadia_path.c_str());
    }
}

}  // namespace aurora::testing
