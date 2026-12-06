//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_instance.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of ApplicationInstance and the instance-file functions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application_instance.h"
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The name of an instance file. */
std::string file_name(const ApplicationInstance& instance)
{
    return std::format("{}-{}.json", instance.application, instance.pid);
}

/** @return The contents of a file; empty if it cannot be read. */
std::string read_text(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject ApplicationInstance::to_json() const
{
    JSONObject json;
    json["application"] = application;
    json["version"] = version;
    json["pid"] = pid;
    json["host"] = host;
    json["port"] = static_cast<std::int64_t>(port);
    json["token"] = token;
    json["protocol"] = protocol;
    json["devices"] = JSONArray::from_string_list(devices);
    json["setup"] = setup;
    json["started"] = started;
    return json;
}

//=============================================================================================================

ApplicationInstance ApplicationInstance::from_json(const JSONObject& json)
{
    ApplicationInstance instance;
    instance.application = json["application"].to_std_string();
    instance.version = json["version"].to_std_string();
    instance.pid = json["pid"].to_integer();
    instance.host = json["host"].to_std_string();
    if (instance.host.empty()) {
        instance.host = "127.0.0.1";
    }
    const std::int64_t port = json["port"].to_integer();
    instance.port = port > 0 && port <= 65535 ? static_cast<std::uint16_t>(port) : 0;
    instance.token = json["token"].to_std_string();
    if (json.contains("protocol")) {
        instance.protocol = json["protocol"].to_std_string();
    }
    instance.devices = json["devices"].to_array().to_string_list();
    instance.setup = json["setup"].to_std_string();
    instance.started = json["started"].to_std_string();
    return instance;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::filesystem::path mne::instances_dir()
{
    return user_settings_dir() / "instances";
}

//=============================================================================================================

EngineExpected<std::filesystem::path> mne::write_instance_file(ApplicationInstance& instance)
{
    if (instance.application.empty() || instance.pid <= 0) {
        return engine_error(EngineErrorCode::InvalidParameter, "an instance file needs the application and its process id");
    }
    const std::filesystem::path dir = instances_dir();
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error) {
        return engine_error(EngineErrorCode::Failed, std::format("cannot create {}: {}", dir.string(), error.message()));
    }
    const std::filesystem::path path = dir / file_name(instance);
    const std::filesystem::path temporary = dir / (file_name(instance) + ".tmp");
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            return engine_error(EngineErrorCode::Failed, std::format("cannot write {}", temporary.string()));
        }
        // The token is for its user only: restrict the file before it holds the token
        std::filesystem::permissions(temporary, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace, error);
        out << JSONDocument(instance.to_json()).to_json();
        if (!out.good()) {
            return engine_error(EngineErrorCode::Failed, std::format("cannot write {}", temporary.string()));
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return engine_error(EngineErrorCode::Failed, std::format("cannot write {}", path.string()));
    }
    instance.file = path;
    return path;
}

//=============================================================================================================

bool mne::remove_instance_file(const ApplicationInstance& instance)
{
    const std::filesystem::path path = instance.file.empty() ? instances_dir() / file_name(instance) : instance.file;
    std::error_code error;
    return std::filesystem::remove(path, error);
}

//=============================================================================================================

std::vector<ApplicationInstance> mne::find_instances(std::string_view application)
{
    std::vector<ApplicationInstance> instances;
    std::error_code error;
    const std::filesystem::path dir = instances_dir();
    if (!std::filesystem::is_directory(dir, error)) {
        return instances;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, error)) {
        if (!entry.is_regular_file(error) || entry.path().extension() != ".json") {
            continue;
        }
        const JSONDocument document = JSONDocument::from_json(read_text(entry.path()));
        if (!document.is_object()) {
            continue;
        }
        ApplicationInstance instance = ApplicationInstance::from_json(document.object());
        instance.file = entry.path();
        if (!process_running(instance.pid)) {
            std::filesystem::remove(entry.path(), error);
            continue;
        }
        if (application.empty() || instance.application == application) {
            instances.push_back(std::move(instance));
        }
    }
    std::ranges::sort(instances, [](const ApplicationInstance& a, const ApplicationInstance& b) {
        return a.started != b.started ? a.started > b.started : a.pid > b.pid;
    });
    return instances;
}
