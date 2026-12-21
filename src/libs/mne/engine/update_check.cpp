//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     update_check.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UpdateChecker and the update policy: definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "update_check.h"
#include "user_settings.h"
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/xml.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <span>
#include <system_error>
#include <tuple>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kLatestRelease = "https://api.github.com/repos/mne-tools/mne-cpp/releases/latest";
constexpr const char* kDownloadPage = "https://mne-cpp.github.io/download";
constexpr const char* kRepositoryBase = "https://mne-cpp.github.io/installer";
constexpr const char* kReleasesPage = "https://github.com/mne-tools/mne-cpp/releases";
#if defined(_WIN32)
constexpr const char* kPlatform = "windows";
#elif defined(__APPLE__)
constexpr const char* kPlatform = "macos";
#else
constexpr const char* kPlatform = "linux";
#endif
constexpr const char* kRuntimeComponent = "org.mnecpp.runtime";
constexpr const char* kMaintenanceTool = "MNE-CPP Maintenance Tool";
constexpr int kInstallationDepth = 5;

std::optional<std::string> environment(const char* name)
{
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string(value);
}

std::string iso8601(std::chrono::system_clock::time_point time)
{
    return format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(time));
}

std::vector<std::string_view> split_parts(std::string_view text)
{
    std::vector<std::string_view> parts;
    if (text.empty()) {
        return parts;
    }
    std::size_t start = 0;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == '.' || text[i] == '-') {
            parts.push_back(text.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

bool is_number(std::string_view text)
{
    return !text.empty() && std::ranges::all_of(text, [](unsigned char c) { return std::isdigit(c) != 0; });
}

/** A version split into its release ("3.0.1") and its suffix after the first '-' ("rc.1", "202612110213"). */
struct VersionParts
{
    std::vector<std::string_view> release;
    std::vector<std::string_view> suffix;

    /** -1: a pre-release (the suffix starts with a letter), 0: none, 1: a build of the installer's channels (digits). */
    [[nodiscard]] int suffix_rank() const
    {
        if (suffix.empty()) {
            return 0;
        }
        return is_number(suffix.front()) ? 1 : -1;
    }
};

VersionParts version_parts(std::string_view version)
{
    version = trimmed(version);
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) {
        version.remove_prefix(1);
    }
    version = version.substr(0, version.find('+'));
    const std::size_t dash = version.find('-');
    return VersionParts{.release = split_parts(version.substr(0, dash)),
                        .suffix = dash == std::string_view::npos ? std::vector<std::string_view>{} : split_parts(version.substr(dash + 1))};
}

int compare_parts(std::string_view a, std::string_view b)
{
    const bool numberA = is_number(a);
    const bool numberB = is_number(b);
    if (numberA && numberB) {
        a.remove_prefix(std::min(a.find_first_not_of('0'), a.size()));
        b.remove_prefix(std::min(b.find_first_not_of('0'), b.size()));
        if (a.size() != b.size()) {
            return a.size() < b.size() ? -1 : 1;
        }
    } else if (numberA != numberB) {
        return numberA ? -1 : 1; // as in SemVer: numeric identifiers sort before textual ones
    }
    const std::string left = to_lower(a);
    const std::string right = to_lower(b);
    const int order = left.compare(right);
    return order < 0 ? -1 : order > 0 ? 1
                                      : 0;
}

/** Compares the release parts; missing parts count as 0 ("3.0" equals "3.0.0"). */
int compare_release(std::span<const std::string_view> left, std::span<const std::string_view> right)
{
    const std::size_t count = std::max(left.size(), right.size());
    for (std::size_t i = 0; i < count; ++i) {
        const std::string_view a = i < left.size() ? left[i] : std::string_view("0");
        const std::string_view b = i < right.size() ? right[i] : std::string_view("0");
        if (const int order = compare_parts(a, b); order != 0) {
            return order;
        }
    }
    return 0;
}

/** Compares suffixes of the same rank part by part; the shorter is older when one starts the other ("rc" < "rc.1"). */
int compare_suffix(std::span<const std::string_view> left, std::span<const std::string_view> right)
{
    const std::size_t common = std::min(left.size(), right.size());
    for (std::size_t i = 0; i < common; ++i) {
        if (const int order = compare_parts(left[i], right[i]); order != 0) {
            return order;
        }
    }
    return left.size() == right.size() ? 0 : left.size() < right.size() ? -1
                                                                        : 1;
}

std::string text_of(const XMLElement& element, std::string_view child)
{
    const XMLElement* found = element.child(child);
    return found == nullptr ? std::string() : std::string(trimmed(found->text));
}

/** The installation folder holding resources/installation.json above @p program_dir, or nothing. */
std::optional<std::filesystem::path> find_installation_root(std::filesystem::path dir)
{
    std::error_code ec;
    for (int level = 0; level <= kInstallationDepth && !dir.empty(); ++level) {
        if (std::filesystem::is_regular_file(dir / "resources" / "installation.json", ec)) {
            return dir;
        }
        if (dir == dir.parent_path()) {
            break;
        }
        dir = dir.parent_path();
    }
    return std::nullopt;
}

std::filesystem::path find_maintenance_tool(const std::filesystem::path& root)
{
    std::error_code ec;
    for (const char* suffix : {".app", ".exe", ""}) {
        const std::filesystem::path tool = root / path_from_utf8(std::string(kMaintenanceTool) + suffix);
        if (std::filesystem::exists(tool, ec)) {
            return tool;
        }
    }
    return {};
}

/** The version of the runtime component in the installer's components.xml, or empty. */
std::string installed_component_version(const std::filesystem::path& root)
{
    const auto document = read_xml_file(root / "components.xml");
    if (!document) {
        return {};
    }
    for (const XMLElement& package : document->children) {
        if (package.local_name() == "Package" && text_of(package, "Name") == kRuntimeComponent) {
            return text_of(package, "Version");
        }
    }
    return {};
}

std::string without_trailing_slash(std::string_view url)
{
    while (!url.empty() && url.back() == '/') {
        url.remove_suffix(1);
    }
    return std::string(url);
}

std::string how_to_update(const UpdateInstallation& installation, std::string_view page, UpdateChannel channel)
{
    switch (installation.kind) {
        case InstallationKind::Installer: {
            // An offline installation's maintenance tool knows no repository; --add-repository names the channel's
            const auto repository = installation.repositories.find(channel);
            const std::string url = repository == installation.repositories.end() ? default_update_repository(channel) : repository->second;
            if (installation.maintenance_tool.empty()) {
                return std::format("Quit MNE-CPP, then update it with the MNE-CPP Maintenance Tool in the installation folder from the repository {}.", url);
            }
            std::filesystem::path tool = installation.maintenance_tool;
            if (tool.extension() == ".app") {
                tool = tool / "Contents" / "MacOS" / tool.stem();
            }
            return std::format("Quit MNE-CPP, then run \"{}\" --add-repository {} --start-updater and update the components.", utf8_from_path(tool), url);
        }
        case InstallationKind::Package:
            return "Update it with the package manager (apt upgrade mne-cpp, dnf upgrade mne-cpp).";
        case InstallationKind::AppImage:
            return "Update the AppImage with AppImageUpdate (it reads the .zsync file of the release) or download the new AppImage.";
        case InstallationKind::Portable:
            break;
    }
    return std::format("Download the new version from {}.", page.empty() ? std::string_view(kDownloadPage) : page);
}

/** What a channel's Updates.xml or the GitHub latest-release JSON says of the newest version. */
struct Published
{
    std::string version;
    std::string date;
    std::string notes;
    std::string notes_url;
};

Expected<Published> parse_updates_xml(std::string_view content)
{
    auto document = parse_xml(content);
    if (!document) {
        return std::unexpected(document.error());
    }
    if (document->local_name() != "Updates") {
        return fail(ErrorCode::Format, "the repository's Updates.xml has no <Updates> element");
    }
    for (const XMLElement& package : document->children) {
        if (package.local_name() == "PackageUpdate" && text_of(package, "Name") == kRuntimeComponent) {
            Published published{.version = text_of(package, "Version"), .date = text_of(package, "ReleaseDate"), .notes = text_of(package, "UpdateText"), .notes_url = {}};
            if (published.version.empty()) {
                return fail(ErrorCode::Format, "the repository's {} has no version", kRuntimeComponent);
            }
            return published;
        }
    }
    return fail(ErrorCode::NotFound, "the repository has no {}", kRuntimeComponent);
}

Expected<Published> parse_release_json(std::string_view content)
{
    const JSONDocument document = JSONDocument::from_json(content);
    if (!document.is_object() || !document.object()["tag_name"].is_string()) {
        return fail(ErrorCode::Format, "the release endpoint returned no release");
    }
    const JSONObject& release = document.object();
    std::string version(trimmed(release["tag_name"].to_string()));
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) {
        version.erase(0, 1);
    }
    return Published{.version = version,
                     .date = release["published_at"].to_std_string(),
                     .notes = release["body"].to_std_string(),
                     .notes_url = release["html_url"].to_std_string()};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::update_channel_name(UpdateChannel channel) noexcept
{
    switch (channel) {
        case UpdateChannel::Preview:
            return "preview";
        case UpdateChannel::Dev:
            return "dev";
        case UpdateChannel::Stable:
            break;
    }
    return "stable";
}

//=============================================================================================================

std::optional<UpdateChannel> mne::parse_update_channel(std::string_view name) noexcept
{
    for (const UpdateChannel channel : {UpdateChannel::Stable, UpdateChannel::Preview, UpdateChannel::Dev}) {
        if (update_channel_name(channel) == name) {
            return channel;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

int mne::compare_versions(std::string_view a, std::string_view b)
{
    const VersionParts left = version_parts(a);
    const VersionParts right = version_parts(b);
    if (const int order = compare_release(left.release, right.release); order != 0) {
        return order;
    }
    // "3.0.0-rc.1" < "3.0.0" < "3.0.0-202612110213"
    if (left.suffix_rank() != right.suffix_rank()) {
        return left.suffix_rank() < right.suffix_rank() ? -1 : 1;
    }
    return compare_suffix(left.suffix, right.suffix);
}

//=============================================================================================================

bool mne::is_prerelease(std::string_view version)
{
    return version_parts(version).suffix_rank() < 0;
}

//=============================================================================================================

bool mne::version_within_pin(std::string_view version, std::string_view pin)
{
    if (trimmed(pin).empty()) {
        return true;
    }
    const VersionParts parts = version_parts(version);
    const VersionParts pinned = version_parts(pin);
    if (!pinned.suffix.empty()) {
        return compare_versions(version, pin) == 0;
    }
    for (std::size_t i = 0; i < pinned.release.size(); ++i) {
        const std::string_view part = i < parts.release.size() ? parts.release[i] : std::string_view("0");
        if (compare_parts(part, pinned.release[i]) != 0) {
            return false;
        }
    }
    return true;
}

//=============================================================================================================

std::string_view mne::installation_kind_name(InstallationKind kind) noexcept
{
    switch (kind) {
        case InstallationKind::Installer:
            return "installer";
        case InstallationKind::Package:
            return "package";
        case InstallationKind::AppImage:
            return "appimage";
        case InstallationKind::Portable:
            break;
    }
    return "portable";
}

//=============================================================================================================

Error mne::transfer_error(std::string_view url, int exit_code, std::string_view message)
{
    std::string_view host = url;
    if (const std::size_t scheme = host.find("://"); scheme != std::string_view::npos) {
        host.remove_prefix(scheme + 3);
    }
    host = host.substr(0, host.find_first_of("/?#"));
    // curl --fail says "The requested URL returned error: 404", with exit code 22 (HTTP/1.1) or 56 (HTTP/2)
    constexpr std::string_view kReturned = "returned error: ";
    if (const std::size_t at = message.find(kReturned); at != std::string_view::npos) {
        const std::string_view rest = message.substr(at + kReturned.size());
        const std::string_view digits = rest.substr(0, std::min(rest.find_first_not_of("0123456789"), rest.size()));
        if (digits == "404" || digits == "410") {
            return Error(ErrorCode::NotFound, std::format("{} is not there (HTTP {})", url, digits));
        }
        if (!digits.empty()) {
            return Error(ErrorCode::Io, std::format("the server answered HTTP {} for {}", digits, url));
        }
    }
    switch (exit_code) {
        case 5:
            return Error(ErrorCode::Io, std::format("cannot reach the proxy for {}", host));
        case 6:
            return Error(ErrorCode::Io, std::format("cannot reach {}: no network, or the name is not known", host));
        case 7:
            return Error(ErrorCode::Io, std::format("cannot connect to {}", host));
        case 28:
            return Error(ErrorCode::Io, std::format("{} did not answer in time", host));
        case 35:
        case 51:
        case 53:
        case 54:
        case 58:
        case 59:
        case 60:
        case 77:
        case 80:
        case 83:
        case 90:
        case 91:
            return Error(ErrorCode::Io, std::format("the secure connection to {} failed ({})", host, trimmed(message)));
        default:
            break;
    }
    return Error(ErrorCode::Io, std::format("cannot read {}: {} (curl exit code {})", url, trimmed(message), exit_code));
}

//=============================================================================================================

std::string_view mne::update_state_name(UpdateState state) noexcept
{
    switch (state) {
        case UpdateState::Checking:
            return "checking";
        case UpdateState::UpToDate:
            return "up_to_date";
        case UpdateState::Available:
            return "available";
        case UpdateState::Pinned:
            return "pinned";
        case UpdateState::LockedOut:
            return "locked_out";
        case UpdateState::Disabled:
            return "disabled";
        case UpdateState::Failed:
            return "failed";
        case UpdateState::NotChecked:
            break;
    }
    return "not_checked";
}

//=============================================================================================================
// DEFINE MEMBER METHODS UpdateInstallation
//=============================================================================================================

UpdateInstallation UpdateInstallation::detect(std::string_view build_version, const std::filesystem::path& program_dir)
{
    UpdateInstallation installation;
    installation.version = std::string(build_version);
    installation.releases_url = kLatestRelease;
    for (const UpdateChannel repositoryChannel : {UpdateChannel::Stable, UpdateChannel::Preview, UpdateChannel::Dev}) {
        installation.repositories[repositoryChannel] = default_update_repository(repositoryChannel);
    }
    const std::optional<std::filesystem::path> found = find_installation_root(program_dir);
    if (!found) {
        if (const auto appImage = environment("APPIMAGE"); appImage && !appImage->empty()) {
            installation.kind = InstallationKind::AppImage;
        }
        return installation;
    }
    installation.root = *found;
    const JSONObject description = read_settings_object(*found / "resources" / "installation.json");
    const std::string_view kindName = description["kind"].to_string("portable");
    for (const InstallationKind candidate : {InstallationKind::Installer, InstallationKind::Package, InstallationKind::AppImage}) {
        if (installation_kind_name(candidate) == kindName) {
            installation.kind = candidate;
        }
    }
    installation.channel = parse_update_channel(description["channel"].to_string()).value_or(UpdateChannel::Stable);
    if (const std::string_view releasesUrl = description["releases"].to_string(); !releasesUrl.empty()) {
        installation.releases_url = std::string(releasesUrl);
    }
    if (const std::string_view describedVersion = trimmed(description["version"].to_string()); !describedVersion.empty()) {
        installation.version = std::string(describedVersion);
    }
    installation.release_notes_url = std::string(description["release_notes"].to_string());
    const JSONObject& repositoryUrls = description["repositories"].to_object();
    for (const UpdateChannel repositoryChannel : {UpdateChannel::Stable, UpdateChannel::Preview, UpdateChannel::Dev}) {
        if (const std::string_view repository = repositoryUrls[update_channel_name(repositoryChannel)].to_string(); !repository.empty()) {
            installation.repositories[repositoryChannel] = without_trailing_slash(repository);
        }
    }
    if (installation.kind == InstallationKind::Installer) {
        if (std::string componentVersion = installed_component_version(*found); !componentVersion.empty()) {
            installation.version = std::move(componentVersion);
        }
        installation.maintenance_tool = find_maintenance_tool(*found);
    }
    return installation;
}

//=============================================================================================================

JSONObject UpdateInstallation::to_json() const
{
    JSONObject repositoryUrls;
    for (const auto& [repositoryChannel, url] : repositories) {
        repositoryUrls.insert(update_channel_name(repositoryChannel), url);
    }
    return JSONObject{{"kind", std::string(installation_kind_name(kind))},
                      {"root", utf8_from_path(root)},
                      {"version", version},
                      {"channel", std::string(update_channel_name(channel))},
                      {"repositories", repositoryUrls},
                      {"releases_url", releases_url},
                      {"release_notes_url", release_notes_url},
                      {"maintenance_tool", utf8_from_path(maintenance_tool)}};
}

//=============================================================================================================
// DEFINE MEMBER METHODS UpdatePolicySources, UpdatePolicy
//=============================================================================================================

UpdatePolicySources UpdatePolicySources::detect()
{
    UpdatePolicySources sources;
    sources.settings_file = user_settings_file();
    sources.policy_files = mne::policy_files();
    sources.check_variable = environment("MNE_CPP_UPDATE_CHECK");
    const std::optional<std::string> ci = environment("CI");
    sources.continuous_integration = ci && !ci->empty() && *ci != "0" && to_lower(*ci) != "false";
    return sources;
}

//=============================================================================================================

UpdatePolicy UpdatePolicy::resolve(const UpdatePolicySources& sources)
{
    UpdatePolicy policy;
    if (const auto policyChannel = read_policy(sources.policy_files, "updates", "channel"); policyChannel && parse_update_channel(policyChannel->value.to_string())) {
        policy.channel = parse_update_channel(policyChannel->value.to_string());
        policy.channel_managed = true;
        policy.policy_file = policyChannel->file;
    } else if (const auto chosen = read_setting(sources.settings_file, "updates", "channel"); chosen) {
        policy.channel = parse_update_channel(chosen->to_string());
    }
    if (const auto policyPin = read_policy(sources.policy_files, "updates", "pin"); policyPin && policyPin->value.is_string()) {
        policy.pin = policyPin->value.to_std_string();
        policy.policy_file = policyPin->file;
    }
    if (const auto policyUrl = read_policy(sources.policy_files, "updates", "url"); policyUrl && policyUrl->value.is_string()) {
        policy.url = policyUrl->value.to_std_string();
        policy.policy_file = policyUrl->file;
    }
    if (const auto interval = read_policy(sources.policy_files, "updates", "interval_hours"); interval && interval->value.is_number()) {
        policy.startup_interval = std::chrono::hours(std::max<std::int64_t>(1, static_cast<std::int64_t>(interval->value.to_double())));
        policy.policy_file = interval->file;
    }
    if (const auto check = read_policy(sources.policy_files, "updates", "check"); check && check->value.is_bool()) {
        policy.check_allowed = check->value.to_bool();
        policy.check_at_startup = policy.check_allowed;
        policy.managed = true;
        policy.source = "policy";
        policy.policy_file = check->file;
        return policy;
    }
    if (sources.check_variable && !trimmed(*sources.check_variable).empty()) {
        const std::string value = to_lower(trimmed(*sources.check_variable));
        policy.check_at_startup = !(value == "0" || value == "off" || value == "false" || value == "no");
        policy.managed = true;
        policy.source = "MNE_CPP_UPDATE_CHECK";
        return policy;
    }
    if (sources.continuous_integration) {
        policy.check_at_startup = false;
        policy.managed = true;
        policy.source = "CI";
        return policy;
    }
    if (const auto setting = read_setting(sources.settings_file, "updates", "check_at_startup"); setting && setting->is_bool()) {
        policy.check_at_startup = setting->to_bool();
        policy.source = "settings";
    }
    return policy;
}

//=============================================================================================================

JSONObject UpdatePolicy::to_json() const
{
    return JSONObject{{"check_allowed", check_allowed},
                      {"check_at_startup", check_at_startup},
                      {"channel", channel ? JSONValue(std::string(update_channel_name(*channel))) : JSONValue(nullptr)},
                      {"channel_managed", channel_managed},
                      {"pin", pin},
                      {"url", url},
                      {"startup_interval_hours", static_cast<double>(startup_interval.count())},
                      {"managed", managed},
                      {"source", source},
                      {"policy_file", utf8_from_path(policy_file)}};
}

//=============================================================================================================

std::string mne::default_update_repository(UpdateChannel channel)
{
    return std::format("{}/{}/{}", kRepositoryBase, update_channel_name(channel), kPlatform);
}

//=============================================================================================================

UpdateChannel mne::update_channel(const UpdateInstallation& installation, const UpdatePolicy& policy)
{
    return policy.channel.value_or(installation.channel);
}

//=============================================================================================================

std::string mne::update_feed_url(const UpdateInstallation& installation, const UpdatePolicy& policy)
{
    if (!policy.url.empty()) {
        return policy.url;
    }
    const UpdateChannel channel = update_channel(installation, policy);
    if (installation.kind != InstallationKind::Installer && channel == UpdateChannel::Stable) {
        return installation.releases_url;
    }
    const auto repository = installation.repositories.find(channel);
    return (repository == installation.repositories.end() ? default_update_repository(channel) : repository->second) + "/Updates.xml";
}

//=============================================================================================================

JSONObject UpdateStatus::to_json() const
{
    return JSONObject{{"state", std::string(update_state_name(state))},
                      {"installed_version", installed_version},
                      {"available_version", available_version},
                      {"release_date", release_date},
                      {"release_notes", release_notes},
                      {"release_notes_url", release_notes_url},
                      {"channel", channel},
                      {"source_url", source_url},
                      {"message", message},
                      {"checked_at", checked_at},
                      {"how_to_update", how_to_update}};
}

//=============================================================================================================
// DEFINE MEMBER METHODS UpdateChecker
//=============================================================================================================

UpdateChecker::UpdateChecker(UpdateInstallation installation, UpdatePolicySources sources)
: m_installation(std::move(installation))
, m_sources(std::move(sources))
, m_fetcher(curl_fetcher("MNE-CPP/" + m_installation.version))
{
    m_status = base_status();
}

//=============================================================================================================

UpdateChecker::~UpdateChecker()
{
    stop();
}

//=============================================================================================================

void UpdateChecker::stop()
{
    m_cancelled = true;
    std::thread thread;
    {
        const std::scoped_lock lock(m_mutex);
        thread = std::move(m_thread);
    }
    if (thread.joinable()) {
        thread.join();
    }
}

//=============================================================================================================

std::shared_ptr<UpdateChecker> UpdateChecker::for_this_program(std::string_view build_version)
{
    return std::make_shared<UpdateChecker>(UpdateInstallation::detect(build_version, executable_dir()), UpdatePolicySources::detect());
}

//=============================================================================================================

void UpdateChecker::set_fetcher(Fetcher fetcher)
{
    const std::scoped_lock lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

//=============================================================================================================

UpdateChecker::Fetcher UpdateChecker::curl_fetcher(std::string user_agent)
{
    return [user_agent = std::move(user_agent)](const std::string& url, std::chrono::milliseconds timeout, const std::function<bool()>& cancelled) -> Expected<std::string> {
        const auto seconds = std::max<std::int64_t>(1, std::chrono::ceil<std::chrono::seconds>(timeout).count());
        const std::vector<std::string> args{"--fail",
                                            "--location",
                                            "--silent",
                                            "--show-error",
                                            "--proto",
                                            "=https,http,file",
                                            "--proto-redir",
                                            "=https,http",
                                            "--max-time",
                                            std::to_string(seconds),
                                            "--user-agent",
                                            user_agent,
                                            "--header",
                                            "Accept: application/vnd.github+json, application/xml;q=0.9, */*;q=0.8",
                                            url};
        ProcessOptions options;
        options.timeout = timeout + std::chrono::seconds(2);
        options.cancelled = cancelled;
        const ProcessResult result = run_process("curl", args, options);
        if (!result.started) {
            return fail(ErrorCode::Unsupported, "cannot run curl to read {} ({})", url, result.error);
        }
        if (result.cancelled) {
            return fail(ErrorCode::Cancelled, "reading {} was cancelled", url);
        }
        if (result.timed_out) {
            return fail(ErrorCode::Io, "{} did not answer in time", url);
        }
        if (!result.ok()) {
            return std::unexpected(transfer_error(url, result.exit_code, result.std_err));
        }
        return result.std_out;
    };
}

//=============================================================================================================

void UpdateChecker::set_lockout(Lockout lockout)
{
    const std::scoped_lock lock(m_mutex);
    m_lockout = std::move(lockout);
}

//=============================================================================================================

void UpdateChecker::set_timeout(std::chrono::milliseconds timeout)
{
    const std::scoped_lock lock(m_mutex);
    m_timeout = timeout;
}

//=============================================================================================================

void UpdateChecker::set_clock(Clock clock)
{
    const std::scoped_lock lock(m_mutex);
    m_clock = std::move(clock);
}

//=============================================================================================================

void UpdateChecker::set_listener(Listener listener)
{
    const std::scoped_lock lock(m_mutex);
    m_listener = std::move(listener);
}

//=============================================================================================================

std::chrono::system_clock::time_point UpdateChecker::now() const
{
    Clock clock;
    {
        const std::scoped_lock lock(m_mutex);
        clock = m_clock;
    }
    return clock ? clock() : std::chrono::system_clock::now();
}

//=============================================================================================================

std::optional<std::chrono::system_clock::time_point> UpdateChecker::last_check() const
{
    const auto recorded = read_setting(m_sources.settings_file, "updates", "last_check");
    if (!recorded || !recorded->is_string()) {
        return std::nullopt;
    }
    const std::optional<UtcTime> parsed = parse_iso8601(recorded->to_string());
    if (!parsed) {
        return std::nullopt;
    }
    return std::chrono::time_point_cast<std::chrono::system_clock::duration>(*parsed);
}

//=============================================================================================================

const UpdateInstallation& UpdateChecker::installation() const noexcept
{
    return m_installation;
}

//=============================================================================================================

UpdatePolicy UpdateChecker::policy() const
{
    return UpdatePolicy::resolve(m_sources);
}

//=============================================================================================================

std::string UpdateChecker::locked_out() const
{
    Lockout lockout;
    {
        const std::scoped_lock lock(m_mutex);
        lockout = m_lockout;
    }
    return lockout ? lockout() : std::string();
}

//=============================================================================================================

Expected<void> UpdateChecker::set_check_at_startup(bool enabled)
{
    if (const UpdatePolicy current = policy(); current.managed) {
        return fail(ErrorCode::InvalidArgument, "the check at startup is decided by {}{}", current.source,
                    current.policy_file.empty() ? std::string() : " (" + utf8_from_path(current.policy_file) + ")");
    }
    return write_setting(m_sources.settings_file, "updates", "check_at_startup", JSONValue(enabled));
}

//=============================================================================================================

Expected<void> UpdateChecker::set_channel(std::optional<UpdateChannel> channel)
{
    if (const UpdatePolicy current = policy(); current.channel_managed) {
        return fail(ErrorCode::InvalidArgument, "the channel is decided by the administrator's policy ({})", utf8_from_path(current.policy_file));
    }
    return write_setting(m_sources.settings_file, "updates", "channel", channel ? JSONValue(std::string(update_channel_name(*channel))) : JSONValue(nullptr));
}

//=============================================================================================================

UpdateStatus UpdateChecker::base_status() const
{
    UpdateStatus status;
    status.installed_version = m_installation.version;
    status.channel = std::string(update_channel_name(m_installation.channel));
    status.how_to_update = how_to_update(m_installation, {}, m_installation.channel);
    return status;
}

//=============================================================================================================

UpdateStatus UpdateChecker::check()
{
    UpdateStatus status = base_status();
    const UpdatePolicy current = policy();
    const std::chrono::system_clock::time_point started = now();
    const auto finish = [this, &status]() {
        status.checked_at = iso8601(now());
        Listener listener;
        {
            const std::scoped_lock lock(m_mutex);
            m_status = status;
            listener = m_listener;
        }
        if (listener) {
            listener(status);
        }
        return status;
    };
    if (!current.check_allowed) {
        status.state = UpdateState::Disabled;
        status.message = std::format("Update checks are switched off by the administrator's policy ({}).", utf8_from_path(current.policy_file));
        return finish();
    }
    if (const std::string reason = locked_out(); !reason.empty()) {
        status.state = UpdateState::LockedOut;
        status.message = std::format("Not checked: {}. Updates are never checked while a device is open or a recording runs.", reason);
        return finish();
    }
    const UpdateChannel channel = update_channel(m_installation, current);
    status.channel = std::string(update_channel_name(channel));
    status.source_url = update_feed_url(m_installation, current);
    Fetcher fetcher;
    std::chrono::milliseconds timeout{};
    {
        const std::scoped_lock lock(m_mutex);
        fetcher = m_fetcher;
        timeout = m_timeout;
    }
    {
        // Every read of the feed counts, a failed one too, so an offline computer is not asked again at every start
        const std::scoped_lock lock(m_settingsMutex);
        std::ignore = write_setting(m_sources.settings_file, "updates", "last_check", JSONValue(iso8601(started)));
    }
    const auto content = fetcher(status.source_url, timeout, [this]() { return m_cancelled.load(); });
    if (!content) {
        status.state = UpdateState::Failed;
        status.message = content.error().what();
        return finish();
    }
    const std::string_view body = trimmed(*content);
    const auto published = !body.empty() && body.front() == '<' ? parse_updates_xml(body) : parse_release_json(body);
    if (!published) {
        status.state = UpdateState::Failed;
        status.message = std::format("{}: {}", status.source_url, published.error().what());
        return finish();
    }
    status.available_version = published->version;
    status.release_date = published->date;
    status.release_notes = published->notes;
    status.release_notes_url = !published->notes_url.empty() ? published->notes_url
        : !m_installation.release_notes_url.empty()          ? m_installation.release_notes_url
                                                             : std::string(kReleasesPage);
    status.how_to_update = how_to_update(m_installation, status.release_notes_url, channel);
    if (compare_versions(published->version, m_installation.version) <= 0) {
        status.state = UpdateState::UpToDate;
        status.message = std::format("MNE-CPP {} is up to date ({} channel).", m_installation.version, status.channel);
    } else if (channel == UpdateChannel::Stable && is_prerelease(published->version)) {
        status.state = UpdateState::UpToDate;
        status.message = std::format("MNE-CPP {} is up to date; the pre-release {} is not offered on the stable channel.", m_installation.version, published->version);
    } else if (!version_within_pin(published->version, current.pin)) {
        status.state = UpdateState::Pinned;
        status.message = std::format("MNE-CPP {} is available, but the administrator pins this computer to {}.", published->version, current.pin);
    } else {
        status.state = UpdateState::Available;
        status.message = std::format("MNE-CPP {} is available; {} is installed.", published->version, m_installation.version);
    }
    return finish();
}

//=============================================================================================================

void UpdateChecker::run_check()
{
    check();
    const std::scoped_lock lock(m_mutex);
    m_running = false;
    m_done.notify_all();
}

//=============================================================================================================

bool UpdateChecker::start_check()
{
    std::thread previous;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_running || m_cancelled) {
            return false;
        }
        m_running = true;
        m_status.state = UpdateState::Checking;
        previous = std::move(m_thread);
    }
    if (previous.joinable()) {
        previous.join();
    }
    std::thread thread([this]() { run_check(); });
    const std::scoped_lock lock(m_mutex);
    m_thread = std::move(thread);
    return true;
}

//=============================================================================================================

bool UpdateChecker::start_startup_check()
{
    {
        const std::scoped_lock lock(m_mutex);
        if (m_startupDone) {
            return false;
        }
        m_startupDone = true;
    }
    const UpdatePolicy current = policy();
    if (!current.check_allowed || !current.check_at_startup) {
        return false;
    }
    const std::chrono::system_clock::time_point startup = now();
    // A last check in the future (a clock set back) does not hold the check back
    if (const auto last = last_check(); last && startup >= *last && startup - *last < current.startup_interval) {
        const std::scoped_lock lock(m_mutex);
        m_status.message = std::format("Not checked at startup: the last check was at {}; the next one is due after {} hours.", iso8601(*last),
                                       current.startup_interval.count());
        return false;
    }
    if (const std::string reason = locked_out(); !reason.empty()) {
        UpdateStatus status = base_status();
        status.state = UpdateState::LockedOut;
        status.message = std::format("Not checked at startup: {}.", reason);
        status.checked_at = iso8601(startup);
        const std::scoped_lock lock(m_mutex);
        m_status = status;
        return false;
    }
    return start_check();
}

//=============================================================================================================

bool UpdateChecker::wait(std::chrono::milliseconds timeout) const
{
    std::unique_lock lock(m_mutex);
    return m_done.wait_for(lock, timeout, [this]() { return !m_running; });
}

//=============================================================================================================

UpdateStatus UpdateChecker::status() const
{
    const std::scoped_lock lock(m_mutex);
    return m_status;
}

//=============================================================================================================

JSONObject UpdateChecker::to_json() const
{
    const UpdateStatus current = status();
    const std::string reason = locked_out();
    return JSONObject{{"status", current.to_json()},
                      {"installation", m_installation.to_json()},
                      {"policy", policy().to_json()},
                      {"locked_out", reason},
                      {"show_notice", current.state == UpdateState::Available && reason.empty()}};
}
