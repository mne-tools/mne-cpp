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
 * @brief    Average multiple forward solutions (weighted by number of averages).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <fstream>
#include <format>
#include <string>
#include <vector>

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
    CommandLineParser parser("Average multiple forward solutions.\n\nUse --fwd multiple times or --listfile to specify input files.");
    parser.add_help_option();
    parser.add_version_option();

    auto forwardFiles = CommandLineValueInfo::input_file();
    forwardFiles.repeatable = true;
    parser.add_option({{"fwd"}, "Forward solution FIFF file (repeat for each).", "file", "", forwardFiles});
    parser.add_option({{"weights"}, "Nonnegative comma-separated weights with positive sum (default: equal).", "w1,w2,...", ""});
    parser.add_option({{"listfile"}, "Text file with one fwd filename per line.", "file", "", CommandLineValueInfo::input_file()});
    parser.add_option({{"out"}, "Output averaged forward solution FIFF file.", "file", "", CommandLineValueInfo::output_file(true)});

    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"sources", JSONObject{{"type", "integer"}}},
                                                  {"lead_field_columns", JSONObject{{"type", "integer"}}},
                                                  {"fiff_coord_frame", JSONObject{{"type", "integer"}}},
                                                  {"fixed_orientation", JSONObject{{"type", "boolean"}}},
                                                  {"gradients", JSONObject{{"type", "boolean"}}},
                                                  {"weights", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}, {"minimum", 0}}}, {"minItems", 2}}}}},
                                      {"required", JSONArray{"file", "channels", "sources", "lead_field_columns", "fiff_coord_frame", "fixed_orientation", "gradients", "weights"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_average_forward_solutions", PROGRAM_VERSION);

    StringList fwdFiles = parser.is_set("fwd") ? parser.values("fwd") : StringList{};
    const std::string weightStr = parser.value("weights");
    const std::string listFile = parser.value("listfile");
    const std::string outFile = parser.value("out");

    // Read files from listfile if specified
    if (!listFile.empty()) {
        std::ifstream lf(path_from_utf8(listFile));
        if (!lf) {
            return parser.fail("io", std::format("Cannot open list file: {}", listFile));
        }
        std::string rawLine;
        while (std::getline(lf, rawLine)) {
            const std::string_view line = trimmed(rawLine);
            if (!line.empty() && !line.starts_with('#'))
                fwdFiles.emplace_back(line);
        }
    }

    if (fwdFiles.size() < 2) {
        return parser.fail("usage", "At least 2 forward solutions are required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    // Parse weights
    std::vector<double> weights;
    if (!weightStr.empty()) {
        for (const std::string& p : split(weightStr, ',')) {
            const auto weight = to_double(trimmed(p));
            if (!weight || !std::isfinite(*weight) || *weight < 0) {
                return parser.fail("usage", "Weights must be finite and nonnegative.");
            }
            weights.push_back(*weight);
        }
        if (weights.size() != fwdFiles.size()) {
            return parser.fail("usage", std::format("Number of weights ({}) doesn't match number of files ({})", static_cast<long long>(weights.size()), static_cast<long long>(fwdFiles.size())));
        }
    } else {
        // Equal weights
        weights.assign(fwdFiles.size(), 1.0);
    }

    // Normalize weights
    double wSum = 0;
    for (double w : weights)
        wSum += w;
    if (!std::isfinite(wSum) || wSum <= 0) {
        return parser.fail("usage", "Weights must have a finite positive sum.");
    }
    JSONArray normalized;
    for (double& w : weights) {
        w /= wSum;
        normalized.append(w);
    }

    // Load first forward solution as template
    Log::info("Loading {} forward solutions...", static_cast<long long>(fwdFiles.size()));

    auto fwd0Read = Forward::read(path_from_utf8(fwdFiles[0]));
    if (!fwd0Read) {
        return parser.fail(fwd0Read.error());
    }
    Forward& fwd0 = *fwd0Read;
    Log::info("  [1] {}: {} channels x {} lead-field columns (weight={:.4f})", fwdFiles[0], static_cast<int>(fwd0.sol.data.rows()), static_cast<int>(fwd0.sol.data.cols()), weights[0]);

    const auto nChan = static_cast<int>(fwd0.sol.data.rows());
    const auto nColumns = static_cast<int>(fwd0.sol.data.cols());

    // Weighted sum
    fwd0.sol.data *= weights[0];
    fwd0.sol_grad.data *= weights[0];

    for (std::size_t i = 1; i < fwdFiles.size(); ++i) {
        auto fwdiRead = Forward::read(path_from_utf8(fwdFiles[i]));
        if (!fwdiRead) {
            return parser.fail(fwdiRead.error());
        }
        Forward& fwdi = *fwdiRead;

        if (fwdi.sol.data.rows() != nChan || fwdi.sol.data.cols() != nColumns) {
            return parser.fail("format", std::format("Forward solution dimension mismatch in {}: {}x{} vs {}x{}", fwdFiles[i], static_cast<int>(fwdi.sol.data.rows()), static_cast<int>(fwdi.sol.data.cols()), nChan, nColumns));
        }

        // Matching matrix sizes alone do not establish channel order, source identity or orientation.
        if (fwdi.nsource != fwd0.nsource || fwdi.coord_frame != fwd0.coord_frame || fwdi.source_ori != fwd0.source_ori || fwdi.sol.row_names != fwd0.sol.row_names || fwdi.src.size() != fwd0.src.size() || fwdi.source_rr != fwd0.source_rr || fwdi.source_nn != fwd0.source_nn) {
            return parser.fail("format", std::format("Channel order, source geometry or coordinate frame mismatch in {}.", fwdFiles[i]));
        }
        for (int h = 0; h < fwdi.src.size(); ++h) {
            if (fwdi.src[h].id != fwd0.src[h].id || fwdi.src[h].vertno != fwd0.src[h].vertno) {
                return parser.fail("format", std::format("Source vertex mismatch in {}.", fwdFiles[i]));
            }
        }
        if (fwdi.sol_grad.data.rows() != fwd0.sol_grad.data.rows() || fwdi.sol_grad.data.cols() != fwd0.sol_grad.data.cols() || fwdi.sol_grad.row_names != fwd0.sol_grad.row_names) {
            return parser.fail("format", std::format("Gradient mismatch in {}.", fwdFiles[i]));
        }

        Log::info("  [{}] {}: {} channels x {} lead-field columns (weight={:.4f})", i + 1, fwdFiles[i], nChan, nColumns, weights[i]);

        fwd0.sol.data += weights[i] * fwdi.sol.data;
        fwd0.sol_grad.data += weights[i] * fwdi.sol_grad.data;
    }

    Log::info("Averaged forward solution: {} channels x {} lead-field columns", nChan, nColumns);

    // Write averaged forward solution
    if (!fwd0.sol.data.allFinite() || !fwd0.sol_grad.data.allFinite()) {
        return parser.fail("format", "The averaged forward solution contains non-finite values.");
    }

    if (auto written = fwd0.write(path_from_utf8(outFile)); !written) {
        return parser.fail(written.error());
    }

    Log::info("Written averaged forward solution to: {}", outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"channels", fwd0.nchan},
                                   {"sources", fwd0.nsource},
                                   {"lead_field_columns", static_cast<int>(fwd0.sol.data.cols())},
                                   {"fiff_coord_frame", fwd0.coord_frame},
                                   {"fixed_orientation", fwd0.isFixedOrient()},
                                   {"gradients", !fwd0.sol_grad.empty()},
                                   {"weights", normalized}});
    return 0;
}
