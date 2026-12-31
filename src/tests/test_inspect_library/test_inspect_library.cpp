//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inspect_library.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect (D62, T27.2) on a BIDS dataset of three subjects written by MNE-CPP's BIDS
 *           writer from the test data: its metadata equal what mne-bids reads (the expected values were generated
 *           with MNE-Python and mne-bids by data/make_library_oracle.py), search and filters, flags, stars and notes
 *           kept in the user's settings and never in the dataset, the metadata of every kind (evoked responses as
 *           mne.read_evokeds reads them) read by a job after the library is listed and cached, previews drawn off the
 *           asking thread and cached
 *           until a file changes, and the inspect.library.* commands with the read-only admission of MNE Inspect.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <analyze_commands.h>
#include <analyze_session.h>
#include <inspect_library.h>
#include <inspect_library_commands.h>
#include <inspect_previews.h>
#include <analyze_window.h>
#include <inspect_library_view.h>
#include <inspect_profile.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/bids/bids_dataset.h>
#include <mne/io/bids/bids_path.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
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

std::filesystem::path test_data(std::string_view relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

/** A recording of the test's dataset: the arguments of mne_raw_to_bids, the source below resources/data. */
struct Recording
{
    std::string source;            /**< Below resources/data. */
    std::vector<std::string> args; /**< The other arguments. */
};

/**
 * Three subjects in one or two sessions with two runs each: MEG of two systems cropped (the sample data's events
 * found on STI 014, channels marked bad), EEG of EDF and iEEG of BrainVision, with power line frequencies. The workflow
 * scenario mne-inspect/library prepares the same dataset with the same commands.
 */
const std::vector<Recording>& recordings()
{
    static const std::vector<Recording> list = {
        {"mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif", {"--subject", "01", "--session", "01", "--task", "audvis", "--run", "01", "--tmin", "0", "--tmax", "5", "--events", "STI 014"}},
        {"mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif", {"--subject", "01", "--session", "01", "--task", "audvis", "--run", "02", "--tmin", "5", "--tmax", "10", "--events", "STI 014"}},
        {"mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif",
         {"--subject", "01", "--session", "02", "--task", "audvis", "--run", "01", "--tmin", "10", "--tmax", "15", "--events", "STI 014", "--bads", "MEG 1332,EEG 001", "--line-freq", "60"}},
        {"mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif", {"--subject", "02", "--session", "01", "--task", "audvis", "--run", "01", "--tmin", "0", "--tmax", "4"}},
        {"mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif", {"--subject", "02", "--session", "01", "--task", "audvis", "--run", "02", "--tmin", "4", "--tmax", "8", "--bads", "MEG0113"}},
        {"mne-cpp-test-data/BIDS/sub-02/ses-01/eeg/sub-02_ses-01_task-rest_eeg.edf", {"--subject", "03", "--task", "rest", "--run", "01", "--line-freq", "50"}},
        {"mne-cpp-test-data/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr", {"--subject", "03", "--task", "rest", "--run", "02", "--datatype", "ieeg", "--line-freq", "50"}}};
    return list;
}

/** Writes the test's BIDS dataset with mne_raw_to_bids, MNE-CPP's BIDS writer. */
bool write_dataset(const std::filesystem::path& root)
{
    for (const Recording& recording : recordings()) {
        std::vector<std::string> args{"--raw", utf8_from_path(test_data(recording.source)), "--bids-root", utf8_from_path(root), "--dataset-name", "MNE Inspect library test"};
        args.insert(args.end(), recording.args.begin(), recording.args.end());
        const ProcessResult written = run_process(path_from_utf8(RAW_TO_BIDS), args);
        if (!written.ok()) {
            std::printf("  mne_raw_to_bids %s failed (%d): %s%s\n", join(args, " ").c_str(), written.exit_code, written.error.c_str(), written.std_err.c_str());
            return false;
        }
    }
    return true;
}

/** @return Every file below a folder with its size and last write time. */
std::map<std::string, std::pair<std::uintmax_t, std::filesystem::file_time_type>> snapshot(const std::filesystem::path& root)
{
    std::map<std::string, std::pair<std::uintmax_t, std::filesystem::file_time_type>> files;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            files[utf8_from_path(entry.path().lexically_relative(root))] = {entry.file_size(), entry.last_write_time()};
        }
    }
    return files;
}

/** @return The fraction of pixels of an image that are not near white. */
double drawn_fraction(const RasterImage& image)
{
    std::int64_t drawn = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const RGB c = image.pixel(x, y);
            drawn += (c.r < 230 || c.g < 230 || c.b < 230) ? 1 : 0;
        }
    }
    return static_cast<double>(drawn) / static_cast<double>(std::max(1, image.width() * image.height()));
}

/** @return The fraction of pixels that are hot (red over blue): the colours of an estimate on the grey cortex. */
double hot_fraction(const RasterImage& image)
{
    std::int64_t hot = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const RGB c = image.pixel(x, y);
            hot += (c.r > 180 && static_cast<int>(c.r) - static_cast<int>(c.b) > 80) ? 1 : 0;
        }
    }
    return static_cast<double>(hot) / static_cast<double>(std::max(1, image.width() * image.height()));
}

/** Runs what the application was handed until the scan of the library's metadata ended; returns whether it did. */
bool settle_scan(viz::Application& application, const InspectLibrarySession& session, std::string job = {})
{
    if (job.empty()) {
        job = session.scan_job();
    }
    const auto running = [&application, &job]() {
        const std::optional<viz::JobStatus> status = job.empty() ? std::nullopt : application.job(job);
        return status.has_value() && status->state == viz::JobState::Running;
    };
    // The session's scan and the application's job both end: the job is posted to end after the session's scan
    for (int i = 0; i < 2400 && (!session.scan_job().empty() || running()); ++i) {
        application.process_posted();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    application.process_posted();
    return session.scan_job().empty() && !running();
}

/** Tasks handed to the application's thread, run when the test pumps them. */
class TaskQueue
{
public:
    InspectLibrarySession::Dispatcher dispatcher()
    {
        return [this](std::function<void()> task) {
            const std::scoped_lock lock(m_mutex);
            m_tasks.push_back(std::move(task));
        };
    }

    /** Runs the queued tasks; returns how many ran. */
    int pump()
    {
        std::deque<std::function<void()>> tasks;
        {
            const std::scoped_lock lock(m_mutex);
            tasks.swap(m_tasks);
        }
        for (const std::function<void()>& task : tasks) {
            task();
        }
        return static_cast<int>(tasks.size());
    }

private:
    std::mutex m_mutex;
    std::deque<std::function<void()>> m_tasks;
};

} // namespace

//=============================================================================================================
/**
 * @brief Tests the library of MNE Inspect.
 */
class TestInspectLibrary
{
public:
    void initTestCase();
    void rawToBidsTool();
    void listsDatasetFromSidecars();
    void equalsMneBids();
    void readsHeadersOfAFolder();
    void filters();
    void annotationsInSettingsOnly();
    void scansMetadataAsAJob();
    void previewsInBackgroundAndCached();
    void commands();
    void libraryWindow();
    void libraryWindowOfAFolder();

private:
    TemporaryDirectory m_dir;
    std::filesystem::path m_root;
};

//=============================================================================================================

void TestInspectLibrary::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    MNE_VERIFY(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(m_dir.path() / "settings")));
    MNE_VERIFY(mne::test::unset_environment("MNE_CPP_CACHE_DIR"));
    // MNE_INSPECT_LIBRARY_DATASET keeps the dataset for data/make_library_oracle.py, and its previews beside it to look at
    const char* keep = std::getenv("MNE_INSPECT_LIBRARY_DATASET"); // NOLINT(concurrency-mt-unsafe): one thread
    m_root = keep != nullptr && *keep != '\0' ? path_from_utf8(keep) : m_dir.path() / "ds";
    if (m_root != m_dir.path() / "ds") {
        MNE_VERIFY(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(m_root.parent_path() / "library_settings")));
    }
    std::filesystem::remove_all(m_root);
    const auto started = std::chrono::steady_clock::now();
    MNE_VERIFY(write_dataset(m_root));
    std::printf("  wrote the dataset of %zu recordings in %.2f s\n", recordings().size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
}

//=============================================================================================================

