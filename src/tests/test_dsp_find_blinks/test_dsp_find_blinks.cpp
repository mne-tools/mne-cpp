//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_find_blinks.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    find_blinks() against mne.preprocessing.eyetracking.find_blinks.
 *
 * The expected annotations were generated with MNE-Python 1.13.2 (data/make_blinks_oracle.py, blinks_oracle.json):
 * find_blinks of the two pupil channels of the EyeLink test recording of the MNE testing data from 13 to 36 s
 * (data/eyelink_pupil_raw.fif, where EyeLink stores a dropout as 0), with both pupils as sources, one pupil to all
 * channels, the other pupil to the first with another description, and the default dropout value NaN. Onsets,
 * durations, descriptions and channels are compared; what lands where (D45): every blink starts where the EyeLink
 * tracker itself marked a blink.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/annotations.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/artifacts/annotate_artifact.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path data_file(const char* name)
{
    return std::filesystem::path(BLINKS_DATA_DIR) / name;
}

JSONDocument read_oracle()
{
    std::ifstream in(data_file("blinks_oracle.json"));
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::vector<std::string> names(const JSONValue& value)
{
    std::vector<std::string> out;
    for (const JSONValue& name : value.to_array()) {
        out.push_back(name.to_std_string());
    }
    return out;
}

/** Whether the annotations are MNE-Python's: onsets from the first sample and durations to rounding of the times. */
bool same(const Annotations& actual, const JSONValue& expected)
{
    const JSONArray& rows = expected.to_array();
    if (actual.size() != rows.size()) {
        std::printf("  %zu annotations, MNE-Python %zu\n", actual.size(), rows.size());
        return false;
    }
    for (std::size_t k = 0; k < rows.size(); ++k) {
        const Annotation& annotation = actual[k];
        const JSONValue& row = rows.at(k);
        if (std::abs(annotation.onset - row["onset_from_first_sample"].to_double()) > 1e-9 || std::abs(annotation.duration - row["duration"].to_double()) > 1e-9 || annotation.description != row["description"].to_std_string() || annotation.ch_names != names(row["ch_names"])) {
            std::printf("  annotation %zu: %.6f s for %.6f s, MNE-Python %.6f s for %.6f s\n",
                        k,
                        annotation.onset,
                        annotation.duration,
                        row["onset_from_first_sample"].to_double(),
                        row["duration"].to_double());
            return false;
        }
    }
    return true;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestDspFindBlinks
 *
 * @brief Tests find_blinks() on EyeLink pupil data against MNE-Python.
 */
class TestDspFindBlinks
{
public:
    void initTestCase();
    void testCases();
    void testWhereTheTrackerMarkedBlinks();
    void testNotANumber();
    void testRefused();

private:
    JSONDocument m_oracle;
    Raw m_raw;
    Eigen::MatrixXd m_data;
};

//=============================================================================================================

void TestDspFindBlinks::initTestCase()
{
    m_oracle = read_oracle();
    m_raw = read_raw(data_file("eyelink_pupil_raw.fif")).value();
    MNE_COMPARE(static_cast<std::int64_t>(m_raw.first_samp), m_oracle["first_samp"].to_integer());
    MNE_COMPARE(static_cast<double>(m_raw.info.sfreq), m_oracle["sfreq"].to_double());
    Eigen::MatrixXd times;
    MNE_VERIFY(m_raw.read_raw_segment(m_data, times, m_raw.first_samp, m_raw.last_samp));
    MNE_COMPARE(static_cast<std::int64_t>(m_data.cols()), m_oracle["n_times"].to_integer());
    // The FIFF file keeps the eye-tracking channel kind and the pupil coil
    const std::vector<std::string> types = names(m_oracle["channel_types"]);
    for (std::size_t c = 0; c < types.size(); ++c) {
        MNE_COMPARE(m_raw.info.channel_type(static_cast<std::int32_t>(c)), types[c]);
    }
}

//=============================================================================================================

void TestDspFindBlinks::testCases()
{
    int compared = 0;
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        FindBlinksParams params;
        params.sources = names(entry["chs_src"]);
        if (!entry["dropout_value"].is_null()) {
            params.dropout = entry["dropout_value"].to_double();
        }
        params.description = entry["description"].to_std_string();
        if (entry["chs_dest"].is_string()) {
            params.destination = std::vector<std::string>(); // "all": no channel named
        } else if (entry["chs_dest"].is_array()) {
            params.destination = names(entry["chs_dest"]);
        }
        const Expected<Annotations> found = find_blinks(m_data, m_raw.info, m_raw.info.sfreq, params);
        MNE_VERIFY2(found.has_value(), found ? "" : found.error().what());
        std::printf("%s: %zu blinks\n", entry["name"].to_std_string().c_str(), found->size());
        MNE_VERIFY(same(*found, entry["annotations"]));
        ++compared;
    }
    MNE_COMPARE(compared, 4);
}

//=============================================================================================================

void TestDspFindBlinks::testWhereTheTrackerMarkedBlinks()
{
    // Every blink found in the dropouts of both pupils starts with a blink the EyeLink tracker marked (to a sample)
    const Annotations found = find_blinks(m_data, m_raw.info, m_raw.info.sfreq, FindBlinksParams{{}, 0.0, "BAD_blink", std::nullopt}).value();
    MNE_VERIFY(found.size() >= 5);
    for (const Annotation& blink : found) {
        bool marked = false;
        for (const JSONValue& tracker : m_oracle["tracker_blinks"].to_array()) {
            marked = marked || std::abs(tracker["onset_from_first_sample"].to_double() - blink.onset) < 0.5 / m_raw.info.sfreq;
        }
        std::printf("blink at %.3f s for %.3f s: %s\n", blink.onset, blink.duration, marked ? "marked by the tracker" : "NOT marked");
        MNE_VERIFY(marked);
    }
}

//=============================================================================================================

void TestDspFindBlinks::testNotANumber()
{
    // The same dropouts as NaN, the default dropout value, give the same blinks
    Eigen::MatrixXd withNan = m_data;
    withNan = (withNan.array() == 0.0).select(std::numeric_limits<double>::quiet_NaN(), withNan);
    const Expected<Annotations> found = find_blinks(withNan, m_raw.info, m_raw.info.sfreq);
    MNE_VERIFY(found.has_value());
    MNE_VERIFY(same(*found, m_oracle["cases"].to_array().at(0)["annotations"]));

    // A dropout in the last sample: the annotation ends at the last sample (_annotations_from_mask)
    Eigen::MatrixXd tail = m_data;
    tail.rightCols(3).setConstant(0.0);
    const Annotations last = find_blinks(tail, m_raw.info, m_raw.info.sfreq, FindBlinksParams{{}, 0.0, "BAD_blink", std::nullopt}).value();
    const double end = static_cast<double>(m_data.cols() - 1) / m_raw.info.sfreq;
    MNE_VERIFY(std::abs(last[last.size() - 1].onset - (end - 2.0 / m_raw.info.sfreq)) < 1e-9);
    MNE_VERIFY(std::abs(last[last.size() - 1].duration - 2.0 / m_raw.info.sfreq) < 1e-9);
}

//=============================================================================================================

void TestDspFindBlinks::testRefused()
{
    FindBlinksParams unknown;
    unknown.sources = {"pupil_middle"};
    MNE_COMPARE(find_blinks(m_data, m_raw.info, m_raw.info.sfreq, unknown).error().code, ErrorCode::InvalidArgument);
    FindBlinksParams nowhere;
    nowhere.destination = std::vector<std::string>{"EEG 001"};
    MNE_COMPARE(find_blinks(m_data, m_raw.info, m_raw.info.sfreq, nowhere).error().code, ErrorCode::InvalidArgument);
    // No pupil channel and no source named
    Info noPupils = m_raw.info;
    for (ChannelInfo& channel : noPupils.chs) {
        channel.kind = FIFFV_MISC_CH;
    }
    MNE_COMPARE(find_blinks(m_data, noPupils, m_raw.info.sfreq).error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDspFindBlinks, MNE_TEST(testCases), MNE_TEST(testWhereTheTrackerMarkedBlinks), MNE_TEST(testNotANumber), MNE_TEST(testRefused))
