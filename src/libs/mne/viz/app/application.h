//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Application: an MNE-CPP application whose every action is a command of its registry (D49, D50): the
 *           common commands (app.*, view.*, ui.*, edit.undo, edit.redo), undo and redo, the session document, the
 *           control channel, --registry-json, the headless runner and the window in Qt or SDL.
 */

#ifndef VIZ_APPLICATION_H
#define VIZ_APPLICATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application_job.h"
#include "application_session.h"
#include "command_history.h"
#include "window_runner.h"

#include <mne/base/json.h>
#include <mne/engine/engine_error.h>
#include <mne/engine/project_links.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne
{
class CommandRegistry;
class ControlServer;
class UpdateChecker;
struct ApplicationInstance;
struct CommandEntry;
struct CommandError;
} // namespace mne

namespace mne::viz
{

class ApplicationFrame;

//=============================================================================================================
/**
 * @brief The command line of an Application: the window's (parse_window_arguments()) and --headless,
 * --grant-agents and --registry-json.
 *
 * @snippet ex_viz_application/main.cpp window_usage
 *
 * @since 3.0.0
 */
struct ApplicationArguments
{
    WindowArguments window{};   /**< The window's arguments; --control opens the control channel, --frames ends a headless run too. */
    bool headless = false;      /**< --headless: serve the registry over the control channel without a window. */
    bool grant_agents = false;  /**< --grant-agents: agents may act from the start (a headless instance started by the MCP gateway). */
    bool registry_json = false; /**< --registry-json: print the registry as JSON and exit. */
};

//=============================================================================================================
/**
 * @brief An MNE-CPP application in one process whose every action is a command of its CommandRegistry, so menus,
 * the palette, shortcuts, the control channel, scripts and agents (mne_mcp) run the same commands (D50).
 *
 * The application registers its own namespace (e.g. "analyze.*"); the Application adds the commands every
 * application has:
 *
 * | Id | Does |
 * |---|---|
 * | app.open, app.save | Reads and writes the session document (ApplicationSession) |
 * | app.project | The document, its file, whether it changed and the recent files |
 * | app.quit, app.about | Ends the application; its name and version |
 * | app.update.status, app.update.check, app.update.settings | The update check (add_update_check() of mne_engine) |
 * | app.grant_agents, app.revoke_agents | Lets agents on the control channel act in this session, or makes them observe again |
 * | app.jobs, app.job, app.cancel | The long commands (add_job_command()) and the computations the window started (start()): their progress and result; cancels one |
 * | edit.undo, edit.redo | Walks the CommandHistory of the undoable commands |
 * | view.theme, view.palette, view.focus, view.maximise, view.layout | The window's theme (Light or Dark), palette and tiles |
 * | ui.inspect, ui.screenshot, ui.invoke, ui.commands, ui.menus, ui.tiles.list | The window's control endpoint (WindowEndpoint) |
 * | ui.tiles.show, ui.tiles.hide, ui.layout.reset, ui.inspector.mode, ui.inspector.toggle, ui.sidebar.toggle | The window's layout per step (WindowLayout), undoable |
 *
 * Commands run on the application's thread (the thread that made it): a call from the control channel waits for
 * the next update of the frame. A command that computes long (add_compute_command()) holds that thread only to plan
 * and to commit; it computes on the caller's thread and answers with its result when done, while the window keeps
 * updating; started by the window (start()) it computes on a thread of its own as a job and the window learns its
 * outcome at the commit. A long command (a job) plans its work there and returns {"job": id} at once; the
 * work runs on a thread of its own with progress and cancellation, and its result is applied on the application's
 * thread again. The control channel is off by default (--control); agents observe until the operator
 * grants acting (app.grant_agents, control.grant), except in a headless instance started with --grant-agents by the
 * gateway an agent uses.
 *
 * A window checks for a newer MNE-CPP once at startup in the background (update_checker(); at most daily, never in a
 * headless instance, switched off in settings.json or by the administrator's policy) and shows a toast when one is
 * available. An application that opens devices or records sets the checker's lockout, so nothing is checked or shown
 * while a device is open or a recording runs.
 *
 * @snippet ex_viz_application/main.cpp application_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT Application
{
public:
    /** Makes an undoable change: applies it and returns how to take it back and make it again. @since 3.0.0 */
    using UndoableHandler = std::function<std::expected<UndoableChange, CommandError>(const JSONObject& params)>;

