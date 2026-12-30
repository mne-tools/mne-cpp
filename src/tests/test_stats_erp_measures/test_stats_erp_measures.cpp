//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_stats_erp_measures.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The ERP peak, area and fractional latency measures against mne.stats.erp.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_erp_oracle.py, erp_oracle.json):
 * mne.stats.erp.compute_peak, compute_area, compute_frac_peak_latency and compute_frac_area_latency of the
 * 'Left Auditory' response of the MNE sample data (baseline (None, 0), projectors applied) in 22 cases of window,
 * channels, mode, average and fraction. Every row's channel, latencies, amplitude and area are compared.
 *
 * The fractional peak onset of MNE-Python 1.13.2 is the first sample of the whole window at or above the fraction of
 * the peak, which belongs to an earlier deflection when the signal crosses the fraction, falls back and rises again
 * to the peak (88 channel rows of the oracle; e.g. MEG 0112 from 50 to 200 ms: 56.6 ms instead of 89.9 ms). MNE-CPP
 * reports the onset of the deflection of the peak (searched back from the peak, as Luck 2014 defines the measure);
 * the oracle holds that onset, computed from MNE-Python's own peak and threshold, and the test checks MNE-CPP against
 * it everywhere and against MNE-Python's onset where the two definitions agree.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/stats/erp_measures.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(ERP_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

ErpWindow window_of(const JSONValue& entry)
{
    ErpWindow window;
    if (!entry["start"].is_null()) {
        window.start = entry["start"].to_double();
    }
    if (!entry["stop"].is_null()) {
        window.stop = entry["stop"].to_double();
    }
    for (const JSONValue& name : entry["picks"].to_array()) {
        window.picks.push_back(name.to_std_string());
    }
    window.average = entry["average"].to_bool();
    return window;
}

ErpPeakMode peak_mode(const std::string& mode)
{
    return mode == "neg" ? ErpPeakMode::Negative : mode == "pos" ? ErpPeakMode::Positive
                                                                 : ErpPeakMode::Absolute;
}

ErpAreaMode area_mode(const std::string& mode)
{
    return mode == "neg" ? ErpAreaMode::Negative : mode == "pos" ? ErpAreaMode::Positive
        : mode == "intg"                                         ? ErpAreaMode::Integral
                                                                 : ErpAreaMode::Absolute;
}

/** Whether a value matches the oracle: NaN where the oracle has null, else within the tolerance. */
bool matches(double actual, const JSONValue& expected, double tolerance)
{
    if (expected.is_null()) {
        return std::isnan(actual);
    }
    return std::abs(actual - expected.to_double()) <= tolerance;
}

/** A tolerance of the data's scale: relative to the largest magnitude of the column in the case. */
double scale_of(const JSONArray& rows, const char* key)
{
    double largest = 0.0;
    for (const JSONValue& row : rows) {
        largest = std::max(largest, std::abs(row[key].to_double()));
    }
    return largest;
}

/** Latencies are sample times: they agree to rounding of the times. */
constexpr double LATENCY_TOLERANCE = 1e-9;

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestStatsErpMeasures
 *
 * @brief Tests the ERP measures on the left auditory response of the MNE sample data against MNE-Python.
 */
class TestStatsErpMeasures
{
public:
    void initTestCase();
    void testPeak();
    void testArea();
    void testFractionalPeakLatency();
    void testFractionalAreaLatency();
    void testClosedForm();
    void testWindowBounds();
    void testEmptyResponse();
    void testRefused();

private:
    std::vector<JSONValue> cases(const std::string& kind) const;

    JSONDocument m_oracle;
    Evoked m_evoked;
};

//=============================================================================================================

