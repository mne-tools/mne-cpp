//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_bids.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March, 2026
 * @brief    Data-driven tests for the BIDS library.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/base/base_global.h>
#include <mne/base/log.h>
#include <mne/io/bids/bids_path.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/io/bids/bids_channel.h>
#include <mne/io/bids/bids_electrode.h>
#include <mne/io/bids/bids_event.h>
#include <mne/io/bids/bids_coordinate_system.h>
#include <mne/io/bids/bids_dataset.h>
#include <mne/io/bids/bids_dataset_description.h>
#include <mne/io/bids/bids_raw_data.h>
#include <mne/io/bids/bids_tsv_file.h>
#include <mne/io/io_global.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/edf/edf_reader.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <tuple>
#include <vector>
#include <format>
#include <cmath>
#include <utility>
#include <cstdint>
#include <bit>
#include <cstddef>
#include <span>
#include <string_view>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** Writes @p bytes to @p path, replacing the file, as QFile::write(). */
bool write_bytes(const std::filesystem::path& path, std::string_view bytes)
{
    return mne::write_file_bytes(path, std::as_bytes(std::span(bytes.data(), bytes.size()))).has_value();
}

/** Appends the @p size low bytes of @p value in little-endian order, as QDataStream with QDataStream::LittleEndian. */
void append_little_endian(std::string& bytes, std::uint32_t value, int size)
{
    for (int i = 0; i < size; ++i) {
        bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xffu));
    }
}

mne::JSONObject readJsonObject(const std::filesystem::path& path)
{
    const mne::Expected<std::string> text = mne::read_text_file(path);
    return text ? mne::JSONDocument::from_json(*text).object() : mne::JSONObject();
}

} // namespace

//=============================================================================================================
/**
 * @brief Data-driven test suite for the BIDS library.
 *
 * Tests cover:
 *   - BIDSPath construction and path generation
 *   - Round-trip I/O for channels, electrodes, events, coordinate systems, dataset_description
 *   - BIDSRawData::read() with real BrainVision and EDF test data
 *   - BIDSRawData::write() round-trip
 */
class TestBids
{
public:
    TestBids() = default;

private:
    std::filesystem::path bidsRoot() const; /**< Path to BIDS test fixtures. */
    std::filesystem::path dataPath() const; /**< Base path for mne-cpp-test-data. */

public:
    void initTestCase();

    // BIDSPath
    void testPathConstruction();
    void testPathSidecarDerivation();

    // channels.tsv
    void testChannelsReadTsv();
    void testChannelsWriteRoundTrip();

    // electrodes.tsv
    void testElectrodesReadTsv();
    void testElectrodesWriteRoundTrip();

    // events.tsv
    void testEventsReadTsv();
    void testEventsWriteRoundTrip();

    // coordsystem.json
    void testCoordinateSystemReadJson();
    void testCoordinateSystemWriteRoundTrip();

    // dataset_description.json
    void testDatasetDescriptionRead();
    void testDatasetDescriptionWriteRoundTrip();
    void testSidecarsReportUnreadableFiles();

    // BIDSRawData::read — BrainVision (sub-01)
    void testReadBrainVision();

    // BIDSRawData::read — EDF (sub-02)
    void testReadEdf();

    // BIDSRawData::write round-trip
    void testWriteRoundTrip();

    // BrainVisionReader against mne.io.read_raw_brainvision
    void testBrainVisionReaderMatchesPython();
    void testBrainVisionReaderVariants();
    void testWriteFromInfoAndReadRejects();
    void testWriteSidecarsPerDatatype();
    void testWriteMegCoordinates();
    void testDatasetReadsRecordingsFromSidecars();

    // BIDSPath setter/getter coverage
    void testPathSettersGetters();
    void testPathValidation();
    void testPathEquality();
    void testBidsGlobalBuildInfo();

    void cleanupTestCase();
};

//=============================================================================================================
// HELPERS
//=============================================================================================================

std::filesystem::path TestBids::dataPath() const
{
    return mne::executable_dir().parent_path() / "resources" / "data" / "mne-cpp-test-data";
}

std::filesystem::path TestBids::bidsRoot() const
{
    return dataPath() / "BIDS";
}

//=============================================================================================================
// initTestCase
//=============================================================================================================

void TestBids::initTestCase()
{
    // Verify fixture data exists
    MNE_VERIFY2(std::filesystem::is_directory(bidsRoot()),
                "BIDS test fixture directory not found: " + mne::utf8_from_path(bidsRoot()));
    MNE_VERIFY(std::filesystem::exists(bidsRoot() / "dataset_description.json"));
}

//=============================================================================================================
// BIDSPath tests
//=============================================================================================================

void TestBids::testPathConstruction()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    MNE_COMPARE(path.root(), bidsRoot());
    MNE_COMPARE(path.subject(), std::string("01"));
    MNE_COMPARE(path.session(), std::string("01"));
    MNE_COMPARE(path.task(), std::string("rest"));
    MNE_COMPARE(path.datatype(), std::string("ieeg"));
    MNE_COMPARE(path.suffix(), std::string("ieeg"));
    MNE_COMPARE(path.extension(), std::string(".vhdr"));

    // basename: sub-01_ses-01_task-rest_ieeg.vhdr
    MNE_COMPARE(path.basename(), std::string("sub-01_ses-01_task-rest_ieeg.vhdr"));

    // filePath should exist on disk
    MNE_VERIFY2(path.exists(),
                "Expected file not found: " + mne::utf8_from_path(path.file_path()));
}

void TestBids::testPathSidecarDerivation()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    BIDSPath chPath = path.channels_tsv_path();
    MNE_VERIFY(chPath.basename().ends_with("_channels.tsv"));
    MNE_VERIFY(chPath.exists());

    BIDSPath elPath = path.electrodes_tsv_path();
    MNE_VERIFY(elPath.basename().ends_with("_electrodes.tsv"));
    MNE_VERIFY(elPath.exists());

    BIDSPath evPath = path.events_tsv_path();
    MNE_VERIFY(evPath.basename().ends_with("_events.tsv"));
    MNE_VERIFY(evPath.exists());

    BIDSPath csPath = path.coordsystem_json_path();
    MNE_VERIFY(csPath.basename().ends_with("_coordsystem.json"));
    MNE_VERIFY(csPath.exists());

    BIDSPath sjPath = path.sidecar_json_path();
    MNE_VERIFY(sjPath.basename().ends_with("_ieeg.json"));
    MNE_VERIFY(sjPath.exists());
}

//=============================================================================================================
// channels.tsv tests
//=============================================================================================================

void TestBids::testChannelsReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());

    // BrainVision test.vhdr has 32 channels
    MNE_COMPARE(channels.size(), std::size_t{32});

    // First channel
    MNE_COMPARE(channels[0].name, std::string("FP1"));
    MNE_COMPARE(channels[0].type, std::string("EEG"));
    MNE_COMPARE(channels[0].status, std::string("good"));

    // P4 (index 7) is marked bad in the fixture
    MNE_COMPARE(channels[7].name, std::string("P4"));
    MNE_COMPARE(channels[7].status, std::string("bad"));

    // Last channel
    MNE_COMPARE(channels[31].name, std::string("ReRef"));

    // Sampling frequency
    MNE_COMPARE(channels[0].samplingFreq, std::string("1000"));
}

void TestBids::testChannelsWriteRoundTrip()
{
    // Read original
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSChannel> original = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());

    // Write to temp
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpPath = tmpDir.path() / "channels.tsv";
    MNE_VERIFY(BIDSChannel::write_tsv(tmpPath, original));

    // Read back
    std::vector<BIDSChannel> roundTripped = BIDSChannel::read_tsv(tmpPath);
    MNE_COMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        MNE_COMPARE(roundTripped[i].name, original[i].name);
        MNE_COMPARE(roundTripped[i].type, original[i].type);
        MNE_COMPARE(roundTripped[i].units, original[i].units);
        MNE_COMPARE(roundTripped[i].status, original[i].status);
    }
}

//=============================================================================================================
// electrodes.tsv tests
//=============================================================================================================

void TestBids::testElectrodesReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSElectrode> electrodes = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());

    MNE_COMPARE(electrodes.size(), std::size_t{10});

    // First electrode
    MNE_COMPARE(electrodes[0].name, std::string("FP1"));
    MNE_VERIFY(!electrodes[0].x.empty());
    MNE_VERIFY(electrodes[0].x != "n/a");

    // Check a known position
    float x = static_cast<float>(*mne::to_double(electrodes[0].x));
    MNE_VERIFY(std::abs(x - (-0.0254f)) < 0.001f);

    // As digitizer points: n/a positions are skipped; without a transform the frame is unknown,
    // with one the points are moved into its target frame
    electrodes[1].y = "n/a";
    const mne::DigPointSet plain = BIDSElectrode::to_fiff_dig_points(electrodes);
    MNE_COMPARE(plain.size(), std::size_t{9});
    MNE_COMPARE(plain[1].ident, 2);
    MNE_COMPARE(plain[0].kind, FIFFV_POINT_EEG);
    MNE_COMPARE(plain[0].coord_frame, FIFFV_COORD_UNKNOWN);
    MNE_COMPARE(plain[0].r[0], x);
    mne::Transform shift;
    shift.from = FIFFV_COORD_MRI;
    shift.to = FIFFV_COORD_HEAD;
    shift.trans(0, 3) = 0.5f;
    const mne::DigPointSet moved = BIDSElectrode::to_fiff_dig_points(electrodes, shift);
    MNE_COMPARE(moved[0].coord_frame, FIFFV_COORD_HEAD);
    MNE_COMPARE(moved[0].r[0], x + 0.5f);
}

void TestBids::testElectrodesWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSElectrode> original = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());
    MNE_VERIFY(original.size() > 1 && original[0].group.empty());
    original[0].group = "GridA";
    original[0].dimension = "[4x8]";

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpPath = tmpDir.path() / "electrodes.tsv";
    MNE_VERIFY(BIDSElectrode::write_tsv(tmpPath, original));

    std::vector<BIDSElectrode> roundTripped = BIDSElectrode::read_tsv(tmpPath);
    MNE_COMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        MNE_COMPARE(roundTripped[i].name, original[i].name);
        MNE_COMPARE(roundTripped[i].x, original[i].x);
        MNE_COMPARE(roundTripped[i].y, original[i].y);
        MNE_COMPARE(roundTripped[i].z, original[i].z);
        MNE_COMPARE(roundTripped[i].group, original[i].group);
        MNE_COMPARE(roundTripped[i].dimension, original[i].dimension);
    }
}

