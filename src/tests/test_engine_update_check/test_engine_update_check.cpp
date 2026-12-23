//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_update_check.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UpdateChecker (T17.3): versions and pins, the installation found above the program, the policy (settings,
 *           variables, the administrator's file), checks against fixture feeds (a channel's Updates.xml and a GitHub
 *           release, served by an injected fetcher: no network), the channel, pins, the daily check at startup, the
 *           acquisition lockout, the opt-out and the commands with their errors.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/update_check.h>
#include <mne/engine/update_commands.h>
#include <mne/engine/user_settings.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

constexpr const char* kStableCatalog = "https://mne-cpp.github.io/launcher/stable/manifest.json";
constexpr const char* kBetaCatalog = "https://mne-cpp.github.io/launcher/beta/manifest.json";

/** A catalog of MNE Launcher's channel whose runtime has @p version (as make_manifest.py writes it, unsigned). */
std::string catalog(const std::string& channel, const std::string& version, const std::string& notes = "https://example.invalid/notes")
{
    const JSONObject archive{{"platform", "linux"}, {"arch", "x86_64"}, {"url", "https://example.invalid/runtime.tar.gz"}, {"size", 1}, {"sha256", std::string(64, 'a')}};
    const JSONObject runtime{{"id", "runtime"}, {"name", "MNE-CPP runtime"}, {"kind", "runtime"}, {"version", version}, {"archives", JSONArray{archive}}};
    return JSONDocument(JSONObject{{"schema", "mne-cpp.launcher-manifest/1"},
                                   {"channel", channel},
                                   {"serial", 7},
                                   {"published", "2026-12-20T06:00:00Z"},
                                   {"release_notes_url", notes},
                                   {"components", JSONArray{runtime}}})
        .to_json();
}

/** Serves fixed bodies by URL instead of the network, and remembers every URL that was read. */
class FixtureFeeds
{
public:
    explicit FixtureFeeds(std::map<std::string, std::string> files)
    : m_files(std::move(files))
    {
    }

    [[nodiscard]] UpdateChecker::Fetcher fetcher()
    {
        return [this](const std::string& url, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
            const std::scoped_lock lock(m_mutex);
            m_requested.push_back(url);
            const auto file = m_files.find(url);
            if (file == m_files.end()) {
                return fail(ErrorCode::Io, "cannot read {}: curl exit code 22: The requested URL returned error: 404", url);
            }
            return file->second;
        };
    }

    [[nodiscard]] std::vector<std::string> requested() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_requested;
    }

    [[nodiscard]] std::size_t requests() const
    {
        return requested().size();
    }

private:
    std::map<std::string, std::string> m_files;
    mutable std::mutex m_mutex;
    std::vector<std::string> m_requested;
};

/** An installation made by the former installer: resources/installation.json, components.xml and the maintenance tool. */
std::filesystem::path make_installation(const std::filesystem::path& root, const std::string& version)
{
    std::error_code ec;
    std::filesystem::create_directories(root / "bin" / "mne_scan.app" / "Contents" / "MacOS", ec);
    std::filesystem::create_directories(root / "resources", ec);
    std::ignore = write_text_file(root / "resources" / "installation.json",
                                  JSONDocument(JSONObject{{"kind", "installer"}, {"channel", "beta"}, {"release_notes", "https://github.com/mne-tools/mne-cpp/releases"}})
                                      .to_json());
    std::ignore = write_text_file(root / "components.xml", std::format("<?xml version=\"1.0\"?>\n<Packages>\n <ApplicationName>MNE-CPP</ApplicationName>\n"
                                                                       " <Package>\n  <Name>org.mnecpp.apps</Name>\n  <Version>9.9.9</Version>\n </Package>\n"
                                                                       " <Package>\n  <Name>org.mnecpp.runtime</Name>\n  <Version>{}</Version>\n </Package>\n</Packages>\n",
                                                                       version));
    std::ignore = write_text_file(root / "MNE-CPP Maintenance Tool", "");
    return root / "bin" / "mne_scan.app" / "Contents" / "MacOS";
}

