/// 测试类型: unit
/// 目标单元: include/aurora/storage/storage_crypto.h
/// 测试说明: 存储静态加密——能力查询与后端命名、内置 AES-256-GCM 封存器（宿主密钥与密钥库两路）、
///           随机 nonce、明文不落盘、篡改与跨记录挪用被拒、错误主密钥的显式报错、自定义封存器接管

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "aurora/core/result.h"
#include "aurora/storage/fs_backend.h"
#include "aurora/storage/storage.h"
#include "aurora/storage/storage_crypto.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_storage_crypto {

namespace {

namespace aus = aurora::storage;

constexpr std::string_view AURORA_SECRET = "aurora-secret-marker";

/// @brief 用例临时目录（重建，避免上一轮残留的密钥/记录影响判据）。
[[nodiscard]] auto make_case_dir(std::string_view tag) -> std::filesystem::path {
    const auto dir = std::filesystem::path{testing::isolation::temp_dir()} / "aurora_utest_storage_crypto" /
                     std::filesystem::path{tag};
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

/// @brief 读文本（用于检查落盘内容是否泄露明文）。
[[nodiscard]] auto read_text(const std::filesystem::path &path) -> std::string {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>{}};
}

/// @brief 目录下任一文件是否含指定子串。
[[nodiscard]] auto dir_contains(const std::filesystem::path &dir, std::string_view needle) -> bool {
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        if (read_text(entry.path()).find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// @brief 构造一枚确定的主密钥（同 seed 同密钥，便于「同密钥可读 / 异密钥不可读」成对断言）。
[[nodiscard]] auto master_key(std::uint8_t seed) -> std::array<std::uint8_t, aus::AURORA_STORAGE_KEY_BYTES> {
    std::array<std::uint8_t, aus::AURORA_STORAGE_KEY_BYTES> key{};
    // 乘 7 拉开相邻 seed 的差，避免「改了一位却仍解得出」这类平凡通过。
    std::uint8_t step = 0U;
    for (auto &b : key) {
        b = static_cast<std::uint8_t>(seed + step);
        step = static_cast<std::uint8_t>(step + 7U);
    }
    return key;
}

/// @brief 字符串 → 字节载荷。
[[nodiscard]] auto to_bytes(std::string_view text) -> aus::StorageBytes {
    aus::StorageBytes out(text.size());
    std::memcpy(out.data(), text.data(), text.size());
    return out;
}

/// @brief 字节载荷 → 字符串。
[[nodiscard]] auto to_text(const aus::StorageBytes &bytes) -> std::string {
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};  // NOLINT(*-reinterpret-cast)
}

/// @brief 一份「自定义封存器」：前缀 + XOR，用来证明宿主可以完全接管算法与线格式。
class XorTestSealer final : public aus::StorageSealer {
  public:
    [[nodiscard]] auto name() const -> std::string_view override { return "xor-test"; }

    [[nodiscard]] auto seal(std::span<const std::byte> plaintext, std::string_view context, std::uint8_t marker) const
        -> Result<aus::StorageBytes> override {
        aus::StorageBytes out;
        out.push_back(std::byte{'X'});
        out.push_back(std::byte{'T'});
        out.push_back(static_cast<std::byte>(marker));
        out.push_back(static_cast<std::byte>(context.size() & 0xFFU));
        for (const std::byte b : plaintext) {
            out.push_back(static_cast<std::byte>(std::to_integer<unsigned int>(b) ^ 0xA5U));
        }
        return Result<aus::StorageBytes>{std::move(out)};
    }

    [[nodiscard]] auto unseal(std::span<const std::byte> sealed, std::string_view context,
                              std::uint8_t *marker_out) const -> Result<aus::StorageBytes> override {
        if (sealed.size() < 4U || sealed[0] != std::byte{'X'} || sealed[1] != std::byte{'T'}) {
            return Result<aus::StorageBytes>{make_error(ErrorCode::StorageDecryptFailed, "xor-test: bad prefix")};
        }
        if (std::to_integer<unsigned int>(sealed[3]) != (context.size() & 0xFFU)) {
            return Result<aus::StorageBytes>{
                make_error(ErrorCode::StorageDecryptFailed, "xor-test: context length mismatch")};
        }
        if (marker_out != nullptr) {
            *marker_out = std::to_integer<std::uint8_t>(sealed[2]);
        }
        aus::StorageBytes out;
        out.reserve(sealed.size() - 4U);
        for (std::size_t i = 4U; i < sealed.size(); ++i) {
            out.push_back(static_cast<std::byte>(std::to_integer<unsigned int>(sealed[i]) ^ 0xA5U));
        }
        return Result<aus::StorageBytes>{std::move(out)};
    }
};

/// @brief 带静态加密的临时存储选项（宿主给定密钥，故不依赖平台密钥库）。
[[nodiscard]] auto sealed_options(const std::filesystem::path &root, std::uint8_t seed) -> aus::FilesystemOptions {
    aus::FilesystemOptions opts;
    opts.root = root;
    opts.encryption.enabled = true;
    opts.encryption.key_source = aus::StorageKeySource::HostProvided;
    opts.encryption.host_key = master_key(seed);
    return opts;
}

}  // namespace

AURORA_TEST_CASE(capabilities_name_their_backends) {
    // 能力快照是「这台机器能不能加密」的唯一真相源：后端名恒为静态字符串，可用性与名字必须一致。
    // 探测各步落 stderr（无缓冲，进程崩溃也能幸存）：macOS runner 曾在首个用例内无消息中止，
    // 这组标记把崩溃定位到语句级。
    AURORA_TEST_PRINTF_ERR("caps: probing storage_crypto_capabilities");
    const auto caps = aus::storage_crypto_capabilities();
    AURORA_TEST_PRINTF_ERR("caps: probe returned cipher=%d keystore=%d cipher_name=%s keystore_name=%s",
                           caps.cipher ? 1 : 0, caps.keystore ? 1 : 0, caps.cipher_backend, caps.keystore_backend);
    AURORA_TEST_REQUIRE_TRUE(caps.cipher_backend != nullptr);
    AURORA_TEST_REQUIRE_TRUE(caps.keystore_backend != nullptr);
    AURORA_TEST_CHECK_EQ(caps.cipher, std::string_view{caps.cipher_backend} != "none");
    AURORA_TEST_CHECK_EQ(caps.keystore, std::string_view{caps.keystore_backend} != "none");
    AURORA_TEST_PRINTF_ERR("caps: done");
}

AURORA_TEST_CASE(host_key_seals_and_unseals_with_marker) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    auto sealer = aus::AesGcmSealer::with_master_key(master_key(0x11));
    AURORA_TEST_REQUIRE_TRUE(sealer.ok());
    const std::string plain = "{\"a\":1}";
    auto sealed = sealer.value()->seal(to_bytes(plain), "rec-1", 2U);
    AURORA_TEST_REQUIRE_TRUE(sealed.ok());
    // 封存产物必须带自定义头，且长度不小于明文 + 头 + 标签。
    AURORA_TEST_CHECK_TRUE(sealed.value().size() >= plain.size() + 34U);
    AURORA_TEST_CHECK_TRUE(to_text(sealed.value()).find(plain) == std::string::npos);

