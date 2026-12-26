//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_launcher.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests mne_launcher, MNE Launcher without a window (T28.2): its commands, JSON results and exit codes
 *           against a local signed manifest; the agent consent it switches, which mne_mcp honours, and the MCP client
 *           entries; and the build's own tools installed from a manifest that scripts/release/make_manifest.py makes
 *           of a staged copy of the build tree, signed with a key made at test time.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/launcher_repository.h"
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/mcp_clients.h>
#include <mne/engine/user_settings.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::test::FakeComponent;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The folder of the programs next to the tests. */
std::filesystem::path bin_dir()
{
#if defined(_WIN32)
    return executable_dir();
#else
    return executable_dir() / ".." / "bin";
#endif
}

std::filesystem::path program(std::string_view name)
{
#if defined(_WIN32)
    return bin_dir() / (std::string(name) + ".exe");
#else
    return bin_dir() / std::string(name);
#endif
}

/** What a program printed and how it ended; "\r" removed. */
struct Run
{
    int exit_code = -1;
    std::string out;
    std::string err;

    [[nodiscard]] JSONObject json() const
    {
        const JSONDocument document = JSONDocument::from_json(out);
        return document.is_object() ? document.object() : JSONObject{};
    }
};

std::string without_cr(std::string text)
{
    std::erase(text, '\r');
    return text;
}

Run run(const std::filesystem::path& executable, const std::vector<std::string>& args, const std::vector<std::pair<std::string, std::string>>& environment)
{
    ProcessOptions options;
    options.environment = environment;
    options.timeout = std::chrono::minutes(5);
    const ProcessResult result = run_process(executable, args, options);
    return Run{.exit_code = result.ok() || result.started ? result.exit_code : -1, .out = without_cr(result.std_out), .err = without_cr(result.std_err)};
}

/** A repository, a policy that trusts its key, and the folder the launcher installs into. */
class Setup
{
public:
    explicit Setup(const std::filesystem::path& root)
    : m_root(root)
    , m_seed(mne::test::make_test_key())
    {
        std::ignore = write_text_file(root / "policy.json", std::format("{{\"launcher\": {{\"trusted_keys\": [\"{}\"]}}}}", to_hex(ed25519_public_key(m_seed))));
    }

    void publish(const std::vector<FakeComponent>& components, std::int64_t serial)
    {
        m_manifest = mne::test::publish(m_root / "repo", components, serial, m_seed);
    }

    [[nodiscard]] Run launcher(std::vector<std::string> args) const
    {
        args.insert(args.end(), {"--root", utf8_from_path(m_root / "prefix"), "--manifest", utf8_from_path(m_manifest)});
        return run(program("mne_launcher"), args, environment());
    }

    [[nodiscard]] std::vector<std::pair<std::string, std::string>> environment() const
    {
        const std::string home = utf8_from_path(m_root / "home");
        return {{"MNE_CPP_POLICY", utf8_from_path(m_root / "policy.json")},
                {"HOME", home},
                {"USERPROFILE", home},
                {"APPDATA", utf8_from_path(m_root / "home" / "AppData" / "Roaming")},
                {"XDG_CONFIG_HOME", utf8_from_path(m_root / "home" / ".config")}};
    }

    /** The folders of the MCP clients in the home folder the children get. */
    [[nodiscard]] McpClientHome client_home() const
    {
        McpClientHome home = McpClientHome::detect();
        home.home = m_root / "home";
        home.app_data = home.platform == McpPlatform::Windows ? m_root / "home" / "AppData" / "Roaming" : std::filesystem::path();
        home.config_home = home.platform == McpPlatform::Linux ? m_root / "home" / ".config" : std::filesystem::path();
        return home;
    }

    [[nodiscard]] const Ed25519Seed& seed() const
    {
        return m_seed;
    }

private:
    std::filesystem::path m_root;
    std::filesystem::path m_manifest;
    Ed25519Seed m_seed;
};

FakeComponent runtime(const std::string& version)
{
    return FakeComponent{.id = "runtime", .version = version, .kind = "runtime", .files = {{"lib/libfake.so", "library " + version}}, .exports = {"lib"}};
}