UpdatePolicySources sources_in(const std::filesystem::path& dir)
{
    UpdatePolicySources sources;
    sources.settings_file = dir / "settings.json";
    sources.policy_files = {dir / "policy.json"};
    return sources;
}

void test_versions()
{
    CHECK(compare_versions("3.0.1", "3.0.0") > 0);
    CHECK(compare_versions("3.0.0", "3.0.1") < 0);
    CHECK(compare_versions("v3.0.0", "3.0.0") == 0);
    CHECK(compare_versions("3.0", "3.0.0") == 0);
    CHECK(compare_versions("3.10.0", "3.9.9") > 0);
    CHECK(compare_versions("10.0.0", "9.0.0") > 0);
    CHECK(compare_versions("3.0.0+build.7", "3.0.0") == 0);

    // Pre-releases come before their release, in SemVer order
    CHECK(compare_versions("3.0.0-rc.1", "3.0.0") < 0);
    CHECK(compare_versions("3.0.0-beta.2", "3.0.0-rc.1") < 0);
    CHECK(compare_versions("3.0.0-alpha", "3.0.0-alpha.1") < 0);
    CHECK(compare_versions("3.0.0-rc.2", "3.0.0-rc.1") > 0);
    CHECK(compare_versions("3.0.0-rc.10", "3.0.0-rc.9") > 0);
    CHECK(compare_versions("3.0.0-rc.1", "2.9.9") > 0);
    CHECK(is_prerelease("3.1.0-rc.1") && is_prerelease("v3.1.0-beta") && !is_prerelease("3.1.0") && !is_prerelease("3.1.0-202612110213"));

    // Nightlies come before their release, in the order they were built; stamped builds after it
    CHECK(compare_versions("3.0.1-nightly.202612210400", "3.0.1") < 0 && compare_versions("3.0.1-nightly.202612210400", "3.0.0") > 0);
    CHECK(compare_versions("3.0.1-nightly.202612220400", "3.0.1-nightly.202612210400") > 0);
    CHECK(compare_versions("3.0.0-202612110213", "3.0.0") > 0);
    CHECK(compare_versions("3.0.0-202612120213", "3.0.0-202612110213") > 0);
    CHECK(compare_versions("3.0.1", "3.0.0-202612120213") > 0);

    CHECK(version_within_pin("3.0.4", "3.0"));
    CHECK(version_within_pin("3.0.4-rc.1", "3.0"));
    CHECK(!version_within_pin("3.1.0", "3.0"));
    CHECK(version_within_pin("3.0.2", "3.0.2"));
    CHECK(!version_within_pin("3.0.3", "3.0.2"));
    CHECK(version_within_pin("3.0.2-rc.1", "3.0.2-rc.1") && !version_within_pin("3.0.2", "3.0.2-rc.1"));
    CHECK(version_within_pin("4.0.0", ""));
    // One URL of each channel's catalog for MNE Launcher and the update check (LA-006)
    CHECK(channel_manifest_url(LauncherChannel::Nightly) == "https://mne-cpp.github.io/launcher/nightly/manifest.json");
    CHECK(channel_manifest_url(LauncherChannel::Beta, "/mirror/{channel}/manifest.json") == "/mirror/beta/manifest.json");
}

void test_transfer_errors()
{
    // curl's words become a cause a person understands; a file the server does not have is no network failure
    const Error missing = transfer_error("https://mne-cpp.github.io/launcher/stable/manifest.json", 56, "curl: (56) The requested URL returned error: 404\n");
    CHECK(missing.code == ErrorCode::NotFound && std::string_view(missing.what()).find("HTTP 404") != std::string::npos);
    const Error refused = transfer_error("https://example.org/a.json", 22, "curl: (22) The requested URL returned error: 503");
    CHECK(refused.code == ErrorCode::Io && std::string_view(refused.what()).find("HTTP 503") != std::string::npos);
    const Error offline = transfer_error("https://example.org/a.json?x=1", 6, "curl: (6) Could not resolve host: example.org");
    CHECK(offline.code == ErrorCode::Io && std::string_view(offline.what()).find("cannot reach example.org") != std::string::npos);
    const Error proxy = transfer_error("https://example.org/a", 5, "proxy unavailable");
    CHECK(proxy.code == ErrorCode::Io && std::string_view(proxy.what()).contains("proxy for example.org"));
    const Error connection = transfer_error("https://example.org/a", 7, "refused");
    CHECK(connection.code == ErrorCode::Io && std::string_view(connection.what()).contains("cannot connect to example.org"));
    const Error certificate = transfer_error("https://example.org/a", 60, "certificate expired\n");
    CHECK(certificate.code == ErrorCode::Io && std::string_view(certificate.what()).contains("secure connection to example.org"));
    CHECK(std::string_view(certificate.what()).contains("certificate expired"));
    CHECK(std::string_view(transfer_error("https://example.org/a", 28, "").what()).find("did not answer in time") != std::string::npos);
    CHECK(std::string_view(transfer_error("https://example.org/a", 99, "curl: (99) odd").what()).find("curl exit code 99") != std::string::npos);
}

