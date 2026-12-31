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
 * @brief    Morph label files between subjects using sphere-registered surfaces.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>
#include <format>
#include <fstream>
#include <set>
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

// Map one selected source vertex at a time, keeping the index in the destination mesh.
static int nearest_label_vertex(const MatrixX3f& source, int vertex, const MatrixX3f& destination)
{
    Eigen::Index nearest = 0;
    (destination.rowwise() - source.row(vertex)).rowwise().squaredNorm().minCoeff(&nearest);
    return static_cast<int>(nearest);
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    const char* subjectsDirEnv = std::getenv("SUBJECTS_DIR");

    CommandLineParser parser("Morph label files between subjects using sphere registration.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"from"}, "Source subject name.", "subject", {}});
    parser.add_option({{"to"}, "Destination subject name.", "subject", {}});
    parser.add_option({{"subjects_dir"}, "Subjects directory.", "dir", subjectsDirEnv ? subjectsDirEnv : "", CommandLineValueInfo::input_file()});
    parser.add_option({{"hemi"}, "Hemisphere: lh or rh.", "hemi", {}});
    parser.add_option({{"label"}, "Input label file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output morphed label file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"from", JSONObject{{"type", "string"}}},
                                                  {"to", JSONObject{{"type", "string"}}},
                                                  {"hemisphere", JSONObject{{"type", "string"}}},
                                                  {"input_vertices", JSONObject{{"type", "integer"}}},
                                                  {"output_vertices", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "from", "to", "hemisphere", "input_vertices", "output_vertices"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_morph_labels", PROGRAM_VERSION);

    const std::string fromSubject = parser.value("from");
    const std::string toSubject = parser.value("to");
    const std::string subjectsDir = parser.value("subjects_dir");
    const std::string hemi = parser.value("hemi");
    const std::string labelFile = parser.value("label");
    const std::string outFile = parser.value("out");

    if (fromSubject.empty() || toSubject.empty()) {
        return parser.fail("usage", "--from and --to are required.");
    }
    if (hemi.empty()) {
        return parser.fail("usage", "--hemi is required.");
    }
    if (hemi != "lh" && hemi != "rh") {
        return parser.fail("usage", "--hemi must be lh or rh.");
    }
    if (labelFile.empty()) {
        return parser.fail("usage", "--label is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }
    if (subjectsDir.empty()) {
        return parser.fail("usage", "$SUBJECTS_DIR not set.");
    }

    // Load sphere-registered surfaces
    const std::string srcSpherePath = std::format("{}/{}/surf/{}.sphere.reg", subjectsDir, fromSubject, hemi);
    const std::string dstSpherePath = std::format("{}/{}/surf/{}.sphere.reg", subjectsDir, toSubject, hemi);
    const std::string dstWhitePath = std::format("{}/{}/surf/{}.white", subjectsDir, toSubject, hemi);

    FreeSurferSurface srcSphere, dstSphere, dstWhite;
    if (!FreeSurferSurface::read(path_from_utf8(srcSpherePath), srcSphere)) {
        return parser.fail("format", std::format("Cannot read source sphere: {}", srcSpherePath));
    }
    if (!FreeSurferSurface::read(path_from_utf8(dstSpherePath), dstSphere)) {
        return parser.fail("format", std::format("Cannot read dest sphere: {}", dstSpherePath));
    }
    if (!FreeSurferSurface::read(path_from_utf8(dstWhitePath), dstWhite)) {
        return parser.fail("format", std::format("Cannot read dest white surface: {}", dstWhitePath));
    }

    if (srcSphere.rr().rows() == 0 || dstSphere.rr().rows() == 0 || dstSphere.rr().rows() != dstWhite.rr().rows() || !srcSphere.rr().allFinite() || !dstSphere.rr().allFinite() || !dstWhite.rr().allFinite()) {
        return parser.fail("format", "Check sphere and white surface coordinates and matching destination vertex counts.");
    }
    Log::info("Source sphere: {} vertices", static_cast<int>(srcSphere.rr().rows()));
    Log::info("Dest sphere:   {} vertices", static_cast<int>(dstSphere.rr().rows()));

    // Read input label
    Label label;
    if (!Label::read(path_from_utf8(labelFile), label)) {
        return parser.fail("format", std::format("Cannot read label: {}", labelFile));
    }
    Log::info("Input label: {} vertices", static_cast<int>(label.vertices.size()));

    if (label.vertices.size() == 0) {
        return parser.fail("format", "The input label is empty.");
    }

    // Map only the vertices in the label. Never discard an out-of-range vertex silently.
    std::set<int> morphedSet;
    for (int i = 0; i < label.vertices.size(); ++i) {
        const int vertex = label.vertices(i);
        if (vertex < 0 || vertex >= srcSphere.rr().rows()) {
            return parser.fail("format", std::format("Label vertex {} is outside the source sphere.", vertex));
        }
        morphedSet.insert(nearest_label_vertex(srcSphere.rr(), vertex, dstSphere.rr()));
    }

    // Write morphed label
    std::ofstream out(path_from_utf8(outFile));
    if (!out) {
        return parser.fail("io", std::format("Cannot write: {}", outFile));
    }
    out << "#Morphed from " << fromSubject << " to " << toSubject << "\n";
    out << morphedSet.size() << "\n";
    // Label files hold the positions in millimetres; FreeSurferSurface holds them in meters
    for (int v : morphedSet) {
        const Vector3f posMm = 1000.0f * dstWhite.rr().row(v).transpose();
        out << std::format("{}  {:8.4f}  {:8.4f}  {:8.4f}  {:10.6f}\n",
                           v,
                           mne::tie_away_from_zero(posMm(0), 4), mne::tie_away_from_zero(posMm(1), 4), mne::tie_away_from_zero(posMm(2), 4),
                           0.0);
    }
    out.close();
    if (!out) {
        return parser.fail("io", std::format("Cannot write: {}", outFile));
    }

    Log::info("Morphed label: {} vertices -> {}", static_cast<int>(morphedSet.size()), outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"from", fromSubject},
                                   {"to", toSubject},
                                   {"hemisphere", hemi},
                                   {"input_vertices", static_cast<int>(label.vertices.size())},
                                   {"output_vertices", static_cast<int>(morphedSet.size())}});
    return 0;
}
