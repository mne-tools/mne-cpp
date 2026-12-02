//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    BIDS library: paths, sidecar TSVs, BrainVision/EDF readers and a raw-data round trip.
 *
 * Reads the BIDS dataset of the MNE-CPP test data and compares counts and
 * samples with MNE-Python 1.11 (read_raw_brainvision, read_raw_edf). Exits
 * non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/bids/bids_channel.h>
#include <mne/bids/bids_coordinate_system.h>
#include <mne/bids/bids_dataset_description.h>
#include <mne/bids/bids_electrode.h>
#include <mne/bids/bids_event.h>
#include <mne/bids/bids_path.h>
#include <mne/bids/bids_raw_data.h>
#include <mne/bids/bids_tsv_file.h>
#include <mne/io/raw_reader.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/edf/edf_reader.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

bool near(double value, double expected, double relTol)
{
    return std::fabs(value - expected) <= relTol * std::fabs(expected);
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y); the figure grows to hold it. */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    figure.width = std::max(figure.width, x + panel.width);
    figure.height = std::max(figure.height, y + panel.height);
    figure.background = figure.background ? figure.background : panel.background;
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * One channel of a round trip: row @p row of the original segment as a solid line and of the segment read back
 * from the written copy dashed on top, scaled by @p scale into the unit of @p yLabel.
 */
