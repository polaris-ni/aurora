#include "aurora/asset/source.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/platform.h"
#include "sha256.h"
#include "variant_key.h"

namespace aurora::asset {

namespace {

[[nodiscard]] auto source_unavailable(std::string_view source, std::string detail = {}) -> Error {
    if (detail.empty()) {
        detail = "source is not available";
    }
    return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", std::string(source)}},
                      std::move(detail));
}

[[nodiscard]] auto not_found(const AssetPath &path) -> Error {
    return make_error(ErrorCode::AssetNotFound, ErrorParams{{"path", std::string(path.str())}});
}

[[nodiscard]] auto variant_unresolved(const AssetPath &path) -> Error {
    return make_error(ErrorCode::AssetVariantUnresolved, ErrorParams{{"path", std::string(path.str())}});
}

[[nodiscard]] auto hash_mismatch(const AssetPath &path) -> Error {
    return make_error(ErrorCode::AssetHashMismatch, ErrorParams{{"path", std::string(path.str())}});
}

[[nodiscard]] auto make_meta(const AssetPath &path, AssetKind kind, const AssetVariantSpec &variant, std::string hash,
                             std::uint64_t size, std::string media_type, std::string source) -> AssetMeta {
    return AssetMeta{.path = path,
                     .kind = kind,
                     .variant = variant,
                     .hash = std::move(hash),
                     .size = size,
                     .media_type = std::move(media_type),
                     .source = std::move(source)};
}

[[nodiscard]] auto find_variant(const AssetEntry &entry, const AssetVariantSpec &variant) -> const AssetVariantEntry * {
    for (const auto &candidate : entry.variants) {
        if (detail::variant_equal(candidate.variant, variant)) {
            return &candidate;
        }
    }
    return nullptr;
}

[[nodiscard]] auto find_variant(AssetEntry &entry, const AssetVariantSpec &variant) -> AssetVariantEntry * {
    for (auto &candidate : entry.variants) {
        if (detail::variant_equal(candidate.variant, variant)) {
            return &candidate;
        }
    }
    return nullptr;
}

[[nodiscard]] auto find_entry_variant(const AssetManifest &manifest, const AssetPath &path,
                                      const AssetVariantSpec &variant)
    -> std::pair<const AssetEntry *, const AssetVariantEntry *> {
    const AssetEntry *entry = manifest.find(path);
    if (entry == nullptr) {
        return {nullptr, nullptr};
    }
    return {entry, find_variant(*entry, variant)};
}

[[nodiscard]] auto read_all(const std::filesystem::path &file) -> Result<std::vector<std::byte>> {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return make_error(ErrorCode::IOFileNotFound, ErrorParams{{"path", file.string()}});
    }
    in.seekg(0, std::ios::end);
    const auto size = in.tellg();
    if (size < 0) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", file.string()}},
                          "failed to determine file size");
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): iostream binary API takes char*
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!in) {
            return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", file.string()}},
                              "failed to read file");
        }
    }
    return bytes;
}

[[nodiscard]] auto write_all(const std::filesystem::path &file, std::span<const std::byte> bytes) -> Result<void> {
    std::error_code ec;
    if (const auto parent = file.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}},
                              "failed to create parent directory");
        }
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}},
                          "failed to open file for writing");
    }
    if (!bytes.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): iostream binary API takes const char*
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out) {
        return make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}}, "failed to write file");
    }
    return {};
}

[[nodiscard]] auto resolve_inside_root(const std::filesystem::path &root, std::string_view source)
    -> Result<std::filesystem::path> {
    if (source.empty() || source.front() == '/' || source.find('\\') != std::string_view::npos ||
        source.find("..") != std::string_view::npos) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "directory"}},
                          "manifest source must be a relative path inside the root");
    }
    std::error_code ec;
    const auto canonical_root = std::filesystem::weakly_canonical(root, ec);
    if (ec) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "directory"}},
                          "failed to canonicalize the asset root");
    }
    const auto candidate = root / std::filesystem::path(source);
    const auto canonical_candidate = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "directory"}},
                          "failed to canonicalize an asset path");
    }
    auto root_text = canonical_root.generic_string();
    while (root_text.size() > 1 && root_text.back() == '/') {
        root_text.pop_back();
    }
    const auto candidate_text = canonical_candidate.generic_string();
    const bool root_is_volume = root_text.size() == 1 || (root_text.size() == 3 && root_text[1] == ':');
    const bool inside = root_is_volume || candidate_text == root_text ||
                        (candidate_text.size() > root_text.size() && candidate_text.starts_with(root_text) &&
                         candidate_text[root_text.size()] == '/');
    if (!inside) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "directory"}},
                          "manifest source escapes the asset root");
    }
    return canonical_candidate;
}

