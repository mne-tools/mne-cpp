//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Application: the common commands, undo and redo, the session, the control channel, the headless runner
 *           and the window of an MNE-CPP application.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application.h"

#include "application_frame.h"
#include "window_endpoint.h"

#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/launcher/component_manifest.h>
#include <mne/engine/launcher/install_layout.h>
#include <mne/engine/project_links.h>
#include <mne/engine/update_check.h>
#include <mne/engine/update_commands.h>

#include <mne/base/base_global.h>
#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return @p text in the title case of menus: "Report an issue" as "Report an Issue", "Third-party licences" as "Third-Party Licences". */
std::string title_case(std::string_view text)
{
    std::string out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find_first_of(" -", start), text.size());
        std::string word(text.substr(start, end - start));
        constexpr std::array<std::string_view, 9> kSmall{"a", "an", "and", "for", "in", "of", "on", "the", "to"};
        if (!word.empty() && word[0] >= 'a' && word[0] <= 'z' && (start == 0 || std::ranges::find(kSmall, word) == kSmall.end())) {
            word[0] = static_cast<char>(word[0] - 'a' + 'A');
        }
        out += word;
        if (end < text.size()) {
            out.push_back(text[end]);
        }
        start = end + 1;
    }
    return out;
}

/** Set by SIGINT and SIGTERM while a headless application serves. */
std::atomic<bool> g_interrupted{false}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): signal handlers can only reach globals

extern "C" void on_application_signal(int /*signal*/)
{
    g_interrupted.store(true);
}

JSONObject object_schema(JSONObject properties = {}, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

JSONObject tile_schema()
{
    return object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "The tile's id (ui.tiles.list)."}}}}, {"tile"});
}

/** @return Why a command cannot reach a hidden tile; nothing for a tile that is not hidden. */
std::optional<CommandError> hidden_tile(const TileWorkspace& workspace, const std::string& tile)
{
    if (workspace.tile(tile) != nullptr && workspace.is_hidden(tile)) {
        return CommandError{"hidden", std::format("the tile '{}' is hidden in this step", tile), "ui.tiles.show shows it"};
    }
    if (std::ranges::any_of(workspace.layout().detached(), [&tile](const TileLayout::ParkedTile& d) { return d.tile == tile; })) {
        return CommandError{"undocked", std::format("the tile '{}' is undocked, in a window of its own", tile), "ui.tiles.dock docks it"};
    }
    return std::nullopt;
}

CommandError no_window()
{
    return CommandError{"no_window", "the application has no window", "Start it with a window, or headless with --headless --control."};
}

/** The computing commands of an Application, each with whether it runs now. */
using ComputeRuns = std::map<std::string, bool, std::less<>>;

/** Marks a computing command as running; "busy" while it runs already. */
std::optional<CommandError> claim_computing(std::mutex& mutex, ComputeRuns& runs, const std::string& id, const std::string& label)
{
    const std::lock_guard lock(mutex);
    if (bool& running = runs[id]; !running) {
        running = true;
        return std::nullopt;
    }
    return CommandError{"busy", std::format("'{}' runs already", label), "Wait for it to end (app.jobs) or cancel it (app.cancel), then run it again."};
}

void release_computing(std::mutex& mutex, ComputeRuns& runs, const std::string& id)
{
    const std::lock_guard lock(mutex);
    runs[id] = false;
}

std::int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::viz::job_state_name(JobState state)
{
    switch (state) {
        case JobState::Running:
            return "running";
        case JobState::Done:
            return "done";
        case JobState::Failed:
            return "failed";
        case JobState::Cancelled:
            break;
    }
    return "cancelled";
}

//=============================================================================================================

JSONObject JobStatus::to_json() const
{
    JSONObject json{{"job", id},
                    {"command", command},
                    {"label", label},
                    {"state", std::string(job_state_name(state))},
                    {"progress", fraction},
                    {"message", message},
                    {"seconds", seconds}};
    if (state == JobState::Done) {
        json.insert("result", result);
    } else if (state == JobState::Failed || state == JobState::Cancelled) {
        json.insert("error", JSONObject{{"code", error}, {"message", error_message}, {"hint", error_hint}});
    }
    return json;
}

//=============================================================================================================

JobContext::JobContext(const std::atomic<bool>& cancelled, Sink sink)
: m_cancelled(cancelled)
, m_sink(std::move(sink))
{
}

//=============================================================================================================

void JobContext::progress(double fraction, std::string_view message) const
{
    if (m_sink) {
        m_sink(fraction, message);
    }
}

//=============================================================================================================

bool JobContext::cancelled() const noexcept
{
    return m_cancelled.load();
}

//=============================================================================================================