    std::uint8_t marker = 0xFFU;
    auto back = sealer.value()->unseal(sealed.value(), "rec-1", &marker);
    AURORA_TEST_REQUIRE_TRUE(back.ok());
    AURORA_TEST_CHECK_EQ(marker, static_cast<std::uint8_t>(2));
    AURORA_TEST_CHECK_EQ(to_text(back.value()), plain);
}

AURORA_TEST_CASE(nonce_is_random_so_ciphertexts_differ) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    auto sealer = aus::AesGcmSealer::with_master_key(master_key(0x22));
    AURORA_TEST_REQUIRE_TRUE(sealer.ok());
    auto first = sealer.value()->seal(to_bytes("same-plaintext"), "rec", 0U);
    auto second = sealer.value()->seal(to_bytes("same-plaintext"), "rec", 0U);
    AURORA_TEST_REQUIRE_TRUE(first.ok());
    AURORA_TEST_REQUIRE_TRUE(second.ok());
    AURORA_TEST_CHECK_TRUE(first.value() != second.value());  // nonce 复用会让两者逐字节相同
    AURORA_TEST_CHECK_TRUE(sealer.value()->unseal(second.value(), "rec", nullptr).ok());
}

AURORA_TEST_CASE(tampered_seal_is_rejected) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    auto sealer = aus::AesGcmSealer::with_master_key(master_key(0x33));
    AURORA_TEST_REQUIRE_TRUE(sealer.ok());
    auto sealed = sealer.value()->seal(to_bytes("payload-under-test"), "rec-9", 0U);
    AURORA_TEST_REQUIRE_TRUE(sealed.ok());

    // 翻转密文区一个字节（末字符之前，避开标签）。
    auto flipped = sealed.value();
    flipped[flipped.size() - 20U] ^= std::byte{0x01};
    AURORA_TEST_CHECK_FALSE(sealer.value()->unseal(flipped, "rec-9", nullptr).ok());

    // 翻转 marker 字节：它参与认证，改了必须解不开。
    auto bad_marker = sealed.value();
    bad_marker[5] ^= std::byte{0x01};
    AURORA_TEST_CHECK_FALSE(sealer.value()->unseal(bad_marker, "rec-9", nullptr).ok());

    // 换个记录 id 挪用密文：context 绑定在 AAD 里，必须失败。
    AURORA_TEST_CHECK_FALSE(sealer.value()->unseal(sealed.value(), "rec-10", nullptr).ok());
}

