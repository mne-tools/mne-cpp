//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_launcher.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the core of MNE Launcher (T28.1): the manifest and its JSON Schema, signatures and key rotation,
 *           install, update, rollback, repair and removal of components on this platform from a local manifest and
 *           a loopback HTTP server, a tampered archive and manifest refused, a replayed manifest refused, waiting
 *           for a running application and for the acquisition lockout, a download resumed after an interrupted
 *           transfer, discovery of copies installed by hand, scopes and the elevation hand-off, the staged
 *           self-update and the launcher.* commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/launcher_repository.h"
#include "../common/mne_test.h"
#include "../common/windows_children.h"
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/engine/launcher/autostart.h>
#include <mne/engine/launcher/component_manifest.h>
#include <mne/engine/launcher/install_layout.h>
#include <mne/engine/launcher/launcher.h>
#include <mne/engine/launcher/launcher_background.h>
#include <mne/engine/launcher/launcher_commands.h>
#include <mne/engine/mcp_clients.h>
#include <mne/engine/user_settings.h>
#include <mne/ml/model_store.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::test::FakeComponent;
using mne::test::publish;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kSleepChild = "--sleep-child";
constexpr const char* kExitChild = "--exit-child";

#if defined(_WIN32)
constexpr const char* kSelf = "test_engine_launcher.exe";
#else
constexpr const char* kSelf = "test_engine_launcher";
#endif

std::filesystem::path self()
{
    return executable_dir() / kSelf;
}

/** A launcher on folders of @p root that trusts @p seed and reads @p manifest. */
Launcher::Options options_for(const std::filesystem::path& root, const std::string& manifest, const Ed25519Seed& seed)
{
    Launcher::Options options;
    options.user_layout = InstallLayout::at_root(root / "user", InstallScope::User);
    options.system_layout = InstallLayout::at_root(root / "system", InstallScope::AllUsers);
    options.manifest_url = manifest;
    options.settings_file = root / "settings.json";
    options.use_policy_files = false;
    options.trusted_keys = {mne::test::trusted(seed)};
    options.discovery_roots = std::vector<std::filesystem::path>{};
    options.launcher_version = "3.0.0";
    return options;
}

FakeComponent runtime(const std::string& version)
{
    return FakeComponent{.id = "runtime",
                         .version = version,
                         .kind = "runtime",
                         .files = {{"lib/libfake.so", "library " + version}, {"resources/settings.txt", "resource " + version}},
                         .exports = {"lib", "resources"}};
}

FakeComponent tools(const std::string& version, const std::string& runtimeVersion)
{
    return FakeComponent{.id = "tools",
                         .version = version,
                         .kind = "tool",
                         .files = {{"bin/mne_fake_tool", "tool " + version}, {"share/readme.txt", "readme"}},
                         .dependencies = {{"runtime", runtimeVersion}},
                         .executables = {"mne_fake_tool"},
                         .suite = true};
}

std::string text_of(const std::filesystem::path& file)
{
    return read_text_file(file).value_or("<missing>");
}

std::string error_code(const LauncherExpected<JSONObject>& result)
{
    return result ? std::string() : result.error().code;
}

std::string to_upper_hex(const Ed25519PublicKey& key)
{
    std::string hex = to_hex(key);
    std::ranges::transform(hex, hex.begin(), [](char c) { return c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c; });
    return hex;
}

std::string command_code(const CommandOutcome& outcome)
{
    return outcome ? std::string() : outcome.error().code;
}

/** A process that sleeps until it is ended: this test started with --sleep-child. */
std::int64_t start_sleeper()
{
    const auto pid = start_detached_process(self(), std::vector<std::string>{kSleepChild});
    return pid ? *pid : 0;
}