class MemoryReader final : public AssetReader {
  public:
    MemoryReader(std::vector<std::byte> bytes, AssetMeta meta) : bytes_(std::move(bytes)), meta_(std::move(meta)) {}

    [[nodiscard]] auto read(std::span<std::byte> out) -> Result<std::size_t> override {
        const std::size_t remaining = bytes_.size() - offset_;
        const std::size_t count = std::min(out.size(), remaining);
        if (count != 0) {
            const auto source = std::span<const std::byte>(bytes_).subspan(offset_, count);
            std::memcpy(out.data(), source.data(), count);
            offset_ += count;
        }
        return count;
    }

    [[nodiscard]] auto seek(std::uint64_t offset) -> Result<void> override {
        if (offset > bytes_.size()) {
            return make_error(ErrorCode::AssetDecodeFailed, ErrorParams{{"path", std::string(meta_.path.str())}},
                              "seek offset is outside the payload");
        }
        offset_ = static_cast<std::size_t>(offset);
        return {};
    }

    [[nodiscard]] auto size() const -> std::uint64_t override { return bytes_.size(); }
    [[nodiscard]] auto meta() const -> const AssetMeta & override { return meta_; }

  private:
    std::vector<std::byte> bytes_;
    AssetMeta meta_;
    std::size_t offset_ = 0;
};

[[nodiscard]] auto make_reader(std::vector<std::byte> bytes, AssetMeta meta) -> std::unique_ptr<AssetReader> {
    return std::make_unique<MemoryReader>(std::move(bytes), std::move(meta));
}

[[nodiscard]] auto read_u16(const std::vector<std::byte> &bytes, std::size_t offset) -> std::uint16_t {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8U));
}

[[nodiscard]] auto read_u32(const std::vector<std::byte> &bytes, std::size_t offset) -> std::uint32_t {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + i])) << (i * 8U);
    }
    return value;
}

[[nodiscard]] auto read_u64(const std::vector<std::byte> &bytes, std::size_t offset) -> std::uint64_t {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(bytes[offset + i])) << (i * 8U);
    }
    return value;
}

// NOLINTNEXTLINE(bugprone-exception-escape): aggregate of move-only containers
struct ParsedPack {
    std::vector<std::byte> bytes;
    AssetManifest manifest;
    std::uint64_t blob_offset = 0;
    std::uint64_t blob_size = 0;
};