    /** Fills a new frame with the application's views. @since 3.0.0 */
    using FrameSetup = std::function<void(ApplicationFrame& frame)>;

    /** Writes the application's state into the session before it is saved, or reads it after it was opened. @since 3.0.0 */
    using SessionHandler = std::function<void(ApplicationSession& session)>;

    /** Plans a job on the application's thread, or says why it cannot start. @since 3.0.0 */
    using JobHandler = std::function<std::expected<JobPlan, CommandError>(const JSONObject& params)>;

    /** Plans a computing command on the application's thread, or says why it cannot run. @since 3.0.0 */
    using ComputeHandler = std::function<std::expected<ComputePlan, CommandError>(const JSONObject& params)>;

    /** Receives the outcome of a command start() started, on the application's thread. @since 3.0.0 */
    using Completion = std::function<void(const std::expected<JSONValue, CommandError>& outcome)>;

    //=========================================================================================================
    /**
     * Registers the common commands.
     *
     * @param[in] description   The application.
     * @param[in] settings      Where its settings (recent files) are kept; empty for user_settings_dir()/\<program\>.
     *
     * @since 3.0.0
     */
    explicit Application(ApplicationDescription description, std::filesystem::path settings = {});

    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    /** @return The application. @since 3.0.0 */
    [[nodiscard]] const ApplicationDescription& description() const noexcept;

    /** @return The registry of every command. @since 3.0.0 */
    [[nodiscard]] CommandRegistry& registry() noexcept;

    /** @return The undo and redo history. @since 3.0.0 */
    [[nodiscard]] CommandHistory& history() noexcept;

    /** @return The session document. @since 3.0.0 */
    [[nodiscard]] ApplicationSession& session() noexcept;

    //=========================================================================================================
    /**
     * @return The update check of this application: UpdateChecker::set_lockout() says when a device is open or a
     *         recording runs, so no check runs and no notice shows then.
     *
     * @since 3.0.0
     */
    [[nodiscard]] UpdateChecker& update_checker() noexcept;

    //=========================================================================================================
    /**
     * @return What a person tells about this build when asking for help: the application, version, commit, build
     *         time, platform, window backend, MNE Launcher's channel, the installation and its folder (app.diagnostics,
     *         Copy diagnostic info, Report an issue).
     *
     * @since 3.0.0
     */
    [[nodiscard]] DiagnosticFacts diagnostic_facts() const;

    //=========================================================================================================
    /**
     * @return The address the link opens: the project's (project_links()), the issue prefilled with
     *         diagnostic_facts() for "report_issue", the application's manual for "manual"; empty for an unknown id.
     *
     * @param[in] id    A link, e.g. "forum", "report_issue" or "manual".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string link_url(std::string_view id) const;

    //=========================================================================================================
    /**
     * Adds a command of the application; its handler runs on the application's thread.
     *
     * @param[in] entry     The entry with its handler; source "application" if empty.
     *
     * @return Nothing, or the registry's error (a clash, an invalid schema or example).
     *
     * @since 3.0.0
     */
    EngineExpected<void> add_command(CommandEntry entry);

    //=========================================================================================================
    /**
     * Adds an undoable command: running it records its change in the history, marks the session as changed and
     * returns {"done": \<label\>}.
     *
     * @param[in] entry     The entry; its handler is ignored.
     * @param[in] apply     Makes the change.
     *
     * @return Nothing, or the registry's error.
     *
     * @since 3.0.0
     */
    EngineExpected<void> add_undoable_command(CommandEntry entry, UndoableHandler apply);

