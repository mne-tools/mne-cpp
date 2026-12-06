//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_scan 3.0: --headless runs the acquisition service; otherwise the window opens in the backend chosen
 *           with --backend (qt or sdl; the first one built by default).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "headless.h"
#include "scan_backends.h"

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
    const mne::ScanWindowArguments arguments = mne::parse_scan_window_arguments(argc, argv);
    const int result = mne::run_scan_window(arguments, mne::scan_window_backends());
    if (arguments.help) {
        // The service's options follow the window's
        std::fputs("\n", stdout);
        return mne::run_headless(argc, argv);
    }
    return result;
}
