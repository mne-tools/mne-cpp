//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     conformance_qt_none.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    No QRhi renderers and no qsb shaders: this build has no mne_viz_qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "conformance_renderers.h"

//=============================================================================================================

std::vector<ConformanceRenderer> qt_renderers(std::vector<std::string>& skipped)
{
    skipped.emplace_back("qrhi: mne_viz_qt is not built (Qt-free build)");
    return {};
}

//=============================================================================================================

std::vector<std::string> compare_shader_resources(std::vector<std::string>& skipped)
{
    skipped.emplace_back("shader resources: the qsb shaders of mne_viz_qt are not built (Qt-free build)");
    return {};
}