    //=========================================================================================================
    /**
     * Adds a long command (CommandKind::Job): running it plans the job on the application's thread, starts its
     * work on a thread of its own and returns {"job": id, "label"} at once; app.job reports its progress and
     * result, app.cancel cancels it.
     *
     * @param[in] entry     The entry; its handler is ignored, its kind becomes Job.
     * @param[in] plan      Plans the job from the parameters.
     *
     * @return Nothing, or the registry's error.
     *
     * @since 3.0.0
     */
    EngineExpected<void> add_job_command(CommandEntry entry, JobHandler plan);

    //=========================================================================================================
    /**
     * Adds a command that computes long but answers with its result, like any other command: its plan is made on
     * the application's thread, the computation runs off it and the commit on the application's thread again, so
     * the window keeps updating while it computes and the application's thread is held only for the plan and the
     * commit.
     *
     * - Invoked from another thread (the control channel), it computes on that thread and answers with the commit's
     *   result; the caller waits as long as its own call allows, not wait_limit().
     * - Started by the window on the application's thread (start(): a form's button, a menu, the palette, ui.invoke),
     *   it computes on a thread of its own as a job (app.jobs, app.job, app.cancel and the job listeners see it) and
     *   commits at a later update of the frame; the window learns its outcome then.
     * - Run on the application's thread with run() (tests, scripts and commands that need its result at once), all
     *   three parts run there at once.
     *
     * One run of a command at a time: while it is planned, computed or committed, a second invocation of the same
     * command is refused with "busy" (D36: a second result could otherwise replace the first one unseen); a
     * cancelled run (app.cancel) computes to its end but is not committed.
     *
     * @param[in] entry     The entry with its schemas; its handler is ignored.
     * @param[in] plan      Plans the computation and the commit from the parameters.
     *
     * @return Nothing, or the registry's error.
     *
     * @since 3.0.0
     */
    EngineExpected<void> add_compute_command(CommandEntry entry, ComputeHandler plan);

    //=========================================================================================================
    /**
     * @param[in] id    A command.
     *
     * @return Whether it computes long (add_compute_command()), so start() runs it in the background.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool computes(std::string_view id) const;

    //=========================================================================================================
    /**
     * Starts a command for the window, as a person's action runs it (a form's button, a menu, the palette, a
     * shortcut, ui.invoke): a computing command (add_compute_command()) started on the application's thread is
     * planned there, computes on a thread of its own as a job while the window keeps updating, and is committed at
     * a later update; every other command, and every command started on another thread, runs at once as run() runs
     * it.
     *
     * @param[in] id        The command.
     * @param[in] params    Its parameters.
     * @param[in] done      Receives its outcome on the application's thread: at once for a command that ended, after
     *                      the commit for one that computes on (also when cancelled, with the error "cancelled");
     *                      empty for none.
     *
     * @return The job of a command that computes on; nothing for one that ended (@p done had its outcome).
     *
     * @since 3.0.0
     */
    std::optional<std::string> start(std::string_view id, const JSONObject& params = {}, Completion done = {});

    //=========================================================================================================
    /**
     * Waits for a job to end, off the application's thread (whose updates end it); on that thread it does not wait.
     *
     * @param[in] id        The job.
     * @param[in] timeout   How long to wait.
     *
     * @return The job then, if there is one of that id.
     *
     * @since 3.0.0
     */
    std::optional<JobStatus> wait_job(std::string_view id, std::chrono::milliseconds timeout);

    /** @return Every job of this session, oldest first (the last 32 that ended are kept). @since 3.0.0 */
    [[nodiscard]] std::vector<JobStatus> jobs() const;

    /** @param[in] id   A job. @return The job, if there is one of that id. @since 3.0.0 */
    [[nodiscard]] std::optional<JobStatus> job(std::string_view id) const;

    //=========================================================================================================
    /**
     * Cancels a running job: its work is asked to end, and its result is not applied. Work that ends what it did
     * before it hears of the cancel makes the job done, with its result applied: what the work did is in place.
     *
     * @param[in] id    The job.
     *
     * @return Whether a running job of that id was cancelled.
     *
     * @since 3.0.0
     */
    bool cancel_job(std::string_view id);

