/// 测试类型: unit
/// 目标单元: include/aurora/asset/source.h
/// 测试说明: 覆盖目录源读写、AUPK pack/embedded 解析与哈希校验。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/asset/sha256.h"
#include "aurora/asset/source.h"
#include "aurora/core/platform.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_asset_source {

namespace {

[[nodiscard]] auto bytes_of(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(std::byte{static_cast<unsigned char>(c)});
    }
    return out;
}

[[nodiscard]] auto text_of(std::span<const std::byte> bytes) -> std::string {
    std::string out;
    out.reserve(bytes.size());
    for (const std::byte b : bytes) {
        out.push_back(static_cast<char>(std::to_integer<unsigned char>(b)));
    }
    return out;
}

[[nodiscard]] auto hash_of(std::span<const std::byte> bytes) -> std::string {
    return aurora::asset::detail::sha256_hex(bytes);
}

// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): test-only RAII scratch directory
struct TempDir {
    std::filesystem::path path;

    TempDir() {
        path = std::filesystem::path{aurora::testing::isolation::temp_dir()};
        std::filesystem::create_directories(path);
    }

    // NOLINTNEXTLINE(bugprone-exception-escape): remove_all uses the error_code overload
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

auto write_text(const std::filesystem::path &file, std::string_view text) -> void {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

auto write_u16(std::vector<std::byte> &bytes, std::size_t offset, std::uint16_t value) -> void {
    for (std::size_t i = 0; i < 2; ++i) {
        bytes[offset + i] = std::byte{static_cast<std::uint8_t>((value >> (i * 8U)) & 0xffU)};
    }
}

auto write_u32(std::vector<std::byte> &bytes, std::size_t offset, std::uint32_t value) -> void {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = std::byte{static_cast<std::uint8_t>((value >> (i * 8U)) & 0xffU)};
    }
}

auto write_u64(std::vector<std::byte> &bytes, std::size_t offset, std::uint64_t value) -> void {
    for (std::size_t i = 0; i < 8; ++i) {
        bytes[offset + i] = std::byte{static_cast<std::uint8_t>((value >> (i * 8U)) & 0xffU)};
    }
}

[[nodiscard]] auto make_pack(std::string_view payload) -> std::vector<std::byte> {
    const auto payload_bytes = bytes_of(payload);
    const std::string hash = hash_of(payload_bytes);
    const std::string manifest =
        R"({"schema":1,"generator":"test","blobs":{")" + hash + R"(":{"size":)" + std::to_string(payload.size()) +
        R"(,"offset":0,"codec":"store"}},"assets":[{"path":"hello.txt","kind":"binary","media_type":"text/plain","variants":[{"hash":")" +
        hash + R"(","source":"hello.txt"}]}]})";
    const std::size_t manifest_size = manifest.size();
    const std::size_t blob_offset = (64 + manifest_size + 15U) & ~std::size_t{15U};
    std::vector<std::byte> pack(blob_offset, std::byte{0});
    pack[0] = std::byte{0x41};
    pack[1] = std::byte{0x55};
    pack[2] = std::byte{0x50};
    pack[3] = std::byte{0x4b};
    write_u16(pack, 4, 1);
    write_u32(pack, 8, static_cast<std::uint32_t>(manifest_size));
    write_u64(pack, 12, blob_offset);
    write_u64(pack, 20, payload_bytes.size());
    const auto manifest_hash =
        aurora::asset::detail::sha256(std::as_bytes(std::span<const char>(manifest.data(), manifest.size())));
    std::transform(manifest_hash.begin(), manifest_hash.end(), pack.begin() + 28,
                   [](std::uint8_t value) { return std::byte{value}; });
    std::transform(manifest.begin(), manifest.end(), pack.begin() + 64,
                   [](char value) { return std::byte{static_cast<unsigned char>(value)}; });
    pack.insert(pack.end(), payload_bytes.begin(), payload_bytes.end());
    return pack;
}

}  // namespace

