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

#include <mne/base/base_global.h>
#include <mne/base/log.h>
#include "../common/scoped_log_capture.h"
#include <mne/io/bids/bids_path.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/io/bids/bids_channel.h>
#include <mne/io/bids/bids_electrode.h>
#include <mne/io/bids/bids_event.h>
#include <mne/io/bids/bids_coordinate_system.h>
#include <mne/io/bids/bids_dataset_description.h>
#include <mne/io/bids/bids_raw_data.h>
#include <mne/io/bids/bids_tsv_file.h>
#include <mne/io/io_global.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/edf/edf_reader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <tuple>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

QString qpath(const std::filesystem::path& path)
{
    return QString::fromStdString(mne::utf8_from_path(path));
}

std::filesystem::path stdpath(const QString& path)
{
    return mne::path_from_utf8(path.toStdString());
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
class TestBids : public QObject
{
    Q_OBJECT

public:
    TestBids() = default;

private:
    std::filesystem::path bidsRoot() const; /**< Path to BIDS test fixtures. */
    std::filesystem::path dataPath() const; /**< Base path for mne-cpp-test-data. */

private slots:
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
    QVERIFY2(std::filesystem::is_directory(bidsRoot()),
             qPrintable(QString::fromStdString("BIDS test fixture directory not found: " + mne::utf8_from_path(bidsRoot()))));
    QVERIFY(std::filesystem::exists(bidsRoot() / "dataset_description.json"));
}

//=============================================================================================================
// BIDSPath tests
//=============================================================================================================

void TestBids::testPathConstruction()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    QCOMPARE(path.root(), bidsRoot());
    QCOMPARE(path.subject(), std::string("01"));
    QCOMPARE(path.session(), std::string("01"));
    QCOMPARE(path.task(), std::string("rest"));
    QCOMPARE(path.datatype(), std::string("ieeg"));
    QCOMPARE(path.suffix(), std::string("ieeg"));
    QCOMPARE(path.extension(), std::string(".vhdr"));

    // basename: sub-01_ses-01_task-rest_ieeg.vhdr
    QCOMPARE(path.basename(), std::string("sub-01_ses-01_task-rest_ieeg.vhdr"));

    // filePath should exist on disk
    QVERIFY2(path.exists(),
             qPrintable(QString::fromStdString("Expected file not found: " + mne::utf8_from_path(path.file_path()))));
}

void TestBids::testPathSidecarDerivation()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    BIDSPath chPath = path.channels_tsv_path();
    QVERIFY(chPath.basename().ends_with("_channels.tsv"));
    QVERIFY(chPath.exists());

    BIDSPath elPath = path.electrodes_tsv_path();
    QVERIFY(elPath.basename().ends_with("_electrodes.tsv"));
    QVERIFY(elPath.exists());

    BIDSPath evPath = path.events_tsv_path();
    QVERIFY(evPath.basename().ends_with("_events.tsv"));
    QVERIFY(evPath.exists());

    BIDSPath csPath = path.coordsystem_json_path();
    QVERIFY(csPath.basename().ends_with("_coordsystem.json"));
    QVERIFY(csPath.exists());

    BIDSPath sjPath = path.sidecar_json_path();
    QVERIFY(sjPath.basename().ends_with("_ieeg.json"));
    QVERIFY(sjPath.exists());
}

//=============================================================================================================
// channels.tsv tests
//=============================================================================================================

void TestBids::testChannelsReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());

    // BrainVision test.vhdr has 32 channels
    QCOMPARE(channels.size(), std::size_t{32});

    // First channel
    QCOMPARE(channels[0].name, std::string("FP1"));
    QCOMPARE(channels[0].type, std::string("EEG"));
    QCOMPARE(channels[0].status, std::string("good"));

    // P4 (index 7) is marked bad in the fixture
    QCOMPARE(channels[7].name, std::string("P4"));
    QCOMPARE(channels[7].status, std::string("bad"));

    // Last channel
    QCOMPARE(channels[31].name, std::string("ReRef"));

    // Sampling frequency
    QCOMPARE(channels[0].samplingFreq, std::string("1000"));
}

void TestBids::testChannelsWriteRoundTrip()
{
    // Read original
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSChannel> original = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());

    // Write to temp
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path tmpPath = stdpath(tmpDir.path()) / "channels.tsv";
    QVERIFY(BIDSChannel::write_tsv(tmpPath, original));

    // Read back
    std::vector<BIDSChannel> roundTripped = BIDSChannel::read_tsv(tmpPath);
    QCOMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        QCOMPARE(roundTripped[i].name, original[i].name);
        QCOMPARE(roundTripped[i].type, original[i].type);
        QCOMPARE(roundTripped[i].units, original[i].units);
        QCOMPARE(roundTripped[i].status, original[i].status);
    }
}

//=============================================================================================================
// electrodes.tsv tests
//=============================================================================================================

void TestBids::testElectrodesReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSElectrode> electrodes = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());

    QCOMPARE(electrodes.size(), std::size_t{10});

    // First electrode
    QCOMPARE(electrodes[0].name, std::string("FP1"));
    QVERIFY(!electrodes[0].x.empty());
    QVERIFY(electrodes[0].x != "n/a");

    // Check a known position
    float x = static_cast<float>(*mne::to_double(electrodes[0].x));
    QVERIFY(std::abs(x - (-0.0254f)) < 0.001f);

    // As digitizer points: n/a positions are skipped; without a transform the frame is unknown,
    // with one the points are moved into its target frame
    electrodes[1].y = "n/a";
    const mne::DigPointSet plain = BIDSElectrode::to_fiff_dig_points(electrodes);
    QCOMPARE(plain.size(), std::size_t{9});
    QCOMPARE(plain[1].ident, 2);
    QCOMPARE(plain[0].kind, FIFFV_POINT_EEG);
    QCOMPARE(plain[0].coord_frame, FIFFV_COORD_UNKNOWN);
    QCOMPARE(plain[0].r[0], x);
    mne::Transform shift;
    shift.from = FIFFV_COORD_MRI;
    shift.to = FIFFV_COORD_HEAD;
    shift.trans(0, 3) = 0.5f;
    const mne::DigPointSet moved = BIDSElectrode::to_fiff_dig_points(electrodes, shift);
    QCOMPARE(moved[0].coord_frame, FIFFV_COORD_HEAD);
    QCOMPARE(moved[0].r[0], x + 0.5f);
}

void TestBids::testElectrodesWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSElectrode> original = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());
    QVERIFY(original.size() > 1 && original[0].group.empty());
    original[0].group = "GridA";
    original[0].dimension = "[4x8]";

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path tmpPath = stdpath(tmpDir.path()) / "electrodes.tsv";
    QVERIFY(BIDSElectrode::write_tsv(tmpPath, original));

    std::vector<BIDSElectrode> roundTripped = BIDSElectrode::read_tsv(tmpPath);
    QCOMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        QCOMPARE(roundTripped[i].name, original[i].name);
        QCOMPARE(roundTripped[i].x, original[i].x);
        QCOMPARE(roundTripped[i].y, original[i].y);
        QCOMPARE(roundTripped[i].z, original[i].z);
        QCOMPARE(roundTripped[i].group, original[i].group);
        QCOMPARE(roundTripped[i].dimension, original[i].dimension);
    }
}

//=============================================================================================================
// events.tsv tests
//=============================================================================================================

void TestBids::testEventsReadTsv()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSEvent> events = BIDSEvent::read_tsv(path.events_tsv_path().file_path());

    QCOMPARE(events.size(), std::size_t{4});

    // First event
    QCOMPARE(events[0].onset, 0.0f);
    QCOMPARE(events[0].sample, 0);
    QCOMPARE(events[0].value, 1);
    QCOMPARE(events[0].trialType, std::string("stimulus"));

    // Second event at 1.5 s
    QVERIFY(std::abs(events[1].onset - 1.5f) < 0.001f);
    QCOMPARE(events[1].sample, 1500);
    QCOMPARE(events[1].trialType, std::string("response"));
}

