//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_recording_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests for RecordingSession: synthetic EEG at 1 kHz and fNIRS at 10 Hz recorded as one BIDS session.
 *
 * synthetic:// plays EEG and fNIRS on one PhaseLocked clock domain (2000 ticks per second; 2 ticks per EEG sample,
 * 200 per fNIRS sample, both from tick 0), so an EEG event at sample s lies at fNIRS sample ceil(s / 100) in closed
 * form, and synthetic:// puts every trial event on the fNIRS stream at exactly that sample as well. The session
 * records the EEG to FIFF (D69's default) or BrainVision and the fNIRS to SNIRF, maps the EEG's events onto the
 * fNIRS samples, and writes the BIDS sidecars; the files must hold the streams' samples (FIFF and SNIRF exactly,
 * BrainVision within float32), the events must land on the closed-form samples of both modalities, and
 * check_session.py checks with mne-bids and the BIDS validator that MNE-Python reads the session the same way.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/acq/acquisition_device.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/fiff/recording_session.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/raw.h>
#include <mne/io/bids/bids_event.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/bids/bids_tsv_file.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/snirf/snirf_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

/** What a stream carried: physical values in SI units (samples x channels) and its events. */
struct Carried
{
    std::vector<double> physical;
    std::vector<StreamEvent> events;
    std::size_t channels = 0;
};

Carried drain(StreamReader& reader, const StreamInfo& info)
{
    Carried out;
    out.channels = info.channelCount();
    for (;;) {
        auto lease = reader.lease(1, 10s);
        if (!lease) {
            break;
        }
        const SampleBlock& view = **lease;
        std::vector<double> block(view.channelCount() * view.sampleCount());
        if (!decode(view, StridedMatrixRef<double>::columnMajor(block.data(), view.channelCount(), view.sampleCount())).ok()) {
            break;
        }
        for (std::size_t i = 0; i < block.size(); ++i) {
            block[i] *= std::pow(10.0, info.channels[i % out.channels].unitExponent);
        }
        out.physical.insert(out.physical.end(), block.begin(), block.end());
        for (std::size_t e = 0; e < view.events().size(); ++e) {
            out.events.push_back(view.events()[e]);
        }
    }
    return out;
}

/** The rows of a BIDS TSV file. */
std::vector<BIDSTSVRow> rows(const std::filesystem::path& path)
{
    std::vector<std::string> headers;
    return BIDSTSVFile::read_tsv(path, headers);
}

/** MNE_CPP_TEST_PYTHON (an environment with MNE-Python, mne-bids and h5py), else python3 or python. */
std::filesystem::path python()
{
    if (const char* chosen = std::getenv("MNE_CPP_TEST_PYTHON"); chosen != nullptr && *chosen != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        return std::filesystem::path(chosen);
    }
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

/** Runs check_session.py on @p spec; returns "OK", "SKIP ..." or the failure. */
std::string check_with_mne(const TemporaryDirectory& dir, const JSONObject& spec)
{
    const std::filesystem::path exe = python();
    if (exe.empty()) {
        return "SKIP no python";
    }
    const std::filesystem::path specPath = dir.file_path("spec.json");
    if (!write_text_file(specPath, JSONDocument(spec).to_json()).has_value()) {
        return "FAIL cannot write spec";
    }
    ProcessOptions options;
    options.timeout = std::chrono::milliseconds(300000);
    const ProcessResult process = run_process(exe, std::vector<std::string>{SESSION_CHECK_SCRIPT, utf8_from_path(specPath)}, options);
    if (!process.started || process.timed_out) {
        return "FAIL check_session.py did not finish";
    }
    const std::string output(trimmed(process.std_out));
    const std::string text(trimmed(output + '\n' + process.std_err));
    if (process.exit_code == 2) {
        return "SKIP " + text;
    }
    return process.exit_code == 0 && output.ends_with("OK") ? std::string("OK") : text;
}

} // namespace

//=============================================================================================================
/**
 * Tests RecordingSession.
 */
class TestRecordingSession
{
public:
    void initTestCase();
    void recordsEegAndFnirs_data();
    void recordsEegAndFnirs();
    void refusesSessions();

private:
    TemporaryDirectory m_dir{"test_acq_recording_session"};
};

//=============================================================================================================

void TestRecordingSession::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
}

//=============================================================================================================

void TestRecordingSession::recordsEegAndFnirs_data()
{
    mne::test::add_column<int>("eeg");
    mne::test::new_row("EEG to FIFF") << static_cast<int>(SessionEegFormat::FIFF);
    mne::test::new_row("EEG to BrainVision") << static_cast<int>(SessionEegFormat::BrainVision);
}