void TestInspectLibrary::rawToBidsTool()
{
    const std::filesystem::path root = m_dir.path() / "tool";
    const std::string fif = utf8_from_path(test_data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"));
    const std::string edf = utf8_from_path(test_data("mne-cpp-test-data/EEG/test_reduced.edf"));
    const auto tool = [](std::vector<std::string> args) {
        return run_process(path_from_utf8(RAW_TO_BIDS), args);
    };
    // The datatype follows the recording: meg with MEG channels, else eeg; the whole recording without a crop
    const ProcessResult meg = tool({"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x"});
    MNE_VERIFY2(meg.ok(), meg.std_err.c_str());
    const std::filesystem::path written = root / "sub-07" / "meg" / "sub-07_task-x_meg.fif";
    // The file written is its last line of output, after what reading the recording logs
    std::string output = meg.std_out;
    std::erase(output, '\r');
    const StringList lines = split(trimmed(output), '\n', true);
    MNE_VERIFY(!lines.empty());
    MNE_COMPARE(path_from_utf8(lines.back()), written);
    MNE_VERIFY(std::filesystem::file_size(written) == std::filesystem::file_size(path_from_utf8(fif)));
    const ProcessResult eeg = tool({"--raw", edf, "--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x", "--acquisition", "lo"});
    MNE_VERIFY2(eeg.ok(), eeg.std_err.c_str());
    MNE_VERIFY(std::filesystem::exists(root / "sub-07" / "eeg" / "sub-07_task-x_acq-lo_eeg.edf"));
    // Written once; again only with --overwrite
    MNE_COMPARE(tool({"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x"}).exit_code, 1);
    MNE_VERIFY(tool({"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x", "--overwrite"}).ok());
    // What it refuses, with exit code 1
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x"},
             {"--raw", utf8_from_path(m_dir.path() / "missing_raw.fif"), "--bids-root", utf8_from_path(root), "--subject", "07", "--task", "x"},
             {"--raw", edf, "--bids-root", utf8_from_path(root), "--subject", "08", "--task", "x", "--tmax", "2"},
             {"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "08", "--task", "x", "--tmin", "soon"},
             {"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "08", "--task", "x", "--tmin", "100"},
             {"--raw", fif, "--bids-root", utf8_from_path(root), "--subject", "08", "--task", "x", "--tmax", "2", "--events", "STI 999"}}) {
        const ProcessResult refused = tool(args);
        MNE_VERIFY2(refused.started && refused.exit_code == 1, join(args, " ").c_str());
    }
    MNE_VERIFY(!std::filesystem::exists(root / "sub-08"));
    MNE_VERIFY(tool({"--describe-json"}).ok());
}

//=============================================================================================================

void TestInspectLibrary::listsDatasetFromSidecars()
{
    const auto started = std::chrono::steady_clock::now();
    const Expected<InspectLibrary> library = InspectLibrary::open(m_root);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    MNE_VERIFY2(library.has_value(), library ? "" : library.error().what());
    std::printf("  listed %zu files of the dataset in %.3f s\n", library->items().size(), seconds);
    MNE_VERIFY(library->bids());
    MNE_COMPARE(library->name(), std::string("MNE Inspect library test"));
    MNE_COMPARE(library->items().size(), recordings().size());
    const InspectLibraryItem* run = library->find("sub-01/ses-02/meg/sub-01_ses-02_task-audvis_run-01_meg.fif");
    MNE_VERIFY(run != nullptr);
    MNE_VERIFY(run->bids);
    MNE_VERIFY(run->kind == AnalyzeFileKind::Raw);
    MNE_COMPARE(run->title(), std::string("sub-01 \xC2\xB7 ses-02 \xC2\xB7 audvis \xC2\xB7 run 01"));
    MNE_VERIFY(run->size > 0 && run->modified != 0);
    // The sidecars of a dataset MNE-CPP wrote say everything: no header is read
    for (const char* field : {"sfreq", "duration", "channel_types", "bads", "events", "digitized", "line_freq", "acq_time"}) {
        const auto source = run->info.source.find(field);
        MNE_VERIFY2(source != run->info.source.end() && source->second == "sidecar", field);
    }
    MNE_COMPARE(run->info.line_freq.value_or(0.0), 60.0);
    // In the order of channels.tsv, as mne-bids reads them
    MNE_COMPARE(run->info.bads, (std::vector<std::string>{"MEG 1332", "MEG 2443", "EEG 001", "EEG 053"}));
    MNE_VERIFY(run->info.events.value_or(0) > 0);
    MNE_VERIFY(run->info.digitized.value_or(false));
    // The sample data has no power line frequency in its header nor its sidecar: unknown, as mne-bids says
    const InspectLibraryItem* first = library->find("sub-01/ses-01/meg/sub-01_ses-01_task-audvis_run-01_meg.fif");
    MNE_VERIFY(first != nullptr && !first->info.line_freq);
    MNE_VERIFY(first->error.empty());
    const JSONObject json = first->to_json();
    MNE_COMPARE(json["subject"].to_std_string(), std::string("01"));
    MNE_VERIFY(json["info"]["line_freq"].is_null());
    MNE_COMPARE(json["info"]["channels"].to_int(), 376);
    const JSONObject facets = library->facets();
    MNE_COMPARE(facets["subject"].to_array().size(), std::size_t{3});
    MNE_COMPARE(facets["datatype"].to_array().size(), std::size_t{3});
}

//=============================================================================================================

void TestInspectLibrary::equalsMneBids()
{
    // The expected values were generated with mne-bids 0.21 and MNE-Python 1.13 (make_library_oracle.py) from the dataset
    // this test writes
    const std::filesystem::path oracleFile = std::filesystem::path(DATA_DIR) / "library_oracle.json";
    const Expected<std::string> oracleText = read_text_file(oracleFile);
    MNE_VERIFY2(oracleText.has_value(), utf8_from_path(oracleFile).c_str());
    const JSONObject oracle = JSONDocument::from_json(*oracleText).object();
    // mne_bids.get_entity_vals
    for (const char* entity : {"subject", "session", "task", "run"}) {
        std::vector<std::string> expected;
        for (const JSONValue& value : oracle["entities"][entity].to_array()) {
            expected.push_back(value.to_std_string());
        }
        MNE_COMPARE(BIDSDataset::entity_values(m_root, entity), expected);
    }
    const Expected<InspectLibrary> library = InspectLibrary::open(m_root);
    MNE_VERIFY(library.has_value());
    // mne_bids.BIDSPath.match(): the recordings, and read_raw_bids() of each
    const JSONObject& expectedRecordings = oracle["recordings"].to_object();
    MNE_COMPARE(library->items().size(), expectedRecordings.size());
    double worstRate = 0.0;
    double worstDuration = 0.0;
    int events = 0;
    for (const auto& member : expectedRecordings) {
        const InspectLibraryItem* item = library->find(member.key());
        MNE_VERIFY2(item != nullptr, member.key().c_str());
        const JSONObject& want = member.value().to_object();
        const std::string what = item->id;
        MNE_VERIFY2(item->subject == want["subject"].to_std_string() && item->task == want["task"].to_std_string() && item->run == want["run"].to_std_string() &&
                        item->datatype == want["datatype"].to_std_string() && item->session == want["session"].to_string(""),
                    what.c_str());
        worstRate = std::max(worstRate, std::abs(item->info.sfreq.value_or(0.0) - want["sfreq"].to_double()));
        worstDuration = std::max(worstDuration, std::abs(item->info.duration.value_or(0.0) - want["duration"].to_double()));
        MNE_VERIFY2(std::abs(item->info.sfreq.value_or(0.0) - want["sfreq"].to_double()) < 1e-6, what.c_str());
        MNE_VERIFY2(std::abs(item->info.duration.value_or(0.0) - want["duration"].to_double()) < 1e-6, what.c_str());
        MNE_VERIFY2(item->info.channel_count() == want["nchan"].to_int(), what.c_str());
        std::map<std::string, int, std::less<>> types;
        for (const auto& type : want["channel_types"].to_object()) {
            types[type.key()] = type.value().to_int();
        }
        MNE_VERIFY2(item->info.channel_types == types, what.c_str());
        std::vector<std::string> bads;
        for (const JSONValue& bad : want["bads"].to_array()) {
            bads.push_back(bad.to_std_string());
        }
        MNE_VERIFY2(item->info.bads == bads, what.c_str());
        MNE_VERIFY2(want["line_freq"].is_null() ? !item->info.line_freq : std::abs(item->info.line_freq.value_or(0.0) - want["line_freq"].to_double()) < 1e-9, what.c_str());
        MNE_VERIFY2(item->info.digitized.value_or(false) == want["digitized"].to_bool(), what.c_str());
        // Events: the rows of events.tsv, else the markers of a BrainVision file; without events.tsv mne-bids counts the
        // annotations of the file, which MNE-CPP does not read of EDF+ and FIFF files (the library says it does not know)
        if (item->info.events) {
            MNE_VERIFY2(*item->info.events == want["events"].to_int(), what.c_str());
            ++events;
        }
    }
    MNE_COMPARE(events, 4);
    std::printf("  %zu recordings equal mne-bids: entities, channels by type, bads, line frequency, digitization, events of %d; sfreq within %.1e Hz, duration within %.1e s\n",
                expectedRecordings.size(), events, worstRate, worstDuration);
}

//=============================================================================================================

void TestInspectLibrary::readsHeadersOfAFolder()
{
    // A folder that is no dataset: every file MNE reads, raw data with the metadata of its header
    const std::filesystem::path folder = m_dir.path() / "folder";
    std::filesystem::create_directories(folder / "nested");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"), folder / "sample_audvis_trunc_raw.fif");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), folder / "nested" / "sample_audvis-ave.fif");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/EEG/test_reduced.edf"), folder / "nested" / "test_reduced.edf");
    MNE_VERIFY(write_text_file(folder / "notes.txt", "not a recording").has_value());
    std::filesystem::create_directories(folder / ".hidden");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), folder / ".hidden" / "other-ave.fif");
    const Expected<InspectLibrary> library = InspectLibrary::open(folder);
    MNE_VERIFY(library.has_value());
    MNE_VERIFY(!library->bids());
    MNE_COMPARE(library->name(), std::string("folder"));
    MNE_COMPARE(library->items().size(), std::size_t{3});
    const InspectLibraryItem* raw = library->find("sample_audvis_trunc_raw.fif");
    MNE_VERIFY(raw != nullptr && !raw->bids && raw->subject.empty());
    MNE_COMPARE(raw->title(), std::string("sample_audvis_trunc_raw.fif"));
    MNE_COMPARE(raw->info.source.at("sfreq"), std::string("header"));
    MNE_VERIFY(std::abs(raw->info.sfreq.value_or(0.0) - 300.3074951171875) < 1e-3);
    MNE_COMPARE(raw->info.channel_types.at("grad"), 204);
    MNE_COMPARE(raw->info.channel_types.at("mag"), 102);
    MNE_COMPARE(raw->info.channel_types.at("eeg"), 60);
    MNE_COMPARE(raw->info.channel_types.at("stim"), 9);
    MNE_COMPARE(raw->info.bads, (std::vector<std::string>{"MEG 2443", "EEG 053"}));
    MNE_VERIFY(raw->info.digitized.value_or(false));
    MNE_VERIFY(!raw->info.events);
    MNE_VERIFY(raw->info.acq_time.starts_with("2002-12-03T19:01:10"));
    // Evoked responses with the measurement info of their file (IN-003), as mne.read_evokeds reads it: 376 channels
    // at 600.615 Hz, MEG 2443 and EEG 053 bad, 4 conditions of nave 55, 61, 67, 58 (MNE-Python 1.13)
    const InspectLibraryItem* evoked = library->find("nested/sample_audvis-ave.fif");
    MNE_VERIFY(evoked != nullptr && evoked->kind == AnalyzeFileKind::Evoked && evoked->read && evoked->error.empty());
    MNE_COMPARE(evoked->folder(), std::string("nested"));
    MNE_COMPARE(evoked->info.channel_count(), 376);
    MNE_COMPARE(evoked->info.bads, (std::vector<std::string>{"MEG 2443", "EEG 053"}));
    MNE_VERIFY(std::abs(evoked->info.sfreq.value_or(0.0) - 600.614990234375) < 1e-3);
    MNE_COMPARE(evoked->info.fact("Conditions"), std::string("4"));
    MNE_VERIFY(evoked->info.fact("Left Auditory").starts_with("55 averaged"));
    InspectLibraryFilter bad;
    bad.has_bads = true;
    bad.kind = "evoked";
    MNE_COMPARE(library->list(bad).size(), std::size_t{1});
    const InspectLibraryItem* edf = library->find("nested/test_reduced.edf");
    MNE_VERIFY(edf != nullptr && edf->kind == AnalyzeFileKind::Raw);
    MNE_COMPARE(edf->info.sfreq.value_or(0.0), 512.0);
    // A header that cannot be read is said, not hidden
    InspectRecordingInfo info;
    MNE_VERIFY(!inspect_read_header(folder / "notes.txt", info).has_value());
    // An epoched EEGLAB file (MATLAB v7.3) is described by its trials, as mne.read_epochs_eeglab reads them: 4 of 8
    // samples at 50 Hz (eeglab_oracle.json)
    InspectRecordingInfo trials;
    MNE_VERIFY(inspect_read_header(std::filesystem::path(DATA_DIR).parent_path().parent_path() / "test_io_eeglab_python" / "data" / "epochs-h5.set", trials).has_value());
    MNE_VERIFY2(trials.events == 4 && trials.sfreq == 50.0 && std::abs(trials.duration.value_or(0.0) - 4 * 8 / 50.0) < 1e-9 && trials.source.at("events") == "header",
                std::format("{} events, {} Hz, {} s", trials.events.value_or(-1), trials.sfreq.value_or(-1.0), trials.duration.value_or(-1.0)).c_str());
    MNE_COMPARE(InspectLibrary::open(folder / "missing").error().code, ErrorCode::NotFound);
}