[[nodiscard]] auto parse_pack(std::vector<std::byte> bytes) -> Result<ParsedPack> {
    constexpr std::size_t header_size = 64;
    constexpr std::size_t hash_offset = 28;
    constexpr std::size_t hash_size = 32;
    if (bytes.size() < header_size) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "pack is shorter than the header"}});
    }
    const std::uint8_t magic[4] = {std::to_integer<std::uint8_t>(bytes[0]), std::to_integer<std::uint8_t>(bytes[1]),
                                   std::to_integer<std::uint8_t>(bytes[2]), std::to_integer<std::uint8_t>(bytes[3])};
    if (magic[0] != 0x41U || magic[1] != 0x55U || magic[2] != 0x50U || magic[3] != 0x4BU) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "bad AUPK magic"}});
    }
    const auto version = read_u16(bytes, 4);
    if (version != 1) {
        return make_error(ErrorCode::AssetPackCorrupt,
                          ErrorParams{{"detail", "unsupported AUPK version: " + std::to_string(version)}});
    }
    const auto manifest_size = read_u32(bytes, 8);
    const auto blob_offset = read_u64(bytes, 12);
    const auto blob_size = read_u64(bytes, 20);
    if (manifest_size > bytes.size() - header_size || blob_offset < header_size || blob_offset > bytes.size() ||
        blob_size > bytes.size() - blob_offset) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "pack section bounds are invalid"}});
    }
    if (blob_offset % 16U != 0U || blob_offset < header_size + manifest_size) {
        return make_error(ErrorCode::AssetPackCorrupt,
                          ErrorParams{{"detail", "blob offset must be 16-byte aligned after the manifest"}});
    }
    const std::span<const std::byte> pack_bytes(bytes);
    const auto manifest_span = pack_bytes.subspan(header_size, manifest_size);
    const auto hash_span = pack_bytes.subspan(hash_offset, hash_size);
    std::array<std::uint8_t, hash_size> expected_hash{};
    std::transform(hash_span.begin(), hash_span.end(), expected_hash.begin(),
                   [](std::byte byte) { return std::to_integer<std::uint8_t>(byte); });
    const auto actual_hash = detail::sha256(manifest_span);
    if (!std::equal(expected_hash.begin(), expected_hash.end(), actual_hash.begin(), actual_hash.end())) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "manifest hash mismatch"}});
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): manifest is UTF-8 JSON stored as bytes
    const std::string manifest_text(reinterpret_cast<const char *>(manifest_span.data()), manifest_span.size());
    auto manifest = AssetManifest::from_json(manifest_text);
    if (!manifest) {
        return manifest.error();
    }
    return ParsedPack{.bytes = std::move(bytes),
                      .manifest = std::move(manifest.value()),
                      .blob_offset = blob_offset,
                      .blob_size = blob_size};
}

}  // namespace

MemorySource::MemorySource(std::string name) : name_(std::move(name)) {}

auto MemorySource::add(const AssetPath &path, AssetKind kind, const AssetVariantSpec &variant,
                       std::vector<std::byte> bytes, std::string media_type) -> Result<void> {
    if (kind == AssetKind::Auto) {
        return make_error(ErrorCode::AssetUnsupportedKind, ErrorParams{{"kind", "auto"}});
    }
    const auto hash = detail::sha256_hex(bytes);
    std::scoped_lock const lock(mutex_);
    auto &slot = entries_[std::string(path.str())];
    if (!slot.has_value()) {
        slot.emplace(Entry{.meta = AssetEntry{.path = path,
                                              .kind = kind,
                                              .media_type = std::move(media_type),
                                              .variants = {},
                                              .depends_on = {},
                                              .tags = {}},
                           .payloads = {}});
    } else if (slot->meta.kind != kind) {
        return make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", std::string(path.str())}},
                          "the same logical path already has a different kind");
    }
    auto &entry = *slot;
    const auto key = detail::variant_key(variant);
    const bool replacing = entry.payloads.contains(key);
    if (replacing) {
        for (auto &variant_entry : entry.meta.variants) {
            if (detail::variant_equal(variant_entry.variant, variant)) {
                variant_entry.hash = hash;
                variant_entry.source = std::string(name_);
                break;
            }
        }
        entry.payloads[key] = std::move(bytes);
        return {};
    }
    entry.meta.variants.push_back(AssetVariantEntry{.variant = variant, .hash = hash, .source = std::string(name_)});
    std::sort(entry.meta.variants.begin(), entry.meta.variants.end(),
              [](const AssetVariantEntry &a, const AssetVariantEntry &b) {
                  return detail::variant_key(a.variant) < detail::variant_key(b.variant);
              });
    entry.payloads.emplace(key, std::move(bytes));
    return {};
}

auto MemorySource::stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> {
    std::scoped_lock const lock(mutex_);
    const auto entry_it = entries_.find(std::string(path.str()));
    if (entry_it == entries_.end()) {
        return not_found(path);
    }
    const auto &slot = entry_it->second;
    if (!slot.has_value()) {
        return not_found(path);
    }
    const auto &entry = *slot;
    const auto *variant_entry = find_variant(entry.meta, variant);
    if (variant_entry == nullptr) {
        return variant_unresolved(path);
    }
    const auto payload_it = entry.payloads.find(detail::variant_key(variant));
    if (payload_it == entry.payloads.end()) {
        return variant_unresolved(path);
    }
    return AssetStat{
        .size = payload_it->second.size(), .hash = variant_entry->hash, .media_type = entry.meta.media_type};
}

