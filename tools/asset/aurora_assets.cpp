// tools/asset/aurora_assets.cpp
//
// aurora_assets — asset pipeline CLI for Aurora.
//
// Subcommands:
//   scan    <root>             Build the manifest and blob table from a directory tree.
//   pack    <root>             Build a deterministic AUPK v1 pack from a directory source.
//   embed   <pack>             Emit the pack bytes as a generated C++ header.
//   verify  <pack-or-root>     Validate manifest, pack header, blob hashes and variant bytes.
//   list    <pack-or-root>     List logical entries and variants under a prefix.
//   extract <pack-or-root> <logical-path>  Resolve one variant and write its bytes.
//   watch   <root>             Poll a directory source and emit change notifications.
//
// All subcommands accept `--json` and emit structured errors on failure.
// Exit codes: 0 = success (or check matched), 1 = business failure, 2 = usage error.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/asset/asset.h"
#include "aurora/asset/loader.h"
#include "aurora/asset/manifest.h"
#include "aurora/asset/path.h"
#include "aurora/asset/sha256.h"
#include "aurora/asset/source.h"
#include "aurora/cli/args.h"
#include "aurora/cli/command.h"
#include "aurora/core/json.h"
#include "aurora/core/log.h"
#include "aurora/core/result.h"
#include "aurora/core/version.h"

namespace {

namespace asset = aurora::asset;
namespace cli = aurora::cli;
using aurora::Error;
using aurora::ErrorCode;
using aurora::ErrorParams;
using aurora::Result;

constexpr std::uint32_t AURORA_AUPK_MANIFEST_OFFSET = 64;

[[nodiscard]] auto json_dump(const aurora::json::Value &value, int indent = 2) -> std::string {
    auto rendered = aurora::json::dump(value, aurora::json::DumpOptions{.indent = indent});
    return rendered ? rendered.value() : std::string{"{}"};
}

auto emit_json(const aurora::json::Value &value) -> void { AURORA_LOG_RAW("asset", json_dump(value), "\n"); }

auto emit_error(const Error &error, bool as_json) -> int {
    if (as_json) {
        AURORA_LOG_RAW("asset", "{\"ok\":false,\"error\":", error.to_json(), "}\n");
    } else {
        AURORA_LOG_ERROR("asset", error.code(), ": ", error.message);
        if (!error.hint().empty()) {
            AURORA_LOG_ERROR("asset", "hint: ", error.hint());
        }
    }
    return 1;
}

auto emit_text_or_json(const aurora::json::Value &value, bool as_json) -> void {
    if (as_json) {
        emit_json(value);
    } else {
        const auto text = json_dump(value, -1);
        AURORA_LOG_RAW("asset", text, "\n");
    }
}

[[nodiscard]] auto invalid_argument(const std::string &message) -> Error {
    return aurora::make_error_raw(ErrorCode::GeneralInvalidArgument, message);
}

[[nodiscard]] auto is_ascii_alpha(char c) -> bool { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

[[nodiscard]] auto is_ascii_digit(char c) -> bool { return c >= '0' && c <= '9'; }

[[nodiscard]] auto is_ascii(std::string_view text) -> bool {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80U; });
}

[[nodiscard]] auto to_lower_ascii(std::string_view text) -> std::string {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        out.push_back(byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte - 'A' + 'a') : c);
    }
    return out;
}

[[nodiscard]] auto read_binary(const std::filesystem::path &file) -> Result<std::vector<std::byte>> {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return aurora::make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", file.string()}},
                                  "failed to open file");
    }
    in.seekg(0, std::ios::end);
    const auto size = in.tellg();
    if (size < 0) {
        return aurora::make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", file.string()}},
                                  "failed to determine file size");
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): iostream binary API takes char*
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!in) {
            return aurora::make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", file.string()}},
                                      "failed to read file");
        }
    }
    return bytes;
}

[[nodiscard]] auto read_text(const std::filesystem::path &file) -> Result<std::string> {
    auto bytes = read_binary(file);
    if (!bytes) {
        return bytes.error();
    }
    std::string text;
    text.reserve(bytes.value().size());
    for (const std::byte b : bytes.value()) {
        text.push_back(static_cast<char>(std::to_integer<unsigned char>(b)));
    }
    return text;
}

[[nodiscard]] auto write_span(const std::filesystem::path &file, std::span<const std::byte> bytes) -> Result<void> {
    std::error_code ec;
    if (const auto parent = file.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return aurora::make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}},
                                      "failed to create parent directory");
        }
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return aurora::make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}},
                                  "failed to open file for writing");
    }
    if (!bytes.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): iostream binary API takes const char*
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out) {
        return aurora::make_error(ErrorCode::AssetWriteFailed, ErrorParams{{"path", file.string()}},
                                  "failed to write file");
    }
    return {};
}

[[nodiscard]] auto write_text(const std::filesystem::path &file, std::string_view text) -> Result<void> {
    std::vector<std::byte> bytes;
    bytes.reserve(text.size());
    for (const char c : text) {
        bytes.push_back(std::byte{static_cast<unsigned char>(c)});
    }
    return write_span(file, bytes);
}

[[nodiscard]] auto appearance_name(asset::AssetAppearance appearance) -> std::string_view {
    switch (appearance) {
        case asset::AssetAppearance::Any:
            return "any";
        case asset::AssetAppearance::Light:
            return "light";
        case asset::AssetAppearance::Dark:
            return "dark";
    }
    return "any";
}

[[nodiscard]] auto platform_name(asset::AssetPlatform platform) -> std::string_view {
    switch (platform) {
        case asset::AssetPlatform::Any:
            return "any";
        case asset::AssetPlatform::Windows:
            return "windows";
        case asset::AssetPlatform::MacOs:
            return "macos";
        case asset::AssetPlatform::Linux:
            return "linux";
        case asset::AssetPlatform::Wasm:
            return "wasm";
    }
    return "any";
}

[[nodiscard]] auto variant_key(const asset::AssetVariant &variant) -> std::string {
    std::string key = std::to_string(variant.scale) + "|" + std::string(appearance_name(variant.appearance)) + "|" +
                      variant.locale + "|" + std::string(platform_name(variant.platform));
    for (const auto &tag : variant.tags) {
        key += "|" + tag.key + "=" + tag.value;
    }
    return key;
}

[[nodiscard]] auto kind_for_extension(std::string_view extension) -> asset::AssetKind {
    if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp" || extension == "bmp" ||
        extension == "gif") {
        return asset::AssetKind::Image;
    }
    if (extension == "svg") {
        return asset::AssetKind::Svg;
    }
    if (extension == "ttf" || extension == "otf" || extension == "ttc" || extension == "woff" || extension == "woff2") {
        return asset::AssetKind::Font;
    }
    if (extension == "aum" || extension == "aum1") {
        return asset::AssetKind::MessageCatalog;
    }
    return asset::AssetKind::Binary;
}

