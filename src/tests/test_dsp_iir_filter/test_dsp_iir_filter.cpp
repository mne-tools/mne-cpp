//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_iir_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests for IIRFilter (Butterworth SOS design and application).
 */

#include "../common/mne_test.h"
#include <Eigen/Dense>
#include <cmath>

#include <mne/dsp/filter/iir_filter.h>
#include <numbers>
#include <format>
#include <vector>
#include <algorithm>

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// Helper: compute power of a signal in a frequency band via DFT
static double bandPower(const RowVectorXd& sig, double freqLow, double freqHigh, double fs)
{
    int N = static_cast<int>(sig.size());
    double power = 0.0;
    for (int k = 0; k < N / 2; ++k) {
        double freq = static_cast<double>(k) * fs / N;
        if (freq >= freqLow && freq <= freqHigh) {
            double re = 0.0, im = 0.0;
            for (int n = 0; n < N; ++n) {
                double angle = 2.0 * std::numbers::pi * k * n / N;
                re += sig(n) * std::cos(angle);
                im -= sig(n) * std::sin(angle);
            }
            power += (re * re + im * im) / (N * N);
        }
    }
    return power;
}

//=============================================================================================================

class TestDspIIRFilter
{
public:
    //=========================================================================
    // Design: section count
    //=========================================================================
    void lpDesign_sectionCount()
    {
        // Order 4 LP → 2 biquads
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    void hpDesign_sectionCount()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::HighPass, 1.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    void bpDesign_sectionCount()
    {
        // BP order 4 → 8 poles in 4 biquads, as scipy.signal.butter(4, [1, 40], "bandpass", output="sos")
        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, 1000.0);
        MNE_COMPARE(sos.size(), 4);
    }

