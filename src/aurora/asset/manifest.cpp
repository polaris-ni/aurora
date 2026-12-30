#include "aurora/asset/manifest.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aurora/core/json.h"
#include "variant_key.h"

namespace aurora::asset {

namespace {

[[nodiscard]] auto corrupt(std::string detail) -> Error {
    return make_error(ErrorCode::AssetManifestCorrupt, ErrorParams{{"detail", std::move(detail)}});
}

[[nodiscard]] auto duplicate(const AssetPath &path) -> Error {
    return make_error(ErrorCode::AssetDuplicateEntry, ErrorParams{{"path", std::string(path.str())}});
}

[[nodiscard]] auto is_ascii(std::string_view text) -> bool {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80U; });
}

[[nodiscard]] auto is_hex_hash(std::string_view text) -> bool {
    if (text.size() != 64) {
        return false;
    }
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] auto parse_appearance(std::string_view text) -> Result<AssetAppearance> {
    if (text == "any") {
        return AssetAppearance::Any;
    }
    if (text == "light") {
        return AssetAppearance::Light;
    }
    if (text == "dark") {
        return AssetAppearance::Dark;
    }
    return corrupt("unknown appearance: " + std::string(text));
}

[[nodiscard]] auto parse_platform(std::string_view text) -> Result<AssetPlatform> {
    if (text == "any") {
        return AssetPlatform::Any;
    }
    if (text == "windows") {
        return AssetPlatform::Windows;
    }
    if (text == "macos") {
        return AssetPlatform::MacOs;
    }
    if (text == "linux") {
        return AssetPlatform::Linux;
    }
    if (text == "wasm") {
        return AssetPlatform::Wasm;
    }
    return corrupt("unknown platform: " + std::string(text));
}

[[nodiscard]] auto parse_tags(const json::Value &value) -> Result<std::vector<AssetTag>> {
    std::vector<AssetTag> tags;
    if (value.is_null()) {
        return tags;
    }
    if (!value.is_array()) {
        return corrupt("tags must be an array");
    }
    for (const auto &tag_value : value) {
        if (!tag_value.is_object()) {
            return corrupt("tag entry must be an object");
        }
        const auto key = tag_value.as_or<std::string>("key", {});
        const auto val = tag_value.as_or<std::string>("value", {});
        if (key.empty() || !is_ascii(key) || !is_ascii(val)) {
            return corrupt("tag key/value must be non-empty ASCII");
        }
        tags.push_back(AssetTag{.key = key, .value = val});
    }
    std::sort(tags.begin(), tags.end(),
              [](const AssetTag &a, const AssetTag &b) { return a.key != b.key ? a.key < b.key : a.value < b.value; });
    return tags;
}

[[nodiscard]] auto parse_variant(const json::Value &value, const AssetPath &path) -> Result<AssetVariantSpec> {
    if (!value.is_object()) {
        return corrupt("variant must be an object");
    }
    AssetVariantSpec variant;
    variant.scale = static_cast<float>(value.as_or<double>("scale", 1.0));
    if (!std::isfinite(variant.scale) || !(variant.scale > 0.0F)) {
        return corrupt("variant scale must be finite and positive: " + std::string(path.str()));
    }
    const auto appearance_text = value.as_or<std::string>("appearance", "any");
    auto appearance = parse_appearance(appearance_text);
    if (!appearance) {
        return appearance.error();
    }
    variant.appearance = appearance.value();
    variant.locale = value.as_or<std::string>("locale", {});
    if (!is_ascii(variant.locale)) {
        return corrupt("variant locale must be ASCII: " + std::string(path.str()));
    }
    const auto platform_text = value.as_or<std::string>("platform", "any");
    auto platform = parse_platform(platform_text);
    if (!platform) {
        return platform.error();
    }
    variant.platform = platform.value();
    if (const json::Value *tags = value.find("tags"); tags != nullptr) {
        auto parsed = parse_tags(*tags);
        if (!parsed) {
            return parsed.error();
        }
        variant.tags = std::move(parsed.value());
    }
    return variant;
}

[[nodiscard]] auto parse_variant_entry(const json::Value &value, const AssetPath &path) -> Result<AssetVariantEntry> {
    auto variant = parse_variant(value, path);
    if (!variant) {
        return variant.error();
    }
    const auto hash = value.as_or<std::string>("hash", {});
    if (!is_hex_hash(hash)) {
        return corrupt("variant hash must be 64 lowercase hex chars: " + std::string(path.str()));
    }
    auto source = value.as_or<std::string>("source", std::string(path.str()));
    if (source.empty()) {
        source = std::string(path.str());
    }
    if (source.front() == '/' || source.find('\\') != std::string::npos || source.find("..") != std::string::npos) {
        return corrupt("variant source must be relative: " + source);
    }
    return AssetVariantEntry{.variant = std::move(variant.value()), .hash = hash, .source = std::move(source)};
}

