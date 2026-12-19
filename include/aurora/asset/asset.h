#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

#include "aurora/asset/loader.h"
#include "aurora/asset/manifest.h"
#include "aurora/asset/path.h"
#include "aurora/asset/source.h"
#include "aurora/core/main_queue.h"
#include "aurora/core/result.h"
#include "aurora/core/thread_pool.h"

namespace aurora::asset {

class AssetManager;

/// @brief Cooperative cancellation token for `AssetManager::load_async`.
class AssetCancelToken {
  public:
    /// @brief Create a token in the "not cancelled" state.
    AssetCancelToken() = default;

    /// @brief Request cancellation; idempotent and thread-safe.
    auto cancel() const noexcept -> void { cancelled_->store(true, std::memory_order_release); }

    /// @brief Whether cancellation was requested.
    /// @return true after `cancel()`.
    [[nodiscard]] auto cancelled() const noexcept -> bool { return cancelled_->load(std::memory_order_acquire); }

  private:
    std::shared_ptr<std::atomic<bool>> cancelled_ = std::make_shared<std::atomic<bool>>(false);
};

/// @brief RAII subscription to `AssetManager::on_changed`.
class AssetSubscription {
  public:
    AssetSubscription() = default;
    /// @brief Cancel the subscription on destruction.
    ~AssetSubscription() { reset(); }

    /// @brief Copying is disabled.
    AssetSubscription(const AssetSubscription &) = delete;
    /// @brief Copy assignment is disabled.
    /// @return Never used.
    auto operator=(const AssetSubscription &) -> AssetSubscription & = delete;
    /// @brief Move the subscription.
    /// @param other Source subscription.
    AssetSubscription(AssetSubscription &&other) noexcept : cancel_(std::move(other.cancel_)) { other.cancel_ = {}; }
    /// @brief Move-assign the subscription.
    /// @param other Source subscription.
    /// @return This subscription.
    auto operator=(AssetSubscription &&other) noexcept -> AssetSubscription & {
        if (this != &other) {
            reset();
            cancel_ = std::move(other.cancel_);
            other.cancel_ = {};
        }
        return *this;
    }

    /// @brief Cancel the subscription (idempotent, noexcept).
    auto reset() noexcept -> void {
        if (!cancel_) {
            return;
        }
        auto cancel = std::move(cancel_);
        cancel_ = {};
        try {
            cancel();
        } catch (...) {  // NOLINT(bugprone-empty-catch): destructor path must not throw
        }
    }

  private:
    friend class AssetManager;
    explicit AssetSubscription(std::function<void()> cancel) : cancel_(std::move(cancel)) {}
    std::function<void()> cancel_;
};

/// @brief Immutable decoded asset value plus metadata.
/// @tparam T Decoded payload type.
template <typename T>
struct AssetValue {
    std::shared_ptr<const T> value;  ///< shared immutable payload
    AssetMeta meta;  ///< resolved metadata

    /// @brief Access the payload.
    /// @return Pointer to T, or nullptr for an empty value.
    [[nodiscard]] auto get() const -> const T * { return value.get(); }
    /// @brief Dereference the payload.
    /// @return Const reference to T.
    [[nodiscard]] auto operator*() const -> const T & { return *value; }
    /// @brief Member access on the payload.
    /// @return Pointer to T.
    [[nodiscard]] auto operator->() const -> const T * { return value.get(); }
    /// @brief Whether a payload is present.
    /// @return true when `value` is non-null.
    explicit operator bool() const { return value != nullptr; }
};

/// @brief Device/backend lease payload returned by a `LeaseFactory`.
/// @tparam T Handle type owned by the lease.
template <typename T>
struct LeasePayload {
    std::shared_ptr<T> handle;  ///< device handle
    std::function<void(T &)> release;  ///< release callback (called once)
    std::size_t cost_bytes = 0;  ///< accounted cost
};

/// @brief Factory that creates a device/backend lease from asset bytes.
/// @tparam T Handle type.
template <typename T>
using LeaseFactory = std::function<Result<LeasePayload<T>>(const AssetMeta &, std::span<const std::byte>)>;

/// @brief Count/byte budget for `AssetLease` handles.
///
/// Leases bypass the value LRU on purpose, but they still have an independent
/// cap so a caller cannot allocate device resources without bound.
class AssetLeaseBudget {
  public:
    /// @brief Create a budget.
    /// @param limit Maximum number of live leases (0 = unlimited).
    /// @param bytes_limit Maximum accounted bytes (0 = unlimited).
    AssetLeaseBudget(std::size_t limit, std::size_t bytes_limit);