std::function<bool(double, std::string_view)> JobContext::reporter() const
{
    return [this](double fraction, std::string_view message) {
        progress(fraction, message);
        return !cancelled();
    };
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct Application::Starting
{
    std::string id;
    Completion done;
    std::shared_ptr<Job> job;
};

struct Application::Job
{
    JobStatus status;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::atomic<bool> cancel{false};
    std::atomic<bool> notifying{false};
    std::thread thread;
};

Application::Application(ApplicationDescription description, std::filesystem::path settings)
: m_description(std::move(description))
, m_registry(std::make_unique<CommandRegistry>())
, m_session(m_description.program, std::move(settings))
, m_thread(std::this_thread::get_id())
{
    register_common_commands();
    register_job_commands();
    register_update_check();
}

//=============================================================================================================

Application::~Application()
{
    // A check still running ends first, so its listener never posts to an application that is gone
    m_updates->set_listener({});
    m_updates->stop();
    close_control();
    // The work of running jobs ends before the application does; their results are not applied
    std::vector<std::shared_ptr<Job>> jobs;
    {
        const std::lock_guard lock(m_jobMutex);
        jobs = m_jobs;
    }
    for (const std::shared_ptr<Job>& job : jobs) {
        job->cancel.store(true);
    }
    for (const std::shared_ptr<Job>& job : jobs) {
        if (job->thread.joinable()) {
            job->thread.join();
        }
    }
}

//=============================================================================================================

const ApplicationDescription& Application::description() const noexcept
{
    return m_description;
}

//=============================================================================================================

CommandRegistry& Application::registry() noexcept
{
    return *m_registry;
}

//=============================================================================================================

CommandHistory& Application::history() noexcept
{
    return m_history;
}

//=============================================================================================================

UpdateChecker& Application::update_checker() noexcept
{
    return *m_updates;
}

//=============================================================================================================

DiagnosticFacts Application::diagnostic_facts() const
{
    DiagnosticFacts facts;
    facts.application = m_description.title;
    facts.version = m_description.version;
    facts.commit = build_hash();
    // __DATE__ and __TIME__ ("Dec 21 2026 17:36:02") as "21 Dec 2026, 17:36"
    const std::string built = build_date_time();
    facts.built = built.size() >= 17 ? std::format("{} {} {}, {}", trimmed(std::string_view(built).substr(4, 2)), built.substr(0, 3), built.substr(7, 4), built.substr(12, 5))
                                     : built;
    facts.platform = build_platform();
    facts.backend = m_frame != nullptr ? m_frame->host_name() : std::string("headless");
    const UpdateInstallation& installation = m_updates->installation();
    facts.channel = std::string(launcher_channel_name(update_channel(installation, m_updates->policy())));
    std::string how;
    switch (installation.kind) {
        case InstallationKind::Launcher: {
            // For everyone when it lies in the components of that scope
            const std::filesystem::path everyone = InstallLayout::for_scope(InstallScope::AllUsers).components;
            const std::string root = utf8_from_path(installation.root.lexically_normal());
            how = !everyone.empty() && root.starts_with(utf8_from_path(everyone.lexically_normal())) ? "MNE Launcher, for everyone" : "MNE Launcher, for you";
            break;
        }
        case InstallationKind::Installer:
            how = "the former installer";
            break;
        case InstallationKind::Package:
            how = "a package (.deb, .rpm)";
            break;
        case InstallationKind::AppImage:
            how = "an AppImage";
            break;
        case InstallationKind::Portable:
            how = "by hand (portable)";
            break;
    }
    facts.installation = how;
    facts.location = utf8_from_path((installation.root.empty() ? executable_dir() : installation.root).lexically_normal());
    return facts;
}

//=============================================================================================================

std::string Application::link_url(std::string_view id) const
{
    if (id == "manual") {
        const ComponentLinks* links = find_component_links(m_description.component);
        return links != nullptr ? std::string(links->manual) : std::string();
    }
    if (id == "report_issue") {
        return new_issue_url(diagnostic_facts());
    }
    const ProjectLink* link = find_project_link(id);
    return link != nullptr ? std::string(link->url) : std::string();
}

//=============================================================================================================

void Application::register_update_check()
{
    m_updates = UpdateChecker::for_this_program(m_description.version);
    if (auto added = add_update_check(*m_registry, m_updates); !added) {
        mne::Log::warning("app.update.*: {}", added.error().message);
    }
    // The outcome of a check as a toast on the application's thread: a newer version always (unless a device is open
    // or a recording runs by then), the other outcomes only of a check the person asked for
    m_updates->set_listener([this](const UpdateStatus& status) {
        const bool quiet = m_quietUpdateCheck.exchange(false);
        const bool shown = status.state == UpdateState::Available || !(quiet || status.state == UpdateState::LockedOut || status.state == UpdateState::Disabled);
        post([this, status, shown]() {
            if (m_frame == nullptr) {
                return;
            }
            // The version of the top bar says when it was checked and what was found, also after a quiet check
            m_frame->refresh_version();
            if (!shown || (status.state == UpdateState::Available && !m_updates->locked_out().empty())) {
                return;
            }
            ToastMessage toast;
            toast.id = "app.update";
            switch (status.state) {
                case UpdateState::Available:
                    toast.title = "Update available";
                    toast.message = std::format("{} {}", status.message, status.how_to_update);
                    toast.duration_ms = 0; // stays until the person closes it
                    break;
                case UpdateState::Failed:
                    toast.title = "Update check failed";
                    toast.message = status.message;
                    toast.severity = StatusSeverity::Warning;
                    break;
                default:
                    toast.title = "Check for updates";
                    toast.message = status.message;
                    toast.severity = StatusSeverity::Positive;
                    break;
            }
            if (toast.message.size() > 320) {
                toast.message = toast.message.substr(0, 320) + "\xE2\x80\xA6";
            }
            m_frame->shell().show_toast(std::move(toast));
        });
    });
}

//=============================================================================================================

void Application::start_update_check()
{
    // The browser loads the current version from the website with every page
#if !defined(__EMSCRIPTEN__)
    m_quietUpdateCheck = true;
    if (!m_updates->start_startup_check()) {
        m_quietUpdateCheck = false;
    }
#endif
}

//=============================================================================================================

ApplicationSession& Application::session() noexcept
{
    return m_session;
}

//=============================================================================================================

ApplicationFrame* Application::frame() noexcept
{
    return m_frame;
}

//=============================================================================================================

void Application::attach_frame(ApplicationFrame* frame)
{
    m_frame = frame;
}

//=============================================================================================================

CommandEntry Application::on_thread(CommandEntry entry)
{
    if (entry.source.empty()) {
        entry.source = "application";
    }
    if (entry.handler) {
        // A command that shows something (ui_hints "reveals": a tile) makes it visible: shown again if hidden, focused
        std::string reveals = entry.ui_hints["reveals"].to_std_string();
        entry.handler = [this, handler = std::move(entry.handler), reveals = std::move(reveals)](const JSONObject& params) -> CommandOutcome {
            return on_application_thread(
                [this, handler, params, reveals]() {
                    CommandOutcome outcome = handler(params);
                    if (outcome && !reveals.empty() && m_frame != nullptr) {
                        TileWorkspace& workspace = m_frame->workspace();
                        if (workspace.is_hidden(reveals)) {
                            workspace.show_tile(reveals);
                        }
                        workspace.focus_tile(reveals);
                    }
                    return outcome;
                },
                wait_limit());
        };
    }
    return entry;
}

//=============================================================================================================

EngineExpected<void> Application::add_command(CommandEntry entry)
{
    return m_registry->add(on_thread(std::move(entry)));
}

//=============================================================================================================

EngineExpected<void> Application::add_undoable_command(CommandEntry entry, UndoableHandler apply)
{
    const std::string id = entry.id;
    entry.handler = [this, id, apply = std::move(apply)](const JSONObject& params) -> CommandOutcome {
        std::expected<UndoableChange, CommandError> change = apply(params);
        if (!change) {
            return std::unexpected(change.error());
        }
        if (change->command.empty()) {
            change->command = id;
        }
        const std::string label = change->label;
        // Taking a change back or making it again changes the document like the command did
        change->undo = [this, undo = std::move(change->undo)]() {
            if (undo) {
                undo();
            }
            m_session.set_dirty();
        };
        change->redo = [this, redo = std::move(change->redo)]() {
            if (redo) {
                redo();
            }
            m_session.set_dirty();
        };
        m_history.push(std::move(*change));
        m_session.set_dirty();
        return JSONValue(JSONObject{{"done", label}});
    };
    if (entry.result.empty()) {
        entry.result = result_schema("{\"done\": what was done, for edit.undo}");
    }
    return add_command(std::move(entry));
}

//=============================================================================================================

EngineExpected<void> Application::add_job_command(CommandEntry entry, JobHandler plan)
{
    const std::string id = entry.id;
    entry.kind = CommandKind::Job;
    entry.handler = [this, id, plan = std::move(plan)](const JSONObject& params) -> CommandOutcome {
        std::expected<JobPlan, CommandError> planned = plan(params);
        if (!planned) {
            return std::unexpected(planned.error());
        }
        const std::shared_ptr<Job> job = begin_job(id, planned->label);
        job->thread = std::thread([this, job, work = std::move(planned->work), finish = std::move(planned->finish)]() {
            const JobContext context(job->cancel, [this, job](double fraction, std::string_view message) {
                {
                    const std::lock_guard lock(m_jobMutex);
                    job->status.fraction = std::clamp(fraction, 0.0, 1.0);
                    if (!message.empty()) {
                        job->status.message = std::string(message);
                    }
                }
                ++m_jobsVersion;
                // The listeners hear of progress on the application's thread, once per update however often it is reported
                if (!job->notifying.exchange(true)) {
                    post([this, job]() {
                        job->notifying.store(false);
                        notify_job(job);
                    });
                }
            });
            CommandOutcome outcome = work ? work(context) : CommandOutcome(JSONValue(JSONObject{}));
            post([this, job, outcome = std::move(outcome), finish]() mutable {
                // Work that ended what it did although it was cancelled meanwhile is done: what it did is in place
                if (outcome && finish) {
                    outcome = finish(*outcome);
                }
                end_job(job, std::move(outcome));
            });
        });
        return JSONValue(JSONObject{{"job", job->status.id}, {"label", job->status.label}});
    };
    if (entry.result.empty()) {
        entry.result = result_schema("{\"job\": the job (app.job), \"label\"}");
    }
    return add_command(std::move(entry));
}

//=============================================================================================================

std::shared_ptr<Application::Job> Application::begin_job(const std::string& command, const std::string& label)
{
    auto job = std::make_shared<Job>();
    {
        const std::lock_guard lock(m_jobMutex);
        job->status.id = std::to_string(m_nextJob++);
        job->status.command = command;
        job->status.label = label;
        // Keep the running jobs and the last 32 that ended
        std::size_t ended = static_cast<std::size_t>(std::ranges::count_if(m_jobs, [](const auto& j) { return j->status.state != JobState::Running; }));
        for (auto it = m_jobs.begin(); it != m_jobs.end() && ended >= 32;) {
            if ((*it)->status.state != JobState::Running) {
                if ((*it)->thread.joinable()) {
                    (*it)->thread.join();
                }
                it = m_jobs.erase(it);
                --ended;
            } else {
                ++it;
            }
        }
        m_jobs.push_back(job);
    }
    ++m_jobsVersion;
    notify_job(job);
    return job;
}

//=============================================================================================================

EngineExpected<void> Application::add_compute_command(CommandEntry entry, ComputeHandler plan)
{
    if (entry.source.empty()) {
        entry.source = "application";
    }
    const std::string id = entry.id;
    const std::string label = entry.label.empty() ? entry.id : entry.label;
    entry.handler = [this, id, label, plan = std::move(plan)](const JSONObject& params) -> CommandOutcome {
        // Started by the window on the application's thread: it computes on as a job of its own
        if (m_starting != nullptr && m_starting->id == id && std::this_thread::get_id() == m_thread) {
            return compute_in_background(plan, label, params, *std::exchange(m_starting, nullptr));
        }
        if (std::optional<CommandError> busy = claim_computing(m_jobMutex, m_computeCommands, id, label)) {
            return std::unexpected(std::move(*busy));
        }
        // However the call ends, the command may run again
        struct Claim
        {
            Application& application;
            const std::string& id;
            ~Claim()
            {
                release_computing(application.m_jobMutex, application.m_computeCommands, id);
            }
        };
        const Claim claim{*this, id};
        // Planned and committed on the application's thread, computed on this one: the application's thread is held
        // only for the plan and the commit, however long the computation takes. The plan is shared, since a plan or
        // commit that comes too late still runs on the application's thread after this call has returned.
        auto planned = std::make_shared<ComputePlan>();
        const CommandOutcome made = on_application_thread(
            [plan, params, planned]() -> CommandOutcome {
                std::expected<ComputePlan, CommandError> madeNow = plan(params);
                if (!madeNow) {
                    return std::unexpected(madeNow.error());
                }
                *planned = std::move(*madeNow);
                return JSONValue();
            },
            wait_limit());
        if (!made) {
            return made;
        }
        if (planned->compute) {
            if (const std::expected<void, CommandError> computed = planned->compute(); !computed) {
                return std::unexpected(computed.error());
            }
        }
        if (!planned->commit) {
            return JSONValue(JSONObject{});
        }
        return on_application_thread([planned]() { return planned->commit(); }, wait_limit());
    };
    EngineExpected<void> added = m_registry->add(std::move(entry));
    if (added) {
        const std::lock_guard lock(m_jobMutex);
        m_computeCommands.try_emplace(id, false);
    }
    return added;
}

//=============================================================================================================

CommandOutcome Application::compute_in_background(const ComputeHandler& plan, const std::string& label, const JSONObject& params, Starting& starting)
{
    const std::string id = starting.id;
    if (std::optional<CommandError> busy = claim_computing(m_jobMutex, m_computeCommands, id, label)) {
        return std::unexpected(std::move(*busy));
    }
    std::expected<ComputePlan, CommandError> planned = plan(params);
    if (!planned) {
        release_computing(m_jobMutex, m_computeCommands, id);
        return std::unexpected(planned.error());
    }
    auto shared = std::make_shared<const ComputePlan>(std::move(*planned));
    starting.job = begin_job(id, label);
    // The computation on a thread of its own; the commit and the outcome at the next update of the frame after it,
    // unless the job was cancelled meanwhile
    starting.job->thread = std::thread([this, id, job = starting.job, shared, done = std::move(starting.done)]() mutable {
        std::expected<void, CommandError> computed = shared->compute ? shared->compute() : std::expected<void, CommandError>();
        post([this, id, job, shared, computed = std::move(computed), done = std::move(done)]() {
            CommandOutcome outcome = JSONValue(JSONObject{});
            if (job->cancel.load()) {
                outcome = std::unexpected(CommandError{"cancelled", std::format("{} was cancelled", job->status.label), "Run it again."});
            } else if (!computed) {
                outcome = std::unexpected(computed.error());
            } else if (shared->commit) {
                outcome = shared->commit();
            }
            release_computing(m_jobMutex, m_computeCommands, id);
            end_job(job, outcome);
            if (done) {
                done(outcome);
            }
        });
    });
    return JSONValue(JSONObject{{"job", starting.job->status.id}, {"label", label}});
}

//=============================================================================================================

bool Application::computes(std::string_view id) const
{
    const std::lock_guard lock(m_jobMutex);
    return m_computeCommands.contains(id);
}

//=============================================================================================================

std::optional<std::string> Application::start(std::string_view id, const JSONObject& params, Completion done)
{
    if (std::this_thread::get_id() != m_thread) {
        const CommandOutcome outcome = run(id, params);
        if (done) {
            done(outcome);
        }
        return std::nullopt;
    }
    Starting starting{.id = std::string(id), .done = std::move(done), .job = nullptr};
    Starting* const outer = std::exchange(m_starting, &starting);
    const CommandOutcome outcome = m_registry->invoke(id, params);
    m_starting = outer;
    if (starting.job) {
        return starting.job->status.id;
    }
    if (starting.done) {
        starting.done(outcome);
    }
    return std::nullopt;
}

//=============================================================================================================

std::optional<JobStatus> Application::wait_job(std::string_view id, std::chrono::milliseconds timeout)
{
    // The application's thread ends the job: it must never wait for itself
    if (timeout.count() > 0 && std::this_thread::get_id() != m_thread) {
        std::unique_lock lock(m_jobMutex);
        m_jobChanged.wait_for(lock, timeout, [this, id]() {
            const auto it = std::ranges::find_if(m_jobs, [id](const auto& job) { return job->status.id == id; });
            return it == m_jobs.end() || (*it)->status.state != JobState::Running || m_quit.load();
        });
    }
    return job(id);
}

//=============================================================================================================

void Application::end_job(const std::shared_ptr<Job>& job, CommandOutcome outcome)
{
    {
        const std::lock_guard lock(m_jobMutex);
        JobStatus& status = job->status;
        status.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - job->started).count();
        if (outcome) {
            // Done also when the cancel came after the work had ended
            status.state = JobState::Done;
            status.fraction = 1.0;
            status.result = std::move(*outcome);
        } else if (job->cancel.load() || outcome.error().code == "cancelled") {
            status.state = JobState::Cancelled;
            status.error = "cancelled";
            status.error_message = std::format("{} was cancelled", status.label);
            status.error_hint = "run it again to start it anew";
        } else {
            status.state = JobState::Failed;
            status.error = outcome.error().code;
            status.error_message = outcome.error().message;
            status.error_hint = outcome.error().hint;
        }
    }
    ++m_jobsVersion;
    m_jobChanged.notify_all();
    notify_job(job);
}

