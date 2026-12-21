//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_anonymize_paths.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The acceptance of T22.1: the window of MNE Anonymize, the command line mne_anonymize and an agent's MCP
 *           session through mne_mcp write byte-identical files, for the test files of test_mne_anonymize and the
 *           sample data with the default options and with kept fields, shifted dates, a hospital ID and the MNE
 *           environment. The window is driven as a user drives it (its generated options and output, its Write
 *           button), the command line as a script runs it, the agent's session as an MCP client calls
 *           mne_app_anonymize_gui, which mne_mcp starts headless.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <anonymize_session.h>
#include <anonymize_window.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/log.h>
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <format>
#include <algorithm>
#include <cstdint>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The folder of the executables next to the tests. */
std::filesystem::path bin_dir()
{
#if defined(_WIN32)
    return path_from_utf8(mne::utf8_from_path(mne::executable_dir()));
#else
    return path_from_utf8(mne::utf8_from_path(mne::executable_dir())) / ".." / "bin";
#endif
}

/** @return An executable of MNE-CPP. */
std::filesystem::path executable(std::string_view name)
{
#if defined(_WIN32)
    return bin_dir() / (std::string(name) + ".exe");
#else
    return bin_dir() / std::string(name);
#endif
}

std::string bytes_of(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/** One anonymization: a file and the options, on the command line and as anonymize.options takes them. */
struct Case
{
    std::string name;
    std::filesystem::path file;
    mne::StringList arguments;
    JSONObject options;
};

std::vector<Case> cases()
{
    const std::filesystem::path phi = std::filesystem::path(ANONYMIZE_DATA_DIR) / "phi_raw.fif";
    const std::filesystem::path sample = resource_path("data") / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    const mne::StringList many{"--mdo", "35", "--his", "SUBJ-01", "--keep_his", "sex,hand", "--keep_mne_environment"};
    const JSONObject manyOptions{{"shift_measurement_date", true},
                                 {"measurement_date_offset", 35},
                                 {"his_id", "SUBJ-01"},
                                 {"keep_sex", true},
                                 {"keep_hand", true},
                                 {"keep_mne_environment", true}};
    const mne::StringList dates{"--md", "05042001", "--keep_his", "his_id"};
    const JSONObject dateOptions{{"measurement_date", "2001-04-05"}, {"keep_his_id", true}};
    return {Case{"phi_default", phi, {}, {}}, Case{"phi_options", phi, many, manyOptions}, Case{"sample_default", sample, {}, {}}, Case{"sample_dates", sample, dates, dateOptions}};
}

/** An MCP client of mne_mcp over standard input and output, with the stateless requests of MCP 2026-07-28. */
class Gateway
{
public:
    Gateway() = default;

    ~Gateway()
    {
        if (m_process && m_process->running()) {
            m_process->close_input();
            if (!m_process->wait_for_finished(std::chrono::milliseconds(30000))) {
                m_process->kill();
            }
        }
    }

    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;

    [[nodiscard]] bool start()
    {
        m_process = std::make_unique<mne::test::ChildProcess>(executable("mne_mcp"), std::vector<std::string>{"--no-tools", "--apps-dir", utf8_from_path(bin_dir()), "--idle", "60"},
                                                              mne::ProcessOptions{}, mne::test::ChildInput::Writable);
        return m_process->wait_for_started(std::chrono::milliseconds(10000));
    }

    /** @return The result of tools/call. */
    JSONObject call(std::string_view tool, const JSONObject& arguments, std::chrono::milliseconds timeout = 240s)
    {
        return request("tools/call", JSONObject{{"name", tool}, {"arguments", arguments}}, timeout)["result"].to_object();
    }

    /** @return The response to a request. */
    JSONObject request(std::string_view method, const JSONObject& params, std::chrono::milliseconds timeout = 60s)
    {
        JSONObject withMeta = params;
        withMeta.insert("_meta", JSONObject{{"io.modelcontextprotocol/protocolVersion", "2026-07-28"}, {"io.modelcontextprotocol/clientCapabilities", JSONObject()}, {"io.modelcontextprotocol/clientInfo", JSONObject{{"name", "test_anonymize_paths"}, {"version", "1"}}}});
        const std::int64_t id = m_nextId++;
        const std::string line = JSONDocument(JSONObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", withMeta}}).to_json(JSONDocument::Compact) + "\n";
        m_process->write(line);
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline && m_process->running()) {
            // The output seen before it is taken: what arrives meanwhile ends the wait below at once
            const std::size_t seen = m_process->output_size();
            const std::string out = m_process->std_out_after(m_read);
            m_buffer += out;
            m_read += out.size();
            for (std::size_t end = m_buffer.find('\n'); end != std::string::npos; end = m_buffer.find('\n')) {
                const JSONDocument document = JSONDocument::from_json(std::string_view(m_buffer).substr(0, end));
                m_buffer.erase(0, end + 1);
                if (document.is_object() && document.object()["id"].to_integer(-1) == id && !document.object().contains("method")) {
                    return document.object();
                }
            }
            m_process->wait_for_more_output(seen, std::chrono::milliseconds(50));
        }
        return {};
    }

private:
    std::unique_ptr<mne::test::ChildProcess> m_process;
    std::size_t m_read = 0; /**< The part of the standard output in m_buffer already. */
    std::string m_buffer;
    std::int64_t m_nextId = 1;
};

} // namespace

