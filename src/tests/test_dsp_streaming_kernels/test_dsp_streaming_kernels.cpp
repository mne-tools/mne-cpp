//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_streaming_kernels.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Causal streaming kernels of mne_dsp, including alpha feedback, and flushing denormals (T14.5, T32.1).
 *
 * Each streaming kernel equals its block-free reference for any split into blocks: FIRStreamFilter (direct
 * bit-identical, FFT overlap-add within 1e-12) against fir_filter_causal(), RecursiveCovariance within 1e-12 against
 * exponentially_weighted_covariance(), the rank-one updates against the recomputed matrices. Their per-block
 * functions allocate nothing (counted). minimum_phase_fir() equals scipy.signal.minimum_phase(h, "homomorphic",
 * half=False). A decaying IIR tail produces denormal numbers unless DenormalFlushScope flushes them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/allocation_counter.h"
#include <mne/base/denormal_flush.h>
#include <mne/dsp/alpha_feedback_p.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/filter/fir_stream_filter.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/dsp/rank_one_update.h>
#include <mne/dsp/recursive_covariance.h>
#include <mne/math/matrix.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <stdexcept>
#include <vector>
#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/** firwin(31, 0.2) of scipy 1.16. */
constexpr std::array<double, 31> kLinearPhase{
    6.226492714606383e-19, 0.001201426375882776, 0.0027843278479828945, 0.004227316085446902, 0.0039427634127764104, -2.412765926909971e-18,
    -0.008256777292656484, -0.01858321013023596, -0.025389820435008308, -0.021235308698378603, 5.992999237808639e-18, 0.039588112570909856,
    0.09188887702052764, 0.14509908103158412, 0.18490287856182103, 0.1996606672986955, 0.18490287856182103, 0.14509908103158412,
    0.09188887702052764, 0.039588112570909856, 5.9929992378086404e-18, -0.021235308698378603, -0.025389820435008318, -0.018583210130235967,
    -0.008256777292656484, -2.4127659269099737e-18, 0.003942763412776414, 0.004227316085446902, 0.0027843278479828958, 0.001201426375882776,
    6.226492714606383e-19};

/** scipy.signal.minimum_phase(firwin(31, 0.2), "homomorphic", half=False) of scipy 1.16. */
constexpr std::array<double, 31> kMinimumPhase{
    0.0030356689107430388, 0.012192200171008957, 0.03136844272999135, 0.06252050365219058, 0.10330025185508385, 0.14613478338632346,
    0.1797319441964979, 0.19280291119250526, 0.17858509773053943, 0.1381215869301988, 0.08064035456826153, 0.02066881758593368,
    -0.02706262323978264, -0.05283734062890762, -0.05499702985719346, -0.03957544607725885, -0.01689874909781259, 0.0030431747179545266,
    0.014235557739891744, 0.015869555118064024, 0.011082852436421644, 0.0043949189616195455, -0.0006563603666455229, -0.0027105320924659436,
    -0.0023895177879933085, -0.0011739842705912403, -0.0001949813147417543, 0.0002941850535142596, 0.00047541839826547433, 5.970869600007874e-08,
    3.6469413823457436e-08};

RowVectorXd row_of(const std::array<double, 31>& values)
{
    return Map<const RowVectorXd>(values.data(), static_cast<Index>(values.size()));
}

/** Gaussian noise, channels by samples, with a different offset per channel. */
MatrixXd noise(Index channels, Index samples, std::uint32_t seed)
{
    std::mt19937 generator(seed);
    std::normal_distribution<double> normal;
    MatrixXd data(channels, samples);
    for (Index t = 0; t < samples; ++t) {
        for (Index c = 0; c < channels; ++c) {
            data(c, t) = normal(generator) + 0.5 * static_cast<double>(c);
        }
    }
    return data;
}

/** Block lengths that cover @p samples, from 1 to @p most, in a fixed pseudo-random order. */
std::vector<Index> block_lengths(Index samples, Index most, std::uint32_t seed)
{
    std::mt19937 generator(seed);
    std::uniform_int_distribution<Index> length(1, most);
    std::vector<Index> lengths;
    for (Index done = 0; done < samples;) {
        const Index n = std::min(length(generator), samples - done);
        lengths.push_back(n);
        done += n;
    }
    return lengths;
}

