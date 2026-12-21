//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     component_manifest.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ComponentManifest: what MNE Launcher can install from a channel (stable, beta, nightly), and the Ed25519
 *           signature that vouches for it.
 *
 * T28.1, D63. A channel publishes one manifest, `manifest.json` (schema "mne-cpp.launcher-manifest/1", described by
 * doc/schemas/launcher-manifest.schema.json), and its detached signature `manifest.json.sig`. The manifest lists the
 * components (applications, command-line tools, the SDK, data, models, the Python environment and the shared
 * runtime), each with its version, an archive per platform and architecture (URL, size, SHA-256 and optionally an
 * Ed25519 signature of that SHA-256), its dependencies with their exact versions and the folders it exports to its
 * dependents. A serial that grows with every publication lets the launcher refuse an older manifest served again.
 *
 * The signature file is JSON, {"schema": "mne-cpp.launcher-signature/1", "signatures": [{"key": "\<key id\>",
 * "ed25519": "\<base64\>"}]}, each an Ed25519 signature of the exact bytes of manifest.json; one signature by a trusted
 * key is enough, so a key is rotated by signing with the old and the new key for a while. The trusted keys are those
 * pinned in the build (launcher_pinned_keys()) and those an administrator's policy adds (launcher.trusted_keys, for a
 * mirror that signs again); nothing downloaded can add a key.
 */

#ifndef ENGINE_COMPONENT_MANIFEST_H
#define ENGINE_COMPONENT_MANIFEST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/ed25519.h>
#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/engine/engine_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The release channels of MNE Launcher (D63).
 *
 * @since 3.0.0
 */
enum class LauncherChannel
{
    Stable, /**< Releases (tags v*). */
    Beta,   /**< Release candidates and previews, opt-in. */
    Nightly /**< Every night's build of staging, for developers. */
};

/** @param[in] channel A channel. @return Its name: "stable", "beta" or "nightly". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view launcher_channel_name(LauncherChannel channel) noexcept;

/** @param[in] name A name. @return The channel of that name, or nothing. @since 3.0.0 */
ENGINESHARED_EXPORT std::optional<LauncherChannel> parse_launcher_channel(std::string_view name) noexcept;

/** Where MNE-CPP publishes the catalog of each channel; "{channel}" stands for the channel's name. @since 3.0.0 */
inline constexpr std::string_view kChannelManifestUrl = "https://mne-cpp.github.io/launcher/{channel}/manifest.json";

//=============================================================================================================
/**
 * @param[in] channel   A channel.
 * @param[in] pattern   A URL or file of a catalog, "{channel}" standing for the channel's name (a mirror of the
 *                      administrator's policy, launcher.manifest_url); empty: kChannelManifestUrl.
 *
 * @return The catalog of @p channel, e.g. "https://mne-cpp.github.io/launcher/stable/manifest.json"; the one MNE
 *         Launcher installs from and every application's update check reads (LA-006).
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string channel_manifest_url(LauncherChannel channel, std::string_view pattern = {});

//=============================================================================================================
/**
 * What a component is.
 *
 * @since 3.0.0
 */
enum class ComponentKind
{
    Application,       /**< An application with a window, e.g. MNE Scan. */
    Tool,              /**< Command-line tools. */
    SDK,               /**< Headers, libraries and CMake files to build against MNE-CPP. */
    Data,              /**< A data set, e.g. the MNE sample data. */
    Model,             /**< An AI model, e.g. UBM. */
    PythonEnvironment, /**< The Python environment of the Python bridge. */
    Runtime            /**< The shared libraries and resources the applications and tools share. */
};

/** @param[in] kind A kind. @return Its name: "application", "tool", "sdk", "data", "model", "python-env" or "runtime". @since 3.0.0 */
ENGINESHARED_EXPORT std::string_view component_kind_name(ComponentKind kind) noexcept;

/** @param[in] name A name. @return The kind of that name, or nothing. @since 3.0.0 */
ENGINESHARED_EXPORT std::optional<ComponentKind> parse_component_kind(std::string_view name) noexcept;

//=============================================================================================================
/**
 * @brief The archive of a component for one platform and architecture.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT ComponentArchive
{
    std::string platform{};        /**< "macos", "windows", "linux" or "any" (data, models). */
    std::string arch{};            /**< "x86_64", "arm64", "universal" (macOS) or "any". */
    std::string url{};             /**< Where it is: absolute, or relative to the manifest. */
    std::uint64_t size = 0;        /**< Its size in bytes. */
    std::string sha256{};          /**< Its SHA-256, 64 lowercase hex digits. */
    std::string signature{};       /**< Optional: base64 Ed25519 signature of the 32 bytes of its SHA-256. */
    std::string format = "tar.gz"; /**< Its format; "tar.gz" (a plain tar is read as well). */

    /** @return The archive as JSON. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief A component another one needs, e.g. the shared runtime of the same build.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT ComponentDependency
{
    std::string id{};      /**< The component. */
    std::string version{}; /**< The exact version needed; empty: any. */
};

