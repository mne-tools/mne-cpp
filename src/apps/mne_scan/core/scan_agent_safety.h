//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_agent_safety.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The mitigations of what agents do in MNE Scan (D67): where they record, the disk space of a recording,
 *           and the stimulation protocols the operator confirms with limits.
 *
 * Recording by agents: an agent writes only below the operator's recording folder (scan_path_inside()), never over an
 * existing file (scan_unused_file() chooses a new name where the agent named none), and only when the disk holds the
 * stated duration at the recording's data rate with a margin (scan_disk_budget(), scan_check_disk()); while any
 * recording runs the session warns when less than kScanDiskWarnSeconds are left and stops it cleanly at the reserve,
 * before the disk is full.
 *
 * Stimulation by agents: ScanStimulation holds the protocol an agent proposes, the limits the operator confirms it
 * with (maximum rate, maximum total duration, maximum intensity) and the run of a confirmed protocol; it refuses what
 * exceeds the limits with a hint. Nothing here knows about clients or grants: ScanSession applies the rules to agents.
 */

#ifndef MNE_SCAN_AGENT_SAFETY_H
#define MNE_SCAN_AGENT_SAFETY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The least free space a recording leaves on its disk, in bytes; the reserve is at least this. @since 3.0.0 */
inline constexpr std::uint64_t kScanDiskReserveBytes = 64ULL * 1024ULL * 1024ULL;

/** Seconds of data the reserve holds besides, so a fast recording stops in time. @since 3.0.0 */
inline constexpr double kScanDiskReserveSeconds = 30.0;

/** Seconds left before the reserve below which the session warns. @since 3.0.0 */
inline constexpr double kScanDiskWarnSeconds = 300.0;

/** The margin on the bytes of a stated duration: the file's headers, tags and annotations. @since 3.0.0 */
inline constexpr double kScanDiskMargin = 1.25;

/** The duration a recording is checked for when its caller states none, in seconds. @since 3.0.0 */
inline constexpr double kScanDefaultRecordingSeconds = 600.0;

//=============================================================================================================
/**
 * @brief The disk space of a recording: what is free, what the recording writes per second, the reserve it leaves
 * and the time left until it.
 *
 * @since 3.0.0
 */
struct ScanDiskBudget
{
    std::optional<std::uint64_t> free_bytes{}; /**< Free on the disk of the folder; none if unknown. */
    double rate_bytes_per_s = 0.0;             /**< What the recording writes per second; 0 if unknown. */
    std::uint64_t reserve_bytes = 0;           /**< What stays free: a recording stops when the free space falls to it. */
    std::optional<double> seconds_left{};      /**< Until the reserve at the rate; none without a rate or free space. */
    std::string state{"unknown"};              /**< "ok", "low" (less than kScanDiskWarnSeconds left), "full" (at the reserve) or "unknown". */

