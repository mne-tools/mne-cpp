//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_edf_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EDF/BDF timing, calibration, mixed rates and annotations against MNE-Python 1.13 and closed forms.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/raw.h>
#include <mne/io/edf/edf_reader.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

// Independent of EDFWriter: half-second records with per-signal sample counts and calibration limits.
struct Signal
{
    std::string_view label;
    std::string_view unit;
    int physicalMin;
    int physicalMax;
    int digitalMin;
    int digitalMax;
    std::string_view filters;
    int samples;
};

std::string recording_header(const std::vector<Signal>& signals, int records, bool bdf = false)
{
    std::string bytes = bdf ? "\xff"
                              "BIOSEMI"
                            : "0       ";
    bytes += std::format("{:<80}{:<80}29.02.2412.34.56{:<8}{:<44}{:<8}{:<8}{:<4}", "X X X X", bdf ? "Startdate 01-JAN-2025 X X X" : "X",
                         256 * (signals.size() + 1), bdf ? "BDF+C" : "", records, "0.5", signals.size());
    const auto column = [&](auto member, int width) {
        for (const auto& signal : signals) {
            bytes += std::format("{:<{}}", signal.*member, width);
        }
    };
    column(&Signal::label, 16);
    bytes.append(80 * signals.size(), ' ');
    column(&Signal::unit, 8);
    column(&Signal::physicalMin, 8);
    column(&Signal::physicalMax, 8);
    column(&Signal::digitalMin, 8);
    column(&Signal::digitalMax, 8);
    column(&Signal::filters, 80);
    column(&Signal::samples, 8);
    bytes.append(32 * signals.size(), ' ');
    return bytes;
}

void append_sample(std::string& bytes, int value, int width = 2)
{
    for (int i = 0; i < width; ++i) {
        bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
    }
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoEdfPython
 *
 * @brief test_reduced.edf read as mne.io.read_raw_edf(preload=True) reads it.
 *
 * The expected values were generated with MNE-Python 1.13 (make_edf_fixture.py, data/edf_reduced.json).
 */
class TestIoEdfPython
{
public:
    void initTestCase();
    void readsEveryChannelAtTheHighestRate();
    void readsTheAnnotationsAndTheBand();
    void resamplesPrimeRatesAndHoldsTriggers();
    void recoversBdfTimingAndAnnotations();
    void preservesEdfTriggerCodes();
    void handlesUndefinedCalibration();
    void requiresCompleteRecords();

private:
    TemporaryDirectory m_dir;
    JSONObject m_expected;
    std::filesystem::path m_edf;
};

//=============================================================================================================

void TestIoEdfPython::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    m_edf = resource_path("data") / "mne-cpp-test-data" / "EEG" / "test_reduced.edf";
    if (!std::filesystem::exists(m_edf)) {
        return;
    }
    m_expected = JSONDocument::from_json(read_text_file(path_from_utf8(MNE_EDF_DATA_DIR) / "edf_reduced.json").value()).object();
    MNE_VERIFY(m_expected.contains("channels"));
}

//=============================================================================================================

void TestIoEdfPython::readsEveryChannelAtTheHighestRate()
{
    if (!std::filesystem::exists(m_edf)) {
        MNE_SKIP("mne-cpp-test-data is not there");
    }
    const Expected<Raw> raw = read_raw(m_edf);
    MNE_VERIFY2(raw.has_value(), raw ? std::string() : raw.error().what());
    // 139 channels at 512 Hz: the 13 sampled lower (1 to 256 Hz) upsampled as mne.filter.resample does
    MNE_COMPARE(static_cast<double>(raw->info.sfreq), m_expected.value("sfreq").to_double());
    MNE_COMPARE(raw->last_samp - raw->first_samp + 1, m_expected.value("n_times").to_int());
    StringList names;
    for (const JSONValue& name : m_expected.value("ch_names").to_array()) {
        names.push_back(name.to_std_string());
    }
    MNE_COMPARE(raw->info.ch_names, names);

    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(data, times, raw->first_samp, raw->last_samp));
    const JSONArray indices = m_expected.value("indices").to_array();
    double worst = 0.0;
    for (std::size_t k = 0; k < names.size(); ++k) {
        const JSONObject wanted = m_expected.value("channels").to_object().value(names[k]).to_object();
        const double scale = wanted.value("abs_sum").to_double() / static_cast<double>(data.cols());
        for (std::size_t i = 0; i < indices.size(); ++i) {
            const double got = data(static_cast<Eigen::Index>(k), indices.at(i).to_int());
            const double want = wanted.value("samples").to_array().at(i).to_double();
            worst = std::max(worst, std::abs(got - want) / std::max(scale, 1e-300));
        }
        const double absSum = data.row(static_cast<Eigen::Index>(k)).cwiseAbs().sum();
        const double squareSum = data.row(static_cast<Eigen::Index>(k)).squaredNorm();
        MNE_VERIFY2(std::abs(absSum - wanted.value("abs_sum").to_double()) <= 1e-9 * wanted.value("abs_sum").to_double() &&
                        std::abs(squareSum - wanted.value("square_sum").to_double()) <= 1e-9 * wanted.value("square_sum").to_double(),
                    std::format("{}: sum |x| {} vs {}", names[k], absSum, wanted.value("abs_sum").to_double()));
    }
    std::printf("largest difference to mne.io.read_raw_edf relative to the mean |x| of the channel: %.2e\n", worst);
    MNE_VERIFY(worst < 1e-9);
}

