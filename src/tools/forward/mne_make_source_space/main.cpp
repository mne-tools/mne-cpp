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
 * @brief    Implements mne_make_source_space application.
 *           Port of the original MNE-C mne_make_source_space by Matti Hamalainen.
 *
 *           Creates cortical source spaces by subsampling FreeSurfer surfaces
 *           using icosahedron/octahedron-based or spacing-based decimation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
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
#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINES
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================
/**
 * @brief Select source vertices by approximate spacing in mm.
 *
 * Selects a subset of surface vertices such that the minimum distance
 * between any two selected vertices is approximately the given spacing.
 *
 * @param[in]  surfVerts   FreeSurferSurface vertex positions (np x 3).
 * @param[in]  spacing     Desired spacing in mm.
 * @param[out] inuse       Binary vector (np): 1 = selected, 0 = not.
 * @param[out] vertno      Indices of the selected vertices.
 * @return Number of selected vertices.
 */
static int selectVerticesSpacing(const MatrixX3f& surfVerts,
                                 float spacing,
                                 VectorXi& inuse,
                                 std::vector<VertexIndex>& vertno)
{
    const auto np = static_cast<int>(surfVerts.rows());
    float spacingM = spacing / 1000.0f; // mm to m
    float spacingSq = spacingM * spacingM;

    inuse = VectorXi::Zero(np);

    // Greedy selection: iterate through vertices and select if far enough
    // from all previously selected vertices
    std::vector<int> selected;
    selected.reserve(static_cast<std::size_t>(np / 10));

    for (int i = 0; i < np; ++i) {
        bool tooClose = false;
        for (std::size_t j = 0; j < selected.size(); ++j) {
            float dist = (surfVerts.row(i) - surfVerts.row(selected[j])).squaredNorm();
            if (dist < spacingSq) {
                tooClose = true;
                break;
            }
        }
        if (!tooClose) {
            selected.push_back(i);
            inuse(i) = 1;
        }
    }

    const auto nuse = static_cast<int>(selected.size());
    vertno = make_indices<VertexIndex>(selected);

    return nuse;
}

//=============================================================================================================
/**
 * @brief Build a SourceSpaceHemisphere from a FreeSurfer surface with vertex selection.
 *
 * @param[in]  surf     The FreeSurfer surface.
 * @param[in]  inuse    Binary vector indicating selected vertices.
 * @param[in]  vertno   Indices of selected vertices.
 * @param[in]  hemiId   Hemisphere ID (FIFFV_MNE_SURF_LEFT_HEMI or FIFFV_MNE_SURF_RIGHT_HEMI).
 * @return The constructed SourceSpaceHemisphere.
 */
static SourceSpaceHemisphere buildHemisphere(const FreeSurferSurface& surf,
                                             const VectorXi& inuse,
                                             const std::vector<VertexIndex>& vertno,
                                             int hemiId)
{
    SourceSpaceHemisphere hemi;

    hemi.id = hemiId;
    hemi.np = static_cast<int>(surf.rr().rows());
    hemi.ntri = static_cast<int>(surf.tris().rows());
    hemi.coord_frame = FIFFV_COORD_MRI;
    hemi.type = 1; // Surface type

    // Copy vertex positions and normals
    hemi.rr = surf.rr();
    hemi.nn = surf.nn();
    hemi.itris = surf.tris();

    // Selection info
    hemi.nuse = static_cast<int>(vertno.size());
    hemi.inuse = inuse;
    hemi.vertno = vertno;

    // Build use_tris (triangles that use only selected vertices)
    std::vector<int> useTrisIdx;
    for (int t = 0; t < hemi.ntri; ++t) {
        if (inuse(hemi.itris(t, 0)) &&
            inuse(hemi.itris(t, 1)) &&
            inuse(hemi.itris(t, 2))) {
            useTrisIdx.push_back(t);
        }
    }
    hemi.nuse_tri = static_cast<int>(useTrisIdx.size());
    hemi.use_itris.resize(hemi.nuse_tri, 3);
    for (int i = 0; i < hemi.nuse_tri; ++i) {
        hemi.use_itris.row(i) = hemi.itris.row(useTrisIdx[static_cast<std::size_t>(i)]);
    }

    // Add geometry information (normals, triangle centers, etc.)
    hemi.add_geometry_info();

    return hemi;
}

//=============================================================================================================
// MAIN
//=============================================================================================================

/**
 * The function main marks the entry point of the mne_make_source_space application.
 * This is a port of the original MNE-C mne_make_source_space by Matti Hamalainen.
 *
 * It reads FreeSurfer surface files for left and right hemispheres, subsamples
 * them using icosahedron-based or spacing-based decimation, and writes the
 * resulting source space to a FIFF file.
 *
 * @param[in] argc  (argument count)
 * @param[in] argv  (argument vector)
 * @return exit code (0 on success).
 */