[[nodiscard]] auto parse_entry(const json::Value &value) -> Result<AssetEntry> {
    if (!value.is_object()) {
        return corrupt("asset entry must be an object");
    }
    const auto path_text = value.as_or<std::string>("path", {});
    auto path = AssetPath::parse(path_text);
    if (!path) {
        return path.error();
    }
    const auto kind_text = value.as_or<std::string>("kind", {});
    auto kind = parse_asset_kind(kind_text);
    if (!kind) {
        return kind.error();
    }
    AssetEntry entry{
        .path = std::move(path.value()),
        .kind = kind.value(),
        .media_type = value.as_or<std::string>("media_type", {}),
        .variants = {},
        .depends_on = {},
        .tags = {},
    };
    if (const json::Value *tags = value.find("tags"); tags != nullptr) {
        auto parsed = parse_tags(*tags);
        if (!parsed) {
            return parsed.error();
        }
        entry.tags = std::move(parsed.value());
    }
    if (const json::Value *deps = value.find("depends_on"); deps != nullptr) {
        if (!deps->is_array()) {
            return corrupt("depends_on must be an array");
        }
        for (const auto &dep : *deps) {
            if (!dep.is_string()) {
                return corrupt("depends_on entry must be a string");
            }
            auto dep_path = AssetPath::parse(dep.as_or<std::string>({}));
            if (!dep_path) {
                return dep_path.error();
            }
            entry.depends_on.push_back(std::move(dep_path.value()));
        }
    }
    const json::Value *variants = value.find("variants");
    if (variants == nullptr || !variants->is_array() || variants->empty()) {
        return corrupt("asset entry needs a non-empty variants array: " + std::string(entry.path.str()));
    }
    for (const auto &variant_value : *variants) {
        auto variant = parse_variant_entry(variant_value, entry.path);
        if (!variant) {
            return variant.error();
        }
        entry.variants.push_back(std::move(variant.value()));
    }
    std::sort(entry.variants.begin(), entry.variants.end(), [](const AssetVariantEntry &a, const AssetVariantEntry &b) {
        return detail::variant_key(a.variant) < detail::variant_key(b.variant);
    });
    for (std::size_t i = 1; i < entry.variants.size(); ++i) {
        if (detail::variant_equal(entry.variants[i - 1].variant, entry.variants[i].variant)) {
            return duplicate(entry.path);
        }
    }
    return entry;
}

[[nodiscard]] auto parse_blobs(const json::Value &value) -> Result<std::unordered_map<std::string, AssetBlob>> {
    std::unordered_map<std::string, AssetBlob> blobs;
    if (value.is_null()) {
        return blobs;
    }
    if (!value.is_object()) {
        return corrupt("blobs must be an object");
    }
    for (const auto &item : value.entries()) {
        if (!is_hex_hash(item.key)) {
            return corrupt("blob key must be 64 lowercase hex chars");
        }
        if (!item.value.is_object()) {
            return corrupt("blob metadata must be an object");
        }
        AssetBlob blob;
        const auto size = item.value.as_or<std::int64_t>("size", -1);
        const auto offset = item.value.as_or<std::int64_t>("offset", -1);
        if (size < 0 || offset < 0) {
            return corrupt("blob size and offset must be non-negative integers");
        }
        blob.size = static_cast<std::uint64_t>(size);
        blob.offset = static_cast<std::uint64_t>(offset);
        blob.codec = item.value.as_or<std::string>("codec", "store");
        blobs.emplace(std::string(item.key), std::move(blob));
    }
    return blobs;
}

auto sort_entries(std::vector<AssetEntry> &assets) -> void {
    std::sort(assets.begin(), assets.end(), [](const AssetEntry &a, const AssetEntry &b) { return a.path < b.path; });
    for (auto &entry : assets) {
        std::sort(entry.variants.begin(), entry.variants.end(),
                  [](const AssetVariantEntry &a, const AssetVariantEntry &b) {
                      return detail::variant_key(a.variant) < detail::variant_key(b.variant);
                  });
        std::sort(entry.tags.begin(), entry.tags.end(), [](const AssetTag &a, const AssetTag &b) {
            return a.key != b.key ? a.key < b.key : a.value < b.value;
        });
        std::sort(entry.depends_on.begin(), entry.depends_on.end());
    }
}

