//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     agent_grant.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of AgentGrant and the remembered grant of an application.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "agent_grant.h"
#include "mcp_clients.h"
#include "user_settings.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The section and key of the remembered grants in settings.json: {"agents": {"act": {"<program>": true}}}. */
constexpr std::string_view kSection = "agents";
constexpr std::string_view kKey = "act";

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::agent_grant_level_name(AgentGrantLevel level) noexcept
{
    switch (level) {
        case AgentGrantLevel::Refused:
            return "refused";
        case AgentGrantLevel::Observe:
            return "observe";
        case AgentGrantLevel::Remembered:
            return "remembered";
        case AgentGrantLevel::Session:
            return "session";
    }
    return "observe";
}

//=============================================================================================================

AgentGrantLevel AgentGrant::level() const noexcept
{
    if (refused) {
        return AgentGrantLevel::Refused;
    }
    if (session == SessionGrant::Revoked) {
        return AgentGrantLevel::Observe;
    }
    if (session == SessionGrant::Granted) {
        return AgentGrantLevel::Session;
    }
    return remembered ? AgentGrantLevel::Remembered : AgentGrantLevel::Observe;
}

//=============================================================================================================

bool AgentGrant::may_act() const noexcept
{
    const AgentGrantLevel now = level();
    return now == AgentGrantLevel::Remembered || now == AgentGrantLevel::Session;
}

//=============================================================================================================

bool AgentGrant::allows(std::uint32_t effects) const noexcept
{
    // Refused by the policy or the consent switch, agents are not allowed at all: not even to observe (D67)
    if (refused) {
        return false;
    }
    const std::uint32_t changes = effects & ~static_cast<std::uint32_t>(EffectObserve);
    if (changes == 0U) {
        return true;
    }
    if ((changes & EffectConsent) != 0U) {
        return false;
    }
    switch (level()) {
        case AgentGrantLevel::Session:
            return true;
        case AgentGrantLevel::Remembered:
            return (changes & ~kRememberedEffects) == 0U;
        case AgentGrantLevel::Refused:
        case AgentGrantLevel::Observe:
            break;
    }
    return false;
}

//=============================================================================================================

JSONObject AgentGrant::to_json() const
{
    return JSONObject{{"level", std::string(agent_grant_level_name(level()))},
                      {"agents_may_act", may_act()},
                      {"remembered", remembered},
                      {"session", session == SessionGrant::Granted ? "granted" : (session == SessionGrant::Revoked ? "revoked" : "none")},
                      {"refused", refused}};
}

//=============================================================================================================

bool mne::read_remembered_grant(const std::filesystem::path& settings_file, std::string_view program)
{
    const std::optional<JSONValue> remembered = read_setting(settings_file, kSection, kKey);
    return remembered && remembered->is_object() && remembered->to_object()[program].to_bool(false);
}

//=============================================================================================================

Expected<void> mne::write_remembered_grant(const std::filesystem::path& settings_file, std::string_view program, bool always)
{
    JSONObject remembered;
    if (const std::optional<JSONValue> current = read_setting(settings_file, kSection, kKey); current && current->is_object()) {
        remembered = current->to_object();
    }
    remembered.remove(program);
    if (always) {
        remembered.insert(std::string(program), true);
    }
    return write_setting(settings_file, kSection, kKey, remembered.empty() ? JSONValue(nullptr) : JSONValue(remembered));
}

//=============================================================================================================

AgentGrant mne::read_agent_grant(const std::filesystem::path& settings_file, std::span<const std::filesystem::path> policies, std::string_view program)
{
    AgentGrant grant;
    grant.refused = read_agent_consent(settings_file, policies).refused();
    grant.remembered = read_remembered_grant(settings_file, program);
    return grant;
}