    /** @return A number that grows with every change of a job (started, progress, ended), for views to redraw. @since 3.0.0 */
    [[nodiscard]] std::uint64_t jobs_version() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] listener  Called on the application's thread when a job started, made progress or ended.
     *
     * @return Its id for remove_job_listener().
     *
     * @since 3.0.0
     */
    int add_job_listener(std::function<void(const JobStatus& job)> listener);

    /** @param[in] id   A listener of add_job_listener(). @since 3.0.0 */
    void remove_job_listener(int id);

    //=========================================================================================================
    /**
     * Runs a command through the registry, as menus, the palette and the control channel do.
     *
     * @param[in] id        The command.
     * @param[in] params    Its parameters.
     *
     * @return Its result or error.
     *
     * @since 3.0.0
     */
    std::expected<JSONValue, CommandError> run(std::string_view id, const JSONObject& params = {});

    //=========================================================================================================
    /**
     * @param[in] save  Writes the application's state into the session before app.save writes it.
     * @param[in] open  Reads the application's state from the session after app.open read it.
     *
     * @since 3.0.0
     */
    void set_session_handlers(SessionHandler save, SessionHandler open);

    //=========================================================================================================
    /**
     * Runs a task on the application's thread at the next update of its frame; any thread may call it.
     *
     * @param[in] task  The task.
     *
     * @since 3.0.0
     */
    void post(std::function<void()> task);

    /** Runs the posted tasks; ApplicationFrame::update() calls it on the application's thread. @since 3.0.0 */
    void process_posted();

    //=========================================================================================================
    /**
     * Runs a task on the application's thread: at once there, else posted, waiting for it. A task that has not
     * started when the wait ends never runs.
     *
     * @param[in] task      The task.
     * @param[in] timeout   How long to wait for it to start.
     *
     * @return The task's outcome, or "timeout", or "closing" while the control channel closes (close_control()).
     *
     * @since 3.0.0
     */
    std::expected<JSONValue, CommandError> on_application_thread(const std::function<std::expected<JSONValue, CommandError>()>& task,
                                                                 std::chrono::milliseconds timeout = std::chrono::seconds(30));

    //=========================================================================================================
    /**
     * Sets how long a command from another thread waits for the application's thread: for its handler, or for the
     * plan and the commit of a computing command (add_compute_command()), not for its computation.
     *
     * @param[in] limit     The limit; 30 s by default.
     *
     * @since 3.0.0
     */
    void set_wait_limit(std::chrono::milliseconds limit) noexcept;

    /** @return How long a command from another thread waits for the application's thread. @since 3.0.0 */
    [[nodiscard]] std::chrono::milliseconds wait_limit() const noexcept;

    /** @return The frame, while one exists (with a window or headless); nullptr otherwise. @since 3.0.0 */
    [[nodiscard]] ApplicationFrame* frame() noexcept;

    //=========================================================================================================
    /**
     * Opens the control channel of the frame (WindowEndpoint) over the whole registry and writes the instance file
     * "<program>-<pid>.json".
     *
     * @param[in] agents_may_act    Whether agents may act from the start.
     *
     * @return The instance, or Failed (also without a frame).
     *
     * @since 3.0.0
     */
    EngineExpected<ApplicationInstance> open_control(bool agents_may_act = false);

    /** Closes the control channel; idempotent. @since 3.0.0 */
    void close_control();

    /** @return The control server while the channel is open; nullptr otherwise. @since 3.0.0 */
    [[nodiscard]] ControlServer* control_server() noexcept;

    /** Asks the application to end: the window closes (it may ask first), the headless runner returns. @since 3.0.0 */
    void request_quit();

    /** @return Whether the application was asked to end. @since 3.0.0 */
    [[nodiscard]] bool quit_requested() const noexcept;

    //=========================================================================================================
    /**
     * Reads the command line of an Application.
     *
     * @param[in] argc  Argument count.
     * @param[in] argv  Arguments.
     *
     * @return The arguments; ApplicationArguments::window.error says what is wrong.
     *
     * @since 3.0.0
     */
    [[nodiscard]] ApplicationArguments parse_arguments(int argc, char* argv[]) const;

    //=========================================================================================================
    /**
     * @param[in] backends  The backends the executable is built with.
     *
     * @return The usage text: the window's and --headless, --grant-agents, --registry-json.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string usage(std::span<const ApplicationBackend> backends) const;

    //=========================================================================================================
    /**
     * Runs the application by its command line: --help prints the usage, --registry-json the registry,
     * --headless --control serves the registry without a window until app.quit, a signal or --frames updates, and
     * otherwise the window opens in the chosen backend.
     *
     * @param[in] argc      Argument count.
     * @param[in] argv      Arguments.
     * @param[in] backends  The backends of the executable (application_backends()).
     * @param[in] setup     Fills the frame with the application's views.
     *
     * @return An ApplicationExitCode.
     *
     * @since 3.0.0
     */
    int run(int argc, char* argv[], std::span<const ApplicationBackend> backends, const FrameSetup& setup = {});

    //=========================================================================================================
    /**
     * Serves the registry without a window (--headless): makes a frame that is never shown, so ui.inspect and
     * ui.screenshot work, opens the control channel and updates the frame until app.quit, SIGINT, SIGTERM or
     * --frames updates.
     *
     * @param[in] arguments     The command line.
     * @param[in] setup         Fills the frame with the application's views.
     *
     * @return ApplicationExitSuccess, or ApplicationExitControl if the channel cannot be opened.
     *
     * @since 3.0.0
     */
    int run_headless(const ApplicationArguments& arguments, const FrameSetup& setup = {});

    //=========================================================================================================
    /** @return The registry as JSON, with the ui.* entries of a frame: what --registry-json prints. @since 3.0.0 */
    [[nodiscard]] JSONObject registry_json();

