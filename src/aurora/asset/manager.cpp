#include <algorithm>
#include <cmath>
#include <exception>
#include <future>
#include <limits>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/asset/asset.h"
#include "sha256.h"
#include "variant_key.h"

namespace aurora::asset {

namespace {

constexpr float AURORA_SCALE_EPSILON = 1.0e-6F;

[[nodiscard]] auto owner_key(const AssetPath &path, const AssetVariantSpec &variant) -> std::string {
    return std::string(path.str()) + '\x1f' + detail::variant_key(variant);
}

[[nodiscard]] auto path_key(const AssetPath &path) -> std::string { return std::string(path.str()); }

[[nodiscard]] auto join_path(const AssetPath &prefix, const AssetPath &inner) -> Result<AssetPath> {
    if (prefix.is_root()) {
        return inner;
    }
    return AssetPath::parse(std::string(prefix.str()) + "/" + std::string(inner.str()));
}

[[nodiscard]] auto count_subtags(std::string_view locale) -> int {
    if (locale.empty()) {
        return 0;
    }
    int count = 1;
    for (const char c : locale) {
        if (c == '-') {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] auto locale_matches(std::string_view request, std::string_view candidate) -> bool {
    if (candidate.empty()) {
        return true;
    }
    if (request == candidate) {
        return true;
    }
    return request.size() > candidate.size() && request.starts_with(candidate) && request[candidate.size()] == '-';
}

[[nodiscard]] auto scale_score(float requested, float candidate, float min_above, float max_below) -> int {
    if (std::abs(candidate - requested) <= AURORA_SCALE_EPSILON) {
        return 8;
    }
    if (std::isfinite(min_above) && std::abs(candidate - min_above) <= AURORA_SCALE_EPSILON) {
        return 7;
    }
    if (std::isfinite(max_below) && std::abs(candidate - max_below) <= AURORA_SCALE_EPSILON) {
        return 6;
    }
    return 0;
}

[[nodiscard]] auto candidate_tags(const AssetEntry &entry, const AssetVariantSpec &variant) -> std::vector<AssetTag> {
    std::vector<AssetTag> tags = entry.tags;
    tags.insert(tags.end(), variant.tags.begin(), variant.tags.end());
    return tags;
}

[[nodiscard]] auto select_variant(const AssetEntry &entry, const AssetVariantSpec &request)
    -> Result<AssetVariantEntry> {
    const auto hard_ok = [&](const AssetVariantEntry &variant) {
        if (request.appearance != AssetAppearance::Any && variant.variant.appearance != AssetAppearance::Any &&
            variant.variant.appearance != request.appearance) {
            return false;
        }
        if (request.platform != AssetPlatform::Any && variant.variant.platform != AssetPlatform::Any &&
            variant.variant.platform != request.platform) {
            return false;
        }
        if (!request.locale.empty() && !locale_matches(request.locale, variant.variant.locale)) {
            return false;
        }
        const auto tags = candidate_tags(entry, variant.variant);
        return request.tags.empty() || detail::tag_subset(request.tags, tags);
    };

    float min_above = std::numeric_limits<float>::infinity();
    float max_below = -std::numeric_limits<float>::infinity();
    for (const auto &variant : entry.variants) {
        if (!hard_ok(variant)) {
            continue;
        }
        if (variant.variant.scale > request.scale && variant.variant.scale < min_above) {
            min_above = variant.variant.scale;
        }
        if (variant.variant.scale < request.scale && variant.variant.scale > max_below) {
            max_below = variant.variant.scale;
        }
    }

    int best_score = -1;
    std::vector<const AssetVariantEntry *> best;
    for (const auto &variant : entry.variants) {
        if (!hard_ok(variant)) {
            continue;
        }

        int score = scale_score(request.scale, variant.variant.scale, min_above, max_below);

        if (request.appearance == AssetAppearance::Any) {
            score += variant.variant.appearance == AssetAppearance::Any ? 4 : 3;
        } else {
            score += variant.variant.appearance == AssetAppearance::Any ? 3 : 4;
        }

        if (request.locale.empty()) {
            score += variant.variant.locale.empty() ? 2 : 0;
        } else if (!variant.variant.locale.empty()) {
            score += count_subtags(variant.variant.locale);
        }

        if (request.platform == AssetPlatform::Any) {
            score += variant.variant.platform == AssetPlatform::Any ? 1 : 0;
        } else {
            score += variant.variant.platform == AssetPlatform::Any ? 0 : 1;
        }

        if (!request.tags.empty()) {
            score += static_cast<int>(request.tags.size());
        }

        if (score > best_score) {
            best_score = score;
            best.clear();
            best.push_back(&variant);
        } else if (score == best_score) {
            best.push_back(&variant);
        }
    }

    if (best.empty()) {
        return make_error(ErrorCode::AssetVariantUnresolved, ErrorParams{{"path", std::string(entry.path.str())}});
    }
    if (best.size() > 1) {
        return make_error(ErrorCode::AssetAmbiguous, ErrorParams{{"path", std::string(entry.path.str())}},
                          "multiple variants scored equally; make the request more specific");
    }
    return *best.front();
}

}  // namespace

// ============================================================================
// AssetLeaseBudget
// ============================================================================

AssetLeaseBudget::AssetLeaseBudget(std::size_t limit, std::size_t bytes_limit)
    : limit_(limit), bytes_limit_(bytes_limit) {}

auto AssetLeaseBudget::reserve(std::size_t cost) -> Result<void> {
    std::scoped_lock const lock(mutex_);
    if (limit_ != 0 && count_ >= limit_) {
        return make_error(ErrorCode::AssetLeaseExhausted);
    }
    if (bytes_limit_ != 0 && (cost > bytes_limit_ || bytes_ > bytes_limit_ - cost)) {
        return make_error(ErrorCode::AssetLeaseExhausted);
    }
    ++count_;
    bytes_ += cost;
    return {};
}

auto AssetLeaseBudget::release(std::size_t cost) -> void {
    std::scoped_lock const lock(mutex_);
    if (count_ != 0) {
        --count_;
    }
    bytes_ = cost >= bytes_ ? 0 : bytes_ - cost;
}

auto AssetLeaseBudget::count() const -> std::size_t {
    std::scoped_lock const lock(mutex_);
    return count_;
}

auto AssetLeaseBudget::bytes() const -> std::size_t {
    std::scoped_lock const lock(mutex_);
    return bytes_;
}

// ============================================================================
// AssetDocument
// ============================================================================

AssetDocument::AssetDocument(AssetMeta meta, std::vector<std::byte> bytes, std::function<Result<Snapshot>()> reload,
                             std::function<Result<AssetMeta>(std::span<const std::byte>)> save)
    : meta_(std::move(meta)), bytes_(std::move(bytes)), reload_(std::move(reload)), save_(std::move(save)) {}

auto AssetDocument::save() -> Result<AssetMeta> {
    auto saved = save_(bytes_);
    if (!saved) {
        return saved.error();
    }
    meta_ = saved.value();
    return meta_;
}

auto AssetDocument::reload() -> Result<void> {
    auto loaded = reload_();
    if (!loaded) {
        return loaded.error();
    }
    meta_ = std::move(loaded.value().meta);
    bytes_ = std::move(loaded.value().bytes);
    return {};
}

// ============================================================================
// AssetManager::Impl
// ============================================================================

struct AssetManager::Impl : std::enable_shared_from_this<Impl> {
    struct Mount {
        AssetPath prefix;
        std::shared_ptr<AssetSource> source;
        int priority = 0;
        std::size_t order = 0;
    };

    struct VariantOwner {
        std::shared_ptr<AssetSource> source;
        AssetPath inner;
        int priority = 0;
        std::size_t order = 0;
        std::size_t prefix_segments = 0;
    };

    struct Resolved {
        AssetEntry entry;
        AssetVariantEntry variant;
        std::shared_ptr<AssetSource> source;
        AssetPath inner;
    };

    struct DocumentResolved {
        AssetEntry entry;
        AssetVariantEntry variant;
        std::shared_ptr<AssetSource> source;
        AssetPath inner;
        AssetMeta meta;
        std::vector<std::byte> bytes;
    };

    struct CacheEntry {
        ErasedValue value;
        std::size_t bytes = 0;
        std::list<std::string>::iterator position;
    };

    explicit Impl(AssetOptions options_value) : options(options_value) {
        lease_budget = std::make_shared<AssetLeaseBudget>(options.lease_limit, options.lease_bytes_limit);
    }

    [[nodiscard]] auto rebuild_locked() -> Result<void>;
    [[nodiscard]] auto resolve_locked(const AssetRequest &request) const -> Result<Resolved>;
    [[nodiscard]] auto document_resolved(const AssetRequest &request) -> Result<DocumentResolved>;
    [[nodiscard]] auto load(const AssetRequest &request, std::type_index expected) -> Result<ErasedValue>;
    [[nodiscard]] auto load_uncached(const Resolved &resolved, std::type_index expected,
                                     AssetLoadOptions load_options) const -> Result<ErasedValue>;
    [[nodiscard]] auto read_bytes(const AssetRequest &request) -> Result<ErasedBytes>;
    [[nodiscard]] auto open_reader(const AssetRequest &request) -> Result<std::unique_ptr<AssetReader>>;
    auto invalidate(const AssetPath &path) -> void;
    auto invalidate_locked(const AssetPath &path) -> void;
    [[nodiscard]] auto stats() const -> AssetCacheStats;

    AssetOptions options;
    mutable std::mutex mutex;
    std::vector<Mount> mounts;
    std::size_t next_order = 0;
    AssetManifest manifest;
    std::unordered_map<std::string, VariantOwner> owners;
    std::unordered_map<std::string, CacheEntry> cache;
    std::list<std::string> lru;
    std::size_t cache_bytes = 0;
    std::size_t hits = 0;
    std::size_t misses = 0;
    std::size_t evictions = 0;
    std::unordered_map<std::string, std::shared_future<Result<ErasedValue>>> inflight;
    std::unordered_map<std::string, std::uint64_t> generations;
    std::shared_ptr<AssetLeaseBudget> lease_budget;
    std::vector<std::shared_ptr<std::function<void(const AssetChange &)>>> listeners;
};

auto AssetManager::Impl::rebuild_locked() -> Result<void> {
    std::vector<std::size_t> order(mounts.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t left, std::size_t right) {
        const auto &a = mounts[left];
        const auto &b = mounts[right];
        const auto a_segments = a.prefix.segment_count();
        const auto b_segments = b.prefix.segment_count();
        if (a_segments != b_segments) {
            return a_segments > b_segments;
        }
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.order > b.order;
    });

    std::vector<AssetEntry> merged;
    std::unordered_map<std::string, std::size_t> index;
    std::unordered_map<std::string, VariantOwner> new_owners;

    for (const std::size_t mount_index : order) {
        const auto &mount = mounts[mount_index];
        auto listed = mount.source->list(AssetPath::root());
        if (!listed) {
            return listed.error();
        }
        for (const auto &source_entry : listed.value()) {
            auto logical = join_path(mount.prefix, source_entry.path);
            if (!logical) {
                return logical.error();
            }
            const std::string key = path_key(logical.value());
            auto existing = index.find(key);
            if (existing == index.end()) {
                AssetEntry entry = source_entry;
                entry.path = std::move(logical.value());
                for (auto &dep : entry.depends_on) {
                    auto rewritten = join_path(mount.prefix, dep);
                    if (!rewritten) {
                        return rewritten.error();
                    }
                    dep = std::move(rewritten.value());
                }
                for (const auto &variant : entry.variants) {
                    new_owners.emplace(owner_key(entry.path, variant.variant),
                                       VariantOwner{.source = mount.source,
                                                    .inner = source_entry.path,
                                                    .priority = mount.priority,
                                                    .order = mount.order,
                                                    .prefix_segments = mount.prefix.segment_count()});
                }
                index.emplace(key, merged.size());
                merged.push_back(std::move(entry));
                continue;
            }

            auto &entry = merged[existing->second];
            if (entry.kind != source_entry.kind) {
                return make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", key}},
                                  "the same logical path has a different kind across sources");
            }
            for (const auto &tag : source_entry.tags) {
                const bool present = std::any_of(entry.tags.begin(), entry.tags.end(), [&](const AssetTag &candidate) {
                    return candidate.key == tag.key && candidate.value == tag.value;
                });
                if (!present) {
                    entry.tags.push_back(tag);
                }
            }
            for (const auto &dep : source_entry.depends_on) {
                auto rewritten = join_path(mount.prefix, dep);
                if (!rewritten) {
                    return rewritten.error();
                }
                const bool present =
                    std::any_of(entry.depends_on.begin(), entry.depends_on.end(),
                                [&](const AssetPath &candidate) { return candidate == rewritten.value(); });
                if (!present) {
                    entry.depends_on.push_back(std::move(rewritten.value()));
                }
            }
            for (const auto &source_variant : source_entry.variants) {
                const std::string variant_key = owner_key(entry.path, source_variant.variant);
                auto owner_it = new_owners.find(variant_key);
                const auto new_owner = VariantOwner{.source = mount.source,
                                                    .inner = source_entry.path,
                                                    .priority = mount.priority,
                                                    .order = mount.order,
                                                    .prefix_segments = mount.prefix.segment_count()};
                if (owner_it == new_owners.end()) {
                    new_owners.emplace(variant_key, new_owner);
                    entry.variants.push_back(source_variant);
                    continue;
                }
                const auto &old_owner = owner_it->second;
                const bool newer = std::tie(old_owner.prefix_segments, old_owner.priority, old_owner.order) <
                                   std::tie(new_owner.prefix_segments, new_owner.priority, new_owner.order);
                if (!newer) {
                    continue;
                }
                owner_it->second = new_owner;
                for (auto &variant : entry.variants) {
                    if (detail::variant_equal(variant.variant, source_variant.variant)) {
                        variant = source_variant;
                        break;
                    }
                }
            }
        }
    }