//=============================================================================================================

void TestIoEdfPython::readsTheAnnotationsAndTheBand()
{
    if (!std::filesystem::exists(m_edf)) {
        MNE_SKIP("mne-cpp-test-data is not there");
    }
    const Expected<Raw> raw = read_raw(m_edf);
    MNE_VERIFY(raw.has_value());
    // No prefiltering in the header: 0 Hz to Nyquist
    MNE_COMPARE(static_cast<double>(raw->info.highpass), m_expected.value("highpass").to_double());
    MNE_COMPARE(static_cast<double>(raw->info.lowpass), m_expected.value("lowpass").to_double());
    // The 5 annotations of the EDF+ annotation signal
    const JSONObject annotations = m_expected.value("annotations").to_object();
    const JSONArray onsets = annotations.value("onset").to_array();
    MNE_COMPARE(raw->annotations.size(), static_cast<std::size_t>(onsets.size()));
    for (std::size_t i = 0; i < raw->annotations.size() && i < static_cast<std::size_t>(onsets.size()); ++i) {
        const Annotation& a = raw->annotations[i];
        MNE_VERIFY(std::abs(a.onset - onsets.at(static_cast<int>(i)).to_double()) < 1e-9);
        MNE_VERIFY(std::abs(a.duration - annotations.value("duration").to_array().at(static_cast<int>(i)).to_double()) < 1e-9);
        MNE_COMPARE(a.description, annotations.value("description").to_array().at(static_cast<int>(i)).to_std_string());
    }
}

//=============================================================================================================

void TestIoEdfPython::resamplesPrimeRatesAndHoldsTriggers()
{
    std::string bytes = recording_header({{"ECOG A", "mV", -2, 3, -100, 100, "HP: 0,5Hz LP:10Hz", 13},
                                          {"SEEG B", "\xb5V", -40, 60, -100, 100, "HP:1.5Hz LP:9Hz", 11},
                                          {"Trigger", "", 0, 100, 0, 100, "HP:9Hz LP:1Hz", 3}},
                                         2);
    for (int record = 0; record < 2; ++record) {
        for (int i = 0; i < 13; ++i) {
            append_sample(bytes, 13 * record + i - 13);
        }
        for (int i = 0; i < 11; ++i) {
            append_sample(bytes, (11 * record + i) % 2 == 0 ? 80 : -80);
        }
        for (int i = 1; i <= 3; ++i) {
            append_sample(bytes, 3 * record + i);
        }
    }
    const auto path = m_dir.file_path("prime.edf");
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    EDFReader reader;
    MNE_VERIFY(reader.open(path));
    const Info info = reader.info();
    MNE_COMPARE(info.nchan, 3);
    MNE_COMPARE(info.sfreq, 26.0f);
    MNE_COMPARE(info.highpass, 1.5f);
    MNE_COMPARE(info.lowpass, 9.0f);
    MNE_COMPARE(info.chs[0].kind, FIFFV_ECOG_CH);
    MNE_COMPARE(info.chs[1].kind, FIFFV_SEEG_CH);
    MNE_COMPARE(info.chs[2].kind, FIFFV_STIM_CH);
    MNE_COMPARE(reader.measurement_channel_infos()[1].sampleCount, 22);
    MNE_COMPARE(reader.sample_count(), 26);

    // An alternating 22 Hz sequence is a cosine at 11 Hz, not two full-amplitude sidebands.
    // Closed forms checked against MNE-Python 1.13.2 read_raw_edf(preload=True).
    const auto data = reader.read_raw_segment_double(0, 26);
    MNE_COMPARE(data.rows(), reader.channel_count());
    MNE_COMPARE(data.cols(), 26);
    for (int j = 0; j < 26; ++j) {
        MNE_COMPARE(data(0, j), (0.5 + 0.025 * (j - 13)) * 1e-3);
        const double microvolts = 10 + 40 * std::cos(2 * std::numbers::pi * 11 * j / 26);
        MNE_VERIFY(std::abs(data(1, j) - microvolts * 1e-6) < 1e-16);
        // Each record's 3 trigger codes last 5, 4 and 4 samples at 26 Hz.
        MNE_COMPARE(data(2, j), 1.0 + 3 * (j / 13) + (j % 13 >= 5) + (j % 13 >= 9));
    }
    MNE_COMPARE(reader.read_raw_segment_double(9, 17), data.middleCols(9, 8));
}

