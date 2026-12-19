// ============================================================================
// storage.cpp — 存储门面实现（用户唯一直接持有的句柄）
// ----------------------------------------------------------------------------
// 对标 Application 持有 Surface：门面负责信封封装、类型化路由、异步卸载到线程池、
// 变更通知与默认实例。后端经 `create` 注入。见 ARCHITECTURE.md §4.8。
// ============================================================================

#include "aurora/storage/storage.h"

#include <algorithm>
#include <chrono>
#include <memory>

#include "aurora/core/result.h"
#include "aurora/preferences/preferences.h"
#include "aurora/storage/detail/sealed_backend.h"
#include "aurora/storage/fs_backend.h"
#include "aurora/storage/memory_backend.h"
#include "aurora/storage/sqlite_backend.h"
#include "aurora/storage/storage_crypto.h"

namespace aurora::storage {

namespace {
constexpr auto AURORA_RAW_TYPE = "__raw__";

/// 密钥文件名（落在存储目录内，内容为平台密钥库封装后的不可读字节）。
constexpr auto AURORA_KEY_FILE_NAME = ".aurora_master.key";

auto now_tp() -> std::chrono::system_clock::time_point { return std::chrono::system_clock::now(); }

// 进程级默认实例槽位（懒构造）。
auto default_slot() -> auto & {
    static std::unique_ptr<Storage> s;
    return s;
}

/// 把后端包上封存装饰器（`sealer` 为空表示不加密，原样返回）。
[[nodiscard]] auto wrap_with_sealer(std::unique_ptr<StorageBackend> backend, std::shared_ptr<StorageSealer> sealer)
    -> std::unique_ptr<StorageBackend> {
    if (sealer == nullptr) {
        return backend;
    }
    return std::make_unique<detail::SealedBackend>(std::move(backend), std::move(sealer));
}
}  // namespace

// ---------- 工厂 ----------

auto Storage::create(FilesystemOptions opts) -> Result<Storage> {
    const StorageEncryptionOptions enc = opts.encryption;
    // 密钥文件落在存储目录内，故先取解析后的根（与后端内部用的是同一个函数），再打开目录：
    // 否则首用会因为「父目录还不存在」被误报成「密钥读不出来」。
    const auto key_path = FilesystemBackend::resolve_root(opts) / AURORA_KEY_FILE_NAME;
    auto be = std::make_unique<FilesystemBackend>(std::move(opts));
    if (!be->is_open()) {
        return Result<Storage>{make_error_raw(
            ErrorCode::StorageBackendUnavailable,
            "Default filesystem storage open failed: directory not writable or lock acquisition failed")};
    }
    auto sealer = make_storage_sealer(enc, key_path);
    if (!sealer) {
        return Result<Storage>{sealer.error()};
    }
    return Result{Storage(wrap_with_sealer(std::move(be), std::move(sealer.value())))};
}

auto Storage::create(std::unique_ptr<StorageBackend> backend) -> Storage { return Storage(std::move(backend)); }

auto Storage::create(std::unique_ptr<StorageBackend> backend, const StorageEncryptionOptions &enc,
                     const std::filesystem::path &key_file) -> Result<Storage> {
    auto sealer = make_storage_sealer(enc, key_file);
    if (!sealer) {
        return Result<Storage>{sealer.error()};
    }
    return Result{Storage(wrap_with_sealer(std::move(backend), std::move(sealer.value())))};
}

#ifdef AURORA_ENABLE_STORAGE_SQLITE
auto Storage::create(const SqliteOptions &opts) -> Result<Storage> {
    auto be = std::make_unique<SqliteBackend>(opts);
    if (!be->is_open()) {
        return Result<Storage>{make_error_raw(ErrorCode::StorageBackendUnavailable,
                                              "SQLite storage open failed: cannot open database or prepare schema")};
    }
    // 密钥文件落库文件旁边：路径解析与后端内部用同一份（resolve_path），空 path 不会派生出
    // 裸 `.key` 相对当前工作目录、与库文件分家。
    return create(std::move(be), opts.encryption,
                  std::filesystem::path(SqliteBackend::resolve_path(opts).string() + ".key"));
}
#endif

// ---------- 原始 JSON 记录 API ----------

auto Storage::put(const std::string &id, const json::Value &value) const -> Result<void> {
    StorageRecord rec;
    rec.id = id;
    rec.type = AURORA_RAW_TYPE;
    rec.version = 1;
    rec.encoding = StorageEncoding::Json;
    rec.payload = value;
    rec.mtime = now_tp();
    auto r = put_record(id, rec);
    return r;
}

auto Storage::get(const std::string &id) const -> Result<json::Value> {
    auto rec = backend_->get_record(id);
    if (!rec) {
        return Result<json::Value>{rec.error()};
    }
    if (rec.value().encoding == StorageEncoding::Sealed) {
        // 只能发生在这份存储未装封存器、却读到了别处封存的记录：说清楚，别报成「编码不匹配」。
        return Result<json::Value>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable,
                           "Record is sealed but this store was opened without a sealer (enable encryption or pass the "
                           "matching custom sealer): " +
                               id)};
    }
    if (rec.value().encoding != StorageEncoding::Json) {
        return Result<json::Value>{make_error_raw(ErrorCode::StorageEncodingMismatch,
                                                  "Record stored in binary, cannot read via JSON channel: " + id)};
    }
    return Result{std::get<json::Value>(rec.value().payload)};
}

