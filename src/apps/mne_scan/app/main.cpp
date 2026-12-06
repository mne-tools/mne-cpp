//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_scan 3.0: chooses the host. --headless runs the acquisition service; otherwise the window opens in Qt
 *           (mne_scan_sdl is the SDL host of the same window).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "headless.h"
#ifdef MNE_SCAN_QT
#include "qt_host.h"
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <span>
#include <string_view>

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    for (const char* arg : args.subspan(1)) {
        const std::string_view option(arg);
        if (option == "--headless" || option == "--version" || option == "-v") {
            return mne::run_headless(argc, argv);
        }
    }
#ifdef MNE_SCAN_QT
    return mne::run_qt_window(argc, argv);
#else
    for (const char* arg : args.subspan(1)) {
        const std::string_view option(arg);
        if (option == "--help" || option == "-h") {
            return mne::run_headless(argc, argv);
        }
    }
    // Built without Qt: the window has the SDL host
    std::fputs("mne_scan: built without Qt; open the window with mne_scan_sdl, or run the acquisition service with\n"
               "  mne_scan --headless [<setup.mna>] [--control] ...   (mne_scan --help lists the options)\n",
               stderr);
    return mne::ScanExitUsage;
#endif
}
