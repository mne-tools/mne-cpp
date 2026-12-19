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

#include <cmath>
#include <complex>
#include <cstdio>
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
        MatrixXd x(static_cast<Index>(picks.size()), all.cols());
        for (std::size_t k = 0; k < picks.size(); ++k) {
            x.row(static_cast<Index>(k)) = all.row(picks[k]);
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
        MNE_COMPARE(impulse.times(0), -impulse.times(impulse.times.size() - 1));
        MNE_VERIFY(std::abs(impulse.values.sum() - 1.0) < 1e-9);
        // The forward-backward IIR impulse response is symmetric
        const ImpulseResponse twoPass = filter_impulse_response(*create_filter(sfreq, 0.0, 40.0, butter));
        MNE_VERIFY((twoPass.values - twoPass.values.reverse()).cwiseAbs().maxCoeff() < 1e-12 * twoPass.values.cwiseAbs().maxCoeff());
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
    }

private:
    /** Compares a designed filter with its oracle entry: coefficients, response, delay and characteristics. */
    void check_filter(const std::string& name, const DesignedFilter& designed, const JSONValue& entry, const Tolerance& tolerance)
    {
        double coefficientError = 0.0;
        if (entry.to_object().contains("fir")) {
            const VectorXd expected = vector_of(entry["fir"]);
            MNE_VERIFY2(designed.is_fir() && designed.fir.size() == expected.size(),
                        std::format("{}: {} taps, MNE-Python {}", name, designed.fir.size(), expected.size()));
            coefficientError = (designed.fir.transpose() - expected).cwiseAbs().maxCoeff() / expected.cwiseAbs().maxCoeff();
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
              MNE_TEST(rawFilterJson_roundTrips))
