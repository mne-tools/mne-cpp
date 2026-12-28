// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <filesystem>
#include <format>
#include <memory>
#include <utility>
#include <vector>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <Eigen/Dense>

#include <mne/dsp/filter/filter_kernel.h>
#include <mne/dsp/filter/overlap_add_filter.h>
#include <mne/dsp/trigger_edge.h>
#include <mne/core/raw.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

class TestFilterData
{
private:
    RowVectorXi makePicks(int nCh)
    {
        RowVectorXi picks(nCh);
        for (int i = 0; i < nCh; ++i)
            picks(i) = i;
        return picks;
    }

public:
    //=========================================================================
    // filter_data - various filter types with explicit picks
    //=========================================================================
    void filterData_lpfMultiChannel()
    {
        int nCh = 4, N = 512;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        MatrixXd filtered = filter_data(data, 0, 40.0, 0.0, 5.0, 1000.0, 128, 0, picks);
        MNE_COMPARE(filtered.rows(), nCh);
        MNE_COMPARE(filtered.cols(), N);
    }

    void filterData_hpfMultiChannel()
    {
        int nCh = 3, N = 512;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        MatrixXd filtered = filter_data(data, 1, 0.0, 5.0, 2.0, 1000.0, 128, 0, picks);
        MNE_COMPARE(filtered.rows(), nCh);
    }

    void filterData_bpfMultiChannel()
    {
        int nCh = 3, N = 512;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        MatrixXd filtered = filter_data(data, 2, 20.0, 10.0, 5.0, 1000.0, 128, 0, picks);
        MNE_COMPARE(filtered.rows(), nCh);
    }

    void filterData_withKernelObj()
    {
        int nCh = 3, N = 512;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        FilterKernel fk("LPF", 0, 128, 0.2, 0.0, 0.01, 1000.0, 0);
        MatrixXd filtered = filter_data(data, fk, picks);
        MNE_COMPARE(filtered.rows(), nCh);

        // Default picks must mean every channel; Eigen's integer LinSpaced(n, 0, n) overruns only for n <= 2
        const MatrixXd twoChannels = data.topRows(2);
        const MatrixXd allChannels = filter_data(twoChannels, fk);
        MNE_VERIFY((allChannels - filtered.topRows(2)).cwiseAbs().maxCoeff() < 1e-12);
    }

    void filterData_keepOverhead()
    {
        int nCh = 2, N = 256;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        FilterKernel fk("LPF", 0, 64, 0.2, 0.0, 0.01, 1000.0, 0);
        MatrixXd filtered = filter_data(data, fk, picks, true, true);
        MNE_COMPARE(filtered.rows(), nCh);
        MNE_VERIFY(filtered.cols() >= N);
    }

    //=========================================================================
    // filter_data_block
    //=========================================================================
    void filterDataBlock_multiChannel()
    {
        int nCh = 3, N = 256;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        FilterKernel fk("LPF", 0, 32, 0.2, 0.0, 0.01, 1000.0, 0);
        MatrixXd filtered = filter_data_block(data, picks, fk, false);
        MNE_COMPARE(filtered.rows(), nCh);
    }

    void filterDataBlock_threaded()
    {
        int nCh = 4, N = 256;
        MatrixXd data = MatrixXd::Random(nCh, N);
        RowVectorXi picks = makePicks(nCh);

        FilterKernel fk("LPF", 0, 32, 0.2, 0.0, 0.01, 1000.0, 0);
        MatrixXd filtered = filter_data_block(data, picks, fk, true);
        MNE_COMPARE(filtered.rows(), nCh);
    }

    //=========================================================================
    // OverlapAddFilter - continuous streaming filter
    //=========================================================================
    void filterOverlapAdd_paramsCtor()
    {
        OverlapAddFilter filter;
        int nCh = 3;
        RowVectorXi picks = makePicks(nCh);

        MatrixXd block = MatrixXd::Random(nCh, 256);
        MatrixXd result = filter.calculate(block, 0, 40.0, 0.0, 5.0, 1000.0, 128, 0, picks);
        MNE_COMPARE(result.rows(), nCh);
    }

    void filterOverlapAdd_multipleBlocks()
    {
        OverlapAddFilter filter;
        int nCh = 3;
        RowVectorXi picks = makePicks(nCh);
        FilterKernel fk("LPF", 0, 32, 0.2, 0.0, 0.01, 1000.0, 0);

        for (int b = 0; b < 5; ++b) {
            MatrixXd block = MatrixXd::Random(nCh, 256);
            MatrixXd result = filter.calculate(block, fk, picks);
            MNE_COMPARE(result.rows(), nCh);
        }

        filter.reset();
    }

