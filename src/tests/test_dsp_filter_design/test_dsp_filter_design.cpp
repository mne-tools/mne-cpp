//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_filter_design.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The filter designer against MNE-Python and scipy: every family (FIR window method with Hamming, Hann,
 *           Blackman and Kaiser windows, firwin and firwin2; FIR equiripple; IIR Butterworth, Chebyshev I and II,
 *           elliptic and Bessel of given and of least order) and band type, the FIR and IIR notch, every phase, at
 *           the sampling frequency of the MNE sample data and at 1000 Hz, and the sample data filtered as
 *           raw.filter and raw.notch_filter filter it.
 *
 * The expected values were generated with MNE-Python 1.13 and scipy (data/make_filter_design_oracle.py, the pinned
 * reference environment): mne.filter.create_filter and construct_iir_filter (taps, sections, padlen),
 * scipy.signal.remez, iirnotch, buttord / cheb1ord / cheb2ord / ellipord, freqz / sosfreqz and group_delay (response
 * and delay), the characteristics measured with scipy on the same frequencies (pass-band ripple, stop-band
 * attenuation, group delay range, -3 dB and -6 dB frequencies by brentq, pole radius), and mne.io.Raw.filter /
 * Raw.notch_filter on the first 10 s of sample_audvis_raw.fif.
 *
 * Tolerances (kExact): FIR taps 1e-10 of the largest tap; IIR sections 1e-9 of their largest coefficient; the
 * response as applied 1e-9 absolute (the pass band is at 1) and 1e-7 dB where it is above 1e-6; the group delay 1e-6
 * of 1 + 10 |delay| samples where the gain is above 0.01 (scipy.signal.group_delay of a polynomial loses 8e-6 of the
 * 450 samples of a 0.5 Hz high-pass near 0.5 Hz, where the delay of every section evaluated as here agrees with the
 * closed form of its poles within 3e-9); ripple and attenuation 1e-6 dB; the -3 and -6 dB frequencies 1e-8 Hz; the
 * filtered data 1e-10 of their largest value. The minimum phases (kMinimumPhase) are as well determined as scipy's
 * homomorphic method allows (see there).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/fir_design.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/dsp/raw_processing.h>
#include <mne/dsp/raw_filter.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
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

std::vector<double> list_of(const JSONValue& values)
{
    std::vector<double> out;
    for (const JSONValue& v : values.to_array()) {
        out.push_back(v.to_double());
    }
    return out;
}

/** The design of an oracle case, read by raw_filter_from_json (so the JSON names are checked as well). */
FilterDesign design_of(const JSONValue& design)
{
    Expected<RawFilter> filter = raw_filter_from_json(JSONObject{{"design", design}});
    MNE_CHECK(filter.has_value());
    return filter ? filter->design : FilterDesign{};
}

NotchDesign notch_of(const JSONValue& design)
{
    Expected<RawFilter> filter = raw_filter_from_json(JSONObject{{"notch_design", design}});
    MNE_CHECK(filter.has_value());
    return filter ? filter->notch_design : NotchDesign{};
}

/** The largest relative deviation of @p data from the statistics of the oracle (sum, sum of squares, samples). */
double deviation(const Matrix<double>& data, const JSONValue& expected, int stride)
{
    const JSONArray& shape = expected["shape"].to_array();
    if (std::cmp_not_equal(data.extent(0), shape[0].to_integer()) || std::cmp_not_equal(data.extent(1), shape[1].to_integer())) {
        return std::numeric_limits<double>::infinity();
    }
    const VectorXd sums = vector_of(expected["sum"]);
    const VectorXd squares = vector_of(expected["sum_squares"]);
    double worst = 0.0;
    for (std::size_t r = 0; r < data.extent(0); ++r) {
        const double scale = std::sqrt(squares(r) * static_cast<double>(data.extent(1)));
        double sum = 0.0;
        double square = 0.0;
        for (std::size_t t = 0; t < data.extent(1); ++t) {
            const double value = data[r, t];
            if (!std::isfinite(value)) {
                return std::numeric_limits<double>::infinity();
            }
            sum += value;
            square += value * value;
        }
        worst = std::max(worst, std::abs(sum - sums(r)) / scale);
        worst = std::max(worst, std::abs(square / squares(r) - 1.0));
        const VectorXd trace = vector_of(expected["traces"][static_cast<std::size_t>(r)]);
        const double largest = trace.cwiseAbs().maxCoeff();
        for (Index i = 0; i < trace.size(); ++i) {
            worst = std::max(worst, std::abs(data[r, i * stride] - trace(i)) / largest);
        }
    }
    return worst;
}

/** The largest difference of two sorted lists of frequencies; infinity if their lengths differ. */
double list_error(const std::vector<double>& actual, const std::vector<double>& expected)
{
    if (actual.size() != expected.size()) {
        return std::numeric_limits<double>::infinity();
    }
    double worst = 0.0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        worst = std::max(worst, std::abs(actual[i] - expected[i]));
    }
    return worst;
}

/** What a design may differ from MNE-Python / scipy by. */
struct Tolerance
{
    double taps;         /**< FIR taps relative to the largest. */
    double response;     /**< |H| as applied, absolute. */
    double decibel;      /**< |H| as applied in dB where it is above decibelFloor. */
    double decibelFloor; /**< The gain above which decibel applies. */
    double delay;        /**< Group delay relative to 1 + 10 |delay|. */
    double level;        /**< Ripple and attenuation in dB. */
    double cutoff;       /**< -3 dB and -6 dB frequencies in Hz. */
};

/** Coefficients designed by the same arithmetic: rounding only. */
constexpr Tolerance kExact{1e-10, 1e-9, 1e-7, 1e-6, 1e-6, 1e-6, 1e-8};

/** The minimum phases: scipy.signal.minimum_phase lifts |H| by 1e-7 of its smallest positive value, the rounding noise of
 *  the deepest stop-band bin of a 2^20-point FFT, so scipy itself changes its taps by up to 5e-6, the gain at 0 Hz of a
 *  minimum-half high-pass by 1.2e-4 (0.6 dB of its 55 dB) and filtered data by 2e-5 when the input changes by 1e-16. */
constexpr Tolerance kMinimumPhase{1e-5, 5e-4, 1e-3, 0.1, 1e-3, 1.0, 1e-3};

/** The largest difference of second-order sections from scipy's rows [b0, b1, b2, 1, a1, a2], relative to the row. */
double sos_error(const std::vector<IIRBiquad>& sos, const std::vector<std::array<double, 6>>& expected)
{
    if (sos.size() != expected.size()) {
        return std::numeric_limits<double>::infinity();
    }
    double worst = 0.0;
    for (std::size_t k = 0; k < sos.size(); ++k) {
        const std::array<double, 6>& s = expected[k];
        double scale = 0.0;
        for (const double v : s) {
            scale = std::max(scale, std::abs(v));
        }
        const IIRBiquad& b = sos[k];
        for (const double v : {b.b0 - s[0], b.b1 - s[1], b.b2 - s[2], 1.0 - s[3], b.a1 - s[4], b.a2 - s[5]}) {
            worst = std::max(worst, std::abs(v) / scale);
        }
    }
    return worst;
}

/** The largest relative difference of two sets of roots, each sorted by real and then imaginary part. */
double roots_error(std::vector<std::complex<double>> actual, std::vector<std::complex<double>> expected)
{
    if (actual.size() != expected.size()) {
        return std::numeric_limits<double>::infinity();
    }
    const auto order = [](const std::complex<double>& a, const std::complex<double>& b) {
        return a.real() != b.real() ? a.real() < b.real() : a.imag() < b.imag();
    };
    std::ranges::sort(actual, order);
    std::ranges::sort(expected, order);
    double worst = 0.0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        worst = std::max(worst, std::abs(actual[i] - expected[i]) / std::abs(expected[i]));
    }
    return worst;
}