void TestStatsErpMeasures::initTestCase()
{
    m_oracle = read_oracle();
    MNE_VERIFY(m_oracle["cases"].is_array());
    const std::filesystem::path ave = resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis-ave.fif";
    Expected<Evoked> evoked = read_evoked(ave, m_oracle["condition"].to_std_string());
    MNE_VERIFY2(evoked.has_value(), evoked ? "" : evoked.error().what());
    m_evoked = std::move(*evoked);
    // baseline=(None, 0)
    std::pair<float, float> baseline{m_evoked.times(0), 0.0f};
    m_evoked.applyBaselineCorrection(baseline);
    MNE_COMPARE(static_cast<std::int64_t>(m_evoked.info.ch_names.size()), m_oracle["n_channels"].to_integer());
}

//=============================================================================================================

std::vector<JSONValue> TestStatsErpMeasures::cases(const std::string& kind) const
{
    std::vector<JSONValue> out;
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        if (entry["kind"].to_std_string() == kind) {
            out.push_back(entry);
        }
    }
    return out;
}

//=============================================================================================================

void TestStatsErpMeasures::testPeak()
{
    const std::vector<JSONValue> peakCases = cases("peak");
    MNE_COMPARE(peakCases.size(), std::size_t{6});
    for (const JSONValue& entry : peakCases) {
        const JSONArray& rows = entry["rows"].to_array();
        const Expected<std::vector<ErpPeak>> peaks = compute_erp_peak(m_evoked, window_of(entry), peak_mode(entry["mode"].to_std_string()), entry["strict"].to_bool(true));
        MNE_VERIFY2(peaks.has_value(), peaks ? "" : peaks.error().what());
        MNE_COMPARE(peaks->size(), rows.size());
        const double scale = scale_of(rows, "amplitude");
        int latencyMismatches = 0;
        double amplitudeError = 0.0;
        for (std::size_t k = 0; k < rows.size() && k < peaks->size(); ++k) {
            const ErpPeak& peak = (*peaks)[k];
            MNE_COMPARE(peak.channel, rows.at(k)["channel"].to_std_string());
            latencyMismatches += matches(peak.latency, rows.at(k)["latency"], LATENCY_TOLERANCE) ? 0 : 1;
            amplitudeError = std::max(amplitudeError, std::abs(peak.amplitude - rows.at(k)["amplitude"].to_double()) / scale);
        }
        std::printf("peak %s %zu channels: %d latencies differ, amplitude %.2e of the largest\n", entry["mode"].to_std_string().c_str(), rows.size(), latencyMismatches, amplitudeError);
        MNE_COMPARE(latencyMismatches, 0);
        MNE_VERIFY(amplitudeError < 1e-6);
    }
}

//=============================================================================================================

void TestStatsErpMeasures::testArea()
{
    const std::vector<JSONValue> areaCases = cases("area");
    MNE_COMPARE(areaCases.size(), std::size_t{6});
    for (const JSONValue& entry : areaCases) {
        const JSONArray& rows = entry["rows"].to_array();
        const Expected<std::vector<ErpArea>> areas = compute_erp_area(m_evoked, window_of(entry), area_mode(entry["mode"].to_std_string()));
        MNE_VERIFY2(areas.has_value(), areas ? "" : areas.error().what());
        MNE_COMPARE(areas->size(), rows.size());
        const double scale = scale_of(rows, "area");
        double error = 0.0;
        for (std::size_t k = 0; k < rows.size() && k < areas->size(); ++k) {
            MNE_COMPARE((*areas)[k].channel, rows.at(k)["channel"].to_std_string());
            error = std::max(error, std::abs((*areas)[k].area - rows.at(k)["area"].to_double()) / scale);
        }
        std::printf("area %s %zu channels: %.2e of the largest\n", entry["mode"].to_std_string().c_str(), rows.size(), error);
        MNE_VERIFY(error < 1e-6);
    }
}

//=============================================================================================================