    void filterOverlapAdd_reverseBlocks()
    {
        // At 256 Hz, the causal record lags by 16 samples (62.5 ms). Impulses on either side
        // of the join must add, while the trigger retains its alignment with the EEG.
        const FilterKernel kernel("LPF", 0, 32, 0.25, 0.0, 0.0625, 256.0, 0);
        const RowVectorXi picks = RowVectorXi::Zero(1);
        MatrixXd data = MatrixXd::Zero(2, 128);
        data(0, 95) = 2e-6;
        data(0, 96) = -1e-6;
        data(1, 96) = 7;
        MatrixXd expected = MatrixXd::Zero(2, 160);
        expected.row(0).segment(95, 32) = 2e-6 * kernel.coefficients();
        expected.row(0).segment(96, 32) -= 1e-6 * kernel.coefficients();
        expected(1, 112) = 7;

        OverlapAddFilter filter;
        const MatrixXd end = filter.calculate(data.rightCols(32), kernel, picks, false, false);
        const MatrixXd start = filter.calculate(data.leftCols(96), kernel, picks, false, false, true);
        MatrixXd joined(2, 160);
        joined << start, end;
        MNE_COMPARE(joined.row(1), expected.row(1));
        MNE_VERIFY((joined.row(0) - expected.row(0)).cwiseAbs().maxCoeff() < 1e-18);
    }

    void filterOverlapAdd_shortBlocks()
    {
        const FilterKernel kernel("LPF", 0, 32, 0.25, 0.0, 0.0625, 256.0, 0);
        const MatrixXd data = MatrixXd::Random(2, 31);
        const RowVectorXi picks = RowVectorXi::Zero(1);
        MNE_COMPARE(filter_data(data, kernel, picks), data);
        MNE_COMPARE(filter_data(data, 0, 32.0, 0.0, 8.0, 256.0, 32), data);
        MNE_COMPARE(filter_data_block(data, picks, kernel), data);
        OverlapAddFilter filter;
        MNE_COMPARE(filter.calculate(data, kernel, picks), data);
        MNE_COMPARE(filter.calculate(data, 0, 32.0, 0.0, 8.0, 256.0, 32), data);
    }

    //=========================================================================
    // DetectTrigger
    //=========================================================================
    void detectTrigger_flatSignal()
    {
        MatrixXd data = MatrixXd::Zero(1, 1000);
        MNE_VERIFY(detect_trigger_flanks_max(data, 0, 0, 0.5, true).empty());
    }

    void detectTrigger_singlePulse()
    {
        MatrixXd data = MatrixXd::Zero(1, 100);
        data(0, 50) = 1.0;
        data(0, 51) = 1.0;
        data(0, 52) = 1.0;

        MNE_VERIFY(detect_trigger_flanks_max(data, 0, 0, 0.5, true) == (std::vector<TriggerEdge>{{50, 1.0}}));
    }

    void detectTrigger_gradient()
    {
        MatrixXd data = MatrixXd::Zero(1, 100);
        for (int i = 0; i < 100; ++i) {
            data(0, i) = (i < 50) ? 0.0 : 1.0;
        }

        const auto triggers = detect_trigger_flanks_grad(data, std::vector<int>{0}, 0, 0.5, TriggerEdgeDirection::Rising);
        MNE_VERIFY(triggers.at(0) == (std::vector<TriggerEdge>{{50, 1.0}}));
    }