void end(std::int64_t pid)
{
    if (pid > 0 && terminate_process(pid, true)) {
        for (int i = 0; i < 200 && process_running(pid); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests Launcher, ComponentManifest, InstallLayout and the launcher.* commands.
 */
class TestEngineLauncher
{
public:
    void parsesAndChecksManifests();
    void verifiesSignaturesAndRotatesKeys();
    void installsUpdatesRollsBackAndRemoves();
    void reviewsCheckpointBeforeDownload();
    void refusesTamperedArchivesAndManifests();
    void waitsForRunningApplicationsAndAcquisition();
    void resumesAnInterruptedDownload();
    void adoptsCopiesInstalledByHand();
    void repairsDamagedFiles();
    void stagesItsOwnUpdate();
    void keepsScopesAndHandsOffElevation();
    void runsTheRegistryCommands();
    void handlesLocksUrlsLeftoversAndArchiveSignatures();
    void registersAtLoginOnEveryPlatform();
    void schedulesUpdateChecks();
    void switchesTheBackgroundProcess();
    void prefetchesAndOpensComponents();
};

//=============================================================================================================

void TestEngineLauncher::parsesAndChecksManifests()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    FakeComponent data{.id = "sample-data", .version = "1.0.0", .kind = "data", .files = {{"MEG/sample.txt", "x"}}, .platform = "any"};
    const std::filesystem::path manifestFile = publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0", "1.0.0"), data}, 7, seed);
    const std::string text = text_of(manifestFile);
    auto parsed = ComponentManifest::parse(text, utf8_from_path(manifestFile));
    MNE_VERIFY2(parsed, parsed ? "" : parsed.error().what());
    MNE_COMPARE(parsed->serial, std::int64_t{7});
    MNE_COMPARE(parsed->components.size(), std::size_t{3});
    MNE_COMPARE(parsed->components.front().id, std::string("runtime"));
    const LauncherComponent* tool = parsed->find("tools");
    MNE_VERIFY(tool != nullptr && tool->dependencies.size() == 1 && tool->suite);
    MNE_VERIFY(tool->archive_for(launcher_platform(), launcher_architecture()) != nullptr);
    MNE_VERIFY(tool->archive_for("nowhere", "x86_64") == nullptr);
    MNE_VERIFY(parsed->find("sample-data")->archive_for("nowhere", "x86_64") != nullptr);
    MNE_VERIFY(parsed->find("missing") == nullptr);

    // Relative URLs resolve against the manifest, absolute ones stay
    const std::string resolved = parsed->resolve_url("archives/tools-1.0.0.tar.gz");
    MNE_VERIFY(std::filesystem::equivalent(path_from_utf8(resolved), dir.path() / "repo" / "archives" / "tools-1.0.0.tar.gz"));
    ComponentManifest remote = *parsed;
    remote.base_url = "https://example.org/launcher/stable/manifest.json";
    MNE_COMPARE(remote.resolve_url("archives/a.tar.gz"), std::string("https://example.org/launcher/stable/archives/a.tar.gz"));
    MNE_COMPARE(remote.resolve_url("https://cdn.example.org/a.tar.gz"), std::string("https://cdn.example.org/a.tar.gz"));

    // to_json() gives back what parse() reads
    auto again = ComponentManifest::parse(JSONDocument(parsed->to_json()).to_json());
    MNE_VERIFY(again && again->to_json() == parsed->to_json());

    // Every published manifest is valid against the JSON Schema of doc/schemas
    const JSONDocument schema = JSONDocument::from_json(read_text_file(std::filesystem::path(LAUNCHER_SCHEMA)).value_or(""));
    MNE_VERIFY(schema.is_object());
    const std::vector<std::string> problems = check_json_schema(JSONValue(JSONDocument::from_json(text).object()), schema.object());
    MNE_VERIFY2(problems.empty(), problems.empty() ? "" : problems.front().c_str());

    const auto refused = [&text](const std::string& from, const std::string& to) {
        std::string changed = text;
        const std::size_t at = changed.find(from);
        if (at == std::string::npos) {
            return std::string("<not found: ") + from + ">";
        }
        changed.replace(at, from.size(), to);
        auto result = ComponentManifest::parse(changed);
        return result ? std::string() : std::string(result.error().what());
    };
    MNE_VERIFY(refused("mne-cpp.launcher-manifest/1", "mne-cpp.launcher-manifest/2").find("schema") != std::string::npos);
    MNE_VERIFY(refused("\"stable\"", "\"weekly\"").find("channel") != std::string::npos);
    MNE_VERIFY(refused("\"id\": \"runtime\"", "\"id\": \"lib\"").find("safe component id") != std::string::npos);
    MNE_VERIFY(refused("\"id\": \"tools\"", "\"id\": \"../tools\"").find("safe component id") != std::string::npos);
    MNE_VERIFY(refused("\"id\": \"tools\"", "\"id\": \"runtime\"").find("twice") != std::string::npos);
    MNE_VERIFY(refused("\"kind\": \"data\"", "\"kind\": \"movie\"").find("kind") != std::string::npos);
    MNE_VERIFY(refused("\"version\": \"1.0.0\"", "\"version\": \"1/0\"").find("version") != std::string::npos);
    MNE_VERIFY(refused("\"serial\": 7", "\"serial\": -1").find("serial") != std::string::npos);
    MNE_VERIFY(refused("\"id\": \"runtime\",\n", "\"id\": \"nothing\",\n").find("not in the manifest") != std::string::npos);
    MNE_VERIFY(refused("\"platform\": \"any\"", "\"platform\": \"amiga\"").find("platform") != std::string::npos);
    MNE_VERIFY(refused("\"exports\": [\n", "\"exports\": [\n\"../up\",\n").find("relative path") != std::string::npos);
    MNE_VERIFY(!ComponentManifest::parse("[1, 2]").has_value());
    std::string badSha = text;
    const std::size_t sha = badSha.find("\"sha256\": \"") + 11;
    badSha[sha] = 'G';
    MNE_VERIFY(!ComponentManifest::parse(badSha).has_value());

    MNE_VERIFY(parse_launcher_channel("nightly") == LauncherChannel::Nightly);
    MNE_VERIFY(!parse_launcher_channel("preview").has_value());
    for (const ComponentKind kind : {ComponentKind::Application, ComponentKind::Tool, ComponentKind::SDK, ComponentKind::Data, ComponentKind::Model,
                                     ComponentKind::PythonEnvironment, ComponentKind::Runtime}) {
        MNE_VERIFY(parse_component_kind(component_kind_name(kind)) == kind);
    }
    MNE_VERIFY(parse_install_scope("all") == InstallScope::AllUsers);
    MNE_VERIFY(!parse_install_scope("everyone").has_value());
}

//=============================================================================================================

void TestEngineLauncher::verifiesSignaturesAndRotatesKeys()
{
    const Ed25519Seed oldKey = mne::test::make_test_key();
    const Ed25519Seed newKey = mne::test::make_test_key();
    const std::string manifest = "{\"schema\": \"mne-cpp.launcher-manifest/1\"}";
    const std::vector<TrustedKey> trustOld{mne::test::trusted(oldKey)};
    const std::vector<TrustedKey> trustNew{mne::test::trusted(newKey)};

    // During a rotation the manifest carries both signatures: launchers of either key accept it
    const std::vector<Ed25519Seed> both{oldKey, newKey};
    const std::string signature = sign_manifest(manifest, both);
    MNE_COMPARE(verify_manifest_signature(manifest, signature, trustOld).value_or(TrustedKey{}).id, trustOld[0].id);
    MNE_COMPARE(verify_manifest_signature(manifest, signature, trustNew).value_or(TrustedKey{}).id, trustNew[0].id);

    // A changed byte, a key that is not trusted, no key, or no signature file
    MNE_VERIFY(!verify_manifest_signature(manifest + " ", signature, trustOld).has_value());
    const std::vector<Ed25519Seed> onlyNew{newKey};
    MNE_VERIFY(!verify_manifest_signature(manifest, sign_manifest(manifest, onlyNew), trustOld).has_value());
    MNE_VERIFY(!verify_manifest_signature(manifest, signature, {}).has_value());
    MNE_VERIFY(!verify_manifest_signature(manifest, "{\"schema\": \"x\"}", trustOld).has_value());

    // Keys from hex, their ids
    const Ed25519PublicKey publicKey = ed25519_public_key(oldKey);
    const std::optional<TrustedKey> fromHex = trusted_key_from_hex(to_hex(publicKey), "policy");
    MNE_VERIFY(fromHex && fromHex->key == publicKey && fromHex->id == launcher_key_id(publicKey) && fromHex->id.size() == 16);
    MNE_VERIFY(!trusted_key_from_hex("abcd", "policy").has_value());
    MNE_VERIFY(!trusted_key_from_hex("abc", "policy").has_value());
    MNE_VERIFY(!trusted_key_from_hex(std::string(64, 'g'), "policy").has_value());
    MNE_VERIFY(trusted_key_from_hex(to_upper_hex(publicKey), "policy").has_value());
    for (const TrustedKey& pinned : launcher_pinned_keys()) {
        MNE_COMPARE(pinned.source, std::string("pinned"));
    }

    // An archive's signature is over the 32 bytes of its SHA-256
    const std::string sha = to_hex(SHA256::hash("archive"));
    const SHA256::Digest digest = SHA256::hash("archive");
    const std::string archiveSignature = to_base64(ed25519_sign(oldKey, digest));
    MNE_VERIFY(verify_archive_signature(sha, archiveSignature, trustOld));
    MNE_VERIFY(!verify_archive_signature(sha, archiveSignature, trustNew));
    MNE_VERIFY(!verify_archive_signature(to_hex(SHA256::hash("other")), archiveSignature, trustOld));
    MNE_VERIFY(!verify_archive_signature(sha, "not base64!", trustOld));
}

//=============================================================================================================

void TestEngineLauncher::reviewsCheckpointBeforeDownload()
{
    const TemporaryDirectory dir("test_launcher_ubm");
    MNE_VERIFY(dir.is_valid());
    Launcher launcher(options_for(dir.path(), "", mne::test::make_test_key()));
    const std::string revision(40, 'a');
    const std::string config = R"({"test":true})";
    const std::string checkpoint = "not model weights";
    const std::string base = "https://huggingface.co/facebook/universal-brain-xtiny/resolve/" + revision + "/";
    auto metadata = mne::test::ubm_metadata("xtiny", revision, config, checkpoint);
    launcher.set_text_fetcher([&](const std::string& url, auto, const auto&) -> Expected<std::string> {
        if (url == "https://huggingface.co/api/models/facebook/universal-brain-xtiny?blobs=true")
            return JSONDocument(metadata).to_json();
        if (url == base + "config.json")
            return config;
        return fail(ErrorCode::Io, "Unexpected metadata URL");
    });
    bool corrupt = true;
    std::vector<std::string> requests;
    launcher.set_file_fetcher([&](const std::string& url, const std::filesystem::path& part, const auto& progress, const auto&) -> Expected<void> {
        requests.push_back(url);
        const auto& bytes = url == base + "config.json" ? config : checkpoint;
        progress(bytes.size());
        return write_text_file(part, corrupt && url.ends_with("safetensors") ? std::string(bytes.size(), 'x') : bytes);
    });
    MNE_VERIFY(!launcher.latest_ubm("other"));
    const auto release = launcher.latest_ubm("xtiny");
    MNE_VERIFY(release && requests.empty());
    const auto modelId = release->value("model_id").to_std_string();
    const auto consent = HumanConsent::fromDialog(modelId, "CC-BY-NC-4.0");
    const auto folder = launcher.layout(InstallScope::User).state / "models" / modelId;
    metadata["sha"] = std::string(40, 'b');
    MNE_VERIFY(!launcher.latest_ubm("xtiny"));
    metadata["cardData"] = JSONObject{{"license", "other"}};
    MNE_VERIFY(!launcher.latest_ubm("xtiny"));
    metadata = mne::test::ubm_metadata("xtiny", revision, config, checkpoint);
    metadata["gated"] = true;
    MNE_VERIFY(!launcher.latest_ubm("xtiny"));
    metadata["gated"] = false;
    metadata["siblings"] = JSONArray{};
    MNE_VERIFY(!launcher.latest_ubm("xtiny"));
    {
        UnattendedScope unattended;
        MNE_VERIFY(!launcher.install_ubm(*release, consent));
    }
    MNE_VERIFY(!launcher.install_ubm(*release, HumanConsent::fromCommandLine("another-version", "CC-BY-NC-4.0")));
    launcher.set_lockout([] { return std::string("active device"); });
    MNE_VERIFY(!launcher.install_ubm(*release, consent));
    MNE_VERIFY(requests.empty() && !std::filesystem::exists(folder));
    launcher.set_lockout({});
    const auto refused = launcher.install_ubm(*release, consent);
    MNE_VERIFY(!refused && refused.error().code == "checksum_mismatch");
    MNE_VERIFY(!std::filesystem::exists(folder / "model.safetensors"));
    const auto partial = launcher.local_ubm();
    MNE_VERIFY(partial.size() == 1 && partial[0]["status"].to_string() == "incomplete");
    corrupt = false;
    const auto done = launcher.install_ubm(*release, consent);
    MNE_VERIFY2(done, done ? "" : done.error().message);
    MNE_COMPARE(done->value("folder").to_std_string(), utf8_from_path(folder));
    MNE_COMPARE(text_of(folder / "config.json"), config);
    MNE_COMPARE(text_of(folder / "model.safetensors"), checkpoint);
    MNE_VERIFY(launcher.install_ubm(*release, consent));
    MNE_COMPARE(requests, (std::vector<std::string>{base + "config.json", base + "model.safetensors", base + "model.safetensors"}));
    MNE_COMPARE(ModelStore(folder.parent_path()).acceptances().size(), std::size_t{2});
    const auto local = launcher.local_ubm();
    MNE_VERIFY(local.size() == 1 && local[0]["status"].to_string() == "verified");
    MNE_VERIFY(local[0]["revision"].to_string() == revision && local[0]["folder"].to_string() == utf8_from_path(folder));
    MNE_VERIFY(write_text_file(folder / "model.safetensors", std::string(checkpoint.size(), 'x')));
    MNE_VERIFY(launcher.local_ubm()[0]["status"].to_string() == "damaged");
    MNE_VERIFY(launcher.install_ubm(*release, consent));
    MNE_VERIFY(launcher.local_ubm()[0]["status"].to_string() == "verified");
    MNE_VERIFY(std::filesystem::remove(folder / "config.json"));
    MNE_VERIFY(launcher.local_ubm()[0]["status"].to_string() == "damaged");
    MNE_COMPARE(requests.size(), std::size_t{4});
}

//=============================================================================================================

void TestEngineLauncher::installsUpdatesRollsBackAndRemoves()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path repo = dir.path() / "repo";
    const std::filesystem::path manifest = publish(repo, {runtime("1.0.0"), tools("1.0.0", "1.0.0")}, 1, seed);
    Launcher launcher(options_for(dir.path(), utf8_from_path(manifest), seed));
    const InstallLayout& user = launcher.layout(InstallScope::User);

    std::vector<std::string> stages;
    LauncherTask task;
    task.progress = [&stages](const LauncherProgress& at) {
        if (std::ranges::find(stages, at.stage) == stages.end()) {
            stages.push_back(at.stage);
        }
    };
    auto installed = launcher.install({"tools"}, std::nullopt, task);
    MNE_VERIFY2(installed, installed ? "" : installed.error().message.c_str());
    // The dependency first, then the component
    MNE_COMPARE(installed->value("installed").to_array().size(), std::size_t{2});
    MNE_COMPARE(installed->value("installed")[0]["id"].to_std_string(), std::string("runtime"));
    MNE_COMPARE(text_of(user.version_dir("tools", "1.0.0") / "bin" / "mne_fake_tool"), std::string("tool 1.0.0"));
    // The runtime's exports are linked into the dependent
    MNE_COMPARE(text_of(user.version_dir("tools", "1.0.0") / "lib" / "libfake.so"), std::string("library 1.0.0"));
    MNE_COMPARE(text_of(user.version_dir("tools", "1.0.0") / "resources" / "settings.txt"), std::string("resource 1.0.0"));
    for (const char* stage : {"download", "verify", "unpack", "switch"}) {
        MNE_VERIFY2(std::ranges::find(stages, stage) != stages.end(), stage);
    }
    std::optional<InstalledComponent> record = launcher.find_installed("tools");
    MNE_VERIFY(record && record->managed() && record->current == "1.0.0" && record->previous.empty());
    MNE_COMPARE(record->versions.size(), std::size_t{1});
    MNE_COMPARE(record->versions[0].dependencies[0].version, std::string("1.0.0"));
    MNE_VERIFY(std::filesystem::equivalent(record->location, user.version_dir("tools", "1.0.0")));
#if !defined(_WIN32)
    MNE_COMPARE(text_of(user.component_dir("tools") / "current" / "bin" / "mne_fake_tool"), std::string("tool 1.0.0"));
#endif
    // The downloads are gone once installed; installing again changes nothing
    MNE_VERIFY(std::filesystem::is_empty(user.downloads_dir()));
    auto again = launcher.install({"tools"}, std::nullopt);
    MNE_VERIFY(again && again->value("installed").to_array().empty() && again->value("unchanged").to_array().size() == 1);

    // Version 2: the previous version stays for rollback
    publish(repo, {runtime("2.0.0"), tools("2.0.0", "2.0.0")}, 2, seed);
    Launcher second(options_for(dir.path(), utf8_from_path(manifest), seed));
    const JSONObject status = second.status(true);
    MNE_VERIFY(!status.contains("manifest_error"));
    MNE_COMPARE(status["manifest"]["serial"].to_integer(), std::int64_t{2});
    bool updateShown = false;
    for (const JSONValue& row : status["components"].to_array()) {
        updateShown = updateShown || (row["id"].to_string() == "tools" && row["update_available"].to_bool());
    }
    MNE_VERIFY(updateShown);
    // Cancelled once the runtime is updated, before the tools are: it changes nothing, the runtime goes back to 1.0.0
    bool runtimeSwitched = false;
    LauncherTask cancelling;
    cancelling.progress = [&runtimeSwitched](const LauncherProgress& at) {
        runtimeSwitched = runtimeSwitched || (at.component == "runtime" && at.stage == "switch");
    };
    cancelling.cancelled = [&runtimeSwitched]() {
        return runtimeSwitched;
    };
    MNE_COMPARE(error_code(second.update({"tools"}, cancelling)), std::string("cancelled"));
    MNE_VERIFY(runtimeSwitched);
    MNE_COMPARE(second.find_installed("runtime")->current, std::string("1.0.0"));
    MNE_VERIFY(second.find_installed("runtime")->previous.empty() && !std::filesystem::exists(user.version_dir("runtime", "2.0.0")));
    MNE_COMPARE(second.find_installed("tools")->current, std::string("1.0.0"));
#if !defined(_WIN32)
    MNE_COMPARE(text_of(user.component_dir("runtime") / "current" / "lib" / "libfake.so"), std::string("library 1.0.0"));
#endif
    auto updated = second.update({});
    MNE_VERIFY2(updated, updated ? "" : updated.error().message.c_str());
    record = second.find_installed("tools");
    MNE_VERIFY(record && record->current == "2.0.0" && record->previous == "1.0.0");
    MNE_COMPARE(text_of(user.version_dir("tools", "2.0.0") / "lib" / "libfake.so"), std::string("library 2.0.0"));
    MNE_VERIFY(std::filesystem::is_directory(user.version_dir("tools", "1.0.0")));
    MNE_COMPARE(second.find_installed("runtime")->current, std::string("2.0.0"));

    // Version 3: 1.0.0 is pruned, 2.0.0 kept
    publish(repo, {runtime("2.0.0"), tools("3.0.0", "2.0.0")}, 3, seed);
    Launcher third(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(third.update({"tools"}).has_value());
    MNE_VERIFY(!std::filesystem::exists(user.version_dir("tools", "1.0.0")));
    MNE_VERIFY(!std::filesystem::exists(user.component_dir("tools") / "files-1.0.0.json"));
    MNE_VERIFY(std::filesystem::is_directory(user.version_dir("tools", "2.0.0")));
    auto unchanged = third.update({"tools"});
    MNE_VERIFY(unchanged && unchanged->value("unchanged").to_array().contains(JSONValue("tools")));

    // Rollback swaps current and previous
    auto rolledBack = third.rollback({"tools"});
    MNE_VERIFY2(rolledBack, rolledBack ? "" : rolledBack.error().message.c_str());
    record = third.find_installed("tools");
    MNE_VERIFY(record && record->current == "2.0.0" && record->previous == "3.0.0");
#if !defined(_WIN32)
    MNE_COMPARE(text_of(user.component_dir("tools") / "current" / "bin" / "mne_fake_tool"), std::string("tool 2.0.0"));
#endif
    MNE_COMPARE(error_code(third.rollback({"runtime"})), std::string("required_by"));
    MNE_COMPARE(error_code(third.rollback({"sample-data"})), std::string("not_installed"));
    MNE_COMPARE(error_code(third.rollback({"missing"})), std::string("not_installed"));

    // The runtime is needed by the tools
    MNE_COMPARE(error_code(third.remove({"runtime"})), std::string("required_by"));
    auto removed = third.remove({"tools", "runtime"});
    MNE_VERIFY2(removed, removed ? "" : removed.error().message.c_str());
    MNE_VERIFY(removed->value("freed_bytes").to_integer() > 0);
    MNE_VERIFY(!std::filesystem::exists(user.component_dir("tools")));
    MNE_VERIFY(!third.find_installed("runtime").has_value());
    MNE_COMPARE(error_code(third.remove({"tools"})), std::string("not_installed"));
    MNE_COMPARE(error_code(third.install({"nothing"}, std::nullopt)), std::string("not_found"));
    MNE_COMPARE(error_code(third.update({"tools"})), std::string("not_installed"));
}

//=============================================================================================================

void TestEngineLauncher::refusesTamperedArchivesAndManifests()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path repo = dir.path() / "repo";

    // An archive that is not the one the manifest names: nothing is switched, the download is dropped
    FakeComponent tampered = runtime("1.0.0");
    tampered.sha256 = std::string(64, 'a');
    std::filesystem::path manifest = publish(repo, {tampered}, 1, seed);
    Launcher launcher(options_for(dir.path(), utf8_from_path(manifest), seed));
    auto refused = launcher.install({"runtime"}, std::nullopt);
    MNE_COMPARE(error_code(refused), std::string("checksum_mismatch"));
    MNE_COMPARE(refused.error().details["expected"].to_std_string(), std::string(64, 'a'));
    MNE_VERIFY(!launcher.find_installed("runtime").has_value());
    MNE_VERIFY(!std::filesystem::exists(launcher.layout(InstallScope::User).version_dir("runtime", "1.0.0")));
    MNE_VERIFY(std::filesystem::is_empty(launcher.layout(InstallScope::User).downloads_dir()));

    // A manifest changed after it was signed
    manifest = publish(repo, {runtime("1.0.0")}, 5, seed);
    std::string text = text_of(manifest);
    text.replace(text.find("Fake runtime"), 4, "Real");
    MNE_VERIFY(write_text_file(manifest, text).has_value());
    Launcher changed(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_COMPARE(error_code(changed.install({"runtime"}, std::nullopt)), std::string("signature_invalid"));

    // A manifest signed by a key nobody trusts
    publish(repo, {runtime("1.0.0")}, 5, mne::test::make_test_key());
    Launcher untrusted(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_COMPARE(error_code(untrusted.install({"runtime"}, std::nullopt)), std::string("signature_invalid"));

    // A manifest of another channel at the URL of this one
    publish(repo, {runtime("1.0.0")}, 5, seed, "beta");
    Launcher otherChannel(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_COMPARE(error_code(otherChannel.install({"runtime"}, std::nullopt)), std::string("manifest_invalid"));

    // An older manifest served again after a newer one was verified
    publish(repo, {runtime("1.0.0")}, 5, seed);
    Launcher current(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(current.manifest().has_value());
    publish(repo, {runtime("0.9.0")}, 4, seed);
    Launcher replayed(options_for(dir.path(), utf8_from_path(manifest), seed));
    auto stale = replayed.manifest();
    MNE_VERIFY(!stale && stale.error().code == "stale_manifest");
    MNE_COMPARE(stale.error().details["verified_serial"].to_integer(), std::int64_t{5});

    // Offline: the last verified manifest
    Launcher offline(options_for(dir.path(), utf8_from_path(dir.path() / "nowhere" / "manifest.json"), seed));
    auto cached = offline.manifest();
    MNE_VERIFY(cached && (*cached)->serial == 5);
    Launcher noCache(options_for(dir.path() / "fresh", utf8_from_path(dir.path() / "nowhere" / "manifest.json"), seed));
    auto unavailable = noCache.manifest();
    MNE_VERIFY(!unavailable && unavailable.error().code == "manifest_unavailable");
    MNE_COMPARE(unavailable.error().details["reason"].to_string(), std::string("not_published"));
    // The cached one is shown, and the reason it is
    MNE_VERIFY(offline.status(true)["manifest_error"]["hint"].to_string().find("is shown") != std::string::npos);
}

//=============================================================================================================

void TestEngineLauncher::waitsForRunningApplicationsAndAcquisition()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path repo = dir.path() / "repo";
    FakeComponent app{.id = "fake_app", .version = "1.0.0", .kind = "application", .files = {{"bin/mne_fake_app", "app 1"}}, .executables = {"mne_fake_app"}};
    const std::filesystem::path manifest = publish(repo, {app}, 1, seed);
    Launcher launcher(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(launcher.install({"fake_app"}, std::nullopt).has_value());
    app.version = "2.0.0";
    app.files = {{"bin/mne_fake_app", "app 2"}};
    publish(repo, {app}, 2, seed);

    // An instance file of the application (written by the frame of a running application)
    const std::int64_t pid = start_sleeper();
    MNE_VERIFY(pid > 0);
    ApplicationInstance instance;
    instance.application = "mne_fake_app";
    instance.version = "1.0.0";
    instance.pid = pid;
    MNE_VERIFY(write_instance_file(instance).has_value());
    Launcher second(options_for(dir.path(), utf8_from_path(manifest), seed));
    const std::optional<InstalledComponent> installed = second.find_installed("fake_app");
    MNE_VERIFY(installed.has_value());
    MNE_COMPARE(second.running_programs(*installed).size(), std::size_t{1});
    auto refused = second.update({"fake_app"});
    MNE_COMPARE(error_code(refused), std::string("application_running"));
    MNE_COMPARE(refused.error().details["running"].to_array().size(), std::size_t{1});
    MNE_COMPARE(error_code(second.remove({"fake_app"})), std::string("application_running"));
    MNE_COMPARE(second.find_installed("fake_app")->current, std::string("1.0.0"));

    // With a wait, the update goes ahead once the application has closed
    std::thread closer([pid]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        end(pid);
    });
    LauncherTask patient;
    int waits = 0;
    patient.wait = std::chrono::seconds(30);
    patient.progress = [&waits](const LauncherProgress& at) {
        waits += at.stage == "wait" ? 1 : 0;
    };
    auto updated = second.update({"fake_app"}, patient);
    closer.join();
    MNE_VERIFY2(updated, updated ? "" : updated.error().message.c_str());
    MNE_VERIFY(waits > 0);
    MNE_COMPARE(second.find_installed("fake_app")->current, std::string("2.0.0"));

    // The acquisition lockout of MNE Scan: an instance with an open device stops every change
    const std::int64_t scanPid = start_sleeper();
    ApplicationInstance scan;
    scan.application = "mne_scan";
    scan.version = "3.0.0";
    scan.pid = scanPid;
    scan.devices = {"meg"};
    MNE_VERIFY(write_instance_file(scan).has_value());
    const std::string reason = acquisition_lockout();
    MNE_VERIFY2(reason.find("mne_scan") != std::string::npos && reason.find("meg") != std::string::npos, reason.c_str());
    MNE_COMPARE(error_code(second.rollback({"fake_app"})), std::string("locked_out"));
    MNE_COMPARE(error_code(second.remove({"fake_app"})), std::string("locked_out"));
    MNE_VERIFY(second.status(false)["locked_out"].to_string().find("meg") != std::string::npos);
    end(scanPid);
    MNE_VERIFY(acquisition_lockout().empty());

    // An application's own lockout (in its process: a recording runs)
    second.set_lockout([]() { return std::string("a recording runs"); });
    auto locked = second.rollback({"fake_app"});
    MNE_COMPARE(error_code(locked), std::string("locked_out"));
    MNE_COMPARE(locked.error().details["locked_out"].to_std_string(), std::string("a recording runs"));
    second.set_lockout({});
    MNE_VERIFY(second.rollback({"fake_app"}).has_value());

    // A program that runs from the component's folder, found by its executable (no instance file)
    // (Linux: a copy of the system's sleep is the component's program; macOS: a copy of this test, which sleeps with
    // kSleepChild, as macOS kills a copy of its own sleep for its signature and writes a crash report)
#if !defined(_WIN32)
#if defined(__APPLE__)
    const std::filesystem::path sleepProgram = self();
    const std::vector<std::string> sleepArguments{kSleepChild};
#else
    std::filesystem::path sleepProgram = "/bin/sleep";
    if (!std::filesystem::exists(sleepProgram)) {
        sleepProgram = "/usr/bin/sleep";
    }
    const std::vector<std::string> sleepArguments{"60"};
#endif
    FakeComponent sleeper{.id = "sleeper", .version = "1.0.0", .kind = "tool", .files = {}, .executables = {"mne_sleeper"}};
    sleeper.files.emplace_back("bin/mne_sleeper", text_of(sleepProgram));
    publish(repo, {sleeper}, 3, seed);
    Launcher third(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(third.install({"sleeper"}, std::nullopt).has_value());
    const std::filesystem::path program = third.layout(InstallScope::User).version_dir("sleeper", "1.0.0") / "bin" / "mne_sleeper";
    const auto running = start_detached_process(program, sleepArguments);
    MNE_VERIFY2(running, running ? "" : running.error().what());
    MNE_TRY_VERIFY(!third.running_programs(*third.find_installed("sleeper")).empty());
    MNE_COMPARE(error_code(third.remove({"sleeper"})), std::string("application_running"));
    end(running.value_or(0));
    MNE_VERIFY(third.remove({"sleeper"}).has_value());
#endif
}

//=============================================================================================================

void TestEngineLauncher::resumesAnInterruptedDownload()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path repo = dir.path() / "repo";
    FakeComponent big = runtime("1.0.0");
    std::string payload(300000, 'p');
    for (std::size_t i = 0; i < payload.size(); i += 7) {
        payload[i] = static_cast<char>('a' + (i % 26));
    }
    big.files.emplace_back("lib/libbig.so", payload);
    publish(repo, {big}, 1, seed);
    mne::test::TestHttpServer server(repo);
    MNE_VERIFY(server.listening());
    Launcher launcher(options_for(dir.path(), server.url("manifest.json"), seed));

    // The first transfer stops after 100000 bytes: the part stays
    server.cut("archives/runtime-1.0.0.tar.gz", 100000);
    auto interrupted = launcher.install({"runtime"}, std::nullopt);
    if (!interrupted && interrupted.error().code == "manifest_unavailable") {
        MNE_SKIP("curl is not available to download over http");
    }
    MNE_COMPARE(error_code(interrupted), std::string("download_failed"));
    const std::filesystem::path downloads = launcher.layout(InstallScope::User).downloads_dir();
    std::uint64_t partBytes = 0;
    for (const auto& entry : std::filesystem::directory_iterator(downloads)) {
        partBytes += std::filesystem::file_size(entry.path());
    }
    MNE_COMPARE(partBytes, std::uint64_t{100000});
    MNE_VERIFY(!launcher.find_installed("runtime").has_value());

    // The second asks only for the rest
    auto resumed = launcher.install({"runtime"}, std::nullopt);
    MNE_VERIFY2(resumed, resumed ? "" : resumed.error().message.c_str());
    MNE_COMPARE(text_of(launcher.layout(InstallScope::User).version_dir("runtime", "1.0.0") / "lib" / "libbig.so"), payload);
    const std::vector<std::string> requests = server.requests();
    MNE_VERIFY(std::ranges::find(requests, std::string("GET /archives/runtime-1.0.0.tar.gz")) != requests.end());
    MNE_VERIFY(std::ranges::find(requests, std::string("GET /archives/runtime-1.0.0.tar.gz bytes=100000-")) != requests.end());
    MNE_VERIFY(std::ranges::find(requests, std::string("GET /manifest.json.sig")) != requests.end());

    // An archive the server does not have (HTTP 404) is named as missing, not as a network failure (LA-005)
    FakeComponent tool = tools("1.0.0", "1.0.0");
    publish(repo, {big, tool}, 2, seed);
    std::filesystem::remove(repo / "archives" / "tools-1.0.0.tar.gz");
    Launcher missing(options_for(dir.path(), server.url("manifest.json"), seed));
    auto absent = missing.install({"tools"}, std::nullopt);
    MNE_COMPARE(error_code(absent), std::string("download_failed"));
    MNE_VERIFY2(absent.error().message.find("is missing") != std::string::npos, absent.error().message.c_str());
    MNE_VERIFY2(absent.error().hint.find("network") == std::string::npos, absent.error().hint.c_str());
    MNE_VERIFY(absent.error().details["cause"].to_string().find("HTTP 404") != std::string::npos);

    // A channel that is not published (HTTP 404) is named so, without blaming the network (LA-001)
    Launcher unpublished(options_for(dir.path() / "fresh", server.url("beta/manifest.json"), seed));
    auto none = unpublished.manifest();
    MNE_VERIFY(!none && none.error().code == "manifest_unavailable");
    MNE_COMPARE(none.error().details["reason"].to_string(), std::string("not_published"));
    MNE_VERIFY2(none.error().message.find("has no catalog") != std::string::npos, none.error().message.c_str());
    MNE_VERIFY2(none.error().hint.find("network") == std::string::npos, none.error().hint.c_str());
}

//=============================================================================================================

void TestEngineLauncher::adoptsCopiesInstalledByHand()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    FakeComponent app{.id = "fake_app", .version = "3.0.0", .kind = "application", .files = {{"bin/mne_fake_app", "app"}}, .executables = {"mne_fake_app"}, .suite = true};
    FakeComponent viewer{.id = "viewer", .version = "3.0.0", .kind = "application", .files = {{"bin/mne_viewer", "viewer"}}, .executables = {"mne_viewer"}};
    const std::filesystem::path manifest = publish(dir.path() / "repo", {runtime("3.0.0"), tools("3.0.0", "3.0.0"), app, viewer}, 1, seed);

    // A suite unpacked by hand (bin/ with the tools), an app bundle, and an AppImage
    const std::filesystem::path handmade = dir.path() / "handmade";
    const std::filesystem::path applications = dir.path() / "Applications";
    std::filesystem::create_directories(handmade / "bin");
    std::filesystem::create_directories(handmade / "resources");
    std::filesystem::create_directories(applications / "mne_viewer.app" / "Contents");
#if defined(_WIN32)
    MNE_VERIFY(write_text_file(handmade / "bin" / "mne_fake_tool.exe", "tool").has_value());
#else
    MNE_VERIFY(write_text_file(handmade / "bin" / "mne_fake_tool", "tool").has_value());
#endif
    MNE_VERIFY(write_text_file(handmade / "resources" / "installation.json", "{\"kind\": \"portable\", \"version\": \"2.9.0\"}").has_value());
    MNE_VERIFY(write_text_file(applications / "mne_viewer.app" / "Contents" / "Info.plist",
                               "<plist><dict><key>CFBundleShortVersionString</key>\n<string>2.8.1</string></dict></plist>")
                   .has_value());
    MNE_VERIFY(write_text_file(applications / "MNE-CPP-2.7.0-x86_64.AppImage", "ELF").has_value());

    Launcher::Options options = options_for(dir.path(), utf8_from_path(manifest), seed);
    options.discovery_roots = std::vector<std::filesystem::path>{handmade, applications};
    Launcher launcher(options);
    MNE_VERIFY(launcher.discover().empty()); // no manifest verified yet
    MNE_VERIFY(launcher.manifest().has_value());
    const std::vector<InstalledComponent> adopted = launcher.discover();
    MNE_COMPARE(adopted.size(), std::size_t{3});
    const std::optional<InstalledComponent> tool = launcher.find_installed("tools");
    MNE_VERIFY(tool && !tool->managed() && tool->origin == "portable" && tool->current == "2.9.0");
    MNE_VERIFY(std::filesystem::equivalent(tool->location, handmade));
    const std::optional<InstalledComponent> bundle = launcher.find_installed("viewer");
    MNE_VERIFY(bundle && bundle->origin == "bundle" && bundle->current == "2.8.1");
    const std::optional<InstalledComponent> fromAppImage = launcher.find_installed("fake_app");
    MNE_VERIFY(fromAppImage && fromAppImage->origin == "appimage" && fromAppImage->current == "2.7.0");

    // The launcher does not remove what it did not install; an update installs its own copy beside it
    MNE_COMPARE(error_code(launcher.remove({"tools"})), std::string("not_managed"));
    auto updated = launcher.update({"tools"});
    MNE_VERIFY2(updated, updated ? "" : updated.error().message.c_str());
    MNE_COMPARE(updated->value("superseded")[0]["origin"].to_std_string(), std::string("portable"));
    MNE_VERIFY(launcher.find_installed("tools")->managed());
    MNE_VERIFY(std::filesystem::exists(handmade / "resources" / "installation.json"));

    // A copy that is gone is forgotten
    std::filesystem::remove_all(applications / "mne_viewer.app");
    launcher.discover();
    MNE_VERIFY(!launcher.find_installed("viewer").has_value());
}

//=============================================================================================================

void TestEngineLauncher::repairsDamagedFiles()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0", "1.0.0")}, 1, seed);
    Launcher launcher(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(launcher.install({"tools"}, std::nullopt).has_value());
    const std::filesystem::path folder = launcher.layout(InstallScope::User).version_dir("tools", "1.0.0");

    auto intact = launcher.repair({});
    MNE_VERIFY(intact && intact->value("repaired").to_array().empty() && intact->value("intact").to_array().size() == 2);

    MNE_VERIFY(write_text_file(folder / "bin" / "mne_fake_tool", "changed").has_value());
    std::filesystem::remove(folder / "share" / "readme.txt");
    auto repaired = launcher.repair({"tools"});
    MNE_VERIFY2(repaired, repaired ? "" : repaired.error().message.c_str());
    const JSONArray damaged = repaired->value("repaired")[0]["damaged"].to_array();
    MNE_COMPARE(damaged.size(), std::size_t{2});
    MNE_VERIFY(damaged.contains(JSONValue("bin/mne_fake_tool")) && damaged.contains(JSONValue("share/readme.txt")));
    MNE_COMPARE(text_of(folder / "bin" / "mne_fake_tool"), std::string("tool 1.0.0"));
    MNE_COMPARE(text_of(folder / "share" / "readme.txt"), std::string("readme"));
    MNE_COMPARE(text_of(folder / "lib" / "libfake.so"), std::string("library 1.0.0"));
    MNE_COMPARE(error_code(launcher.repair({"missing"})), std::string("not_installed"));
}

//=============================================================================================================

void TestEngineLauncher::stagesItsOwnUpdate()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path repo = dir.path() / "repo";
    const auto launcherComponent = [](const std::string& version) {
        return FakeComponent{.id = "launcher", .version = version, .kind = "application", .files = {{"bin/mne_launcher", "launcher " + version}}, .executables = {"mne_launcher"}};
    };
    std::filesystem::path manifest = publish(repo, {launcherComponent("1.0.0"), runtime("1.0.0")}, 1, seed);
    MNE_VERIFY(Launcher(options_for(dir.path(), utf8_from_path(manifest), seed)).install({"launcher"}, std::nullopt).has_value());

    // The launcher that runs from its component stages the new version; the next start switches to it
    manifest = publish(repo, {launcherComponent("2.0.0"), runtime("1.0.0")}, 2, seed, "stable", "2.0.0");
    Launcher::Options options = options_for(dir.path(), utf8_from_path(manifest), seed);
    options.launcher_version = "1.0.0";
    options.self_executable = InstallLayout::at_root(dir.path() / "user").version_dir("launcher", "1.0.0") / "bin" / "mne_launcher";
    Launcher running(options);
    // This manifest needs launcher 2.0.0 for everything else
    MNE_COMPARE(error_code(running.install({"runtime"}, std::nullopt)), std::string("launcher_too_old"));
    auto staged = running.update({});
    MNE_VERIFY2(staged, staged ? "" : staged.error().message.c_str());
    MNE_VERIFY(staged->value("installed")[0]["staged"].to_bool());
    std::optional<InstalledComponent> self = running.find_installed("launcher");
    MNE_VERIFY(self && self->current == "1.0.0" && self->staged == "2.0.0");
    MNE_VERIFY(running.status(false)["components"][0]["installed"]["staged"].to_string() == "2.0.0");

    auto applied = running.apply_staged_update();
    MNE_VERIFY(applied && applied->value_or("") == "2.0.0");
    self = running.find_installed("launcher");
    MNE_VERIFY(self && self->current == "2.0.0" && self->previous == "1.0.0" && self->staged.empty());
    auto nothing = running.apply_staged_update();
    MNE_VERIFY(nothing && !nothing->has_value());
}

//=============================================================================================================

void TestEngineLauncher::keepsScopesAndHandsOffElevation()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = publish(dir.path() / "repo", {runtime("1.0.0")}, 1, seed);
    Launcher::Options options = options_for(dir.path(), utf8_from_path(manifest), seed);
    // Everyone's folder cannot be made: its parent is a file
    MNE_VERIFY(write_text_file(dir.path() / "blocked", "file").has_value());
    options.system_layout = InstallLayout::at_root(dir.path() / "blocked" / "system", InstallScope::AllUsers);
    Launcher launcher(options);

    auto refused = launcher.install({"runtime"}, InstallScope::AllUsers);
    MNE_COMPARE(error_code(refused), std::string("elevation_required"));
    MNE_COMPARE(refused.error().details["operation"].to_std_string(), std::string("install"));
    std::vector<std::string> handedOff;
    launcher.set_elevation([&handedOff](std::string_view operation, const std::vector<std::string>& ids) -> LauncherExpected<JSONObject> {
        handedOff.emplace_back(operation);
        return JSONObject{{"elevated", JSONArray::from_string_list(ids)}};
    });
    auto elevated = launcher.install({"runtime"}, InstallScope::AllUsers);
    MNE_VERIFY(elevated && elevated->value("elevated")[0].to_string() == "runtime");
    MNE_VERIFY(handedOff.size() == 1 && handedOff[0] == "install");

    // The scope of new components is remembered; an installed one keeps its own
    MNE_VERIFY(launcher.default_scope() == InstallScope::User);
    MNE_VERIFY(launcher.set_default_scope(InstallScope::AllUsers).has_value());
    MNE_VERIFY(launcher.default_scope() == InstallScope::AllUsers);
    MNE_VERIFY(launcher.set_default_scope(InstallScope::User).has_value());
    MNE_VERIFY(launcher.install({"runtime"}, std::nullopt).has_value());
    MNE_VERIFY(launcher.find_installed("runtime")->scope == InstallScope::User);
    MNE_VERIFY(launcher.set_default_scope(InstallScope::AllUsers).has_value());
    MNE_VERIFY(launcher.install({"runtime"}, std::nullopt).has_value()); // unchanged, no elevation asked
    MNE_COMPARE(handedOff.size(), std::size_t{1});

    // The channel: the person's choice, a run's, and the administrator's pin
    MNE_VERIFY(launcher.channel() == LauncherChannel::Stable);
    MNE_VERIFY(launcher.set_channel(LauncherChannel::Beta).has_value());
    MNE_VERIFY(launcher.channel() == LauncherChannel::Beta && !launcher.channel_managed());
    MNE_VERIFY(launcher.manifest_url() == utf8_from_path(manifest));
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", "{\"launcher\": {\"channel\": \"nightly\", \"manifest_url\": \"https://mirror.example.org/{channel}/manifest.json\"}}")
                   .has_value());
    Launcher::Options pinned = options_for(dir.path(), "", seed);
    pinned.use_policy_files = true;
    pinned.policy_files = {dir.path() / "policy.json"};
    pinned.channel = LauncherChannel::Stable;
    Launcher managed(pinned);
    MNE_VERIFY(managed.channel() == LauncherChannel::Nightly && managed.channel_managed());
    MNE_COMPARE(managed.manifest_url(), std::string("https://mirror.example.org/nightly/manifest.json"));
    auto refusedChannel = managed.set_channel(LauncherChannel::Stable);
    MNE_VERIFY(!refusedChannel && refusedChannel.error().code == "managed");
    Launcher::Options defaults = options_for(dir.path(), "", seed);
    defaults.channel = LauncherChannel::Beta;
    MNE_COMPARE(Launcher(defaults).manifest_url(), std::string("https://mne-cpp.github.io/launcher/beta/manifest.json"));

    // The policy trusts a mirror's key
    const Ed25519Seed mirror = mne::test::make_test_key();
    MNE_VERIFY(write_text_file(dir.path() / "keys.json", std::format("{{\"launcher\": {{\"trusted_keys\": [\"{}\"]}}}}", to_hex(ed25519_public_key(mirror)))).has_value());
    Launcher::Options withPolicy = options_for(dir.path(), "", seed);
    withPolicy.use_policy_files = true;
    withPolicy.policy_files = {dir.path() / "keys.json"};
    const std::vector<TrustedKey> keys = Launcher(withPolicy).trusted_keys();
    MNE_VERIFY(std::ranges::any_of(keys, [&mirror](const TrustedKey& k) { return k.key == ed25519_public_key(mirror) && k.source.find("keys.json") != std::string::npos; }));

    // The platform's folders
    const InstallLayout user = InstallLayout::for_scope(InstallScope::User);
    const InstallLayout everyone = InstallLayout::for_scope(InstallScope::AllUsers);
    MNE_VERIFY(!user.components.empty() && !everyone.components.empty() && user.components != everyone.components);
    MNE_VERIFY(utf8_from_path(user.components).find("MNE-CPP") != std::string::npos || utf8_from_path(user.components).find("mne-cpp") != std::string::npos);
    MNE_COMPARE(user.to_json()["scope"].to_std_string(), std::string("user"));
}

