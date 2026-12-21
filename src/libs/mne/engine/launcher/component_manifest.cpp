//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     component_manifest.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ComponentManifest and the manifest signature definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "component_manifest.h"
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <set>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kSignatureSchema = "mne-cpp.launcher-signature/1";

/**
 * MNE-CPP's release keys (Ed25519 public keys, hex; see the developer documentation, "MNE Launcher", Signing). The
 * private key exists only as the CI secret MNE_LAUNCHER_SIGNING_KEY and in the maintainer's offline backup. A rotation
 * adds the next key here one release before the old one is removed.
 */
constexpr std::array<std::string_view, 1> kPinnedKeys{
    "1dc6ce98dffd4de56fdf05f0f2ab85516d4dca709fae5b0d5632bac5be15e5db", // key id 322b33761c474266, made 13 Dec 2026
};

/** Folders of a suite installation and of the launcher's own layout, which no component may be called. */
constexpr std::array<std::string_view, 12> kReservedIds{"bin", "lib", "lib64", "include", "share", "plugins", "resources", "doc", "licenses", "current", "downloads", "launcher-state"};

bool is_safe_name(std::string_view name, bool allow_upper)
{
    if (name.empty() || name.size() > 64 || name == "." || name == ".." || name.front() == '.' || name.front() == '-') {
        return false;
    }
    return std::ranges::all_of(name, [allow_upper](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '+' || (allow_upper && c >= 'A' && c <= 'Z');
    });
}

