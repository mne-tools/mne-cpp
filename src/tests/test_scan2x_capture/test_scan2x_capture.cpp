//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan2x_capture.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Runs the MNE Scan 2.x processing plugins on a FIFF replay and records their outputs as references.
 *
 * The engine nodes that replace the 2.x plugins (TASK 4, T4.2) must give the same outputs on the same replay. This
 * test drives each plugin the way MNE Scan did: blocks of a FIFF file into its input connector, its settings through
 * its control panels, its outputs taken from its output connector. With MNE_SCAN2X_CAPTURE=<dir> it writes the
 * references (manifest.json per plugin plus arrays and FIFF files, see src/tests/common/scan2x_reference.h) into
 * <dir>; without it, it captures into a temporary directory and compares with the committed references in
 * src/tests/data/scan2x_references. The test goes with the plugins; the references stay.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "capture_support.h"
#include <averaging/averaging.h>
#include <covariance/covariance.h>
#include <hpi/hpi.h>
#include <neuronalconnectivity/neuronalconnectivity.h>
#include <noisereduction/noisereduction.h>
#include <rtclustmne/rtclustmne.h>
#include <rtfwd/rtfwd.h>
#include <scMeas/realtimeconnectivityestimate.h>
#include <scMeas/realtimecov.h>
#include <scMeas/realtimeevokedset.h>
#include <scMeas/realtimefwdsolution.h>
#include <scMeas/realtimehpiresult.h>
#include <scMeas/realtimemultisamplearray.h>
#include <scMeas/realtimesourceestimate.h>
#include <scShared/Management/plugininputconnector.h>
#include <scShared/Management/pluginoutputconnector.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/covariance.h>
#include <mne/core/epochs.h>
#include <mne/core/evoked_set.h>
#include <mne/core/raw.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/fwd/forward.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/artifact_panel.h>
#include <mne/viz/panels/averaging_panel.h>
#include <mne/viz/panels/connectivity_panel.h>
#include <mne/viz/panels/filter_settings_panel.h>
#include <mne/viz/panels/forward_panel.h>
#include <mne/viz/panels/hpi_panel.h>
#include <mne/viz/panels/projectors_panel.h>
#include <mne/viz/panels/sphara_panel.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QInputDialog>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

//=============================================================================================================

using namespace mne;
using namespace mne::scan;
using namespace scan2x_capture;

//=============================================================================================================
/**
 * Captures the reference outputs of the MNE Scan 2.x processing plugins.
 */
class TestScan2xCapture : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void capturesAveraging();
    void capturesCovariance();
    void capturesHeadPosition();
    void capturesNoiseReduction();
    void capturesForward();
    void capturesSourceEstimate();
    void capturesConnectivity();
    void capturesRecording();
    void cleanupTestCase();

private:
    QString path(const QString& relative) const;
    std::optional<Replay> replay(const char* file, std::int32_t offset, std::int32_t samples) const;
    void finish(ManifestWriter& manifest);
    static void reset_settings();

    QString m_dataDir;                    /**< resources/data of the build. */
    std::filesystem::path m_outputDir;    /**< Where the references go. */
    bool m_writing = false;               /**< Whether the references are written (MNE_SCAN2X_CAPTURE). */
    QTemporaryDir m_temporary;            /**< Captures to compare and plugin output files. */
    std::vector<std::string> m_plugins;   /**< The captured plugins, in order. */
    std::optional<HPIFit> m_headPosition; /**< A fit of the hpi capture, the head position of the rtfwd capture. */
};

//=============================================================================================================

void TestScan2xCapture::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    reset_settings();
    QVERIFY(m_temporary.isValid());
    m_dataDir = QCoreApplication::applicationDirPath() + "/../resources/data/";
    if (!QFile::exists(path(kSampleRaw)) || !QFile::exists(path(kHpiRaw))) {
        QSKIP("MNE-sample-data and mne-cpp-test-data are needed");
    }
    const QByteArray target = qgetenv("MNE_SCAN2X_CAPTURE");
    m_writing = !target.isEmpty();
    m_outputDir = m_writing ? std::filesystem::path(target.toStdString()) : std::filesystem::path(m_temporary.filePath("captured").toStdString());
    std::filesystem::create_directories(m_outputDir);
}

//=============================================================================================================

void TestScan2xCapture::reset_settings()
{
    // The control panels store their state; every capture starts from the defaults
    QSettings("MNECPP").clear();
}

//=============================================================================================================

QString TestScan2xCapture::path(const QString& relative) const
{
    // MNE-sample-data is in resources/data or, as MNE-Python keeps it, in $MNE_DATA or ~/mne_data
    QString mneData = qEnvironmentVariable("MNE_DATA");
    if (mneData.startsWith('~')) {
        mneData.replace(0, 1, QDir::homePath());
    }
    for (const QString& root : {m_dataDir, mneData + "/", QDir::homePath() + "/mne_data/"}) {
        if (QFile::exists(root + relative)) {
            return root + relative;
        }
    }
    return m_dataDir + relative;
}

//=============================================================================================================

std::optional<Replay> TestScan2xCapture::replay(const char* file, std::int32_t offset, std::int32_t samples) const
{
    auto raw = read_raw_fif(path(file).toStdString());
    if (!raw) {
        return std::nullopt;
    }
    Replay replay;
    replay.file = file;
    replay.info = std::make_shared<Info>(raw->info);
    replay.first_samp = raw->first_samp;
    replay.last_samp = raw->last_samp;
    replay.first = raw->first_samp + offset;
    if (samples <= 0) {
        return replay;
    }
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(replay.data, times, replay.first, replay.first + samples - 1)) {
        return std::nullopt;
    }
    return replay;
}

//=============================================================================================================

void TestScan2xCapture::finish(ManifestWriter& manifest)
{
    QVERIFY(manifest.save());
    const std::string plugin = manifest.root()["plugin"].to_std_string();
    m_plugins.push_back(plugin);
    if (m_writing) {
        return;
    }
    std::string error;
    const auto fresh = scan2x::ScanPluginReference::load(manifest.directory(), error);
    QVERIFY2(fresh, error.c_str());
    const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
    QVERIFY2(reference, error.c_str());
    const std::string differences = scan2x::compare_references(*fresh, *reference);
    QVERIFY2(differences.empty(), differences.c_str());
}

//=============================================================================================================