    //=========================================================================
    // filter_file from raw data
    //=========================================================================
private:
    static Info eegInfo()
    {
        Info info;
        ChannelInfo eeg;
        eeg.ch_name = "EEG 001";
        eeg.kind = FIFFV_EEG_CH;
        eeg.unit = FIFF_UNIT_V;
        eeg.cal = eeg.range = 1.0f;
        info.chs = {eeg};
        info.ch_names = {eeg.ch_name};
        info.nchan = 1;
        info.sfreq = 256.0f;
        return info;
    }

public:
    void filteredAverage_recordingEdges()
    {
        // MNE-Python 1.13.2: convolve with [1/4, 1/2, 1/4] in 'same' mode, then
        // Epochs(..., tmin=-8/256, tmax=8/256, baseline=None, reject=dict(eeg=5e-6)).
        mne::TemporaryDirectory dir;
        MNE_VERIFY(dir.is_valid());
        const auto input = dir.file_path("epochs_raw.fif");
        MatrixXd data = MatrixXd::Zero(1, 256);
        data(0, 8) = 2e-6;
        data(0, 128) = 100e-6;
        data(0, 247) = 4e-6;
        MNE_VERIFY(save_raw(input, eegInfo(), 512, data).has_value());
        const auto raw = read_raw_fif(input);
        MNE_VERIFY(raw.has_value());
        MatrixXi events(4, 3);
        events << 520, 0, 2, 640, 0, 2, 759, 0, 2, 800, 0, 2;
        FilterKernel kernel("LPF", 0, 32, 0.25, 0.0, 0.0625, 256.0, 0);
        RowVectorXd taps = RowVectorXd::Zero(32);
        taps.segment(15, 3) << 0.25, 0.5, 0.25;
        kernel.set_coefficients(taps);
        const Evoked average = compute_filtered_average(*raw, events, -8.0f / 256, 8.0f / 256, 2, false, 0, 0, {{"eeg", 5e-6}}, kernel);
        MNE_COMPARE(average.nave, 2);
        MNE_COMPARE(average.data.cols(), Index{17});
        MNE_COMPARE(average.times(0), -0.03125f);
        MNE_COMPARE(average.times(8), 0.0f);
        MNE_COMPARE(average.times(16), 0.03125f);
        RowVectorXd expected = RowVectorXd::Zero(17);
        expected.segment(7, 3) << 0.75e-6, 1.5e-6, 0.75e-6;
        MNE_VERIFY((average.data.row(0) - expected).cwiseAbs().maxCoeff() < 1e-13);
        // A one-sample epoch has less than a kernel length of context at either edge.
        const Evoked peak = compute_filtered_average(*raw, events, 0, 0, 2, false, 0, 0, {}, kernel);
        MNE_COMPARE(peak.nave, 3);
        MNE_VERIFY(std::abs(peak.data(0, 0) - (2 + 100 + 4) * 0.5e-6 / 3) < 1e-12);
    }

    void filteredAverage_pickedClock()
    {
        TemporaryDirectory dir;
        const auto path = dir.file_path("picked_raw.fif");
        auto info = eegInfo();
        auto eye = info.chs.front();
        eye.kind = FIFFV_EOG_CH;
        eye.ch_name = "EOG 001";
        info.chs.push_back(eye);
        info.ch_names.push_back(eye.ch_name);
        info.nchan = 2;
        MatrixXd data = MatrixXd::Zero(2, 128);
        data(1, 32) = 80e-6;
        data(1, 96) = 2e-6;
        MNE_VERIFY(save_raw(path, info, 512, data).has_value());
        const auto raw = read_raw_fif(path);
        MNE_VERIFY(raw.has_value());
        MatrixXi events(2, 3);
        events << 544, 0, 2, 608, 0, 2;
        FilterKernel kernel("LPF", 0, 32, 0.25, 0.0, 0.0625, 256.0, 0);
        RowVectorXd taps = RowVectorXd::Zero(32);
        taps(16) = 1;
        kernel.set_coefficients(taps);
        // At 256 Hz, MNE-Python rounds [-2.5, 2.5] samples to [-2, 2]. Only the second EOG epoch survives.
        const RowVectorXi picks = RowVectorXi::Constant(1, 1);
        const auto average = compute_filtered_average(*raw, events, -2.5f / 256, 2.5f / 256, 2, false, 0, 0, {{"eog", 50e-6}}, kernel, {}, picks);
        MNE_COMPARE(average.nave, 1);
        MNE_COMPARE(average.info.ch_names, StringList{"EOG 001"});
        MNE_COMPARE(average.first, -2);
        MNE_COMPARE(average.last, 2);
        MNE_COMPARE(average.data.cols(), Index{5});
        MNE_COMPARE(average.times(2), 0.0f);
        MNE_VERIFY(std::abs(average.data(0, 2) - 2e-6) < 1e-13);
    }

