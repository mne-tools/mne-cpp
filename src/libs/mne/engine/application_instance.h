//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_instance.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ApplicationInstance and the instance files by which clients find running applications.
 *
 * Discovery (T15.6, D40): every application with an open control channel publishes an instance file
 * instances/\<application\>-\<pid\>.json in the per-user settings folder (user_settings_dir() of mne_base): the
 * application, its version, process id, address, port and token of the control channel, its devices and its setup.
 * A window finds its acquisition service, and the `mne mcp` gateway every running application, by reading these
 * files, so no client configuration holds a port or a token. The file is readable by its owner only; it is removed
 * when the application closes its channel, and find_instances() removes files whose process no longer runs.
 *
 * The token keeps other programs from using a channel by accident; it is not a security boundary against programs of
 * the same user, who can read the file.
 */

#ifndef ENGINE_APPLICATION_INSTANCE_H
#define ENGINE_APPLICATION_INSTANCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A running application with an open control channel, as its instance file describes it.
 *
 * @snippet ex_engine_live/main.cpp engine_live_control_channel
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT ApplicationInstance
{
    std::string application{};                  /**< Executable name, e.g. "mne_scan". */
    std::string version{};                      /**< Its version, e.g. "3.0.0". */
    std::int64_t pid = 0;                       /**< Its process id. */
    std::string host = "127.0.0.1";             /**< Address of the control channel. */
    std::uint16_t port = 0;                     /**< Port of the control channel. */
    std::string token{};                        /**< Token a client presents in control.hello. */
    std::string protocol = "mne-cpp.control/1"; /**< Protocol of the channel. */
    std::vector<std::string> devices{};         /**< Names of the opened devices. */
    std::string setup{};                        /**< Name of the loaded setup; empty if none. */
    std::string started{};                      /**< When the application started, ISO 8601 UTC. */
    std::filesystem::path file{};               /**< The instance file it was read from or written to; not stored in it. */

    /** @return The instance as the JSON of its file. */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json   The JSON of an instance file. @return The instance; missing keys keep their defaults. */
    [[nodiscard]] static ApplicationInstance from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * @return The folder of the instance files: user_settings_dir() / "instances".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::filesystem::path instances_dir();

//=============================================================================================================
/**
 * Writes the instance file instances/\<application\>-\<pid\>.json (atomically: a temporary file renamed), readable and
 * writable by the owner only; creates the folder. Writing again updates it, e.g. when a device opens.
 *
 * @param[in, out] instance   The instance; its application and pid name the file, its file member is set.
 *
 * @return The file, or InvalidParameter (no application or pid) or Failed (it cannot be written).
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<std::filesystem::path> write_instance_file(ApplicationInstance& instance);

//=============================================================================================================
/**
 * @param[in] instance   An instance written with write_instance_file().
 *
 * @return Whether its file was removed.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT bool remove_instance_file(const ApplicationInstance& instance);

//=============================================================================================================
/**
 * Reads the instance files of running applications, newest first; removes files whose process no longer runs and
 * skips files that cannot be read.
 *
 * @param[in] application   Only instances of this application; empty for all.
 *
 * @return The instances.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<ApplicationInstance> find_instances(std::string_view application = {});

} // namespace mne

#endif // ENGINE_APPLICATION_INSTANCE_H