//=============================================================================================================

void TestIoEdfPython::recoversBdfTimingAndAnnotations()
{
    using namespace std::string_literals;
    std::string bytes = recording_header({{"EMG A", "uV", -8388608, 8388607, -8388608, 8388607, "", 4},
                                          {"BDF Annotations", "", -1, 1, -8388608, 8388607, "", 48},
                                          {"EOG B", "mV", -1, 1, 0, 8, "", 4},
                                          {"Status", "uV", -1, 1, -8388608, 8388607, "", 4}},
                                         -1, true);
    // The first timekeeping TAL starts 125 ms after the header clock. Malformed times and an
    // unterminated line in record two must not hide the following valid markers.
    std::array tals{"+0.125\024\024\0+0.375\025"
                    "0.25\024burst@@EMG A\024burst@@EOG B\024\0"
                    "+0\025"
                    "0.25\024left\024\0+0.375\024cue\024\0"s,
                    "+0.625\024\024\0+?\024bad\024\0+0.7\025?\024bad\024\0+0.8\024broken\n"
                    "+1\025"
                    "0.5\024right\024\0+1.5\024outside\024\0+0.375\024cue\024\0"s};
    constexpr std::array counts{-8388608, -1, 0, 8388607};
    int sample = 0;
    for (auto& tal : tals) {
        for (const int value : counts) {
            append_sample(bytes, value, 3);
        }
        tal.resize(48 * 3, '\0');
        bytes += tal;
        for (int i = 0; i < 4; ++i) {
            append_sample(bytes, sample++, 3);
        }
        for (const int status : {-1, 131101, 65536, 0}) {
            append_sample(bytes, status, 3);
        }
    }
    const auto path = m_dir.file_path("timing.bdf");
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    const auto raw = read_raw_bdf(path);
    MNE_VERIFY(raw.has_value());
    MNE_COMPARE(raw->last_samp, 7);
    MNE_COMPARE(raw->info.meas_date[0], 1735734896); // 2025-01-01 12:34:56 UTC, not the two-digit header date
    MNE_COMPARE(raw->info.sfreq, 8.0f);
    MNE_COMPARE(raw->info.ch_names, (StringList{"EMG A", "EOG B", "Status"}));
    constexpr std::array codes{131071, 29, 65536, 0}; // low 17 raw bits, regardless of BDF calibration
    Eigen::MatrixXd data, times;
    MNE_VERIFY(raw->read_raw_segment(data, times));
    MNE_COMPARE(data.rows(), 3);
    MNE_COMPARE(data.cols(), 8);
    for (int i = 0; i < 8; ++i) {
        MNE_COMPARE(times(0, i), i / 8.0);
        MNE_COMPARE(data(0, i), counts[i % 4] * 1e-6);
        MNE_COMPARE(data(1, i), (i - 4) * 0.25e-3);
        MNE_COMPARE(data(2, i), static_cast<double>(codes[i % 4]));
    }

    // MNE-Python 1.13.2 read_raw_bdf: crop both edges, preserve duplicate cues, merge channel tags.
    const auto& markers = raw->annotations;
    MNE_COMPARE(markers.size(), 5);
    MNE_COMPARE(markers[0].description, "left");
    MNE_COMPARE(markers[0].onset, 0.0);
    MNE_COMPARE(markers[0].duration, 0.125);
    for (int i : {1, 2}) {
        MNE_COMPARE(markers[i].description, "cue");
        MNE_COMPARE(markers[i].onset, 0.25);
        MNE_COMPARE(markers[i].duration, 0.0);
        MNE_VERIFY(markers[i].ch_names.empty());
    }
    MNE_COMPARE(markers[3].description, "burst");
    MNE_COMPARE(markers[3].onset, 0.25);
    MNE_COMPARE(markers[3].duration, 0.25);
    MNE_COMPARE(markers[3].ch_names, (std::vector<std::string>{"EMG A", "EOG B"}));
    MNE_COMPARE(markers[4].description, "right");
    MNE_COMPARE(markers[4].onset, 0.875);
    MNE_COMPARE(markers[4].duration, 0.125);
}