AURORA_TEST_CASE(sealed_blob_from_other_format_is_rejected) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    auto sealer = aus::AesGcmSealer::with_master_key(master_key(0x44));
    AURORA_TEST_REQUIRE_TRUE(sealer.ok());
    // 不是本实现的产物：明文而不是密文，报错须是「格式不可识别」而不是崩溃或返回垃圾。
    auto plain_as_sealed = to_bytes("this-is-not-a-sealed-payload-at-all-0123456789");
    auto r = sealer.value()->unseal(plain_as_sealed, "rec", nullptr);
    AURORA_TEST_CHECK_FALSE(r.ok());
}

AURORA_TEST_CASE(keystore_master_key_persists_across_instances) {
    if (!aus::storage_crypto_capabilities().keystore) {
        AURORA_TEST_SKIP("no platform keystore on this platform");
    }
    const auto dir = make_case_dir("keystore");
    const auto key_file = dir / "master.key";
    const auto caps = aus::storage_crypto_capabilities();
    auto first = aus::AesGcmSealer::from_keystore(key_file);
    AURORA_TEST_REQUIRE_TRUE(first.ok());
    // 只有落盘型密钥库（Windows DPAPI）才会产生密钥文件；Linux Secret Service 的标识不落盘。
    if (std::string_view{caps.keystore_backend} == "dpapi") {
        AURORA_TEST_CHECK_TRUE(std::filesystem::exists(key_file));
    }

    auto sealed = first.value()->seal(to_bytes("persisted"), "rec", 1U);
    AURORA_TEST_REQUIRE_TRUE(sealed.ok());

    // 重新从文件取回：同一枚密钥（否则说明「生成」覆盖了已有密钥，跨进程重启就读不回来）。
    auto second = aus::AesGcmSealer::from_keystore(key_file);
    AURORA_TEST_REQUIRE_TRUE(second.ok());
    auto back = second.value()->unseal(sealed.value(), "rec", nullptr);
    AURORA_TEST_REQUIRE_TRUE(back.ok());
    AURORA_TEST_CHECK_EQ(to_text(back.value()), std::string{"persisted"});
    auto unsealed_marker = std::uint8_t{0U};
    (void)second.value()->unseal(sealed.value(), "rec", &unsealed_marker);
    AURORA_TEST_CHECK_EQ(unsealed_marker, static_cast<std::uint8_t>(1));
}

