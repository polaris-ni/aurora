#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "aurora/asset/manifest.h"
#include "aurora/core/file_watcher.h"
#include "aurora/core/result.h"

namespace aurora::asset {

/// @brief Size/hash/media metadata for one concrete asset variant.
struct AssetStat {
    std::uint64_t size = 0;  ///< payload size in bytes
    std::string hash;  ///< lowercase SHA-256 hex
    std::string media_type;  ///< MIME type, may be empty
};

/// @brief Source-facing entry description (same shape as a manifest entry).
using AssetEntryInfo = AssetEntry;

/// @brief One observed source change.
struct AssetChange {
    AssetPath path;  ///< logical path
    AssetKind kind = AssetKind::Binary;  ///< concrete kind
    std::string old_hash;  ///< previous content hash (empty if unknown)
    std::string new_hash;  ///< new content hash (empty if removed)
    std::string source;  ///< source name
};

/// @brief Streaming reader over one concrete asset variant.
///
/// `AssetReader` is move-only in practice (held through `unique_ptr`), is not
/// cached, and does not participate in the value cache budget.
class AssetReader {  // NOLINT(cppcoreguidelines-special-member-functions): interface type
  public:
    virtual ~AssetReader() = default;

    /// @brief Read up to `out.size()` bytes into `out`.
    /// @param out Destination span.
    /// @return Number of bytes read (0 at EOF) or a structured error.
    [[nodiscard]] virtual auto read(std::span<std::byte> out) -> Result<std::size_t> = 0;

    /// @brief Seek to an absolute byte offset.
    /// @param offset Offset from the start of the payload.
    /// @return Success or `asset-decode-failed` for an out-of-range offset.
    [[nodiscard]] virtual auto seek(std::uint64_t offset) -> Result<void> = 0;

    /// @brief Payload size in bytes.
    /// @return Total size.
    [[nodiscard]] virtual auto size() const -> std::uint64_t = 0;

    /// @brief Metadata for the opened variant.
    /// @return Metadata owned by the reader.
    [[nodiscard]] virtual auto meta() const -> const AssetMeta & = 0;
};

/// @brief Source abstraction: stat/list/read/open plus optional write/watch.
///
/// Implementations are responsible for their own thread safety. The manager
/// resolves a request against the merged manifest and then asks exactly one
/// source to read the selected variant.
class AssetSource {  // NOLINT(cppcoreguidelines-special-member-functions): interface type
  public:
    virtual ~AssetSource() = default;

    /// @brief Stable source name used in diagnostics and manifest ownership.
    /// @return Source identifier.
    [[nodiscard]] virtual auto name() const -> std::string_view = 0;

    /// @brief Metadata for one concrete variant.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @return Metadata or `asset-not-found` / `asset-variant-unresolved`.
    [[nodiscard]] virtual auto stat(const AssetPath &path, const AssetVariantSpec &variant) const
        -> Result<AssetStat> = 0;

    /// @brief List entries under a logical prefix (root lists everything).
    /// @param prefix Logical prefix.
    /// @return Entries or a source error.
    [[nodiscard]] virtual auto list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> = 0;

    /// @brief Read one concrete variant into memory.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected lowercase SHA-256; empty skips the check.
    /// @return Payload bytes or a structured error.
    [[nodiscard]] virtual auto read(const AssetPath &path, const AssetVariantSpec &variant,
                                    std::string_view expected_hash) const -> Result<std::vector<std::byte>> = 0;

    /// @brief Open one concrete variant as a streaming reader.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected lowercase SHA-256; empty skips the check.
    /// @return Reader or a structured error.
    [[nodiscard]] virtual auto open(const AssetPath &path, const AssetVariantSpec &variant,
                                    std::string_view expected_hash) const -> Result<std::unique_ptr<AssetReader>> = 0;

    /// @brief Write one concrete variant (default: unsupported).
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param bytes New payload.
    /// @return Success or a structured error.
    [[nodiscard]] virtual auto write(const AssetPath &path, const AssetVariantSpec &variant,
                                     std::span<const std::byte> bytes) -> Result<void> {
        (void)path;
        (void)variant;
        (void)bytes;
        return make_error_raw(ErrorCode::GeneralNotSupported, "this asset source is read-only");
    }