//=============================================================================================================

void TestIoEdfPython::preservesEdfTriggerCodes()
{
    std::string bytes = recording_header({{"Status", "", 0, 100, 0, 100, "", 4}}, 2);
    bytes.replace(168, 8, "bad     ");
    for (const int code : {29, 57, 58, 100, 1}) {
        append_sample(bytes, code);
    }
    const auto path = m_dir.file_path("trigger.edf");
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    EDFReader reader;
    MNE_VERIFY(reader.open(path));
    const auto data = reader.read_raw_segment_double(0, 4);
    MNE_COMPARE(data.cols(), 4);
    // Identity calibration must preserve the integer before masking (29 / 100 * 100 rounds down).
    MNE_COMPARE(data(0, 0), 29.0);
    MNE_COMPARE(data(0, 1), 57.0);
    MNE_COMPARE(data(0, 2), 58.0);
    MNE_COMPARE(data(0, 3), 100.0);
    MNE_COMPARE(reader.info().meas_date[0], -1);
    MNE_COMPARE(reader.info().lowpass, 4.0f);
    MNE_COMPARE(reader.sample_count(), 4); // only the first record is complete
    MNE_VERIFY(reader.read_raw_segment_double(0, 5).size() == 0);
    MNE_VERIFY(reader.read_raw_segment_double(2, 2).size() == 0);
}

//=============================================================================================================

void TestIoEdfPython::handlesUndefinedCalibration()
{
    std::string bytes = recording_header({{"ECG", "uV", -2, 2, 5, 5, "HP:3Hz LP:1Hz", 4},
                                          {"EEG", "mV", 4, 4, 0, 8, "HP:3Hz LP:1Hz", 4}},
                                         1);
    for (const int count : {5, 6, 7, 8, 0, 2, 4, 8}) {
        append_sample(bytes, count);
    }
    const auto path = m_dir.file_path("ranges.edf");
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    EDFReader reader;
    MNE_VERIFY(reader.open(path));
    const auto info = reader.info();
    MNE_COMPARE(info.highpass, 0.0f);
    MNE_COMPARE(info.lowpass, 4.0f);
    const auto data = reader.read_raw_segment_double(0, 4);
    MNE_COMPARE(data.rows(), 2);
    MNE_COMPARE(data.cols(), 4);
    // MNE-Python 1.13.2 replaces a zero digital or physical span by one, retaining the minima.
    constexpr std::array millivolts{4.0, 4.25, 4.5, 5.0};
    for (int i = 0; i < 4; ++i) {
        MNE_COMPARE(data(0, i), (4 * i - 2) * 1e-6);
        MNE_COMPARE(data(1, i), millivolts[i] * 1e-3);
    }
}

//=============================================================================================================

void TestIoEdfPython::requiresCompleteRecords()
{
    const auto path = m_dir.file_path("unfinished.edf");
    std::string bytes = recording_header({{"EEG", "uV", -100, 100, -100, 100, "", 11}}, -1);
    bytes.replace(244, 8, "0.3     "); // 11 samples in 300 ms
    bytes.append(21, '\0');
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    EDFReader reader;
    MNE_VERIFY(!reader.open(path));
    MNE_VERIFY(reader.read_raw_segment_double(0, 1).size() == 0);

    bytes.push_back('\0');
    MNE_VERIFY(write_text_file(path, bytes).has_value());
    MNE_VERIFY(reader.open(path));
    MNE_COMPARE(reader.sample_count(), 11);
    MNE_VERIFY(reader.sfreq() == static_cast<float>(110.0 / 3.0)); // round once, after division

    // An incorrect data offset would silently shift the recording into the header.
    const auto shifted = m_dir.file_path("shifted.edf");
    bytes.replace(184, 8, "510     ");
    MNE_VERIFY(write_text_file(shifted, bytes).has_value());
    MNE_VERIFY(!read_raw_edf(shifted).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoEdfPython, MNE_TEST(readsEveryChannelAtTheHighestRate), MNE_TEST(readsTheAnnotationsAndTheBand),
              MNE_TEST(resamplesPrimeRatesAndHoldsTriggers), MNE_TEST(recoversBdfTimingAndAnnotations),
              MNE_TEST(preservesEdfTriggerCodes), MNE_TEST(handlesUndefinedCalibration), MNE_TEST(requiresCompleteRecords))
