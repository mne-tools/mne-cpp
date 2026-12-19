//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_job.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The long commands of an Application (CommandKind::Job): their work on a thread of its own with
 *           progress and cancellation, their state for app.jobs, app.job and app.cancel.
 */

#ifndef VIZ_APPLICATION_JOB_H
#define VIZ_APPLICATION_JOB_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <expected>
#include <functional>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne
{
struct CommandError;
} // namespace mne

namespace mne::viz
{

//=============================================================================================================
/**
 * Where a job is.
 *
 * @since 3.0.0
 */
enum class JobState
{
    Running,  /**< Its work runs, or its result is being applied. */
    Done,     /**< It ended with a result. */
    Failed,   /**< It ended with an error. */
    Cancelled /**< It was cancelled before it ended; a job whose work ended what it did before it heard of the cancel is Done. */
};

//=============================================================================================================
/**
 * @param[in] state     A state.
 *
 * @return Its name in JSON: "running", "done", "failed" or "cancelled".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view job_state_name(JobState state);

//=============================================================================================================
/**
 * @brief A job as app.jobs and app.job report it.
 *
 * @snippet ex_viz_application/main.cpp job_usage
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT JobStatus
{
    std::string id;                     /**< The job, e.g. "3". */
    std::string command;                /**< The command that started it. */
    std::string label;                  /**< What it does, for people. */
    JobState state = JobState::Running; /**< Where it is. */
    double fraction = 0.0;              /**< How much of its work is done, 0 to 1. */
    std::string message;                /**< What its work does now. */
    double seconds = 0.0;               /**< How long it ran (runs). */
    JSONValue result;                   /**< Its result when done. */
    std::string error;                  /**< Its error code when failed, e.g. "failed". */
    std::string error_message;          /**< Its error message when failed. */
    std::string error_hint;             /**< What to do about its error; empty if nothing helps. @since 3.0.0 */

    /** @return {"job", "command", "label", "state", "progress", "message", "seconds"} and "result" or "error". */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief What the work of a job sees: where it reports progress and whether it was cancelled. Any thread may use
 * it.
 *
 * @snippet ex_viz_application/main.cpp job_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT JobContext
{
public:
    /** Receives the progress of the work. */
    using Sink = std::function<void(double fraction, std::string_view message)>;

    //=========================================================================================================
    /**
     * @param[in] cancelled     Set when the job is cancelled.
     * @param[in] sink          Receives the progress.
     */
    JobContext(const std::atomic<bool>& cancelled, Sink sink);

    //=========================================================================================================
    /**
     * Reports progress.
     *
     * @param[in] fraction  How much is done, 0 to 1.
     * @param[in] message   What is being done; empty keeps the last message.
     */
    void progress(double fraction, std::string_view message = {}) const;

    /** @return Whether the job was cancelled; the work should end soon after. */
    [[nodiscard]] bool cancelled() const noexcept;

    /** @return A progress callback that reports and returns false once the job is cancelled (mne::SetupProgress). */
    [[nodiscard]] std::function<bool(double, std::string_view)> reporter() const;

private:
    const std::atomic<bool>& m_cancelled;
    Sink m_sink;
};

//=============================================================================================================
/**
 * @brief The plan of a job, made on the application's thread by the command: the work that runs on a thread of
 * its own and what is done with its result on the application's thread.
 *
 * @snippet ex_viz_application/main.cpp job_usage
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT JobPlan
{
    /** The work; it must not touch the application's state. */
    using Work = std::function<std::expected<JSONValue, CommandError>(const JobContext& job)>;

    /** Applies the result of the work to the application; its result is the job's result. */
    using Finish = std::function<std::expected<JSONValue, CommandError>(const JSONValue& result)>;

    std::string label; /**< What the job does, for people. */
    Work work;         /**< The work. */
    Finish finish;     /**< Applies the result; empty to keep the work's result. */
};

//=============================================================================================================
/**
 * @brief The plan of a command that computes long but answers with its result like any other
 * (Application::add_compute_command()): made on the application's thread from the parameters and the state then,
 * computed off that thread and committed on it again.
 *
 * The computation and the commit share what they need through the plan's captures (e.g. a std::shared_ptr to the
 * result). The computation must read only what the plan captured - immutable snapshots of the application's state,
 * such as std::shared_ptr<const T> - since the application's thread changes its state meanwhile; the commit sees the
 * state then and may refuse a result that no longer fits.
 *
 * @snippet ex_viz_application/main.cpp compute_usage
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT ComputePlan
{
    /** The computation: off the application's thread when the command came from another thread. */
    using Compute = std::function<std::expected<void, CommandError>()>;

    /** Applies the computation's result to the application's state; its outcome is the command's. */
    using Commit = std::function<std::expected<JSONValue, CommandError>()>;

    Compute compute; /**< The computation; empty if there is nothing to compute. */
    Commit commit;   /**< The commit; empty to answer {}. */
};

} // namespace mne::viz

#endif // VIZ_APPLICATION_JOB_H
