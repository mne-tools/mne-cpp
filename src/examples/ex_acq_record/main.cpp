//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Record an acquisition source to FIFF and to a BIDS dataset while it runs, and read the file back.
 *
 * Opens the seeded oddball simulator (8 EEG and 2 MEG channels plus the trigger channel, 10 s), records it with
 * FIFFRecorder to a FIFF file while the source produces, and reads the file back with Raw: the samples
 * equal what the source produced, the events are annotations, and the measurement info names the device and
 * its clock. A second run records the same session into a BIDS dataset (sub-01/ses-1/meg/..._meg.fif with
 * channels.tsv, events.tsv and meg.json), which mne_bids.read_raw_bids opens. The figure shows two seconds
 * of the recording as stored on disk.
 *
 * Run it without arguments to record into a temporary directory, or with a directory to keep the recordings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/acq/fiff/recording_session.h>
#include <mne/acq/fiff/stream_recorder.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/io/raw_writer.h>
#include <mne/io/xdf/xdf_reader.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const TemporaryDirectory temporary("ex_acq_record");
    const std::filesystem::path directory = argc > 1 ? std::filesystem::path(argv[1]) : temporary.path();
    std::filesystem::create_directories(directory);
    const char* uri = "synthetic://?eeg=8&meg=2&sfreq=1000&duration=10&realtime=0&seed=7";

    //! [acq_record_fiff]
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        std::fprintf(stderr, "%s\n", device.error().text().c_str());
        return 1;
    }
    FIFFRecorderOptions options;
    options.device = device->description(); // device and URI go into the file's measurement info
    const std::string path = utf8_from_path(directory / "oddball_raw.fif");
    auto recorder = FIFFRecorder::start(device->stream(), path, options); // attaches its own Lossless reader
    if (!recorder || !device->start().ok()) {
        std::fprintf(stderr, "%s\n", recorder ? "cannot start the source" : recorder.error().text().c_str());
        return 1;
    }
    while (recorder->isRecording()) { // a session of fixed duration ends the stream, which ends the recording
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    device->close();
    if (const StreamError error = recorder->stop(); !error.ok()) {
        std::fprintf(stderr, "%s\n", error.text().c_str());
        return 1;
    }
    const FIFFRecorderStats stats = recorder->stats();
    std::printf("recorded %llu samples (%llu lost) and %llu events in %llu buffers, %.1f MB, direct I/O %s\n",
                static_cast<unsigned long long>(stats.samples), static_cast<unsigned long long>(stats.lost),
                static_cast<unsigned long long>(stats.events), static_cast<unsigned long long>(stats.buffers),
                static_cast<double>(stats.bytes) / 1e6, stats.directIo ? "on" : "off");
    //! [acq_record_fiff]

    //! [acq_record_read]
    auto opened = read_raw_fif(path);
    if (!opened) {
        return 1;
    }
    const Raw& raw = *opened;
    const DeviceInfo& recorded = raw.info.device_info; // backend, device and source id of the recording
    std::printf("%s: %d channels, samples %d to %d, device %s '%s' (%s)\n", path.c_str(), raw.info.nchan,
                raw.first_samp, raw.last_samp, recorded.type.c_str(), recorded.model.c_str(),
                recorded.serial.c_str());
    //! [acq_record_read]

    //! [acq_replay_fiff]
    // fiff:// replays a raw file as a source in its native format, with the trigger channel's changes as events.
    register_fiff_scheme();                                                                         // once per program; loading mne_acq_fiff registers nothing
    auto replay = AcquisitionDevice::open(DeviceURI{"fiff", path, {{"realtime", "0"}}}.toString()); // as fast as possible
    StreamReaderOptions gating;
    gating.gating = true; // the replay waits for this reader, so it reads the whole file
    auto reader = replay ? replay->stream().reader(StreamReader::ReadMode::Lossless, gating) : replay.error();
    if (!reader || !replay->start().ok()) {
        return 1;
    }
    std::uint64_t replayed = 0;
    std::uint64_t triggers = 0;
    while (auto view = reader->acquire(1, std::chrono::seconds(5))) {
        replayed += view->sampleCount();
        triggers += view->events().size();
        static_cast<void>(reader->release(*view));
    }
    replay->close();
    std::printf("replayed %llu samples and %llu trigger events from %s\n", static_cast<unsigned long long>(replayed),
                static_cast<unsigned long long>(triggers), path.c_str());
    //! [acq_replay_fiff]

    //! [acq_record_bids]
    auto session = AcquisitionDevice::open(uri);
    if (!session) {
        return 1;
    }
    const BIDSPath bids(directory / "bids", "01", "1", "oddball");
    FIFFRecorderOptions bidsOptions = options;
    bidsOptions.datasetName = "Simulated oddball";
    auto bidsRecorder = FIFFRecorder::start(session->stream(), bids, bidsOptions);
    if (!bidsRecorder || !session->start().ok()) {
        return 1;
    }
    while (bidsRecorder->isRecording()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    session->close();
    if (!bidsRecorder->stop().ok()) { // writes channels.tsv, events.tsv, meg.json and dataset_description.json
        return 1;
    }
    std::printf("BIDS: %s\n", bidsRecorder->files().front().c_str());
    //! [acq_record_bids]

    //! [acq_record_session]
    auto multimodal = AcquisitionDevice::open("synthetic://?eeg=4&fnirs=3&duration=5&realtime=0");
    if (!multimodal) {
        return 1;
    }
    RecordingSessionOptions modalities;
    modalities.eeg = SessionEegFormat::BrainVision;
    auto run = RecordingSession::start(multimodal->streams(), BIDSPath(directory / "multimodal", "01", "1", "oddball"), modalities);
    if (!run || !multimodal->start().ok()) {
        return 1;
    }
    while (!run->recorder(0).inputEnded() || !run->recorder(1).inputEnded()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!run->stop().ok()) { // aligns the events and converts the fNIRS spool
        return 1;
    }
    multimodal->close();
    //! [acq_record_session]

    //! [acq_record_formats]
    auto source = AcquisitionDevice::open("synthetic://?eeg=4&duration=2&realtime=0");
    if (!source) {
        return 1;
    }
    StreamRecorderOptions streamOptions;
    streamOptions.device = source->description();
    auto live = StreamRecorder::start(source->stream(), directory / "live.edf", streamOptions);
    if (!live || !source->start().ok()) {
        return 1;
    }
    while (live->isRecording()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    source->close();
    if (!live->stop().ok() || live->stats().lost != 0) {
        return 1;
    }
    //! [acq_record_formats]

    //! [raw_writer_usage]
    // Offline export chooses a writer by extension. For blocks, supply their units explicitly.
    if (!write_raw(directory / "oddball.xdf", raw)) {
        return 1;
    }
    const auto copy = directory / "copy_raw.fif";
    auto writer = make_raw_writer(copy);
    RawWriterOptions exportOptions;
    exportOptions.firstSample = raw.first_samp;
    Eigen::MatrixXd samples, seconds;
    if (!writer || !raw.read_raw_segment(samples, seconds) || !(*writer)->begin(copy, raw.info, exportOptions) ||
        !(*writer)->append(0, RawBlockView::of(samples, RawBlockUnits::Physical)) || !(*writer)->finish()) {
        return 1;
    }
    //! [raw_writer_usage]

    //! [xdf_reader_usage]
    XDFReader xdf;
    if (!xdf.open(directory / "oddball.xdf")) {
        return 1;
    }
    const auto stamps = xdf.time_stamps(xdf.selected());
    std::printf("XDF: %zu streams, %zu sample times in the selected stream\n", xdf.streams().size(), stamps.size());
    //! [xdf_reader_usage]

    Eigen::MatrixXd data, times;
    if (stats.lost != 0 || !raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 1999)) {
        return 1;
    }
    LineChart plot;
    plot.set_title("Two seconds of the recording, read back from FIFF");
    plot.set_x_label("Time [s]");
    plot.set_y_label("Amplitude [uV], offset per channel");
    std::vector<double> t(static_cast<std::size_t>(data.cols()));
    for (int s = 0; s < std::ssize(t); ++s) {
        t[static_cast<std::size_t>(s)] = times(0, s);
    }
    for (int c = 0; c < 4; ++c) {
        std::vector<double> y(t.size());
        for (int s = 0; s < std::ssize(y); ++s) {
            y[static_cast<std::size_t>(s)] = data(c, s) * 1e6 - 40.0 * c;
        }
        plot.add_series(t, y, raw.info.ch_names[static_cast<std::size_t>(c)]);
    }
    std::vector<double> trigger(t.size());
    for (int s = 0; s < std::ssize(trigger); ++s) {
        trigger[static_cast<std::size_t>(s)] = data(raw.info.nchan - 1, s) * 10.0 - 200.0;
    }
    plot.add_series(t, trigger, raw.info.ch_names.back() + " x 10", std::nullopt, LineStyle::Dash);
    FigureWriter::save(plot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "acq_record",
                       std::format("The first EEG channels and the trigger channel of a 10 s simulated oddball session, as "
                                   "FIFFRecorder stored them while the source ran ({} samples, {} events, none lost).",
                                   stats.samples, stats.events));
    return 0;
}