//=============================================================================================================
/**
 * @brief One installable part of MNE-CPP as a manifest describes it.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT LauncherComponent
{
    std::string id{};                                /**< Stable id, e.g. "mne_scan", "tools", "runtime", "sample-data". */
    std::string name{};                              /**< Name for people, e.g. "MNE Scan". */
    std::string description{};                       /**< One sentence for people. */
    ComponentKind kind = ComponentKind::Tool;        /**< What it is. */
    std::string version{};                           /**< Its version, e.g. "3.0.0" or "3.0.0-nightly.20261213". */
    std::vector<ComponentArchive> archives{};        /**< An archive per platform and architecture. */
    std::vector<ComponentDependency> dependencies{}; /**< What it needs, installed first. */
    std::vector<std::string> exports{};              /**< Folders of its version folder linked into dependents, e.g. "lib". */
    std::vector<std::string> executables{};          /**< Its programs without extension, to tell whether it runs and to find it. */
    bool suite = false;                              /**< Whether the native packages of the whole suite hold it (discovery adopts it). */
    std::string release_notes_url{};                 /**< Its release notes; empty: the manifest's. */

    /**
     * @param[in] platform  A platform, e.g. "macos".
     * @param[in] arch      An architecture, e.g. "arm64".
     *
     * @return The archive for them (an exact match first, then "universal", then "any"), or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const ComponentArchive* archive_for(std::string_view platform, std::string_view arch) const;

    /** @return The component as JSON, in the manifest's form. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief The manifest of a channel: its components and versions.
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT ComponentManifest
{
public:
    /** The schema this parser reads. */
    static constexpr std::string_view kSchema = "mne-cpp.launcher-manifest/1";

    LauncherChannel channel = LauncherChannel::Stable; /**< The channel it belongs to. */
    std::int64_t serial = 0;                           /**< Grows with every publication of the channel. */
    std::string published{};                           /**< When it was published, ISO 8601 UTC. */
    std::string min_launcher_version{};                /**< The oldest launcher that may install from it; empty: any. */
    std::string release_notes_url{};                   /**< The release notes of the channel's release. */
    std::vector<LauncherComponent> components{};       /**< The components, in ascending order of their ids. */
    std::string base_url{};                            /**< Where it was read from (not stored); relative URLs resolve against it. */

    //=========================================================================================================
    /**
     * Parses and checks a manifest: the schema, a known channel, unique ids that are safe as folder names (lowercase
     * letters, digits, '-', '_', '.'; not a folder of a suite installation such as "bin" or "lib"), versions,
     * 64-digit SHA-256s, archives with a platform, an architecture and a URL, dependencies that are in the manifest.
     *
     * @param[in] json      The text of manifest.json.
     * @param[in] base_url  Where it was read from, for relative URLs; a URL or a local path.
     *
     * @return The manifest, or Format with what is wrong and where.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<ComponentManifest> parse(std::string_view json, std::string_view base_url = {});

    /** @param[in] id A component id. @return The component, or nullptr. @since 3.0.0 */
    [[nodiscard]] const LauncherComponent* find(std::string_view id) const;

    /**
     * @param[in] url   An archive's URL.
     *
     * @return @p url if it is absolute (has a scheme) or an absolute path, else resolved against base_url.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string resolve_url(std::string_view url) const;

    /** @return The manifest as JSON, in the form parse() reads. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief A public key the launcher trusts for manifests and archives.
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT TrustedKey
{
    std::string id{};       /**< Its id: the first 16 hex digits of the SHA-256 of the key (launcher_key_id()). */
    Ed25519PublicKey key{}; /**< The key. */
    std::string source{};   /**< Where the trust comes from: "pinned" or the policy file. */
};

/** @param[in] key A public key. @return Its id: the first 16 hex digits of its SHA-256. @since 3.0.0 */
ENGINESHARED_EXPORT std::string launcher_key_id(const Ed25519PublicKey& key);

//=============================================================================================================
/**
 * @param[in] hex       A public key as 64 hex digits.
 * @param[in] source    Where the trust comes from.
 *
 * @return The trusted key, or nothing if @p hex is no key.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::optional<TrustedKey> trusted_key_from_hex(std::string_view hex, std::string source);

//=============================================================================================================
/**
 * The release keys pinned in this build: MNE-CPP's signing keys, the current one and, during a rotation, the next
 * (see the developer documentation, "MNE Launcher"). Nothing that is downloaded changes them.
 *
 * @return The keys.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<TrustedKey> launcher_pinned_keys();

//=============================================================================================================
/**
 * Checks the detached signature of a manifest.
 *
 * @param[in] manifest    The exact bytes of manifest.json.
 * @param[in] signature   The text of manifest.json.sig.
 * @param[in] keys        The trusted keys.
 *
 * @return The key that signed it, or Format (the signature file is no signature file, or no signature of a trusted
 *         key matches).
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT Expected<TrustedKey> verify_manifest_signature(std::string_view manifest, std::string_view signature, std::span<const TrustedKey> keys);

//=============================================================================================================
/**
 * Signs a manifest, e.g. a mirror's or a test's (the releases are signed by scripts/release/make_manifest.py).
 *
 * @param[in] manifest  The exact bytes of manifest.json.
 * @param[in] seeds     The private keys to sign with.
 *
 * @return The text of manifest.json.sig.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string sign_manifest(std::string_view manifest, std::span<const Ed25519Seed> seeds);

//=============================================================================================================
/**
 * @param[in] sha256      An archive's SHA-256 as hex.
 * @param[in] signature   The archive's base64 signature (ComponentArchive::signature).
 * @param[in] keys        The trusted keys.
 *
 * @return Whether a trusted key signed the 32 bytes of @p sha256.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT bool verify_archive_signature(std::string_view sha256, std::string_view signature, std::span<const TrustedKey> keys);

} // namespace mne

#endif // ENGINE_COMPONENT_MANIFEST_H
