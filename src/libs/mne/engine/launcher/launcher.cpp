//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Launcher definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher.h"
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/running_process.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/tar_archive.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/project_links.h>
#include <mne/engine/update_check.h>
#include <mne/engine/user_settings.h>
#include <mne/ml/model_manifest.h>
#include <mne/ml/model_store.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <system_error>
#include <thread>
#include <tuple>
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

constexpr std::string_view kRecordSchema = "mne-cpp.launcher-component/1";
constexpr std::string_view kSection = "launcher";
constexpr std::chrono::milliseconds kManifestTimeout{30000};
constexpr std::chrono::milliseconds kPoll{200};

LauncherError launcher_error(std::string code, std::string message, std::string hint = {}, JSONObject details = {})
{
    return LauncherError{.code = std::move(code), .message = std::move(message), .hint = std::move(hint), .details = std::move(details)};
}

std::unexpected<LauncherError> refuse(std::string code, std::string message, std::string hint = {}, JSONObject details = {})
{
    return std::unexpected(launcher_error(std::move(code), std::move(message), std::move(hint), std::move(details)));
}

std::filesystem::path model_root(const InstallLayout& layout)
{
    return layout.state == InstallLayout::for_scope(InstallScope::User).state ? ModelStore::defaultRoot() : layout.state / "models";
}

bool ubm_size(std::string_view size)
{
    return size == "xtiny" || size == "tiny" || size == "small" || size == "base";
}

bool lower_hex(std::string_view value, std::size_t length)
{
    return value.size() == length && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

constexpr std::string_view kUBMLicence = "CC-BY-NC-4.0";
constexpr std::string_view kUBMLicenceUrl = "https://creativecommons.org/licenses/by-nc/4.0/";
constexpr std::string_view kUBMNotice = "Universal Brain Model by Meta FAIR. Noncommercial use only. Retain attribution and indicate changes. The checkpoint requires conversion before inference.";

std::string now_iso()
{
    return format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
}

std::string percent_decoded(std::string_view text)
{
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        const char lower = static_cast<char>(c | 0x20);
        return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
    };
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
            out.push_back(static_cast<char>((digit(text[i + 1]) * 16) + digit(text[i + 2])));
            i += 2;
            continue;
        }
        out.push_back(text[i]);
    }
    return out;
}

/** @return The local file a URL names (file:// or a path), or nothing for a remote URL. */
std::optional<std::filesystem::path> local_path_of(std::string_view url)
{
    constexpr std::string_view kFile = "file://";
    if (url.starts_with(kFile)) {
        std::string_view rest = url.substr(kFile.size());
        // file:///C:/x on Windows
        if (rest.size() > 3 && rest[0] == '/' && rest[2] == ':') {
            rest.remove_prefix(1);
        }
        return path_from_utf8(percent_decoded(rest));
    }
    if (url.find("://") != std::string_view::npos) {
        return std::nullopt;
    }
    return path_from_utf8(url);
}

std::uint64_t size_of(const std::filesystem::path& file)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    return ec ? 0 : static_cast<std::uint64_t>(size);
}

Expected<std::string> sha256_of_file(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::Io, "cannot read {}", utf8_from_path(file));
    }
    SHA256 hash;
    std::vector<char> buffer(1 << 20);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got > 0) {
            hash.update(std::as_bytes(std::span(buffer.data(), got)));
        }
    }
    if (in.bad()) {
        return fail(ErrorCode::Io, "cannot read {}", utf8_from_path(file));
    }
    return to_hex(hash.digest());
}

std::uint64_t folder_size(const std::filesystem::path& folder)
{
    std::uint64_t bytes = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec) && !it->is_symlink(ec)) {
            bytes += size_of(it->path());
        }
    }
    return bytes;
}

/** @return @p path as UTF-8 with '/' between its parts on every platform. */
std::string generic_utf8(const std::filesystem::path& path)
{
    std::string text = utf8_from_path(path);
#if defined(_WIN32)
    std::ranges::replace(text, '\\', '/');
#endif
    return text;
}

std::string relative_utf8(const std::filesystem::path& file, const std::filesystem::path& root)
{
    return generic_utf8(file.lexically_relative(root));
}

/** Every file of a folder with its size and SHA-256, and every link with its target, for repair. */
Expected<JSONObject> hash_tree(const std::filesystem::path& folder, const std::function<bool()>& cancelled)
{
    JSONObject files;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (cancelled && cancelled()) {
            return fail(ErrorCode::Cancelled, "cancelled");
        }
        const std::filesystem::path& file = it->path();
        if (it->is_symlink(ec)) {
            files.insert(relative_utf8(file, folder), JSONObject{{"link", generic_utf8(std::filesystem::read_symlink(file, ec))}});
        } else if (it->is_regular_file(ec)) {
            auto digest = sha256_of_file(file);
            if (!digest) {
                return std::unexpected(digest.error());
            }
            files.insert(relative_utf8(file, folder), JSONObject{{"size", static_cast<std::int64_t>(size_of(file))}, {"sha256", *digest}});
        }
    }
    if (ec) {
        return fail(ErrorCode::Io, "cannot list {}: {}", utf8_from_path(folder), ec.message());
    }
    return files;
}

/** @return The files of @p folder that differ from @p files (missing, changed or another link). */
std::vector<std::string> damaged_files(const std::filesystem::path& folder, const JSONObject& files)
{
    std::vector<std::string> damaged;
    for (const auto& member : files) {
        const std::filesystem::path file = folder / path_from_utf8(member.key());
        const JSONValue& expected = member.value();
        std::error_code ec;
        if (expected["link"].is_string()) {
            if (!std::filesystem::is_symlink(file, ec) || generic_utf8(std::filesystem::read_symlink(file, ec)) != expected["link"].to_string()) {
                damaged.push_back(member.key());
            }
            continue;
        }
        const auto digest = sha256_of_file(file);
        if (!std::filesystem::is_regular_file(file, ec) || static_cast<std::int64_t>(size_of(file)) != expected["size"].to_integer(-1) || !digest ||
            *digest != expected["sha256"].to_string()) {
            damaged.push_back(member.key());
        }
    }
    return damaged;
}

/** Links (or copies) @p from into @p to: folders are merged, what @p to has is kept. */
Expected<void> replicate(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    const auto place = [](const std::filesystem::path& source, const std::filesystem::path& target) -> Expected<void> {
        std::error_code placeError;
        if (std::filesystem::exists(std::filesystem::symlink_status(target, placeError))) {
            return {};
        }
        std::filesystem::create_directories(target.parent_path(), placeError);
        if (std::filesystem::is_symlink(source, placeError)) {
            std::filesystem::copy_symlink(source, target, placeError);
        } else {
            std::filesystem::create_hard_link(source, target, placeError);
            if (placeError) {
                placeError.clear();
                std::filesystem::copy_file(source, target, placeError);
            }
        }
        if (placeError) {
            return fail(ErrorCode::Io, "cannot link {} to {}: {}", utf8_from_path(target), utf8_from_path(source), placeError.message());
        }
        return {};
    };
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(from, ec))) {
        return place(from, to);
    }
    std::filesystem::create_directories(to, ec);
    for (auto it = std::filesystem::recursive_directory_iterator(from, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::filesystem::path target = to / it->path().lexically_relative(from);
        if (it->is_directory(ec) && !it->is_symlink(ec)) {
            std::filesystem::create_directories(target, ec);
            continue;
        }
        if (auto placed = place(it->path(), target); !placed) {
            return placed;
        }
    }
    if (ec) {
        return fail(ErrorCode::Io, "cannot list {}: {}", utf8_from_path(from), ec.message());
    }
    return {};
}

/** @return Whether this process can create files in @p folder (created if it can). */
bool can_write(const std::filesystem::path& folder)
{
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec || !std::filesystem::is_directory(folder, ec)) {
        return false;
    }
    const std::filesystem::path probe = folder / std::format(".mne-launcher-probe-{}", current_process_id());
    {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
    }
    std::filesystem::remove(probe, ec);
    return true;
}

/** @return Whether @p path lies inside @p folder (both made absolute and normal). */
bool lies_in(const std::filesystem::path& path, const std::filesystem::path& folder)
{
    std::error_code ec;
    const std::filesystem::path p = std::filesystem::weakly_canonical(path, ec);
    const std::filesystem::path f = std::filesystem::weakly_canonical(folder, ec);
    if (f.empty()) {
        return false;
    }
    auto [fEnd, pAt] = std::ranges::mismatch(f, p);
    return fEnd == f.end() || (std::next(fEnd) == f.end() && fEnd->empty());
}

/** Points the link "current" of a component folder at a version (macOS, Linux; Windows has the record only). */
void point_current([[maybe_unused]] const std::filesystem::path& component_dir, [[maybe_unused]] const std::string& version)
{
#if !defined(_WIN32)
    std::error_code ec;
    const std::filesystem::path link = component_dir / "current";
    if (version.empty()) {
        std::filesystem::remove(link, ec);
        return;
    }
    const std::filesystem::path temporary = component_dir / ".current.tmp";
    std::filesystem::remove(temporary, ec);
    std::filesystem::create_directory_symlink(path_from_utf8(version), temporary, ec);
    if (!ec) {
        // rename() replaces the old link at once
        std::filesystem::rename(temporary, link, ec);
    }
#endif
}

std::filesystem::path files_list(const std::filesystem::path& component_dir, std::string_view version)
{
    return component_dir / path_from_utf8(std::format("files-{}.json", version));
}

/** Removes the version folders a record no longer names, and leftovers of operations that did not end. */
void prune(const std::filesystem::path& component_dir, InstalledComponent& record)
{
    const std::set<std::string> keep{record.current, record.previous, record.staged};
    std::erase_if(record.versions, [&keep](const InstalledVersion& v) { return !keep.contains(v.version); });
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(component_dir, ec)) {
        const std::string name = utf8_from_path(entry.path().filename());
        if (entry.is_symlink(ec) || name == "current" || name == "component.json") {
            continue;
        }
        if (entry.is_directory(ec)) {
            if (name.starts_with(".staging-") || name.starts_with(".old-") || !keep.contains(name)) {
                std::filesystem::remove_all(entry.path(), ec);
            }
        } else if (name.starts_with("files-") && name.ends_with(".json")) {
            const std::string version = name.substr(6, name.size() - 11);
            if (!keep.contains(version)) {
                std::filesystem::remove(entry.path(), ec);
            }
        }
    }
}