//=============================================================================================================

void Application::notify_job(const std::shared_ptr<Job>& job)
{
    JobStatus status;
    {
        const std::lock_guard lock(m_jobMutex);
        status = job->status;
        if (status.state == JobState::Running) {
            status.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - job->started).count();
        }
    }
    // A listener may remove itself or others
    const auto listeners = m_jobListeners;
    for (const auto& [id, listener] : listeners) {
        if (m_jobListeners.contains(id)) {
            listener(status);
        }
    }
}

//=============================================================================================================

int Application::add_job_listener(std::function<void(const JobStatus& job)> listener)
{
    const int id = m_nextJobListener++;
    m_jobListeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void Application::remove_job_listener(int id)
{
    m_jobListeners.erase(id);
}

//=============================================================================================================

std::vector<JobStatus> Application::jobs() const
{
    const std::lock_guard lock(m_jobMutex);
    std::vector<JobStatus> result;
    result.reserve(m_jobs.size());
    for (const std::shared_ptr<Job>& job : m_jobs) {
        JobStatus status = job->status;
        if (status.state == JobState::Running) {
            status.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - job->started).count();
        }
        result.push_back(std::move(status));
    }
    return result;
}

//=============================================================================================================

std::optional<JobStatus> Application::job(std::string_view id) const
{
    for (JobStatus& status : jobs()) {
        if (status.id == id) {
            return std::move(status);
        }
    }
    return std::nullopt;
}