//=============================================================================================================

void TestInspectLibrary::filters()
{
    const Expected<InspectLibrary> library = InspectLibrary::open(m_root);
    MNE_VERIFY(library.has_value());
    const auto count = [&library](const InspectLibraryFilter& filter) {
        return library->list(filter).size();
    };
    InspectLibraryFilter filter;
    MNE_VERIFY(filter.empty());
    MNE_COMPARE(count(filter), std::size_t{7});
    filter.subject = "01";
    MNE_COMPARE(count(filter), std::size_t{3});
    filter.session = "02";
    MNE_COMPARE(count(filter), std::size_t{1});
    filter = {};
    filter.task = "rest";
    MNE_COMPARE(count(filter), std::size_t{2});
    filter = {};
    filter.datatype = "meg";
    MNE_COMPARE(count(filter), std::size_t{5});
    filter = {};
    filter.has_bads = true;
    // The sample data's bads, and the one marked in sub-02's second run
    MNE_COMPARE(count(filter), std::size_t{4});
    filter.has_bads = false;
    MNE_COMPARE(count(filter), std::size_t{3});
    filter = {};
    filter.sfreq = 600.0;
    MNE_COMPARE(count(filter), std::size_t{2});
    filter.sfreq = 300.3;
    MNE_COMPARE(count(filter), std::size_t{3});
    filter = {};
    filter.kind = "raw";
    MNE_COMPARE(count(filter), std::size_t{7});
    filter.kind = "evoked";
    MNE_COMPARE(count(filter), std::size_t{0});
    // Words of the name and metadata, all of them, in any case
    filter = {};
    filter.text = "AUDVIS run-02";
    MNE_COMPARE(count(filter), std::size_t{2});
    filter.text = "MEG 1332";
    MNE_COMPARE(count(filter), std::size_t{1});
    filter.text = "ieeg";
    MNE_COMPARE(count(filter), std::size_t{1});
    filter.text = "nothing-like-this";
    MNE_COMPARE(count(filter), std::size_t{0});
    filter = {};
    filter.flag = InspectFlag::Pick;
    filter.min_rating = 3;
    MNE_COMPARE(count(filter), std::size_t{0});
    const JSONObject json = filter.to_json();
    MNE_COMPARE(json["flag"].to_std_string(), std::string("pick"));
    MNE_COMPARE(json["min_rating"].to_int(), 3);
    MNE_VERIFY(!json.contains("subject"));
}

//=============================================================================================================

void TestInspectLibrary::annotationsInSettingsOnly()
{
    Expected<InspectLibrary> library = InspectLibrary::open(m_root);
    MNE_VERIFY(library.has_value());
    const auto before = snapshot(m_root);
    const std::string id = "sub-02/ses-01/meg/sub-02_ses-01_task-audvis_run-02_meg.fif";
    InspectAnnotation annotation;
    annotation.flag = InspectFlag::Reject;
    annotation.rating = 9;
    annotation.note = "a bad channel at the front";
    MNE_VERIFY(library->annotate(id, annotation).has_value());
    MNE_COMPARE(library->annotations().of(id).rating, 5);
    MNE_VERIFY(!library->annotations().of(id).changed.empty());
    MNE_COMPARE(library->annotate("sub-09/none.fif", annotation).error().code, ErrorCode::NotFound);
    // Nothing is written into the dataset (IN-005): the annotations are kept in the user's settings
    MNE_VERIFY(snapshot(m_root) == before);
    const std::filesystem::path sidecar = InspectAnnotations::file_of(m_root);
    MNE_VERIFY(std::filesystem::exists(sidecar));
    MNE_VERIFY(utf8_from_path(sidecar).starts_with(utf8_from_path(user_settings_dir())));
    const JSONObject written = JSONDocument::from_json(*read_text_file(sidecar)).object();
    MNE_COMPARE(written["schema"].to_std_string(), std::string("mne-cpp.inspect-library/1"));
    MNE_VERIFY(path_from_utf8(written["root"].to_std_string()) == std::filesystem::absolute(m_root).lexically_normal());
    MNE_COMPARE(written["items"][id]["flag"].to_std_string(), std::string("reject"));
    MNE_COMPARE(written["items"][id]["rating"].to_int(), 5);
    MNE_COMPARE(written["items"][id]["note"].to_std_string(), std::string("a bad channel at the front"));

    // Read again with the library, and found by the filters; keys it does not know are kept
    MNE_VERIFY(write_text_file(sidecar, R"({"schema": "mne-cpp.inspect-library/1", "owner": "lab", "items": {")" + id + R"(": {"flag": "reject", "rating": 5, "note": "a bad channel at the front"}, "gone.fif": {"flag": "odd", "rating": 2}}})")
                   .has_value());
    library = InspectLibrary::open(m_root);
    MNE_VERIFY(library.has_value());
    MNE_VERIFY(library->annotations().of(id).flag == InspectFlag::Reject);
    MNE_VERIFY(library->annotations().of("gone.fif").flag == InspectFlag::None);
    InspectLibraryFilter rejected;
    rejected.flag = InspectFlag::Reject;
    MNE_COMPARE(library->list(rejected).size(), std::size_t{1});
    rejected.text = "front";
    MNE_COMPARE(library->list(rejected).size(), std::size_t{1});
    // Taking flag, stars and note away leaves the file out of the annotations
    MNE_VERIFY(library->annotate(id, InspectAnnotation{}).has_value());
    const JSONObject cleared = JSONDocument::from_json(*read_text_file(sidecar)).object();
    MNE_VERIFY(!cleared["items"].to_object().contains(id));
    MNE_COMPARE(cleared["owner"].to_std_string(), std::string("lab"));
    MNE_VERIFY(snapshot(m_root) == before);

    // A file that is not MNE Inspect's is refused, not overwritten
    MNE_VERIFY(write_text_file(sidecar, R"({"schema": "someone-else/1"})").has_value());
    MNE_COMPARE(InspectLibrary::open(m_root).error().code, ErrorCode::Format);
    MNE_VERIFY(write_text_file(sidecar, "no json").has_value());
    MNE_COMPARE(InspectAnnotations::read(m_root).error().code, ErrorCode::Format);
    std::filesystem::remove(sidecar);
    // A file that went away is not annotated
    const std::filesystem::path gone = m_dir.path() / "gone";
    std::filesystem::create_directories(gone);
    std::filesystem::copy_file(test_data("mne-cpp-test-data/EEG/test_reduced.edf"), gone / "test_reduced.edf");
    Expected<InspectLibrary> vanishing = InspectLibrary::open(gone);
    MNE_VERIFY(vanishing.has_value());
    std::filesystem::remove_all(gone);
    MNE_VERIFY(!vanishing->annotate("test_reduced.edf", annotation).has_value());
    MNE_VERIFY(vanishing->annotations().items().empty());
    MNE_COMPARE(inspect_flag_name(InspectFlag::Pick), std::string_view("pick"));
    MNE_VERIFY(!inspect_flag_from_name("maybe").has_value());
}

