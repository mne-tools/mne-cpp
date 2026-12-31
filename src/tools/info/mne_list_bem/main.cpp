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
 * @brief    Export BEM surface data to ASCII text or FreeSurfer format.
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
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <system_error>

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
    CommandLineParser parser("Produce ASCII data from a BEM FIFF file.\n\nLists vertices and triangles of specified BEM surfaces.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"bem"}, "BEM model file.", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output text file.", "name", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"id"}, "Surface id to list.", "id", "4", CommandLineValueInfo::integer(1, 4)});
    parser.add_option({{"gdipoli"}, "Oostendorp format (vertices + triangles).", {}, {}});
    parser.add_option({{"xfit"}, "xfit format (same as --gdipoli --meters).", {}, {}});
    parser.add_option({{"old"}, "Old stream format.", {}, {}});
    parser.add_option({{"meters"}, "Output in meters (default: millimeters).", {}, {}});
    const JSONObject count{{"type", "integer"}, {"minimum", 0}};
    parser.add_json_option(JSONObject{
        {"type", "object"},
        {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}, {"output", JSONObject{{"type", "string"}}}, {"surface_id", JSONObject{{"type", "integer"}, {"description", "FIFF BEM surface identifier."}}}, {"coord_frame", JSONObject{{"type", "integer"}, {"description", "FIFF coordinate frame of the mesh."}}}, {"unit", JSONObject{{"type", "string"}, {"enum", JSONArray{"m", "mm"}}}}, {"format", JSONObject{{"type", "string"}, {"enum", JSONArray{"vertices", "gdipoli", "old"}}}}, {"vertices", count}, {"triangles", count}}},
        {"required", JSONArray{"file", "output", "surface_id", "coord_frame", "unit", "format", "vertices", "triangles"}}});
    parser.process(argc, argv, "mne_list_bem", PROGRAM_VERSION);

    const std::string bemName = parser.value("bem");
    const std::string outName = parser.value("out");
    const int surfId = to_int(parser.value("id")).value_or(0);
    const bool oldOutput = parser.is_set("old");
    const bool thomOutput = !oldOutput && (parser.is_set("gdipoli") || parser.is_set("xfit"));
    const double lengthMult = parser.is_set("meters") || parser.is_set("xfit") ? 1.0 : 1000.0;
    if (bemName.empty() || outName.empty()) {
        return parser.fail("usage", "Both --bem and --out are required.", "mne_list_bem --help lists the options.");
    }
    const auto input = path_from_utf8(bemName);
    const auto output = path_from_utf8(outName);
    std::error_code error;
    if (std::filesystem::equivalent(input, output, error)) {
        return parser.fail("usage", "The output would overwrite the BEM file.", "Choose a separate text file for --out.");
    }

    Log::info("input  file : {}", bemName);
    Log::info("output file : {}", outName);
    Log::info("surface id  : {}", surfId);
    if (lengthMult == 1.0)
        Log::info("output in meters.");
    else
        Log::info("output in millimeters.");
    if (thomOutput)
        Log::info("output in Oostendorp (xfit) format.");
    else if (oldOutput)
        Log::info("output in old stream format.");
    else
        Log::info("output the vertex coordinates only.");

    // Read BEM surfaces
    auto read = BEMSurfaceSet::read(input);
    if (!read) {
        return parser.fail(read.error());
    }
    const BEMSurfaceSet& bem = *read;

    // Find the requested surface
    int surfIdx = -1;
    for (int i = 0; i < std::ssize(bem); i++) {
        if (bem[i].id == surfId) {
            surfIdx = i;
            break;
        }
    }
    if (surfIdx < 0) {
        return parser.fail("not_found", std::format("Surface id {} not found in {}", surfId, bemName),
                           "Choose an ID present in the model. A single-layer inner skull model usually needs --id 1.");
    }

    const BEMSurface& surf = bem[surfIdx];
    // Validate before opening the destination. A finite FIFF float in metres can overflow in millimetres.
    const double limitMetres = std::numeric_limits<float>::max() / lengthMult;
    for (int k = 0; k < surf.np; ++k) {
        for (int axis = 0; axis < 3; ++axis) {
            if (!(std::abs(surf.rr(k, axis)) <= limitMetres)) {
                return parser.fail("invalid_position", std::format("Vertex {} has a nonfinite or out-of-range coordinate.", k + 1));
            }
        }
    }
    // Multiply in double, then round once to MNE-C's single precision before decimal formatting.
    const auto scaled = [&](int k, int axis) {
        return static_cast<float>(lengthMult * surf.rr(k, axis));
    };

    // Write output
    std::ofstream out(output);
    if (!out) {
        return parser.fail("io", "Cannot open output file: " + outName);
    }

    if (oldOutput) {
        out << std::format("{:5}\n", surf.np);
        for (int k = 0; k < surf.np; k++)
            out << std::format("{:5} {:9.4f} {:9.4f} {:9.4f}\n",
                               k + 1,
                               mne::tie_away_from_zero(scaled(k, 0), 4),
                               mne::tie_away_from_zero(scaled(k, 1), 4),
                               mne::tie_away_from_zero(scaled(k, 2), 4));
        out << std::format("{:5}\n", surf.ntri);
        for (int k = 0; k < surf.ntri; k++) {
            out << std::format("{:5} {:4} {:4} {:4}\n",
                               k + 1,
                               surf.itris(k, 0) + 1,
                               surf.itris(k, 2) + 1,
                               surf.itris(k, 1) + 1);
        }
    } else if (thomOutput) {
        out << std::format("{:5}\n", surf.np);
        for (int k = 0; k < surf.np; k++)
            out << std::format("{:5} {:9.4f} {:9.4f} {:9.4f}\n",
                               k + 1,
                               mne::tie_away_from_zero(scaled(k, 0), 4),
                               mne::tie_away_from_zero(scaled(k, 1), 4),
                               mne::tie_away_from_zero(scaled(k, 2), 4));
        out << std::format("{:5}\n", surf.ntri);
        for (int k = 0; k < surf.ntri; k++) {
            out << std::format("{:5} {:4} {:4} {:4}\n",
                               k + 1,
                               surf.itris(k, 0) + 1,
                               surf.itris(k, 1) + 1,
                               surf.itris(k, 2) + 1);
        }
    } else {
        for (int k = 0; k < surf.np; k++)
            out << std::format("{:10.3f} {:10.3f} {:10.3f}\n",
                               mne::tie_away_from_zero(scaled(k, 0), 3),
                               mne::tie_away_from_zero(scaled(k, 1), 3),
                               mne::tie_away_from_zero(scaled(k, 2), 3));
    }

    out.close();
    if (!out) {
        return parser.fail("io", "Cannot write output file: " + outName);
    }
    parser.print_result(JSONObject{{"file", bemName}, {"output", outName}, {"surface_id", surf.id}, {"coord_frame", surf.coord_frame}, {"unit", lengthMult == 1.0 ? "m" : "mm"}, {"format", oldOutput ? "old" : (thomOutput ? "gdipoli" : "vertices")}, {"vertices", surf.np}, {"triangles", surf.ntri}});
    Log::info("done.");

    return 0;
}
