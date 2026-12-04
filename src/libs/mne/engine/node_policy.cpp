//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_policy.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodePolicy JSON form and NodeState names.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "node_policy.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** Microseconds of a JSON number as nanoseconds; -1 for a negative or non-numeric value. */
std::int64_t microseconds_as_ns(const JSONValue& value)
{
    const double us = value.to_double(-1.0);
    return us < 0.0 ? -1 : static_cast<std::int64_t>(std::llround(us * 1000.0));
}

/** Name of a reaction in the JSON of a setup document. */
const char* reaction_name(SafetyReaction reaction)
{
    switch (reaction) {
        case SafetyReaction::Silence:
            return "silence";
        case SafetyReaction::Hold:
            return "hold";
        case SafetyReaction::Continue:
            return "continue";
        case SafetyReaction::Handler:
            return "handler";
    }
    return "silence";
}

/** The reaction of a name in the JSON of a setup document, or nullopt. */
std::optional<SafetyReaction> reaction_from_name(std::string_view name)
{
    for (const SafetyReaction reaction : {SafetyReaction::Silence, SafetyReaction::Hold, SafetyReaction::Continue, SafetyReaction::Handler}) {
        if (name == reaction_name(reaction)) {
            return reaction;
        }
    }
    return std::nullopt;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

EngineExpected<NodePolicy> mne::node_policy_from_json(const JSONObject& json)
{
    NodePolicy policy;
    policy.degradation_level = json["degradation_level"].to_int(policy.degradation_level);
    policy.essential = json["essential"].to_bool(policy.essential);
    policy.isolated = json["isolated"].to_bool(policy.isolated);
    if (policy.degradation_level < 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("degradation_level {} is negative", policy.degradation_level));
    }
    if (json.contains("overload")) {
        const std::string_view overload = json["overload"].to_string();
        if (overload == "skip") {
            policy.overload = OverloadAction::Skip;
        } else if (overload == "decimate") {
            policy.overload = OverloadAction::Decimate;
        } else {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown overload action '{}'", overload));
        }
    }
    if (json.contains("overrun")) {
        const std::string_view overrun = json["overrun"].to_string();
        if (overrun == "report") {
            policy.overrun = OverrunAction::Report;
        } else if (overrun == "bypass") {
            policy.overrun = OverrunAction::Bypass;
        } else if (overrun == "stop") {
            policy.overrun = OverrunAction::Stop;
        } else {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown overrun action '{}'", overrun));
        }
    }
    const int decimation = json["decimation"].to_int(static_cast<int>(policy.decimation));
    const int limit = json["overrun_limit"].to_int(static_cast<int>(policy.overrun_limit));
    if (decimation < 1 || limit < 1) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("decimation {} and overrun_limit {} must be at least one", decimation, limit));
    }
    policy.decimation = static_cast<std::uint32_t>(decimation);
    policy.overrun_limit = static_cast<std::uint32_t>(limit);
    for (const auto& [key, target] : {std::pair<const char*, std::chrono::nanoseconds*>{"budget_us", &policy.budget}, {"hang_timeout_us", &policy.hang_timeout}}) {
        if (json.contains(key)) {
            const std::int64_t ns = microseconds_as_ns(json[key]);
            if (ns < 0) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("{} must be a number of microseconds, at least 0", key));
            }
            *target = std::chrono::nanoseconds(ns);
        }
    }
    for (const auto& [key, target] : {std::pair<const char*, double*>{"amplitude_limit", &policy.output.limit.amplitude}, {"energy_limit", &policy.output.limit.energy}}) {
        if (json.contains(key)) {
            *target = json[key].to_double(-1.0);
            if (!(*target >= 0.0) || !std::isfinite(*target)) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("{} must be a number, at least 0", key));
            }
        }
    }
    if (json.contains("energy_window_ms")) {
        const double ms = json["energy_window_ms"].to_double(-1.0);
        if (!(ms >= 0.0) || !std::isfinite(ms)) {
            return engine_error(EngineErrorCode::InvalidParameter, "energy_window_ms must be a number of milliseconds, at least 0");
        }
        policy.output.limit.window = std::chrono::nanoseconds(std::llround(ms * 1e6));
    }
    for (const auto& [key, target] : {std::pair<const char*, SafetyReaction*>{"on_fault", &policy.output.on_fault},
                                      {"on_deadline", &policy.output.on_deadline},
                                      {"on_confidence", &policy.output.on_confidence},
                                      {"on_limit", &policy.output.on_limit}}) {
        if (json.contains(key)) {
            const auto reaction = reaction_from_name(json[key].to_string());
            if (!reaction) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown {} reaction '{}'", key, json[key].to_string()));
            }
            *target = *reaction;
        }
    }
    if (json.contains("resume")) {
        const std::string_view resume = json["resume"].to_string();
        if (resume == "manual") {
            policy.output.resume = ResumeMode::Manual;
        } else if (resume == "automatic") {
            policy.output.resume = ResumeMode::Automatic;
        } else {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown resume mode '{}'", resume));
        }
    }
    policy.output.hold_on_underrun = json["hold_on_underrun"].to_bool(policy.output.hold_on_underrun);
    if (json.contains("confidence_threshold")) {
        policy.confidence_threshold = json["confidence_threshold"].to_double(-1.0);
        if (!(policy.confidence_threshold >= 0.0 && policy.confidence_threshold <= 1.0)) {
            return engine_error(EngineErrorCode::InvalidParameter, "confidence_threshold must be a number from 0 to 1");
        }
    }
    return policy;
}

