//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_alpha_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Join logged Scan alpha decisions and operator responses on a recorded frame grid.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_alpha_replay.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <expected>
#include <format>
#include <limits>
#include <utility>
#include <vector>

using namespace mne;

//=============================================================================================================

double mne::scan_alpha_level(double score) noexcept
{
    return std::clamp(0.5 + 0.25 * score, 0.0, 1.0);
}

//=============================================================================================================

ScanAlphaReplay::ScanAlphaReplay(std::string referenceDomain, std::string channel)
: m_referenceDomain(std::move(referenceDomain))
, m_channel(std::move(channel))
{
}

//=============================================================================================================

bool ScanAlphaReplay::armByOperator(Time first, std::chrono::nanoseconds period, std::chrono::nanoseconds maxAge)
{
    m_lastSample = -1;
    return !m_referenceDomain.empty() && !m_channel.empty() && m_schedule.armByOperator(first, period, maxAge);
}

//=============================================================================================================

std::optional<ScanFrameCorrelation::Record> ScanAlphaReplay::submit(const ScanEvent& event, Time decided, Time submitted, std::optional<Capture> response)
{
    using Source = ScanFrameSchedule::Source;
    if (!m_schedule.nextRequest()) {
        return std::nullopt;
    }
    const auto& result = event.data;
    const auto status = result["status"].to_string();
    const auto& score = result["z_score"];
    const auto& power = result["power_v2"];
    const auto version = result["version"].to_integer();
    const auto hop = result["hop"].to_integer();
    ScanFrameSchedule::Request request{event.sequence, event.sample, {}};
    Source source = Source::Invalid;
    if (result.empty()) {
        source = Source::Lost;
    } else if (status == "stopped") {
        source = Source::Stopped;
    } else if (status == "stale") {
        source = Source::Stale;
    } else if (status == "gap") {
        source = Source::Gap;
    } else if (status == "feedback" && result["name"].to_string() == "alpha" && result["channel"].to_string() == m_channel &&
               result["sample"].is_integer() && event.sample >= 0 && result["sample"].to_integer() == event.sample &&
               result["version"].is_integer() && version > 0 && result["hop"].is_integer() && hop > 0 &&
               power.is_number() && std::isfinite(power.to_double()) && power.to_double() >= 0 && score.is_number() && std::isfinite(score.to_double())) {
        // A repeated latest value is not a new decision. A skipped publication could have been a blank.
        if (version <= m_lastVersion) {
            source = Source::Stale;
        } else if (m_lastSample >= 0 && (version - m_lastVersion != 1 || event.sample - m_lastSample != hop)) {
            source = Source::Gap;
        } else {
            source = Source::Ready;
            request.visual = ScanFrameSchedule::Gauge{scan_alpha_level(score.to_double()), decided};
        }
    }
    const auto frame = m_schedule.submit(submitted, source, request);
    if (!m_correlation.add(event, frame, {m_referenceDomain})) {
        static_cast<void>(m_schedule.stop(submitted));
        return std::nullopt;
    }
    if (m_schedule.nextRequest()) {
        m_lastSample = event.sample;
        m_lastVersion = version;
        if (response && response->event == event.sequence) {
            if (const auto captured = m_schedule.captureResponse(response->captured, response->code, response->sample)) {
                static_cast<void>(m_correlation.respond(*captured, response->uncertaintyNs));
            }
        }
    }
    return m_correlation.takeNext();
}

//=============================================================================================================