/** Largest absolute difference relative to the largest magnitude of @p reference. */
double relative_error(const MatrixXd& result, const MatrixXd& reference)
{
    return (result - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff();
}

/** Whether any entry of @p values is a denormal number. */
bool has_denormal(std::span<const double> values)
{
    for (double value : values) {
        if (std::fpclassify(value) == FP_SUBNORMAL) {
            return true;
        }
    }
    return false;
}

/** Streams @p data through @p filter in @p lengths and returns the result; counts the allocations of process(). */
MatrixXd stream_fir(FIRStreamFilter& filter, const MatrixXd& data, const std::vector<Index>& lengths, std::uint64_t& allocations)
{
    MatrixXd out = data;
    Index first = 0;
    mne_test::AllocationScope scope;
    for (const Index n : lengths) {
        if (!filter.process(out.middleCols(first, n))) {
            break;
        }
        first += n;
    }
    allocations = scope.stop();
    return first == data.cols() ? out : MatrixXd();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestDspStreamingKernels
 *
 * @brief Streaming kernels of mne_dsp against their block-free references, and flushing denormals.
 */
class TestDspStreamingKernels
{
public:
    void initTestCase();
    void alphaPowerAndTiming();
    void alphaCleanHistory();
    void alphaBlanksOnInvalidInput();
    void minimumPhaseEqualsScipy();
    void minimumPhaseKeepsMagnitudeAndShortensDelay();
    void firDirectIsBitIdentical();
    void firOverlapAddEqualsReference();
    void firRejectsWhatItWasNotPreparedFor();
    void recursiveCovarianceEqualsReference();
    void recursiveCovarianceOfPickedRows();
    void rankOneUpdatesEqualRecomputation();
    void rankUpdatesRejectIncompatibleViews();
    void denormalsFlushedInIirTail();
};

//=============================================================================================================

void TestDspStreamingKernels::initTestCase()
{
    mne_test::install_malloc_hook();
}

//=============================================================================================================

void TestDspStreamingKernels::alphaPowerAndTiming()
{
    using Alpha = mne::detail::AlphaFeedback;
    constexpr std::int64_t first = 5000000023;
    std::array<double, 533> samples{};
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / 100.0;
        const double phase = 2.0 * std::numbers::pi * t;
        samples[i] = 1e-6 * (15.0 + (2.0 + t) * std::sin(10.25 * phase) + std::cos(7.75 * phase) + 3.0 * std::sin(20.0 * phase));
    }
    // MNE-Python 1.13.2 psd_array_welch(samples, 100, fmin=8, fmax=13, n_fft=200, n_overlap=163,
    // window='boxcar', average=None, remove_dc=True): sum bins * 0.5 Hz. z uses the last three windows
    // ending before this one starts (indices 0..2 for hop 8 and 1..3 for hop 9), numpy.std(ddof=0).
    constexpr std::array<double, 10> powers{
        4.689189751460544e-12, 5.938685945680804e-12, 7.389042782919457e-12, 8.868217791383645e-12, 1.0400429578342988e-11,
        1.211824894445632e-11, 1.3601120085065623e-11, 1.541450772314997e-11, 1.7314492357977898e-11, 1.9106045178818803e-11};
    constexpr std::array<double, 2> scores{10.250706412572493, 9.788828474401507};
    std::array<Alpha::Update, 10> reference{};
    Alpha kernel(100.0, 200, 37, 3, 100e-6, Alpha::Baseline::Sliding);
    for (const std::size_t block : {533U, 1U, 16U, 37U, 113U}) {
        std::array<Alpha::Update, 10> updates{};
        std::size_t count = 0;
        mne_test::AllocationScope scope;
        kernel.reset();
        for (std::size_t i = 0; i < samples.size(); i += block) {
            const auto part = std::span(samples).subspan(i, std::min(block, samples.size() - i));
            kernel.process(first + static_cast<std::int64_t>(i), part, [&](Alpha::Update update) noexcept MNE_NONBLOCKING {
                if (count < updates.size()) {
                    updates[count] = update;
                }
                ++count;
            });
        }
        const auto allocations = scope.stop();
        MNE_COMPARE(allocations, std::uint64_t{0});
        MNE_COMPARE(count, powers.size());
        if (block == samples.size()) {
            reference = updates;
        }
        MNE_VERIFY(updates == reference);
        for (std::size_t i = 0; i < count; ++i) {
            MNE_COMPARE(updates[i].sample, first + 199 + 37 * static_cast<std::int64_t>(i));
            MNE_VERIFY(std::abs(updates[i].power / powers[i] - 1.0) < 1e-12);
            MNE_COMPARE(updates[i].zScore.has_value(), i >= 8);
            if (i >= 8) {
                MNE_VERIFY(std::abs(*updates[i].zScore - scores[i - 8]) < 1e-11);
            }
        }
    }
}

//=============================================================================================================

void TestDspStreamingKernels::alphaCleanHistory()
{
    using Alpha = mne::detail::AlphaFeedback;
    // 8 and 13 Hz are included, 20 Hz is excluded. A single spike spoils the second calibration candidate.
    constexpr std::array<double, 8> amplitudes{1, 9, 2, 3, 3, 3, 1, 2};
    constexpr std::array<double, 8> frequencies{8, 10, 13, 20, 10, 10, 10, 10};
    for (const auto mode : {Alpha::Baseline::Frozen, Alpha::Baseline::Sliding}) {
        Alpha kernel(128.0, 128, 128, 2, 100e-6, mode);
        std::array<Alpha::Update, 8> results{};
        for (std::size_t i = 0; i < results.size(); ++i) {
            std::array<double, 128> tone{};
            for (std::size_t k = 0; k < tone.size(); ++k) {
                tone[k] = amplitudes[i] * 1e-6 * std::sin(2.0 * std::numbers::pi * frequencies[i] * static_cast<double>(k) / 128.0);
            }
            if (i == 1) {
                tone.back() = -101e-6;
            }
            kernel.process(static_cast<std::int64_t>(128 * i), tone, [&](Alpha::Update update) noexcept MNE_NONBLOCKING { results[i] = update; });
            if (i != 1) {
                const double expected = i == 3 ? 0.0 : 0.5e-12 * amplitudes[i] * amplitudes[i];
                MNE_VERIFY(std::abs(results[i].power - expected) < 1e-24);
            }
        }
        MNE_COMPARE(results[0].status, Alpha::Status::Calibrating);
        MNE_COMPARE(results[1].status, Alpha::Status::Rejected);
        MNE_COMPARE(results[2].status, Alpha::Status::Calibrating);
        MNE_VERIFY(!results[0].zScore && !results[1].zScore && !results[2].zScore);
        MNE_VERIFY(results[3].zScore && std::abs(*results[3].zScore + 5.0 / 3.0) < 1e-12);
        if (mode == Alpha::Baseline::Sliding) {
            MNE_VERIFY(results[4].zScore && std::abs(*results[4].zScore - 3.5) < 1e-12);
            MNE_COMPARE(results[6].status, Alpha::Status::ZeroVariance);
            MNE_VERIFY(!results[6].zScore);
            MNE_VERIFY(results[7].zScore && std::abs(*results[7].zScore + 0.25) < 1e-12);
        } else {
            MNE_VERIFY(results[4].zScore && std::abs(*results[4].zScore - 13.0 / 3.0) < 1e-12);
            MNE_VERIFY(results[6].zScore && std::abs(*results[6].zScore + 1.0) < 1e-12);
        }
    }
}

//=============================================================================================================

void TestDspStreamingKernels::alphaBlanksOnInvalidInput()
{
    using Alpha = mne::detail::AlphaFeedback;
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Alpha(26.0, 100, 10, 2, 1.0));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Alpha(100.0, 100, 0, 2, 1.0));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Alpha(100.0, 100, 10, 1, 1.0));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Alpha(100.0, 2, 1, 2, 1.0));

    // Do not learn a spurious variance from roundoff in out-of-band tones or admit a flatline.
    Alpha silent(100.0, 100, 100, 2, 100e-6);
    std::array<double, 400> noAlpha{};
    for (std::size_t k = 0; k < 300; ++k) {
        noAlpha[k] = 1e-6 * std::sin(2.0 * std::numbers::pi * static_cast<double>(k) / 5.0);
    }
    Alpha::Update last{};
    auto capture = [&](Alpha::Update update) noexcept MNE_NONBLOCKING {
        last = update;
    };
    silent.process(0, std::span(noAlpha).first(300), capture);
    MNE_VERIFY(last.status == Alpha::Status::ZeroVariance && !last.zScore);
    silent.process(300, std::span(noAlpha).last(100), capture);
    MNE_VERIFY(last.status == Alpha::Status::Rejected && !last.zScore);

    for (const double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 101e-6}) {
        Alpha kernel(100.0, 100, 50, 2, 100e-6);
        std::array<double, 400> samples{};
        for (std::size_t k = 0; k < samples.size(); ++k) {
            const double t = static_cast<double>(k) / 100.0;
            samples[k] = 1e-6 * (1.0 + t) * std::sin(2.0 * std::numbers::pi * 10.0 * t);
        }
        samples[253] = bad;
        std::array<Alpha::Update, 12> updates{};
        std::size_t count = 0;
        auto sink = [&](Alpha::Update update) noexcept MNE_NONBLOCKING {
            if (count < updates.size()) {
                updates[count] = update;
            }
            ++count;
        };
        mne_test::AllocationScope scope;
        kernel.process(0, samples, sink);
        kernel.process(410, std::span(samples).first(200), sink);
        const auto allocations = scope.stop();
        MNE_COMPARE(allocations, std::uint64_t{0});
        MNE_COMPARE(count, updates.size());
        MNE_VERIFY(updates[3].zScore && updates[3].sample == 249);
        MNE_VERIFY(updates[4].sample == 253 && updates[5].sample == 299 && updates[6].sample == 349);
        for (int i = 4; i <= 6; ++i) {
            MNE_COMPARE(updates[i].status, Alpha::Status::Rejected);
            MNE_VERIFY(!updates[i].zScore && updates[i].power == 0.0);
        }
        MNE_VERIFY(updates[7].zScore && updates[7].sample == 399);
        MNE_VERIFY(updates[8].status == Alpha::Status::Gap && updates[8].sample == 410 && !updates[8].zScore);
        for (int i = 9; i <= 11; ++i) {
            MNE_VERIFY(updates[i].status == Alpha::Status::Calibrating && !updates[i].zScore);
            MNE_COMPARE(updates[i].sample, 509 + 50 * (i - 9));
        }
    }
}

