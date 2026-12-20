//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     agent_grant.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    What agents may do in an application: the grant of its operator, for the session or remembered (D67).
 *
 * Agents on the control channel observe until the person at the application (the operator) grants them to act. The
 * grant is for the session, or remembered for the application across its instances ("Always allow agents to act in
 * <App>", off by default): the key agents.act.&lt;program&gt; of settings.json, {"agents": {"act": {"mne_browse": true}}}.
 * Only an operator grants, revokes and remembers; an agent can never (EffectConsent).
 *
 * Precedence, first that decides: the administrator's policy (agents.allowed of policy.json), then the person's
 * consent switch (agents.allowed of settings.json) - either refuses agents altogether, also observing, and nothing
 * grants them - then
 * the operator's revocation for this session, then the session grant, then the remembered grant. A remembered grant
 * never covers stimulation (EffectStimulate): that needs the operator's grant for this session.
 */

#ifndef ENGINE_AGENT_GRANT_H
#define ENGINE_AGENT_GRANT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include "command_registry.h"
#include <mne/base/error.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * How far agents may act, from none to every effect.
 *
 * @since 3.0.0
 */
enum class AgentGrantLevel : std::uint8_t
{
    Refused,    /**< The administrator's policy or the person's consent switch refuses agents: they do not even observe, and nothing grants them. */
    Observe,    /**< No grant (or revoked for this session): agents observe. */
    Remembered, /**< The remembered grant of the application: every effect but stimulation. */
    Session     /**< The operator's grant for this session: every effect. */
};

//=============================================================================================================
/**
 * @param[in] level   A grant level.
 *
 * @return Its name: "refused", "observe", "remembered", "session".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view agent_grant_level_name(AgentGrantLevel level) noexcept;

//=============================================================================================================
/**
 * The operator's grant for this session: none yet, granted or revoked (which also suspends a remembered grant).
 *
 * @since 3.0.0
 */
enum class SessionGrant : std::uint8_t
{
    None,    /**< The operator has not decided in this session. */
    Granted, /**< Agents may act in this session. */
    Revoked  /**< Agents observe in this session, also with a remembered grant. */
};

//=============================================================================================================
/**
 * @brief What decides whether agents may act: the policy and the consent switch, the remembered and the session grant.
 *
 * @snippet ex_engine_live/main.cpp engine_live_agent_grant
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT AgentGrant
{
    /** The effects a remembered grant covers: all but stimulation. */
    static constexpr std::uint32_t kRememberedEffects = ~static_cast<std::uint32_t>(EffectStimulate);

    bool refused = false;                      /**< The administrator's policy or the consent switch refuses agents. */
    bool remembered = false;                   /**< "Always allow agents to act" in this application. */
    SessionGrant session = SessionGrant::None; /**< The operator's decision in this session. */

    /** @return The level, by the precedence above. @since 3.0.0 */
    [[nodiscard]] AgentGrantLevel level() const noexcept;

    /** @return Whether agents may act at all (Remembered or Session). @since 3.0.0 */
    [[nodiscard]] bool may_act() const noexcept;

    /**
     * @param[in] effects   The effects of a command (CommandEffect bits).
     *
     * @return Whether an agent may run it: nothing while refused (not even observing, D67); observing always
     *         otherwise; consent never; stimulation only with the session grant; everything else with either grant.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool allows(std::uint32_t effects) const noexcept;

    /** @return {"level", "agents_may_act", "remembered", "session", "refused"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @param[in] settings_file   The person's settings (user_settings_file()).
 * @param[in] program         The application, e.g. "mne_browse".
 *
 * @return Whether the operator chose "Always allow agents to act" in it: agents.act.&lt;program&gt; of the settings.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT bool read_remembered_grant(const std::filesystem::path& settings_file, std::string_view program);

//=============================================================================================================
/**
 * Remembers the grant of an application, or forgets it; the rest of the settings stays.
 *
 * @param[in] settings_file   The person's settings (user_settings_file()).
 * @param[in] program         The application.
 * @param[in] always          Whether agents may act in every new instance of it.
 *
 * @return Nothing, or the settings file's error.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT Expected<void> write_remembered_grant(const std::filesystem::path& settings_file, std::string_view program, bool always);

//=============================================================================================================
/**
 * @param[in] settings_file   The person's settings (user_settings_file()).
 * @param[in] policies        The administrator's policy files (policy_files()).
 * @param[in] program         The application.
 *
 * @return The grant an instance of @p program starts with: refused by the policy or the consent switch, and the
 *         remembered grant; no session grant yet.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT AgentGrant read_agent_grant(const std::filesystem::path& settings_file, std::span<const std::filesystem::path> policies, std::string_view program);

} // namespace mne

#endif // ENGINE_AGENT_GRANT_H