/** Whether the design fails with a message containing @p text. */
bool fails_with(const Expected<DesignedFilter>& designed, std::string_view text)
{
    return !designed.has_value() && std::string(designed.error().what()).find(text) != std::string::npos;
}

/** Whether the design has a warning starting with @p text. */
bool warns(const Expected<DesignedFilter>& designed, std::string_view text)
{
    return designed.has_value() && std::ranges::any_of(designed->warnings, [&](const std::string& w) { return w.starts_with(text); });
}

/** The difference of two attenuations; both at the 400 dB floor (a zero of the response) count as equal. */
double attenuation_error(double actual, double expected)
{
    if (actual > 250.0 && expected > 250.0) {
        return 0.0;
    }
    return std::abs(actual - expected);
}

} // namespace

//=============================================================================================================
/**
 * @brief The filter designer against MNE-Python and scipy.
 */
class TestDspFilterDesign
{
public:
    void initTestCase()
    {
        m_oracle = read_json(std::filesystem::path(DATA_DIR) / "filter_design_oracle.json");
        MNE_VERIFY(m_oracle.is_object());
    }

    void designs_matchMnePython()
    {
        for (const JSONValue& entry : m_oracle["designs"].to_array()) {
            const std::string name = entry["name"].to_std_string();
            const FilterDesign design = design_of(entry["design"]);
            Expected<DesignedFilter> designed = create_filter(entry["sfreq"].to_double(), entry["l_freq"].to_double(), entry["h_freq"].to_double(), design);
            MNE_VERIFY2(designed.has_value(), std::format("{}: {}", name, designed ? std::string() : std::string(designed.error().what())));
            MNE_COMPARE(std::string(filter_band_name(designed->band)), entry["band"].to_std_string());
            const bool minimumPhase = design.phase == FilterPhase::Minimum || design.phase == FilterPhase::MinimumHalf;
            check_filter(name, *designed, entry, minimumPhase ? kMinimumPhase : kExact);
            if (entry.to_object().contains("order")) {
                MNE_COMPARE(designed->order, static_cast<int>(entry["order"].to_integer()));
                const double wnError = list_error(designed->wn, list_of(entry["wn"]));
                MNE_VERIFY2(wnError < 1e-9, std::format("{}: natural frequencies differ by {} Hz", name, wnError));
            }
        }
    }

    void notches_matchMnePython()
    {
        for (const JSONValue& entry : m_oracle["notches"].to_array()) {
            const std::string name = entry["name"].to_std_string();
            Expected<DesignedFilter> designed = create_notch_filter(entry["sfreq"].to_double(), list_of(entry["freqs"]), notch_of(entry["notch"]));
            MNE_VERIFY2(designed.has_value(), std::format("{}: {}", name, designed ? std::string() : std::string(designed.error().what())));
            check_filter(name, *designed, entry, kExact);
            const FilterCharacteristics c = filter_characteristics(*designed);
            const VectorXd expected = vector_of(entry["characteristics"]["notch_attenuation"]);
            MNE_COMPARE(static_cast<Index>(c.notch_attenuation.size()), expected.size());
            for (Index i = 0; i < expected.size(); ++i) {
                const double error = attenuation_error(c.notch_attenuation[static_cast<std::size_t>(i)], expected(i));
                MNE_VERIFY2(error < 1e-5, std::format("{}: attenuation at the line frequency {} differs by {} dB", name, i, error));
            }
        }
    }

