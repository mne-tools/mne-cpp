//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_client.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanClient: a client of the MNE Scan acquisition service, for the window and for tests (D37).
 *
 * The window of MNE Scan does not acquire: it finds the acquisition service (`mne_scan --headless --control`) by its
 * instance file, or starts one, connects to its control channel with the token, calls its commands, subscribes to its
 * notifications and attaches to its display rings in shared memory. Closing the window leaves the service running.
 *
 * @code
 * auto client = mne::ScanClient::connect_or_start({.name = "mne_scan window"}).value();
 * client->call("setup.load", {{"file", "auditory.mna"}});
 * client->call("scan.start");
 * auto ring = client->attach_stream("raw_view").value();   // reads the live traces without copying them over TCP
 * @endcode
 */

#ifndef MNE_SCAN_CLIENT_H
#define MNE_SCAN_CLIENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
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
 * @brief Client of the MNE Scan service: find or start it, call, subscribe, attach to live streams.
 *
 * @since 3.0.0
 */
class ScanClient
{
public:
    /** @brief Who the client is and how long it waits. */
    struct Options
    {
        std::string name{"mne_scan client"};                  /**< What the client calls itself. */
        ControlClientKind kind = ControlClientKind::Operator; /**< Operator (the window) or agent. */
        std::chrono::milliseconds timeout{5000};              /**< Longest wait for the connection and the hello. */
    };

    /** @return The running MNE Scan services, newest first (find_instances("mne_scan")). */
    [[nodiscard]] static std::vector<ApplicationInstance> find_services();

    //=========================================================================================================
    /**
     * Connects to a service.
     *
     * @param[in] instance   The service, from find_services().
     * @param[in] options    Name, kind and timeout.
     *
     * @return The client, or the error of ControlClient::connect().
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ScanClient>> connect(const ApplicationInstance& instance, const Options& options);

    //=========================================================================================================
    /**
     * Connects to the newest running service, or starts one (`<executable> --headless --control <arguments>`) and
     * waits for its instance file.
     *
     * @param[in] options      Name, kind and timeout.
     * @param[in] executable   The mne_scan executable; empty for the one next to this program.
     * @param[in] arguments    Further arguments of a started service, e.g. {"--output", "/data"}.
     * @param[in] wait         Longest wait for a started service's instance file.
     *
     * @return The client, or Source (the service cannot be started or does not answer in time).
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ScanClient>> connect_or_start(const Options& options, const std::filesystem::path& executable = {},
                                                                                      const std::vector<std::string>& arguments = {},
                                                                                      std::chrono::milliseconds wait = std::chrono::seconds(30));

    //=========================================================================================================
    /**
     * Calls a command of the service.
     *
     * @param[in] method    A command id, e.g. "scan.start".
     * @param[in] params    Its parameters.
     * @param[in] timeout   Longest wait for the result.
     *
     * @return The result, or the service's structured error.
     */
    [[nodiscard]] CommandOutcome call(std::string_view method, const JSONObject& params = {}, std::chrono::milliseconds timeout = std::chrono::seconds(30));

    /** @param[in] topics   Notifications, e.g. {"observe.status", "events.appended", "registry.changed"}. @return As ControlClient::subscribe(). */
    [[nodiscard]] CommandOutcome subscribe(const std::vector<std::string>& topics);

    /** @param[in] handler   Receives the notifications, on the client's reader thread. */
    void set_notification_handler(ControlClient::NotificationHandler handler);

    //=========================================================================================================
    /**
     * Attaches to the display ring of a node of the service's setup, in shared memory; the client reads frames
     * with DisplayRing::read() and writes only the ring's read position.
     *
     * @param[in] node   Id of a display_output node (stream.list).
     *
     * @return The ring, or UnknownData (no such stream) or the error of SharedDisplayMemory::attach().
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<DisplayRing>> attach_stream(std::string_view node);

    /** @return The service this client is connected to. */
    [[nodiscard]] const ApplicationInstance& instance() const noexcept;

    /** @return The control connection. */
    [[nodiscard]] ControlClient& channel() noexcept;

private:
    ScanClient(ApplicationInstance instance, std::unique_ptr<ControlClient> channel);

    ApplicationInstance m_instance;
    std::unique_ptr<ControlClient> m_channel;
};

//=============================================================================================================
/**
 * @return The mne_scan executable that runs the service, next to this program: mne_scan(.exe) in its directory, on
 *         macOS also the executable of the app bundle mne_scan.app there, or this program's own bundle.
 *
 * @since 3.0.0
 */
std::filesystem::path scan_service_executable();

} // namespace mne

#endif // MNE_SCAN_CLIENT_H