[[nodiscard]] auto media_type_for_extension(std::string_view extension) -> std::string {
    if (extension == "png") {
        return "image/png";
    }
    if (extension == "jpg" || extension == "jpeg") {
        return "image/jpeg";
    }
    if (extension == "webp") {
        return "image/webp";
    }
    if (extension == "gif") {
        return "image/gif";
    }
    if (extension == "bmp") {
        return "image/bmp";
    }
    if (extension == "svg") {
        return "image/svg+xml";
    }
    if (extension == "ttf") {
        return "font/ttf";
    }
    if (extension == "otf") {
        return "font/otf";
    }
    if (extension == "woff") {
        return "font/woff";
    }
    if (extension == "woff2") {
        return "font/woff2";
    }
    if (extension == "aum" || extension == "aum1") {
        return "application/x-aurora-aum1";
    }
    if (extension == "json") {
        return "application/json";
    }
    if (extension == "txt") {
        return "text/plain";
    }
    return "application/octet-stream";
}

[[nodiscard]] auto is_locale_token(std::string_view token) -> bool {
    if (token.empty()) {
        return false;
    }
    const auto dash = token.find('-');
    const auto first = token.substr(0, dash);
    if (first.size() < 2 || first.size() > 3) {
        return false;
    }
    for (const char c : first) {
        if (!is_ascii_alpha(c)) {
            return false;
        }
    }
    if (dash == std::string_view::npos) {
        return first.size() == 2;
    }
    std::size_t start = dash + 1;
    while (start < token.size()) {
        const auto next = token.find('-', start);
        const auto part = token.substr(start, next == std::string_view::npos ? std::string_view::npos : next - start);
        if (part.size() < 2 || part.size() > 8) {
            return false;
        }
        for (const char c : part) {
            if (!is_ascii_alpha(c) && !is_ascii_digit(c)) {
                return false;
            }
        }
        if (next == std::string_view::npos) {
            break;
        }
        start = next + 1;
    }
    return true;
}

[[nodiscard]] auto parse_scale_token(std::string_view token, float &out_scale) -> bool {
    if (token.size() < 3 || token.front() != '@' || token.back() != 'x') {
        return false;
    }
    const std::string number(token.substr(1, token.size() - 2));
    char *end = nullptr;
    const float value = std::strtof(number.c_str(), &end);
    if (end == number.c_str() || *end != '\0' || !std::isfinite(value) || !(value > 0.0F)) {
        return false;
    }
    out_scale = value;
    return true;
}

