//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     mne_rt_server.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>
 * @since    0.1.0
 * @date     July, 2012
 * @brief     Declaration of the MNERTServer Class.
 */

#ifndef MNE_RT_SERVER_H
#define MNE_RT_SERVER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "connectormanager.h"
#include "commandserver.h"
#include "fiffstreamserver.h"
#include <mne/io/fiff/fiff_stream.h>

#include <rtserver_connector/command_manager.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE RTSERVER
//=============================================================================================================

namespace RTSERVER
{

//=============================================================================================================
/**
 * @brief mne_rt_server: the command port, the FIFF data port and the connectors.
 */
class MNERTServer
{
public:
    //=========================================================================================================
    /**
     * Sets up the commands and the connectors.
     *
     * @param[in] simFile    The file the FIFF simulator replays; empty for the one of its configuration (@since 3.0.0).
     */
    explicit MNERTServer(const std::string& simFile = {});

    MNERTServer(const MNERTServer&) = delete;
    MNERTServer& operator=(const MNERTServer&) = delete;

    //=========================================================================================================
    /**
     * Disconnects all clients and stops the connectors.
     */
    ~MNERTServer();

    //=========================================================================================================
    /**
     * @return The command manager of the server.
     */
    inline RTSERVER::CommandManager& getCommandManager();

    //=========================================================================================================
    /**
     * Inserts the commands of the server.
     */
    void init();

    //=========================================================================================================
    /**
     * Starts the command server and, on the next port, the FIFF data server, as clients expect them.
     *
     * @param[in] port   The command port; 0 for any free pair of consecutive ports.
     *
     * @return True if both servers listen.
     *
     * @since 3.0.0
     */
    bool listen(std::uint16_t port);

    //=========================================================================================================
    /**
     * Blocks until a client sends the "close" command.
     */
    void waitForClose();

private:
    void comClose();
    void comHelp(const RTSERVER::Command& p_command);

    RTSERVER::CommandManager m_commandManager; /**< The command manager of the mne_rt_server. */
    FiffStreamServer m_fiffStreamServer;       /**< Fiff stream server. */
    CommandServer m_commandServer;             /**< Command server. */
    ConnectorManager m_connectorManager;       /**< Connector manager. */

    std::mutex m_closeMutex;                  /**< Guards m_bClose. */
    std::condition_variable m_closeCondition; /**< Signals m_bClose. */
    bool m_bClose = false;                    /**< True once "close" was received. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline RTSERVER::CommandManager& MNERTServer::getCommandManager()
{
    return m_commandManager;
}

} // NAMESPACE

#endif // MNE_RT_SERVER_H
