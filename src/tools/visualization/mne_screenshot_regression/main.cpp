//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     June 2026
 * @brief    Headless screenshot regression tool for the brain view of mne_viz_qt.
 *
 * Loads FreeSurfer surfaces from a subjects directory, renders them offscreen via BrainView::savePng() or on the
 * CPU via mne::viz::BrainSnapshot and optionally compares the result against a golden reference image (pixel RMSE
 * with tolerance).
 *
 * Usage:
 *   mne_screenshot_regression --subjects-dir <path> --subject <name>
 *       --out <output.png> [--ref <golden.png>] [--tolerance <0.0-1.0>]
 *       [--width 1200] [--height 800] [--renderer qt|software]
 *
 * Only the brain view renderer needs Qt (brain_render_qt.cpp); reading the surfaces, the software renderer, the
 * PNG codec (mne::RasterImage) and the comparison do not. A build without mne_viz_qt reports the brain view
 * renderer as unavailable (exit code 1). Exit codes: 0 success, 1 error or a difference beyond the tolerance.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_render.h"
#include <mne/base/command_line.h>
#include <mne/base/log.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/**
 * Root mean square difference of the RGBA channels, normalised to [0, 1]; 1 for images of different sizes. The
 * decoder keeps the colour channels; the screenshots are opaque, so their alpha channels add no difference.
 */
double imageRmse(const RasterImage& a, const RasterImage& b)
{
    if (a.width() != b.width() || a.height() != b.height()) {
        return 1.0;
    }
    const std::span<const std::uint8_t> pA = a.rgb();
    const std::span<const std::uint8_t> pB = b.rgb();
    double sumSq = 0.0;
    for (std::size_t i = 0; i < pA.size(); ++i) {
        const double diff = static_cast<double>(pA[i]) - static_cast<double>(pB[i]);
        sumSq += diff * diff;
    }
    const double n = static_cast<double>(a.width()) * static_cast<double>(a.height()) * 4.0; // RGBA channels
    return std::sqrt(sumSq / n) / 255.0;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Headless screenshot regression for mne_viz_qt");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"s", "subjects-dir"}, "FreeSurfer subjects directory.", "path", ""});
    parser.add_option({{"subject"}, "Subject name (e.g. sample).", "name", "sample"});
    parser.add_option({{"o", "out"}, "Output PNG path.", "path", "screenshot.png"});
    parser.add_option({{"r", "ref"}, "Golden reference PNG for comparison.", "path", ""});
    parser.add_option({{"t", "tolerance"}, "Max RMSE tolerance (0.0–1.0).", "value", "0.01"});
    parser.add_option({{"W", "width"}, "Render width in pixels.", "px", "1200"});
    parser.add_option({{"H", "height"}, "Render height in pixels.", "px", "800"});
    parser.add_option({{"renderer"}, "qt: the brain view of mne_viz_qt (needs a GPU); software: on the CPU (mne_viz).", "name", "qt"});
    parser.process(argc, argv, "mne_screenshot_regression", MNE_CPP_VERSION);

    const std::string subjectsDir = parser.value("subjects-dir");
    const std::string subject = parser.value("subject");
    const std::string outPath = parser.value("out");
    const std::string refPath = parser.value("ref");
    // Text that is no number counts as 0, as before
    const double tolerance = to_double(parser.value("tolerance")).value_or(0.0);
    const int width = to_int(parser.value("width")).value_or(0);
    const int height = to_int(parser.value("height")).value_or(0);
    const std::string renderer = parser.value("renderer");

    if (subjectsDir.empty()) {
        Log::critical("Error: --subjects-dir is required.");
        return 1;
    }
    if (width <= 0 || height <= 0) {
        Log::critical("Error: --width and --height need positive pixel counts.");
        return 1;
    }
    if (renderer != "qt" && renderer != "software") {
        Log::critical("Error: --renderer must be qt or software, not '{}'.", renderer);
        return 1;
    }

    // ── Load FreeSurfer surfaces ────────────────────────────────────────
    std::vector<HemisphereSurface> surfaces;
    bool anyLoaded = false;
    for (const char* hemi : {"lh", "rh"}) {
        HemisphereSurface hemisphere{hemi, std::nullopt, std::nullopt};
        const int hemiIdx = hemisphere.hemi == "lh" ? 0 : 1;
        FreeSurferSurface surf;
        if (FreeSurferSurface::read(subject, hemiIdx, "white", path_from_utf8(subjectsDir), surf)) {
            hemisphere.surface = std::move(surf);
            anyLoaded = true;
        }
        FreeSurferAnnotation annot;
        const std::filesystem::path annotPath = path_from_utf8(subjectsDir) / path_from_utf8(subject) / "label" / (hemisphere.hemi + ".aparc.annot");
        std::error_code error;
        if (std::filesystem::exists(annotPath, error) && FreeSurferAnnotation::read(annotPath, annot)) {
            hemisphere.annotation = std::move(annot);
        }
        surfaces.push_back(std::move(hemisphere));
    }

    if (!anyLoaded) {
        Log::critical("Error: No surfaces found in {}/{}/surf/", subjectsDir, subject);
        return 1;
    }

    // ── Render offscreen ────────────────────────────────────────────────
    Log::info("Surfaces loaded, rendering offscreen with the {} renderer ({}x{})...", renderer, width, height);
    const std::string error = renderer == "software"
        ? renderBrainSoftware(surfaces, path_from_utf8(outPath), width, height)
        : renderBrainScreenshot(argc, argv, subject, surfaces, path_from_utf8(outPath), width, height);
    if (!error.empty()) {
        Log::critical("Error: {}", error);
        return 1;
    }

    Log::info("Saved screenshot: {}", outPath);

    // ── Optional golden comparison ──────────────────────────────────────
    if (!refPath.empty()) {
        const auto ref = RasterImage::load_png(path_from_utf8(refPath));
        if (!ref) {
            Log::critical("Error: cannot load reference image: {}", refPath);
            return 1;
        }

        const auto out = RasterImage::load_png(path_from_utf8(outPath));
        if (!out) {
            Log::critical("Error: cannot load rendered image.");
            return 1;
        }

        const double rmse = imageRmse(*ref, *out);
        Log::info("RMSE: {} (tolerance: {})", rmse, tolerance);

        if (rmse > tolerance) {
            Log::critical("FAIL: RMSE {} exceeds tolerance {}", rmse, tolerance);
            return 1;
        }

        Log::info("PASS: screenshot matches reference within tolerance.");
    }

    return 0;
}