struct ScannedFile {
    std::filesystem::path relative;
    std::string logical_path;
    asset::AssetKind kind = asset::AssetKind::Binary;
    std::string media_type;
    asset::AssetVariant variant;
    std::string hash;
    std::uint64_t size = 0;
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC unordered_map move constructor is not noexcept
struct ScanResult {
    std::vector<ScannedFile> files;
    std::vector<asset::AssetEntry> entries;
    asset::AssetManifest manifest;
    std::unordered_map<std::string, std::uint64_t> blob_sizes;
};

[[nodiscard]] auto parse_relative_path(const std::filesystem::path &relative, std::string &logical,
                                       asset::AssetKind &kind, std::string &media_type, asset::AssetVariant &variant)
    -> Result<void> {
    const auto original = relative.generic_string();
    if (!is_ascii(original)) {
        return aurora::make_error(ErrorCode::AssetPathInvalid, ErrorParams{{"path", original}},
                                  "only ASCII file names can be scanned into logical paths");
    }
    const auto slash = original.rfind('/');
    const std::string directory = slash == std::string::npos ? std::string{} : original.substr(0, slash);
    const std::string filename = slash == std::string::npos ? original : original.substr(slash + 1);
    const auto dot = filename.rfind('.');
    const std::string stem = dot == std::string::npos ? filename : filename.substr(0, dot);
    const std::string extension = dot == std::string::npos ? std::string{} : to_lower_ascii(filename.substr(dot + 1));

    std::vector<std::string> tokens;
    std::size_t start = 0;
    while (start <= stem.size()) {
        const auto next = stem.find('.', start);
        tokens.push_back(stem.substr(start, next == std::string::npos ? std::string::npos : next - start));
        if (next == std::string::npos) {
            break;
        }
        start = next + 1;
    }
    if (tokens.empty()) {
        return aurora::make_error(ErrorCode::AssetPathInvalid, ErrorParams{{"path", original}});
    }

    bool has_scale = false;
    bool has_appearance = false;
    bool has_platform = false;
    bool has_locale = false;
    while (!tokens.empty()) {
        const std::string token = tokens.back();
        float scale = 1.0F;
        const auto at = token.rfind('@');
        if (at != std::string::npos && (at > 0 || tokens.size() > 1) &&
            parse_scale_token(std::string_view(token).substr(at), scale)) {
            if (has_scale) {
                return invalid_argument("duplicate scale token in file name: " + original);
            }
            variant.scale = scale;
            has_scale = true;
            if (at == 0) {
                tokens.pop_back();
            } else {
                tokens.back() = token.substr(0, at);
            }
            continue;
        }
        if (tokens.size() <= 1) {
            break;
        }
        if (token == "dark" || token == "light") {
            if (has_appearance) {
                return invalid_argument("duplicate appearance token in file name: " + original);
            }
            variant.appearance = token == "dark" ? asset::AssetAppearance::Dark : asset::AssetAppearance::Light;
            has_appearance = true;
            tokens.pop_back();
            continue;
        }
        if (token == "windows" || token == "macos" || token == "linux" || token == "wasm") {
            if (has_platform) {
                return invalid_argument("duplicate platform token in file name: " + original);
            }
            variant.platform = token == "windows" ? asset::AssetPlatform::Windows
                               : token == "macos" ? asset::AssetPlatform::MacOs
                               : token == "linux" ? asset::AssetPlatform::Linux
                                                  : asset::AssetPlatform::Wasm;
            has_platform = true;
            tokens.pop_back();
            continue;
        }
        if (is_locale_token(token)) {
            if (has_locale) {
                return invalid_argument("duplicate locale token in file name: " + original);
            }
            variant.locale = token;
            has_locale = true;
            tokens.pop_back();
            continue;
        }
        break;
    }

    std::string base;
    for (const auto &token : tokens) {
        if (!base.empty()) {
            base.push_back('.');
        }
        base += to_lower_ascii(token);
    }
    if (!extension.empty()) {
        base += "." + extension;
    }
    std::string composed = directory.empty() ? base : to_lower_ascii(directory) + "/" + base;
    auto parsed = asset::AssetPath::parse(composed);
    if (!parsed) {
        return parsed.error();
    }
    logical = std::move(composed);
    kind = kind_for_extension(extension);
    media_type = media_type_for_extension(extension);
    return {};
}

[[nodiscard]] auto scan_directory(const std::filesystem::path &root, const std::filesystem::path &manifest_name,
                                  const std::filesystem::path &skip_target) -> Result<ScanResult> {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec) || ec) {
        return aurora::make_error(ErrorCode::AssetSourceUnavailable, ErrorParams{{"source", root.string()}},
                                  "asset root is not a directory");
    }
    auto canonical_skip = std::filesystem::weakly_canonical(skip_target, ec);
    if (ec) {
        canonical_skip.clear();
    }
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    for (std::filesystem::recursive_directory_iterator
             it(root, std::filesystem::directory_options::skip_permission_denied),
         end;
         it != end; ++it) {
        const auto &entry = *it;
        std::error_code entry_ec;
        if (entry.is_directory(entry_ec)) {
            const auto name = entry.path().filename().string();
            if (!name.empty() && name.front() == '.') {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!entry.is_regular_file(entry_ec)) {
            continue;
        }
        const auto name = entry.path().filename().string();
        if (!name.empty() && name.front() == '.') {
            continue;
        }
        const auto relative = std::filesystem::relative(entry.path(), root, entry_ec);
        if (entry_ec) {
            continue;
        }
        const auto relative_text = relative.generic_string();
        if (relative_text == manifest_name.generic_string()) {
            continue;
        }
        if (!canonical_skip.empty()) {
            const auto candidate = std::filesystem::weakly_canonical(entry.path(), entry_ec);
            if (!entry_ec && candidate == canonical_skip) {
                continue;
            }
        }
        files.emplace_back(relative_text, entry.path());
    }
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) { return a.first < b.first; });

    ScanResult result;
    struct EntryBuilder {
        asset::AssetPath path;
        asset::AssetKind kind = asset::AssetKind::Binary;
        std::string media_type;
        std::vector<asset::AssetVariantEntry> variants;
        std::vector<std::string> variant_keys;
    };
    std::unordered_map<std::string, std::size_t> entry_index;
    std::vector<EntryBuilder> builders;

    for (const auto &[relative_text, absolute] : files) {
        asset::AssetVariant variant;
        asset::AssetKind kind = asset::AssetKind::Binary;
        std::string media_type;
        std::string logical_text;
        auto parsed =
            parse_relative_path(std::filesystem::path(relative_text), logical_text, kind, media_type, variant);
        if (!parsed) {
            return parsed.error();
        }
        auto path = asset::AssetPath::parse(logical_text);
        if (!path) {
            return path.error();
        }
        auto bytes = read_binary(absolute);
        if (!bytes) {
            return bytes.error();
        }
        ScannedFile file{.relative = std::filesystem::path(relative_text),
                         .logical_path = logical_text,
                         .kind = kind,
                         .media_type = media_type,
                         .variant = variant,
                         .hash = asset::detail::sha256_hex(bytes.value()),
                         .size = static_cast<std::uint64_t>(bytes.value().size())};
        result.blob_sizes.try_emplace(file.hash, file.size);

        auto found = entry_index.find(logical_text);
        if (found == entry_index.end()) {
            const std::size_t index = builders.size();
            entry_index.emplace(logical_text, index);
            EntryBuilder builder{.path = std::move(path.value()),
                                 .kind = kind,
                                 .media_type = media_type,
                                 .variants = {},
                                 .variant_keys = {}};
            builder.variants.push_back(
                asset::AssetVariantEntry{.variant = variant, .hash = file.hash, .source = relative_text});
            builder.variant_keys.push_back(variant_key(variant));
            builders.push_back(std::move(builder));
        } else {
            auto &builder = builders[found->second];
            if (builder.kind != kind) {
                return aurora::make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", logical_text}},
                                          "the same logical path has conflicting kinds");
            }
            const auto key = variant_key(variant);
            if (std::find(builder.variant_keys.begin(), builder.variant_keys.end(), key) !=
                builder.variant_keys.end()) {
                return aurora::make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", logical_text}});
            }
            builder.variants.push_back(
                asset::AssetVariantEntry{.variant = variant, .hash = file.hash, .source = relative_text});
            builder.variant_keys.push_back(key);
        }
        result.files.push_back(std::move(file));
    }

    std::vector<asset::AssetEntry> entries;
    entries.reserve(builders.size());
    for (auto &builder : builders) {
        entries.push_back(asset::AssetEntry{.path = std::move(builder.path),
                                            .kind = builder.kind,
                                            .media_type = std::move(builder.media_type),
                                            .variants = std::move(builder.variants),
                                            .depends_on = {},
                                            .tags = {}});
    }
    auto manifest = asset::AssetManifest::from_entries(std::move(entries));
    if (!manifest) {
        return manifest.error();
    }
    result.entries = manifest.value().entries();
    result.manifest = std::move(manifest.value());
    return result;
}

struct BlobRecord {
    std::uint64_t size = 0;
    std::uint64_t offset = 0;
    std::string codec = "store";
};

[[nodiscard]] auto manifest_with_blobs(const asset::AssetManifest &manifest,
                                       const std::unordered_map<std::string, BlobRecord> &blobs, bool pretty)
    -> Result<std::string> {
    auto base = manifest.to_json(false);
    if (!base) {
        return base.error();
    }
    auto parsed = aurora::json::parse(base.value());
    if (!parsed) {
        return parsed.error();
    }
    aurora::json::Value root = parsed.value();
    aurora::json::Value blob_object = aurora::json::Value::object();
    std::vector<std::string> hashes;
    hashes.reserve(blobs.size());
    for (const auto &[hash, record] : blobs) {
        (void)record;
        hashes.push_back(hash);
    }
    std::sort(hashes.begin(), hashes.end());
    for (const auto &hash : hashes) {
        const auto &record = blobs.at(hash);
        aurora::json::Value item = aurora::json::Value::object();
        item.set("size", record.size);
        item.set("offset", record.offset);
        item.set("codec", record.codec);
        blob_object.set(hash, std::move(item));
    }
    root.set("blobs", std::move(blob_object));
    auto rendered = aurora::json::dump(root, aurora::json::DumpOptions{.indent = pretty ? 2 : -1});
    if (!rendered) {
        return rendered.error();
    }
    std::string text = rendered.value();
    if (pretty) {
        text.push_back('\n');
    }
    return text;
}

[[nodiscard]] auto path_from_arg(std::string_view text) -> Result<asset::AssetPath> {
    return asset::AssetPath::parse(text);
}

[[nodiscard]] auto arg_string(const cli::Arguments &args, std::string_view name) -> Result<std::string> {
    return args.get<std::string>(name);
}

[[nodiscard]] auto optional_arg_string(const cli::Arguments &args, std::string_view name) -> Result<std::string> {
    const auto values = args.values(name);
    if (values.empty()) {
        return std::string{};
    }
    if (values.size() > 1) {
        return invalid_argument("option expects at most one value: " + std::string(name));
    }
    return values.front().as<std::string>();
}

// ---------------------------------------------------------------------------
// scan
// ---------------------------------------------------------------------------

