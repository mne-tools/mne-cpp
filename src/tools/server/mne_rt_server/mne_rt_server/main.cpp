//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Implements the main() application function.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mne_rt_server.h"

#include <mne/base/command_line.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace RTSERVER;

//=============================================================================================================
// MAIN
//=============================================================================================================

/**
 * The function main marks the entry point of the program.
 * By default, main has the storage class extern.
 *
 * @param[in] argc (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return 0 once a client has closed the server, 1 if the arguments are invalid or the ports are taken.
 */
int main(int argc, char* argv[])
{
    // Command Line Parser
    mne::CommandLineParser parser("MNE Rt Server");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"f", "file"}, "File to stream.", "filePath", {}});
    parser.add_option({{"p", "port"}, "Command port; the fiff data port is the next one. 0 picks a free pair.", "port", "4217"});
    parser.process(argc, argv, "mne_rt_server", MNE_CPP_VERSION);

    const std::optional<int> t_iPort = mne::to_int(parser.value("port"));
    if (!t_iPort || *t_iPort < 0 || *t_iPort > 65534) {
        mne::Log::critical("--port needs a port 0..65534, got '{}'", parser.value("port"));
        return 1;
    }

    // The file for mne_rt_server's FiffSimulator, for this run only
    std::string t_sFile;
    if (parser.is_set("file")) {
        t_sFile = parser.value("file");
        std::error_code t_error;
        if (!t_sFile.empty() && std::filesystem::exists(mne::path_from_utf8(t_sFile), t_error)) {
            mne::Log::info("{}", std::format("[MNERtServer::main] Streaming file {}", t_sFile));
        } else {
            mne::Log::warning("[MNERtServer::main] Provided file does not exist. Falling back to default one.");
            t_sFile.clear();
        }
    }

    MNERTServer t_MneRtServer(t_sFile);
    if (!t_MneRtServer.listen(static_cast<std::uint16_t>(*t_iPort))) {
        return 1;
    }
    t_MneRtServer.waitForClose();

    return 0;
}