    /// @brief Begin watching one logical path (default: unsupported).
    /// @param path Logical path.
    /// @return Success or a structured error.
    [[nodiscard]] virtual auto watch(const AssetPath &path) -> Result<void> {
        (void)path;
        return make_error_raw(ErrorCode::GeneralNotSupported, "this asset source does not support watching");
    }

    /// @brief Poll pending changes (default: none).
    /// @return Changes observed since the previous poll.
    [[nodiscard]] virtual auto poll() -> std::vector<AssetChange> { return {}; }
};

/// @brief Programmatically registered in-memory source.
///
/// Used by tests, plugins and small generated asset sets. Entries are mutable
/// through `add` / `write`; reads are protected by an internal mutex.
class MemorySource final : public AssetSource {
  public:
    /// @brief Construct an empty memory source.
    /// @param name Stable source name.
    explicit MemorySource(std::string name = "memory");

    /// @brief Add or replace one concrete variant.
    /// @param path Logical path.
    /// @param kind Concrete kind.
    /// @param variant Variant axes.
    /// @param bytes Payload.
    /// @param media_type MIME type (optional).
    /// @return Success or a path/kind error.
    auto add(const AssetPath &path, AssetKind kind, const AssetVariantSpec &variant, std::vector<std::byte> bytes,
             std::string media_type = {}) -> Result<void>;

