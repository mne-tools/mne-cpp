// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <memory>
#include <mne/base/string_utils.h>
#include <Eigen/Dense>
#include <format>
#include <algorithm>
#include <cmath>
#include <random>

#include <mne/base/log.h>

#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/noise_psd_stream.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/dsp/filter/overlap_add_filter.h>
#include <mne/dsp/trigger_edge.h>

#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/covariance.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/fwd/forward.h>
#include <mne/core/epochs.h>

#include <mne/io/fiff/fiff_raw_io.h>
#include <vector>
#include <string>
#include <filesystem>
#include <utility>

using namespace mne;
using namespace Eigen;

// Helper to create a minimal synthetic Info
static std::shared_ptr<Info> createSyntheticInfo(int nChannels, float sfreq)
{
    std::shared_ptr<Info> info = std::make_shared<Info>();
    info->sfreq = sfreq;

    for (int i = 0; i < nChannels; ++i) {
        ChannelInfo ch;
        ch.ch_name = std::format("MEG{:04}", i + 1);
        ch.kind = FIFFV_MEG_CH;
        ch.unit = FIFF_UNIT_T;
        ch.cal = 1.0;
        ch.range = 1.0;
        ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        info->chs.push_back(ch);
        info->ch_names.push_back(ch.ch_name);
    }
    // Add one STI channel as trigger
    ChannelInfo sti;
    sti.ch_name = "STI 014";
    sti.kind = FIFFV_STIM_CH;
    sti.unit = FIFF_UNIT_NONE;
    sti.cal = 1.0;
    sti.range = 1.0;
    info->chs.push_back(sti);
    info->ch_names.push_back(sti.ch_name);

    info->nchan = static_cast<int>(info->chs.size());
    return info;
}

static MatrixXi deriveStimEvents(const Raw& raw)
{
    int stimIdx = -1;
    for (int channelIndex = 0; channelIndex < raw.info.nchan; ++channelIndex) {
        if (raw.info.chs[channelIndex].kind == FIFFV_STIM_CH) {
            stimIdx = channelIndex;
            if (raw.info.ch_names[channelIndex] == "STI 014") {
                break;
            }
        }
    }

    if (stimIdx < 0) {
        return MatrixXi();
    }

    RowVectorXi picks(1);
    picks << stimIdx;

    MatrixXd stimData;
    MatrixXd stimTimes;
    if (!raw.read_raw_segment(stimData, stimTimes, raw.first_samp, raw.last_samp, picks) || stimData.rows() != 1) {
        return MatrixXi();
    }

    std::vector<Vector3i> detectedEvents;
    detectedEvents.reserve(static_cast<int>(stimData.cols() / 32));

    int previousValue = 0;
    for (int sampleOffset = 0; sampleOffset < stimData.cols(); ++sampleOffset) {
        const int currentValue = std::lround(stimData(0, sampleOffset));
        if (currentValue != previousValue && currentValue != 0) {
            detectedEvents.push_back(Vector3i(raw.first_samp + sampleOffset,
                                              previousValue,
                                              currentValue));
        }
        previousValue = currentValue;
    }

    MatrixXi events(detectedEvents.size(), 3);
    for (int row = 0; row < static_cast<int>(detectedEvents.size()); ++row) {
        events(row, 0) = detectedEvents.at(row)(0);
        events(row, 1) = detectedEvents.at(row)(1);
        events(row, 2) = detectedEvents.at(row)(2);
    }

    return events;
}

static std::vector<int> uniqueEventCodes(const MatrixXi& events, int maxCodes = -1)
{
    std::vector<int> codes;
    for (int row = 0; row < events.rows(); ++row) {
        const int code = events(row, 2);
        if (code == 0 || std::ranges::contains(codes, code)) {
            continue;
        }

        codes.push_back(code);
        if (maxCodes > 0 && std::ssize(codes) >= maxCodes) {
            break;
        }
    }

    return codes;
}