private:
    friend class ApplicationFrame;

    struct Job;

    struct Starting;

    [[nodiscard]] std::shared_ptr<Job> begin_job(const std::string& command, const std::string& label);
    std::expected<JSONValue, CommandError> compute_in_background(const ComputeHandler& plan, const std::string& label, const JSONObject& params, Starting& starting);
    void register_common_commands();
    void register_job_commands();
    void register_update_check();
    void start_update_check();
    void end_job(const std::shared_ptr<Job>& job, std::expected<JSONValue, CommandError> outcome);
    void notify_job(const std::shared_ptr<Job>& job);
    void attach_frame(ApplicationFrame* frame);
    void save_session_state();
    void apply_session_state();
    [[nodiscard]] CommandEntry on_thread(CommandEntry entry);

    ApplicationDescription m_description;
    std::unique_ptr<CommandRegistry> m_registry;
    CommandHistory m_history;
    ApplicationSession m_session;
    SessionHandler m_saveHandler;
    SessionHandler m_openHandler;
    ApplicationFrame* m_frame = nullptr;
    std::thread::id m_thread;
    std::mutex m_postMutex;
    std::deque<std::function<void()>> m_posted;
    std::atomic<bool> m_quit{false};
    std::atomic<bool> m_closing{false};
    std::atomic<std::chrono::milliseconds::rep> m_waitLimit{30000};
    mutable std::mutex m_jobMutex;
    std::condition_variable m_jobChanged;
    std::vector<std::shared_ptr<Job>> m_jobs;
    int m_nextJob = 1;
    std::atomic<std::uint64_t> m_jobsVersion{0};
    std::map<std::string, bool, std::less<>> m_computeCommands; // whether each runs now
    Starting* m_starting = nullptr;
    std::map<int, std::function<void(const JobStatus&)>> m_jobListeners;
    int m_nextJobListener = 1;
    std::shared_ptr<UpdateChecker> m_updates;
    std::atomic<bool> m_quietUpdateCheck{false};
};

} // namespace mne::viz

#endif // VIZ_APPLICATION_H