//=============================================================================================================

bool Application::cancel_job(std::string_view id)
{
    const std::lock_guard lock(m_jobMutex);
    for (const std::shared_ptr<Job>& job : m_jobs) {
        if (job->status.id == id && job->status.state == JobState::Running && !job->cancel.load()) {
            job->cancel.store(true);
            job->status.message = "Cancelling";
            ++m_jobsVersion;
            return true;
        }
    }
    return false;
}

//=============================================================================================================

std::uint64_t Application::jobs_version() const noexcept
{
    return m_jobsVersion.load();
}

//=============================================================================================================

CommandOutcome Application::run(std::string_view id, const JSONObject& params)
{
    return m_registry->invoke(id, params);
}

//=============================================================================================================

void Application::set_session_handlers(SessionHandler save, SessionHandler open)
{
    m_saveHandler = std::move(save);
    m_openHandler = std::move(open);
}

//=============================================================================================================

void Application::post(std::function<void()> task)
{
    const std::lock_guard lock(m_postMutex);
    m_posted.push_back(std::move(task));
}

//=============================================================================================================

void Application::process_posted()
{
    std::deque<std::function<void()>> posted;
    {
        const std::lock_guard lock(m_postMutex);
        posted.swap(m_posted);
    }
    for (const std::function<void()>& task : posted) {
        task();
    }
}

//=============================================================================================================

CommandOutcome Application::on_application_thread(const std::function<CommandOutcome()>& task, std::chrono::milliseconds timeout)
{
    if (std::this_thread::get_id() == m_thread) {
        return task();
    }
    const auto closing = [this]() {
        return CommandError{"closing", std::format("{} is closing its control channel", m_description.title), "Connect again once it serves again."};
    };
    if (m_closing.load()) {
        return std::unexpected(closing());
    }
    // A task the caller gave up on before it started never runs: a command that timed out changes nothing later
    struct Call
    {
        std::promise<CommandOutcome> promise;
        std::atomic<int> state{0}; // 0 waiting, 1 running, 2 given up
    };
    auto call = std::make_shared<Call>();
    std::future<CommandOutcome> future = call->promise.get_future();
    post([call, task]() {
        if (int waiting = 0; call->state.compare_exchange_strong(waiting, 1)) {
            call->promise.set_value(task());
        }
    });
    // While the channel closes the application's thread waits for the calls under way, so they must not wait for it
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (future.wait_for(std::min<std::chrono::steady_clock::duration>(until - std::chrono::steady_clock::now(), std::chrono::milliseconds(20))) !=
           std::future_status::ready) {
        const bool closed = m_closing.load();
        if (!closed && std::chrono::steady_clock::now() < until) {
            continue;
        }
        if (int waiting = 0; call->state.compare_exchange_strong(waiting, 2)) {
            return std::unexpected(closed ? closing()
                                          : CommandError{"timeout", std::format("{} did not answer in time", m_description.title),
                                                         "Its commands run while its window or headless runner updates."});
        }
        // It runs already: its outcome is the answer
        future.wait();
    }
    return future.get();
}

//=============================================================================================================

void Application::set_wait_limit(std::chrono::milliseconds limit) noexcept
{
    m_waitLimit.store(limit.count());
}

//=============================================================================================================

std::chrono::milliseconds Application::wait_limit() const noexcept
{
    return std::chrono::milliseconds(m_waitLimit.load());
}

//=============================================================================================================

EngineExpected<ApplicationInstance> Application::open_control(bool agents_may_act)
{
    if (m_frame == nullptr) {
        return engine_error(EngineErrorCode::Failed, "the control channel needs the application's frame");
    }
    return m_frame->endpoint().open(m_description.version, agents_may_act);
}

//=============================================================================================================

void Application::close_control()
{
    if (m_frame != nullptr) {
        m_closing.store(true);
        m_frame->endpoint().close();
        m_closing.store(false);
    }
}

//=============================================================================================================

ControlServer* Application::control_server() noexcept
{
    return m_frame != nullptr ? m_frame->endpoint().server() : nullptr;
}

//=============================================================================================================

void Application::request_quit()
{
    m_quit.store(true);
}

//=============================================================================================================

bool Application::quit_requested() const noexcept
{
    return m_quit.load();
}

//=============================================================================================================