class TestEngineEvokedStream
{
private:
    std::string m_sDataPath;

    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

public:
    void initTestCase()
    {
        std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
        if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif")))
            m_sDataPath = base;
    }
    //=========================================================================
    // EvokedStream - construction and lifecycle
    //=========================================================================
    void rtAveraging_baselineAndTimes()
    {
        // 1 kHz, trigger row 1; pre-stimulus 1.0 on the MEG channel, post-stimulus k for epoch k = 1..4
        std::shared_ptr<Info> info = createSyntheticInfo(1, 1000.0f);
        EvokedStream averaging(info, {.pre_stim = 20, .post_stim = 80, .trigger_channel = 1, .averages = 10, .baseline = std::pair(-0.020f, -0.005f)});
        for (int k = 1; k <= 4; ++k) {
            MatrixXd block = MatrixXd::Zero(2, 200);
            block.row(0).setConstant(1.0);
            block.row(0).segment(50, 100).setConstant(k);
            block(1, 50) = 1.0;
            MNE_COMPARE(averaging.update(block), std::vector<int>{1});
        }

        MNE_COMPARE(averaging.evoked().evoked.size(), 1);
        const Evoked& evoked = averaging.evoked().evoked.front();
        MNE_COMPARE(evoked.nave, 4);
        MNE_COMPARE(evoked.comment, "1");
        // Sample i is at (i - pre) / sfreq, like mne.Epochs times
        MNE_COMPARE(evoked.times.size(), 100);
        for (int i = 0; i < evoked.times.size(); ++i)
            MNE_VERIFY2(std::fabs(evoked.times(i) - (i - 20) / 1000.0f) < 1e-6f, std::format("{}", i));
        MNE_COMPARE(evoked.first, -20);
        MNE_COMPARE(evoked.last, 79);
        MNE_COMPARE(evoked.baseline.first, -0.020f);
        MNE_COMPARE(evoked.baseline.second, -0.005f);
        MNE_VERIFY(std::fabs(evoked.data(0, 10)) < 1e-12);
        MNE_VERIFY(std::fabs(evoked.data(0, 60) - 1.5) < 1e-12);

        // Without a baseline the same epochs average to the raw values at once
        EvokedStream::Settings settings = averaging.settings();
        settings.baseline.reset();
        averaging.set_settings(settings);
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 4);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 10) - 1.0) < 1e-12);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 60) - 2.5) < 1e-12);
    }

    void rtAveraging_settingsKeepOrDropTheEpochs()
    {
        std::shared_ptr<Info> info = createSyntheticInfo(1, 1000.0f);
        EvokedStream averaging(info, {.pre_stim = 10, .post_stim = 40, .trigger_channel = 1, .averages = 3});
        for (int k = 1; k <= 3; ++k) {
            MatrixXd block = MatrixXd::Zero(2, 200);
            block.row(0).segment(50, 100).setConstant(k);
            block(1, 50) = 1.0;
            MNE_COMPARE(averaging.update(block), std::vector<int>{1});
        }
        MNE_COMPARE(averaging.evoked().evoked.front().data.cols(), 50);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 20) - 2.0) < 1e-12);

        // Fewer averages keep the newest epochs
        EvokedStream::Settings settings = averaging.settings();
        settings.averages = 2;
        averaging.set_settings(settings);
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 2);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 20) - 2.5) < 1e-12);

        // Another epoch length drops them
        settings.post_stim = 30;
        averaging.set_settings(settings);
        MNE_VERIFY(averaging.evoked().evoked.empty());
        MatrixXd block = MatrixXd::Zero(2, 200);
        block.row(0).segment(50, 100).setConstant(7.0);
        block(1, 50) = 1.0;
        MNE_COMPARE(averaging.update(block), std::vector<int>{1});
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 1);
        MNE_COMPARE(averaging.evoked().evoked.front().data.cols(), 40);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 20) - 7.0) < 1e-12);

        averaging.reset();
        MNE_VERIFY(averaging.evoked().evoked.empty());
    }

    void rtAveraging_countsEveryOnsetOnce()
    {
        // The MEG channel carries the onset sample, so each epoch averages to its own trigger time
        std::shared_ptr<Info> info = createSyntheticInfo(1, 1000.0f);
        EvokedStream averaging(info, {.pre_stim = 5, .post_stim = 60, .trigger_channel = 1, .averages = 100});
        MatrixXd stream = MatrixXd::Zero(2, 1000);
        stream.row(0) = RowVectorXd::LinSpaced(1000, 0.0, 999.0);
        // Two onsets of one code 30 samples apart, a pulse longer than 100 samples, a code change
        // without a return to zero, and a pulse that starts on the first sample of a block
        const std::vector<std::pair<int, int>> pulses{{100, 110}, {130, 140}, {300, 520}, {600, 640}, {800, 820}};
        for (const auto& [from, to] : pulses)
            stream.row(1).segment(from, to - from).setConstant(2.0);
        stream.row(1).segment(620, 20).setConstant(3.0);
        std::vector<int> changed;
        for (int start = 0; start < stream.cols(); start += 100) {
            for (int code : averaging.update(stream.middleCols(start, 100)))
                changed.push_back(code);
        }
        // The epochs at 100 and 130 complete in the same block
        MNE_COMPARE(changed, (std::vector<int>{2, 2, 2, 2}));

        const Evoked& evoked = averaging.evoked().evoked.front();
        MNE_COMPARE(evoked.nave, 5);
        const double meanOnset = (100.0 + 130.0 + 300.0 + 600.0 + 800.0) / 5.0;
        MNE_VERIFY(std::fabs(evoked.data(0, 5) - meanOnset) < 1e-9);
    }

    void rtAveraging_skipsIncompleteAndRejectedEpochs()
    {
        std::shared_ptr<Info> info = createSyntheticInfo(1, 1000.0f);
        EvokedStream averaging(info, {.pre_stim = 20, .post_stim = 30, .trigger_channel = 1, .averages = 10, .reject = {{"mag", 4e-12}}});
        MatrixXd stream = MatrixXd::Zero(2, 400);
        // The first onset lacks pre-stimulus data, the second carries a 5 pT jump
        for (int onset : {10, 100, 200})
            stream(1, onset) = 1.0;
        stream(0, 110) = 5e-12;
        stream.row(0).segment(200, 30).array() += 1e-12;
        for (int start = 0; start < stream.cols(); start += 40)
            (void)averaging.update(stream.middleCols(start, std::min<int>(40, static_cast<int>(stream.cols()) - start)));

        MNE_COMPARE(averaging.evoked().evoked.size(), 1);
        const Evoked& evoked = averaging.evoked().evoked.front();
        MNE_COMPARE(evoked.nave, 1);
        MNE_VERIFY(std::fabs(evoked.data(0, 20) - 1e-12) < 1e-24);
    }

    void rtAveraging_movingWindowStaysExact()
    {
        // A long run of a short window must equal the mean of the newest epochs
        std::shared_ptr<Info> info = createSyntheticInfo(1, 1000.0f);
        EvokedStream averaging(info, {.pre_stim = 0, .post_stim = 10, .trigger_channel = 1, .averages = 3});
        std::seed_seq seed{7}; // fixed on purpose: the check needs reproducible amplitudes
        std::mt19937 gen(seed);
        std::uniform_real_distribution<double> amplitude(-1e6, 1e6);
        std::vector<double> amplitudes;
        for (int k = 0; k < 500; ++k) {
            MatrixXd block = MatrixXd::Zero(2, 20);
            amplitudes.push_back(k % 10 == 0 ? amplitude(gen) : amplitude(gen) * 1e-6);
            block.row(0).setConstant(amplitudes.back());
            block(1, 5) = 1.0;
            (void)averaging.update(block);
        }
        const double expected = (amplitudes[497] + amplitudes[498] + amplitudes[499]) / 3.0;
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 3);
        MNE_VERIFY(std::fabs(averaging.evoked().evoked.front().data(0, 0) - expected) < 1e-12 * std::fabs(expected) + 1e-15);

        // Shrink across the wrap, then grow again: discarded epochs must not return.
        auto settings = averaging.settings();
        settings.averages = 1;
        averaging.set_settings(settings);
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 1);
        MNE_COMPARE(averaging.evoked().evoked.front().data(0, 0), amplitudes.back());
        settings.averages = 3;
        averaging.set_settings(settings);
        MatrixXd next = MatrixXd::Zero(2, 20);
        next.row(0).setConstant(4.0);
        next(1, 5) = 1.0;
        MNE_COMPARE(averaging.update(next), std::vector<int>{1});
        MNE_COMPARE(averaging.evoked().evoked.front().nave, 2);
        MNE_COMPARE(averaging.evoked().evoked.front().data(0, 0), (amplitudes.back() + 4.0) / 2.0);
    }

    //=========================================================================
    // Info synthetic - coverage for Info methods
    //=========================================================================
    void fiffInfo_syntheticChannels()
    {
        std::shared_ptr<Info> info = createSyntheticInfo(20, 1000.0f);
        MNE_COMPARE(info->nchan, 21); // 20 MEG + 1 STI
        MNE_VERIFY(mne::test::fuzzy_compare(info->sfreq, 1000.0f));
    }

    //=========================================================================
    // DATA-DRIVEN: EvokedStream streamed in blocks == offline average at the stim onsets
    //=========================================================================
    void data_rtAveraging_matchesOfflineAverage()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();
        std::shared_ptr<Info> info = std::make_shared<Info>(raw.info);
        const int stiIdx = mne::index_of(info->ch_names, "STI 014");
        MNE_VERIFY(stiIdx >= 0);
        MatrixXd data, times;
        MNE_VERIFY(raw.read_raw_segment(data, times));

        const int pre = 50;
        const int post = 100;
        const int block = 173;
        const MatrixXi events = deriveStimEvents(raw);
        const int code = events(0, 2);
        MatrixXd expected = MatrixXd::Zero(data.rows(), pre + post);
        int nave = 0;
        for (int row = 0; row < events.rows(); ++row) {
            const int onset = events(row, 0) - raw.first_samp;
            if (events(row, 2) == code && events(row, 1) == 0 && onset >= pre && onset + post <= data.cols()) {
                expected += data.middleCols(onset - pre, pre + post);
                ++nave;
            }
        }
        MNE_VERIFY(nave > 3);
        expected /= nave;

        EvokedStream averaging(info, {.pre_stim = pre, .post_stim = post, .trigger_channel = stiIdx, .averages = 1000});
        for (int start = 0; start < data.cols(); start += block)
            (void)averaging.update(data.middleCols(start, std::min<Index>(block, data.cols() - start)));

        Evoked evoked;
        for (const Evoked& candidate : averaging.evoked().evoked) {
            if (candidate.comment == std::to_string(code))
                evoked = candidate;
        }
        MNE_COMPARE(evoked.nave, nave);
        const MatrixXd diff = evoked.data - expected;
        for (int ch = 0; ch < data.rows(); ++ch) {
            const double scale = expected.row(ch).cwiseAbs().maxCoeff();
            MNE_VERIFY2(diff.row(ch).cwiseAbs().maxCoeff() <= 1e-9 * scale + 1e-30, info->ch_names.at(ch).c_str());
        }
    }

    //=========================================================================
    // DATA-DRIVEN: Filter real raw data
    //=========================================================================
    void data_filterRealRawData()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("Raw file not found");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();

        // Read a small segment
        MatrixXd data, times;
        fiff_int_t from = raw.first_samp;
        fiff_int_t to = std::min(raw.first_samp + 1000, raw.last_samp);
        if (!raw.read_raw_segment(data, times, from, to))
            MNE_SKIP("Segment read failed");

        // Apply bandpass filter to a subset of channels
        int nCh = std::min(10, (int)data.rows());
        MatrixXd subset = data.topRows(nCh);

        FilterKernel kernel = FilterKernel("data_bp", 2, // BPF=2
                                           256, 10.0 / raw.info.sfreq, 30.0 / raw.info.sfreq, 1.0 / raw.info.sfreq,
                                           raw.info.sfreq, 0);

        MatrixXd filtered = subset;
        // Apply filter row-by-row
        for (int r = 0; r < filtered.rows(); ++r) {
            RowVectorXd row = filtered.row(r);
            kernel.apply_fft_filter(row);
            filtered.row(r) = row;
        }

        MNE_VERIFY(filtered.allFinite());
        MNE_COMPARE(filtered.rows(), (Index)nCh);
    }

    //=========================================================================
    // DATA-DRIVEN: Compute an evoked response from raw-trigger events
    //=========================================================================
    void data_computeAverageFromRawEvents()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("Raw file not found");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();
        const MatrixXi events = deriveStimEvents(raw);
        MNE_VERIFY(events.rows() > 0);

        const std::vector<int> codes = uniqueEventCodes(events, 1);
        MNE_VERIFY(!codes.empty());

        const Evoked evoked = Epochs::computeAverage(raw,
                                                     events,
                                                     -0.1f,
                                                     0.3f,
                                                     codes.front(),
                                                     true,
                                                     -0.1f,
                                                     0.0f,
                                                     {});

        MNE_VERIFY(evoked.data.size() > 0);
        MNE_COMPARE(evoked.data.rows(), static_cast<Index>(raw.info.nchan));
        MNE_VERIFY(evoked.nave > 0);
        MNE_VERIFY(std::abs(evoked.baseline.first + 0.1f) < 1e-6f);
        MNE_VERIFY(std::abs(evoked.baseline.second - 0.0f) < 1e-6f);
        // Like mne's Evoked.first/last: the samples of tmin and tmax relative to the event
        const int from = static_cast<int>(std::lround(-0.1 * raw.info.sfreq));
        const int to = static_cast<int>(std::lround(0.3 * raw.info.sfreq));
        MNE_COMPARE(evoked.first, from);
        MNE_COMPARE(evoked.last, to);
        MNE_COMPARE(evoked.data.cols(), static_cast<Index>(to - from + 1));
        // Without a matching event there is nothing to average
        MNE_COMPARE(Epochs::computeAverage(raw, events, -0.1f, 0.3f, 9999, false, 0.0f, 0.0f, {}).data.size(), Index(0));

        // Filtered epochs are the epochs of the filtered recording, sampled like mne.Epochs
        const RowVectorXi picks = RowVectorXi::LinSpaced(raw.info.nchan, 0, raw.info.nchan - 1);
        const FilterKernel kernel("data_bp", 2, 256, 10.0 / raw.info.sfreq, 30.0 / raw.info.sfreq, 1.0 / raw.info.sfreq, raw.info.sfreq, 0);
        const Evoked filtered = mne::compute_filtered_average(raw, events, -0.1f, 0.3f, codes.front(), true, -0.1f, 0.0f, {}, kernel);
        MatrixXd all, allTimes;
        MNE_VERIFY(raw.read_raw_segment(all, allTimes, raw.first_samp, raw.last_samp, picks));
        const MatrixXd allFiltered = mne::filter_data(all, kernel);
        const int delay = kernel.filter_order() / 2;
        MatrixXd sum = MatrixXd::Zero(all.rows(), to - from + 1);
        int nave = 0;
        for (int e = 0; e < events.rows(); ++e) {
            const int start = events(e, 0) + from - raw.first_samp;
            if (events(e, 1) != 0 || events(e, 2) != codes.front() || start < delay || start + (to - from) + delay > raw.last_samp - raw.first_samp)
                continue;
            MatrixXd epoch = allFiltered.middleCols(start, to - from + 1);
            epoch.colwise() -= epoch.leftCols(1 - from).rowwise().mean();
            sum += epoch;
            ++nave;
        }
        MNE_VERIFY(nave > 1);
        MNE_COMPARE(filtered.nave, nave);
        MNE_COMPARE(filtered.first, from);
        MNE_COMPARE(filtered.last, to);
        MNE_COMPARE(filtered.data.cols(), sum.cols());
        MNE_VERIFY2((filtered.data - sum / nave).cwiseAbs().maxCoeff() < 1e-6 * sum.cwiseAbs().maxCoeff() / nave,
                    std::format("{}", (filtered.data - sum / nave).cwiseAbs().maxCoeff()));
        MNE_VERIFY(std::abs(filtered.baseline.first + 0.1f) < 1e-6f);
        MNE_COMPARE(mne::compute_filtered_average(raw, events, -0.1f, 0.3f, 9999, false, 0.0f, 0.0f, {}, kernel).data.size(), Index(0));
    }

    //=========================================================================
    // DATA-DRIVEN: Compute a multi-condition evoked set from raw-trigger events
    //=========================================================================
    void data_averageCategoriesFromRawEvents()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("Raw file not found");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();
        const MatrixXi events = deriveStimEvents(raw);
        MNE_VERIFY(events.rows() > 0);

        const std::vector<int> codes = uniqueEventCodes(events, 4);
        MNE_VERIFY(codes.size() >= 2);

        mne::StringList comments;
        for (int code : codes) {
            comments.push_back(std::format("event_{}", code));
        }

        const EvokedSet evokedSet = Epochs::averageCategories(raw,
                                                              events,
                                                              codes,
                                                              comments,
                                                              -0.1f,
                                                              0.3f,
                                                              {},
                                                              std::make_pair(-0.1f, 0.0f),
                                                              false);

        MNE_COMPARE(evokedSet.evoked.size(), codes.size());
        for (int index = 0; index < std::ssize(evokedSet.evoked); ++index) {
            MNE_VERIFY(evokedSet.evoked.at(index).data.size() > 0);
            MNE_COMPARE(evokedSet.evoked.at(index).comment, comments.at(index));
            MNE_VERIFY(evokedSet.evoked.at(index).nave > 0);
        }
    }

    //=========================================================================
    // DATA-DRIVEN: Compute covariance from raw-trigger events
    //=========================================================================
    void data_computeCovarianceFromRawEvents()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("Raw file not found");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();
        const MatrixXi events = deriveStimEvents(raw);
        MNE_VERIFY(events.rows() > 0);

        const std::vector<int> codes = uniqueEventCodes(events, 4);
        MNE_VERIFY(!codes.empty());

        const Covariance cov = Covariance::compute_from_epochs(raw,
                                                               events,
                                                               codes,
                                                               -0.2f,
                                                               0.0f,
                                                               -0.2f,
                                                               0.0f,
                                                               true,
                                                               true);

        MNE_VERIFY(!cov.empty());
        MNE_COMPARE(cov.dim, raw.info.nchan);
        MNE_COMPARE(cov.data.rows(), static_cast<Index>(raw.info.nchan));
        MNE_COMPARE(cov.data.cols(), static_cast<Index>(raw.info.nchan));
        MNE_VERIFY(cov.nfree > 0);
    }

    //=========================================================================
    // DATA-DRIVEN: Detect triggers in real raw data
    //=========================================================================
    void data_detectTriggers()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("Raw file not found");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();
        MatrixXd data, times;
        MNE_VERIFY(raw.read_raw_segment(data, times));
        const int stiIdx = mne::index_of(raw.info.ch_names, "STI 014");
        MNE_VERIFY(stiIdx >= 0);

        // Rising stim onsets with their codes, as read from the stim channel directly
        const MatrixXi events = deriveStimEvents(raw);
        std::vector<TriggerEdge> expected;
        for (int row = 0; row < events.rows(); ++row) {
            if (events(row, 1) == 0)
                expected.push_back({static_cast<int>(events(row, 0) - raw.first_samp), static_cast<double>(events(row, 2))});
        }
        MNE_VERIFY(expected.size() > 10);

        MNE_VERIFY(mne::detect_trigger_flanks_max(data, stiIdx, 0, 0.5, false, 20) == expected);
    }

    //=========================================================================
    // DATA-DRIVEN: Read evoked and verify structure
    //=========================================================================
    void data_evokedSetReadAndPick()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Evoked file not found");

        EvokedSet evokedSet = read_evokeds(path).value();
        MNE_VERIFY(evokedSet.evoked.size() > 0);

        // Pick first 50 channels
        StringList picks;
        for (int i = 0; i < std::min(50, evokedSet.info.nchan); ++i)
            picks.push_back(evokedSet.info.ch_names[i]);

        EvokedSet picked = evokedSet.pick_channels(picks);
        MNE_COMPARE(picked.info.nchan, picks.size());
    }

    void cleanupTestCase()
    {
    }
};

MNE_TEST_MAIN(TestEngineEvokedStream, MNE_TEST(rtAveraging_baselineAndTimes), MNE_TEST(rtAveraging_settingsKeepOrDropTheEpochs), MNE_TEST(rtAveraging_countsEveryOnsetOnce), MNE_TEST(rtAveraging_skipsIncompleteAndRejectedEpochs), MNE_TEST(rtAveraging_movingWindowStaysExact), MNE_TEST(fiffInfo_syntheticChannels), MNE_TEST(data_rtAveraging_matchesOfflineAverage), MNE_TEST(data_filterRealRawData), MNE_TEST(data_computeAverageFromRawEvents), MNE_TEST(data_averageCategoriesFromRawEvents), MNE_TEST(data_computeCovarianceFromRawEvents), MNE_TEST(data_detectTriggers), MNE_TEST(data_evokedSetReadAndPick))
