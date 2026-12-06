//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_client.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of ScanClient.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_client.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <system_error>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kApplication = "mne_scan";

} // namespace

//=============================================================================================================

std::filesystem::path mne::scan_service_executable()
{
#if defined(_WIN32)
    return executable_dir() / "mne_scan.exe";
#else
    const std::filesystem::path dir = executable_dir();
#if defined(__APPLE__)
    // The window host is the app bundle mne_scan.app; mne_scan_sdl and the tests sit beside it
    std::error_code error;
    const std::filesystem::path bundled = dir / "mne_scan.app" / "Contents" / "MacOS" / "mne_scan";
    if (std::filesystem::exists(bundled, error)) {
        return bundled;
    }
#endif
    return dir / "mne_scan";
#endif
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanClient::ScanClient(ApplicationInstance instance, std::unique_ptr<ControlClient> channel)
: m_instance(std::move(instance))
, m_channel(std::move(channel))
{
}

//=============================================================================================================

std::vector<ApplicationInstance> ScanClient::find_services()
{
    return find_instances(kApplication);
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ScanClient>> ScanClient::connect(const ApplicationInstance& instance, const Options& options)
{
    auto channel = ControlClient::connect(instance, options.name, options.kind, options.timeout);
    if (!channel) {
        return std::unexpected(channel.error());
    }
    return std::unique_ptr<ScanClient>(new ScanClient(instance, std::move(*channel))); // NOLINT(cppcoreguidelines-owning-memory): private constructor
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ScanClient>> ScanClient::connect_or_start(const Options& options, const std::filesystem::path& executable,
                                                                         const std::vector<std::string>& arguments, std::chrono::milliseconds wait)
{
    for (const ApplicationInstance& running : find_services()) {
        if (auto client = connect(running, options)) {
            return client;
        }
    }
    std::vector<std::string> args{"--headless", "--control"};
    args.insert(args.end(), arguments.begin(), arguments.end());
    const std::filesystem::path logs = user_settings_dir() / "logs";
    std::error_code error;
    std::filesystem::create_directories(logs, error);
    auto pid = start_detached_process(executable.empty() ? scan_service_executable() : executable, args, error ? std::filesystem::path() : logs / "mne_scan_service.log");
    if (!pid) {
        return engine_error(EngineErrorCode::Source, std::format("cannot start the MNE Scan service: {}", pid.error().what()));
    }
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (std::chrono::steady_clock::now() < deadline) {
        for (const ApplicationInstance& running : find_services()) {
            if (running.pid == *pid) {
                return connect(running, options);
            }
        }
        if (!process_running(*pid)) {
            return engine_error(EngineErrorCode::Source, std::format("the MNE Scan service (process {}) ended before it opened its control channel", *pid));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return engine_error(EngineErrorCode::Source, std::format("the MNE Scan service (process {}) wrote no instance file within {} ms", *pid, wait.count()));
}

//=============================================================================================================

CommandOutcome ScanClient::call(std::string_view method, const JSONObject& params, std::chrono::milliseconds timeout)
{
    return m_channel->call(method, params, timeout);
}

//=============================================================================================================

CommandOutcome ScanClient::subscribe(const std::vector<std::string>& topics)
{
    return m_channel->subscribe(topics);
}

//=============================================================================================================

void ScanClient::set_notification_handler(ControlClient::NotificationHandler handler)
{
    m_channel->set_notification_handler(std::move(handler));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<DisplayRing>> ScanClient::attach_stream(std::string_view node)
{
    const CommandOutcome listed = call("stream.list");
    if (!listed) {
        return engine_error(EngineErrorCode::Failed, std::format("stream.list failed: {}", listed.error().message));
    }
    for (const JSONValue& stream : listed->to_object()["streams"].to_array()) {
        if (stream["node"].to_string() != node) {
            continue;
        }
        if (!stream["shared"].to_bool(false)) {
            return engine_error(EngineErrorCode::UnknownData, std::format("the stream '{}' is not in shared memory", node));
        }
        auto memory = SharedDisplayMemory::attach(stream["segment"].to_string());
        if (!memory) {
            return std::unexpected(memory.error());
        }
        return DisplayRing::attach(std::move(*memory));
    }
    return engine_error(EngineErrorCode::UnknownData, std::format("the service has no stream '{}'; stream.list lists them", node));
}

//=============================================================================================================

const ApplicationInstance& ScanClient::instance() const noexcept
{
    return m_instance;
}

//=============================================================================================================

ControlClient& ScanClient::channel() noexcept
{
    return *m_channel;
}
