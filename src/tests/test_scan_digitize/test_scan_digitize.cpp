//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_digitize.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the Digitize step of MNE Scan (T25.3, D59): the session replays the cHPI recording of the test data
 *           (setup scan_hpi.mna), the simulated digitizer takes the fiducials, the HPI coils and the head shape of
 *           that recording, the head position node fits with the digitized coils, and a recording made then holds the
 *           points and the device to head transform of the fit and has its -dig.fif beside it. The recording is read by
 *           MNE-CPP's readers and checked against MNE-Python 1.11 (check_scan_digitization.py: mne.io.read_raw_fif
 *           against mne.channels.read_dig_fif and the points of the head); a recording without a digitization is made
 *           too, with its warnings, and a digitization of a file is used instead of digitizing.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "scan_session.h"
#include <mne/acq/fiff/head_digitization.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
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

/** Calls poll() of a session every 20 ms while it lives, as the service's main loop does. */
class Poller
{
public:
    explicit Poller(ScanSession& session)
    : m_thread([this, &session] {
        while (!m_stop.load()) {
            session.poll();
            std::this_thread::sleep_for(20ms);
        }
    })
    {
    }
    ~Poller()
    {
        m_stop.store(true);
        m_thread.join();
    }
    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;
    Poller(Poller&&) = delete;
    Poller& operator=(Poller&&) = delete;

private:
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

std::filesystem::path resources()
{
    return mne::executable_dir() / ".." / "resources";
}

std::filesystem::path head_file()
{
    return resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "test_hpiFit_raw.fif";
}

/** @return The version of the newest accepted fit of the head position node "hpi"; 0 before the first. */
std::int64_t fit_version(ScanSession& session)
{
    const auto fit = session.result("hpi", "head_position", "json");
    return fit ? (*fit)["summary"]["version"].to_integer(0) : 0;
}

std::filesystem::path python()
{
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the Digitize step of MNE Scan.
 */
class TestScanDigitize
{
public:
    void initTestCase()
    {
        MNE_VERIFY(m_dir.is_valid());
        MNE_VERIFY(m_settings.is_valid());
        static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", mne::utf8_from_path(m_settings.path())));
        if (!std::filesystem::exists(head_file())) {
            MNE_SKIP("mne-cpp-test-data is missing");
        }
    }

    //=========================================================================================================

    void recordsTheDigitizationAndTheHeadPosition()
    {
        const std::filesystem::path output = m_dir.path() / "recordings";
        ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = false, .timing = false, .agents_act_on_simulation = false});
        Poller poller(session);
        CommandRegistry& registry = session.registry();
        MNE_VERIFY(registry.find("digitize.take"));
        MNE_VERIFY(registry.find("digitize.load"));
        const auto loaded = session.load(resources() / "mne_scan" / "setups" / "scan_hpi.mna");
        MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
        MNE_VERIFY(registry.invoke("scan.start"));

        // Skipped: the recording is made and keeps the device's points and head position, with a warning (D36)
        const CommandOutcome plain = registry.invoke("recording.start", JSONObject{{"file", "plain_raw.fif"}});
        MNE_VERIFY2(plain, plain ? "" : plain.error().message.c_str());
        const JSONObject undigitized = plain->to_object()["digitization"].to_object();
        MNE_VERIFY(!undigitized.contains("file"));
        MNE_VERIFY(undigitized["warnings"].to_array().size() >= 1);
        MNE_VERIFY(undigitized["warnings"].to_array().at(0).to_std_string().find("No digitization") != std::string::npos);
        std::this_thread::sleep_for(300ms);
        MNE_VERIFY(registry.invoke("recording.stop"));
        const auto kept = read_raw_fif(output / "plain_raw.fif");
        const auto original = read_raw_fif(head_file());
        MNE_VERIFY(kept && original);
        MNE_COMPARE(kept->info.dig.size(), original->info.dig.size());
        MNE_VERIFY(std::ranges::any_of(session.events().since(0, 0, "recording"),
                                       [](const ScanEvent& event) { return event.severity == "medium" && event.text.find("No digitization") != std::string::npos; }));

        // The Digitize step: the simulated stylus takes the fiducials, the four coils and the head shape of the recording
        MNE_VERIFY(!session.status()["digitization"]["fitted"].to_bool());
        MNE_VERIFY(registry.invoke("digitize.connect", JSONObject{{"device", "simulated"}, {"head", utf8_from_path(head_file())}, {"seed", 11}}));
        MNE_VERIFY(registry.invoke("digitize.montage", JSONObject{{"montage", "none"}}));
        const CommandOutcome taken = registry.invoke("digitize.take", JSONObject{{"count", 1000}});
        MNE_VERIFY2(taken, taken ? "" : taken.error().message.c_str());
        MNE_VERIFY(taken->to_object()["complete"].to_bool());
        const HeadDigitization digitization = session.digitization();
        MNE_COMPARE(digitization.points().size(), original->info.dig.size());
        MNE_COMPARE(digitization.count(FIFFV_POINT_HPI), 4);

        // The head position node fits with the digitized coils; the recording waits for a fit made with them
        MNE_TRY_VERIFY_WITH_TIMEOUT(session.status()["digitization"]["hpi_fit"].to_bool(), 10000);
        const std::int64_t before = fit_version(session);
        MNE_TRY_VERIFY_WITH_TIMEOUT(fit_version(session) > before, 30000);
        // The status says so, for clients that wait for it
        MNE_VERIFY(session.status()["digitization"]["fitted"].to_bool());
        const CommandOutcome started = registry.invoke("recording.start", JSONObject{{"file", "digitized_raw.fif"}});
        MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
        const JSONObject report = started->to_object()["digitization"].to_object();
        MNE_COMPARE(report["warnings"].to_array().size(), std::size_t(0));
        MNE_COMPARE(report["head_position"]["node"].to_std_string(), std::string("hpi"));
        MNE_COMPARE(report["points"].to_integer(), static_cast<std::int64_t>(original->info.dig.size()));
        const std::filesystem::path dig = path_from_utf8(report["file"].to_std_string());
        MNE_COMPARE(dig.filename().string(), std::string("digitized-dig.fif"));
        const JSONArray transform = report["dev_head_t"].to_array();
        MNE_COMPARE(transform.size(), std::size_t(16));
        std::this_thread::sleep_for(500ms);
        MNE_VERIFY(registry.invoke("recording.stop"));
        MNE_VERIFY(registry.invoke("scan.stop"));

        // MNE-CPP reads the points of the -dig.fif and the fitted head position in the recording
        const std::filesystem::path recording = output / "digitized_raw.fif";
        const auto raw = read_raw_fif(recording);
        MNE_VERIFY2(raw, raw ? "" : raw.error().what());
        const Expected<DigPointSet> saved = read_dig_fif(dig);
        MNE_VERIFY(saved.has_value());
        MNE_COMPARE(raw->info.dig.size(), saved->size());
        for (std::size_t i = 0; i < saved->size(); ++i) {
            MNE_COMPARE(raw->info.dig[i].kind, (*saved)[i].kind);
            MNE_COMPARE(raw->info.dig[i].ident, (*saved)[i].ident);
            MNE_COMPARE(raw->info.dig[i].coord_frame, FIFFV_COORD_HEAD);
            for (int k = 0; k < 3; ++k) {
                MNE_COMPARE(raw->info.dig[i].r[k], (*saved)[i].r[k]);
            }
            // The stylus touched the points of the head: within 1 um of the recording replayed
            const auto same = std::ranges::find_if(original->info.dig, [&](const DigPoint& p) { return p.kind == (*saved)[i].kind && p.ident == (*saved)[i].ident; });
            MNE_VERIFY(same != original->info.dig.end());
            for (int k = 0; k < 3; ++k) {
                MNE_VERIFY(std::abs(same->r[k] - (*saved)[i].r[k]) < 1e-6F);
            }
        }
        MNE_COMPARE(raw->info.dev_head_t.from, FIFFV_COORD_DEVICE);
        MNE_COMPARE(raw->info.dev_head_t.to, FIFFV_COORD_HEAD);
        for (int i = 0; i < 16; ++i) {
            MNE_VERIFY(std::abs(static_cast<double>(raw->info.dev_head_t.trans(i / 4, i % 4)) - transform.at(static_cast<std::size_t>(i)).to_double()) < 1e-6);
        }
        // The fit lands where the head of the recording was: the head moves in it by up to 4 mm and 6 degrees from the
        // head position of its measurement info, a coil taken for another would put it centimetres away
        const Eigen::Vector3f moved = raw->info.dev_head_t.trans.block<3, 1>(0, 3) - original->info.dev_head_t.trans.block<3, 1>(0, 3);
        std::printf("HPI fit %.2f mm from the head position of test_hpiFit_raw.fif\n", static_cast<double>(moved.norm()) * 1000.0);
        MNE_VERIFY(moved.norm() < 0.01F);

        // MNE-Python reads the same
        const std::filesystem::path exe = python();
        if (exe.empty()) {
            std::printf("SKIP the reading with MNE-Python: no python\n");
        } else {
            const JSONObject spec{{"recording", utf8_from_path(recording)}, {"dig", utf8_from_path(dig)}, {"dev_head_t", transform}, {"head", utf8_from_path(head_file())}};
            const std::filesystem::path specPath = m_dir.file_path("spec.json");
            MNE_VERIFY(write_text_file(specPath, JSONDocument(spec).to_json()).has_value());
            ProcessOptions options;
            options.timeout = std::chrono::milliseconds(300000);
            const ProcessResult process = run_process(exe, std::vector<std::string>{CHECK_SCRIPT, utf8_from_path(specPath)}, options);
            MNE_VERIFY(process.started && !process.timed_out);
            std::string output_text(trimmed(process.std_out));
            std::erase(output_text, '\r');
            if (process.exit_code == 2) {
                std::printf("SKIP the reading with MNE-Python: %s\n", output_text.c_str());
            } else {
                std::printf("%s\n", output_text.c_str());
                MNE_VERIFY2(process.exit_code == 0 && output_text.ends_with("OK"), (output_text + "\n" + process.std_err).c_str());
            }
        }

        // A digitization of a file instead of digitizing: the -dig.fif just saved
        MNE_VERIFY(registry.invoke("digitize.clear"));
        MNE_VERIFY(registry.invoke("digitize.load", JSONObject{{"file", utf8_from_path(dig)}}));
        MNE_COMPARE(session.digitization().dig().size(), saved->size());
        MNE_VERIFY(registry.invoke("scan.start"));
        const CommandOutcome again = registry.invoke("recording.start", JSONObject{{"file", "loaded-raw.fif"}});
        MNE_VERIFY(again);
        MNE_COMPARE(again->to_object()["digitization"]["file"].to_std_string(), utf8_from_path(output / "loaded-dig.fif"));
        MNE_VERIFY(registry.invoke("recording.stop"));
        // A coil taken out: the recording says what is missing
        MNE_VERIFY(registry.invoke("digitize.remove", JSONObject{{"label", "HPI 2"}}));
        const CommandOutcome incomplete = registry.invoke("recording.start", JSONObject{{"file", "incomplete_raw.fif"}});
        MNE_VERIFY(incomplete);
        const JSONArray missing = incomplete->to_object()["digitization"]["warnings"].to_array();
        MNE_VERIFY(std::ranges::any_of(missing, [](const JSONValue& warning) { return warning.to_std_string().find("HPI 2 is not taken yet") != std::string::npos; }));
        MNE_VERIFY(registry.invoke("recording.stop"));
        // The stylus cannot add to the head coordinates of a file: they have no head reference sensor
        const CommandOutcome mixed = registry.invoke("digitize.take");
        MNE_VERIFY(!mixed.has_value());
        MNE_COMPARE(mixed.error().code, std::string("invalid_params"));
        MNE_VERIFY(registry.invoke("digitize.load", JSONObject{{"file", utf8_from_path(dig)}}));
        MNE_VERIFY(registry.invoke("scan.stop"));
        const auto reloaded = read_raw_fif(output / "loaded-raw.fif");
        MNE_VERIFY(reloaded);
        MNE_COMPARE(reloaded->info.dig.size(), saved->size());
        MNE_VERIFY(session.status()["digitization"]["complete"].to_bool());
    }

private:
    mne::TemporaryDirectory m_dir;
    mne::TemporaryDirectory m_settings;
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestScanDigitize, MNE_TEST(recordsTheDigitizationAndTheHeadPosition))
