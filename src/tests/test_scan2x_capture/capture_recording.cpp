//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     capture_recording.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Captures what the 2.x writetofile plugin records, in a translation unit of its own (see capture_support.h).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "capture_support.h"
#include <writetofile/writetofile.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QDir>
#include <QDirIterator>
#include <QSettings>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================

using namespace mne;

namespace scan2x_capture
{

//=============================================================================================================

void capture_recording(const Replay& input, int blocks, const QString& directory, ManifestWriter& manifest)
{
    QSettings("MNECPP").setValue("MNESCAN/Write To File/currentDir", directory);
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "WRITETOFILEPLUGIN::WriteToFile");
    root.insert("plugin_name", "Write To File");
    root.insert("engine_node", "RecordingOutput");
    root.insert("kernel", "mne::FIFFStream::start_writing_raw, write_raw_buffer, finish_writing_raw (io/fiff)");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "WriteToFileIn"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input.first},
                                         {"last_sample", input.first + blocks * kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "FIFF raw file"}, {"connector", "none"}, {"emitted", "one data buffer per block while recording"}});
    manifest.tolerance("float32", 0.0, 1e-6, "raw buffers are written as float32 after dividing by the calibration");

    WRITETOFILEPLUGIN::WriteToFile plugin;
    plugin.init();
    // A continuous recording starts with the first block, so every block is written
    plugin.setContinuous(Qt::Checked);
    QVERIFY(plugin.start());
    const qint64 dataBytes = static_cast<qint64>(blocks) * (16 + static_cast<qint64>(input.info->nchan) * kBlockSize * 4);
    // The stdio buffer may hold the end of the last block until the file is finished
    const bool done = feed(input, plugin.getInputConnectors().first().data(), blocks, [&]() { return fiff_bytes(directory) >= dataBytes - 65536; });
    QTest::qWait(1000);
    answer_next_input_dialog("capture_raw");
    plugin.getPluginActions().first()->trigger();
    plugin.stop();
    QVERIFY(plugin.wait(5000));
    QVERIFY2(done, "the recording did not grow to the size of the blocks");

    QDirIterator found(directory, {"capture_raw.fif"}, QDir::Files, QDirIterator::Subdirectories);
    QVERIFY2(found.hasNext(), "no capture_raw.fif was written");
    const QString recorded = found.next();
    auto raw = read_raw_fif(recorded.toStdString());
    QVERIFY(raw);
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    QVERIFY(raw->read_raw_segment(data, times, raw->first_samp, raw->last_samp));
    QCOMPARE(data.cols(), input.data.cols());
    const std::vector<int> picks = every(input.info->nchan, 25);
    QVERIFY(manifest.array("default/picks", rows_of(data, picks), "float32", "Recorded data of every 25th channel (rows), every sample (columns)"));
    QVERIFY(manifest.array("default/stats", row_statistics(data), "float32", "Per channel of the recording (rows): RMS, minimum and maximum"));
    mne::JSONArray projActive;
    for (const Projection& proj : raw->info.projs) {
        projActive.append(proj.active);
    }
    const double difference = ((data - input.data).cwiseAbs().array() / (input.data.cwiseAbs().array() + 1e-30)).maxCoeff();
    manifest.capture(mne::JSONObject{{"id", "default"},
                                     {"settings", mne::JSONObject{{"continuous", true}, {"record_timer", false}, {"file_name", "capture_raw.fif (asked for at the end)"}}},
                                     {"attributes", mne::JSONObject{}},
                                     {"results", mne::JSONObject{{"nchan", raw->info.nchan},
                                                                 {"samples", static_cast<int>(data.cols())},
                                                                 {"first_samp", raw->first_samp},
                                                                 {"last_samp", raw->last_samp},
                                                                 {"sfreq", raw->info.sfreq},
                                                                 {"channels_equal_input", raw->info.ch_names == input.info->ch_names},
                                                                 {"bads", to_json(raw->info.bads)},
                                                                 {"projs_active", projActive},
                                                                 {"dev_head_t_equal_input", raw->info.dev_head_t.trans == input.info->dev_head_t.trans},
                                                                 {"input_roundtrip_within_float32", difference < 1e-6},
                                                                 {"picks", to_json(picks)}}}});
    manifest.strings("reproduce", {
                                      "Exactly: the measurement info of the input (channels, bads, dev_head_t), every projector written inactive, first_samp written as 0, all samples of the replay.",
                                      "Within tolerance: the data (float32 of data / cal).",
                                      "May differ: file name and directory handling (project and subject folders, the rename dialog), splitting at 2 GB, the size of the data buffers.",
                                  });
    manifest.strings("notes", {
                                  "FIFF_FIRST_SAMPLE is always written as 0, so the recording loses the sample numbers of the source.",
                                  "Every projector of the shared measurement info is set inactive before writing.",
                                  "Without a fitted head position (identity dev_head_t) a modal question blocks the start; stopping asks for a file name and deletes the recording on cancel.",
                                  "The split size counts samples * 4 bytes without the tag headers; the split files reference each other.",
                                  "Blocks that arrive while not recording are dropped; starting from the toolbar races with the processing thread for the blocks already buffered.",
                              });
}

} // namespace scan2x_capture