    void rawFilter_matchesMnePython()
    {
        const JSONValue& raw = m_oracle["raw"];
        Expected<Raw> recording = read_raw(resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif");
        MNE_VERIFY(recording.has_value());
        const int first = static_cast<int>(raw["first_samp"].to_integer());
        const int samples = static_cast<int>(raw["n_times"].to_integer());
        MatrixXd all;
        MatrixXd times;
        MNE_VERIFY(recording->read_raw_segment(all, times, first, first + samples - 1));
        const double sfreq = raw["sfreq"].to_double();
        MNE_COMPARE(static_cast<double>(recording->info.sfreq), sfreq);
        std::vector<int> picks;
        for (const JSONValue& channel : raw["picks"].to_array()) {
            picks.push_back(recording->info.channelIndex(channel.to_std_string()));
            MNE_VERIFY(picks.back() >= 0);
        }
        Matrix<double> x(picks.size(), all.cols());
        for (Index t = 0; t < all.cols(); ++t) {
            for (std::size_t k = 0; k < picks.size(); ++k) {
                x[k, t] = all(picks[k], t);
            }
        }
        const int stride = static_cast<int>(raw["stride"].to_integer());
        for (const JSONValue& entry : raw["cases"].to_array()) {
            const std::string name = entry["name"].to_std_string();
            RawFilter filter;
            filter.highpass = entry["l_freq"].to_double();
            filter.lowpass = entry["h_freq"].to_double();
            filter.active = true;
            if (entry["design"].is_object()) {
                filter.design = design_of(entry["design"]);
            }
            if (entry["notch"].is_object()) {
                filter.notch = list_of(entry["notch"]["freqs"]);
                filter.notch_design = notch_of(entry["notch"]["design"]);
            }
            MNE_VERIFY2(raw_filter_problem(sfreq, filter).empty(), std::format("{}: {}", name, raw_filter_problem(sfreq, filter)));
            // MNE Browse's pipeline: filter_raw over the recording
            const double error = deviation(filter_raw(x, sfreq, filter), entry["filtered"], stride);
            std::printf("raw %-24s max deviation %.3g of the signal range\n", name.c_str(), error);
            const bool minimumPhase = filter.design.phase == FilterPhase::Minimum || filter.design.phase == FilterPhase::MinimumHalf;
            MNE_VERIFY2(error < (minimumPhase ? 2e-4 : 1e-10), std::format("raw {}: {}", name, error));
        }
    }

    void invalidDesigns_areRejected()
    {
        const double sfreq = 600.614990234375;
        // Edges at or beyond Nyquist, none at all, equal ones
        MNE_VERIFY(!create_filter(sfreq, 0.0, 300.5, FilterDesign{}).has_value());
        MNE_VERIFY(!create_filter(sfreq, 0.0, 0.0, FilterDesign{}).has_value());
        MNE_VERIFY(!create_filter(sfreq, 10.0, 10.0, FilterDesign{}).has_value());
        // A stop band below 0 Hz (MNE-Python: "Lower stop frequency negative")
        FilterDesign wide;
        wide.l_trans_bandwidth = 2.0;
        MNE_VERIFY(!create_filter(sfreq, 1.0, 0.0, wide).has_value());
        // An FIR length too short for its transition (MNE-Python's ValueError)
        FilterDesign shortFir;
        shortFir.length = 101;
        MNE_VERIFY(!create_filter(sfreq, 1.0, 40.0, shortFir).has_value());
        // Phases the family does not have
        FilterDesign forwardFir;
        forwardFir.phase = FilterPhase::Forward;
        MNE_VERIFY(!create_filter(sfreq, 1.0, 40.0, forwardFir).has_value());
        FilterDesign minimumIir;
        minimumIir.family = FilterFamily::Butterworth;
        minimumIir.phase = FilterPhase::Minimum;
        MNE_VERIFY(!create_filter(sfreq, 1.0, 40.0, minimumIir).has_value());
        // Bessel has no order selection
        FilterDesign besselAuto;
        besselAuto.family = FilterFamily::Bessel;
        besselAuto.order = 0;
        MNE_VERIFY(!create_filter(sfreq, 0.0, 40.0, besselAuto).has_value());
        // An FIR band-stop whose automatic transitions swallow the stop band (MNE-Python: "not sufficiently separated")
        MNE_VERIFY(!create_filter(sfreq, 52.0, 48.0, FilterDesign{}).has_value());
        // A notch reaching Nyquist, none at all
        MNE_VERIFY(!create_notch_filter(sfreq, {300.0}, NotchDesign{}).has_value());
        MNE_VERIFY(!create_notch_filter(sfreq, {}, NotchDesign{}).has_value());
        // raw_filter_problem says why
        MNE_VERIFY(!raw_filter_problem(sfreq, RawFilter{.highpass = -1.0}).empty());
        MNE_VERIFY(!raw_filter_problem(sfreq, RawFilter{.lowpass = 600.0}).empty());
        MNE_VERIFY(raw_filter_problem(sfreq, RawFilter{}).empty());
    }

    void warnings_likeMnePython()
    {
        const double sfreq = 1000.0;
        // A short firwin2 design has little attenuation at its stop frequency
        FilterDesign shortDesign;
        shortDesign.fir_design = FirDesign::Firwin2;
        shortDesign.length = 31;
        Expected<DesignedFilter> weak = create_filter(sfreq, 0.0, 40.0, shortDesign);
        MNE_VERIFY(weak.has_value());
        MNE_VERIFY(!weak->warnings.empty() && weak->warnings.front().starts_with("Attenuation at stop frequency"));
        // Longer than the data
        Expected<DesignedFilter> longer = create_filter(sfreq, 1.0, 40.0, FilterDesign{}, 1000);
        MNE_VERIFY(longer.has_value());
        MNE_VERIFY(!longer->warnings.empty() && longer->warnings.back().starts_with("filter_length (3301) is longer than the signal (1000)"));
        // An equiripple design shorter than Kaiser's estimate misses its attenuation target
        FilterDesign equiripple;
        equiripple.family = FilterFamily::FirEquiripple;
        equiripple.h_trans_bandwidth = 10.0;
        equiripple.length = 51;
        Expected<DesignedFilter> missed = create_filter(sfreq, 0.0, 40.0, equiripple);
        MNE_VERIFY(missed.has_value());
        MNE_VERIFY(!missed->warnings.empty() && missed->warnings.back().starts_with("The equiripple design reaches"));
    }

    void characteristics_followFromTheDesign()
    {
        const double sfreq = 1000.0;
        // Linear phase: (N - 1) / 2 samples of delay at every frequency, causal; zero phase: none, non-causal
        FilterDesign linear;
        linear.phase = FilterPhase::Linear;
        Expected<DesignedFilter> f = create_filter(sfreq, 0.0, 40.0, linear);
        MNE_VERIFY(f.has_value());
        FilterCharacteristics c = filter_characteristics(*f);
        MNE_VERIFY(c.causal && c.linear_phase && !c.zero_phase);
        MNE_COMPARE(c.delay_min, (static_cast<double>(f->fir.size()) - 1.0) / 2.0);
        MNE_COMPARE(c.delay_max, c.delay_min);
        // Forward-backward IIR: effective order twice the poles, zero phase; poles inside the unit circle
        FilterDesign butter;
        butter.family = FilterFamily::Butterworth;
        f = create_filter(sfreq, 1.0, 40.0, butter);
        MNE_VERIFY(f.has_value());
        c = filter_characteristics(*f);
        MNE_COMPARE(c.poles, 8);
        MNE_COMPARE(c.sections, 4);
        MNE_COMPARE(c.effective_order, 16);
        MNE_VERIFY(c.zero_phase && !c.causal && c.stable && c.max_pole_radius < 1.0);
        // The -6 dB point of a forward-backward Butterworth is its -3 dB point of one pass, the edge (closed form)
        MNE_VERIFY(c.cutoff_6db.size() == 2 && std::abs(c.cutoff_6db[1] - 40.0) < 0.05);
        // The group delay of a causal Butterworth high-pass against the closed form of its poles: two zeros at z = 1
        // delay by half a sample each, a pole r e^(i theta) by (r^2 - r cos(w - theta)) / (1 - 2 r cos(w - theta) + r^2)
        FilterDesign causal;
        causal.family = FilterFamily::Butterworth;
        causal.order = 2;
        causal.phase = FilterPhase::Forward;
        f = create_filter(sfreq, 0.5, 0.0, causal);
        MNE_VERIFY(f.has_value());
        for (const double hz : {0.5, 1.0, 2.0, 10.0}) {
            const double w = 2.0 * std::numbers::pi * hz / sfreq;
            double expected = 1.0;
            for (const std::complex<double>& p : sos_poles(f->sos)) {
                const double r = std::abs(p);
                const double cosine = std::cos(w - std::arg(p));
                expected -= (r * r - r * cosine) / (1.0 - 2.0 * r * cosine + r * r);
            }
            MNE_VERIFY2(std::abs(filter_group_delay(*f, hz) - expected) < 1e-7, std::format("{} Hz: {} samples, closed form {}", hz, filter_group_delay(*f, hz), expected));
        }
        // The impulse response of the zero-phase FIR is centred on 0 and sums to the gain at 0 Hz
        const ImpulseResponse impulse = filter_impulse_response(*create_filter(sfreq, 0.0, 40.0, FilterDesign{}));
        MNE_COMPARE(impulse.times[0], -impulse.times.view().back());
        const auto values = impulse.values.view();
        MNE_VERIFY(std::abs(std::accumulate(values.begin(), values.end(), 0.0) - 1.0) < 1e-9);
        // The forward-backward IIR impulse response is symmetric about its peak at lag zero.
        const ImpulseResponse twoPass = filter_impulse_response(*create_filter(sfreq, 0.0, 40.0, butter));
        const auto response = twoPass.values.view();
        const double peak = response[response.size() / 2];
        for (std::size_t i = 0; i < response.size() / 2; ++i) {
            MNE_VERIFY(std::abs(response[i] - response[response.size() - 1 - i]) < 1e-12 * peak);
        }
    }

    void rawFilterJson_roundTrips()
    {
        RawFilter filter;
        filter.highpass = 0.5;
        filter.lowpass = 45.0;
        filter.notch = {50.0, 100.0};
        filter.active = true;
        filter.design.family = FilterFamily::Elliptic;
        filter.design.phase = FilterPhase::Forward;
        filter.design.order = 0;
        filter.design.passband_ripple = 0.5;
        filter.notch_design.method = NotchMethod::IirNotch;
        filter.notch_design.quality = 25.0;
        Expected<RawFilter> back = raw_filter_from_json(JSONValue(raw_filter_json(filter)));
        MNE_VERIFY(back.has_value() && *back == filter);
        // A filter stored before 3.0.0 has no design: MNE-Python's FIR defaults, which it meant
        Expected<RawFilter> old = raw_filter_from_json(JSONValue(JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{60.0}}, {"active", true}}));
        MNE_VERIFY(old.has_value());
        MNE_VERIFY(old->design == FilterDesign{} && old->notch_design == NotchDesign{});
        MNE_VERIFY(!raw_filter_from_json(JSONValue(JSONObject{{"design", JSONObject{{"family", "chebyshev"}}}})).has_value());
        MNE_VERIFY(!raw_filter_from_json(JSONValue(JSONObject{{"design", JSONObject{{"phase", "acausal"}}}})).has_value());
    }

    void iirDesigns_matchScipyBeyondTheOracle()
    {
        // Expected values generated with scipy 1.18.1 (the scipy of the pinned MNE-Python reference environment).
        // signal.ellipap(2, 0.1, 200): the Jacobi functions at the parameters m < 1e-9 and 1 - m < 1e-9 (Cephes' series)
        Expected<ZeroPoleGain> ellip = iir_prototype(IirFamily::Elliptic, 2, 0.1, 200.0);
        MNE_VERIFY(ellip.has_value());
        MNE_VERIFY(roots_error(ellip->zeros, {{0.0, 181000.04443235372}, {0.0, -181000.04443235372}}) < 1e-9);
        MNE_VERIFY(roots_error(ellip->poles, {{-1.1861781225520043, -1.3809484200201834}, {-1.1861781225520043, 1.3809484200201834}}) < 1e-12);
        MNE_VERIFY(std::abs(ellip->gain / 9.99999999999998e-11 - 1.0) < 1e-9);
        // signal.ellipap(1, 0.5, 40): first order, one real pole
        ellip = iir_prototype(IirFamily::Elliptic, 1, 0.5, 40.0);
        MNE_VERIFY(ellip.has_value() && ellip->zeros.empty());
        MNE_VERIFY(roots_error(ellip->poles, {{-2.8627751612431886, 0.0}}) < 1e-14);
        MNE_VERIFY(std::abs(ellip->gain - 2.8627751612431886) < 1e-14);

        // Odd orders: the last real pole gets a section of its own (signal.butter / cheby1 / cheby2 / ellip, sos)
        const auto sections = [](int order, std::vector<double> wn, FilterBand band, IirFamily family, double rp, double rs) {
            Expected<ZeroPoleGain> zpk = iirfilter_zpk(order, wn, band, family, rp, rs);
            return zpk ? zpk_to_sos(*zpk) : std::vector<IIRBiquad>{};
        };
        // signal.butter(3, 0.2, output="sos")
        MNE_VERIFY(sos_error(sections(3, {0.2}, FilterBand::LowPass, IirFamily::Butterworth, 0.0, 0.0),
                             {{0.01809893300751443, 0.03619786601502886, 0.01809893300751443, 1.0, -0.5095254494944288, 0.0},
                              {1.0, 1.0, 0.0, 1.0, -1.2505164308487402, 0.5457233155094579}}) < 1e-12);
        // signal.cheby1(3, 1, 0.3, "highpass", output="sos")
        MNE_VERIFY(sos_error(sections(3, {0.3}, FilterBand::HighPass, IirFamily::ChebyshevI, 1.0, 0.0),
                             {{0.3251150096182251, -0.6502300192364502, 0.3251150096182251, 1.0, 0.015298301198029768, 0.0},
                              {1.0, -1.0, 0.0, 1.0, -0.9757995863927256, 0.6655283204344802}}) < 1e-12);
        // signal.cheby2(3, 40, 0.25, output="sos")
        MNE_VERIFY(sos_error(sections(3, {0.25}, FilterBand::LowPass, IirFamily::ChebyshevII, 0.0, 40.0),
                             {{0.011557298120676705, 0.011557298120676705, 0.0, 1.0, -0.7453115153052399, 0.0},
                              {1.0, -1.2553041442043, 1.0, 1.0, -1.7008402367868583, 0.7684261115465932}}) < 1e-12);
        // signal.ellip(3, 1, 40, [0.2, 0.4], "bandstop", output="sos")
        MNE_VERIFY(sos_error(sections(3, {0.2, 0.4}, FilterBand::BandStop, IirFamily::Elliptic, 1.0, 40.0),
                             {{0.49979003368148306, -0.6177744561072226, 0.49979003368148306, 1.0, -0.7628137262993113, 0.23425853623724519},
                              {1.0, -1.0344370852449094, 0.9999999999999999, 1.0, -0.5870166486549081, 0.8481397967387979},
                              {1.0, -1.4038656710798176, 0.9999999999999999, 1.0, -1.5327133057504359, 0.9023530484814843}}) < 1e-10);
        // signal.ellip(5, 0.5, 50, 0.3, output="sos")
        MNE_VERIFY(sos_error(sections(5, {0.3}, FilterBand::LowPass, IirFamily::Elliptic, 0.5, 50.0),
                             {{0.016768848828776075, 0.005312378863260973, 0.01676884882877607, 1.0, -0.6420124145498918, 0.0},
                              {1.0, 1.0, 0.0, 1.0, -1.1797773260677744, 0.5970890638542681},
                              {1.0, -0.47445484010394134, 0.9999999999999999, 1.0, -1.0843410634474087, 0.877788892278377}}) < 1e-10);
        // signal.zpk2sos([], [], 2.0) and signal.zpk2sos([0.5], [], 1.0): a gain alone, zeros without poles
        MNE_VERIFY(sos_error(zpk_to_sos(ZeroPoleGain{.zeros = {}, .poles = {}, .gain = 2.0}), {{2.0, 0.0, 0.0, 1.0, 0.0, 0.0}}) == 0.0);
        MNE_VERIFY(sos_error(zpk_to_sos(ZeroPoleGain{.zeros = {{0.5, 0.0}}, .poles = {}, .gain = 1.0}), {{1.0, -0.5, 0.0, 1.0, 0.0, 0.0}}) == 0.0);

        // signal.zpk2sos([], [0.5], 0.5): one real pole, implicit zero at the origin.
        DesignedFilter smoother;
        smoother.sfreq = 256.0;
        smoother.family = FilterFamily::Butterworth;
        smoother.phase = FilterPhase::Forward;
        smoother.sos = zpk_to_sos(ZeroPoleGain{.zeros = {}, .poles = {{0.5, 0.0}}, .gain = 0.5});
        MNE_VERIFY(sos_error(smoother.sos, {{0.5, 0.0, 0.0, 1.0, -0.5, 0.0}}) == 0.0);
        const ImpulseResponse impulse = filter_impulse_response(smoother, 12);
        MNE_COMPARE(impulse.values.size(), 12u);
        for (std::size_t i = 0; i < impulse.values.size(); ++i) {
            MNE_COMPARE(impulse.times[i], static_cast<double>(i) / 256.0);
            MNE_COMPARE(impulse.values[i], std::ldexp(0.5, -static_cast<int>(i)));
        }

        // What scipy refuses
        MNE_VERIFY(!iir_prototype(IirFamily::Butterworth, 0, 0.0, 0.0).has_value());
        MNE_VERIFY(!iir_prototype(IirFamily::ChebyshevI, 4, 0.0, 0.0).has_value());
        MNE_VERIFY(!iir_prototype(IirFamily::ChebyshevII, 4, 0.0, 0.0).has_value());
        MNE_VERIFY(!iir_prototype(IirFamily::Bessel, 26, 0.0, 0.0).has_value());
        MNE_VERIFY(iir_prototype(IirFamily::Bessel, 25, 0.0, 0.0).has_value());
        MNE_VERIFY(!iirfilter_zpk(4, {0.2}, FilterBand::BandPass, IirFamily::Butterworth, 0.0, 0.0).has_value());
        MNE_VERIFY(!iirfilter_zpk(4, {1.0}, FilterBand::LowPass, IirFamily::Butterworth, 0.0, 0.0).has_value());
        MNE_VERIFY(!iirfilter_zpk(4, {0.4, 0.2}, FilterBand::BandPass, IirFamily::Butterworth, 0.0, 0.0).has_value());
        MNE_VERIFY(!iirfilter_zpk(0, {0.2}, FilterBand::LowPass, IirFamily::Butterworth, 0.0, 0.0).has_value());
        // The names of the families, as the engine's filter node writes them
        for (const IirFamily family : {IirFamily::Butterworth, IirFamily::ChebyshevI, IirFamily::ChebyshevII, IirFamily::Elliptic, IirFamily::Bessel}) {
            const std::optional<FilterFamily> designFamily = filter_family_of(iir_family_name(family));
            MNE_VERIFY(designFamily.has_value() && is_iir(*designFamily));
        }
    }

    void iirOrders_matchScipy()
    {
        // Expected values generated with scipy 1.18.1: the least orders and natural frequencies of buttord, cheb2ord and
        // ellipord (gpass 1 dB, gstop 40 dB) for the high-pass, band-stop and band-pass types
        const auto check = [](IirFamily family, std::vector<double> wp, std::vector<double> ws, int order, std::vector<double> wn, FilterBand band) {
            Expected<IirOrder> selected = iir_order(family, wp, ws, 1.0, 40.0);
            MNE_VERIFY(selected.has_value());
            MNE_COMPARE(selected->order, order);
            MNE_VERIFY(selected->band == band);
            MNE_VERIFY2(list_error(selected->wn, wn) < 1e-7, std::format("{}: natural frequencies differ by {}", iir_family_name(family), list_error(selected->wn, wn)));
        };
        // signal.buttord(0.3, 0.2, 1, 40)
        check(IirFamily::Butterworth, {0.3}, {0.2}, 12, {0.28574364670293406}, FilterBand::HighPass);
        // signal.cheb2ord(0.3, 0.2, 1, 40)
        check(IirFamily::ChebyshevII, {0.3}, {0.2}, 6, {0.2036646842947451}, FilterBand::HighPass);
        // signal.cheb2ord([0.1, 0.5], [0.2, 0.4], 1, 40)
        check(IirFamily::ChebyshevII, {0.1, 0.5}, {0.2, 0.4}, 5, {0.1961104699177547, 0.40636353847601325}, FilterBand::BandStop);
        // signal.cheb2ord([0.2, 0.4], [0.1, 0.5], 1, 40)
        check(IirFamily::ChebyshevII, {0.2, 0.4}, {0.1, 0.5}, 5, {0.15229159642157847, 0.489626807256614}, FilterBand::BandPass);
        // signal.ellipord([0.1, 0.5], [0.2, 0.4], 1, 40)
        check(IirFamily::Elliptic, {0.1, 0.5}, {0.2, 0.4}, 4, {0.14758181977967497, 0.4999988678324317}, FilterBand::BandStop);
        // signal.buttord(0.2, 0.3, 3, 3) is of order 0 ("Order is zero...check input parameters"): no filter
        MNE_VERIFY(!iir_order(IirFamily::Butterworth, {0.2}, {0.3}, 3.0, 3.0).has_value());
        MNE_VERIFY(!iir_order(IirFamily::Butterworth, {0.2}, {0.3}, 40.0, 1.0).has_value());
        MNE_VERIFY(!iir_order(IirFamily::Butterworth, {0.2, 0.3}, {0.3}, 1.0, 40.0).has_value());
        MNE_VERIFY(!iir_order(IirFamily::Butterworth, {0.2}, {1.0}, 1.0, 40.0).has_value());
        MNE_VERIFY(!iir_order(IirFamily::Butterworth, {0.2, 0.4}, {0.3, 0.5}, 1.0, 40.0).has_value());
        MNE_VERIFY(!iir_order(IirFamily::Bessel, {0.2}, {0.3}, 1.0, 40.0).has_value());
    }

    void firDesigns_matchScipyBeyondTheOracle()
    {
        // Expected values generated with scipy 1.18.1.
        // signal.firwin2(31, [0, 0.3, 0.3, 1], [1, 1, 0, 0], window="hamming"): a step at a repeated frequency
        const std::vector<double> step = {0.0018411944752306135, 0.0010455429638069347, -0.0013431662338485694, -0.004630010645510236, -0.005229037227087785,
                                          0.0010071570004239663, 0.012470951287913394, 0.01855613231548543, 0.006627376422212158, -0.02329340536645523,
                                          -0.049455712137725115, -0.03772391187633951, 0.03272298086218374, 0.1464800707942032, 0.25320055954952214,
                                          0.296875};
        Expected<Vector<double>> h = firwin2(31, {0.0, 0.3, 0.3, 1.0}, {1.0, 1.0, 0.0, 0.0}, FilterWindow::Hamming);
        MNE_VERIFY(h.has_value() && h->size() == 31);
        double error = 0.0;
        for (std::size_t i = 0; i < step.size(); ++i) {
            error = std::max({error, std::abs((*h)[i] - step[i]), std::abs((*h)[30 - i] - step[i])});
        }
        MNE_VERIFY2(error < 1e-12, std::format("firwin2 with a step differs by {}", error));
        // signal.remez(20, [0, 0.2, 0.3, 0.5], [1, 0], fs=1): an even length (type II), symmetric
        const std::vector<double> even = {0.006038417023538288, 0.012084962573065811, -0.015458254465550145, -0.019112379848027286, 0.02794745910805666,
                                          0.03848302113626819, -0.05570182667518331, -0.08294683832215087, 0.1464375501275388, 0.448343779413097};
        h = remez(20, {0.0, 0.2, 0.3, 0.5}, {1.0, 0.0}, {1.0, 1.0}, 1.0);
        MNE_VERIFY(h.has_value() && h->size() == 20);
        error = 0.0;
        for (std::size_t i = 0; i < even.size(); ++i) {
            error = std::max({error, std::abs((*h)[i] - even[i]), std::abs((*h)[19 - i] - even[i])});
        }
        MNE_VERIFY2(error < 1e-9, std::format("remez of even length differs by {}", error));
        // What scipy refuses
        MNE_VERIFY(!remez(21, {0.0, 0.2, 0.3, 0.5}, {1.0, 0.0}, {1.0, 1.0}, 1.0, 25, 0));
        MNE_VERIFY(!firwin_steps(31, {0.0, 0.2, 0.2, 1.0}, {1.0, 1.0, 0.0, 0.0}, FilterWindow::Hamming));
        FilterDesign narrow;
        narrow.h_trans_bandwidth = 1e-100;
        MNE_VERIFY(!create_filter(100.0, 0.0, 10.0, narrow));
        narrow.family = FilterFamily::FirEquiripple;
        MNE_VERIFY(!create_filter(100.0, 0.0, 10.0, narrow));
        MNE_VERIFY(!remez(1, {0.0, 0.2, 0.3, 0.5}, {1.0, 0.0}, {1.0, 1.0}, 1.0).has_value());
        MNE_VERIFY(!remez(21, {0.0, 0.2, 0.3}, {1.0, 0.0}, {1.0, 1.0}, 1.0).has_value());
        MNE_VERIFY(!remez(21, {0.0, 0.3, 0.2, 0.5}, {1.0, 0.0}, {1.0, 1.0}, 1.0).has_value());
        MNE_VERIFY(!remez(21, {0.0, 0.2, 0.3, 0.6}, {1.0, 0.0}, {1.0, 1.0}, 1.0).has_value());
        MNE_VERIFY(!firwin2(31, {0.1, 1.0}, {1.0, 0.0}, FilterWindow::Hamming).has_value());
        MNE_VERIFY(!firwin2(30, {0.0, 1.0}, {1.0, 1.0}, FilterWindow::Hamming).has_value());
        MNE_VERIFY(!firwin_steps(30, {0.0, 0.2, 0.3, 1.0}, {1.0, 1.0, 0.0, 0.0}, FilterWindow::Hamming).has_value());
        // Windows of no and of one sample (scipy.signal.get_window(..., 1) is [1.])
        MNE_COMPARE(fir_window(FilterWindow::Hann, 0).size(), std::size_t{0});
        const auto single = fir_window(FilterWindow::Blackman, 1);
        MNE_VERIFY(single.size() == 1 && single[0] == 1.0);
        // kaiser_attenuation inverts scipy.signal.kaiser_beta, also below 50 dB where kaiser_beta is not linear
        for (const double attenuation : {30.0, 45.0, 60.0}) {
            MNE_VERIFY2(std::abs(kaiser_attenuation(kaiser_beta(attenuation)) - attenuation) < 1e-9, std::format("{} dB", attenuation));
        }
        MNE_COMPARE(kaiser_attenuation(0.0), 21.0);
        // The least attenuation over the stop band (50 Hz to Nyquist) of a 1 kHz, 40 Hz low-pass of each window, as
        // mne.filter.create_filter(None, 1000., None, 40., fir_window=window) designs it and scipy.signal.freqz measures it
        // (MNE-Python 1.14 / scipy 1.18.1): Hamming and Hann fall about 1 dB short of their nominal attenuation, Blackman
        // with MNE-Python's length factor 5.0 by 14 dB; Kaiser's length for A = kaiser_attenuation(beta) meets A
        // (scipy.signal.firwin(449, 45, window=("kaiser", 7.0), fs=1000))
        const std::array<std::pair<FilterWindow, double>, 4> measured{{{FilterWindow::Hamming, 51.94}, {FilterWindow::Hann, 42.85}, {FilterWindow::Blackman, 60.09}, {FilterWindow::Kaiser, 72.37}}};
        for (const auto& [window, attenuation] : measured) {
            FilterDesign design;
            design.window = window;
            design.kaiser_beta = 7.0;
            Expected<DesignedFilter> f = create_filter(1000.0, 0.0, 40.0, design);
            MNE_VERIFY(f.has_value());
            const FilterCharacteristics c = filter_characteristics(*f);
            MNE_VERIFY2(std::abs(c.stopband_attenuation - attenuation) < 0.01,
                        std::format("{}: {} dB, MNE-Python {} dB (nominal {} dB)", filter_window_name(window), c.stopband_attenuation, attenuation, window_attenuation(window, 7.0)));
        }
        MNE_COMPARE(window_attenuation(FilterWindow::Hann), 44.0);
        MNE_COMPARE(window_attenuation(FilterWindow::Blackman), 74.0);
        MNE_VERIFY(std::abs(window_attenuation(FilterWindow::Kaiser, 7.0) - (7.0 / 0.1102 + 8.7)) < 1e-9);
    }

    void stopBandEdges_ofChebyshevII()
    {
        // A Chebyshev II filter of given order is designed from its stop-band edges (scipy's Wn): its stop band is
        // equiripple at exactly rs dB from the edge on (closed form), applied once; its pass band is measured a
        // transition further in
        const double sfreq = 1000.0;
        FilterDesign design;
        design.family = FilterFamily::ChebyshevII;
        design.phase = FilterPhase::Forward;
        design.order = 6;
        design.stopband_attenuation = 50.0;
        design.l_trans_bandwidth = 4.0;
        design.h_trans_bandwidth = 10.0;
        struct Case
        {
            double l_freq;
            double h_freq;
            FilterBand band;
            std::vector<std::pair<double, double>> stopbands;
            std::vector<std::pair<double, double>> passbands;
        };
        const std::vector<Case> cases = {
            {0.0, 100.0, FilterBand::LowPass, {{100.0, 500.0}}, {{0.0, 90.0}}},
            {20.0, 0.0, FilterBand::HighPass, {{0.0, 20.0}}, {{24.0, 500.0}}},
            {20.0, 100.0, FilterBand::BandPass, {{0.0, 20.0}, {100.0, 500.0}}, {{24.0, 90.0}}},
            // The transition bands overlap: measure the pass band at the midpoint only.
            {20.0, 24.0, FilterBand::BandPass, {{0.0, 20.0}, {24.0, 500.0}}, {{22.0, 22.0}}},
            {100.0, 20.0, FilterBand::BandStop, {{20.0, 100.0}}, {{0.0, 10.0}, {104.0, 500.0}}},
        };
        for (const Case& test : cases) {
            Expected<DesignedFilter> f = create_filter(sfreq, test.l_freq, test.h_freq, design);
            MNE_VERIFY(f.has_value());
            MNE_VERIFY(f->band == test.band);
            MNE_VERIFY(f->stopbands == test.stopbands);
            MNE_VERIFY(f->passbands == test.passbands);
            const FilterCharacteristics c = filter_characteristics(*f);
            MNE_VERIFY2(std::abs(c.stopband_attenuation - 50.0) < 1e-6, std::format("{}: {} dB", filter_band_name(test.band), c.stopband_attenuation));
            MNE_COMPARE(c.poles, test.band == FilterBand::BandPass || test.band == FilterBand::BandStop ? 12 : 6);
            MNE_VERIFY(c.causal && !c.zero_phase && c.stable);
            if (test.h_freq == 24.0) {
                // scipy.signal.freqz_sos(cheby2(6, 50, [20, 24], 'bandpass', fs=1000, output='sos'), [22], fs=1000)
                MNE_VERIFY(std::abs(filter_response(*f, 22.0) - std::complex<double>(0.9745472586281854, -0.22418215963851038)) < 1e-10);
            }
        }
    }

    void designErrors_sayWhy()
    {
        const double sfreq = 1000.0;
        MNE_VERIFY(fails_with(create_filter(0.0, 1.0, 40.0, FilterDesign{}), "sampling frequency"));
        FilterDesign negative;
        negative.l_trans_bandwidth = -1.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 1.0, 40.0, negative), "transition bandwidths"));
        FilterDesign wide;
        wide.h_trans_bandwidth = 50.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 480.0, wide), "above Nyquist"));
        MNE_VERIFY(fails_with(create_filter(sfreq, 10.0, 480.0, wide), "upper stop band"));
        wide.l_trans_bandwidth = 20.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 10.0, 100.0, wide), "lower stop band"));
        FilterDesign kaiser;
        kaiser.window = FilterWindow::Kaiser;
        kaiser.kaiser_beta = -1.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 40.0, kaiser), "Kaiser beta"));
        FilterDesign equiripple;
        equiripple.family = FilterFamily::FirEquiripple;
        equiripple.passband_ripple = 0.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 40.0, equiripple), "equiripple targets"));
        // Only 1 Hz at each end of the spectrum is constrained, too little for a 31-tap Remez grid.
        equiripple.passband_ripple = 1.0;
        equiripple.length = 31;
        equiripple.h_trans_bandwidth = 498.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 1.0, equiripple), "dense grid"));
        FilterDesign flatElliptic;
        flatElliptic.family = FilterFamily::Elliptic;
        flatElliptic.passband_ripple = 0.0;
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 40.0, flatElliptic), "ripple"));
        // At equal ripple and attenuation the elliptic modulus is one: the prototype poles lie on the imaginary axis.
        MNE_VERIFY(!iir_prototype(IirFamily::Elliptic, 4, 1.0, 1.0).has_value());
        MNE_VERIFY(!iir_prototype(IirFamily::Elliptic, 4, 2.0, 1.0).has_value());
        // A Butterworth low-pass of order 4 at 0.01 Hz rings for longer than estimate_ringing_samples looks (100000
        // samples); a high-pass at 0.001 Hz has no tail above 0.1 % of its first sample, as in MNE-Python
        FilterDesign butter;
        butter.family = FilterFamily::Butterworth;
        // At this cutoff the bilinear transform rounds the pole radii to exactly one in double precision.
        MNE_VERIFY(fails_with(create_filter(sfreq, 0.0, 1e-16, butter), "unstable"));
        Expected<DesignedFilter> slow = create_filter(sfreq, 0.0, 0.01, butter);
        MNE_VERIFY(warns(slow, "Could not properly estimate ringing"));
        MNE_COMPARE(slow->padlen, 100000);
        MNE_COMPARE(create_filter(sfreq, 0.001, 0.0, butter)->padlen, 0);
        MNE_VERIFY(warns(create_filter(sfreq, 1.0, 0.0, butter, 500), "The filter rings for"));

        // Notches
        MNE_VERIFY(fails_with(create_notch_filter(0.0, {50.0}, NotchDesign{}), "sampling frequency"));
        NotchDesign forward;
        forward.phase = FilterPhase::Forward;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0}, forward), "forward"));
        NotchDesign noTransition;
        noTransition.trans_bandwidth = 0.0;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0}, noTransition), "transition bandwidth"));
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {0.4}, NotchDesign{}), "reaches 0 Hz"));
        NotchDesign broad;
        broad.notch_width = 8.0;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0, 55.0}, broad), "not sufficiently separated"));
        NotchDesign shortNotch;
        shortNotch.length = 101;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0}, shortNotch), "too short"));
        MNE_VERIFY(warns(create_notch_filter(sfreq, {50.0}, NotchDesign{}, 1000), "filter_length (6601) is longer than the signal (1000)"));
        NotchDesign iir;
        iir.method = NotchMethod::IirNotch;
        MNE_VERIFY(warns(create_notch_filter(sfreq, {50.0}, iir, 100), "The notch rings for"));
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {500.0}, iir), "not within (0, Nyquist"));
        iir.quality = 0.0;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0}, iir), "quality factor"));
        iir.quality = 30.0;
        iir.phase = FilterPhase::Minimum;
        MNE_VERIFY(fails_with(create_notch_filter(sfreq, {50.0}, iir), "IIR notch"));
    }

    void descriptions_nameTheDesign()
    {
        const double sfreq = 1000.0;
        const auto describe = [&](const FilterDesign& design) {
            Expected<DesignedFilter> f = create_filter(sfreq, 1.0, 40.0, design);
            return f ? describe_filter(*f) : std::string(f.error().what());
        };
        const auto contains = [](const std::string& text, std::string_view part) {
            const bool found = text.find(part) != std::string::npos;
            if (!found) {
                std::printf("'%s' does not contain '%.*s'\n", text.c_str(), static_cast<int>(part.size()), part.data());
            }
            return found;
        };
        // FIR phases; "linear" states its delay of (N - 1) / 2 samples (closed form): 3301 taps, 1650 samples, 1650 ms
        FilterDesign fir;
        fir.phase = FilterPhase::Linear;
        MNE_VERIFY(contains(describe(fir), "linear phase (causal, delay 1650 samples = 1650 ms)"));
        fir.phase = FilterPhase::ZeroDouble;
        MNE_VERIFY(contains(describe(fir), "zero phase, forward and backward"));
        fir.phase = FilterPhase::MinimumHalf;
        MNE_VERIFY(contains(describe(fir), "minimum phase from 2N-1 taps"));
        fir.phase = FilterPhase::Minimum;
        fir.window = FilterWindow::Blackman;
        MNE_VERIFY(contains(describe(fir), "Blackman window") && contains(describe(fir), "minimum phase (causal)"));
        fir.window = FilterWindow::Kaiser;
        fir.kaiser_beta = 5.0;
        MNE_VERIFY(contains(describe(fir), "Kaiser window (beta 5"));
        FilterDesign equiripple;
        equiripple.family = FilterFamily::FirEquiripple;
        // With transitions of 5 Hz (661 taps): Parks-McClellan's time grows with the square of the taps
        const Expected<DesignedFilter> ripple = create_filter(sfreq, 20.0, 40.0, equiripple);
        MNE_VERIFY(ripple && contains(describe_filter(*ripple), "FIR, equiripple (Parks-McClellan), targets 0.1 dB ripple and 60 dB attenuation"));
        // IIR families with the parameters each has
        FilterDesign iir;
        iir.phase = FilterPhase::Forward;
        iir.family = FilterFamily::ChebyshevI;
        MNE_VERIFY(contains(describe(iir), "IIR Chebyshev I, rp 0.1 dB, order 4 (8 poles, 4 sections), forward only (causal)"));
        iir.family = FilterFamily::ChebyshevII;
        MNE_VERIFY(contains(describe(iir), "IIR Chebyshev II, rs 60 dB"));
        iir.family = FilterFamily::Elliptic;
        MNE_VERIFY(contains(describe(iir), "IIR elliptic, rp 0.1 dB, rs 60 dB"));
        iir.family = FilterFamily::Bessel;
        iir.phase = FilterPhase::Zero;
        MNE_VERIFY(contains(describe(iir), "IIR Bessel, order 4 (8 poles, 4 sections), forward-backward"));
        // Names round-trip, unknown ones are none
        MNE_VERIFY(!filter_family_of("chebyshev").has_value() && !filter_phase_of("acausal").has_value() && !filter_window_of("tukey").has_value());
        for (const FilterPhase phase : {FilterPhase::Zero, FilterPhase::ZeroDouble, FilterPhase::Linear, FilterPhase::Minimum, FilterPhase::MinimumHalf, FilterPhase::Forward}) {
            MNE_VERIFY(filter_phase_of(filter_phase_name(phase)) == phase);
        }
    }

    void fir_matchesDirectConvolution()
    {
        DesignedFilter design;
        Matrix<double> ones(2, 3);
        std::fill_n(ones.data_handle(), ones.size(), 1.0);
        const auto zero = apply_filter(design, ones);
        MNE_COMPARE(zero.norm(), 0.0);

        // Asymmetric taps expose time reversal and delay errors. Include a single sample, kernels
        // longer than the data and a partial final block after several complete FFT blocks.
        constexpr std::array coefficients{0.125, -0.25, 0.5, 0.75, -0.0625};
        design.fir = Vector<double>(coefficients.size());
        std::ranges::copy(coefficients, design.fir.data_handle());
        const Index last = std::ssize(design.fir) - 1;
        for (const Index n : {1, 3, 17, 32771}) {
            Matrix<double> data(2, n);
            for (Index t = 0; t < n; ++t) {
                data[0, t] = std::sin(0.13 * static_cast<double>(t));
                data[1, t] = static_cast<double>(t % 23) / 23.0;
            }
            for (const FilterPhase phase : {FilterPhase::Linear, FilterPhase::Zero, FilterPhase::ZeroDouble}) {
                design.phase = phase;
                const auto got = apply_filter(design, data);
                Matrix<double> want(2, n);
                for (std::size_t r = 0; r < data.extent(0); ++r) {
                    const auto sample = [&](Index t) {
                        if (t <= -n || t >= 2 * n - 1) {
                            return 0.0;
                        }
                        if (t < 0) {
                            return 2.0 * data[r, 0] - data[r, -t];
                        }
                        return t < n ? data[r, t] : 2.0 * data[r, n - 1] - data[r, 2 * n - 2 - t];
                    };
                    for (Index t = 0; t < n; ++t) {
                        for (Index k = 0; k <= last; ++k) {
                            if (phase == FilterPhase::ZeroDouble) {
                                for (Index j = 0; j <= last; ++j) {
                                    want[r, t] += design.fir[k] * design.fir[j] * sample(t - k + j);
                                }
                            } else {
                                want[r, t] += design.fir[k] * sample(t - k + (phase == FilterPhase::Zero ? last / 2 : 0));
                            }
                        }
                    }
                }
                for (std::size_t i = 0; i < want.size(); ++i) {
                    MNE_VERIFY(std::abs(got.data_handle()[i] - want.data_handle()[i]) < 1e-12);
                }
            }
        }
    }

    //=============================================================================================================

    void responses_ofSpecialFilters()
    {
        // A one-tap FIR scales, twice for zero-double
        DesignedFilter gain;
        gain.sfreq = 100.0;
        gain.fir = Vector<double>(1);
        gain.fir[0] = 0.5;
        Matrix<double> data(2, 50);
        std::iota(data.data_handle(), data.data_handle() + data.size(), -50.0);
        const auto once = apply_filter(gain, data);
        gain.phase = FilterPhase::ZeroDouble;
        const auto twice = apply_filter(gain, data);
        for (std::size_t i = 0; i < data.size(); ++i) {
            MNE_COMPARE(once.data_handle()[i], 0.5 * data.data_handle()[i]);
            MNE_COMPARE(twice.data_handle()[i], 0.25 * data.data_handle()[i]);
        }
        // Zero-double: the impulse response is h convolved with its reverse, symmetric about 0 and summing to H(0)^2
        FilterDesign design;
        design.phase = FilterPhase::ZeroDouble;
        design.length = 151;
        Expected<DesignedFilter> f = create_filter(1000.0, 0.0, 100.0, design);
        MNE_VERIFY(f.has_value() && f->fir.size() == 151);
        const ImpulseResponse impulse = filter_impulse_response(*f);
        MNE_COMPARE(impulse.values.size(), 301u);
        MNE_COMPARE(impulse.times[0], -0.15);
        const auto values = impulse.values.view();
        for (std::size_t i = 0; i < values.size() / 2; ++i) {
            MNE_VERIFY(std::abs(values[i] - values[values.size() - 1 - i]) < 1e-15);
        }
        const auto taps = f->fir.view();
        const double dc = std::accumulate(taps.begin(), taps.end(), 0.0);
        MNE_VERIFY(std::abs(std::accumulate(values.begin(), values.end(), 0.0) - dc * dc) < 1e-12);
        // A grid of fewer frequencies than taps (FFT longer than the grid) gives the exact response at its points
        const FilterResponse coarse = filter_frequency_response(*f, 9);
        for (std::size_t i = 0; i < coarse.frequencies.size(); ++i) {
            MNE_VERIFY(std::abs(coarse.magnitude[i] - std::abs(filter_response(*f, coarse.frequencies[i]))) < 1e-12);
        }
    }