    void bsDesign_sectionCount()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandStop, 49.0, 51.0, 1000.0);
        MNE_COMPARE(sos.size(), 4);
    }

    void oddOrderDesign_sectionCount()
    {
        // Order 3 LP → 1 biquad + 1 first-order (stored as biquad with b2=a2=0) = 2 sections
        auto sos = IIRFilter::designButterworth(3, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    //=========================================================================
    // Output length preservation
    //=========================================================================
    void applySos_lengthPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        RowVectorXd data = RowVectorXd::Random(512);
        RowVectorXd out = IIRFilter::applySos(data, sos);
        MNE_COMPARE(out.size(), data.size());
    }

    void applyZeroPhase_lengthPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        RowVectorXd data = RowVectorXd::Random(512);
        RowVectorXd out = IIRFilter::applyZeroPhase(data, sos);
        MNE_COMPARE(out.size(), data.size());
    }

    void applyZeroPhaseMatrix_dimensionsPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MatrixXd data = MatrixXd::Random(6, 512);
        MatrixXd out = IIRFilter::applyZeroPhaseMatrix(data, sos);
        MNE_COMPARE(out.rows(), data.rows());
        MNE_COMPARE(out.cols(), data.cols());
    }

    //=========================================================================
    // LPF: pass low, attenuate high
    //=========================================================================
    void lpFilter_passbandAttenuatesStopband()
    {
        const double fs = 1000.0;
        const double fc = 40.0; // cutoff
        const int N = 4096;
        const double fLow = 10.0; // well inside passband
        const double fHi = 200.0; // well inside stopband

        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, fc, 0.0, fs);

        RowVectorXd sig(N);
        for (int i = 0; i < N; ++i) {
            sig(i) = std::sin(2 * std::numbers::pi * fLow * i / fs) + std::sin(2 * std::numbers::pi * fHi * i / fs);
        }

        RowVectorXd filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pLow = bandPower(filtered, fLow - 2.0, fLow + 2.0, fs);
        double pHi = bandPower(filtered, fHi - 5.0, fHi + 5.0, fs);

        MNE_VERIFY2(pLow > pHi * 100.0,
                    std::format("LP: passband power {} should dominate stopband {}", pLow, pHi));
    }

    //=========================================================================
    // HPF: pass high, attenuate low
    //=========================================================================
    void hpFilter_passbandAttenuatesStopband()
    {
        const double fs = 1000.0;
        const double fc = 50.0;
        const int N = 4096;

        auto sos = IIRFilter::designButterworth(4, IIRFilter::HighPass, fc, 0.0, fs);

        RowVectorXd sig(N);
        for (int i = 0; i < N; ++i) {
            sig(i) = std::sin(2 * std::numbers::pi * 5.0 * i / fs) // stopband (5 Hz)
                + std::sin(2 * std::numbers::pi * 200.0 * i / fs); // passband (200 Hz)
        }

        RowVectorXd filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pPass = bandPower(filtered, 195.0, 205.0, fs);
        double pStop = bandPower(filtered, 3.0, 7.0, fs);

        MNE_VERIFY2(pPass > pStop * 100.0,
                    std::format("HP: passband {} should dominate stopband {}", pPass, pStop));
    }

    //=========================================================================
    // BPF: pass band, attenuate outside
    //=========================================================================
    void bpFilter_passbandAttenuatesOutside()
    {
        const double fs = 1000.0;
        const int N = 4096;

        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, fs);

        RowVectorXd sig(N);
        for (int i = 0; i < N; ++i) {
            sig(i) = std::sin(2 * std::numbers::pi * 0.05 * i / fs) // below passband (0.05 Hz)
                + std::sin(2 * std::numbers::pi * 10.0 * i / fs)    // inside passband (10 Hz)
                + std::sin(2 * std::numbers::pi * 200.0 * i / fs);  // above passband (200 Hz)
        }

        RowVectorXd filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pIn = bandPower(filtered, 8.0, 12.0, fs);
        double pHigh = bandPower(filtered, 195.0, 205.0, fs);

        MNE_VERIFY2(pIn > pHigh * 10.0,
                    std::format("BP: in-band {} vs high {}", pIn, pHigh));
    }

    //=========================================================================
    // Edge: empty / trivial inputs
    //=========================================================================
    void emptyInput_returnsEmpty()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        RowVectorXd empty;
        RowVectorXd out = IIRFilter::applyZeroPhase(empty, sos);
        MNE_COMPARE(out.size(), 0);
    }

    void emptySos_returnsInput()
    {
        std::vector<IIRBiquad> empty;
        RowVectorXd data = RowVectorXd::Random(128);
        RowVectorXd out = IIRFilter::applyZeroPhase(data, empty);
        MNE_COMPARE((out - data).cwiseAbs().maxCoeff(), 0.0);
    }

    void invalidOrder_returnsEmptySos()
    {
        auto sos = IIRFilter::designButterworth(0, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_VERIFY(sos.empty());
    }

    //=========================================================================
    // Streaming: block by block equals one pass, bit for bit
    //=========================================================================
    void streaming_bitIdenticalToOnePass()
    {
        const auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, 1000.0);
        const MatrixXd data = MatrixXd::Random(3, 5000);
        MatrixXd whole(data.rows(), data.cols());
        for (int c = 0; c < data.rows(); ++c) {
            whole.row(c) = IIRFilter::applySos(data.row(c), sos);
        }
        IIRStreamFilter filter(sos, 3);
        MNE_COMPARE(filter.channels(), 3);
        MatrixXd streamed = data;
        std::uint64_t rng = 1;
        for (Index at = 0; at < data.cols();) {
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            const Index n = std::min<Index>(static_cast<Index>(rng >> 60U), data.cols() - at); // 0..15, empty blocks too
            Eigen::Ref<MatrixXd> block = streamed.middleCols(at, n);
            MNE_VERIFY(filter.process(block));
            at += n;
        }
        MNE_VERIFY(std::memcmp(streamed.data(), whole.data(), sizeof(double) * static_cast<std::size_t>(whole.size())) == 0);

        // reset() starts from rest again; a block of the wrong height is refused and leaves the state alone.
        filter.reset();
        MatrixXd again = data;
        MNE_VERIFY(filter.process(again));
        MNE_VERIFY(std::memcmp(again.data(), whole.data(), sizeof(double) * static_cast<std::size_t>(whole.size())) == 0);
        MatrixXd wrong = MatrixXd::Ones(2, 4);
        MNE_VERIFY(!filter.process(wrong));
        MNE_COMPARE(wrong, MatrixXd::Ones(2, 4));
        IIRStreamFilter passThrough({}, 1);
        MatrixXd row = MatrixXd::Random(1, 16);
        const MatrixXd copy = row;
        MNE_VERIFY(passThrough.process(row));
        MNE_COMPARE(row, copy);
    }
};

MNE_TEST_MAIN(TestDspIIRFilter, MNE_TEST(lpDesign_sectionCount), MNE_TEST(hpDesign_sectionCount), MNE_TEST(bpDesign_sectionCount), MNE_TEST(bsDesign_sectionCount), MNE_TEST(oddOrderDesign_sectionCount), MNE_TEST(applySos_lengthPreserved), MNE_TEST(applyZeroPhase_lengthPreserved), MNE_TEST(applyZeroPhaseMatrix_dimensionsPreserved), MNE_TEST(lpFilter_passbandAttenuatesStopband), MNE_TEST(hpFilter_passbandAttenuatesStopband), MNE_TEST(bpFilter_passbandAttenuatesOutside), MNE_TEST(emptyInput_returnsEmpty), MNE_TEST(emptySos_returnsInput), MNE_TEST(invalidOrder_returnsEmptySos), MNE_TEST(streaming_bitIdenticalToOnePass))