    /** @return {"free_bytes", "rate_bytes_per_s", "reserve_bytes", "seconds_left", "state", "warn_seconds"}. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @param[in] free_bytes         Free space on the disk; none if unknown.
 * @param[in] rate_bytes_per_s   What the recording writes per second; 0 if unknown.
 *
 * @return The budget: the reserve is the larger of kScanDiskReserveBytes and kScanDiskReserveSeconds of data.
 *
 * @since 3.0.0
 */
ScanDiskBudget scan_disk_budget(std::optional<std::uint64_t> free_bytes, double rate_bytes_per_s);

//=============================================================================================================
/**
 * @param[in] budget       The disk's budget.
 * @param[in] duration_s   The duration the caller states.
 *
 * @return The bytes the duration needs: its data with kScanDiskMargin and the reserve.
 *
 * @since 3.0.0
 */
std::uint64_t scan_bytes_needed(const ScanDiskBudget& budget, double duration_s);

//=============================================================================================================
/**
 * @param[in] budget       The disk's budget.
 * @param[in] duration_s   The duration the caller states.
 *
 * @return The error "disk_space" with what is free, what is needed and a hint, or nothing when it fits (or the free
 *         space is unknown).
 *
 * @since 3.0.0
 */
std::optional<CommandError> scan_check_disk(const ScanDiskBudget& budget, double duration_s);

//=============================================================================================================
/**
 * @param[in] folder   A folder.
 * @param[in] file     A file.
 *
 * @return Whether @p file lies below @p folder, after both are made absolute and normal and their existing parts
 *         resolved (links, ".."); false for an empty folder.
 *
 * @since 3.0.0
 */
bool scan_path_inside(const std::filesystem::path& folder, const std::filesystem::path& file);

//=============================================================================================================
/**
 * @param[in] file   A file to write.
 *
 * @return @p file if neither it nor the digitization beside it exists, else the first free name with "_2", "_3", ...
 *         before a "_raw" or "-raw" suffix ("sub-01_2_raw.fif") or the extension.
 *
 * @since 3.0.0
 */
std::filesystem::path scan_unused_file(const std::filesystem::path& file);

//=============================================================================================================
/**
 * @param[in] file   A recording.
 *
 * @return The digitization a recording saves beside it: "sub-01_raw.fif" gives "sub-01-dig.fif".
 *
 * @since 3.0.0
 */
std::filesystem::path scan_digitization_file(const std::filesystem::path& file);

//=============================================================================================================
/**
 * @param[in] file   A file.
 *
 * @return Its SHA-256 as 64 hexadecimal digits; empty if it cannot be read.
 *
 * @since 3.0.0
 */
std::string scan_file_sha256(const std::filesystem::path& file);

//=============================================================================================================
/**
 * @brief A stimulation protocol an agent wants to run: target, rate, duration and intensity of its stimuli.
 *
 * @since 3.0.0
 */
struct ScanStimulationProtocol
{
    std::string name{};              /**< What it is called, e.g. "10 Hz train". */
    std::string target{"simulated"}; /**< "simulated" (the session's simulated stimulator), "setup" (the stimulation outputs of the loaded setup) or an opened device (its impedance check). */
    double rate_hz = 1.0;            /**< Stimuli per second. */
    double duration_s = 1.0;         /**< How long it runs, in seconds. */
    double intensity = 0.0;          /**< Intensity of each stimulus, in unit. */
    std::string unit{"mA"};          /**< Unit of the intensity, e.g. "mA", "V", "% MSO". */
    double pulse_ms = 0.2;           /**< Width of a stimulus, in milliseconds. */
    std::string description{};       /**< What it is for, for the operator. */

    /** @return The protocol as JSON. */
    [[nodiscard]] JSONObject to_json() const;

    /**
     * @param[in] json   A protocol as JSON (to_json(); missing keys keep the defaults).
     *
     * @return The protocol, or "invalid_params" (rate, duration or intensity not positive or not finite, no name).
     */
    [[nodiscard]] static std::expected<ScanStimulationProtocol, CommandError> from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * @brief The limits the operator confirms a stimulation protocol with.
 *
 * @since 3.0.0
 */
struct ScanStimulationLimits
{
    double max_rate_hz = 0.0;    /**< Most stimuli per second. */
    double max_duration_s = 0.0; /**< Most seconds of stimulation in total, over every run of the protocol. */
    double max_intensity = 0.0;  /**< Highest intensity of a stimulus, in the protocol's unit. */

    /** @return {"max_rate_hz", "max_duration_s", "max_intensity"}. */
    [[nodiscard]] JSONObject to_json() const;

    /**
     * @param[in] json   Limits as JSON (to_json()).
     *
     * @return The limits, or "invalid_params" (a limit missing, not positive or not finite).
     */
    [[nodiscard]] static std::expected<ScanStimulationLimits, CommandError> from_json(const JSONObject& json);
};

//=============================================================================================================
/**
 * The stimulation of a session: the protocol an agent proposed, the limits the operator confirmed it with, and its
 * runs. A run delivers stimuli at its rate for its duration (due()); the total duration of every run of the protocol
 * stays within the limit. Not thread-safe: the session guards it.
 *
 * @brief A stimulation protocol, its limits and its runs.
 *
 * @since 3.0.0
 */
class ScanStimulation
{
public:
    using Clock = std::chrono::steady_clock;

    /** @brief Where the protocol is. */
    enum class State : std::uint8_t
    {
        None,      /**< No protocol. */
        Proposed,  /**< An agent proposed one; the operator has not confirmed it. */
        Confirmed, /**< The operator confirmed it with limits; nothing runs. */
        Running    /**< A run delivers stimuli. */
    };

    /** @brief One stimulus of a run. */
    struct Stimulus
    {
        std::uint64_t index = 0; /**< Number in the run, from 1 on. */
        double at_s = 0.0;       /**< When, in seconds after the start of the run. */
        double intensity = 0.0;  /**< Its intensity, in the protocol's unit. */
    };