    auto rebuilt = AssetManifest::from_entries(std::move(merged));
    if (!rebuilt) {
        return rebuilt.error();
    }
    manifest = std::move(rebuilt.value());
    owners = std::move(new_owners);
    return {};
}

auto AssetManager::Impl::resolve_locked(const AssetRequest &request) const -> Result<Resolved> {
    const AssetEntry *entry = manifest.find(request.path);
    if (entry == nullptr) {
        return make_error(ErrorCode::AssetNotFound, ErrorParams{{"path", std::string(request.path.str())}});
    }
    if (request.kind != AssetKind::Auto && request.kind != entry->kind) {
        return make_error(ErrorCode::AssetUnsupportedKind,
                          ErrorParams{{"kind", std::string(asset_kind_text(request.kind))}},
                          "the requested kind does not match the manifest entry");
    }
    auto selected = select_variant(*entry, request.variant);
    if (!selected) {
        return selected.error();
    }
    const auto owner_it = owners.find(owner_key(request.path, selected.value().variant));
    if (owner_it == owners.end()) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "merged manifest"}},
                          "the selected variant has no owning source");
    }
    return Resolved{.entry = *entry,
                    .variant = std::move(selected.value()),
                    .source = owner_it->second.source,
                    .inner = owner_it->second.inner};
}