    /// @brief Reserve one lease slot.
    /// @param cost Accounted bytes.
    /// @return Success or `asset-lease-exhausted`.
    [[nodiscard]] auto reserve(std::size_t cost) -> Result<void>;

    /// @brief Release one lease slot.
    /// @param cost Accounted bytes.
    auto release(std::size_t cost) -> void;

    /// @brief Current live lease count.
    /// @return Lease count.
    [[nodiscard]] auto count() const -> std::size_t;

    /// @brief Current accounted bytes.
    /// @return Byte total.
    [[nodiscard]] auto bytes() const -> std::size_t;

  private:
    mutable std::mutex mutex_;
    std::size_t limit_ = 0;
    std::size_t bytes_limit_ = 0;
    std::size_t count_ = 0;
    std::size_t bytes_ = 0;
};

/// @brief Move-only RAII lease for device/backend resources.
/// @tparam T Handle type.
template <typename T>
class AssetLease {
  public:
    /// @brief Copying is disabled.
    AssetLease(const AssetLease &) = delete;
    /// @brief Copy assignment is disabled.
    /// @return Never used.
    auto operator=(const AssetLease &) -> AssetLease & = delete;

    /// @brief Move the lease.
    /// @param other Source lease.
    AssetLease(AssetLease &&other) noexcept = default;

    /// @brief Move-assign the lease.
    /// @param other Source lease.
    /// @return This lease.
    auto operator=(AssetLease &&other) noexcept -> AssetLease & {
        if (this != &other) {
            release();
            handle_ = std::move(other.handle_);
            release_ = std::move(other.release_);
            cost_bytes_ = other.cost_bytes_;
            released_ = other.released_;
            other.released_ = true;
        }
        return *this;
    }

    /// @brief Release the lease on destruction.
    ~AssetLease() { release(); }

    /// @brief Release the handle exactly once (idempotent, noexcept).
    auto release() noexcept -> void {
        if (released_) {
            return;
        }
        released_ = true;
        if (release_ && handle_) {
            try {
                release_(*handle_);
            } catch (...) {  // NOLINT(bugprone-empty-catch): destructor path must not throw
            }
        }
        handle_.reset();
        release_ = {};
    }

    /// @brief Access the handle.
    /// @return Raw pointer, or nullptr after release.
    [[nodiscard]] auto get() const -> T * { return handle_.get(); }
    /// @brief Dereference the handle.
    /// @return Handle reference.
    [[nodiscard]] auto operator*() const -> T & { return *handle_; }
    /// @brief Member access on the handle.
    /// @return Handle pointer.
    [[nodiscard]] auto operator->() const -> T * { return handle_.get(); }
    /// @brief Whether the lease still owns a handle.
    /// @return true before `release()`.
    explicit operator bool() const { return handle_ != nullptr; }
    /// @brief Accounted cost passed at acquisition.
    /// @return Byte cost.
    [[nodiscard]] auto cost_bytes() const -> std::size_t { return cost_bytes_; }

  private:
    friend class AssetManager;
    AssetLease(std::shared_ptr<T> handle, std::function<void(T &)> release, std::size_t cost_bytes)
        : handle_(std::move(handle)), release_(std::move(release)), cost_bytes_(cost_bytes) {}

    std::shared_ptr<T> handle_;
    std::function<void(T &)> release_;
    std::size_t cost_bytes_ = 0;
    bool released_ = false;
};

/// @brief Mutable document backed by a writable asset source.
///
/// `save()` writes bytes through the owning source and returns the refreshed
/// metadata. `reload()` re-reads the source. The document itself is not cached
/// and does not participate in the LRU budget.
class AssetDocument {
  public:
    /// @brief Copying is disabled.
    AssetDocument(const AssetDocument &) = delete;
    /// @brief Copy assignment is disabled.
    /// @return Never used.
    auto operator=(const AssetDocument &) -> AssetDocument & = delete;
    /// @brief Move the document.
    AssetDocument(AssetDocument &&) noexcept = default;
    /// @brief Move-assign the document.
    /// @return This document.
    auto operator=(AssetDocument &&) noexcept -> AssetDocument & = default;
    /// @brief Destroy the document.
    ~AssetDocument() = default;