//=============================================================================================================

void TestInspectLibrary::scansMetadataAsAJob()
{
    // A folder is listed at once and its metadata are read by a job with progress (IN-004): the files appear before
    // their metadata, which arrive in batches, and are cached, so that the library opens again without reading
    const std::filesystem::path folder = m_dir.path() / "scanned";
    std::filesystem::create_directories(folder / "a");
    std::filesystem::create_directories(folder / "b");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), folder / "a" / "sample_audvis-ave.fif");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), folder / "b" / "sample_audvis-ave.fif");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif"), folder / "sample_audvis-cov.fif");
    std::filesystem::copy_file(test_data("mne-cpp-test-data/EEG/test_reduced.edf"), folder / "test_reduced.edf");
    std::filesystem::remove(InspectLibrary::header_cache_of(folder));
    const auto before = snapshot(folder);

    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "scan");
    application.registry().set_admission(inspect_admission);
    InspectLibrarySession session([&application](std::function<void()> task) { application.post(std::move(task)); });
    const InspectLibraryCommands commands(application, session);
    std::vector<InspectLibrarySession::Change> changes;
    const int listener = session.add_listener([&changes](InspectLibrarySession::Change change) { changes.push_back(change); });

    const Expected<InspectLibrary> listed = InspectLibrary::list(folder);
    MNE_VERIFY(listed.has_value());
    MNE_COMPARE(listed->items().size(), std::size_t{4});
    MNE_COMPARE(listed->unread().size(), std::size_t{4});
    MNE_VERIFY(listed->find("a/sample_audvis-ave.fif")->info.channel_types.empty());

    const CommandOutcome opened = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(folder)}});
    MNE_VERIFY2(opened.has_value(), opened ? "" : opened.error().message.c_str());
    MNE_COMPARE((*opened)["items"].to_int(), 4);
    MNE_COMPARE((*opened)["unread"].to_int(), 4);
    const std::string job = (*opened)["scan"].to_std_string();
    MNE_VERIFY(!job.empty());
    MNE_COMPARE(session.scan_job(), job);
    MNE_COMPARE(session.to_json()["scan"]["total"].to_int(), 4);
    // A second scan is refused while one runs
    MNE_COMPARE(application.run("inspect.library.scan").error().code, std::string("disabled"));
    MNE_VERIFY(settle_scan(application, session, job));
    MNE_VERIFY(std::ranges::find(changes, InspectLibrarySession::Change::Read) != changes.end());
    const std::optional<viz::JobStatus> status = application.job(job);
    MNE_VERIFY(status.has_value() && status->state == viz::JobState::Done && status->fraction == 1.0);
    MNE_COMPARE(status->result["read"].to_int(), 4);
    MNE_VERIFY(session.library()->unread().empty());
    MNE_COMPARE(session.to_json()["unread"].to_int(), 0);
    // Two files of the same name tell apart by their folders; Compare has the facts of evoked responses
    const InspectLibraryItem* a = session.library()->find("a/sample_audvis-ave.fif");
    const InspectLibraryItem* cov = session.library()->find("sample_audvis-cov.fif");
    MNE_VERIFY(a != nullptr && cov != nullptr);
    MNE_COMPARE(a->info.channel_count(), 376);
    MNE_COMPARE(a->folder(), std::string("a"));
    // The covariance's bad channels, as mne.read_cov reads them, and its degrees of freedom (nfree 15972)
    MNE_COMPARE(cov->info.bads, (std::vector<std::string>{"MEG 2443", "EEG 053"}));
    MNE_COMPARE(cov->info.fact("Degrees of freedom"), std::string("15972"));
    const CommandOutcome listing = application.run("inspect.library.list", JSONObject{{"has_bads", true}, {"limit", 1}});
    MNE_COMPARE((*listing)["listed"].to_int(), 3);
    MNE_COMPARE((*listing)["returned"].to_int(), 1);
    MNE_VERIFY((*listing)["more"].to_bool());
    MNE_COMPARE((*listing)["items"][0]["folder"].to_std_string(), std::string("a"));
    const CommandOutcome next = application.run("inspect.library.list", JSONObject{{"has_bads", true}, {"offset", 2}, {"limit", 5}});
    MNE_COMPARE((*next)["returned"].to_int(), 1);
    MNE_VERIFY(!(*next)["more"].to_bool());
    const CommandOutcome compared = application.run("inspect.library.compare", JSONObject{{"a", "a/sample_audvis-ave.fif"}, {"b", "sample_audvis-cov.fif"}});
    MNE_VERIFY(compared.has_value());
    bool conditions = false;
    bool bads = false;
    for (const JSONValue& row : (*compared)["rows"].to_array()) {
        conditions |= row["field"].to_string() == "facts.Conditions" && row["a"].to_string() == "4" && row["differs"].to_bool();
        bads |= row["field"].to_string() == "bads" && row["a"].to_int() == 2 && row["b"].to_int() == 2 && !row["differs"].to_bool();
    }
    MNE_VERIFY(conditions && bads);
    MNE_VERIFY(std::filesystem::exists(InspectLibrary::header_cache_of(folder)));
    // Nothing of the folder changed: the cache lies in the user's cache folder
    MNE_VERIFY(snapshot(folder) == before);

    // Opened again, every file comes from the cache: nothing to scan
    const CommandOutcome again = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(folder)}});
    MNE_VERIFY(again.has_value());
    MNE_COMPARE((*again)["unread"].to_int(), 0);
    MNE_VERIFY((*again)["scan"].is_null());
    MNE_COMPARE(session.library()->find("a/sample_audvis-ave.fif")->info.fact("Conditions"), std::string("4"));

    // A scan cancelled ends, and the library stays usable
    std::filesystem::remove(InspectLibrary::header_cache_of(folder));
    const CommandOutcome third = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(folder)}});
    MNE_VERIFY(third.has_value() && !(*third)["scan"].is_null());
    MNE_VERIFY(application.cancel_job((*third)["scan"].to_std_string()) || !application.job((*third)["scan"].to_std_string()).has_value() ||
               application.job((*third)["scan"].to_std_string())->state != viz::JobState::Running);
    MNE_VERIFY(settle_scan(application, session, (*third)["scan"].to_std_string()));
    const std::optional<viz::JobStatus> cancelled = application.job((*third)["scan"].to_std_string());
    MNE_VERIFY(cancelled.has_value() && (cancelled->state == viz::JobState::Cancelled || cancelled->state == viz::JobState::Done));
    MNE_VERIFY(application.run("inspect.library.list").has_value());
    MNE_VERIFY(application.run("inspect.library.close").has_value());
    session.remove_listener(listener);
}

//=============================================================================================================