//=============================================================================================================

void TestDspStreamingKernels::minimumPhaseEqualsScipy()
{
    const RowVectorXd minimum = minimum_phase_fir(row_of(kLinearPhase));
    MNE_COMPARE(minimum.size(), Index{31});
    const double error = (minimum - row_of(kMinimumPhase)).cwiseAbs().maxCoeff();
    mne::Log::info("minimum_phase_fir vs scipy.signal.minimum_phase: max abs difference {:.2e}", error);
    MNE_VERIFY(error < 1e-12);

    // Fewer than two taps pass through
    const RowVectorXd one = RowVectorXd::Constant(1, 0.5);
    MNE_COMPARE(minimum_phase_fir(one), one);
}

//=============================================================================================================

void TestDspStreamingKernels::minimumPhaseKeepsMagnitudeAndShortensDelay()
{
    // A band-pass of mne.filter.create_filter's defaults: 1-40 Hz at 1 kHz
    const RowVectorXd linear = FIRFilter::designMne(1000.0, 1.0, 40.0);
    MNE_VERIFY(linear.size() > FIRStreamFilter::kDirectTaps);
    const RowVectorXd minimum = minimum_phase_fir(linear);
    MNE_COMPARE(minimum.size(), linear.size());

    // Same magnitude in the passband, within the documented 1e-3
    const auto magnitude = [](const RowVectorXd& h, double f) {
        std::complex<double> sum = 0.0;
        for (Index k = 0; k < h.size(); ++k) {
            sum += h(k) * std::polar(1.0, -2.0 * std::numbers::pi * f * static_cast<double>(k) / 1000.0);
        }
        return std::abs(sum);
    };
    for (const double f : {5.0, 10.0, 20.0, 30.0}) {
        MNE_VERIFY(std::abs(magnitude(minimum, f) - magnitude(linear, f)) < 1e-3);
    }
    // The energy arrives earlier: half of it within a tenth of the taps, where the linear-phase design has almost none
    const Index head = linear.size() / 10;
    const double minimumHead = minimum.head(head).squaredNorm() / minimum.squaredNorm();
    const double linearHead = linear.head(head).squaredNorm() / linear.squaredNorm();
    mne::Log::info("energy in the first {} of {} taps: minimum phase {:.3f}, linear phase {:.3g}", head,
                   linear.size(), minimumHead, linearHead);
    MNE_VERIFY(minimumHead > 0.5);
    MNE_VERIFY(linearHead < 0.01);
}

