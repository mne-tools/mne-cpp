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
#include <print>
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
    parser.add_option({{"bem"}, "BEM FIFF file (inner skull surface used as boundary).", "file", {}});
    parser.add_option({{"grid"}, "Grid spacing in mm.", "mm", "7.0"});
    parser.add_option({{"exclude"}, "Exclude points closer to CM than this (mm).", "mm", "0"});
    parser.add_option({{"mindist"}, "Minimum distance from surface in mm.", "mm", "5.0"});
    parser.add_option({{"out"}, "Output source space FIFF file.", "file", {}});
    parser.process(argc, argv, "mne_volume_source_space", PROGRAM_VERSION);

    const std::string bemFile = parser.value("bem");
    const std::string outFile = parser.value("out");
    const auto spacing = to_double(parser.value("grid"));
    float excludeMm = static_cast<float>(to_double(parser.value("exclude")).value_or(0.0));
    float mindistMm = static_cast<float>(to_double(parser.value("mindist")).value_or(0.0));

    if (bemFile.empty()) {
        Log::critical("--bem is required.");
        std::print("{}", parser.help_text("mne_volume_source_space"));
        return 1;
    }
    if (outFile.empty()) {
        Log::critical("--out is required.");
        std::print("{}", parser.help_text("mne_volume_source_space"));
        return 1;
    }

    if (!spacing || !std::isfinite(*spacing) || *spacing <= 0 || *spacing > std::numeric_limits<float>::max()) {
        Log::critical("--grid must be a finite, positive spacing in mm.");
        return 1;
    }

    // Check the actual divisor as well: a positive spacing can underflow when converted to meters.
    const float gridMm = static_cast<float>(*spacing);
    const float grid = gridMm / 1000.0f;
    if (grid == 0.0f) {
        Log::critical("--grid is too small to represent in meters.");
        return 1;
    }
    float exclude = excludeMm / 1000.0f;
    float mindist = mindistMm / 1000.0f;

    // Read BEM file - find innermost surface
    auto bemRead = BEMSurfaceSet::read(path_from_utf8(bemFile));
    if (!bemRead || bemRead->size() == 0) {
        Log::critical("Cannot read BEM from: {}", bemFile);
        return 1;
    }
    BEMSurfaceSet& bem = *bemRead;

    // Find inner skull surface (smallest = innermost)
    int innerIdx = 0;
    for (int i = 1; i < std::ssize(bem); ++i) {
        if (bem[i].id == FIFFV_BEM_SURF_ID_BRAIN) {
            innerIdx = i;
            break;
        }
    }

    const BEMSurface& innerSurf = bem[innerIdx];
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
        Log::critical("Volume source space creation failed.");
        return 1;
    }

    Log::info("Volume source space: {} total points, {} active", sp->np, sp->nuse);

    if (!write_volume(path_from_utf8(outFile), *sp)) {
        Log::critical("Cannot write output file: {}", outFile);
        return 1;
    }
    Log::info("Written volume source space to: {}", outFile);
    return 0;
}