namespace
{
using Time = ScanFrameSchedule::Time;
using Ns = std::chrono::nanoseconds;
using Status = ScanFrameSchedule::Status;

const char* frame_status(Status status)
{
    switch (status) {
        case Status::OnTime:
            return "on_time";
        case Status::Late:
            return "late";
        case Status::Missed:
            return "missed";
        case Status::Invalid:
            return "invalid";
        case Status::Stale:
            return "stale";
        case Status::Gap:
            return "gap";
        case Status::Lost:
            return "lost";
        case Status::Stopped:
            return "stopped";
        case Status::Disarmed:
            return "disarmed";
    }
    return "invalid";
}

// Offline nearest ranks include zero durations and retain integer nanoseconds above 2^53.
JSONObject percentiles(std::vector<std::int64_t>& values)
{
    std::ranges::sort(values);
    const auto count = static_cast<std::int64_t>(values.size());
    JSONObject result{{"count", count}};
    if (count != 0) {
        const auto rank = [&](std::size_t perMille) {
            return values[(values.size() * perMille - 1) / 1000];
        };
        result.insert("p50", rank(500));
        result.insert("p99", rank(990));
        result.insert("p999", rank(999));
    }
    return result;
}

CommandOutcome replay_alpha(const JSONObject& params)
{
    const auto invalid = [](std::string message) -> CommandOutcome {
        return std::unexpected(CommandError{"invalid_params", std::move(message), "Replay one contiguous armed interval. Use original alpha summaries and integer nanoseconds."});
    };
    const auto domain = params["host_domain"].to_std_string();
    ScanAlphaReplay replay(domain, params["channel"].to_std_string());
    for (const auto* key : {"first_ns", "period_ns", "max_age_ns", "filter_delay_ns"}) {
        if (params.contains(key) && !params[key].is_integer()) {
            return invalid(std::format("{} must be an integer.", key));
        }
    }
    if (!replay.armByOperator(Time{Ns{params["first_ns"].to_integer()}}, Ns{params["period_ns"].to_integer()}, Ns{params["max_age_ns"].to_integer()})) {
        return invalid("Specify a channel, host clock domain and valid frame grid.");
    }

    JSONArray frames;
    std::vector<std::int64_t> processing, handoff, presentation, display, loopback, responses;
    int late = 0, missed = 0, blanks = 0, losses = 0;
    double rate = 0;
    for (const auto& slot : params["slots"].to_array()) {
        const auto error = [&](const char* message) {
            return invalid(std::format("slots[{}] {}", frames.size(), message));
        };
        if (!slot["event"].is_integer() || !slot["sample"].is_integer() || !slot["decided_ns"].is_integer() || !slot["submitted_ns"].is_integer()) {
            return error("needs integer event, sample and host times.");
        }
        ScanEvent event;
        event.sequence = static_cast<std::uint64_t>(slot["event"].to_integer());
        event.sample = slot["sample"].to_integer();
        event.data = slot["alpha"].to_object();
        const auto decided = slot["decided_ns"].to_integer();
        const auto submitted = slot["submitted_ns"].to_integer();
        std::optional<ScanAlphaReplay::Capture> capture;
        const auto& response = slot["response"];
        if (response.is_object()) {
            if (!response["event"].is_integer() || !response["code"].is_integer() || !response["sample"].is_integer() || !response["captured_ns"].is_integer()) {
                return error("needs an integer event ID, code, sample and host timestamp for the response.");
            }
            capture.emplace(static_cast<std::uint64_t>(response["event"].to_integer()), Time{Ns{response["captured_ns"].to_integer()}},
                            static_cast<std::uint32_t>(response["code"].to_integer()), response["sample"].to_integer());
            if (response.to_object().contains("uncertainty_ns")) {
                capture->uncertaintyNs = response["uncertainty_ns"].to_double();
            }
        }
        const auto record = replay.submit(event, Time{Ns{decided}}, Time{Ns{submitted}}, capture);
        if (!record) {
            return error("cannot be scheduled after a blank or a repeated or decreasing event ID.");
        }
        const auto& frame = record->frame;
        JSONObject row{{"event", slot["event"]}, {"sample", event.sample}, {"requested_ns", frame.requested->time_since_epoch().count()}, {"submitted_ns", submitted}, {"decided_ns", decided}, {"status", frame_status(frame.status)}, {"level", nullptr}};
        if (capture) {
            if (!record->response) {
                return error("response must match the event and reference sample and fall inside its submitted slot before the next deadline.");
            }
            row.insert("response", response);
        }
        late += frame.status == Status::Late;
        missed += frame.status == Status::Missed;
        losses += frame.status == Status::Gap || frame.status == Status::Lost;
        const auto* gauge = std::get_if<ScanFrameSchedule::Gauge>(&frame.visual);
        if (!gauge) {
            ++blanks;
        } else {
            const auto& alpha = slot["alpha"];
            const double sfreq = alpha["sfreq"].to_double();
            if (!(sfreq > 26 && sfreq <= 100000) || (rate > 0 && rate != sfreq) || !alpha["window"].is_integer() ||
                alpha["window"].to_integer() != std::lround(sfreq) || alpha["hop"].to_integer() != std::lround(sfreq) / 4) {
                return error("needs a consistent alpha sample rate, one-second window and quarter-window hop.");
            }
            rate = sfreq;
            row.insert("level", gauge->level);
            handoff.push_back(submitted - decided);
        }
        if (slot.to_object().contains("processing_start_ns")) {
            const auto& start = slot["processing_start_ns"];
            if (!start.is_integer() || start.to_integer() > decided) {
                return error("processing must start no later than its decision.");
            }
            row.insert("processing_start_ns", start);
            if (gauge) {
                processing.push_back(decided - start.to_integer());
            }
        }
        // Keep external readings in their own clock. Never subtract times across domains.
        for (const auto* key : {"presented", "measured", "trigger", "marker"}) {
            if (slot.to_object().contains(key)) {
                const auto& stamp = slot[key];
                if (stamp["domain"].to_string().empty() || !stamp["ns"].is_integer() ||
                    (stamp.to_object().contains("uncertainty_ns") && !std::isfinite(stamp["uncertainty_ns"].to_double()))) {
                    return error("each observation needs its clock domain, integer ns and a finite uncertainty when supplied.");
                }
                if (stamp.to_object().contains("stream_sample") && !stamp["stream_sample"].is_integer()) {
                    return error("the stream sample must be an integer.");
                }
                if (stamp.to_object().contains("code") && !stamp["code"].is_integer()) {
                    return error("the trigger code must be an integer.");
                }
                if (stamp.to_object().contains("label") && stamp["label"].to_string().empty()) {
                    return error("the marker label must be nonempty.");
                }
                row.insert(key, stamp);
            }
        }
        const auto& presented = slot["presented"];
        const auto& measured = slot["measured"];
        const auto& trigger = slot["trigger"];
        if (gauge && presented["domain"].to_string() == domain) {
            if (presented["ns"].to_integer() < submitted) {
                return error("presentation precedes submission on the same host clock.");
            }
            presentation.push_back(presented["ns"].to_integer() - submitted);
        }
        if (gauge && measured.is_object()) {
            if (measured["domain"].to_string() == domain && measured["ns"].to_integer() < submitted) {
                return error("measured onset precedes submission on the same host clock.");
            }
            if (record->response && measured["domain"].to_string() == domain) {
                // Capture before the photodiode edge remains a negative offset, never a reaction time.
                responses.push_back(record->response->captured.time_since_epoch().count() - measured["ns"].to_integer());
            }
            if (presented["domain"] == measured["domain"]) {
                if (measured["ns"].to_integer() < presented["ns"].to_integer()) {
                    return error("measured onset precedes presentation on the same clock.");
                }
                display.push_back(measured["ns"].to_integer() - presented["ns"].to_integer());
            }
            if (trigger["domain"] == measured["domain"]) {
                // A late trigger makes this signed offset negative.
                loopback.push_back(measured["ns"].to_integer() - trigger["ns"].to_integer());
            }
        }
        frames.append(std::move(row));
    }
    JSONObject result{{"offline", true}, {"host_domain", domain}, {"channel", params["channel"]}, {"frames", std::move(frames)}, {"late", late}, {"missed", missed}, {"blank", blanks}, {"source_faults", losses}, {"processing_ns", percentiles(processing)}, {"decision_to_submission_ns", percentiles(handoff)}, {"submission_to_presentation_ns", percentiles(presentation)}, {"presentation_to_measurement_ns", percentiles(display)}, {"measurement_minus_trigger_ns", percentiles(loopback)}, {"capture_minus_measurement_ns", percentiles(responses)}};
    if (rate > 0) {
        result.insert("window_span_ns", static_cast<std::int64_t>(std::llround((std::lround(rate) - 1) * 1e9 / rate)));
    }
    if (params.contains("filter_delay_ns")) {
        result.insert("filter_delay_ns", params["filter_delay_ns"]);
    }
    return result;
}
} // namespace