private:
    /** Compares a designed filter with its oracle entry: coefficients, response, delay and characteristics. */
    void check_filter(const std::string& name, const DesignedFilter& designed, const JSONValue& entry, const Tolerance& tolerance)
    {
        double coefficientError = 0.0;
        if (entry.to_object().contains("fir")) {
            const VectorXd expected = vector_of(entry["fir"]);
            MNE_VERIFY2(designed.is_fir() && std::ssize(designed.fir) == expected.size(),
                        std::format("{}: {} taps, MNE-Python {}", name, designed.fir.size(), expected.size()));
            for (Index i = 0; i < expected.size(); ++i) {
                MNE_VERIFY(std::isfinite(designed.fir[i]));
                coefficientError = std::max(coefficientError, std::abs(designed.fir[i] - expected(i)));
            }
            coefficientError /= expected.cwiseAbs().maxCoeff();
            MNE_VERIFY2(coefficientError < tolerance.taps, std::format("{}: taps differ by {}", name, coefficientError));
        } else {
            const JSONArray& sections = entry["sos"].to_array();
            MNE_VERIFY2(!designed.is_fir() && designed.sos.size() == sections.size(), std::format("{}: {} sections, MNE-Python {}", name, designed.sos.size(), sections.size()));
            for (std::size_t k = 0; k < sections.size(); ++k) {
                const VectorXd s = vector_of(sections[k]);
                const IIRBiquad& b = designed.sos[k];
                const double scale = s.cwiseAbs().maxCoeff();
                const double values[] = {b.b0 - s(0), b.b1 - s(1), b.b2 - s(2), 1.0 - s(3), b.a1 - s(4), b.a2 - s(5)};
                for (const double v : values) {
                    coefficientError = std::max(coefficientError, std::abs(v) / scale);
                }
            }
            MNE_VERIFY2(coefficientError < 1e-9, std::format("{}: sections differ by {}", name, coefficientError));
            MNE_COMPARE(designed.padlen, static_cast<int>(entry["padlen"].to_integer()));
        }
        // The response as applied and its group delay at the oracle's frequencies
        const VectorXd freqs = vector_of(m_oracle["freqs"]);
        const VectorXd response = vector_of(entry["response"]);
        const VectorXd delay = vector_of(entry["delay"]);
        double responseError = 0.0;
        double dbError = 0.0;
        double delayError = 0.0;
        for (Index i = 0; i < freqs.size(); ++i) {
            if (freqs(i) >= designed.sfreq / 2.0) {
                continue;
            }
            const double m = std::abs(filter_response(designed, freqs(i)));
            responseError = std::max(responseError, std::abs(m - response(i)));
            if (response(i) > tolerance.decibelFloor) {
                dbError = std::max(dbError, std::abs(20.0 * std::log10(m / response(i))));
            }
            if (response(i) > 0.01) {
                delayError = std::max(delayError, std::abs(filter_group_delay(designed, freqs(i)) - delay(i)) / (1.0 + 10.0 * std::abs(delay(i))));
            }
        }
        MNE_VERIFY2(responseError < tolerance.response, std::format("{}: response differs by {}", name, responseError));
        MNE_VERIFY2(dbError < tolerance.decibel, std::format("{}: response differs by {} dB", name, dbError));
        MNE_VERIFY2(delayError < tolerance.delay, std::format("{}: group delay differs by {} samples", name, delayError));

        // The characteristics, measured as with scipy
        const FilterCharacteristics c = filter_characteristics(designed);
        const JSONValue& e = entry["characteristics"];
        const double rippleError = std::abs(c.passband_ripple - e["passband_ripple"].to_double());
        const double deviationError = std::abs(c.passband_deviation - e["passband_deviation"].to_double());
        const double stopError = attenuation_error(c.stopband_attenuation, e["stopband_attenuation"].to_double());
        const double delayRangeError = std::max(std::abs(c.delay_min - e["delay_min"].to_double()) / (1.0 + 10.0 * std::abs(e["delay_min"].to_double())),
                                                std::abs(c.delay_max - e["delay_max"].to_double()) / (1.0 + 10.0 * std::abs(e["delay_max"].to_double())));
        const double cutoff3 = list_error(c.cutoff_3db, list_of(e["cutoff_3db"]));
        const double cutoff6 = list_error(c.cutoff_6db, list_of(e["cutoff_6db"]));
        std::printf("%-36s coefficients %.2g  response %.2g (%.2g dB)  delay %.2g  ripple %.2g dB  attenuation %.2g dB  -3 dB %.2g Hz  -6 dB %.2g Hz\n",
                    name.c_str(), coefficientError, responseError, dbError, delayError, rippleError, stopError, cutoff3, cutoff6);
        MNE_VERIFY2(rippleError < tolerance.level && deviationError < tolerance.level, std::format("{}: ripple {} dB, scipy {} dB", name, c.passband_ripple, e["passband_ripple"].to_double()));
        MNE_VERIFY2(stopError < tolerance.level, std::format("{}: attenuation {} dB, scipy {} dB", name, c.stopband_attenuation, e["stopband_attenuation"].to_double()));
        MNE_VERIFY2(delayRangeError < tolerance.delay, std::format("{}: delay {}..{}, scipy {}..{}", name, c.delay_min, c.delay_max, e["delay_min"].to_double(), e["delay_max"].to_double()));
        MNE_VERIFY2(cutoff3 < tolerance.cutoff, std::format("{}: -3 dB frequencies differ by {} Hz", name, cutoff3));
        MNE_VERIFY2(cutoff6 < tolerance.cutoff, std::format("{}: -6 dB frequencies differ by {} Hz", name, cutoff6));
        if (e.to_object().contains("max_pole_radius")) {
            MNE_VERIFY2(std::abs(c.max_pole_radius - e["max_pole_radius"].to_double()) < 1e-12, std::format("{}: pole radius {}", name, c.max_pole_radius));
        }
    }

    JSONDocument m_oracle;
};

MNE_TEST_MAIN(TestDspFilterDesign,
              MNE_TEST(designs_matchMnePython),
              MNE_TEST(notches_matchMnePython),
              MNE_TEST(rawFilter_matchesMnePython),
              MNE_TEST(invalidDesigns_areRejected),
              MNE_TEST(warnings_likeMnePython),
              MNE_TEST(characteristics_followFromTheDesign),
              MNE_TEST(rawFilterJson_roundTrips),
              MNE_TEST(iirDesigns_matchScipyBeyondTheOracle),
              MNE_TEST(iirOrders_matchScipy),
              MNE_TEST(firDesigns_matchScipyBeyondTheOracle),
              MNE_TEST(stopBandEdges_ofChebyshevII),
              MNE_TEST(designErrors_sayWhy),
              MNE_TEST(descriptions_nameTheDesign),
              MNE_TEST(fir_matchesDirectConvolution),
              MNE_TEST(responses_ofSpecialFilters))
