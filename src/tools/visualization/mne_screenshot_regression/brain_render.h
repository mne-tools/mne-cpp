//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The window of mne_screenshot_regression: renders FreeSurfer surfaces offscreen with the brain view
 *           (brain_render_qt.cpp), or reports that the build has none (brain_render_unavailable.cpp).
 */

#ifndef MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H
#define MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fs/fs_annotation.h>
#include <mne/fs/fs_surface.h>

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
    std::string hemi;                            /**< "lh" or "rh". */
    std::optional<mne::FsSurface> surface;       /**< The white surface, if it could be read. */
    std::optional<mne::FsAnnotation> annotation; /**< The aparc annotation. */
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

#endif // MNE_SCREENSHOT_REGRESSION_BRAIN_RENDER_H