    void filterFile_inclusiveSamples()
    {
        const Info info = eegInfo();
        const int first = 512;
        // An impulse at the last sample tests the tail of the recording, including odd tap counts.
        for (const auto& [taps, count] : {std::pair{32, 65}, {33, 33}, {33, 132}, {32, 31}}) {
            mne::TemporaryDirectory dir;
            MNE_VERIFY(dir.is_valid());
            const auto input = dir.file_path("impulse_raw.fif");
            const auto output = dir.file_path("filtered_raw.fif");
            MatrixXd data = MatrixXd::Zero(1, count);
            data(0, count / 2) = -2e-6;
            data(0, count - 1) = 4e-6;
            MNE_VERIFY(save_raw(input, info, first, data).has_value());
            auto source = read_raw_fif(input);
            MNE_VERIFY(source.has_value());
            auto raw = std::make_shared<Raw>(std::move(*source));
            const FilterKernel kernel("LPF", 0, taps, 0.25, 0.0, 0.0625, info.sfreq, 0);
            if (count < taps) {
                MNE_VERIFY(!filter_file(output, raw, kernel));
                MNE_VERIFY(!std::filesystem::exists(output));
                continue;
            }
            MNE_VERIFY(filter_file(output, raw, kernel));
            const auto filtered = read_raw_fif(output);
            MNE_VERIFY(filtered.has_value());
            MNE_COMPARE(filtered->first_samp, first);
            MNE_COMPARE(filtered->last_samp, first + count - 1);
            MNE_COMPARE(filtered->info.sfreq, info.sfreq);
            MatrixXd result, times;
            MNE_VERIFY(filtered->read_raw_segment(result, times));
            MNE_COMPARE(times(0, 0), 2.0);
            MNE_COMPARE(times(0, count - 1), 2.0 + (count - 1) / 256.0);
            RowVectorXd expected = RowVectorXd::Zero(count);
            expected.segment(count / 2 - taps / 2, taps) = -2e-6 * kernel.coefficients();
            expected.tail(taps / 2 + 1) += 4e-6 * kernel.coefficients().head(taps / 2 + 1);
            MNE_VERIFY((result.row(0) - expected).cwiseAbs().maxCoeff() < 2e-13); // FIFF single precision, volts
            const MatrixXd offline = filter_data(data, kernel);
            MNE_VERIFY((offline.row(0) - expected).cwiseAbs().maxCoeff() < 1e-18);
        }
    }

    void filterFile_fromRawData()
    {
        const std::filesystem::path rawPath = mne::executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(rawPath)) {
            MNE_SKIP("Sample raw file not found");
        }
        auto raw = std::make_shared<Raw>(read_raw_fif(rawPath).value());

        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        const std::filesystem::path outPath = tmpDir.file_path("filtered.fif");

        RowVectorXi picks(3);
        picks << 0, 1, 2;
        FilterKernel fk("LPF", 0, 64, 0.2, 0.0, 0.01, raw->info.sfreq, 0);
        bool ok = filter_file(outPath, raw, fk, picks);
        MNE_VERIFY(ok);

        // Same samples, and the channels not picked are copied unchanged at their own times
        Raw filtered = read_raw_fif(outPath).value();
        MNE_COMPARE(filtered.first_samp, raw->first_samp);
        MNE_COMPARE(filtered.last_samp, raw->last_samp);
        MatrixXd a, b, t;
        MNE_VERIFY(raw->read_raw_segment(a, t, raw->first_samp, raw->last_samp));
        MNE_VERIFY(filtered.read_raw_segment(b, t, raw->first_samp, raw->last_samp));
        const int stim = static_cast<int>(mne::index_of(raw->info.ch_names, "STI 014"));
        MNE_VERIFY(stim >= 0);
        MNE_COMPARE(b.row(stim), a.row(stim));
        MNE_VERIFY((b.row(3) - a.row(3)).cwiseAbs().maxCoeff() <= 1e-6 * a.row(3).cwiseAbs().maxCoeff());
        // Block-wise overlap-add gives the picked channels the same values as filtering the whole recording at once
        const MatrixXd whole = filter_data(a.topRows(3), fk, picks, false, false);
        MNE_COMPARE(whole.cols(), a.cols());
        MNE_VERIFY2((b.topRows(3) - whole).cwiseAbs().maxCoeff() <= 1e-4 * whole.cwiseAbs().maxCoeff(),
                    std::format("{}", (b.topRows(3) - whole).cwiseAbs().maxCoeff() / whole.cwiseAbs().maxCoeff()));

        MNE_VERIFY(!filter_file(tmpDir.file_path("no/such/dir/out.fif"), raw, fk, picks));
    }
};

MNE_TEST_MAIN(TestFilterData, MNE_TEST(filterData_lpfMultiChannel), MNE_TEST(filterData_hpfMultiChannel), MNE_TEST(filterData_bpfMultiChannel), MNE_TEST(filterData_withKernelObj), MNE_TEST(filterData_keepOverhead), MNE_TEST(filterDataBlock_multiChannel), MNE_TEST(filterDataBlock_threaded), MNE_TEST(filterOverlapAdd_paramsCtor), MNE_TEST(filterOverlapAdd_multipleBlocks), MNE_TEST(filterOverlapAdd_reverseBlocks), MNE_TEST(filterOverlapAdd_shortBlocks), MNE_TEST(detectTrigger_flatSignal), MNE_TEST(detectTrigger_singlePulse), MNE_TEST(detectTrigger_gradient), MNE_TEST(filteredAverage_recordingEdges), MNE_TEST(filteredAverage_pickedClock), MNE_TEST(filterFile_inclusiveSamples), MNE_TEST(filterFile_fromRawData))
