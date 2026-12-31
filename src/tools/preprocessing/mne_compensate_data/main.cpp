//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2006
 * @brief    Apply CTF software compensation to raw data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <system_error>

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
    CommandLineParser parser("Apply CTF software compensation to raw FIFF data.\n\nSets the desired compensation grade (0-3).");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"in"}, "Input raw FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"grade"}, "Desired compensation grade (0, 1, 2, or 3).", "value", {}, CommandLineValueInfo::integer(0, 3)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"input_grade", JSONObject{{"type", "integer"}}},
                                                  {"output_grade", JSONObject{{"type", "integer"}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"first_sample", JSONObject{{"type", "integer"}}},
                                                  {"last_sample", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "input_grade", "output_grade", "channels", "first_sample", "last_sample"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_compensate_data", PROGRAM_VERSION);

    const std::string inFile = parser.value("in");
    const std::string outFile = parser.value("out");
    const int grade = to_int(parser.value("grade")).value_or(-1);

    if (inFile.empty()) {
        return parser.fail("usage", "--in is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }
    std::error_code pathError;
    if (std::filesystem::equivalent(path_from_utf8(inFile), path_from_utf8(outFile), pathError)) {
        return parser.fail("usage", "Choose a separate output file to preserve the input recording.");
    }
    if (grade < 0 || grade > 3) {
        return parser.fail("usage", "--grade is required (0, 1, 2, or 3).");
    }

    // Open input file
    auto rawRead = read_raw_fif(path_from_utf8(inFile));
    if (!rawRead || rawRead->info.empty()) {
        return parser.fail("format", std::format("Cannot read raw data from: {}", inFile));
    }
    Raw& raw = *rawRead;

    int currentComp = raw.info.get_current_comp();
    Log::info("Current compensation grade: {}", currentComp);
    Log::info("Desired compensation grade: {}", grade);

    const auto report = [&] {
        parser.print_result(JSONObject{{"file", outFile},
                                       {"input_grade", currentComp},
                                       {"output_grade", grade},
                                       {"channels", raw.info.nchan},
                                       {"first_sample", raw.first_samp},
                                       {"last_sample", raw.last_samp}});
    };
    if (currentComp == grade) {
        Log::info("Data already at desired compensation grade. No changes needed.");
        // Just copy the file; an existing output file is left alone
        std::error_code error;
        if (!std::filesystem::copy_file(path_from_utf8(inFile), path_from_utf8(outFile), error)) {
            return parser.fail("io", std::format("Cannot copy data to {}: {}", outFile, error.message()));
        }
        report();
        return 0;
    }

    // Make compensator matrix
    Compensation comp;
    if (!raw.info.make_compensator(currentComp, grade, comp)) {
        return parser.fail("format", std::format("Cannot create compensator from grade {} to {}", currentComp, grade));
    }
    Log::info("Compensation matrix created ({} -> {})", currentComp, grade);

    // Read all data
    MatrixXd data;
    MatrixXd times;

    if (!raw.read_raw_segment(data, times)) {
        return parser.fail("format", "Cannot read raw data segment");
    }
    Log::info("Read {} channels x {} samples", static_cast<int>(data.rows()), static_cast<int>(data.cols()));

    // Apply compensation
    data = comp.data.data.cast<double>() * data;
    Log::info("Compensation applied.");

    // Update compensation info
    raw.info.set_current_comp(grade);

    // Write output
    Eigen::RowVectorXd cals;
    auto outStream = FIFFStream::start_writing_raw(path_from_utf8(outFile), raw.info, cals);
    if (!outStream) {
        return parser.fail("io", std::format("Cannot open output file: {}", outFile));
    }
    // The data keep their place in the recording, and so do the annotations
    fiff_int_t firstSample = raw.first_samp;
    outStream->write_int(FIFF_FIRST_SAMPLE, &firstSample);

    // Write data in chunks
    int chunkSize = 10000;
    for (int start = 0; start < data.cols(); start += chunkSize) {
        int end = std::min(start + chunkSize, static_cast<int>(data.cols()));
        MatrixXd chunk = data.block(0, start, data.rows(), end - start);
        if (!outStream->write_raw_buffer(chunk, cals)) {
            return parser.fail("io", std::format("Cannot write the raw buffer at sample {} to {}.", raw.first_samp + start, outFile));
        }
    }

    outStream->finish_writing_raw(&raw.annotations, raw.info.meas_date);
    Log::info("Written compensated data to: {}", outFile);

    report();
    return 0;
}