void Application::save_session_state()
{
    if (m_frame != nullptr) {
        m_session.set_theme(m_frame->theme().is_dark ? "dark" : "light");
        m_session.set_workspace(JSONObject{{"layout", m_frame->layout_json()}});
    }
    if (m_saveHandler) {
        m_saveHandler(m_session);
    }
}

//=============================================================================================================

void Application::apply_session_state()
{
    if (m_frame != nullptr) {
        m_frame->set_dark(m_session.theme() == "dark");
        m_frame->apply_layout(m_session.workspace()["layout"].to_object(JSONObject()));
    }
    if (m_openHandler) {
        m_openHandler(m_session);
    }
    m_session.set_dirty(false);
}

//=============================================================================================================

void Application::register_job_commands()
{
    const JSONObject jobProperty{{"type", "string"}, {"description", "The job, as the long command returned it ({\"job\": id})."}};
    CommandEntry list;
    list.id = "app.jobs";
    list.label = "Jobs";
    list.group = "Jobs";
    list.description = "The long commands of this session: what they do, their state, progress and message, and their result or error.";
    list.kind = CommandKind::Status;
    list.params = object_schema();
    list.result = result_schema("{\"jobs\": [{\"job\", \"command\", \"label\", \"state\", \"progress\", \"message\", \"seconds\", \"result\" | \"error\"}]}");
    list.effects = EffectObserve;
    list.handler = [this](const JSONObject&) -> CommandOutcome {
        JSONArray all;
        for (const JobStatus& status : jobs()) {
            all.append(status.to_json());
        }
        return JSONValue(JSONObject{{"jobs", all}});
    };
    if (auto added = add_command(std::move(list)); !added) {
        mne::Log::warning("app.jobs: {}", added.error().message);
    }

    // app.job waits on the thread of its caller (the control channel), not on the application's, whose updates
    // apply the result
    CommandEntry one;
    one.id = "app.job";
    one.label = "Job";
    one.group = "Jobs";
    one.description = "One job: its state, progress and message, and its result or error; waits up to wait_s seconds for it to end (from the control "
                      "channel).";
    one.kind = CommandKind::Status;
    one.params = object_schema(JSONObject{{"job", jobProperty},
                                          {"wait_s", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 3600}, {"default", 0}, {"description", "How long to wait for the job to end, in seconds."}}}},
                               {"job"});
    one.result = result_schema("{\"job\", \"command\", \"label\", \"state\", \"progress\", \"message\", \"seconds\", \"result\" | \"error\"}");
    one.effects = EffectObserve;
    one.examples = {JSONObject{{"job", "1"}}, JSONObject{{"job", "1"}, {"wait_s", 60}}};
    one.source = "application";
    one.handler = [this](const JSONObject& params) -> CommandOutcome {
        const std::string id = params["job"].to_std_string();
        const double wait = params["wait_s"].to_double(0.0);
        const std::optional<JobStatus> status = wait_job(id, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::duration<double>(wait)));
        if (!status) {
            return std::unexpected(CommandError{"not_found", std::format("there is no job {}", id), "app.jobs lists the jobs."});
        }
        return JSONValue(status->to_json());
    };
    if (auto added = m_registry->add(std::move(one)); !added) {
        mne::Log::warning("app.job: {}", added.error().message);
    }

    CommandEntry cancel;
    cancel.id = "app.cancel";
    cancel.label = "Cancel job";
    cancel.group = "Jobs";
    cancel.description = "Cancels a running job, or every running job without a job: its work is asked to end and its result is not applied; work that has "
                         "ended what it did before it heard of the cancel is done (app.job tells).";
    cancel.kind = CommandKind::Instant;
    cancel.params = object_schema(JSONObject{{"job", jobProperty}});
    cancel.result = result_schema("{\"cancelled\": [the jobs that were cancelled]}");
    cancel.effects = EffectConfigure;
    cancel.examples = {JSONObject{}, JSONObject{{"job", "1"}}};
    cancel.handler = [this](const JSONObject& params) -> CommandOutcome {
        const std::string id = params["job"].to_std_string();
        JSONArray cancelled;
        for (const JobStatus& status : jobs()) {
            if ((id.empty() || status.id == id) && cancel_job(status.id)) {
                cancelled.append(status.id);
            }
        }
        if (!id.empty() && cancelled.size() == 0) {
            return std::unexpected(CommandError{"not_running", std::format("job {} is not running", id), "app.jobs lists the jobs."});
        }
        return JSONValue(JSONObject{{"cancelled", cancelled}});
    };
    if (auto added = add_command(std::move(cancel)); !added) {
        mne::Log::warning("app.cancel: {}", added.error().message);
    }
}

//=============================================================================================================