void test_installation(const std::filesystem::path& dir)
{
    const std::filesystem::path program = make_installation(dir / "installed", "3.0.0");
    const UpdateInstallation installed = UpdateInstallation::detect("2.9.0", program);
    CHECK(installed.kind == InstallationKind::Installer);
    CHECK(installed.root == dir / "installed");
    CHECK(installed.version == "3.0.0"); // components.xml wins over the build's version
    CHECK(installed.channel == LauncherChannel::Beta);
    CHECK(installed.maintenance_tool == dir / "installed" / "MNE-CPP Maintenance Tool");
    CHECK(installed.to_json()["kind"].to_string() == "installer" && installed.to_json()["channel"].to_string() == "beta");
    // The feed is MNE Launcher's catalog of the channel, for every kind of installation (LA-006)
    CHECK(update_feed_url(installed, UpdatePolicy{}) == kBetaCatalog);

    std::error_code ec;
    std::filesystem::create_directories(dir / "portable" / "bin", ec);
    const UpdateInstallation portable = UpdateInstallation::detect("3.0.0", dir / "portable" / "bin");
    CHECK(portable.kind == InstallationKind::Portable && portable.version == "3.0.0" && portable.root.empty());
    CHECK(update_feed_url(portable, UpdatePolicy{}) == kStableCatalog);

    std::filesystem::create_directories(dir / "package" / "bin", ec);
    std::filesystem::create_directories(dir / "package" / "resources", ec);
    std::ignore = write_text_file(dir / "package" / "resources" / "installation.json", R"({"kind": "package", "channel": "nightly", "version": "3.0.0-202612110213"})");
    const UpdateInstallation package = UpdateInstallation::detect("3.0.0", dir / "package" / "bin");
    CHECK(package.kind == InstallationKind::Package && package.channel == LauncherChannel::Nightly && package.version == "3.0.0-202612110213");
    CHECK(update_feed_url(package, UpdatePolicy{}) == "https://mne-cpp.github.io/launcher/nightly/manifest.json");

    // A component installed by MNE Launcher: its version folder beside the record component.json
    const std::filesystem::path component = dir / "components" / "mne_scan";
    std::filesystem::create_directories(component / "3.0.1" / "bin" / "mne_scan.app" / "Contents" / "MacOS", ec);
    std::ignore = write_text_file(component / "component.json", R"({"id": "mne_scan", "current": "3.0.1"})");
    const UpdateInstallation launched = UpdateInstallation::detect("3.0.1", component / "3.0.1" / "bin" / "mne_scan.app" / "Contents" / "MacOS");
    CHECK(launched.kind == InstallationKind::Launcher && launched.root == component / "3.0.1" && launched.version == "3.0.1");
    CHECK(launched.to_json()["kind"].to_string() == "launcher");
}

