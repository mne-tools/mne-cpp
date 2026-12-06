//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_service_link.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanServiceLink: the window's connection to the MNE Scan acquisition service, without blocking the
 *           user interface.
 *
 * The window never waits for the service: connecting (finding a running service or starting one) and every call run on
 * a worker thread; their results and the service's notifications are queued and handed to the window's thread by
 * drain(), which the window calls once per frame.
 */

#ifndef MNE_SCAN_SERVICE_LINK_H
#define MNE_SCAN_SERVICE_LINK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <scan_client.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The window's link to the acquisition service: connects on a worker thread, calls without blocking, queues
 * results and notifications for the window's thread.
 *
 * @since 3.0.0
 */
class ScanServiceLink
{
public:
    /** @brief Where the service is and how it is started. */
    struct Options
    {
        std::string name{"mne_scan window"};           /**< What the window calls itself on the control channel. */
        std::filesystem::path executable{};            /**< The mne_scan executable; empty for the one next to this program. */
        std::vector<std::string> arguments{};          /**< Further arguments of a started service. */
        std::chrono::milliseconds wait{30000};         /**< Longest wait for a started service. */
        std::optional<ApplicationInstance> instance{}; /**< Attach to this service instead of finding or starting one. */
        bool start_service = true;                     /**< Start a service if none runs. */
        std::chrono::milliseconds call_timeout{30000}; /**< Longest wait for a call's result. */
    };

    /** State of the link. */
    enum class State
    {
        Idle,       /**< start() was not called. */
        Connecting, /**< Finding or starting the service. */
        Connected,  /**< Connected and subscribed. */
        Failed      /**< The service could not be reached or the connection was lost; error() says why. */
    };

    /** Receives the outcome of a call on the window's thread. */
    using Callback = std::function<void(const CommandOutcome& outcome)>;

    /** @brief A notification of the service, e.g. "observe.status" or "events.appended". */
    struct Notification
    {
        std::string method; /**< The notification. */
        JSONObject params;  /**< Its parameters. */
    };

    //=========================================================================================================
    /**
     * Makes an idle link.
     *
     * @param[in] options   Where the service is and how it is started.
     *
     * @since 3.0.0
     */
    explicit ScanServiceLink(Options options);

    //=========================================================================================================
    /**
     * Stops the worker and closes the connection; the service keeps running.
     *
     * @since 3.0.0
     */
    ~ScanServiceLink();

    ScanServiceLink(const ScanServiceLink&) = delete;
    ScanServiceLink& operator=(const ScanServiceLink&) = delete;
    ScanServiceLink(ScanServiceLink&&) = delete;
    ScanServiceLink& operator=(ScanServiceLink&&) = delete;

    //=========================================================================================================
    /**
     * Starts connecting on the worker thread: to Options::instance, to a running service, or to one it starts.
     *
     * @since 3.0.0
     */
    void start();

    //=========================================================================================================
    /**
     * @return The state.
     *
     * @since 3.0.0
     */
    [[nodiscard]] State state() const;

    //=========================================================================================================
    /**
     * @return Why the link failed; empty otherwise.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string error() const;

    //=========================================================================================================
    /**
     * @return The service once connected, e.g. its pid; empty before.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<ApplicationInstance> instance() const;

    //=========================================================================================================
    /**
     * Queues a call; @p callback receives its outcome on the window's thread in drain().
     *
     * @param[in] method     A command id of the service.
     * @param[in] params     Its parameters.
     * @param[in] callback   Receives the outcome; may be empty.
     *
     * @since 3.0.0
     */
    void call(std::string method, JSONObject params = {}, Callback callback = {});

    //=========================================================================================================
    /**
     * Calls and waits, on the calling thread; for tests and for the few calls a window must wait for (closing).
     *
     * @param[in] method    A command id of the service.
     * @param[in] params    Its parameters.
     * @param[in] timeout   Longest wait.
     *
     * @return The outcome, or the error "not_connected".
     *
     * @since 3.0.0
     */
    [[nodiscard]] CommandOutcome call_now(std::string_view method, const JSONObject& params = {}, std::chrono::milliseconds timeout = std::chrono::seconds(30));

    //=========================================================================================================
    /**
     * Hands the finished calls and the notifications to the window's thread: runs the callbacks and gives every
     * notification to @p notify, in the order they arrived.
     *
     * @param[in] notify    Receives the notifications.
     *
     * @return Callbacks run and notifications handed over.
     *
     * @since 3.0.0
     */
    std::size_t drain(const std::function<void(const Notification&)>& notify);

    //=========================================================================================================
    /**
     * @return Calls queued or running.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::size_t pending() const;

    //=========================================================================================================
    /**
     * @return The connected client, e.g. to attach display rings; nullptr before the connection.
     *
     * @since 3.0.0
     */
    [[nodiscard]] ScanClient* client();

private:
    struct Job
    {
        std::string method;
        JSONObject params;
        Callback callback;
    };
    struct Done
    {
        Callback callback;
        CommandOutcome outcome;
    };

    void run();
    void connect();

    Options m_options;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<Job> m_jobs;
    std::deque<Done> m_done;
    std::deque<Notification> m_notifications;
    std::unique_ptr<ScanClient> m_client;
    std::optional<ApplicationInstance> m_instance;
    State m_state = State::Idle;
    std::string m_error;
    std::size_t m_running = 0;
    bool m_stop = false;
    std::thread m_worker;
};

} // namespace mne

#endif // MNE_SCAN_SERVICE_LINK_H