auto AssetManager::Impl::document_resolved(const AssetRequest &request) -> Result<DocumentResolved> {
    std::optional<Resolved> resolved;
    {
        std::scoped_lock const lock(mutex);
        auto found = resolve_locked(request);
        if (!found) {
            return found.error();
        }
        resolved = std::move(found.value());
    }
    if (options.max_asset_bytes != 0) {
        auto info = resolved->source->stat(resolved->inner, resolved->variant.variant);
        if (!info) {
            return info.error();
        }
        if (info.value().size > options.max_asset_bytes) {
            return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved->entry.path.str())}});
        }
    }
    auto bytes = resolved->source->read(resolved->inner, resolved->variant.variant, resolved->variant.hash);
    if (!bytes) {
        return bytes.error();
    }
    if (options.max_asset_bytes != 0 && bytes.value().size() > options.max_asset_bytes) {
        return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved->entry.path.str())}});
    }
    auto hash = detail::sha256_hex(bytes.value());
    AssetMeta meta{.path = resolved->entry.path,
                   .kind = resolved->entry.kind,
                   .variant = resolved->variant.variant,
                   .hash = std::move(hash),
                   .size = bytes.value().size(),
                   .media_type = resolved->entry.media_type,
                   .source = std::string(resolved->source->name())};
    return DocumentResolved{.entry = std::move(resolved->entry),
                            .variant = std::move(resolved->variant),
                            .source = std::move(resolved->source),
                            .inner = std::move(resolved->inner),
                            .meta = std::move(meta),
                            .bytes = std::move(bytes.value())};
}

