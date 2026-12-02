//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The renderers of mne_screenshot_regression: FreeSurfer surfaces offscreen in the brain view
 *           (brain_render_qt.cpp, or brain_render_unavailable.cpp where the build has none) or on the CPU
 *           (brain_render_software.cpp).
 */

#ifndef MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H
#define MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
/**
 * The white surface of one hemisphere and its aparc annotation, each if it could be read.
 */
struct HemisphereSurface
{
    std::string hemi;                                    /**< "lh" or "rh". */
    std::optional<mne::FreeSurferSurface> surface;       /**< The white surface, if it could be read. */
    std::optional<mne::FreeSurferAnnotation> annotation; /**< The aparc annotation. */
};

//=============================================================================================================
/**
 * Renders @p surfaces offscreen in the brain view of mne_viz_qt and writes the image as a PNG file. Creates the
 * QApplication itself, so the caller needs no Qt. In a build without mne_viz_qt it renders nothing and says so.
 *
 * @param[in] argc       Argument count of main(); QApplication keeps a reference to it.
 * @param[in] argv       Arguments of main().
 * @param[in] subject    Subject name, the key of the surfaces in the brain view.
 * @param[in] surfaces   The surfaces to show.
 * @param[in] out        Output PNG file.
 * @param[in] width      Render width in pixels.
 * @param[in] height     Render height in pixels.
 *
 * @return An empty string when the image was written, otherwise why not.
 */
std::string renderBrainScreenshot(int& argc,
                                  char** argv,
                                  const std::string& subject,
                                  const std::vector<HemisphereSurface>& surfaces,
                                  const std::filesystem::path& out,
                                  int width,
                                  int height);

//=============================================================================================================
/**
 * Renders @p surfaces on the CPU with mne::viz::BrainSnapshot, without a toolkit, window system or GPU, and writes
 * the image as a PNG file. The scene is the one of the brain view: the white surfaces, lit, on a black background,
 * the camera fitted to them; the surfaces show their aparc annotation colours where an annotation was read.
 *
 * @param[in] surfaces   The surfaces to show.
 * @param[in] out        Output PNG file.
 * @param[in] width      Image width in pixels.
 * @param[in] height     Image height in pixels.
 *
 * @return An empty string when the image was written, otherwise why not.
 *
 * @since 3.0.0
 */
std::string renderBrainSoftware(const std::vector<HemisphereSurface>& surfaces, const std::filesystem::path& out, int width, int height);

#endif // MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H