//=============================================================================================================

JSONObject mne::node_policy_to_json(const NodePolicy& policy)
{
    const NodePolicy defaults;
    JSONObject json;
    if (policy.degradation_level != defaults.degradation_level) {
        json.insert("degradation_level", policy.degradation_level);
    }
    if (policy.essential) {
        json.insert("essential", true);
    }
    if (policy.overload != defaults.overload) {
        json.insert("overload", policy.overload == OverloadAction::Decimate ? "decimate" : "skip");
    }
    if (policy.decimation != defaults.decimation) {
        json.insert("decimation", static_cast<int>(policy.decimation));
    }
    if (policy.budget != defaults.budget) {
        json.insert("budget_us", static_cast<double>(policy.budget.count()) / 1000.0);
    }
    if (policy.overrun_limit != defaults.overrun_limit) {
        json.insert("overrun_limit", static_cast<int>(policy.overrun_limit));
    }
    if (policy.overrun != defaults.overrun) {
        json.insert("overrun", policy.overrun == OverrunAction::Bypass ? "bypass" : "stop");
    }
    if (policy.hang_timeout != defaults.hang_timeout) {
        json.insert("hang_timeout_us", static_cast<double>(policy.hang_timeout.count()) / 1000.0);
    }
    if (policy.isolated) {
        json.insert("isolated", true);
    }
    if (policy.confidence_threshold > 0.0) {
        json.insert("confidence_threshold", policy.confidence_threshold);
    }
    if (policy.output.limit.amplitude > 0.0) {
        json.insert("amplitude_limit", policy.output.limit.amplitude);
    }
    if (policy.output.limit.energy > 0.0) {
        json.insert("energy_limit", policy.output.limit.energy);
    }
    if (policy.output.limit.window != defaults.output.limit.window) {
        json.insert("energy_window_ms", static_cast<double>(policy.output.limit.window.count()) / 1e6);
    }
    for (const auto& [key, reaction] : {std::pair<const char*, SafetyReaction>{"on_fault", policy.output.on_fault},
                                        {"on_deadline", policy.output.on_deadline},
                                        {"on_confidence", policy.output.on_confidence},
                                        {"on_limit", policy.output.on_limit}}) {
        if (reaction != SafetyReaction::Silence) {
            json.insert(key, reaction_name(reaction));
        }
    }
    if (policy.output.resume == ResumeMode::Automatic) {
        json.insert("resume", "automatic");
    }
    if (policy.output.hold_on_underrun) {
        json.insert("hold_on_underrun", true);
    }
    return json;
}

//=============================================================================================================

EngineExpected<SafetyPolicy> mne::safety_policy_from_json(const JSONObject& json)
{
    SafetyPolicy policy;
    if (json.contains("model_to_stimulation")) {
        const std::string_view rule = json["model_to_stimulation"].to_string();
        if (rule == "allow") {
            policy.model_to_stimulation = ModelStimulationRule::Allow;
        } else if (rule == "refuse") {
            policy.model_to_stimulation = ModelStimulationRule::Refuse;
        } else {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown model_to_stimulation rule '{}'", rule));
        }
    }
    return policy;
}

//=============================================================================================================

JSONObject mne::safety_policy_to_json(const SafetyPolicy& policy)
{
    JSONObject json;
    if (policy.model_to_stimulation == ModelStimulationRule::Refuse) {
        json.insert("model_to_stimulation", "refuse");
    }
    return json;
}

//=============================================================================================================

std::string_view mne::to_string(NodeState state) noexcept
{
    switch (state) {
        case NodeState::Active:
            return "Active";
        case NodeState::Degraded:
            return "Degraded";
        case NodeState::Bypassed:
            return "Bypassed";
        case NodeState::Stopped:
            return "Stopped";
    }
    return "Unknown";
}

//=============================================================================================================

std::string_view mne::to_string(SafetyReaction reaction) noexcept
{
    switch (reaction) {
        case SafetyReaction::Silence:
            return "Silence";
        case SafetyReaction::Hold:
            return "Hold";
        case SafetyReaction::Continue:
            return "Continue";
        case SafetyReaction::Handler:
            return "Handler";
    }
    return "Unknown";
}