void TestRecordingSession::recordsEegAndFnirs()
{
    MNE_FETCH(int, eeg);
    const auto format = static_cast<SessionEegFormat>(eeg);
    const bool fiff = format == SessionEegFormat::FIFF;
    // 12 s of an oddball with a trial every ~1.5 s, ten times faster than real time.
    auto device = AcquisitionDevice::open("synthetic://?eeg=4&fnirs=3&realtime=1&speed=10&duration=12&seed=5&interval=1.5");
    MNE_VERIFY(device);
    MNE_COMPARE(device->streams().size(), std::size_t(2));
    const auto eegInfo = device->stream(0).info();
    const auto nirsInfo = device->stream(1).info();
    std::vector<StreamReader> references;
    for (const SampleStream& stream : device->streams()) {
        auto reader = stream.reader(StreamReader::ReadMode::Lossless);
        MNE_VERIFY(reader);
        references.push_back(std::move(*reader));
    }
    const std::filesystem::path root = m_dir.file_path(fiff ? "bids_fiff" : "bids_brainvision");
    const BIDSPath bids(root, "01", "1", "oddball");
    RecordingSessionOptions options;
    options.eeg = format;
    options.datasetName = "Recording session test";
    options.devices = {device->description(), device->description()};
    auto session = RecordingSession::start(device->streams(), bids, options);
    MNE_VERIFY2(static_cast<bool>(session), session ? std::string() : session.error().text());
    MNE_VERIFY(session->isRecording());
    Carried carried[2];
    std::thread eegThread([&] { carried[0] = drain(references[0], *eegInfo); });
    std::thread nirsThread([&] { carried[1] = drain(references[1], *nirsInfo); });
    MNE_VERIFY(device->start().ok());
    eegThread.join();
    nirsThread.join();
    MNE_VERIFY(session->stop().ok());
    MNE_VERIFY(!session->isRecording());

    const std::vector<SessionModality> modalities = session->modalities();
    MNE_COMPARE(modalities.size(), std::size_t(2));
    MNE_COMPARE(modalities[0].datatype, std::string(fiff ? "meg" : "eeg"));
    MNE_COMPARE(modalities[1].datatype, std::string("nirs"));
    MNE_COMPARE(modalities[0].stats.samples, std::uint64_t(12000));
    MNE_COMPARE(modalities[1].stats.samples, std::uint64_t(120));
    MNE_COMPARE(modalities[0].stats.lost + modalities[1].stats.lost, std::uint64_t(0));
    const std::filesystem::path session1 = root / "sub-01" / "ses-1";
    const std::filesystem::path eegFile = session1 / (fiff ? "meg/sub-01_ses-1_task-oddball_meg.fif" : "eeg/sub-01_ses-1_task-oddball_eeg.vhdr");
    const std::filesystem::path nirsFile = session1 / "nirs" / "sub-01_ses-1_task-oddball_nirs.snirf";
    MNE_COMPARE(modalities[0].file, eegFile);
    MNE_COMPARE(modalities[1].file, nirsFile);

    // The data: FIFF and SNIRF exactly, BrainVision within float32 in steps of 0.1 uV.
    const Raw eegRaw = (fiff ? read_raw_fif(eegFile) : read_raw_brainvision(eegFile)).value_or(Raw());
    const Raw nirsRaw = read_raw_snirf(nirsFile).value_or(Raw());
    Eigen::MatrixXd eegData, nirsData, times;
    MNE_VERIFY(eegRaw.read_raw_segment(eegData, times));
    MNE_VERIFY(nirsRaw.read_raw_segment(nirsData, times));
    MNE_COMPARE(eegData.cols(), Eigen::Index(12000));
    MNE_COMPARE(nirsData.cols(), Eigen::Index(120));
    for (Eigen::Index s = 0; s < eegData.cols(); ++s) {
        for (Eigen::Index c = 0; c < eegData.rows(); ++c) {
            const double want = carried[0].physical[static_cast<std::size_t>(s) * carried[0].channels + static_cast<std::size_t>(c)];
            const double tolerance = fiff ? 0.0 : std::abs(want) * 0x1p-23 + 1e-15;
            if (std::abs(eegData(c, s) - want) > tolerance) {
                MNE_FAIL(std::format("EEG sample {} channel {}: {} != {}", s, c, eegData(c, s), want));
            }
        }
    }
    for (Eigen::Index s = 0; s < nirsData.cols(); ++s) {
        for (Eigen::Index c = 0; c < nirsData.rows(); ++c) {
            MNE_COMPARE(nirsData(c, s), carried[1].physical[static_cast<std::size_t>(s) * carried[1].channels + static_cast<std::size_t>(c)]);
        }
    }

    // The events on both modalities' samples: the EEG's own, and on the fNIRS samples ceil(s / 100) in closed form,
    // which are also where synthetic:// put the trials on the fNIRS stream.
    const std::vector<StreamEvent>& eegEvents = carried[0].events;
    const std::vector<StreamEvent>& nirsEvents = carried[1].events;
    MNE_VERIFY(eegEvents.size() >= 6);
    MNE_COMPARE(nirsEvents.size(), eegEvents.size());
    const std::vector<BIDSTSVRow> eegTsv = rows(session1 / (fiff ? "meg" : "eeg") / "sub-01_ses-1_task-oddball_events.tsv");
    const std::vector<BIDSTSVRow> nirsTsv = rows(session1 / "nirs" / "sub-01_ses-1_task-oddball_events.tsv");
    MNE_COMPARE(eegTsv.size(), eegEvents.size());
    MNE_COMPARE(nirsTsv.size(), eegEvents.size());
    JSONArray pairs;
    for (std::size_t i = 0; i < eegEvents.size(); ++i) {
        const std::uint64_t s = eegEvents[i].sample;
        const std::uint64_t mapped = (s + 99) / 100;
        MNE_COMPARE(nirsEvents[i].sample, mapped);
        MNE_COMPARE(std::string(BIDSTSVFile::value(eegTsv[i], "sample")), std::to_string(s));
        MNE_COMPARE(std::string(BIDSTSVFile::value(nirsTsv[i], "sample")), std::to_string(mapped));
        MNE_COMPARE(std::string(BIDSTSVFile::value(nirsTsv[i], "value")), std::to_string(eegEvents[i].code));
        MNE_COMPARE(std::string(BIDSTSVFile::value(nirsTsv[i], "trial_type")), std::string(BIDSTSVFile::value(eegTsv[i], "trial_type")));
        MNE_VERIFY(std::abs(std::stod(std::string(BIDSTSVFile::value(nirsTsv[i], "onset"))) - static_cast<double>(mapped) / 10.0) < 1e-6);
        pairs.append(JSONArray{static_cast<std::int64_t>(s), static_cast<std::int64_t>(mapped)});
    }
    const std::vector<BIDSTSVRow> scans = rows(session1 / "sub-01_ses-1_scans.tsv");
    MNE_COMPARE(scans.size(), std::size_t(2));
    MNE_VERIFY(std::filesystem::exists(session1 / "nirs" / "sub-01_ses-1_task-oddball_channels.tsv"));
    MNE_VERIFY(std::filesystem::exists(session1 / "nirs" / "sub-01_ses-1_optodes.tsv"));

    JSONObject spec;
    spec["root"] = utf8_from_path(root);
    spec["subject"] = "01";
    spec["session"] = "1";
    spec["task"] = "oddball";
    spec["eeg_datatype"] = fiff ? "meg" : "eeg";
    spec["eeg_extension"] = fiff ? ".fif" : ".vhdr";
    spec["events"] = pairs;
    MNE_VERIFY(write_file_bytes(m_dir.file_path("eeg.bin"), std::as_bytes(std::span(carried[0].physical))));
    MNE_VERIFY(write_file_bytes(m_dir.file_path("nirs.bin"), std::as_bytes(std::span(carried[1].physical))));
    JSONArray positions;
    for (const auto& channel : nirsInfo->channels) {
        MNE_VERIFY(channel.location.has_value());
        const auto& loc = *channel.location;
        positions.append(JSONArray{loc.source[0], loc.source[1], loc.source[2], loc.detector[0], loc.detector[1], loc.detector[2]});
    }
    spec["optodes"] = positions;
    const std::string result = check_with_mne(m_dir, spec);
    MNE_VERIFY2(result == "OK" || result.starts_with("SKIP"), result);
    if (result != "OK") {
        Log::warning("{}", result);
    }
}