//=============================================================================================================

void TestDspStreamingKernels::firDirectIsBitIdentical()
{
    const RowVectorXd h = row_of(kMinimumPhase);
    const MatrixXd data = noise(5, 3000, 1);
    const MatrixXd reference = fir_filter_causal(data, h);
    for (const std::uint32_t seed : {1U, 2U, 3U}) {
        FIRStreamFilter filter(h, 5, 97, FIRStreamFilter::Method::Auto);
        MNE_COMPARE(filter.method(), FIRStreamFilter::Method::Direct);
        std::uint64_t allocations = 1;
        const MatrixXd streamed = stream_fir(filter, data, block_lengths(data.cols(), 97, seed), allocations);
        MNE_COMPARE(streamed.cols(), data.cols());
        MNE_VERIFY(streamed == reference);
        if constexpr (mne_test::kMallocCounted) {
            MNE_COMPARE(allocations, std::uint64_t{0});
        }
    }
    // Blocks of one sample, shorter than the history
    FIRStreamFilter single(h, 5, 1, FIRStreamFilter::Method::Direct);
    std::uint64_t allocations = 0;
    MNE_VERIFY(stream_fir(single, data, std::vector<Index>(static_cast<std::size_t>(data.cols()), 1), allocations) == reference);
}

//=============================================================================================================

