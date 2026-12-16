/// 测试类型: integration
/// 目标单元: tools/asset/aurora_assets.cpp
/// 测试说明: aurora_assets 工具链端到端——scan/pack/verify/list/extract/embed/watch 与确定性/过期门禁
/// 覆盖说明: aurora_assets 是独立可执行，按构建产物探测；未构建则 SKIP

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#include "aurora/core/platform.h"
#include "aurora/core/result.h"
#include "framework/aurora_test.h"
#include "paths.h"

namespace aurora::test_cases::itest_asset_cli {

namespace {

auto probe_assets_exe() -> std::string {
    for (const char *name : {"aurora_assets.exe", "aurora_assets"}) {
        auto candidate = std::filesystem::path{aurora::testing::paths::under_repo(std::string{"build/"} + name)};
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            candidate.make_preferred();
            return candidate.string();
        }
    }
    return {};
}

auto quote(const std::filesystem::path &path) -> std::string { return "\"" + path.string() + "\""; }

auto run_assets(const std::string &exe, const std::string &args) -> int {
#ifdef AURORA_PLATFORM_WINDOWS
    constexpr auto null_dev = ">nul 2>&1";
    // cmd /c 在首字符为引号且后文还有引号时会把整串交给子进程解析；外层再包一对引号保持
    // 「带引号的可执行文件 + 带引号的参数」原样传递。
    const std::string cmd = "\"" + quote(exe) + " " + args + " " + null_dev + "\"";
#else
    const char *null_dev = ">/dev/null 2>&1";
    const std::string cmd = quote(exe) + " " + args + " " + null_dev;
#endif
    // Test launches the self-built binary with fixed arguments and test-owned temp paths.
    // NOLINTNEXTLINE(bugprone-command-processor)
    const int status = std::system(cmd.c_str());
#ifdef _WIN32
    return status;
#else
    return WIFEXITED(status) ? WEXITSTATUS(status) : status;
#endif
}

auto write_text(const std::filesystem::path &file, std::string_view text) -> void {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

auto read_text(const std::filesystem::path &file) -> std::string {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

auto read_bytes(const std::filesystem::path &file) -> std::string { return read_text(file); }

}  // namespace

AURORA_TEST_CASE(asset_cli_scan_pack_verify_extract_round_trip) {
    AURORA_TEST_REQUIRE_SUBPROCESS();
    const std::string exe = probe_assets_exe();
    if (exe.empty()) {
        AURORA_TEST_SKIP("aurora_assets not built");
    }
    const auto root = std::filesystem::path{aurora::testing::isolation::temp_dir()} / "asset_cli_roundtrip";
    std::filesystem::remove_all(root);
    write_text(root / "text" / "hello.txt", "hello v1");
    write_text(root / "text" / "hello.zh-Hans.txt", "hello zh");
    write_text(
        root / "images" / "icon.svg",
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><rect width="8" height="8" fill="#2563EB"/></svg>)");
    write_text(root / "images" / "logo.png", "png1base");
    write_text(root / "images" / "logo@2x.dark.png", "png2dark");

    const std::string scan_args = "scan " + quote(root) + " --json";
    AURORA_TEST_CHECK_EQ(run_assets(exe, scan_args), 0);
    AURORA_TEST_CHECK(std::filesystem::is_regular_file(root / "aurora.assets.json"));
    AURORA_TEST_CHECK_EQ(run_assets(exe, "scan " + quote(root) + " --check"), 0);

    write_text(root / "text" / "hello.txt", "hello v2");
    AURORA_TEST_CHECK_NE(run_assets(exe, "scan " + quote(root) + " --check"), 0);
    AURORA_TEST_CHECK_EQ(run_assets(exe, scan_args), 0);

    const auto pack_a = root / "out_a.aupak";
    const auto pack_b = root / "out_b.aupak";
    AURORA_TEST_CHECK_EQ(run_assets(exe, "pack " + quote(root) + " --output " + quote(pack_a)), 0);
    AURORA_TEST_CHECK_EQ(run_assets(exe, "pack " + quote(root) + " --output " + quote(pack_b)), 0);
    AURORA_TEST_CHECK_EQ(read_bytes(pack_a), read_bytes(pack_b));
    AURORA_TEST_CHECK_EQ(run_assets(exe, "pack " + quote(root) + " --output " + quote(pack_a) + " --check"), 0);

    AURORA_TEST_CHECK_EQ(run_assets(exe, "verify " + quote(pack_a)), 0);
    AURORA_TEST_CHECK_EQ(run_assets(exe, "verify " + quote(root)), 0);

    const auto extracted = root / "hello_out.txt";
    AURORA_TEST_CHECK_EQ(run_assets(exe, "extract " + quote(pack_a) + " text/hello.txt --output " + quote(extracted)),
                         0);
    AURORA_TEST_CHECK_EQ(read_text(extracted), "hello v2");

    const auto localized = root / "hello_zh.txt";
    AURORA_TEST_CHECK_EQ(
        run_assets(exe, "extract " + quote(pack_a) + " text/hello.txt --locale zh-Hans --output " + quote(localized)),
        0);
    AURORA_TEST_CHECK_EQ(read_text(localized), "hello zh");

    const auto dark = root / "logo_dark.bin";
    AURORA_TEST_CHECK_EQ(run_assets(exe, "extract " + quote(pack_a) +
                                             " images/logo.png --scale 2 --appearance dark --output " + quote(dark)),
                         0);
    AURORA_TEST_CHECK_EQ(read_text(dark), "png2dark");

    const auto bad_pack = root / "bad.aupak";
    {
        std::string bytes = read_bytes(pack_a);
        if (!bytes.empty()) {
            bytes.back() = static_cast<char>(bytes.back() ^ 0x5A);
        }
        write_text(bad_pack, bytes);
    }
    AURORA_TEST_CHECK(std::filesystem::file_size(bad_pack) > 0);
    AURORA_TEST_CHECK_NE(run_assets(exe, "verify " + quote(bad_pack)), 0);
}

AURORA_TEST_CASE(asset_cli_list_embed_watch_and_usage) {
    AURORA_TEST_REQUIRE_SUBPROCESS();
    const std::string exe = probe_assets_exe();
    if (exe.empty()) {
        AURORA_TEST_SKIP("aurora_assets not built");
    }
    const auto root = std::filesystem::path{aurora::testing::isolation::temp_dir()} / "asset_cli_listing";
    std::filesystem::remove_all(root);
    write_text(root / "text" / "hello.txt", "hello");
    write_text(root / "images" / "logo.png", "png");

    AURORA_TEST_CHECK_EQ(run_assets(exe, "scan " + quote(root)), 0);
    const auto pack = root / "out.aupak";
    AURORA_TEST_CHECK_EQ(run_assets(exe, "pack " + quote(root) + " --output " + quote(pack)), 0);

    const auto listing = root / "list.json";
#ifdef AURORA_PLATFORM_WINDOWS
    const std::string list_cmd =
        "\"" + quote(exe) + " list " + quote(pack) + " --prefix images --json > " + quote(listing) + " 2>nul\"";
#else
    const std::string list_cmd =
        quote(exe) + " list " + quote(pack) + " --prefix images --json > " + quote(listing) + " 2>/dev/null";
#endif
    // Test launches the self-built binary with fixed arguments and test-owned temp paths.
    // NOLINTNEXTLINE(bugprone-command-processor)
    const int list_status = std::system(list_cmd.c_str());
#ifdef _WIN32
    AURORA_TEST_CHECK_EQ(list_status, 0);
#else
    AURORA_TEST_CHECK(list_status != 0 && WIFEXITED(list_status) && WEXITSTATUS(list_status) == 0);
#endif
    const std::string listed = read_text(listing);
    AURORA_TEST_CHECK(listed.find("images/logo.png") != std::string::npos);
    AURORA_TEST_CHECK(listed.find("text/hello.txt") == std::string::npos);

    const auto header = root / "embedded_pack.hpp";
    AURORA_TEST_CHECK_EQ(run_assets(exe, "embed " + quote(pack) + " --output " + quote(header) + " --symbol kTestPack"),
                         0);
    const std::string header_text = read_text(header);
    AURORA_TEST_CHECK(header_text.find("kTestPack") != std::string::npos);
    AURORA_TEST_CHECK(header_text.find("kTestPack_size") != std::string::npos);

    AURORA_TEST_CHECK_EQ(run_assets(exe, "watch " + quote(root) + " --iterations 1 --interval-ms 10"), 0);

    AURORA_TEST_CHECK_EQ(run_assets(exe, "scan"), 2);
    AURORA_TEST_CHECK_EQ(run_assets(exe, "extract " + quote(pack) + " text/hello.txt"), 2);
    AURORA_TEST_CHECK_NE(run_assets(exe, "nonexistent"), 0);
}

}  // namespace aurora::test_cases::itest_asset_cli