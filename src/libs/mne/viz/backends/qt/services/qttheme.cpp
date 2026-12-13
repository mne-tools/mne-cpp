//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qttheme.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of register_bundled_fonts().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "qttheme.h"
#include <mne/viz/figures/font_library.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QByteArray>
#include <QFontDatabase>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

void mne::viz::qt::register_bundled_fonts()
{
    static const bool registered = [] {
        for (const std::span<const unsigned char> file : FontLibrary::bundled_files()) {
            QFontDatabase::addApplicationFontFromData(QByteArray::fromRawData(reinterpret_cast<const char*>(file.data()), static_cast<qsizetype>(file.size())));
        }
        return true;
    }();
    static_cast<void>(registered);
}
