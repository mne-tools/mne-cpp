//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2002
 * @brief    Create a volumetric source space inside a BEM surface.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <filesystem>
#include <limits>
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

/** Write the FIFF once and remove the incomplete file if source-space serialization fails. */
static bool write_volume(const std::filesystem::path& path, const SourceSpace& space)
{
    auto stream = FIFFStream::start_file(path);
    if (!stream)
        return false;

    stream->start_block(FIFFB_MNE);
    const bool written = space.writeToStream(*stream, false) != FIFF_FAIL;
    stream->end_block(FIFFB_MNE);
    if (written)
        stream->end_file();
    stream->close();
    if (!written) {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    return written;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Create a volumetric source space inside a BEM surface.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"bem"}, "BEM FIFF file with the inner skull boundary in MRI coordinates.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"grid"}, "Grid spacing in mm.", "mm", "7.0", CommandLineValueInfo::number(0)});
    parser.add_option({{"exclude"}, "Exclude points closer to CM than this (mm).", "mm", "0", CommandLineValueInfo::number(0)});
    parser.add_option({{"mindist"}, "Minimum distance from surface in mm.", "mm", "5.0", CommandLineValueInfo::number(0)});
    parser.add_option({{"out"}, "Output source space FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"grid_mm", JSONObject{{"type", "number"}, {"x-unit", "mm"}}},
                                                  {"exclude_mm", JSONObject{{"type", "number"}, {"x-unit", "mm"}}},
                                                  {"mindist_mm", JSONObject{{"type", "number"}, {"x-unit", "mm"}}},
                                                  {"boundary_id", JSONObject{{"type", "integer"}}},
                                                  {"fiff_coord_frame", JSONObject{{"type", "integer"}}},
                                                  {"points", JSONObject{{"type", "integer"}}},
                                                  {"active_points", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "grid_mm", "exclude_mm", "mindist_mm", "boundary_id", "fiff_coord_frame", "points", "active_points"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_volume_source_space", PROGRAM_VERSION);

    const std::string bemFile = parser.value("bem");
    const std::string outFile = parser.value("out");
    const auto spacing = to_double(parser.value("grid"));
    const auto exclusion = to_double(parser.value("exclude"));
    const auto distance = to_double(parser.value("mindist"));
    if (!exclusion || !distance || !std::isfinite(*exclusion) || !std::isfinite(*distance) || *exclusion < 0 || *distance < 0 || *exclusion > std::numeric_limits<float>::max() || *distance > std::numeric_limits<float>::max()) {
        return parser.fail("usage", "--exclude and --mindist must be finite, nonnegative distances in mm.");
    }
    const float excludeMm = static_cast<float>(*exclusion);
    const float mindistMm = static_cast<float>(*distance);

    if (bemFile.empty()) {
        return parser.fail("usage", "--bem is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    if (!spacing || !std::isfinite(*spacing) || *spacing <= 0 || *spacing > std::numeric_limits<float>::max()) {
        return parser.fail("usage", "--grid must be a finite, positive spacing in mm.");
    }

    // Check the actual divisor as well: a positive spacing can underflow when converted to meters.
    const float gridMm = static_cast<float>(*spacing);
    const float grid = gridMm / 1000.0f;
    if (grid == 0.0f) {
        return parser.fail("usage", "--grid is too small to represent in meters.");
    }
    float exclude = excludeMm / 1000.0f;
    float mindist = mindistMm / 1000.0f;

    // Read BEM file - find innermost surface
    auto bemRead = BEMSurfaceSet::read(path_from_utf8(bemFile));
    if (!bemRead || bemRead->size() == 0) {
        return parser.fail("format", std::format("Cannot read BEM from: {}", bemFile));
    }
    BEMSurfaceSet& bem = *bemRead;

    // Identify the inner skull by FIFF id, independent of file order.
    int innerIdx = -1;
    for (int i = 0; i < std::ssize(bem); ++i) {
        if (bem[i].id == FIFFV_BEM_SURF_ID_BRAIN) {
            innerIdx = i;
            break;
        }
    }

    if (innerIdx < 0) {
        return parser.fail("format", "No inner skull surface (BEM id 1) found.");
    }
    const BEMSurface& innerSurf = bem[innerIdx];
    // The volume writer stores voxel-to-surface-RAS coordinates. Never relabel head coordinates as MRI.
    if (innerSurf.coord_frame != FIFFV_COORD_MRI) {
        return parser.fail("format", "The inner skull must be in MRI coordinates. Transform it to surface RAS first.");
    }
    Log::info("Using surface: {} ({} vertices, {} triangles)", BEMSurface::id_name(innerSurf.id), innerSurf.np, innerSurf.ntri);

    // Create Surface from BEM surface for the library function
    MeshSurface surf;
    surf.np = innerSurf.np;
    surf.ntri = innerSurf.ntri;
    surf.rr = innerSurf.rr;
    surf.nn = innerSurf.nn;
    surf.itris = innerSurf.itris;
    surf.id = innerSurf.id;
    surf.coord_frame = innerSurf.coord_frame;

    Log::info("Creating volume source space (grid={:.1f} mm, mindist={:.1f} mm, exclude={:.1f} mm)...", gridMm, mindistMm, excludeMm);

    // Use the existing library function
    const auto sp = SourceSpace::make_volume_source_space(surf, grid, exclude, mindist);
    if (!sp || sp->np <= 0) {
        return parser.fail("computation", "Volume source space creation failed.");
    }

    if (sp->nuse <= 0) {
        return parser.fail("computation", "No active source points. Check the grid and exclusion distances in mm.");
    }
    Log::info("Volume source space: {} total points, {} active", sp->np, sp->nuse);

    if (!write_volume(path_from_utf8(outFile), *sp)) {
        return parser.fail("io", std::format("Cannot write output file: {}", outFile));
    }
    Log::info("Written volume source space to: {}", outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"grid_mm", gridMm},
                                   {"exclude_mm", excludeMm},
                                   {"mindist_mm", mindistMm},
                                   {"boundary_id", innerSurf.id},
                                   {"fiff_coord_frame", sp->coord_frame},
                                   {"points", sp->np},
                                   {"active_points", sp->nuse}});
    return 0;
}