void test_policy(const std::filesystem::path& dir)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    UpdatePolicySources sources = sources_in(dir);
    UpdatePolicy policy = UpdatePolicy::resolve(sources);
    CHECK(policy.check_allowed && policy.check_at_startup && !policy.managed && policy.source == "default");
    CHECK(policy.startup_interval == std::chrono::hours(24) && !policy.channel.has_value() && policy.pin.empty());

    // The person's opt-out and channel
    CHECK(write_setting(sources.settings_file, "updates", "check_at_startup", JSONValue(false)).has_value());
    CHECK(write_setting(sources.settings_file, "launcher", "channel", JSONValue("stable")).has_value());
    policy = UpdatePolicy::resolve(sources);
    CHECK(!policy.check_at_startup && policy.check_allowed && policy.source == "settings");
    CHECK(policy.channel == LauncherChannel::Stable && !policy.channel_managed);

    // Variables decide before the settings
    sources.check_variable = "1";
    CHECK(UpdatePolicy::resolve(sources).check_at_startup && UpdatePolicy::resolve(sources).managed);
    sources.check_variable = "off";
    CHECK(!UpdatePolicy::resolve(sources).check_at_startup && UpdatePolicy::resolve(sources).source == "MNE_CPP_UPDATE_CHECK");
    sources.check_variable.reset();
    sources.continuous_integration = true;
    CHECK(!UpdatePolicy::resolve(sources).check_at_startup && UpdatePolicy::resolve(sources).source == "CI");
    CHECK(UpdatePolicy::resolve(sources).check_allowed); // a check on request still runs
    sources.continuous_integration = false;

    // The administrator's policy decides before everything else: the switch, the channel, the pin, a mirror, the interval
    std::ignore = write_text_file(dir / "policy.json", R"({"updates": {"check": false, "pin": "3.0", "interval_hours": 168},
                                                          "launcher": {"channel": "beta", "manifest_url": "https://mirror.example.invalid/{channel}.json"}})");
    sources.check_variable = "1";
    policy = UpdatePolicy::resolve(sources);
    CHECK(!policy.check_allowed && !policy.check_at_startup && policy.managed && policy.source == "policy");
    CHECK(policy.channel == LauncherChannel::Beta && policy.channel_managed); // over the person's "stable"
    CHECK(policy.pin == "3.0" && policy.manifest_url == "https://mirror.example.invalid/{channel}.json" && policy.policy_file == dir / "policy.json");
    CHECK(update_feed_url(UpdateInstallation{}, policy) == "https://mirror.example.invalid/beta.json");
    CHECK(policy.startup_interval == std::chrono::hours(168));
    CHECK(policy.to_json()["managed"].to_bool() && policy.to_json()["channel"].to_string() == "beta");

    // A second policy file (MNE_CPP_POLICY) comes first
    std::ignore = write_text_file(dir / "first.json", R"({"updates": {"check": true}})");
    sources.policy_files.insert(sources.policy_files.begin(), dir / "first.json");
    policy = UpdatePolicy::resolve(sources);
    CHECK(policy.check_allowed && policy.check_at_startup && policy.source == "policy" && policy.pin == "3.0");
    std::filesystem::remove(dir / "first.json", ec);
    std::filesystem::remove(dir / "policy.json", ec);
}