std::optional<InstalledComponent> read_record(const std::filesystem::path& file)
{
    const JSONObject json = read_settings_object(file);
    return json.empty() ? std::nullopt : InstalledComponent::from_json(json);
}

LauncherExpected<void> write_record(const std::filesystem::path& file, const InstalledComponent& record)
{
    if (auto written = write_json_object_file(file, record.to_json()); !written) {
        return refuse("failed", std::format("cannot write {}: {}", utf8_from_path(file), written.error().what()));
    }
    return {};
}

/** A lock folder in the person's state folder: one launcher changes components at a time. */
class OperationLock
{
public:
    static LauncherExpected<OperationLock> take(const std::filesystem::path& folder)
    {
        std::error_code ec;
        std::filesystem::create_directories(folder.parent_path(), ec);
        if (!std::filesystem::is_directory(folder.parent_path(), ec)) {
            return refuse("failed", std::format("cannot write the launcher's records in {}", utf8_from_path(folder.parent_path())),
                          "The person's folder of MNE Launcher must be writable; choose another with mne_launcher --root.");
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (std::filesystem::create_directory(folder, ec)) {
                std::ignore = write_text_file(folder / "pid", std::to_string(current_process_id()));
                return OperationLock(folder);
            }
            const std::optional<int> pid = to_int(trimmed(read_text_file(folder / "pid").value_or("")));
            if (pid && *pid != current_process_id() && process_running(*pid)) {
                return refuse("busy", std::format("another MNE Launcher (pid {}) is changing components", *pid), "Wait until it is done and try again.");
            }
            // Left by a launcher that ended without cleaning up
            std::filesystem::remove_all(folder, ec);
        }
        return refuse("busy", std::format("cannot take the lock {}", utf8_from_path(folder)));
    }

    OperationLock(OperationLock&& other) noexcept
    : m_folder(std::exchange(other.m_folder, {}))
    {
    }

    OperationLock& operator=(OperationLock&&) = delete;
    OperationLock(const OperationLock&) = delete;
    OperationLock& operator=(const OperationLock&) = delete;

    ~OperationLock()
    {
        if (!m_folder.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(m_folder, ec);
        }
    }

private:
    explicit OperationLock(std::filesystem::path folder)
    : m_folder(std::move(folder))
    {
    }

    std::filesystem::path m_folder;
};

LauncherError from_error(const Error& error, std::string code)
{
    if (error.code == ErrorCode::Cancelled) {
        return launcher_error("cancelled", error.what(), "Starting again resumes the download.");
    }
    return launcher_error(std::move(code), error.what());
}

std::vector<std::filesystem::path> known_discovery_roots()
{
    const auto variable = [](const char* name) -> std::filesystem::path {
        const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
        return value != nullptr && *value != '\0' ? path_from_utf8(value) : std::filesystem::path();
    };
    std::vector<std::filesystem::path> roots;
#if defined(_WIN32)
    const std::filesystem::path programFiles = variable("ProgramFiles");
    const std::filesystem::path profile = variable("USERPROFILE");
    const std::filesystem::path local = variable("LOCALAPPDATA");
    if (!programFiles.empty()) {
        roots.push_back(programFiles / "MNE-CPP");
    }
    if (!profile.empty()) {
        roots.push_back(profile / "MNE-CPP");
    }
    if (!local.empty()) {
        roots.push_back(local / "Programs" / "MNE-CPP");
    }
#elif defined(__APPLE__)
    const std::filesystem::path home = variable("HOME");
    roots.emplace_back("/Applications/MNE-CPP");
    if (!home.empty()) {
        roots.push_back(home / "MNE-CPP");
    }
    roots.emplace_back("/Applications");
    if (!home.empty()) {
        roots.push_back(home / "Applications");
    }
#else
    const std::filesystem::path home = variable("HOME");
    roots.emplace_back("/opt/mne-cpp");
    roots.emplace_back("/usr/local");
    roots.emplace_back("/usr");
    if (!home.empty()) {
        roots.push_back(home / "MNE-CPP");
        roots.push_back(home / ".local");
        roots.push_back(home / "Applications");
        roots.push_back(home / ".local" / "bin");
    }
    if (const std::filesystem::path appImage = variable("APPIMAGE"); !appImage.empty()) {
        roots.push_back(appImage);
    }
#endif
    return roots;
}

/** The version of an app bundle (CFBundleShortVersionString of its Info.plist), or "unknown". */
std::string bundle_version(const std::filesystem::path& bundle)
{
    const std::string plist = read_text_file(bundle / "Contents" / "Info.plist").value_or("");
    const std::size_t key = plist.find("<key>CFBundleShortVersionString</key>");
    const std::size_t open = key == std::string::npos ? std::string::npos : plist.find("<string>", key);
    const std::size_t close = open == std::string::npos ? std::string::npos : plist.find("</string>", open);
    if (close == std::string::npos) {
        return "unknown";
    }
    return std::string(trimmed(std::string_view(plist).substr(open + 8, close - open - 8)));
}

/** The version in an AppImage's name, e.g. MNE-CPP-3.0.0-x86_64.AppImage, or "unknown". */
std::string appimage_version(const std::string& name)
{
    for (std::size_t i = 0; i < name.size(); ++i) {
        std::size_t end = i;
        int dots = 0;
        while (end < name.size() && ((name[end] >= '0' && name[end] <= '9') || name[end] == '.')) {
            dots += name[end] == '.' ? 1 : 0;
            ++end;
        }
        if (dots >= 2 && end > i && name[i] != '.') {
            return name.substr(i, end - i - (name[end - 1] == '.' ? 1 : 0));
        }
        i = end > i ? end : i;
    }
    return "unknown";
}

std::string program_file(std::string_view executable)
{
#if defined(_WIN32)
    return std::string(executable) + ".exe";
#else
    return std::string(executable);
#endif
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS LauncherError, InstalledComponent
//=============================================================================================================

JSONObject LauncherError::to_json() const
{
    return JSONObject{{"code", code}, {"message", message}, {"hint", hint}, {"details", details}};
}

//=============================================================================================================

bool InstalledComponent::managed() const noexcept
{
    return origin == "launcher";
}

//=============================================================================================================

const InstalledVersion* InstalledComponent::find_version(std::string_view version) const
{
    const auto found = std::ranges::find(versions, version, &InstalledVersion::version);
    return found == versions.end() ? nullptr : &*found;
}

//=============================================================================================================

JSONObject InstalledComponent::to_json() const
{
    JSONArray versionList;
    for (const InstalledVersion& v : versions) {
        JSONArray dependencyList;
        for (const ComponentDependency& dependency : v.dependencies) {
            dependencyList.append(JSONObject{{"id", dependency.id}, {"version", dependency.version}});
        }
        versionList.append(JSONObject{{"version", v.version},
                                      {"installed_at", v.installed_at},
                                      {"sha256", v.sha256},
                                      {"size", static_cast<std::int64_t>(v.size)},
                                      {"url", v.url},
                                      {"dependencies", dependencyList}});
    }
    return JSONObject{{"schema", std::string(kRecordSchema)},
                      {"id", id},
                      {"name", name},
                      {"kind", std::string(component_kind_name(kind))},
                      {"scope", std::string(install_scope_name(scope))},
                      {"origin", origin},
                      {"channel", channel},
                      {"current", current},
                      {"previous", previous},
                      {"staged", staged},
                      {"versions", versionList},
                      {"executables", JSONArray::from_string_list(executables)},
                      {"exports", JSONArray::from_string_list(exports)},
                      {"location", utf8_from_path(location)}};
}

//=============================================================================================================

std::optional<InstalledComponent> InstalledComponent::from_json(const JSONObject& json)
{
    if (json["schema"].to_string() != kRecordSchema || json["id"].to_string().empty()) {
        return std::nullopt;
    }
    InstalledComponent component;
    component.id = json["id"].to_std_string();
    component.name = json["name"].to_std_string();
    component.kind = parse_component_kind(json["kind"].to_string()).value_or(ComponentKind::Tool);
    component.scope = parse_install_scope(json["scope"].to_string()).value_or(InstallScope::User);
    component.origin = json["origin"].to_std_string();
    component.channel = json["channel"].to_std_string();
    component.current = json["current"].to_std_string();
    component.previous = json["previous"].to_std_string();
    component.staged = json["staged"].to_std_string();
    component.executables = json["executables"].to_array().to_string_list();
    component.exports = json["exports"].to_array().to_string_list();
    component.location = path_from_utf8(json["location"].to_string());
    for (const JSONValue& v : json["versions"].to_array()) {
        InstalledVersion version{.version = v["version"].to_std_string(),
                                 .installed_at = v["installed_at"].to_std_string(),
                                 .sha256 = v["sha256"].to_std_string(),
                                 .size = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v["size"].to_integer())),
                                 .url = v["url"].to_std_string(),
                                 .dependencies = {}};
        for (const JSONValue& dependency : v["dependencies"].to_array()) {
            version.dependencies.push_back(ComponentDependency{.id = dependency["id"].to_std_string(), .version = dependency["version"].to_std_string()});
        }
        component.versions.push_back(std::move(version));
    }
    return component;
}

//=============================================================================================================
// DEFINE MEMBER METHODS Launcher
//=============================================================================================================