void TestBids::testEventsWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    std::vector<BIDSEvent> original = BIDSEvent::read_tsv(path.events_tsv_path().file_path());

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path tmpPath = stdpath(tmpDir.path()) / "events.tsv";
    QVERIFY(BIDSEvent::write_tsv(tmpPath, original));

    std::vector<BIDSEvent> roundTripped = BIDSEvent::read_tsv(tmpPath);
    QCOMPARE(roundTripped.size(), original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        QVERIFY(std::abs(roundTripped[i].onset - original[i].onset) < 0.001f);
        QCOMPARE(roundTripped[i].sample, original[i].sample);
        QCOMPARE(roundTripped[i].value, original[i].value);
        QCOMPARE(roundTripped[i].trialType, original[i].trialType);
    }
}

//=============================================================================================================
// coordsystem.json tests
//=============================================================================================================

void TestBids::testCoordinateSystemReadJson()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSCoordinateSystem cs = BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path());

    QCOMPARE(cs.system, std::string("ACPC"));
    QCOMPARE(cs.units, std::string("m"));
}

void TestBids::testCoordinateSystemWriteRoundTrip()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSCoordinateSystem original = BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path());

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path tmpPath = stdpath(tmpDir.path()) / "coordsystem.json";
    QVERIFY(BIDSCoordinateSystem::write_json(tmpPath, original));

    BIDSCoordinateSystem roundTripped = BIDSCoordinateSystem::read_json(tmpPath);
    QCOMPARE(roundTripped.system, original.system);
    QCOMPARE(roundTripped.units, original.units);
}

//=============================================================================================================
// dataset_description.json tests
//=============================================================================================================

void TestBids::testDatasetDescriptionRead()
{
    BIDSDatasetDescription desc = BIDSDatasetDescription::read(bidsRoot() / "dataset_description.json");

    QCOMPARE(desc.name, std::string("MNE-CPP Test Dataset"));
    QCOMPARE(desc.bidsVersion, std::string("1.9.0"));
    QCOMPARE(desc.datasetType, std::string("raw"));
    QCOMPARE(desc.license, std::string("CC0"));
}

void TestBids::testDatasetDescriptionWriteRoundTrip()
{
    BIDSDatasetDescription original = BIDSDatasetDescription::read(bidsRoot() / "dataset_description.json");

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path tmpPath = stdpath(tmpDir.path()) / "dataset_description.json";
    QVERIFY(BIDSDatasetDescription::write(tmpPath, original));

    BIDSDatasetDescription roundTripped = BIDSDatasetDescription::read(tmpPath);
    QCOMPARE(roundTripped.name, original.name);
    QCOMPARE(roundTripped.bidsVersion, original.bidsVersion);
    QCOMPARE(roundTripped.datasetType, original.datasetType);
    QCOMPARE(roundTripped.license, original.license);
}

//=============================================================================================================

void TestBids::testSidecarsReportUnreadableFiles()
{
    // A missing or malformed sidecar gives empty values and a warning naming the file; a sidecar that cannot be
    // written gives false
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const std::filesystem::path dir = stdpath(tmpDir.path());
    const std::filesystem::path missing = dir / "missing.json";
    const std::filesystem::path malformed = dir / "malformed.json";
    QVERIFY(mne::write_text_file(malformed, "{\"Name\": "));
    const std::filesystem::path unwritable = dir / "no_such_dir" / "out.json";

    {
        ScopedLogCapture capture;
        QVERIFY(BIDSDatasetDescription::read(missing).name.empty());
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        QVERIFY(BIDSDatasetDescription::read(malformed).name.empty());
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "Parse error"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        BIDSDatasetDescription desc;
        desc.name = "x";
        desc.bidsVersion = "1.9.0";
        QVERIFY(!BIDSDatasetDescription::write(unwritable, desc));
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "for writing"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        QVERIFY(BIDSCoordinateSystem::read_json(missing).system.empty());
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        QVERIFY(BIDSCoordinateSystem::read_json(malformed).system.empty());
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "Parse error"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        QVERIFY(!BIDSCoordinateSystem::write_json(unwritable, BIDSCoordinateSystem{}));
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "for writing"), capture.dump().c_str());
    }
    {
        ScopedLogCapture capture;
        std::vector<std::string> headers{"stale"};
        QVERIFY(BIDSTSVFile::read_tsv(dir / "missing.tsv", headers).empty());
        QVERIFY(headers.empty());
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot open"), capture.dump().c_str());
    }
}

//=============================================================================================================
// BIDSRawData::read — BrainVision (sub-01)
//=============================================================================================================

