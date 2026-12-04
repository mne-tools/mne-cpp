//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_streaming_kernels.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the causal streaming kernels of mne_dsp and of flushing denormals (T14.5).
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

#include "../common/allocation_counter.h"

#include <mne/base/denormal_flush.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/filter/fir_stream_filter.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/dsp/rank_one_update.h>
#include <mne/dsp/recursive_covariance.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Cholesky>
#include <Eigen/Core>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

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
bool has_denormal(const MatrixXd& values)
{
    for (Index i = 0; i < values.size(); ++i) {
        if (std::fpclassify(values.data()[i]) == FP_SUBNORMAL) {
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
class TestDspStreamingKernels : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void minimumPhaseEqualsScipy();
    void minimumPhaseKeepsMagnitudeAndShortensDelay();
    void firDirectIsBitIdentical();
    void firOverlapAddEqualsReference();
    void firRejectsWhatItWasNotPreparedFor();
    void recursiveCovarianceEqualsReference();
    void recursiveCovarianceOfPickedRows();
    void rankOneUpdatesEqualRecomputation();
    void denormalsFlushedInIirTail();
};

//=============================================================================================================

void TestDspStreamingKernels::initTestCase()
{
    mne_test::install_malloc_hook();
}

//=============================================================================================================

void TestDspStreamingKernels::minimumPhaseEqualsScipy()
{
    const RowVectorXd minimum = minimum_phase_fir(row_of(kLinearPhase));
    QCOMPARE(minimum.size(), Index{31});
    const double error = (minimum - row_of(kMinimumPhase)).cwiseAbs().maxCoeff();
    qInfo("minimum_phase_fir vs scipy.signal.minimum_phase: max abs difference %.2e", error);
    QVERIFY(error < 1e-12);

    // Fewer than two taps pass through
    const RowVectorXd one = RowVectorXd::Constant(1, 0.5);
    QCOMPARE(minimum_phase_fir(one), one);
}

//=============================================================================================================

void TestDspStreamingKernels::minimumPhaseKeepsMagnitudeAndShortensDelay()
{
    // A band-pass of mne.filter.create_filter's defaults: 1-40 Hz at 1 kHz
    const RowVectorXd linear = FIRFilter::designMne(1000.0, 1.0, 40.0);
    QVERIFY(linear.size() > FIRStreamFilter::kDirectTaps);
    const RowVectorXd minimum = minimum_phase_fir(linear);
    QCOMPARE(minimum.size(), linear.size());

    // Same magnitude in the passband, within the documented 1e-3
    const auto magnitude = [](const RowVectorXd& h, double f) {
        std::complex<double> sum = 0.0;
        for (Index k = 0; k < h.size(); ++k) {
            sum += h(k) * std::polar(1.0, -2.0 * std::numbers::pi * f * static_cast<double>(k) / 1000.0);
        }
        return std::abs(sum);
    };
    for (const double f : {5.0, 10.0, 20.0, 30.0}) {
        QVERIFY(std::abs(magnitude(minimum, f) - magnitude(linear, f)) < 1e-3);
    }
    // The energy arrives earlier: half of it within a tenth of the taps, where the linear-phase design has almost none
    const Index head = linear.size() / 10;
    const double minimumHead = minimum.head(head).squaredNorm() / minimum.squaredNorm();
    const double linearHead = linear.head(head).squaredNorm() / linear.squaredNorm();
    qInfo("energy in the first %lld of %lld taps: minimum phase %.3f, linear phase %.3g", static_cast<long long>(head),
          static_cast<long long>(linear.size()), minimumHead, linearHead);
    QVERIFY(minimumHead > 0.5);
    QVERIFY(linearHead < 0.01);
}

//=============================================================================================================

void TestDspStreamingKernels::firDirectIsBitIdentical()
{
    const RowVectorXd h = row_of(kMinimumPhase);
    const MatrixXd data = noise(5, 3000, 1);
    const MatrixXd reference = fir_filter_causal(data, h);
    for (const std::uint32_t seed : {1U, 2U, 3U}) {
        FIRStreamFilter filter(h, 5, 97, FIRStreamFilter::Method::Auto);
        QCOMPARE(filter.method(), FIRStreamFilter::Method::Direct);
        std::uint64_t allocations = 1;
        const MatrixXd streamed = stream_fir(filter, data, block_lengths(data.cols(), 97, seed), allocations);
        QCOMPARE(streamed.cols(), data.cols());
        QVERIFY(streamed == reference);
        if constexpr (mne_test::kMallocCounted) {
            QCOMPARE(allocations, std::uint64_t{0});
        }
    }
    // Blocks of one sample, shorter than the history
    FIRStreamFilter single(h, 5, 1, FIRStreamFilter::Method::Direct);
    std::uint64_t allocations = 0;
    QVERIFY(stream_fir(single, data, std::vector<Index>(static_cast<std::size_t>(data.cols()), 1), allocations) == reference);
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
        QCOMPARE(filter.method(), FIRStreamFilter::Method::OverlapAdd);
        std::uint64_t allocations = 1;
        const MatrixXd streamed = stream_fir(filter, data, block_lengths(data.cols(), most, 7), allocations);
        QCOMPARE(streamed.cols(), data.cols());
        worst = std::max(worst, relative_error(streamed, reference));
        if constexpr (mne_test::kMallocCounted) {
            QCOMPARE(allocations, std::uint64_t{0});
        }
    }
    qInfo("overlap-add vs causal convolution, %lld taps: max relative error %.2e", static_cast<long long>(h.size()), worst);
    QVERIFY(worst < 1e-12);

    // reset() returns to rest: the same blocks again give the same result
    FIRStreamFilter filter(h, 4, 256);
    MatrixXd first = data.leftCols(256);
    MatrixXd second = first;
    QVERIFY(filter.process(first));
    filter.reset();
    QVERIFY(filter.process(second));
    QVERIFY(first == second);
}

//=============================================================================================================

void TestDspStreamingKernels::firRejectsWhatItWasNotPreparedFor()
{
    FIRStreamFilter filter(row_of(kMinimumPhase), 3, 16);
    MatrixXd wrongRows = MatrixXd::Ones(2, 8);
    QVERIFY(!filter.process(wrongRows));
    QVERIFY(wrongRows == MatrixXd::Ones(2, 8));
    MatrixXd tooLong = MatrixXd::Ones(3, 17);
    QVERIFY(!filter.process(tooLong));
    QVERIFY(tooLong == MatrixXd::Ones(3, 17));

    // No coefficients: data passes through; the default filter rejects every non-empty block
    FIRStreamFilter empty(RowVectorXd(), 3, 16);
    MatrixXd block = MatrixXd::Ones(3, 16);
    QVERIFY(empty.process(block));
    QVERIFY(block == MatrixXd::Ones(3, 16));
    FIRStreamFilter none;
    QVERIFY(!none.process(block));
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
                QVERIFY(estimate.update(data.middleCols(first, n)));
                first += n;
            }
            allocations = scope.stop();
        }
        const double error = relative_error(estimate.covariance(), reference);
        qInfo("recursive covariance, decay %.3f: max relative error %.2e", decay, error);
        QVERIFY(error < 1e-12);
        if constexpr (mne_test::kMallocCounted) {
            QCOMPARE(allocations, std::uint64_t{0});
        }
    }

    // One sample has no covariance; a block longer than prepared is rejected; reset() starts over
    RecursiveCovariance estimate(6, 10, 1.0);
    QVERIFY(estimate.update(data.leftCols(1)));
    QCOMPARE(estimate.covariance().size(), Index{0});
    QVERIFY(!estimate.update(data.leftCols(11)));
    estimate.reset();
    QVERIFY(estimate.update(data.leftCols(10)));
    QVERIFY(relative_error(estimate.covariance(), exponentially_weighted_covariance(data.leftCols(10), 1.0)) < 1e-12);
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
        QVERIFY(estimate.update(data.middleCols(first, 100), rows));
    }
    QVERIFY(relative_error(estimate.covariance(), exponentially_weighted_covariance(picked, 0.995)) < 1e-12);
    QVERIFY(!estimate.update(data.leftCols(10), std::array<int, 2>{0, 1}));
}