//=============================================================================================================

void TestEngineLauncher::runsTheRegistryCommands()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0", "1.0.0")}, 1, seed);
    auto launcher = std::make_shared<Launcher>(options_for(dir.path(), utf8_from_path(manifest), seed));

    // For a host with jobs, the changes are jobs with their work
    std::vector<LauncherCommand> commands = launcher_commands(launcher);
    MNE_COMPARE(commands.size(), std::size_t{11});
    for (const LauncherCommand& command : commands) {
        MNE_VERIFY2((command.entry.kind == CommandKind::Job) == static_cast<bool>(command.work), command.entry.id.c_str());
        MNE_VERIFY2(command.entry.kind == CommandKind::Job || static_cast<bool>(command.entry.handler), command.entry.id.c_str());
    }
    const auto install = std::ranges::find(commands, std::string("launcher.install"), [](const LauncherCommand& c) { return c.entry.id; });
    int reports = 0;
    LauncherTask task;
    task.progress = [&reports](const LauncherProgress&) {
        ++reports;
    };
    const CommandOutcome done = install->work(JSONObject{{"components", JSONArray{"runtime"}}}, task);
    MNE_VERIFY(done && reports > 0);

    // For a host without jobs they run on the invoking thread
    CommandRegistry registry;
    MNE_COMPARE(add_launcher_commands(registry, launcher).value_or(0), std::size_t{11});
    MNE_VERIFY(!add_launcher_commands(registry, nullptr).has_value());
    MNE_VERIFY(registry.find("launcher.install")->kind == CommandKind::Command);
    const CommandOutcome installed = registry.invoke("launcher.install", JSONObject{{"components", JSONArray{"tools"}}, {"scope", "user"}});
    MNE_VERIFY2(installed, installed ? "" : installed.error().message.c_str());
    const CommandOutcome listed = registry.invoke("launcher.list");
    MNE_COMPARE(listed.value_or(JSONValue()).to_object()["components"].to_array().size(), std::size_t{2});
    MNE_COMPARE(registry.invoke("launcher.list", JSONObject{{"available", true}}).value_or(JSONValue()).to_object()["components"].to_array().size(), std::size_t{2});
    MNE_COMPARE(registry.invoke("launcher.status", JSONObject{{"online", false}}).value_or(JSONValue()).to_object()["channel"].to_std_string(), std::string("stable"));
    MNE_COMPARE(command_code(registry.invoke("launcher.install", JSONObject{{"components", JSONArray{"nothing"}}})), std::string("not_found"));
    MNE_COMPARE(command_code(registry.invoke("launcher.install", JSONObject{{"components", JSONArray{}}})), std::string("invalid_params"));
    MNE_VERIFY(registry.invoke("launcher.update", JSONObject{{"components", JSONArray{"tools"}}}).has_value());
    MNE_VERIFY(registry.invoke("launcher.update_all").has_value());
    MNE_VERIFY(registry.invoke("launcher.repair").has_value());
    MNE_COMPARE(command_code(registry.invoke("launcher.rollback", JSONObject{{"components", JSONArray{"tools"}}})), std::string("nothing_to_roll_back"));
    MNE_COMPARE(registry.invoke("launcher.channel", JSONObject{{"value", "nightly"}}).value_or(JSONValue()).to_object()["value"].to_std_string(), std::string("nightly"));
    MNE_COMPARE(registry.invoke("launcher.channel").value_or(JSONValue()).to_object()["value"].to_std_string(), std::string("nightly"));
    MNE_COMPARE(registry.invoke("launcher.scope", JSONObject{{"value", "all"}}).value_or(JSONValue()).to_object()["value"].to_std_string(), std::string("all"));
    MNE_COMPARE(registry.invoke("launcher.scope").value_or(JSONValue()).to_object()["value"].to_std_string(), std::string("all"));
    const CommandOutcome removed = registry.invoke("launcher.remove", JSONObject{{"components", JSONArray{"tools", "runtime"}}, {"wait", 0}});
    MNE_VERIFY2(removed, removed ? "" : removed.error().message.c_str());
    const JSONObject exported = registry.to_json();
    MNE_COMPARE(exported["commands"].to_array().size(), std::size_t{11});
}