auto cmd_scan(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    const bool check = args.flag("check");
    auto root_arg = args.positional(0);
    if (!root_arg) {
        return emit_error(root_arg.error(), as_json);
    }
    auto root_text = root_arg.value().as<std::string>();
    if (!root_text) {
        return emit_error(root_text.error(), as_json);
    }
    const std::filesystem::path root(root_text.value());
    auto manifest_name = arg_string(args, "manifest");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    auto output_arg = optional_arg_string(args, "output");
    if (!output_arg) {
        return emit_error(output_arg.error(), as_json);
    }
    const std::filesystem::path target =
        output_arg.value().empty() ? (root / manifest_name.value()) : std::filesystem::path(output_arg.value());
    auto scanned = scan_directory(root, std::filesystem::path(manifest_name.value()), target);
    if (!scanned) {
        return emit_error(scanned.error(), as_json);
    }
    auto &data = scanned.value();
    std::unordered_map<std::string, BlobRecord> blobs;
    for (const auto &[hash, size] : data.blob_sizes) {
        blobs.emplace(hash, BlobRecord{.size = size, .offset = 0, .codec = "store"});
    }
    auto text = manifest_with_blobs(data.manifest, blobs, true);
    if (!text) {
        return emit_error(text.error(), as_json);
    }

    bool changed = false;
    bool matches = true;
    if (check) {
        std::error_code ec;
        const bool exists = std::filesystem::is_regular_file(target, ec) && !ec;
        matches = exists;
        if (exists) {
            auto existing = read_text(target);
            if (!existing) {
                return emit_error(existing.error(), as_json);
            }
            matches = existing.value() == text.value();
        }
        changed = !matches;
    } else {
        auto written = write_text(target, text.value());
        if (!written) {
            return emit_error(written.error(), as_json);
        }
    }

    aurora::json::Value report = aurora::json::Value::object();
    report.set("ok", aurora::json::Value{!check || matches});
    report.set("root", root_text.value());
    report.set("manifest", target.string());
    report.set("entries", static_cast<std::uint64_t>(data.entries.size()));
    report.set("files", static_cast<std::uint64_t>(data.files.size()));
    report.set("changed", aurora::json::Value{changed});
    if (!check || matches) {
        emit_text_or_json(report, as_json);
        return 0;
    }
    auto error = aurora::make_error(ErrorCode::AssetManifestCorrupt,
                                    ErrorParams{{"detail", "manifest is out of date: " + target.string()}},
                                    "Run aurora_assets scan to regenerate the manifest");
    if (as_json) {
        report.set("error", aurora::json::Value{error.code()});
        emit_json(report);
    } else {
        AURORA_LOG_ERROR("asset", error.code(), ": ", error.message);
    }
    return 1;
}

// ---------------------------------------------------------------------------
// pack
// ---------------------------------------------------------------------------

auto append_u16(std::vector<std::byte> &out, std::uint16_t value) -> void {
    for (int i = 0; i < 2; ++i) {
        out.push_back(std::byte{static_cast<unsigned char>((value >> (i * 8)) & 0xFFU)});
    }
}

auto append_u32(std::vector<std::byte> &out, std::uint32_t value) -> void {
    for (int i = 0; i < 4; ++i) {
        out.push_back(std::byte{static_cast<unsigned char>((value >> (i * 8)) & 0xFFU)});
    }
}

auto append_u64(std::vector<std::byte> &out, std::uint64_t value) -> void {
    for (int i = 0; i < 8; ++i) {
        out.push_back(std::byte{static_cast<unsigned char>((value >> (i * 8)) & 0xFFU)});
    }
}

struct PackBuildResult {
    std::vector<std::byte> bytes;
    std::size_t entries = 0;
    std::size_t blobs = 0;
};