[[nodiscard]] auto dependency_cycle(const std::vector<AssetEntry> &assets) -> std::string {
    std::unordered_map<std::string, std::size_t> index;
    index.reserve(assets.size());
    for (std::size_t i = 0; i < assets.size(); ++i) {
        index.emplace(std::string(assets[i].path.str()), i);
    }

    std::vector<int> state(assets.size(), 0);
    std::function<bool(std::size_t)> visit = [&](std::size_t node) -> bool {
        state[node] = 1;
        for (const auto &dependency : assets[node].depends_on) {
            const auto target = index.find(std::string(dependency.str()));
            if (target == index.end()) {
                continue;
            }
            if (state[target->second] == 1) {
                return true;
            }
            if (state[target->second] == 0 && visit(target->second)) {
                return true;
            }
        }
        state[node] = 2;
        return false;
    };

    for (std::size_t i = 0; i < assets.size(); ++i) {
        if (state[i] == 0 && visit(i)) {
            return std::string(assets[i].path.str());
        }
    }
    return {};
}

}  // namespace

auto asset_kind_text(AssetKind kind) noexcept -> std::string_view {
    switch (kind) {
        case AssetKind::Auto:
            return "auto";
        case AssetKind::Image:
            return "image";
        case AssetKind::Svg:
            return "svg";
        case AssetKind::Font:
            return "font";
        case AssetKind::MessageCatalog:
            return "message-catalog";
        case AssetKind::Binary:
            return "binary";
    }
    return "";
}

auto parse_asset_kind(std::string_view text) -> Result<AssetKind> {
    if (text == "image") {
        return AssetKind::Image;
    }
    if (text == "svg") {
        return AssetKind::Svg;
    }
    if (text == "font") {
        return AssetKind::Font;
    }
    if (text == "message-catalog") {
        return AssetKind::MessageCatalog;
    }
    if (text == "binary") {
        return AssetKind::Binary;
    }
    return corrupt("unknown concrete kind: " + std::string(text));
}

auto AssetManifest::from_json(std::string_view text) -> Result<AssetManifest> {
    auto parsed = json::parse(text);
    if (!parsed) {
        return corrupt("JSON parse failed: " + parsed.error().message);
    }
    const json::Value &root = parsed.value();
    if (!root.is_object()) {
        return corrupt("manifest root must be an object");
    }
    const auto schema = root.as_or<std::int64_t>("schema", 0);
    if (schema != 1) {
        return corrupt("unsupported manifest schema: " + std::to_string(schema));
    }

    AssetManifest manifest;
    manifest.schema_ = 1;
    manifest.generator_ = root.as_or<std::string>("generator", "aurora.asset.manifest/1");

    if (const json::Value *blobs = root.find("blobs"); blobs != nullptr) {
        auto parsed_blobs = parse_blobs(*blobs);
        if (!parsed_blobs) {
            return parsed_blobs.error();
        }
        manifest.blobs_ = std::move(parsed_blobs.value());
    }

    const json::Value *assets = root.find("assets");
    if (assets == nullptr || !assets->is_array()) {
        return corrupt("manifest assets must be an array");
    }
    manifest.assets_.reserve(assets->size());
    for (const auto &asset_value : *assets) {
        auto entry = parse_entry(asset_value);
        if (!entry) {
            return entry.error();
        }
        manifest.assets_.push_back(std::move(entry.value()));
    }
    sort_entries(manifest.assets_);
    const auto duplicate_entry =
        std::adjacent_find(manifest.assets_.begin(), manifest.assets_.end(),
                           [](const AssetEntry &left, const AssetEntry &right) { return left.path == right.path; });
    if (duplicate_entry != manifest.assets_.end()) {
        return duplicate(duplicate_entry->path);
    }
    if (const auto cycle = dependency_cycle(manifest.assets_); !cycle.empty()) {
        return corrupt("dependency cycle involving: " + cycle);
    }
    manifest.rebuild_index();
    return manifest;
}

auto AssetManifest::from_entries(std::vector<AssetEntry> assets) -> Result<AssetManifest> {
    sort_entries(assets);
    for (std::size_t i = 0; i < assets.size(); ++i) {
        if (assets[i].path.is_root()) {
            return corrupt("manifest entry path cannot be root");
        }
        if (assets[i].kind == AssetKind::Auto) {
            return make_error(ErrorCode::AssetUnsupportedKind, ErrorParams{{"kind", "auto"}},
                              "manifest entries must use a concrete kind");
        }
        if (assets[i].variants.empty()) {
            return corrupt("asset entry needs at least one variant: " + std::string(assets[i].path.str()));
        }
        for (std::size_t j = 0; j < assets[i].variants.size(); ++j) {
            if (!std::isfinite(assets[i].variants[j].variant.scale) || !(assets[i].variants[j].variant.scale > 0.0F)) {
                return corrupt("variant scale must be finite and positive: " + std::string(assets[i].path.str()));
            }
            if (!is_hex_hash(assets[i].variants[j].hash)) {
                return corrupt("variant hash must be 64 lowercase hex chars: " + std::string(assets[i].path.str()));
            }
            if (j > 0 && detail::variant_equal(assets[i].variants[j - 1].variant, assets[i].variants[j].variant)) {
                return duplicate(assets[i].path);
            }
        }
        if (i > 0 && assets[i - 1].path == assets[i].path) {
            return duplicate(assets[i].path);
        }
    }
    if (const auto cycle = dependency_cycle(assets); !cycle.empty()) {
        return corrupt("dependency cycle involving: " + cycle);
    }
    AssetManifest manifest;
    manifest.schema_ = 1;
    manifest.generator_ = "aurora.asset.manifest/1";
    manifest.assets_ = std::move(assets);
    manifest.rebuild_index();
    return manifest;
}