void TestInspectLibrary::previewsInBackgroundAndCached()
{
    Expected<InspectLibrary> library = InspectLibrary::open(m_root);
    MNE_VERIFY(library.has_value());
    const InspectPreviewCache cache(InspectPreviewCache::folder_of(m_root));
    MNE_VERIFY(cache.folder().parent_path().parent_path().parent_path().filename() == "cache");

    // Each kind drawn with real content: raw traces, the evoked butterfly, the MRI slices, the estimate on the cortex
    const InspectLibraryItem& raw = *library->find("sub-01/ses-01/meg/sub-01_ses-01_task-audvis_run-01_meg.fif");
    // With MNE_INSPECT_LIBRARY_DATASET the previews drawn here are kept beside the dataset, to look at
    const bool keep = m_root != m_dir.path() / "ds";
    const auto kept = [this, keep](const Expected<RasterImage>& image, const std::string& name) {
        if (keep && image) {
            std::filesystem::create_directories(m_root.parent_path() / "library_previews");
            static_cast<void>(image->save_png(m_root.parent_path() / "library_previews" / name));
        }
    };
    const Expected<RasterImage> rawImage = inspect_render_preview(raw);
    kept(rawImage, "raw.png");
    MNE_VERIFY(rawImage.has_value());
    MNE_COMPARE(rawImage->width(), 640);
    MNE_VERIFY(drawn_fraction(*rawImage) > 0.05);
    InspectLibraryItem evoked;
    evoked.id = "sample_audvis-ave.fif";
    evoked.path = test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif");
    evoked.kind = AnalyzeFileKind::Evoked;
    const Expected<RasterImage> evokedImage = inspect_render_preview(evoked);
    kept(evokedImage, "evoked.png");
    MNE_VERIFY(evokedImage.has_value());
    MNE_VERIFY(drawn_fraction(*evokedImage) > 0.05);
    InspectLibraryItem other = evoked;
    other.kind = AnalyzeFileKind::Covariance;
    MNE_VERIFY(!inspect_has_preview(other.kind));
    MNE_COMPARE(inspect_render_preview(other).error().code, ErrorCode::Unsupported);
    // MNE-Python's spectra and time-frequency power (-spectrum.h5, -tfr.h5): the spectra of the channels over
    // frequency, the mean power over frequency and time
    const std::filesystem::path tfrData = std::filesystem::path(DATA_DIR).parent_path().parent_path() / "test_dsp_tfr_io_python" / "data";
    for (const auto& [name, kind] : std::vector<std::pair<std::string, AnalyzeFileKind>>{{"raw-spectrum.h5", AnalyzeFileKind::Spectrum},
                                                                                         {"epochs-spectrum.h5", AnalyzeFileKind::Spectrum},
                                                                                         {"average-tfr.h5", AnalyzeFileKind::TimeFrequency},
                                                                                         {"epochs-tfr.h5", AnalyzeFileKind::TimeFrequency}}) {
        InspectLibraryItem item;
        item.id = name;
        item.path = tfrData / name;
        item.kind = kind;
        MNE_VERIFY(inspect_has_preview(kind));
        const Expected<RasterImage> image = inspect_render_preview(item);
        kept(image, name + ".png");
        MNE_VERIFY2(image.has_value(), name.c_str());
        MNE_VERIFY2(drawn_fraction(*image) > (kind == AnalyzeFileKind::Spectrum ? 0.01 : 0.2), name.c_str());
    }
    const std::filesystem::path t1 = test_data("MNE-sample-data/subjects/sample/mri/T1.mgz");
    if (std::filesystem::exists(t1)) {
        InspectLibraryItem mri;
        mri.id = "T1.mgz";
        mri.path = t1;
        mri.kind = AnalyzeFileKind::MriVolume;
        const Expected<RasterImage> mriImage = inspect_render_preview(mri);
        kept(mriImage, "mri.png");
        MNE_VERIFY(mriImage.has_value());
        MNE_VERIFY(drawn_fraction(*mriImage) > 0.3);
    }
    // The dSPM of the left auditory response on the inflated left hemisphere of 'sample', hot where it is active
    const std::filesystem::path dspm = test_data("MNE-sample-data/MEG/sample/sample_audvis-meg-lh.stc");
    if (std::filesystem::exists(dspm)) {
        InspectLibraryItem estimate;
        estimate.id = "sample_audvis-meg-lh.stc";
        estimate.path = dspm;
        estimate.kind = AnalyzeFileKind::SourceEstimate;
        const Expected<RasterImage> brain = inspect_render_preview(estimate);
        kept(brain, "dspm.png");
        MNE_VERIFY(brain.has_value());
        const double hot = hot_fraction(*brain);
        std::printf("  the dSPM preview colours %.1f %% of its pixels hot\n", hot * 100.0);
        MNE_VERIFY(hot > 0.002 && hot < 0.3);
        // The right hemisphere's file on the right hemisphere, coloured with the limits of both
        estimate.path = test_data("MNE-sample-data/MEG/sample/sample_audvis-meg-rh.stc");
        const Expected<RasterImage> right = inspect_render_preview(estimate);
        MNE_VERIFY(right.has_value());
        kept(right, "dspm_rh.png");
        MNE_VERIFY(hot_fraction(*right) > 0.002);
        // Morphed to fsaverage, it is drawn on fsaverage's cortex, not on the subject of the folder it lies in
        const std::filesystem::path morphed = test_data("MNE-sample-data/MEG/sample/fsaverage_audvis-meg-lh.stc");
        if (std::filesystem::exists(morphed) && std::filesystem::exists(test_data("MNE-sample-data/subjects/fsaverage/surf/lh.inflated"))) {
            estimate.path = morphed;
            const Expected<RasterImage> fsaverage = inspect_render_preview(estimate);
            MNE_VERIFY(fsaverage.has_value());
            kept(fsaverage, "dspm_fsaverage.png");
            MNE_VERIFY(hot_fraction(*fsaverage) > 0.002);
        }
        // MNE-Python's auditory dSPM saved as HDF5 (-stc.h5, both hemispheres in one file) on the hemisphere of its
        // peak, the left one, hot on the superior temporal gyrus as the -lh.stc above
        const std::filesystem::path h5 = m_dir.path() / "h5" / "MEG" / "sample" / "sample_audvis-meg-stc.h5";
        std::filesystem::create_directories(h5.parent_path());
        std::filesystem::create_directories(m_dir.path() / "h5" / "subjects" / "sample" / "surf");
        std::filesystem::copy_file(std::filesystem::path(DATA_DIR).parent_path().parent_path() / "test_inv_source_estimate_h5_python" / "data" / "surface-stc.h5", h5);
        std::filesystem::copy_file(test_data("MNE-sample-data/subjects/sample/surf/lh.inflated"), m_dir.path() / "h5" / "subjects" / "sample" / "surf" / "lh.inflated");
        estimate.path = h5;
        const Expected<RasterImage> fromH5 = inspect_render_preview(estimate);
        MNE_VERIFY(fromH5.has_value());
        kept(fromH5, "dspm_h5.png");
        std::printf("  the -stc.h5 preview colours %.1f %% of its pixels hot\n", hot_fraction(*fromH5) * 100.0);
        MNE_VERIFY(hot_fraction(*fromH5) > 0.002);
        // A volume estimate in HDF5 is drawn as its course, not on the cortex
        estimate.path = std::filesystem::path(DATA_DIR).parent_path().parent_path() / "test_inv_source_estimate_h5_python" / "data" / "volume-stc.h5";
        const Expected<RasterImage> volume = inspect_render_preview(estimate);
        MNE_VERIFY(volume.has_value());
        kept(volume, "volume_h5.png");
        MNE_COMPARE(hot_fraction(*volume), 0.0);
        // Use the same local cortex as the HDF5 preview, independent of SUBJECTS_DIR. One source
        // beyond that cortex must force the course view even when all other vertices fit.
        const std::filesystem::path foreign = h5.parent_path() / "sample-foreign-lh.stc";
        Expected<SourceEstimate> outside = SourceEstimate::read(dspm);
        MNE_VERIFY(outside && !outside->vertices.empty());
        outside->vertices.back() = VertexIndex(1'000'000);
        MNE_VERIFY(outside->write(foreign).has_value());
        estimate.path = foreign;
        const Expected<RasterImage> course = inspect_render_preview(estimate);
        MNE_VERIFY(course.has_value());
        MNE_COMPARE(hot_fraction(*course), 0.0);
    }

    // Background: drawn on the workers, never the asking thread, each file once; a second time from the cache
    InspectPreviews previews(2);
    std::vector<std::thread::id> drawnOn;
    std::mutex drawnMutex;
    previews.set_listener([&drawnOn, &drawnMutex](const std::string&, const InspectPreviewOutcome&) {
        const std::scoped_lock lock(drawnMutex);
        drawnOn.push_back(std::this_thread::get_id());
    });
    for (const InspectLibraryItem& item : library->items()) {
        previews.request(item, cache);
        previews.request(item, cache);
    }
    // A file asked for and not started can be taken back, e.g. to draw it at once; an unknown one cannot
    MNE_VERIFY(previews.take_back({"not-asked-for.fif"}) == 0);
    const std::size_t taken = previews.take_back({library->items().back().id});
    MNE_VERIFY(taken <= 1);
    if (taken == 1) {
        previews.request(library->items().back(), cache);
    }
    MNE_VERIFY(previews.wait_idle(std::chrono::seconds(240)));
    MNE_COMPARE(drawnOn.size(), library->items().size());
    const std::vector<std::thread::id> workers = previews.worker_ids();
    for (const std::thread::id& id : drawnOn) {
        MNE_VERIFY(id != std::this_thread::get_id());
        MNE_VERIFY(std::ranges::find(workers, id) != workers.end());
    }
    const auto started = std::chrono::steady_clock::now();
    int cached = 0;
    for (const InspectLibraryItem& item : library->items()) {
        const InspectPreviewOutcome again = InspectPreviews::make(item, cache);
        MNE_VERIFY2(again.ok(), again.error.c_str());
        cached += again.cached ? 1 : 0;
    }
    std::printf("  %d of %zu previews came from the cache in %.3f s\n", cached, library->items().size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    MNE_COMPARE(static_cast<std::size_t>(cached), library->items().size());

    // A changed file gets a new preview; the old one goes with prune()
    InspectLibraryItem changed = raw;
    const std::filesystem::path old = cache.file_of(raw);
    changed.modified += 1;
    MNE_VERIFY(cache.file_of(changed) != old);
    const InspectPreviewOutcome redrawn = InspectPreviews::make(changed, cache);
    MNE_VERIFY(redrawn.ok() && !redrawn.cached && redrawn.seconds > 0.0);
    std::vector<InspectLibraryItem> now = library->items();
    std::ranges::replace_if(now, [&raw](const InspectLibraryItem& item) { return item.id == raw.id; }, changed);
    // The first run's preview, and those of earlier runs where a kept cache has them
    MNE_VERIFY(cache.prune(now) >= std::size_t{1});
    MNE_VERIFY(!std::filesystem::exists(old) && std::filesystem::exists(cache.file_of(changed)));
    // A file that cannot be drawn says why
    InspectLibraryItem broken = raw;
    broken.path = m_dir.path() / "missing_raw.fif";
    broken.modified = 1;
    const InspectPreviewOutcome failed = InspectPreviews::make(broken, cache);
    MNE_VERIFY(!failed.ok() && failed.file.empty() && !failed.error.empty());

    // The session takes the previews on the application's thread when it pumps
    TaskQueue queue;
    InspectLibrarySession session(queue.dispatcher(), 2);
    session.show(std::move(*library));
    MNE_VERIFY(session.previews().wait_idle(std::chrono::seconds(240)));
    MNE_COMPARE(session.preview_counts()["ready"].to_int(), 0);
    MNE_COMPARE(queue.pump(), 7);
    MNE_COMPARE(session.preview_counts()["ready"].to_int(), 7);
    // The first run's preview went with prune() above: drawn again
    MNE_COMPARE(session.preview_counts()["cached"].to_int(), 6);
    MNE_VERIFY(session.preview("sub-03/eeg/sub-03_task-rest_run-01_eeg.edf").has_value());
    MNE_VERIFY(!session.preview("nothing").has_value());
    session.take_preview("nothing", failed);
    MNE_VERIFY(!session.preview("nothing").has_value());
    // A late completion from another folder can have exactly the same BIDS id.
    session.take_preview(broken.id, failed);
    MNE_COMPARE(session.preview_counts()["ready"].to_int(), 7);
}

//=============================================================================================================

void TestInspectLibrary::commands()
{
    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "commands");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession analyze;
    const AnalyzeCommands analyzeCommands(application, analyze);
    InspectLibrarySession session([&application](std::function<void()> task) { application.post(std::move(task)); });
    const InspectLibraryCommands commands(application, session);
    MNE_VERIFY(commands.errors().empty());
    std::vector<InspectLibrarySession::Change> changes;
    const int listener = session.add_listener([&changes](InspectLibrarySession::Change change) { changes.push_back(change); });

    // Read-only, with one explicit permission: flag, rate and note write the library's annotations, nothing else writes
    for (const std::string_view id : InspectLibraryCommands::kAnnotationWriters) {
        const std::optional<CommandEntry> entry = application.registry().find(id);
        MNE_VERIFY2(entry.has_value(), std::string(id).c_str());
        MNE_VERIFY((entry->effects & EffectWriteFile) != 0U);
    }
    for (const CommandEntry& entry : application.registry().list()) {
        const bool sidecar = std::ranges::find(InspectLibraryCommands::kAnnotationWriters, entry.id) != InspectLibraryCommands::kAnnotationWriters.end();
        MNE_VERIFY2(sidecar || (entry.effects & EffectWriteFile) == 0U, entry.id.c_str());
    }
    CommandEntry exporting;
    exporting.id = "inspect.library.export";
    exporting.effects = EffectWriteFile;
    MNE_COMPARE(inspect_admission(exporting)->code, std::string("read_only"));
    CommandEntry flagging;
    flagging.id = "inspect.library.flag";
    flagging.effects = EffectWriteFile | EffectNetwork;
    MNE_COMPARE(inspect_admission(flagging)->code, std::string("read_only"));

    // Without a library only opening one applies
    MNE_COMPARE(application.run("inspect.library.list").error().code, std::string("disabled"));
    const CommandOutcome missing = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(m_dir.path() / "no-such-folder")}});
    MNE_VERIFY(!missing);
    MNE_COMPARE(missing.error().code, std::string("not_found"));
    MNE_VERIFY(missing.error().hint.contains("BIDS dataset"));

    const CommandOutcome opened = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(m_root)}});
    MNE_VERIFY2(opened.has_value(), opened ? "" : opened.error().message.c_str());
    MNE_COMPARE((*opened)["items"].to_int(), 7);
    MNE_VERIFY(settle_scan(application, session));
    MNE_VERIFY((*opened)["bids"].to_bool());
    MNE_VERIFY(std::ranges::find(changes, InspectLibrarySession::Change::Opened) != changes.end());

    const CommandOutcome listed = application.run("inspect.library.list", JSONObject{{"subject", "sub-01"}, {"datatype", "meg"}});
    MNE_VERIFY(listed.has_value());
    MNE_COMPARE((*listed)["listed"].to_int(), 3);
    MNE_COMPARE((*listed)["total"].to_int(), 7);
    MNE_COMPARE((*listed)["items"][0]["title"].to_std_string(), std::string("sub-01 \xC2\xB7 ses-01 \xC2\xB7 audvis \xC2\xB7 run 01"));
    MNE_COMPARE(session.listed().size(), std::size_t{3});
    MNE_COMPARE(application.run("inspect.library.list", JSONObject{{"flag", "maybe"}}).error().code, std::string("invalid_params"));

    const std::string a = "sub-01/ses-01/meg/sub-01_ses-01_task-audvis_run-01_meg.fif";
    const std::string b = "sub-02/ses-01/meg/sub-02_ses-01_task-audvis_run-02_meg.fif";
    const CommandOutcome selected = application.run("inspect.library.select", JSONObject{{"item", a}});
    MNE_VERIFY(selected.has_value());
    MNE_COMPARE(session.selected(), a);
    MNE_COMPARE((*selected)["info"]["channels"].to_int(), 376);
    const CommandOutcome unknown = application.run("inspect.library.select", JSONObject{{"item", "sub-07/x.fif"}});
    MNE_COMPARE(unknown.error().code, std::string("unknown_item"));
    MNE_VERIFY(unknown.error().hint.contains("inspect.library.list"));

    const auto before = snapshot(m_root);
    MNE_VERIFY(application.run("inspect.library.flag", JSONObject{{"item", a}, {"flag", "pick"}}).has_value());
    MNE_VERIFY(application.run("inspect.library.rate", JSONObject{{"item", a}, {"stars", 4}}).has_value());
    const CommandOutcome noted = application.run("inspect.library.note", JSONObject{{"item", a}, {"note", "clean"}});
    MNE_VERIFY(noted.has_value());
    MNE_COMPARE((*noted)["flag"].to_std_string(), std::string("pick"));
    MNE_COMPARE((*noted)["rating"].to_int(), 4);
    MNE_VERIFY(path_from_utf8((*noted)["file"].to_std_string()) == InspectAnnotations::file_of(m_root));
    MNE_COMPARE(application.run("inspect.library.rate", JSONObject{{"item", a}, {"stars", 6}}).error().code, std::string("invalid_params"));
    MNE_VERIFY(snapshot(m_root) == before);
    MNE_COMPARE((*application.run("inspect.library.list", JSONObject{{"flag", "pick"}, {"min_rating", 4}}))["listed"].to_int(), 1);

    const CommandOutcome compared = application.run("inspect.library.compare", JSONObject{{"a", a}, {"b", b}});
    MNE_VERIFY(compared.has_value());
    MNE_VERIFY(session.compared().has_value());
    MNE_VERIFY((*compared)["differences"].to_int() >= 5);
    MNE_COMPARE((*compared)["bads_only_a"].to_array().size(), std::size_t{2});
    MNE_COMPARE((*compared)["bads_only_b"][0].to_std_string(), std::string("MEG0113"));
    bool rateDiffers = false;
    for (const JSONValue& row : (*compared)["rows"].to_array()) {
        rateDiffers |= row["field"].to_string() == "sfreq" && row["differs"].to_bool();
    }
    MNE_VERIFY(rateDiffers);
    MNE_COMPARE(application.run("inspect.library.compare", JSONObject{{"a", a}, {"b", a}}).error().code, std::string("invalid_params"));

    MNE_COMPARE((*application.run("inspect.library.layout", JSONObject{{"mode", "list"}}))["mode"].to_std_string(), std::string("list"));
    MNE_VERIFY(session.list_mode());

    // The previews of the files listed, from the cache of the previous test or drawn now
    MNE_VERIFY(application.run("inspect.library.list").has_value());
    const CommandOutcome previewed = application.run("inspect.library.preview");
    MNE_VERIFY(previewed.has_value());
    MNE_COMPARE((*previewed)["previews"].to_array().size(), std::size_t{7});
    MNE_COMPARE((*previewed)["failed"].to_int(), 0);
    MNE_COMPARE((*previewed)["drawn"].to_int() + (*previewed)["cached"].to_int(), 7);
    MNE_COMPARE(application.run("inspect.library.preview", JSONObject{{"items", JSONArray{"nothing"}}}).error().code, std::string("unknown_item"));
    MNE_COMPARE(session.preview_counts()["ready"].to_int(), 7);

    // A double click opens the file in the quick viewer
    const CommandOutcome viewed = application.run("inspect.library.view", JSONObject{{"item", b}});
    MNE_VERIFY2(viewed.has_value(), viewed ? "" : viewed.error().message.c_str());
    MNE_COMPARE((*viewed)["kind"].to_std_string(), std::string("raw"));
    MNE_COMPARE(analyze.files().size(), std::size_t{1});
    MNE_COMPARE(session.selected(), b);

    const JSONObject state = session.to_json();
    MNE_VERIFY(state["open"].to_bool());
    MNE_COMPARE(state["layout"].to_std_string(), std::string("list"));
    MNE_COMPARE(state["annotated"].to_int(), 1);
    MNE_VERIFY(application.run("inspect.library.close").has_value());
    MNE_VERIFY(session.library() == nullptr);
    MNE_VERIFY(!session.to_json()["open"].to_bool());
    session.remove_listener(listener);
    std::filesystem::remove(InspectAnnotations::file_of(m_root));
}

