//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_edf_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EDF+ with mixed sampling rates and annotations against MNE-Python 1.13 (mne.io.read_raw_edf).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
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

#include <cmath>
#include <filesystem>
#include <format>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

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
    void cleanupTestCase();

private:
    JSONObject m_expected;
    std::filesystem::path m_edf;
};

//=============================================================================================================

void TestIoEdfPython::initTestCase()
{
    m_edf = resource_path("data") / "mne-cpp-test-data" / "EEG" / "test_reduced.edf";
    if (!std::filesystem::exists(m_edf)) {
        MNE_SKIP("mne-cpp-test-data is not there");
    }
    m_expected = JSONDocument::from_json(read_text_file(path_from_utf8(MNE_EDF_DATA_DIR) / "edf_reduced.json").value()).object();
    MNE_VERIFY(m_expected.contains("channels"));
}

//=============================================================================================================

void TestIoEdfPython::readsEveryChannelAtTheHighestRate()
{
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

void TestIoEdfPython::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoEdfPython, MNE_TEST(readsEveryChannelAtTheHighestRate), MNE_TEST(readsTheAnnotationsAndTheBand))
