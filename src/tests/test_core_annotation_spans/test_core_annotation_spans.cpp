//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_annotation_spans.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The annotations of raw FIFF files and Raw::get_annotation_spans() against MNE-Python.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_spans_oracle.py, spans_oracle.json):
 * mne.io.read_raw_fif and mne.io.Raw.get_annotation_spans of four raw files beginning at sample 51026 whose annotations
 * have their time origin at the measurement date, none, 2.5 s after it, or belong to a recording without measurement
 * date. Compared are the annotations read (onsets in acquisition time, moved to the measurement date and cropped to
 * the data: one that starts before the data is clipped, one that ends after it is shortened, one outside dropped) and
 * their spans from the first sample, which must be where they were placed in the recording.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/annotations.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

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
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path data_file(const std::string& name)
{
    return std::filesystem::path(SPANS_DATA_DIR) / name;
}

JSONDocument read_oracle()
{
    std::ifstream in(data_file("spans_oracle.json"));
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

/** MNE-Python rounds the onsets it crops to microseconds (datetime); both read the same float onsets. */
constexpr double TOLERANCE = 1e-6;
/** The files store onsets and ends as float: at 85 s of acquisition time a float resolves 7.6 microseconds. */
constexpr double PLACEMENT_TOLERANCE = 1e-5;

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreAnnotationSpans
 *
 * @brief Tests the annotations of raw FIFF files and their spans against MNE-Python.
 */
class TestCoreAnnotationSpans
{
public:
    void initTestCase();
    void testFiles();
    void testWithoutAnnotations();

private:
    JSONDocument m_oracle;
};

//=============================================================================================================

void TestCoreAnnotationSpans::initTestCase()
{
    m_oracle = read_oracle();
    MNE_VERIFY(m_oracle["files"].is_object());
}

//=============================================================================================================

void TestCoreAnnotationSpans::testFiles()
{
    int compared = 0;
    for (const char* name : {"meas_date", "no_orig_time", "shifted", "anonymous"}) {
        const JSONValue& expected = m_oracle["files"][name];
        const Expected<Raw> raw = read_raw_fif(data_file(expected["file"].to_std_string()));
        MNE_VERIFY2(raw.has_value(), raw ? "" : raw.error().what());
        MNE_COMPARE(static_cast<std::int64_t>(raw->first_samp), expected["first_samp"].to_integer());
        const JSONArray& rows = expected["annotations"].to_array();
        MNE_COMPARE(raw->annotations.size(), rows.size());
        double largest = 0.0;
        for (std::size_t k = 0; k < rows.size() && k < raw->annotations.size(); ++k) {
            const Annotation& annotation = raw->annotations[k];
            const JSONValue& row = rows.at(k);
            MNE_COMPARE(annotation.description, row["description"].to_std_string());
            std::vector<std::string> channels;
            for (const JSONValue& channel : row["ch_names"].to_array()) {
                channels.push_back(channel.to_std_string());
            }
            MNE_COMPARE(annotation.ch_names, channels);
            largest = std::max({largest, std::abs(annotation.onset - row["onset"].to_double()), std::abs(annotation.duration - row["duration"].to_double())});
        }
        const auto [tmin, tmax] = raw->get_annotation_spans();
        const JSONArray& wantMin = expected["spans"]["tmin"].to_array();
        const JSONArray& wantMax = expected["spans"]["tmax"].to_array();
        MNE_COMPARE(static_cast<std::size_t>(tmin.size()), wantMin.size());
        for (std::size_t k = 0; k < wantMin.size() && static_cast<Eigen::Index>(k) < tmin.size(); ++k) {
            const Eigen::Index i = static_cast<Eigen::Index>(k);
            largest = std::max({largest, std::abs(tmin(i) - wantMin.at(k).to_double()), std::abs(tmax(i) - wantMax.at(k).to_double())});
        }
        std::printf("%s: %zu annotations, onsets, durations and spans within %.2e s of MNE-Python\n", name, raw->annotations.size(), largest);
        MNE_VERIFY(largest < TOLERANCE);
        // Where they land: the spans are where make_spans_oracle.py placed the annotations in the recording (the one
        // before the data clipped to its start, the one after the data to its end at 1202 samples)
        const double end = 1202.0 / static_cast<double>(raw->info.sfreq);
        const std::vector<std::pair<double, double>> placed{{0.0, 0.25}, {0.25, 0.35}, {0.6, 0.6}, {1.0, 1.3}, {1.8, end}};
        for (std::size_t k = 0; k < placed.size() && static_cast<Eigen::Index>(k) < tmin.size(); ++k) {
            MNE_VERIFY(std::abs(tmin(static_cast<Eigen::Index>(k)) - placed[k].first) < PLACEMENT_TOLERANCE);
            MNE_VERIFY(std::abs(tmax(static_cast<Eigen::Index>(k)) - placed[k].second) < PLACEMENT_TOLERANCE);
        }
        ++compared;
    }
    MNE_COMPARE(compared, 4);
}

//=============================================================================================================

void TestCoreAnnotationSpans::testWithoutAnnotations()
{
    // A recording without annotations has no spans; an annotation added in acquisition time is placed from first_samp
    Raw raw;
    raw.first_samp = 600;
    raw.info.sfreq = 200.0f;
    MNE_COMPARE(raw.get_annotation_spans().first.size(), Eigen::Index{0});
    raw.annotations.append(3.5, 0.25, "BAD");
    const auto [tmin, tmax] = raw.get_annotation_spans();
    MNE_VERIFY(std::abs(tmin(0) - 0.5) < 1e-12 && std::abs(tmax(0) - 0.75) < 1e-12);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestCoreAnnotationSpans, MNE_TEST(testFiles), MNE_TEST(testWithoutAnnotations))