int main(int argc, char* argv[])
{
    //=========================================================================================================
    // Command line parser
    //=========================================================================================================

    CommandLineParser parser(
        "Create cortical source spaces from FreeSurfer surfaces.\n"
        "Port of the original MNE-C mne_make_source_space by Matti Hamalainen.\n\n"
        "Reads FreeSurfer surface meshes for left and right hemispheres,\n"
        "uses lh.sphere and rh.sphere for --ico or --oct,\n"
        "and writes the resulting source space to a FIFF file.\n\n"
        "Requires --surf and a decimation method (--ico, --oct, --spacing, or --all).\n"
        "Subject defaults to $SUBJECT environment variable if --subject is not given.");
    parser.add_help_option();
    parser.add_version_option();

    // --subject: Subject name
    parser.add_option({{"subject"}, "Name of the FreeSurfer subject.", "name", ""});

    // --subjects_dir: Subjects directory (default: $SUBJECTS_DIR)
    parser.add_option({{"subjects_dir"}, "FreeSurfer subjects directory (default: $SUBJECTS_DIR).", "dir", "", CommandLineValueInfo::input_file()});

    // --surf: FreeSurferSurface name(s) (required, matching SVN MNE-C)
    parser.add_option({{"surf"},
                       "FreeSurfer surface name (e.g., white or pial).",
                       "name",
                       ""});

    // --ico: Icosahedron subdivision grade
    parser.add_option({{"ico"},
                       "Icosahedron subdivision grade for downsampling (1-7).\n"
                       "Grade 1 = 42 vertices, 2 = 162, 3 = 642, 4 = 2562, 5 = 10242, 6 = 40962, 7 = 163842.",
                       "grade",
                       "",
                       CommandLineValueInfo::integer(1, 7)});

    // --oct: Octahedron subdivision grade
    parser.add_option({{"oct"}, "Octahedron subdivision grade (1-7).", "grade", "", CommandLineValueInfo::integer(1, 7)});

    // --spacing: Approximate spacing in mm
    parser.add_option({{"spacing"}, "Minimum Euclidean separation in mm (greedy, in mesh vertex order).", "dist", "", CommandLineValueInfo::number(0)});

    // --all: Use all surface vertices
    parser.add_option({{"all"}, "Use all surface vertices (no decimation).", "", ""});

    // --src: Output file name
    parser.add_option({{"src"}, "Output source space file (default: <subject>-<selection>-src.fif).", "file", "", CommandLineValueInfo::output_file()});

    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"subject", JSONObject{{"type", "string"}}},
                                                  {"surface", JSONObject{{"type", "string"}}},
                                                  {"selection", JSONObject{{"type", "string"}}},
                                                  {"fiff_coord_frame", JSONObject{{"type", "integer"}}},
                                                  {"left_sources", JSONObject{{"type", "integer"}}},
                                                  {"right_sources", JSONObject{{"type", "integer"}}},
                                                  {"left_triangles", JSONObject{{"type", "integer"}}},
                                                  {"right_triangles", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "subject", "surface", "selection", "fiff_coord_frame", "left_sources", "right_sources", "left_triangles", "right_triangles"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_make_source_space", PROGRAM_VERSION);

    //=========================================================================================================
    // Validate arguments
    //=========================================================================================================

    const auto envValue = [](const char* name) {
        const char* value = std::getenv(name);
        return std::string(value ? value : "");
    };

    if (!parser.is_set("subject")) {
        // Fall back to $SUBJECT environment variable (matching SVN MNE-C)
        const std::string envSubject = envValue("SUBJECT");
        if (envSubject.empty()) {
            return parser.fail("usage", "Error: --subject option is required (or set $SUBJECT).");
        }
        Log::info("Using subject from $SUBJECT: {}", envSubject);
    }

    const std::string subject = parser.is_set("subject") ? parser.value("subject")
                                                         : envValue("SUBJECT");
    std::string subjectsDir;
    if (parser.is_set("subjects_dir")) {
        subjectsDir = parser.value("subjects_dir");
    } else {
        subjectsDir = envValue("SUBJECTS_DIR");
        if (subjectsDir.empty()) {
            return parser.fail("usage", "Error: SUBJECTS_DIR not set. Use --subjects_dir.");
        }
    }

    // --surf is required (matching SVN MNE-C)
    if (!parser.is_set("surf")) {
        return parser.fail("usage", "Error: --surf option is required.");
    }
    const std::string surfName = parser.value("surf");

    const int choices = parser.is_set("all") + parser.is_set("spacing") + parser.is_set("ico") + parser.is_set("oct");
    if (choices != 1) {
        return parser.fail("usage", "Choose exactly one of --ico, --oct, --spacing or --all.");
    }

    SourceSpaces spaces;
    std::string tag;
    if (parser.is_set("spacing")) {
        const auto value = to_double(parser.value("spacing"));
        if (!value || !std::isfinite(*value) || *value <= 0 || *value > std::numeric_limits<float>::max()) {
            return parser.fail("usage", "Error: --spacing must be a positive number.");
        }
        const float spacing = static_cast<float>(*value);
        if (spacing / 1000.0f == 0) {
            return parser.fail("usage", "--spacing is too small to represent in meters.");
        }
        tag = std::format("spacing-{}", spacing);
        for (const std::string& hemi : StringList{"lh", "rh"}) {
            const std::string surfPath = std::format("{}/{}/surf/{}.{}", subjectsDir, subject, hemi, surfName);
            FreeSurferSurface surf;
            if (!FreeSurferSurface::read(path_from_utf8(surfPath), surf) || !surf.rr().allFinite()) {
                return parser.fail("format", std::format("Could not read finite surface coordinates from {}", surfPath));
            }
            VectorXi inuse;
            std::vector<VertexIndex> vertno;
            if (selectVerticesSpacing(surf.rr(), spacing, inuse, vertno) == 0) {
                return parser.fail("format", std::format("No vertices selected for {}", hemi));
            }
            spaces.append(buildHemisphere(surf, inuse, vertno, hemi == "lh" ? FIFFV_MNE_SURF_LEFT_HEMI : FIFFV_MNE_SURF_RIGHT_HEMI));
        }
    } else {
        // Match MNE-Python: select vertices on each hemisphere's sphere, then take
        // their locations and normals from the requested cortical surface.
        SourceSpaceSetup setup;
        setup.surface = surfName;
        setup.patch_info = false;
        if (parser.is_set("all")) {
            setup.spacing.kind = SourceSpacing::Kind::All;
            tag = "all";
        } else {
            const std::string method = parser.is_set("oct") ? "oct" : "ico";
            const int grade = to_int(parser.value(method)).value_or(0);
            if (grade < 1 || grade > 7) {
                return parser.fail("usage", "Error: --ico/--oct grade should be between 1 and 7.");
            }
            setup.spacing.kind = method == "oct" ? SourceSpacing::Kind::Oct : SourceSpacing::Kind::Ico;
            setup.spacing.grade = grade;
            tag = std::format("{}-{}", method, grade);
        }
        auto result = setup_source_space(path_from_utf8(subjectsDir), subject, setup);
        if (!result) {
            return parser.fail(result.error());
        }
        spaces = std::move(*result);
        const int expected = setup.spacing.sources_per_hemisphere();
        for (int h = 0; h < spaces.size(); ++h) {
            if (spaces[h].nuse <= 0 || (expected && spaces[h].nuse != expected)) {
                return parser.fail("format", "Incomplete source selection. Check the cortical surface and sphere geometry.");
            }
        }
    }

    const std::string srcName = parser.is_set("src") ? parser.value("src")
                                                     : std::format("{}/{}/bem/{}-{}-src.fif", subjectsDir, subject, subject, tag);

    //=========================================================================================================
    // Write source space
    //=========================================================================================================

    Log::info("\n========================================");
    Log::info("Writing source space to {}...", srcName);

    // Ensure output directory exists
    const std::filesystem::path srcPath = path_from_utf8(srcName);
    std::error_code ec;
    if (srcPath.has_parent_path())
        std::filesystem::create_directories(srcPath.parent_path(), ec);

    auto pStream = FIFFStream::start_file(srcPath);
    if (!pStream) {
        return parser.fail("io", std::format("Error: Could not open output file {}", srcName));
    }
    pStream->start_block(FIFFB_MNE);
    spaces.write_to_stream(*pStream);
    pStream->end_block(FIFFB_MNE);
    pStream->end_file();

    // Summary
    Log::info("\nSource space created successfully:");
    for (int h = 0; h < spaces.size(); ++h) {
        if (spaces[h].nuse_tri > 0) {
            Log::info("  {} hemisphere: {} of {} vertices selected, {} use triangles", h == 0 ? "Left" : "Right", spaces[h].nuse, spaces[h].np, spaces[h].nuse_tri);
        } else {
            Log::info("  {} hemisphere: {} of {} vertices selected", h == 0 ? "Left" : "Right", spaces[h].nuse, spaces[h].np);
        }
    }
    Log::info("\nOutput: {}", srcName);
    Log::info("\nYou can now use mne_forward_solution to compute forward solutions");
    Log::info("using this source space.\n");

    parser.print_result(JSONObject{{"file", srcName},
                                   {"subject", subject},
                                   {"surface", surfName},
                                   {"selection", tag},
                                   {"fiff_coord_frame", spaces[0].coord_frame},
                                   {"left_sources", spaces[0].nuse},
                                   {"right_sources", spaces[1].nuse},
                                   {"left_triangles", spaces[0].nuse_tri},
                                   {"right_triangles", spaces[1].nuse_tri}});
    return 0;
}