//=============================================================================================================
/**
 * @brief The window, the command line and an agent write the same bytes.
 */
class TestAnonymizePaths
{
public:
    void initTestCase();
    void commandLineWindowAndAgentWriteTheSameBytes();

private:
    mne::TemporaryDirectory m_dir;
};

//=============================================================================================================

void TestAnonymizePaths::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    for (const char* name : {"mne_anonymize", "mne_mcp"}) {
        if (!std::filesystem::exists(executable(name))) {
            MNE_SKIP(std::format("{} is not built", name));
        }
    }
    if (!std::filesystem::exists(executable("mne_anonymize_gui"))) {
        MNE_SKIP("mne_anonymize_gui is not built");
    }
}

//=============================================================================================================

void TestAnonymizePaths::commandLineWindowAndAgentWriteTheSameBytes()
{
    const std::filesystem::path root = m_dir.path();
    Gateway gateway;
    MNE_VERIFY(gateway.start());
    const JSONArray tools = gateway.request("tools/list", JSONObject())["result"]["tools"].to_array(JSONArray());
    const bool listed = std::ranges::any_of(tools, [](const JSONValue& tool) { return tool["name"].to_std_string() == "mne_app_anonymize_gui"; });
    MNE_VERIFY2(listed, "mne_mcp offers mne_anonymize_gui as mne_app_anonymize_gui");

    for (const Case& c : cases()) {
        if (!std::filesystem::exists(c.file)) {
            MNE_SKIP("the test data are missing");
        }
        const std::filesystem::path dir = root / c.name;
        std::filesystem::create_directories(dir / "window");

        // The command line
        const std::filesystem::path cli = dir / "cli.fif";
        mne::StringList arguments{"--in", utf8_from_path(c.file), "--out", utf8_from_path(cli), "--silent"};
        arguments.insert(arguments.end(), c.arguments.begin(), c.arguments.end());
        mne::ProcessOptions toolOptions;
        toolOptions.timeout = std::chrono::milliseconds(120000);
        const mne::ProcessResult tool = mne::run_process(executable("mne_anonymize"), arguments, toolOptions);
        MNE_VERIFY(tool.started && !tool.timed_out);
        MNE_COMPARE(tool.exit_code, 0);

        // The window, as a user drives it: the file opened, the options set in the inspector, the output a folder,
        // the Write button pressed
        std::filesystem::path window;
        {
            viz::Application application(anonymize_application_description(), root / "settings");
            AnonymizeSession session;
            MNE_VERIFY(register_anonymize_commands(application, session).has_value());
            // The window outlives its frame, as in mne_anonymize_gui
            std::unique_ptr<AnonymizeWindow> owned;
            viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
            owned = std::make_unique<AnonymizeWindow>(frame, application, session);
            AnonymizeWindow& gui = *owned;
            frame.start();
            const auto settle = [&frame]() {
                for (int i = 0; i < 3; ++i) {
                    frame.update(i);
                }
            };
            MNE_VERIFY(application.run("anonymize.open", JSONObject{{"file", utf8_from_path(c.file)}}).has_value());
            settle();
            for (const auto& [key, value] : c.options) {
                if (value.is_bool()) {
                    gui.options_form().set_value(key, value.to_bool());
                } else if (value.is_number()) {
                    gui.options_form().set_value(key, static_cast<int>(value.to_integer()));
                } else {
                    gui.options_form().set_value(key, value.to_std_string());
                }
                settle();
            }
            AnonymizeOptions expected;
            expected.apply(c.options);
            MNE_VERIFY2(session.options() == expected, JSONDocument(session.options().to_json()).to_json(JSONDocument::Compact).c_str());
            gui.output_form().set_value("folder", utf8_from_path(dir / "window"));
            settle();
            gui.output_form().set_value("mode", std::string("folder"));
            settle();
            gui.write_form().trigger("write");
            settle();
            window = path_from_utf8(anonymize_output_name(utf8_from_path(dir / "window" / c.file.filename()), "_anonymized"));
            MNE_VERIFY2(std::filesystem::exists(window), utf8_from_path(window).c_str());
        }

        // An agent's MCP session: open, options, run
        const std::filesystem::path agent = dir / "agent.fif";
        const JSONObject opened = gateway.call("mne_app_anonymize_gui", JSONObject{{"command", "anonymize.open"}, {"params", JSONObject{{"file", utf8_from_path(c.file)}}}});
        MNE_VERIFY2(!opened["isError"].to_bool(true), JSONDocument(opened).to_json(JSONDocument::Compact).c_str());
        JSONObject options = AnonymizeOptions{}.to_json();
        for (const auto& [key, value] : c.options) {
            options.insert(key, value);
        }
        const JSONObject set = gateway.call("mne_app_anonymize_gui", JSONObject{{"command", "anonymize.options"}, {"params", options}});
        MNE_VERIFY2(!set["isError"].to_bool(true), JSONDocument(set).to_json(JSONDocument::Compact).c_str());
        const JSONObject run = gateway.call("mne_app_anonymize_gui",
                                            JSONObject{{"command", "anonymize.run"}, {"params", JSONObject{{"file", utf8_from_path(c.file)}, {"output", utf8_from_path(agent)}}}});
        MNE_VERIFY2(!run["isError"].to_bool(true), JSONDocument(run).to_json(JSONDocument::Compact).c_str());
        MNE_VERIFY(gateway.call("mne_app_anonymize_gui", JSONObject{{"command", "anonymize.close"}}).contains("structuredContent"));

        const std::string cliBytes = bytes_of(cli);
        const std::string windowBytes = bytes_of(window);
        const std::string agentBytes = bytes_of(agent);
        mne::Log::info("{}: command line {} bytes, window {} bytes, agent {} bytes, SHA-256 {}", c.name, cliBytes.size(), windowBytes.size(), agentBytes.size(), to_hex(SHA256::hash(cliBytes)));
        MNE_VERIFY(cliBytes.size() > 1000);
        MNE_VERIFY2(windowBytes == cliBytes, c.name.c_str());
        MNE_VERIFY2(agentBytes == cliBytes, c.name.c_str());
        MNE_COMPARE(run["structuredContent"]["result"]["written"][0]["sha256"].to_std_string(), to_hex(SHA256::hash(cliBytes)));
        // Something was anonymized
        MNE_VERIFY(cliBytes != bytes_of(c.file));
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestAnonymizePaths, MNE_TEST(commandLineWindowAndAgentWriteTheSameBytes))