void TestStatsErpMeasures::testFractionalPeakLatency()
{
    const std::vector<JSONValue> fractionCases = cases("frac_peak");
    MNE_COMPARE(fractionCases.size(), std::size_t{4});
    int differing = 0;
    for (const JSONValue& entry : fractionCases) {
        const JSONArray& rows = entry["rows"].to_array();
        const JSONArray& ownOnsets = entry["onset_of_deflection"].to_array();
        const JSONArray& differs = entry["onset_differs"].to_array();
        const Expected<std::vector<ErpFractionalPeak>> latencies = compute_erp_fractional_peak_latency(m_evoked,
                                                                                                       entry["frac"].to_double(),
                                                                                                       window_of(entry),
                                                                                                       peak_mode(entry["mode"].to_std_string()),
                                                                                                       entry["strict"].to_bool(true));
        MNE_VERIFY2(latencies.has_value(), latencies ? "" : latencies.error().what());
        MNE_COMPARE(latencies->size(), rows.size());
        const double scale = scale_of(rows, "amplitude");
        int mismatches = 0;
        double amplitudeError = 0.0;
        for (std::size_t k = 0; k < rows.size() && k < latencies->size(); ++k) {
            const ErpFractionalPeak& latency = (*latencies)[k];
            const JSONValue& row = rows.at(k);
            MNE_COMPARE(latency.channel, row["channel"].to_std_string());
            const bool otherDeflection = differs.contains(JSONValue(latency.channel));
            // The onset of the deflection of the peak; MNE-Python's where it finds that one
            mismatches += matches(latency.onset, ownOnsets.at(k), LATENCY_TOLERANCE) ? 0 : 1;
            if (!otherDeflection) {
                mismatches += matches(latency.onset, row["fractional_peak_onset"], LATENCY_TOLERANCE) ? 0 : 1;
            } else {
                MNE_VERIFY(latency.onset > row["fractional_peak_onset"].to_double());
                ++differing;
            }
            mismatches += matches(latency.offset, row["fractional_peak_offset"], LATENCY_TOLERANCE) ? 0 : 1;
            amplitudeError = std::max(amplitudeError, std::abs(latency.amplitude - row["amplitude"].to_double()) / scale);
        }
        std::printf("fractional peak %s %.2f %zu channels: %d differ, %zu onsets of another deflection in MNE-Python, amplitude %.2e\n",
                    entry["mode"].to_std_string().c_str(),
                    entry["frac"].to_double(),
                    rows.size(),
                    mismatches,
                    differs.size(),
                    amplitudeError);
        MNE_COMPARE(mismatches, 0);
        MNE_VERIFY(amplitudeError < 1e-6);
    }
    MNE_COMPARE(differing, 88);
}

//=============================================================================================================

void TestStatsErpMeasures::testFractionalAreaLatency()
{
    const std::vector<JSONValue> fractionCases = cases("frac_area");
    MNE_COMPARE(fractionCases.size(), std::size_t{6});
    for (const JSONValue& entry : fractionCases) {
        const JSONArray& rows = entry["rows"].to_array();
        const Expected<std::vector<ErpFractionalArea>> latencies = compute_erp_fractional_area_latency(m_evoked,
                                                                                                       entry["frac"].to_double(),
                                                                                                       window_of(entry),
                                                                                                       area_mode(entry["mode"].to_std_string()));
        MNE_VERIFY2(latencies.has_value(), latencies ? "" : latencies.error().what());
        MNE_COMPARE(latencies->size(), rows.size());
        const double scale = scale_of(rows, "area");
        int mismatches = 0;
        double areaError = 0.0;
        for (std::size_t k = 0; k < rows.size() && k < latencies->size(); ++k) {
            MNE_COMPARE((*latencies)[k].channel, rows.at(k)["channel"].to_std_string());
            mismatches += matches((*latencies)[k].latency, rows.at(k)["fractional_area_latency"], LATENCY_TOLERANCE) ? 0 : 1;
            areaError = std::max(areaError, std::abs((*latencies)[k].area - rows.at(k)["area"].to_double()) / scale);
        }
        std::printf("fractional area %s %.2f %zu channels: %d latencies differ, area %.2e\n", entry["mode"].to_std_string().c_str(), entry["frac"].to_double(), rows.size(), mismatches, areaError);
        MNE_COMPARE(mismatches, 0);
        MNE_VERIFY(areaError < 1e-6);
    }
}