FakeComponent tools(const std::string& version)
{
    return FakeComponent{.id = "tools",
                         .version = version,
                         .kind = "tool",
                         .files = {{"bin/mne_fake_tool", "tool " + version}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"mne_fake_tool"},
                         .suite = true};
}

/** @return python3 (or python on Windows) if it runs, else empty. */
std::string find_python()
{
    for (const char* candidate : {"python3", "python"}) {
        const ProcessResult result = run_process(candidate, std::vector<std::string>{"--version"});
        if (result.ok() && without_cr(result.std_out + result.std_err).find("Python 3") != std::string::npos) {
            return candidate;
        }
    }
    return {};
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests mne_launcher.
 */
class TestMneLauncher
{
public:
    void installsUpdatesAndRemovesHeadless();
    void keepsCatalogModelsSeparateFromLicensedCheckpoints();
    void reportsErrorsWithExitCodes();
    void switchesAgentConsentThatMneMcpHonours();
    void installsTheBuildsToolsFromAGeneratedManifest();
    void switchesTheBackgroundProcessAndOpensComponents();
};

//=============================================================================================================

void TestMneLauncher::installsUpdatesAndRemovesHeadless()
{
    const TemporaryDirectory dir("test_mne_launcher");
    MNE_VERIFY(dir.is_valid());
    Setup setup(dir.path());
    setup.publish({runtime("1.0.0"), tools("1.0.0")}, 1);

    Run done = setup.launcher({"install", "tools", "--yes", "--json", "--progress", "none"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    const JSONArray installed = done.json()["installed"].to_array();
    MNE_COMPARE(installed.size(), std::size_t{2});
    MNE_COMPARE(installed[1]["id"].to_std_string(), std::string("tools"));
    MNE_COMPARE(installed[1]["scope"].to_std_string(), std::string("user"));
    MNE_VERIFY(std::filesystem::is_regular_file(dir.path() / "prefix" / "tools" / "1.0.0" / "bin" / "mne_fake_tool"));

    done = setup.launcher({"status", "--json"});
    MNE_COMPARE(done.exit_code, 0);
    JSONObject status = done.json();
    MNE_COMPARE(status["channel"].to_std_string(), std::string("stable"));
    MNE_COMPARE(status["manifest"]["serial"].to_integer(), std::int64_t{1});
    MNE_COMPARE(status["components"].to_array().size(), std::size_t{2});
    MNE_COMPARE(status["components"][1]["installed"]["current"].to_std_string(), std::string("1.0.0"));

    setup.publish({runtime("2.0.0"), tools("2.0.0")}, 2);
    done = setup.launcher({"list", "--available", "--json"});
    MNE_COMPARE(done.exit_code, 0);
    MNE_VERIFY(done.json()["components"][1]["update_available"].to_bool());
    done = setup.launcher({"update", "--all", "--yes", "--json"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    done = setup.launcher({"list", "--json"});
    MNE_COMPARE(done.json()["components"][1]["installed"]["current"].to_std_string(), std::string("2.0.0"));
    MNE_COMPARE(done.json()["components"][1]["installed"]["previous"].to_std_string(), std::string("1.0.0"));

    // Text for people
    done = setup.launcher({"status", "--offline"});
    MNE_COMPARE(done.exit_code, 0);
    MNE_VERIFY2(done.out.find("tools") != std::string::npos && done.out.find("2.0.0 (user)") != std::string::npos, done.out.c_str());
    done = setup.launcher({"list"});
    MNE_VERIFY2(done.out.find("runtime") != std::string::npos, done.out.c_str());

    // The runtime 2.0.0 is what the tools 2.0.0 need: it goes back only with them
    done = setup.launcher({"rollback", "runtime", "--yes", "--json"});
    MNE_COMPARE(done.exit_code, 1);
    MNE_VERIFY2(done.err.find("required_by") != std::string::npos, done.err.c_str());
    done = setup.launcher({"rollback", "tools", "runtime", "--yes"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    MNE_VERIFY2(done.out.find("rolled tools back to 1.0.0") != std::string::npos, done.out.c_str());
    done = setup.launcher({"repair", "--yes", "--json"});
    MNE_COMPARE(done.exit_code, 0);
    MNE_COMPARE(done.json()["intact"].to_array().size(), std::size_t{2});

    done = setup.launcher({"channel", "beta", "--json"});
    MNE_COMPARE(done.json()["channel"].to_std_string(), std::string("beta"));
    done = setup.launcher({"channel"});
    MNE_COMPARE(done.out, std::string("beta\n"));
    MNE_VERIFY(setup.launcher({"channel", "stable"}).exit_code == 0);
    done = setup.launcher({"scope", "user", "--json"});
    MNE_COMPARE(done.json()["scope"].to_std_string(), std::string("user"));

    done = setup.launcher({"remove", "tools", "runtime", "--yes", "--json"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    MNE_COMPARE(done.json()["removed"].to_array().size(), std::size_t{2});
    MNE_VERIFY(!std::filesystem::exists(dir.path() / "prefix" / "tools"));

    // The launcher.* commands of the registry are valid
    MNE_COMPARE(setup.launcher({"--registry-json", utf8_from_path(dir.path() / "registry.json")}).exit_code, 0);
    const JSONDocument registry = JSONDocument::from_json(read_text_file(dir.path() / "registry.json").value_or(""));
    MNE_COMPARE(registry["commands"].to_array().size(), std::size_t{11});
}

//=============================================================================================================

void TestMneLauncher::keepsCatalogModelsSeparateFromLicensedCheckpoints()
{
    const TemporaryDirectory dir("launcher_model_catalog");
    MNE_VERIFY(dir.is_valid());
    Setup setup(dir.path());
    const auto checkpoint = dir.path() / "prefix" / "launcher-state" / "models" / "existing" / "model.safetensors";
    std::filesystem::create_directories(checkpoint.parent_path());
    MNE_VERIFY(write_text_file(checkpoint, "local checkpoint"));
    const auto before = setup.launcher({"status", "--offline", "--discover", utf8_from_path(checkpoint.parent_path())});
    MNE_VERIFY(before.exit_code == 0 && before.out.contains("No verified manifest yet"));
    MNE_VERIFY(!before.out.contains("model.safetensors"));
    MNE_VERIFY(setup.launcher({"ubm", "list"}).out.contains("No local UBM checkpoints"));
    const std::string revision(40, 'b');
    const auto pending = checkpoint.parent_path().parent_path() / ("universal-brain-tiny-" + revision);
    std::filesystem::create_directories(pending);
    MNE_VERIFY(write_text_file(pending / "model.safetensors.part", "first bytes"));
    const auto inventory = setup.launcher({"ubm", "list", "--offline", "--json"});
    MNE_COMPARE(inventory.exit_code, 0);
    const auto rows = inventory.json()["checkpoints"].to_array();
    MNE_VERIFY(rows.size() == 1 && rows[0]["revision"].to_string() == revision && rows[0]["size"].to_string() == "tiny");
    MNE_VERIFY(rows[0]["status"].to_string() == "incomplete" && rows[0]["partial_bytes"].to_integer() == 11);
    MNE_VERIFY(setup.launcher({"ubm", "list"}).out.contains(utf8_from_path(pending)));
    MNE_COMPARE(setup.launcher({"ubm", "list", "--accept-license", "universal-brain-tiny"}).exit_code, 2);
    FakeComponent catalog{.id = "models", .version = "1.0.0", .kind = "model", .files = {{"index.json", std::string(2048, 'a')}}};
    setup.publish({catalog}, 1);
    const auto available = setup.launcher({"list", "--available"});
    MNE_VERIFY(available.exit_code == 0 && available.out.contains("models") && available.out.contains("1.0.0"));
    MNE_COMPARE(setup.launcher({"install", "models", "--yes"}).exit_code, 0);
    MNE_VERIFY(setup.launcher({"install", "models", "--yes"}).out.contains("up to date"));
    const auto index = dir.path() / "prefix" / "models" / "1.0.0" / "index.json";
    MNE_VERIFY(write_text_file(index, "damaged"));
    MNE_COMPARE(setup.launcher({"repair", "models"}).exit_code, 2);
    const auto repaired = setup.launcher({"repair", "models", "--yes"});
    MNE_VERIFY(repaired.exit_code == 0 && repaired.out.contains("repaired models"));
    MNE_COMPARE(read_text_file(index).value_or(""), catalog.files.front().second);
    MNE_VERIFY(setup.launcher({"repair", "models", "--yes"}).out.contains("is intact"));
    catalog.version = "2.0.0";
    setup.publish({catalog}, 2);
    MNE_VERIFY(setup.launcher({"list", "--available"}).out.contains("update available"));
    MNE_COMPARE(setup.launcher({"update", "--all"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"update", "--all", "--yes"}).exit_code, 0);
    MNE_COMPARE(setup.launcher({"remove", "models"}).exit_code, 2);
    const auto removed = setup.launcher({"remove", "models", "--yes"});
    MNE_VERIFY(removed.exit_code == 0 && removed.out.contains("removed models") && removed.out.contains("freed"));
    MNE_COMPARE(read_text_file(checkpoint).value_or(""), std::string("local checkpoint"));
}

//=============================================================================================================

void TestMneLauncher::reportsErrorsWithExitCodes()
{
    const TemporaryDirectory dir("test_mne_launcher");
    MNE_VERIFY(dir.is_valid());
    Setup setup(dir.path());
    MNE_COMPARE(setup.launcher({"ubm", "xtiny", "--yes"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"ubm", "xtiny", "--accept-license", "universal-brain-xtiny"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"ubm", "xtiny", "--offline", "--dry-run"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"ubm", "xtiny", "--accept-license", "universal-brain-tiny"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"ubm", "unknown", "--dry-run"}).exit_code, 1);
    MNE_COMPARE(setup.launcher({"install", "tools", "--accept-license", "universal-brain-xtiny"}).exit_code, 2);
    MNE_VERIFY(!std::filesystem::exists(dir.path() / "prefix" / "launcher-state" / "models"));
    setup.publish({runtime("1.0.0"), tools("1.0.0")}, 1);

    // A change needs --yes when nobody can confirm it
    Run done = setup.launcher({"install", "tools"});
    MNE_COMPARE(done.exit_code, 2);
    MNE_VERIFY(done.err.find("--yes") != std::string::npos);
    MNE_COMPARE(setup.launcher({"install", "--yes"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"update", "tools", "--all", "--yes"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"frobnicate"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"agents", "maybe"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"channel", "weekly"}).exit_code, 2);

    // Not found (3), and its error as JSON on standard error
    done = setup.launcher({"install", "nothing", "--yes", "--json"});
    MNE_COMPARE(done.exit_code, 3);
    const JSONDocument error = JSONDocument::from_json(done.err.substr(0, done.err.find('\n')));
    MNE_COMPARE(error["code"].to_std_string(), std::string("not_found"));
    MNE_COMPARE(setup.launcher({"remove", "tools", "--yes"}).exit_code, 3);

    // A tampered archive (4): nothing installed
    FakeComponent tampered = tools("1.0.0");
    tampered.sha256 = std::string(64, 'b');
    setup.publish({runtime("1.0.0"), tampered}, 2);
    done = setup.launcher({"install", "tools", "--yes"});
    MNE_COMPARE(done.exit_code, 4);
    MNE_VERIFY(!std::filesystem::exists(dir.path() / "prefix" / "tools" / "1.0.0"));

    // An older manifest after a newer one (4), and no manifest at all (7)
    setup.publish({runtime("1.0.0"), tools("1.0.0")}, 1);
    MNE_COMPARE(setup.launcher({"install", "tools", "--yes"}).exit_code, 4);
    done = run(program("mne_launcher"), {"install", "tools", "--yes", "--root", utf8_from_path(dir.path() / "other"), "--manifest", utf8_from_path(dir.path() / "missing.json")},
               setup.environment());
    MNE_COMPARE(done.exit_code, 7);

    // A folder whose records cannot be written (1)
    MNE_VERIFY(write_text_file(dir.path() / "blocked", "file").has_value());
    setup.publish({runtime("1.0.0"), tools("1.0.0")}, 3);
    done = run(program("mne_launcher"),
               {"install", "tools", "--yes", "--root", utf8_from_path(dir.path() / "blocked" / "prefix"), "--manifest", utf8_from_path(dir.path() / "repo" / "manifest.json")},
               setup.environment());
    MNE_VERIFY2(done.exit_code == 1 && done.err.find("cannot write") != std::string::npos, done.err.c_str());

    done = run(program("mne_launcher"), {"--version"}, {});
    MNE_VERIFY(done.exit_code == 0 && done.out.starts_with("mne_launcher "));
    done = run(program("mne_launcher"), {"--help"}, {});
    MNE_VERIFY(done.exit_code == 0 && done.out.find("Exit codes") != std::string::npos);
    done = run(program("mne_launcher"), {"--describe-json"}, {});
    MNE_COMPARE(JSONDocument::from_json(done.out)["name"].to_std_string(), std::string("mne_launcher"));
}

//=============================================================================================================

void TestMneLauncher::switchesAgentConsentThatMneMcpHonours()
{
    const TemporaryDirectory dir("test_mne_launcher");
    MNE_VERIFY(dir.is_valid());
    // A settings folder of this function, so the switch starts unset
    MNE_VERIFY(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(dir.path() / "settings")));
    Setup setup(dir.path());
    const McpClientHome home = setup.client_home();

    // Off until a person switches it on
    Run done = run(program("mne_launcher"), {"agents", "status", "--json"}, setup.environment());
    MNE_COMPARE(done.exit_code, 0);
    MNE_COMPARE(done.json()["agents"].to_std_string(), std::string("off"));
    done = run(program("mne_launcher"), {"add-to", "claude-desktop"}, setup.environment());
    MNE_COMPARE(done.exit_code, 1);
    MNE_VERIFY2(done.err.find("agents on") != std::string::npos, done.err.c_str());

    done = run(program("mne_launcher"), {"agents", "on"}, setup.environment());
    MNE_COMPARE(done.exit_code, 0);
    MNE_VERIFY(read_setting(user_settings_file(), "agents", "allowed").value_or(JSONValue()).to_bool());
    done = run(program("mne_launcher"), {"add-to", "claude-desktop", "--dry-run", "--json"}, setup.environment());
    MNE_COMPARE(done.exit_code, 0);
    MNE_COMPARE(done.json()["changes"][0]["change"].to_std_string(), std::string("added"));
    MNE_VERIFY(!mcp_client_state(McpClient::ClaudeDesktop, home).has_entry);
    done = run(program("mne_launcher"), {"add-to", "claude-desktop"}, setup.environment());
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    MNE_VERIFY(mcp_client_state(McpClient::ClaudeDesktop, home).has_entry && mcp_client_state(McpClient::ClaudeDesktop, home).entry_is_ours);
    MNE_COMPARE(run(program("mne_launcher"), {"add-to", "nowhere"}, setup.environment()).exit_code, 2);

    // Off: the entries go, and mne_mcp does not serve
    done = run(program("mne_launcher"), {"agents", "off", "--json"}, setup.environment());
    MNE_COMPARE(done.exit_code, 0);
    MNE_COMPARE(done.json()["removed"].to_array().size(), std::size_t{1});
    MNE_VERIFY(!mcp_client_state(McpClient::ClaudeDesktop, home).has_entry);
    MNE_VERIFY(!read_setting(user_settings_file(), "agents", "allowed").value_or(JSONValue(true)).to_bool());
    done = run(program("mne_mcp"), {"--no-cache", "--no-tools", "--no-apps"}, setup.environment());
    MNE_COMPARE(done.exit_code, 1);
    MNE_VERIFY2(done.err.find("not serving") != std::string::npos, done.err.c_str());

    // On again: mne_mcp serves (and ends when its standard input closes)
    MNE_COMPARE(run(program("mne_launcher"), {"agents", "on"}, setup.environment()).exit_code, 0);
    MNE_COMPARE(run(program("mne_mcp"), {"--no-cache", "--no-tools", "--no-apps"}, setup.environment()).exit_code, 0);
    done = run(program("mne_launcher"), {"remove-from", "claude-desktop", "--json"}, setup.environment());
    MNE_COMPARE(done.exit_code, 0);
    done = run(program("mne_launcher"), {"agents", "status"}, setup.environment());
    MNE_VERIFY2(done.out.find("may use") != std::string::npos, done.out.c_str());
}

//=============================================================================================================

void TestMneLauncher::installsTheBuildsToolsFromAGeneratedManifest()
{
    const std::string python = find_python();
    if (python.empty()) {
        MNE_SKIP("Python 3 is needed to run scripts/release/make_manifest.py");
    }
    const TemporaryDirectory dir("test_mne_launcher");
    MNE_VERIFY(dir.is_valid());

    // A staged copy of the build: mne_launcher and the libraries of MNE-CPP
    const std::filesystem::path stage = dir.path() / "stage";
    std::filesystem::create_directories(stage / "bin");
    std::filesystem::copy_file(program("mne_launcher"), stage / "bin" / program("mne_launcher").filename());
    std::filesystem::copy_file(program("mne_mcp"), stage / "bin" / program("mne_mcp").filename());
    std::error_code ec;
#if defined(_WIN32)
    const std::filesystem::path libraries = bin_dir();
    const std::filesystem::path stagedLibraries = stage / "bin";
#else
    const std::filesystem::path libraries = bin_dir() / ".." / "lib";
    const std::filesystem::path stagedLibraries = stage / "lib";
#endif
    std::filesystem::create_directories(stagedLibraries);
    // The libraries of MNE-CPP and the pinned SDL3 that mne_viz_sdl ships with (D65), as a release stages them
    for (const auto& entry : std::filesystem::directory_iterator(libraries, ec)) {
        const std::string name = utf8_from_path(entry.path().filename());
        const bool shipped = name.find("mne_") != std::string::npos || name.starts_with("libSDL3.") || name.starts_with("SDL3.");
        if (entry.is_regular_file(ec) && shipped &&
            (name.ends_with(".dll") || name.ends_with(".dylib") || name.find(".so") != std::string::npos)) {
            std::filesystem::copy_file(entry.path(), stagedLibraries / entry.path().filename());
        }
    }

    // A throwaway key, trusted by the policy of this test
    const std::filesystem::path script = std::filesystem::path(REPO_ROOT) / "scripts" / "release" / "make_manifest.py";
    const std::filesystem::path keyFile = dir.path() / "key.hex";
    ProcessOptions inScratch;
    inScratch.environment = {{"TMPDIR", utf8_from_path(dir.path())}, {"TEMP", utf8_from_path(dir.path())}, {"TMP", utf8_from_path(dir.path())}};
    ProcessResult made = run_process(python, std::vector<std::string>{utf8_from_path(script), "keygen", "--out", utf8_from_path(keyFile)}, inScratch);
    MNE_VERIFY2(made.ok(), made.std_err.c_str());
    const std::string publicKey = JSONDocument::from_json(made.std_out)["public_key"].to_std_string();
    MNE_COMPARE(publicKey.size(), std::size_t{64});
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", std::format("{{\"launcher\": {{\"trusted_keys\": [\"{}\"]}}}}", publicKey)).has_value());

    made = run_process(python,
                       std::vector<std::string>{utf8_from_path(script), "build", "--stage", utf8_from_path(stage), "--out", utf8_from_path(dir.path() / "repo"), "--version",
                                                "3.0.0-test", "--channel", "nightly", "--serial", "1", "--components", "launcher,tools,runtime", "--key", utf8_from_path(keyFile)},
                       inScratch);
    MNE_VERIFY2(made.ok(), made.std_err.c_str());

    // A shared build has a runtime, its libraries, that the tools depend on; a static build has none
    const JSONDocument catalog = JSONDocument::from_json(read_text_file(dir.path() / "repo" / "manifest.json").value_or(std::string()));
    std::vector<std::string> published;
    for (const JSONValue& component : catalog["components"].to_array()) {
        published.push_back(component["id"].to_std_string());
    }
    const bool shared = !std::filesystem::is_empty(stagedLibraries, ec);
    MNE_COMPARE(std::ranges::find(published, "runtime") != published.end(), shared);
    MNE_COMPARE(published.size(), shared ? std::size_t{3} : std::size_t{2});

    // mne_launcher installs the tools (with the runtime of a shared build) and the installed copy runs
    const std::vector<std::pair<std::string, std::string>> environment{{"MNE_CPP_POLICY", utf8_from_path(dir.path() / "policy.json")}};
    const Run installed = run(program("mne_launcher"),
                              {"install", "tools", "launcher", "--yes", "--json", "--channel", "nightly", "--root", utf8_from_path(dir.path() / "prefix"), "--manifest",
                               utf8_from_path(dir.path() / "repo" / "manifest.json")},
                              environment);
    MNE_VERIFY2(installed.exit_code == 0, installed.err.c_str());
    MNE_COMPARE(installed.json()["installed"].to_array().size(), published.size());
    const Run gateway = run(dir.path() / "prefix" / "tools" / "3.0.0-test" / "bin" / program("mne_mcp").filename(), {"--version"}, {});
    MNE_VERIFY2(gateway.exit_code == 0 && gateway.out.starts_with("mne_mcp "), gateway.err.c_str());
    const std::filesystem::path copy = dir.path() / "prefix" / "launcher" / "3.0.0-test" / "bin" / program("mne_launcher").filename();
    const Run version = run(copy, {"--version"}, {});
    MNE_VERIFY2(version.exit_code == 0, version.err.c_str());
    MNE_VERIFY(version.out.starts_with("mne_launcher "));
    const Run status = run(copy, {"status", "--offline", "--json", "--root", utf8_from_path(dir.path() / "prefix"), "--channel", "nightly"}, environment);
    MNE_COMPARE(status.json()["manifest"]["serial"].to_integer(), std::int64_t{1});
}

//=============================================================================================================

void TestMneLauncher::switchesTheBackgroundProcessAndOpensComponents()
{
    const TemporaryDirectory dir("test_mne_launcher");
    MNE_VERIFY(dir.is_valid());
    Setup setup(dir.path());
    setup.publish({runtime("1.0.0"), tools("1.0.0")}, 1);

    // On by default, neither registered at login nor running
    Run done = setup.launcher({"background", "status", "--json"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    MNE_VERIFY(done.json()["enabled"].to_bool());
    MNE_VERIFY(!done.json()["running"].to_bool());
    MNE_VERIFY(!done.json()["autostart"]["registered"].to_bool());
    done = setup.launcher({"background", "status"});
    MNE_VERIFY(done.out.find("The background process is on") != std::string::npos);

    // A dry run registers nothing and starts nothing; without mne_launcher_gui next to it there is nothing to register
    done = setup.launcher({"background", "on", "--dry-run", "--json"});
    if (std::filesystem::exists(program("mne_launcher_gui"))) {
        MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
        MNE_VERIFY(done.json()["autostart"]["registered"].to_bool() && done.json()["autostart"]["dry_run"].to_bool());
        MNE_COMPARE(done.json()["started"].to_integer(), std::int64_t{0});
        done = setup.launcher({"background", "on", "--dry-run"});
        MNE_VERIFY(done.out.find("dry run: not written") != std::string::npos);
    } else {
        MNE_COMPARE(done.exit_code, 3);
    }
    MNE_VERIFY(!setup.launcher({"background", "status", "--json"}).json()["autostart"]["registered"].to_bool());
    done = setup.launcher({"background", "off", "--dry-run", "--yes", "--json"});
    MNE_VERIFY2(done.exit_code == 0, done.err.c_str());
    MNE_COMPARE(setup.launcher({"background", "off", "--dry-run"}).exit_code, 0);
    MNE_COMPARE(setup.launcher({"background", "off"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"background", "maybe"}).exit_code, 2);

    // Open: what is not installed (3), what has no program (3), nothing named (2)
    MNE_COMPARE(setup.launcher({"open"}).exit_code, 2);
    MNE_COMPARE(setup.launcher({"open", "tools", "--json"}).exit_code, 3);
    MNE_VERIFY(setup.launcher({"install", "runtime", "--yes"}).exit_code == 0);
    done = setup.launcher({"open", "runtime", "--json"});
    MNE_COMPARE(done.exit_code, 3);
    MNE_VERIFY(done.err.find("no_program") != std::string::npos);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneLauncher, MNE_TEST(installsUpdatesAndRemovesHeadless), MNE_TEST(keepsCatalogModelsSeparateFromLicensedCheckpoints), MNE_TEST(reportsErrorsWithExitCodes), MNE_TEST(switchesAgentConsentThatMneMcpHonours),
              MNE_TEST(installsTheBuildsToolsFromAGeneratedManifest), MNE_TEST(switchesTheBackgroundProcessAndOpensComponents))
