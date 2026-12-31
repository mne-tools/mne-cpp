//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The browse.* commands of MNE Browse.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_commands.h"
#include "browse_filter_step.h"

#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

// Unwind the synchronous DSP reader on the computation thread only. A partial epoch sum must never be used.
struct AnalysisCancelled
{
};

using Property = std::pair<std::string, JSONObject>;

/** @return The parameter that lets a command go on although work is not saved. */
JSONObject discard_param()
{
    return JSONObject{{"type", "boolean"}, {"title", "Discard"}, {"description", "Go on although work on the recording is not saved; it is lost."}, {"default", false}};
}

/** @return What is not saved, for browse.info. */
JSONArray unsaved_json(const BrowseSession& session)
{
    JSONArray work;
    for (const auto& [kind, value] : session.unsaved()) {
        work.append(JSONObject{{"kind", kind}, {"value", value}});
    }
    return work;
}

/** @return The schema of a parameter object with these properties. */
JSONObject params_of(const std::vector<Property>& properties, const std::vector<std::string>& required = {})
{
    JSONObject props;
    for (const auto& [name, schema] : properties) {
        props.insert(name, schema);
    }
    JSONArray names;
    for (const std::string& name : required) {
        names.append(name);
    }
    JSONObject schema{{"type", "object"}, {"properties", props}, {"additionalProperties", false}};
    if (!names.empty()) {
        schema.insert("required", names);
    }
    return schema;
}

/** @return No parameters. */
JSONObject no_params()
{
    return params_of({});
}

/** @return A number parameter. */
JSONObject number(const std::string& title, const std::string& description, const std::string& unit = {}, std::optional<double> minimum = {},
                  std::optional<double> maximum = {}, std::optional<double> fallback = {})
{
    JSONObject schema{{"type", "number"}, {"title", title}, {"description", description}};
    if (!unit.empty()) {
        schema.insert("x-unit", unit);
    }
    if (minimum) {
        schema.insert("minimum", *minimum);
    }
    if (maximum) {
        schema.insert("maximum", *maximum);
    }
    if (fallback) {
        schema.insert("default", *fallback);
    }
    return schema;
}

/** @return An integer parameter. */
JSONObject integer(const std::string& title, const std::string& description, std::optional<double> minimum = {}, std::optional<std::int64_t> fallback = {})
{
    JSONObject schema{{"type", "integer"}, {"title", title}, {"description", description}};
    if (minimum) {
        schema.insert("minimum", *minimum);
    }
    if (fallback) {
        schema.insert("default", *fallback);
    }
    return schema;
}

/** @return A boolean parameter. */
JSONObject boolean(const std::string& title, const std::string& description, std::optional<bool> fallback = {})
{
    JSONObject schema{{"type", "boolean"}, {"title", title}, {"description", description}};
    if (fallback) {
        schema.insert("default", *fallback);
    }
    return schema;
}

/** @return A text parameter. */
JSONObject text(const std::string& title, const std::string& description, std::optional<std::string> fallback = {})
{
    JSONObject schema{{"type", "string"}, {"title", title}, {"description", description}};
    if (fallback) {
        schema.insert("default", *fallback);
    }
    return schema;
}

/** @return A parameter of one of @p values. */
JSONObject choice(const std::string& title, const std::string& description, const std::vector<std::string>& values, const std::string& fallback)
{
    JSONArray options;
    for (const std::string& value : values) {
        options.append(value);
    }
    return JSONObject{{"type", "string"}, {"title", title}, {"description", description}, {"enum", options}, {"default", fallback}};
}

/** @return A file parameter. */
JSONObject file(const std::string& description)
{
    return JSONObject{{"type", "string"}, {"title", "File"}, {"description", description}};
}

/** @return A list parameter. */
JSONObject list_of(const std::string& title, const std::string& description, JSONObject item)
{
    return JSONObject{{"type", "array"}, {"title", title}, {"description", description}, {"items", std::move(item)}};
}

/** @return The schema of a result. */
JSONObject result_of(const std::string& description)
{
    return JSONObject{{"type", "object"}, {"description", description}};
}

/** @return The ui_hints of a file dialog with these filters. */
JSONObject file_filters(const std::vector<std::pair<std::string, std::string>>& filters)
{
    JSONArray list;
    for (const auto& [name, pattern] : filters) {
        list.append(JSONObject{{"name", name}, {"pattern", pattern}});
    }
    list.append(JSONObject{{"name", "All files"}, {"pattern", "*"}});
    return JSONObject{{"file_filters", list}};
}

/** @return @p hints with "reveals": the tile a command shows, made visible again if the person hid it. */
JSONObject with_reveals(JSONObject hints, const std::string& tile)
{
    hints.insert("reveals", tile);
    return hints;
}

/** @return The command error of a library error. */
CommandError failed(const Error& error, std::string hint)
{
    const std::string code = error.code == ErrorCode::InvalidArgument ? "invalid_params" : (error.code == ErrorCode::NotFound ? "not_found" : "failed");
    return CommandError{code, error.what(), std::move(hint)};
}

/** @return The command error of a file that cannot be read: not_found if it does not exist. */
CommandError read_failed(const Error& error, const std::string& file, std::string hint)
{
    if (std::error_code missing; !std::filesystem::exists(path_from_utf8(file), missing)) {
        return CommandError{"not_found", std::format("{} does not exist", file), std::move(hint)};
    }
    return failed(error, std::move(hint));
}

/** @return An error about the parameters. */
CommandError invalid(std::string message, std::string hint)
{
    return CommandError{"invalid_params", std::move(message), std::move(hint)};
}

/** Scale first so even the largest and smallest finite embeddings have a usable norm. */
bool unit_embedding(const JSONArray& embedding, std::vector<double>& values)
{
    double scale = 0.0;
    values.clear();
    values.reserve(embedding.size());
    for (const auto& component : embedding) {
        const double value = component.to_double();
        if (!component.is_number() || !std::isfinite(value)) {
            return false;
        }
        scale = std::max(scale, std::abs(value));
        values.push_back(value);
    }
    if (scale == 0.0) {
        return false;
    }
    double squares = 0.0;
    for (double& value : values) {
        value /= scale;
        squares += value * value;
    }
    const double norm = std::sqrt(squares);
    for (double& value : values) {
        value /= norm;
    }
    return true;
}

/** @return Whether the supplied raw path and original sample clock match the open recording. @since 3.0.0 */
bool matches_recording(const BrowseSession& session, std::string_view recording, const JSONObject& clock)
{
    return recording == utf8_from_path(session.file()) && clock["first_sample"].is_integer() && clock["last_sample"].is_integer() &&
        clock["first_sample"].to_integer() == session.first_sample() && clock["last_sample"].to_integer() == session.last_sample() &&
        std::isfinite(session.sfreq()) && session.sfreq() > 0.0 && clock["sfreq"].to_double() == session.sfreq();
}

constexpr int defaultMatchLimit = 5;

/** Rank supplied or locally extracted UBM windows on the original clock without changing the session. */
CommandOutcome search_embeddings(const BrowseSession& session, const JSONObject& params, const JSONValue& querySample, int matchLimit)
{
    const auto sample = [](const JSONValue& value) {
        return value.is_integer() ? value.to_integer() : -1;
    };
    const double sfreq = session.sfreq();
    if (!matches_recording(session, params["file"].to_string(), params)) {
        return std::unexpected(invalid("The embeddings do not match the open recording.", "Check file, first_sample, last_sample and sfreq against browse.info, before resampling."));
    }

    const auto& rows = params["windows"].to_array();
    std::map<std::int64_t, std::size_t> windows;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto begin = sample(row["begin"]);
        const auto end = sample(row["end"]);
        const auto anchor = sample(row["sample"]);
        if (begin < session.first_sample() || begin > anchor || anchor >= end || end > static_cast<std::int64_t>(session.last_sample()) + 1) {
            return std::unexpected(invalid(std::format("Invalid sample support in windows[{}].", i), "Use absolute integer samples: first_sample <= begin <= sample < end <= last_sample + 1."));
        }
        if (!windows.emplace(anchor, i).second) {
            return std::unexpected(invalid(std::format("Repeated window sample {}.", anchor), "Give each window a distinct sample."));
        }
    }
    const auto query = windows.find(sample(querySample));
    if (query == windows.end()) {
        return std::unexpected(invalid("No window at query_sample.", "Use the absolute integer sample of a supplied window, not its index."));
    }
    const auto invalidEmbedding = [](std::size_t i) {
        return invalid(std::format("Invalid embedding in windows[{}].", i), "Supply valid, finite, nonzero vectors of equal width from one feature recipe.");
    };
    const auto& queryRow = rows[query->second];
    std::vector<double> reference;
    if (!queryRow["valid"].to_bool(true) || !unit_embedding(queryRow["embedding"].to_array(), reference)) {
        return std::unexpected(invalidEmbedding(query->second));
    }
    std::vector<std::pair<double, std::int64_t>> scores;
    scores.reserve(windows.size() - 1);
    std::vector<double> candidate;
    for (const auto& [anchor, index] : windows) {
        if (anchor == query->first) {
            continue;
        }
        const auto& row = rows[index];
        const auto& embedding = row["embedding"].to_array();
        if (!row["valid"].to_bool(true) || embedding.size() != reference.size() || !unit_embedding(embedding, candidate)) {
            return std::unexpected(invalidEmbedding(index));
        }
        const double cosine = std::inner_product(reference.begin(), reference.end(), candidate.begin(), 0.0);
        scores.emplace_back(std::clamp(cosine, -1.0, 1.0), anchor);
    }
    std::ranges::sort(scores, [](const auto& a, const auto& b) {
        return a.first == b.first ? a.second < b.second : a.first > b.first;
    });
    const auto location = [&session, &rows, sfreq](std::size_t index) {
        const auto& row = rows[index];
        return JSONObject{{"begin", row["begin"]}, {"end", row["end"]}, {"sample", row["sample"]}, {"time", (row["sample"].to_integer() - session.first_sample()) / sfreq}};
    };
    JSONArray matches;
    const auto limit = static_cast<std::size_t>(matchLimit);
    for (const auto& [score, anchor] : scores) {
        if (matches.size() == limit) {
            break;
        }
        auto match = location(windows.at(anchor));
        match.insert("similarity", score);
        matches.append(std::move(match));
    }
    return JSONObject{{"query", location(query->second)}, {"matches", std::move(matches)}};
}

/** Extract once on the analysis snapshot and optionally return just the ranking and provenance. @since 3.0.0 */
CommandOutcome extract_embeddings(const BrowseSession& snapshot, const JSONObject& params)
{
    const bool rank = params.contains("query_sample");
    const auto& query = params["query_sample"];
    if (!rank && params.contains("limit")) {
        return std::unexpected(invalid("limit requires query_sample.", "Choose an anchor from samples to rank matches, or omit limit to return embeddings."));
    }
    if (rank && (!query.is_integer() || !params["samples"].to_array().contains(query))) {
        return std::unexpected(invalid("No window at query_sample.", "Use an absolute integer anchor from samples, not its index."));
    }
    auto result = snapshot.extract_ubm_windows(params);
    if (!result) {
        return std::unexpected(failed(result.error(), "Use the original recording, trusted encoder and unmodified Analyze calibration. Check the held-out window bounds."));
    }
    if (rank) {
        const auto ranked = search_embeddings(snapshot, *result, query, params["limit"].to_int(defaultMatchLimit));
        if (!ranked) {
            return std::unexpected(ranked.error());
        }
        result->remove("windows");
        result->insert("query", (*ranked)["query"]);
        result->insert("matches", (*ranked)["matches"]);
    }
    return std::move(*result);
}

/** Validate the entire batch before touching the recording or its undo history. @since 3.0.0 */
std::expected<Annotations, CommandError> prediction_annotations(const BrowseSession& session, const JSONObject& decode)
{
    if (!matches_recording(session, decode["recording_id"].to_string(), decode)) {
        return std::unexpected(invalid("The predictions do not match the open recording.", "Check recording_id against browse.info's file (not the probe file), and first_sample, last_sample and sfreq against its original clock."));
    }
    const auto& features = decode["features"];
    const auto licence = features["mne_cpp.weights_licence"].to_string();
    const auto attribution = features["mne_cpp.attribution"].to_string();
    const auto valid = [](std::string_view field) {
        return field.size() <= 4096 && field.find_first_not_of(" \t\r\n") != std::string_view::npos && !field.contains('\0') && is_utf8(field);
    };
    const bool unattributedRandom = licence == "none (random initialisation)" && attribution.empty();
    if (!valid(features["model_id"].to_string()) || !valid(licence) || (!unattributedRandom && !valid(attribution)) ||
        (features["mne_cpp.weights"].to_string().starts_with("release ") && licence != "CC-BY-NC-4.0")) {
        return std::unexpected(invalid("Missing or inconsistent UBM provenance.", "Keep model_id, mne_cpp.weights_licence and mne_cpp.attribution from Analyze's features."));
    }
    std::set<int> ids;
    for (const auto& id : decode["condition_ids"].to_array()) {
        if (!id.is_integer() || !ids.insert(id.to_int()).second) {
            return std::unexpected(invalid("Invalid condition_ids.", "Give distinct integer condition IDs in probe order."));
        }
    }
    const auto& decisions = decode["decisions"].to_array();
    const auto& held = decode["held_out"];
    const auto& events = held["events"].to_array();
    const auto begin = held["begin"].to_integer();
    const auto end = held["end"].to_integer();
    if (decode.contains("held_out") && (!held["begin"].is_integer() || !held["end"].is_integer() || begin < session.first_sample() || end > static_cast<std::int64_t>(session.last_sample()) + 1 || events.size() != decisions.size())) {
        return std::unexpected(invalid("Invalid held-out interval or event count.", "Use the original held_out interval and one decision per event."));
    }
    Annotations points;
    std::int64_t previous = static_cast<std::int64_t>(session.first_sample()) - 1;
    for (std::size_t i = 0; i < decisions.size(); ++i) {
        const auto& row = decisions[i];
        const auto sample = row["sample"].to_integer();
        const auto& predicted = row["predicted"];
        if (!row["sample"].is_integer() || sample <= previous || sample > session.last_sample() ||
            (!events.empty() && (!events[i]["sample"].is_integer() || events[i]["sample"].to_integer() != sample || sample < begin || sample >= end))) {
            return std::unexpected(invalid(std::format("Invalid anchor in decisions[{}].", i), "Use increasing absolute integer samples of the held-out events within the recording."));
        }
        if (!predicted.is_integer() || !ids.contains(predicted.to_int())) {
            return std::unexpected(invalid(std::format("Invalid prediction in decisions[{}].", i), "Use predicted from Analyze, an integer in condition_ids."));
        }
        const auto& scores = row["scores"].to_array();
        if (row.to_object().contains("scores")) {
            if (scores.size() != ids.size() || scores.empty() || scores[0].to_double() != 0.0 ||
                !std::ranges::all_of(scores, [](const JSONValue& score) { return score.is_number() && std::isfinite(score.to_double()); })) {
                return std::unexpected(invalid(std::format("Invalid scores in decisions[{}].", i), "Supply one finite log odds value per condition, with zero for the reference condition, or omit scores."));
            }
            // Frozen probes break ties in supplied class order, which can differ from numeric ID order.
            const auto best = std::ranges::max_element(scores, {}, [](const JSONValue& score) { return score.to_double(); });
            const auto index = static_cast<std::size_t>(best - scores.begin());
            if (decode["condition_ids"].to_array()[index] != predicted) {
                return std::unexpected(invalid(std::format("Prediction disagrees with scores in decisions[{}].", i), "Check the original probe's condition order and keep the first maximum in a tie."));
            }
        }
        previous = sample;
        Annotation point;
        point.onset = (sample - session.first_sample()) / session.sfreq();
        point.description = std::format("UBM/{}", predicted.to_int());
        point.extras = {{"sample", sample}, {"predicted", predicted.to_integer()}, {"model_id", features["model_id"].to_std_string()}, {"mne_cpp.weights_licence", std::string(licence)}, {"mne_cpp.attribution", std::string(attribution)}};
        points.push_back(std::move(point));
    }
    return points;
}

/** @return @p params[name] as a number, or none if it is not given. */
std::optional<double> optional_number(const JSONObject& params, std::string_view name)
{
    if (params.contains(name) && params[name].is_number()) {
        return params[name].to_double();
    }
    return std::nullopt;
}

/** @return The strings of a JSON array. */
StringList strings_of(const JSONValue& value)
{
    StringList names;
    for (const JSONValue& item : value.to_array(JSONArray())) {
        names.push_back(item.to_std_string());
    }
    return names;
}