auto AssetManager::Impl::load_uncached(const Resolved &resolved, std::type_index expected,
                                       AssetLoadOptions load_options) const -> Result<ErasedValue> {
    if (options.max_asset_bytes != 0) {
        auto info = resolved.source->stat(resolved.inner, resolved.variant.variant);
        if (!info) {
            return info.error();
        }
        if (info.value().size > options.max_asset_bytes) {
            return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved.entry.path.str())}});
        }
    }
    auto bytes = resolved.source->read(resolved.inner, resolved.variant.variant, resolved.variant.hash);
    if (!bytes) {
        return bytes.error();
    }
    if (options.max_asset_bytes != 0 && bytes.value().size() > options.max_asset_bytes) {
        return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved.entry.path.str())}});
    }
    AssetMeta meta{.path = resolved.entry.path,
                   .kind = resolved.entry.kind,
                   .variant = resolved.variant.variant,
                   .hash = resolved.variant.hash,
                   .size = bytes.value().size(),
                   .media_type = resolved.entry.media_type,
                   .source = std::string(resolved.source->name())};
    AssetLoadContext context{.meta = meta,
                             .bytes = std::span<const std::byte>(bytes.value().data(), bytes.value().size()),
                             .options = load_options};
    auto loaded = AssetLoaderRegistry::instance().load(context, expected);
    if (!loaded) {
        return loaded.error();
    }
    if (!loaded.value()) {
        return make_error_raw(ErrorCode::AssetDecodeFailed, "Asset decode failed: '" +
                                                                std::string(resolved.entry.path.str()) +
                                                                "': asset loader returned a null value");
    }
    return ErasedValue{.value = std::move(loaded.value()), .meta = std::move(meta)};
}