Launcher::Launcher(Options options)
: m_options(std::move(options))
{
    if (m_options.settings_file.empty()) {
        m_options.settings_file = user_settings_file();
    }
    if (m_options.policy_files.empty() && m_options.use_policy_files) {
        m_options.policy_files = policy_files();
    }
    if (!m_options.use_policy_files) {
        m_options.policy_files.clear();
    }
    if (m_options.platform.empty()) {
        m_options.platform = std::string(launcher_platform());
    }
    if (m_options.architecture.empty()) {
        m_options.architecture = launcher_architecture();
    }
    if (m_options.launcher_version.empty()) {
        m_options.launcher_version = MNE_CPP_VERSION;
    }
    m_textFetcher = [agent = "MNE-Launcher/" + m_options.launcher_version](const std::string& url, std::chrono::milliseconds timeout,
                                                                           const std::function<bool()>& cancelled) -> Expected<std::string> {
        if (const std::optional<std::filesystem::path> file = local_path_of(url)) {
            if (std::error_code ec; !std::filesystem::is_regular_file(*file, ec)) {
                return fail(ErrorCode::NotFound, "{} is not there", utf8_from_path(*file));
            }
            return read_text_file(*file);
        }
        return UpdateChecker::curl_fetcher(agent)(url, timeout, cancelled);
    };
    m_fileFetcher = [](const std::string& url, const std::filesystem::path& part, const std::function<void(std::uint64_t)>& progress,
                       const std::function<bool()>& cancelled) -> Expected<void> {
        if (const std::optional<std::filesystem::path> file = local_path_of(url)) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(*file, ec)) {
                return fail(ErrorCode::NotFound, "{} is not there", utf8_from_path(*file));
            }
            std::filesystem::copy_file(*file, part, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                return fail(ErrorCode::Io, "cannot copy {}: {}", utf8_from_path(*file), ec.message());
            }
            if (progress) {
                progress(size_of(part));
            }
            return {};
        }
        // curl resumes a part that is there; a server that cannot resume (exit code 33) sends it again
        const auto run = [&](bool resume) {
            std::vector<std::string> args{"--disable", "--fail", "--location", "--silent", "--show-error", "--retry", "2", "--proto", url.starts_with("https://") ? "=https" : "=https,http", "--output", utf8_from_path(part)};
            if (resume) {
                args.insert(args.end(), {"--continue-at", "-"});
            }
            args.push_back(url);
            ProcessOptions process;
            process.cancelled = [&]() {
                if (progress) {
                    progress(size_of(part));
                }
                return cancelled && cancelled();
            };
            return run_process("curl", args, process);
        };
        ProcessResult result = run(size_of(part) > 0);
        constexpr int kRangeNotSupported = 33;
        if (result.started && !result.cancelled && result.exit_code == kRangeNotSupported) {
            std::error_code ec;
            std::filesystem::remove(part, ec);
            result = run(false);
        }
        if (!result.started) {
            return fail(ErrorCode::Unsupported, "cannot run curl to download {} ({})", url, result.error);
        }
        if (result.cancelled) {
            return fail(ErrorCode::Cancelled, "the download of {} was cancelled", url);
        }
        if (!result.ok()) {
            return std::unexpected(transfer_error(url, result.exit_code, result.std_err));
        }
        if (progress) {
            progress(size_of(part));
        }
        return {};
    };
    m_lockout = acquisition_lockout;
}

//=============================================================================================================

void Launcher::set_text_fetcher(TextFetcher fetcher)
{
    m_textFetcher = std::move(fetcher);
}

//=============================================================================================================

