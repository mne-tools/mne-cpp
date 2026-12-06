//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_service_link.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanServiceLink: connecting and calling on a worker thread, results and notifications queued.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_service_link.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanServiceLink::ScanServiceLink(Options options)
: m_options(std::move(options))
{
}

//=============================================================================================================

ScanServiceLink::~ScanServiceLink()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (m_client) {
        m_client->set_notification_handler({});
        m_client->channel().close();
    }
}

//=============================================================================================================

void ScanServiceLink::start()
{
    {
        const std::lock_guard lock(m_mutex);
        if (m_state != State::Idle && m_state != State::Failed) {
            return;
        }
        m_state = State::Connecting;
        m_error.clear();
    }
    if (m_worker.joinable()) {
        {
            const std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_worker.join();
        const std::lock_guard lock(m_mutex);
        m_stop = false;
    }
    m_worker = std::thread([this]() { run(); });
}

//=============================================================================================================

ScanServiceLink::State ScanServiceLink::state() const
{
    const std::lock_guard lock(m_mutex);
    return m_state;
}

//=============================================================================================================

std::string ScanServiceLink::error() const
{
    const std::lock_guard lock(m_mutex);
    return m_error;
}

//=============================================================================================================

std::optional<ApplicationInstance> ScanServiceLink::instance() const
{
    const std::lock_guard lock(m_mutex);
    return m_instance;
}

//=============================================================================================================

void ScanServiceLink::call(std::string method, JSONObject params, Callback callback)
{
    {
        const std::lock_guard lock(m_mutex);
        m_jobs.push_back(Job{std::move(method), std::move(params), std::move(callback)});
    }
    m_wake.notify_all();
}

//=============================================================================================================

CommandOutcome ScanServiceLink::call_now(std::string_view method, const JSONObject& params, std::chrono::milliseconds timeout)
{
    ScanClient* connected = nullptr;
    {
        const std::lock_guard lock(m_mutex);
        if (m_state == State::Connected) {
            connected = m_client.get();
        }
    }
    if (!connected) {
        return std::unexpected(CommandError{"not_connected", "the window is not connected to the acquisition service", "wait for the connection"});
    }
    return connected->call(method, params, timeout);
}

//=============================================================================================================

std::size_t ScanServiceLink::drain(const std::function<void(const Notification&)>& notify)
{
    std::deque<Done> done;
    std::deque<Notification> notifications;
    {
        const std::lock_guard lock(m_mutex);
        done.swap(m_done);
        notifications.swap(m_notifications);
    }
    for (Done& d : done) {
        if (d.callback) {
            d.callback(d.outcome);
        }
    }
    if (notify) {
        for (const Notification& n : notifications) {
            notify(n);
        }
    }
    return done.size() + notifications.size();
}

//=============================================================================================================

std::size_t ScanServiceLink::pending() const
{
    const std::lock_guard lock(m_mutex);
    return m_jobs.size() + m_running;
}

//=============================================================================================================

ScanClient* ScanServiceLink::client()
{
    const std::lock_guard lock(m_mutex);
    return m_state == State::Connected ? m_client.get() : nullptr;
}

//=============================================================================================================

void ScanServiceLink::connect()
{
    ScanClient::Options options;
    options.name = m_options.name;
    options.kind = ControlClientKind::Operator;
    EngineExpected<std::unique_ptr<ScanClient>> client = engine_error(EngineErrorCode::Source, "no service");
    if (m_options.instance) {
        client = ScanClient::connect(*m_options.instance, options);
    } else if (m_options.start_service) {
        client = ScanClient::connect_or_start(options, m_options.executable, m_options.arguments, m_options.wait);
    } else {
        for (const ApplicationInstance& running : ScanClient::find_services()) {
            client = ScanClient::connect(running, options);
            if (client) {
                break;
            }
        }
    }
    if (!client) {
        const std::lock_guard lock(m_mutex);
        m_state = State::Failed;
        m_error = client.error().message;
        return;
    }
    std::unique_ptr<ScanClient> connected = std::move(*client);
    connected->set_notification_handler([this](std::string_view method, const JSONObject& params) {
        const std::lock_guard lock(m_mutex);
        m_notifications.push_back(Notification{std::string(method), params});
    });
    const CommandOutcome subscribed = connected->subscribe({"observe.status", "events.appended", "registry.changed", "control.access"});
    const std::lock_guard lock(m_mutex);
    if (!subscribed) {
        m_state = State::Failed;
        m_error = std::format("the service refused the subscription: {}", subscribed.error().message);
        return;
    }
    m_instance = connected->instance();
    m_client = std::move(connected);
    m_state = State::Connected;
}

//=============================================================================================================

void ScanServiceLink::run()
{
    connect();
    for (;;) {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this]() { return m_stop || !m_jobs.empty(); });
            if (m_stop) {
                return;
            }
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
            ++m_running;
        }
        CommandOutcome outcome = std::unexpected(CommandError{"not_connected", "the window is not connected to the acquisition service", "wait for the connection"});
        ScanClient* connected = nullptr;
        {
            const std::lock_guard lock(m_mutex);
            if (m_state == State::Connected) {
                connected = m_client.get();
            }
        }
        if (connected) {
            outcome = connected->call(job.method, job.params, m_options.call_timeout);
            if (!outcome && outcome.error().code == "disconnected") {
                const std::lock_guard lock(m_mutex);
                m_state = State::Failed;
                m_error = "the connection to the acquisition service was lost";
            }
        }
        const std::lock_guard lock(m_mutex);
        --m_running;
        m_done.push_back(Done{std::move(job.callback), std::move(outcome)});
    }
}