//=============================================================================================================

void TestDspStreamingKernels::rankOneUpdatesEqualRecomputation()
{
    const Index n = 7;
    const MatrixXd base = noise(n, 50, 5);
    const MatrixXd a = base * base.transpose() / 50.0 + MatrixXd::Identity(n, n);
    const MatrixXd columns = noise(n, 3, 6);
    const VectorXd x = noise(n, 1, 7).col(0);

    MatrixXd lower = a;
    std::uint64_t allocations = 0;
    {
        mne_test::AllocationScope scope;
        symmetric_rank_update(lower, columns);
        symmetric_rank_one_update(lower, -0.25, x);
        allocations = scope.stop();
    }
    const MatrixXd expected = a + columns * columns.transpose() - 0.25 * x * x.transpose();
    QVERIFY((MatrixXd(lower.triangularView<Lower>()) - MatrixXd(expected.triangularView<Lower>())).cwiseAbs().maxCoeff() < 1e-12);
    QVERIFY(lower.triangularView<StrictlyUpper>().toDenseMatrix() == a.triangularView<StrictlyUpper>().toDenseMatrix());

    // Cholesky update and downdate
    MatrixXd factor = a.llt().matrixL();
    VectorXd work = x;
    QVERIFY(cholesky_rank_one_update(factor, work, 2.0));
    MatrixXd updated = a + 2.0 * x * x.transpose();
    QVERIFY((MatrixXd(factor.triangularView<Lower>()) - MatrixXd(updated.llt().matrixL())).cwiseAbs().maxCoeff() < 1e-12);
    work = x;
    QVERIFY(cholesky_rank_one_update(factor, work, -2.0));
    QVERIFY((MatrixXd(factor.triangularView<Lower>()) - MatrixXd(a.llt().matrixL())).cwiseAbs().maxCoeff() < 1e-12);
    // A downdate that leaves the matrix indefinite fails
    MatrixXd small = MatrixXd::Identity(n, n);
    work = VectorXd::Unit(n, 2) * 2.0;
    QVERIFY(!cholesky_rank_one_update(small, work, -1.0));

    // Sherman-Morrison
    MatrixXd inverse = a.inverse();
    VectorXd scratch(n);
    {
        mne_test::AllocationScope scope;
        QVERIFY(inverse_rank_one_update(inverse, 0.5, x, scratch));
        allocations += scope.stop();
    }
    QVERIFY((inverse - (a + 0.5 * x * x.transpose()).inverse()).cwiseAbs().maxCoeff() < 1e-12);
    if constexpr (mne_test::kMallocCounted) {
        QCOMPARE(allocations, std::uint64_t{0});
    }
    // A singular result is rejected and leaves the inverse unchanged
    MatrixXd identity = MatrixXd::Identity(n, n);
    const VectorXd unit = VectorXd::Unit(n, 0);
    QVERIFY(!inverse_rank_one_update(identity, -1.0, unit, scratch));
    QVERIFY(identity == MatrixXd::Identity(n, n));
}