/** @return The rejection limits of the parameters reject_grad (fT/cm), reject_mag (fT), reject_eeg, reject_eog (uV), reject_ecg (mV) in SI units; non-positive or missing ones are off. */
std::map<std::string, double> limits_of(const JSONObject& params, const std::string& prefix)
{
    std::map<std::string, double> limits;
    for (const char* type : {"grad", "mag", "eeg", "eog", "ecg"}) {
        if (const std::optional<double> value = optional_number(params, prefix + type); value && *value > 0.0) {
            limits[type] = *value * browse_display_unit(type);
        }
    }
    return limits;
}

/** Sets the limits of @p limits given in @p params (prefix + type, display units); 0 turns a limit off, the others stay. */
void merge_limits(std::map<std::string, double>& limits, const JSONObject& params, const std::string& prefix)
{
    for (const char* type : {"grad", "mag", "eeg", "eog", "ecg"}) {
        if (!params.contains(prefix + type)) {
            continue;
        }
        if (const std::optional<double> value = optional_number(params, prefix + type); value && *value > 0.0) {
            limits[type] = *value * browse_display_unit(type);
        } else {
            limits.erase(type);
        }
    }
}

/** @return The rejection parameters of a command, in display units; with @p fallbacks each defaults to 0 (none). */
std::vector<Property> limit_properties(const std::string& prefix, const std::string& what, bool fallbacks = true)
{
    std::vector<Property> properties;
    const std::map<std::string, std::pair<std::string, std::string>> units{
        {"grad", {"fT/cm", "gradiometers"}}, {"mag", {"fT", "magnetometers"}}, {"eeg", {"uV", "EEG"}}, {"eog", {"uV", "EOG"}}, {"ecg", {"mV", "ECG"}}};
    for (const char* type : {"grad", "mag", "eeg", "eog", "ecg"}) {
        const auto& [unit, name] = units.at(type);
        properties.emplace_back(prefix + type, number(std::format("{} {}", what, name), std::format("Peak-to-peak {} the {} channels in {}; 0 for none.", what, name, unit), unit, 0.0, {}, fallbacks ? std::optional<double>(0.0) : std::nullopt));
    }
    return properties;
}

/** @return The limits as JSON in display units. */
JSONObject limits_json(const std::map<std::string, double>& limits)
{
    JSONObject json;
    for (const auto& [type, value] : limits) {
        // 4e-12 T / 1e-15 T is 3999.9999999999995 in binary floating point
        json.insert(type, std::stod(std::format("{:.12g}", value / browse_display_unit(type))));
    }
    return json;
}

/** @return The projectors as JSON. */
JSONArray projectors_json(const std::vector<Projection>& projs)
{
    JSONArray list;
    for (std::size_t i = 0; i < projs.size(); ++i) {
        const Projection& proj = projs[i];
        list.append(JSONObject{{"index", static_cast<int>(i)},
                               {"description", proj.desc},
                               {"on", proj.active},
                               {"kind", proj.kind},
                               {"vectors", proj.data.nrow},
                               {"channels", proj.data.ncol}});
    }
    return list;
}

/** @return The epoch parameters as JSON in display units. */
JSONObject parameters_json(const EpochParameters& parameters)
{
    JSONObject json{{"tmin", parameters.tmin},
                    {"tmax", parameters.tmax},
                    {"baseline", parameters.baseline},
                    {"reject", limits_json(parameters.reject)},
                    {"flat", limits_json(parameters.flat)},
                    {"proj", parameters.proj}};
    json.insert("baseline_min", parameters.baseline_min ? JSONValue(*parameters.baseline_min) : JSONValue(nullptr));
    json.insert("baseline_max", parameters.baseline_max ? JSONValue(*parameters.baseline_max) : JSONValue(nullptr));
    return json;
}

/** @return Every event id of the session with its name and number of events. */
JSONArray event_ids_json(const BrowseSession& session)
{
    std::map<int, int> counts;
    for (Eigen::Index i = 0; i < session.events().rows(); ++i) {
        ++counts[session.events()(i, 2)];
    }
    JSONArray ids;
    for (const auto& [id, count] : counts) {
        ids.append(JSONObject{{"id", id}, {"name", session.event_name(id)}, {"events", count}});
    }
    return ids;
}

/** @return The ids as JSON. */
JSONArray ids_json(const std::vector<int>& ids)
{
    JSONArray list;
    list.reserve(ids.size());
    // Assign in place: GCC 14 diagnoses a variant moved by append(id) as uninitialised.
    for (std::size_t i = 0; i < ids.size(); ++i) {
        list.append({});
        list[i] = ids[i];
    }
    return list;
}

/**
 * @return The conditions of a parameter "conditions": objects with a name and an "id" or "ids" (averaged together);
 *         a condition without a name gets that of its id (BrowseSession::event_name()) or the names of its ids joined
 *         by "+".
 */
std::vector<BrowseCondition> conditions_of(const JSONValue& json, const BrowseSession& session)
{
    std::vector<BrowseCondition> conditions;
    for (const JSONValue& item : json.to_array(JSONArray())) {
        BrowseCondition condition;
        condition.name = trimmed(item["name"].to_string());
        if (item.to_object().contains("id") && item.to_object().contains("ids")) {
            return {};
        }
        if (item.to_object().contains("id")) {
            condition.event_ids.push_back(static_cast<int>(item["id"].to_integer()));
        }
        for (const JSONValue& id : item["ids"].to_array()) {
            condition.event_ids.push_back(static_cast<int>(id.to_integer()));
        }
        if (condition.name.empty()) {
            for (const int id : condition.event_ids) {
                condition.name += (condition.name.empty() ? "" : "+") + session.event_name(id);
            }
        }
        conditions.push_back(std::move(condition));
    }
    return conditions;
}

/** @return The schema of a list of conditions. */
JSONObject conditions_schema(const std::string& description)
{
    return JSONObject{{"type", "array"},
                      {"title", "Conditions"},
                      {"description", description},
                      {"items", JSONObject{{"type", "object"}, {"properties", JSONObject{{"name", JSONObject{{"type", "string"}, {"description", "The name; that of the event id if not given."}}}, {"id", JSONObject{{"type", "integer"}, {"description", "The event id."}}}, {"ids", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "integer"}}}, {"description", "Event ids averaged together, instead of one id."}}}}}, {"additionalProperties", false}}}};
}

/** @return The events of a matrix as JSON triples. */
JSONArray events_json(const Eigen::MatrixXi& events)
{
    JSONArray list;
    for (Eigen::Index i = 0; i < events.rows(); ++i) {
        list.append(JSONArray{events(i, 0), events(i, 1), events(i, 2)});
    }
    return list;
}

/** @return The events of JSON triples. */
Eigen::MatrixXi events_of(const JSONValue& json)
{
    const JSONArray& list = json.to_array();
    Eigen::MatrixXi events(static_cast<Eigen::Index>(list.size()), 3);
    for (std::size_t i = 0; i < list.size(); ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            events(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(j)) = static_cast<int>(list[i][j].to_integer());
        }
    }
    return events;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONArray mne::browse_conditions_json(const std::vector<BrowseCondition>& conditions)
{
    JSONArray list;
    for (const BrowseCondition& condition : conditions) {
        list.append(JSONObject{{"name", condition.name}, {"ids", ids_json(condition.event_ids)}});
    }
    return list;
}

//=============================================================================================================

const std::vector<BrowseStep>& mne::browse_steps()
{
    static const std::vector<BrowseStep> steps{
        {"data", "Data", "raw", "Open a raw data file and look at the recording."},
        {"channels", "Channels", "raw", "Mark bad channels: a click on a channel name, or browse.bads.set."},
        {"filter", "Filter", "filter", "Band and notch filter of an explicit design family with its characteristics."},
        {"events", "Events", "events", "Find the events of the stimulus channel, add, edit and save events and annotations."},
        {"ssp", "SSP", "raw", "Turn projectors on and off, compute new ones from the data and see their effect."},
        {"average", "Average", "averages", "Average the epochs around events with a baseline and rejection."},
        {"covariance", "Covariance", "covariance", "Estimate the noise covariance from the raw data or from epochs."},
        {"save", "Save", "raw", "Save the bad channels, events, projectors, averages, covariance and the raw data."}};
    return steps;
}

//=============================================================================================================

viz::ApplicationDescription mne::browse_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_browse";
    description.title = "MNE Browse";
    description.component = "mne_browse";
    description.summary = "  Browses raw MEG and EEG data as MNE-C's mne_browse_raw: bad channels, filtering, events and annotations, SSP,\n"
                          "  averaging and the noise covariance, each computed as MNE-Python computes it.\n";
    description.icon_png = browse_icon_png();
    description.project_argument = "file";
    description.project_help = "open this raw data file (.fif, .edf, .bdf, .vhdr) or session (.json)";
    description.accent = viz::ThemeAccent::Green;
    return description;
}

//=============================================================================================================