//=============================================================================================================

CommandEntry mne::scan_alpha_replay_command()
{
    CommandEntry entry;
    entry.id = "scan.alpha.replay";
    entry.label = "Replay alpha feedback";
    entry.group = "Decoding";
    entry.description = "Simulate one armed interval from logged alpha summaries. No device or participant display. Supply host times in integer nanoseconds and optional external observations in their own clock domains. Only same-clock pairs contribute to timing percentiles.";
    const JSONObject text{{"type", "string"}};
    const JSONObject integer{{"type", "integer"}};
    const JSONObject natural{{"type", "integer"}, {"minimum", 0}};
    const JSONObject positive{{"type", "integer"}, {"minimum", 1}};
    const auto object = [](const JSONObject& fields, const JSONArray& required) {
        return JSONObject{{"type", "object"}, {"properties", fields}, {"required", required}, {"additionalProperties", false}};
    };
    const auto array = [](const JSONObject& fields) {
        return JSONObject{{"type", "array"}, {"items", fields}, {"minItems", 1}, {"maxItems", 4096}};
    };
    const JSONObject uncertainty{{"type", "number"}, {"minimum", 0}};
    const JSONObject reading{{"domain", text}, {"ns", natural}, {"uncertainty_ns", uncertainty}};
    const auto observation = object(reading, {"domain", "ns"});
    auto marker = reading;
    marker.insert("label", text);
    marker.insert("stream_sample", natural);
    auto trigger = reading;
    trigger.insert("stream_sample", natural);
    trigger.insert("code", JSONObject{{"type", "integer"}, {"minimum", std::numeric_limits<std::int32_t>::min()}, {"maximum", std::numeric_limits<std::int32_t>::max()}});
    const auto response = object({{"event", positive}, {"sample", natural}, {"captured_ns", natural}, {"uncertainty_ns", uncertainty}, {"code", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", std::numeric_limits<std::uint32_t>::max()}}}},
                                 {"event", "sample", "captured_ns", "code"});
    JSONObject frame{{"event", positive}, {"sample", JSONObject{{"type", "integer"}, {"minimum", -1}}}, {"decided_ns", natural}, {"submitted_ns", natural}, {"processing_start_ns", natural}, {"presented", observation}, {"trigger", object(trigger, {"domain", "ns"})}, {"marker", object(marker, {"domain", "ns", "label"})}, {"response", response}, {"measured", observation}};
    auto slot = frame;
    slot.insert("alpha", JSONObject{{"type", "object"}, {"description", "Unmodified alpha_feedback summary, or {} for source loss."}});
    const auto input = object(slot, {"event", "sample", "alpha", "decided_ns", "submitted_ns"});
    entry.params = object({{"host_domain", text}, {"channel", text}, {"first_ns", natural}, {"period_ns", positive}, {"max_age_ns", positive}, {"filter_delay_ns", natural}, {"slots", array(input)}}, {"host_domain", "channel", "first_ns", "period_ns", "max_age_ns", "slots"});
    frame.insert("requested_ns", natural);
    frame.insert("status", text);
    frame.insert("level", JSONObject{{"type", JSONArray{"number", "null"}}, {"minimum", 0}, {"maximum", 1}});
    const auto output = object(frame, {"event", "sample", "decided_ns", "submitted_ns", "requested_ns", "status", "level"});
    const auto stats = object({{"count", natural}, {"p50", integer}, {"p99", integer}, {"p999", integer}}, {"count"});
    JSONObject report{{"offline", JSONObject{{"type", "boolean"}}}, {"channel", text}, {"host_domain", text}, {"frames", array(output)}, {"late", natural}, {"missed", natural}, {"blank", natural}, {"source_faults", natural}, {"processing_ns", stats}, {"decision_to_submission_ns", stats}, {"submission_to_presentation_ns", stats}, {"presentation_to_measurement_ns", stats}, {"measurement_minus_trigger_ns", stats}, {"capture_minus_measurement_ns", stats}};
    const auto required = JSONArray::from_string_list(report.keys());
    report.insert("window_span_ns", natural);
    report.insert("filter_delay_ns", natural);
    entry.result = object(report, required);
    const JSONObject alpha{{"name", "alpha"}, {"kind", "other"}, {"channel", "Oz"}, {"sfreq", 100}, {"window", 100}, {"hop", 25}, {"sample", 274}, {"version", 8}, {"status", "feedback"}, {"power_v2", 3e-12}, {"z_score", -1}};
    const JSONObject example{{"event", 9}, {"sample", 274}, {"alpha", alpha}, {"processing_start_ns", 4000000}, {"decided_ns", 5000000}, {"submitted_ns", 10000000}};
    entry.examples = {JSONObject{{"host_domain", "simulation"}, {"channel", "Oz"}, {"first_ns", 10000000}, {"period_ns", 250000000}, {"max_age_ns", 10000000}, {"slots", JSONArray{example}}}};
    entry.handler = replay_alpha;
    return entry;
}