    /// @brief Source name.
    /// @return "memory".
    [[nodiscard]] auto name() const -> std::string_view override { return name_; }
    /// @brief Read variant metadata from the in-memory table.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @return Metadata or a not-found error.
    [[nodiscard]] auto stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> override;
    /// @brief List registered entries under a prefix.
    /// @param prefix Logical prefix.
    /// @return Entries in path order.
    [[nodiscard]] auto list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> override;
    /// @brief Read a registered variant.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty skips the check.
    /// @return Payload bytes.
    [[nodiscard]] auto read(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::vector<std::byte>> override;
    /// @brief Open a registered variant as a reader.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty skips the check.
    /// @return Reader over the payload.
    [[nodiscard]] auto open(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::unique_ptr<AssetReader>> override;
    /// @brief Replace a registered variant's payload.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param bytes New payload.
    /// @return Success or a not-found error.
    [[nodiscard]] auto write(const AssetPath &path, const AssetVariantSpec &variant, std::span<const std::byte> bytes)
        -> Result<void> override;

  private:
    struct Entry {  // NOLINT(bugprone-exception-escape): value type of move-only containers
        AssetEntry meta;  ///< entry metadata (variants carry hash/source)
        std::unordered_map<std::string, std::vector<std::byte>> payloads;  ///< variant key -> bytes
    };

    mutable std::mutex mutex_;
    std::string name_;
    std::unordered_map<std::string, std::optional<Entry>> entries_;
};

/// @brief Directory-backed source with a committed JSON manifest.
///
/// Reads files below `root`, resolving each variant's `source` relative to the
/// root. Optional `watch` uses `FileWatcher`; `poll` is driven by the manager.
class DirectorySource final : public AssetSource {
  public:
    /// @brief Open a directory source and load its manifest.
    /// @param root Asset root.
    /// @param manifest_path Manifest filename relative to `root`.
    /// @return Source or a structured error.
    [[nodiscard]] static auto create(const std::filesystem::path &root,
                                     const std::filesystem::path &manifest_path = "aurora.assets.json")
        -> Result<std::shared_ptr<DirectorySource>>;

    /// @brief Source name.
    /// @return "directory".
    [[nodiscard]] auto name() const -> std::string_view override { return "directory"; }
    /// @brief Stat the backing file for a variant.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @return File metadata or a not-found error.
    [[nodiscard]] auto stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> override;
    /// @brief List manifest entries under a prefix.
    /// @param prefix Logical prefix.
    /// @return Entries in path order.
    [[nodiscard]] auto list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> override;
    /// @brief Read and hash-check the backing file.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty still checks the manifest hash.
    /// @return Payload bytes.
    [[nodiscard]] auto read(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::vector<std::byte>> override;
    /// @brief Open the backing file as a reader.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty still checks the manifest hash.
    /// @return Reader over the payload.
    [[nodiscard]] auto open(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::unique_ptr<AssetReader>> override;
    /// @brief Write a variant; call `poll` to refresh the in-memory manifest hash.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param bytes New payload.
    /// @return Success or an I/O error.
    [[nodiscard]] auto write(const AssetPath &path, const AssetVariantSpec &variant, std::span<const std::byte> bytes)
        -> Result<void> override;
    /// @brief Watch all backing files of one logical path.
    /// @param path Logical path.
    /// @return Success or a not-found error.
    [[nodiscard]] auto watch(const AssetPath &path) -> Result<void> override;
    /// @brief Poll watched files and report hash changes.
    /// @return Changes since the previous poll.
    [[nodiscard]] auto poll() -> std::vector<AssetChange> override;

  private:
    DirectorySource(std::filesystem::path root, AssetManifest manifest);

    [[nodiscard]] auto resolve_file(const AssetPath &path, const AssetVariantSpec &variant) const
        -> Result<std::filesystem::path>;
    [[nodiscard]] auto read_file(const std::filesystem::path &file) const -> Result<std::vector<std::byte>>;

    mutable std::mutex mutex_;  ///< guards manifest_ and watch_map_
    std::filesystem::path root_;
    AssetManifest manifest_;
    FileWatcher watcher_;
    std::unordered_map<std::string, std::pair<std::string, std::string>> watch_map_;  ///< file -> (path, variant key)
};

/// @brief Read-only AUPK pack source.
class PackSource : public AssetSource {
  public:
    /// @brief Open a pack file.
    /// @param file Pack path.
    /// @return Source or a structured error.
    [[nodiscard]] static auto open(const std::filesystem::path &file) -> Result<std::shared_ptr<PackSource>>;

    /// @brief Parse a pack from memory (also used by EmbeddedSource).
    /// @param bytes Complete pack bytes.
    /// @return Source or a structured error.
    [[nodiscard]] static auto from_memory(std::vector<std::byte> bytes) -> Result<std::shared_ptr<PackSource>>;

    /// @brief Source name.
    /// @return "pack" or "embedded".
    [[nodiscard]] auto name() const -> std::string_view override { return name_; }
    /// @brief Stat the blob for a variant.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @return Blob metadata or a not-found error.
    [[nodiscard]] auto stat(const AssetPath &path, const AssetVariantSpec &variant) const -> Result<AssetStat> override;
    /// @brief List pack entries under a prefix.
    /// @param prefix Logical prefix.
    /// @return Entries in path order.
    [[nodiscard]] auto list(const AssetPath &prefix) const -> Result<std::vector<AssetEntry>> override;
    /// @brief Read a store-only blob and verify its hash.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty still checks the manifest hash.
    /// @return Payload bytes.
    [[nodiscard]] auto read(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::vector<std::byte>> override;
    /// @brief Open a blob as a reader.
    /// @param path Logical path.
    /// @param variant Variant axes.
    /// @param expected_hash Expected hash; empty still checks the manifest hash.
    /// @return Reader over the payload.
    [[nodiscard]] auto open(const AssetPath &path, const AssetVariantSpec &variant,
                            std::string_view expected_hash) const -> Result<std::unique_ptr<AssetReader>> override;

  protected:
    /// @brief Construct a parsed pack source.
    /// @param bytes Complete pack bytes.
    /// @param manifest Parsed manifest.
    /// @param blob_offset Absolute blob-area offset.
    /// @param blob_size Blob-area size.
    /// @param name Source name.
    PackSource(std::vector<std::byte> bytes, AssetManifest manifest, std::uint64_t blob_offset, std::uint64_t blob_size,
               std::string name);

  private:
    [[nodiscard]] auto find_blob(const AssetPath &path, const AssetVariantSpec &variant) const
        -> Result<std::pair<const AssetVariantEntry *, const AssetBlob *>>;

    std::vector<std::byte> bytes_;
    AssetManifest manifest_;
    std::uint64_t blob_offset_ = 0;
    std::uint64_t blob_size_ = 0;
    std::string name_;
};

/// @brief Pack source compiled into a generated byte array.
class EmbeddedSource final : public PackSource {
  public:
    /// @brief Build an embedded source from pack bytes.
    /// @param bytes Complete pack bytes.
    /// @return Source or a structured error.
    [[nodiscard]] static auto from_memory(std::vector<std::byte> bytes) -> Result<std::shared_ptr<EmbeddedSource>>;

  private:
    EmbeddedSource(std::vector<std::byte> bytes, AssetManifest manifest, std::uint64_t blob_offset,
                   std::uint64_t blob_size);
};

}  // namespace aurora::asset