//=============================================================================================================

void TestEngineLauncher::handlesLocksUrlsLeftoversAndArchiveSignatures()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    // A repository in a folder with a space, read through a file URL
    const std::filesystem::path repo = dir.path() / "my repo";
    FakeComponent signedRuntime = runtime("1.0.0");
    signedRuntime.signed_by = seed;
    const std::filesystem::path manifest = publish(repo, {signedRuntime, tools("1.0.0", "1.0.0")}, 1, seed);
    std::string url = "file://" + utf8_from_path(manifest);
#if defined(_WIN32)
    std::ranges::replace(url, '\\', '/');
    url.insert(7, "/");
#endif
    const std::size_t space = url.find(' ');
    url.replace(space, 1, "%20");
    Launcher launcher(options_for(dir.path(), url, seed));

    // Another launcher (a running process) holds the lock; one that ended left it behind
    const InstallLayout& user = launcher.layout(InstallScope::User);
    std::filesystem::create_directories(user.state / "launcher.lock");
    const std::int64_t other = start_sleeper();
    MNE_VERIFY(write_text_file(user.state / "launcher.lock" / "pid", std::to_string(other)).has_value());
    MNE_COMPARE(error_code(launcher.install({"runtime"}, std::nullopt)), std::string("busy"));
    end(other);

    // A partial download longer than the archive is no part of it
    const std::filesystem::path archive = repo / "archives" / "runtime-1.0.0.tar.gz";
    const std::string sha = to_hex(SHA256::hash(read_file_bytes(archive).value_or(std::vector<std::byte>{})));
    std::filesystem::create_directories(user.downloads_dir());
    MNE_VERIFY(write_text_file(user.downloads_dir() / (sha + ".part"), std::string(std::filesystem::file_size(archive) + 10, 'x')).has_value());
    auto installed = launcher.install({"runtime"}, std::nullopt);
    MNE_VERIFY2(installed, installed ? "" : installed.error().message.c_str());
    MNE_COMPARE(launcher.find_installed("runtime")->current, std::string("1.0.0"));
    MNE_VERIFY(!std::filesystem::exists(user.state / "launcher.lock"));

    // An archive signed by a key that is not trusted
    FakeComponent badlySigned = runtime("2.0.0");
    badlySigned.signed_by = mne::test::make_test_key();
    publish(repo, {badlySigned}, 2, seed);
    Launcher second(options_for(dir.path(), url, seed));
    MNE_COMPARE(error_code(second.update({"runtime"})), std::string("signature_invalid"));
    MNE_COMPARE(second.find_installed("runtime")->current, std::string("1.0.0"));

    // Discovery in the platform's places finds none of these test components
    Launcher::Options everywhere = options_for(dir.path(), url, seed);
    everywhere.discovery_roots.reset();
    Launcher looking(everywhere);
    MNE_VERIFY(looking.manifest().has_value());
    MNE_VERIFY(looking.discover().empty());
}