//=============================================================================================================

void TestStatsErpMeasures::testClosedForm()
{
    // A triangle of one channel at 100 Hz from 0 to 0.1 s: 0 1 2 3 2 1 0 -1 -2 -1 0
    Evoked evoked;
    evoked.info.sfreq = 100.0;
    evoked.info.ch_names = {"A"};
    evoked.first = 0;
    evoked.last = 10;
    evoked.data.resize(1, 11);
    evoked.data << 0, 1, 2, 3, 2, 1, 0, -1, -2, -1, 0;
    const std::vector<ErpPeak> peak = compute_erp_peak(evoked).value();
    MNE_COMPARE(peak.front().channel, std::string("A"));
    MNE_VERIFY(std::abs(peak.front().latency - 0.03) < 1e-12 && peak.front().amplitude == 3.0);
    const std::vector<ErpPeak> trough = compute_erp_peak(evoked, {}, ErpPeakMode::Negative).value();
    MNE_VERIFY(std::abs(trough.front().latency - 0.08) < 1e-12 && trough.front().amplitude == -2.0);
    // Areas: positive lobe 0.09, negative lobe -0.04, |.| 0.13, signed 0.05
    MNE_VERIFY(std::abs(compute_erp_area(evoked, {}, ErpAreaMode::Positive).value().front().area - 0.09) < 1e-12);
    MNE_VERIFY(std::abs(compute_erp_area(evoked, {}, ErpAreaMode::Negative).value().front().area + 0.04) < 1e-12);
    MNE_VERIFY(std::abs(compute_erp_area(evoked).value().front().area - 0.13) < 1e-12);
    MNE_VERIFY(std::abs(compute_erp_area(evoked, {}, ErpAreaMode::Integral).value().front().area - 0.05) < 1e-12);
    // 40 % of the positive lobe (0.036) is reached at 0.03 s (running area 0.005, 0.02, 0.045)
    MNE_VERIFY(std::abs(compute_erp_fractional_area_latency(evoked, 0.4, {}, ErpAreaMode::Positive).value().front().latency - 0.03) < 1e-12);
    // Half the peak (1.5): from 0.02 s, back at or below it at 0.05 s
    const ErpFractionalPeak half = compute_erp_fractional_peak_latency(evoked).value().front();
    MNE_VERIFY(std::abs(half.onset - 0.02) < 1e-12 && std::abs(half.offset - 0.05) < 1e-12);

    // An earlier deflection reaches the fraction: 0 2 0 0 1 3 1 0. Half of the peak 3 is reached by the 2 at 0.01 s,
    // which is not the deflection of the peak: its onset is 0.05 s (MNE-Python 1.13.2 says 0.01 s)
    evoked.last = 7;
    evoked.data.resize(1, 8);
    evoked.data << 0, 2, 0, 0, 1, 3, 1, 0;
    const ErpFractionalPeak twoBumps = compute_erp_fractional_peak_latency(evoked).value().front();
    MNE_VERIFY(std::abs(twoBumps.onset - 0.05) < 1e-12 && std::abs(twoBumps.offset - 0.06) < 1e-12);

    // A window that ends before the signal falls back: no offset
    ErpWindow rising;
    rising.stop = 0.05;
    MNE_VERIFY(std::isnan(compute_erp_fractional_peak_latency(evoked, 0.5, rising).value().front().offset));
    // No area: no latency
    ErpWindow flat;
    flat.start = 0.02;
    flat.stop = 0.03;
    MNE_VERIFY(std::isnan(compute_erp_fractional_area_latency(evoked, 0.5, flat).value().front().latency));
}

//=============================================================================================================