void TestDspStreamingKernels::firOverlapAddEqualsReference()
{
    const RowVectorXd h = minimum_phase_fir(FIRFilter::designMne(1000.0, 1.0, 40.0));
    const MatrixXd data = noise(4, 6000, 2);
    const MatrixXd reference = fir_filter_causal(data, h);
    double worst = 0.0;
    for (const Index most : {Index{1}, Index{64}, Index{1000}}) {
        FIRStreamFilter filter(h, 4, most);
        MNE_COMPARE(filter.method(), FIRStreamFilter::Method::OverlapAdd);
        std::uint64_t allocations = 1;
        const MatrixXd streamed = stream_fir(filter, data, block_lengths(data.cols(), most, 7), allocations);
        MNE_COMPARE(streamed.cols(), data.cols());
        worst = std::max(worst, relative_error(streamed, reference));
        if constexpr (mne_test::kMallocCounted) {
            MNE_COMPARE(allocations, std::uint64_t{0});
        }
    }
    mne::Log::info("overlap-add vs causal convolution, {} taps: max relative error {:.2e}", h.size(), worst);
    MNE_VERIFY(worst < 1e-12);

    // reset() returns to rest: the same blocks again give the same result
    FIRStreamFilter filter(h, 4, 256);
    MatrixXd first = data.leftCols(256);
    MatrixXd second = first;
    MNE_VERIFY(filter.process(first));
    filter.reset();
    MNE_VERIFY(filter.process(second));
    MNE_VERIFY(first == second);
}

//=============================================================================================================

void TestDspStreamingKernels::firRejectsWhatItWasNotPreparedFor()
{
    FIRStreamFilter filter(row_of(kMinimumPhase), 3, 16);
    MatrixXd wrongRows = MatrixXd::Ones(2, 8);
    MNE_VERIFY(!filter.process(wrongRows));
    MNE_VERIFY(wrongRows == MatrixXd::Ones(2, 8));
    MatrixXd tooLong = MatrixXd::Ones(3, 17);
    MNE_VERIFY(!filter.process(tooLong));
    MNE_VERIFY(tooLong == MatrixXd::Ones(3, 17));

    // No coefficients: data passes through; the default filter rejects every non-empty block
    FIRStreamFilter empty(RowVectorXd(), 3, 16);
    MatrixXd block = MatrixXd::Ones(3, 16);
    MNE_VERIFY(empty.process(block));
    MNE_VERIFY(block == MatrixXd::Ones(3, 16));
    FIRStreamFilter none;
    MNE_VERIFY(!none.process(block));
}

//=============================================================================================================