//=============================================================================================================

void TestInspectLibrary::libraryWindow()
{
    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "window");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession analyze;
    const AnalyzeCommands analyzeCommands(application, analyze);
    InspectLibrarySession session([&application](std::function<void()> task) { application.post(std::move(task)); });
    const InspectLibraryCommands commands(application, session);
    // As in mne_inspect: the window and the library's view outlive the frame, the view the window
    std::unique_ptr<InspectLibraryView> view;
    std::unique_ptr<AnalyzeWindow> window;
    viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
    view = std::make_unique<InspectLibraryView>(frame, application, session);
    AnalyzeWindowProfile profile = inspect_window_profile();
    profile.extension = view.get();
    window = std::make_unique<AnalyzeWindow>(frame, application, analyze, profile);
    const bool keep = m_root != m_dir.path() / "ds";
    const auto shot = [&frame, keep, this](const std::string& tile, const std::string& name) {
        const std::optional<viz::Image> image = frame.screenshot(tile, 1200, 760);
        MNE_VERIFY(image.has_value() && image->width > 0);
        if (keep) {
            RasterImage raster(image->width, image->height);
            for (int y = 0; y < image->height; ++y) {
                for (int x = 0; x < image->width; ++x) {
                    const viz::Color c = image->pixel(x, y);
                    raster.set_pixel(x, y, RGB{c.r, c.g, c.b});
                }
            }
            std::filesystem::create_directories(m_root.parent_path() / "library_previews");
            static_cast<void>(raster.save_png(m_root.parent_path() / "library_previews" / (name + ".png")));
        }
    };
    const auto pump = [&application]() {
        for (int i = 0; i < 5; ++i) {
            application.process_posted();
        }
    };

    // Before a library opens: the welcome screen offers one, the rail has its entry, the library's tiles are not shown
    MNE_VERIFY(!frame.inspect()["state"]["tiles_shown"].to_bool());
    MNE_VERIFY(!view->has_content());
    MNE_COMPARE(view->welcome_cards().front().id, std::string("library"));
    MNE_COMPARE(view->rail_entries().front().id, std::string("library"));
    MNE_VERIFY(window->chrome_command("welcome.preset.library"));
    MNE_COMPARE(frame.form_command(), std::string("inspect.library.open"));

    const CommandOutcome opened = application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(m_root)}});
    MNE_VERIFY(opened.has_value());
    MNE_VERIFY(settle_scan(application, session));
    MNE_VERIFY(frame.inspect()["state"]["tiles_shown"].to_bool());
    MNE_VERIFY(frame.workspace().tile("library") != nullptr && frame.workspace().tile("compare") != nullptr);
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("library"));
    MNE_COMPARE(frame.workspace().tile("library")->badge, std::string("7 / 7"));
    // The previews come from their threads to the application's, and the grid draws them
    MNE_VERIFY(session.previews().wait_idle(std::chrono::seconds(240)));
    pump();
    MNE_COMPARE(view->figure().thumbnails(), 7);
    shot("library", "library_grid");
    MNE_COMPARE(view->figure().drawn().size(), std::size_t{7});
    const JSONObject inspected = frame.inspect()["state"]["extension"].to_object();
    MNE_VERIFY(inspected["open"].to_bool());
    MNE_COMPARE(inspected["thumbnails"].to_int(), 7);

    // The filter bar, a panel of the dock, lists through inspect.library.list, and shows a filter set elsewhere
    MNE_VERIFY(window->chrome_command("rail.library"));
    MNE_VERIFY(frame.shell().panel_shown("library") && frame.shell().panel_client("library") != nullptr);
    MNE_COMPARE(frame.shell().panel_title("library"), std::string("Filters"));
    MNE_VERIFY(view->filters().set_value("subject", std::string("01")));
    pump();
    MNE_COMPARE(session.listed().size(), std::size_t{3});
    MNE_VERIFY(application.run("inspect.library.list", JSONObject{{"datatype", "meg"}, {"has_bads", true}}).has_value());
    MNE_COMPARE(view->filters().get<std::string>("subject"), std::string());
    MNE_COMPARE(view->filters().get<std::string>("has_bads"), std::string("yes"));
    MNE_COMPARE(session.listed().size(), std::size_t{4});
    view->filters().trigger("clear");
    pump();
    MNE_COMPARE(session.listed().size(), std::size_t{7});

    // A click selects, the inspector shows all metadata with the flag, stars and note to set
    shot("library", "library_grid");
    const auto centre = [](const viz::Rect& rect) {
        return viz::Point{rect.x + rect.width / 2.0, rect.y + rect.height / 3.0};
    };
    const auto [firstId, firstRect] = view->figure().drawn().front();
    const auto [lastId, lastRect] = view->figure().drawn().back();
    MNE_VERIFY(view->figure().press(centre(firstRect), viz::Modifier::None));
    pump();
    MNE_COMPARE(session.selected(), firstId);
    std::vector<std::string> sections;
    for (const viz::InspectorSection& section : frame.shell().inspector_sections()) {
        sections.push_back(section.id);
    }
    MNE_VERIFY(std::ranges::find(sections, "library_item") != sections.end());
    MNE_VERIFY(std::ranges::find(sections, "library_annotation") != sections.end());
    // With the library in front the inspector holds the file of the library alone, not the view settings, frames
    // and files of the views behind it (IN-008)
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("library"));
    MNE_COMPARE(sections.size(), std::size_t{2});
    MNE_COMPARE(frame.shell().inspector_title(), session.library()->find(firstId)->title());
    MNE_VERIFY(view->annotation_form() != nullptr);
    MNE_VERIFY(view->annotation_form()->set_value("flag", std::string("pick")));
    pump();
    MNE_VERIFY(view->annotation_form()->set_value("stars", 3));
    pump();
    MNE_VERIFY(view->annotation_form()->set_value("note", std::string("clean run")));
    pump();
    const InspectAnnotation noted = session.library()->annotations().of(firstId);
    MNE_VERIFY(noted.flag == InspectFlag::Pick);
    MNE_COMPARE(noted.rating, 3);
    MNE_COMPARE(noted.note, std::string("clean run"));
    shot("", "library_window");
    // The flag and the stars of a card: a click on the flag rejects the picked file, one on the fifth star rates it 5
    shot("library", "library_grid");
    const auto click = [&view](std::string_view action, std::string_view id, int value = 0, viz::Modifier modifiers = viz::Modifier::None) {
        const std::optional<viz::Rect> rect = view->figure().target(action, id, value);
        return rect && view->figure().press(viz::Point{rect->x + rect->width / 2.0, rect->y + rect->height / 2.0}, modifiers);
    };
    MNE_VERIFY(click("flag", firstId));
    MNE_VERIFY(click("rate", firstId, 5));
    MNE_VERIFY(!view->figure().target("rate", firstId, 6).has_value());
    pump();
    MNE_VERIFY(session.library()->annotations().of(firstId).flag == InspectFlag::Reject);
    MNE_COMPARE(session.library()->annotations().of(firstId).rating, 5);

    // A shift click compares with the selected file
    shot("library", "library_grid");
    MNE_VERIFY(view->figure().press(centre(view->figure().drawn().back().second), viz::Modifier::Shift));
    pump();
    MNE_VERIFY(session.compared().has_value());
    MNE_COMPARE(session.compared()->second, lastId);
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("compare"));
    MNE_VERIFY(view->comparison().comparison()["differences"].to_int() > 0);
    shot("compare", "library_compare");

    // The list, by the switch of the bar
    frame.workspace().focus_tile("library");
    shot("library", "library_grid");
    MNE_VERIFY(click("layout", "list"));
    pump();
    MNE_VERIFY(session.list_mode());
    shot("library", "library_list");
    MNE_COMPARE(view->figure().drawn().size(), std::size_t{7});
    // A double click views the file in the quick viewer
    MNE_VERIFY(view->figure().double_click(centre(view->figure().drawn()[3].second)));
    pump();
    MNE_COMPARE(analyze.files().size(), std::size_t{1});
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("raw"));
    // The first draw loads the samples; pumping posted commands alone does not draw the focused tile.
    shot("raw", "library_raw");
    // The viewer shows each channel without its offset, as raw.plot(remove_dc=True): MEG0113 of the HPI run has a mean of
    // 5 % of its range in the file
    const auto* browser = dynamic_cast<const viz::TraceBrowserClient*>(frame.workspace().tile("raw")->client);
    MNE_VERIFY(browser != nullptr && browser->source() != nullptr);
    const viz::TraceSource& traces = *browser->source();
    MNE_COMPARE(traces.channel(0)->name, std::string("MEG0113"));
    double sum = 0.0;
    float lowest = traces.value_at(0, traces.first_sample());
    float highest = lowest;
    for (int sample = traces.first_sample(); sample < traces.first_sample() + traces.sample_count(); ++sample) {
        sum += traces.value_at(0, sample);
        lowest = std::min(lowest, traces.value_at(0, sample));
        highest = std::max(highest, traces.value_at(0, sample));
    }
    MNE_VERIFY(highest > lowest);
    MNE_VERIFY(std::abs(sum / traces.sample_count()) < 1e-4 * (highest - lowest));
    MNE_VERIFY(!view->figure().double_click(viz::Point{-10.0, -10.0}));

    // Dark, then the library closed: the file opened from it stays
    frame.set_dark(true);
    shot("library", "library_dark");
    MNE_VERIFY(application.run("inspect.library.close").has_value());
    MNE_VERIFY(!view->has_content());
    MNE_VERIFY(frame.inspect()["state"]["tiles_shown"].to_bool());
    shot("library", "library_closed");
    std::filesystem::remove(InspectAnnotations::file_of(m_root));
}

