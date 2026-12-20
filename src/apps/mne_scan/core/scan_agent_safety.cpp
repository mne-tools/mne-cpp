//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_agent_safety.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the recording rules of agents and of ScanStimulation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_agent_safety.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <fstream>
#include <span>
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

/** @return Bytes in MiB, for messages. */
double mebibytes(std::uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

/** @return Whether a number is finite and above zero. */
bool positive(double value)
{
    return std::isfinite(value) && value > 0.0;
}

/** @return A path made absolute and normal, its existing part resolved (links, ".."). */
std::filesystem::path resolved(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::path absolute = std::filesystem::absolute(path, error);
    if (error) {
        absolute = path;
    }
    std::filesystem::path canonical = std::filesystem::weakly_canonical(absolute, error);
    return (error ? absolute : canonical).lexically_normal();
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject ScanDiskBudget::to_json() const
{
    JSONObject json{{"rate_bytes_per_s", rate_bytes_per_s}, {"reserve_bytes", static_cast<std::int64_t>(reserve_bytes)}, {"state", state}, {"warn_seconds", kScanDiskWarnSeconds}};
    // Inserted one by one: GCC 14 with --coverage -O1 takes a JSONValue chosen by ?: for uninitialised
    if (free_bytes) {
        json.insert("free_bytes", static_cast<std::int64_t>(*free_bytes));
    } else {
        json.insert("free_bytes", nullptr);
    }
    if (seconds_left) {
        json.insert("seconds_left", *seconds_left);
    } else {
        json.insert("seconds_left", nullptr);
    }
    return json;
}

//=============================================================================================================

ScanDiskBudget mne::scan_disk_budget(std::optional<std::uint64_t> free_bytes, double rate_bytes_per_s)
{
    ScanDiskBudget budget;
    budget.free_bytes = free_bytes;
    budget.rate_bytes_per_s = positive(rate_bytes_per_s) ? rate_bytes_per_s : 0.0;
    budget.reserve_bytes = std::max(kScanDiskReserveBytes, static_cast<std::uint64_t>(std::ceil(budget.rate_bytes_per_s * kScanDiskReserveSeconds)));
    if (!free_bytes) {
        return budget;
    }
    if (*free_bytes <= budget.reserve_bytes) {
        budget.seconds_left = 0.0;
        budget.state = "full";
        return budget;
    }
    if (budget.rate_bytes_per_s <= 0.0) {
        budget.state = "ok";
        return budget;
    }
    budget.seconds_left = static_cast<double>(*free_bytes - budget.reserve_bytes) / budget.rate_bytes_per_s;
    budget.state = *budget.seconds_left < kScanDiskWarnSeconds ? "low" : "ok";
    return budget;
}

//=============================================================================================================

std::uint64_t mne::scan_bytes_needed(const ScanDiskBudget& budget, double duration_s)
{
    const double data = budget.rate_bytes_per_s * std::max(0.0, duration_s) * kScanDiskMargin;
    return budget.reserve_bytes + static_cast<std::uint64_t>(std::ceil(data));
}

//=============================================================================================================

std::optional<CommandError> mne::scan_check_disk(const ScanDiskBudget& budget, double duration_s)
{
    if (!budget.free_bytes) {
        return std::nullopt;
    }
    const std::uint64_t needed = scan_bytes_needed(budget, duration_s);
    if (*budget.free_bytes >= needed) {
        return std::nullopt;
    }
    const std::string fits = budget.seconds_left && budget.rate_bytes_per_s > 0.0 ? std::format("; it holds about {:.0f} s at this rate", *budget.seconds_left / kScanDiskMargin) : std::string();
    return CommandError{"disk_space",
                        std::format("{:.0f} s of recording need {:.1f} MiB ({:.1f} MiB/s with a margin of {:.0f} %, and {:.1f} MiB left free), the disk has {:.1f} MiB free{}", duration_s,
                                    mebibytes(needed), budget.rate_bytes_per_s / (1024.0 * 1024.0), (kScanDiskMargin - 1.0) * 100.0, mebibytes(budget.reserve_bytes),
                                    mebibytes(*budget.free_bytes), fits),
                        "state a shorter duration_s, or ask the operator to free space or to choose another recording folder (recording.disk tells what fits)"};
}

//=============================================================================================================

bool mne::scan_path_inside(const std::filesystem::path& folder, const std::filesystem::path& file)
{
    if (folder.empty() || file.empty()) {
        return false;
    }
    const std::filesystem::path base = resolved(folder);
    const std::filesystem::path target = resolved(file);
    auto inner = target.begin();
    for (auto outer = base.begin(); outer != base.end(); ++outer, ++inner) {
        if (outer->empty() && std::next(outer) == base.end()) {
            break; // a trailing separator
        }
        if (inner == target.end() || *inner != *outer) {
            return false;
        }
    }
    return inner != target.end();
}

//=============================================================================================================

std::filesystem::path mne::scan_digitization_file(const std::filesystem::path& file)
{
    std::string stem = utf8_from_path(file.stem());
    for (const std::string_view suffix : {"_raw", "-raw"}) {
        if (stem.ends_with(suffix)) {
            stem.resize(stem.size() - suffix.size());
            break;
        }
    }
    return file.parent_path() / path_from_utf8(stem + "-dig.fif");
}

//=============================================================================================================

std::filesystem::path mne::scan_unused_file(const std::filesystem::path& file)
{
    const auto taken = [](const std::filesystem::path& candidate) {
        std::error_code error;
        return std::filesystem::exists(candidate, error) || std::filesystem::exists(scan_digitization_file(candidate), error);
    };
    if (!taken(file)) {
        return file;
    }
    std::string stem = utf8_from_path(file.stem());
    std::string suffix;
    for (const std::string_view raw : {"_raw", "-raw"}) {
        if (stem.ends_with(raw)) {
            suffix = std::string(raw);
            stem.resize(stem.size() - raw.size());
            break;
        }
    }
    const std::string extension = utf8_from_path(file.extension());
    for (int n = 2;; ++n) {
        const std::filesystem::path candidate = file.parent_path() / path_from_utf8(std::format("{}_{}{}{}", stem, n, suffix, extension));
        if (!taken(candidate)) {
            return candidate;
        }
    }
}

//=============================================================================================================

std::string mne::scan_file_sha256(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    SHA256 hash;
    std::vector<char> buffer(std::size_t{1} << 20U);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize read = in.gcount();
        if (read <= 0) {
            break;
        }
        hash.update(std::as_bytes(std::span(buffer.data(), static_cast<std::size_t>(read))));
    }
    if (in.bad()) {
        return {};
    }
    const SHA256::Digest digest = hash.digest();
    return to_hex(std::span<const std::byte>(digest));
}

//=============================================================================================================
// ScanStimulationProtocol and ScanStimulationLimits
//=============================================================================================================

JSONObject ScanStimulationProtocol::to_json() const
{
    return JSONObject{{"name", name}, {"target", target}, {"rate_hz", rate_hz}, {"duration_s", duration_s}, {"intensity", intensity}, {"unit", unit}, {"pulse_ms", pulse_ms}, {"description", description}, {"stimuli", static_cast<std::int64_t>(std::floor(rate_hz * duration_s))}};
}

//=============================================================================================================

std::expected<ScanStimulationProtocol, CommandError> ScanStimulationProtocol::from_json(const JSONObject& json)
{
    ScanStimulationProtocol protocol;
    protocol.name = json["name"].to_std_string();
    protocol.target = std::string(json["target"].to_string(protocol.target));
    protocol.rate_hz = json["rate_hz"].to_double(protocol.rate_hz);
    protocol.duration_s = json["duration_s"].to_double(protocol.duration_s);
    protocol.intensity = json["intensity"].to_double(protocol.intensity);
    protocol.unit = std::string(json["unit"].to_string(protocol.unit));
    protocol.pulse_ms = json["pulse_ms"].to_double(protocol.pulse_ms);
    protocol.description = json["description"].to_std_string();
    if (protocol.name.empty()) {
        return std::unexpected(CommandError{"invalid_params", "a stimulation protocol needs a name", "name it, e.g. \"10 Hz train\", so the operator knows what to confirm"});
    }
    if (protocol.target.empty()) {
        protocol.target = "simulated";
    }
    if (!positive(protocol.rate_hz) || !positive(protocol.duration_s) || !positive(protocol.intensity) || !positive(protocol.pulse_ms)) {
        return std::unexpected(CommandError{"invalid_params", "rate_hz, duration_s, intensity and pulse_ms of a stimulation protocol must be positive numbers",
                                            "state the protocol as it should run; the operator confirms it with limits"});
    }
    return protocol;
}

//=============================================================================================================

JSONObject ScanStimulationLimits::to_json() const
{
    return JSONObject{{"max_rate_hz", max_rate_hz}, {"max_duration_s", max_duration_s}, {"max_intensity", max_intensity}};
}

//=============================================================================================================

std::expected<ScanStimulationLimits, CommandError> ScanStimulationLimits::from_json(const JSONObject& json)
{
    ScanStimulationLimits limits;
    limits.max_rate_hz = json["max_rate_hz"].to_double(0.0);
    limits.max_duration_s = json["max_duration_s"].to_double(0.0);
    limits.max_intensity = json["max_intensity"].to_double(0.0);
    if (!positive(limits.max_rate_hz) || !positive(limits.max_duration_s) || !positive(limits.max_intensity)) {
        return std::unexpected(CommandError{"invalid_params", "max_rate_hz, max_duration_s and max_intensity must be positive numbers",
                                            "the operator sets every limit: the most stimuli per second, the most seconds in total and the highest intensity"});
    }
    return limits;
}

//=============================================================================================================
// ScanStimulation
//=============================================================================================================

std::optional<CommandError> ScanStimulation::propose(ScanStimulationProtocol protocol, JSONObject by)
{
    if (m_state == State::Running) {
        return CommandError{"busy", "a stimulation runs", "stimulation.stop ends it; then propose the next protocol"};
    }
    m_protocol = std::move(protocol);
    m_proposedBy = std::move(by);
    m_confirmedBy = JSONObject();
    m_limits = {};
    m_usedBefore = 0.0;
    m_delivered = 0;
    m_state = State::Proposed;
    return std::nullopt;
}

//=============================================================================================================

std::optional<CommandError> ScanStimulation::confirm(ScanStimulationLimits limits, JSONObject by)
{
    if (m_state == State::Running) {
        return CommandError{"busy", "a stimulation runs", "stimulation.stop ends it first"};
    }
    if (m_state != State::Proposed) {
        return CommandError{"not_proposed", "no stimulation protocol waits for confirmation", "an agent proposes one with stimulation.propose"};
    }
    m_limits = limits;
    m_confirmedBy = std::move(by);
    m_state = State::Confirmed;
    return std::nullopt;
}

//=============================================================================================================

bool ScanStimulation::reject()
{
    if (m_state == State::Running || m_state == State::None) {
        return false;
    }
    m_state = State::None;
    m_protocol = {};
    m_limits = {};
    m_proposedBy = JSONObject();
    m_confirmedBy = JSONObject();
    m_usedBefore = 0.0;
    return true;
}

//=============================================================================================================

std::optional<CommandError> ScanStimulation::check(double rate_hz, double duration_s, double intensity) const
{
    if (m_state == State::Running) {
        return CommandError{"busy", "a stimulation runs", "stimulation.stop ends it; stimulation.status shows it"};
    }
    if (m_state != State::Confirmed) {
        return CommandError{"no_protocol",
                            m_state == State::Proposed ? "the stimulation protocol is not confirmed yet" : "no stimulation protocol is confirmed",
                            "an agent proposes the protocol with stimulation.propose; the operator confirms it with its limits in the window (or stimulation.confirm)"};
    }
    if (!positive(rate_hz) || !positive(duration_s) || !positive(intensity)) {
        return CommandError{"invalid_params", "rate_hz, duration_s and intensity must be positive numbers", "stimulation.status shows the confirmed protocol and its limits"};
    }
    const double left = std::max(0.0, m_limits.max_duration_s - m_usedBefore);
    std::vector<std::string> over;
    if (rate_hz > m_limits.max_rate_hz) {
        over.push_back(std::format("the rate {:g} Hz is above the operator's limit of {:g} Hz", rate_hz, m_limits.max_rate_hz));
    }
    if (intensity > m_limits.max_intensity) {
        over.push_back(std::format("the intensity {:g} {} is above the operator's limit of {:g} {}", intensity, m_protocol.unit, m_limits.max_intensity, m_protocol.unit));
    }
    if (duration_s > left) {
        over.push_back(std::format("{:g} s are more than the {:g} s left of the operator's limit of {:g} s in total", duration_s, left, m_limits.max_duration_s));
    }
    if (over.empty()) {
        return std::nullopt;
    }
    std::string message;
    for (const std::string& part : over) {
        message += (message.empty() ? "" : "; ") + part;
    }
    return CommandError{"limit_exceeded", message,
                        std::format("stay within the limits the operator confirmed (at most {:g} Hz, {:g} {}, {:g} s left), or propose a new protocol for the operator to confirm",
                                    m_limits.max_rate_hz, m_limits.max_intensity, m_protocol.unit, left)};
}

//=============================================================================================================

std::optional<CommandError> ScanStimulation::start(double rate_hz, double duration_s, double intensity, JSONObject by, Clock::time_point now)
{
    if (std::optional<CommandError> refused = check(rate_hz, duration_s, intensity)) {
        return refused;
    }
    m_rate = rate_hz;
    m_duration = duration_s;
    m_intensity = intensity;
    m_delivered = 0;
    m_finished = false;
    m_startedAt = now;
    m_startedBy = std::move(by);
    m_state = State::Running;
    return std::nullopt;
}

//=============================================================================================================

std::vector<ScanStimulation::Stimulus> ScanStimulation::due(Clock::time_point now)
{
    std::vector<Stimulus> stimuli;
    if (m_state != State::Running) {
        return stimuli;
    }
    const double elapsed = std::chrono::duration<double>(now - m_startedAt).count();
    // Stimulus k (from 0) at k / rate, within the duration
    const auto total = static_cast<std::uint64_t>(std::max(0.0, std::ceil(m_duration * m_rate - 1e-9)));
    const auto reached = static_cast<std::uint64_t>(std::max(0.0, std::floor(elapsed * m_rate))) + 1U;
    const std::uint64_t until = std::min(total, reached);
    for (std::uint64_t k = m_delivered; k < until; ++k) {
        stimuli.push_back(Stimulus{.index = k + 1U, .at_s = static_cast<double>(k) / m_rate, .intensity = m_intensity});
    }
    m_delivered = std::max(m_delivered, until);
    if (elapsed >= m_duration) {
        m_usedBefore += m_duration;
        m_state = State::Confirmed;
        m_finished = true;
    }
    return stimuli;
}

//=============================================================================================================

bool ScanStimulation::finished()
{
    return std::exchange(m_finished, false);
}

//=============================================================================================================

bool ScanStimulation::stop(Clock::time_point now)
{
    if (m_state != State::Running) {
        return false;
    }
    m_usedBefore += std::min(m_duration, std::chrono::duration<double>(now - m_startedAt).count());
    m_state = State::Confirmed;
    return true;
}

//=============================================================================================================

ScanStimulation::State ScanStimulation::state() const noexcept
{
    return m_state;
}

//=============================================================================================================

const ScanStimulationProtocol& ScanStimulation::protocol() const noexcept
{
    return m_protocol;
}

//=============================================================================================================

const ScanStimulationLimits& ScanStimulation::limits() const noexcept
{
    return m_limits;
}

//=============================================================================================================

double ScanStimulation::used_seconds(Clock::time_point now) const
{
    if (m_state != State::Running) {
        return m_usedBefore;
    }
    return m_usedBefore + std::min(m_duration, std::chrono::duration<double>(now - m_startedAt).count());
}

//=============================================================================================================

const JSONObject& ScanStimulation::started_by() const noexcept
{
    return m_startedBy;
}

//=============================================================================================================

std::string_view ScanStimulation::state_name(State state) noexcept
{
    switch (state) {
        case State::Proposed:
            return "proposed";
        case State::Confirmed:
            return "confirmed";
        case State::Running:
            return "running";
        case State::None:
            break;
    }
    return "none";
}

//=============================================================================================================

JSONObject ScanStimulation::to_json(Clock::time_point now) const
{
    JSONObject json{{"state", std::string(state_name(m_state))}};
    if (m_state == State::None) {
        return json;
    }
    json.insert("protocol", m_protocol.to_json());
    json.insert("proposed_by", m_proposedBy);
    if (m_state == State::Proposed) {
        return json;
    }
    const double used = used_seconds(now);
    json.insert("limits", m_limits.to_json());
    json.insert("confirmed_by", m_confirmedBy);
    json.insert("used_s", used);
    json.insert("remaining_s", std::max(0.0, m_limits.max_duration_s - used));
    if (m_state == State::Running) {
        json.insert("run", JSONObject{{"rate_hz", m_rate}, {"duration_s", m_duration}, {"intensity", m_intensity}, {"stimuli", static_cast<std::int64_t>(m_delivered)}, {"elapsed_s", std::min(m_duration, std::chrono::duration<double>(now - m_startedAt).count())}, {"by", m_startedBy}});
    }
    return json;
}