/** @return The bytes of hex digits, or nothing for an odd length or another character. */
std::optional<std::vector<std::byte>> hex_bytes(std::string_view hex)
{
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    if (hex.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int high = digit(hex[i]);
        const int low = digit(hex[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        bytes.push_back(static_cast<std::byte>((high * 16) + low));
    }
    return bytes;
}

bool is_sha256(std::string_view hex)
{
    return hex.size() == 64 && std::ranges::all_of(hex, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool is_relative_safe_path(std::string_view path)
{
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos) {
        return false;
    }
    return std::ranges::none_of(split(path, '/', true), [](const std::string& part) { return part == ".."; });
}

/** Collects what is wrong with a manifest, each with where it is. */
class Problems
{
public:
    void add(std::string where, std::string what)
    {
        m_list.push_back(std::format("{} {}", where, what));
    }

    [[nodiscard]] bool empty() const
    {
        return m_list.empty();
    }

    [[nodiscard]] std::string text() const
    {
        return join(m_list, "; ");
    }

private:
    std::vector<std::string> m_list;
};

std::vector<std::string> string_list(const JSONValue& value, std::string_view where, Problems& problems)
{
    std::vector<std::string> out;
    if (value.is_undefined()) {
        return out;
    }
    if (!value.is_array()) {
        problems.add(std::string(where), "is not an array");
        return out;
    }
    for (const JSONValue& item : value.to_array()) {
        if (!item.is_string()) {
            problems.add(std::string(where), "holds something other than text");
            continue;
        }
        out.emplace_back(item.to_string());
    }
    return out;
}

ComponentArchive parse_archive(const JSONValue& value, const std::string& where, Problems& problems)
{
    ComponentArchive archive;
    if (!value.is_object()) {
        problems.add(where, "is not an object");
        return archive;
    }
    archive.platform = value["platform"].to_std_string();
    archive.arch = value["arch"].to_std_string();
    archive.url = value["url"].to_std_string();
    archive.sha256 = value["sha256"].to_std_string();
    archive.signature = value["signature"].to_std_string();
    archive.format = value["format"].is_undefined() ? std::string("tar.gz") : value["format"].to_std_string();
    static constexpr std::array<std::string_view, 4> kPlatforms{"macos", "windows", "linux", "any"};
    static constexpr std::array<std::string_view, 4> kArchitectures{"x86_64", "arm64", "universal", "any"};
    if (std::ranges::find(kPlatforms, archive.platform) == kPlatforms.end()) {
        problems.add(where + ".platform", std::format("'{}' is none of macos, windows, linux, any", archive.platform));
    }
    if (std::ranges::find(kArchitectures, archive.arch) == kArchitectures.end()) {
        problems.add(where + ".arch", std::format("'{}' is none of x86_64, arm64, universal, any", archive.arch));
    }
    if (archive.url.empty()) {
        problems.add(where + ".url", "is missing");
    }
    if (!value["size"].is_integer() || value["size"].to_integer(-1) < 0) {
        problems.add(where + ".size", "is not a size in bytes");
    } else {
        archive.size = static_cast<std::uint64_t>(value["size"].to_integer());
    }
    if (!is_sha256(archive.sha256)) {
        problems.add(where + ".sha256", "is not 64 lowercase hex digits");
    }
    if (archive.format != "tar.gz" && archive.format != "tar") {
        problems.add(where + ".format", std::format("'{}' is neither tar.gz nor tar", archive.format));
    }
    return archive;
}

LauncherComponent parse_component(const JSONValue& value, const std::string& where, Problems& problems)
{
    LauncherComponent component;
    if (!value.is_object()) {
        problems.add(where, "is not an object");
        return component;
    }
    component.id = value["id"].to_std_string();
    component.name = value["name"].to_std_string();
    component.description = value["description"].to_std_string();
    component.version = value["version"].to_std_string();
    component.release_notes_url = value["release_notes_url"].to_std_string();
    component.suite = value["suite"].to_bool(false);
    if (!is_safe_name(component.id, false) || std::ranges::find(kReservedIds, component.id) != kReservedIds.end()) {
        problems.add(where + ".id", std::format("'{}' is no safe component id", component.id));
    }
    if (component.name.empty()) {
        problems.add(where + ".name", "is missing");
    }
    if (const std::optional<ComponentKind> kind = parse_component_kind(value["kind"].to_string())) {
        component.kind = *kind;
    } else {
        problems.add(where + ".kind", std::format("'{}' is no kind", value["kind"].to_string()));
    }
    if (!is_safe_name(component.version, true)) {
        problems.add(where + ".version", std::format("'{}' is no version", component.version));
    }
    if (!value["archives"].is_array()) {
        problems.add(where + ".archives", "is not an array");
    } else {
        std::size_t i = 0;
        for (const JSONValue& archive : value["archives"].to_array()) {
            component.archives.push_back(parse_archive(archive, std::format("{}.archives[{}]", where, i++), problems));
        }
    }
    if (const JSONValue& dependencies = value["dependencies"]; !dependencies.is_undefined()) {
        if (!dependencies.is_array()) {
            problems.add(where + ".dependencies", "is not an array");
        } else {
            std::size_t i = 0;
            for (const JSONValue& dependency : dependencies.to_array()) {
                ComponentDependency parsed{.id = dependency["id"].to_std_string(), .version = dependency["version"].to_std_string()};
                if (parsed.id.empty() || parsed.id == component.id) {
                    problems.add(std::format("{}.dependencies[{}].id", where, i), "is missing or the component itself");
                }
                component.dependencies.push_back(std::move(parsed));
                ++i;
            }
        }
    }
    component.exports = string_list(value["exports"], where + ".exports", problems);
    for (const std::string& path : component.exports) {
        if (!is_relative_safe_path(path)) {
            problems.add(where + ".exports", std::format("'{}' is no relative path inside the component", path));
        }
    }
    component.executables = string_list(value["executables"], where + ".executables", problems);
    for (const std::string& executable : component.executables) {
        if (!is_safe_name(executable, true)) {
            problems.add(where + ".executables", std::format("'{}' is no program name", executable));
        }
    }
    return component;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::launcher_channel_name(LauncherChannel channel) noexcept
{
    switch (channel) {
        case LauncherChannel::Beta:
            return "beta";
        case LauncherChannel::Nightly:
            return "nightly";
        case LauncherChannel::Stable:
            break;
    }
    return "stable";
}

//=============================================================================================================

std::optional<LauncherChannel> mne::parse_launcher_channel(std::string_view name) noexcept
{
    for (const LauncherChannel channel : {LauncherChannel::Stable, LauncherChannel::Beta, LauncherChannel::Nightly}) {
        if (launcher_channel_name(channel) == name) {
            return channel;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::string mne::channel_manifest_url(LauncherChannel channel, std::string_view pattern)
{
    std::string url(pattern.empty() ? kChannelManifestUrl : pattern);
    if (const std::size_t at = url.find("{channel}"); at != std::string::npos) {
        url.replace(at, std::string_view("{channel}").size(), launcher_channel_name(channel));
    }
    return url;
}

//=============================================================================================================

std::string_view mne::component_kind_name(ComponentKind kind) noexcept
{
    switch (kind) {
        case ComponentKind::Application:
            return "application";
        case ComponentKind::SDK:
            return "sdk";
        case ComponentKind::Data:
            return "data";
        case ComponentKind::Model:
            return "model";
        case ComponentKind::PythonEnvironment:
            return "python-env";
        case ComponentKind::Runtime:
            return "runtime";
        case ComponentKind::Tool:
            break;
    }
    return "tool";
}

//=============================================================================================================

std::optional<ComponentKind> mne::parse_component_kind(std::string_view name) noexcept
{
    for (const ComponentKind kind : {ComponentKind::Application, ComponentKind::Tool, ComponentKind::SDK, ComponentKind::Data, ComponentKind::Model,
                                     ComponentKind::PythonEnvironment, ComponentKind::Runtime}) {
        if (component_kind_name(kind) == name) {
            return kind;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

JSONObject ComponentArchive::to_json() const
{
    JSONObject json{{"platform", platform}, {"arch", arch}, {"url", url}, {"size", static_cast<std::int64_t>(size)}, {"sha256", sha256}, {"format", format}};
    if (!signature.empty()) {
        json.insert("signature", signature);
    }
    return json;
}

//=============================================================================================================

const ComponentArchive* LauncherComponent::archive_for(std::string_view platform, std::string_view arch) const
{
    for (const std::string_view wantedArch : {arch, std::string_view("universal"), std::string_view("any")}) {
        for (const ComponentArchive& archive : archives) {
            if (archive.platform == platform && archive.arch == wantedArch) {
                return &archive;
            }
        }
    }
    const auto any = std::ranges::find(archives, std::string_view("any"), &ComponentArchive::platform);
    return any == archives.end() ? nullptr : &*any;
}

//=============================================================================================================

JSONObject LauncherComponent::to_json() const
{
    JSONArray archiveList;
    for (const ComponentArchive& archive : archives) {
        archiveList.append(archive.to_json());
    }
    JSONArray dependencyList;
    for (const ComponentDependency& dependency : dependencies) {
        dependencyList.append(JSONObject{{"id", dependency.id}, {"version", dependency.version}});
    }
    return JSONObject{{"id", id},
                      {"name", name},
                      {"description", description},
                      {"kind", std::string(component_kind_name(kind))},
                      {"version", version},
                      {"archives", archiveList},
                      {"dependencies", dependencyList},
                      {"exports", JSONArray::from_string_list(exports)},
                      {"executables", JSONArray::from_string_list(executables)},
                      {"suite", suite},
                      {"release_notes_url", release_notes_url}};
}

//=============================================================================================================

Expected<ComponentManifest> ComponentManifest::parse(std::string_view json, std::string_view base_url)
{
    JSONParseError parseError;
    const JSONDocument document = JSONDocument::from_json(json, &parseError);
    if (!document.is_object()) {
        return fail(ErrorCode::Format, "the manifest is no JSON object ({})", parseError.error_string());
    }
    const JSONObject& root = document.object();
    Problems problems;
    ComponentManifest manifest;
    manifest.base_url = std::string(base_url);
    if (root["schema"].to_string() != kSchema) {
        problems.add("schema", std::format("is '{}', not {}", root["schema"].to_string(), kSchema));
    }
    if (const std::optional<LauncherChannel> parsedChannel = parse_launcher_channel(root["channel"].to_string())) {
        manifest.channel = *parsedChannel;
    } else {
        problems.add("channel", std::format("'{}' is none of stable, beta, nightly", root["channel"].to_string()));
    }
    if (!root["serial"].is_integer() || root["serial"].to_integer(-1) < 0) {
        problems.add("serial", "is not a non-negative integer");
    } else {
        manifest.serial = root["serial"].to_integer();
    }
    manifest.published = root["published"].to_std_string();
    manifest.min_launcher_version = root["min_launcher_version"].to_std_string();
    manifest.release_notes_url = root["release_notes_url"].to_std_string();
    if (!root["components"].is_array()) {
        problems.add("components", "is not an array");
    } else {
        std::size_t i = 0;
        for (const JSONValue& component : root["components"].to_array()) {
            manifest.components.push_back(parse_component(component, std::format("components[{}]", i++), problems));
        }
    }
    std::set<std::string> ids;
    for (const LauncherComponent& component : manifest.components) {
        if (!ids.insert(component.id).second) {
            problems.add("components", std::format("hold the id '{}' twice", component.id));
        }
    }
    for (const LauncherComponent& component : manifest.components) {
        for (const ComponentDependency& dependency : component.dependencies) {
            if (!dependency.id.empty() && !ids.contains(dependency.id)) {
                problems.add(std::format("component '{}'", component.id), std::format("depends on '{}', which is not in the manifest", dependency.id));
            }
        }
    }
    if (!problems.empty()) {
        return fail(ErrorCode::Format, "the manifest is not valid: {}", problems.text());
    }
    std::ranges::sort(manifest.components, {}, &LauncherComponent::id);
    return manifest;
}

//=============================================================================================================

const LauncherComponent* ComponentManifest::find(std::string_view id) const
{
    const auto found = std::ranges::find(components, id, &LauncherComponent::id);
    return found == components.end() ? nullptr : &*found;
}

//=============================================================================================================

std::string ComponentManifest::resolve_url(std::string_view url) const
{
    const bool hasScheme = url.find("://") != std::string_view::npos;
    const bool absolutePath = !url.empty() && (url.front() == '/' || (url.size() > 2 && url[1] == ':' && (url[2] == '/' || url[2] == '\\')));
    if (hasScheme || absolutePath || base_url.empty()) {
        return std::string(url);
    }
    if (base_url.find("://") != std::string::npos) {
        return base_url.substr(0, base_url.rfind('/') + 1) + std::string(url);
    }
    return utf8_from_path(path_from_utf8(base_url).parent_path() / path_from_utf8(url));
}

//=============================================================================================================

JSONObject ComponentManifest::to_json() const
{
    JSONArray componentList;
    for (const LauncherComponent& component : components) {
        componentList.append(component.to_json());
    }
    return JSONObject{{"schema", std::string(kSchema)},
                      {"channel", std::string(launcher_channel_name(channel))},
                      {"serial", serial},
                      {"published", published},
                      {"min_launcher_version", min_launcher_version},
                      {"release_notes_url", release_notes_url},
                      {"components", componentList}};
}

//=============================================================================================================

std::string mne::launcher_key_id(const Ed25519PublicKey& key)
{
    return to_hex(SHA256::hash(key)).substr(0, 16);
}

//=============================================================================================================

std::optional<TrustedKey> mne::trusted_key_from_hex(std::string_view hex, std::string source)
{
    const std::optional<std::vector<std::byte>> bytes = hex_bytes(trimmed(hex));
    if (!bytes || bytes->size() != 32) {
        return std::nullopt;
    }
    TrustedKey trusted;
    std::ranges::copy(*bytes, trusted.key.begin());
    trusted.id = launcher_key_id(trusted.key);
    trusted.source = std::move(source);
    return trusted;
}

//=============================================================================================================

std::vector<TrustedKey> mne::launcher_pinned_keys()
{
    std::vector<TrustedKey> keys;
    for (const std::string_view hex : kPinnedKeys) {
        if (std::optional<TrustedKey> key = trusted_key_from_hex(hex, "pinned")) {
            keys.push_back(std::move(*key));
        }
    }
    return keys;
}

//=============================================================================================================

Expected<TrustedKey> mne::verify_manifest_signature(std::string_view manifest, std::string_view signature, std::span<const TrustedKey> keys)
{
    const JSONDocument document = JSONDocument::from_json(signature);
    if (!document.is_object() || document["schema"].to_string() != kSignatureSchema || !document["signatures"].is_array()) {
        return fail(ErrorCode::Format, "the signature file is not of the schema {}", kSignatureSchema);
    }
    if (keys.empty()) {
        return fail(ErrorCode::Format, "no key is trusted: this build pins none and no policy adds one");
    }
    const std::span<const std::byte> bytes = std::as_bytes(std::span(manifest));
    std::vector<std::string> seen;
    for (const JSONValue& entry : document["signatures"].to_array()) {
        const std::string_view keyId = entry["key"].to_string();
        seen.emplace_back(keyId);
        const auto key = std::ranges::find(keys, keyId, &TrustedKey::id);
        const std::optional<std::vector<std::byte>> decoded = from_base64(entry["ed25519"].to_string());
        if (key == keys.end() || !decoded || decoded->size() != 64) {
            continue;
        }
        Ed25519Signature sig{};
        std::ranges::copy(*decoded, sig.begin());
        if (ed25519_verify(key->key, bytes, sig)) {
            return *key;
        }
    }
    return fail(ErrorCode::Format, "no signature of a trusted key matches the manifest (signed by: {})", seen.empty() ? std::string("nobody") : join(seen, ", "));
}

//=============================================================================================================

std::string mne::sign_manifest(std::string_view manifest, std::span<const Ed25519Seed> seeds)
{
    JSONArray signatures;
    for (const Ed25519Seed& seed : seeds) {
        const Ed25519Signature sig = ed25519_sign(seed, std::as_bytes(std::span(manifest)));
        signatures.append(JSONObject{{"key", launcher_key_id(ed25519_public_key(seed))}, {"ed25519", to_base64(sig)}});
    }
    return JSONDocument(JSONObject{{"schema", std::string(kSignatureSchema)}, {"signatures", signatures}}).to_json();
}

//=============================================================================================================

bool mne::verify_archive_signature(std::string_view sha256, std::string_view signature, std::span<const TrustedKey> keys)
{
    const std::optional<std::vector<std::byte>> digest = hex_bytes(sha256);
    const std::optional<std::vector<std::byte>> decoded = from_base64(signature);
    if (!digest || digest->size() != 32 || !decoded || decoded->size() != 64) {
        return false;
    }
    Ed25519Signature sig{};
    std::ranges::copy(*decoded, sig.begin());
    return std::ranges::any_of(keys, [&](const TrustedKey& key) { return ed25519_verify(key.key, *digest, sig); });
}