auto Storage::remove(const std::string &id) const -> Result<void> {
    auto r = backend_->remove(id);
    if (r) {
        emit_change({.op = StorageChange::Operation::Remove, .id = id});
    }
    return r;
}

auto Storage::list() const -> Result<std::vector<std::string>> { return backend_->list(); }

auto Storage::contains(const std::string &id) const -> Result<bool> { return backend_->contains(id); }

auto Storage::clear() const -> Result<void> {
    auto r = backend_->clear();
    if (r) {
        emit_change({.op = StorageChange::Operation::Clear, .id = ""});
    }
    return r;
}

auto Storage::flush() const -> Result<void> { return backend_->flush(); }

// ---------- 二进制载荷 API ----------

auto Storage::put(const std::string &id, const StorageBytes &value) const -> Result<void> {
    StorageRecord rec;
    rec.id = id;
    rec.type = AURORA_RAW_TYPE;
    rec.version = 1;
    rec.encoding = StorageEncoding::Binary;
    rec.payload = value;
    rec.mtime = now_tp();
    return put_record(id, rec);
}

auto Storage::get_bytes(const std::string &id) const -> Result<StorageBytes> {
    auto rec = backend_->get_record(id);
    if (!rec) {
        return Result<StorageBytes>{rec.error()};
    }
    if (rec.value().encoding == StorageEncoding::Sealed) {
        return Result<StorageBytes>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable,
                           "Record is sealed but this store was opened without a sealer (enable encryption or pass the "
                           "matching custom sealer): " +
                               id)};
    }
    if (rec.value().encoding != StorageEncoding::Binary) {
        return Result<StorageBytes>{make_error_raw(ErrorCode::StorageEncodingMismatch,
                                                   "Record stored as JSON, cannot read via binary channel: " + id)};
    }
    return Result{std::get<StorageBytes>(rec.value().payload)};
}

auto Storage::get_value(const std::string &id) const -> Result<StorageValue> {
    auto rec = backend_->get_record(id);
    if (!rec) {
        return Result<StorageValue>{rec.error()};
    }
    return Result{rec.value().payload};
}

// ---------- 信封级 API ----------

auto Storage::put_record(const std::string &id, const StorageRecord &rec) const -> Result<void> {
    auto r = backend_->put_record(id, rec);
    if (r) {
        emit_change({.op = StorageChange::Operation::Put, .id = id});
    }
    return r;
}

auto Storage::get_record(const std::string &id) const -> Result<StorageRecord> { return backend_->get_record(id); }

// ---------- 异步 API ----------

auto Storage::async_put(const std::string &id, const json::Value &value) const -> Task<void> {
    StorageRecord rec;
    rec.id = id;
    rec.type = AURORA_RAW_TYPE;
    rec.version = 1;
    rec.encoding = StorageEncoding::Json;
    rec.payload = value;
    rec.mtime = now_tp();
    auto *be = backend_.get();
    const std::string &idc = id;
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto task = async([be, idc, rec]() -> Result<void> { return be->put_record(idc, rec); });
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    task.then([this, idc](const Result<void> &r) -> void {
        if (r.ok()) {
            emit_change({.op = StorageChange::Operation::Put, .id = idc});
        }
    });
    return task;
}

auto Storage::async_get(const std::string &id) const -> Task<json::Value> {
    auto *be = backend_.get();
    const std::string &idc = id;
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    return async([be, idc]() -> Result<json::Value> {
        auto rec = be->get_record(idc);
        if (!rec) {
            return Result<json::Value>{rec.error()};
        }
        if (rec.value().encoding != StorageEncoding::Json) {
            return Result<json::Value>{make_error_raw(ErrorCode::StorageEncodingMismatch,
                                                      "Record stored in binary, cannot read via JSON channel: " + idc)};
        }
        return Result{std::get<json::Value>(rec.value().payload)};
    });
}

auto Storage::async_put(const std::string &id, const StorageBytes &value) const -> Task<void> {
    StorageRecord rec;
    rec.id = id;
    rec.type = AURORA_RAW_TYPE;
    rec.version = 1;
    rec.encoding = StorageEncoding::Binary;
    rec.payload = value;
    rec.mtime = now_tp();
    auto *be = backend_.get();
    const std::string &idc = id;
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto task = async([be, idc, rec]() -> Result<void> { return be->put_record(idc, rec); });
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    task.then([this, idc](const Result<void> &r) -> void {
        if (r.ok()) {
            emit_change({.op = StorageChange::Operation::Put, .id = idc});
        }
    });
    return task;
}