viz::DisplayList overlay(const std::string& title, const MatrixXf& original, const MatrixXf& readBack, Index row, double sfreq,
                         double scale, const std::string& yLabel, const viz::TextMetrics& metrics, const viz::Font& font)
{
    std::vector<double> t(static_cast<std::size_t>(original.cols()));
    std::vector<double> before(t.size());
    std::vector<double> after(t.size());
    for (Index i = 0; i < original.cols(); ++i) {
        const auto k = static_cast<std::size_t>(i);
        t[k] = static_cast<double>(i) / sfreq;
        before[k] = scale * original(row, i);
        after[k] = i < readBack.cols() && row < readBack.rows() ? scale * readBack(row, i) : 0.0;
    }
    viz::LineChart chart;
    chart.set_title(title);
    chart.set_x_label("time (s)");
    chart.set_y_label(yLabel);
    chart.add_series(t, before, "original", viz::Color{70, 130, 180});
    chart.add_series(t, after, "read back", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
    return chart.render(560, 230, metrics, font);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption rootOption("bidsRoot", "BIDS dataset <dir>.", "dir",
                                  QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/BIDS");
    parser.addOption(rootOption);
    parser.process(app);
    const std::filesystem::path root = mne::path_from_utf8(parser.value(rootOption).toStdString());
    bool ok = true;

    //! [bids_path_usage]
    BIDSPath ieeg(root, "01", "01", "rest", "ieeg", "ieeg", ".vhdr");               // root, sub, ses, task, datatype, suffix, ext
    const std::filesystem::path vhdr = ieeg.file_path();                            // <root>/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr
    const std::filesystem::path channelsTsv = ieeg.channels_tsv_path().file_path(); // sibling sidecars share the entities
    //! [bids_path_usage]
    ok &= expect(ieeg.exists() && ieeg.basename() == "sub-01_ses-01_task-rest_ieeg.vhdr" && channelsTsv.filename() == "sub-01_ses-01_task-rest_channels.tsv",
                 "BIDSPath builds the entity filename and its channels.tsv sidecar");

    //! [bids_tsv_file_read]
    std::vector<std::string> headers;
    const std::vector<BIDSTSVRow> rows = BIDSTSVFile::read_tsv(ieeg.events_tsv_path().file_path(), headers);
    // each row maps column name -> cell text, e.g. rows[1].at("trial_type") == "response"
    //! [bids_tsv_file_read]
    ok &= expect(headers == std::vector<std::string>{"onset", "duration", "sample", "value", "trial_type"} && rows.size() == 4 && rows[1].at("trial_type") == "response" && rows[3].at("onset") == "5.250000",
                 "BIDSTSVFile reads the 5 event columns and 4 rows");

    //! [bids_sidecar_records]
    const BIDSDatasetDescription description = BIDSDatasetDescription::read(root / "dataset_description.json");
    const std::vector<BIDSChannel> channels = BIDSChannel::read_tsv(channelsTsv);                  // one row per channel
    const std::vector<BIDSEvent> events = BIDSEvent::read_tsv(ieeg.events_tsv_path().file_path()); // onset, duration, sample, value, trial_type
    const std::vector<BIDSElectrode> electrodes = BIDSElectrode::read_tsv(ieeg.electrodes_tsv_path().file_path());
    const BIDSCoordinateSystem coords = BIDSCoordinateSystem::read_json(ieeg.coordsystem_json_path().file_path());
    //! [bids_sidecar_records]
    ok &= expect(description.name == "MNE-CPP Test Dataset" && description.bidsVersion == "1.9.0" && channels.size() == 32 && channels[0].name == "FP1" && channels[0].units == "\xC2\xB5V" && events.size() == 4 && events[3].sample == 5250 && events[3].value == 3 && events[3].trialType == "feedback" && electrodes.size() == 10 && electrodes[0].name == "FP1" && electrodes[0].x == "-0.0254" && coords.system == "ACPC" && coords.units == "m",
                 "dataset_description, channels/events/electrodes.tsv and coordsystem.json read as written");

    //! [brain_vision_reader_usage]
    BrainVisionReader brainVision;
    const bool bvOpen = brainVision.open(vhdr);
    const MatrixXf bvHead = brainVision.read_raw_segment(0, 200); // calibrated, volts
    //! [brain_vision_reader_usage]
    // mne.io.read_raw_brainvision: 32 channels at 1000 Hz, 7900 samples; data[0, 0] = -23.5 uV, data[5, 100] = 38.5 uV
    ok &= expect(bvOpen && brainVision.channel_count() == 32 && brainVision.sample_count() == 7900 && brainVision.sfreq() == 1000.0f && near(bvHead(0, 0), -2.35e-5, 1e-4) && near(bvHead(5, 100), 3.85e-5, 1e-4),
                 std::format("BrainVision: {} x {} samples, (0,0) = {:g} V match mne", brainVision.channel_count(), brainVision.sample_count(), bvHead(0, 0)));

    //! [brain_vision_metadata]
    const std::vector<BrainVisionChannelInfo>& bvChannels = brainVision.channel_infos(); // name, resolution, unit per Ch<n>= line
    const std::vector<BrainVisionMarker>& markers = brainVision.markers();               // Mk<n>= lines: type, description, 0-based position
    //! [brain_vision_metadata]
    // mne.io.read_raw_brainvision annotations: 13 after the "New Segment", first "Stimulus/S253" at 0.486 s
    ok &= expect(bvChannels.size() == 32 && bvChannels[0].name == "FP1" && bvChannels[0].resolution == 0.5f && markers.size() == 14 && markers[1].type == "Stimulus" && markers[1].description == "S253" && markers[1].position == 486,
                 std::format("BrainVision metadata: {} channels, {} markers, S253 at sample {} (mne 0.486 s)", bvChannels.size(), markers.size(), markers[1].position));

    //! [edf_reader_usage]
    std::unique_ptr<RawReader> edf = BIDSRawData::create_reader(".edf"); // or construct EdfReader directly
    const bool edfOpen = edf->open(BIDSPath(root, "02", "01", "rest", "eeg", "eeg", ".edf").file_path());
    const mne::Info edfInfo = edf->info();
    const MatrixXf edfHead = edf->read_raw_segment(0, 201);
    //! [edf_reader_usage]
    // mne.io.read_raw_edf: 25 channels at 128 Hz, 1228 samples, first channel "EEG Fp1"; data[3, 200] = 0.1757724
    ok &= expect(edfOpen && dynamic_cast<EdfReader*>(edf.get()) != nullptr && edf->format_name() == "EDF" && edfInfo.nchan == 25 && edfInfo.ch_names.front() == "EEG Fp1" && edf->sample_count() == 1228 && near(edfHead(0, 0), 0.17594066, 1e-5) && near(edfHead(3, 200), 0.17577240650034331, 1e-5),
                 std::format("EDF: {} channels, {} samples, (3,200) = {:.8g} match mne", edfInfo.nchan, edf->sample_count(), edfHead(3, 200)));

    //! [edf_channel_info]
    const std::vector<EdfChannelInfo>& edfChannels = static_cast<EdfReader*>(edf.get())->measurement_channel_infos(); // header fields per signal
    //! [edf_channel_info]
    // mne.io.read_raw_edf: physical_max of the first two signals 175946, -217624
    ok &= expect(edfChannels.size() == 25 && edfChannels[0].label == "EEG Fp1" && edfChannels[0].physicalMax == 175946.0f && edfChannels[1].physicalMax == -217624.0f && edfChannels[0].frequency == 128.0f,
                 std::format("EDF header: {} signals, {} physical max {:g}", edfChannels.size(), edfChannels[0].label, edfChannels[0].physicalMax));

    //! [read_raw_usage]
    const mne::Expected<mne::Raw> edfRaw = mne::read_raw(BIDSPath(root, "02", "01", "rest", "eeg", "eeg", ".edf").file_path()); // reader chosen from the extension
    MatrixXd edfSamples;
    MatrixXd edfSampleTimes;
    const bool edfRead = edfRaw && edfRaw->read_raw_segment(edfSamples, edfSampleTimes, 0, 200); // samples 0..200, in volts
    //! [read_raw_usage]
    // mne.io.read_raw(...).get_data(stop=201): the same samples as the reader, data[3, 200] = 0.1757724
    ok &= expect(edfRead && edfRaw->info.nchan == 25 && edfSamples.cols() == 201 && near(edfSamples(3, 200), 0.17577240650034331, 1e-5) && edfSampleTimes(0, 200) == 200.0 / 128.0,
                 std::format("read_raw: {} channels, (3,200) = {:.8g} match mne", edfRaw ? edfRaw->info.nchan : 0, edfRead ? edfSamples(3, 200) : 0.0));

    //! [bids_raw_data_read]
    BIDSRawData data = BIDSRawData::read(ieeg); // raw data plus channels, events, electrodes and sidecar metadata
    //! [bids_raw_data_read]
    ok &= expect(data.is_valid() && data.raw.info.nchan == 32 && data.raw.info.bads == std::vector<std::string>{"P4"} && data.events.size() == 4 && data.electrodes.size() == 10 && data.ieegReference == "Cz" && data.eventIdMap.at("feedback") == 3,
                 "BIDSRawData applies channels.tsv (bad P4), events.tsv, electrodes.tsv and the sidecar");

    //! [bids_raw_data_write]
    QTemporaryDir out;
    BIDSRawData::WriteOptions options;
    options.datasetName = "ex_bids";
    const BIDSPath written = data.write(BIDSPath(mne::path_from_utf8(out.path().toStdString()), "01", "01", "rest", "ieeg", "ieeg", ".vhdr"), vhdr, options);
    const BIDSRawData readBack = BIDSRawData::read(written);
    //! [bids_raw_data_write]
    // every EEG channel gets an electrodes.tsv row; the 10 measured positions must come back under the same names
    int samePositions = 0;
    for (const BIDSElectrode& before : data.electrodes) {
        for (const BIDSElectrode& after : readBack.electrodes) {
            samePositions += after.name == before.name && std::fabs(*mne::to_double(after.x) - *mne::to_double(before.x)) + std::fabs(*mne::to_double(after.y) - *mne::to_double(before.y)) + std::fabs(*mne::to_double(after.z) - *mne::to_double(before.z)) < 1e-6;
        }
    }
    ok &= expect(out.isValid() && written.exists() && readBack.is_valid() && readBack.raw.info.bads == data.raw.info.bads && readBack.events.size() == 4 && samePositions == 10,
                 std::format("write() then read() keeps bads, events and {}/10 electrode positions", samePositions));

    // The same round trip for the EDF recording of sub-02; both copies must give back the samples of the originals
    const BIDSRawData edfData = BIDSRawData::read(BIDSPath(root, "02", "01", "rest", "eeg", "eeg", ".edf"));
    const BIDSPath edfWritten = edfData.write(BIDSPath(mne::path_from_utf8(out.path().toStdString()), "02", "01", "rest", "eeg", "eeg", ".edf"),
                                              BIDSPath(root, "02", "01", "rest", "eeg", "eeg", ".edf").file_path(), options);
    const BIDSRawData edfReadBack = BIDSRawData::read(edfWritten);
    const MatrixXf bvOriginal = brainVision.read_raw_segment(0, 2000); // 2 s
    const MatrixXf bvCopy = readBack.reader ? readBack.reader->read_raw_segment(0, 2000) : MatrixXf();
    const MatrixXf edfOriginal = edf->read_raw_segment(0, 512); // 4 s
    const MatrixXf edfCopy = edfReadBack.reader ? edfReadBack.reader->read_raw_segment(0, 512) : MatrixXf();
    const bool sameShape = bvCopy.rows() == bvOriginal.rows() && bvCopy.cols() == bvOriginal.cols() && edfCopy.rows() == edfOriginal.rows() &&
        edfCopy.cols() == edfOriginal.cols();
    const float bvDiff = sameShape ? (bvCopy - bvOriginal).cwiseAbs().maxCoeff() : -1.0f;
    const float edfDiff = sameShape ? (edfCopy - edfOriginal).cwiseAbs().maxCoeff() : -1.0f;
    ok &= expect(edfReadBack.is_valid() && sameShape && bvDiff == 0.0f && edfDiff == 0.0f,
                 std::format("BrainVision and EDF copies read back the original samples (max difference {:g} and {:g})", bvDiff, edfDiff));

    //! [bids_round_trip_figure]
    // Three channels of each recording: the original and the copy read back from the written dataset on top
    if (sameShape) {
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        viz::DisplayList figure;
        const std::vector<Index> bvRows = {0, 5, 12};
        const std::vector<Index> edfRows = {0, 3, 10};
        for (std::size_t k = 0; k < bvRows.size(); ++k) {
            const Index bvRow = std::min<Index>(bvRows[k], bvOriginal.rows() - 1);
            const Index edfRow = std::min<Index>(edfRows[k], edfOriginal.rows() - 1);
            place(figure,
                  overlay(std::format("BrainVision {}", bvChannels[static_cast<std::size_t>(bvRow)].name), bvOriginal, bvCopy, bvRow,
                          brainVision.sfreq(), 1e6, "\xC2\xB5V", metrics, font),
                  0.0, 230.0 * static_cast<double>(k));
            place(figure,
                  overlay(std::format("EDF {}", edfInfo.ch_names[static_cast<std::size_t>(edfRow)]), edfOriginal, edfCopy, edfRow, edf->sfreq(),
                          1.0, "physical units", metrics, font),
                  560.0, 230.0 * static_cast<double>(k));
        }
        viz::FigureWriter::save(figure, "round_trip",
                                "Three channels of the BrainVision iEEG (left, sub-01) and EDF EEG (right, sub-02) recordings: the "
                                "original file (blue) and the copy read back after BIDSRawData::write (red dashed) lie on top of each other.");
    }
    //! [bids_round_trip_figure]

    std::println("{}", ok ? "All bids checks passed." : "bids checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
