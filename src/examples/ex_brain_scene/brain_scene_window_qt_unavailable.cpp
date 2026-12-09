//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_qt_unavailable.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt window of the example where mne_viz_qt is not built.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::unique_ptr<mne::viz::WorkbenchHost> make_qt_window_host(const mne::viz::WorkbenchHostOptions& /*options*/)
{
    std::fputs("the example window was built without mne_viz_qt\n", stderr);
    return nullptr;
}