std::filesystem::path mne::browse_sample_raw()
{
    const std::filesystem::path relative = std::filesystem::path("MEG") / "sample" / "sample_audvis_raw.fif";
    if (const char* data = std::getenv("MNE_DATA"); data != nullptr && *data != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        if (const std::filesystem::path candidate = path_from_utf8(data) / "MNE-sample-data" / relative; std::filesystem::exists(candidate)) {
            return candidate;
        }
    }
    if (const std::filesystem::path candidate = resource_path("data/MNE-sample-data") / relative; std::filesystem::exists(candidate)) {
        return candidate;
    }
    return {};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseCommands::BrowseCommands(viz::Application& application, BrowseSession& session)
: m_application(application)
, m_session(session)
{
    add_recording_commands();
    add_view_commands();
    add_bad_channel_commands();
    add_filter_commands();
    add_event_commands();
    add_annotation_commands();
    add_projector_commands();
    add_average_commands();
    add_covariance_commands();
    add_session_handlers();
}

//=============================================================================================================

void BrowseCommands::set_step_listener(std::function<void(const std::string& step)> listener)
{
    m_stepListener = std::move(listener);
}

//=============================================================================================================

void BrowseCommands::add(CommandEntry entry)
{
    if (entry.params.empty()) {
        entry.params = no_params();
    }
    if (const EngineExpected<void> added = m_application.add_command(std::move(entry)); !added) {
        Log::critical("mne_browse: a command cannot be registered: {}", added.error().message);
    }
}

//=============================================================================================================

std::optional<CommandError> BrowseCommands::unsaved_error(const JSONObject& params) const
{
    const std::vector<std::pair<std::string, std::string>> work = m_session.unsaved();
    if (work.empty() || params["discard"].to_bool(false)) {
        return std::nullopt;
    }
    std::string what;
    for (const auto& [kind, value] : work) {
        what += std::format("{}{} ({})", what.empty() ? "" : ", ", kind, value);
    }
    return CommandError{"unsaved", std::format("not saved: {}", what), "Save them first (File menu or the Save step), or run it again with discard: true."};
}

//=============================================================================================================

void BrowseCommands::add_undoable(CommandEntry entry, viz::Application::UndoableHandler apply)
{
    if (entry.params.empty()) {
        entry.params = no_params();
    }
    if (const EngineExpected<void> added = m_application.add_undoable_command(std::move(entry), std::move(apply)); !added) {
        Log::critical("mne_browse: a command cannot be registered: {}", added.error().message);
    }
}

//=============================================================================================================

void BrowseCommands::watch_analysis(std::function<bool()> proceed)
{
    if (auto snapshot = m_runningAnalysis.lock()) {
        snapshot->set_epoch_listener([keepGoing = std::move(proceed)]() {
            if (!keepGoing()) {
                throw AnalysisCancelled{};
            }
        });
    }
}

//=============================================================================================================

void BrowseCommands::add_analysis(CommandEntry entry, BrowseSession::Change result, Analysis compute)
{
    add_computation(std::move(entry), result, [work = std::move(compute)](BrowseSession& snapshot, const JSONObject& params) -> CommandOutcome {
        if (const auto done = work(snapshot, params); !done) {
            return std::unexpected(done.error());
        }
        return JSONObject{};
    });
}

//=============================================================================================================

void BrowseCommands::add_computation(CommandEntry entry, std::optional<BrowseSession::Change> result, Computation compute)
{
    const auto plan = [this, command = entry.id, reveals = entry.ui_hints["reveals"].to_std_string(), result, work = std::move(compute)](const JSONObject& params) -> std::expected<viz::ComputePlan, CommandError> {
        // Different commands can target the same result. Keep only one recording-sized computation in flight.
        if (!m_runningAnalysis.expired()) {
            return std::unexpected(CommandError{"busy", "Another analysis is running", "Wait for it to finish or cancel it with app.cancel."});
        }
        if (!m_session.is_open()) {
            return std::unexpected(CommandError{"disabled", "No recording is open", "Open a recording before running the analysis."});
        }
        const auto revision = m_session.analysis_revision();
        auto snapshot = m_session.analysis_snapshot();
        m_runningAnalysis = snapshot;
        auto response = std::make_shared<JSONValue>();
        return viz::ComputePlan{
            .compute = [snapshot, params, work, response]() -> std::expected<void, CommandError> {
                try {
                    auto computed = work(*snapshot, params);
                    if (!computed) {
                        return std::unexpected(computed.error());
                    }
                    *response = std::move(*computed);
                    return {};
                } catch (const AnalysisCancelled&) {
                    return std::unexpected(CommandError{"cancelled", "Analysis cancelled", "Run the analysis again to restart it."});
                }
            },
            .commit = [this, command, reveals, snapshot, revision, result, response]() -> CommandOutcome {
                if (m_session.analysis_revision() != revision) {
                    return std::unexpected(CommandError{"stale", "The recording or analysis settings changed during computation", "Run the analysis again on the current data."});
                }
                if (!result) {
                    return std::move(*response);
                }
                CommandOutcome outcome = commit_analysis(command, *result, *snapshot);
                // Unlike add_command, the frame's compute path does not apply the registry's reveal hint.
                if (outcome && !reveals.empty() && m_application.frame()) {
                    auto& workspace = m_application.frame()->workspace();
                    if (workspace.is_hidden(reveals)) {
                        workspace.show_tile(reveals);
                    }
                    workspace.focus_tile(reveals);
                }
                return outcome;
            }};
    };
    if (const auto added = m_application.add_compute_command(std::move(entry), plan); !added) {
        Log::critical("mne_browse: a computation cannot be registered: {}", added.error().message);
    }
}

//=============================================================================================================

CommandOutcome BrowseCommands::commit_analysis(const std::string& command, BrowseSession::Change result, BrowseSession& snapshot)
{
    if (result == BrowseSession::Change::Averages) {
        auto before = m_session.averages();
        const auto chosenBefore = m_session.chosen_conditions();
        m_session.adopt_analysis(snapshot, result);
        remember(
            command, std::format("Average {} conditions", m_session.averages().size()),
            [this, previous = std::move(before), chosenBefore]() {
                std::ignore = m_session.set_conditions(chosenBefore);
                m_session.set_averages(previous);
            },
            [this, after = m_session.averages(), chosenAfter = m_session.chosen_conditions()]() {
                std::ignore = m_session.set_conditions(chosenAfter);
                m_session.set_averages(after);
            });
        return m_application.run("browse.average.list");
    }
    if (result == BrowseSession::Change::Projectors) {
        auto before = m_session.projectors();
        const std::string label = std::format("Compute {} projectors", snapshot.projectors().size() - before.size());
        m_session.adopt_analysis(snapshot, result);
        remember(command, label, [this, previous = std::move(before)]() { m_session.set_projectors(previous); }, [this, after = m_session.projectors()]() { m_session.set_projectors(after); });
        return JSONValue(JSONObject{{"done", label}});
    }
    auto before = m_session.covariance();
    m_session.adopt_analysis(snapshot, result);
    remember(command, command == "browse.covariance.raw" ? "Covariance of the raw data" : "Covariance of the epochs", [this, previous = std::move(before)]() { m_session.set_covariance(previous); }, [this, after = m_session.covariance()]() { m_session.set_covariance(after); });
    return m_application.run("browse.covariance.info");
}

//=============================================================================================================

void BrowseCommands::remember(std::string command, std::string label, std::function<void()> undo, std::function<void()> redo)
{
    // A result of its own that edit.undo takes back, as add_undoable does for the commands that answer what they did
    m_application.history().push(viz::UndoableChange{.command = std::move(command),
                                                     .label = std::move(label),
                                                     .undo =
                                                         [this, revert = std::move(undo)]() {
                                                             revert();
                                                             m_application.session().set_dirty();
                                                         },
                                                     .redo =
                                                         [this, reapply = std::move(redo)]() {
                                                             reapply();
                                                             m_application.session().set_dirty();
                                                         }});
    m_application.session().set_dirty();
}

//=============================================================================================================

// GCC 14 with --coverage -O1 reports moving a JSONValue into a JSONArray as reading the uninitialized storage of the
// variant's inactive vector alternatives (a false positive; no other compiler or optimisation level does), here for
// the JSON arrays of the data read below
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void BrowseCommands::add_recording_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };

    add(CommandEntry{.id = "browse.open",
                     .label = "Open Raw Data",
                     .group = "File",
                     .menu_path = "File/Open Raw Data\xE2\x80\xA6",
                     .default_shortcut = "Ctrl+Shift+O",
                     .description = "Opens a raw data file (FIFF, EDF, BDF, BrainVision) and reads it into memory; its projectors are on, "
                                    "its events are read from <file>-eve.fif or found on the stimulus channel.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The raw data file.")}, {"discard", discard_param()}}, {"file"}),
                     .result = result_of("browse.info of the opened recording"),
                     .ui_hints = file_filters({{"Raw data", "fif;edf;bdf;vhdr"}, {"FIFF", "fif"}}),
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"file", "sample_audvis_raw.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         if (std::optional<CommandError> unsaved = unsaved_error(params)) {
                             return std::unexpected(*unsaved);
                         }
                         if (Expected<void> opened = m_session.open(path_from_utf8(params["file"].to_std_string())); !opened) {
                             return std::unexpected(read_failed(opened.error(), params["file"].to_std_string(), "Open a .fif, .edf, .bdf or .vhdr file."));
                         }
                         m_application.history().clear();
                         return m_application.run("browse.info");
                     }});

    add(CommandEntry{.id = "browse.sample.open",
                     .label = "Open the MNE Sample Data",
                     .group = "File",
                     .menu_path = "File/Open the MNE Sample Data",
                     .description = "Opens sample_audvis_raw.fif of the MNE sample data set: MEG and EEG of auditory and visual stimuli (events 1 to 4).",
                     .kind = CommandKind::Instant,
                     .params = params_of({{"discard", discard_param()}}),
                     .result = result_of("browse.info of the opened recording"),
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"discard", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::filesystem::path sample = browse_sample_raw();
                         if (sample.empty()) {
                             return std::unexpected(CommandError{"not_found", "the MNE sample data are not in resources/data/MNE-sample-data", "Set MNE_DATA or download the MNE sample data."});
                         }
                         return m_application.run("browse.open", JSONObject{{"file", utf8_from_path(sample)}, {"discard", params["discard"].to_bool(false)}});
                     }});

    add(CommandEntry{.id = "browse.close",
                     .label = "Close Raw Data",
                     .group = "File",
                     .menu_path = "File/Close Raw Data",
                     .description = "Closes the recording; refused while work on it is not saved (browse.info lists it) unless discard is true.",
                     .kind = CommandKind::Instant,
                     .params = params_of({{"discard", discard_param()}}),
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"discard", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         if (std::optional<CommandError> unsaved = unsaved_error(params)) {
                             return std::unexpected(*unsaved);
                         }
                         m_session.close();
                         m_application.history().clear();
                         return JSONValue(JSONObject{{"closed", true}});
                     }});

    add(CommandEntry{.id = "browse.info",
                     .label = "File Information",
                     .group = "File",
                     .menu_path = "File/File Information",
                     .description = "The open recording: file, channels by type, sampling rate, samples, duration, bad channels, filter, projectors, "
                                    "events by id, annotations, averages and the noise covariance.",
                     .kind = CommandKind::Status,
                     .result = result_of("{open, file, channels, types, sfreq, first_sample, last_sample, duration, bads, filter, projectors, events, annotations, averages, covariance}"),
                     .effects = EffectObserve,
                     .handler = [this](const JSONObject&) -> CommandOutcome {
                         if (!m_session.is_open()) {
                             return JSONValue(JSONObject{{"open", false}});
                         }
                         const Info& info = m_session.info();
                         JSONObject types;
                         for (int k = 0; k < info.nchan; ++k) {
                             std::string type;
                             try {
                                 type = info.channel_type(k);
                             } catch (const std::invalid_argument&) {
                                 type = "misc";
                             }
                             types[type] = JSONValue(types[type].to_integer() + 1);
                         }
                         JSONObject byId;
                         for (Eigen::Index i = 0; i < m_session.events().rows(); ++i) {
                             const std::string id = std::to_string(m_session.events()(i, 2));
                             byId[id] = JSONValue(byId[id].to_integer() + 1);
                         }
                         JSONArray bads;
                         for (const std::string& bad : m_session.bads()) {
                             bads.append(bad);
                         }
                         JSONObject result{{"open", true},
                                           {"file", utf8_from_path(m_session.file())},
                                           {"channels", info.nchan},
                                           {"types", types},
                                           {"sfreq", m_session.sfreq()},
                                           {"first_sample", m_session.first_sample()},
                                           {"last_sample", m_session.last_sample()},
                                           {"samples", m_session.samples()},
                                           {"duration", m_session.samples() / m_session.sfreq()},
                                           {"bads", bads},
                                           {"filter", raw_filter_json(m_session.filter())},
                                           {"projectors", projectors_json(m_session.projectors())},
                                           {"events", JSONObject{{"count", static_cast<int>(m_session.events().rows())}, {"by_id", byId}}},
                                           {"annotations", static_cast<int>(m_session.annotations().size())},
                                           {"averages", static_cast<int>(m_session.averages().size())},
                                           {"covariance", m_session.covariance().has_value()},
                                           {"stim_channel", m_session.default_stim_channel()},
                                           {"unsaved", unsaved_json(m_session)},
                                           {"layout", m_session.layout_name()}};
                         return JSONValue(result);
                     }});

    const auto sampleNumber = integer("Sample", "Absolute integer sample on the original recording clock.", 0);
    const auto time = number("Time", "Anchor time from the first sample.", "s", 0);
    const auto embedding = JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 1}, {"maxItems", 768}};
    const auto window = params_of({{"begin", sampleNumber}, {"end", sampleNumber}, {"sample", sampleNumber}, {"embedding", embedding}, {"valid", boolean("Valid", "False rejects the entire search.", true)}},
                                  {"begin", "end", "sample", "embedding"});
    const auto query = params_of({{"begin", sampleNumber}, {"end", sampleNumber}, {"sample", sampleNumber}, {"time", time}}, {"begin", "end", "sample", "time"});
    const auto match = params_of({{"begin", sampleNumber}, {"end", sampleNumber}, {"sample", sampleNumber}, {"time", time}, {"similarity", number("Similarity", "Cosine similarity to the query.", {}, -1, 1)}},
                                 {"begin", "end", "sample", "time", "similarity"});
    const JSONObject stringField{{"type", "string"}};
    const JSONObject numeric{{"type", "number"}};
    auto interval = params_of({{"begin", sampleNumber}, {"end", sampleNumber}}, {"begin", "end"});
    interval["additionalProperties"] = true;
    const auto channel = params_of({{"name", stringField}, {"median", numeric}, {"iqr_scale", numeric}}, {"name", "median", "iqr_scale"});
    const auto identity = params_of({{"model_id", stringField}, {"mne_cpp.device", stringField}, {"mne_cpp.weights", stringField}, {"mne_cpp.weights_licence", stringField}, {"mne_cpp.weights_sha256", stringField}, {"mne_cpp.attribution", stringField}, {"feature_id", stringField}, {"dimensions", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 768}}}},
                                    {"model_id", "mne_cpp.device", "mne_cpp.weights", "mne_cpp.weights_licence", "mne_cpp.weights_sha256", "mne_cpp.attribution", "feature_id", "dimensions"});
    auto decode = params_of({{"recording_id", stringField}, {"first_sample", sampleNumber}, {"last_sample", sampleNumber}, {"sfreq", numeric}, {"training", interval}, {"training_end", sampleNumber}, {"held_out", interval}, {"features", identity}, {"channels", JSONObject{{"type", "array"}, {"items", channel}, {"minItems", 1}, {"maxItems", 306}}}},
                            {"recording_id", "first_sample", "last_sample", "sfreq", "training", "training_end", "held_out", "features", "channels"});
    decode["additionalProperties"] = true;
    decode["description"] = "Analyze's analyze.ubm.decode result or just its required fields. Embeddings and decisions are ignored.";
    const JSONObject exampleIdentity{{"model_id", "universal-brain-xtiny-eeg"}, {"mne_cpp.device", "eeg"}, {"mne_cpp.weights", "random initialisation, seed 0"}, {"mne_cpp.weights_licence", "none (random initialisation)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", "mne-cpp.ubm-event-mean/1:7676616393111d80f45a35b09704771bf59a1d3ef927c822057b8f8062aabae4"}, {"dimensions", 2}};
    const JSONObject exampleDecode{{"recording_id", "synthetic_raw.fif"}, {"first_sample", 500}, {"last_sample", 40499}, {"sfreq", 500}, {"training", JSONObject{{"begin", 500}, {"end", 20500}}}, {"training_end", 20500}, {"held_out", JSONObject{{"begin", 20500}, {"end", 40500}}}, {"features", exampleIdentity}, {"channels", JSONArray{JSONObject{{"name", "Cz"}, {"median", 6}, {"iqr_scale", 3}}}}};
    auto matchLimit = JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 255}, {"description", "Maximum matches for query_sample (default 5)."}};
    const auto array = [](const JSONObject& items, int minimum, int maximum) {
        return JSONObject{{"type", "array"}, {"items", items}, {"minItems", minimum}, {"maxItems", maximum}};
    };
    const JSONObject condition{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}};
    const auto classes = array(condition, 2, 16);
    const auto probe = params_of({{"schema", stringField}, {"features", identity}, {"condition_ids", classes}, {"training_end", sampleNumber}, {"shrinkage", numeric}, {"origin", embedding}, {"weights", array(numeric, 1, 768 * 15)}, {"bias", array(numeric, 2, 16)}},
                                 {"schema", "features", "condition_ids", "training_end", "shrinkage", "origin", "weights", "bias"});
    const auto decision = params_of({{"sample", sampleNumber}, {"predicted", condition}, {"scores", array(numeric, 2, 16)}}, {"sample", "predicted", "scores"});
    const auto predictions = params_of({{"recording_id", stringField}, {"first_sample", sampleNumber}, {"last_sample", sampleNumber}, {"sfreq", numeric}, {"features", identity}, {"condition_ids", classes}, {"decisions", array(decision, 2, 64)}},
                                       {"recording_id", "first_sample", "last_sample", "sfreq", "features", "condition_ids", "decisions"});
    auto extraction = params_of({{"predictions", predictions}, {"file", stringField}, {"first_sample", sampleNumber}, {"last_sample", sampleNumber}, {"sfreq", numeric}, {"features", identity}, {"model_sha256", stringField}, {"windows", JSONObject{{"type", "array"}, {"items", window}, {"minItems", 2}, {"maxItems", 64}}}, {"query", query}, {"matches", JSONObject{{"type", "array"}, {"items", match}, {"minItems", 1}, {"maxItems", 63}}}},
                                {"file", "first_sample", "last_sample", "sfreq", "features", "model_sha256"});
    const auto& fields = extraction["properties"].to_object();
    const JSONObject vectors{{"properties", fields.without({"query", "matches"})}, {"additionalProperties", false}, {"required", JSONArray{"windows"}}};
    const JSONObject ranking{{"properties", fields.without({"windows"})}, {"additionalProperties", false}, {"required", JSONArray{"query", "matches"}}};
    extraction["oneOf"] = JSONArray{vectors, ranking};
    add_computation(CommandEntry{.id = "browse.ubm.extract",
                                 .label = "Extract UBM Embeddings",
                                 .group = "Search",
                                 .description = "Encode offline [-2, 6) s windows from the original recording with a trusted local ONNX export and Analyze's training calibration. "
                                                "Return pooled [0, 1) s windows or set query_sample to return browse.ubm.search rankings instead, with provenance. Pass the frozen probe and include condition_ids and shrinkage in decode for chronological predictions with scores in condition order. "
                                                "Review predictions before passing them as decode to browse.ubm.annotate. No download, fitting or annotation edit.",
                                 .kind = CommandKind::Command,
                                 .params = params_of({{"model", file("Local EEG or MEG .onnx encoder used in Analyze.")},
                                                      {"model_sha256", text("Encoder SHA-256", "Lowercase sha256 from the trusted ONNX export record, not the weights digest.")},
                                                      {"decode", decode},
                                                      {"probe", probe},
                                                      {"samples", JSONObject{{"type", "array"}, {"items", sampleNumber}, {"minItems", 2}, {"maxItems", 64}}},
                                                      {"query_sample", integer("Query sample", "Absolute anchor from samples to rank the other windows by cosine similarity.", 0)},
                                                      {"limit", matchLimit}},
                                                     {"model", "model_sha256", "decode", "samples"}),
                                 .result = std::move(extraction),
                                 .enabled = open,
                                 .effects = EffectConfigure,
                                 .examples = {JSONObject{{"model", "test_only_eeg_moments.onnx"}, {"model_sha256", "4e29955b83079f8502e73b39ce05d4351b5ccb84db750bd845bd0a19e3af4854"}, {"decode", exampleDecode}, {"samples", JSONArray{21500, 22000, 37500}}}}},
                    std::nullopt, extract_embeddings);

    matchLimit["default"] = defaultMatchLimit;
    add(CommandEntry{.id = "browse.ubm.search",
                     .label = "Find Similar Windows",
                     .group = "Search",
                     .description = "Ranks supplied pooled embeddings from one feature recipe by descending cosine similarity, then earlier sample. "
                                    "Use file and clock from browse.info and absolute [begin, end) windows with unique sample anchors. Excludes the query itself.",
                     .kind = CommandKind::Status,
                     .params = params_of({{"file", file("The open recording, exactly as in browse.info.")},
                                          {"first_sample", sampleNumber},
                                          {"last_sample", sampleNumber},
                                          {"sfreq", number("Sampling rate", "Original rate.", "Hz", 0)},
                                          {"query_sample", sampleNumber},
                                          {"windows", JSONObject{{"type", "array"}, {"items", window}, {"minItems", 2}, {"maxItems", 256}}},
                                          {"limit", matchLimit}},
                                         {"file", "first_sample", "last_sample", "sfreq", "query_sample", "windows"}),
                     .result = params_of({{"query", query}, {"matches", JSONObject{{"type", "array"}, {"items", match}, {"minItems", 1}, {"maxItems", 255}}}}, {"query", "matches"}),
                     .enabled = open,
                     .effects = EffectObserve,
                     .examples = {JSONObject{{"file", "sample_audvis_raw.fif"}, {"first_sample", 25800}, {"last_sample", 192599}, {"sfreq", 600.614990234375}, {"query_sample", 25800}, {"windows", JSONArray{JSONObject{{"begin", 25800}, {"end", 26401}, {"sample", 25800}, {"embedding", JSONArray{1, 0}}}, JSONObject{{"begin", 26401}, {"end", 27002}, {"sample", 26401}, {"embedding", JSONArray{3, 4}}}}}}},
                     .handler = [&session](const JSONObject& params) { return search_embeddings(session, params, params["query_sample"], params["limit"].to_int()); }});

    add(CommandEntry{.id = "browse.data",
                     .label = "Read Data",
                     .group = "File",
                     .description = "The samples of a time span as the traces show them (filtered with the active filter, projected with the projectors that "
                                    "are on) or as recorded; at most 2,000,000 values.",
                     .kind = CommandKind::Status,
                     .params = params_of({{"start", number("Start", "Start in seconds from the first sample.", "s", 0.0)},
                                          {"duration", number("Duration", "Length in seconds.", "s", 0.0, {}, 1.0)},
                                          {"channels", list_of("Channels", "Channel names; all channels if none are given.", JSONObject{{"type", "string"}})},
                                          {"processed", boolean("Processed", "Filtered and projected as the traces show them; otherwise as recorded.", true)}},
                                         {"start"}),
                     .result = result_of("{sfreq, first_sample, channels, data: one array of samples per channel}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .examples = {JSONObject{{"start", 10.0}, {"duration", 1.0}, {"channels", JSONArray{"MEG 0113", "EEG 001"}}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const double sfreq = m_session.sfreq();
                         const int first = m_session.first_sample() + static_cast<int>(std::lround(params["start"].to_double() * sfreq));
                         const int count = std::max(1, static_cast<int>(std::lround(params["duration"].to_double(1.0) * sfreq)));
                         const int last = std::min(first + count - 1, m_session.last_sample());
                         if (first > m_session.last_sample()) {
                             return std::unexpected(invalid("the start lies after the end of the recording", "browse.info gives the duration of the recording in seconds."));
                         }
                         std::vector<int> rows;
                         const StringList names = strings_of(params["channels"]);
                         if (names.empty()) {
                             for (int k = 0; k < m_session.info().nchan; ++k) {
                                 rows.push_back(k);
                             }
                         }
                         for (const std::string& name : names) {
                             const int k = m_session.info().channelIndex(name);
                             if (k < 0) {
                                 return std::unexpected(invalid(std::format("there is no channel {}", name), "Use a channel name of the recording, e.g. MEG 0113; browse.data without channels lists them all."));
                             }
                             rows.push_back(k);
                         }
                         if (static_cast<long long>(rows.size()) * (last - first + 1) > 2'000'000) {
                             return std::unexpected(invalid("more than 2,000,000 values asked for", "Ask for fewer channels or a shorter span."));
                         }
                         const Eigen::MatrixXd data = params["processed"].to_bool(true) ? m_session.segment(first, last)
                                                                                        : m_session.data().middleCols(first - m_session.first_sample(), last - first + 1);
                         JSONArray channels;
                         JSONArray values;
                         for (const int k : rows) {
                             channels.append(m_session.info().ch_names[static_cast<std::size_t>(k)]);
                             JSONArray row;
                             for (Eigen::Index t = 0; t < data.cols(); ++t) {
                                 row.append(data(k, t));
                             }
                             values.append(std::move(row));
                         }
                         return JSONValue(JSONObject{{"sfreq", sfreq}, {"first_sample", first}, {"channels", channels}, {"data", values}});
                     }});

    add(CommandEntry{.id = "browse.raw.save",
                     .label = "Save Raw Data",
                     .group = "File",
                     .menu_path = "File/Save Raw Data\xE2\x80\xA6",
                     .default_shortcut = "Ctrl+Shift+S",
                     .description = "Saves the recording as a raw FIFF file with the bad channels, projectors and annotations, as raw.save: filtered with "
                                    "the active filter (as the traces show it) and projected with the projectors that are on if asked. As in MNE-Python a "
                                    "projector is stored active only if it was applied; projectors that are off are stored inactive (MNE-Python applies "
                                    "them by default) unless they are left out.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The raw FIFF file to write, e.g. sample_filt_raw.fif.")},
                                          {"filtered", boolean("Filtered", "Apply the active filter; without an active filter the data are saved as recorded.", true)},
                                          {"projected", boolean("Projected", "Apply the projectors that are on.", false)},
                                          {"drop_off", boolean("Leave out projectors that are off", "MNE-Python applies stored projectors by default.", false)},
                                          {"precision", choice("Precision", "32-bit (MNE-Python's default) or 64-bit samples.", {"single", "double"}, "single")},
                                          {"tmin", number("From", "Only from this time on, in s from the first sample, as raw.crop(tmin, tmax); the span tool's Save as.", "s", 0.0)},
                                          {"tmax", number("To", "Only up to this time (included), in s from the first sample.", "s", 0.0)}},
                                         {"file"}),
                     .result = result_of("{file, summary, filtered: the band or none, projectors: {applied, inactive, left_out}, annotations, bads}"),
                     .ui_hints = file_filters({{"Raw FIFF", "fif"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_filt_raw.fif"}, {"filtered", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         const bool filtered = params["filtered"].to_bool(true) && m_session.filter().applies();
                         const bool projected = params["projected"].to_bool(false);
                         const bool dropOff = params["drop_off"].to_bool(false);
                         // A span as raw.crop(tmin, tmax): the samples round(tmin * sfreq) to round(tmax * sfreq), both included
                         std::optional<std::pair<int, int>> range;
                         if (params.contains("tmin") || params.contains("tmax")) {
                             const int last = m_session.first_sample() + static_cast<int>(m_session.data().cols()) - 1;
                             const int from = m_session.first_sample() + static_cast<int>(std::lround(params["tmin"].to_double(0.0) * m_session.sfreq()));
                             const int to = params.contains("tmax") ? m_session.first_sample() + static_cast<int>(std::lround(params["tmax"].to_double() * m_session.sfreq())) : last;
                             if (to < from || to > last) {
                                 return std::unexpected(invalid(std::format("the span {:g}..{:g} s is not within the recording", params["tmin"].to_double(0.0), params["tmax"].to_double()),
                                                                "browse.info gives the duration of the recording in seconds; tmin and tmax lie within it."));
                             }
                             range = std::pair{from, to};
                         }
                         if (Expected<void> written =
                                 m_session.write_raw(path_from_utf8(path), filtered, projected, params["precision"].to_std_string() == "double", dropOff, range);
                             !written) {
                             return std::unexpected(failed(written.error(), "Write into a folder that exists and that you may write in."));
                         }
                         int on = 0;
                         int off = 0;
                         for (const Projection& proj : m_session.projectors()) {
                             (proj.active ? on : off) += 1;
                         }
                         const RawFilter& filter = m_session.filter();
                         const bool bandStop = filter.highpass > 0.0 && filter.lowpass > 0.0 && filter.highpass > filter.lowpass;
                         std::string band = !filtered ? std::string()
                             : bandStop               ? std::format("band-stop {:g}\xE2\x80\x93{:g} Hz", filter.lowpass, filter.highpass)
                                                      : (filter.highpass > 0.0 ? std::format("{:g}", filter.highpass) : std::string("0")) + "\xE2\x80\x93" +
                                 (filter.lowpass > 0.0 ? std::format("{:g} Hz", filter.lowpass) : std::string("Nyquist"));
                         if (filtered && !filter.notch.empty()) {
                             band += std::format(", notch {:g} Hz", filter.notch.front());
                         }
                         const int applied = projected ? on : 0;
                         const int inactive = (projected ? 0 : on) + (dropOff ? 0 : off);
                         const std::string summary =
                             std::format("{}: {}, projectors {} applied and {} stored inactive{}, {} annotations", utf8_from_path(path_from_utf8(path).filename()),
                                         filtered ? "filtered " + band : std::string("unfiltered"), applied, inactive, dropOff && off > 0 ? std::format(" ({} left out)", off) : std::string(),
                                         m_session.annotations().size());
                         return JSONValue(JSONObject{{"summary", summary},
                                                     {"file", path},
                                                     {"filtered", filtered ? JSONValue(raw_filter_json(filter)) : JSONValue(nullptr)},
                                                     {"projectors", JSONObject{{"applied", applied}, {"inactive", inactive}, {"left_out", dropOff ? off : 0}}},
                                                     {"annotations", static_cast<int>(m_session.annotations().size())},
                                                     {"bads", static_cast<int>(m_session.bads().size())}});
                     }});
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