auto Storage::async_get_value(const std::string &id) const -> Task<StorageValue> {
    auto *be = backend_.get();
    const std::string &idc = id;
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    return async([be, idc]() -> Result<StorageValue> {
        auto rec = be->get_record(idc);
        if (!rec) {
            return Result<StorageValue>{rec.error()};
        }
        return Result<StorageValue>{rec.value().payload};
    });
}

auto Storage::async_remove(const std::string &id) const -> Task<void> {
    auto *be = backend_.get();
    const std::string &idc = id;
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto task = async([be, idc]() -> Result<void> { return be->remove(idc); });
    // 误报：转入 std::function 的 lambda
    // 被本检查一律判为「不应抛出」（operator() 非 noexcept，static_assert 已证）
    // NOLINTNEXTLINE(bugprone-exception-escape)
    task.then([this, idc](const Result<void> &r) -> void {
        if (r.ok()) {
            emit_change({.op = StorageChange::Operation::Remove, .id = idc});
        }
    });
    return task;
}

auto Storage::async_list() const -> Task<std::vector<std::string>> {
    auto *be = backend_.get();
    return async([be]() -> Result<std::vector<std::string>> { return be->list(); });
}

// ---------- 跨记录事务 ----------

auto Storage::transaction(std::function<Result<void>(Storage &)> body) -> Result<void> {
    // 抑制逐操作通知。RAII 守卫保证 body 抛异常时标志必然复位——否则此后所有
    // put/remove 的变更通知会被永久静默（此前直接置位/复位即存在此缺陷）。
    // 标志读写均经 listener_mutex_：异步回调可能在 worker 线程并发发射变更。
    struct NotifySuppressGuard {
        Storage *s;
        explicit NotifySuppressGuard(Storage *storage) : s(storage) {
            std::scoped_lock lock(*s->listener_mutex_);
            s->notify_suppressed_ = true;
        }
        ~NotifySuppressGuard() {
            std::scoped_lock lock(*s->listener_mutex_);
            s->notify_suppressed_ = false;
        }
        NotifySuppressGuard(const NotifySuppressGuard &) = delete;
        auto operator=(const NotifySuppressGuard &) -> NotifySuppressGuard & = delete;
        NotifySuppressGuard(NotifySuppressGuard &&) = delete;
        auto operator=(NotifySuppressGuard &&) -> NotifySuppressGuard & = delete;
    };
    // 守卫放进内层作用域：批量通知必须在抑制标志复位**之后**发出——若在守卫存活期间
    // emit_change，事务的 Batch 事件会被自己的抑制标志静默丢弃（订阅者永远收不到）。
    Result<void> r{};
    {
        NotifySuppressGuard guard(this);
        r = backend_->transaction([this, &body](StorageBackend &) -> Result<void> { return body(*this); });
    }
    if (r) {
        emit_change({.op = StorageChange::Operation::Batch, .id = ""});
    }
    return r;
}

// ---------- 响应式变更通知 ----------

auto Storage::on_change(StorageChangeCallback cb) -> Subscription {
    std::uint64_t id = 0;
    {
        std::scoped_lock lock(*listener_mutex_);
        id = listener_seq_++;
        listeners_.push_back({.id = id, .cb = std::move(cb)});
    }
    auto *self = this;
    return Subscription([self, id]() -> void {
        std::scoped_lock lock(*self->listener_mutex_);
        const auto it = std::ranges::find_if(self->listeners_, [id](const Listener &l) -> bool { return l.id == id; });
        if (it != self->listeners_.end()) {
            self->listeners_.erase(it);
        }
    });
}

void Storage::emit_change(const StorageChange &ch) const {
    std::vector<StorageChangeCallback> cbs;
    {
        std::scoped_lock lock(*listener_mutex_);
        if (notify_suppressed_) {  // 事务抑制检查在锁内：与 transaction 的置位/复位互斥
            return;
        }
        cbs.reserve(listeners_.size());
        for (const auto &l : listeners_) {
            cbs.push_back(l.cb);
        }
    }
    for (const auto &cb : cbs) {
        cb(ch);
    }
}

// ---------- 进程级默认实例 ----------

auto Storage::set_default(Storage s) -> void { default_slot() = std::make_unique<Storage>(std::move(s)); }

auto Storage::default_instance() -> Storage & {
    auto &slot = default_slot();
    if (!slot) {
        auto r = create();
        if (r) {
            slot = std::make_unique<Storage>(std::move(r.value()));
        } else {
            // 无默认文件系统介质时不 fatal：退化为内存存储，保证 default_instance() 永远可用。
            slot = std::make_unique<Storage>(create(std::make_unique<MemoryBackend>()));
        }
    }
    return *slot;
}

}  // namespace aurora::storage