void Launcher::set_file_fetcher(FileFetcher fetcher)
{
    m_fileFetcher = std::move(fetcher);
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::latest_ubm(std::string_view size, const LauncherTask& task) const
{
    if (!ubm_size(size)) {
        return refuse("invalid_argument", "Unknown UBM size", "Choose xtiny, tiny, small or base.");
    }
    const auto repo = std::format("facebook/universal-brain-{}", size);
    const auto metadata = m_textFetcher("https://huggingface.co/api/models/" + repo + "?blobs=true", kManifestTimeout, task.cancelled);
    if (!metadata) {
        return refuse(metadata.error().code == ErrorCode::Cancelled ? "cancelled" : "manifest_unavailable", metadata.error().what(), "Check access to huggingface.co and try again.");
    }
    const auto info = JSONDocument::from_json(*metadata).object();
    const auto revision = info["sha"].to_std_string();
    if (info["id"].to_string() != repo || !lower_hex(revision, 40) || info["cardData"]["license"].to_string() != "cc-by-nc-4.0" ||
        !info["gated"].is_bool() || info["gated"].to_bool() || info["disabled"].to_bool() || info["private"].to_bool()) {
        return refuse("manifest_invalid", "UBM repository, access or licence changed", "Review Meta FAIR's model card before downloading.");
    }
    std::int64_t bytes = 0, configBytes = 0;
    std::string digest;
    for (const auto& file : info["siblings"].to_array()) {
        if (file["rfilename"].to_string() == "model.safetensors") {
            if (bytes != 0 || !file["size"].is_integer() || file["size"].to_integer() <= 0 || file["size"] != file["lfs"]["size"]) {
                return refuse("manifest_invalid", "Ambiguous UBM checkpoint size");
            }
            bytes = file["size"].to_integer();
            digest = file["lfs"]["sha256"].to_std_string();
        } else if (file["rfilename"].to_string() == "config.json") {
            if (configBytes != 0 || !file["size"].is_integer() || file["size"].to_integer() <= 0) {
                return refuse("manifest_invalid", "Ambiguous UBM configuration size");
            }
            configBytes = file["size"].to_integer();
        }
    }
    if (!lower_hex(digest, 64) || bytes <= 0 || configBytes <= 0 || configBytes > 1024 * 1024) {
        return refuse("manifest_invalid", "Missing UBM configuration, checkpoint or SHA-256", "Check the model files on Hugging Face.");
    }
    // The configuration is public metadata. Resolve it at the same immutable revision as the weights.
    const auto source = "https://huggingface.co/" + repo;
    const auto config = m_textFetcher(source + "/resolve/" + revision + "/config.json", kManifestTimeout, task.cancelled);
    if (!config) {
        return refuse(config.error().code == ErrorCode::Cancelled ? "cancelled" : "manifest_unavailable", config.error().what());
    }
    if (std::ssize(*config) != configBytes || JSONDocument::from_json(*config).object().empty()) {
        return refuse("manifest_invalid", "Incomplete or invalid UBM configuration");
    }
    return JSONObject{{"model_id", std::format("universal-brain-{}-{}", size, revision)}, {"size", size}, {"revision", revision}, {"source", source + "/tree/" + revision}, {"bytes", bytes}, {"sha256", digest}, {"config_bytes", configBytes}, {"config_sha256", to_hex(SHA256::hash(*config))}, {"licence", kUBMLicence}, {"licence_url", kUBMLicenceUrl}, {"notice", kUBMNotice}};
}

//=============================================================================================================

JSONArray Launcher::local_ubm() const
{
    JSONArray rows;
    constexpr std::string_view prefix = "universal-brain-";
    for (const auto& model : ModelStore(model_root(m_options.user_layout)).list()) {
        const std::string_view id = model.id;
        if (!id.starts_with(prefix)) {
            continue;
        }
        const auto separator = id.find('-', prefix.size());
        if (separator == std::string_view::npos) {
            continue;
        }
        const auto size = id.substr(prefix.size(), separator - prefix.size());
        const auto revision = id.substr(separator + 1);
        if (!ubm_size(size) || !lower_hex(revision, 40)) {
            continue;
        }
        const auto intact = [&](const InstalledFile& file) {
            const auto path = model.folder / path_from_utf8(file.file);
            std::error_code ec;
            return file.bytes > 0 && lower_hex(file.sha256, 64) && std::filesystem::is_regular_file(path, ec) && size_of(path) == file.bytes && sha256_of_file(path).value_or("") == file.sha256;
        };
        const auto weights = std::ranges::find(model.files, "model.safetensors", &InstalledFile::file);
        const auto config = std::ranges::find(model.files, "config.json", &InstalledFile::file);
        const bool complete = weights != model.files.end() && config != model.files.end();
        const bool verified = complete && model.bundle == "universal-brain" && model.version == revision && model.licence.id == kUBMLicence && intact(*config) && intact(*weights);
        const auto state = !complete ? "incomplete" : (verified ? "verified" : "damaged");
        rows.append(JSONObject{{"size", size}, {"revision", revision}, {"folder", utf8_from_path(model.folder)}, {"status", state}, {"partial_bytes", static_cast<std::int64_t>(model.partial_bytes)}});
    }
    return rows;
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::install_ubm(const JSONObject& release, const HumanConsent& consent, const LauncherTask& task)
{
    const auto size = release["size"].to_string();
    const auto revision = release["revision"].to_string();
    const auto id = std::format("universal-brain-{}-{}", size, revision);
    const auto source = std::format("https://huggingface.co/facebook/universal-brain-{}", size);
    if (!ubm_size(size) || !lower_hex(revision, 40) || release["model_id"].to_string() != id || release["licence"].to_string() != kUBMLicence ||
        release["source"].to_string() != source + "/tree/" + std::string(revision) || !lower_hex(release["sha256"].to_string(), 64) ||
        !lower_hex(release["config_sha256"].to_string(), 64) || release["bytes"].to_integer() <= 0 || release["config_bytes"].to_integer() <= 0) {
        return refuse("manifest_invalid", "Invalid UBM download details", "Check the latest model again.");
    }
    if (UnattendedScope::active() || consent.modelId() != id || consent.licenceId() != kUBMLicence) {
        return refuse("licence_not_accepted", "This UBM revision needs the person's agreement", "Review the licence in MNE Launcher.");
    }
    if (task.cancelled && task.cancelled()) {
        return refuse("cancelled", "UBM download cancelled");
    }
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    if (auto free = wait_until_free({}, task); !free) {
        return std::unexpected(free.error());
    }
    ModelManifest bundle;
    bundle.id = "universal-brain";
    bundle.title = "Universal Brain Model";
    bundle.version = revision;
    bundle.publisher = "Meta FAIR";
    bundle.homepage = source;
    bundle.licence = {std::string(kUBMLicence), std::string(kUBMLicenceUrl), std::string(kUBMNotice), true, true};
    auto& model = bundle.models.emplace_back();
    model.id = id;
    model.title = std::format("Universal Brain Model {}", size);
    model.task = "checkpoint";
    const auto add = [&](const char* file, const char* format, const char* length, const char* hash) {
        auto& item = model.variants.emplace_back();
        item.file = file;
        item.format = format;
        item.urls = {source + "/resolve/" + bundle.version + "/" + file};
        item.bytes = static_cast<std::uint64_t>(release[length].to_integer());
        item.sha256 = release[hash].to_std_string();
        item.published = true;
    };
    add("config.json", "json", "config_bytes", "config_sha256");
    add("model.safetensors", "safetensors", "bytes", "sha256");
    ModelStore store(model_root(m_options.user_layout));
    if (!store.licenceAccepted(bundle, id)) {
        if (auto accepted = store.acceptLicence(bundle, id, consent); !accepted) {
            return refuse("licence_not_accepted", accepted.error().what());
        }
    }
    store.setFetcher([this](const std::string& url, const std::filesystem::path& part, const InstallOptions& options) {
        return m_fileFetcher(url, part, [&](std::uint64_t done) { options.progress({utf8_from_path(part.stem()), done, std::nullopt}); }, options.cancelled);
    });
    for (const auto& item : model.variants) {
        InstallOptions options;
        options.cancelled = task.cancelled;
        options.progress = [&](const InstallProgress& at) {
            if (task.progress) {
                task.progress({id, "download", at.done, *item.bytes, item.file});
            }
        };
        if (auto installed = store.install(bundle, id, item.file, options); !installed) {
            const auto code = installed.error().code;
            return refuse(code == ErrorCode::Cancelled ? "cancelled" : code == ErrorCode::Format ? "checksum_mismatch"
                                                                                                 : "download_failed",
                          installed.error().what(), "Check the network and free space, then resume the download.");
        }
    }
    auto result = release;
    result.insert("folder", utf8_from_path(store.root() / path_from_utf8(id)));
    return result;
}

//=============================================================================================================

void Launcher::set_lockout(Lockout lockout)
{
    m_lockout = std::move(lockout);
}

//=============================================================================================================

void Launcher::set_elevation(Elevation elevation)
{
    m_elevation = std::move(elevation);
}

//=============================================================================================================

LauncherChannel Launcher::channel() const
{
    if (const auto pinned = read_policy(m_options.policy_files, kSection, "channel")) {
        if (const auto parsed = parse_launcher_channel(pinned->value.to_string())) {
            return *parsed;
        }
    }
    if (m_options.channel) {
        return *m_options.channel;
    }
    if (const auto chosen = read_setting(m_options.settings_file, kSection, "channel")) {
        if (const auto parsed = parse_launcher_channel(chosen->to_string())) {
            return *parsed;
        }
    }
    return LauncherChannel::Stable;
}

//=============================================================================================================

bool Launcher::channel_managed() const
{
    const auto pinned = read_policy(m_options.policy_files, kSection, "channel");
    return pinned && parse_launcher_channel(pinned->value.to_string()).has_value();
}

//=============================================================================================================

LauncherExpected<void> Launcher::set_channel(LauncherChannel chosen)
{
    if (channel_managed()) {
        return refuse("managed", "the administrator's policy decides the channel", "An administrator changes launcher.channel in the policy file.");
    }
    if (auto written = write_setting(m_options.settings_file, kSection, "channel", JSONValue(std::string(launcher_channel_name(chosen)))); !written) {
        return refuse("failed", written.error().what());
    }
    m_options.channel.reset();
    m_manifest.reset();
    return {};
}

//=============================================================================================================

InstallScope Launcher::default_scope() const
{
    if (const auto chosen = read_setting(m_options.settings_file, kSection, "scope")) {
        return parse_install_scope(chosen->to_string()).value_or(InstallScope::User);
    }
    return InstallScope::User;
}

//=============================================================================================================

LauncherExpected<void> Launcher::set_default_scope(InstallScope chosen)
{
    if (auto written = write_setting(m_options.settings_file, kSection, "scope", JSONValue(std::string(install_scope_name(chosen)))); !written) {
        return refuse("failed", written.error().what());
    }
    return {};
}

//=============================================================================================================

std::string Launcher::manifest_url() const
{
    if (!m_options.manifest_url.empty()) {
        return channel_manifest_url(channel(), m_options.manifest_url);
    }
    const auto mirror = read_policy(m_options.policy_files, kSection, "manifest_url");
    return channel_manifest_url(channel(), mirror ? mirror->value.to_string() : std::string_view());
}

//=============================================================================================================

std::vector<TrustedKey> Launcher::trusted_keys() const
{
    std::vector<TrustedKey> keys = launcher_pinned_keys();
    for (const std::filesystem::path& file : m_options.policy_files) {
        const std::optional<JSONValue> listed = read_setting(file, kSection, "trusted_keys");
        if (!listed) {
            continue;
        }
        for (const JSONValue& hex : listed->to_array()) {
            if (std::optional<TrustedKey> key = trusted_key_from_hex(hex.to_string(), utf8_from_path(file))) {
                keys.push_back(std::move(*key));
            }
        }
    }
    keys.insert(keys.end(), m_options.trusted_keys.begin(), m_options.trusted_keys.end());
    return keys;
}

//=============================================================================================================

const InstallLayout& Launcher::layout(InstallScope scope) const noexcept
{
    return scope == InstallScope::AllUsers ? m_options.system_layout : m_options.user_layout;
}

//=============================================================================================================

std::optional<ComponentManifest> Launcher::cached_manifest() const
{
    const std::filesystem::path file = m_options.user_layout.state / "manifests" / (std::string(launcher_channel_name(channel())) + ".json");
    const JSONObject cached = read_settings_object(file);
    if (cached.empty()) {
        return std::nullopt;
    }
    const std::vector<TrustedKey> keys = trusted_keys();
    if (!verify_manifest_signature(cached["manifest"].to_string(), cached["signature"].to_string(), keys)) {
        return std::nullopt;
    }
    auto parsed = ComponentManifest::parse(cached["manifest"].to_string(), cached["url"].to_string());
    return parsed ? std::optional<ComponentManifest>(std::move(*parsed)) : std::nullopt;
}

//=============================================================================================================

LauncherExpected<const ComponentManifest*> Launcher::manifest(bool refresh, const LauncherTask& task)
{
    if (m_manifest && !refresh) {
        return &*m_manifest;
    }
    const std::string url = manifest_url();
    const std::filesystem::path cacheFile = m_options.user_layout.state / "manifests" / (std::string(launcher_channel_name(channel())) + ".json");
    std::optional<ComponentManifest> cached = cached_manifest();

    auto text = m_textFetcher(url, kManifestTimeout, task.cancelled);
    Expected<std::string> signature = text ? m_textFetcher(url + ".sig", kManifestTimeout, task.cancelled) : Expected<std::string>(std::unexpected(text.error()));
    if (!text || !signature) {
        const Error& why = !text ? text.error() : signature.error();
        if (why.code == ErrorCode::Cancelled) {
            return std::unexpected(from_error(why, "cancelled"));
        }
        // A channel that is not published is no network failure (LA-001)
        const std::string_view name = launcher_channel_name(channel());
        const bool unpublished = why.code == ErrorCode::NotFound;
        LauncherError failure = unpublished ? launcher_error("manifest_unavailable", std::format("the {} channel has no catalog at {}", name, url),
                                                             "Choose another channel, or give a mirror or a local copy of the catalog (mne_launcher --manifest).",
                                                             JSONObject{{"reason", "not_published"}, {"url", url}, {"channel", std::string(name)}, {"cause", why.what()}})
                                            : launcher_error("manifest_unavailable", std::format("the catalog of the {} channel cannot be read: {}", name, why.what()),
                                                             "Check the network connection and try again, or give a mirror or a local copy with --manifest.",
                                                             JSONObject{{"reason", "unreachable"}, {"url", url}, {"channel", std::string(name)}, {"cause", why.what()}});
        if (cached) {
            // Offline: the last verified manifest, and why the channel's was not read
            failure.hint = "The catalog verified on " + cached->published + " is shown. " + failure.hint;
            m_fetchError = std::move(failure);
            m_manifest = std::move(cached);
            return &*m_manifest;
        }
        return std::unexpected(std::move(failure));
    }
    const std::vector<TrustedKey> keys = trusted_keys();
    const auto signer = verify_manifest_signature(*text, *signature, keys);
    if (!signer) {
        return refuse("signature_invalid", std::format("the manifest {} is not signed by a trusted key: {}", url, signer.error().what()),
                      "Nothing was installed. Use MNE-CPP's manifest, or a mirror whose key the administrator's policy trusts (launcher.trusted_keys).");
    }
    auto parsed = ComponentManifest::parse(*text, url);
    if (!parsed) {
        return refuse("manifest_invalid", parsed.error().what());
    }
    if (parsed->channel != channel()) {
        return refuse("manifest_invalid", std::format("the manifest {} is of the channel {}, not {}", url, launcher_channel_name(parsed->channel), launcher_channel_name(channel())));
    }
    if (cached && parsed->serial < cached->serial) {
        return refuse("stale_manifest", std::format("the manifest {} has the serial {}, older than the {} verified before", url, parsed->serial, cached->serial),
                      "An old manifest was served again; try again later or report the mirror.", JSONObject{{"serial", parsed->serial}, {"verified_serial", cached->serial}});
    }
    std::ignore = write_json_object_file(cacheFile, JSONObject{{"url", url}, {"manifest", *text}, {"signature", *signature}, {"signed_by", signer->id}});
    m_fetchError.reset();
    m_manifest = std::move(*parsed);
    return &*m_manifest;
}

//=============================================================================================================

std::vector<InstalledComponent> Launcher::installed() const
{
    std::map<std::string, InstalledComponent> found;
    std::error_code ec;
    for (const InstallScope scope : {InstallScope::User, InstallScope::AllUsers}) {
        const InstallLayout& l = layout(scope);
        if (scope == InstallScope::AllUsers && l.components == m_options.user_layout.components) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(l.components, ec)) {
            std::optional<InstalledComponent> record = read_record(entry.path() / "component.json");
            if (!record || !record->managed() || found.contains(record->id)) {
                continue;
            }
            record->scope = scope;
            record->location = l.version_dir(record->id, record->current);
            found.emplace(record->id, std::move(*record));
        }
    }
    for (const auto& entry : std::filesystem::directory_iterator(m_options.user_layout.state / "adopted", ec)) {
        std::optional<InstalledComponent> record = read_record(entry.path());
        if (record && !found.contains(record->id)) {
            found.emplace(record->id, std::move(*record));
        }
    }
    std::vector<InstalledComponent> out;
    for (auto& [id, component] : found) {
        out.push_back(std::move(component));
    }
    return out;
}

//=============================================================================================================

std::optional<InstalledComponent> Launcher::find_installed(std::string_view id) const
{
    for (InstalledComponent& component : installed()) {
        if (component.id == id) {
            return std::move(component);
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::vector<InstalledComponent> Launcher::discover()
{
    std::optional<ComponentManifest> fallback;
    const ComponentManifest* catalog = m_manifest ? &*m_manifest : nullptr;
    if (catalog == nullptr) {
        fallback = cached_manifest();
        catalog = fallback ? &*fallback : nullptr;
    }
    const std::filesystem::path adoptedDir = m_options.user_layout.state / "adopted";
    if (catalog == nullptr) {
        return {};
    }
    std::set<std::string> managed;
    for (const InstalledComponent& component : installed()) {
        if (component.managed()) {
            managed.insert(component.id);
        }
    }
    std::map<std::string, InstalledComponent> found;
    const auto adopt = [&](const LauncherComponent& component, std::string origin, std::string version, const std::filesystem::path& location) {
        if (managed.contains(component.id) || found.contains(component.id)) {
            return;
        }
        InstalledComponent adopted;
        adopted.id = component.id;
        adopted.name = component.name;
        adopted.kind = component.kind;
        adopted.scope = InstallScope::User;
        adopted.origin = std::move(origin);
        adopted.current = std::move(version);
        adopted.executables = component.executables;
        adopted.location = location;
        found.emplace(component.id, std::move(adopted));
    };
    const auto adopt_appimage = [&](const std::filesystem::path& file) {
        for (const LauncherComponent& component : catalog->components) {
            if (component.suite && (component.kind == ComponentKind::Application || component.kind == ComponentKind::Tool || component.kind == ComponentKind::Runtime)) {
                adopt(component, "appimage", appimage_version(utf8_from_path(file.filename())), file);
            }
        }
    };
    const auto is_appimage = [](const std::filesystem::path& file) {
        const std::string name = to_lower(utf8_from_path(file.filename()));
        return name.ends_with(".appimage") && name.find("mne") != std::string::npos;
    };

    std::error_code ec;
    for (const std::filesystem::path& root : m_options.discovery_roots.value_or(known_discovery_roots())) {
        if (std::filesystem::is_regular_file(root, ec)) {
            if (is_appimage(root)) {
                adopt_appimage(root);
            }
            continue;
        }
        if (!std::filesystem::is_directory(root, ec)) {
            continue;
        }
        if (std::filesystem::is_directory(root / "bin", ec)) {
            // A suite: the installer, a .deb or .rpm (installation.json says which), or an archive unpacked by hand
            const JSONObject description = read_settings_object(root / "resources" / "installation.json");
            const std::string origin = description["kind"].to_string().empty() ? std::string("portable") : description["kind"].to_std_string();
            const std::string version = description["version"].to_string().empty() ? std::string("unknown") : description["version"].to_std_string();
            for (const LauncherComponent& component : catalog->components) {
                const bool present = std::ranges::any_of(component.executables, [&](const std::string& executable) {
                    std::error_code lookError;
                    return std::filesystem::exists(root / "bin" / program_file(executable), lookError) ||
                        std::filesystem::is_directory(root / "bin" / (executable + ".app"), lookError);
                });
                if (present) {
                    adopt(component, origin, version, root);
                }
            }
            continue;
        }
        // A folder of app bundles (/Applications) or of AppImages
        for (const LauncherComponent& component : catalog->components) {
            for (const std::string& executable : component.executables) {
                if (const std::filesystem::path bundle = root / (executable + ".app"); std::filesystem::is_directory(bundle, ec)) {
                    adopt(component, "bundle", bundle_version(bundle), bundle);
                }
            }
        }
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (entry.is_regular_file(ec) && is_appimage(entry.path())) {
                adopt_appimage(entry.path());
            }
        }
    }

    // The records: new adoptions written, those whose copy is gone (or that the launcher manages now) forgotten
    for (const auto& entry : std::filesystem::directory_iterator(adoptedDir, ec)) {
        const std::string id = utf8_from_path(entry.path().stem());
        if (!found.contains(id)) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
    std::vector<InstalledComponent> out;
    for (auto& [id, component] : found) {
        std::ignore = write_json_object_file(adoptedDir / (id + ".json"), component.to_json());
        out.push_back(std::move(component));
    }
    return out;
}

//=============================================================================================================

std::vector<std::string> Launcher::running_programs(const InstalledComponent& component) const
{
    std::vector<std::string> running;
    const std::int64_t self = current_process_id();
    for (const ApplicationInstance& instance : find_instances()) {
        if (instance.pid != self && std::ranges::find(component.executables, instance.application) != component.executables.end()) {
            running.push_back(std::format("{} (pid {})", instance.application, instance.pid));
        }
    }
    const std::filesystem::path folder = component.managed() ? layout(component.scope).component_dir(component.id) : component.location;
    if (folder.empty()) {
        return running;
    }
    for (const RunningProcess& process : running_processes()) {
        if (process.pid == self || !lies_in(process.executable, folder)) {
            continue;
        }
        const std::string entry = std::format("{} (pid {})", utf8_from_path(process.executable.stem()), process.pid);
        if (std::ranges::find(running, entry) == running.end()) {
            running.push_back(entry);
        }
    }
    return running;
}

//=============================================================================================================

std::string Launcher::locked_out() const
{
    return m_lockout ? m_lockout() : std::string();
}

//=============================================================================================================

LauncherExpected<void> Launcher::wait_until_free(const std::vector<InstalledComponent>& components, const LauncherTask& task) const
{
    const auto deadline = std::chrono::steady_clock::now() + task.wait;
    while (true) {
        if (task.cancelled && task.cancelled()) {
            return refuse("cancelled", "cancelled while waiting for programs to close");
        }
        const std::string lockout = locked_out();
        std::vector<std::string> running;
        for (const InstalledComponent& component : components) {
            if (!runs_this_launcher(component)) {
                for (std::string& program : running_programs(component)) {
                    running.push_back(std::move(program));
                }
            }
        }
        if (lockout.empty() && running.empty()) {
            return {};
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            if (!lockout.empty()) {
                return refuse("locked_out", std::format("nothing is changed while an acquisition runs: {}", lockout),
                              "Close the device or end the recording, then try again (or wait with --wait <seconds>).", JSONObject{{"locked_out", lockout}});
            }
            return refuse("application_running", std::format("{} still runs, so it is not replaced", join(running, ", ")),
                          "Close it and try again, or wait with --wait <seconds>.", JSONObject{{"running", JSONArray::from_string_list(running)}});
        }
        if (task.progress) {
            task.progress(LauncherProgress{.component = components.empty() ? std::string() : components.front().id,
                                           .stage = "wait",
                                           .done = 0,
                                           .total = 0,
                                           .message = lockout.empty() ? "waiting for " + join(running, ", ") + " to close" : "waiting: " + lockout});
        }
        std::this_thread::sleep_for(kPoll);
    }
}

//=============================================================================================================

bool Launcher::runs_this_launcher(const InstalledComponent& component) const
{
    return component.id == kSelfId && component.managed() && !m_options.self_executable.empty() &&
        lies_in(m_options.self_executable, layout(component.scope).component_dir(component.id));
}

//=============================================================================================================

InstallScope Launcher::target_scope(std::string_view id, std::optional<InstallScope> scope) const
{
    if (const std::optional<InstalledComponent> existing = find_installed(id); existing && existing->managed()) {
        return existing->scope;
    }
    return scope.value_or(default_scope());
}

//=============================================================================================================

std::optional<LauncherExpected<JSONObject>> Launcher::elevate_if_needed(const std::vector<InstallScope>& scopes, std::string_view operation,
                                                                        const std::vector<std::string>& ids)
{
    for (const InstallScope scope : scopes) {
        if (can_write(layout(scope).components)) {
            continue;
        }
        if (m_elevation) {
            return m_elevation(operation, ids);
        }
        return refuse("elevation_required",
                      std::format("{} for everyone needs administrator rights to write {}", operation, utf8_from_path(layout(scope).components)),
                      "Run mne_launcher as an administrator (sudo on macOS and Linux), or install for yourself with --scope user. The elevation "
                      "helper of MNE Launcher comes with its packages.",
                      JSONObject{{"operation", std::string(operation)}, {"folder", utf8_from_path(layout(scope).components)}});
    }
    return std::nullopt;
}

//=============================================================================================================

LauncherExpected<std::filesystem::path> Launcher::download(const std::string& id, const std::string& url, std::uint64_t size, const std::string& sha256,
                                                           const std::string& signature, const LauncherTask& task)
{
    std::error_code ec;
    const std::filesystem::path dir = m_options.user_layout.downloads_dir();
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path part = dir / (sha256 + ".part");
    const std::filesystem::path done = dir / (sha256 + ".archive");
    if (std::filesystem::is_regular_file(done, ec) && sha256_of_file(done).value_or("") == sha256) {
        return done;
    }
    if (size > 0 && size_of(part) > size) {
        std::filesystem::remove(part, ec);
    }
    const auto report = [&](std::uint64_t bytes) {
        if (task.progress) {
            task.progress(LauncherProgress{.component = id, .stage = "download", .done = bytes, .total = size, .message = "downloading " + url});
        }
    };
    report(size_of(part));
    if (auto fetched = m_fileFetcher(url, part, report, task.cancelled); !fetched) {
        if (fetched.error().code == ErrorCode::Cancelled) {
            return refuse("cancelled", std::format("the download of {} was cancelled at {} bytes", url, size_of(part)), "Installing again resumes it.");
        }
        // The name of the component, not the path or URL of its archive; that goes to the details (LA-005)
        std::string what = id;
        if (m_manifest) {
            if (const LauncherComponent* component = m_manifest->find(id); component != nullptr) {
                what = std::format("{} {}", component->name.empty() ? id : component->name, component->version);
            }
        }
        const JSONObject details{{"url", url}, {"bytes", static_cast<std::int64_t>(size_of(part))}, {"cause", fetched.error().what()}};
        if (fetched.error().code == ErrorCode::NotFound) {
            return refuse("download_failed", std::format("the archive of {} is missing", what),
                          "The channel's catalog names an archive that is not published. Try again later, or choose another channel.", details);
        }
        return refuse("download_failed", std::format("{} could not be downloaded: {}", what, fetched.error().what()),
                      "Check the network connection and install again; the download resumes where it stopped.", details);
    }
    const std::uint64_t got = size_of(part);
    if (size > 0 && got < size) {
        return refuse("download_failed", std::format("the download of {} stopped at {} of {} bytes", url, got, size), "Install again; the download resumes where it stopped.",
                      JSONObject{{"url", url}, {"bytes", static_cast<std::int64_t>(got)}});
    }
    if (task.progress) {
        task.progress(LauncherProgress{.component = id, .stage = "verify", .done = got, .total = size, .message = "checking " + url});
    }
    const std::string actual = sha256_of_file(part).value_or("");
    if ((size > 0 && got != size) || actual != sha256) {
        std::filesystem::remove(part, ec);
        return refuse("checksum_mismatch", std::format("the archive {} is not the one the manifest names (SHA-256 {}, {} bytes; expected {}, {} bytes)", url, actual, got, sha256, size),
                      "Nothing was changed. The file was damaged or replaced on its way; install again, and report it if it stays.",
                      JSONObject{{"url", url}, {"expected", sha256}, {"actual", actual}});
    }
    if (!signature.empty() && !verify_archive_signature(sha256, signature, trusted_keys())) {
        std::filesystem::remove(part, ec);
        return refuse("signature_invalid", std::format("the archive {} has no valid signature of a trusted key", url), "Nothing was changed.");
    }
    std::filesystem::rename(part, done, ec);
    if (ec) {
        return refuse("failed", std::format("cannot keep the download {}: {}", utf8_from_path(done), ec.message()));
    }
    return done;
}

//=============================================================================================================

LauncherExpected<void> Launcher::unpack_version(const InstallLayout& layout, const std::string& id, const std::string& version, const std::filesystem::path& archive,
                                                const std::vector<ComponentDependency>& dependencies, const LauncherTask& task)
{
    std::error_code ec;
    const std::filesystem::path componentDir = layout.component_dir(id);
    const std::filesystem::path staging = componentDir / (".staging-" + version);
    std::filesystem::remove_all(staging, ec);
    if (task.progress) {
        task.progress(LauncherProgress{.component = id, .stage = "unpack", .done = 0, .total = size_of(archive), .message = "unpacking " + id + " " + version});
    }
    const auto cleanup = [&staging]() {
        std::error_code removeError;
        std::filesystem::remove_all(staging, removeError);
    };
    if (auto unpacked = extract_tar_gz(archive, staging, task.cancelled); !unpacked) {
        cleanup();
        if (unpacked.error().code == ErrorCode::Format) {
            std::filesystem::remove(archive, ec);
        }
        return std::unexpected(from_error(unpacked.error(), "unpack_failed"));
    }
    // The exports of the dependencies (the shared runtime's lib, plugins and resources), hard-linked
    for (const ComponentDependency& dependency : dependencies) {
        const std::optional<InstalledComponent> needed = find_installed(dependency.id);
        if (!needed || !needed->managed()) {
            continue;
        }
        const std::filesystem::path from = this->layout(needed->scope).version_dir(dependency.id, dependency.version);
        for (const std::string& exported : needed->exports) {
            if (std::filesystem::exists(from / path_from_utf8(exported), ec)) {
                if (auto linked = replicate(from / path_from_utf8(exported), staging / path_from_utf8(exported)); !linked) {
                    cleanup();
                    return refuse("failed", linked.error().what());
                }
            }
        }
    }
    auto files = hash_tree(staging, task.cancelled);
    if (!files) {
        cleanup();
        return std::unexpected(from_error(files.error(), "failed"));
    }
    const std::filesystem::path versionDir = layout.version_dir(id, version);
    const std::filesystem::path old = componentDir / (".old-" + version);
    std::filesystem::remove_all(old, ec);
    if (std::filesystem::exists(versionDir, ec)) {
        std::filesystem::rename(versionDir, old, ec);
    }
    std::filesystem::rename(staging, versionDir, ec);
    if (ec) {
        cleanup();
        return refuse("failed", std::format("cannot move {} into place: {}", utf8_from_path(versionDir), ec.message()));
    }
    std::filesystem::remove_all(old, ec);
    if (auto written = write_json_object_file(files_list(componentDir, version), JSONObject{{"files", *files}}); !written) {
        return refuse("failed", written.error().what());
    }
    return {};
}

//=============================================================================================================

LauncherExpected<void> Launcher::install_component(const LauncherComponent& component, std::optional<InstallScope> scope, bool updating, const LauncherTask& task,
                                                   JSONObject& results, int depth)
{
    if (depth > 16) {
        return refuse("failed", std::format("the dependencies of {} form a cycle", component.id));
    }
    const ComponentManifest& catalog = *m_manifest;
    if (component.id != kSelfId && !catalog.min_launcher_version.empty() && compare_versions(m_options.launcher_version, catalog.min_launcher_version) < 0) {
        return refuse("launcher_too_old",
                      std::format("this manifest needs MNE Launcher {} or newer; this is {}", catalog.min_launcher_version, m_options.launcher_version),
                      "Update the launcher first: mne_launcher update launcher.");
    }
    const std::optional<InstalledComponent> existing = find_installed(component.id);
    const bool ours = existing && existing->managed();
    const InstallScope effective = ours ? existing->scope : scope.value_or(default_scope());
    const InstallLayout& l = layout(effective);
    JSONArray unchanged = results["unchanged"].to_array();
    const auto mark_unchanged = [&]() {
        if (!unchanged.contains(JSONValue(component.id))) {
            unchanged.append(component.id);
            results.insert("unchanged", unchanged);
        }
    };
    if (ours && (existing->current == component.version || existing->staged == component.version) &&
        std::filesystem::is_directory(l.version_dir(component.id, component.version))) {
        mark_unchanged();
        return {};
    }
    if (updating && ours && compare_versions(component.version, existing->current) <= 0) {
        mark_unchanged();
        return {};
    }

    std::vector<ComponentDependency> resolved;
    for (const ComponentDependency& dependency : component.dependencies) {
        const LauncherComponent* needed = catalog.find(dependency.id);
        if (needed == nullptr) {
            return refuse("dependency_unavailable", std::format("{} needs {}, which the manifest does not have", component.id, dependency.id));
        }
        if (!dependency.version.empty() && needed->version != dependency.version) {
            const std::optional<InstalledComponent> there = find_installed(dependency.id);
            if (!there || !there->managed() || there->find_version(dependency.version) == nullptr) {
                return refuse("dependency_unavailable",
                              std::format("{} {} needs {} {}, but the manifest has {}", component.id, component.version, dependency.id, dependency.version, needed->version));
            }
        } else if (auto installedDependency = install_component(*needed, effective, false, task, results, depth + 1); !installedDependency) {
            return installedDependency;
        }
        resolved.push_back(ComponentDependency{.id = dependency.id, .version = dependency.version.empty() ? needed->version : dependency.version});
    }

    const ComponentArchive* archive = component.archive_for(m_options.platform, m_options.architecture);
    if (archive == nullptr) {
        return refuse("no_archive", std::format("{} {} has no archive for {} {}", component.id, component.version, m_options.platform, m_options.architecture),
                      "This component is not built for this computer.");
    }
    const bool staging = ours && runs_this_launcher(*existing);
    if (auto free = wait_until_free(ours ? std::vector<InstalledComponent>{*existing} : std::vector<InstalledComponent>{}, task); !free) {
        return std::unexpected(free.error());
    }
    const std::string url = catalog.resolve_url(archive->url);
    auto file = download(component.id, url, archive->size, archive->sha256, archive->signature, task);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (auto unpacked = unpack_version(l, component.id, component.version, *file, resolved, task); !unpacked) {
        return unpacked;
    }

    InstalledComponent record = ours ? *existing : InstalledComponent{};
    record.id = component.id;
    record.name = component.name;
    record.kind = component.kind;
    record.scope = effective;
    record.origin = "launcher";
    record.channel = std::string(launcher_channel_name(catalog.channel));
    record.executables = component.executables;
    record.exports = component.exports;
    record.location.clear();
    std::erase_if(record.versions, [&component](const InstalledVersion& v) { return v.version == component.version; });
    record.versions.push_back(InstalledVersion{.version = component.version,
                                               .installed_at = now_iso(),
                                               .sha256 = archive->sha256,
                                               .size = archive->size,
                                               .url = url,
                                               .dependencies = resolved});
    const std::string before = record.current;
    if (staging) {
        record.staged = component.version;
    } else {
        if (record.current != component.version) {
            record.previous = record.current;
        }
        record.current = component.version;
        record.staged.clear();
    }
    if (task.progress) {
        task.progress(LauncherProgress{.component = component.id, .stage = "switch", .done = 0, .total = 0, .message = "switching to " + component.version});
    }
    if (auto written = write_record(l.record_file(component.id), record); !written) {
        return written;
    }
    point_current(l.component_dir(component.id), record.current);
    prune(l.component_dir(component.id), record);
    std::ignore = write_record(l.record_file(component.id), record);
    std::error_code ec;
    std::filesystem::remove(*file, ec);

    JSONArray installedList = results["installed"].to_array();
    installedList.append(JSONObject{{"id", component.id},
                                    {"version", component.version},
                                    {"previous", before},
                                    {"scope", std::string(install_scope_name(effective))},
                                    {"staged", staging}});
    results.insert("installed", installedList);
    return {};
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::install_with(const std::vector<std::string>& ids, std::optional<InstallScope> scope, bool updating, const LauncherTask& task)
{
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    auto loaded = manifest(false, task);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    std::vector<InstallScope> scopes;
    for (const std::string& id : ids) {
        if ((*loaded)->find(id) == nullptr) {
            return refuse("not_found", std::format("the {} manifest has no component '{}'", launcher_channel_name((*loaded)->channel), id),
                          "mne_launcher list --available names the components.");
        }
        scopes.push_back(target_scope(id, scope));
    }
    if (auto elevated = elevate_if_needed(scopes, updating ? "update" : "install", ids)) {
        return *elevated;
    }
    JSONObject results{{"installed", JSONArray{}}, {"unchanged", JSONArray{}}, {"superseded", JSONArray{}}};
    std::map<std::string, InstalledComponent> before;
    for (InstalledComponent& component : installed()) {
        before.emplace(component.id, std::move(component));
    }
    for (const std::string& id : ids) {
        const std::optional<InstalledComponent> existing = find_installed(id);
        if (auto done = install_component(*(*loaded)->find(id), scope, updating && existing && existing->managed(), task, results, 0); !done) {
            // Cancelled, it changes nothing: what it installed (a dependency, an earlier component) is taken back
            if (done.error().code == "cancelled") {
                take_back(results, before);
            }
            return std::unexpected(done.error());
        }
        if (existing && !existing->managed()) {
            JSONArray superseded = results["superseded"].to_array();
            superseded.append(JSONObject{{"id", id}, {"origin", existing->origin}, {"location", utf8_from_path(existing->location)}});
            results.insert("superseded", superseded);
        }
    }
    return results;
}

//=============================================================================================================

void Launcher::take_back(const JSONObject& results, const std::map<std::string, InstalledComponent>& before) const
{
    for (const JSONValue& item : results["installed"].to_array(JSONArray())) {
        const std::string id = item["id"].to_std_string();
        const std::optional<InstalledComponent> now = find_installed(id);
        if (!now || !now->managed()) {
            continue;
        }
        const InstallLayout& l = layout(now->scope);
        const std::filesystem::path dir = l.component_dir(id);
        const auto was = before.find(id);
        std::error_code ec;
        if (was == before.end() || !was->second.managed()) {
            // Installed by it: removed again
            std::filesystem::remove_all(dir, ec);
            continue;
        }
        // Updated by it: the record and the version before, without the version it unpacked
        InstalledComponent record = was->second;
        point_current(dir, record.current);
        prune(dir, record);
        std::ignore = write_record(l.record_file(id), record);
    }
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::install(const std::vector<std::string>& ids, std::optional<InstallScope> scope, const LauncherTask& task)
{
    return install_with(ids, scope, false, task);
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::update(const std::vector<std::string>& ids, const LauncherTask& task)
{
    std::vector<std::string> wanted = ids;
    if (wanted.empty()) {
        auto loaded = manifest(false, task);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        for (const InstalledComponent& component : installed()) {
            const LauncherComponent* offered = (*loaded)->find(component.id);
            if (offered != nullptr && (!component.managed() || compare_versions(offered->version, component.current) > 0)) {
                wanted.push_back(component.id);
            }
        }
    }
    for (const std::string& id : wanted) {
        const std::optional<InstalledComponent> there = find_installed(id);
        if (!there) {
            return refuse("not_installed", std::format("{} is not installed", id), std::format("mne_launcher install {}", id));
        }
    }
    // The launcher first: a manifest may need a newer one for everything else
    std::ignore = std::ranges::stable_partition(wanted, [](const std::string& id) { return id == kSelfId; });
    return install_with(wanted, std::nullopt, true, task);
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::remove(const std::vector<std::string>& ids, const LauncherTask& task)
{
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    std::vector<InstalledComponent> targets;
    std::vector<InstallScope> scopes;
    for (const std::string& id : ids) {
        std::optional<InstalledComponent> there = find_installed(id);
        if (!there) {
            return refuse("not_installed", std::format("{} is not installed", id));
        }
        if (!there->managed()) {
            return refuse("not_managed", std::format("{} was installed by the {} at {}, not by MNE Launcher", id, there->origin, utf8_from_path(there->location)),
                          "Remove it with what installed it: the package manager, the uninstaller, or by deleting the folder.");
        }
        scopes.push_back(there->scope);
        targets.push_back(std::move(*there));
    }
    const std::set<std::string> removing(ids.begin(), ids.end());
    for (const InstalledComponent& other : installed()) {
        if (!other.managed() || removing.contains(other.id)) {
            continue;
        }
        const InstalledVersion* current = other.find_version(other.current);
        for (const InstalledComponent& target : targets) {
            if (current != nullptr && std::ranges::any_of(current->dependencies, [&target](const ComponentDependency& d) { return d.id == target.id; })) {
                return refuse("required_by", std::format("{} needs {}", other.id, target.id), std::format("Remove {} as well, or keep {}.", other.id, target.id),
                              JSONObject{{"component", target.id}, {"required_by", other.id}});
            }
        }
    }
    if (auto elevated = elevate_if_needed(scopes, "remove", ids)) {
        return *elevated;
    }
    if (auto free = wait_until_free(targets, task); !free) {
        return std::unexpected(free.error());
    }
    std::uint64_t freed = 0;
    for (const InstalledComponent& target : targets) {
        const std::filesystem::path dir = layout(target.scope).component_dir(target.id);
        if (task.progress) {
            task.progress(LauncherProgress{.component = target.id, .stage = "remove", .done = 0, .total = 0, .message = "removing " + target.id});
        }
        freed += folder_size(dir);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        if (ec) {
            return refuse("failed", std::format("cannot remove {}: {}", utf8_from_path(dir), ec.message()));
        }
    }
    return JSONObject{{"removed", JSONArray::from_string_list(ids)}, {"freed_bytes", static_cast<std::int64_t>(freed)}};
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::repair(const std::vector<std::string>& ids, const LauncherTask& task)
{
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    std::vector<InstalledComponent> targets;
    if (ids.empty()) {
        for (InstalledComponent& component : installed()) {
            if (component.managed()) {
                targets.push_back(std::move(component));
            }
        }
    }
    for (const std::string& id : ids) {
        std::optional<InstalledComponent> there = find_installed(id);
        if (!there) {
            return refuse("not_installed", std::format("{} is not installed", id));
        }
        if (!there->managed()) {
            return refuse("not_managed", std::format("{} was installed by the {}, not by MNE Launcher", id, there->origin), "Repair it with what installed it.");
        }
        targets.push_back(std::move(*there));
    }
    JSONArray repaired;
    JSONArray intact;
    for (const InstalledComponent& target : targets) {
        const InstallLayout& l = layout(target.scope);
        const JSONObject files = read_settings_object(files_list(l.component_dir(target.id), target.current))["files"].to_object();
        std::vector<std::string> damaged = damaged_files(l.version_dir(target.id, target.current), files);
        if (files.empty()) {
            damaged.emplace_back("files-" + target.current + ".json");
        }
        if (damaged.empty()) {
            intact.append(target.id);
            continue;
        }
        const InstalledVersion* version = target.find_version(target.current);
        if (version == nullptr || version->url.empty()) {
            return refuse("failed", std::format("{} {} does not say where it came from", target.id, target.current), std::format("Install it again: mne_launcher remove {0} && mne_launcher install {0}", target.id));
        }
        if (auto elevated = elevate_if_needed({target.scope}, "repair", {target.id})) {
            return *elevated;
        }
        if (auto free = wait_until_free({target}, task); !free) {
            return std::unexpected(free.error());
        }
        auto file = download(target.id, version->url, version->size, version->sha256, {}, task);
        if (!file) {
            return std::unexpected(file.error());
        }
        if (auto unpacked = unpack_version(l, target.id, target.current, *file, version->dependencies, task); !unpacked) {
            return std::unexpected(unpacked.error());
        }
        point_current(l.component_dir(target.id), target.current);
        std::error_code ec;
        std::filesystem::remove(*file, ec);
        repaired.append(JSONObject{{"id", target.id}, {"version", target.current}, {"damaged", JSONArray::from_string_list(damaged)}});
    }
    return JSONObject{{"repaired", repaired}, {"intact", intact}};
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::rollback(const std::vector<std::string>& ids, const LauncherTask& task)
{
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    std::vector<InstalledComponent> targets;
    std::vector<InstallScope> scopes;
    for (const std::string& id : ids) {
        std::optional<InstalledComponent> there = find_installed(id);
        if (!there || !there->managed()) {
            return refuse(there ? "not_managed" : "not_installed", std::format("{} is not installed by MNE Launcher", id));
        }
        if (there->previous.empty() || !std::filesystem::is_directory(layout(there->scope).version_dir(id, there->previous))) {
            return refuse("nothing_to_roll_back", std::format("{} has no previous version to go back to", id));
        }
        scopes.push_back(there->scope);
        targets.push_back(std::move(*there));
    }
    // A component whose current version needs exactly the current version of a target keeps it
    const std::set<std::string> rolling(ids.begin(), ids.end());
    for (const InstalledComponent& other : installed()) {
        const InstalledVersion* current = other.managed() && !rolling.contains(other.id) ? other.find_version(other.current) : nullptr;
        for (const InstalledComponent& target : targets) {
            if (current != nullptr &&
                std::ranges::any_of(current->dependencies, [&target](const ComponentDependency& d) { return d.id == target.id && d.version == target.current; })) {
                return refuse("required_by", std::format("{} {} needs {} {}", other.id, other.current, target.id, target.current),
                              std::format("Roll back {} as well, or keep {}.", other.id, target.id), JSONObject{{"component", target.id}, {"required_by", other.id}});
            }
        }
    }
    if (auto elevated = elevate_if_needed(scopes, "rollback", ids)) {
        return *elevated;
    }
    if (auto free = wait_until_free(targets, task); !free) {
        return std::unexpected(free.error());
    }
    JSONArray rolledBack;
    for (InstalledComponent& target : targets) {
        const InstallLayout& l = layout(target.scope);
        std::swap(target.current, target.previous);
        target.location.clear();
        if (auto written = write_record(l.record_file(target.id), target); !written) {
            return std::unexpected(written.error());
        }
        point_current(l.component_dir(target.id), target.current);
        rolledBack.append(JSONObject{{"id", target.id}, {"version", target.current}, {"previous", target.previous}});
    }
    return JSONObject{{"rolled_back", rolledBack}};
}

//=============================================================================================================

LauncherExpected<std::optional<std::string>> Launcher::apply_staged_update()
{
    std::optional<InstalledComponent> self = find_installed(kSelfId);
    if (!self || !self->managed() || self->staged.empty()) {
        return std::optional<std::string>();
    }
    const InstallLayout& l = layout(self->scope);
    if (!std::filesystem::is_directory(l.version_dir(kSelfId, self->staged))) {
        return std::optional<std::string>();
    }
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    if (const std::vector<std::string> running = running_programs(*self); !running.empty()) {
        return refuse("application_running", std::format("{} still runs from the current version", join(running, ", ")), "The update is applied when the other launchers have closed.");
    }
    self->previous = self->current;
    self->current = self->staged;
    self->staged.clear();
    self->location.clear();
    if (auto written = write_record(l.record_file(kSelfId), *self); !written) {
        return std::unexpected(written.error());
    }
    point_current(l.component_dir(kSelfId), self->current);
    prune(l.component_dir(kSelfId), *self);
    std::ignore = write_record(l.record_file(kSelfId), *self);
    return std::optional<std::string>(self->current);
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::prefetch(const std::vector<std::string>& ids, const LauncherTask& task)
{
    auto lock = OperationLock::take(m_options.user_layout.state / "launcher.lock");
    if (!lock) {
        return std::unexpected(lock.error());
    }
    auto loaded = manifest(false, task);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    const ComponentManifest& catalog = **loaded;
    // The updates and the versions of their dependencies that are not installed yet, dependencies first
    std::vector<const LauncherComponent*> targets;
    const auto needed = [this](const LauncherComponent& component) {
        const std::optional<InstalledComponent> there = find_installed(component.id);
        return !there || !there->managed() || compare_versions(component.version, there->current) > 0;
    };
    const auto add = [&](const auto& self, const LauncherComponent& component, int depth) -> void {
        if (depth > 16 || std::ranges::find(targets, &component) != targets.end()) {
            return;
        }
        for (const ComponentDependency& dependency : component.dependencies) {
            if (const LauncherComponent* other = catalog.find(dependency.id); other != nullptr && needed(*other)) {
                self(self, *other, depth + 1);
            }
        }
        targets.push_back(&component);
    };
    for (const InstalledComponent& component : installed()) {
        const LauncherComponent* offered = catalog.find(component.id);
        if ((ids.empty() || std::ranges::find(ids, component.id) != ids.end()) && offered != nullptr && needed(*offered)) {
            add(add, *offered, 0);
        }
    }
    JSONArray downloaded;
    JSONArray ready;
    std::error_code ec;
    for (const LauncherComponent* component : targets) {
        const ComponentArchive* archive = component->archive_for(m_options.platform, m_options.architecture);
        if (archive == nullptr) {
            continue;
        }
        if (std::filesystem::is_regular_file(m_options.user_layout.downloads_dir() / (archive->sha256 + ".archive"), ec)) {
            ready.append(component->id);
            continue;
        }
        auto file = download(component->id, catalog.resolve_url(archive->url), archive->size, archive->sha256, archive->signature, task);
        if (!file) {
            return std::unexpected(file.error());
        }
        downloaded.append(JSONObject{{"id", component->id}, {"version", component->version}, {"bytes", static_cast<std::int64_t>(archive->size)}});
    }
    return JSONObject{{"downloaded", downloaded}, {"ready", ready}};
}

//=============================================================================================================

std::filesystem::path Launcher::program_path(const InstalledComponent& component) const
{
    if (component.executables.empty() || component.location.empty()) {
        return {};
    }
    std::vector<std::string> order = component.executables;
    std::ignore = std::ranges::stable_partition(order, [&component](const std::string& name) { return name == component.id || name.ends_with("_gui"); });
    std::ignore = std::ranges::stable_partition(order, [&component](const std::string& name) { return name == component.id; });
    std::error_code ec;
    if (std::filesystem::is_regular_file(component.location, ec)) {
        // An AppImage
        return component.location;
    }
    for (const std::string& name : order) {
        for (const std::filesystem::path& candidate : {component.location / "bin" / (name + ".app") / "Contents" / "MacOS" / name, component.location / "bin" / program_file(name),
                                                       component.location / "Contents" / "MacOS" / name}) {
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return candidate;
            }
        }
    }
    return {};
}

//=============================================================================================================

LauncherExpected<JSONObject> Launcher::open(std::string_view id, const std::vector<std::string>& arguments)
{
    const std::optional<InstalledComponent> there = find_installed(id);
    if (!there) {
        return refuse("not_installed", std::format("{} is not installed", id), std::format("Install it first: mne_launcher install {}", id));
    }
    const std::filesystem::path program = program_path(*there);
    if (program.empty()) {
        return refuse("no_program", std::format("{} has no program to open", there->name.empty() ? std::string(id) : there->name),
                      "Its files serve the applications and tools.");
    }
    auto started = start_detached_process(program, arguments);
    if (!started) {
        return refuse("failed", std::format("cannot start {}: {}", utf8_from_path(program), started.error().what()));
    }
    return JSONObject{{"id", there->id}, {"program", utf8_from_path(program)}, {"pid", *started}};
}

//=============================================================================================================

JSONObject Launcher::status(bool online, const LauncherTask& task)
{
    JSONObject out{{"channel", std::string(launcher_channel_name(channel()))},
                   {"channel_managed", channel_managed()},
                   {"default_scope", std::string(install_scope_name(default_scope()))},
                   {"layouts", JSONArray{m_options.user_layout.to_json(), m_options.system_layout.to_json()}},
                   {"manifest_url", manifest_url()},
                   {"launcher_version", m_options.launcher_version},
                   {"platform", m_options.platform},
                   {"architecture", m_options.architecture},
                   {"online", online}};
    if (online) {
        if (auto loaded = manifest(true, task); !loaded) {
            out.insert("manifest_error", loaded.error().to_json());
        } else if (m_fetchError) {
            out.insert("manifest_error", m_fetchError->to_json());
        }
    }
    if (!m_manifest) {
        m_manifest = cached_manifest();
    }
    discover();
    const ComponentManifest* catalog = m_manifest ? &*m_manifest : nullptr;
    if (catalog != nullptr) {
        out.insert("manifest",
                   JSONObject{{"serial", catalog->serial}, {"published", catalog->published}, {"min_launcher_version", catalog->min_launcher_version}, {"url", catalog->base_url}});
    } else {
        out.insert("manifest", nullptr);
    }
    out.insert("locked_out", locked_out());

    std::map<std::string, JSONObject> rows;
    const std::vector<InstalledComponent> here = installed();
    if (catalog != nullptr) {
        for (const LauncherComponent& component : catalog->components) {
            const ComponentArchive* archive = component.archive_for(m_options.platform, m_options.architecture);
            std::error_code ec;
            const bool fetched = archive != nullptr && std::filesystem::is_regular_file(m_options.user_layout.downloads_dir() / (archive->sha256 + ".archive"), ec);
            rows[component.id] = JSONObject{{"id", component.id},
                                            {"name", component.name},
                                            {"kind", std::string(component_kind_name(component.kind))},
                                            {"description", component.description},
                                            {"available", component.version},
                                            {"download_size", archive != nullptr ? static_cast<std::int64_t>(archive->size) : std::int64_t{0}},
                                            {"for_this_computer", archive != nullptr},
                                            {"release_notes_url", component.release_notes_url.empty() ? catalog->release_notes_url : component.release_notes_url},
                                            {"installed", nullptr},
                                            {"update_available", false},
                                            {"update_downloaded", fetched},
                                            {"running", JSONArray{}}};
        }
    }
    for (const InstalledComponent& component : here) {
        JSONObject& row = rows[component.id];
        if (row.empty()) {
            row = JSONObject{{"id", component.id},
                             {"name", component.name},
                             {"kind", std::string(component_kind_name(component.kind))},
                             {"description", ""},
                             {"available", nullptr},
                             {"download_size", std::int64_t{0}},
                             {"for_this_computer", false},
                             {"release_notes_url", ""},
                             {"update_downloaded", false}};
        }
        const LauncherComponent* offered = catalog != nullptr ? catalog->find(component.id) : nullptr;
        row.insert("installed", component.to_json());
        const bool update = offered != nullptr && (!component.managed() || compare_versions(offered->version, component.current) > 0);
        row.insert("update_available", update);
        if (!update) {
            row.insert("update_downloaded", false);
        }
        row.insert("running", JSONArray::from_string_list(running_programs(component)));
    }
    JSONArray components;
    for (auto& [id, row] : rows) {
        // Its manual and source, kept with the other links of MNE-CPP
        const ComponentLinks* links = find_component_links(id);
        row.insert("manual_url", links != nullptr ? std::string(links->manual) : std::string());
        row.insert("source_url", links != nullptr ? std::string(links->source) : std::string());
        components.append(row);
    }
    out.insert("components", components);
    return out;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::acquisition_lockout()
{
    std::vector<std::string> reasons;
    for (const ApplicationInstance& instance : find_instances()) {
        if (!instance.devices.empty()) {
            reasons.push_back(std::format("{} (pid {}) has the device{} {} open", instance.application, instance.pid, instance.devices.size() == 1 ? "" : "s",
                                          join(instance.devices, ", ")));
        }
    }
    return join(reasons, "; ");
}