    /// @brief Current document bytes.
    /// @return Span over the in-memory buffer.
    [[nodiscard]] auto bytes() const -> std::span<const std::byte> { return bytes_; }

    /// @brief Mutable document bytes (call `save()` to persist).
    /// @return Writable span over the in-memory buffer.
    [[nodiscard]] auto bytes() -> std::span<std::byte> { return bytes_; }

    /// @brief Current metadata.
    /// @return Metadata reference.
    [[nodiscard]] auto meta() const -> const AssetMeta & { return meta_; }

    /// @brief Write the current bytes back to the source.
    /// @return Refreshed metadata or a structured error.
    [[nodiscard]] auto save() -> Result<AssetMeta>;

    /// @brief Re-read bytes and metadata from the source.
    /// @return Success or a structured error.
    [[nodiscard]] auto reload() -> Result<void>;

  private:
    friend class AssetManager;
    struct Snapshot {
        AssetMeta meta;
        std::vector<std::byte> bytes;
    };

    AssetDocument(AssetMeta meta, std::vector<std::byte> bytes, std::function<Result<Snapshot>()> reload,
                  std::function<Result<AssetMeta>(std::span<const std::byte>)> save);

    AssetMeta meta_;
    std::vector<std::byte> bytes_;
    std::function<Result<Snapshot>()> reload_;
    std::function<Result<AssetMeta>(std::span<const std::byte>)> save_;
};

/// @brief Asset manager configuration.
struct AssetOptions {
    std::size_t cache_budget_bytes = 64ULL * 1024ULL * 1024ULL;  ///< value LRU budget (64 MB)
    std::size_t max_asset_bytes = 256ULL * 1024ULL * 1024ULL;  ///< whole-load limit (256 MB)
    std::size_t lease_limit = 128;  ///< live lease cap (0 = unlimited)
    std::size_t lease_bytes_limit = 0;  ///< lease byte cap (0 = unlimited)
    bool hot_reload = false;  ///< watch mounted directory sources
};

/// @brief Immutable asset request (value type; validated at construction).
struct AssetRequest {
    AssetPath path;  ///< logical path
    AssetKind kind = AssetKind::Auto;  ///< requested kind; Auto uses the manifest kind
    AssetVariant variant;  ///< requested variant axes
    AssetLoadOptions options;  ///< loader options that affect the produced value

    /// @brief Construct a request.
    /// @param path_value Validated logical path.
    /// @param kind_value Requested kind.
    /// @param variant_value Requested variant axes.
    /// @param options_value Loader options.
    explicit AssetRequest(AssetPath path_value, AssetKind kind_value = AssetKind::Auto, AssetVariant variant_value = {},
                          AssetLoadOptions options_value = {})
        : path(std::move(path_value)), kind(kind_value), variant(std::move(variant_value)), options(options_value) {}
};

/// @brief Cache/lease diagnostics snapshot.
struct AssetCacheStats {
    bool available = false;  ///< false when `AURORA_ENABLE_DEBUG` is off
    std::size_t entries = 0;  ///< cached values
    std::size_t bytes = 0;  ///< cached payload bytes
    std::size_t hits = 0;  ///< cache hits
    std::size_t misses = 0;  ///< cache misses
    std::size_t evictions = 0;  ///< LRU evictions
    std::size_t leases = 0;  ///< live leases
    std::size_t lease_bytes = 0;  ///< accounted lease bytes
};

/// @brief Unified asset facade: logical paths, manifest, sources, variants and
/// four lifecycles (`AssetValue` / `AssetReader` / `AssetLease` / `AssetDocument`).
///
/// The manager owns a merged manifest view over mounted sources, a mutex-guarded
/// value LRU, an in-flight decode table and an independent lease budget. It does
/// not own a worker thread; `load_async` uses `ThreadPool::default_pool()` and
/// delivers callbacks through `MainQueue`.
///
/// @note Thread: main-thread for mount/poll/manifest; load/stat may be called
///       from worker threads.
class AssetManager {
  public:
    /// @brief Create a manager with the given options.
    /// @param options Cache/lease configuration.
    /// @return New manager.
    [[nodiscard]] static auto create(AssetOptions options = {}) -> std::unique_ptr<AssetManager>;

