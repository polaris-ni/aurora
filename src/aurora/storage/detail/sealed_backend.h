#pragma once

// ============================================================================
// sealed_backend.h — 载荷封存的装饰后端（内部头，不随伞头导出）
// ----------------------------------------------------------------------------
// 把任意 `StorageBackend` 包一层：写路径把载荷交给 `StorageSealer` 封存并把编码标为
// `Sealed`，读路径解封后还原原始编码与载荷。后端因此只需认字节，对密钥与算法零知识——
// 换后端（文件 / SQLite / 自定义）与换算法（内置 AES-GCM / 宿主实现）互不牵连。
// ============================================================================

#include <memory>
#include <string>

#include "aurora/storage/storage_backend.h"
#include "aurora/storage/storage_crypto.h"

namespace aurora::storage::detail {

/// @brief 载荷封存装饰器：把明文载荷封存后下发，把密文载荷解封后上交。
///
/// 混合存储是允许的：编码不是 `Sealed` 的记录（启用加密之前写入的历史记录）原样透传，
/// 下次写入时被自然封存。这样「给已有存储打开加密」不会让历史数据失效。
/// @note Thread: 与内层后端同口径（非线程安全，由 `Storage` 门面加锁串行化）。
class SealedBackend final : public StorageBackend {
  public:
    /// @brief 构造。
    /// @param inner 被装饰的真实后端（所有权转入）。
    /// @param sealer 封存器（非空由调用方保证；空封存器时不该构造本类）。
    SealedBackend(std::unique_ptr<StorageBackend> inner, std::shared_ptr<StorageSealer> sealer);

    [[nodiscard]] auto put_record(const std::string &id, const StorageRecord &rec) -> Result<void> override;
    [[nodiscard]] auto get_record(const std::string &id) -> Result<StorageRecord> override;
    [[nodiscard]] auto remove(const std::string &id) -> Result<void> override { return inner_->remove(id); }
    [[nodiscard]] auto list() -> Result<std::vector<std::string>> override { return inner_->list(); }
    [[nodiscard]] auto transaction(const std::function<Result<void>(StorageBackend &)> &body) -> Result<void> override;
    [[nodiscard]] auto flush() -> Result<void> override { return inner_->flush(); }
    [[nodiscard]] auto close() -> Result<void> override { return inner_->close(); }

  private:
    std::unique_ptr<StorageBackend> inner_;
    std::shared_ptr<StorageSealer> sealer_;
};

}  // namespace aurora::storage::detail