//=============================================================================================================
// events.tsv tests
//=============================================================================================================

void TestBids::testEventsReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSEvent> events = BIDSEvent::read_tsv(path.events_tsv_path().file_path());

    MNE_COMPARE(events.size(), std::size_t{4});

    // First event
    MNE_COMPARE(events[0].onset, 0.0f);
    MNE_COMPARE(events[0].sample, 0);
    MNE_COMPARE(events[0].value, 1);
    MNE_COMPARE(events[0].trialType, std::string("stimulus"));

    // Second event at 1.5 s
    MNE_VERIFY(std::abs(events[1].onset - 1.5f) < 0.001f);
    MNE_COMPARE(events[1].sample, 1500);
    MNE_COMPARE(events[1].trialType, std::string("response"));
}

void TestBids::testEventsWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSEvent> original = BIDSEvent::read_tsv(path.events_tsv_path().file_path());

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpPath = tmpDir.path() / "events.tsv";
    MNE_VERIFY(BIDSEvent::write_tsv(tmpPath, original));

    std::vector<BIDSEvent> roundTripped = BIDSEvent::read_tsv(tmpPath);
    MNE_COMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        MNE_VERIFY(std::abs(roundTripped[i].onset - original[i].onset) < 0.001f);
        MNE_COMPARE(roundTripped[i].sample, original[i].sample);
        MNE_COMPARE(roundTripped[i].value, original[i].value);
        MNE_COMPARE(roundTripped[i].trialType, original[i].trialType);
    }
}

//=============================================================================================================
// coordsystem.json tests
//=============================================================================================================

void TestBids::testCoordinateSystemReadJson()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSCoordinateSystem cs = BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path());

    MNE_COMPARE(cs.system, std::string("ACPC"));
    MNE_COMPARE(cs.units, std::string("m"));
}

void TestBids::testCoordinateSystemWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSCoordinateSystem original = BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path());

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpPath = tmpDir.path() / "coordsystem.json";
    MNE_VERIFY(BIDSCoordinateSystem::write_json(tmpPath, original));

    BIDSCoordinateSystem roundTripped = BIDSCoordinateSystem::read_json(tmpPath);
    MNE_COMPARE(roundTripped.system, original.system);
    MNE_COMPARE(roundTripped.units, original.units);
}

//=============================================================================================================
// dataset_description.json tests
//=============================================================================================================

void TestBids::testDatasetDescriptionRead()
{
    BIDSDatasetDescription desc = BIDSDatasetDescription::read(bidsRoot() / "dataset_description.json");

    MNE_COMPARE(desc.name, std::string("MNE-CPP Test Dataset"));
    MNE_COMPARE(desc.bidsVersion, std::string("1.9.0"));
    MNE_COMPARE(desc.datasetType, std::string("raw"));
    MNE_COMPARE(desc.license, std::string("CC0"));
}

void TestBids::testDatasetDescriptionWriteRoundTrip()
{
    BIDSDatasetDescription original = BIDSDatasetDescription::read(bidsRoot() / "dataset_description.json");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpPath = tmpDir.path() / "dataset_description.json";
    MNE_VERIFY(BIDSDatasetDescription::write(tmpPath, original));

    BIDSDatasetDescription roundTripped = BIDSDatasetDescription::read(tmpPath);
    MNE_COMPARE(roundTripped.name, original.name);
    MNE_COMPARE(roundTripped.bidsVersion, original.bidsVersion);
    MNE_COMPARE(roundTripped.datasetType, original.datasetType);
    MNE_COMPARE(roundTripped.license, original.license);
}

//=============================================================================================================

void TestBids::testSidecarsReportUnreadableFiles()
{
    // A missing or malformed sidecar gives empty values and a warning naming the file; a sidecar that cannot be
    // written gives false
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path dir = tmpDir.path();
    const std::filesystem::path missing = dir / "missing.json";
    const std::filesystem::path malformed = dir / "malformed.json";
    MNE_VERIFY(mne::write_text_file(malformed, "{\"Name\": "));
    const std::filesystem::path unwritable = dir / "no_such_dir" / "out.json";

    {
        ScopedLogCapture capture;
        MNE_VERIFY(BIDSDatasetDescription::read(missing).name.empty());
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        MNE_VERIFY(BIDSDatasetDescription::read(malformed).name.empty());
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Parse error"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        BIDSDatasetDescription desc;
        desc.name = "x";
        desc.bidsVersion = "1.9.0";
        MNE_VERIFY(!BIDSDatasetDescription::write(unwritable, desc));
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "for writing"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        MNE_VERIFY(BIDSCoordinateSystem::read_json(missing).system.empty());
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        MNE_VERIFY(BIDSCoordinateSystem::read_json(malformed).system.empty());
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Parse error"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        MNE_VERIFY(!BIDSCoordinateSystem::write_json(unwritable, BIDSCoordinateSystem{}));
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "for writing"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        std::vector<std::string> headers{"stale"};
        MNE_VERIFY(BIDSTSVFile::read_tsv(dir / "missing.tsv", headers).empty());
        MNE_VERIFY(headers.empty());
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
}

//=============================================================================================================
// BIDSRawData::read — BrainVision (sub-01)
//=============================================================================================================

void TestBids::testReadBrainVision()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSRawData data = BIDSRawData::read(path);

    MNE_VERIFY2(data.is_valid(), "BIDSRawData::read failed for BrainVision file");

    // Channel count: 32 channels from BrainVision test.vhdr
    MNE_COMPARE(data.raw.info.nchan, 32);

    // Sampling frequency: SamplingInterval=1000 µs → 1000 Hz
    MNE_VERIFY(std::abs(data.raw.info.sfreq - 1000.0f) < 1.0f);

    // Bad channels: P4 marked bad in channels.tsv
    MNE_VERIFY(std::ranges::contains(data.raw.info.bads, "P4"));
    MNE_COMPARE(data.raw.info.bads.size(), 1);

    // mne.io.read_raw_brainvision: meas_date 2013-11-13 16:14:03.794232 UTC from the New Segment marker
    MNE_COMPARE(data.raw.info.meas_date[0], 1384359243);
    MNE_COMPARE(data.raw.info.meas_date[1], 794232);

    // Reference values produced by mne_bids.read_raw_bids(BIDSPath(...)) (mne-bids 0.17, mne 1.11): 32 channels,
    // 1000 Hz, bads ['P4'], annotations stimulus, response, stimulus, feedback.
    MNE_COMPARE(data.events.size(), std::size_t{4});
    const mne::StringList trialTypes{"stimulus", "response", "stimulus", "feedback"};
    for (int k = 0; k < 4; ++k) {
        MNE_COMPARE(data.events[k].trialType, trialTypes[k]);
    }

    // Event ID map
    MNE_VERIFY(data.eventIdMap.contains("stimulus"));
    MNE_VERIFY(data.eventIdMap.contains("response"));

    // Electrodes
    MNE_COMPARE(data.electrodes.size(), std::size_t{10});
    MNE_COMPARE(data.electrodes[0].name, std::string("FP1"));

    // Coordinate system
    MNE_COMPARE(data.coordinateSystem.system, std::string("ACPC"));
    MNE_COMPARE(data.coordinateSystem.units, std::string("m"));

    // Digitization points loaded
    MNE_VERIFY(data.raw.info.dig.size() >= 10);

    // Sidecar metadata
    MNE_COMPARE(data.ieegReference, std::string("Cz"));
    MNE_COMPARE(data.manufacturer, std::string("BrainProducts"));
    MNE_COMPARE(data.recordingType, std::string("continuous"));

    // Line frequency from sidecar
    MNE_VERIFY(std::abs(data.raw.info.linefreq - 50.0f) < 0.1f);

    // A session can change owners while the raw samples are still lazy.
    MNE_VERIFY(data.reader != nullptr);
    const auto samples = data.reader->read_raw_segment(0, 10).eval();
    MNE_COMPARE(samples.rows(), Eigen::Index{32});
    MNE_COMPARE(samples.cols(), Eigen::Index{10});
    BIDSRawData moved(std::move(data));
    MNE_VERIFY(!data.is_valid() && moved.is_valid());
    BIDSRawData target;
    target = std::move(moved);
    MNE_VERIFY(!moved.is_valid() && target.is_valid() && target.reader);
    MNE_VERIFY(target.reader->read_raw_segment(0, 10) == samples);
    MNE_COMPARE(target.events.size(), std::size_t{4});
    MNE_COMPARE(target.ieegReference, std::string("Cz"));
    MNE_COMPARE(target.coordinateSystem.system, std::string("ACPC"));
    MNE_VERIFY(std::ranges::contains(target.raw.info.bads, "P4"));
    target.clear();
    MNE_VERIFY(!target.is_valid() && !target.reader);
    MNE_VERIFY(target.events.empty() && target.eventIdMap.empty() && target.electrodes.empty());
    MNE_VERIFY(target.ieegReference.empty() && target.manufacturer.empty() && target.coordinateSystem.system.empty());
}

//=============================================================================================================
// BIDSRawData::read — EDF (sub-02)
//=============================================================================================================