void TestScan2xCapture::capturesAveraging()
{
    // 150 blocks: 50 s with about 15 epochs of every auditory and visual stimulus
    const int blocks = 150;
    const auto input = replay(kSampleRaw, 0, blocks * kBlockSize);
    QVERIFY(input);
    ManifestWriter manifest(m_outputDir / "averaging", "averaging");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "AVERAGINGPLUGIN::Averaging");
    root.insert("plugin_name", "Averaging");
    root.insert("engine_node", "EvokedStream");
    root.insert("kernel", "mne::EvokedStream (engine/nodes/evoked_stream.h): update() per block, evoked() after every update that completed an epoch");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "AveragingIn"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blocks * kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeEvokedSet"},
                                          {"connector", "AveragingOut"},
                                          {"emitted", "after every block in which at least one epoch completed; the responsible trigger types are the codes of those epochs"}});
    manifest.tolerance("evoked_fiff", 0.0, 1e-6, "FIFF evoked files store float32 (relative precision 6e-8); 2.x averaged in double");
    manifest.tolerance("double", 0.0, 1e-10, "double precision, same arithmetic; only the order of summation may differ");

    const std::vector<int> picks = every(input->info->nchan, 20);
    StringList pickNames;
    pickNames.reserve(picks.size());
    for (const int pick : picks) {
        pickNames.push_back(input->info->ch_names[static_cast<std::size_t>(pick)]);
    }
    const std::map<std::string, double> thresholds{{"grad", 4000e-13}, {"mag", 4e-12}, {"eeg", 40e-6}, {"eog", 150e-6}};

    struct Variant
    {
        const char* id;
        bool baseline;
        bool reject;
    };
    for (const Variant variant : {Variant{"default", false, false}, Variant{"baseline_reject", true, true}}) {
        reset_settings();
        AVERAGINGPLUGIN::Averaging plugin;
        plugin.init();
        std::mutex mutex;
        std::vector<std::vector<int>> emissions;
        EvokedSet last;
        on_output<RealTimeEvokedSet>(plugin, 0, [&](RealTimeEvokedSet& evoked) {
            std::vector<int> codes;
            for (const QString& type : evoked.getResponsibleTriggerTypes()) {
                codes.push_back(type.toInt());
            }
            const std::scoped_lock lock(mutex);
            emissions.push_back(std::move(codes));
            last = *evoked.getValue();
        });
        on_controls(plugin, [&](const QList<QWidget*>& widgets) {
            if (!variant.baseline && !variant.reject) {
                return;
            }
            auto* averaging = find_panel<mne::viz::AveragingPanel>(widgets);
            auto* artifact = find_panel<mne::viz::ArtifactPanel>(widgets);
            QVERIFY(averaging && artifact);
            averaging->form().set_value("baselineFromSeconds", -100);
            averaging->form().set_value("baselineToSeconds", 0);
            averaging->form().set_value("doBaselineCorrection", true);
            // The thresholds of the MNE sample-data tutorials
            for (const auto& [type, mantissa, exponent] :
                 {std::tuple{"grad", 4000.0, -13}, std::tuple{"mag", 4.0, -12}, std::tuple{"eeg", 40.0, -6}, std::tuple{"eog", 150.0, -6}}) {
                artifact->form().set_value(std::string("artifactThresholdsFirst/") + type, mantissa);
                artifact->form().set_value(std::string("artifactThresholdsSecond/") + type, exponent);
            }
            artifact->form().set_value("doArtifactThresholdReduction", true);
        });
        QVERIFY(plugin.start());

        // The plugin's settings as the panels give them; the kernel alone tells how many evoked sets to wait for
        EvokedStream::Settings settings;
        settings.pre_stim = static_cast<int>(100 / 1000.0 * input->info->sfreq);
        settings.post_stim = static_cast<int>(400 / 1000.0 * input->info->sfreq);
        settings.trigger_channel = mne::index_of(input->info->ch_names, "STI 014");
        settings.averages = 10;
        if (variant.baseline) {
            settings.baseline = std::pair{-0.1f, 0.0f};
        }
        if (variant.reject) {
            settings.reject = thresholds;
        }
        EvokedStream kernel(input->info, settings);
        std::size_t expected = 0;
        for (int index = 0; index < blocks; ++index) {
            expected += kernel.update(input->block(index)).empty() ? 0 : 1;
        }
        const bool done = feed(*input, plugin.getInputConnectors().first().data(), blocks, [&]() {
            const std::scoped_lock lock(mutex);
            return emissions.size() >= expected;
        });
        QTest::qWait(500);
        plugin.stop();
        QVERIFY(plugin.wait(5000));
        QVERIFY2(done && emissions.size() == expected, qPrintable(QString("%1 of %2 evoked sets").arg(emissions.size()).arg(expected)));

        const std::string id = variant.id;
        mne::JSONObject nave;
        mne::JSONArray changed;
        changed.reserve(emissions.size());
        for (const std::vector<int>& codes : emissions) {
            changed.append(to_json(codes));
        }
        bool matchesKernel = last.evoked.size() == kernel.evoked().evoked.size();
        Eigen::MatrixXd rms(input->info->nchan, static_cast<Eigen::Index>(last.evoked.size()));
        for (std::size_t i = 0; i < last.evoked.size(); ++i) {
            const Evoked& evoked = last.evoked[i];
            nave.insert(evoked.comment, evoked.nave);
            matchesKernel = matchesKernel && (evoked.data - kernel.evoked().evoked[i].data).cwiseAbs().maxCoeff() == 0.0;
            rms.col(static_cast<Eigen::Index>(i)) = row_statistics(evoked.data).col(0);
        }
        const EvokedSet subset = last.pick_channels(pickNames);
        const std::string fiff = id + "-ave.fif";
        QVERIFY(mne::write_evokeds(manifest.directory() / fiff, subset));
        manifest.file(id + "/evoked", fiff, "evoked", "evoked_fiff",
                      "The evoked set of the last emission (every event code, in the order of EvokedSet), every 20th channel");
        QVERIFY(manifest.array(id + "/rms", rms, "double", "RMS over time of every channel (rows) of every evoked of the last emission (columns, EvokedSet order)"));
        mne::JSONObject reject;
        if (variant.reject) {
            for (const auto& [type, value] : thresholds) {
                reject.insert(type, value);
            }
        }
        manifest.capture(mne::JSONObject{
            {"id", id},
            {"settings", mne::JSONObject{{"stim_channel", "STI 014"},
                                         {"num_averages", 10},
                                         {"pre_stim_ms", 100},
                                         {"post_stim_ms", 400},
                                         {"pre_stim_samples", settings.pre_stim},
                                         {"post_stim_samples", settings.post_stim},
                                         {"baseline_ms", variant.baseline ? mne::JSONValue(mne::JSONArray{-100, 0}) : mne::JSONValue()},
                                         {"reject", variant.reject ? mne::JSONValue(reject) : mne::JSONValue()},
                                         {"trigger_threshold", settings.trigger_threshold}}},
            {"attributes", attributes_of(plugin)},
            {"results", mne::JSONObject{{"emissions", static_cast<int>(emissions.size())},
                                        {"changed_codes_per_emission", changed},
                                        {"nave", nave},
                                        {"picks", to_json(pickNames)},
                                        {"matches_kernel", matchesKernel}}}});
    }
    manifest.strings("reproduce", {
                                      "Exactly: the emission sequence (which codes complete after which block), nave per code, the moving mean of the newest 10 epochs per code, the epoch window (int(0.1*sfreq) samples before, int(0.4*sfreq) from the onset), onsets as rising edges of STI 014 reaching 0.5.",
                                      "Exactly: with rejection, epochs whose peak-to-peak exceeds grad 4000e-13, mag 4e-12, eeg 40e-6 or eog 150e-6 are not averaged; the baseline -100..0 ms is subtracted per channel.",
                                      "May differ: float32 rounding of the stored FIFF; the summation order of the mean.",
                                  });
    manifest.strings("notes", {
                                  "With rejection on, the ArtifactPanel also gives every other channel type present (ecg, emg) a threshold of 1e-1 unless set; the sample data has none.",
                                  "The settings come from the AveragingPanel and ArtifactPanel; Averaging has no getAttributes(), so 'attributes' is empty.",
                                  "update() busy-waits in the sensor's thread until the 40-block buffer takes a block.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesCovariance()
{
    const int blocks = 50;
    const auto input = replay(kSampleRaw, 0, blocks * kBlockSize);
    QVERIFY(input);
    reset_settings();
    ManifestWriter manifest(m_outputDir / "covariance", "covariance");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "COVARIANCEPLUGIN::Covariance");
    root.insert("plugin_name", "Covariance");
    root.insert("engine_node", "CovarianceStream");
    root.insert("kernel", "mne::CovarianceStream (engine/nodes/covariance_stream.h) with half-life estimationSamples*ln2/(2*sfreq) s; covariance() every estimationSamples new samples");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "CovarianceIn"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blocks * kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeCov"},
                                          {"connector", "CovarianceOut"},
                                          {"emitted", "when at least estimationSamples samples arrived since the last emission (checked per block)"}});
    manifest.tolerance("double", 0.0, 1e-10, "double precision, same recursive estimate; only the order of summation may differ");

    COVARIANCEPLUGIN::Covariance plugin;
    plugin.init();
    std::mutex mutex;
    std::vector<Covariance> covariances;
    on_output<RealTimeCov>(plugin, 0, [&](RealTimeCov& cov) {
        const std::scoped_lock lock(mutex);
        covariances.push_back(*cov.getValue());
    });
    QVERIFY(plugin.start());
    const int samples = plugin.getAttributes()["estimationSamples"].toInt();
    const double halfLife = samples * std::numbers::ln2 / (2.0 * input->info->sfreq);
    const std::size_t expected = static_cast<std::size_t>(blocks * kBlockSize / samples);
    const bool done = feed(*input, plugin.getInputConnectors().first().data(), blocks, [&]() {
        const std::scoped_lock lock(mutex);
        return covariances.size() >= expected;
    });
    QTest::qWait(500);
    plugin.stop();
    QVERIFY(plugin.wait(5000));
    QVERIFY2(done && covariances.size() == expected, qPrintable(QString("%1 of %2 covariances").arg(covariances.size()).arg(expected)));

    // The kernel alone, for the record
    CovarianceStream kernel(*input->info, halfLife);
    std::vector<Covariance> direct;
    int fresh = 0;
    for (int index = 0; index < blocks; ++index) {
        kernel.update(input->block(index));
        fresh += kBlockSize;
        if (fresh >= samples) {
            if (const auto cov = kernel.covariance()) {
                direct.push_back(*cov);
                fresh = 0;
            }
        }
    }
    bool matchesKernel = direct.size() == covariances.size();
    mne::JSONArray nfree;
    for (std::size_t i = 0; i < covariances.size(); ++i) {
        const Covariance& cov = covariances[i];
        matchesKernel = matchesKernel && cov.names == direct[i].names && (cov.data - direct[i].data).cwiseAbs().maxCoeff() == 0.0;
        nfree.append(cov.nfree);
        const std::string n = std::to_string(i + 1);
        const std::vector<int> picks = every(static_cast<int>(cov.names.size()), 8);
        Covariance subset = cov;
        subset.data = cov.data(picks, picks);
        subset.names.clear();
        for (const int pick : picks) {
            subset.names.push_back(cov.names[static_cast<std::size_t>(pick)]);
        }
        subset.dim = static_cast<std::int32_t>(picks.size());
        subset.eig.resize(0);
        subset.eigvec.resize(0, 0);
        subset.chClass.resize(0);
        subset.bads.clear();
        subset.projs.clear();
        const std::string fiff = "default_" + n + "-cov.fif";
        QVERIFY(mne::write_cov(manifest.directory() / fiff, subset));
        manifest.file("default/covariance_" + n, fiff, "covariance", "double", "Emission " + n + ": rows and columns of every 8th channel of the estimate");
        QVERIFY(manifest.array("default/diagonal_" + n, cov.data.diagonal(), "double", "Emission " + n + ": the full diagonal (variance of every channel of 'names')"));
    }
    manifest.capture(mne::JSONObject{{"id", "default"},
                                     {"settings", mne::JSONObject{{"estimation_samples", samples}, {"half_life_s", halfLife}}},
                                     {"attributes", attributes_of(plugin)},
                                     {"results", mne::JSONObject{{"emissions", static_cast<int>(covariances.size())},
                                                                 {"nfree", nfree},
                                                                 {"names", to_json(covariances.front().names)},
                                                                 {"matches_kernel", matchesKernel}}}});
    manifest.strings("reproduce", {
                                      "Exactly: MEG and EEG channels (bad ones included) in info order; an emission after every 5000 new samples (the QSettings default of MNESCAN/Covariance/estimationSamples), counted in whole blocks; the exponentially weighted estimate with half-life 5000*ln2/(2*sfreq) s.",
                                      "May differ: the order of summation.",
                                  });
    manifest.strings("notes", {
                                  "The constructor sets 2000 estimation samples, init() replaces them by the QSettings value with default 5000; the panel's minimum is sfreq samples.",
                                  "changeSamples() writes m_iEstimationSamples without the mutex the processing thread reads it under.",
                                  "A changed sample count restarts the estimate (a new CovarianceStream) and drops what was accumulated.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesHeadPosition()
{
    reset_settings();
    const auto probe = replay(kHpiRaw, 0, 0);
    QVERIFY(probe);
    const int blocks = (probe->last_samp - probe->first_samp + 1) / kBlockSize;
    const auto input = replay(kHpiRaw, 0, blocks * kBlockSize);
    QVERIFY(input);
    const std::vector<int> frequencies{166, 154, 161, 158};

    ManifestWriter manifest(m_outputDir / "hpi", "hpi");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "HPIPLUGIN::Hpi");
    root.insert("plugin_name", "HPI Fitting");
    root.insert("engine_node", "HeadPositionStream");
    root.insert("kernel", "mne::HeadPositionStream (engine/nodes/head_position_stream.h): update() per block, window = fitting window, hop = window/2; HPIFit (inv/hpi) per due window");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "HpiIn"},
                                         {"file", kHpiRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blocks * kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeHpiResult"}, {"connector", "HpiOut"}, {"emitted", "every fit whose mean coil error is below the error threshold"}});
    manifest.tolerance("position", 1e-5, 0.0, "iterative nonlinear coil fit; 0.01 mm and 1e-5 of a rotation entry cover libm and BLAS differences");
    manifest.tolerance("error", 1e-5, 0.0, "coil errors in m of the same iterative fit");
    manifest.tolerance("gof", 1e-4, 0.0, "goodness of fit of the same iterative fit");
    manifest.tolerance("movement", 1e-4, 0.0, "movement in m and rotation in degrees, derived from the fitted transforms");

    HPIPLUGIN::Hpi plugin;
    plugin.init();
    std::mutex mutex;
    std::vector<HPIFit> fits;
    on_output<RealTimeHpiResult>(plugin, 0, [&](RealTimeHpiResult& result) {
        const HPIFit fit = *result.getValue();
        const std::scoped_lock lock(mutex);
        fits.push_back(fit);
    });
    on_controls(plugin, [&](const QList<QWidget*>& widgets) {
        auto* panel = find_panel<mne::viz::HPIPanel>(widgets);
        QVERIFY(panel);
        panel->form().set_value("coilFreqs", std::string("166, 154, 161, 158"));
        panel->form().set_value("continousHPI", true);
    });
    QVERIFY(plugin.start());

    // The kernel alone with the plugin's settings: which blocks give an accepted fit
    HeadPositionStream::Settings settings;
    settings.coil_frequencies = frequencies;
    settings.window = 300;
    settings.hop = 150;
    settings.max_error = 0.01;
    HeadPositionStream kernel(std::make_shared<Info>(*input->info), settings);
    kernel.set_projectors(Eigen::MatrixXd::Identity(input->info->nchan, input->info->nchan));
    std::vector<int> fitBlocks;
    std::vector<HPIFit> direct;
    for (int index = 0; index < blocks; ++index) {
        if (const std::optional<HPIFit> fit = kernel.update(input->block(index)); fit && kernel.accepted(*fit)) {
            fitBlocks.push_back(index);
            direct.push_back(*fit);
        }
    }
    const bool done = feed(*input, plugin.getInputConnectors().first().data(), blocks, [&]() {
        const std::scoped_lock lock(mutex);
        return fits.size() >= direct.size();
    });
    QTest::qWait(1000);
    plugin.stop();
    QVERIFY(plugin.wait(5000));
    QVERIFY2(done && !fits.empty(), qPrintable(QString("%1 of %2 fits").arg(fits.size()).arg(direct.size())));

    const Eigen::Index coils = static_cast<Eigen::Index>(fits.front().errorDistances.size());
    const auto count = static_cast<Eigen::Index>(fits.size());
    Eigen::MatrixXd transforms(16, count);
    Eigen::MatrixXd errors(coils, count);
    Eigen::MatrixXd gof(coils, count);
    Eigen::MatrixXd movement(2, count);
    mne::JSONArray large;
    mne::JSONArray endSamples;
    bool matchesKernel = fits.size() == direct.size();
    for (std::size_t i = 0; i < fits.size(); ++i) {
        const auto col = static_cast<Eigen::Index>(i);
        transforms.col(col) = matrix_of(fits[i].devHeadTrans).reshaped();
        errors.col(col) = Eigen::Map<const Eigen::VectorXd>(fits[i].errorDistances.data(), coils);
        gof.col(col) = fits[i].GoF;
        movement(0, col) = fits[i].fHeadMovementDistance;
        movement(1, col) = fits[i].fHeadMovementAngle;
        large.append(fits[i].bIsLargeHeadMovement);
        if (i < fitBlocks.size()) {
            endSamples.append(input->first + (fitBlocks[i] + 1) * kBlockSize);
            matchesKernel = matchesKernel && (matrix_of(fits[i].devHeadTrans) - matrix_of(direct[i].devHeadTrans)).cwiseAbs().maxCoeff() < 1e-9;
        }
    }
    m_headPosition = fits.back();
    QVERIFY(manifest.array("default/transforms", transforms, "position", "Device-to-head transform of every emitted fit (columns): the 4x4 matrix column-major in 16 rows"));
    QVERIFY(manifest.array("default/errors", errors, "error", "Distance in m between fitted and digitized coil, per coil (rows) and fit (columns)"));
    QVERIFY(manifest.array("default/gof", gof, "gof", "Goodness of fit per coil (rows) and fit (columns)"));
    QVERIFY(manifest.array("default/movement", movement, "movement", "Movement (m) and rotation (degrees) to the reference position, per fit (columns)"));
    manifest.capture(mne::JSONObject{
        {"id", "default"},
        {"settings", mne::JSONObject{{"coil_frequencies", to_json(frequencies)},
                                     {"continuous", true},
                                     {"window", 300},
                                     {"hop", 150},
                                     {"max_error_mm", 10.0},
                                     {"movement_threshold_mm", 3.0},
                                     {"rotation_threshold_deg", 5.0},
                                     {"ssp", false},
                                     {"compensators", false},
                                     {"order_frequencies", false}}},
        {"attributes", attributes_of(plugin)},
        {"results", mne::JSONObject{{"fits", static_cast<int>(fits.size())},
                                    {"coils", static_cast<int>(coils)},
                                    {"end_samples", endSamples},
                                    {"large_movement", large},
                                    {"hpi_frequencies", to_json(fits.back().hpiFreqs)},
                                    {"matches_kernel", matchesKernel}}}});
    manifest.strings("reproduce", {
                                      "Exactly: which windows are fitted (at the end of a block, once 300 samples arrived and 150 new ones since the last fit; at most one fit per block), which fits are emitted (mean coil error below 10 mm), the coil order of the frequencies, every fit starting from the last accepted one.",
                                      "Within tolerance: transforms, coil errors, goodness of fit, movement and rotation.",
                                      "end_samples: the FIFF sample number after the last sample of each fitted window.",
                                  });
    manifest.strings("notes", {
                                  "Movement is compared in m (Transform::translation_to) with the threshold the panel gives in mm (3 mm acts as 3 m): a large head movement is practically never flagged, so rtfwd never recomputes in a real pipeline.",
                                  "The HPIPanel's default coil frequencies (VectorView 293, 307, 314, 321 Hz) replace those of the file as soon as digitizers are shown; the frequencies must be entered (here 166, 154, 161, 158 Hz).",
                                  "Blocks are only buffered with continuous fitting on; a single fit or a frequency ordering together with continuous fitting buffers the block twice.",
                                  "The plugin waits for its panel in blocking queued connections: a sensor thread that fills the 40-block buffer while the GUI thread waits for the plugin deadlocks, as does a sensor running in the GUI thread.",
                                  "devHeadTransAvailable writes the accepted transform into the shared measurement info from the GUI thread while the processing thread reads it.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesNoiseReduction()
{
    const int blocks = 10;
    const auto input = replay(kSampleRaw, 0, blocks * kBlockSize);
    QVERIFY(input);
    ManifestWriter manifest(m_outputDir / "noisereduction", "noisereduction");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "NOISEREDUCTIONPLUGIN::NoiseReduction");
    root.insert("plugin_name", "Filter");
    root.insert("engine_node", "NoiseReductionStream");
    root.insert("kernel", "sparse projector and compensator products, mne::OverlapAddFilter with the FilterDesignPanel's FilterKernel, mne::make_sphara_projector");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "NoiseReductionIn"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blocks * kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"}, {"connector", "NoiseReductionOut"}, {"emitted", "one block per input block"}});
    manifest.tolerance("double", 0.0, 1e-10, "double precision, same matrix products");
    manifest.tolerance("filter", 0.0, 1e-9, "FFT overlap-add of the same FIR kernel");

    const std::vector<int> picks = every(input->info->nchan, 25);
    struct Variant
    {
        const char* id;
        const char* description;
    };
    for (const Variant variant : {Variant{"passthrough", "nothing switched on"},
                                  Variant{"ssp", "every SSP projector of the file switched on"},
                                  Variant{"filter", "the default filter switched on: band pass 1-40 Hz, 128 taps, cosine design, all channels"},
                                  Variant{"sphara", "SPHARA for VectorView with 102 basis functions per sensor type"}}) {
        reset_settings();
        NOISEREDUCTIONPLUGIN::NoiseReduction plugin;
        plugin.init();
        std::mutex mutex;
        std::vector<Eigen::MatrixXd> outputs;
        on_output<RealTimeMultiSampleArray>(plugin, 0, [&](RealTimeMultiSampleArray& rtmsa) {
            const Eigen::MatrixXd block = rtmsa.getMultiSampleArray().last();
            const std::scoped_lock lock(mutex);
            outputs.push_back(block);
        });
        const std::string id = variant.id;
        on_controls(plugin, [&](const QList<QWidget*>& widgets) {
            if (id == "ssp") {
                auto* panel = find_panel<mne::viz::ProjectorsPanel>(widgets);
                QVERIFY(panel);
                for (std::size_t i = 0; i < input->info->projs.size(); ++i) {
                    panel->form().set_value("proj_" + std::to_string(i), true);
                }
            } else if (id == "filter") {
                auto* panel = find_panel<mne::viz::FilterSettingsPanel>(widgets);
                QVERIFY(panel);
                panel->form().set_value(mne::viz::FilterSettingsPanel::active_key, true);
            } else if (id == "sphara") {
                auto* panel = find_panel<mne::viz::SPHARAPanel>(widgets);
                QVERIFY(panel);
                panel->form().set_value("system", std::string("VectorView"));
                panel->form().set_value("first", 102);
                panel->form().set_value("second", 102);
                panel->form().set_value("activateSphara", true);
            }
        });
        QVERIFY(plugin.start());
        const bool done = feed(*input, plugin.getInputConnectors().first().data(), blocks, [&]() {
            const std::scoped_lock lock(mutex);
            return outputs.size() >= static_cast<std::size_t>(blocks);
        });
        QTest::qWait(200);
        plugin.stop();
        QVERIFY(plugin.wait(5000));
        QVERIFY2(done && outputs.size() == static_cast<std::size_t>(blocks), qPrintable(QString("%1 of %2 blocks").arg(outputs.size()).arg(blocks)));

        Eigen::MatrixXd output(input->info->nchan, static_cast<Eigen::Index>(blocks) * kBlockSize);
        for (int index = 0; index < blocks; ++index) {
            output.middleCols(static_cast<Eigen::Index>(index) * kBlockSize, kBlockSize) = outputs[static_cast<std::size_t>(index)];
        }
        const double changed = (output - input->data).cwiseAbs().maxCoeff();
        const std::string tolerance = id == "filter" ? "filter" : "double";
        QVERIFY(manifest.array(id + "/stats", row_statistics(output), tolerance, "Per channel (rows): RMS, minimum and maximum of the output"));
        if (id != "passthrough") {
            QVERIFY(manifest.array(id + "/picks", rows_of(output, picks), tolerance, "Output of every 25th channel (rows), every sample of the replay (columns)"));
        }
        manifest.capture(mne::JSONObject{{"id", id},
                                         {"settings", mne::JSONObject{{"description", variant.description}}},
                                         {"attributes", attributes_of(plugin)},
                                         {"results", mne::JSONObject{{"blocks", static_cast<int>(outputs.size())}, {"output_equals_input", changed == 0.0}, {"picks", to_json(picks)}}}});
    }
    manifest.strings("reproduce", {
                                      "Exactly: the passthrough; SSP as Projection::make_projector of the active projectors with the columns of bad channels zeroed, applied as P*x (with compensators P*C*x); SPHARA with the rows of bad channels zeroed before the operator.",
                                      "Exactly for the same FIR: the filter is a causal overlap-add of the FilterKernel the panel designs (band pass 1-40 Hz, 128 taps, cosine, transition 0.1 Hz, at most the block length) over MEG, EEG, EOG, ECG and EMG channels, with the FIR's group delay.",
                                      "May differ: a zero-phase or differently designed filter changes the filtered output entirely; then compare the passband only.",
                                  });
    manifest.strings("notes", {
                                  "The processing thread starts with the first block, not in start().",
                                  "The SPHARA panel defaults to the BabyMEG system, whose coil types a VectorView recording does not have.",
                                  "m_vecIndicesSecondBabyMEG is never cleared, so every start appends the outer-layer channels again.",
                                  "The filter channel type selects by a substring of the channel name ('MEG', 'EEG', ...), except 'All'.",
                                  "Compensators: the sample data has none; the CompensatorPanel offers only the grades of the file.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesForward()
{
    QVERIFY2(m_headPosition, "the hpi capture gives the head position");
    const auto input = replay(kHpiRaw, 0, kBlockSize);
    QVERIFY(input);
    const QVariantMap files{{"bemname", path("MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif")},
                            {"srcname", path("MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif")},
                            {"mriname", path("MNE-sample-data/MEG/sample/all-trans.fif")},
                            {"measname", path(kHpiRaw)},
                            {"atlasDir", path("MNE-sample-data/subjects/sample/label")},
                            {"solname", m_temporary.filePath("rtfwd-fwd.fif")}};

    ManifestWriter manifest(m_outputDir / "rtfwd", "rtfwd");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "RTFWDPLUGIN::RtFwd");
    root.insert("plugin_name", "Forward Solution");
    root.insert("engine_node", "ForwardStream");
    root.insert("kernel", "mne::ForwardSolver (fwd/compute): calculateFwd(), updateHeadPos(devHeadTrans, fwd); Forward::cluster_forward_solution(annotations, ncluster)");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray, RealTimeHpiResult"},
                                         {"connector", "rtFwd RTMSA In, rtFwd RTHR In"},
                                         {"file", kHpiRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + kBlockSize - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", 1},
                                         {"head_position", "array input/head_position (the last fit of the hpi capture), one RealTimeHpiResult with bIsLargeHeadMovement set, sent before the computation"},
                                         {"bem", "MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif"},
                                         {"src", "MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif"},
                                         {"mri_head", "MNE-sample-data/MEG/sample/all-trans.fif"},
                                         {"atlas", "MNE-sample-data/subjects/sample/label/?h.aparc.a2009s.annot"}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeFwdSolution"},
                                          {"connector", "rtFwdOut"},
                                          {"emitted", "after the computation (clustered if clustering is on) and after a recomputation at a new head position (only without clustering)"}});
    manifest.tolerance("gain", 0.0, 1e-6, "the forward solver integrates the coils in float32 (MNE-C heritage); summation order and libm may differ");
    manifest.tolerance("transform", 1e-6, 0.0, "the head position as given, stored as float32 in the Transform");
    manifest.tolerance("random", 0.0, 0.0, "the clustering seeds its k-means from std::random_device: not deterministic, only the shape is compared", false);
    QVERIFY(manifest.array("input/head_position", matrix_of(m_headPosition->devHeadTrans), "transform", "The device-to-head transform sent as RealTimeHpiResult"));

    struct Variant
    {
        const char* id;
        bool clustering;
    };
    struct Emitted
    {
        Eigen::MatrixXd gain;
        int nsource = 0;
        int nchan = 0;
        int source_ori = 0;
        int coord_frame = 0;
        bool clustered = false;
        StringList channels;
        std::vector<int> vertices;
    };
    for (const Variant variant : {Variant{"full", false}, Variant{"clustered", true}}) {
        reset_settings();
        RTFWDPLUGIN::RtFwd plugin;
        plugin.setAttributes(files);
        plugin.init();
        std::mutex mutex;
        std::vector<Emitted> emitted;
        on_output<RealTimeFwdSolution>(plugin, 0, [&](RealTimeFwdSolution& rtfs) {
            // The plugin recomputes the emitted Forward in place, so copy it now
            const std::shared_ptr<Forward> fwd = rtfs.getValue();
            Emitted copy;
            copy.gain = fwd->sol.data;
            copy.nsource = fwd->nsource;
            copy.nchan = fwd->nchan;
            copy.source_ori = fwd->source_ori;
            copy.coord_frame = fwd->coord_frame;
            copy.clustered = rtfs.isClustered();
            copy.channels = fwd->sol.row_names;
            for (std::int32_t space = 0; space < fwd->src.size(); ++space) {
                copy.vertices.push_back(static_cast<int>(fwd->src[space].vertno.size()));
            }
            const std::scoped_lock lock(mutex);
            emitted.push_back(std::move(copy));
        });
        mne::viz::ForwardPanel* panel = nullptr;
        on_controls(plugin, [&](const QList<QWidget*>& widgets) {
            panel = find_panel<mne::viz::ForwardPanel>(widgets);
            QVERIFY(panel);
            panel->form().set_value("cluster", variant.clustering);
            panel->form().set_value("recompute", true);
        });
        QVERIFY(plugin.start());
        auto rtmsa = QSharedPointer<RealTimeMultiSampleArray>::create();
        rtmsa->initFromInfo(input->info);
        rtmsa->setMultiArraySize(1);
        PluginInputConnector* sensors = plugin.getInputConnectors().at(1).data();
        const QWeakPointer<RealTimeMultiSampleArray> weak = rtmsa;
        QObject::connect(rtmsa.data(), &Measurement::notify, sensors, [sensors, weak]() { emit sensors->notify(weak.toStrongRef()); }, Qt::DirectConnection);
        rtmsa->setValue(input->block(0));
        QVERIFY(panel);
        // The head position has to arrive before the computation: the plugin ignores HPI results while it is busy
        HPIFit moved = *m_headPosition;
        moved.bIsLargeHeadMovement = true;
        auto rthr = QSharedPointer<RealTimeHpiResult>::create();
        rthr->setInfo(input->info);
        rthr->setValue(moved);
        emit plugin.getInputConnectors().at(0)->notify(rthr);
        panel->form().trigger("compute");
        const std::size_t expected = variant.clustering ? 1 : 2;
        const bool done = QTest::qWaitFor(
            [&]() {
                const std::scoped_lock lock(mutex);
                return emitted.size() >= expected;
            },
            900000);
        QTest::qWait(1000);
        plugin.stop();
        QVERIFY(plugin.wait(900000));
        QVERIFY2(done && emitted.size() == expected, qPrintable(QString("%1 of %2 forward solutions").arg(emitted.size()).arg(expected)));

        const std::string id = variant.id;
        mne::JSONArray outputs;
        for (std::size_t i = 0; i < emitted.size(); ++i) {
            const Emitted& fwd = emitted[i];
            const std::string n = id + "/output_" + std::to_string(i + 1);
            const std::vector<int> rows = every(static_cast<int>(fwd.gain.rows()), 10);
            const std::vector<int> cols = every(static_cast<int>(fwd.gain.cols()), variant.clustering ? 10 : 100);
            const std::string tolerance = variant.clustering ? "random" : "gain";
            QVERIFY(manifest.array(n + "/gain_picks", fwd.gain(rows, cols), tolerance, "Gain of every 10th channel (rows) and every 100th (clustered: 10th) source column"));
            QVERIFY(manifest.array(n + "/channel_norms", fwd.gain.rowwise().norm(), tolerance, "L2 norm of the gain row of every channel"));
            outputs.append(mne::JSONObject{{"nsource", fwd.nsource},
                                           {"nchan", fwd.nchan},
                                           {"gain_cols", static_cast<int>(fwd.gain.cols())},
                                           {"source_ori", fwd.source_ori},
                                           {"coord_frame", fwd.coord_frame},
                                           {"clustered", fwd.clustered},
                                           {"source_space_vertices", to_json(fwd.vertices)},
                                           {"channels", to_json(fwd.channels)}});
        }
        manifest.capture(mne::JSONObject{{"id", id},
                                         {"settings", mne::JSONObject{{"clustering", variant.clustering},
                                                                      {"recomputation", true},
                                                                      {"ncluster", 200},
                                                                      {"include_meg", true},
                                                                      {"include_eeg", true},
                                                                      {"accurate", true},
                                                                      {"mindist_mm", 5.0},
                                                                      {"eeg_model", "Default"}}},
                                         {"attributes", attributes_of(plugin)},
                                         {"results", mne::JSONObject{{"outputs", outputs}}}});
    }
    manifest.strings("reproduce", {
                                      "Exactly: the channel set and order, the source spaces (vertices in use), source orientation and coordinate frame; one output after the computation and a second one after the head position changed (clustering off).",
                                      "Within tolerance: the gain at the measurement's head position (output_1) and at the HPI head position (output_2, updateHeadPos).",
                                      "Not comparable: the clustered gain (random k-means seeds); its shape is.",
                                  });
    manifest.strings("notes", {
                                  "m_bBusy is set for the initial computation and never cleared, so HPI results are ignored until a recomputation: only a result that arrived before the computation can trigger one.",
                                  "With clustering on, a recomputed forward is neither clustered again nor emitted (bNClusterChanged stays false).",
                                  "The recomputed Forward is the emitted shared object, changed in place while consumers may hold it.",
                                  "Recomputation needs bIsLargeHeadMovement, which the hpi plugin practically never sets (mm threshold compared with m).",
                                  "By default the solution is written into MNE-sample-data (your-solution-fwd.fif); onRecompStatusChanged returns with the mutex locked when there is no HPI input.",
                                  "transMegHead starts as a default Transform member that is never set, so any HPI transform counts as different.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesSourceEstimate()
{
    const int blocks = 10;
    const auto input = replay(kSampleRaw, 0, blocks * kBlockSize + 900);
    QVERIFY(input);
    const char* forwardFile = "MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif";
    const char* covFile = "MNE-sample-data/MEG/sample/sample_audvis-cov.fif";
    auto fwd = std::make_shared<Forward>(path(forwardFile).toStdU16String());
    QVERIFY(fwd->nsource > 0);
    auto cov = read_cov(path(covFile).toStdString());
    QVERIFY(cov);

    ManifestWriter manifest(m_outputDir / "rtclustmne", "rtclustmne");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "RTCLUSTMNEPLUGIN::RtClustMne");
    root.insert("plugin_name", "Source Localization");
    root.insert("engine_node", "SourceEstimateStream");
    root.insert("kernel", "mne::SourceEstimateStream (engine/nodes/source_estimate_stream.h) on fwd->pick_types(meg): update(noise covariance), apply(block) or apply(evoked, nave)");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray, RealTimeEvokedSet, RealTimeCov, RealTimeFwdSolution"},
                                         {"connector", "MNE RTMSA In, MNE RTE In, MNE RTC In, MNE RTFS In"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blocks * kBlockSize + 900 - 1},
                                         {"block_size", kBlockSize},
                                         {"blocks", blocks},
                                         {"forward", forwardFile},
                                         {"covariance", covFile},
                                         {"evoked", "capture 'evoked': three evoked sets of comment '3' and nave 4, data = 300 samples of the replay starting 2000, 2300 and 2600 samples after first_sample, times (0..299)/sfreq"}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeSourceEstimate"},
                                          {"connector", "MNE Out"},
                                          {"emitted", "one estimate per block that passes the EOG check (raw) or per evoked of the chosen trigger type; only the sample at the time point (default 0)"}});
    manifest.tolerance("inverse", 0.0, 1e-8, "double precision; the whitener and depth weighting use eigen decompositions whose rounding may differ");

    struct Variant
    {
        const char* id;
        bool evoked;
    };
    for (const Variant variant : {Variant{"raw", false}, Variant{"evoked", true}}) {
        reset_settings();
        RTCLUSTMNEPLUGIN::RtClustMne plugin;
        plugin.init();
        std::mutex mutex;
        std::vector<SourceEstimate> estimates;
        on_output<RealTimeSourceEstimate>(plugin, 0, [&](RealTimeSourceEstimate& rtse) {
            const std::scoped_lock lock(mutex);
            for (const auto& stc : rtse.getValue()) {
                estimates.push_back(*stc);
            }
        });
        QVERIFY(plugin.start());
        const auto inputs = plugin.getInputConnectors();
        auto rtfs = QSharedPointer<RealTimeFwdSolution>::create();
        rtfs->setValue(fwd);
        emit inputs[3]->notify(rtfs);
        auto rtc = QSharedPointer<RealTimeCov>::create();
        rtc->setValue(*cov);
        emit inputs[2]->notify(rtc);

        std::vector<int> accepted;
        if (variant.evoked) {
            auto rtes = QSharedPointer<RealTimeEvokedSet>::create();
            for (const int start : {2000, 2300, 2600}) {
                EvokedSet averages;
                averages.info = *input->info;
                Evoked average;
                average.info = *input->info;
                average.data = input->data.middleCols(start, 300);
                average.nave = 4;
                average.comment = "3";
                average.times = Eigen::RowVectorXf::LinSpaced(300, 0.0f, 299.0f / static_cast<float>(input->info->sfreq));
                averages.evoked.push_back(average);
                rtes->setValue(averages, input->info, {"3"});
                emit inputs[1]->notify(rtes);
                accepted.push_back(start);
            }
        } else {
            // Blocks that the plugin's EOG check (150 uV peak-to-peak) rejects give no estimate
            const std::map<std::string, double> reject{{"eog", 150e-06}};
            for (int index = 0; index < blocks; ++index) {
                if (!Epochs::checkForArtifact(input->block(index), *input->info, reject)) {
                    accepted.push_back(index);
                }
            }
            auto rtmsa = QSharedPointer<RealTimeMultiSampleArray>::create();
            rtmsa->initFromInfo(input->info);
            rtmsa->setMultiArraySize(1);
            PluginInputConnector* sensors = inputs[0].data();
            const QWeakPointer<RealTimeMultiSampleArray> weak = rtmsa;
            QObject::connect(rtmsa.data(), &Measurement::notify, sensors, [sensors, weak]() { emit sensors->notify(weak.toStrongRef()); }, Qt::DirectConnection);
            for (int index = 0; index < blocks; ++index) {
                rtmsa->setValue(input->block(index));
            }
        }
        const std::size_t expected = accepted.size();
        const bool done = QTest::qWaitFor(
            [&]() {
                const std::scoped_lock lock(mutex);
                return estimates.size() >= expected;
            },
            120000);
        QTest::qWait(500);
        plugin.stop();
        QVERIFY(plugin.wait(5000));
        QVERIFY2(done && estimates.size() == expected, qPrintable(QString("%1 of %2 estimates").arg(estimates.size()).arg(expected)));

        const std::string id = variant.id;
        const Eigen::Index sources = estimates.front().data.rows();
        const std::vector<int> picks = every(static_cast<int>(sources), 5);
        const auto count = static_cast<Eigen::Index>(estimates.size());
        Eigen::MatrixXd values(static_cast<Eigen::Index>(picks.size()), count);
        Eigen::MatrixXd stats(3, count);
        mne::JSONArray columns;
        mne::JSONArray tmin;
        for (std::size_t i = 0; i < estimates.size(); ++i) {
            const auto col = static_cast<Eigen::Index>(i);
            const Eigen::VectorXd estimate = estimates[i].data.col(0);
            values.col(col) = estimate(picks);
            Eigen::Index peak = 0;
            stats(0, col) = estimate.norm();
            stats(1, col) = estimate.cwiseAbs().maxCoeff(&peak);
            stats(2, col) = static_cast<double>(peak);
            columns.append(static_cast<int>(estimates[i].data.cols()));
            tmin.append(static_cast<double>(estimates[i].tmin));
        }
        QVERIFY(manifest.array(id + "/sources", values, "inverse", "Every 5th source (rows, the forward's vertices, left then right) of every estimate (columns)"));
        QVERIFY(manifest.array(id + "/stats", stats, "inverse", "Per estimate (columns): L2 norm, max |value| and its source index"));
        manifest.capture(mne::JSONObject{{"id", id},
                                         {"settings", mne::JSONObject{{"method", "dSPM"},
                                                                      {"trigger_type", "3"},
                                                                      {"time_point_samples", 0},
                                                                      {"lambda2", variant.evoked ? 1.0 / 9.0 : 1.0},
                                                                      {"pick_normal", !variant.evoked},
                                                                      {"downsample", 1}}},
                                         {"attributes", attributes_of(plugin)},
                                         {"results", mne::JSONObject{{"estimates", static_cast<int>(estimates.size())},
                                                                     {"sources", static_cast<int>(sources)},
                                                                     {"columns_per_estimate", columns},
                                                                     {"tmin", tmin},
                                                                     {"inputs", to_json(accepted)}}}});
    }
    manifest.strings("reproduce", {
                                      "Exactly: MEG channels only (pick_types(meg) of the forward) that forward, input and covariance share, in the input's order; dSPM; lambda2 = 1 for single blocks (normal component) and 1/9 for averages (magnitude of free orientations); only the sample at the time point (default: the first) of each block or evoked; raw blocks with an EOG peak-to-peak above 150 uV dropped.",
                                      "Within tolerance: the source values.",
                                      "inputs: the indices of the blocks (raw) or the start offsets of the evoked data (evoked) that gave the estimates, in order.",
                                  });
    manifest.strings("notes", {
                                  "The MinimumNormPanel shows MNE as the method while the plugin computes dSPM until the method is changed.",
                                  "The time point defaults to 0 samples (the panel's minimum is 1 ms), so of every block only its first sample is localized.",
                                  "calcInfo() renames the forward's channels after the input's MEG/EEG channels by position, which is only right when both have the same order.",
                                  "The forward is always reduced to MEG; a forward must arrive before data, covariances and evoked sets are accepted.",
                                  "Raw blocks are checked for artifacts with a fixed EOG threshold of 150 uV.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesConnectivity()
{
    const auto probe = replay(kSampleRaw, 0, 0);
    QVERIFY(probe);
    const int blockSize = static_cast<int>(probe->info->sfreq);
    const int blocks = 12;
    const auto input = replay(kSampleRaw, 0, blockSize * blocks);
    QVERIFY(input);
    ManifestWriter manifest(m_outputDir / "neuronalconnectivity", "neuronalconnectivity");
    mne::JSONObject& root = manifest.root();
    root.insert("plugin_class", "NEURONALCONNECTIVITYPLUGIN::NeuronalConnectivity");
    root.insert("plugin_name", "Connectivity");
    root.insert("engine_node", "ConnectivityStream");
    root.insert("kernel", "mne::ConnectivityStream (engine/nodes/connectivity_stream.h): update(trial) over the newest connNrTrials trials, ConnectivityNetwork::normalize()");
    root.insert("input", mne::JSONObject{{"measurement", "RealTimeMultiSampleArray"},
                                         {"connector", "NeuronalConnectivityInSensor"},
                                         {"file", kSampleRaw},
                                         {"first_sample", input->first},
                                         {"last_sample", input->first + blockSize * blocks - 1},
                                         {"block_size", blockSize},
                                         {"blocks", blocks}});
    root.insert("output", mne::JSONObject{{"measurement", "RealTimeConnectivityEstimate"},
                                          {"connector", "NeuronalConnectivityOut"},
                                          {"emitted", "one normalized network per metric and block, over the newest trials"}});
    manifest.tolerance("correlation", 0.0, 1e-10, "double precision correlation of the same trials");
    manifest.tolerance("spectral", 0.0, 1e-8, "FFT-based spectra of the same tapered trials");
    const std::vector<std::size_t> stored{0, 5, 11};

    struct Variant
    {
        const char* id;
        const char* metric;
    };
    for (const Variant variant : {Variant{"cor", "COR"}, Variant{"coh", "COH"}}) {
        reset_settings();
        NEURONALCONNECTIVITYPLUGIN::NeuronalConnectivity plugin;
        plugin.init();
        std::mutex mutex;
        std::vector<Eigen::MatrixXd> matrices;
        std::vector<int> bins;
        on_output<RealTimeConnectivityEstimate>(plugin, 0, [&](RealTimeConnectivityEstimate& estimate) {
            if (!estimate.getValue()) {
                return;
            }
            Eigen::MatrixXd matrix = estimate.getValue()->connectivity_matrix();
            const int used = estimate.getValue()->used_freq_bins();
            const std::scoped_lock lock(mutex);
            matrices.push_back(std::move(matrix));
            bins.push_back(used);
        });
        const std::string metric = variant.metric;
        on_controls(plugin, [&](const QList<QWidget*>& widgets) {
            auto* panel = find_panel<mne::viz::ConnectivityPanel>(widgets);
            QVERIFY(panel);
            panel->form().set_value("connMethod", metric);
        });
        QVERIFY(plugin.start());
        const bool done = feed(
            *input, plugin.getInputConnectors().at(1).data(), blocks,
            [&]() {
                const std::scoped_lock lock(mutex);
                return matrices.size() >= static_cast<std::size_t>(blocks);
            },
            blockSize);
        QTest::qWait(500);
        plugin.stop();
        QVERIFY(plugin.wait(5000));
        QVERIFY2(done && matrices.size() == static_cast<std::size_t>(blocks), qPrintable(QString("%1 of %2 networks").arg(matrices.size()).arg(blocks)));

        const std::string id = variant.id;
        const std::string tolerance = metric == "COR" ? "correlation" : "spectral";
        for (const std::size_t index : stored) {
            QVERIFY(manifest.array(id + "/network_" + std::to_string(index + 1), upper_triangle(matrices[index]), tolerance,
                                   "Normalized connectivity matrix after block " + std::to_string(index + 1) + ": upper triangle with the diagonal, column by column"));
        }
        manifest.capture(mne::JSONObject{{"id", id},
                                         {"settings", mne::JSONObject{{"metric", metric},
                                                                      {"trials", 10},
                                                                      {"window", "Hanning"},
                                                                      {"band_hz", mne::JSONArray{7.0, 13.0}},
                                                                      {"nodes", "the first gradiometer of each pair, without bad channels"}}},
                                         {"attributes", attributes_of(plugin)},
                                         {"results", mne::JSONObject{{"networks", static_cast<int>(matrices.size())},
                                                                     {"nodes", static_cast<int>(matrices.front().rows())},
                                                                     {"used_freq_bins", to_json(bins)},
                                                                     {"stored_networks", mne::JSONArray{1, 6, 12}}}}});
    }
    manifest.strings("reproduce", {
                                      "Exactly: the nodes (the first gradiometer of each consecutive pair whose first channel is not bad), one network per block over the newest 10 one-second trials, normalized to the largest weight; spectral metrics averaged over 7-13 Hz.",
                                      "Within tolerance: the matrices.",
                                  });
    manifest.strings("notes", {
                                  "The default metric COR has no frequency bins; the band only applies to spectral metrics.",
                                  "A changed trigger type, window type or number of bad channels rebuilds the stream and drops its trials.",
                                  "Gradiometer pairs are assumed to be consecutive channels; only the first of a pair is checked for being bad.",
                                  "m_connectivitySettings is written in the sensor thread without the mutex the processing thread holds.",
                              });
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::capturesRecording()
{
    reset_settings();
    const int blocks = 10;
    const auto input = replay(kSampleRaw, 0, blocks * kBlockSize);
    QVERIFY(input);
    const QString directory = m_temporary.filePath("recording");
    QVERIFY(QDir().mkpath(directory));
    ManifestWriter manifest(m_outputDir / "writetofile", "writetofile");
    capture_recording(*input, blocks, directory, manifest);
    if (QTest::currentTestFailed()) {
        return;
    }
    finish(manifest);
}

//=============================================================================================================

void TestScan2xCapture::cleanupTestCase()
{
    if (!m_writing || m_plugins.empty()) {
        return;
    }
    const mne::JSONObject index{{"format", 1},
                                {"$comment", "Reference outputs of the MNE Scan 2.x processing plugins, written by test_scan2x_capture (MNE_SCAN2X_CAPTURE); layout in README.md."},
                                {"plugins", mne::JSONArray::from_string_list(m_plugins)}};
    std::ofstream stream(m_outputDir / "index.json", std::ios::trunc);
    stream << mne::JSONDocument(index).to_json();
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_MAIN(TestScan2xCapture)
#include "test_scan2x_capture.moc"
