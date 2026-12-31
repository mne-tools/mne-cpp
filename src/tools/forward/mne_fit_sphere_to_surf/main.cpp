//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2004
 * @brief    Fit a sphere to surface points (FreeSurfer or FIFF BEM surface).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>
#include <mne/math/math.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <fstream>
#include <string>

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
    CommandLineParser parser("Fit a sphere to surface points.\n\nReads a FreeSurfer surface or FIFF BEM surface and fits a best-fit sphere.");
    parser.add_help_option();
    parser.add_version_option();

    parser.add_option({{"surf"}, "Surface file (FreeSurfer format or FIFF BEM).", "name", "", CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output text file with sphere parameters.", "name", "", CommandLineValueInfo::output_file(true)});

    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"vertices", JSONObject{{"type", "integer"}}},
                                                  {"center_m", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}, {"x-unit", "m"}}},
                                                  {"radius_m", JSONObject{{"type", "number"}, {"x-unit", "m"}}}}},
                                      {"required", JSONArray{"file", "vertices", "center_m", "radius_m"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_fit_sphere_to_surf", PROGRAM_VERSION);

    const std::string surfName = parser.value("surf");
    const std::string outName = parser.value("out");

    if (surfName.empty() || outName.empty()) {
        return parser.fail("usage", "Both --surf and --out are required.");
    }

    // Materialize contiguous coordinate columns even for row-major BEM vertices.
    MatrixX3f vertices;

    // Try reading as FIFF BEM first, then as FreeSurfer surface
    bool loaded = false;

    // Attempt FIFF BEM
    if (auto bem = BEMSurfaceSet::read(path_from_utf8(surfName)); bem && bem->size() > 0) {
        vertices = (*bem)[0].rr;
        Log::info("Read FIFF BEM surface: {} vertices", static_cast<int>(vertices.rows()));
        loaded = true;
    }

    // Attempt FreeSurfer surface; BEM surface names such as outer_skin.surf name no hemisphere, which FreeSurferSurface::read() requires
    if (!loaded) {
        if (auto surf = FreeSurferSurface::read_geometry(path_from_utf8(surfName))) {
            vertices = surf->rr;
            Log::info("Read FreeSurfer surface: {} vertices", static_cast<int>(vertices.rows()));
            loaded = true;
        }
    }

    if (!loaded) {
        return parser.fail("format", std::format("Cannot read surface from: {}", surfName));
    }

    if (vertices.rows() < 4) {
        return parser.fail("format", std::format("Need at least 4 vertices to fit a sphere, got {}.", static_cast<int>(vertices.rows())));
    }

    if (!vertices.allFinite()) {
        return parser.fail("format", "The surface contains non-finite vertex coordinates.");
    }

    // Fit sphere using simplex method
    Log::info("Fitting sphere to {} points...", static_cast<int>(vertices.rows()));
    const Sphere sphere = Sphere::fit_sphere_simplex(MatrixView<const float>(vertices.data(), vertices.rows(), vertices.cols()));

    const auto& center = sphere.center();
    const float radius = sphere.radius();

    if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(center[0]) || !std::isfinite(center[1]) || !std::isfinite(center[2])) {
        return parser.fail("computation", "Sphere fitting did not produce a finite center and positive radius.");
    }

    Log::info("Sphere center : {:10.6f} {:10.6f} {:10.6f} m", center[0], center[1], center[2]);
    Log::info("Sphere radius : {:10.6f} m", radius);

    // Write output
    std::ofstream outFile(path_from_utf8(outName));
    if (!outFile) {
        return parser.fail("io", std::format("Cannot open output file: {}", outName));
    }

    outFile << std::format("{:.8f} {:.8f} {:.8f} {:.8f}\n", center[0], center[1], center[2], radius);
    outFile.close();
    if (!outFile) {
        return parser.fail("io", std::format("Cannot write sphere parameters to: {}", outName));
    }

    Log::info("Wrote sphere parameters to {}", outName);

    parser.print_result(JSONObject{{"file", outName},
                                   {"vertices", static_cast<int>(vertices.rows())},
                                   {"center_m", JSONArray{center[0], center[1], center[2]}},
                                   {"radius_m", radius}});
    return 0;
}