//=============================================================================================================

void TestEngineLauncher::registersAtLoginOnEveryPlatform()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path program = dir.path() / "MNE CPP" / "bin" / "mne_launcher_gui";
    const std::vector<std::string> arguments{"--background", "--root", "/a folder/with \"quotes\" and $100%"};
    std::vector<std::string> command{utf8_from_path(program)};
    command.insert(command.end(), arguments.begin(), arguments.end());
    for (const char* platform : {"macos", "linux", "windows"}) {
        const std::filesystem::path home = dir.path() / platform;
        LauncherAutostart autostart(AutostartOptions{.platform = platform, .root = home, .home = {}, .config = {}, .dry_run = false});
        MNE_VERIFY2(!autostart.state().registered, platform);
        // A dry run writes nothing
        LauncherAutostart dry(AutostartOptions{.platform = platform, .root = home, .home = {}, .config = {}, .dry_run = true});
        auto planned = dry.enable(program, arguments);
        MNE_VERIFY2(planned && planned->changed && planned->registered && planned->dry_run, platform);
        MNE_VERIFY2(!std::filesystem::exists(autostart.location()), platform);
        // Registered, read back as it was written, idempotent, and removed again
        auto enabled = autostart.enable(program, arguments);
        MNE_VERIFY2(enabled && enabled->changed, platform);
        MNE_VERIFY2(std::filesystem::is_regular_file(autostart.location()), platform);
        const AutostartEntry state = autostart.state();
        MNE_VERIFY2(state.registered, platform);
        MNE_COMPARE(state.command, command);
        MNE_VERIFY2(!autostart.enable(program, arguments)->changed, platform);
        MNE_COMPARE(autostart.command_of(autostart.content(command)), command);
        MNE_VERIFY(state.to_json()["registered"].to_bool());
        auto disabled = autostart.disable();
        MNE_VERIFY2(disabled && disabled->changed && !disabled->registered, platform);
        MNE_VERIFY2(!autostart.state().registered, platform);
        MNE_VERIFY2(!autostart.disable()->changed, platform);
    }
    // Where each platform keeps it, below the root
    const std::filesystem::path home = dir.path() / "where";
    LauncherAutostart mac(AutostartOptions{.platform = "macos", .root = home, .home = {}, .config = {}, .dry_run = false});
    MNE_COMPARE(mac.mechanism(), AutostartMechanism::LaunchAgent);
    MNE_COMPARE(mac.location(), home / "Library" / "LaunchAgents" / "org.mne-cpp.mne-launcher.plist");
    MNE_VERIFY(mac.content(command).find("<key>RunAtLoad</key>") != std::string::npos);
    LauncherAutostart xdg(AutostartOptions{.platform = "linux", .root = home, .home = {}, .config = {}, .dry_run = false});
    MNE_COMPARE(xdg.mechanism(), AutostartMechanism::XdgAutostart);
    MNE_COMPARE(xdg.location(), home / ".config" / "autostart" / "org.mne-cpp.mne-launcher.desktop");
    MNE_VERIFY(xdg.content(command).find("X-GNOME-Autostart-enabled=true") != std::string::npos);
    LauncherAutostart windows(AutostartOptions{.platform = "windows", .root = home, .home = {}, .config = {}, .dry_run = false});
    MNE_COMPARE(windows.mechanism(), AutostartMechanism::RunKey);
    MNE_COMPARE(windows.location(), home / "registry" / "HKCU-Run.json");
    MNE_COMPARE(windows.content({"C:\\Program Files\\x.exe", "a\\\\\"b", ""}), std::string("\"C:\\Program Files\\x.exe\" \"a\\\\\\\\\\\"b\" \"\""));
    MNE_COMPARE(windows.command_of("\"C:\\Program Files\\x.exe\" \"a\\\\\\\\\\\"b\" \"\""), (std::vector<std::string>{"C:\\Program Files\\x.exe", "a\\\\\"b", ""}));
    MNE_COMPARE(std::string(autostart_mechanism_name(AutostartMechanism::RunKey)), std::string("run_key"));
    MNE_COMPARE(std::string(autostart_mechanism_name(AutostartMechanism::XdgAutostart)), std::string("xdg_autostart"));
    MNE_COMPARE(std::string(autostart_mechanism_name(AutostartMechanism::LaunchAgent)), std::string("launch_agent"));
    // Without a root the person's places: a home and XDG_CONFIG_HOME given
    LauncherAutostart given(AutostartOptions{.platform = "linux", .root = {}, .home = home / "h", .config = home / "c", .dry_run = true});
    MNE_COMPARE(given.location(), home / "c" / "autostart" / "org.mne-cpp.mne-launcher.desktop");
    LauncherAutostart defaulted(AutostartOptions{.platform = "macos", .root = {}, .home = home / "h", .config = {}, .dry_run = true});
    MNE_COMPARE(defaulted.location(), home / "h" / "Library" / "LaunchAgents" / "org.mne-cpp.mne-launcher.plist");