auto AssetManager::Impl::load(const AssetRequest &request, std::type_index expected) -> Result<ErasedValue> {
    std::string cache_key;
    std::string flight_key;
    std::uint64_t generation = 0;
    std::shared_future<Result<ErasedValue>> pending;
    std::shared_ptr<std::promise<Result<ErasedValue>>> promise;
    bool wait_for_other = false;
    std::optional<Resolved> resolved;
    AssetPath path = request.path;

    {
        std::scoped_lock const lock(mutex);
        auto found = resolve_locked(request);
        if (!found) {
            return found.error();
        }
        resolved = std::move(found.value());
        const auto &value = *resolved;
        cache_key = path_key(value.entry.path) + '\x1f' + value.variant.hash + '\x1f' +
                    std::string(asset_kind_text(value.entry.kind)) + '\x1f' + expected.name() + '\x1f' +
                    std::to_string(AssetLoaderRegistry::instance().version()) + '\x1f' + request.options.signature();
        generation = generations.try_emplace(path_key(value.entry.path), 0).first->second;
        flight_key = cache_key + '\x1f' + std::to_string(generation);

        const auto cached = cache.find(cache_key);
        if (cached != cache.end()) {
            ++hits;
            lru.splice(lru.begin(), lru, cached->second.position);
            return cached->second.value;
        }
        ++misses;
        const auto in_flight = inflight.find(flight_key);
        if (in_flight != inflight.end()) {
            pending = in_flight->second;
            wait_for_other = true;
            resolved.reset();
        } else {
            promise = std::make_shared<std::promise<Result<ErasedValue>>>();
            pending = promise->get_future().share();
            inflight.emplace(flight_key, pending);
        }
    }

    if (wait_for_other) {
        return pending.get();
    }

    Result<ErasedValue> result =
        make_error(ErrorCode::AssetDecodeFailed, ErrorParams{{"path", std::string(path.str())}});
    try {
        if (resolved.has_value()) {
            result = load_uncached(*resolved, expected, request.options);
        }
    } catch (const std::exception &exception) {
        result = make_error_raw(ErrorCode::AssetDecodeFailed,
                                "Asset decode failed: '" + std::string(path.str()) + "': " + exception.what());
    } catch (...) {
        result = make_error_raw(ErrorCode::AssetDecodeFailed, "Asset decode failed: '" + std::string(path.str()) +
                                                                  "': unknown exception while decoding an asset");
    }

    if (promise) {
        promise->set_value(result);
    }
    {
        std::scoped_lock const lock(mutex);
        inflight.erase(flight_key);
        if (result.ok() && generations[path_key(path)] == generation) {
            const std::size_t bytes = result.value().meta.size;
            const auto existing = cache.find(cache_key);
            if (existing != cache.end()) {
                cache_bytes -= existing->second.bytes;
                existing->second.value = result.value();
                existing->second.bytes = bytes;
                lru.splice(lru.begin(), lru, existing->second.position);
            } else {
                lru.push_front(cache_key);
                cache.emplace(cache_key, CacheEntry{.value = result.value(), .bytes = bytes, .position = lru.begin()});
            }
            cache_bytes += bytes;
            while (options.cache_budget_bytes != 0 && cache_bytes > options.cache_budget_bytes && !lru.empty()) {
                const std::string victim = lru.back();
                lru.pop_back();
                const auto victim_it = cache.find(victim);
                if (victim_it != cache.end()) {
                    cache_bytes -= victim_it->second.bytes;
                    cache.erase(victim_it);
                    ++evictions;
                }
            }
        }
    }
    return result;
}

