//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    launcher_commands() and add_launcher_commands() definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_commands.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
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

/** The launcher the commands share, one at a time. */
struct Shared
{
    std::shared_ptr<Launcher> launcher;
    std::shared_ptr<std::mutex> turns;
};

JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject components_schema(bool at_least_one)
{
    JSONObject schema{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Component ids, as launcher.list names them."}};
    if (at_least_one) {
        schema.insert("minItems", 1);
    }
    return schema;
}

JSONObject wait_schema()
{
    return JSONObject{{"type", "number"},
                      {"minimum", 0},
                      {"maximum", 3600},
                      {"default", 0},
                      {"description", "Seconds to wait for running programs to close and an acquisition to end before refusing."}};
}

CommandError command_error_of(const LauncherError& error)
{
    return CommandError{.code = error.code, .message = error.message, .hint = error.hint};
}

CommandOutcome outcome_of(const LauncherExpected<JSONObject>& result)
{
    if (!result) {
        return std::unexpected(command_error_of(result.error()));
    }
    return JSONValue(*result);
}

std::vector<std::string> ids_of(const JSONObject& params)
{
    return params["components"].to_array().to_string_list();
}

LauncherTask with_wait(const LauncherTask& task, const JSONObject& params)
{
    LauncherTask out = task;
    out.wait = std::chrono::milliseconds(static_cast<std::int64_t>(params["wait"].to_double(0.0) * 1000.0));
    return out;
}

/** An entry of the group "Launcher". */
CommandEntry entry_of(std::string id, std::string label, std::string description, CommandKind kind, std::uint32_t effects, JSONObject params)
{
    CommandEntry entry;
    entry.id = std::move(id);
    entry.label = std::move(label);
    entry.group = "Launcher";
    entry.description = std::move(description);
    entry.kind = kind;
    entry.effects = effects;
    entry.params = std::move(params);
    entry.result = JSONObject{{"type", "object"}};
    entry.source = "application";
    return entry;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<LauncherCommand> mne::launcher_commands(std::shared_ptr<Launcher> launcher, std::shared_ptr<std::mutex> turns)
{
    auto shared = std::make_shared<Shared>();
    shared->launcher = std::move(launcher);
    shared->turns = turns ? std::move(turns) : std::make_shared<std::mutex>();
    std::vector<LauncherCommand> commands;

    LauncherCommand list;
    list.entry = entry_of("launcher.list", "List components",
                          "The installed components of MNE-CPP (by MNE Launcher, a native package or by hand) with their versions and scope; with "
                          "available, every component of the channel's last verified manifest as well. Offline.",
                          CommandKind::Command, EffectObserve,
                          object_schema(JSONObject{{"available", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "List the components that can be installed too."}}}}));
    list.entry.examples = {JSONObject{}, JSONObject{{"available", true}}};
    list.entry.handler = [shared](const JSONObject& params) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        const JSONObject status = shared->launcher->status(false);
        const bool available = params["available"].to_bool(false);
        JSONArray components;
        for (const JSONValue& row : status["components"].to_array()) {
            if (available || !row["installed"].is_null()) {
                components.append(row);
            }
        }
        return JSONValue(JSONObject{{"channel", status["channel"]}, {"components", components}});
    };
    commands.push_back(std::move(list));

    LauncherCommand status;
    status.entry = entry_of("launcher.status", "Launcher status",
                            "The channel, the scope of new components, the folders, the manifest (fetched again unless online is false), the "
                            "acquisition lockout and every component: available and installed version, update, download size and its running programs.",
                            CommandKind::Status, EffectObserve | EffectNetwork,
                            object_schema(JSONObject{{"online", JSONObject{{"type", "boolean"}, {"default", true}, {"description", "Fetch the manifest; false: the last verified one."}}}}));
    status.entry.examples = {JSONObject{}, JSONObject{{"online", false}}};
    status.entry.handler = [shared](const JSONObject& params) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return JSONValue(shared->launcher->status(params["online"].to_bool(true)));
    };
    commands.push_back(std::move(status));

    LauncherCommand install;
    install.entry = entry_of("launcher.install", "Install components",
                             "Downloads, verifies (SHA-256, signature) and installs components with their dependencies into a new version folder and "
                             "switches to it at once; never while one of their programs runs or MNE Scan acquires (refused after wait seconds).",
                             CommandKind::Job, EffectNetwork | EffectWriteFile,
                             object_schema(JSONObject{{"components", components_schema(true)},
                                                      {"scope", JSONObject{{"type", "string"}, {"enum", JSONArray{"user", "all"}}, {"description", "For whom: user (default) or all."}}},
                                                      {"wait", wait_schema()}},
                                           {"components"}));
    install.entry.examples = {JSONObject{{"components", JSONArray{"tools"}}}, JSONObject{{"components", JSONArray{"mne_scan"}}, {"scope", "user"}, {"wait", 60}}};
    install.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        const std::optional<InstallScope> scope = params["scope"].is_string() ? parse_install_scope(params["scope"].to_string()) : std::nullopt;
        return outcome_of(shared->launcher->install(ids_of(params), scope, with_wait(task, params)));
    };
    commands.push_back(std::move(install));

    LauncherCommand update;
    update.entry = entry_of("launcher.update", "Update components",
                            "Updates installed components to the channel's versions, keeping the version before for rollback; an adopted copy gets a "
                            "copy managed by the launcher.",
                            CommandKind::Job, EffectNetwork | EffectWriteFile, object_schema(JSONObject{{"components", components_schema(true)}, {"wait", wait_schema()}}, {"components"}));
    update.entry.examples = {JSONObject{{"components", JSONArray{"mne_scan"}}}};
    update.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->update(ids_of(params), with_wait(task, params)));
    };
    commands.push_back(std::move(update));

    LauncherCommand updateAll;
    updateAll.entry = entry_of("launcher.update_all", "Update all", "Updates every installed component with a newer version in the channel, the launcher first.",
                               CommandKind::Job, EffectNetwork | EffectWriteFile, object_schema(JSONObject{{"wait", wait_schema()}}));
    updateAll.entry.examples = {JSONObject{}};
    updateAll.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->update({}, with_wait(task, params)));
    };
    commands.push_back(std::move(updateAll));

    LauncherCommand remove;
    remove.entry = entry_of("launcher.remove", "Remove components",
                            "Removes components the launcher installed, all their versions; refused for one another component needs and for copies of "
                            "native packages.",
                            CommandKind::Job, EffectWriteFile, object_schema(JSONObject{{"components", components_schema(true)}, {"wait", wait_schema()}}, {"components"}));
    remove.entry.examples = {JSONObject{{"components", JSONArray{"sample-data"}}}};
    remove.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->remove(ids_of(params), with_wait(task, params)));
    };
    commands.push_back(std::move(remove));

    LauncherCommand repair;
    repair.entry = entry_of("launcher.repair", "Repair components",
                            "Checks every file of the current versions against the hashes taken at installation and installs a damaged version again.",
                            CommandKind::Job, EffectNetwork | EffectWriteFile, object_schema(JSONObject{{"components", components_schema(false)}, {"wait", wait_schema()}}));
    repair.entry.examples = {JSONObject{}, JSONObject{{"components", JSONArray{"tools"}}}};
    repair.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->repair(ids_of(params), with_wait(task, params)));
    };
    commands.push_back(std::move(repair));

    LauncherCommand rollback;
    rollback.entry = entry_of("launcher.rollback", "Roll back components", "Switches components back to the version before the last update.", CommandKind::Job,
                              EffectWriteFile, object_schema(JSONObject{{"components", components_schema(true)}, {"wait", wait_schema()}}, {"components"}));
    rollback.entry.examples = {JSONObject{{"components", JSONArray{"mne_scan"}}}};
    rollback.work = [shared](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->rollback(ids_of(params), with_wait(task, params)));
    };
    commands.push_back(std::move(rollback));

    LauncherCommand open;
    open.entry = entry_of("launcher.open", "Open a component",
                          "Starts the program of an installed component (an application, MNE Launcher's window) and does not wait for it.",
                          CommandKind::Command, EffectConfigure,
                          object_schema(JSONObject{{"component", JSONObject{{"type", "string"}, {"description", "The component, as launcher.list names it."}}},
                                                   {"arguments", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Arguments of the program."}}}},
                                        {"component"}));
    open.entry.examples = {JSONObject{{"component", "mne_analyze"}}};
    open.entry.handler = [shared](const JSONObject& params) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        return outcome_of(shared->launcher->open(params["component"].to_string(), params["arguments"].to_array().to_string_list()));
    };
    commands.push_back(std::move(open));

    LauncherCommand channel;
    channel.entry = entry_of("launcher.channel", "Channel",
                             "The channel the launcher follows (stable, beta, nightly); set with value. Refused with managed when the administrator's "
                             "policy decides it.",
                             CommandKind::Parameter, EffectConfigure,
                             object_schema(JSONObject{{"value", JSONObject{{"type", "string"}, {"enum", JSONArray{"stable", "beta", "nightly"}}, {"description", "The channel to follow."}}}}));
    channel.entry.examples = {JSONObject{}, JSONObject{{"value", "beta"}}};
    channel.entry.handler = [shared](const JSONObject& params) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        if (const JSONValue& value = params["value"]; value.is_string()) {
            if (auto set = shared->launcher->set_channel(parse_launcher_channel(value.to_string()).value_or(LauncherChannel::Stable)); !set) {
                return std::unexpected(command_error_of(set.error()));
            }
        }
        return JSONValue(JSONObject{{"value", std::string(launcher_channel_name(shared->launcher->channel()))}, {"managed", shared->launcher->channel_managed()}});
    };
    commands.push_back(std::move(channel));

    LauncherCommand scope;
    scope.entry = entry_of("launcher.scope", "Scope of new components", "For whom new components are installed: user (the default) or all; set with value.",
                           CommandKind::Parameter, EffectConfigure,
                           object_schema(JSONObject{{"value", JSONObject{{"type", "string"}, {"enum", JSONArray{"user", "all"}}, {"description", "The scope."}}}}));
    scope.entry.examples = {JSONObject{}, JSONObject{{"value", "user"}}};
    scope.entry.handler = [shared](const JSONObject& params) -> CommandOutcome {
        const std::scoped_lock lock(*shared->turns);
        if (const JSONValue& value = params["value"]; value.is_string()) {
            if (auto set = shared->launcher->set_default_scope(parse_install_scope(value.to_string()).value_or(InstallScope::User)); !set) {
                return std::unexpected(command_error_of(set.error()));
            }
        }
        return JSONValue(JSONObject{{"value", std::string(install_scope_name(shared->launcher->default_scope()))}});
    };
    commands.push_back(std::move(scope));
    return commands;
}

//=============================================================================================================

EngineExpected<std::size_t> mne::add_launcher_commands(CommandRegistry& registry, std::shared_ptr<Launcher> launcher, LauncherTask task)
{
    if (!launcher) {
        return engine_error(EngineErrorCode::InvalidParameter, "add_launcher_commands needs a launcher");
    }
    std::vector<CommandEntry> entries;
    for (LauncherCommand& command : launcher_commands(std::move(launcher))) {
        if (command.work) {
            command.entry.kind = CommandKind::Command;
            command.entry.handler = [work = std::move(command.work), task](const JSONObject& params) {
                return work(params, task);
            };
        }
        entries.push_back(std::move(command.entry));
    }
    const std::size_t count = entries.size();
    if (auto added = registry.add_all(std::move(entries)); !added) {
        return std::unexpected(added.error());
    }
    return count;
}