#if !defined(_WIN32)
    // The Run key itself exists only on Windows
    LauncherAutostart registry(AutostartOptions{.platform = "windows", .root = {}, .home = home / "h", .config = {}, .dry_run = false});
    MNE_VERIFY(!registry.enable(program, arguments).has_value());
    MNE_VERIFY(!registry.state().registered);
    MNE_VERIFY(!registry.disable().has_value() || !registry.state().registered);
#endif
}

//=============================================================================================================

void TestEngineLauncher::schedulesUpdateChecks()
{
    using Clock = UpdateSchedule::Clock;
    const Clock::time_point t0 = Clock::time_point(std::chrono::seconds(1765584000));
    UpdateSchedule schedule;
    // Never checked: due at once
    MNE_VERIFY(schedule.due(t0));
    MNE_COMPARE(schedule.wait(t0).count(), std::int64_t{0});
    // At most once a day after a check that worked
    schedule.checked(t0);
    MNE_VERIFY(!schedule.due(t0 + std::chrono::hours(23)));
    MNE_VERIFY(schedule.due(t0 + std::chrono::hours(24)));
    MNE_COMPARE(schedule.wait(t0 + std::chrono::hours(20)), std::chrono::milliseconds(std::chrono::hours(4)));
    // A clock set back by more than a day does not postpone the next check for ever
    MNE_VERIFY(schedule.due(t0 - std::chrono::hours(2)));
    // Back-off after failures: 15, 30, 60 minutes, ... at most a day
    schedule.failed(t0, "offline");
    MNE_COMPARE(schedule.failures, 1);
    MNE_COMPARE(schedule.last_error, std::string("offline"));
    MNE_COMPARE(schedule.next_check - t0, Clock::duration(std::chrono::minutes(15)));
    schedule.failed(t0, "offline");
    MNE_COMPARE(schedule.next_check - t0, Clock::duration(std::chrono::minutes(30)));
    schedule.failed(t0, "offline");
    MNE_COMPARE(schedule.next_check - t0, Clock::duration(std::chrono::minutes(60)));
    for (int i = 0; i < 40; ++i) {
        schedule.failed(t0, "server");
    }
    MNE_COMPARE(schedule.next_check - t0, Clock::duration(std::chrono::hours(24)));
    // It survives its file
    const UpdateSchedule read = UpdateSchedule::from_json(schedule.to_json());
    MNE_COMPARE(read.failures, schedule.failures);
    MNE_COMPARE(read.next_check, schedule.next_check);
    MNE_COMPARE(read.last_check, t0);
    schedule.checked(t0 + std::chrono::hours(1));
    MNE_COMPARE(schedule.failures, 0);
    MNE_VERIFY(schedule.last_error.empty());
    MNE_COMPARE(UpdateSchedule{}.to_json()["next_check"].to_std_string(), std::string());

    // The network: metered connections only with "always"
    LauncherBackgroundSettings settings;
    MNE_VERIFY(settings.enabled && settings.downloads == "unmetered" && !settings.install);
    MNE_VERIFY(settings.may_download(NetworkState{}));
    MNE_VERIFY(!settings.may_download(NetworkState{.online = true, .metered = true, .source = "windows"}));
    MNE_VERIFY(!settings.may_download(NetworkState{.online = false, .metered = false, .source = "windows"}));
    settings.downloads = "always";
    MNE_VERIFY(settings.may_download(NetworkState{.online = true, .metered = true, .source = "windows"}));
    const NetworkState probed = probe_network_state();
    MNE_VERIFY(!probed.source.empty());
    const NetworkState metered{.online = false, .metered = true, .source = "x"};
    MNE_VERIFY(metered.to_json()["metered"].to_bool());

    // The settings of settings.json, the policy wins for "background"
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path file = dir.path() / "settings.json";
    MNE_VERIFY(write_setting(file, "launcher", "background", false).has_value());
    MNE_VERIFY(write_setting(file, "launcher", "background_downloads", "always").has_value());
    MNE_VERIFY(write_setting(file, "launcher", "background_install", true).has_value());
    LauncherBackgroundSettings read_back = LauncherBackgroundSettings::read(file, {});
    MNE_VERIFY(!read_back.enabled && !read_back.managed && read_back.downloads == "always" && read_back.install);
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", R"({"launcher": {"background": true}})").has_value());
    const std::vector<std::filesystem::path> policies{dir.path() / "policy.json"};
    read_back = LauncherBackgroundSettings::read(file, policies);
    MNE_VERIFY(read_back.enabled && read_back.managed);

    // The state file
    LauncherBackgroundState state;
    state.pid = current_process_id();
    state.updates = {"mne_scan"};
    state.downloaded = {"mne_scan", "runtime"};
    state.gateway = true;
    state.gateway_port = 4711;
    state.schedule.checked(t0);
    const std::filesystem::path stateFile = LauncherBackgroundState::file_of(InstallLayout::at_root(dir.path() / "root"));
    MNE_COMPARE(stateFile, dir.path() / "root" / "launcher-state" / "background.json");
    MNE_VERIFY(state.write(stateFile).has_value());
    const LauncherBackgroundState loaded = LauncherBackgroundState::read(stateFile);
    MNE_VERIFY(loaded.running());
    MNE_COMPARE(loaded.downloaded, state.downloaded);
    MNE_COMPARE(loaded.gateway_port, std::uint16_t{4711});
    MNE_COMPARE(loaded.schedule.last_check, t0);
    MNE_VERIFY(!LauncherBackgroundState::read(dir.path() / "nothing.json").running());
}