void test_checks(const std::filesystem::path& dir)
{
    const std::string mirror = "https://example.invalid/mirror/nightly.json";
    FixtureFeeds feeds({{kBetaCatalog, catalog("beta", "3.0.1-rc.1")},
                        {kStableCatalog, catalog("stable", "3.0.1")},
                        {mirror, catalog("nightly", "3.0.2-nightly.202612210400")},
                        {"https://example.invalid/broken", R"({"schema": "mne-cpp.launcher-manifest/1", "channel": "stable"})"}});
    std::error_code ec;
    std::filesystem::create_directories(dir / "settings", ec);

    // The former installer on the beta channel: components.xml says 3.0.0, the beta catalog offers 3.0.1-rc.1
    const std::filesystem::path program = make_installation(dir / "installed", "3.0.0");
    UpdateChecker checker(UpdateInstallation::detect("3.0.0", program), sources_in(dir / "settings"));
    checker.set_fetcher(feeds.fetcher());
    UpdateStatus status = checker.check();
    CHECK(status.state == UpdateState::Available && status.channel == "beta" && status.source_url == kBetaCatalog);
    CHECK(status.installed_version == "3.0.0" && status.available_version == "3.0.1-rc.1");
    CHECK(status.release_date == "2026-12-20T06:00:00Z" && status.release_notes_url == "https://example.invalid/notes");
    CHECK(status.how_to_update.find("MNE-CPP Maintenance Tool") != std::string::npos && status.how_to_update.find("MNE Launcher") != std::string::npos);
    CHECK(checker.to_json()["show_notice"].to_bool());
    if (status.state != UpdateState::Available) {
        std::fprintf(stderr, "check: %s\n", status.message.c_str());
    }

    // The acquisition lockout: no request at all, no notice for an update found before
    const std::size_t before = feeds.requests();
    checker.set_lockout([]() { return std::string("a recording runs"); });
    CHECK(!checker.to_json()["show_notice"].to_bool());
    status = checker.check();
    CHECK(status.state == UpdateState::LockedOut && status.message.find("a recording runs") != std::string::npos);
    CHECK(status.to_json()["state"].to_string() == "locked_out");
    CHECK(feeds.requests() == before);
    checker.set_lockout({});

    // The person follows the stable channel: MNE Launcher's setting, read by both (one channel, LA-006)
    CHECK(checker.set_channel(LauncherChannel::Stable).has_value());
    CHECK(read_setting(dir / "settings" / "settings.json", "launcher", "channel").value_or(JSONValue()).to_string() == "stable");
    status = checker.check();
    CHECK(status.source_url == kStableCatalog && status.channel == "stable" && status.state == UpdateState::Available && status.available_version == "3.0.1");

    // The administrator's channel and mirror (MNE Launcher's) win over the person's, and the person cannot change it
    std::ignore = write_text_file(dir / "settings" / "policy.json", R"({"launcher": {"channel": "nightly", "manifest_url": "https://example.invalid/mirror/{channel}.json"}})");
    status = checker.check();
    CHECK(status.source_url == mirror && status.channel == "nightly" && status.state == UpdateState::Available);
    const auto refused = checker.set_channel(LauncherChannel::Beta);
    CHECK(!refused.has_value() && refused.error().code == ErrorCode::InvalidArgument);

    // A pin withholds a newer version outside it
    std::ignore = write_text_file(dir / "settings" / "policy.json", R"({"updates": {"pin": "3.0.0"}})");
    status = checker.check();
    CHECK(status.state == UpdateState::Pinned && status.available_version == "3.0.1" && status.message.find("3.0.0") != std::string::npos);
    CHECK(!checker.to_json()["show_notice"].to_bool());
    std::ignore = write_text_file(dir / "settings" / "policy.json", R"({"updates": {"pin": "3.0"}})");
    CHECK(checker.check().state == UpdateState::Available);
    std::filesystem::remove(dir / "settings" / "policy.json", ec);
    CHECK(checker.set_channel(std::nullopt).has_value());

    // Up to date
    const std::filesystem::path current = make_installation(dir / "current", "3.0.1");
    UpdateChecker upToDate(UpdateInstallation::detect("3.0.1", current), sources_in(dir / "settings"));
    upToDate.set_fetcher(feeds.fetcher());
    CHECK(upToDate.set_channel(LauncherChannel::Stable).has_value());
    CHECK(upToDate.check().state == UpdateState::UpToDate);
    CHECK(upToDate.set_channel(std::nullopt).has_value());

    // Portable: the stable catalog, and a person told to install MNE Launcher
    const UpdateInstallation portable = UpdateInstallation::detect("3.0.0", dir / "nowhere");
    UpdateChecker portableChecker(portable, sources_in(dir / "settings"));
    portableChecker.set_fetcher(feeds.fetcher());
    status = portableChecker.check();
    CHECK(status.state == UpdateState::Available && status.available_version == "3.0.1" && status.source_url == kStableCatalog);
    CHECK(status.how_to_update.find("MNE Launcher") != std::string::npos);

    // The same catalog entry must direct each installation to its own update mechanism.
    for (const auto& [kind, instruction] : {std::pair{InstallationKind::Package, "package manager"},
                                            std::pair{InstallationKind::AppImage, "AppImageUpdate"},
                                            std::pair{InstallationKind::Launcher, "mne_launcher update --all"}}) {
        UpdateInstallation installation = portable;
        installation.kind = kind;
        UpdateChecker client(installation, sources_in(dir / "settings"));
        client.set_timeout(std::chrono::milliseconds(750));
        client.set_fetcher([](const std::string&, std::chrono::milliseconds timeout, const std::function<bool()>&) -> Expected<std::string> {
            CHECK(timeout == std::chrono::milliseconds(750));
            return catalog("stable", "3.0.1");
        });
        const UpdateStatus result = client.check();
        CHECK(result.state == UpdateState::Available && result.how_to_update.contains(instruction));
    }

    // A pre-release is not offered on the stable channel, but on the beta channel
    UpdateChecker prerelease(portable, sources_in(dir / "settings"));
    prerelease.set_fetcher([](const std::string&, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
        return catalog("stable", "3.1.0-rc.1");
    });
    status = prerelease.check();
    CHECK(status.state == UpdateState::UpToDate && status.available_version == "3.1.0-rc.1" && status.message.find("pre-release") != std::string::npos);
    CHECK(prerelease.set_channel(LauncherChannel::Beta).has_value());
    CHECK(prerelease.check().state == UpdateState::Available);
    CHECK(prerelease.set_channel(std::nullopt).has_value());

    // A missing catalog and one that is not one fail with a message, without an exception
    std::ignore = write_text_file(dir / "settings" / "policy.json", R"({"launcher": {"manifest_url": "https://example.invalid/missing"}})");
    UpdateChecker missing(portable, sources_in(dir / "settings"));
    missing.set_fetcher(feeds.fetcher());
    status = missing.check();
    CHECK(status.state == UpdateState::Failed && !status.message.empty());
    std::ignore = write_text_file(dir / "settings" / "policy.json", R"({"launcher": {"manifest_url": "https://example.invalid/broken"}})");
    UpdateChecker broken(portable, sources_in(dir / "settings"));
    broken.set_fetcher(feeds.fetcher());
    status = broken.check();
    CHECK(status.state == UpdateState::Failed && status.message.find("example.invalid/broken") != std::string::npos);
    std::filesystem::remove(dir / "settings" / "policy.json", ec);
    UpdateChecker notJson(portable, sources_in(dir / "settings"));
    notJson.set_fetcher([](const std::string&, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
        return std::string(R"({"message": "API rate limit exceeded"})");
    });
    CHECK(notJson.check().state == UpdateState::Failed);

    // The fetcher of the programs (curl) reads a local file URL as well; no network
    const std::string local = std::filesystem::absolute(std::filesystem::path(FIXTURE_DIR) / "manifest.json").generic_string();
    const std::string url = local.starts_with('/') ? "file://" + local : "file:///" + local;
    const auto fetchedFile = UpdateChecker::curl_fetcher("MNE-CPP/test")(url, std::chrono::seconds(10), []() { return false; });
    if (fetchedFile || fetchedFile.error().code != ErrorCode::Unsupported) { // Unsupported: no curl on this computer
        CHECK(fetchedFile.has_value() && fetchedFile->find("mne-cpp.launcher-manifest/1") != std::string::npos);
    }
}

void test_startup_and_opt_out(const std::filesystem::path& dir)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::atomic<int> fetched{0};
    const UpdateChecker::Fetcher counting = [&fetched](const std::string&, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
        ++fetched;
        return catalog("stable", "3.0.0");
    };
    // A clock the test moves: every checker of a "start" sees the time of that start
    const auto start = std::chrono::sys_days{std::chrono::year{2027} / 1 / 4} + std::chrono::hours(9);
    std::atomic<int> hours{0};
    const UpdateChecker::Clock clock = [&hours, start]() {
        return std::chrono::system_clock::time_point(start + std::chrono::hours(hours.load()));
    };
    const auto make = [&](const std::filesystem::path& settings) {
        auto checker = std::make_unique<UpdateChecker>(UpdateInstallation::detect("3.0.0", dir / "nowhere"), sources_in(settings));
        checker->set_fetcher(counting);
        checker->set_clock(clock);
        return checker;
    };

    // Default: one check at startup, only once per checker, and its time recorded in the settings
    auto checker = make(dir);
    CHECK(checker->start_startup_check());
    CHECK(checker->wait(std::chrono::seconds(10)));
    CHECK(fetched == 1 && checker->status().state == UpdateState::UpToDate);
    CHECK(!checker->start_startup_check());
    CHECK(checker->last_check() == clock());
    CHECK(read_setting(dir / "settings.json", "updates", "last_check").value_or(JSONValue()).to_string() == "2027-01-04T09:00:00Z");

    // At most daily: a start an hour later does not check, a start a day later does
    hours = 1;
    checker = make(dir);
    CHECK(!checker->start_startup_check() && fetched == 1 && checker->status().state == UpdateState::NotChecked);
    CHECK(checker->status().message.find("next one") != std::string::npos);
    CHECK(checker->check().state == UpdateState::UpToDate && fetched == 2); // on request it still checks
    hours = 26;
    checker = make(dir);
    CHECK(checker->start_startup_check() && checker->wait(std::chrono::seconds(10)) && fetched == 3);
    // An administrator's longer interval
    std::ignore = write_text_file(dir / "policy.json", R"({"updates": {"interval_hours": 168}})");
    hours = 26 + 48;
    checker = make(dir);
    CHECK(!checker->start_startup_check() && fetched == 3);
    std::filesystem::remove(dir / "policy.json", ec);
    // A last check in the future (the clock was set back) does not hold the check back
    hours = 0;
    checker = make(dir);
    CHECK(checker->start_startup_check() && checker->wait(std::chrono::seconds(10)) && fetched == 4);

    // Opted out in the settings: no check at startup, a check on request still runs
    hours = 1000;
    auto optedOut = make(dir);
    CHECK(optedOut->set_check_at_startup(false).has_value());
    CHECK(!optedOut->policy().check_at_startup);
    CHECK(!optedOut->start_startup_check());
    CHECK(fetched == 4 && optedOut->status().state == UpdateState::NotChecked);
    CHECK(optedOut->check().state == UpdateState::UpToDate && fetched == 5);
    CHECK(optedOut->set_check_at_startup(true).has_value());

    // A device is open at startup: recorded as locked out, nothing fetched
    hours = 2000;
    auto locked = make(dir);
    locked->set_lockout([]() { return std::string("the device eeg is open"); });
    CHECK(!locked->start_startup_check());
    CHECK(locked->status().state == UpdateState::LockedOut && fetched == 5);
    CHECK(locked->status().message.find("the device eeg is open") != std::string::npos);

    // Switched off by the administrator: neither at startup nor on request, and the person cannot switch it on
    std::ignore = write_text_file(dir / "policy.json", R"({"updates": {"check": false}})");
    hours = 3000;
    auto managed = make(dir);
    CHECK(!managed->start_startup_check());
    CHECK(managed->check().state == UpdateState::Disabled && fetched == 5);
    CHECK(managed->status().to_json()["state"].to_string() == "disabled");
    const auto refused = managed->set_check_at_startup(true);
    CHECK(!refused.has_value() && refused.error().code == ErrorCode::InvalidArgument);
    std::filesystem::remove(dir / "policy.json", ec);

    // The listener hears of every check; stop() lets no check start afterwards
    hours = 4000;
    auto heard = make(dir);
    std::atomic<int> notices{0};
    heard->set_listener([&notices](const UpdateStatus& status) {
        if (status.state == UpdateState::UpToDate) {
            ++notices;
        }
    });
    CHECK(heard->start_check() && heard->wait(std::chrono::seconds(10)) && notices == 1);
    heard->stop();
    CHECK(!heard->start_check() && notices == 1);
}

void test_commands(const std::filesystem::path& dir)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto checker = std::make_shared<UpdateChecker>(UpdateInstallation::detect("3.0.0", dir / "nowhere"), sources_in(dir));
    checker->set_fetcher([](const std::string&, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
        return catalog("stable", "3.0.2");
    });
    std::atomic<bool> recording{false};
    checker->set_lockout([&recording]() { return recording ? std::string("a recording runs") : std::string(); });

    CommandRegistry registry;
    const auto added = add_update_check(registry, checker);
    CHECK(added.has_value() && *added == 3);
    CHECK(registry.find("app.update.check").has_value() && (registry.find("app.update.check")->effects & EffectNetwork) != 0U);
    CHECK(registry.find("app.update.status").has_value() && registry.find("app.update.status")->effects == EffectObserve);
    for (const CommandEntry& entry : registry.list()) {
        CHECK(entry.id.find("install") == std::string::npos && entry.id.find("launch") == std::string::npos); // updating is a person's action
    }

    const auto status = registry.invoke("app.update.status", JSONObject{});
    CHECK(status.has_value() && (*status)["status"]["state"].to_string() == "not_checked");

    // Never during an acquisition: refused with a code and a hint, nothing read
    recording = true;
    const auto refused = registry.invoke("app.update.check", JSONObject{});
    CHECK(!refused.has_value() && refused.error().code == "locked_out");
    CHECK(!refused.has_value() && refused.error().message.find("a recording runs") != std::string::npos && !refused.error().hint.empty());
    CHECK((*registry.invoke("app.update.status", JSONObject{}))["status"]["state"].to_string() == "not_checked");
    recording = false;

    const auto checked = registry.invoke("app.update.check", JSONObject{{"wait_s", 10}});
    CHECK(checked.has_value() && (*checked)["status"]["state"].to_string() == "available" && (*checked)["show_notice"].to_bool());
    CHECK(checked.has_value() && (*checked)["status"]["available_version"].to_string() == "3.0.2");
    recording = true;
    CHECK(!(*registry.invoke("app.update.status", JSONObject{}))["show_notice"].to_bool());
    recording = false;

    // The settings: read, switched off, a channel chosen, back to the installation's
    const auto current = registry.invoke("app.update.settings", JSONObject{});
    CHECK(current.has_value() && (*current)["check_at_startup"].to_bool() && (*current)["startup_interval_hours"].to_double() == 24.0);
    const auto off = registry.invoke("app.update.settings", JSONObject{{"check_at_startup", false}, {"channel", "beta"}});
    CHECK(off.has_value() && !(*off)["check_at_startup"].to_bool() && (*off)["channel"].to_string() == "beta");
    CHECK(read_setting(dir / "settings.json", "updates", "check_at_startup").value_or(JSONValue(true)).to_bool() == false);
    CHECK(read_setting(dir / "settings.json", "launcher", "channel").value_or(JSONValue()).to_string() == "beta");
    const auto installation = registry.invoke("app.update.settings", JSONObject{{"channel", "installation"}});
    CHECK(installation.has_value() && (*installation)["channel"].is_null() && !read_setting(dir / "settings.json", "launcher", "channel").has_value());
    const auto invalid = registry.invoke("app.update.settings", JSONObject{{"channel", "preview"}});
    CHECK(!invalid.has_value() && invalid.error().code == "invalid_params");

    // The administrator decides: the person's settings are refused with a hint, checks are disabled
    std::ignore = write_text_file(dir / "policy.json", R"({"updates": {"check": false}, "launcher": {"channel": "stable"}})");
    const auto managed = registry.invoke("app.update.settings", JSONObject{{"check_at_startup", true}});
    CHECK(!managed.has_value() && managed.error().code == "managed" && managed.error().hint.find("policy") != std::string::npos);
    const auto pinnedChannel = registry.invoke("app.update.settings", JSONObject{{"channel", "nightly"}});
    CHECK(!pinnedChannel.has_value() && pinnedChannel.error().code == "managed");
    const auto disabled = registry.invoke("app.update.check", JSONObject{});
    CHECK(!disabled.has_value() && disabled.error().code == "disabled" && disabled.error().hint.find("policy.json") != std::string::npos);
    std::filesystem::remove(dir / "policy.json", ec);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path dir = user_settings_dir() / "test_engine_update_check";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    test_versions();
    test_transfer_errors();
    test_installation(dir / "installation");
    test_policy(dir / "policy");
    test_checks(dir / "checks");
    test_startup_and_opt_out(dir / "startup");
    test_commands(dir / "commands");

    std::filesystem::remove_all(dir, ec);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::puts("test_engine_update_check: all checks passed");
    return 0;
}
