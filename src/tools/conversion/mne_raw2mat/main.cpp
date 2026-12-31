//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2001
 * @brief    Export raw FIFF data to MATLAB Level 5 MAT file format.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/math/math.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <fstream>
#include <ostream>
#include <filesystem>
#include <format>
#include <string>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Export raw FIFF data to MATLAB Level 5 MAT file format.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"raw"}, "Input raw FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output .mat file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"from"}, "First absolute sample, inclusive (-1 for recording start).", "samp", "-1", CommandLineValueInfo::integer(-1)});
    parser.add_option({{"to"}, "Last absolute sample, inclusive (-1 for recording end).", "samp", "-1", CommandLineValueInfo::integer(-1)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"samples", JSONObject{{"type", "integer"}}},
                                                  {"sfreq_hz", JSONObject{{"type", "number"}, {"x-unit", "Hz"}, {"exclusiveMinimum", 0}}},
                                                  {"first_sample", JSONObject{{"type", "integer"}}},
                                                  {"last_sample", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "channels", "samples", "sfreq_hz", "first_sample", "last_sample"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_raw2mat", PROGRAM_VERSION);

    const std::string rawFile = parser.value("raw");
    const std::string outFile = parser.value("out");
    const auto fromSamp = mne::to_int(parser.value("from"));
    const auto toSamp = mne::to_int(parser.value("to"));
    if (!fromSamp || !toSamp || *fromSamp < -1 || *toSamp < -1) {
        return parser.fail("usage", "--from and --to must be absolute sample indices or -1.");
    }

    if (rawFile.empty()) {
        return parser.fail("usage", "--raw is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    std::error_code fileError;
    if (std::filesystem::equivalent(path_from_utf8(rawFile), path_from_utf8(outFile), fileError))
        return parser.fail("usage", "Choose an output path distinct from the raw recording.");

    // Load raw data
    auto rawRead = read_raw_fif(mne::path_from_utf8(rawFile));
    if (!rawRead || rawRead->info.empty()) {
        return parser.fail("format", std::format("Cannot read raw: {}", rawFile));
    }
    Raw& raw = *rawRead;

    int nChan = raw.info.nchan;
    double sfreq = raw.info.sfreq;
    const int first = *fromSamp == -1 ? raw.first_samp : *fromSamp;
    const int last = *toSamp == -1 ? raw.last_samp : *toSamp;
    if (first < raw.first_samp || last > raw.last_samp || first > last) {
        return parser.fail("usage", std::format("Cannot read data segment. Select an ordered, inclusive sample interval within [{}, {}].", raw.first_samp, raw.last_samp));
    }
    if (!std::isfinite(sfreq) || sfreq <= 0) {
        return parser.fail("format", "The recording must have a finite positive sampling frequency.");
    }

    Log::info("Raw: {} channels, {:.1f} Hz, samples {}..{}", nChan, sfreq, first, last);

    // Read data
    MatrixXd data;
    MatrixXd times;
    if (!raw.read_raw_segment(data, times, first, last) || data.cols() != static_cast<long long>(last) - first + 1) {
        return parser.fail("format", "Cannot read data segment.");
    }

    const auto rowCount = static_cast<long long>(data.rows());
    const auto sampleCount = static_cast<long long>(data.cols());
    Log::info("Read {} channels x {} samples", rowCount, sampleCount);

    // Build channel names
    const MatrixView<const double> samples(data.data(), data.rows(), data.cols());
    const MatrixView<const double> sfreqMat(&sfreq, 1, 1);
    const MatrixView<const double> timePoints(times.data(), times.rows(), times.cols());
    if (auto written = write_mat_file(mne::path_from_utf8(outFile), "mne_raw2mat", {{"data", samples}, {"sfreq", sfreqMat}, {"times", timePoints}});
        !written) {
        return parser.fail(written.error());
    }
    Log::info("Written MAT file: {}", outFile);
    Log::info("Variables: data ({} x {}), sfreq (1x1), times (1 x {})", nChan, sampleCount, static_cast<long long>(times.cols()));

    parser.print_result(JSONObject{{"file", outFile},
                                   {"channels", nChan},
                                   {"samples", static_cast<int>(sampleCount)},
                                   {"sfreq_hz", sfreq},
                                   {"first_sample", first},
                                   {"last_sample", last}});
    return 0;
}