void TestDspStreamingKernels::recursiveCovarianceEqualsReference()
{
    const MatrixXd data = noise(6, 4000, 3);
    for (const double decay : {1.0, 0.999, 0.99}) {
        const MatrixXd reference = exponentially_weighted_covariance(data, decay);
        RecursiveCovariance estimate(6, 128, decay);
        const std::vector<Index> lengths = block_lengths(data.cols(), 128, 11);
        Index first = 0;
        std::uint64_t allocations = 0;
        {
            mne_test::AllocationScope scope;
            for (const Index n : lengths) {
                MNE_VERIFY(estimate.update(data.middleCols(first, n)));
                first += n;
            }
            allocations = scope.stop();
        }
        const double error = relative_error(estimate.covariance(), reference);
        mne::Log::info("recursive covariance, decay {:.3f}: max relative error {:.2e}", decay, error);
        MNE_VERIFY(error < 1e-12);
        if constexpr (mne_test::kMallocCounted) {
            MNE_COMPARE(allocations, std::uint64_t{0});
        }
    }

    // One sample has no covariance; a block longer than prepared is rejected; reset() starts over
    RecursiveCovariance estimate(6, 10, 1.0);
    MNE_VERIFY(estimate.update(data.leftCols(1)));
    MNE_COMPARE(estimate.covariance().size(), Index{0});
    MNE_VERIFY(!estimate.update(data.leftCols(11)));
    estimate.reset();
    MNE_VERIFY(estimate.update(data.leftCols(10)));
    MNE_VERIFY(relative_error(estimate.covariance(), exponentially_weighted_covariance(data.leftCols(10), 1.0)) < 1e-12);
}

//=============================================================================================================

void TestDspStreamingKernels::recursiveCovarianceOfPickedRows()
{
    const MatrixXd data = noise(5, 500, 4);
    const std::array<int, 3> rows{4, 0, 2};
    MatrixXd picked(3, data.cols());
    for (Index k = 0; k < 3; ++k) {
        picked.row(k) = data.row(rows[static_cast<std::size_t>(k)]);
    }
    RecursiveCovariance estimate(3, 100, 0.995);
    for (Index first = 0; first < data.cols(); first += 100) {
        MNE_VERIFY(estimate.update(data.middleCols(first, 100), rows));
    }
    MNE_VERIFY(relative_error(estimate.covariance(), exponentially_weighted_covariance(picked, 0.995)) < 1e-12);
    MNE_VERIFY(!estimate.update(data.leftCols(10), std::array<int, 2>{0, 1}));
}

//=============================================================================================================

void TestDspStreamingKernels::rankOneUpdatesEqualRecomputation()
{
    // Covariance of cumulative unit-variance increments: A_ij = min(i,j) + 1. The Cholesky factor
    // sums increments and the inverse is the Gram matrix of the first-difference operator.
    constexpr std::size_t n = 7;
    mne::Matrix<double> a(n, n), factor(n, n), inverse(n, n), identity(n, n), columns(n, 3), outer(n, n);
    constexpr std::array<double, n> x{0.5, -0.25, 1.0, 0.0, -1.5, 0.25, 0.75};
    for (std::size_t i = 0; i < n; ++i) {
        identity[i, i] = 1.0;
        inverse[i, i] = i + 1 == n ? 1.0 : 2.0;
        if (i > 0) {
            inverse[i, i - 1] = inverse[i - 1, i] = -1.0;
        }
        for (std::size_t j = 0; j < n; ++j) {
            a[i, j] = static_cast<double>(std::min(i, j) + 1);
            factor[i, j] = i >= j ? 1.0 : 0.0;
            outer[i, j] = x[i] * x[j];
        }
        for (std::size_t j = 0; j < columns.extent(1); ++j) {
            columns[i, j] = x[(i + j) % n];
        }
    }

    auto lower = a;
    const auto initialFactor = factor;
    auto work = x;
    mne::Vector<double> scratch(n);
    mne_test::AllocationScope scope;
    symmetric_rank_update(lower, columns);
    symmetric_rank_one_update(lower, -0.25, x);
    const bool factored = cholesky_rank_one_update(factor, work, 2.0);
    const bool inverted = inverse_rank_one_update(inverse, 0.5, x, scratch);
    const auto allocations = scope.stop();
    MNE_VERIFY(factored && inverted);
    if constexpr (mne_test::kMallocCounted) {
        MNE_COMPARE(allocations, std::uint64_t{0});
    }
    const auto expected = a + columns * columns.T() - 0.25 * outer;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            MNE_VERIFY((lower[i, j] == (i >= j ? expected[i, j] : a[i, j])));
        }
    }
    MNE_VERIFY((factor * factor.T() - (a + 2.0 * outer)).norm() < 1e-12);
    MNE_VERIFY((inverse * (a + 0.5 * outer) - identity).norm() < 1e-12);
    work = x;
    MNE_VERIFY(cholesky_rank_one_update(factor, work, -2.0));
    MNE_VERIFY((factor - initialFactor).norm() < 1e-12);

    auto small = identity;
    work.fill(0.0);
    work[2] = 2.0;
    MNE_VERIFY(!cholesky_rank_one_update(small, work, -1.0));
    auto singular = identity;
    work.fill(0.0);
    work[0] = 1.0;
    MNE_VERIFY(!inverse_rank_one_update(singular, -1.0, work, scratch));
    MNE_VERIFY((singular - identity).norm() == 0.0);
}

