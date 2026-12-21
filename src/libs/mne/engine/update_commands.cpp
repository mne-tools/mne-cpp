//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     update_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    add_update_check() definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "update_commands.h"
#include "update_check.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

JSONObject object_schema(JSONObject properties)
{
    return JSONObject{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
}

constexpr const char* kResult = "{\"status\": {\"state\", \"installed_version\", \"available_version\", \"release_date\", "
                                "\"release_notes_url\", \"message\", \"how_to_update\", ...}, \"installation\", \"policy\", \"locked_out\", \"show_notice\"}";

CommandOutcome check_now(UpdateChecker& checker, const JSONObject& params)
{
    const UpdatePolicy policy = checker.policy();
    if (!policy.check_allowed) {
        return std::unexpected(CommandError{.code = "disabled",
                                            .message = "update checks are switched off by the administrator's policy",
                                            .hint = "The policy file " + utf8_from_path(policy.policy_file) + " decides it; ask its administrator."});
    }
    if (const std::string reason = checker.locked_out(); !reason.empty()) {
        return std::unexpected(CommandError{.code = "locked_out",
                                            .message = "updates are not checked while a device is open or a recording runs: " + reason,
                                            .hint = "Check again when the device is closed and no recording runs."});
    }
    checker.start_check();
    if (const double wait = params["wait_s"].to_double(0.0); wait > 0.0) {
        checker.wait(std::chrono::milliseconds(static_cast<std::int64_t>(wait * 1000.0)));
    }
    return JSONValue(checker.to_json());
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

EngineExpected<std::size_t> mne::add_update_check(CommandRegistry& registry, std::shared_ptr<UpdateChecker> checker)
{
    if (!checker) {
        return engine_error(EngineErrorCode::InvalidParameter, "add_update_check needs a checker");
    }
    std::vector<CommandEntry> entries(3);

    CommandEntry& status = entries[0];
    status.id = "app.update.status";
    status.label = "Update status";
    status.group = "Updates";
    status.description = "The last update check (installed and available version, release notes, how a person updates), the installation, the update "
                         "policy and whether the application may show its update notice now (never while a device is open or a recording runs).";
    status.kind = CommandKind::Status;
    status.effects = EffectObserve;
    status.params = object_schema({});
    status.result = JSONObject{{"type", "object"}, {"description", kResult}};
    status.source = "application";
    status.handler = [checker](const JSONObject&) -> CommandOutcome {
        return JSONValue(checker->to_json());
    };

    CommandEntry& check = entries[1];
    check.id = "app.update.check";
    check.label = "Check for updates";
    check.group = "Updates";
    check.menu_path = "Help/Check for Updates";
    check.description = "Checks the catalog of MNE Launcher's channel for a newer MNE-CPP in the background and returns the status; with wait_s "
                        "it waits for the result. Refused while a device is open or a recording runs. Installs nothing: a person updates in MNE "
                        "Launcher (how_to_update says how for this installation).";
    check.kind = CommandKind::Command;
    check.effects = EffectNetwork;
    check.params = object_schema(JSONObject{
        {"wait_s", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 60}, {"default", 0}, {"description", "How long to wait for the result, in seconds."}}}});
    check.result = JSONObject{{"type", "object"}, {"description", kResult}};
    check.examples = {JSONObject{}, JSONObject{{"wait_s", 10}}};
    check.source = "application";
    check.handler = [checker](const JSONObject& params) {
        return check_now(*checker, params);
    };

    CommandEntry& settings = entries[2];
    settings.id = "app.update.settings";
    settings.label = "Update settings";
    settings.group = "Updates";
    settings.description = "Reads or changes the person's update settings (settings.json): whether to check once at startup (at most daily) and the "
                           "channel to follow, MNE Launcher's (\"installation\": the one it was installed from). Without parameters it only reports "
                           "the policy in effect. Refused when the administrator's policy or a variable decides the setting.";
    settings.kind = CommandKind::Command;
    settings.effects = EffectConfigure;
    settings.params = object_schema(JSONObject{
        {"check_at_startup", JSONObject{{"type", "boolean"}, {"description", "Whether to check once at startup (at most daily)."}}},
        {"channel", JSONObject{{"type", "string"}, {"enum", JSONArray{"stable", "beta", "nightly", "installation"}}, {"description", "The channel to follow, the same as MNE Launcher's."}}}});
    settings.result = JSONObject{{"type", "object"},
                                 {"description", "The policy in effect: {\"check_allowed\", \"check_at_startup\", \"channel\", \"channel_managed\", \"pin\", \"manifest_url\", "
                                                 "\"startup_interval_hours\", \"managed\", \"source\", \"policy_file\"}"}};
    settings.examples = {JSONObject{}, JSONObject{{"check_at_startup", false}}, JSONObject{{"channel", "stable"}}};
    settings.source = "application";
    settings.handler = [checker](const JSONObject& params) -> CommandOutcome {
        const auto refused = [](const Error& error) {
            const bool managed = error.code == ErrorCode::InvalidArgument;
            return CommandError{.code = managed ? "managed" : "failed",
                                .message = error.what(),
                                .hint = managed ? "An administrator changes it in the policy file (policy.json)." : "Check that the settings folder is writable."};
        };
        if (const JSONValue& enabled = params["check_at_startup"]; enabled.is_bool()) {
            if (auto written = checker->set_check_at_startup(enabled.to_bool()); !written) {
                return std::unexpected(refused(written.error()));
            }
        }
        if (const JSONValue& channel = params["channel"]; channel.is_string()) {
            const std::optional<LauncherChannel> chosen = parse_launcher_channel(channel.to_string());
            if (auto written = checker->set_channel(chosen); !written) {
                return std::unexpected(refused(written.error()));
            }
        }
        return JSONValue(checker->policy().to_json());
    };

    const std::size_t count = entries.size();
    if (auto added = registry.add_all(std::move(entries)); !added) {
        return std::unexpected(added.error());
    }
    return count;
}
