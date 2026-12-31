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
 * @brief    List source space information.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <system_error>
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

static const char* coordFrameName(int frame)
{
    switch (frame) {
        case FIFFV_COORD_MRI:
            return "MRI (surface RAS)";
        case FIFFV_COORD_HEAD:
            return "Head";
        case FIFFV_COORD_DEVICE:
            return "Device";
        case FIFFV_COORD_UNKNOWN:
            return "Unknown";
        default:
            return "Other";
    }
}

//=============================================================================================================

static const char* spaceTypeName(int type)
{
    switch (type) {
        case FIFFV_MNE_SPACE_SURFACE:
            return "Surface";
        case FIFFV_MNE_SPACE_VOLUME:
            return "Volume";
        case FIFFV_MNE_SPACE_DISCRETE:
            return "Discrete";
        default:
            return "Unknown";
    }
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("List source space information in various output formats.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"src"}, "Source space FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"pnt"}, "Output point file (MRIlab format).", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_option({{"dip"}, "Output dipole file (MRIlab format).", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_option({{"vert"}, "Output vertex file (text).", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_option({{"all"}, "List all vertices (not just active).", {}, {}});
    parser.add_option({{"coord"}, "Coordinate frame: head or mri.", "name", "mri", CommandLineValueInfo::one_of({"head", "mri"})});
    parser.add_option({{"trans"}, "FIFF transform between source and output frames (either direction).", "file", {}, CommandLineValueInfo::input_file()});
    const JSONObject count{{"type", "integer"}, {"minimum", 0}};
    const JSONObject spaceSchema{{"type", "object"},
                                 {"properties", JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", 1}}}, {"id", JSONObject{{"type", "integer"}, {"description", "FIFF source space identifier."}}}, {"type", JSONObject{{"type", "string"}}}, {"vertices", count}, {"active", count}, {"listed", count}, {"triangles", count}}},
                                 {"required", JSONArray{"index", "id", "type", "vertices", "active", "listed", "triangles"}}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}, {"frame", JSONObject{{"type", "string"}, {"enum", JSONArray{"head", "mri"}}}}, {"unit", JSONObject{{"type", "string"}, {"enum", JSONArray{"mm"}}}}, {"spaces", JSONObject{{"type", "array"}, {"items", spaceSchema}}}}},
                                      {"required", JSONArray{"file", "frame", "unit", "spaces"}}});
    parser.process(argc, argv, "mne_list_source_space", PROGRAM_VERSION);

    const std::string srcName = parser.value("src");
    const std::string pntName = parser.value("pnt");
    const std::string dipName = parser.value("dip");
    const std::string vertName = parser.value("vert");
    const bool listAll = parser.is_set("all");
    const std::string coordStr = parser.value("coord");
    const std::string transName = parser.value("trans");
    if (coordStr != "head" && coordStr != "mri") {
        return parser.fail("usage", "Unknown coordinate frame: " + coordStr, "Use --coord head or --coord mri.");
    }
    const int coordFrame = coordStr == "head" ? FIFFV_COORD_HEAD : FIFFV_COORD_MRI;
    if (srcName.empty()) {
        return parser.fail("usage", "--src is required.");
    }

    auto read = SourceSpaces::read(path_from_utf8(srcName));
    if (!read) {
        return parser.fail(read.error());
    }
    auto& sourceSpaces = *read;
    if (sourceSpaces.size() == 0) {
        return parser.fail("not_found", "No source spaces found in file.");
    }

    // Resolve every frame before opening any output. Translations apply to vertices only.
    for (int s = 0; s < sourceSpaces.size(); ++s) {
        auto& space = sourceSpaces[s];
        if (space.coord_frame != coordFrame) {
            const auto transform = read_trans(path_from_utf8(transName.empty() ? srcName : transName), space.coord_frame, coordFrame);
            if (!transform || !transform->trans.allFinite() || !(transform->trans * transform->invtrans).isIdentity() ||
                space.transform_source_space(*transform) != 0) {
                return parser.fail("invalid_transform",
                                   std::format("Cannot transform space {} from {} to {}.", s + 1, coordFrameName(space.coord_frame), coordStr),
                                   "Supply the matching FIFF transform with --trans or choose the stored frame with --coord.");
            }
        }
        if (!space.rr.allFinite() || (!dipName.empty() && !space.nn.allFinite())) {
            return parser.fail("invalid_position", std::format("Space {} contains non-finite coordinates or normals.", s + 1));
        }
    }

    JSONArray spaces;
    // Print summary
    Log::info("Source space file : {}", srcName);
    Log::info("Number of spaces  : {}", sourceSpaces.size());
    Log::info("{}", "");

    int totalActive = 0;
    int totalVerts = 0;

    for (int s = 0; s < sourceSpaces.size(); s++) {
        const SourceSpace& space = sourceSpaces[s];

        int nvert = space.np;
        int nuse = space.nuse;
        int ntri = space.ntri;
        spaces.append(JSONObject{{"index", s + 1}, {"id", space.id}, {"type", spaceTypeName(space.type)}, {"vertices", nvert}, {"active", nuse}, {"listed", listAll ? nvert : nuse}, {"triangles", ntri}});
        totalActive += nuse;
        totalVerts += nvert;

        Log::info("--- Space {} ---", s + 1);
        Log::info("  Type            : {}", spaceTypeName(space.type));
        Log::info("  Vertices        : {}", nvert);
        Log::info("  Active vertices : {}", nuse);
        Log::info("  Triangles       : {}", ntri);
        Log::info("  Coord frame     : {}", coordFrameName(space.coord_frame));

        if (space.id == FIFFV_MNE_SURF_LEFT_HEMI)
            Log::info("  Hemisphere      : Left");
        else if (space.id == FIFFV_MNE_SURF_RIGHT_HEMI)
            Log::info("  Hemisphere      : Right");

        if ((listAll || nuse > 0) && space.rr.rows() > 0) {
            // Compute bounding box of active vertices
            float xmin = 1e10, xmax = -1e10;
            float ymin = 1e10, ymax = -1e10;
            float zmin = 1e10, zmax = -1e10;

            for (int v = 0; v < nvert; v++) {
                if (!listAll && (nuse == 0 || space.inuse(v) == 0))
                    continue;
                float x = space.rr(v, 0) * 1000.0f;
                float y = space.rr(v, 1) * 1000.0f;
                float z = space.rr(v, 2) * 1000.0f;
                if (x < xmin)
                    xmin = x;
                if (x > xmax)
                    xmax = x;
                if (y < ymin)
                    ymin = y;
                if (y > ymax)
                    ymax = y;
                if (z < zmin)
                    zmin = z;
                if (z > zmax)
                    zmax = z;
            }
            Log::info("  Extent (mm)     : x [{:.1f}, {:.1f}] y [{:.1f}, {:.1f}] z [{:.1f}, {:.1f}]", xmin, xmax, ymin, ymax, zmin, zmax);
        }
        Log::info("{}", "");
    }

    Log::info("Total active vertices : {} / {}", totalActive, totalVerts);

    const std::array paths{path_from_utf8(pntName), path_from_utf8(dipName), path_from_utf8(vertName)};
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) {
            continue;
        }
        const auto aliases = [&](const std::filesystem::path& other) {
            std::error_code error;
            return !other.empty() && (paths[i].lexically_normal() == other.lexically_normal() || std::filesystem::equivalent(paths[i], other, error));
        };
        if (aliases(path_from_utf8(srcName)) || aliases(path_from_utf8(transName)) ||
            (i > 0 && aliases(paths[0])) || (i > 1 && aliases(paths[1]))) {
            return parser.fail("usage", "Source, transform and output files must have distinct paths.");
        }
    }
    std::array<std::ofstream, 3> streams;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (!paths[i].empty()) {
            streams[i].open(paths[i]);
            if (!streams[i]) {
                return parser.fail("io", "Cannot open output file: " + utf8_from_path(paths[i]));
            }
        }
    }

    auto& [pnt, dip, vert] = streams;
    int dipNum = 1;
    for (int s = 0; s < sourceSpaces.size() && (pnt.is_open() || dip.is_open() || vert.is_open()); ++s) {
        const auto& space = sourceSpaces[s];
        for (int v = 0; v < space.np; ++v) {
            if (!listAll && (space.nuse == 0 || space.inuse(v) == 0)) {
                continue;
            }
            const auto xyz = [&](int axis, int decimals) {
                return tie_away_from_zero(space.rr(v, axis) * 1000.0f, decimals);
            };
            if (pnt.is_open()) {
                pnt << std::format("{:10.4f} {:10.4f} {:10.4f}\n", xyz(0, 4), xyz(1, 4), xyz(2, 4));
            }
            if (dip.is_open()) {
                dip << std::format("{:5} {:8.3f} {:8.3f} {:8.3f}  {:7.4f} {:7.4f} {:7.4f}\n", dipNum++, xyz(0, 3), xyz(1, 3), xyz(2, 3),
                                   tie_away_from_zero(space.nn(v, 0), 4), tie_away_from_zero(space.nn(v, 1), 4), tie_away_from_zero(space.nn(v, 2), 4));
            }
            if (vert.is_open()) {
                vert << std::format("{:6} {:10.4f} {:10.4f} {:10.4f}\n", v, xyz(0, 4), xyz(1, 4), xyz(2, 4));
            }
        }
    }
    for (std::size_t i = 0; i < streams.size(); ++i) {
        if (streams[i].is_open()) {
            streams[i].close();
            if (!streams[i]) {
                return parser.fail("io", "Cannot write output file: " + utf8_from_path(paths[i]));
            }
            Log::info("Wrote {}", utf8_from_path(paths[i]));
        }
    }
    parser.print_result(JSONObject{{"file", srcName}, {"frame", coordStr}, {"unit", "mm"}, {"spaces", std::move(spaces)}});
    return 0;
}
