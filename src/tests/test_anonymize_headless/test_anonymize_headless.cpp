//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_anonymize_headless.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_anonymize_gui --headless --control driven over the control channel as an agent drives it: the
 *           anonymize.* commands served, files opened, their fields read, options set and undone, a file written
 *           with the bytes the core writes, ui.inspect, ui.screenshot (into MNE_CPP_FIGURE_DIR when it is set) and
 *           app.quit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <anonymize_options.h>
#include <anonymize_session.h>

#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

/** @return The instance of the application started as @p pid, waiting up to a minute for its file. */
std::optional<ApplicationInstance> instance_of(std::int64_t pid)
{
    for (int i = 0; i < 600 && process_running(pid); ++i) {
        for (const ApplicationInstance& instance : find_instances("mne_anonymize_gui")) {
            if (instance.pid == pid) {
                return instance;
            }
        }
        std::this_thread::sleep_for(100ms);
    }
    return std::nullopt;
}

/** @return The result of @p method, or an empty value after printing the error. */
JSONValue call(ControlClient& client, const std::string& method, const JSONObject& params = {})
{
    const CommandOutcome outcome = client.call(method, params, 120s);
    if (!outcome) {
        std::fprintf(stderr, "%s: %s (%s)\n", method.c_str(), outcome.error().message.c_str(), outcome.error().hint.c_str());
        ++g_failures;
        return JSONValue();
    }
    return *outcome;
}

std::string sha256_of(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return to_hex(SHA256::hash(text));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_anonymize_headless");
    const std::filesystem::path phi = std::filesystem::path(ANONYMIZE_DATA_DIR) / "phi_raw.fif";
    const std::filesystem::path sample = resource_path("data") / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";

    const std::vector<std::string> args{"--headless", "--control"};
    const Expected<std::int64_t> pid = start_detached_process(MNE_ANONYMIZE_GUI_EXECUTABLE, args, dir.path() / "mne_anonymize_gui.log");
    CHECK(pid.has_value());
    const std::optional<ApplicationInstance> instance = pid ? instance_of(*pid) : std::nullopt;
    CHECK(instance.has_value());
    if (!instance) {
        std::fprintf(stderr, "mne_anonymize_gui --headless did not start\n");
        return 1;
    }
    EngineExpected<std::unique_ptr<ControlClient>> connected = ControlClient::connect(*instance, "test_anonymize_headless", ControlClientKind::Operator, 10s);
    CHECK(connected.has_value());
    if (!connected) {
        return 1;
    }
    ControlClient& client = **connected;

    // The commands of the palette: the anonymize.* commands next to the frame's (the observing ones are for agents)
    const JSONValue commands = call(client, "ui.commands");
    std::vector<std::string> served;
    for (const JSONValue& command : commands["commands"].to_array(JSONArray())) {
        if (command["id"].to_std_string().starts_with("anonymize.")) {
            served.push_back(command["id"].to_std_string());
        }
    }
    for (const char* id : {"anonymize.open", "anonymize.close", "anonymize.options", "anonymize.output", "anonymize.run"}) {
        CHECK(std::ranges::find(served, std::string(id)) != served.end());
    }

    // Files opened and their fields read
    const JSONValue opened = call(client, "anonymize.open", JSONObject{{"file", utf8_from_path(phi)}, {"files", JSONArray{utf8_from_path(sample)}}});
    CHECK(opened["opened"].to_array().size() == 2);
    const JSONValue fields = call(client, "anonymize.fields", JSONObject{{"id", "1"}});
    bool lastName = false;
    for (const JSONValue& field : fields["report"]["fields"].to_array(JSONArray())) {
        lastName = lastName || (field["id"].to_std_string() == "subject.last_name" && field["before"].to_std_string() == "Doe" && field["after"].to_std_string() == "mne_anonymize");
    }
    CHECK(lastName);

    // Options set and undone through the registry, as the window's controls set them
    CHECK(call(client, "anonymize.options", JSONObject{{"keep_sex", true}, {"shift_measurement_date", true}, {"measurement_date_offset", 35}})["options"]["keep_sex"].to_bool());
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(!call(client, "anonymize.options")["options"]["keep_sex"].to_bool(true));
    CHECK(!call(client, "edit.redo").is_null());
    CHECK(call(client, "anonymize.status")["options"]["measurement_date_offset"].to_integer() == 35);

    // A file written: the bytes the core writes with the same options
    const std::filesystem::path out = dir.path() / "phi_headless.fif";
    const JSONValue run = call(client, "anonymize.run", JSONObject{{"file", utf8_from_path(phi)}, {"output", utf8_from_path(out)}});
    CHECK(run["written"].to_array().size() == 1);
    AnonymizeOptions options;
    options.apply(call(client, "anonymize.options")["options"].to_object(JSONObject()));
    const AnonymizeReport expected = anonymize_stream(FileByteStream::open(phi, FileByteStream::Mode::Read), nullptr, options, "phi");
    CHECK(std::filesystem::exists(out) && sha256_of(out) == expected.sha256);
    CHECK(run["written"][0]["sha256"].to_std_string() == expected.sha256);
    // Over the input only with overwrite
    CHECK(!client.call("anonymize.run", JSONObject{{"file", utf8_from_path(out)}, {"output", utf8_from_path(out)}}, 60s).has_value());

    // The window behind the headless frame, and a screenshot of it
    const JSONValue inspected = call(client, "ui.inspect");
    CHECK(inspected["application"].to_std_string() == "mne_anonymize_gui");
    CHECK(inspected["state"]["tiles_shown"].to_bool());
    const char* figures = std::getenv("MNE_CPP_FIGURE_DIR");
    const std::filesystem::path shots = figures != nullptr && *figures != '\0' ? path_from_utf8(figures) : dir.path();
    std::filesystem::create_directories(shots);
    const std::filesystem::path shot = shots / "mne_anonymize_headless.png";
    const JSONValue screenshot = call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(shot)}});
    CHECK(screenshot["width"].to_integer() == 1600 && std::filesystem::exists(shot) && std::filesystem::file_size(shot) > 10000);
    std::printf("wrote %s\n", utf8_from_path(shot).c_str());

    // app.quit ends the process
    CHECK(!call(client, "app.quit").is_null());
    client.close();
    bool ended = false;
    for (int i = 0; i < 300 && !ended; ++i) {
        ended = !process_running(*pid);
        std::this_thread::sleep_for(100ms);
    }
    CHECK(ended);
    if (g_failures > 0) {
        std::ifstream log(dir.path() / "mne_anonymize_gui.log");
        std::fprintf(stderr, "%s\n%d check(s) failed\n", std::string((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>()).c_str(), g_failures);
        return 1;
    }
    std::printf("test_anonymize_headless: all checks passed\n");
    return 0;
}