    /// @brief Release the manager and its caches.
    ~AssetManager();

    /// @brief Copying is disabled (shared implementation owner).
    AssetManager(const AssetManager &) = delete;

    /// @brief Copy assignment is disabled.
    /// @return Never used.
    auto operator=(const AssetManager &) -> AssetManager & = delete;

    /// @brief Move the manager.
    AssetManager(AssetManager &&) noexcept;

    /// @brief Move-assign the manager.
    /// @return This manager.
    auto operator=(AssetManager &&) noexcept -> AssetManager &;

    /// @brief Mount a source under a prefix.
    /// @param prefix Mount prefix (use `AssetPath::root()` for everything).
    /// @param source Source to mount.
    /// @param priority Higher values win on the same prefix.
    /// @return Success or a duplicate/conflict error.
    [[nodiscard]] auto mount(const AssetPath &prefix, std::shared_ptr<AssetSource> source, int priority = 0)
        -> Result<void>;

    /// @brief Unmount a source by its stable name.
    /// @param source_name Source name.
    /// @return Success or `asset-not-found`.
    [[nodiscard]] auto unmount(std::string_view source_name) -> Result<void>;

    /// @brief Resolve metadata without loading bytes.
    /// @param request Request.
    /// @return Resolved metadata or a structured error.
    [[nodiscard]] auto stat(const AssetRequest &request) const -> Result<AssetMeta>;

    /// @brief List entries under a logical prefix.
    /// @param prefix Prefix; root lists everything.
    /// @return Entries or a structured error.
    [[nodiscard]] auto list(const AssetPath &prefix = AssetPath::root()) const -> Result<std::vector<AssetEntryInfo>>;

    /// @brief Load a typed value.
    /// @tparam T Payload type (Image, AssetBytes, ...).
    /// @param request Request.
    /// @return Value plus metadata or a structured error.
    template <typename T>
    [[nodiscard]] auto load(const AssetRequest &request) -> Result<AssetValue<T>> {
        auto loader = make_erased_loader();
        auto erased = loader(request, std::type_index(typeid(T)));
        if (!erased) {
            return erased.error();
        }
        auto value = std::static_pointer_cast<const T>(erased.value().value);
        return AssetValue<T>{std::move(value), std::move(erased.value().meta)};
    }

    /// @brief Load a typed value asynchronously.
    /// @tparam T Payload type.
    /// @param request Request.
    /// @param callback Delivered on the main queue (worker thread fallback when
    ///        no main loop is on duty); not invoked when cancelled.
    /// @return Cancellation token.
    template <typename T>
    auto load_async(const AssetRequest &request, std::function<void(Result<AssetValue<T>>)> callback)
        -> AssetCancelToken {
        auto token = AssetCancelToken{};
        if (!callback) {
            return token;
        }
        auto loader = make_erased_loader();
        ThreadPool::default_pool().execute([loader = std::move(loader), request, expected = std::type_index(typeid(T)),
                                            callback = std::move(callback), token]() mutable {
            if (token.cancelled()) {
                return;
            }
            auto erased = loader(request, expected);
            Result<AssetValue<T>> result = [&]() -> Result<AssetValue<T>> {
                if (!erased) {
                    return erased.error();
                }
                auto value = std::static_pointer_cast<const T>(erased.value().value);
                return AssetValue<T>{std::move(value), std::move(erased.value().meta)};
            }();
            if (token.cancelled()) {
                return;
            }
            auto deliver = [result = std::move(result), callback = std::move(callback), token]() mutable {
                if (token.cancelled()) {
                    return;
                }
                callback(std::move(result));
            };
            if (!MainQueue::try_post(deliver)) {
                deliver();
            }
        });
        return token;
    }