auto AssetManager::Impl::read_bytes(const AssetRequest &request) -> Result<ErasedBytes> {
    std::optional<Resolved> resolved;
    {
        std::scoped_lock const lock(mutex);
        auto found = resolve_locked(request);
        if (!found) {
            return found.error();
        }
        resolved = std::move(found.value());
    }
    if (options.max_asset_bytes != 0) {
        auto info = resolved->source->stat(resolved->inner, resolved->variant.variant);
        if (!info) {
            return info.error();
        }
        if (info.value().size > options.max_asset_bytes) {
            return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved->entry.path.str())}});
        }
    }
    auto bytes = resolved->source->read(resolved->inner, resolved->variant.variant, resolved->variant.hash);
    if (!bytes) {
        return bytes.error();
    }
    if (options.max_asset_bytes != 0 && bytes.value().size() > options.max_asset_bytes) {
        return make_error(ErrorCode::AssetTooLarge, ErrorParams{{"path", std::string(resolved->entry.path.str())}});
    }
    return ErasedBytes{.meta = AssetMeta{.path = resolved->entry.path,
                                         .kind = resolved->entry.kind,
                                         .variant = resolved->variant.variant,
                                         .hash = resolved->variant.hash,
                                         .size = bytes.value().size(),
                                         .media_type = resolved->entry.media_type,
                                         .source = std::string(resolved->source->name())},
                       .bytes = std::move(bytes.value())};
}

auto AssetManager::Impl::open_reader(const AssetRequest &request) -> Result<std::unique_ptr<AssetReader>> {
    std::optional<Resolved> resolved;
    {
        std::scoped_lock const lock(mutex);
        auto found = resolve_locked(request);
        if (!found) {
            return found.error();
        }
        resolved = std::move(found.value());
    }
    return resolved->source->open(resolved->inner, resolved->variant.variant, resolved->variant.hash);
}

auto AssetManager::Impl::invalidate_locked(const AssetPath &path) -> void {
    ++generations[path_key(path)];
    for (auto it = cache.begin(); it != cache.end();) {
        if (it->second.value.meta.path == path) {
            lru.erase(it->second.position);
            cache_bytes -= it->second.bytes;
            it = cache.erase(it);
        } else {
            ++it;
        }
    }
}

auto AssetManager::Impl::invalidate(const AssetPath &path) -> void {
    std::scoped_lock const lock(mutex);
    invalidate_locked(path);
}

auto AssetManager::Impl::stats() const -> AssetCacheStats {
#ifdef AURORA_ENABLE_DEBUG
    std::scoped_lock const lock(mutex);
    return AssetCacheStats{.available = true,
                           .entries = cache.size(),
                           .bytes = cache_bytes,
                           .hits = hits,
                           .misses = misses,
                           .evictions = evictions,
                           .leases = lease_budget->count(),
                           .lease_bytes = lease_budget->bytes()};
#else
    return AssetCacheStats{.available = false};
#endif
}