AURORA_TEST_CASE(keystore_source_seals_store_and_reopens) {
    const auto caps = aus::storage_crypto_capabilities();
    if (!caps.keystore) {
        AURORA_TEST_SKIP("no platform keystore on this platform");
    }
    if (!caps.cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    const auto dir = make_case_dir("keystore-store");
    aus::FilesystemOptions opts;
    opts.root = dir;
    opts.encryption.enabled = true;
    opts.encryption.key_source = aus::StorageKeySource::Keystore;
    {
        auto store = aus::Storage::create(opts);
        AURORA_TEST_REQUIRE_TRUE(store.ok());
        json::Value value = json::Value::object();
        value.set("secret", std::string{AURORA_SECRET});
        AURORA_TEST_REQUIRE_TRUE(store.value().put("greeting", value).ok());
        AURORA_TEST_CHECK_FALSE(dir_contains(dir, AURORA_SECRET));
    }
    // 从平台密钥库取回同一主密钥：重开必须读得回来。
    auto reopened = aus::Storage::create(opts);
    AURORA_TEST_REQUIRE_TRUE(reopened.ok());
    auto again = reopened.value().get("greeting");
    AURORA_TEST_REQUIRE_TRUE(again.ok());
    AURORA_TEST_CHECK_EQ(again.value().at("secret")->as_or<std::string>(""), std::string{AURORA_SECRET});
}

AURORA_TEST_CASE(sealed_store_hides_plaintext_on_disk_and_reopens) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    const auto dir = make_case_dir("sealed-store");
    const auto opts = sealed_options(dir, 0x55);
    auto store = aus::Storage::create(opts);
    AURORA_TEST_REQUIRE_TRUE(store.ok());

    json::Value value = json::Value::object();
    value.set("secret", std::string{AURORA_SECRET});
    AURORA_TEST_REQUIRE_TRUE(store.value().put("greeting", value).ok());
    AURORA_TEST_REQUIRE_TRUE(store.value().put("blob", to_bytes(AURORA_SECRET)).ok());

    // 读路径：门面看不到封存细节，原始编码被还原。
    auto got = store.value().get("greeting");
    AURORA_TEST_REQUIRE_TRUE(got.ok());
    AURORA_TEST_REQUIRE_TRUE(got.value().contains("secret"));
    AURORA_TEST_CHECK_EQ(got.value().at("secret")->as_or<std::string>(""), std::string{AURORA_SECRET});
    auto blob = store.value().get_bytes("blob");
    AURORA_TEST_REQUIRE_TRUE(blob.ok());
    AURORA_TEST_CHECK_EQ(to_text(blob.value()), std::string{AURORA_SECRET});

    // 落盘检查：信封里的 type/version/mtime 可以是明文，但载荷明文不许出现。
    AURORA_TEST_CHECK_FALSE(dir_contains(dir, AURORA_SECRET));

    // 重开一份（同密钥）必须读得回来——这是「跨进程重启」的最小代理。
    auto reopened = aus::Storage::create(opts);
    AURORA_TEST_REQUIRE_TRUE(reopened.ok());
    auto again = reopened.value().get("greeting");
    AURORA_TEST_REQUIRE_TRUE(again.ok());
    AURORA_TEST_CHECK_EQ(again.value().at("secret")->as_or<std::string>(""), std::string{AURORA_SECRET});
}

AURORA_TEST_CASE(store_without_encryption_stays_plaintext) {
    // 默认关闭是硬语义：不装封存器时落盘形态与引入加密前逐字节同构（不得悄悄加密）。
    const auto dir = make_case_dir("plain-store");
    aus::FilesystemOptions opts;
    opts.root = dir;
    auto store = aus::Storage::create(opts);
    AURORA_TEST_REQUIRE_TRUE(store.ok());
    json::Value value = json::Value::object();
    value.set("secret", std::string{AURORA_SECRET});
    AURORA_TEST_REQUIRE_TRUE(store.value().put("greeting", value).ok());
    AURORA_TEST_CHECK_TRUE(dir_contains(dir, AURORA_SECRET));
}

AURORA_TEST_CASE(wrong_master_key_reports_decrypt_failed) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    const auto dir = make_case_dir("wrong-key");
    auto writer = aus::Storage::create(sealed_options(dir, 0x66));
    AURORA_TEST_REQUIRE_TRUE(writer.ok());
    json::Value value = json::Value::object();
    value.set("secret", std::string{AURORA_SECRET});
    AURORA_TEST_REQUIRE_TRUE(writer.value().put("greeting", value).ok());

    auto reader = aus::Storage::create(sealed_options(dir, 0x67));
    AURORA_TEST_REQUIRE_TRUE(reader.ok());
    auto got = reader.value().get("greeting");
    AURORA_TEST_REQUIRE_FALSE(got.ok());
    AURORA_TEST_CHECK_EQ(got.error().code_enum, ErrorCode::StorageDecryptFailed);
}