//=============================================================================================================

void TestEngineLauncher::switchesTheBackgroundProcess()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    auto control = std::make_shared<LauncherBackgroundControl>();
    control->state_file = dir.path() / "state" / "background.json";
    control->settings_file = dir.path() / "settings.json";
    control->autostart = AutostartOptions{.platform = "linux", .root = dir.path() / "home", .home = {}, .config = {}, .dry_run = false};
    control->program = dir.path() / "nowhere" / "mne_launcher_gui";
    std::vector<std::vector<std::string>> started;
    std::vector<std::int64_t> stopped;
    control->start = [&started](const std::filesystem::path& program, const std::vector<std::string>& arguments) -> Expected<std::int64_t> {
        started.push_back({utf8_from_path(program)});
        started.back().insert(started.back().end(), arguments.begin(), arguments.end());
        return current_process_id();
    };
    control->stop = [&stopped](std::int64_t pid) {
        stopped.push_back(pid);
        return true;
    };

    // On by default, not registered, not running
    JSONObject status = background_status(*control);
    MNE_VERIFY(status["enabled"].to_bool() && !status["running"].to_bool() && !status["autostart"]["registered"].to_bool());
    MNE_COMPARE(status["settings"]["downloads"].to_std_string(), std::string("unmetered"));

    // Without its program nothing is registered
    MNE_COMPARE(enable_background(*control, true).error().code, std::string("no_program"));
    std::filesystem::create_directories(control->program.parent_path());
    MNE_VERIFY(write_text_file(control->program, "program").has_value());

    // A dry run registers and starts nothing
    LauncherBackgroundControl dry = *control;
    dry.autostart.dry_run = true;
    auto planned = enable_background(dry, true);
    MNE_VERIFY(planned && (*planned)["autostart"]["registered"].to_bool() && (*planned)["autostart"]["dry_run"].to_bool());
    MNE_VERIFY(started.empty() && !LauncherAutostart(control->autostart).state().registered);

    // On: the setting, the registration and the process
    auto enabled = enable_background(*control, true);
    MNE_VERIFY2(enabled, enabled ? "" : enabled.error().message.c_str());
    MNE_VERIFY((*enabled)["autostart"]["registered"].to_bool());
    MNE_COMPARE(started.size(), std::size_t{1});
    MNE_COMPARE(started.front(), (std::vector<std::string>{utf8_from_path(control->program), "--background"}));
    MNE_COMPARE((*enabled)["started"].to_integer(), current_process_id());
    MNE_VERIFY(read_setting(control->settings_file, "launcher", "background").value_or(JSONValue(false)).to_bool());

    // Running (this process stands in for it): not started twice, and asked to end when switched off
    LauncherBackgroundState state;
    state.pid = current_process_id();
    MNE_VERIFY(state.write(control->state_file).has_value());
    MNE_VERIFY(background_status(*control)["running"].to_bool());
    MNE_VERIFY(enable_background(*control, true).has_value());
    MNE_COMPARE(started.size(), std::size_t{1});
    auto disabled = disable_background(*control);
    MNE_VERIFY2(disabled, disabled ? "" : disabled.error().message.c_str());
    MNE_COMPARE(stopped, std::vector<std::int64_t>{current_process_id()});
    MNE_VERIFY(!(*disabled)["enabled"].to_bool() && !(*disabled)["autostart"]["registered"].to_bool());
    MNE_COMPARE((*disabled)["stopped"].to_integer(), current_process_id());

    // The commands, also for agents
    std::vector<CommandEntry> entries = background_commands(control);
    MNE_COMPARE(entries.size(), std::size_t{3});
    CommandRegistry registry;
    MNE_VERIFY(registry.add_all(std::move(entries)).has_value());
    MNE_VERIFY(!registry.invoke("launcher.background.status").value_or(JSONValue()).to_object()["enabled"].to_bool());
    MNE_VERIFY(registry.invoke("launcher.background.enable", JSONObject{{"start", false}}).value_or(JSONValue()).to_object()["enabled"].to_bool());
    MNE_COMPARE(started.size(), std::size_t{1});
    MNE_VERIFY(!registry.invoke("launcher.background.disable").value_or(JSONValue()).to_object()["enabled"].to_bool());

    // An administrator's policy decides it
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", R"({"launcher": {"background": false}})").has_value());
    LauncherBackgroundControl managed = *control;
    managed.policy_files = {dir.path() / "policy.json"};
    MNE_COMPARE(enable_background(managed, false).error().code, std::string("managed"));
    MNE_COMPARE(command_code(CommandOutcome(std::unexpected(CommandError{.code = "managed", .message = "", .hint = ""}))), std::string("managed"));
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", R"({"launcher": {"background": true}})").has_value());
    MNE_COMPARE(disable_background(managed).error().code, std::string("managed"));
    // Without a settings file of its own the person's
    LauncherBackgroundControl own = *control;
    own.settings_file.clear();
    own.autostart.dry_run = true;
    MNE_VERIFY(background_status(own).contains("enabled"));
}

