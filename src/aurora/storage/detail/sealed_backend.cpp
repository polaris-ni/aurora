// ============================================================================
// sealed_backend.cpp — 载荷封存装饰器实现
// ----------------------------------------------------------------------------
// 语义只有两条：写先把载荷封存成字节再下发，读先解封再还原原始编码。历史明文记录
// （编码非 Sealed）原样透传，使「给已有存储打开加密」不废掉存量数据。
// ============================================================================

#include "aurora/storage/detail/sealed_backend.h"

#include <cstring>
#include <string_view>
#include <utility>
#include <variant>

#include "aurora/core/error_codes.gen.h"
#include "aurora/core/json.h"

namespace aurora::storage::detail {

namespace {

/// 把载荷序列化成待封存的字节（JSON 用紧凑文本，二进制原样）。
[[nodiscard]] auto payload_to_bytes(const StorageRecord &rec) -> Result<StorageBytes> {
    if (rec.encoding == StorageEncoding::Binary) {
        return Result<StorageBytes>{std::get<StorageBytes>(rec.payload)};
    }
    auto text = json::dump(std::get<json::Value>(rec.payload));
    if (!text) {
        return Result<StorageBytes>{text.error()};
    }
    const std::string &s = text.value();
    StorageBytes out(s.size());
    std::memcpy(out.data(), s.data(), s.size());
    return Result<StorageBytes>{std::move(out)};
}

}  // namespace

SealedBackend::SealedBackend(std::unique_ptr<StorageBackend> inner, std::shared_ptr<StorageSealer> sealer)
    : inner_(std::move(inner)), sealer_(std::move(sealer)) {}

auto SealedBackend::put_record(const std::string &id, const StorageRecord &rec) -> Result<void> {
    if (rec.encoding == StorageEncoding::Sealed) {
        return inner_->put_record(id, rec);  // 调用方已自行封存：不二次封装
    }
    auto bytes = payload_to_bytes(rec);
    if (!bytes) {
        return Result<void>{bytes.error()};
    }
    // marker 记住原始编码：解封后据此还原 Json / Binary，上层对封存无感。
    auto sealed = sealer_->seal(bytes.value(), id, static_cast<std::uint8_t>(rec.encoding));
    if (!sealed) {
        return Result<void>{sealed.error()};
    }
    StorageRecord out = rec;
    out.encoding = StorageEncoding::Sealed;
    out.payload = std::move(sealed.value());
    return inner_->put_record(id, out);
}

auto SealedBackend::get_record(const std::string &id) -> Result<StorageRecord> {
    auto fetched = inner_->get_record(id);
    if (!fetched) {
        return fetched;
    }
    StorageRecord rec = std::move(fetched.value());
    if (rec.encoding != StorageEncoding::Sealed) {
        return Result<StorageRecord>{std::move(rec)};  // 启用加密前写入的历史记录：原样透传
    }
    if (!std::holds_alternative<StorageBytes>(rec.payload)) {
        return Result<StorageRecord>{
            make_error_raw(ErrorCode::StorageRecordCorrupt, "Sealed record payload is not a byte blob: " + id)};
    }
    std::uint8_t marker = 0;
    auto plain = sealer_->unseal(std::get<StorageBytes>(rec.payload), id, &marker);
    if (!plain) {
        return Result<StorageRecord>{plain.error()};
    }
    if (marker == static_cast<std::uint8_t>(StorageEncoding::Json)) {
        const auto &bytes = plain.value();
        // 字节缓冲按 char 视图交给 JSON 解析器（`std::byte` 与 `char` 在此互为别名视图）。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        auto parsed = json::parse(text);
        if (!parsed) {
            return Result<StorageRecord>{make_error_raw(ErrorCode::StorageRecordCorrupt,
                                                        "Sealed JSON payload failed to parse after unsealing: " + id)};
        }
        rec.encoding = StorageEncoding::Json;
        rec.payload = std::move(parsed.value());
    } else if (marker == static_cast<std::uint8_t>(StorageEncoding::Binary)) {
        rec.encoding = StorageEncoding::Binary;
        rec.payload = std::move(plain.value());
    } else {
        return Result<StorageRecord>{make_error_raw(ErrorCode::StorageRecordCorrupt,
                                                    "Sealed payload carries an unknown original encoding: " + id)};
    }
    return Result<StorageRecord>{std::move(rec)};
}

auto SealedBackend::transaction(const std::function<Result<void>(StorageBackend &)> &body) -> Result<void> {
    // 事务体拿到的是本装饰器而不是内层后端：否则事务内的写会绕过封存落成明文。
    return inner_->transaction([this, &body](StorageBackend &) -> Result<void> { return body(*this); });
}

}  // namespace aurora::storage::detail