    //=========================================================================================================
    /**
     * Takes a protocol to confirm; it replaces one proposed or confirmed before, which needs confirming again.
     *
     * @param[in] protocol   The protocol.
     * @param[in] by         Who proposed it (a client as JSON).
     *
     * @return Nothing, or "busy" while a run goes on.
     */
    std::optional<CommandError> propose(ScanStimulationProtocol protocol, JSONObject by);

    //=========================================================================================================
    /**
     * The operator confirms the proposed protocol with limits.
     *
     * @param[in] limits   Maximum rate, total duration and intensity.
     * @param[in] by       Who confirmed it.
     *
     * @return Nothing, or "not_proposed" (no protocol to confirm) or "busy" (a run goes on).
     */
    std::optional<CommandError> confirm(ScanStimulationLimits limits, JSONObject by);

    /** Drops the protocol, proposed or confirmed; nothing while a run goes on. @return Whether it was dropped. */
    bool reject();

    //=========================================================================================================
    /**
     * @param[in] rate_hz      Stimuli per second of a run.
     * @param[in] duration_s   Its duration.
     * @param[in] intensity    Its intensity.
     *
     * @return Why a run with these values may not start: "no_protocol" (none confirmed), "busy" (one runs),
     *         "limit_exceeded" (above a limit, with the limit and what is left in the hint), "invalid_params";
     *         nothing when it may.
     */
    [[nodiscard]] std::optional<CommandError> check(double rate_hz, double duration_s, double intensity) const;

    //=========================================================================================================
    /**
     * Starts a run of the confirmed protocol (check() first).
     *
     * @param[in] rate_hz      Stimuli per second.
     * @param[in] duration_s   Duration.
     * @param[in] intensity    Intensity.
     * @param[in] by           Who started it.
     * @param[in] now          The time of the start.
     *
     * @return Nothing, or why it may not start (check()).
     */
    std::optional<CommandError> start(double rate_hz, double duration_s, double intensity, JSONObject by, Clock::time_point now);

    //=========================================================================================================
    /**
     * @param[in] now   The time now.
     *
     * @return The stimuli of the run due since the last call, up to @p now and the end of the run; the run ends with
     *         its last stimulus (finished() then says so once).
     */
    std::vector<Stimulus> due(Clock::time_point now);

    /** @return Whether a run ended by itself since the last call (its duration passed); resets it. */
    bool finished();

    //=========================================================================================================
    /**
     * Stops a run; its time counts against the limit of the total duration.
     *
     * @param[in] now   The time of the stop.
     *
     * @return Whether a run was stopped.
     */
    bool stop(Clock::time_point now);

    /** @return The state. */
    [[nodiscard]] State state() const noexcept;

    /** @return The protocol; meaningful from Proposed on. */
    [[nodiscard]] const ScanStimulationProtocol& protocol() const noexcept;

    /** @return The limits; meaningful from Confirmed on. */
    [[nodiscard]] const ScanStimulationLimits& limits() const noexcept;

    /** @return Seconds of stimulation of the protocol so far, the current run up to @p now included. */
    [[nodiscard]] double used_seconds(Clock::time_point now) const;

    /** @return Who started the current or last run. */
    [[nodiscard]] const JSONObject& started_by() const noexcept;

    /**
     * @param[in] now   The time now.
     *
     * @return {"state", "protocol", "proposed_by", "limits", "confirmed_by", "used_s", "remaining_s", "run": {"rate_hz",
     *         "duration_s", "intensity", "stimuli", "elapsed_s", "by"}}.
     */
    [[nodiscard]] JSONObject to_json(Clock::time_point now) const;

    /** @return "none", "proposed", "confirmed" or "running". */
    [[nodiscard]] static std::string_view state_name(State state) noexcept;

private:
    State m_state = State::None;
    ScanStimulationProtocol m_protocol{};
    ScanStimulationLimits m_limits{};
    JSONObject m_proposedBy{};
    JSONObject m_confirmedBy{};
    JSONObject m_startedBy{};
    double m_usedBefore = 0.0; /**< Seconds of the finished runs. */
    double m_rate = 0.0;
    double m_duration = 0.0;
    double m_intensity = 0.0;
    std::uint64_t m_delivered = 0;
    bool m_finished = false;
    Clock::time_point m_startedAt{};
};

} // namespace mne

#endif // MNE_SCAN_AGENT_SAFETY_H