auto MemorySource::list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> {
    std::scoped_lock const lock(mutex_);
    std::vector<AssetEntry> out;
    for (const auto &[key, slot] : entries_) {
        (void)key;
        if (slot.has_value() && detail::path_has_prefix(slot->meta.path, prefix)) {
            out.push_back(slot->meta);
        }
    }
    std::sort(out.begin(), out.end(), [](const AssetEntry &a, const AssetEntry &b) { return a.path < b.path; });
    return out;
}

auto MemorySource::read(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::vector<std::byte>> {
    std::scoped_lock const lock(mutex_);
    const auto entry_it = entries_.find(std::string(path.str()));
    if (entry_it == entries_.end()) {
        return not_found(path);
    }
    const auto &slot = entry_it->second;
    if (!slot.has_value()) {
        return not_found(path);
    }
    const auto &entry = *slot;
    const auto *variant_entry = find_variant(entry.meta, variant);
    if (variant_entry == nullptr) {
        return variant_unresolved(path);
    }
    if (!expected_hash.empty() && expected_hash != variant_entry->hash) {
        return hash_mismatch(path);
    }
    const auto payload_it = entry.payloads.find(detail::variant_key(variant));
    if (payload_it == entry.payloads.end()) {
        return variant_unresolved(path);
    }
    return payload_it->second;
}

auto MemorySource::open(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::unique_ptr<AssetReader>> {
    AssetKind kind = AssetKind::Binary;
    {
        std::scoped_lock const lock(mutex_);
        const auto entry_it = entries_.find(std::string(path.str()));
        if (entry_it == entries_.end()) {
            return not_found(path);
        }
        const auto &slot = entry_it->second;
        if (!slot.has_value()) {
            return not_found(path);
        }
        const auto &entry = *slot;
        kind = entry.meta.kind;
    }
    auto bytes = read(path, variant, expected_hash);
    if (!bytes) {
        return bytes.error();
    }
    auto stat_result = stat(path, variant);
    if (!stat_result) {
        return stat_result.error();
    }
    auto meta = make_meta(path, kind, variant, stat_result.value().hash, stat_result.value().size,
                          stat_result.value().media_type, std::string(name_));
    return make_reader(std::move(bytes.value()), std::move(meta));
}

auto MemorySource::write(const AssetPath &path, const AssetVariantSpec &variant, std::span<const std::byte> bytes)
    -> Result<void> {
    const auto hash = detail::sha256_hex(bytes);
    std::scoped_lock const lock(mutex_);
    const auto entry_it = entries_.find(std::string(path.str()));
    if (entry_it == entries_.end()) {
        return not_found(path);
    }
    auto &slot = entry_it->second;
    if (!slot.has_value()) {
        return not_found(path);
    }
    auto &entry = *slot;
    auto *variant_entry = find_variant(entry.meta, variant);
    if (variant_entry == nullptr) {
        return variant_unresolved(path);
    }
    variant_entry->hash = hash;
    entry.payloads[detail::variant_key(variant)] = std::vector<std::byte>(bytes.begin(), bytes.end());
    return {};
}

DirectorySource::DirectorySource(std::filesystem::path root, AssetManifest manifest)
    : root_(std::move(root)), manifest_(std::move(manifest)) {}

auto DirectorySource::create(const std::filesystem::path &root, const std::filesystem::path &manifest_path)
    -> Result<std::shared_ptr<DirectorySource>> {
#ifdef AURORA_PLATFORM_WASM
    (void)root;
    (void)manifest_path;
    return source_unavailable("directory", "directory sources are unavailable on wasm");
#else
    if (manifest_path.empty() || manifest_path.is_absolute() || manifest_path.has_root_name() ||
        manifest_path.has_parent_path()) {
        return make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", "directory"}},
                          "manifest path must be a filename inside the asset root");
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec) || ec) {
        return source_unavailable(root.string(), "asset root is not a directory");
    }
    auto manifest_bytes = read_all(root / manifest_path);
    if (!manifest_bytes) {
        return source_unavailable(root.string(), "failed to read the asset manifest");
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): manifest file is UTF-8 JSON stored as bytes
    const std::string text(reinterpret_cast<const char *>(manifest_bytes.value().data()),
                           manifest_bytes.value().size());
    auto manifest = AssetManifest::from_json(text);
    if (!manifest) {
        return manifest.error();
    }
    return std::shared_ptr<DirectorySource>(
        new DirectorySource(std::filesystem::absolute(root), std::move(manifest.value())));
#endif
}

