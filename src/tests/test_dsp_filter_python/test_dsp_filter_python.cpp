//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_filter_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Filtering and resampling of the MNE sample data against MNE-Python: create_filter, notch_filter,
 *           construct_iir_filter, estimate_ringing_samples, filter_data (IIR), resample, Raw.resample, detrend,
 *           Raw.savgol_filter and Raw.apply_hilbert.
 *
 * The expected values were generated with MNE-Python 1.13 (data/make_filter_oracle.py) on the first 20 s of
 * sample_audvis_raw.fif, two gradiometers, a magnetometer, an EEG and the EOG channel. Compared are
 * mne.filter.create_filter (FIR low-pass, high-pass, band-pass and band-stop kernels: same lengths and taps),
 * mne.filter.notch_filter, mne.filter.construct_iir_filter and create_filter(method="iir") (Butterworth of order 4:
 * response and padlen), mne.filter.estimate_ringing_samples, mne.filter.filter_data(method="iir"),
 * mne.filter.resample (fft and polyphase), mne.io.Raw.resample (with its events), mne.filter.detrend,
 * mne.io.Raw.savgol_filter and mne.io.Raw.apply_hilbert (analytic signal and envelope).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/dsp/filter/resample.h>
#include <mne/dsp/filter/signal_transforms.h>
#include <mne/dsp/raw_processing.h>
#include <mne/io/raw_reader.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::MatrixXi;
using Eigen::RowVectorXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

VectorXd vector_of(const JSONValue& values)
{
    const JSONArray& array = values.to_array();
    VectorXd vector(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Index>(i)) = array[i].to_double();
    }
    return vector;
}

MatrixXi events_of(const JSONValue& rows)
{
    const JSONArray& array = rows.to_array();
    MatrixXi events(static_cast<Index>(array.size()), 3);
    for (std::size_t i = 0; i < array.size(); ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            events(static_cast<Index>(i), static_cast<Index>(j)) = static_cast<int>(array[i].to_array()[j].to_integer());
        }
    }
    return events;
}

/** The largest relative deviation of @p data from the statistics of the oracle: per row the sum (relative to the
 *  root of the sum of squares times the samples), the sum of squares and every stride-th sample (relative to the
 *  largest); a row of zeros must be zero. Infinity when the shapes differ. */
double deviation(const MatrixXd& data, const JSONValue& expected, int stride)
{
    const JSONArray& shape = expected["shape"].to_array();
    if (data.rows() != shape[0].to_integer() || data.cols() != shape[1].to_integer() || !data.allFinite()) {
        return std::numeric_limits<double>::infinity();
    }
    const VectorXd sums = vector_of(expected["sum"]);
    const VectorXd squares = vector_of(expected["sum_squares"]);
    double worst = 0.0;
    for (Index r = 0; r < data.rows(); ++r) {
        if (squares(r) == 0.0) {
            // A row of zeros must stay zero
            worst = std::max(worst, data.row(r).cwiseAbs().maxCoeff() == 0.0 ? 0.0 : std::numeric_limits<double>::infinity());
            continue;
        }
        const double scale = std::sqrt(squares(r) * static_cast<double>(data.cols()));
        worst = std::max(worst, std::abs(data.row(r).sum() - sums(r)) / scale);
        worst = std::max(worst, std::abs(data.row(r).squaredNorm() / squares(r) - 1.0));
        const VectorXd trace = vector_of(expected["traces"][static_cast<std::size_t>(r)]);
        const double largest = trace.cwiseAbs().maxCoeff();
        for (Index i = 0; i < trace.size(); ++i) {
            worst = std::max(worst, std::abs(data(r, i * stride) - trace(i)) / largest);
        }
    }
    return worst;
}

std::filesystem::path sample_raw()
{
    return resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif";
}

} // namespace

//=============================================================================================================
/**
 * @brief Filters and resampling of mne_dsp against MNE-Python on the sample data.
 */