AURORA_TEST_CASE(directory_source_reads_and_writes_manifest_assets) {
#ifdef AURORA_PLATFORM_WASM
    auto unavailable = aurora::asset::DirectorySource::create(".");
    AURORA_TEST_CHECK(!unavailable.ok());
    AURORA_TEST_CHECK_EQ(unavailable.error().code_enum, aurora::ErrorCode::AssetSourceUnavailable);
    return;
#endif
    TempDir temp;
    const auto payload = bytes_of("hello");
    const auto hash = hash_of(payload);
    const std::string manifest =
        R"({"schema":1,"generator":"test","assets":[{"path":"hello.txt","kind":"binary","media_type":"text/plain","variants":[{"hash":")" +
        hash + R"(","source":"hello.txt"}]}]})";
    write_text(temp.path / "aurora.assets.json", manifest);
    write_text(temp.path / "hello.txt", "hello");

    auto source = aurora::asset::DirectorySource::create(temp.path);
    AURORA_TEST_CHECK(source.ok());
    const auto path = aurora::asset::AssetPath::parse("hello.txt").value();
    auto read = source.value()->read(path, {}, hash);
    AURORA_TEST_CHECK(read.ok());
    AURORA_TEST_CHECK_EQ(text_of(read.value()), "hello");

    auto written = source.value()->write(path, {}, bytes_of("world"));
    AURORA_TEST_CHECK(written.ok());
    auto stale = source.value()->read(path, {}, {});
    AURORA_TEST_CHECK(!stale.ok());

    const auto changes = source.value()->poll();
    AURORA_TEST_CHECK_EQ(changes.size(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(changes.front().new_hash, hash_of(bytes_of("world")));
    auto reread = source.value()->read(path, {}, {});
    AURORA_TEST_CHECK(reread.ok());
    AURORA_TEST_CHECK_EQ(text_of(reread.value()), "world");
}

AURORA_TEST_CASE(pack_and_embedded_sources_read_store_blobs) {
    auto pack = aurora::asset::PackSource::from_memory(make_pack("hello"));
    AURORA_TEST_CHECK(pack.ok());
    const auto path = aurora::asset::AssetPath::parse("hello.txt").value();
    auto read = pack.value()->read(path, {}, {});
    AURORA_TEST_CHECK(read.ok());
    AURORA_TEST_CHECK_EQ(text_of(read.value()), "hello");
    auto stat = pack.value()->stat(path, {});
    AURORA_TEST_CHECK(stat.ok());
    AURORA_TEST_CHECK_EQ(stat.value().size, std::uint64_t{5});

    auto embedded = aurora::asset::EmbeddedSource::from_memory(make_pack("embedded"));
    AURORA_TEST_CHECK(embedded.ok());
    auto embedded_read = embedded.value()->read(path, {}, {});
    AURORA_TEST_CHECK(embedded_read.ok());
    AURORA_TEST_CHECK_EQ(text_of(embedded_read.value()), "embedded");
}

AURORA_TEST_CASE(pack_rejects_bad_magic_and_hash) {
    auto bytes = make_pack("hello");
    bytes[0] = std::byte{0};
    auto bad_magic = aurora::asset::PackSource::from_memory(bytes);
    AURORA_TEST_CHECK(!bad_magic.ok());
    AURORA_TEST_CHECK_EQ(bad_magic.error().code_enum, aurora::ErrorCode::AssetPackCorrupt);

    auto good = make_pack("hello");
    good[64] = std::byte{'x'};
    auto bad_hash = aurora::asset::PackSource::from_memory(good);
    AURORA_TEST_CHECK(!bad_hash.ok());
    AURORA_TEST_CHECK_EQ(bad_hash.error().code_enum, aurora::ErrorCode::AssetPackCorrupt);
}

}  // namespace aurora::test_cases::utest_asset_source