    /// @brief Open a streaming reader.
    /// @param request Request.
    /// @return Reader or a structured error.
    [[nodiscard]] auto open(const AssetRequest &request) -> Result<std::unique_ptr<AssetReader>>;

    /// @brief Acquire a device/backend lease.
    /// @tparam T Handle type.
    /// @param request Request.
    /// @param factory Device-specific lease factory.
    /// @return Lease or a structured error.
    template <typename T>
    [[nodiscard]] auto acquire(const AssetRequest &request, const LeaseFactory<T> &factory) -> Result<AssetLease<T>> {
        auto reader = make_erased_reader();
        auto data = reader(request);
        if (!data) {
            return data.error();
        }
        auto budget = lease_budget();
        auto payload = factory(data.value().meta, data.value().bytes);
        if (!payload) {
            return payload.error();
        }
        const std::size_t cost = payload.value().cost_bytes;
        if (auto reserved = budget->reserve(cost); !reserved) {
            if (payload.value().handle && payload.value().release) {
                try {
                    payload.value().release(*payload.value().handle);
                } catch (...) {  // NOLINT(bugprone-empty-catch): failed reservation must not leak/rethrow
                }
            }
            return reserved.error();
        }
        if (!payload.value().handle) {
            budget->release(cost);
            return make_error_raw(
                ErrorCode::AssetDecodeFailed,
                "Asset decode failed: '" + std::string(request.path.str()) + "': lease factory returned a null handle");
        }
        auto release = std::move(payload.value().release);
        return AssetLease<T>(
            std::move(payload.value().handle),
            [release = std::move(release), budget, cost](T &handle) mutable {
                budget->release(cost);
                if (release) {
                    release(handle);
                }
            },
            cost);
    }

    /// @brief Open a mutable document for a writable variant.
    /// @param request Request.
    /// @return Document or a structured error.
    [[nodiscard]] auto open_document(const AssetRequest &request) -> Result<AssetDocument>;

    /// @brief Invalidate cached values for one logical path.
    /// @param path Logical path.
    auto invalidate(const AssetPath &path) -> void;

    /// @brief Subscribe to source changes.
    /// @param callback Change callback.
    /// @return RAII subscription.
    [[nodiscard]] auto on_changed(std::function<void(const AssetChange &)> callback) -> AssetSubscription;

    /// @brief Poll all mounted sources, rebuild the manifest view and notify.
    /// @return Success or a manifest rebuild error.
    [[nodiscard]] auto poll() -> Result<void>;

    /// @brief Current merged manifest view (main-thread only).
    /// @return Manifest reference.
    [[nodiscard]] auto manifest() const -> const AssetManifest &;

    /// @brief Debug cache/lease statistics.
    /// @return Snapshot; `available == false` when debug support is compiled out.
    [[nodiscard]] auto debug_cache_stats() const -> AssetCacheStats;

  private:
    struct Impl;
    struct ErasedValue {
        std::shared_ptr<const void> value;
        AssetMeta meta;
    };
    struct ErasedBytes {
        AssetMeta meta;
        std::vector<std::byte> bytes;
    };
    using ErasedLoader = std::function<Result<ErasedValue>(const AssetRequest &, std::type_index)>;
    using ErasedReader = std::function<Result<ErasedBytes>(const AssetRequest &)>;

    explicit AssetManager(std::shared_ptr<Impl> impl);

    [[nodiscard]] auto make_erased_loader() const -> ErasedLoader;
    [[nodiscard]] auto make_erased_reader() const -> ErasedReader;
    [[nodiscard]] auto lease_budget() const -> std::shared_ptr<AssetLeaseBudget>;

    std::shared_ptr<Impl> impl_;
};

/// @brief Process-wide default asset manager with no mounted sources.
///
/// Applications inject it through `Environment::with<AssetManager*>(&manager)`
/// and callers read it back with `environment().get<AssetManager*>()`.
///
/// @return Stable singleton reference; mount/unmount on the main thread.
/// @note Thread: main-thread for mount/poll/manifest
/// @note Side-effects: first call constructs the singleton
[[nodiscard]] auto default_asset_manager() -> AssetManager &;

}  // namespace aurora::asset