//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The renderers of mne_screenshot_regression: FreeSurfer surfaces in the brain view
 *           (mne::viz::BrainSceneView, brain_render_view.cpp) or in mne::viz::BrainSnapshot
 *           (brain_render_software.cpp), both on the CPU without a toolkit.
 */

#ifndef MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H
#define MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fs/fs.h>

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
 * Renders @p surfaces offscreen in the brain view (mne::viz::BrainSceneView with a mne::viz::BrainSceneTree, as the
 * applications show them) and writes the image as a PNG file. The view renders on the CPU, so neither a toolkit, a
 * window system nor a GPU is needed.
 *
 * @param[in] subject    Subject name, the key of the surfaces in the scene tree.
 * @param[in] surfaces   The surfaces to show.
 * @param[in] out        Output PNG file.
 * @param[in] width      Render width in pixels.
 * @param[in] height     Render height in pixels.
 *
 * @return An empty string when the image was written, otherwise why not.
 *
 * @since 3.0.0
 */
std::string renderBrainView(const std::string& subject,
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