// ============================================================================
// AssetManager
// ============================================================================

AssetManager::AssetManager(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

AssetManager::~AssetManager() = default;

AssetManager::AssetManager(AssetManager &&) noexcept = default;

auto AssetManager::operator=(AssetManager &&) noexcept -> AssetManager & = default;

auto AssetManager::create(AssetOptions options) -> std::unique_ptr<AssetManager> {
    register_builtin_asset_loaders();
    return std::unique_ptr<AssetManager>(new AssetManager(std::make_shared<Impl>(options)));
}

auto AssetManager::mount(const AssetPath &prefix, std::shared_ptr<AssetSource> source, int priority) -> Result<void> {
    if (!source) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "null"}}, "source is null");
    }
    std::scoped_lock const lock(impl_->mutex);
    impl_->mounts.push_back(
        Impl::Mount{.prefix = prefix, .source = std::move(source), .priority = priority, .order = impl_->next_order++});
    if (impl_->options.hot_reload) {
        const auto &mounted = impl_->mounts.back().source;
        if (auto listed = mounted->list(AssetPath::root()); listed) {
            for (const auto &entry : listed.value()) {
                (void)mounted->watch(entry.path);
            }
        }
    }
    auto rebuilt = impl_->rebuild_locked();
    if (!rebuilt) {
        impl_->mounts.pop_back();
        (void)impl_->rebuild_locked();
        return rebuilt.error();
    }
    return {};
}

auto AssetManager::unmount(std::string_view source_name) -> Result<void> {
    std::scoped_lock const lock(impl_->mutex);
    const auto it = std::find_if(impl_->mounts.begin(), impl_->mounts.end(),
                                 [&](const Impl::Mount &mount) { return mount.source->name() == source_name; });
    if (it == impl_->mounts.end()) {
        return make_error(ErrorCode::AssetNotFound, ErrorParams{{"path", std::string(source_name)}});
    }
    auto removed = std::move(*it);
    impl_->mounts.erase(it);
    auto rebuilt = impl_->rebuild_locked();
    if (!rebuilt) {
        impl_->mounts.push_back(std::move(removed));
        (void)impl_->rebuild_locked();
        return rebuilt.error();
    }
    return {};
}

auto AssetManager::stat(const AssetRequest &request) const -> Result<AssetMeta> {
    std::optional<Impl::Resolved> resolved;
    {
        std::scoped_lock const lock(impl_->mutex);
        auto found = impl_->resolve_locked(request);
        if (!found) {
            return found.error();
        }
        resolved = std::move(found.value());
    }
    auto stat_result = resolved->source->stat(resolved->inner, resolved->variant.variant);
    if (!stat_result) {
        return stat_result.error();
    }
    return AssetMeta{.path = resolved->entry.path,
                     .kind = resolved->entry.kind,
                     .variant = resolved->variant.variant,
                     .hash = stat_result.value().hash,
                     .size = stat_result.value().size,
                     .media_type = stat_result.value().media_type,
                     .source = std::string(resolved->source->name())};
}

auto AssetManager::list(const AssetPath &prefix) const -> Result<std::vector<AssetEntryInfo>> {
    std::scoped_lock const lock(impl_->mutex);
    std::vector<AssetEntryInfo> out;
    for (const auto &entry : impl_->manifest.entries()) {
        if (detail::path_has_prefix(entry.path, prefix)) {
            out.push_back(entry);
        }
    }
    return out;
}

auto AssetManager::open(const AssetRequest &request) -> Result<std::unique_ptr<AssetReader>> {
    return impl_->open_reader(request);
}