class TestDspFilterPython
{
public:
    void initTestCase()
    {
        m_oracle = read_json(std::filesystem::path(DATA_DIR) / "filter_oracle.json");
        MNE_VERIFY(m_oracle.is_object());
        Expected<Raw> raw = read_raw(sample_raw());
        MNE_VERIFY(raw.has_value());
        m_first = static_cast<int>(m_oracle["raw"]["first_samp"].to_integer());
        const int nTimes = static_cast<int>(m_oracle["raw"]["n_times"].to_integer());
        MatrixXd times;
        MNE_VERIFY(raw->read_raw_segment(m_all, times, m_first, m_first + nTimes - 1));
        m_info = raw->info;
        m_sfreq = m_oracle["raw"]["sfreq"].to_double();
        MNE_COMPARE(static_cast<double>(m_info.sfreq), m_sfreq);
        m_stride = static_cast<int>(m_oracle["stride"].to_integer());
        for (const JSONValue& name : m_oracle["picks"].to_array()) {
            m_picks.push_back(m_info.channelIndex(name.to_std_string()));
            MNE_VERIFY(m_picks.back() >= 0);
        }
        m_x.resize(static_cast<Index>(m_picks.size()), m_all.cols());
        for (std::size_t k = 0; k < m_picks.size(); ++k) {
            m_x.row(static_cast<Index>(k)) = m_all.row(m_picks[k]);
        }
    }

    void createFilter_matchesMnePython()
    {
        // mne.filter.create_filter: low-pass 40 Hz, high-pass 1 Hz, band-pass 1-40 Hz, band-stop 20-80 Hz
        const struct
        {
            const char* key;
            double l_freq;
            double h_freq;
        } bands[] = {{"lowpass", -1.0, 40.0}, {"highpass", 1.0, -1.0}, {"bandpass", 1.0, 40.0}, {"bandstop", 80.0, 20.0}};
        for (const auto& band : bands) {
            const RowVectorXd h = FIRFilter::designMne(m_sfreq, band.l_freq, band.h_freq);
            const VectorXd expected = vector_of(m_oracle["create_filter"][band.key]);
            MNE_COMPARE(h.size(), expected.size());
            const double error = (h.transpose() - expected).cwiseAbs().maxCoeff() / expected.cwiseAbs().maxCoeff();
            MNE_VERIFY2(error < 1e-12, std::format("{}: {}", band.key, error));
        }
    }