//=============================================================================================================

void BrowseCommands::add_view_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };

    add(CommandEntry{.id = "browse.view",
                     .label = "Show Time Span",
                     .group = "View",
                     .menu_path = "View/Show Time Span\xE2\x80\xA6",
                     .description = "Shows the traces from a start time for a duration (the zoom); kept within the recording.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"start", number("Start", "Start in seconds from the first sample.", "s", 0.0)},
                                          {"duration", number("Duration", "Length of the window in seconds.", "s", 0.1, 600.0)}}),
                     .result = result_of("{start, duration}"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"start", 30.0}, {"duration", 10.0}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         view.start = params["start"].to_double(view.start);
                         view.duration = params["duration"].to_double(view.duration);
                         if (Expected<void> set = m_session.set_view(view); !set) {
                             return std::unexpected(failed(set.error(), "Give a start within the recording (browse.info gives its duration) and a positive duration."));
                         }
                         return JSONValue(JSONObject{{"start", m_session.view().start}, {"duration", m_session.view().duration}});
                     }});

    add(CommandEntry{.id = "browse.scroll",
                     .label = "Scroll",
                     .group = "View",
                     .description = "Scrolls the traces by pages (the window length) and seconds; negative values go back.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"pages", number("Pages", "Pages to scroll.", {}, {}, {}, 0.0)}, {"seconds", number("Seconds", "Seconds to scroll.", "s", {}, {}, 0.0)}}),
                     .result = result_of("{start, duration}"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"pages", 1.0}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         view.start += params["pages"].to_double() * view.duration + params["seconds"].to_double();
                         std::ignore = m_session.set_view(view);
                         return JSONValue(JSONObject{{"start", m_session.view().start}, {"duration", m_session.view().duration}});
                     }});
    for (const auto& [id, label, pages, shortcut] : {std::tuple{"browse.page.next", "Next Page", 1.0, "PgDown"}, std::tuple{"browse.page.previous", "Previous Page", -1.0, "PgUp"}}) {
        add(CommandEntry{.id = id,
                         .label = label,
                         .group = "View",
                         .menu_path = std::string("View/") + label,
                         .default_shortcut = shortcut,
                         .description = std::format("Scrolls the traces by {} page.", pages > 0 ? "one" : "minus one"),
                         .kind = CommandKind::Instant,
                         .ui_hints = JSONObject{{"reveals", "raw"}},
                         .enabled = open,
                         .effects = EffectConfigure,
                         .handler = [this, pages](const JSONObject&) -> CommandOutcome { return m_application.run("browse.scroll", JSONObject{{"pages", pages}}); }});
    }

    std::vector<Property> scales;
    const std::map<std::string, std::pair<std::string, std::string>> units{{"grad", {"fT/cm", "Gradiometers"}}, {"mag", {"fT", "Magnetometers"}}, {"eeg", {"uV", "EEG"}}, {"eog", {"uV", "EOG"}}, {"ecg", {"mV", "ECG"}}, {"emg", {"mV", "EMG"}}, {"stim", {"", "Stimulus"}}, {"misc", {"", "Miscellaneous"}}};
    for (const auto& [type, value] : browse_default_scales()) {
        const auto& [unit, name] = units.at(type);
        scales.emplace_back(type, number(name, std::format("Amplitude at the edge of a channel's lane{}.", unit.empty() ? std::string() : " in " + unit), unit, 0.0));
    }
    add(CommandEntry{.id = "browse.scales",
                     .label = "Scales",
                     .group = "View",
                     .menu_path = "Adjust/Scales\xE2\x80\xA6",
                     .description = "The amplitude of the traces by channel type, as the scales dialog of mne_browse_raw (fT/cm, fT, uV, mV).",
                     .kind = CommandKind::Command,
                     .params = params_of(scales),
                     .result = result_of("the scales by type"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"grad", 800.0}, {"mag", 2000.0}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         if (view.scales.empty()) {
                             view.scales = browse_default_scales();
                         }
                         for (const auto& [type, value] : browse_default_scales()) {
                             if (const std::optional<double> scale = optional_number(params, type)) {
                                 if (*scale <= 0.0) {
                                     return std::unexpected(invalid(std::format("the scale of {} must be positive", type), "Give the height of a trace in the unit of its channel type, e.g. grad 400 (fT/cm)."));
                                 }
                                 view.scales[type] = *scale;
                             }
                         }
                         if (Expected<void> set = m_session.set_view(view); !set) {
                             return std::unexpected(failed(set.error(), "Give positive scales of the channel types grad, mag, eeg, eog, ecg, emg, misc and stim."));
                         }
                         JSONObject result;
                         for (const auto& [type, value] : m_session.view().scales) {
                             result.insert(type, value);
                         }
                         return JSONValue(result);
                     }});

    add(CommandEntry{.id = "browse.selection",
                     .label = "Channel Selection",
                     .group = "View",
                     .menu_path = "Adjust/Channel Selection\xE2\x80\xA6",
                     .description = "Shows the channels of a selection: All, a channel type or a group of mne_browse_raw's selection file (e.g. Left-temporal).",
                     .kind = CommandKind::Command,
                     .params = params_of({{"name", text("Selection", "The selection, e.g. 'All', 'EEG' or 'Left-temporal'.", "All")}}, {"name"}),
                     .result = result_of("{name, channels, selections}"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"name", "Left-temporal"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         view.selection = params["name"].to_std_string();
                         if (Expected<void> set = m_session.set_view(view); !set) {
                             JSONArray names;
                             for (const auto& [name, channels] : m_session.selections()) {
                                 names.append(name);
                             }
                             std::string list;
                             for (const auto& [name, channels] : m_session.selections()) {
                                 list += (list.empty() ? "" : ", ") + name;
                             }
                             return std::unexpected(failed(set.error(), "The selections are " + list + "."));
                         }
                         JSONArray selections;
                         int channels = 0;
                         for (const auto& [name, members] : m_session.selections()) {
                             selections.append(name);
                             channels = name == m_session.view().selection ? static_cast<int>(members.size()) : channels;
                         }
                         return JSONValue(JSONObject{{"name", m_session.view().selection}, {"channels", channels}, {"selections", selections}});
                     }});

    add(CommandEntry{.id = "browse.display",
                     .label = "Display Options",
                     .group = "View",
                     .menu_path = "View/Display Options\xE2\x80\xA6",
                     .description = "Butterfly mode (the channels of a type in one lane), hidden bad channels, events and annotations on the traces.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"butterfly", boolean("Butterfly", "Overlay the channels of a type in one lane.")},
                                          {"hide_bads", boolean("Hide bad channels", "Hide the bad channels.")},
                                          {"events", boolean("Events", "Show the events.")},
                                          {"annotations", boolean("Annotations", "Show the annotations.")}}),
                     .result = result_of("{butterfly, hide_bads, events, annotations}"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"butterfly", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         view.butterfly = params["butterfly"].to_bool(view.butterfly);
                         view.hide_bads = params["hide_bads"].to_bool(view.hide_bads);
                         view.events = params["events"].to_bool(view.events);
                         view.annotations = params["annotations"].to_bool(view.annotations);
                         std::ignore = m_session.set_view(view);
                         const BrowseView& now = m_session.view();
                         return JSONValue(JSONObject{{"butterfly", now.butterfly}, {"hide_bads", now.hide_bads}, {"events", now.events}, {"annotations", now.annotations}});
                     }});

    std::vector<std::string> ids;
    for (const BrowseStep& step : browse_steps()) {
        ids.push_back(step.id);
    }
    add(CommandEntry{.id = "browse.step",
                     .label = "Go to Step",
                     .group = "View",
                     .description = "Goes to a step of the workflow: its tile comes forward and its panel opens.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"step", choice("Step", "The step.", ids, "data")}}, {"step"}),
                     .result = result_of("{step}"),
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"step", "filter"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         m_step = params["step"].to_std_string();
                         if (m_stepListener) {
                             m_stepListener(m_step);
                         }
                         return JSONValue(JSONObject{{"step", m_step}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_bad_channel_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };
    const auto change = [this](std::string label, StringList before) {
        StringList after = m_session.bads();
        return viz::UndoableChange{.label = std::move(label),
                                   .undo = [this, bads = std::move(before)]() { std::ignore = m_session.set_bads(bads); },
                                   .redo = [this, bads = std::move(after)]() { std::ignore = m_session.set_bads(bads); }};
    };

    add_undoable(CommandEntry{.id = "browse.bads.set",
                              .label = "Mark Bad Channel",
                              .group = "Bad channels",
                              .description = "Marks a channel bad or good; a click on a channel name does it. Bad channels are left out of the projectors, "
                                             "the rejection and the covariance, as in mne_browse_raw and MNE-Python.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"channel", text("Channel", "The channel name, e.g. 'MEG 2443'.")}, {"bad", boolean("Bad", "Bad or good.", true)}}, {"channel"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"channel", "MEG 0113"}, {"bad", true}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     const std::string channel = params["channel"].to_std_string();
                     const bool bad = params["bad"].to_bool(true);
                     StringList before = m_session.bads();
                     Expected<bool> set = m_session.set_bad(channel, bad);
                     if (!set) {
                         return std::unexpected(failed(set.error(), "Use a channel name of the recording, e.g. MEG 0113; browse.data without channels lists them all."));
                     }
                     return change(std::format("Mark {} {}", channel, bad ? "bad" : "good"), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.bads.replace",
                              .label = "Set Bad Channels",
                              .group = "Bad channels",
                              .menu_path = "Edit/Set Bad Channels\xE2\x80\xA6",
                              .description = "Replaces the bad channels with a list; an empty list marks every channel good.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"channels", list_of("Channels", "The bad channels.", JSONObject{{"type", "string"}})}}, {"channels"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"channels", JSONArray{"MEG 2443", "EEG 053"}}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     StringList before = m_session.bads();
                     if (Expected<void> set = m_session.set_bads(strings_of(params["channels"])); !set) {
                         return std::unexpected(failed(set.error(), "Use a channel name of the recording, e.g. MEG 0113; browse.data without channels lists them all."));
                     }
                     return change(std::format("Set {} bad channels", m_session.bads().size()), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.bads.load",
                              .label = "Load Bad Channels",
                              .group = "Bad channels",
                              .menu_path = "File/Load Bad Channels\xE2\x80\xA6",
                              .description = "Replaces the bad channels with those of a text file, one name per line (mne_mark_bad_channels, raw.load_bad_channels).",
                              .kind = CommandKind::Dialog,
                              .params = params_of({{"file", file("The bad channel file.")}}, {"file"}),
                              .ui_hints = file_filters({{"Bad channel lists", "txt;bad"}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"file", "sample_audvis_raw-bads.txt"}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Expected<StringList> bads = m_session.read_bads(path_from_utf8(params["file"].to_std_string()));
                     if (!bads) {
                         return std::unexpected(read_failed(bads.error(), params["file"].to_std_string(), "Load a text file with one channel name per line (as browse.bads.save writes it) or a FIFF file."));
                     }
                     StringList before = m_session.bads();
                     std::ignore = m_session.set_bads(*bads);
                     return change(std::format("Load {} bad channels", bads->size()), std::move(before));
                 });

    add(CommandEntry{.id = "browse.bads.save",
                     .label = "Save Bad Channels",
                     .group = "Bad channels",
                     .menu_path = "File/Save Bad Channels\xE2\x80\xA6",
                     .description = "Writes the bad channels to a text file, one name per line, as mne_mark_bad_channels and raw.load_bad_channels read it.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The bad channel file to write.")}}, {"file"}),
                     .result = result_of("{file, bads}"),
                     .ui_hints = file_filters({{"Bad channel lists", "txt;bad"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_raw-bads.txt"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_bads(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Write into a folder that exists and that you may write in."));
                         }
                         return JSONValue(JSONObject{{"file", path}, {"bads", static_cast<int>(m_session.bads().size())}});
                     }});

    add(CommandEntry{.id = "browse.bads.apply",
                     .label = "Apply Bad Channels",
                     .group = "Bad channels",
                     .menu_path = "File/Apply Bad Channels\xE2\x80\xA6",
                     .description = "Writes the bad channels into the open FIFF file in place, as MNE-C's mne_mark_bad_channels and mne_browse_raw's "
                                    "File/Apply bad channels: only the list of bad channels changes, the data, annotations, projectors and events keep "
                                    "their bytes. Changing the file needs confirm: true; browse.bads.copy writes a copy instead.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"confirm", boolean("Confirm", "Change the open file; nothing is written without it.", false)}}),
                     .result = result_of("{file, bads, summary}"),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"confirm", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string target = utf8_from_path(m_session.file());
                         if (!params["confirm"].to_bool(false)) {
                             return std::unexpected(CommandError{"needs_confirmation",
                                                                 std::format("Apply Bad Channels changes {} in place: its bad channels become {}", target,
                                                                             m_session.bads().empty() ? std::string("none") : join(m_session.bads(), ", ")),
                                                                 "Run it again with confirm: true, or write a copy with browse.bads.copy."});
                         }
                         if (Expected<void> written = m_session.apply_bads(); !written) {
                             return std::unexpected(failed(written.error(), "Write a copy with browse.bads.copy, or save the data with browse.raw.save."));
                         }
                         return JSONValue(JSONObject{{"file", target},
                                                     {"bads", static_cast<int>(m_session.bads().size())},
                                                     {"summary", std::format("{} bad channels written into {}", m_session.bads().size(), utf8_from_path(m_session.file().filename()))}});
                     }});

    add(CommandEntry{.id = "browse.bads.copy",
                     .label = "Copy with Bad Channels",
                     .group = "Bad channels",
                     .menu_path = "File/Copy with Bad Channels\xE2\x80\xA6",
                     .description = "Writes a copy of the open FIFF file with the bad channels: the file as it is, with only its list of bad channels "
                                    "replaced (data in their original format, annotations, projectors and events unchanged).",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The copy to write, e.g. sample_bads_raw.fif.")}}, {"file"}),
                     .result = result_of("{file, bads, summary}"),
                     .ui_hints = file_filters({{"Raw FIFF", "fif"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_bads_raw.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.apply_bads(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Write into a folder that exists and that you may write in."));
                         }
                         return JSONValue(JSONObject{{"file", path},
                                                     {"bads", static_cast<int>(m_session.bads().size())},
                                                     {"summary", std::format("{} with {} bad channels", path, m_session.bads().size())}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_filter_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };
    const auto warning = [this](const RawFilter& filter) {
        const std::string text = browse_filter_warning(filter, m_session.sfreq(), m_session.samples());
        if (!text.empty()) {
            Log::warning("[BrowseCommands::add_filter_commands] {}", text);
        }
        return text.empty() ? text : ". Warning: " + text;
    };
    const auto change = [this](std::string label, RawFilter before) {
        RawFilter after = m_session.filter();
        return viz::UndoableChange{.label = std::move(label),
                                   .undo = [this, filter = std::move(before)]() { std::ignore = m_session.set_filter(filter); },
                                   .redo = [this, filter = std::move(after)]() { std::ignore = m_session.set_filter(filter); }};
    };

    add_undoable(CommandEntry{.id = "browse.filter",
                              .label = "Filter",
                              .group = "Filter",
                              .menu_path = "Adjust/Filter\xE2\x80\xA6",
                              .default_shortcut = "Ctrl+Shift+F",
                              .description = "Low-pass, high-pass, band-pass or band-stop filter and notch filter of the traces, averages, covariances and saved "
                                             "data, as raw.filter(l_freq=highpass, h_freq=lowpass, ...) and raw.notch_filter(notch, ...): the design family "
                                             "with its parameters (FIR window method: firwin or firwin2, Hamming, Hann, Blackman or Kaiser window, length, "
                                             "transition bandwidths; FIR equiripple: ripple and attenuation targets; IIR Butterworth, Chebyshev I and II, "
                                             "elliptic, Bessel: order or the least order for gpass and gstop), the phase (zero, zero-double, linear, minimum, "
                                             "minimum-half; IIR zero or forward), the notch (fir: notch width and transition; iir: Q). Unchanged parameters keep "
                                             "their value; 0 turns a band edge off; the defaults are MNE-Python's.",
                              .kind = CommandKind::Command,
                              .params = browse_filter_parameters(),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"active", true}},
                                           JSONObject{{"band", "lowpass"}, {"lowpass", 40.0}, {"family", "butter"}, {"order", 4}, {"phase", "zero"}},
                                           JSONObject{{"family", "fir_window"}, {"window", "kaiser"}, {"kaiser_beta", 8.6}, {"phase", "minimum"}},
                                           JSONObject{{"notch", JSONArray{60.0, 120.0, 180.0}}, {"notch_method", "iir"}, {"notch_quality", 30.0}}}},
                 [this, change, warning](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     RawFilter before = m_session.filter();
                     Expected<RawFilter> filter = apply_browse_filter_params(before, params, m_session.sfreq());
                     if (!filter) {
                         return std::unexpected(failed(filter.error(), "Use the names of the parameter schema."));
                     }
                     const std::string caution = warning(*filter);
                     if (Expected<void> set = m_session.set_filter(*filter); !set) {
                         return std::unexpected(failed(set.error(), "Keep the edges between 0 and Nyquist, the transitions inside the band and the FIR length "
                                                                    "long enough for the transitions."));
                     }
                     const RawFilter& now = m_session.filter();
                     std::string label = now.active ? "Filter" : "Filter (off)";
                     label += now.highpass > 0.0 ? std::format(" {:g}", now.highpass) : std::string(" DC");
                     label += now.lowpass > 0.0 ? std::format("-{:g} Hz", now.lowpass) : std::string(" Hz high-pass");
                     label += std::format(", {}", filter_family_name(now.design.family));
                     if (!now.notch.empty()) {
                         label += std::format(", notch {:g} Hz", now.notch.front());
                     }
                     return change(label + caution, std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.filter.toggle",
                              .label = "Filter On or Off",
                              .group = "Filter",
                              .menu_path = "Adjust/Filter On or Off",
                              .default_shortcut = "Ctrl+F",
                              .description = "Turns the filter on or off.",
                              .kind = CommandKind::Instant,
                              .enabled = open,
                              .effects = EffectConfigure},
                 [this, change, warning](const JSONObject&) -> std::expected<viz::UndoableChange, CommandError> {
                     RawFilter filter = m_session.filter();
                     RawFilter before = filter;
                     filter.active = !filter.active;
                     const std::string caution = filter.active ? warning(filter) : std::string();
                     if (Expected<void> set = m_session.set_filter(filter); !set) {
                         return std::unexpected(failed(set.error(), "Design a filter with browse.filter first."));
                     }
                     return change(filter.active ? "Filter on" + caution : "Filter off", std::move(before));
                 });

    add(CommandEntry{.id = "browse.filter.response",
                     .label = "Filter Response",
                     .group = "Filter",
                     .description = "The designed filters and their characteristics computed from the coefficients: for the band filter and the notch the "
                                    "design, pass and stop bands, transition bandwidths, taps and length or order, poles and sections, the -3 dB and -6 dB "
                                    "frequencies, pass-band ripple, stop-band attenuation, group delay, causality, largest pole radius, ringing and "
                                    "warnings; the gain of both at the edges and line frequencies; with coefficients the taps or second-order sections.",
                     .kind = CommandKind::Status,
                     .params = params_of({{"coefficients", boolean("Coefficients", "Include the FIR taps or the second-order sections [b0, b1, b2, 1, a1, a2].", false)}}),
                     .result = result_of("{filter, sfreq, band, notch, gain_db} or {filter, sfreq, problem}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .examples = {JSONObject{{"coefficients", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         JSONObject report = browse_filter_report(m_session);
                         if (params["coefficients"].to_bool(false)) {
                             if (const Expected<RawFilterDesign> designed = design_raw_filter(m_session.sfreq(), m_session.filter())) {
                                 for (const auto& [key, part] : {std::pair{"band", &designed->band}, {"notch", &designed->notch}}) {
                                     if (!*part || !report[key].is_object()) {
                                         continue;
                                     }
                                     const DesignedFilter& designedPart = **part;
                                     JSONObject entry = report[key].to_object();
                                     if (designedPart.is_fir()) {
                                         JSONArray taps;
                                         for (Eigen::Index i = 0; i < designedPart.fir.size(); ++i) {
                                             taps.append(designedPart.fir(i));
                                         }
                                         entry.insert("coefficients", taps);
                                     } else {
                                         JSONArray sos;
                                         for (const IIRBiquad& section : designedPart.sos) {
                                             sos.append(JSONArray{section.b0, section.b1, section.b2, 1.0, section.a1, section.a2});
                                         }
                                         entry.insert("sos", sos);
                                     }
                                     report[key] = JSONValue(entry);
                                 }
                             }
                         }
                         return JSONValue(report);
                     }});
}

//=============================================================================================================

void BrowseCommands::add_event_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };
    const auto change = [this](std::string label, Eigen::MatrixXi before) {
        Eigen::MatrixXi after = m_session.events();
        return viz::UndoableChange{.label = std::move(label),
                                   .undo = [this, events = std::move(before)]() { m_session.set_events(events); },
                                   .redo = [this, events = std::move(after)]() { m_session.set_events(events); }};
    };

    add_undoable(CommandEntry{.id = "browse.events.find",
                              .label = "Find Events",
                              .group = "Events",
                              .menu_path = "Process/Find Events",
                              .description = "Finds the events of a stimulus channel as mne.find_events with its defaults (onsets of increasing steps, at least 2 samples) and "
                                             "replaces the events.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"stim_channel", text("Stimulus channel", "The channel; empty for STI 101 or STI 014.", "")}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"stim_channel", "STI 014"}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Eigen::MatrixXi before = m_session.events();
                     Expected<int> found = m_session.find_events(params["stim_channel"].to_std_string());
                     if (!found) {
                         return std::unexpected(failed(found.error(), "Name a stimulus channel of the recording, e.g. STI 014, or leave stim_channel empty for the default."));
                     }
                     return change(std::format("Find {} events", *found), std::move(before));
                 });

    add(CommandEntry{.id = "browse.events.list",
                     .label = "List Events",
                     .group = "Events",
                     .description = "The events: index, absolute sample, time from the first sample, value before and id, optionally of one id only; "
                                    "and every id with its name and number of events.",
                     .kind = CommandKind::Status,
                     .params = params_of({{"id", integer("Id", "Only events of this id; 0 for all.", 0.0, 0)},
                                          {"offset", integer("Offset", "First event listed.", 0.0, 0)},
                                          {"limit", integer("Limit", "Events listed at most.", 1.0, 1000)}}),
                     .result = result_of("{count, ids: [{id, name, events}], events: [{index, sample, time, before, id}]}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .examples = {JSONObject{{"id", 1}, {"limit", 10}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const int id = static_cast<int>(params["id"].to_integer());
                         const auto offset = static_cast<std::size_t>(params["offset"].to_integer());
                         const auto limit = static_cast<std::size_t>(params["limit"].to_integer(1000));
                         JSONArray list;
                         std::size_t matching = 0;
                         const Eigen::MatrixXi& events = m_session.events();
                         for (Eigen::Index i = 0; i < events.rows(); ++i) {
                             if (id != 0 && events(i, 2) != id) {
                                 continue;
                             }
                             if (matching >= offset && list.size() < limit) {
                                 list.append(JSONObject{{"index", static_cast<int>(i)},
                                                        {"sample", events(i, 0)},
                                                        {"time", (events(i, 0) - m_session.first_sample()) / m_session.sfreq()},
                                                        {"before", events(i, 1)},
                                                        {"id", events(i, 2)}});
                             }
                             ++matching;
                         }
                         return JSONValue(JSONObject{{"count", static_cast<int>(matching)}, {"ids", event_ids_json(m_session)}, {"events", list}});
                     }});

    add_undoable(CommandEntry{.id = "browse.events.add",
                              .label = "Add Event",
                              .group = "Events",
                              .menu_path = "Edit/Add Event\xE2\x80\xA6",
                              .description = "Adds an event by hand at a time (s from the first sample) or an absolute sample, as mne_browse_raw's user-defined events.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"time", number("Time", "Time in seconds from the first sample.", "s", 0.0)},
                                                   {"sample", integer("Sample", "Absolute sample, instead of the time.")},
                                                   {"id", integer("Id", "The event id.", 1.0, 1)}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"time", 12.5}, {"id", 7}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     int sample = 0;
                     if (params.contains("sample")) {
                         sample = static_cast<int>(params["sample"].to_integer());
                     } else if (params.contains("time")) {
                         sample = m_session.first_sample() + static_cast<int>(std::lround(params["time"].to_double() * m_session.sfreq()));
                     } else {
                         return std::unexpected(invalid("an event needs a time or a sample", "Pass time (s from the first sample) or sample."));
                     }
                     Eigen::MatrixXi before = m_session.events();
                     const int id = static_cast<int>(params["id"].to_integer(1));
                     if (Expected<int> added = m_session.add_event(sample, id); !added) {
                         return std::unexpected(failed(added.error(), "Place the event within the recording; browse.info gives its first and last sample."));
                     }
                     return change(std::format("Add event {} at {:.3f} s", id, (sample - m_session.first_sample()) / m_session.sfreq()), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.events.remove",
                              .label = "Remove Event",
                              .group = "Events",
                              .description = "Removes an event by its index (browse.events.list).",
                              .kind = CommandKind::Command,
                              .params = params_of({{"index", integer("Index", "The event.", 0.0)}}, {"index"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"index", 0}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Eigen::MatrixXi before = m_session.events();
                     Expected<Eigen::RowVector3i> removed = m_session.remove_event(static_cast<int>(params["index"].to_integer()));
                     if (!removed) {
                         return std::unexpected(failed(removed.error(), "browse.events.list gives the indices of the events."));
                     }
                     return change(std::format("Remove event {} at {:.3f} s", (*removed)(2), ((*removed)(0) - m_session.first_sample()) / m_session.sfreq()), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.events.edit",
                              .label = "Edit Event",
                              .group = "Events",
                              .description = "Changes the id or the time of an event.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"index", integer("Index", "The event.", 0.0)},
                                                   {"id", integer("Id", "The new id.", 1.0)},
                                                   {"time", number("Time", "The new time in seconds from the first sample.", "s", 0.0)}},
                                                  {"index"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"index", 0}, {"id", 9}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     const auto index = static_cast<Eigen::Index>(params["index"].to_integer());
                     Eigen::MatrixXi before = m_session.events();
                     if (index < 0 || index >= before.rows()) {
                         return std::unexpected(invalid(std::format("there is no event {} ({} events)", index, before.rows()), "browse.events.list gives the indices of the events."));
                     }
                     Eigen::MatrixXi events = before;
                     if (params.contains("id")) {
                         events(index, 2) = static_cast<int>(params["id"].to_integer());
                     }
                     if (params.contains("time")) {
                         const int sample = m_session.first_sample() + static_cast<int>(std::lround(params["time"].to_double() * m_session.sfreq()));
                         if (sample > m_session.last_sample()) {
                             return std::unexpected(invalid("the time lies after the end of the recording", "browse.info gives the duration of the recording in seconds."));
                         }
                         events(index, 0) = sample;
                     }
                     m_session.set_events(events);
                     return change(std::format("Edit event {}", index), std::move(before));
                 });

    add(CommandEntry{.id = "browse.events.jump",
                     .label = "Jump to Event",
                     .group = "Events",
                     .menu_path = "View/Next Event",
                     .default_shortcut = "Ctrl+Right",
                     .description = "Centres the traces on an event: by index, or the next or previous one (of an id) after the middle of the window.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"index", integer("Index", "The event; -1 for next or previous.", -1.0, -1)},
                                          {"direction", choice("Direction", "Without an index: the next or the previous event.", {"next", "previous"}, "next")},
                                          {"id", integer("Id", "Only events of this id; 0 for any.", 0.0, 0)}}),
                     .result = result_of("{index, sample, time}"),
                     .ui_hints = JSONObject{{"reveals", "raw"}},
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"direction", "next"}, {"id", 1}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const Eigen::MatrixXi& events = m_session.events();
                         auto index = static_cast<Eigen::Index>(params["index"].to_integer(-1));
                         const int id = static_cast<int>(params["id"].to_integer());
                         const BrowseView& view = m_session.view();
                         if (index < 0) {
                             const int middle = m_session.first_sample() + static_cast<int>(std::lround((view.start + view.duration / 2.0) * m_session.sfreq()));
                             const bool next = params["direction"].to_std_string() != "previous";
                             // An event whose centred window is the shown one (at an end of the recording) moves nothing: skip it
                             const double length = m_session.samples() / m_session.sfreq();
                             const auto moves = [&](Eigen::Index i) {
                                 const double start = (events(i, 0) - m_session.first_sample()) / m_session.sfreq() - view.duration / 2.0;
                                 return std::abs(std::clamp(start, 0.0, std::max(0.0, length - view.duration)) - view.start) > 0.5 / m_session.sfreq();
                             };
                             index = -1;
                             for (Eigen::Index i = next ? 0 : events.rows() - 1; next ? i < events.rows() : i >= 0; i += next ? 1 : -1) {
                                 if ((id == 0 || events(i, 2) == id) && (next ? events(i, 0) > middle + 1 : events(i, 0) < middle - 1) && moves(i)) {
                                     index = i;
                                     break;
                                 }
                             }
                             if (index < 0) {
                                 return std::unexpected(CommandError{"not_found", next ? "there is no later event" : "there is no earlier event", "Try the other direction or another id."});
                             }
                         }
                         if (index >= events.rows()) {
                             return std::unexpected(invalid(std::format("there is no event {} ({} events)", index, events.rows()), "browse.events.list gives the indices of the events."));
                         }
                         const double time = (events(index, 0) - m_session.first_sample()) / m_session.sfreq();
                         BrowseView moved = view;
                         moved.start = time - view.duration / 2.0;
                         std::ignore = m_session.set_view(moved);
                         return JSONValue(JSONObject{{"index", static_cast<int>(index)}, {"sample", events(index, 0)}, {"time", time}});
                     }});

    add_undoable(CommandEntry{.id = "browse.events.load",
                              .label = "Load Events",
                              .group = "Events",
                              .menu_path = "File/Load Events\xE2\x80\xA6",
                              .description = "Replaces the events with those of an event file: FIFF (-eve.fif) or MNE's text format.",
                              .kind = CommandKind::Dialog,
                              .params = params_of({{"file", file("The event file.")}}, {"file"}),
                              .ui_hints = file_filters({{"Event files", "fif;eve;txt"}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"file", "sample_audvis_raw-eve.fif"}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Expected<Eigen::MatrixXi> events = m_session.read_events(path_from_utf8(params["file"].to_std_string()));
                     if (!events) {
                         return std::unexpected(read_failed(events.error(), params["file"].to_std_string(), "Load an event file: a -eve.fif or the text format of mne.write_events."));
                     }
                     Eigen::MatrixXi before = m_session.events();
                     m_session.set_events(*events);
                     return change(std::format("Load {} events", events->rows()), std::move(before));
                 });

    add(CommandEntry{.id = "browse.events.save",
                     .label = "Save Events",
                     .group = "Events",
                     .menu_path = "File/Save Events\xE2\x80\xA6",
                     .description = "Writes the events to an event file, FIFF for a name with .fif (e.g. -eve.fif), else MNE's text format, as mne.write_events.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The event file to write.")}}, {"file"}),
                     .result = result_of("{file, events}"),
                     .ui_hints = file_filters({{"FIFF event files", "fif"}, {"Text event files", "eve;txt"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_raw-eve.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_events(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Write into a folder that exists and that you may write in."));
                         }
                         return JSONValue(JSONObject{{"file", path}, {"events", static_cast<int>(m_session.events().rows())}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_annotation_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };
    const auto change = [this](std::string label, Annotations before) {
        Annotations after = m_session.annotations();
        return viz::UndoableChange{.label = std::move(label),
                                   .undo = [this, annotations = std::move(before)]() { m_session.set_annotations(annotations); },
                                   .redo = [this, annotations = std::move(after)]() { m_session.set_annotations(annotations); }};
    };

    const auto sampleNumber = integer("Sample", "Absolute integer sample on the original recording clock.", 0);
    const JSONObject condition{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}};
    const JSONObject stringField{{"type", "string"}};
    const auto array = [](const JSONObject& items, int minimum, int maximum) {
        return JSONObject{{"type", "array"}, {"items", items}, {"minItems", minimum}, {"maxItems", maximum}};
    };
    const auto scores = array(JSONObject{{"type", "number"}}, 2, 16);
    const auto decision = params_of({{"sample", sampleNumber}, {"predicted", condition}, {"actual", condition}, {"scores", scores}}, {"sample", "predicted"});
    const auto event = params_of({{"sample", sampleNumber}, {"condition_id", condition}}, {"sample"});
    const auto heldOut = params_of({{"begin", sampleNumber}, {"end", sampleNumber}, {"events", array(event, 1, 256)}}, {"begin", "end", "events"});
    auto features = params_of({{"model_id", stringField}, {"mne_cpp.weights_licence", stringField}, {"mne_cpp.attribution", stringField}, {"mne_cpp.weights", stringField}},
                              {"model_id", "mne_cpp.weights_licence", "mne_cpp.attribution"});
    features["additionalProperties"] = true;
    auto decode = params_of({{"recording_id", file("The raw path from Analyze, exactly as opened in Browse.")},
                             {"first_sample", sampleNumber},
                             {"last_sample", sampleNumber},
                             {"sfreq", number("Sampling rate", "Original rate.", "Hz", 0)},
                             {"features", features},
                             {"condition_ids", array(condition, 2, 16)},
                             {"held_out", heldOut},
                             {"decisions", array(decision, 1, 256)}},
                            {"recording_id", "first_sample", "last_sample", "sfreq", "features", "condition_ids", "decisions"});
    // Accept the complete Analyze result without requiring callers to copy embeddings and training data.
    decode["additionalProperties"] = true;
    decode["description"] = "The analyze.ubm.decode result or just its required fields.";
    const auto extras = params_of({{"sample", sampleNumber}, {"predicted", condition}, {"model_id", stringField}, {"mne_cpp.weights_licence", stringField}, {"mne_cpp.attribution", stringField}},
                                  {"sample", "predicted", "model_id", "mne_cpp.weights_licence", "mne_cpp.attribution"});
    const auto point = params_of({{"onset", number("Onset", "Time from the first sample.", "s", 0)}, {"duration", number("Duration", "Point event.", "s", 0, 0)}, {"description", stringField}, {"extras", extras}},
                                 {"onset", "duration", "description", "extras"});
    const JSONObject exampleFeatures{{"model_id", "synthetic-eeg"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.attribution", "Synthetic example"}};
    const JSONArray exampleRows{JSONObject{{"sample", 110574}, {"predicted", 2}}, JSONObject{{"sample", 116527}, {"predicted", 1}}};
    const JSONObject example{{"recording_id", "sample_audvis_raw.fif"}, {"first_sample", 25800}, {"last_sample", 192599}, {"sfreq", 600.614990234375}, {"features", exampleFeatures}, {"condition_ids", JSONArray{1, 2, 3, 4}}, {"decisions", exampleRows}};
    add(CommandEntry{.id = "browse.ubm.annotate",
                     .label = "Annotate UBM Predictions",
                     .group = "Annotations",
                     .description = "Appends one point labelled UBM/ followed by the predicted condition ID per analyze.ubm.decode or browse.ubm.extract prediction in a single undoable edit. "
                                    "Uses absolute samples and the original recording clock, never the actual labels. Returns only the new annotations.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"decode", decode}}, {"decode"}),
                     .result = params_of({{"annotations", array(point, 1, 256)}}, {"annotations"}),
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"decode", example}}},
                     .handler = [this, change](const JSONObject& params) -> CommandOutcome {
                         auto points = prediction_annotations(m_session, params["decode"].to_object());
                         if (!points) {
                             return std::unexpected(points.error());
                         }
                         JSONArray added;
                         Annotations before = m_session.annotations();
                         Annotations after = before;
                         for (auto& annotation : *points) {
                             added.append(browse_annotation_json(annotation));
                             after.push_back(std::move(annotation));
                         }
                         m_session.set_annotations(std::move(after));
                         auto edit = change(std::format("Annotate {} UBM predictions", added.size()), std::move(before));
                         remember("browse.ubm.annotate", std::move(edit.label), std::move(edit.undo), std::move(edit.redo));
                         return JSONObject{{"annotations", std::move(added)}};
                     }});

    add_undoable(CommandEntry{.id = "browse.annotations.add",
                              .label = "Add Annotation",
                              .group = "Annotations",
                              .menu_path = "Edit/Add Annotation\xE2\x80\xA6",
                              .description = "Annotates a span of the recording; a description starting with 'BAD' leaves the span out of averages, covariances and "
                                             "projectors (reject_by_annotation). A drag with the right button on the traces does it.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"onset", number("Onset", "Start in seconds from the first sample.", "s", 0.0)},
                                                   {"duration", number("Duration", "Length in seconds.", "s", 0.0, {}, 1.0)},
                                                   {"description", text("Description", "E.g. 'BAD_blink' or 'eyes closed'.", "BAD_")}},
                                                  {"onset"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"onset", 20.0}, {"duration", 2.0}, {"description", "BAD_movement"}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     const double onset = params["onset"].to_double();
                     const double duration = params["duration"].to_double(1.0);
                     if (onset * m_session.sfreq() > m_session.samples()) {
                         return std::unexpected(invalid("the onset lies after the end of the recording", "browse.info gives the duration of the recording in seconds."));
                     }
                     Annotations before = m_session.annotations();
                     Annotations annotations = before;
                     annotations.append(onset, duration, params["description"].to_std_string());
                     m_session.set_annotations(std::move(annotations));
                     return change(std::format("Annotate {:.2f} s at {:.2f} s", duration, onset), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.annotations.remove",
                              .label = "Remove Annotation",
                              .group = "Annotations",
                              .description = "Removes an annotation by its index (browse.annotations.list).",
                              .kind = CommandKind::Command,
                              .params = params_of({{"index", integer("Index", "The annotation.", 0.0)}}, {"index"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"index", 0}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     const auto index = static_cast<std::size_t>(params["index"].to_integer());
                     Annotations before = m_session.annotations();
                     if (index >= before.size()) {
                         return std::unexpected(invalid(std::format("there is no annotation {} ({} annotations)", index, before.size()), "browse.annotations.list gives the indices of the annotations."));
                     }
                     Annotations annotations = before;
                     annotations.erase(annotations.begin() + static_cast<std::ptrdiff_t>(index));
                     m_session.set_annotations(std::move(annotations));
                     return change(std::format("Remove annotation {}", index), std::move(before));
                 });

    add(CommandEntry{.id = "browse.annotations.list",
                     .label = "List Annotations",
                     .group = "Annotations",
                     .description = "The annotations: index, onset and duration in seconds from the first sample, description and any extras.",
                     .kind = CommandKind::Status,
                     .result = result_of("{count, annotations: [{index, onset, duration, description, extras?}]}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .handler = [this](const JSONObject&) -> CommandOutcome {
                         JSONArray list;
                         int index = 0;
                         for (const Annotation& annotation : m_session.annotations()) {
                             auto row = browse_annotation_json(annotation);
                             row.insert("index", index++);
                             list.append(std::move(row));
                         }
                         return JSONValue(JSONObject{{"count", index}, {"annotations", list}});
                     }});

    add_undoable(CommandEntry{.id = "browse.annotations.load",
                              .label = "Load Annotations",
                              .group = "Annotations",
                              .menu_path = "File/Load Annotations\xE2\x80\xA6",
                              .description = "Replaces the annotations with those of a file as raw.set_annotations(mne.read_annotations(file)): -annot.fif, "
                                             "MNE text (.txt) or MNE CSV (.csv) as mne.Annotations.save writes them; their time origin (orig_time) is "
                                             "matched to the measurement date, annotations outside the recording are left out.",
                              .kind = CommandKind::Dialog,
                              .params = params_of({{"file", file("The annotation file.")}}, {"file"}),
                              .ui_hints = file_filters({{"Annotations", "fif;txt;csv"}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"file", "sample_audvis_raw-annot.fif"}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Expected<std::pair<Annotations, std::size_t>> read = m_session.read_annotations(path_from_utf8(params["file"].to_std_string()));
                     if (!read) {
                         return std::unexpected(read_failed(read.error(), params["file"].to_std_string(), "Load an -annot.fif, .txt or .csv file of this recording."));
                     }
                     Annotations before = m_session.annotations();
                     const std::size_t count = read->first.size();
                     m_session.set_annotations(std::move(read->first));
                     return change(read->second == 0 ? std::format("Load {} annotations", count)
                                                     : std::format("Load {} annotations ({} outside the recording left out)", count, read->second),
                                   std::move(before));
                 });

    add(CommandEntry{.id = "browse.annotations.save",
                     .label = "Save Annotations",
                     .group = "Annotations",
                     .menu_path = "File/Save Annotations\xE2\x80\xA6",
                     .description = "Writes the annotations as raw.annotations.save: -annot.fif (FIFF), .txt (MNE text) or .csv (MNE CSV, onsets as "
                                    "dates); onsets from the measurement date, which mne.read_annotations and raw.set_annotations place where they are.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The annotation file to write, e.g. sample-annot.fif.")}}, {"file"}),
                     .result = result_of("{file, annotations}"),
                     .ui_hints = file_filters({{"Annotations", "fif;txt;csv"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_raw-annot.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_annotations(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Save as -annot.fif, .txt or .csv."));
                         }
                         return JSONValue(JSONObject{{"file", path}, {"annotations", static_cast<int>(m_session.annotations().size())}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_projector_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };
    const auto change = [this](std::string label, std::vector<Projection> before) {
        std::vector<Projection> after = m_session.projectors();
        return viz::UndoableChange{.label = std::move(label),
                                   .undo = [this, projectors = std::move(before)]() { m_session.set_projectors(projectors); },
                                   .redo = [this, projectors = std::move(after)]() { m_session.set_projectors(projectors); }};
    };

    add(CommandEntry{.id = "browse.proj.list",
                     .label = "List Projectors",
                     .group = "Projectors",
                     .description = "The SSP projectors: index, description, whether it is on, its vectors and channels.",
                     .kind = CommandKind::Status,
                     .result = result_of("{projectors: [{index, description, on, kind, vectors, channels}]}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"projectors", projectors_json(m_session.projectors())}}); }});

    add_undoable(CommandEntry{.id = "browse.proj.toggle",
                              .label = "Projector On or Off",
                              .group = "Projectors",
                              .description = "Turns a projector on or off; the traces, averages and the covariance of epochs use the projectors that are on.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"index", integer("Index", "The projector.", 0.0)}, {"on", boolean("On", "On or off.", true)}}, {"index"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"index", 0}, {"on", false}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     std::vector<Projection> before = m_session.projectors();
                     const int index = static_cast<int>(params["index"].to_integer());
                     const bool on = params["on"].to_bool(true);
                     if (Expected<bool> set = m_session.set_projector(index, on); !set) {
                         return std::unexpected(failed(set.error(), "browse.proj.list gives the indices of the projectors."));
                     }
                     return change(std::format("Projector {} {}", m_session.projectors()[static_cast<std::size_t>(index)].desc, on ? "on" : "off"), std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.proj.all",
                              .label = "All Projectors On or Off",
                              .group = "Projectors",
                              .menu_path = "Adjust/All Projectors On or Off",
                              .description = "Turns every projector on or off, e.g. off while marking bad channels (mne_browse_raw's advice).",
                              .kind = CommandKind::Command,
                              .params = params_of({{"on", boolean("On", "On or off.", true)}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"on", false}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     std::vector<Projection> before = m_session.projectors();
                     std::vector<Projection> projs = before;
                     const bool on = params["on"].to_bool(true);
                     for (Projection& proj : projs) {
                         proj.active = on;
                     }
                     m_session.set_projectors(std::move(projs));
                     return change(on ? "All projectors on" : "All projectors off", std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.proj.remove",
                              .label = "Remove Projector",
                              .group = "Projectors",
                              .description = "Removes a projector from the session (not from the file).",
                              .kind = CommandKind::Command,
                              .params = params_of({{"index", integer("Index", "The projector.", 0.0)}}, {"index"}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"index", 0}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     std::vector<Projection> before = m_session.projectors();
                     const auto index = static_cast<std::size_t>(params["index"].to_integer());
                     if (index >= before.size()) {
                         return std::unexpected(invalid(std::format("there is no projector {} ({} projectors)", index, before.size()), "browse.proj.list gives the indices of the projectors."));
                     }
                     std::vector<Projection> projs = before;
                     const std::string desc = projs[index].desc;
                     projs.erase(projs.begin() + static_cast<std::ptrdiff_t>(index));
                     m_session.set_projectors(std::move(projs));
                     return change("Remove projector " + desc, std::move(before));
                 });

    std::vector<Property> compute{{"start", number("Start", "Start in seconds from the first sample.", "s", 0.0, {}, 0.0)},
                                  {"stop", number("Stop", "End in seconds; 0 for the end of the recording.", "s", 0.0, {}, 0.0)},
                                  {"duration", number("Segment length", "Length of the segments whose covariance is summed.", "s", 0.01, {}, 1.0)},
                                  {"n_grad", integer("Gradiometer vectors", "Vectors of the planar gradiometers.", 0.0, 2)},
                                  {"n_mag", integer("Magnetometer vectors", "Vectors of the magnetometers.", 0.0, 2)},
                                  {"n_eeg", integer("EEG vectors", "Vectors of the EEG.", 0.0, 0)},
                                  {"on", boolean("On", "Turn the new projectors on.", false)}};
    for (Property& property : limit_properties("reject_", "rejection of")) {
        compute.push_back(std::move(property));
    }
    add_analysis(CommandEntry{.id = "browse.proj.compute",
                              .label = "Compute Projectors",
                              .group = "Projectors",
                              .menu_path = "Process/Compute SSP Projectors\xE2\x80\xA6",
                              .description = "Computes SSP projectors of the data (filtered with the active filter) as mne.compute_proj_raw: the covariance of segments "
                                             "between start and stop, per channel type its leading singular vectors; the bad channels are left out. Normally of "
                                             "empty-room data (mne_browse_raw's Create a new SSP operator).",
                              .kind = CommandKind::Command,
                              .params = params_of(compute),
                              .result = result_of("{done: what was done, for edit.undo}"),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"start", 0.0}, {"duration", 1.0}, {"n_grad", 2}, {"n_mag", 2}, {"n_eeg", 0}}}},
                 BrowseSession::Change::Projectors,
                 [](BrowseSession& analysis, const JSONObject& params) -> std::expected<void, CommandError> {
                     const std::size_t before = analysis.projectors().size();
                     const double stop = params["stop"].to_double();
                     Expected<int> added = analysis.compute_projectors(params["start"].to_double(), stop > 0.0 ? std::optional<double>(stop) : std::nullopt,
                                                                       params["duration"].to_double(1.0), static_cast<int>(params["n_grad"].to_integer(2)),
                                                                       static_cast<int>(params["n_mag"].to_integer(2)), static_cast<int>(params["n_eeg"].to_integer(0)),
                                                                       limits_of(params, "reject_"), {});
                     if (!added) {
                         return std::unexpected(failed(added.error(), "Give a span with data (start, stop in s), a positive duration and fewer vectors than channels; loosen the rejection limits."));
                     }
                     if (params["on"].to_bool(false)) {
                         for (std::size_t i = before; i < analysis.projectors().size(); ++i) {
                             std::ignore = analysis.set_projector(static_cast<int>(i), true);
                         }
                     }
                     return {};
                 });

    add_undoable(CommandEntry{.id = "browse.proj.eeg_reference",
                              .label = "Add Average EEG Reference",
                              .group = "Projectors",
                              .menu_path = "Process/Add Average EEG Reference",
                              .description = "Adds the average EEG reference as a projector over the good EEG channels (mne.set_eeg_reference(projection=True)), on.",
                              .kind = CommandKind::Instant,
                              .enabled = open,
                              .effects = EffectConfigure},
                 [this, change](const JSONObject&) -> std::expected<viz::UndoableChange, CommandError> {
                     // As mne.set_eeg_reference(projection=True): one average reference, not a second one
                     const std::vector<Projection>& present = m_session.projectors();
                     if (const auto found = std::ranges::find(present, FIFFV_PROJ_ITEM_EEG_AVREF, &Projection::kind); found != present.end()) {
                         const auto index = std::distance(present.begin(), found);
                         return std::unexpected(CommandError{"exists", std::format("the average EEG reference is projector {} already", index),
                                                             std::format("browse.proj.toggle with index {} turns it on or off; browse.proj.remove takes it away.", index)});
                     }
                     std::optional<Projection> reference = m_session.eeg_reference_projector();
                     if (!reference) {
                         return std::unexpected(CommandError{"not_found", "there are no good EEG channels", "An average EEG reference needs EEG channels that are not bad; browse.info counts them by type."});
                     }
                     std::vector<Projection> before = m_session.projectors();
                     std::vector<Projection> projs = before;
                     reference->active = true;
                     projs.push_back(std::move(*reference));
                     m_session.set_projectors(std::move(projs));
                     return change("Add the average EEG reference", std::move(before));
                 });

    add_undoable(CommandEntry{.id = "browse.proj.load",
                              .label = "Load Projectors",
                              .group = "Projectors",
                              .menu_path = "File/Load Projectors\xE2\x80\xA6",
                              .description = "Reads the projectors of a FIFF file (-proj.fif or any file with projectors), on; keeps the present ones if asked.",
                              .kind = CommandKind::Dialog,
                              .params = params_of({{"file", file("The projector file.")}, {"keep", boolean("Keep", "Keep the present projectors.", true)}}, {"file"}),
                              .ui_hints = file_filters({{"Projector files", "fif"}}),
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"file", "sample_audvis_ecg-proj.fif"}, {"keep", true}}}},
                 [this, change](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                     Expected<std::vector<Projection>> read = m_session.read_projectors(path_from_utf8(params["file"].to_std_string()));
                     if (!read) {
                         return std::unexpected(read_failed(read.error(), params["file"].to_std_string(), "Load a FIFF file with projectors, e.g. a -proj.fif or a raw file."));
                     }
                     std::vector<Projection> before = m_session.projectors();
                     std::vector<Projection> projs = params["keep"].to_bool(true) ? before : std::vector<Projection>{};
                     for (Projection& proj : *read) {
                         proj.active = true;
                         projs.push_back(std::move(proj));
                     }
                     m_session.set_projectors(std::move(projs));
                     return change(std::format("Load {} projectors", read->size()), std::move(before));
                 });

    add(CommandEntry{.id = "browse.proj.save",
                     .label = "Save Projectors",
                     .group = "Projectors",
                     .menu_path = "File/Save Projectors\xE2\x80\xA6",
                     .description = "Writes the projectors to a -proj.fif file, as mne.write_proj.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The projector file to write, e.g. sample-proj.fif.")}}, {"file"}),
                     .result = result_of("{file, projectors}"),
                     .ui_hints = file_filters({{"Projector files", "fif"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_browse-proj.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_projectors(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Write into a folder that exists and that you may write in."));
                         }
                         return JSONValue(JSONObject{{"file", path}, {"projectors", static_cast<int>(m_session.projectors().size())}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_average_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };

    const EpochParameters defaults;
    std::vector<Property> parameters{
        {"tmin", number("Start", std::format("Start of the epoch relative to the event; MNE's standard {:g} s.", defaults.tmin), "s")},
        {"tmax", number("End", std::format("End of the epoch relative to the event; MNE's standard {:g} s.", defaults.tmax), "s")},
        {"baseline", boolean("Baseline", "Subtract the mean of the baseline; MNE's standard.")},
        {"baseline_min", JSONObject{{"type", JSONArray{"number", "null"}}, {"x-unit", "s"}, {"title", "Baseline start"}, {"description", "Start of the baseline; null for the start of the epoch (MNE's standard)."}}},
        {"baseline_max", JSONObject{{"type", JSONArray{"number", "null"}}, {"x-unit", "s"}, {"title", "Baseline end"}, {"description", "End of the baseline; null for the end of the epoch; MNE's standard 0 s."}}},
        {"proj", boolean("Projectors", "Apply the projectors that are on.")}};
    for (Property& property : limit_properties("reject_", "rejection of", false)) {
        parameters.push_back(std::move(property));
    }
    for (Property& property : limit_properties("flat_", "flatness of", false)) {
        parameters.push_back(std::move(property));
    }
    add(CommandEntry{.id = "browse.average.parameters",
                     .label = "Averaging Preferences",
                     .group = "Averaging",
                     .menu_path = "Adjust/Averaging Preferences\xE2\x80\xA6",
                     .description = "The epochs of averaging and of the covariance of epochs, as mne.Epochs: the window, the baseline, the peak-to-peak "
                                    "rejection (fT/cm, fT, uV) and flatness limits, and the projection. Parameters not given keep their value; 0 turns a "
                                    "limit off. Refused, changing nothing, where mne.Epochs refuses them: an epoch that ends before it starts, a baseline "
                                    "outside the epoch, starting after it ends or without a sample. MNE's standard: -0.2 to 0.5 s, baseline to 0 s, "
                                    "4000 fT/cm, 4000 fT, 150 uV EOG. Returns the parameters now.",
                     .kind = CommandKind::Command,
                     .params = params_of(parameters),
                     .result = result_of("{tmin, tmax, baseline, baseline_min, baseline_max, reject, flat, proj}"),
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"tmin", -0.2}, {"tmax", 0.5}, {"reject_grad", 4000.0}, {"reject_mag", 4000.0}, {"reject_eog", 150.0}},
                                  JSONObject{{"baseline_min", JSONValue(nullptr)}, {"baseline_max", 0.0}, {"flat_eog", 30.0}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const EpochParameters before = m_session.epoch_parameters();
                         EpochParameters next = before;
                         next.tmin = params["tmin"].to_double(next.tmin);
                         next.tmax = params["tmax"].to_double(next.tmax);
                         next.baseline = params["baseline"].to_bool(next.baseline);
                         next.proj = params["proj"].to_bool(next.proj);
                         if (params.contains("baseline_min")) {
                             next.baseline_min = optional_number(params, "baseline_min");
                         }
                         if (params.contains("baseline_max")) {
                             next.baseline_max = optional_number(params, "baseline_max");
                         }
                         merge_limits(next.reject, params, "reject_");
                         merge_limits(next.flat, params, "flat_");
                         if (Expected<void> set = m_session.set_epoch_parameters(next); !set) {
                             return std::unexpected(failed(set.error(), "Keep tmin before tmax and the baseline within them, at least a sample long (baseline_min, "
                                                                        "baseline_max; null for the start or the end of the epoch); browse.average.list shows the parameters now."));
                         }
                         const JSONObject now = parameters_json(m_session.epoch_parameters());
                         if (now != parameters_json(before)) {
                             remember("browse.average.parameters", std::format("Epochs {:g} to {:g} s", next.tmin, next.tmax), [this, before]() { std::ignore = m_session.set_epoch_parameters(before); }, [this, next]() { std::ignore = m_session.set_epoch_parameters(next); });
                         }
                         return JSONValue(now);
                     }});

    add(CommandEntry{.id = "browse.average.conditions",
                     .label = "Conditions",
                     .group = "Averaging",
                     .description = "Chooses the conditions to average and whose epochs give the noise covariance of epochs: each a name and an event id, or "
                                    "several ids averaged together (as epochs[['auditory/left', 'auditory/right']]); defaults: true takes them back to the "
                                    "defaults (the four stimulus conditions of the MNE sample data, else every event id). An event id belongs to one "
                                    "condition; ids without events are refused.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"conditions", conditions_schema("The conditions, e.g. [{'name': 'auditory', 'ids': [1, 2]}, {'name': 'visual/left', 'id': 3}].")},
                                          {"defaults", boolean("Defaults", "The default conditions instead.")}}),
                     .result = result_of("{conditions: [{name, ids}], chosen, ids: [{id, name, events}]}"),
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory"}, {"ids", JSONArray{1, 2}}}, JSONObject{{"name", "visual"}, {"ids", JSONArray{3, 4}}}}}},
                                  JSONObject{{"defaults", true}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         std::optional<std::vector<BrowseCondition>> chosen;
                         if (params.contains("conditions")) {
                             chosen = conditions_of(params["conditions"], m_session);
                         } else if (!params["defaults"].to_bool(false)) {
                             return std::unexpected(invalid("give the conditions or defaults: true", "E.g. {'conditions': [{'name': 'auditory', 'ids': [1, 2]}]}; browse.events.list lists the event ids."));
                         }
                         const std::optional<std::vector<BrowseCondition>> before = m_session.chosen_conditions();
                         if (Expected<void> set = m_session.set_conditions(chosen); !set) {
                             return std::unexpected(failed(set.error(), "Name each condition once and give it event ids of browse.events.list, each id in one condition."));
                         }
                         if (before != chosen) {
                             remember("browse.average.conditions", "Conditions", [this, before]() { std::ignore = m_session.set_conditions(before); }, [this, chosen]() { std::ignore = m_session.set_conditions(chosen); });
                         }
                         return JSONValue(JSONObject{{"conditions", browse_conditions_json(m_session.conditions())},
                                                     {"chosen", m_session.chosen_conditions().has_value()},
                                                     {"ids", event_ids_json(m_session)}});
                     }});

    add_analysis(CommandEntry{.id = "browse.average",
                              .label = "Average",
                              .group = "Averaging",
                              .menu_path = "Process/Average\xE2\x80\xA6",
                              .default_shortcut = "Ctrl+Shift+A",
                              .description = "Averages the epochs of each condition with the averaging preferences, as mne.Epochs(raw, events, event_id, ...)[name]"
                                             ".average(): the conditions given (which become the conditions, browse.average.conditions), else those of "
                                             "browse.average.conditions. An event id without events is refused, as mne.Epochs refuses it, and the averages stay; "
                                             "otherwise the averages replace the previous ones.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"conditions", conditions_schema("Name and event id (or ids averaged together) of each condition, e.g. "
                                                                                    "[{'name': 'auditory/left', 'id': 1}]; the chosen conditions if not given.")}}),
                              .result = result_of("browse.average.list"),
                              .ui_hints = JSONObject{{"reveals", "averages"}},
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}, JSONObject{{"name", "auditory/right"}, {"id", 2}}}}},
                                           JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory"}, {"ids", JSONArray{1, 2}}}}}}}},
                 BrowseSession::Change::Averages,
                 [](BrowseSession& analysis, const JSONObject& params) -> std::expected<void, CommandError> {
                     const bool given = params.contains("conditions");
                     const auto conditions = given ? conditions_of(params["conditions"], analysis) : analysis.conditions();
                     if (Expected<int> averaged = analysis.average(conditions); !averaged) {
                         return std::unexpected(failed(averaged.error(), "Use event ids of browse.events.list (its 'ids'); find the events with browse.events.find; "
                                                                         "browse.average.list shows the parameters."));
                     }
                     if (given) {
                         std::ignore = analysis.set_conditions(conditions);
                     }
                     return {};
                 });

    add(CommandEntry{.id = "browse.average.list",
                     .label = "List Averages",
                     .group = "Averaging",
                     .description = "The averages: name, event ids, events, epochs averaged (nave), the dropped epochs with the reason of each as "
                                    "epochs.drop_log (the channels beyond a reject or below a flat limit, a 'BAD' annotation, NO_DATA, TOO_SHORT) and "
                                    "how often each reason occurs; the parameters and the conditions.",
                     .kind = CommandKind::Status,
                     .result = result_of("{parameters, conditions: [{name, ids}], averages: [{name, ids, events, nave, dropped, reasons, drop_log: [{sample, time, reasons, channel_types}]}]}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .handler = [this](const JSONObject&) -> CommandOutcome {
                         JSONArray list;
                         for (const BrowseAverage& average : m_session.averages()) {
                             JSONObject reasons;
                             JSONArray log;
                             for (const auto& [sample, entry] : average.dropped) {
                                 JSONArray why;
                                 JSONObject channelTypes;
                                 for (const std::string& reason : entry) {
                                     reasons[reason] = JSONValue(reasons[reason].to_integer() + 1);
                                     why.append(reason);
                                     const int index = m_session.info().channelIndex(reason);
                                     if (index >= 0) {
                                         channelTypes.insert(reason, m_session.info().channel_type(index));
                                     }
                                 }
                                 log.append(JSONObject{{"sample", sample}, {"time", (sample - m_session.first_sample()) / m_session.sfreq()}, {"reasons", why}, {"channel_types", channelTypes}});
                             }
                             list.append(JSONObject{{"name", average.name},
                                                    {"ids", ids_json(average.event_ids)},
                                                    {"events", average.events},
                                                    {"nave", average.evoked.nave},
                                                    {"dropped", static_cast<int>(average.dropped.size())},
                                                    {"reasons", reasons},
                                                    {"drop_log", log},
                                                    {"channels", static_cast<int>(average.evoked.data.rows())},
                                                    {"samples", static_cast<int>(average.evoked.data.cols())}});
                         }
                         return JSONValue(JSONObject{{"parameters", parameters_json(m_session.epoch_parameters())},
                                                     {"conditions", browse_conditions_json(m_session.conditions())},
                                                     {"averages", list}});
                     }});

    add(CommandEntry{.id = "browse.average.show",
                     .label = "Show Averages",
                     .group = "Averaging",
                     .menu_path = "View/Show Averages\xE2\x80\xA6",
                     .description = "Shows the averages of a channel type: one condition as a butterfly plot with its global field power, or every condition in "
                                    "the topographic layout of the sensors.",
                     .kind = CommandKind::Command,
                     .params = params_of({{"type", choice("Channel type", "Gradiometers, magnetometers or EEG.", {"grad", "mag", "eeg"}, "grad")},
                                          {"layout", choice("Layout", "Butterfly or topography.", {"butterfly", "topography"}, "butterfly")},
                                          {"condition", text("Condition", "The condition of the butterfly plot; empty for the first.")}}),
                     .result = result_of("{type, layout, condition}"),
                     .ui_hints = JSONObject{{"reveals", "averages"}},
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"type", "mag"}, {"layout", "topography"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         BrowseView view = m_session.view();
                         view.evoked_type = params["type"].to_std_string();
                         view.evoked_layout = params["layout"].to_std_string();
                         if (params.contains("condition")) {
                             view.evoked_condition = params["condition"].to_std_string();
                             if (!view.evoked_condition.empty() &&
                                 std::ranges::none_of(m_session.averages(), [&](const BrowseAverage& a) { return a.name == view.evoked_condition; })) {
                                 return std::unexpected(invalid(std::format("there is no average '{}'", view.evoked_condition), "browse.average.list names them."));
                             }
                         }
                         if (Expected<void> set = m_session.set_view(view); !set) {
                             return std::unexpected(failed(set.error(), "Show grad, mag or eeg as butterfly or topography."));
                         }
                         return JSONValue(JSONObject{{"type", view.evoked_type}, {"layout", view.evoked_layout}, {"condition", view.evoked_condition}});
                     }});

    add(CommandEntry{.id = "browse.average.load",
                     .label = "Open Evoked Data",
                     .group = "Averaging",
                     .menu_path = "File/Open Evoked Data\xE2\x80\xA6",
                     .description = "Reads the averages of an -ave.fif file into the averages, as mne_browse_raw's Open evoked (unfiltered, without baseline).",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The evoked file.")}}, {"file"}),
                     .result = result_of("browse.average.list"),
                     .ui_hints = with_reveals(file_filters({{"Evoked files", "fif"}}), "averages"),
                     .enabled = open,
                     .effects = EffectConfigure,
                     .examples = {JSONObject{{"file", "sample_audvis-ave.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         Expected<EvokedSet> read = read_evokeds(path_from_utf8(params["file"].to_std_string()), {}, std::nullopt, false);
                         if (!read) {
                             return std::unexpected(read_failed(read.error(), params["file"].to_std_string(), "Load an evoked FIFF file, e.g. a -ave.fif."));
                         }
                         std::vector<BrowseAverage> averages;
                         for (const Evoked& evoked : read->evoked) {
                             BrowseAverage average;
                             average.name = evoked.comment;
                             average.evoked = evoked;
                             average.events = evoked.nave;
                             averages.push_back(std::move(average));
                         }
                         std::vector<BrowseAverage> before = m_session.averages();
                         m_session.set_averages(averages);
                         const auto label = std::format("Open {} averages", averages.size());
                         remember("browse.average.load", label, [this, previous = std::move(before)]() { m_session.set_averages(previous); }, [this, after = std::move(averages)]() { m_session.set_averages(after); });
                         return m_application.run("browse.average.list");
                     }});

    add(CommandEntry{.id = "browse.average.save",
                     .label = "Save Averages",
                     .group = "Averaging",
                     .menu_path = "File/Save Averages\xE2\x80\xA6",
                     .description = "Writes the averages to an -ave.fif file, as mne.write_evokeds.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The evoked file to write, e.g. sample-ave.fif.")}}, {"file"}),
                     .result = result_of("{file, averages}"),
                     .ui_hints = file_filters({{"Evoked files", "fif"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_browse-ave.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_averages(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Average first (browse.average)."));
                         }
                         return JSONValue(JSONObject{{"file", path}, {"averages", static_cast<int>(m_session.averages().size())}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_covariance_commands()
{
    BrowseSession& session = m_session;
    const auto open = [&session]() {
        return session.is_open();
    };

    std::vector<Property> raw{{"tmin", number("Start", "Start in seconds from the first sample.", "s", 0.0, {}, 0.0)},
                              {"tmax", number("End", "End in seconds; 0 for the end of the recording.", "s", 0.0, {}, 0.0)},
                              {"tstep", number("Segment length", "Length of the segments rejected as epochs.", "s", 0.01, {}, 0.2)}};
    for (Property& property : limit_properties("reject_", "rejection of")) {
        raw.push_back(std::move(property));
    }
    add_analysis(CommandEntry{.id = "browse.covariance.raw",
                              .label = "Covariance of Raw Data",
                              .group = "Covariance",
                              .menu_path = "Process/Compute Raw Data Covariance\xE2\x80\xA6",
                              .description = "Estimates the noise covariance of continuous data (filtered with the active filter) as mne.compute_raw_covariance "
                                             "with method 'empirical': segments of tstep seconds between tmin and tmax, rejected by peak-to-peak limits, the mean removed.",
                              .kind = CommandKind::Command,
                              .params = params_of(raw),
                              .result = result_of("browse.covariance.info"),
                              .ui_hints = JSONObject{{"reveals", "covariance"}},
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"tmin", 0.0}, {"tmax", 0.0}, {"tstep", 0.2}}}},
                 BrowseSession::Change::Covariance,
                 [](BrowseSession& analysis, const JSONObject& params) -> std::expected<void, CommandError> {
                     const double tmax = params["tmax"].to_double();
                     if (Expected<void> computed = analysis.compute_raw_covariance(params["tmin"].to_double(), tmax > 0.0 ? std::optional<double>(tmax) : std::nullopt,
                                                                                   params["tstep"].to_double(0.2), limits_of(params, "reject_"), {});
                         !computed) {
                         return std::unexpected(failed(computed.error(), "Give a span with data and a positive tstep; loosen the rejection limits."));
                     }
                     return {};
                 });

    add_analysis(CommandEntry{.id = "browse.covariance.epochs",
                              .label = "Covariance of Epochs",
                              .group = "Covariance",
                              .menu_path = "Process/Compute Covariance of Epochs\xE2\x80\xA6",
                              .description = "Estimates the noise covariance of the epochs of event ids (averaging preferences, the projectors that are on) within "
                                             "[tmin, tmax], as mne.compute_covariance(epochs, tmax=0, method='empirical'): the pre-stimulus noise of the conditions "
                                             "(browse.average.conditions; in the MNE sample data its four stimulus conditions, not the button presses) unless "
                                             "event ids are given.",
                              .kind = CommandKind::Command,
                              .params = params_of({{"event_ids", list_of("Event ids", "The event ids; those of the conditions (browse.average.conditions) if none are given.", JSONObject{{"type", "integer"}})},
                                                   {"tmin", number("Start", "Start of the window in the epoch; its start if not given.", "s")},
                                                   {"tmax", number("End", "End of the window in the epoch.", "s", {}, {}, 0.0)}}),
                              .result = result_of("browse.covariance.info"),
                              .ui_hints = JSONObject{{"reveals", "covariance"}},
                              .enabled = open,
                              .effects = EffectConfigure,
                              .examples = {JSONObject{{"event_ids", JSONArray{1, 2, 3, 4}}, {"tmax", 0.0}}}},
                 BrowseSession::Change::Covariance,
                 [](BrowseSession& analysis, const JSONObject& params) -> std::expected<void, CommandError> {
                     std::vector<int> ids;
                     for (const JSONValue& id : params["event_ids"].to_array(JSONArray())) {
                         ids.push_back(static_cast<int>(id.to_integer()));
                     }
                     if (!params.contains("event_ids")) {
                         for (const BrowseCondition& condition : analysis.conditions()) {
                             ids.insert(ids.end(), condition.event_ids.begin(), condition.event_ids.end());
                         }
                     }
                     if (Expected<void> computed = analysis.compute_epochs_covariance(ids, optional_number(params, "tmin"), optional_number(params, "tmax")); !computed) {
                         return std::unexpected(failed(computed.error(), "Use event ids of browse.events.list; loosen the rejection limits (browse.average.parameters)."));
                     }
                     return {};
                 });

    add(CommandEntry{.id = "browse.covariance.info",
                     .label = "Covariance",
                     .group = "Covariance",
                     .description = "The noise covariance: how it was computed (source, method, the event ids of its epochs), its channels, degrees of freedom, "
                                    "segments or epochs, and the noise level by "
                                    "channel type (the root of the mean diagonal, in fT/cm, fT, uV).",
                     .kind = CommandKind::Status,
                     .result = result_of("{computed, source, channels, nfree, segments, event_ids, method, projectors, noise}"),
                     .enabled = open,
                     .effects = EffectObserve,
                     .handler = [this](const JSONObject&) -> CommandOutcome {
                         const std::optional<BrowseCovariance>& covariance = m_session.covariance();
                         if (!covariance) {
                             return JSONValue(JSONObject{{"computed", false}});
                         }
                         const Covariance& cov = covariance->covariance;
                         std::map<std::string, std::pair<double, int>> diagonal;
                         for (std::size_t i = 0; i < cov.names.size(); ++i) {
                             const int k = m_session.info().channelIndex(cov.names[i]);
                             if (k < 0) {
                                 continue;
                             }
                             std::string type;
                             try {
                                 type = m_session.info().channel_type(k);
                             } catch (const std::invalid_argument&) {
                                 continue;
                             }
                             diagonal[type].first += cov.data(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(i));
                             diagonal[type].second += 1;
                         }
                         JSONObject noise;
                         for (const auto& [type, sum] : diagonal) {
                             noise.insert(type, std::sqrt(sum.first / sum.second) / browse_display_unit(type));
                         }
                         return JSONValue(JSONObject{{"computed", true},
                                                     {"source", covariance->source},
                                                     {"channels", static_cast<int>(cov.names.size())},
                                                     {"nfree", cov.nfree},
                                                     {"segments", covariance->segments},
                                                     {"event_ids", ids_json(covariance->event_ids)},
                                                     {"method", cov.method.empty() ? std::string("empirical") : cov.method},
                                                     {"projectors", static_cast<int>(cov.projs.size())},
                                                     {"noise", noise}});
                     }});

    add(CommandEntry{.id = "browse.covariance.save",
                     .label = "Save Covariance",
                     .group = "Covariance",
                     .menu_path = "File/Save Covariance\xE2\x80\xA6",
                     .description = "Writes the noise covariance to a -cov.fif file, as mne.write_cov.",
                     .kind = CommandKind::Dialog,
                     .params = params_of({{"file", file("The covariance file to write, e.g. sample-cov.fif.")}}, {"file"}),
                     .result = result_of("{file}"),
                     .ui_hints = file_filters({{"Covariance files", "fif"}}),
                     .enabled = open,
                     .effects = EffectWriteFile,
                     .examples = {JSONObject{{"file", "sample_audvis_browse-cov.fif"}}},
                     .handler = [this](const JSONObject& params) -> CommandOutcome {
                         const std::string path = params["file"].to_std_string();
                         if (Expected<void> written = m_session.write_covariance(path_from_utf8(path)); !written) {
                             return std::unexpected(failed(written.error(), "Compute a covariance first."));
                         }
                         return JSONValue(JSONObject{{"file", path}});
                     }});
}

//=============================================================================================================

void BrowseCommands::add_session_handlers()
{
    // The session document keeps the file and what was done with it; app.open opens the file again and restores it
    m_application.set_session_handlers(
        [this](viz::ApplicationSession& document) {
            if (!m_session.is_open()) {
                document.set_section("browse", JSONObject{});
                return;
            }
            JSONArray bads;
            for (const std::string& bad : m_session.bads()) {
                bads.append(bad);
            }
            JSONArray on;
            for (const Projection& proj : m_session.projectors()) {
                on.append(JSONObject{{"description", proj.desc}, {"on", proj.active}});
            }
            JSONArray annotations;
            for (const Annotation& annotation : m_session.annotations()) {
                annotations.append(browse_annotation_json(annotation));
            }
            const BrowseView& view = m_session.view();
            document.set_section("browse", JSONObject{{"file", utf8_from_path(m_session.file())}, {"bads", bads}, {"filter", raw_filter_json(m_session.filter())}, {"events", events_json(m_session.events())}, {"annotations", annotations}, {"projectors", on}, {"view", JSONObject{{"start", view.start}, {"duration", view.duration}, {"selection", view.selection}}}});
        },
        [this](viz::ApplicationSession& document) {
            const JSONObject section = document.section("browse");
            const std::string file = section["file"].to_std_string();
            if (file.empty() || !m_session.open(path_from_utf8(file))) {
                return;
            }
            std::ignore = m_session.set_bads(strings_of(section["bads"]));
            // A filter stored before 3.0.0 holds no design: MNE-Python's FIR defaults, what it meant
            const Expected<RawFilter> restored = raw_filter_from_json(section["filter"]);
            if (restored) {
                std::ignore = m_session.set_filter(*restored);
            }
            m_session.set_events(events_of(section["events"]));
            Annotations annotations;
            for (const JSONValue& annotation : section["annotations"].to_array(JSONArray())) {
                Annotation row;
                row.onset = annotation["onset"].to_double();
                row.duration = annotation["duration"].to_double();
                row.description = annotation["description"].to_std_string();
                for (const auto& [key, value] : annotation["extras"].to_object()) {
                    if (value.is_integer()) {
                        row.extras[key] = value.to_integer();
                    } else if (value.is_number()) {
                        row.extras[key] = value.to_double();
                    } else if (value.is_string()) {
                        row.extras[key] = value.to_std_string();
                    } else if (value.is_bool()) {
                        row.extras[key] = value.to_bool();
                    } else if (value.is_null()) {
                        row.extras[key] = std::monostate{};
                    }
                }
                annotations.push_back(std::move(row));
            }
            m_session.set_annotations(std::move(annotations));
            std::vector<Projection> projs = m_session.projectors();
            for (const JSONValue& entry : section["projectors"].to_array(JSONArray())) {
                for (Projection& proj : projs) {
                    if (proj.desc == entry["description"].to_std_string()) {
                        proj.active = entry["on"].to_bool(proj.active);
                    }
                }
            }
            m_session.set_projectors(std::move(projs));
            BrowseView view = m_session.view();
            view.start = section["view"]["start"].to_double(view.start);
            view.duration = section["view"]["duration"].to_double(view.duration);
            view.selection = section["view"]["selection"].to_std_string().empty() ? view.selection : section["view"]["selection"].to_std_string();
            std::ignore = m_session.set_view(view);
            // What the session file holds is saved
            m_session.set_saved({BrowseSession::Change::Bads, BrowseSession::Change::Annotations, BrowseSession::Change::Events, BrowseSession::Change::Projectors});
            m_application.history().clear();
        });
}