auto AssetManager::open_document(const AssetRequest &request) -> Result<AssetDocument> {
    auto resolved = impl_->document_resolved(request);
    if (!resolved) {
        return resolved.error();
    }
    auto data = std::move(resolved.value());
    auto impl = impl_;
    auto source = data.source;
    auto inner = data.inner;
    auto logical = data.entry.path;
    auto variant = data.variant.variant;
    auto kind = data.entry.kind;
    auto media_type = data.entry.media_type;

    auto reload = [source, inner, logical, variant, kind, media_type]() -> Result<AssetDocument::Snapshot> {
        auto bytes = source->read(inner, variant, {});
        if (!bytes) {
            return bytes.error();
        }
        auto hash = detail::sha256_hex(bytes.value());
        return AssetDocument::Snapshot{.meta = AssetMeta{.path = logical,
                                                         .kind = kind,
                                                         .variant = variant,
                                                         .hash = std::move(hash),
                                                         .size = bytes.value().size(),
                                                         .media_type = media_type,
                                                         .source = std::string(source->name())},
                                       .bytes = std::move(bytes.value())};
    };
    auto save = [impl, source, inner, logical, variant, kind,
                 media_type](std::span<const std::byte> bytes) -> Result<AssetMeta> {
        auto written = source->write(inner, variant, bytes);
        if (!written) {
            return make_error_raw(ErrorCode::AssetWriteFailed, "Asset write failed: '" + std::string(logical.str()) +
                                                                   "': " + written.error().message);
        }
        const auto hash = detail::sha256_hex(bytes);
        {
            std::scoped_lock const lock(impl->mutex);
            (void)impl->rebuild_locked();
        }
        impl->invalidate(logical);
        return AssetMeta{.path = logical,
                         .kind = kind,
                         .variant = variant,
                         .hash = hash,
                         .size = bytes.size(),
                         .media_type = media_type,
                         .source = std::string(source->name())};
    };
    return AssetDocument(std::move(data.meta), std::move(data.bytes), std::move(reload), std::move(save));
}

auto AssetManager::invalidate(const AssetPath &path) -> void { impl_->invalidate(path); }

auto AssetManager::on_changed(std::function<void(const AssetChange &)> callback) -> AssetSubscription {
    auto listener = std::make_shared<std::function<void(const AssetChange &)>>(std::move(callback));
    {
        std::scoped_lock const lock(impl_->mutex);
        impl_->listeners.push_back(listener);
    }
    std::weak_ptr<Impl> weak = impl_;
    return AssetSubscription([weak, listener] {
        if (auto locked = weak.lock()) {
            std::scoped_lock const lock(locked->mutex);
            auto &listeners = locked->listeners;
            listeners.erase(std::remove(listeners.begin(), listeners.end(), listener), listeners.end());
        }
    });
}

auto AssetManager::poll() -> Result<void> {
    std::vector<Impl::Mount> mounts;
    {
        std::scoped_lock const lock(impl_->mutex);
        mounts = impl_->mounts;
    }
    std::vector<AssetChange> changes;
    for (const auto &mount : mounts) {
        auto polled = mount.source->poll();
        for (auto &change : polled) {
            auto logical = join_path(mount.prefix, change.path);
            if (!logical) {
                continue;
            }
            change.path = std::move(logical.value());
            changes.push_back(std::move(change));
        }
    }

    std::vector<std::shared_ptr<std::function<void(const AssetChange &)>>> listeners;
    {
        std::scoped_lock const lock(impl_->mutex);
        auto rebuilt = impl_->rebuild_locked();
        if (!rebuilt) {
            return rebuilt.error();
        }
        for (const auto &change : changes) {
            impl_->invalidate_locked(change.path);
        }
        listeners = impl_->listeners;
    }
    for (const auto &change : changes) {
        for (const auto &listener : listeners) {
            try {
                if (*listener) {
                    (*listener)(change);
                }
            } catch (...) {  // NOLINT(bugprone-empty-catch): observers must not break polling
            }
        }
    }
    return {};
}

auto AssetManager::manifest() const -> const AssetManifest & { return impl_->manifest; }

auto AssetManager::debug_cache_stats() const -> AssetCacheStats { return impl_->stats(); }

auto AssetManager::make_erased_loader() const -> ErasedLoader {
    auto impl = impl_;
    return [impl](const AssetRequest &request, std::type_index expected) { return impl->load(request, expected); };
}

auto AssetManager::make_erased_reader() const -> ErasedReader {
    auto impl = impl_;
    return [impl](const AssetRequest &request) { return impl->read_bytes(request); };
}

auto AssetManager::lease_budget() const -> std::shared_ptr<AssetLeaseBudget> { return impl_->lease_budget; }

auto default_asset_manager() -> AssetManager & {
    static auto manager = AssetManager::create();
    return *manager;
}

}  // namespace aurora::asset