[[nodiscard]] auto build_pack(const std::filesystem::path &root, const std::filesystem::path &manifest_name)
    -> Result<PackBuildResult> {
    auto source = asset::DirectorySource::create(root, manifest_name);
    if (!source) {
        return source.error();
    }
    auto listed = source.value()->list(asset::AssetPath::root());
    if (!listed) {
        return listed.error();
    }
    const auto manifest_text = read_text(root / manifest_name);
    if (!manifest_text) {
        return manifest_text.error();
    }
    auto manifest = asset::AssetManifest::from_json(manifest_text.value());
    if (!manifest) {
        return manifest.error();
    }

    std::unordered_map<std::string, std::vector<std::byte>> payloads;
    for (const auto &entry : listed.value()) {
        for (const auto &variant : entry.variants) {
            auto bytes = source.value()->read(entry.path, variant.variant, variant.hash);
            if (!bytes) {
                return bytes.error();
            }
            auto [it, inserted] = payloads.try_emplace(variant.hash, bytes.value());
            if (!inserted && it->second.size() != bytes.value().size()) {
                return aurora::make_error(ErrorCode::AssetPackCorrupt,
                                          ErrorParams{{"detail", "hash collision between different blob sizes"}});
            }
        }
    }

    std::vector<std::string> hashes;
    hashes.reserve(payloads.size());
    for (const auto &[hash, bytes] : payloads) {
        (void)bytes;
        hashes.push_back(hash);
    }
    std::sort(hashes.begin(), hashes.end());

    std::unordered_map<std::string, BlobRecord> blob_table;
    std::uint64_t offset = 0;
    for (const auto &hash : hashes) {
        const auto &bytes = payloads.at(hash);
        blob_table.emplace(
            hash, BlobRecord{.size = static_cast<std::uint64_t>(bytes.size()), .offset = offset, .codec = "store"});
        offset += static_cast<std::uint64_t>(bytes.size());
    }
    auto manifest_json = manifest_with_blobs(manifest.value(), blob_table, false);
    if (!manifest_json) {
        return manifest_json.error();
    }
    const auto &manifest_bytes_text = manifest_json.value();
    const auto manifest_size = static_cast<std::uint64_t>(manifest_bytes_text.size());
    const std::uint64_t aligned_offset = (AURORA_AUPK_MANIFEST_OFFSET + manifest_size + 15U) / 16U * 16U;
    const std::uint64_t blob_size = offset;

    std::vector<std::byte> manifest_bytes;
    manifest_bytes.reserve(manifest_bytes_text.size());
    for (const char c : manifest_bytes_text) {
        manifest_bytes.push_back(std::byte{static_cast<unsigned char>(c)});
    }
    const auto manifest_hash = asset::detail::sha256(manifest_bytes);

    std::vector<std::byte> out;
    out.reserve(static_cast<std::size_t>(aligned_offset + blob_size));
    out.push_back(std::byte{0x41U});
    out.push_back(std::byte{0x55U});
    out.push_back(std::byte{0x50U});
    out.push_back(std::byte{0x4BU});
    append_u16(out, 1U);
    append_u16(out, 0U);
    append_u32(out, static_cast<std::uint32_t>(manifest_size));
    append_u64(out, aligned_offset);
    append_u64(out, blob_size);
    for (const auto byte : manifest_hash) {
        out.push_back(std::byte{byte});
    }
    while (out.size() < AURORA_AUPK_MANIFEST_OFFSET) {
        out.push_back(std::byte{0});
    }
    out.insert(out.end(), manifest_bytes.begin(), manifest_bytes.end());
    while (out.size() < aligned_offset) {
        out.push_back(std::byte{0});
    }
    for (const auto &hash : hashes) {
        const auto &bytes = payloads.at(hash);
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    return PackBuildResult{.bytes = std::move(out), .entries = listed.value().size(), .blobs = hashes.size()};
}

auto cmd_pack(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    const bool check = args.flag("check");
    auto root_arg = args.positional(0);
    if (!root_arg) {
        return emit_error(root_arg.error(), as_json);
    }
    auto root_text = root_arg.value().as<std::string>();
    if (!root_text) {
        return emit_error(root_text.error(), as_json);
    }
    auto manifest_name = arg_string(args, "manifest");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    auto output_arg = arg_string(args, "output");
    if (!output_arg) {
        return emit_error(output_arg.error(), as_json);
    }
    const std::filesystem::path root(root_text.value());
    const std::filesystem::path output(output_arg.value());
    auto built = build_pack(root, std::filesystem::path(manifest_name.value()));
    if (!built) {
        return emit_error(built.error(), as_json);
    }
    auto &pack = built.value();
    bool match = true;
    if (check) {
        auto existing = read_binary(output);
        match = existing.ok() && existing.value().size() == pack.bytes.size() &&
                std::equal(existing.value().begin(), existing.value().end(), pack.bytes.begin());
        if (!match) {
            auto error = aurora::make_error(ErrorCode::AssetPackCorrupt,
                                            ErrorParams{{"detail", "pack is out of date: " + output.string()}},
                                            "Run aurora_assets pack to rebuild the pack");
            if (as_json) {
                aurora::json::Value report = aurora::json::Value::object();
                report.set("ok", aurora::json::Value{false});
                report.set("changed", aurora::json::Value{true});
                report.set("output", output.string());
                report.set("error", aurora::json::Value{error.code()});
                emit_json(report);
            } else {
                AURORA_LOG_ERROR("asset", error.code(), ": ", error.message);
            }
            return 1;
        }
    } else {
        auto written = write_span(output, pack.bytes);
        if (!written) {
            return emit_error(written.error(), as_json);
        }
    }
    aurora::json::Value report = aurora::json::Value::object();
    report.set("ok", aurora::json::Value{true});
    report.set("output", output.string());
    report.set("entries", static_cast<std::uint64_t>(pack.entries));
    report.set("blobs", static_cast<std::uint64_t>(pack.blobs));
    report.set("bytes", static_cast<std::uint64_t>(pack.bytes.size()));
    report.set("sha256", asset::detail::sha256_hex(pack.bytes));
    report.set("changed", aurora::json::Value{false});
    emit_text_or_json(report, as_json);
    return 0;
}

// ---------------------------------------------------------------------------
// embed
// ---------------------------------------------------------------------------

[[nodiscard]] auto valid_symbol(std::string_view symbol) -> bool {
    if (symbol.empty()) {
        return false;
    }
    const auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    if (!is_alpha(symbol.front())) {
        return false;
    }
    return std::all_of(symbol.begin(), symbol.end(), [&](char c) { return is_alpha(c) || (c >= '0' && c <= '9'); });
}

auto cmd_embed(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    auto pack_arg = args.positional(0);
    if (!pack_arg) {
        return emit_error(pack_arg.error(), as_json);
    }
    auto pack_text = pack_arg.value().as<std::string>();
    if (!pack_text) {
        return emit_error(pack_text.error(), as_json);
    }
    auto output_arg = arg_string(args, "output");
    auto symbol_arg = arg_string(args, "symbol");
    if (!output_arg) {
        return emit_error(output_arg.error(), as_json);
    }
    if (!symbol_arg) {
        return emit_error(symbol_arg.error(), as_json);
    }
    if (!valid_symbol(symbol_arg.value())) {
        return emit_error(invalid_argument("symbol must be an identifier: " + symbol_arg.value()), as_json);
    }
    auto bytes = read_binary(std::filesystem::path(pack_text.value()));
    if (!bytes) {
        return emit_error(bytes.error(), as_json);
    }
    auto pack = asset::PackSource::from_memory(bytes.value());
    if (!pack) {
        return emit_error(pack.error(), as_json);
    }
    std::string text;
    text += "// Generated by aurora_assets embed. Do not edit.\n";
    text += "#pragma once\n\n";
    text += "#include <cstddef>\n";
    text += "#include <cstdint>\n\n";
    text += "namespace aurora::asset::generated {\n\n";
    text += "inline constexpr std::uint8_t " + symbol_arg.value() + "[] = {\n";
    constexpr std::size_t embed_columns = 12;
    for (std::size_t i = 0; i < bytes.value().size(); ++i) {
        if (i % embed_columns == 0) {
            text += "    ";
        }
        text += std::to_string(std::to_integer<unsigned int>(bytes.value()[i]));
        if (i + 1 < bytes.value().size()) {
            text += ",";
        }
        text += (i % embed_columns) + 1 == embed_columns || i + 1 == bytes.value().size() ? "\n" : " ";
    }
    if (bytes.value().empty()) {
        text += "    0\n";
    }
    text += "};\n\n";
    text += "inline constexpr std::size_t " + symbol_arg.value() + "_size = sizeof(" + symbol_arg.value() + ");\n\n";
    text += "}  // namespace aurora::asset::generated\n";
    auto written = write_text(std::filesystem::path(output_arg.value()), text);
    if (!written) {
        return emit_error(written.error(), as_json);
    }
    aurora::json::Value report = aurora::json::Value::object();
    report.set("ok", aurora::json::Value{true});
    report.set("output", output_arg.value());
    report.set("symbol", symbol_arg.value());
    report.set("bytes", static_cast<std::uint64_t>(bytes.value().size()));
    emit_text_or_json(report, as_json);
    return 0;
}

// ---------------------------------------------------------------------------
// shared source helpers (verify / list / extract)
// ---------------------------------------------------------------------------

[[nodiscard]] auto is_directory_target(const std::filesystem::path &target) -> bool {
    std::error_code ec;
    return std::filesystem::is_directory(target, ec) && !ec;
}

[[nodiscard]] auto open_source(const std::filesystem::path &target, const std::string &manifest_name)
    -> Result<std::shared_ptr<asset::AssetSource>> {
    if (is_directory_target(target)) {
        auto source = asset::DirectorySource::create(target, std::filesystem::path(manifest_name));
        if (!source) {
            return source.error();
        }
        return std::static_pointer_cast<asset::AssetSource>(source.value());
    }
    auto source = asset::PackSource::open(target);
    if (!source) {
        return source.error();
    }
    return std::static_pointer_cast<asset::AssetSource>(source.value());
}

[[nodiscard]] auto variant_json(const asset::AssetVariantEntry &variant) -> aurora::json::Value {
    aurora::json::Value item = aurora::json::Value::object();
    item.set("scale", static_cast<double>(variant.variant.scale));
    item.set("appearance", std::string(appearance_name(variant.variant.appearance)));
    item.set("locale", variant.variant.locale);
    item.set("platform", std::string(platform_name(variant.variant.platform)));
    item.set("hash", variant.hash);
    item.set("source", variant.source);
    if (!variant.variant.tags.empty()) {
        aurora::json::Value tags = aurora::json::Value::array();
        for (const auto &tag : variant.variant.tags) {
            aurora::json::Value tag_value = aurora::json::Value::object();
            tag_value.set("key", tag.key);
            tag_value.set("value", tag.value);
            tags.push_back(std::move(tag_value));
        }
        item.set("tags", std::move(tags));
    }
    return item;
}

[[nodiscard]] auto entry_json(const asset::AssetEntry &entry) -> aurora::json::Value {
    aurora::json::Value item = aurora::json::Value::object();
    item.set("path", std::string(entry.path.str()));
    item.set("kind", std::string(asset::asset_kind_text(entry.kind)));
    item.set("media_type", entry.media_type);
    aurora::json::Value variants = aurora::json::Value::array();
    for (const auto &variant : entry.variants) {
        variants.push_back(variant_json(variant));
    }
    item.set("variants", std::move(variants));
    return item;
}

// ---------------------------------------------------------------------------
// verify
// ---------------------------------------------------------------------------

auto cmd_verify(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    auto target_arg = args.positional(0);
    if (!target_arg) {
        return emit_error(target_arg.error(), as_json);
    }
    auto target_text = target_arg.value().as<std::string>();
    if (!target_text) {
        return emit_error(target_text.error(), as_json);
    }
    auto manifest_name = arg_string(args, "manifest");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    const std::filesystem::path target(target_text.value());
    auto source = open_source(target, manifest_name.value());
    if (!source) {
        return emit_error(source.error(), as_json);
    }
    auto listed = source.value()->list(asset::AssetPath::root());
    if (!listed) {
        return emit_error(listed.error(), as_json);
    }
    aurora::json::Value errors = aurora::json::Value::array();
    std::uint64_t variant_count = 0;
    std::uint64_t blob_count = 0;
    for (const auto &entry : listed.value()) {
        for (const auto &variant : entry.variants) {
            variant_count += 1;
            auto bytes = source.value()->read(entry.path, variant.variant, variant.hash);
            if (bytes) {
                blob_count += 1;
                continue;
            }
            aurora::json::Value item = aurora::json::Value::object();
            item.set("path", std::string(entry.path.str()));
            item.set("code", bytes.error().code());
            item.set("message", bytes.error().message);
            errors.push_back(std::move(item));
        }
    }
    const bool ok = errors.empty();
    aurora::json::Value report = aurora::json::Value::object();
    report.set("ok", aurora::json::Value{ok});
    report.set("target", target_text.value());
    report.set("entries", static_cast<std::uint64_t>(listed.value().size()));
    report.set("variants", variant_count);
    report.set("verified", blob_count);
    report.set("errors", std::move(errors));
    emit_text_or_json(report, as_json);
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// list
// ---------------------------------------------------------------------------

auto cmd_list(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    auto target_arg = args.positional(0);
    if (!target_arg) {
        return emit_error(target_arg.error(), as_json);
    }
    auto target_text = target_arg.value().as<std::string>();
    if (!target_text) {
        return emit_error(target_text.error(), as_json);
    }
    auto manifest_name = arg_string(args, "manifest");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    auto prefix_text = optional_arg_string(args, "prefix");
    if (!prefix_text) {
        return emit_error(prefix_text.error(), as_json);
    }
    asset::AssetPath prefix = asset::AssetPath::root();
    if (!prefix_text.value().empty()) {
        auto parsed = path_from_arg(prefix_text.value());
        if (!parsed) {
            return emit_error(parsed.error(), as_json);
        }
        prefix = std::move(parsed.value());
    }
    auto source = open_source(std::filesystem::path(target_text.value()), manifest_name.value());
    if (!source) {
        return emit_error(source.error(), as_json);
    }
    auto listed = source.value()->list(prefix);
    if (!listed) {
        return emit_error(listed.error(), as_json);
    }
    aurora::json::Value entries = aurora::json::Value::array();
    for (const auto &entry : listed.value()) {
        if (as_json) {
            entries.push_back(entry_json(entry));
        } else {
            for (const auto &variant : entry.variants) {
                AURORA_LOG_RAW("asset", entry.path.str(), "\t", asset::asset_kind_text(entry.kind), "\t",
                               appearance_name(variant.variant.appearance), "\t", variant.variant.locale, "\t",
                               variant.hash, "\t", variant.source, "\n");
            }
        }
    }
    if (as_json) {
        aurora::json::Value report = aurora::json::Value::object();
        report.set("ok", aurora::json::Value{true});
        report.set("prefix", std::string(prefix.str()));
        report.set("entries", std::move(entries));
        emit_json(report);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// extract
// ---------------------------------------------------------------------------

[[nodiscard]] auto parse_appearance_arg(std::string_view text) -> Result<asset::AssetAppearance> {
    if (text == "any") {
        return asset::AssetAppearance::Any;
    }
    if (text == "light") {
        return asset::AssetAppearance::Light;
    }
    if (text == "dark") {
        return asset::AssetAppearance::Dark;
    }
    return invalid_argument("unknown appearance: " + std::string(text));
}

[[nodiscard]] auto parse_platform_arg(std::string_view text) -> Result<asset::AssetPlatform> {
    if (text == "any") {
        return asset::AssetPlatform::Any;
    }
    if (text == "windows") {
        return asset::AssetPlatform::Windows;
    }
    if (text == "macos") {
        return asset::AssetPlatform::MacOs;
    }
    if (text == "linux") {
        return asset::AssetPlatform::Linux;
    }
    if (text == "wasm") {
        return asset::AssetPlatform::Wasm;
    }
    return invalid_argument("unknown platform: " + std::string(text));
}

auto cmd_extract(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    auto target_arg = args.positional(0);
    auto path_arg = args.positional(1);
    if (!target_arg) {
        return emit_error(target_arg.error(), as_json);
    }
    if (!path_arg) {
        return emit_error(path_arg.error(), as_json);
    }
    auto target_text = target_arg.value().as<std::string>();
    auto path_text = path_arg.value().as<std::string>();
    if (!target_text) {
        return emit_error(target_text.error(), as_json);
    }
    if (!path_text) {
        return emit_error(path_text.error(), as_json);
    }
    auto manifest_name = arg_string(args, "manifest");
    auto output_arg = arg_string(args, "output");
    auto scale_arg = args.get<double>("scale");
    auto appearance_arg = arg_string(args, "appearance");
    auto locale_arg = optional_arg_string(args, "locale");
    auto platform_arg = arg_string(args, "platform");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    if (!output_arg) {
        return emit_error(output_arg.error(), as_json);
    }
    if (!scale_arg) {
        return emit_error(scale_arg.error(), as_json);
    }
    if (!appearance_arg) {
        return emit_error(appearance_arg.error(), as_json);
    }
    if (!locale_arg) {
        return emit_error(locale_arg.error(), as_json);
    }
    if (!platform_arg) {
        return emit_error(platform_arg.error(), as_json);
    }
    auto path = path_from_arg(path_text.value());
    if (!path) {
        return emit_error(path.error(), as_json);
    }
    auto appearance = parse_appearance_arg(appearance_arg.value());
    auto platform = parse_platform_arg(platform_arg.value());
    if (!appearance) {
        return emit_error(appearance.error(), as_json);
    }
    if (!platform) {
        return emit_error(platform.error(), as_json);
    }
    asset::AssetVariant variant;
    variant.scale = static_cast<float>(scale_arg.value());
    variant.appearance = appearance.value();
    variant.locale = locale_arg.value();
    variant.platform = platform.value();
    for (const auto &raw : args.values("tag")) {
        auto text = raw.as<std::string>();
        if (!text) {
            return emit_error(text.error(), as_json);
        }
        const auto equals = text.value().find('=');
        if (equals == std::string::npos || equals == 0) {
            return emit_error(invalid_argument("--tag expects key=value: " + text.value()), as_json);
        }
        variant.tags.push_back(
            asset::AssetTag{.key = text.value().substr(0, equals), .value = text.value().substr(equals + 1)});
    }

    const std::filesystem::path target(target_text.value());
    auto source = open_source(target, manifest_name.value());
    if (!source) {
        return emit_error(source.error(), as_json);
    }
    auto manager = asset::AssetManager::create();
    auto mounted = manager->mount(asset::AssetPath::root(), source.value());
    if (!mounted) {
        return emit_error(mounted.error(), as_json);
    }
    const asset::AssetRequest request{path.value(), asset::AssetKind::Auto, variant};
    auto reader = manager->open(request);
    if (!reader) {
        return emit_error(reader.error(), as_json);
    }
    std::vector<std::byte> bytes;
    const auto total = reader.value()->size();
    bytes.reserve(static_cast<std::size_t>(total));
    std::vector<std::byte> chunk(std::size_t{64} * 1024U);
    while (true) {
        auto read = reader.value()->read(chunk);
        if (!read) {
            return emit_error(read.error(), as_json);
        }
        if (read.value() == 0) {
            break;
        }
        bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(read.value()));
    }
    auto written = write_span(std::filesystem::path(output_arg.value()), bytes);
    if (!written) {
        return emit_error(written.error(), as_json);
    }
    const auto &meta = reader.value()->meta();
    aurora::json::Value report = aurora::json::Value::object();
    report.set("ok", aurora::json::Value{true});
    report.set("path", std::string(meta.path.str()));
    report.set("kind", std::string(asset::asset_kind_text(meta.kind)));
    report.set("hash", meta.hash);
    report.set("size", meta.size);
    report.set("source", meta.source);
    report.set("output", output_arg.value());
    emit_text_or_json(report, as_json);
    return 0;
}

// ---------------------------------------------------------------------------
// watch
// ---------------------------------------------------------------------------

auto cmd_watch(const cli::Arguments &args) -> int {
    const bool as_json = args.flag("json");
    auto root_arg = args.positional(0);
    if (!root_arg) {
        return emit_error(root_arg.error(), as_json);
    }
    auto root_text = root_arg.value().as<std::string>();
    if (!root_text) {
        return emit_error(root_text.error(), as_json);
    }
    auto manifest_name = arg_string(args, "manifest");
    auto interval_arg = args.get<std::int64_t>("interval-ms");
    auto iterations_arg = args.get<std::int64_t>("iterations");
    if (!manifest_name) {
        return emit_error(manifest_name.error(), as_json);
    }
    if (!interval_arg) {
        return emit_error(interval_arg.error(), as_json);
    }
    if (!iterations_arg) {
        return emit_error(iterations_arg.error(), as_json);
    }
    auto source = asset::DirectorySource::create(std::filesystem::path(root_text.value()),
                                                 std::filesystem::path(manifest_name.value()));
    if (!source) {
        return emit_error(source.error(), as_json);
    }
    asset::AssetOptions options;
    options.hot_reload = true;
    auto manager = asset::AssetManager::create(options);
    auto mounted = manager->mount(asset::AssetPath::root(), source.value());
    if (!mounted) {
        return emit_error(mounted.error(), as_json);
    }
    std::uint64_t change_count = 0;
    auto subscription = manager->on_changed([&](const asset::AssetChange &change) {
        change_count += 1;
        if (as_json) {
            aurora::json::Value item = aurora::json::Value::object();
            item.set("path", std::string(change.path.str()));
            item.set("kind", std::string(asset::asset_kind_text(change.kind)));
            item.set("old_hash", change.old_hash);
            item.set("new_hash", change.new_hash);
            item.set("source", change.source);
            emit_json(item);
        } else {
            AURORA_LOG_RAW("asset", "changed ", change.path.str(), " ", change.old_hash, " -> ", change.new_hash, "\n");
        }
    });
    const auto interval = std::chrono::milliseconds(interval_arg.value());
    const std::int64_t limit = iterations_arg.value();
    std::int64_t polls = 0;
    while (limit == 0 || polls < limit) {
        std::this_thread::sleep_for(interval);
        auto polled = manager->poll();
        if (!polled) {
            return emit_error(polled.error(), as_json);
        }
        polls += 1;
    }
    subscription.reset();
    if (as_json) {
        aurora::json::Value report = aurora::json::Value::object();
        report.set("ok", aurora::json::Value{true});
        report.set("polls", polls);
        report.set("changes", change_count);
        emit_json(report);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// command spec
// ---------------------------------------------------------------------------

[[nodiscard]] auto json_option() -> cli::OptionSchema {
    return cli::OptionSchema{.long_name = "json",
                             .kind = cli::ValueKind::Bool,
                             .arity = cli::Arity::flag(),
                             .help = "Emit machine-readable JSON output"};
}

[[nodiscard]] auto manifest_option() -> cli::OptionSchema {
    return cli::OptionSchema{.long_name = "manifest",
                             .kind = cli::ValueKind::String,
                             .help = "Manifest file name inside the asset root",
                             .value_hint = "FILE",
                             .default_text = "aurora.assets.json"};
}

[[nodiscard]] auto output_option(std::string help, bool required = true) -> cli::OptionSchema {
    return cli::OptionSchema{.long_name = "output",
                             .kind = cli::ValueKind::String,
                             .help = std::move(help),
                             .value_hint = "FILE",
                             .required = required};
}

[[nodiscard]] auto positional(std::string name, std::string help) -> cli::PositionalSchema {
    return cli::PositionalSchema{.name = std::move(name), .help = std::move(help)};
}

[[nodiscard]] auto leaf(std::string name, std::string about, std::vector<cli::OptionSchema> options,
                        std::vector<cli::PositionalSchema> positionals) -> cli::CommandSpec {
    return cli::CommandSpec{.name = std::move(name),
                            .about = std::move(about),
                            .options = std::move(options),
                            .positionals = std::move(positionals)};
}

[[nodiscard]] auto build_spec() -> cli::CommandSpec {
    cli::CommandSpec root;
    root.name = "aurora_assets";
    root.about = "Aurora asset pipeline tool: scan, pack, embed, verify, list, extract and watch assets";
    root.version = AURORA_VERSION_STRING;
    root.subcommand_required = true;

    root.subcommands.push_back(
        leaf("scan", "Scan a directory tree and generate the deterministic asset manifest",
             {manifest_option(),
              cli::OptionSchema{.long_name = "output",
                                .short_name = 'o',
                                .kind = cli::ValueKind::String,
                                .help = "Manifest output path (default: <root>/<manifest>)",
                                .value_hint = "FILE"},
              cli::OptionSchema{.long_name = "check",
                                .kind = cli::ValueKind::Bool,
                                .arity = cli::Arity::flag(),
                                .help = "Check that the committed manifest matches the scan without writing"},
              json_option()},
             {positional("ROOT", "Asset root directory")}));

    root.subcommands.push_back(
        leaf("pack", "Build a deterministic AUPK v1 pack from a directory source",
             {manifest_option(), output_option("Pack output path"),
              cli::OptionSchema{.long_name = "check",
                                .kind = cli::ValueKind::Bool,
                                .arity = cli::Arity::flag(),
                                .help = "Check that the existing pack matches the deterministic build"},
              json_option()},
             {positional("ROOT", "Asset root directory")}));

    root.subcommands.push_back(leaf("embed", "Emit pack bytes as a generated C++ header",
                                    {output_option("Generated header path"),
                                     cli::OptionSchema{.long_name = "symbol",
                                                       .kind = cli::ValueKind::String,
                                                       .help = "Identifier of the generated byte array",
                                                       .value_hint = "NAME",
                                                       .required = true},
                                     json_option()},
                                    {positional("PACK", "Input .aupak file")}));

    root.subcommands.push_back(leaf("verify", "Validate manifest, pack header and every blob hash",
                                    {manifest_option(), json_option()},
                                    {positional("TARGET", "Directory root or .aupak file")}));

    root.subcommands.push_back(leaf("list", "List logical entries and variants under a prefix",
                                    {manifest_option(),
                                     cli::OptionSchema{.long_name = "prefix",
                                                       .kind = cli::ValueKind::String,
                                                       .help = "Logical path prefix (default: root)",
                                                       .value_hint = "PATH"},
                                     json_option()},
                                    {positional("TARGET", "Directory root or .aupak file")}));

    root.subcommands.push_back(
        leaf("extract", "Resolve one variant and write its raw bytes to a file",
             {manifest_option(), output_option("Output file path"),
              cli::OptionSchema{.long_name = "scale",
                                .kind = cli::ValueKind::Double,
                                .help = "Requested scale factor",
                                .default_text = "1.0",
                                .minimum = 0.0},
              cli::OptionSchema{.long_name = "appearance",
                                .kind = cli::ValueKind::Enum,
                                .help = "Requested appearance",
                                .default_text = "any",
                                .choices = {"any", "light", "dark"}},
              cli::OptionSchema{.long_name = "locale",
                                .kind = cli::ValueKind::String,
                                .help = "Requested BCP 47 locale (empty = any)",
                                .value_hint = "LOCALE"},
              cli::OptionSchema{.long_name = "platform",
                                .kind = cli::ValueKind::Enum,
                                .help = "Requested platform",
                                .default_text = "any",
                                .choices = {"any", "windows", "macos", "linux", "wasm"}},
              cli::OptionSchema{.long_name = "tag",
                                .kind = cli::ValueKind::String,
                                .arity = cli::Arity::zero_or_more(),
                                .help = "Requested tag in key=value form (repeatable)",
                                .value_hint = "K=V"},
              json_option()},
             {positional("TARGET", "Directory root or .aupak file"), positional("PATH", "Logical asset path")}));

    root.subcommands.push_back(leaf("watch", "Poll a directory source and emit change notifications",
                                    {manifest_option(),
                                     cli::OptionSchema{.long_name = "interval-ms",
                                                       .kind = cli::ValueKind::Int,
                                                       .help = "Polling interval in milliseconds",
                                                       .default_text = "500",
                                                       .minimum = 10},
                                     cli::OptionSchema{.long_name = "iterations",
                                                       .kind = cli::ValueKind::Int,
                                                       .help = "Stop after N polls (0 = run until interrupted)",
                                                       .default_text = "0",
                                                       .minimum = 0},
                                     json_option()},
                                    {positional("ROOT", "Asset root directory")}));

    return root;
}

}  // namespace

auto main(int argc, char *argv[]) -> int {  // NOLINT(bugprone-exception-escape): CLI entry
    const auto spec = build_spec();
    const auto parsed = cli::parse(spec, argc, argv);
    if (!parsed) {
        std::string detail = parsed.error().message;
        if (!parsed.error().hint().empty()) {
            detail += " - " + std::string{parsed.error().hint()};
        }
        AURORA_LOG_ERROR("asset", detail);
        AURORA_LOG_ERROR("asset", "Run 'aurora_assets --help' for the command list.");
        return 2;
    }
    const cli::Invocation &invocation = parsed.value();
    if (invocation.shows_display()) {
        AURORA_LOG_RAW("asset", invocation.display_text);
        return 0;
    }
    const cli::CommandSpec *const leaf_command = invocation.arguments.matched_command();
    const std::string command = leaf_command == nullptr ? std::string{} : leaf_command->name;
    const auto &arguments = invocation.arguments;
    if (command == "scan") {
        return cmd_scan(arguments);
    }
    if (command == "pack") {
        return cmd_pack(arguments);
    }
    if (command == "embed") {
        return cmd_embed(arguments);
    }
    if (command == "verify") {
        return cmd_verify(arguments);
    }
    if (command == "list") {
        return cmd_list(arguments);
    }
    if (command == "extract") {
        return cmd_extract(arguments);
    }
    if (command == "watch") {
        return cmd_watch(arguments);
    }
    AURORA_LOG_ERROR("asset", "unknown command: ", command);
    AURORA_LOG_RAW("asset", cli::help_text(spec, {spec.name}));
    return 2;
}