auto DirectorySource::resolve_file(const AssetPath &path, const AssetVariantSpec &variant) const
    -> Result<std::filesystem::path> {
    std::scoped_lock const lock(mutex_);
    const auto [entry, variant_entry] = find_entry_variant(manifest_, path, variant);
    if (entry == nullptr) {
        return not_found(path);
    }
    if (variant_entry == nullptr) {
        return variant_unresolved(path);
    }
    const std::string &source = variant_entry->source;
    auto file = resolve_inside_root(root_, source);
    if (!file) {
        return file.error();
    }
    return file.value();
}

auto DirectorySource::read_file(const std::filesystem::path &file) const -> Result<std::vector<std::byte>> {
    return read_all(file);
}

auto DirectorySource::stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> {
    auto file = resolve_file(path, variant);
    if (!file) {
        return file.error();
    }
    std::string media_type;
    std::string hash;
    {
        std::scoped_lock const lock(mutex_);
        const auto [entry, variant_entry] = find_entry_variant(manifest_, path, variant);
        if (entry == nullptr) {
            return not_found(path);
        }
        if (variant_entry == nullptr) {
            return variant_unresolved(path);
        }
        media_type = entry->media_type;
        hash = variant_entry->hash;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(file.value(), ec);
    if (ec) {
        return source_unavailable("directory", "failed to stat asset file");
    }
    return AssetStat{.size = size, .hash = std::move(hash), .media_type = std::move(media_type)};
}

auto DirectorySource::list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> {
    std::scoped_lock const lock(mutex_);
    std::vector<AssetEntry> out;
    for (const auto &entry : manifest_.entries()) {
        if (detail::path_has_prefix(entry.path, prefix)) {
            out.push_back(entry);
        }
    }
    return out;
}

auto DirectorySource::read(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::vector<std::byte>> {
    auto file = resolve_file(path, variant);
    if (!file) {
        return file.error();
    }
    auto bytes = read_file(file.value());
    if (!bytes) {
        if (bytes.error().code_enum == ErrorCode::IOFileNotFound) {
            return not_found(path);
        }
        return source_unavailable("directory", bytes.error().message);
    }
    const auto actual_hash = detail::sha256_hex(bytes.value());
    std::string manifest_hash;
    {
        std::scoped_lock const lock(mutex_);
        const auto [entry, variant_entry] = find_entry_variant(manifest_, path, variant);
        if (entry == nullptr) {
            return not_found(path);
        }
        if (variant_entry == nullptr) {
            return variant_unresolved(path);
        }
        manifest_hash = variant_entry->hash;
    }
    if (!manifest_hash.empty() && actual_hash != manifest_hash) {
        return hash_mismatch(path);
    }
    if (!expected_hash.empty() && expected_hash != actual_hash) {
        return hash_mismatch(path);
    }
    return bytes;
}

auto DirectorySource::open(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::unique_ptr<AssetReader>> {
    auto bytes = read(path, variant, expected_hash);
    if (!bytes) {
        return bytes.error();
    }
    auto stat_result = stat(path, variant);
    if (!stat_result) {
        return stat_result.error();
    }
    auto meta = make_meta(
        path,
        [&]() -> AssetKind {
            std::scoped_lock const lock(mutex_);
            const auto *entry = manifest_.find(path);
            return entry == nullptr ? AssetKind::Binary : entry->kind;
        }(),
        variant, stat_result.value().hash, stat_result.value().size, stat_result.value().media_type, "directory");
    return make_reader(std::move(bytes.value()), std::move(meta));
}

auto DirectorySource::write(const AssetPath &path, const AssetVariantSpec &variant, std::span<const std::byte> bytes)
    -> Result<void> {
    auto file = resolve_file(path, variant);
    if (!file) {
        return file.error();
    }
    return write_all(file.value(), bytes);
}

auto DirectorySource::watch(const AssetPath &path) -> Result<void> {
    std::scoped_lock const lock(mutex_);
    const auto *entry = manifest_.find(path);
    if (entry == nullptr) {
        return not_found(path);
    }
    for (const auto &variant_entry : entry->variants) {
        const std::string &source = variant_entry.source;
        auto file = resolve_inside_root(root_, source);
        if (!file) {
            return file.error();
        }
        const auto file_text = file.value().string();
        watcher_.watch(file_text);
        watch_map_[file_text] = {std::string(path.str()), detail::variant_key(variant_entry.variant)};
    }
    return {};
}

auto DirectorySource::poll() -> std::vector<AssetChange> {
    std::scoped_lock const lock(mutex_);
    std::vector<AssetChange> changes;
    const auto assets = manifest_.assets_;
    bool index_dirty = false;
    for (const auto &asset : assets) {
        for (const auto &variant_entry : asset.variants) {
            const std::string &source = variant_entry.source;
            auto file = resolve_inside_root(root_, source);
            if (!file) {
                continue;
            }
            std::error_code ec;
            const bool exists = std::filesystem::exists(file.value(), ec) && !ec;
            std::string new_hash;
            if (exists) {
                auto bytes = read_all(file.value());
                if (!bytes) {
                    continue;
                }
                new_hash = detail::sha256_hex(bytes.value());
                manifest_.blobs_[new_hash] = AssetBlob{.size = bytes.value().size(), .offset = 0, .codec = "store"};
            }
            const std::string old_hash = variant_entry.hash;
            if (new_hash == old_hash) {
                continue;
            }
            bool erased_entry = false;
            for (auto entry_it = manifest_.assets_.begin(); entry_it != manifest_.assets_.end(); ++entry_it) {
                if (entry_it->path != asset.path) {
                    continue;
                }
                for (auto variant_it = entry_it->variants.begin(); variant_it != entry_it->variants.end();
                     ++variant_it) {
                    if (detail::variant_key(variant_it->variant) != detail::variant_key(variant_entry.variant)) {
                        continue;
                    }
                    if (exists) {
                        variant_it->hash = new_hash;
                    } else {
                        entry_it->variants.erase(variant_it);
                        if (entry_it->variants.empty()) {
                            entry_it->variants.clear();
                            manifest_.assets_.erase(entry_it);
                            erased_entry = true;
                        }
                    }
                    break;
                }
                break;
            }
            index_dirty = index_dirty || erased_entry;
            changes.push_back(AssetChange{.path = asset.path,
                                          .kind = asset.kind,
                                          .old_hash = old_hash,
                                          .new_hash = new_hash,
                                          .source = "directory"});
        }
    }
    if (index_dirty) {
        manifest_.rebuild_index();
    }
    return changes;
}

PackSource::PackSource(std::vector<std::byte> bytes, AssetManifest manifest, std::uint64_t blob_offset,
                       std::uint64_t blob_size, std::string name)
    : bytes_(std::move(bytes)), manifest_(std::move(manifest)), blob_offset_(blob_offset), blob_size_(blob_size),
      name_(std::move(name)) {}

auto PackSource::open(const std::filesystem::path &file) -> Result<std::shared_ptr<PackSource>> {
    auto bytes = read_all(file);
    if (!bytes) {
        return source_unavailable(file.string(), "failed to read asset pack");
    }
    return from_memory(std::move(bytes.value()));
}

auto PackSource::from_memory(std::vector<std::byte> bytes) -> Result<std::shared_ptr<PackSource>> {
    auto parsed = parse_pack(std::move(bytes));
    if (!parsed) {
        return parsed.error();
    }
    auto pack = parsed.value();
    return std::shared_ptr<PackSource>(
        new PackSource(std::move(pack.bytes), std::move(pack.manifest), pack.blob_offset, pack.blob_size, "pack"));
}

auto PackSource::find_blob(const AssetPath &path, const AssetVariantSpec &variant) const
    -> Result<std::pair<const AssetVariantEntry *, const AssetBlob *>> {
    const auto [entry, variant_entry] = find_entry_variant(manifest_, path, variant);
    if (entry == nullptr) {
        return not_found(path);
    }
    if (variant_entry == nullptr) {
        return variant_unresolved(path);
    }
    const auto blob_it = manifest_.blobs().find(variant_entry->hash);
    if (blob_it == manifest_.blobs().end()) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "variant hash has no blob"}});
    }
    return std::pair<const AssetVariantEntry *, const AssetBlob *>{variant_entry, &blob_it->second};
}