//=============================================================================================================

void TestEngineLauncher::prefetchesAndOpensComponents()
{
    const TemporaryDirectory dir("test_engine_launcher");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
#if defined(_WIN32)
    // An application whose program is this test, which ends at once with --exit-child
    const std::string program = read_file_bytes(self()).transform([](const std::vector<std::byte>& bytes) {
                                                           return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
                                                       })
                                    .value_or(std::string());
#else
    // An application whose program is a script that ends at once: what is opened does not matter, and a script
    // spares copying and launching an executable of the build from a temporary folder
    const std::string program = "#!/bin/sh\nexit 0\n";
#endif
    MNE_VERIFY(!program.empty());
    const auto application = [&program](const std::string& version) {
        return FakeComponent{.id = "test_engine_launcher",
                             .version = version,
                             .kind = "application",
                             .files = {{"bin/" + std::string(kSelf), program}},
                             .dependencies = {{"runtime", version}},
                             .executables = {"test_engine_launcher"}};
    };
    const std::filesystem::path manifest = publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0", "1.0.0"), application("1.0.0")}, 1, seed);
    Launcher launcher(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(launcher.install({"tools", "test_engine_launcher"}, std::nullopt).has_value());

    // Nothing to fetch while everything is current
    auto nothing = launcher.prefetch();
    MNE_VERIFY(nothing && (*nothing)["downloaded"].to_array().empty());

    // The update is downloaded, with the runtime it needs, but not installed
    publish(dir.path() / "repo", {runtime("2.0.0"), tools("2.0.0", "2.0.0"), application("2.0.0")}, 2, seed);
    Launcher later(options_for(dir.path(), utf8_from_path(manifest), seed));
    MNE_VERIFY(later.manifest(true).has_value());
    auto fetched = later.prefetch({"tools"});
    MNE_VERIFY2(fetched, fetched ? "" : fetched.error().message.c_str());
    std::vector<std::string> ids;
    for (const JSONValue& item : (*fetched)["downloaded"].to_array()) {
        ids.push_back(item["id"].to_std_string());
    }
    MNE_COMPARE(ids, (std::vector<std::string>{"runtime", "tools"}));
    MNE_COMPARE(later.find_installed("tools")->current, std::string("1.0.0"));
    JSONObject status = later.status(false);
    const auto row = [&status](const std::string& id) {
        for (const JSONValue& item : status["components"].to_array()) {
            if (item["id"].to_string() == id) {
                return item.to_object();
            }
        }
        return JSONObject{};
    };
    MNE_VERIFY(row("tools")["update_available"].to_bool() && row("tools")["update_downloaded"].to_bool());
    MNE_VERIFY(!row("test_engine_launcher")["update_downloaded"].to_bool());
    MNE_COMPARE(row("tools")["release_notes_url"].to_std_string(), std::string("https://mne-cpp.github.io/release-notes"));
    // Fetched again: ready, not downloaded twice
    auto again = later.prefetch({"tools"});
    MNE_VERIFY(again && (*again)["downloaded"].to_array().empty() && (*again)["ready"].to_array().size() == 2);
    // The update takes the download: no fetch at all
    int fetches = 0;
    later.set_file_fetcher([&fetches](const std::string&, const std::filesystem::path&, const std::function<void(std::uint64_t)>&, const std::function<bool()>&) -> Expected<void> {
        ++fetches;
        return fail(ErrorCode::Io, "offline");
    });
    MNE_VERIFY(later.update({"tools"}).has_value());
    MNE_COMPARE(fetches, 0);
    MNE_COMPARE(later.find_installed("tools")->current, std::string("2.0.0"));
    // A download that fails is reported
    MNE_COMPARE(later.prefetch({"test_engine_launcher"}).error().code, std::string("download_failed"));

    // Open: the component's program, or why not
    const std::optional<InstalledComponent> app = later.find_installed("test_engine_launcher");
    MNE_VERIFY(app.has_value());
    const std::filesystem::path path = later.program_path(*app);
    MNE_VERIFY(std::filesystem::is_regular_file(path));
    MNE_COMPARE(utf8_from_path(path.filename()), std::string(kSelf));
    auto opened = later.open("test_engine_launcher", {kExitChild});
    MNE_VERIFY2(opened, opened ? "" : opened.error().message.c_str());
    MNE_VERIFY((*opened)["pid"].to_integer() > 0);
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running((*opened)["pid"].to_integer()), 20000);
    MNE_COMPARE(later.open("nothing").error().code, std::string("not_installed"));
    MNE_COMPARE(later.open("runtime").error().code, std::string("no_program"));
    InstalledComponent gone = *app;
    gone.location = dir.path() / "gone";
    MNE_VERIFY(later.program_path(gone).empty());
    // An AppImage is its own program
    InstalledComponent image = *app;
    image.location = path;
    MNE_COMPARE(later.program_path(image), path);

    // The command
    CommandRegistry registry;
    MNE_VERIFY(add_launcher_commands(registry, std::make_shared<Launcher>(options_for(dir.path(), utf8_from_path(manifest), seed))).has_value());
    MNE_COMPARE(command_code(registry.invoke("launcher.open", JSONObject{{"component", "runtime"}})), std::string("no_program"));
    const CommandOutcome started = registry.invoke("launcher.open", JSONObject{{"component", "test_engine_launcher"}, {"arguments", JSONArray{kExitChild}}});
    MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(started->to_object()["pid"].to_integer()), 20000);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], kSleepChild) == 0) {
        // A stand-in for a running application: ended by the test
        std::this_thread::sleep_for(std::chrono::minutes(5));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], kExitChild) == 0) {
        // A stand-in for an application that is opened
        return 0;
    }
    mne::test::let_children_find_the_libraries();
    using MneTestSuite = TestEngineLauncher;
    return mne::test::run<TestEngineLauncher>("TestEngineLauncher",
                                              {MNE_TEST(parsesAndChecksManifests), MNE_TEST(verifiesSignaturesAndRotatesKeys), MNE_TEST(installsUpdatesRollsBackAndRemoves),
                                               MNE_TEST(reviewsCheckpointBeforeDownload), MNE_TEST(refusesTamperedArchivesAndManifests), MNE_TEST(waitsForRunningApplicationsAndAcquisition),
                                               MNE_TEST(resumesAnInterruptedDownload), MNE_TEST(adoptsCopiesInstalledByHand), MNE_TEST(repairsDamagedFiles),
                                               MNE_TEST(stagesItsOwnUpdate), MNE_TEST(keepsScopesAndHandsOffElevation), MNE_TEST(runsTheRegistryCommands),
                                               MNE_TEST(handlesLocksUrlsLeftoversAndArchiveSignatures), MNE_TEST(registersAtLoginOnEveryPlatform),
                                               MNE_TEST(schedulesUpdateChecks), MNE_TEST(switchesTheBackgroundProcess), MNE_TEST(prefetchesAndOpensComponents)},
                                              argc, argv);
}