    void notchFilter_matchesMnePython()
    {
        const double error = deviation(FIRFilter::notchData(m_x, m_sfreq, {60.0, 120.0, 180.0, 240.0}), m_oracle["notch_filter"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("notch_filter: {}", error));
    }

    void iirFilter_matchesMnePython()
    {
        // construct_iir_filter / create_filter(method="iir", iir_params=dict(order=4, ftype="butter", output="sos"))
        for (const auto& [name, expected] : m_oracle["iir"].to_object()) {
            const double low = expected["l_freq"].is_null() ? 0.0 : expected["l_freq"].to_double();
            const double high = expected["h_freq"].is_null() ? 0.0 : expected["h_freq"].to_double();
            const IIRFilter::FilterType type = name == "lowpass" ? IIRFilter::LowPass : name == "highpass" ? IIRFilter::HighPass
                                                                                                           : IIRFilter::BandPass;
            const std::vector<IIRBiquad> sos = IIRFilter::designButterworth(4, type, type == IIRFilter::LowPass ? high : low, high, m_sfreq);
            MNE_COMPARE(sos.size(), expected["sos"].to_array().size());
            // The response H(f) at the frequencies of the oracle
            const VectorXd freqs = vector_of(m_oracle["freqs"]);
            const VectorXd magnitude = vector_of(expected["response"]["magnitude"]);
            const VectorXd phase = vector_of(expected["response"]["phase"]);
            for (Index f = 0; f < freqs.size(); ++f) {
                const std::complex<double> z = std::polar(1.0, -2.0 * std::numbers::pi * freqs(f) / m_sfreq);
                std::complex<double> response = 1.0;
                for (const IIRBiquad& section : sos) {
                    response *= (section.b0 + section.b1 * z + section.b2 * z * z) / (1.0 + section.a1 * z + section.a2 * z * z);
                }
                MNE_VERIFY2(std::abs(std::abs(response) - magnitude(f)) < 1e-10, std::format("{} at {} Hz: |H| {} vs {}", name, freqs(f), std::abs(response), magnitude(f)));
                if (magnitude(f) > 1e-6) {
                    const double difference = std::remainder(std::arg(response) - phase(f), 2.0 * std::numbers::pi);
                    MNE_VERIFY2(std::abs(difference) < 1e-8, std::format("{} at {} Hz: phase {}", name, freqs(f), difference));
                }
            }
            // estimate_ringing_samples, construct_iir_filter's padlen and filter_data(method="iir")
            MNE_COMPARE(estimate_ringing_samples(sos), static_cast<int>(expected["ringing"].to_integer()));
            MNE_COMPARE(estimate_ringing_samples(sos), static_cast<int>(expected["padlen"].to_integer()));
            MNE_COMPARE(estimate_ringing_samples(sos), static_cast<int>(expected["construct_padlen"].to_integer()));
            auto filtered = m_x;
            iir_filter_data(MatrixView<double>(filtered.data(), filtered.rows(), filtered.cols()), sos);
            const double error = deviation(filtered, expected["filtered"], m_stride);
            MNE_VERIFY2(error < 1e-9, std::format("filter_data iir {}: {}", name, error));
        }
        auto unchanged = m_x;
        iir_filter_data(MatrixView<double>(unchanged.data(), unchanged.rows(), unchanged.cols()), {});
        MNE_COMPARE(unchanged, m_x);
    }

    void resample_matchesMnePython()
    {
        const JSONValue& expected = m_oracle["resample"];
        // mne.filter.resample(x, up, down) (fft, npad=100) and with method="polyphase"
        double error = deviation(Resample::resampleFft(m_x, 1.0, 3.0, 100), expected["fft_1_3"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("resample fft 1/3: {}", error));
        error = deviation(Resample::resampleFft(m_x, 2.0, 3.0, 100), expected["fft_2_3"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("resample fft 2/3: {}", error));
        error = deviation(Resample::resamplePolyphase(m_x, 2.0, 3.0), expected["polyphase_2_3"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("resample polyphase 2/3: {}", error));
        MNE_COMPARE(Resample::resamplePolyphase(m_x, 3.0, 3.0), m_x);

        // raw.resample(100, events=events), with the stimulus channels and the events
        Info info = m_info;
        MatrixXd data = m_all;
        int first = m_first;
        MatrixXi events = events_of(expected["events"]);
        MNE_VERIFY(resample_raw(info, data, first, 100.0, &events).has_value());
        MatrixXd picked(static_cast<Index>(m_picks.size()), data.cols());
        for (std::size_t k = 0; k < m_picks.size(); ++k) {
            picked.row(static_cast<Index>(k)) = data.row(m_picks[k]);
        }
        error = deviation(picked, expected["raw_100"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("raw.resample: {}", error));
        MNE_COMPARE(static_cast<double>(info.sfreq), expected["raw_100_sfreq"].to_double());
        MNE_COMPARE(first, static_cast<int>(expected["raw_100_first_samp"].to_integer()));
        MNE_VERIFY(std::abs(info.lowpass - expected["raw_100_lowpass"].to_double()) < 1e-5);
        MNE_COMPARE(events, events_of(expected["raw_100_events"]));
        // The stimulus channel: the first non-zero value of each new sample's span, every trigger kept
        const int stim = m_info.channelIndex("STI 014");
        std::vector<std::vector<int>> steps;
        for (Index i = 1; i < data.cols(); ++i) {
            if (data(stim, i) != data(stim, i - 1)) {
                steps.push_back({static_cast<int>(i), static_cast<int>(data(stim, i))});
            }
        }
        std::vector<std::vector<int>> expectedSteps;
        for (const JSONValue& step : expected["raw_100_stim"].to_array()) {
            expectedSteps.push_back({static_cast<int>(step.to_array()[0].to_integer()), static_cast<int>(step.to_array()[1].to_integer())});
        }
        MNE_COMPARE(steps, expectedSteps);
        MNE_VERIFY(!resample_raw(info, data, first, 0.0).has_value());
        MNE_VERIFY(!resample_raw(info, data, first, 50.0, nullptr, "sinc").has_value());
        MNE_VERIFY(!resample_raw(info, picked, first, 50.0).has_value());
        MNE_VERIFY(resample_raw(info, data, first, 100.0).has_value());
        MNE_COMPARE(data.cols(), picked.cols());
    }

    void detrend_matchesMnePython()
    {
        for (const int order : {0, 1}) {
            Expected<MatrixXd> detrended = detrend(m_x, order);
            MNE_VERIFY(detrended.has_value());
            // The mean (order 0) is near zero, so the sums are compared to the root of the sum of squares
            const double error = deviation(*detrended, m_oracle["detrend"][order == 0 ? "order_0" : "order_1"], m_stride);
            MNE_VERIFY2(error < 1e-10, std::format("detrend {}: {}", order, error));
        }
        MNE_VERIFY(!detrend(m_x, 2).has_value());
    }

    void savgolFilter_matchesMnePython()
    {
        Expected<MatrixXd> smoothed = savgol_filter(m_x, m_sfreq, 20.0);
        MNE_VERIFY(smoothed.has_value());
        const double error = deviation(*smoothed, m_oracle["savgol"], m_stride);
        MNE_VERIFY2(error < 1e-9, std::format("savgol_filter: {}", error));
        MNE_VERIFY(!savgol_filter(m_x, m_sfreq, m_sfreq).has_value());
        MNE_VERIFY(!savgol_filter(m_x.leftCols(10), m_sfreq, 20.0).has_value());
    }

    void applyHilbert_matchesMnePython()
    {
        const JSONValue& expected = m_oracle["hilbert"];
        MNE_COMPARE(next_fast_len(m_x.cols()), static_cast<Index>(expected["n_fft"].to_integer()));
        // raw.apply_hilbert() transforms the data channels (not the EOG channel, the last pick)
        const Index data = m_x.rows() - 1;
        Expected<Eigen::MatrixXcd> analytic = apply_hilbert(m_x.topRows(data));
        MNE_VERIFY(analytic.has_value());
        MatrixXd real = m_x;
        MatrixXd imag = MatrixXd::Zero(m_x.rows(), m_x.cols());
        real.topRows(data) = analytic->real();
        imag.topRows(data) = analytic->imag();
        double error = std::max(deviation(real, expected["real"], m_stride), deviation(imag, expected["imag"], m_stride));
        MNE_VERIFY2(error < 1e-10, std::format("apply_hilbert: {}", error));
        Expected<MatrixXd> envelope = hilbert_envelope(m_x.topRows(data));
        MNE_VERIFY(envelope.has_value());
        MatrixXd enveloped = m_x;
        enveloped.topRows(data) = *envelope;
        error = deviation(enveloped, expected["envelope"], m_stride);
        MNE_VERIFY2(error < 1e-10, std::format("apply_hilbert(envelope=True): {}", error));
        MNE_VERIFY(!apply_hilbert(m_x, 10).has_value());
        MNE_VERIFY(!hilbert_envelope(m_x, 10).has_value());
        // An odd FFT length
        Expected<Eigen::MatrixXcd> odd = apply_hilbert(m_x.leftCols(101), 101);
        MNE_VERIFY(odd.has_value() && (odd->real() - m_x.leftCols(101)).cwiseAbs().maxCoeff() < 1e-12 * m_x.leftCols(101).cwiseAbs().maxCoeff());
        MNE_COMPARE(next_fast_len(5), Index(5));
        MNE_COMPARE(next_fast_len(97), Index(100));
    }

private:
    JSONDocument m_oracle;
    Info m_info;
    MatrixXd m_all;
    MatrixXd m_x;
    std::vector<int> m_picks;
    int m_first = 0;
    int m_stride = 1;
    double m_sfreq = 0.0;
};

MNE_TEST_MAIN(TestDspFilterPython,
              MNE_TEST(createFilter_matchesMnePython),
              MNE_TEST(notchFilter_matchesMnePython),
              MNE_TEST(iirFilter_matchesMnePython),
              MNE_TEST(resample_matchesMnePython),
              MNE_TEST(detrend_matchesMnePython),
              MNE_TEST(savgolFilter_matchesMnePython),
              MNE_TEST(applyHilbert_matchesMnePython))