void TestBids::testReadBrainVision()
{
    BIDSPath path(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSRawData data = BIDSRawData::read(path);

    QVERIFY2(data.is_valid(), "BIDSRawData::read failed for BrainVision file");

    // Channel count: 32 channels from BrainVision test.vhdr
    QCOMPARE(data.raw.info.nchan, 32);

    // Sampling frequency: SamplingInterval=1000 µs → 1000 Hz
    QVERIFY(std::abs(data.raw.info.sfreq - 1000.0f) < 1.0f);

    // Bad channels: P4 marked bad in channels.tsv
    QVERIFY(std::ranges::contains(data.raw.info.bads, "P4"));
    QCOMPARE(data.raw.info.bads.size(), 1);

    // mne.io.read_raw_brainvision: meas_date 2013-11-13 16:14:03.794232 UTC from the New Segment marker
    QCOMPARE(data.raw.info.meas_date[0], 1384359243);
    QCOMPARE(data.raw.info.meas_date[1], 794232);

    // Reference values produced by mne_bids.read_raw_bids(BIDSPath(...)) (mne-bids 0.17, mne 1.11): 32 channels,
    // 1000 Hz, bads ['P4'], annotations stimulus, response, stimulus, feedback.
    QCOMPARE(data.events.size(), std::size_t{4});
    const QStringList trialTypes{"stimulus", "response", "stimulus", "feedback"};
    for (int k = 0; k < 4; ++k) {
        QCOMPARE(data.events[k].trialType, trialTypes[k]);
    }

    // Event ID map
    QVERIFY(data.eventIdMap.contains("stimulus"));
    QVERIFY(data.eventIdMap.contains("response"));

    // Electrodes
    QCOMPARE(data.electrodes.size(), std::size_t{10});
    QCOMPARE(data.electrodes[0].name, std::string("FP1"));

    // Coordinate system
    QCOMPARE(data.coordinateSystem.system, std::string("ACPC"));
    QCOMPARE(data.coordinateSystem.units, std::string("m"));

    // Digitization points loaded
    QVERIFY(data.raw.info.dig.size() >= 10);

    // Sidecar metadata
    QCOMPARE(data.ieegReference, std::string("Cz"));
    QCOMPARE(data.manufacturer, std::string("BrainProducts"));
    QCOMPARE(data.recordingType, std::string("continuous"));

    // Line frequency from sidecar
    QVERIFY(std::abs(data.raw.info.linefreq - 50.0f) < 0.1f);

    // Reader should be alive
    QVERIFY(data.reader != nullptr);
}

//=============================================================================================================
// BIDSRawData::read — EDF (sub-02)
//=============================================================================================================

void TestBids::testReadEdf()
{
    BIDSPath path(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSRawData data = BIDSRawData::read(path);

    QVERIFY2(data.is_valid(), "BIDSRawData::read failed for EDF file");

    // Channel count: 25 channels in the EDF
    QCOMPARE(data.raw.info.nchan, 25);

    // Sampling frequency: 128 Hz
    QVERIFY(std::abs(data.raw.info.sfreq - 128.0f) < 1.0f);

    // Bad channels: EEG O1 marked bad in channels.tsv (EDF uses full label)
    QVERIFY(std::ranges::contains(data.raw.info.bads, "EEG O1"));

    // As mne_bids.read_raw_bids: 25 channels, 128 Hz, bads ['EEG O1'], annotations start, stimulus, response
    QCOMPARE(data.events.size(), std::size_t{3});
    QCOMPARE(data.events[0].trialType, std::string("start"));
    QCOMPARE(data.events[1].trialType, std::string("stimulus"));

    // Reader should be alive
    QVERIFY(data.reader != nullptr);

    // Reference values produced by mne.io.read_raw_edf(...).get_data() (mne 1.11); mne.io.read_raw dispatches
    // to the same reader and returns identical samples, as BIDSRawData::create_reader does by extension.
    QCOMPARE(data.reader->sample_count(), 1228L);
    // mne.io.read_raw_edf: meas_date 2015-06-02 10:41:57 UTC
    QCOMPARE(data.raw.info.meas_date[0], 1433241717);
    QCOMPARE(data.raw.info.meas_date[1], 0);
    QCOMPARE(data.raw.first_samp, 0);
    QCOMPARE(data.raw.last_samp, 1227); // mne raw.last_samp is inclusive
    const Eigen::MatrixXd samples = data.reader->read_raw_segment(0, 1228).cast<double>();
    QCOMPARE(samples.rows(), Eigen::Index(25));
    QVERIFY(std::abs(samples(0, 0) - 0.175940656291) < 1e-7);
    QVERIFY(std::abs(samples(5, 101) - 0.175486234485) < 1e-7);
    QVERIFY(std::abs(samples.row(1).cwiseAbs().sum() - 267.274902297948) < 1e-3);

    // Each channel is scaled from its own physical dimension (uV, mV, V), like mne read_raw_edf
    QTemporaryDir dir;
    const auto field = [](const QString& s, int width) {
        return s.leftJustified(width, QLatin1Char(' '), true).toLatin1();
    };
    // One data record of 4 samples for 3 signals
    const auto header = [&field](const QByteArray& version, const QString& reserved, const QStringList& labels, const QStringList& dims,
                                 const QStringList& physMin, const QStringList& physMax, const QString& digMin, const QString& digMax) {
        QByteArray bytes = version + field("X X X X", 80) + field("Startdate 01-JAN-2026 X X X", 80) + field("01.01.26", 8) + field("12.00.00", 8) + field("1024", 8) + field(reserved, 44) + field("1", 8) + field("1", 8) + field("3", 4);
        // Per-signal fields: label, transducer, dimension, physical min/max, digital min/max, prefilter, samples/record, reserved
        const QList<std::pair<QStringList, int>> columns{{labels, 16}, {QStringList(3), 80}, {dims, 8}, {physMin, 8}, {physMax, 8}, {QStringList(3, digMin), 8}, {QStringList(3, digMax), 8}, {QStringList(3), 80}, {QStringList(3, "4"), 8}, {QStringList(3), 32}};
        for (const auto& [column, width] : columns) {
            for (const QString& value : column) {
                bytes += field(value, width);
            }
        }
        return bytes;
    };
    const QStringList labels{QStringLiteral("EEG Cz"), QStringLiteral("EEG Pz"), QStringLiteral("Temp")};
    QByteArray edfBytes = header(field("0", 8), QString(), labels, {"uV", "mV", "V"}, {"-500.0", "-2.0", "-1.0"}, {"500.0", "2.0", "1.0"}, "-32768", "32767");
    QVERIFY(edfBytes.size() == 1024);
    for (const qint16 value : {-32768, -1000, 0, 32767, 100, 200, -300, 400, -16384, 0, 16384, 32767}) {
        edfBytes.append(char(value & 0xff)).append(char((value >> 8) & 0xff));
    }
    QFile mixed(dir.filePath(QStringLiteral("mixed.edf")));
    QVERIFY(mixed.open(QIODevice::WriteOnly));
    mixed.write(edfBytes);
    mixed.close();
    EDFReader mixedReader;
    QVERIFY(mixedReader.open(stdpath(mixed.fileName())));
    const Eigen::MatrixXd mixedData = mixedReader.read_raw_segment(0, 4).cast<double>();
    Eigen::MatrixXd expected(3, 4);
    expected << -5e-4, -1.525139238575e-05, 7.629510948334e-09, 5e-4,
        6.134126802472e-06, 1.223773556115e-05, -1.828030823224e-05, 2.444495307851e-05,
        -4.999923704891e-01, 1.525902189670e-05, 5.000228885328e-01, 1.0;
    for (int k = 0; k < 3; ++k) {
        QVERIFY2((mixedData.row(k) - expected.row(k)).cwiseAbs().maxCoeff() < 1e-4 * expected.row(k).cwiseAbs().maxCoeff(), qPrintable(labels[k])); // float32 reader
    }

    // Like mne read_raw_edf: unrecognised labels are EEG; "Status" is an unscaled stim channel
    EDFReader reduced;
    QVERIFY(reduced.open(dataPath() / "EEG/test_reduced.edf"));
    const mne::Info reducedInfo = reduced.info();
    const int a4 = mne::index_of(reducedInfo.ch_names, "A4");
    const int status = mne::index_of(reducedInfo.ch_names, "Status");
    QVERIFY(a4 < 0 && status >= 0); // A4 is sampled below the highest rate
    const int a10 = mne::index_of(reducedInfo.ch_names, "A10");
    QCOMPARE(reducedInfo.chs[a10].kind, FIFFV_EEG_CH);
    QCOMPARE(reducedInfo.chs[a10].unit, FIFF_UNIT_V);
    QCOMPARE(reducedInfo.chs[status].kind, FIFFV_STIM_CH);
    QCOMPARE(reducedInfo.chs[status].unit, FIFF_UNIT_NONE);
    // mne.io.read_raw_edf: meas_date 2014-04-29 22:19:44 UTC
    QCOMPARE(reducedInfo.meas_date[0], 1398809984);

    // Like mne read_raw_edf: the EDF+ "Startdate dd-MMM-yyyy" recording field wins over the two-digit header
    // date, which otherwise maps years 85-99 to 1985-1999 and 00-84 to 2000-2084
    QCOMPARE(mixedReader.info().meas_date[0], 1767268800); // 2026-01-01 12:00:00 UTC
    for (const auto& [date, seconds] : {std::pair<QByteArray, int>{"31.12.99", 946684799}, {"01.01.26", 1767268800}}) {
        QByteArray plain = edfBytes;
        plain.replace(88, 80, field(QStringLiteral("X"), 80));
        plain.replace(168, 16, date + (seconds == 946684799 ? "23.59.59" : "12.00.00"));
        QFile plainFile(dir.filePath(QStringLiteral("plain.edf")));
        QVERIFY(plainFile.open(QIODevice::WriteOnly));
        plainFile.write(plain);
        plainFile.close();
        EDFReader plainReader;
        QVERIFY(plainReader.open(stdpath(plainFile.fileName())));
        QCOMPARE(plainReader.info().meas_date[0], seconds);
        QCOMPARE(plainReader.info().meas_date[1], 0);
    }
    const Eigen::MatrixXf reducedData = reduced.read_raw_segment(0, 2);
    QCOMPARE(reducedData(status, 0), 4352.0f);
    QCOMPARE(reducedData(status, 1), 0.0f);

    // BDF stores 24-bit samples; the Status channel keeps the low 17 bits of the raw value. Reference values
    // produced by mne.io.read_raw_bdf(synth.bdf).get_data() (mne 1.11) on the same bytes.
    QByteArray bdfBytes = header(QByteArray("\xff") + field("BIOSEMI", 7), QStringLiteral("24BIT"), {"EEG Cz", "EXG1", "Status"},
                                 {"uV", "mV", "Boolean"}, {"-262144", "-262", "-8388608"}, {"262143", "262", "8388607"}, "-8388608", "8388607");
    for (const qint32 value : {-8388608, -1000, 0, 8388607, 100, -200, 300, -400, 0, -65531, 65539, 8388607}) {
        bdfBytes.append(char(value & 0xff)).append(char((value >> 8) & 0xff)).append(char((value >> 16) & 0xff));
    }
    QFile bdf(dir.filePath(QStringLiteral("synth.bdf")));
    QVERIFY(bdf.open(QIODevice::WriteOnly));
    bdf.write(bdfBytes);
    bdf.close();
    EDFReader bdfReader;
    QVERIFY(bdfReader.open(stdpath(bdf.fileName())));
    QCOMPARE(bdfReader.sample_count(), 4L);
    QCOMPARE(bdfReader.info().chs[2].kind, FIFFV_STIM_CH);
    const Eigen::MatrixXd bdfData = bdfReader.read_raw_segment(0, 4).cast<double>();
    Eigen::MatrixXd bdfExpected(3, 4);
    bdfExpected << -0.262144, -3.1734317286867926e-05, -4.843750288709998e-07, 0.262143,
        3.1388999902333236e-06, -6.2309507269447055e-06, 9.385467135018676e-06, -1.2477517871730058e-05,
        0.0, 65541.0, 65539.0, 131071.0;
    for (int k = 0; k < 3; ++k) {
        QVERIFY2((bdfData.row(k) - bdfExpected.row(k)).cwiseAbs().maxCoeff() < 1e-6 * bdfExpected.row(k).cwiseAbs().maxCoeff(), qPrintable(QString::number(k)));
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
    QVERIFY(original.is_valid());

    // Write to a temporary BIDS directory
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    BIDSPath dstPath(stdpath(tmpDir.path()), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");

    BIDSRawData::WriteOptions opts;
    opts.overwrite = true;
    opts.copyData = true;
    opts.datasetName = "TestRoundTrip";

    BIDSPath written = original.write(dstPath, srcPath.file_path(), opts);
    // A failed write returns BIDSPath(), whose filePath() is "." and therefore never empty
    QVERIFY(written == dstPath);
    QVERIFY(written.exists());

    // Verify sidecar files were created
    QVERIFY(dstPath.channels_tsv_path().exists());
    QVERIFY(dstPath.events_tsv_path().exists());
    QVERIFY(dstPath.sidecar_json_path().exists());

    // Read back from the written location
    BIDSRawData readBack = BIDSRawData::read(dstPath);
    QVERIFY2(readBack.is_valid(), "Failed to read back written BIDS dataset");

    // Verify round-trip fidelity
    QCOMPARE(readBack.raw.info.nchan, original.raw.info.nchan);
    QVERIFY(std::abs(readBack.raw.info.sfreq - original.raw.info.sfreq) < 1.0f);
    QCOMPARE(readBack.events.size(), original.events.size());
    QCOMPARE(readBack.raw.info.bads.size(), original.raw.info.bads.size());

    // Electrode positions stay attached to their names (Cz is the 17th channel but the 9th electrode)
    for (const BIDSElectrode& before : original.electrodes) {
        auto after = std::find_if(readBack.electrodes.cbegin(), readBack.electrodes.cend(),
                                  [&](const BIDSElectrode& e) { return e.name == before.name; });
        QVERIFY2(after != readBack.electrodes.cend() && std::abs(*mne::to_double(after->z) - *mne::to_double(before.z)) < 1e-6, before.name.c_str());
    }

    // Without overwrite, existing sidecars are left alone and the write is refused
    BIDSRawData::WriteOptions keep;
    keep.copyData = false;
    QVERIFY(original.write(dstPath, {}, keep) == BIDSPath());

    // Incomplete paths and an empty recording are refused before anything is written
    QTemporaryDir refusedDir;
    BIDSRawData empty;
    QVERIFY(empty.write(BIDSPath(stdpath(refusedDir.path()), "01", "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    QVERIFY(original.write(BIDSPath({}, "01", "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    QVERIFY(original.write(BIDSPath(stdpath(refusedDir.path()), {}, "01", "rest", "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    QVERIFY(original.write(BIDSPath(stdpath(refusedDir.path()), "01", "01", {}, "ieeg", "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    QVERIFY(original.write(BIDSPath(stdpath(refusedDir.path()), "01", "01", "rest", {}, "ieeg", ".vhdr"), {}, opts) == BIDSPath());
    QVERIFY(QDir(refusedDir.path()).isEmpty());

    // EDF: copied as a single file; events without a trial type get theirs from the event id map
    BIDSPath edfSrc(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSRawData edf = BIDSRawData::read(edfSrc);
    QVERIFY(edf.is_valid());
    edf.events[1].trialType.clear();
    edf.eventIdMap.insert_or_assign("visual", edf.events[1].value);
    BIDSPath edfDst(stdpath(tmpDir.path()), "02", "01", "rest", "eeg", "eeg", ".edf");
    QVERIFY(edf.write(edfDst, edfSrc.file_path(), opts) == edfDst);
    QCOMPARE(std::filesystem::file_size(edfDst.file_path()), std::filesystem::file_size(edfSrc.file_path()));
    // mne-bids writes raw.times[-1]: 1227 / 128 Hz
    QCOMPARE(readJsonObject(edfDst.sidecar_json_path().file_path()).value("RecordingDuration").to_double(), 9.5859375);
    BIDSRawData edfBack = BIDSRawData::read(edfDst);
    QVERIFY(edfBack.is_valid());
    QCOMPARE(edfBack.raw.info.nchan, 25);
    QCOMPARE(edfBack.events.size(), std::size_t{3});
    QCOMPARE(edfBack.events[1].trialType, std::string("visual"));
    QCOMPARE(edfBack.events[2].trialType, std::string("response"));
    QVERIFY(std::ranges::contains(edfBack.raw.info.bads, "EEG O1"));

    // channels.tsv units other than volts, as mne_bids.read_raw_bids: known ones set the unit, unknown ones keep it
    QFile channelsTsv(qpath(edfDst.channels_tsv_path().file_path()));
    QVERIFY(channelsTsv.open(QIODevice::ReadOnly));
    QStringList rows = QString::fromUtf8(channelsTsv.readAll()).split('\n');
    channelsTsv.close();
    const QStringList newUnits{"oC", "S", "foo"};
    for (qsizetype i = 0; i < newUnits.size(); ++i) {
        QStringList cols = rows[i + 1].split('\t');
        cols[2] = newUnits[i];
        rows[i + 1] = cols.join('\t');
    }
    QVERIFY(channelsTsv.open(QIODevice::WriteOnly | QIODevice::Truncate));
    channelsTsv.write(rows.join('\n').toUtf8());
    channelsTsv.close();
    BIDSRawData units = BIDSRawData::read(edfDst);
    QVERIFY(units.is_valid());
    QCOMPARE(units.raw.info.chs[0].unit, FIFF_UNIT_CEL);
    QCOMPARE(units.raw.info.chs[1].unit, FIFF_UNIT_MHO);
    QCOMPARE(units.raw.info.chs[2].unit, FIFF_UNIT_V);

    // ... and are written back under their BIDS names
    BIDSPath unitsDst(stdpath(tmpDir.path()), "03", "01", "rest", "eeg", "eeg", ".edf");
    QVERIFY(units.write(unitsDst, edfDst.file_path(), opts) == unitsDst);
    QFile unitsTsv(qpath(unitsDst.channels_tsv_path().file_path()));
    QVERIFY(unitsTsv.open(QIODevice::ReadOnly));
    const QStringList writtenRows = QString::fromUtf8(unitsTsv.readAll()).split('\n');
    QCOMPARE(writtenRows[1].split('\t')[2], QStringLiteral("oC"));
    QCOMPARE(writtenRows[2].split('\t')[2], QStringLiteral("S"));
    QCOMPARE(writtenRows[3].split('\t')[2], QStringLiteral("V")); // the unknown unit left the samples' SI unit
}

//=============================================================================================================

void TestBids::testBrainVisionReaderMatchesPython()
{
    // Six channels, four samples; raw values -7 .. 16 channel by channel. Units cover voltage (EEG), a unit
    // MNE-Python scales by 1 (ARU), micro-Siemens and a channel with neither resolution nor unit.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList channels{QStringLiteral("Fp1,,0.1,\u00B5V"), QStringLiteral("Cz,,0.5,mV"), QStringLiteral("Resp,,2,ARU"),
                               QStringLiteral("GSR,,0.25,\u00B5S"), QStringLiteral("Bare,,,"), QStringLiteral("A\\1B,,1,\u00B5V")};
    const auto write = [&](const QString& base, const QString& format, const QString& orientation) {
        QFile vhdr(dir.filePath(base + ".vhdr"));
        QVERIFY(vhdr.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&vhdr);
        out << "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nCodepage=UTF-8\n"
            << "DataFile=" << base << ".eeg\nMarkerFile=" << base << ".vmrk\nDataFormat=BINARY\n"
            << "DataOrientation=" << orientation << "\nNumberOfChannels=6\nSamplingInterval=2000\n"
            << "[Binary Infos]\nBinaryFormat=" << format << "\n[Channel Infos]\n";
        for (qsizetype k = 0; k < channels.size(); ++k) {
            out << "Ch" << (k + 1) << "=" << channels[k] << "\n";
        }
        vhdr.close();
        QByteArray data;
        QDataStream bin(&data, QIODevice::WriteOnly);
        bin.setByteOrder(QDataStream::LittleEndian);
        bin.setFloatingPointPrecision(QDataStream::SinglePrecision);
        for (int outer = 0; outer < (orientation == "VECTORIZED" ? 6 : 4); ++outer) {
            for (int inner = 0; inner < (orientation == "VECTORIZED" ? 4 : 6); ++inner) {
                const int value = (orientation == "VECTORIZED" ? outer * 4 + inner : inner * 4 + outer) - 7;
                if (format == "INT_16") {
                    bin << qint16(value);
                } else {
                    bin << float(value * 1.5f);
                }
            }
        }
        QFile eeg(dir.filePath(base + ".eeg"));
        QVERIFY(eeg.open(QIODevice::WriteOnly));
        eeg.write(data);
        eeg.close();
        QFile vmrk(dir.filePath(base + ".vmrk"));
        QVERIFY(vmrk.open(QIODevice::WriteOnly | QIODevice::Text));
        vmrk.write("Brain Vision Data Exchange Marker File, Version 1.0\n[Marker Infos]\n"
                   "Mk1=New Segment,,1,1,0,20260101120000123456\nMk2=Stimulus,S\\1 7,3,2,0\n");
        vmrk.close();
    };
    write(QStringLiteral("mux16"), QStringLiteral("INT_16"), QStringLiteral("MULTIPLEXED"));
    write(QStringLiteral("vec32"), QStringLiteral("IEEE_FLOAT_32"), QStringLiteral("VECTORIZED"));

    // Reference values produced by mne.io.read_raw_brainvision(mux16.vhdr).get_data() (mne 1.11); vec32 is the
    // same times 1.5
    Eigen::MatrixXd expected(6, 4);
    expected << -7e-7, -6e-7, -5e-7, -4e-7,
        -1.5e-3, -1e-3, -5e-4, 0.0,
        2.0, 4.0, 6.0, 8.0,
        1.25e-6, 1.5e-6, 1.75e-6, 2e-6,
        9e-6, 1e-5, 1.1e-5, 1.2e-5,
        1.3e-5, 1.4e-5, 1.5e-5, 1.6e-5;
    const QList<int> kinds{FIFFV_EEG_CH, FIFFV_EEG_CH, FIFFV_MISC_CH, FIFFV_MISC_CH, FIFFV_EEG_CH, FIFFV_EEG_CH};
    for (const auto& [base, factor] : {std::pair<QString, double>{QStringLiteral("mux16"), 1.0}, {QStringLiteral("vec32"), 1.5}}) {
        BrainVisionReader reader;
        QVERIFY(reader.open(stdpath(dir.filePath(base + ".vhdr"))));
        QCOMPARE(reader.sfreq(), 500.0f);
        QCOMPARE(reader.sample_count(), 4L);
        QCOMPARE(reader.to_raw().last_samp, 3);
        const mne::Info info = reader.info();
        QCOMPARE(info.ch_names.back(), std::string("A,B"));
        for (int k = 0; k < 6; ++k) {
            QVERIFY2(info.chs[k].kind == kinds[k], info.ch_names[k].c_str());
        }
        const Eigen::MatrixXd data = reader.read_raw_segment(0, 4).cast<double>();
        QVERIFY2((data - factor * expected).cwiseAbs().maxCoeff() <= 1e-6 * (factor * expected).cwiseAbs().maxCoeff(),
                 qPrintable(base));
        for (int k = 0; k < 6; ++k) {
            QVERIFY2((data.row(k) - factor * expected.row(k)).cwiseAbs().maxCoeff() <= 1e-6 * (factor * expected.row(k)).cwiseAbs().maxCoeff(),
                     qPrintable(base + " " + QString::fromStdString(info.ch_names[k])));
        }
        // Markers: 1-based positions in the file, \1 decodes to a comma
        const std::vector<BrainVisionMarker>& markers = reader.markers();
        QCOMPARE(markers.size(), std::size_t{2});
        QCOMPARE(markers[1].description, std::string("S, 7"));
        QCOMPARE(markers[1].position, 2L);
        QCOMPARE(markers[1].duration, 2L);
        using namespace std::chrono;
        QVERIFY(markers[0].date == sys_days{2026y / January / 1} + 12h + 123456us);
        QVERIFY(!markers[1].date);
        // mne.io.read_raw_brainvision: meas_date from the first New Segment marker with a date
        QCOMPARE(info.meas_date[0], 1767268800);
        QCOMPARE(info.meas_date[1], 123456);
    }

    // ASCII data is refused rather than misread as INT_16 binary
    QFile mux(dir.filePath(QStringLiteral("mux16.vhdr")));
    QVERIFY(mux.open(QIODevice::ReadOnly | QIODevice::Text));
    QString header = QString::fromUtf8(mux.readAll());
    mux.close();
    QFile ascii(dir.filePath(QStringLiteral("ascii.vhdr")));
    QVERIFY(ascii.open(QIODevice::WriteOnly | QIODevice::Text));
    ascii.write(header.replace(QStringLiteral("DataFormat=BINARY"), QStringLiteral("DataFormat=ASCII")).toUtf8());
    ascii.close();
    BrainVisionReader asciiReader;
    ScopedLogCapture capture;
    QVERIFY(!asciiReader.open(stdpath(ascii.fileName())));
    QVERIFY2(capture.contains(mne::Log::Level::Warning, "Only BINARY data is supported"), capture.dump().c_str());
}

//=============================================================================================================

void TestBids::testBrainVisionReaderVariants()
{
    // Channel types follow the name (as mne read_raw_brainvision), and voltage units set the FIFF multiplier
    const QList<std::tuple<QString, QString, int, int>> types = {
        {"ECoG1", "uV", FIFFV_ECOG_CH, FIFF_UNITM_MU}, {"SEEG2", "nV", FIFFV_SEEG_CH, FIFF_UNITM_N}, {"HEOGL", "mV", FIFFV_EOG_CH, FIFF_UNITM_M}, {"EKG", "V", FIFFV_ECG_CH, FIFF_UNITM_NONE}, {"EMG_chin", "uV", FIFFV_EMG_CH, FIFF_UNITM_MU}, {"STI 014", "uV", FIFFV_STIM_CH, FIFF_UNITM_MU}, {"Temp", "C", FIFFV_MISC_CH, FIFF_UNITM_NONE}};
    for (const auto& [name, unit, kind, mul] : types) {
        BrainVisionChannelInfo ch;
        ch.name = name.toStdString();
        ch.unit = unit.toStdString();
        const mne::ChannelInfo info = ch.to_channel_info();
        QVERIFY2(info.kind == kind && info.unit_mul == mul, qPrintable(name));
        QCOMPARE(info.unit, unit == "C" ? FIFF_UNIT_NONE : FIFF_UNIT_V);
    }
    QVERIFY(qFuzzyCompare(BrainVisionReader::unit_scale("nV"), 1e-9f));
    QVERIFY(qFuzzyCompare(BrainVisionReader::unit_scale("uS"), 1e-6f));

    // INT_32, multiplexed and vectorized, with the NeurOne "Common infos" spelling, a missing channel table and a comment
    QTemporaryDir dir;
    const auto write = [&dir](const QString& base, const QString& header, const QByteArray& data) {
        QFile vhdr(dir.filePath(base + ".vhdr"));
        if (!vhdr.open(QIODevice::WriteOnly | QIODevice::Text))
            return QString();
        vhdr.write(header.toUtf8());
        QFile eeg(dir.filePath(base + ".eeg"));
        if (!eeg.open(QIODevice::WriteOnly))
            return QString();
        eeg.write(data);
        return vhdr.fileName();
    };
    QByteArray int32;
    QDataStream bin(&int32, QIODevice::WriteOnly);
    bin.setByteOrder(QDataStream::LittleEndian);
    for (qint32 v = 0; v < 6; ++v)
        bin << v;
    for (const QString orientation : {"MULTIPLEXED", "VECTORIZED"}) {
        const QString header = "BrainVision Data Exchange Header File Version 2.0\n; note\n[Common infos]\n"
                               "DataFile=" +
            orientation + ".eeg\nDataOrientation=" + orientation + "\nNumberOfChannels=2\n"
                                                                   "[Binary Infos]\nBinaryFormat=INT_32\n[Comment]\nCh9=ignored\n";
        BrainVisionReader reader;
        QVERIFY(reader.open(stdpath(write(orientation, header, int32))));
        QCOMPARE(reader.sample_count(), 3L);
        QCOMPARE(reader.sfreq(), 0.0f);
        QCOMPARE(reader.channel_count(), 2);
        QCOMPARE(reader.channel_infos()[1].name, std::string("Ch2"));
        QVERIFY(reader.markers().empty());
        const Eigen::MatrixXf data = reader.read_raw_segment(1, 3);
        Eigen::MatrixXf expected(2, 2);
        if (orientation == "MULTIPLEXED")
            expected << 2, 4, 3, 5;
        else
            expected << 1, 2, 4, 5;
        QCOMPARE(data, Eigen::MatrixXf(expected * 1e-6f));
        QVERIFY(reader.read_raw_segment(2, 2).size() == 0);
        QVERIFY(reader.read_raw_segment(0, 4).size() == 0);
        QVERIFY(reader.read_raw_segment(-1, 1).size() == 0);
        QCOMPARE(reader.info().meas_date[0], -1); // no marker file, no date
    }
    // As mne read_raw_brainvision: the first dated New Segment marker decides; the all-zero placeholder means unknown
    {
        QFile vmrk(dir.filePath(QStringLiteral("zero.vmrk")));
        QVERIFY(vmrk.open(QIODevice::WriteOnly | QIODevice::Text));
        vmrk.write("Brain Vision Data Exchange Marker File, Version 1.0\n[Marker Infos]\n"
                   "Mk1=New Segment,,1,1,0,00000000000000000000\nMk2=New Segment,,2,1,0,20260101120000000000\n");
        vmrk.close();
        const QString header = "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nDataFile=zero.eeg\n"
                               "MarkerFile=zero.vmrk\nNumberOfChannels=2\n[Binary Infos]\nBinaryFormat=INT_32\n";
        BrainVisionReader reader;
        QVERIFY(reader.open(stdpath(write(QStringLiteral("zero"), header, int32))));
        QCOMPARE(reader.markers().size(), std::size_t{2});
        QVERIFY(!reader.markers()[0].date && reader.markers()[1].date);
        QCOMPARE(reader.info().meas_date[0], -1);
    }
    // Header encodings as mne read_raw_brainvision: UTF-8 unless "Codepage=ANSI" (cp1252); Latin-1 if not valid UTF-8.
    // mne 1.11 on these bytes: names Fpü, Cä / Fpü, E€; both channels eeg, data [[0, 2e-7], [1e-6, 3e-6]]
    for (const auto& [base, codepage, second, expected] : {std::tuple<QByteArray, QByteArray, QByteArray, std::string>{"latin1", "", "C\xE4", "C\xC3\xA4"},
                                                           {"ansi", "Codepage=ANSI\n", "E\x80", "E\xE2\x82\xAC"}}) {
        QFile vhdr(dir.filePath(QString::fromLatin1(base) + ".vhdr"));
        QVERIFY(vhdr.open(QIODevice::WriteOnly));
        vhdr.write("Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\nDataFile=" + base + ".eeg\n" + codepage + "NumberOfChannels=2\nSamplingInterval=1000\n[Binary Infos]\nBinaryFormat=INT_16\n[Channel Infos]\n"
                                                                                                                                  "Ch1=Fp\xFC,,0.1,\xB5V\nCh2=" +
                   second + ",,1,\xB5V\n");
        vhdr.close();
        QFile eeg(dir.filePath(QString::fromLatin1(base) + ".eeg"));
        QVERIFY(eeg.open(QIODevice::WriteOnly));
        for (const qint16 v : {0, 1, 2, 3}) {
            eeg.write(reinterpret_cast<const char*>(&v), sizeof(v));
        }
        eeg.close();
        BrainVisionReader reader;
        QVERIFY(reader.open(stdpath(vhdr.fileName())));
        const mne::Info info = reader.info();
        QCOMPARE(info.ch_names, (std::vector<std::string>{"Fp\xC3\xBC", expected}));
        QCOMPARE(info.chs[0].kind, FIFFV_EEG_CH);
        QCOMPARE(reader.channel_infos()[0].unit, std::string("\xC2\xB5V"));
        Eigen::MatrixXf expectedData(2, 2);
        expectedData << 0.0f, 2e-7f, 1e-6f, 3e-6f;
        QVERIFY2(reader.read_raw_segment(0, 2).isApprox(expectedData), base.constData());
    }
    BrainVisionReader probe;
    QVERIFY(probe.supports_extension(".VHDR") && probe.supports_extension(".ahdr") && !probe.supports_extension(".edf"));
    QCOMPARE(probe.format_name(), std::string("BrainVision"));
    QVERIFY(probe.read_raw_segment(0, 1).size() == 0);

    // Headers that cannot describe a recording are refused
    const QString ok = "Brain Vision Data Exchange Header File Version 1.0\n[Common Infos]\n";
    const QList<std::pair<QString, QString>> broken = {
        {"version", "Not a BrainVision header\n[Common Infos]\nDataFile=x.eeg\nNumberOfChannels=1\n"},
        {"nocommon", "Brain Vision Data Exchange Header File Version 1.0\n[Binary Infos]\nBinaryFormat=INT_16\n"},
        {"nodatafile", ok + "NumberOfChannels=1\n"},
        {"nochannels", ok + "DataFile=nochannels.eeg\nNumberOfChannels=0\n"},
        {"missingdata", ok + "DataFile=absent.eeg\nNumberOfChannels=1\n"},
    };
    for (const auto& [base, header] : broken) {
        QFile vhdr(dir.filePath(base + ".vhdr"));
        QVERIFY(vhdr.open(QIODevice::WriteOnly | QIODevice::Text));
        vhdr.write(header.toUtf8());
        vhdr.close();
        BrainVisionReader reader;
        QVERIFY2(!reader.open(stdpath(vhdr.fileName())), qPrintable(base));
    }
    BrainVisionReader missing;
    QVERIFY(!missing.open(stdpath(dir.filePath("none.vhdr"))));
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
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    const auto sidecar = [](const BIDSPath& path) {
        return readJsonObject(path.file_path());
    };

    const BIDSPath meg(stdpath(dir.path()), "01", {}, "rest", "meg", "meg", ".fif");
    QVERIFY(data.write(meg, {}, opts) == meg);
    const mne::JSONObject megJson = sidecar(meg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "DewarPosition", "SoftwareFilters",
                            "DigitizedLandmarks", "DigitizedHeadPoints"}) {
        QVERIFY2(megJson.contains(key), key);
    }
    QCOMPARE(megJson.value("PowerLineFrequency").to_std_string(), std::string("n/a"));
    QCOMPARE(megJson.value("MEGChannelCount").to_int(), 1);
    QCOMPARE(megJson.value("EEGChannelCount").to_int(), 1);
    QCOMPARE(megJson.value("TriggerChannelCount").to_int(), 1);
    QVERIFY(!megJson.contains("iEEGReference"));
    QVERIFY(!megJson.contains("ECOGChannelCount"));
    // An EEG channel without a position gives no electrodes.tsv; MEG always has its coordinate system.
    QVERIFY(!meg.electrodes_tsv_path().exists());
    const mne::JSONObject megCoords = sidecar(meg.coordsystem_json_path());
    QCOMPARE(megCoords.value("MEGCoordinateSystem").to_std_string(), std::string("Other"));
    QCOMPARE(megCoords.value("MEGCoordinateUnits").to_std_string(), std::string("m"));
    QVERIFY(megCoords.contains("MEGCoordinateSystemDescription"));

    const BIDSPath eeg(stdpath(dir.path()), "02", {}, "rest", "eeg", "eeg", ".edf");
    info.chs[1].chpos.r0 = Eigen::Vector3f(0.01f, 0.02f, 0.03f);
    QVERIFY(data.write(eeg, {}, opts) == eeg);
    const mne::JSONObject eegJson = sidecar(eeg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "SoftwareFilters", "EEGReference"}) {
        QVERIFY2(eegJson.contains(key), key);
    }
    QVERIFY(!eegJson.contains("iEEGReference"));
    QVERIFY(!eegJson.contains("DewarPosition"));
    QVERIFY(eeg.electrodes_tsv_path().exists());
    QVERIFY(sidecar(eeg.coordsystem_json_path()).contains("EEGCoordinateSystem"));

    const BIDSPath ieeg(stdpath(dir.path()), "03", {}, "rest", "ieeg", "ieeg", ".edf");
    QVERIFY(data.write(ieeg, {}, opts) == ieeg);
    const mne::JSONObject ieegJson = sidecar(ieeg.sidecar_json_path());
    for (const char* key : {"TaskName", "SamplingFrequency", "PowerLineFrequency", "SoftwareFilters", "iEEGReference"}) {
        QVERIFY2(ieegJson.contains(key), key);
    }
    QVERIFY(sidecar(ieeg.coordsystem_json_path()).contains("iEEGCoordinateSystem"));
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
    const QList<std::pair<QString, int>> chans = {{"E1", FIFFV_EEG_CH}, {"G1", FIFFV_ECOG_CH}, {"S1", FIFFV_SEEG_CH}, {"D1", FIFFV_DBS_CH}, {"EOG", FIFFV_EOG_CH}, {"ECG", FIFFV_ECG_CH}, {"EMG", FIFFV_EMG_CH}, {"MISC", FIFFV_MISC_CH}, {"RESP", FIFFV_RESP_CH}, {"TRG", FIFFV_STIM_CH}, {"MEG", FIFFV_MEG_CH}, {"ODD", 9999}};
    for (const auto& [name, kind] : chans) {
        mne::ChannelInfo ch;
        ch.ch_name = name.toStdString();
        ch.kind = kind;
        ch.unit = FIFF_UNIT_V;
        info.chs.push_back(ch);
        info.ch_names.push_back(name.toStdString());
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

    QTemporaryDir dir;
    const BIDSPath path(stdpath(dir.path()), "05", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSRawData::WriteOptions opts;
    opts.copyData = false;
    QVERIFY(data.write(path, {}, opts) == path);

    const std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(path.channels_tsv_path().file_path());
    QCOMPARE(channels.size(), chans.size());
    const QStringList types{"EEG", "ECOG", "SEEG", "DBS", "EOG", "ECG", "EMG", "MISC", "RESP", "TRIG", "MEGMAG", "MISC"};
    for (std::size_t i = 0; i < channels.size(); ++i)
        QCOMPARE(channels[i].type, types[static_cast<qsizetype>(i)].toStdString());
    QCOMPARE(channels[0].lowCutoff, std::string("0.5"));
    QCOMPARE(channels[0].highCutoff, std::string("100"));
    QCOMPARE(channels[4].status, std::string("bad"));

    const std::vector<BIDSElectrode> electrodes = BIDSElectrode::read_tsv(path.electrodes_tsv_path().file_path());
    QCOMPARE(electrodes.size(), std::size_t{4});
    QCOMPARE(electrodes[0].x, std::string("0.1"));
    QCOMPARE(electrodes[1].z, std::string("0.125"));
    QCOMPARE(electrodes[2].x, std::string("n/a"));
    QCOMPARE(BIDSCoordinateSystem::read_json(path.coordsystem_json_path().file_path()).system, std::string("CapTrak"));

    const mne::JSONObject json = readJsonObject(path.sidecar_json_path().file_path());
    for (const char* key : {"ECOGChannelCount", "SEEGChannelCount", "DBSChannelCount", "EEGChannelCount", "EOGChannelCount",
                            "ECGChannelCount", "EMGChannelCount", "MiscChannelCount", "TriggerChannelCount"})
        QVERIFY2(json.value(key).to_int() == 1, key);
    QCOMPARE(json.value("RecordingDuration").to_double(), 511.0 / 256.0);
    QCOMPARE(json.value("RecordingType").to_std_string(), std::string("epoched"));
    QCOMPARE(json.value("ManufacturerModelName").to_std_string(), std::string("A1"));
    QCOMPARE(json.value("SoftwareVersions").to_std_string(), std::string("1.0"));
    QCOMPARE(json.value("PowerLineFrequency").to_double(), 60.0);

    // Reading needs a complete path, an existing raw file of a known format that opens
    QVERIFY(!BIDSRawData::read(BIDSPath({}, "05", "01", "rest", "ieeg", "ieeg", ".vhdr")).is_valid());
    QVERIFY(!BIDSRawData::read(BIDSPath(stdpath(dir.path()), {}, "01", "rest", "ieeg", "ieeg", ".vhdr")).is_valid());
    QVERIFY(!BIDSRawData::read(BIDSPath(stdpath(dir.path()), "05", "01", "rest", "ieeg", "ieeg", {})).is_valid());
    QVERIFY(!BIDSRawData::read(path).is_valid());
    const BIDSPath odd(stdpath(dir.path()), "05", "01", "rest", "ieeg", "ieeg", ".xyz");
    QVERIFY(mne::write_text_file(odd.file_path(), {}).has_value());
    QVERIFY(!BIDSRawData::read(odd).is_valid());
    QVERIFY(mne::write_text_file(path.file_path(), {}).has_value());
    QVERIFY(!BIDSRawData::read(path).is_valid());

    // An EDF stored with an upper-case extension is found from the lower-case path
    const BIDSPath edfSrc(bidsRoot(), "02", "01", "rest", "eeg", "eeg", ".edf");
    BIDSPath upper(stdpath(dir.path()), "06", "01", "rest", "eeg", "eeg", ".EDF");
    QVERIFY(upper.mkdirs());
    QVERIFY(QFile::copy(edfSrc.file_path(), upper.file_path()));
    BIDSPath lower = upper;
    lower.set_extension(".edf");
    const BIDSRawData found = BIDSRawData::read(lower);
    QVERIFY(found.is_valid());
    QCOMPARE(found.raw.info.nchan, 25);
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

    QCOMPARE(path.root(), std::string("/tmp/bids"));
    QCOMPARE(path.subject(), std::string("02"));
    QCOMPARE(path.session(), std::string("03"));
    QCOMPARE(path.task(), std::string("motor"));
    QCOMPARE(path.acquisition(), std::string("acq01"));
    QCOMPARE(path.run(), std::string("01"));
    QCOMPARE(path.processing(), std::string("sss"));
    QCOMPARE(path.space(), std::string("MNI"));
    QCOMPARE(path.recording(), std::string("ecog"));
    QCOMPARE(path.split(), std::string("01"));
    QCOMPARE(path.description(), std::string("filtered"));
    QCOMPARE(path.datatype(), std::string("meg"));
    QCOMPARE(path.suffix(), std::string("meg"));
    QCOMPARE(path.extension(), std::string(".fif"));

    // Reference values produced by mne_bids.BIDSPath(...).basename (mne-bids 0.17) with the same entities
    // (space CTF, check=False)
    path.set_space("CTF");
    QCOMPARE(path.basename(), std::string("sub-02_ses-03_task-motor_acq-acq01_run-01_proc-sss_space-CTF_recording-ecog_split-01_desc-filtered_meg.fif"));

    // match(): every set entity filters, unset ones match anything, files are found below the root
    QTemporaryDir dir;
    for (const QString& file : {QStringLiteral("sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-01_ieeg.vhdr"),
                                QStringLiteral("sub-01/ses-01/ieeg/sub-01_ses-01_task-motor_ieeg.vhdr"),
                                QStringLiteral("sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-01_ieeg.eeg"),
                                QStringLiteral("sub-02/ses-01/ieeg/sub-02_ses-01_task-rest_ieeg.vhdr")}) {
        QVERIFY(QDir(dir.path()).mkpath(QFileInfo(file).path()));
        QFile f(dir.filePath(file));
        QVERIFY(f.open(QIODevice::WriteOnly));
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
    QCOMPARE(describe(BIDSPath(stdpath(dir.path()), "01", "01", "rest", "ieeg", "ieeg", ".vhdr").match()),
             std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr"});
    QCOMPARE(describe(BIDSPath(stdpath(dir.path()), "01", "01", {}, "ieeg", "ieeg", ".vhdr").match()),
             (std::vector<std::string>{"01|01|motor||ieeg|ieeg|.vhdr", "01|01|rest|01|ieeg|ieeg|.vhdr"}));
    QCOMPARE(describe(BIDSPath(stdpath(dir.path()), {}, {}, "rest", "ieeg", "ieeg", ".vhdr").match()),
             (std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr", "02|01|rest||ieeg|ieeg|.vhdr"}));

    // Hidden directories (.git, .datalad) are not searched, as in mne_bids
    const QString hidden = QStringLiteral(".git/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_run-02_ieeg.vhdr");
    QVERIFY(QDir(dir.path()).mkpath(QFileInfo(hidden).path()));
    QFile hiddenFile(dir.filePath(hidden));
    QVERIFY(hiddenFile.open(QIODevice::WriteOnly));
    hiddenFile.close();
    QCOMPARE(describe(BIDSPath(stdpath(dir.path()), "01", "01", "rest", "ieeg", "ieeg", ".vhdr").match()),
             std::vector<std::string>{"01|01|rest|01|ieeg|ieeg|.vhdr"});

    // Every entity is parsed back; names without a subject, with a suffix before the last part or
    // without an extension are no BIDS files, and a missing root has none
    const QString entities = "sub-03/meg/sub-03_task-x_acq-a_run-2_proc-sss_space-CTF_recording-r_split-01_desc-d_meg.fif";
    for (const QString& file : {entities, QStringLiteral("sub-03/meg/task-x_meg.fif"), QStringLiteral("sub-03/meg/sub-03_meg_task-x.fif"),
                                QStringLiteral("sub-03/meg/README"), QStringLiteral("sub-03/meg/.hidden")}) {
        QVERIFY(QDir(dir.path()).mkpath(QFileInfo(file).path()));
        QFile f(dir.filePath(file));
        QVERIFY(f.open(QIODevice::WriteOnly));
    }
    BIDSPath third;
    third.set_root(stdpath(dir.path()));
    third.set_subject("03");
    const std::vector<BIDSPath> found = third.match();
    QCOMPARE(found.size(), std::size_t{1});
    QCOMPARE(found[0].file_path(), stdpath(QDir(dir.path()).filePath(entities)));
    third.set_root(stdpath(dir.filePath("missing")));
    QVERIFY(third.match().empty());
    QCOMPARE(BIDSPath().basename(), {});
}

//=============================================================================================================

void TestBids::testPathValidation()
{
    QVERIFY(BIDSPath::is_valid_entity_value("abc"));
    QVERIFY(BIDSPath::is_valid_entity_value("abc123"));
    QVERIFY(BIDSPath::is_valid_entity_value("")); // empty is valid per implementation
    QVERIFY(!BIDSPath::is_valid_entity_value("abc-def"));
    QVERIFY(!BIDSPath::is_valid_entity_value("abc_def"));
    QVERIFY(!BIDSPath::is_valid_entity_value("abc/def"));
    // BIDS labels are alphanumeric: anything else breaks the file name or the validator.
    QVERIFY(!BIDSPath::is_valid_entity_value("a b"));
    QVERIFY(!BIDSPath::is_valid_entity_value("a.b"));
    QVERIFY(!BIDSPath::is_valid_entity_value("a+b"));
    QVERIFY(!BIDSPath::is_valid_entity_value("\xC3\xA4")); // UTF-8 a-umlaut
}

//=============================================================================================================

void TestBids::testPathEquality()
{
    BIDSPath a(bidsRoot(), "01", "01", "rest", "ieeg", "ieeg", ".vhdr");
    BIDSPath b(a); // copy constructor

    QCOMPARE(b.root(), a.root());
    QCOMPARE(b.subject(), a.subject());
    QCOMPARE(b.session(), a.session());
    QCOMPARE(b.task(), a.task());
    QCOMPARE(b.datatype(), a.datatype());
    QCOMPARE(b.suffix(), a.suffix());
    QCOMPARE(b.extension(), a.extension());
    QCOMPARE(b.basename(), a.basename());
}

//=============================================================================================================

void TestBids::testBidsGlobalBuildInfo()
{
    const char* dt = mne::build_date_time();
    QVERIFY(dt != nullptr);
    const char* h = mne::build_hash();
    QVERIFY(h != nullptr);
    const char* hl = mne::build_hash_long();
    QVERIFY(hl != nullptr);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestBids)
#include "test_bids.moc"