//=============================================================================================================

void TestDspStreamingKernels::denormalsFlushedInIirTail()
{
    if (!flush_denormals(true) && !denormals_flushed()) {
        QSKIP("this platform has no flush-to-zero mode");
    }
    flush_denormals(false);

    // A low-pass impulse response decays geometrically: after some thousands of samples of silence its state and
    // output pass through the denormal range on their way to zero
    const std::vector<IIRBiquad> sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 5.0, 0.0, 1000.0);
    bool modes = true;
    const auto tail = [&sos, &modes](bool flush, double& seconds) {
        const DenormalFlushScope scope(flush);
        modes = modes && denormals_flushed() == flush;
        IIRStreamFilter filter(sos, 8);
        MatrixXd block(8, 1000);
        bool denormal = false;
        const auto start = std::chrono::steady_clock::now();
        for (int k = 0; k < 400; ++k) {
            block.setZero();
            if (k == 0) {
                block.col(0).setOnes();
            }
            filter.process(block);
            denormal = denormal || has_denormal(block);
        }
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        return denormal;
    };
    double kept = 0.0;
    double flushed = 0.0;
    const bool denormalsKept = tail(false, kept);
    const bool denormalsFlushed = tail(true, flushed);
    qInfo("IIR tail of 400 s silence, 8 channels: %.1f ms with denormals, %.1f ms flushed", 1e3 * kept, 1e3 * flushed);
    QVERIFY(modes);
    QVERIFY(denormalsKept);
    QVERIFY(!denormalsFlushed);
    QVERIFY(!denormals_flushed());

    // The scope restores the previous mode, also when nested
    {
        const DenormalFlushScope outer(true);
        {
            const DenormalFlushScope inner(false);
            QVERIFY(!denormals_flushed());
        }
        QVERIFY(denormals_flushed());
    }
    QVERIFY(!denormals_flushed());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestDspStreamingKernels)
#include "test_dsp_streaming_kernels.moc"