//=============================================================================================================

void TestDspStreamingKernels::rankUpdatesRejectIncompatibleViews()
{
    std::array<double, 6> storage{1, 2, 3, 4, 5, 6};
    const auto original = storage;
    MatrixView<double> square(storage.data(), 2, 2);
    MatrixView<double> rectangular(storage.data(), 2, 3);
    std::array<double, 3> values{1, 2, 3};
    std::array<double, 2> work{1, 2};
    symmetric_rank_update(square, MatrixView<const double>(values.data(), 3, 1));
    symmetric_rank_one_update(rectangular, 1.0, work);
    MNE_VERIFY(!cholesky_rank_one_update(square, values, 1.0));
    MNE_VERIFY(!inverse_rank_one_update(square, 1.0, work, std::span(values).first(1)));
    MNE_VERIFY(storage == original);
}

//=============================================================================================================

void TestDspStreamingKernels::denormalsFlushedInIirTail()
{
    if (!flush_denormals(true) && !denormals_flushed()) {
        MNE_SKIP("this platform has no flush-to-zero mode");
    }
    flush_denormals(false);

    // A low-pass impulse response decays geometrically: after some thousands of samples of silence its state and
    // output pass through the denormal range on their way to zero
    const std::vector<IIRBiquad> sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 5.0, 0.0, 1000.0);
    bool modes = true;
    std::uint64_t allocationCount = 0;
    const auto tail = [&sos, &modes, &allocationCount](bool flush, double& seconds) {
        const DenormalFlushScope scope(flush);
        modes = modes && denormals_flushed() == flush;
        IIRStreamFilter filter(sos, 8);
        mne::Matrix<double> block(8, 1000);
        const std::span<double> samples(block.data_handle(), block.size());
        bool denormal = false;
        mne_test::AllocationScope allocations;
        const auto start = std::chrono::steady_clock::now();
        for (int k = 0; k < 400; ++k) {
            std::ranges::fill(samples, 0.0);
            if (k == 0) {
                std::ranges::fill(samples.first(8), 1.0);
            }
            filter.process(block);
            denormal = denormal || has_denormal(samples);
        }
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        filter.reset();
        allocationCount += allocations.stop();
        return denormal;
    };
    double kept = 0.0;
    double flushed = 0.0;
    const bool denormalsKept = tail(false, kept);
    const bool denormalsFlushed = tail(true, flushed);
    mne::Log::info("IIR tail of 400 s silence, 8 channels: {:.1f} ms with denormals, {:.1f} ms flushed", 1e3 * kept, 1e3 * flushed);
    MNE_VERIFY(modes);
    MNE_COMPARE(allocationCount, 0u);
    MNE_VERIFY(denormalsKept);
    MNE_VERIFY(!denormalsFlushed);
    MNE_VERIFY(!denormals_flushed());

    // The scope restores the previous mode, also when nested
    {
        const DenormalFlushScope outer(true);
        {
            const DenormalFlushScope inner(false);
            MNE_VERIFY(!denormals_flushed());
        }
        MNE_VERIFY(denormals_flushed());
    }
    MNE_VERIFY(!denormals_flushed());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDspStreamingKernels, MNE_TEST(alphaPowerAndTiming), MNE_TEST(alphaCleanHistory), MNE_TEST(alphaBlanksOnInvalidInput), MNE_TEST(minimumPhaseEqualsScipy), MNE_TEST(minimumPhaseKeepsMagnitudeAndShortensDelay), MNE_TEST(firDirectIsBitIdentical), MNE_TEST(firOverlapAddEqualsReference), MNE_TEST(firRejectsWhatItWasNotPreparedFor), MNE_TEST(recursiveCovarianceEqualsReference), MNE_TEST(recursiveCovarianceOfPickedRows), MNE_TEST(rankOneUpdatesEqualRecomputation), MNE_TEST(rankUpdatesRejectIncompatibleViews), MNE_TEST(denormalsFlushedInIirTail))