auto PackSource::stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> {
    auto found = find_blob(path, variant);
    if (!found) {
        return found.error();
    }
    const auto &[variant_entry, blob] = found.value();
    const auto *entry = manifest_.find(path);
    return AssetStat{.size = blob->size, .hash = variant_entry->hash, .media_type = entry->media_type};
}

auto PackSource::list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> {
    std::vector<AssetEntry> out;
    for (const auto &entry : manifest_.entries()) {
        if (detail::path_has_prefix(entry.path, prefix)) {
            out.push_back(entry);
        }
    }
    return out;
}

auto PackSource::read(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::vector<std::byte>> {
    auto found = find_blob(path, variant);
    if (!found) {
        return found.error();
    }
    const auto &[variant_entry, blob] = found.value();
    if (blob->codec != "store") {
        return make_error(ErrorCode::AssetUnsupportedCodec, ErrorParams{{"codec", blob->codec}});
    }
    if (blob->offset > blob_size_ || blob->size > blob_size_ - blob->offset) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "blob range is outside the blob area"}});
    }
    const auto start = blob_offset_ + blob->offset;
    if (start > bytes_.size() || blob->size > bytes_.size() - start) {
        return make_error(ErrorCode::AssetPackCorrupt, ErrorParams{{"detail", "blob range is outside the pack"}});
    }
    std::vector<std::byte> bytes(bytes_.begin() + static_cast<std::ptrdiff_t>(start),
                                 bytes_.begin() + static_cast<std::ptrdiff_t>(start + blob->size));
    if (!expected_hash.empty() && expected_hash != variant_entry->hash) {
        return hash_mismatch(path);
    }
    const auto actual_hash = detail::sha256_hex(bytes);
    if (actual_hash != variant_entry->hash) {
        return hash_mismatch(path);
    }
    return bytes;
}