auto AssetManifest::to_json(bool pretty) const -> Result<std::string> {
    json::Value root = json::Value::object();
    root.set("schema", schema_);
    root.set("generator", generator_);

    json::Value blobs = json::Value::object();
    std::vector<std::pair<std::string, const AssetBlob *>> sorted_blobs;
    sorted_blobs.reserve(blobs_.size());
    for (const auto &[hash, blob] : blobs_) {
        sorted_blobs.emplace_back(hash, &blob);
    }
    std::sort(sorted_blobs.begin(), sorted_blobs.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &[hash, blob] : sorted_blobs) {
        json::Value item = json::Value::object();
        item.set("size", static_cast<std::uint64_t>(blob->size));
        item.set("offset", static_cast<std::uint64_t>(blob->offset));
        item.set("codec", blob->codec);
        blobs.set(hash, std::move(item));
    }
    root.set("blobs", std::move(blobs));

    json::Value assets = json::Value::array();
    for (const auto &entry : assets_) {
        json::Value item = json::Value::object();
        item.set("path", std::string(entry.path.str()));
        item.set("kind", std::string(asset_kind_text(entry.kind)));
        item.set("media_type", entry.media_type);
        if (!entry.tags.empty()) {
            json::Value tags = json::Value::array();
            for (const auto &tag : entry.tags) {
                json::Value tag_value = json::Value::object();
                tag_value.set("key", tag.key);
                tag_value.set("value", tag.value);
                tags.push_back(std::move(tag_value));
            }
            item.set("tags", std::move(tags));
        }
        if (!entry.depends_on.empty()) {
            json::Value deps = json::Value::array();
            for (const auto &dep : entry.depends_on) {
                deps.push_back(std::string(dep.str()));
            }
            item.set("depends_on", std::move(deps));
        }
        json::Value variants = json::Value::array();
        for (const auto &variant : entry.variants) {
            json::Value variant_value = json::Value::object();
            variant_value.set("scale", static_cast<double>(variant.variant.scale));
            variant_value.set("appearance",
                              variant.variant.appearance == AssetAppearance::Any
                                  ? "any"
                                  : (variant.variant.appearance == AssetAppearance::Light ? "light" : "dark"));
            variant_value.set("locale", variant.variant.locale);
            variant_value.set(
                "platform",
                variant.variant.platform == AssetPlatform::Any
                    ? "any"
                    : (variant.variant.platform == AssetPlatform::Windows
                           ? "windows"
                           : (variant.variant.platform == AssetPlatform::MacOs
                                  ? "macos"
                                  : (variant.variant.platform == AssetPlatform::Linux ? "linux" : "wasm"))));
            if (!variant.variant.tags.empty()) {
                json::Value tags = json::Value::array();
                for (const auto &tag : variant.variant.tags) {
                    json::Value tag_value = json::Value::object();
                    tag_value.set("key", tag.key);
                    tag_value.set("value", tag.value);
                    tags.push_back(std::move(tag_value));
                }
                variant_value.set("tags", std::move(tags));
            }
            variant_value.set("hash", variant.hash);
            variant_value.set("source", variant.source);
            variants.push_back(std::move(variant_value));
        }
        item.set("variants", std::move(variants));
        assets.push_back(std::move(item));
    }
    root.set("assets", std::move(assets));

    return json::dump(root, json::DumpOptions{.indent = pretty ? 2 : -1});
}

auto AssetManifest::find(const AssetPath &path) const -> const AssetEntry * {
    const auto it = index_.find(std::string(path.str()));
    if (it == index_.end()) {
        return nullptr;
    }
    return &assets_[it->second];
}

auto AssetManifest::rebuild_index() -> void {
    index_.clear();
    for (std::size_t i = 0; i < assets_.size(); ++i) {
        index_[std::string(assets_[i].path.str())] = i;
    }
}

}  // namespace aurora::asset