//=============================================================================================================

void TestRecordingSession::refusesSessions()
{
    auto device = AcquisitionDevice::open("synthetic://?eeg=2&fnirs=1&realtime=0&duration=1");
    MNE_VERIFY(device);
    const BIDSPath bids(m_dir.file_path("refused"), "01", "", "x");
    MNE_COMPARE(RecordingSession::start({}, bids).error().code(), StreamErrorCode::InvalidParameter);
    RecordingSessionOptions options;
    options.eventStream = 5;
    MNE_COMPARE(RecordingSession::start(device->streams(), bids, options).error().code(), StreamErrorCode::InvalidParameter);
    // Two EEG streams would be one file.
    const std::vector<SampleStream> twice = {device->stream(0), device->stream(0)};
    MNE_COMPARE(RecordingSession::start(twice, bids).error().code(), StreamErrorCode::InvalidParameter);
    MNE_VERIFY(!std::filesystem::exists(bids.root()));
    MNE_COMPARE(RecordingSession::start(device->streams(), BIDSPath(m_dir.file_path("refused"), "0_1", "", "x")).error().code(), StreamErrorCode::InvalidParameter);
    RecordingSession empty;
    MNE_VERIFY(!empty.isRecording());
    MNE_VERIFY(empty.stop().ok());
    MNE_COMPARE(empty.annotate(0, 0, "x").code(), StreamErrorCode::InvalidState);
}

//=============================================================================================================

MNE_TEST_MAIN(TestRecordingSession, MNE_TEST_DATA(recordsEegAndFnirs), MNE_TEST(refusesSessions))