void TestStatsErpMeasures::testWindowBounds()
{
    Evoked evoked;
    evoked.info.sfreq = 100.0;
    evoked.info.ch_names = {"A"};
    evoked.first = -3;
    evoked.last = 3;
    evoked.data.resize(1, 7);
    evoked.data << 8, -3, -2, -6, -2, -1, 10;

    // MNE-Python 1.13.2 rounds +/-2.5 samples to +/-2, excluding both positive deflections.
    ErpWindow window;
    window.start = -0.025;
    window.stop = 0.025;
    const auto peaks = compute_erp_peak(evoked, window);
    MNE_VERIFY(peaks && peaks->size() == 1);
    MNE_COMPARE(peaks->front().channel, std::string("A"));
    MNE_COMPARE(peaks->front().latency, 0.0);
    MNE_COMPARE(peaks->front().amplitude, -6.0);
    const auto positive = compute_erp_fractional_peak_latency(evoked, 0.5, window, ErpPeakMode::Positive);
    MNE_VERIFY(!positive);
    MNE_COMPARE(positive.error().code, ErrorCode::InvalidArgument);

    // Rounding +/-1.5 out to the same endpoints gives trapezoids of -0.025, -0.04, -0.04 and -0.015.
    window.start = -0.015;
    window.stop = 0.015;
    const auto areas = compute_erp_fractional_area_latency(evoked, 0.5, window, ErpAreaMode::Negative);
    MNE_VERIFY(areas && areas->size() == 1);
    MNE_VERIFY(std::abs(areas->front().area + 0.12) < 1e-12);
    MNE_COMPARE(areas->front().latency, 0.0);

    window.start = -std::numeric_limits<double>::infinity();
    window.stop = std::numeric_limits<double>::infinity();
    const auto full = compute_erp_area(evoked, window, ErpAreaMode::Integral);
    MNE_VERIFY(full && full->size() == 1);
    MNE_VERIFY(std::abs(full->front().area + 0.05) < 1e-12);
}

//=============================================================================================================

void TestStatsErpMeasures::testEmptyResponse()
{
    Evoked evoked;
    evoked.info.sfreq = 100.0;
    const auto noSamples = compute_erp_area(evoked);
    MNE_VERIFY(!noSamples);
    MNE_COMPARE(noSamples.error().code, ErrorCode::InvalidArgument);

    evoked.first = 0;
    evoked.last = 2;
    evoked.data.resize(0, 3);
    const auto noChannels = compute_erp_peak(evoked);
    MNE_VERIFY(!noChannels);
    MNE_COMPARE(noChannels.error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================

void TestStatsErpMeasures::testRefused()
{
    ErpWindow unknown;
    unknown.picks = {"MEG 9999"};
    MNE_COMPARE(compute_erp_peak(m_evoked, unknown).error().code, ErrorCode::InvalidArgument);
    ErpWindow backwards;
    backwards.start = 0.2;
    backwards.stop = 0.1;
    MNE_COMPARE(compute_erp_area(m_evoked, backwards).error().code, ErrorCode::InvalidArgument);
    ErpWindow outside;
    outside.start = 5.0;
    outside.stop = 6.0;
    MNE_COMPARE(compute_erp_fractional_area_latency(m_evoked, 0.5, outside).error().code, ErrorCode::InvalidArgument);
    // The average of four MEG channels is positive from 80 to 120 ms: no negative peak unless not strict
    ErpWindow positive;
    positive.start = 0.08;
    positive.stop = 0.12;
    positive.picks = {"MEG 1332", "MEG 1333", "MEG 1331", "MEG 0241"};
    positive.average = true;
    MNE_COMPARE(compute_erp_peak(m_evoked, positive, ErpPeakMode::Negative).error().code, ErrorCode::InvalidArgument);
    MNE_VERIFY(compute_erp_fractional_peak_latency(m_evoked, 0.5, positive, ErpPeakMode::Negative, false).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestStatsErpMeasures,
              MNE_TEST(testPeak),
              MNE_TEST(testArea),
              MNE_TEST(testFractionalPeakLatency),
              MNE_TEST(testFractionalAreaLatency),
              MNE_TEST(testClosedForm),
              MNE_TEST(testWindowBounds),
              MNE_TEST(testEmptyResponse),
              MNE_TEST(testRefused))