//=============================================================================================================

//=============================================================================================================

void TestInspectLibrary::libraryWindowOfAFolder()
{
    // A folder that is no dataset with a raw recording named by BIDS, a noise covariance (a kind without preview) and
    // an EDF file that cannot be read
    const std::filesystem::path folder = m_dir.path() / "window_folder";
    const std::string raw = "sub-05_ses-02_task-rest_run-01_meg.fif";
    const std::string covariance = "sample_audvis-cov.fif";
    const std::string broken = "broken.edf";
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"), folder / path_from_utf8(raw));
    std::filesystem::copy_file(test_data("mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif"), folder / covariance);
    MNE_VERIFY(write_text_file(folder / broken, "no EDF file").has_value());

    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "folder_window");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession analyze;
    const AnalyzeCommands analyzeCommands(application, analyze);
    InspectLibrarySession session([&application](std::function<void()> task) { application.post(std::move(task)); });
    const InspectLibraryCommands commands(application, session);
    std::unique_ptr<InspectLibraryView> view;
    std::unique_ptr<AnalyzeWindow> window;
    viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
    view = std::make_unique<InspectLibraryView>(frame, application, session);
    AnalyzeWindowProfile profile = inspect_window_profile();
    profile.layout.clear(); // Use the browser's viewer default instead of the explicit desktop arrangement.
    profile.find_subject = false;
    profile.extension = view.get();
    window = std::make_unique<AnalyzeWindow>(frame, application, analyze, profile);
    const auto pump = [&application]() {
        for (int i = 0; i < 5; ++i) {
            application.process_posted();
        }
    };
    const auto drawn = [&frame](const std::string& tile) {
        const std::optional<viz::Image> image = frame.screenshot(tile, 1200, 760);
        return image.has_value() && image->width == 1200;
    };

    MNE_VERIFY(application.run("inspect.library.open", JSONObject{{"folder", utf8_from_path(folder)}}).has_value());
    MNE_VERIFY(settle_scan(application, session));
    std::string ids;
    for (const InspectLibraryItem& item : session.library()->items()) {
        ids += item.id + " ";
    }
    MNE_VERIFY2(session.library()->items().size() == 3, ids.c_str());
    MNE_VERIFY(!session.library()->bids());
    // The entities of a file named by BIDS, also in a folder that is no dataset
    const InspectLibraryItem* named = session.library()->find(raw);
    MNE_VERIFY(named != nullptr);
    MNE_COMPARE(named->subject, std::string("05"));
    MNE_COMPARE(named->session, std::string("02"));
    MNE_COMPARE(named->task, std::string("rest"));
    MNE_COMPARE(named->run, std::string("01"));
    const viz::TileLayout& layout = frame.workspace().layout();
    MNE_COMPARE(layout.focused_tile(), std::string("library"));
    MNE_VERIFY(layout.stack_of("library") == layout.tiles());
    MNE_VERIFY(layout.contains("compare") && layout.contains("files"));
    // The grid while the previews are computed, and the comparison tile before anything is compared
    MNE_VERIFY(drawn("library"));
    MNE_VERIFY(drawn("compare"));

    // The previews of the kinds that have one: the raw file's is drawn, the broken file's fails with its reason
    const CommandOutcome previewed = application.run("inspect.library.preview");
    MNE_VERIFY2(previewed.has_value(), previewed ? "" : previewed.error().message.c_str());
    MNE_COMPARE((*previewed)["previews"].to_array().size(), std::size_t{2});
    MNE_COMPARE((*previewed)["failed"].to_int(), 1);
    for (const JSONValue& outcome : (*previewed)["previews"].to_array()) {
        MNE_COMPARE(outcome.to_object().contains("error"), outcome["item"].to_string() == broken);
    }
    MNE_VERIFY(session.previews().wait_idle(std::chrono::seconds(120)));
    pump();
    // The covariance shows its kind, the broken file "No preview"
    MNE_VERIFY(drawn("library"));
    MNE_COMPARE(view->figure().drawn().size(), std::size_t{3});

    // The inspector of the broken file says why its header was not read
    MNE_VERIFY(application.run("inspect.library.select", JSONObject{{"item", broken}}).has_value());
    pump();
    bool header = false;
    for (const viz::InspectorSection& section : frame.shell().inspector_sections()) {
        for (const viz::InspectorRow& row : section.rows) {
            header |= row.label == "Header" && !row.value.empty();
        }
    }
    MNE_VERIFY(header);
    // Two files without previews compared side by side
    MNE_VERIFY(application.run("inspect.library.compare", JSONObject{{"a", broken}, {"b", covariance}}).has_value());
    pump();
    MNE_COMPARE(layout.focused_tile(), std::string("compare"));
    MNE_VERIFY(drawn("compare"));

    // The filters of the rail's panel: a sampling rate, bad channels and stars become one inspect.library.list, and
    // the bar shows them as chips (a number, yes or no, text)
    MNE_VERIFY(window->chrome_command("rail.library"));
    MNE_VERIFY(view->filters().set_value("sfreq", std::string("300.31")));
    pump();
    MNE_COMPARE(session.listed().size(), std::size_t{1});
    MNE_COMPARE(session.listed().front()->id, raw);
    MNE_VERIFY(view->filters().set_value("has_bads", std::string("yes")));
    pump();
    MNE_COMPARE(session.listed().size(), std::size_t{1});
    MNE_VERIFY(drawn("library"));
    MNE_VERIFY(session.filter().has_bads.value_or(false));
    MNE_VERIFY(std::abs(session.filter().sfreq.value_or(0.0) - 300.31) < 1e-9);
    // No file has a star: nothing matches, and the grid says so
    MNE_VERIFY(view->filters().set_value("min_rating", 2));
    pump();
    MNE_COMPARE(session.filter().min_rating, 2);
    MNE_VERIFY(session.listed().empty());
    MNE_VERIFY(drawn("library"));
    view->filters().trigger("clear");
    pump();
    MNE_COMPARE(session.listed().size(), std::size_t{3});
    // The list by the layout field of the panel
    MNE_VERIFY(view->filters().set_value("layout", std::string("list")));
    pump();
    MNE_VERIFY(session.list_mode());
    MNE_VERIFY(drawn("library"));

    // inspect.library.list takes BIDS entities with or without their prefix, and a sampling rate
    MNE_COMPARE((*application.run("inspect.library.list", JSONObject{{"session", "ses-02"}}))["listed"].to_int(), 1);
    MNE_COMPARE(session.filter().session, std::string("02"));
    MNE_COMPARE((*application.run("inspect.library.list", JSONObject{{"sfreq", 300.307}}))["listed"].to_int(), 1);

    MNE_VERIFY(frame.drop_files({folder / path_from_utf8(raw)}));
    MNE_COMPARE(layout.focused_tile(), std::string("raw"));
    MNE_VERIFY(layout.stack_of("raw") == layout.tiles());
    MNE_VERIFY(layout.contains("files") && layout.contains("mri") && layout.contains("evoked"));
    MNE_VERIFY(frame.drop_files({test_data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")}));
    MNE_COMPARE(layout.focused_tile(), std::string("evoked"));
    MNE_VERIFY(layout.stack_of("evoked") != layout.stack_of("raw"));
    MNE_VERIFY(layout.stack_of("mri") == layout.stack_of("raw"));
    MNE_VERIFY(application.run("analyze.file.close", JSONObject{{"id", analyze.selected_file()}}).has_value());
    MNE_VERIFY(layout.stack_of("raw") == layout.tiles());

    // A manual split survives a change of content. Reset uses the new default, not the old recording.
    MNE_VERIFY(frame.workspace().focus_tile("files"));
    MNE_VERIFY(frame.workspace().move_tile("files", "raw", viz::DockSide::Left));
    MNE_VERIFY(application.run("analyze.file.close", JSONObject{{"id", analyze.selected_file()}}).has_value());
    MNE_VERIFY(layout.stack_of("files") != layout.stack_of("library"));
    frame.reset_layout();
    MNE_COMPARE(layout.focused_tile(), std::string("library"));
    MNE_VERIFY(layout.stack_of("library") == layout.tiles());
    MNE_VERIFY(application.run("inspect.library.close").has_value());
}

MNE_TEST_MAIN(TestInspectLibrary,
              MNE_TEST(rawToBidsTool),
              MNE_TEST(listsDatasetFromSidecars),
              MNE_TEST(equalsMneBids),
              MNE_TEST(readsHeadersOfAFolder),
              MNE_TEST(filters),
              MNE_TEST(annotationsInSettingsOnly),
              MNE_TEST(scansMetadataAsAJob),
              MNE_TEST(previewsInBackgroundAndCached),
              MNE_TEST(commands),
              MNE_TEST(libraryWindow),
              MNE_TEST(libraryWindowOfAFolder))