auto PackSource::open(const AssetPath &path, const AssetVariantSpec &variant, std::string_view expected_hash) const
    -> Result<std::unique_ptr<AssetReader>> {
    auto bytes = read(path, variant, expected_hash);
    if (!bytes) {
        return bytes.error();
    }
    auto stat_result = stat(path, variant);
    if (!stat_result) {
        return stat_result.error();
    }
    const auto *entry = manifest_.find(path);
    auto meta = make_meta(path, entry->kind, variant, stat_result.value().hash, stat_result.value().size,
                          stat_result.value().media_type, name_);
    return make_reader(std::move(bytes.value()), std::move(meta));
}

EmbeddedSource::EmbeddedSource(std::vector<std::byte> bytes, AssetManifest manifest, std::uint64_t blob_offset,
                               std::uint64_t blob_size)
    : PackSource(std::move(bytes), std::move(manifest), blob_offset, blob_size, "embedded") {}

auto EmbeddedSource::from_memory(std::vector<std::byte> bytes) -> Result<std::shared_ptr<EmbeddedSource>> {
    auto parsed = parse_pack(std::move(bytes));
    if (!parsed) {
        return parsed.error();
    }
    auto pack = parsed.value();
    return std::shared_ptr<EmbeddedSource>(
        new EmbeddedSource(std::move(pack.bytes), std::move(pack.manifest), pack.blob_offset, pack.blob_size));
}

}  // namespace aurora::asset