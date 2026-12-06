//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_scan 3.0: chooses the host. --headless runs the acquisition service; the window follows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "headless.h"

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
        if (option == "--headless" || option == "--help" || option == "-h" || option == "--version" || option == "-v") {
            return mne::run_headless(argc, argv);
        }
    }
    // The window of MNE Scan 3.0 is a client of the same service and comes with its user interface
    std::fputs("mne_scan: the window of MNE Scan 3.0 is not built yet; run the acquisition service with\n"
               "  mne_scan --headless [<setup.mna>] [--control] ...   (mne_scan --help lists the options)\n"
               "MNE Scan 2.x is mne_scan2.\n",
               stderr);
    return mne::ScanExitUsage;
}
