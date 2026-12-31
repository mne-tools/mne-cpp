//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2003
 * @brief    Change baseline in evoked data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <algorithm>
#include <limits>
#include <format>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Change baseline in evoked data.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"meas"}, "Input evoked FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"bmin"}, "Baseline start in seconds.", "seconds", {}, CommandLineValueInfo::number()});
    parser.add_option({{"bmax"}, "Baseline end in seconds.", "seconds", {}, CommandLineValueInfo::number()});
    parser.add_option({{"out"}, "Output FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"start_s", JSONObject{{"type", "number"}, {"x-unit", "s"}}},
                                                  {"end_s", JSONObject{{"type", "number"}, {"x-unit", "s"}}},
                                                  {"samples_per_set", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "integer"}, {"minimum", 1}}}, {"minItems", 1}}}}},
                                      {"required", JSONArray{"file", "start_s", "end_s", "samples_per_set"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_change_baselines", PROGRAM_VERSION);

    const std::string measFile = parser.value("meas");
    const std::string outFile = parser.value("out");

    if (measFile.empty()) {
        return parser.fail("usage", "--meas is required.");
    }
    if (!parser.is_set("bmin")) {
        return parser.fail("usage", "--bmin is required.");
    }
    if (!parser.is_set("bmax")) {
        return parser.fail("usage", "--bmax is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    const auto start = to_double(parser.value("bmin"));
    const auto end = to_double(parser.value("bmax"));
    if (!start || !end || !std::isfinite(*start) || !std::isfinite(*end) || std::abs(*start) > std::numeric_limits<float>::max() || std::abs(*end) > std::numeric_limits<float>::max()) {
        return parser.fail("usage", "Baseline bounds must be finite times in seconds.");
    }
    const auto bmin = static_cast<float>(*start);
    const auto bmax = static_cast<float>(*end);
    if (bmin >= bmax) {
        return parser.fail("usage", "Baseline start must precede baseline end.");
    }

    // Read evoked data without baseline correction
    auto read = read_evokeds(path_from_utf8(measFile), {}, {}, false);
    if (!read) {
        return parser.fail(read.error());
    }
    EvokedSet& evokedSet = *read;

    Log::info("Read {} evoked data set(s) from {}", static_cast<long long>(evokedSet.evoked.size()), measFile);
    Log::info("Applying baseline correction [{:g}, {:g}] s", bmin, bmax);

    // A window can be inside the epoch and still fall entirely between two samples.
    if (evokedSet.evoked.empty()) {
        return parser.fail("format", "The input has no evoked data.");
    }
    JSONArray samplesPerSet;
    for (const auto& set : evokedSet.evoked) {
        if (set.times.size() == 0 || set.times.size() != set.data.cols() || !set.times.allFinite()) {
            return parser.fail("format", "Invalid evoked time axis.");
        }
        const float* times = set.times.data();
        const auto first = std::lower_bound(times, times + set.times.size(), bmin);
        const auto last = std::upper_bound(times, times + set.times.size(), bmax);
        if (first >= last || bmin < times[0] || bmax > times[set.times.size() - 1]) {
            return parser.fail("usage", std::format("Choose a baseline within [{:g}, {:g}] s containing at least one sample.", times[0], times[set.times.size() - 1]));
        }
        samplesPerSet.append(static_cast<int>(last - first));
    }

    // Apply baseline correction to each evoked dataset
    std::pair<float, float> baseline(bmin, bmax);
    for (int i = 0; i < std::ssize(evokedSet.evoked); ++i) {
        evokedSet.evoked[i].applyBaselineCorrection(baseline);
        Log::info("  Set {} ({}): baseline corrected", i, evokedSet.evoked[i].comment);
    }

    // Save
    if (!write_evokeds(path_from_utf8(outFile), evokedSet)) {
        return parser.fail("io", std::format("Cannot write output file: {}", outFile));
    }

    Log::info("Written baseline-corrected evoked data to: {}", outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"start_s", *start},
                                   {"end_s", *end},
                                   {"samples_per_set", samplesPerSet}});
    return 0;
}