void Application::register_common_commands()
{
    const std::string& title = m_description.title;
    std::vector<CommandEntry> entries;
    entries.push_back(CommandEntry{
        .id = "app.open",
        .label = "Open session",
        .group = "File",
        .menu_path = "File/Open Session",
        .default_shortcut = "Ctrl+O",
        .description = std::format("Opens a session of {}: its views, their layout, the theme and the application's state.", title),
        .kind = CommandKind::Dialog,
        .params = object_schema(JSONObject{{"file", JSONObject{{"type", "string"}, {"description", "The session file (JSON)."}}}}, {"file"}),
        .result = result_schema("{\"file\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"file", "session.json"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string file = params["file"].to_std_string();
            if (auto read = m_session.read(path_from_utf8(file)); !read) {
                return std::unexpected(read.error());
            }
            apply_session_state();
            m_history.clear();
            return JSONValue(JSONObject{{"file", file}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.save",
        .label = "Save session",
        .group = "File",
        .menu_path = "File/Save Session",
        .default_shortcut = "Ctrl+S",
        .description = "Writes the session: the views, their layout, the theme and the application's state; without a file into the file it came from.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"file", JSONObject{{"type", "string"}, {"description", "The session file (JSON); empty for the current one."}}}}),
        .result = result_schema("{\"file\"}"),
        .effects = EffectWriteFile,
        .examples = {JSONObject{{"file", "session.json"}}, JSONObject{}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            save_session_state();
            if (auto written = m_session.write(path_from_utf8(params["file"].to_std_string())); !written) {
                return std::unexpected(written.error());
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(m_session.file())}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.project",
        .label = "Session",
        .group = "File",
        .description = "The session document, its file, whether it has unsaved changes and the recent files.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"file\", \"dirty\", \"document\", \"recent\": [...]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            JSONArray recent;
            for (const std::filesystem::path& file : m_session.recent_files()) {
                recent.append(utf8_from_path(file));
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(m_session.file())}, {"dirty", m_session.dirty()}, {"document", m_session.to_json()}, {"recent", recent}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.quit",
        .label = std::format("Quit {}", title),
        .group = "File",
        .menu_path = "File/Quit",
        .default_shortcut = "Ctrl+Q",
        .description = "Ends the application; the window asks first if the session has unsaved changes.",
        .kind = CommandKind::Instant,
        .params = object_schema(),
        .result = result_schema("{\"quitting\"}"),
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            request_quit();
            if (m_frame != nullptr) {
                m_frame->trigger("window.close");
            }
            return JSONValue(JSONObject{{"quitting", true}});
        },
    });
    // A web page opens in the browser only for a person: never without a window, for a test or a headless run
    // (MNE_CPP_OPEN_URLS=0, may_open_externally()) or for an agent that asks for the address only
    const auto open_url = [this](const std::string& url, const JSONObject& params) -> CommandOutcome {
        if (!params["open"].to_bool(true) || m_frame == nullptr || !may_open_externally()) {
            return JSONValue(JSONObject{{"url", url}, {"opened", false}});
        }
        if (const Expected<void> opened = open_web_page(url); !opened) {
            return std::unexpected(CommandError{"failed", std::format("no web browser opened {}: {}", url, opened.error().what()), "open the address in a web browser"});
        }
        return JSONValue(JSONObject{{"url", url}, {"opened", true}});
    };
    const JSONObject openSchema = object_schema(
        JSONObject{{"open", JSONObject{{"type", "boolean"}, {"default", true}, {"title", "Open"}, {"description", "Open the address in the web browser, not only return it."}}}});
    constexpr std::string_view kOnlyAddress = "Without a window, with open false or with MNE_CPP_OPEN_URLS=0 (tests) it only returns the address.";
    entries.push_back(CommandEntry{
        .id = "app.about",
        .label = std::format("About {}", title),
        .group = "Help",
        .menu_path = std::format("Help/About {}", title),
        .description = "The application, its version and build (commit, build time, platform, window backend), MNE Launcher's channel with the last "
                       "update check, how and where it is installed, and the links of MNE-CPP.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"application\", \"title\", \"version\", \"commit\", \"built\", \"platform\", \"backend\", \"channel\", \"last_check\", "
                                "\"installation\", \"location\", \"links\": [{\"id\", \"label\", \"url\"}]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            const DiagnosticFacts facts = diagnostic_facts();
            JSONArray links;
            for (const ProjectLink& link : project_links()) {
                links.append(JSONObject{{"id", std::string(link.id)}, {"label", std::string(link.label)}, {"url", link_url(link.id)}});
            }
            const auto last = m_updates->last_check();
            return JSONValue(JSONObject{{"application", m_description.program},
                                        {"title", m_description.title},
                                        {"version", m_description.version},
                                        {"commit", facts.commit},
                                        {"built", facts.built},
                                        {"platform", facts.platform},
                                        {"backend", facts.backend},
                                        {"channel", facts.channel},
                                        {"last_check", last ? JSONValue(format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(*last))) : JSONValue(nullptr)},
                                        {"installation", facts.installation},
                                        {"location", facts.location},
                                        {"links", links}});
        },
    });
    if (!link_url("manual").empty()) {
        entries.push_back(CommandEntry{
            .id = "app.help",
            .label = std::format("{} Help", title),
            .group = "Help",
            .menu_path = std::format("Help/{} Help", title),
            .default_shortcut = "F1",
            .description = std::format("Opens the manual of {} in the web browser: {}. {}", title, link_url("manual"), kOnlyAddress),
            .kind = CommandKind::Instant,
            .params = openSchema,
            .result = result_schema("{\"url\", \"opened\"}"),
            .effects = EffectConfigure,
            .examples = {JSONObject{{"open", false}}},
            .handler = [this, open_url](const JSONObject& params) -> CommandOutcome {
                return open_url(link_url("manual"), params);
            },
        });
    }
    // The links of MNE-CPP, the same in every application (project_links() of mne_engine); in the Help menu, the
    // first ones directly, the others under MNE-CPP on the Web
    for (const ProjectLink& link : project_links()) {
        const bool direct = link.id == "documentation" || link.id == "release_notes" || link.id == "report_issue" || link.id == "forum";
        const std::string menuLabel = title_case(link.label) + (link.id == "report_issue" ? "\xE2\x80\xA6" : "");
        entries.push_back(CommandEntry{
            .id = std::format("app.link.{}", link.id),
            .label = std::string(link.label),
            .group = "Help",
            .menu_path = direct ? "Help/" + menuLabel : "Help/MNE-CPP on the Web/" + menuLabel,
            .description = std::format("Opens {} in the web browser: {}{} {}", std::string(link.description), link.url,
                                       link.id == "report_issue" ? " (its text prefilled with the facts of app.diagnostics but the folder)" : "", kOnlyAddress),
            .kind = CommandKind::Instant,
            .params = openSchema,
            .result = result_schema("{\"url\", \"opened\"}"),
            .effects = EffectConfigure,
            .examples = {JSONObject{{"open", false}}},
            .handler = [this, open_url, id = std::string(link.id)](const JSONObject& params) -> CommandOutcome {
                return open_url(link_url(id), params);
            },
        });
    }
    entries.push_back(CommandEntry{
        .id = "app.diagnostics",
        .label = "Copy diagnostic info",
        .group = "Help",
        .menu_path = "Help/Copy Diagnostic Info",
        .description = "The facts a person gives when asking for help - application, version, commit, build time, platform, window backend, MNE "
                       "Launcher's channel, the installation and its folder - as text; with a window and copy true (the default) also on the "
                       "clipboard.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{
            {"copy", JSONObject{{"type", "boolean"}, {"default", true}, {"title", "Copy"}, {"description", "Put the text on the clipboard, not only return it."}}}}),
        .result = result_schema("{\"text\", \"copied\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"copy", false}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string text = diagnostic_text(diagnostic_facts());
            const bool copied = params["copy"].to_bool(true) && m_frame != nullptr && m_frame->copy_to_clipboard(text);
            if (copied) {
                m_frame->notify("Diagnostic info copied", "Paste it into an issue or a message.", StatusSeverity::Positive);
            }
            return JSONValue(JSONObject{{"text", text}, {"copied", copied}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.reveal_installation",
        .label = "Show the installation folder",
        .group = "Help",
        .description = std::format("Opens the folder {} is installed in with the file manager (Finder, Explorer). {}", title, kOnlyAddress),
        .kind = CommandKind::Instant,
        .params = openSchema,
        .result = result_schema("{\"folder\", \"opened\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"open", false}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string folder = diagnostic_facts().location;
            if (!params["open"].to_bool(true) || m_frame == nullptr || !may_open_externally()) {
                return JSONValue(JSONObject{{"folder", folder}, {"opened", false}});
            }
            if (Expected<void> opened = open_with_default_application(path_from_utf8(folder)); !opened) {
                return std::unexpected(CommandError{"failed", opened.error().what(), "open the folder in the file manager"});
            }
            return JSONValue(JSONObject{{"folder", folder}, {"opened", true}});
        },
    });
    // What agents may do: only a person changes it (EffectConsent), never an agent, whatever it may do otherwise
    const auto refused_here = []() {
        return CommandError{"refused", "the administrator's policy or the consent switch refuses agents in MNE-CPP, so nothing grants them",
                            "agents.allowed of policy.json or settings.json decides it (MNE Launcher, Settings)"};
    };
    entries.push_back(CommandEntry{
        .id = "app.grant_agents",
        .label = "Allow agents to act",
        .group = "Automation",
        .menu_path = "Help/Agents/Allow Agents to Act\xE2\x80\xA6",
        .description = "Agents on the control channel (mne_mcp) may then run every command, not only observe; the window asks first. With always the "
                       "grant is remembered for the application: every new instance starts with it (agents.act.<program> of settings.json), except "
                       "for stimulation, which needs the grant of the session. Only the person at the application may; never an agent.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"always", JSONObject{{"type", "boolean"}, {"default", false}, {"title", "Always"}, {"description", "Remember the grant for this application across its instances."}}}}),
        .result = result_schema("the grant: {\"level\", \"agents_may_act\", \"remembered\", \"session\", \"refused\"}"),
        .effects = EffectConfigure | EffectConsent,
        .examples = {JSONObject{}, JSONObject{{"always", true}}},
        .handler = [this, refused_here](const JSONObject& params) -> CommandOutcome {
            ControlServer* server = control_server();
            if (server == nullptr) {
                return std::unexpected(CommandError{"disabled", "the control channel is closed", "Start the application with --control."});
            }
            if (server->agent_grant().refused) {
                return std::unexpected(refused_here());
            }
            server->grant_agents(true, params["always"].to_bool(false));
            return JSONValue(server->agent_grant().to_json());
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.revoke_agents",
        .label = "Make agents observe only",
        .group = "Automation",
        .menu_path = "Help/Agents/Make Agents Observe Only\xE2\x80\xA6",
        .description = "Agents on the control channel may only observe again: for this session (also with a remembered grant), or always, which "
                       "forgets the remembered grant of the application as well.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"always", JSONObject{{"type", "boolean"}, {"default", false}, {"title", "Always"}, {"description", "Forget the remembered grant of this application as well."}}}}),
        .result = result_schema("the grant: {\"level\", \"agents_may_act\", \"remembered\", \"session\", \"refused\"}"),
        .effects = EffectConfigure | EffectConsent,
        .examples = {JSONObject{}, JSONObject{{"always", true}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            ControlServer* server = control_server();
            if (server == nullptr) {
                return JSONValue(AgentGrant{}.to_json());
            }
            server->grant_agents(false, params["always"].to_bool(false));
            return JSONValue(server->agent_grant().to_json());
        },
    });
    entries.push_back(CommandEntry{
        .id = "app.agents",
        .label = "Agent settings",
        .group = "Automation",
        .menu_path = "Help/Agents/Agent Settings\xE2\x80\xA6",
        .description = "Whether agents may act in every new instance of this application (\"Always allow agents to act\", remembered in "
                       "agents.act.<program> of settings.json; never for stimulation), without changing this session. Without parameters it "
                       "reports the grant. Only the person at the application may; never an agent.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"remember", JSONObject{{"type", "boolean"}, {"title", "Always allow agents to act in this application"}, {"description", "Every new instance starts with agents allowed to act, except for stimulation."}}}}),
        .result = result_schema("the grant: {\"level\", \"agents_may_act\", \"remembered\", \"session\", \"refused\"}"),
        .effects = EffectConfigure | EffectConsent,
        .examples = {JSONObject{}, JSONObject{{"remember", false}}},
        .handler = [this, refused_here](const JSONObject& params) -> CommandOutcome {
            ControlServer* server = control_server();
            if (server == nullptr) {
                return std::unexpected(CommandError{"disabled", "the control channel is closed", "Start the application with --control."});
            }
            if (params.contains("remember") && !server->set_remembered(params["remember"].to_bool())) {
                return std::unexpected(refused_here());
            }
            return JSONValue(server->agent_grant().to_json());
        },
    });
    entries.push_back(CommandEntry{
        .id = "edit.undo",
        .label = "Undo",
        .group = "Edit",
        .menu_path = "Edit/Undo",
        .default_shortcut = "Ctrl+Z",
        .description = "Takes the last change of an undoable command back.",
        .kind = CommandKind::Instant,
        .params = object_schema(),
        .result = result_schema("{\"undone\"}"),
        .enabled = [this]() { return m_history.can_undo(); },
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            const std::optional<std::string> undone = m_history.undo();
            if (!undone) {
                return std::unexpected(CommandError{"disabled", "there is nothing to undo", "only changes are undone; ui.commands tells whether edit.undo applies now"});
            }
            return JSONValue(JSONObject{{"undone", *undone}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "edit.redo",
        .label = "Redo",
        .group = "Edit",
        .menu_path = "Edit/Redo",
        .default_shortcut = "Ctrl+Shift+Z",
        .description = "Makes the last undone change again.",
        .kind = CommandKind::Instant,
        .params = object_schema(),
        .result = result_schema("{\"redone\"}"),
        .enabled = [this]() { return m_history.can_redo(); },
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            const std::optional<std::string> redone = m_history.redo();
            if (!redone) {
                return std::unexpected(CommandError{"disabled", "there is nothing to redo", "edit.redo makes again what edit.undo took back, until the next change"});
            }
            return JSONValue(JSONObject{{"redone", *redone}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "view.theme",
        .label = "Toggle theme",
        .group = "View",
        .menu_path = "View/Toggle Theme",
        .description = "Switches between Light and Dark, or sets one.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"theme", JSONObject{{"type", "string"}, {"enum", JSONArray{"toggle", "light", "dark"}}, {"default", "toggle"}}}}),
        .result = result_schema("{\"theme\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"theme", "dark"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            if (m_frame == nullptr) {
                return std::unexpected(no_window());
            }
            const std::string_view theme = params["theme"].to_string("toggle");
            const bool dark = theme == "toggle" ? !m_frame->theme().is_dark : theme == "dark";
            m_frame->set_dark(dark);
            m_session.set_theme(dark ? "dark" : "light");
            return JSONValue(JSONObject{{"theme", std::string(dark ? "dark" : "light")}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "view.palette",
        .label = "Command palette",
        .group = "View",
        .menu_path = "View/Command Palette",
        .default_shortcut = "Ctrl+K",
        .description = "Opens the palette of every command.",
        .kind = CommandKind::Instant,
        .params = object_schema(),
        .result = result_schema("{\"open\"}"),
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            if (m_frame == nullptr) {
                return std::unexpected(no_window());
            }
            m_frame->shell().open_palette();
            return JSONValue(JSONObject{{"open", true}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "view.focus",
        .label = "Focus a view",
        .group = "View",
        .description = "Brings a tile to the front of its stack and gives it the keys.",
        .kind = CommandKind::Command,
        .params = tile_schema(),
        .result = result_schema("{\"tile\"}"),
        .effects = EffectConfigure,
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            if (m_frame == nullptr) {
                return std::unexpected(no_window());
            }
            const std::string tile = params["tile"].to_std_string();
            if (const std::optional<CommandError> hidden = hidden_tile(m_frame->workspace(), tile)) {
                return std::unexpected(*hidden);
            }
            if (!m_frame->workspace().focus_tile(tile)) {
                return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.tiles.list lists the tiles"});
            }
            return JSONValue(JSONObject{{"tile", tile}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "view.maximise",
        .label = "Maximise a view",
        .group = "View",
        .description = "Shows a tile alone in the workspace, or restores the layout when it is maximised.",
        .kind = CommandKind::Command,
        .params = tile_schema(),
        .result = result_schema("{\"tile\"}"),
        .effects = EffectConfigure,
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            if (m_frame == nullptr) {
                return std::unexpected(no_window());
            }
            const std::string tile = params["tile"].to_std_string();
            if (const std::optional<CommandError> hidden = hidden_tile(m_frame->workspace(), tile)) {
                return std::unexpected(*hidden);
            }
            if (!m_frame->workspace().toggle_maximised(tile)) {
                return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.tiles.list lists the tiles"});
            }
            return JSONValue(JSONObject{{"tile", tile}});
        },
    });
    entries.push_back(CommandEntry{
        .id = "view.layout",
        .label = "Apply a layout",
        .group = "View",
        .description = "Arranges the tiles by a layout of the same tiles, as ui.tiles.list reports it.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"layout", JSONObject{{"type", "object"}, {"description", "The layout (ui.tiles.list)."}}}}, {"layout"}),
        .result = result_schema("{\"layout\"}"),
        .effects = EffectConfigure,
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            if (m_frame == nullptr) {
                return std::unexpected(no_window());
            }
            if (!m_frame->apply_layout(params["layout"].to_object(JSONObject()))) {
                return std::unexpected(CommandError{"invalid_params", "the layout does not fit the window's tiles", "ui.tiles.list reports the layout of the current tiles"});
            }
            m_session.set_dirty();
            return JSONValue(JSONObject{{"layout", m_frame->layout_json()}});
        },
    });
    for (CommandEntry& entry : entries) {
        entry = on_thread(std::move(entry));
    }
    if (const EngineExpected<void> added = m_registry->add_all(std::move(entries)); !added) {
        std::fputs(std::format("{}: the common commands do not register: {}\n", m_description.program, added.error().message).c_str(), stderr);
    }
}

//=============================================================================================================

ApplicationArguments Application::parse_arguments(int argc, char* argv[]) const
{
    ApplicationArguments arguments;
    arguments.window = parse_window_arguments(argc, argv, m_description, [&arguments](std::string_view option, std::span<char* const>) -> std::size_t {
        if (option == "--headless") {
            arguments.headless = true;
        } else if (option == "--grant-agents") {
            arguments.grant_agents = true;
        } else if (option == "--registry-json") {
            arguments.registry_json = true;
        } else {
            return 0;
        }
        return 1;
    });
    if (arguments.window.error.empty() && arguments.grant_agents && !arguments.headless) {
        arguments.window.error = "--grant-agents applies to --headless only; in the window the operator allows agents to act";
    }
    if (arguments.window.error.empty() && arguments.headless && !arguments.window.control) {
        arguments.window.error = "--headless serves the registry over the control channel; add --control";
    }
    return arguments;
}

//=============================================================================================================

std::string Application::usage(std::span<const ApplicationBackend> backends) const
{
    ApplicationDescription description = m_description;
    description.options_synopsis += (description.options_synopsis.empty() ? "" : " ") + std::string("[--headless] [--grant-agents] [--registry-json]");
    description.options_help += "  --headless      no window: serve the commands over the control channel (with --control) until app.quit\n"
                                "  --grant-agents  with --headless: agents may act from the start (the MCP gateway starts it so)\n"
                                "  --registry-json print the command registry as JSON and exit\n";
    return window_usage(description, backends);
}

//=============================================================================================================

JSONObject Application::registry_json()
{
    if (m_frame != nullptr) {
        return m_registry->to_json();
    }
    // The ui.* entries come with a frame, which is never shown
    const ApplicationFrame frame(*this, ApplicationFrame::Options{});
    return m_registry->to_json();
}

//=============================================================================================================

int Application::run(int argc, char* argv[], std::span<const ApplicationBackend> backends, const FrameSetup& setup)
{
    const ApplicationArguments arguments = parse_arguments(argc, argv);
    if (arguments.window.help) {
        std::fputs(usage(backends).c_str(), stdout);
        return ApplicationExitSuccess;
    }
    if (!arguments.window.error.empty()) {
        std::fputs(std::format("{}: {}\n", m_description.program, arguments.window.error).c_str(), stderr);
        std::fputs(usage(backends).c_str(), stderr);
        return ApplicationExitUsage;
    }
    if (arguments.registry_json) {
        ApplicationFrame frame(*this, ApplicationFrame::Options{});
        if (setup) {
            setup(frame);
        }
        frame.set_examples_of_tiles();
        std::fputs(JSONDocument(m_registry->to_json()).to_json().c_str(), stdout);
        return ApplicationExitSuccess;
    }
    if (arguments.headless) {
        return run_headless(arguments, setup);
    }
    return run_application_window(m_description, arguments.window, backends, [this, &setup](WorkbenchHost& host, const WindowArguments& chosen) {
        ApplicationFrame::Options options;
        options.dark = chosen.dark;
        options.drawn_menus = !host.native_menus();
#if defined(__EMSCRIPTEN__)
        // A page cannot listen on a port: no control channel in the browser (D51)
        options.control = false;
#else
        options.control = chosen.control;
#endif
        options.project = chosen.project;
        options.host = chosen.backend;
        auto frame = std::make_unique<ApplicationFrame>(*this, options);
        if (setup) {
            setup(*frame);
        }
        // Only a window checks for updates at startup; the setup has set the lockout of the application's devices
        start_update_check();
        return std::unique_ptr<ApplicationWindow>(std::move(frame));
    });
}

//=============================================================================================================

int Application::run_headless(const ApplicationArguments& arguments, const FrameSetup& setup)
{
    ApplicationFrame::Options options;
    options.dark = arguments.window.dark;
    options.project = arguments.window.project;
    options.host = "headless";
    ApplicationFrame frame(*this, options);
    if (setup) {
        setup(frame);
    }
    frame.start();
    const EngineExpected<ApplicationInstance> opened = open_control(arguments.grant_agents);
    if (!opened) {
        std::fputs(std::format("{}: no control channel: {}\n", m_description.program, opened.error().message).c_str(), stderr);
        return ApplicationExitControl;
    }
    std::fputs(std::format("{}: serving {} commands on {}:{} ({})\n", m_description.program, m_registry->size(), opened->host, opened->port,
                           arguments.grant_agents ? "agents may act" : "agents observe")
                   .c_str(),
               stderr);
    g_interrupted.store(false);
    std::signal(SIGINT, on_application_signal);
    std::signal(SIGTERM, on_application_signal);
    int ticks = 0;
    while (!quit_requested() && !g_interrupted.load() && (arguments.window.frames < 0 || ticks < arguments.window.frames)) {
        frame.update(steady_ms());
        ++ticks;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    if (quit_requested()) {
        // The answer to app.quit and calls still under way go out before the channel closes
        for (const std::int64_t until = steady_ms() + 200; steady_ms() < until;) {
            frame.update(steady_ms());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    close_control();
    return ApplicationExitSuccess;
}