void TestBids::testReadEdf()
{
    BIDSPath path(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSRawData data = BIDSRawData::read(path);

    MNE_VERIFY2(data.is_valid(), "BIDSRawData::read failed for EDF file");

    // Channel count: 25 channels in the EDF
    MNE_COMPARE(data.raw.info.nchan, 25);

    // Sampling frequency: 128 Hz
    MNE_VERIFY(std::abs(data.raw.info.sfreq - 128.0f) < 1.0f);

    // Bad channels: EEG O1 marked bad in channels.tsv (EDF uses full label)
    MNE_VERIFY(std::ranges::contains(data.raw.info.bads, "EEG O1"));

    // As mne_bids.read_raw_bids: 25 channels, 128 Hz, bads ['EEG O1'], annotations start, stimulus, response
    MNE_COMPARE(data.events.size(), std::size_t{3});
    MNE_COMPARE(data.events[0].trialType, std::string("start"));
    MNE_COMPARE(data.events[1].trialType, std::string("stimulus"));

    // Reader should be alive
    MNE_VERIFY(data.reader != nullptr);

    // Reference values produced by mne.io.read_raw_edf(...).get_data() (mne 1.11); mne.io.read_raw dispatches
    // to the same reader and returns identical samples, as BIDSRawData::create_reader does by extension.
    MNE_COMPARE(data.reader->sample_count(), 1228L);
    // mne.io.read_raw_edf: meas_date 2015-06-02 10:41:57 UTC
    MNE_COMPARE(data.raw.info.meas_date[0], 1433241717);
    MNE_COMPARE(data.raw.info.meas_date[1], 0);
    MNE_COMPARE(data.raw.first_samp, 0);
    MNE_COMPARE(data.raw.last_samp, 1227); // mne raw.last_samp is inclusive
    const Eigen::MatrixXd samples = data.reader->read_raw_segment(0, 1228).cast<double>();
    MNE_COMPARE(samples.rows(), Eigen::Index(25));
    MNE_VERIFY(std::abs(samples(0, 0) - 0.175940656291) < 1e-7);
    MNE_VERIFY(std::abs(samples(5, 101) - 0.175486234485) < 1e-7);
    MNE_VERIFY(std::abs(samples.row(1).cwiseAbs().sum() - 267.274902297948) < 1e-3);

    // Each channel is scaled from its own physical dimension (uV, mV, V), like mne read_raw_edf
    mne::TemporaryDirectory dir;
    const auto field = [](const std::string& s, int width) {
        std::string padded = s.substr(0, static_cast<std::size_t>(width));
        padded.resize(static_cast<std::size_t>(width), ' ');
        return padded;
    };
    // One data record of 4 samples for 3 signals
    const auto header = [&field](const std::string& version, const std::string& reserved, const mne::StringList& labels, const mne::StringList& dims,
                                 const mne::StringList& physMin, const mne::StringList& physMax, const std::string& digMin, const std::string& digMax) {
        std::string bytes = version + field("X X X X", 80) + field("Startdate 01-JAN-2026 X X X", 80) + field("01.01.26", 8) + field("12.00.00", 8) + field("1024", 8) + field(reserved, 44) + field("1", 8) + field("1", 8) + field("3", 4);
        // Per-signal fields: label, transducer, dimension, physical min/max, digital min/max, prefilter, samples/record, reserved
        const std::vector<std::pair<mne::StringList, int>> columns{{labels, 16}, {mne::StringList(3), 80}, {dims, 8}, {physMin, 8}, {physMax, 8}, {mne::StringList(3, digMin), 8}, {mne::StringList(3, digMax), 8}, {mne::StringList(3), 80}, {mne::StringList(3, "4"), 8}, {mne::StringList(3), 32}};
        for (const auto& [column, width] : columns) {
            for (const std::string& value : column) {
                bytes += field(value, width);
            }
        }
        return bytes;
    };
    const mne::StringList labels{std::string("EEG Cz"), std::string("EEG Pz"), std::string("Temp")};
    std::string edfBytes = header(field("0", 8), std::string(), labels, {"uV", "mV", "V"}, {"-500.0", "-2.0", "-1.0"}, {"500.0", "2.0", "1.0"}, "-32768", "32767");
    MNE_VERIFY(edfBytes.size() == 1024);
    for (const std::int16_t value : {-32768, -1000, 0, 32767, 100, 200, -300, 400, -16384, 0, 16384, 32767}) {
        edfBytes.push_back(static_cast<char>(value & 0xff));
        edfBytes.push_back(static_cast<char>((value >> 8) & 0xff));
    }
    const std::filesystem::path mixed = dir.file_path("mixed.edf");
    MNE_VERIFY(write_bytes(mixed, edfBytes));
    EDFReader mixedReader;
    MNE_VERIFY(mixedReader.open(mixed));
    const Eigen::MatrixXd mixedData = mixedReader.read_raw_segment(0, 4).cast<double>();
    Eigen::MatrixXd expected(3, 4);
    expected << -5e-4, -1.525139238575e-05, 7.629510948334e-09, 5e-4,
        6.134126802472e-06, 1.223773556115e-05, -1.828030823224e-05, 2.444495307851e-05,
        -4.999923704891e-01, 1.525902189670e-05, 5.000228885328e-01, 1.0;
    for (int k = 0; k < 3; ++k) {
        MNE_VERIFY2((mixedData.row(k) - expected.row(k)).cwiseAbs().maxCoeff() < 1e-4 * expected.row(k).cwiseAbs().maxCoeff(), labels[k]); // float32 reader
    }

    // Like mne read_raw_edf: unrecognised labels are EEG; "Status" is an unscaled stim channel
    EDFReader reduced;
    MNE_VERIFY(reduced.open(dataPath() / "EEG/test_reduced.edf"));
    const mne::Info reducedInfo = reduced.info();
    const int a4 = mne::index_of(reducedInfo.ch_names, "A4");
    const int status = mne::index_of(reducedInfo.ch_names, "Status");
    MNE_VERIFY(a4 >= 0 && status >= 0); // A4 is sampled below the highest rate and upsampled, as in mne read_raw_edf
    MNE_COMPARE(reducedInfo.nchan, 139);
    MNE_COMPARE(reducedInfo.highpass, 0.0f); // no prefiltering: 0 Hz to Nyquist
    MNE_COMPARE(reducedInfo.lowpass, 256.0f);
    const int a10 = mne::index_of(reducedInfo.ch_names, "A10");
    MNE_COMPARE(reducedInfo.chs[a10].kind, FIFFV_EEG_CH);
    MNE_COMPARE(reducedInfo.chs[a10].unit, FIFF_UNIT_V);
    MNE_COMPARE(reducedInfo.chs[status].kind, FIFFV_STIM_CH);
    MNE_COMPARE(reducedInfo.chs[status].unit, FIFF_UNIT_NONE);
    // mne.io.read_raw_edf: meas_date 2014-04-29 22:19:44 UTC
    MNE_COMPARE(reducedInfo.meas_date[0], 1398809984);

    // Like mne read_raw_edf: the EDF+ "Startdate dd-MMM-yyyy" recording field wins over the two-digit header
    // date, which otherwise maps years 85-99 to 1985-1999 and 00-84 to 2000-2084
    MNE_COMPARE(mixedReader.info().meas_date[0], 1767268800); // 2026-01-01 12:00:00 UTC
    for (const auto& [date, seconds] : {std::pair<std::string, int>{"31.12.99", 946684799}, {"01.01.26", 1767268800}}) {
        std::string plain = edfBytes;
        plain.replace(88, 80, field(std::string("X"), 80));
        plain.replace(168, 16, date + (seconds == 946684799 ? "23.59.59" : "12.00.00"));
        const std::filesystem::path plainFile = dir.file_path("plain.edf");
        MNE_VERIFY(write_bytes(plainFile, plain));
        EDFReader plainReader;
        MNE_VERIFY(plainReader.open(plainFile));
        MNE_COMPARE(plainReader.info().meas_date[0], seconds);
        MNE_COMPARE(plainReader.info().meas_date[1], 0);
    }
    const Eigen::MatrixXf reducedData = reduced.read_raw_segment(0, 2);
    MNE_COMPARE(reducedData(status, 0), 4352.0f);
    MNE_COMPARE(reducedData(status, 1), 0.0f);

    // BDF stores 24-bit samples; the Status channel keeps the low 17 bits of the raw value. Reference values
    // produced by mne.io.read_raw_bdf(synth.bdf).get_data() (mne 1.11) on the same bytes.
    std::string bdfBytes = header(std::string("\xff") + field("BIOSEMI", 7), std::string("24BIT"), {"EEG Cz", "EXG1", "Status"},
                                  {"uV", "mV", "Boolean"}, {"-262144", "-262", "-8388608"}, {"262143", "262", "8388607"}, "-8388608", "8388607");
    for (const std::int32_t value : {-8388608, -1000, 0, 8388607, 100, -200, 300, -400, 0, -65531, 65539, 8388607}) {
        bdfBytes.push_back(static_cast<char>(value & 0xff));
        bdfBytes.push_back(static_cast<char>((value >> 8) & 0xff));
        bdfBytes.push_back(static_cast<char>((value >> 16) & 0xff));
    }
    const std::filesystem::path bdf = dir.file_path("synth.bdf");
    MNE_VERIFY(write_bytes(bdf, bdfBytes));
    EDFReader bdfReader;
    MNE_VERIFY(bdfReader.open(bdf));
    MNE_COMPARE(bdfReader.sample_count(), 4L);
    MNE_COMPARE(bdfReader.info().chs[2].kind, FIFFV_STIM_CH);
    const Eigen::MatrixXd bdfData = bdfReader.read_raw_segment(0, 4).cast<double>();
    Eigen::MatrixXd bdfExpected(3, 4);
    bdfExpected << -0.262144, -3.1734317286867926e-05, -4.843750288709998e-07, 0.262143,
        3.1388999902333236e-06, -6.2309507269447055e-06, 9.385467135018676e-06, -1.2477517871730058e-05,
        0.0, 65541.0, 65539.0, 131071.0;
    for (int k = 0; k < 3; ++k) {
        MNE_VERIFY2((bdfData.row(k) - bdfExpected.row(k)).cwiseAbs().maxCoeff() < 1e-6 * bdfExpected.row(k).cwiseAbs().maxCoeff(), std::format("{}", k));
    }
}

//=============================================================================================================
// BIDSRawData::write round-trip
//=============================================================================================================

void TestBids::testWriteRoundTrip()
{
    // Read original BrainVision dataset
    BIDSPath srcPath(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSRawData original = BIDSRawData::read(srcPath);
    MNE_VERIFY(original.is_valid());

    // Write to a temporary BIDS directory
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());

    BIDSPath dstPath(tmpDir.path(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    BIDSRawData::WriteOptions opts;
    opts.overwrite = true;
    opts.copyData = true;
    opts.datasetName = "TestRoundTrip";

    BIDSPath written = original.write(dstPath, srcPath.file_path(), opts);
    // A failed write returns BIDSPath(), whose filePath() is "." and therefore never empty
    MNE_VERIFY(written == dstPath);
    MNE_VERIFY(written.exists());

    // Verify sidecar files were created
    MNE_VERIFY(dstPath.channels_tsv_path().exists());
    MNE_VERIFY(dstPath.events_tsv_path().exists());
    MNE_VERIFY(dstPath.sidecar_json_path().exists());

    // Read back from the written location
    BIDSRawData readBack = BIDSRawData::read(dstPath);
    MNE_VERIFY2(readBack.is_valid(), "Failed to read back written BIDS dataset");

    // Verify round-trip fidelity
    MNE_COMPARE(readBack.raw.info.nchan, original.raw.info.nchan);
    MNE_VERIFY(std::abs(readBack.raw.info.sfreq - original.raw.info.sfreq) < 1.0f);
    MNE_COMPARE(readBack.events.size(), original.events.size());
    MNE_COMPARE(readBack.raw.info.bads.size(), original.raw.info.bads.size());

    // Electrode positions stay attached to their names (Cz is the 17th channel but the 9th electrode)
    for (const BIDSElectrode& before : original.electrodes) {
        auto after = std::find_if(readBack.electrodes.cbegin(), readBack.electrodes.cend(),
                                  [&](const BIDSElectrode& e) { return e.name == before.name; });
        MNE_VERIFY2(after != readBack.electrodes.cend() && std::abs(*mne::to_double(after->z) - *mne::to_double(before.z)) < 1e-6, before.name.c_str());
    }

    // Without overwrite, existing sidecars are left alone and the write is refused
    BIDSRawData::WriteOptions keep;
    keep.copyData = false;
    MNE_VERIFY(original.write(dstPath, {}, keep) == BIDSPath());

    // Incomplete paths and an empty recording are refused before anything is written
    mne::TemporaryDirectory refusedDir;
    BIDSRawData empty;
    MNE_VERIFY(empty.write(BIDSPath(refusedDir.path(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    MNE_VERIFY(original.write(BIDSPath({}, "01", "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    MNE_VERIFY(original.write(BIDSPath(refusedDir.path(), {}, "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    MNE_VERIFY(original.write(BIDSPath(refusedDir.path(), "01", "01", {}, "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    MNE_VERIFY(original.write(BIDSPath(refusedDir.path(), "01", "01", "rest", {}, "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    MNE_VERIFY(std::filesystem::is_empty(refusedDir.path()));

    // EDF: copied as a single file; events without a trial type get theirs from the event id map
    BIDSPath edfSrc(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSRawData edf = BIDSRawData::read(edfSrc);
    MNE_VERIFY(edf.is_valid());
    edf.events[1].trialType.clear();
    edf.eventIdMap.insert_or_assign("visual", edf.events[1].value);
    BIDSPath edfDst(tmpDir.path(), "02", "01", "rest", "eeg", "eeg", ".edf");
    MNE_VERIFY(edf.write(edfDst, edfSrc.file_path(), opts) == edfDst);
    MNE_COMPARE(std::filesystem::file_size(edfDst.file_path()), std::filesystem::file_size(edfSrc.file_path()));
    // mne-bids writes raw.times[-1]: 1227 / 128 Hz
    MNE_COMPARE(readJsonObject(edfDst.sidecar_json_path().file_path()).value("RecordingDuration").to_double(), 9.5859375);
    BIDSRawData edfBack = BIDSRawData::read(edfDst);
    MNE_VERIFY(edfBack.is_valid());
    MNE_COMPARE(edfBack.raw.info.nchan, 25);
    MNE_COMPARE(edfBack.events.size(), std::size_t{3});
    MNE_COMPARE(edfBack.events[1].trialType, std::string("visual"));
    MNE_COMPARE(edfBack.events[2].trialType, std::string("response"));
    MNE_VERIFY(std::ranges::contains(edfBack.raw.info.bads, "EEG O1"));

    // channels.tsv units other than volts, as mne_bids.read_raw_bids: known ones set the unit, unknown ones keep it
    const std::filesystem::path channelsTsv = edfDst.channels_tsv_path().file_path();
    const auto channelsText = mne::read_text_file(channelsTsv);
    MNE_VERIFY(channelsText.has_value());
    mne::StringList rows = mne::split(*channelsText, '\n');
    const mne::StringList newUnits{"oC", "S", "foo"};
    for (std::size_t i = 0; i < newUnits.size(); ++i) {
        mne::StringList cols = mne::split(rows[i + 1], '\t');
        cols[2] = newUnits[i];
        rows[i + 1] = mne::join(cols, "\t");
    }
    MNE_VERIFY(write_bytes(channelsTsv, mne::join(rows, "\n")));
    BIDSRawData units = BIDSRawData::read(edfDst);
    MNE_VERIFY(units.is_valid());
    MNE_COMPARE(units.raw.info.chs[0].unit, FIFF_UNIT_CEL);
    MNE_COMPARE(units.raw.info.chs[1].unit, FIFF_UNIT_MHO);
    MNE_COMPARE(units.raw.info.chs[2].unit, FIFF_UNIT_V);

    // ... and are written back under their BIDS names
    BIDSPath unitsDst(tmpDir.path(), "03", "01", "rest", "eeg", "eeg", ".edf");
    MNE_VERIFY(units.write(unitsDst, edfDst.file_path(), opts) == unitsDst);
    const auto unitsText = mne::read_text_file(unitsDst.channels_tsv_path().file_path());
    MNE_VERIFY(unitsText.has_value());
    const mne::StringList writtenRows = mne::split(*unitsText, '\n');
    MNE_COMPARE(mne::split(writtenRows[1], '\t')[2], std::string("oC"));
    MNE_COMPARE(mne::split(writtenRows[2], '\t')[2], std::string("S"));
    MNE_COMPARE(mne::split(writtenRows[3], '\t')[2], std::string("V")); // the unknown unit left the samples' SI unit
}

//=============================================================================================================

void TestBids::testBrainVisionReaderMatchesPython()
{
    // Six channels, four samples; raw values -7 .. 16 channel by channel. Units cover voltage (EEG), a unit
    // MNE-Python scales by 1 (ARU), micro-Siemens and a channel with neither resolution nor unit.
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const mne::StringList channels{std::string("Fp1,,0.1,\u00B5V"), std::string("Cz,,0.5,mV"), std::string("Resp,,2,ARU"),
                                   std::string("GSR,,0.25,\u00B5S"), std::string("Bare,,,"), std::string("A\\1B,,1,\u00B5V")};
    const auto write = [&](const std::string& base, const std::string& format, const std::string& orientation) {
        std::string out = "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nCodepage=UTF-8\n";
        out += std::format("DataFile={0}.eeg\nMarkerFile={0}.vmrk\nDataFormat=BINARY\n", base);
        out += std::format("DataOrientation={}\nNumberOfChannels=6\nSamplingInterval=2000\n", orientation);
        out += std::format("[Binary Infos]\nBinaryFormat={}\n[Channel Infos]\n", format);
        for (std::size_t k = 0; k < channels.size(); ++k) {
            out += std::format("Ch{}={}\n", k + 1, channels[k]);
        }
        MNE_VERIFY(write_bytes(dir.file_path(base + ".vhdr"), out));
        std::string data;
        for (int outer = 0; outer < (orientation == "VECTORIZED" ? 6 : 4); ++outer) {
            for (int inner = 0; inner < (orientation == "VECTORIZED" ? 4 : 6); ++inner) {
                const int value = (orientation == "VECTORIZED" ? outer * 4 + inner : inner * 4 + outer) - 7;
                if (format == "INT_16") {
                    append_little_endian(data, static_cast<std::uint16_t>(static_cast<std::int16_t>(value)), 2);
                } else {
                    append_little_endian(data, std::bit_cast<std::uint32_t>(static_cast<float>(value) * 1.5f), 4);
                }
            }
        }
        const std::filesystem::path eeg = dir.file_path(base + ".eeg");
        MNE_VERIFY(write_bytes(eeg, data));
        const std::filesystem::path vmrk = dir.file_path(base + ".vmrk");
        MNE_VERIFY(write_bytes(vmrk, "Brain Vision Data Exchange Marker File, Version 1.0\n[Marker Infos]\n"
                                     "Mk1=New Segment,,1,1,0,20260101120000123456\nMk2=Stimulus,S\\1 7,3,2,0\n"));
    };
    write(std::string("mux16"), std::string("INT_16"), std::string("MULTIPLEXED"));
    write(std::string("vec32"), std::string("IEEE_FLOAT_32"), std::string("VECTORIZED"));

    // Reference values produced by mne.io.read_raw_brainvision(mux16.vhdr).get_data() (mne 1.11); vec32 is the
    // same times 1.5
    Eigen::MatrixXd expected(6, 4);
    expected << -7e-7, -6e-7, -5e-7, -4e-7,
        -1.5e-3, -1e-3, -5e-4, 0.0,
        2.0, 4.0, 6.0, 8.0,
        1.25e-6, 1.5e-6, 1.75e-6, 2e-6,
        9e-6, 1e-5, 1.1e-5, 1.2e-5,
        1.3e-5, 1.4e-5, 1.5e-5, 1.6e-5;
    const std::vector<int> kinds{FIFFV_EEG_CH, FIFFV_EEG_CH, FIFFV_MISC_CH, FIFFV_MISC_CH, FIFFV_EEG_CH, FIFFV_EEG_CH};
    for (const auto& [base, factor] : {std::pair<std::string, double>{std::string("mux16"), 1.0}, {std::string("vec32"), 1.5}}) {
        BrainVisionReader reader;
        MNE_VERIFY(reader.open(dir.file_path(base + ".vhdr")));
        MNE_COMPARE(reader.sfreq(), 500.0f);
        MNE_COMPARE(reader.sample_count(), 4L);
        MNE_COMPARE(reader.to_raw().last_samp, 3);
        const mne::Info info = reader.info();
        MNE_COMPARE(info.ch_names.back(), std::string("A,B"));
        for (int k = 0; k < 6; ++k) {
            MNE_VERIFY2(info.chs[k].kind == kinds[k], info.ch_names[k].c_str());
        }
        const Eigen::MatrixXd data = reader.read_raw_segment(0, 4).cast<double>();
        MNE_VERIFY2((data - factor * expected).cwiseAbs().maxCoeff() <= 1e-6 * (factor * expected).cwiseAbs().maxCoeff(),
                    base);
        for (int k = 0; k < 6; ++k) {
            MNE_VERIFY2((data.row(k) - factor * expected.row(k)).cwiseAbs().maxCoeff() <= 1e-6 * (factor * expected.row(k)).cwiseAbs().maxCoeff(),
                        (base + " " + info.ch_names[k]));
        }
        // Markers: 1-based positions in the file, \1 decodes to a comma
        const std::vector<BrainVisionMarker>& markers = reader.markers();
        MNE_COMPARE(markers.size(), std::size_t{2});
        MNE_COMPARE(markers[1].description, std::string("S, 7"));
        MNE_COMPARE(markers[1].position, 2L);
        MNE_COMPARE(markers[1].duration, 2L);
        using namespace std::chrono;
        MNE_VERIFY(markers[0].date == sys_days{2026y / January / 1} + 12h + 123456us);
        MNE_VERIFY(!markers[1].date);
        // mne.io.read_raw_brainvision: meas_date from the first New Segment marker with a date
        MNE_COMPARE(info.meas_date[0], 1767268800);
        MNE_COMPARE(info.meas_date[1], 123456);
    }

    // ASCII data is refused rather than misread as INT_16 binary
    const auto muxText = mne::read_text_file(dir.file_path("mux16.vhdr"));
    MNE_VERIFY(muxText.has_value());
    std::string header = *muxText;
    header.replace(header.find("DataFormat=BINARY"), std::string_view("DataFormat=BINARY").size(), "DataFormat=ASCII");
    const std::filesystem::path ascii = dir.file_path("ascii.vhdr");
    MNE_VERIFY(write_bytes(ascii, header));
    BrainVisionReader asciiReader;
    ScopedLogCapture capture;
    MNE_VERIFY(!asciiReader.open(ascii));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Only BINARY data is supported"), capture.dump().c_str());
}

//=============================================================================================================

void TestBids::testBrainVisionReaderVariants()
{
    // Channel types follow the name (as mne read_raw_brainvision), and voltage units set the FIFF multiplier
    const std::vector<std::tuple<std::string, std::string, int, int>> types = {
        {"ECoG1", "uV", FIFFV_ECOG_CH, FIFF_UNITM_MU}, {"SEEG2", "nV", FIFFV_SEEG_CH, FIFF_UNITM_N}, {"HEOGL", "mV", FIFFV_EOG_CH, FIFF_UNITM_M}, {"EKG", "V", FIFFV_ECG_CH, FIFF_UNITM_NONE}, {"EMG_chin", "uV", FIFFV_EMG_CH, FIFF_UNITM_MU}, {"STI 014", "uV", FIFFV_STIM_CH, FIFF_UNITM_MU}, {"Temp", "C", FIFFV_MISC_CH, FIFF_UNITM_NONE}};
    for (const auto& [name, unit, kind, mul] : types) {
        BrainVisionChannelInfo ch;
        ch.name = name;
        ch.unit = unit;
        const mne::ChannelInfo info = ch.to_channel_info();
        MNE_VERIFY2(info.kind == kind && info.unit_mul == mul, name);
        MNE_COMPARE(info.unit, unit == "C" ? FIFF_UNIT_NONE : FIFF_UNIT_V);
    }
    MNE_VERIFY(mne::test::fuzzy_compare(BrainVisionReader::unit_scale("nV"), 1e-9f));
    MNE_VERIFY(mne::test::fuzzy_compare(BrainVisionReader::unit_scale("uS"), 1e-6f));

    // INT_32, multiplexed and vectorized, with the NeurOne "Common infos" spelling, a missing channel table and a comment
    mne::TemporaryDirectory dir;
    const auto write = [&dir](const std::string& base, const std::string& header, const std::string& data) {
        const std::filesystem::path vhdr = dir.file_path(base + ".vhdr");
        if (!write_bytes(vhdr, header) || !write_bytes(dir.file_path(base + ".eeg"), data))
            return std::filesystem::path();
        return vhdr;
    };
    std::string int32;
    for (std::int32_t v = 0; v < 6; ++v)
        append_little_endian(int32, static_cast<std::uint32_t>(v), 4);
    for (const std::string orientation : {"MULTIPLEXED", "VECTORIZED"}) {
        const std::string header = "BrainVision Data Exchange Header File Version 2.0\n; note\n[Common infos]\n"
                                   "DataFile=" +
            orientation + ".eeg\nDataOrientation=" + orientation + "\nNumberOfChannels=2\n"
                                                                   "[Binary Infos]\nBinaryFormat=INT_32\n[Comment]\nCh9=ignored\n";
        BrainVisionReader reader;
        MNE_VERIFY(reader.open((write(orientation, header, int32))));
        MNE_COMPARE(reader.sample_count(), 3L);
        MNE_COMPARE(reader.sfreq(), 0.0f);
        MNE_COMPARE(reader.channel_count(), 2);
        MNE_COMPARE(reader.channel_infos()[1].name, std::string("Ch2"));
        MNE_VERIFY(reader.markers().empty());
        const Eigen::MatrixXf data = reader.read_raw_segment(1, 3);
        Eigen::MatrixXf expected(2, 2);
        if (orientation == "MULTIPLEXED")
            expected << 2, 4, 3, 5;
        else
            expected << 1, 2, 4, 5;
        MNE_COMPARE(data, Eigen::MatrixXf(expected * 1e-6f));
        MNE_VERIFY(reader.read_raw_segment(2, 2).size() == 0);
        MNE_VERIFY(reader.read_raw_segment(0, 4).size() == 0);
        MNE_VERIFY(reader.read_raw_segment(-1, 1).size() == 0);
        MNE_COMPARE(reader.info().meas_date[0], -1); // no marker file, no date
    }
    // As mne read_raw_brainvision: the first dated New Segment marker decides; the all-zero placeholder means unknown
    {
        const std::filesystem::path vmrk = dir.file_path("zero.vmrk");
        MNE_VERIFY(write_bytes(vmrk, "Brain Vision Data Exchange Marker File, Version 1.0\n[Marker Infos]\n"
                                     "Mk1=New Segment,,1,1,0,00000000000000000000\nMk2=New Segment,,2,1,0,20260101120000000000\n"));
        const std::string header = "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nDataFile=zero.eeg\n"
                                   "MarkerFile=zero.vmrk\nNumberOfChannels=2\n[Binary Infos]\nBinaryFormat=INT_32\n";
        BrainVisionReader reader;
        MNE_VERIFY(reader.open((write(std::string("zero"), header, int32))));
        MNE_COMPARE(reader.markers().size(), std::size_t{2});
        MNE_VERIFY(!reader.markers()[0].date && reader.markers()[1].date);
        MNE_COMPARE(reader.info().meas_date[0], -1);
    }
    // Header encodings as mne read_raw_brainvision: UTF-8 unless "Codepage=ANSI" (cp1252); Latin-1 if not valid UTF-8.
    // mne 1.11 on these bytes: names Fpü, Cä / Fpü, E€; both channels eeg, data [[0, 2e-7], [1e-6, 3e-6]]
    for (const auto& [base, codepage, second, expected] : {std::tuple<std::string, std::string, std::string, std::string>{"latin1", "", "C\xE4", "C\xC3\xA4"},
                                                           {"ansi", "Codepage=ANSI\n", "E\x80", "E\xE2\x82\xAC"}}) {
        const std::filesystem::path vhdr = dir.file_path(base + ".vhdr");
        MNE_VERIFY(write_bytes(vhdr, "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nDataFile=" + base + ".eeg\n" + codepage + "NumberOfChannels=2\nSamplingInterval=1000\n[Binary Infos]\nBinaryFormat=INT_16\n[Channel Infos]\n"
                                                                                                                                                    "Ch1=Fp\xFC,,0.1,\xB5V\nCh2=" +
                                   second + ",,1,\xB5V\n"));
        std::string eeg;
        for (const std::int16_t v : {0, 1, 2, 3}) {
            append_little_endian(eeg, static_cast<std::uint16_t>(v), 2);
        }
        MNE_VERIFY(write_bytes(dir.file_path(base + ".eeg"), eeg));
        BrainVisionReader reader;
        MNE_VERIFY(reader.open(vhdr));
        const mne::Info info = reader.info();
        MNE_COMPARE(info.ch_names, (std::vector<std::string>{"Fp\xC3\xBC", expected}));
        MNE_COMPARE(info.chs[0].kind, FIFFV_EEG_CH);
        MNE_COMPARE(reader.channel_infos()[0].unit, std::string("\xC2\xB5V"));
        Eigen::MatrixXf expectedData(2, 2);
        expectedData << 0.0f, 2e-7f, 1e-6f, 3e-6f;
        MNE_VERIFY2(reader.read_raw_segment(0, 2).isApprox(expectedData), base);
    }
    BrainVisionReader probe;
    MNE_VERIFY(probe.supports_extension(".VHDR") && probe.supports_extension(".ahdr") && !probe.supports_extension(".edf"));
    MNE_COMPARE(probe.format_name(), std::string("BrainVision"));
    MNE_VERIFY(probe.read_raw_segment(0, 1).size() == 0);

    // Headers that cannot describe a recording are refused
    const std::string ok = "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\n";
    const std::vector<std::pair<std::string, std::string>> broken = {
        {"version", "Not a BrainVision header\n[Common Infos]\nDataFile=x.eeg\nNumberOfChannels=1\n"},
        {"nocommon", "Brain Vision Data Exchange Header File Version 1.0\n[Binary Infos]\nBinaryFormat=INT_16\n"},
        {"nodatafile", ok + "NumberOfChannels=1\n"},
        {"nochannels", ok + "DataFile=nochannels.eeg\nNumberOfChannels=0\n"},
        {"missingdata", ok + "DataFile=absent.eeg\nNumberOfChannels=1\n"},
    };
    for (const auto& [base, header] : broken) {
        const std::filesystem::path vhdr = dir.file_path(base + ".vhdr");
        MNE_VERIFY(write_bytes(vhdr, header));
        BrainVisionReader reader;
        MNE_VERIFY2(!reader.open(vhdr), base);
    }
    BrainVisionReader missing;
    MNE_VERIFY(!missing.open(dir.file_path("none.vhdr")));
}

//=============================================================================================================

void TestBids::testWriteSidecarsPerDatatype()
{
    // MEG, EEG and iEEG sidecars carry their own REQUIRED keys (BIDS 1.9; mne-bids writes the same for MEG).
    BIDSRawData data;
    mne::Info& info = data.raw.info;
    info.sfreq = 1000.0f;
    info.linefreq = -1.0f; // unknown
    for (const auto& [name, kind, unit] : {std::tuple{"MEG 001", FIFFV_MEG_CH, FIFF_UNIT_T},
                                           std::tuple{"EEG 001", FIFFV_EEG_CH, FIFF_UNIT_V},
                                           std::tuple{"STI 101", FIFFV_STIM_CH, FIFF_UNIT_NONE}}) {
        mne::ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = kind;
        ch.unit = unit;
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    data.raw.first_samp = 0;
    data.raw.last_samp = 2999;
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    const auto sidecar = [](const BIDSPath& path) {
        return readJsonObject(path.file_path());
    };

    const BIDSPath meg(dir.path(), "01", {}, "rest", "meg", "meg", ".fif");
    MNE_VERIFY(data.write(meg, {}, opts) == meg);
    const mne::JSONObject megJson = sidecar(meg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "DewarPosition", "SoftwareFilters",
                            "DigitizedLandmarks", "DigitizedHeadPoints"}) {
        MNE_VERIFY2(megJson.contains(key), key);
    }
    MNE_COMPARE(megJson.value("PowerLineFrequency").to_std_string(), std::string("n/a"));
    MNE_COMPARE(megJson.value("MEGChannelCount").to_int(), 1);
    MNE_COMPARE(megJson.value("EEGChannelCount").to_int(), 1);
    MNE_COMPARE(megJson.value("TriggerChannelCount").to_int(), 1);
    MNE_VERIFY(!megJson.contains("iEEGReference"));
    MNE_VERIFY(!megJson.contains("ECOGChannelCount"));
    // An EEG channel without a position gives no electrodes.tsv; MEG always has its coordinate system.
    MNE_VERIFY(!meg.electrodes_tsv_path().exists());
    const mne::JSONObject megCoords = sidecar(meg.coordsystem_json_path());
    MNE_COMPARE(megCoords.value("MEGCoordinateSystem").to_std_string(), std::string("Other"));
    MNE_COMPARE(megCoords.value("MEGCoordinateUnits").to_std_string(), std::string("m"));
    MNE_VERIFY(megCoords.contains("MEGCoordinateSystemDescription"));

    // Head digitization alone identifies neither the MEG device nor its coordinate system.
    DigPoint point;
    point.kind = FIFFV_POINT_CARDINAL;
    point.coord_frame = FIFFV_COORD_HEAD;
    info.dig.push_back(point);
    const BIDSPath unknown(dir.path(), "04", {}, "rest", "meg", "meg", ".fif");
    MNE_VERIFY(data.write(unknown, {}, opts) == unknown);
    const auto unknownCoords = sidecar(unknown.coordsystem_json_path());
    MNE_COMPARE(unknownCoords.value("MEGCoordinateSystem").to_std_string(), std::string("Other"));
    MNE_COMPARE(unknownCoords.value("MEGCoordinateUnits").to_std_string(), std::string("m"));
    MNE_VERIFY(unknownCoords.contains("MEGCoordinateSystemDescription"));

    const BIDSPath eeg(dir.path(), "02", {}, "rest", "eeg", "eeg", ".edf");
    info.chs[1].chpos.r0 = Eigen::Vector3f(0.01f, 0.02f, 0.03f);
    MNE_VERIFY(data.write(eeg, {}, opts) == eeg);
    const mne::JSONObject eegJson = sidecar(eeg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "SoftwareFilters", "EEGReference"}) {
        MNE_VERIFY2(eegJson.contains(key), key);
    }
    MNE_VERIFY(!eegJson.contains("iEEGReference"));
    MNE_VERIFY(!eegJson.contains("DewarPosition"));
    MNE_VERIFY(eeg.electrodes_tsv_path().exists());
    MNE_COMPARE(sidecar(eeg.coordsystem_json_path()).value("EEGCoordinateSystem").to_std_string(), std::string("CapTrak"));

    const BIDSPath ieeg(dir.path(), "03", {}, "rest", "ieeg", "ieeg", ".edf");
    MNE_VERIFY(data.write(ieeg, {}, opts) == ieeg);
    const mne::JSONObject ieegJson = sidecar(ieeg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "SoftwareFilters", "iEEGReference"}) {
        MNE_VERIFY2(ieegJson.contains(key), key);
    }
    MNE_VERIFY(sidecar(ieeg.coordsystem_json_path()).contains("iEEGCoordinateSystem"));
}

//=============================================================================================================

void TestBids::testWriteMegCoordinates()
{
    // MNE-BIDS 0.21.0 write_raw_bids on this mixed MEG/EEG FIFF recording (MNE-Python 1.13.2).
    const auto source = dataPath() / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    auto raw = read_raw_fif(source);
    MNE_VERIFY(raw.has_value());
    MNE_VERIFY(!raw->info.dig.empty());
    MNE_COMPARE(raw->info.dig.front().coord_frame, FIFFV_COORD_HEAD);
    BIDSRawData data;
    data.raw = std::move(*raw);
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const BIDSPath meg(dir.path(), "01", {}, "audvis", "meg", "meg", ".fif");
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    MNE_VERIFY(data.write(meg, source, opts) == meg);
    const auto coords = readJsonObject(meg.coordsystem_json_path().file_path());
    MNE_COMPARE(coords.value("MEGCoordinateSystem").to_std_string(), std::string("ElektaNeuromag"));
    MNE_COMPARE(coords.value("MEGCoordinateUnits").to_std_string(), std::string("m"));

    data.coordinateSystem.system = "CTF";
    data.coordinateSystem.units = "cm";
    opts.overwrite = true;
    MNE_VERIFY(data.write(meg, source, opts) == meg);
    const auto explicitCoords = readJsonObject(meg.coordsystem_json_path().file_path());
    MNE_COMPARE(explicitCoords.value("MEGCoordinateSystem").to_std_string(), std::string("CTF"));
    MNE_COMPARE(explicitCoords.value("MEGCoordinateUnits").to_std_string(), std::string("cm"));
}

//=============================================================================================================

void TestBids::testDatasetReadsRecordingsFromSidecars()
{
    // A recording of a planar gradiometer, a magnetometer, a bad EEG channel and a trigger, with two events
    BIDSRawData data;
    mne::Info& info = data.raw.info;
    info.sfreq = 200.0f;
    info.linefreq = 50.0f;
    info.meas_date[0] = 1700000000; // 2023-11-14T22:13:20 UTC
    info.meas_date[1] = 250000;
    for (const auto& [name, kind, unit, coil] : {std::tuple{"MEG 0112", FIFFV_MEG_CH, FIFF_UNIT_T_M, FIFFV_COIL_VV_PLANAR_T1},
                                                 std::tuple{"MEG 0111", FIFFV_MEG_CH, FIFF_UNIT_T, FIFFV_COIL_VV_MAG_T1},
                                                 std::tuple{"MEG 0113", FIFFV_MEG_CH, FIFF_UNIT_T_M, FIFFV_COIL_NONE},
                                                 std::tuple{"EEG 001", FIFFV_EEG_CH, FIFF_UNIT_V, FIFFV_COIL_EEG},
                                                 std::tuple{"STI 014", FIFFV_STIM_CH, FIFF_UNIT_NONE, FIFFV_COIL_NONE}}) {
        mne::ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = kind;
        ch.unit = unit;
        ch.chpos.coil_type = coil;
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    info.bads = {"EEG 001"};
    data.raw.first_samp = 0;
    data.raw.last_samp = 399;
    data.events = {BIDSEvent{0.5f, 0.0f, 100, 1, "auditory"}, BIDSEvent{1.0f, 0.0f, 200, 2, "visual"}};
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    BIDSPath first(dir.path(), "01", "01", "audvis", "meg", "meg", ".fif");
    first.set_run("1");
    BIDSPath run2 = first;
    run2.set_run("2");
    MNE_VERIFY(data.write(first, {}, opts) == first);
    MNE_VERIFY(data.write(run2, {}, opts) == run2);
    // Written again, the run keeps one row in scans.tsv and its subject one in participants.tsv
    opts.overwrite = true;
    MNE_VERIFY(data.write(run2, {}, opts) == run2);
    info.meas_date[0] = 0;
    info.bads.clear();
    data.events.clear();
    const BIDSPath eeg(dir.path(), "02", {}, "rest", "eeg", "eeg", ".edf");
    MNE_VERIFY(data.write(eeg, {}, opts) == eeg);
    // Only the sidecars were written: the data files are empty stand-ins, which reading the sidecars never opens
    for (const BIDSPath& written : {first, run2, eeg}) {
        MNE_VERIFY(mne::write_text_file(written.file_path(), {}).has_value());
    }

    // MEG channels are typed by their coil (a coil mne-bids does not know by its unit), as mne-bids writes them
    const std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(first.channels_tsv_path().file_path());
    MNE_COMPARE(channels.size(), std::size_t{5});
    MNE_COMPARE(channels[0].type, std::string("MEGGRADPLANAR"));
    MNE_COMPARE(channels[0].description, std::string("Planar Gradiometer"));
    MNE_COMPARE(channels[1].type, std::string("MEGMAG"));
    MNE_COMPARE(channels[2].type, std::string("MEGGRADPLANAR"));
    std::vector<std::string> headers;
    const std::vector<BIDSTSVRow> participants = BIDSTSVFile::read_tsv(dir.path() / "participants.tsv", headers);
    MNE_COMPARE(participants.size(), std::size_t{2});
    MNE_COMPARE(headers.front(), std::string("participant_id"));
    MNE_COMPARE(std::string(BIDSTSVFile::value(participants[1], "participant_id")), std::string("sub-02"));
    MNE_COMPARE(std::string(BIDSTSVFile::value(participants[1], "age")), std::string("n/a"));
    const std::vector<BIDSTSVRow> scans = BIDSTSVFile::read_tsv(dir.path() / "sub-01" / "ses-01" / "sub-01_ses-01_scans.tsv", headers);
    MNE_COMPARE(scans.size(), std::size_t{2});
    MNE_COMPARE(std::string(BIDSTSVFile::value(scans[0], "filename")), std::string("meg/sub-01_ses-01_task-audvis_run-01_meg.fif"));
    MNE_COMPARE(std::string(BIDSTSVFile::value(scans[0], "acq_time")), std::string("2023-11-14T22:13:20.250000Z"));
    MNE_COMPARE(std::string(BIDSTSVFile::value(BIDSTSVFile::read_tsv(dir.path() / "sub-02" / "sub-02_scans.tsv", headers).front(), "acq_time")), std::string("n/a"));

    // Derived data and hidden folders are no part of the dataset
    const std::filesystem::path derived = dir.path() / "derivatives" / "pipeline" / "sub-03" / "meg";
    std::filesystem::create_directories(derived);
    MNE_VERIFY(mne::write_text_file(derived / "sub-03_task-audvis_meg.fif", {}).has_value());
    std::filesystem::create_directories(dir.path() / ".cache");
    MNE_VERIFY(mne::write_text_file(dir.path() / ".cache" / "sub-04_task-x_meg.fif", {}).has_value());
    MNE_COMPARE(BIDSPath(dir.path(), {}, {}, {}, "meg", "meg", ".fif").match().size(), std::size_t{2});

    // As mne_bids.get_entity_vals gives them: from every file name, sidecars too
    MNE_COMPARE(BIDSDataset::entity_values(dir.path(), "subject"), (std::vector<std::string>{"01", "02"}));
    MNE_COMPARE(BIDSDataset::entity_values(dir.path(), "session"), std::vector<std::string>{"01"});
    MNE_COMPARE(BIDSDataset::entity_values(dir.path(), "run"), (std::vector<std::string>{"01", "02"}));
    MNE_COMPARE(BIDSDataset::entity_values(dir.path(), "task"), (std::vector<std::string>{"audvis", "rest"}));
    MNE_VERIFY(BIDSDataset::entity_values(dir.path(), "suffix").empty());

    const mne::Expected<BIDSDataset> dataset = BIDSDataset::read(dir.path());
    MNE_VERIFY(dataset.has_value());
    MNE_COMPARE(dataset->root(), dir.path());
    MNE_COMPARE(dataset->participants().size(), std::size_t{2});
    MNE_VERIFY(dataset->participant("02") != nullptr);
    MNE_VERIFY(dataset->participant("03") == nullptr);
    MNE_COMPARE(dataset->description().bidsVersion, std::string("1.9.0"));
    const std::vector<BIDSRecording>& recordings = dataset->recordings();
    MNE_COMPARE(recordings.size(), std::size_t{3});
    const BIDSRecording& meg = recordings[0];
    MNE_COMPARE(meg.path.basename(), std::string("sub-01_ses-01_task-audvis_run-01_meg.fif"));
    MNE_COMPARE(meg.sfreq.value_or(0.0), 200.0);
    MNE_COMPARE(meg.line_freq.value_or(0.0), 50.0);
    MNE_COMPARE(meg.duration.value_or(0.0), 399.0 / 200.0);
    MNE_COMPARE(meg.channel_types, (std::map<std::string, int, std::less<>>{{"eeg", 1}, {"grad", 2}, {"mag", 1}, {"stim", 1}}));
    MNE_COMPARE(meg.channel_count(), 5);
    MNE_COMPARE(meg.bads, std::vector<std::string>{"EEG 001"});
    MNE_COMPARE(meg.events.value_or(-1), 2);
    MNE_VERIFY(meg.digitized.has_value() && !*meg.digitized);
    MNE_COMPARE(meg.acq_time, std::string("2023-11-14T22:13:20.250000Z"));
    // The session's coordsystem.json serves every run
    MNE_COMPARE(meg.coordsystem.filename(), std::filesystem::path("sub-01_ses-01_coordsystem.json"));
    MNE_COMPARE(recordings[1].path.run(), std::string("02"));
    const BIDSRecording& edf = recordings[2];
    MNE_COMPARE(edf.path.datatype(), std::string("eeg"));
    MNE_VERIFY(edf.bads.empty());
    MNE_VERIFY(!edf.events.has_value());
    MNE_VERIFY(edf.acq_time.empty());
    MNE_VERIFY(edf.digitized.has_value() && !*edf.digitized);
    // A sidecar's "n/a" leaves the value unset; a lone data file has none of them
    const BIDSPath lone(dir.path(), "05", {}, "rest", "eeg", "eeg", ".bdf");
    MNE_VERIFY(lone.mkdirs());
    MNE_VERIFY(mne::write_text_file(lone.file_path(), {}).has_value());
    MNE_VERIFY(mne::write_text_file(lone.sidecar_json_path().file_path(), R"({"SamplingFrequency": "n/a", "PowerLineFrequency": "n/a"})").has_value());
    const BIDSRecording alone = BIDSDataset::read_recording(lone);
    MNE_VERIFY(!alone.sfreq && !alone.line_freq && !alone.duration && alone.channel_types.empty() && alone.channels.empty());
    MNE_VERIFY(!alone.sidecar.empty());

    // A file name that is no BIDS name, a folder that is no dataset, and none at all
    MNE_VERIFY(!BIDSPath::from_file(dir.path(), dir.path() / "README").has_value());
    MNE_VERIFY(!BIDSPath::from_file(dir.path(), dir.path() / "notes_draft_meg.fif").has_value());
    MNE_VERIFY(!BIDSPath::from_file(dir.path(), dir.path() / "task-rest_meg.json").has_value());
    MNE_COMPARE(BIDSPath::from_file(dir.path(), dir.path() / "sub-01" / "sub-01_scans.tsv")->datatype(), std::string());
    mne::TemporaryDirectory empty;
    MNE_VERIFY(!BIDSDataset::is_dataset(empty.path()));
    MNE_COMPARE(BIDSDataset::read(empty.path()).error().code, mne::ErrorCode::InvalidArgument);
    MNE_COMPARE(BIDSDataset::read(empty.path() / "missing").error().code, mne::ErrorCode::NotFound);
}

//=============================================================================================================

void TestBids::testWriteFromInfoAndReadRejects()
{
    // Sidecars written from an in-memory recording: one channel of every BIDS type, filters and metadata
    BIDSRawData data;
    mne::Info& info = data.raw.info;
    info.sfreq = 256.0f;
    info.highpass = 0.5f;
    info.lowpass = 100.0f;
    info.linefreq = 60.0f;
    const std::vector<std::pair<std::string, int>> chans = {{"E1", FIFFV_EEG_CH}, {"G1", FIFFV_ECOG_CH}, {"S1", FIFFV_SEEG_CH}, {"D1", FIFFV_DBS_CH}, {"EOG", FIFFV_EOG_CH}, {"ECG", FIFFV_ECG_CH}, {"EMG", FIFFV_EMG_CH}, {"MISC", FIFFV_MISC_CH}, {"RESP", FIFFV_RESP_CH}, {"TRG", FIFFV_STIM_CH}, {"MEG", FIFFV_MEG_CH}, {"ODD", 9999}};
    for (const auto& [name, kind] : chans) {
        mne::ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = kind;
        ch.unit = FIFF_UNIT_V;
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    info.bads = {"EOG"};
    // E1 (1st electrode) from its digitizer point, G1 has a non-finite point and falls back to its position,
    // S1 and D1 have no position at all
    info.chs[1].chpos.r0 = Eigen::Vector3f(0.25f, 0.5f, 0.125f);
    for (const auto& [ident, r] : {std::pair{1, Eigen::Vector3f(0.1f, 0.2f, 0.3f)}, std::pair{2, Eigen::Vector3f(NAN, 0.0f, 0.0f)}}) {
        mne::DigPoint dp;
        dp.kind = FIFFV_POINT_EEG;
        dp.ident = ident;
        dp.coord_frame = FIFFV_COORD_HEAD;
        std::copy(r.data(), r.data() + 3, dp.r);
        info.dig.push_back(dp);
    }
    data.raw.first_samp = 0;
    data.raw.last_samp = 511;
    data.recordingType = "epoched";
    data.taskDescription = "rest";
    data.manufacturer = "Acme";
    data.manufacturerModelName = "A1";
    data.softwareVersions = "1.0";

    mne::TemporaryDirectory dir;
    const BIDSPath path(dir.path(), "05", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    MNE_VERIFY(data.write(path, {}, opts) == path);

    const std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());
    MNE_COMPARE(channels.size(), chans.size());
    const mne::StringList types{"EEG", "ECOG", "SEEG", "DBS", "EOG", "ECG", "EMG", "MISC", "RESP", "TRIG", "MEGMAG", "MISC"};
    for (std::size_t i = 0; i < channels.size(); ++i)
        MNE_COMPARE(channels[i].type, types[i]);
    MNE_COMPARE(channels[0].lowCutoff, std::string("0.5"));
    MNE_COMPARE(channels[0].highCutoff, std::string("100"));
    MNE_COMPARE(channels[4].status, std::string("bad"));

    const std::vector<BIDSElectrode> electrodes = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());
    MNE_COMPARE(electrodes.size(), std::size_t{4});
    MNE_COMPARE(electrodes[0].x, std::string("0.1"));
    MNE_COMPARE(electrodes[1].z, std::string("0.125"));
    MNE_COMPARE(electrodes[2].x, std::string("n/a"));
    MNE_COMPARE(BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path()).system, std::string("CapTrak"));

    const mne::JSONObject json = readJsonObject(path.sidecar_json_path().file_path());
    for (const char* key : {"ECOGChannelCount", "SEEGChannelCount", "DBSChannelCount", "EEGChannelCount", "EOGChannelCount",
                            "ECGChannelCount", "EMGChannelCount", "MiscChannelCount", "TriggerChannelCount"})
        MNE_VERIFY2(json.value(key).to_int() == 1, key);
    MNE_COMPARE(json.value("RecordingDuration").to_double(), 511.0 / 256.0);
    MNE_COMPARE(json.value("RecordingType").to_std_string(), std::string("epoched"));
    MNE_COMPARE(json.value("ManufacturerModelName").to_std_string(), std::string("A1"));
    MNE_COMPARE(json.value("SoftwareVersions").to_std_string(), std::string("1.0"));
    MNE_COMPARE(json.value("PowerLineFrequency").to_double(), 60.0);

    // Reading needs a complete path, an existing raw file of a known format that opens
    MNE_VERIFY(!BIDSRawData::read(BIDSPath({}, "05", "01", "rest", "ieeg", "ieeg", ".vhdr")).is_valid());
    MNE_VERIFY(!BIDSRawData::read(BIDSPath(dir.path(), {}, "01", "rest", "ieeg", "ieeg", ".vhdr")).is_valid());
    MNE_VERIFY(!BIDSRawData::read(BIDSPath(dir.path(), "05", "01", "rest", "ieeg", "ieeg", {})).is_valid());
    MNE_VERIFY(!BIDSRawData::read(path).is_valid());
    const BIDSPath odd(dir.path(), "05", "01", "rest", "ieeg", "ieeg", ".xyz");
    MNE_VERIFY(mne::write_text_file(odd.file_path(), {}).has_value());
    MNE_VERIFY(!BIDSRawData::read(odd).is_valid());
    MNE_VERIFY(mne::write_text_file(path.file_path(), {}).has_value());
    MNE_VERIFY(!BIDSRawData::read(path).is_valid());

    // An EDF stored with an upper-case extension is found from the lower-case path
    const BIDSPath edfSrc(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSPath upper(dir.path(), "06", "01", "rest", "eeg", "eeg", ".EDF");
    MNE_VERIFY(upper.mkdirs());
    MNE_VERIFY(std::filesystem::copy_file(edfSrc.file_path(), upper.file_path()));
    BIDSPath lower = upper;
    lower.set_extension(".edf");
    const BIDSRawData found = BIDSRawData::read(lower);
    MNE_VERIFY(found.is_valid());
    MNE_COMPARE(found.raw.info.nchan, 25);
}

//=============================================================================================================

void TestBids::cleanupTestCase()
{
}

//=============================================================================================================

void TestBids::testPathSettersGetters()
{
    BIDSPath path;
    path.set_root("/tmp/bids");
    path.set_subject("02");
    path.set_session("03");
    path.set_task("motor");
    path.set_acquisition("acq01");
    path.set_run("01");
    path.set_processing("sss");
    path.set_space("MNI");
    path.set_recording("ecog");
    path.set_split("01");
    path.set_description("filtered");
    path.set_datatype("meg");
    path.set_suffix("meg");
    path.set_extension(".fif");

    MNE_COMPARE(path.root(), std::string("/tmp/bids"));
    MNE_COMPARE(path.subject(), std::string("02"));
    MNE_COMPARE(path.session(), std::string("03"));
    MNE_COMPARE(path.task(), std::string("motor"));
    MNE_COMPARE(path.acquisition(), std::string("acq01"));
    MNE_COMPARE(path.run(), std::string("01"));
    MNE_COMPARE(path.processing(), std::string("sss"));
    MNE_COMPARE(path.space(), std::string("MNI"));
    MNE_COMPARE(path.recording(), std::string("ecog"));
    MNE_COMPARE(path.split(), std::string("01"));
    MNE_COMPARE(path.description(), std::string("filtered"));
    MNE_COMPARE(path.datatype(), std::string("meg"));
    MNE_COMPARE(path.suffix(), std::string("meg"));
    MNE_COMPARE(path.extension(), std::string(".fif"));

    // Reference values produced by mne_bids.BIDSPath(...).basename (mne-bids 0.17) with the same entities
    // (space CTF, check=False)
    path.set_space("CTF");
    MNE_COMPARE(path.basename(), std::string("sub-02_ses-03_task-motor_acq-acq01_run-01_proc-sss_space-CTF_recording-ecog_split-01_desc-filtered_meg.fif"));

    // match(): every set entity filters, unset ones match anything, files are found below the root
    mne::TemporaryDirectory dir;
    for (const std::string& file : {std::string("sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-01_ieeg.vhdr"),
                                    std::string("sub-01/ses-01/ieeg/sub-01_ses-01_task-motor_ieeg.vhdr"),
                                    std::string("sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-01_ieeg.eeg"),
                                    std::string("sub-02/ses-01/ieeg/sub-02_ses-01_task-rest_ieeg.vhdr")}) {
        std::error_code fileDirError;
        std::filesystem::create_directories(dir.file_path(file).parent_path(), fileDirError);
        MNE_VERIFY(!fileDirError);
        MNE_VERIFY(write_bytes(dir.file_path(file), {}));
    }
    const auto describe = [](const std::vector<BIDSPath>& paths) {
        std::vector<std::string> out;
        out.reserve(paths.size());
        for (const BIDSPath& p : paths) {
            out.push_back(mne::join({p.subject(), p.session(), p.task(), p.run(), p.datatype(), p.suffix(), p.extension()}, "|"));
        }
        return out;
    };
    // Expected: mne_bids.BIDSPath(root=..., **entities).match()
    MNE_COMPARE(describe(BIDSPath(dir.path(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr").match()),
                std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr"});
    MNE_COMPARE(describe(BIDSPath(dir.path(), "01", "01", {}, "ieeg", "ieeg", ".vhdr").match()),
                (std::vector<std::string>{"01|01|motor||ieeg|ieeg|.vhdr", "01|01|rest|01|ieeg|ieeg|.vhdr"}));
    MNE_COMPARE(describe(BIDSPath(dir.path(), {}, {}, "rest", "ieeg", "ieeg", ".vhdr").match()),
                (std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr", "02|01|rest||ieeg|ieeg|.vhdr"}));

    // Hidden directories (.git, .datalad) are not searched, as in mne_bids
    const std::string hidden = std::string(".git/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-02_ieeg.vhdr");
    std::error_code hiddenDirError;
    std::filesystem::create_directories(dir.file_path(hidden).parent_path(), hiddenDirError);
    MNE_VERIFY(!hiddenDirError);
    MNE_VERIFY(write_bytes(dir.file_path(hidden), {}));
    MNE_COMPARE(describe(BIDSPath(dir.path(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr").match()),
                std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr"});

    // Every entity is parsed back; names without a subject, with a suffix before the last part or
    // without an extension are no BIDS files, and a missing root has none
    const std::string entities = "sub-03/meg/sub-03_task-x_acq-a_run-2_proc-sss_space-CTF_recording-r_split-01_desc-d_meg.fif";
    for (const std::string& file : {entities, std::string("sub-03/meg/task-x_meg.fif"), std::string("sub-03/meg/sub-03_meg_task-x.fif"),
                                    std::string("sub-03/meg/README"), std::string("sub-03/meg/.hidden")}) {
        std::error_code fileDirError;
        std::filesystem::create_directories(dir.file_path(file).parent_path(), fileDirError);
        MNE_VERIFY(!fileDirError);
        MNE_VERIFY(write_bytes(dir.file_path(file), {}));
    }
    BIDSPath third;
    third.set_root(dir.path());
    third.set_subject("03");
    const std::vector<BIDSPath> found = third.match();
    MNE_COMPARE(found.size(), std::size_t{1});
    MNE_COMPARE(found[0].file_path(), dir.file_path(entities));
    third.set_root(dir.file_path("missing"));
    MNE_VERIFY(third.match().empty());
    MNE_COMPARE(BIDSPath().basename(), std::string());
}

//=============================================================================================================

void TestBids::testPathValidation()
{
    MNE_VERIFY(BIDSPath::is_valid_entity_value("abc"));
    MNE_VERIFY(BIDSPath::is_valid_entity_value("abc123"));
    MNE_VERIFY(BIDSPath::is_valid_entity_value("")); // empty is valid per implementation
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("abc-def"));
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("abc_def"));
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("abc/def"));
    // BIDS labels are alphanumeric: anything else breaks the file name or the validator.
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("a b"));
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("a.b"));
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("a+b"));
    MNE_VERIFY(!BIDSPath::is_valid_entity_value("\xC3\xA4")); // UTF-8 a-umlaut
}

//=============================================================================================================

void TestBids::testPathEquality()
{
    BIDSPath a(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSPath b(a); // copy constructor

    MNE_COMPARE(b.root(), a.root());
    MNE_COMPARE(b.subject(), a.subject());
    MNE_COMPARE(b.session(), a.session());
    MNE_COMPARE(b.task(), a.task());
    MNE_COMPARE(b.datatype(), a.datatype());
    MNE_COMPARE(b.suffix(), a.suffix());
    MNE_COMPARE(b.extension(), a.extension());
    MNE_COMPARE(b.basename(), a.basename());
}

//=============================================================================================================

void TestBids::testBidsGlobalBuildInfo()
{
    const char* dt = mne::build_date_time();
    MNE_VERIFY(dt != nullptr);
    const char* h = mne::build_hash();
    MNE_VERIFY(h != nullptr);
    const char* hl = mne::build_hash_long();
    MNE_VERIFY(hl != nullptr);
}

//=============================================================================================================

MNE_TEST_MAIN(TestBids, MNE_TEST(testPathConstruction), MNE_TEST(testPathSidecarDerivation), MNE_TEST(testChannelsReadTsv), MNE_TEST(testChannelsWriteRoundTrip), MNE_TEST(testElectrodesReadTsv), MNE_TEST(testElectrodesWriteRoundTrip), MNE_TEST(testEventsReadTsv), MNE_TEST(testEventsWriteRoundTrip), MNE_TEST(testCoordinateSystemReadJson), MNE_TEST(testCoordinateSystemWriteRoundTrip), MNE_TEST(testDatasetDescriptionRead), MNE_TEST(testDatasetDescriptionWriteRoundTrip), MNE_TEST(testSidecarsReportUnreadableFiles), MNE_TEST(testReadBrainVision), MNE_TEST(testReadEdf), MNE_TEST(testWriteRoundTrip), MNE_TEST(testBrainVisionReaderMatchesPython), MNE_TEST(testBrainVisionReaderVariants), MNE_TEST(testWriteFromInfoAndReadRejects), MNE_TEST(testWriteSidecarsPerDatatype), MNE_TEST(testWriteMegCoordinates), MNE_TEST(testDatasetReadsRecordingsFromSidecars), MNE_TEST(testPathSettersGetters), MNE_TEST(testPathValidation), MNE_TEST(testPathEquality), MNE_TEST(testBidsGlobalBuildInfo))