AURORA_TEST_CASE(sealed_record_read_without_sealer_is_reported) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    const auto dir = make_case_dir("no-sealer");
    auto writer = aus::Storage::create(sealed_options(dir, 0x77));
    AURORA_TEST_REQUIRE_TRUE(writer.ok());
    json::Value value = json::Value::object();
    value.set("secret", std::string{AURORA_SECRET});
    AURORA_TEST_REQUIRE_TRUE(writer.value().put("greeting", value).ok());

    // 同一目录用「不加密」打开：记录仍是 Sealed，须报「缺封存器」而不是「编码不匹配」。
    aus::FilesystemOptions plain;
    plain.root = dir;
    auto reader = aus::Storage::create(plain);
    AURORA_TEST_REQUIRE_TRUE(reader.ok());
    auto got = reader.value().get("greeting");
    AURORA_TEST_REQUIRE_FALSE(got.ok());
    AURORA_TEST_CHECK_EQ(got.error().code_enum, ErrorCode::StorageCryptoUnavailable);
}

AURORA_TEST_CASE(legacy_plaintext_records_stay_readable_after_enabling_encryption) {
    if (!aus::storage_crypto_capabilities().cipher) {
        AURORA_TEST_SKIP("no AES-256-GCM backend on this platform");
    }
    const auto dir = make_case_dir("legacy");
    // 先用明文写一条（模拟「启用加密之前的历史数据」）。
    aus::FilesystemOptions plain;
    plain.root = dir;
    {
        auto legacy = aus::Storage::create(plain);
        AURORA_TEST_REQUIRE_TRUE(legacy.ok());
        json::Value value = json::Value::object();
        value.set("secret", std::string{AURORA_SECRET});
        AURORA_TEST_REQUIRE_TRUE(legacy.value().put("greeting", value).ok());
    }
    // 再带加密打开：历史记录原样可读，新写入的封存。
    auto store = aus::Storage::create(sealed_options(dir, 0x88));
    AURORA_TEST_REQUIRE_TRUE(store.ok());
    auto legacy_read = store.value().get("greeting");
    AURORA_TEST_REQUIRE_TRUE(legacy_read.ok());
    AURORA_TEST_CHECK_EQ(legacy_read.value().at("secret")->as_or<std::string>(""), std::string{AURORA_SECRET});

    json::Value fresh = json::Value::object();
    fresh.set("secret", std::string{"fresh-value-marker"});
    AURORA_TEST_REQUIRE_TRUE(store.value().put("second", fresh).ok());
    AURORA_TEST_CHECK_FALSE(dir_contains(dir, "fresh-value-marker"));
}

AURORA_TEST_CASE(custom_sealer_takes_over_completely) {
    // 可插拔的判据：宿主的封存器一旦装上，内置实现的魔数不应出现在盘上，且读写全靠宿主算法。
    const auto dir = make_case_dir("custom-sealer");
    auto sealer = std::make_shared<XorTestSealer>();
    aus::FilesystemOptions opts;
    opts.root = dir;
    opts.encryption.custom_sealer = sealer;
    // 刻意填错 key_source / host_key：自定义封存器生效时它们必须被完全忽略。
    opts.encryption.key_source = aus::StorageKeySource::Keystore;
    auto store = aus::Storage::create(opts);
    AURORA_TEST_REQUIRE_TRUE(store.ok());

    json::Value value = json::Value::object();
    value.set("secret", std::string{AURORA_SECRET});
    AURORA_TEST_REQUIRE_TRUE(store.value().put("greeting", value).ok());
    auto got = store.value().get("greeting");
    AURORA_TEST_REQUIRE_TRUE(got.ok());
    AURORA_TEST_CHECK_EQ(got.value().at("secret")->as_or<std::string>(""), std::string{AURORA_SECRET});

    AURORA_TEST_CHECK_TRUE(dir_contains(dir, "XT"));  // 宿主封存器的前缀
    AURORA_TEST_CHECK_TRUE(!dir_contains(dir, "AURS"));  // 内置魔数不该出现
    AURORA_TEST_CHECK_FALSE(dir_contains(dir, AURORA_SECRET));
}

}  // namespace aurora::test_cases::utest_storage_crypto
