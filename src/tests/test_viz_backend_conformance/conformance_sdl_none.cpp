//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     conformance_sdl_none.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    No SDL GPU renderers: this build has no mne_viz_sdl.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "conformance_renderers.h"

//=============================================================================================================

std::vector<ConformanceRenderer> sdl_renderers(std::vector<std::string>& skipped)
{
    skipped.emplace_back("sdl: mne_viz_sdl is not built (BUILD_VIZ_SDL=OFF or no SDL3)");
    return {};
}
