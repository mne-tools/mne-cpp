//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render_unavailable.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The rendering of mne_screenshot_regression in a build without the brain view of mne_viz_qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_render.h"

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string renderBrainScreenshot(int& /*argc*/,
                                  char** /*argv*/,
                                  const std::string& /*subject*/,
                                  const std::vector<HemisphereSurface>& /*surfaces*/,
                                  const std::filesystem::path& /*out*/,
                                  int /*width*/,
                                  int /*height*/)
{
    return "rendering is unavailable: this build has no brain view (mne_viz_qt).";
}
