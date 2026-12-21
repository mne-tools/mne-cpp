//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A minimal application on the shared frame of mne_viz (D49, D50): three commands of its own next to the
 *           common ones, undo and redo, a session document, the window in Qt or SDL, headless with the control
 *           channel and the registry as JSON. With MNE_CPP_FIGURE_DIR set it writes a screenshot of its window
 *           through the frame instead of opening it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/app/window_endpoint.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdio>
#include <expected>
#include <format>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** One second of the sine shown, sampled at 1 kHz. */
constexpr int kSamples = 1000;
constexpr double kSamplingRate = 1000.0;

/** @return The sine of @p frequency over one second. */
std::vector<double> sine(double frequency)
{
    std::vector<double> y(kSamples);
    for (int i = 0; i < kSamples; ++i) {
        y[static_cast<std::size_t>(i)] = std::sin(2.0 * std::numbers::pi * frequency * i / kSamplingRate);
    }
    return y;
}

/** @return The sign changes of @p y; samples within rounding of zero belong to neither sign. */
int zero_crossings(const std::vector<double>& y)
{
    int crossings = 0;
    int sign = 0;
    for (const double value : y) {
        if (std::abs(value) < 1e-9) {
            continue;
        }
        const int current = value > 0.0 ? 1 : -1;
        crossings += sign != 0 && current != sign ? 1 : 0;
        sign = current;
    }
    return crossings;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    //! [application_usage]
    // The application's name and command line; the frame adds app.*, view.*, ui.*, edit.undo and edit.redo
    viz::ApplicationDescription description;
    description.program = "ex_viz_application";
    description.title = "Application Example";
    description.summary = "  A minimal application on the shared frame of mne_viz: a sine whose frequency is set by commands.\n";
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one)";
    viz::Application application(description);

    // What the application shows: one second of a sine, as a chart in a tile
    double frequency = 10.0;
    std::vector<double> time(kSamples);
    for (int i = 0; i < kSamples; ++i) {
        time[static_cast<std::size_t>(i)] = i / kSamplingRate;
    }
    viz::LineChart chart;
    chart.set_x_label("Time (s)");
    chart.set_y_label("Amplitude");
    viz::ChartFigure figure(viz::ChartFigure::painter_of(chart));
    viz::FigureView view(figure);
    const auto redraw = [&]() {
        chart.set_title(std::format("sin(2\xCF\x80 f t), f = {:g} Hz", frequency));
        chart.set_data(time, sine(frequency));
        figure.refresh();
    };
    redraw();

    // Its own commands, in its own namespace: two undoable ones and one that observes
    const auto set_frequency = [&](double hz) -> viz::UndoableChange {
        const double before = frequency;
        frequency = hz;
        redraw();
        return viz::UndoableChange{.label = std::format("Set the frequency to {:g} Hz", hz),
                                   .undo = [&, before]() {
                                       frequency = before;
                                       redraw(); },
                                   .redo = [&, hz]() {
                                       frequency = hz;
                                       redraw(); }};
    };
    const JSONObject frequencySchema{{"type", "number"}, {"minimum", 0.5}, {"maximum", 40.0}, {"x-unit", "Hz"}, {"description", "The frequency of the sine."}};
    const EngineExpected<void> addedFrequency = application.add_undoable_command(CommandEntry{.id = "example.frequency",
                                                                                              .label = "Set the frequency",
                                                                                              .group = "Example",
                                                                                              .menu_path = "Example/Set Frequency",
                                                                                              .description = "Sets the frequency of the sine, 0.5 to 40 Hz.",
                                                                                              .kind = CommandKind::Command,
                                                                                              .params = JSONObject{{"type", "object"},
                                                                                                                   {"properties", JSONObject{{"hz", frequencySchema}}},
                                                                                                                   {"required", JSONArray{"hz"}},
                                                                                                                   {"additionalProperties", false}},
                                                                                              .effects = EffectConfigure,
                                                                                              .examples = {JSONObject{{"hz", 4.0}}}},
                                                                                 [&](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
                                                                                     return set_frequency(params["hz"].to_double(frequency));
                                                                                 });
    const EngineExpected<void> addedDouble = application.add_undoable_command(CommandEntry{.id = "example.double",
                                                                                           .label = "Double the frequency",
                                                                                           .group = "Example",
                                                                                           .menu_path = "Example/Double Frequency",
                                                                                           .default_shortcut = "Ctrl+D",
                                                                                           .description = "Doubles the frequency of the sine, up to 40 Hz.",
                                                                                           .kind = CommandKind::Instant,
                                                                                           .params = JSONObject{{"type", "object"}, {"properties", JSONObject()}, {"additionalProperties", false}},
                                                                                           .effects = EffectConfigure},
                                                                              [&](const JSONObject&) -> std::expected<viz::UndoableChange, CommandError> {
                                                                                  if (2.0 * frequency > 40.0) {
                                                                                      return std::unexpected(CommandError{"invalid_params", "the frequency would exceed 40 Hz", "Halve it first."});
                                                                                  }
                                                                                  return set_frequency(2.0 * frequency);
                                                                              });
    const EngineExpected<void> addedSignal = application.add_command(CommandEntry{.id = "example.signal",
                                                                                  .label = "Signal",
                                                                                  .group = "Example",
                                                                                  .menu_path = "Example/Signal",
                                                                                  .description = "The frequency of the sine and its zero crossings within the second shown (2 f - 1 for a whole number of periods).",
                                                                                  .kind = CommandKind::Status,
                                                                                  .params = JSONObject{{"type", "object"}, {"properties", JSONObject()}, {"additionalProperties", false}},
                                                                                  .result = JSONObject{{"type", "object"}, {"description", "{\"frequency\", \"zero_crossings\"}"}},
                                                                                  .effects = EffectObserve,
                                                                                  .handler = [&](const JSONObject&) -> CommandOutcome {
                                                                                      return JSONValue(JSONObject{{"frequency", frequency}, {"zero_crossings", zero_crossings(sine(frequency))}});
                                                                                  }});

    if (!addedFrequency || !addedDouble || !addedSignal) {
        std::fputs("ex_viz_application: the example's commands could not be registered\n", stderr);
        return 1;
    }

    // The frequency is part of the session document
    application.set_session_handlers([&](viz::ApplicationSession& session) { session.set_section("example", JSONObject{{"frequency", frequency}}); },
                                     [&](viz::ApplicationSession& session) {
                                         frequency = session.section("example")["frequency"].to_double(frequency);
                                         redraw();
                                     });

    // The frame shows the chart in a tile and follows the theme
    const auto setup = [&](viz::ApplicationFrame& frame) {
        viz::WorkbenchTile tile;
        tile.id = "signal";
        tile.title = "Signal";
        tile.icon = viz::Icon::Wave;
        tile.client = &view;
        tile.closable = false;
        frame.add_view(tile);
        view.set_theme(frame.theme());
        frame.set_theme_listener([&](const viz::Theme& theme) { view.set_theme(theme); });
    };
    //! [application_usage]

    //! [job_usage]
    // A long command: planned on the application's thread, its work on a thread of its own with progress and
    // cancellation, its result applied on the application's thread again; app.job reports it, app.cancel cancels it
    CommandEntry sweep;
    sweep.id = "example.sweep";
    sweep.label = "Sweep the frequency";
    sweep.group = "Example";
    sweep.description = "Counts the zero crossings of every whole frequency up to 'to' Hz (2 f - 1 each) and sets the last one.";
    sweep.params = JSONObject{{"type", "object"},
                              {"properties", JSONObject{{"to", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 50}, {"default", 10}}}}},
                              {"additionalProperties", false}};
    sweep.effects = EffectConfigure;
    const EngineExpected<void> addedSweep = application.add_job_command(std::move(sweep), [&](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto to = static_cast<int>(params["to"].to_integer(10));
        viz::JobPlan plan;
        plan.label = std::format("Sweeping 1 to {} Hz", to);
        plan.work = [to](const viz::JobContext& job) -> CommandOutcome {
            std::int64_t crossings = 0;
            for (int hz = 1; hz <= to && !job.cancelled(); ++hz) {
                crossings += zero_crossings(sine(hz));
                job.progress(static_cast<double>(hz) / to, std::format("{} Hz", hz));
            }
            return JSONValue(JSONObject{{"to", to}, {"crossings", crossings}});
        };
        plan.finish = [&](const JSONValue& result) -> CommandOutcome {
            frequency = result["to"].to_double();
            redraw();
            return result;
        };
        return plan;
    });
    //! [job_usage]
    if (!addedSweep) {
        std::fputs("ex_viz_application: the sweep could not be registered\n", stderr);
        return 1;
    }

    //! [compute_usage]
    // A command that computes long but answers with its result: planned on the application's thread from a copy of
    // the state, computed off it (the window keeps updating while an agent waits), committed on it again
    CommandEntry measure;
    measure.id = "example.measure";
    measure.label = "Measure the sine";
    measure.group = "Example";
    measure.description = "Counts the zero crossings of the sine shown, off the application's thread.";
    measure.params = JSONObject{{"type", "object"}, {"properties", JSONObject()}, {"additionalProperties", false}};
    measure.result = JSONObject{{"type", "object"}, {"description", "{\"frequency\", \"zero_crossings\"}"}};
    const EngineExpected<void> addedMeasure = application.add_compute_command(std::move(measure), [&](const JSONObject&) -> std::expected<viz::ComputePlan, CommandError> {
        auto crossings = std::make_shared<int>(0);
        viz::ComputePlan plan;
        plan.compute = [crossings, hz = frequency]() -> std::expected<void, CommandError> {
            *crossings = zero_crossings(sine(hz));
            return {};
        };
        plan.commit = [&, crossings, hz = frequency]() -> CommandOutcome {
            if (hz != frequency) {
                return std::unexpected(CommandError{"failed", "the frequency changed while the sine was measured", "Measure again."});
            }
            return JSONValue(JSONObject{{"frequency", hz}, {"zero_crossings", *crossings}});
        };
        return plan;
    });
    //! [compute_usage]
    if (!addedMeasure) {
        std::fputs("ex_viz_application: the measurement could not be registered\n", stderr);
        return 1;
    }

    if (viz::FigureWriter::enabled()) {
        //! [frame_usage]
        // The figure of the gallery: a frame that is never shown, driven through the registry as the control channel drives it
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        setup(frame);
        frame.start();
        for (const auto& [id, params] : std::vector<std::pair<std::string, JSONObject>>{
                 {"example.frequency", JSONObject{{"hz", 4.0}}}, {"example.double", {}}, {"edit.undo", {}}, {"edit.redo", {}}}) {
            if (const CommandOutcome done = application.run(id, params); !done) {
                std::fputs(std::format("ex_viz_application: {} failed: {}\n", id, done.error().message).c_str(), stderr);
                return 1;
            }
        }
        frame.update(0);
        // What the window generates from the registry: menus, palette and the form of a command with arguments
        const viz::CommandModel& commands = frame.commands();
        std::string menus;
        for (const viz::MenuItemDescription& menu : commands.menus()) {
            menus += " " + menu.label;
        }
        const viz::RegistryCommand* setFrequency = commands.find("example.frequency");
        std::printf("menus:%s; %zu palette entries; '%s' asks for %zu argument(s)\n", menus.c_str(), commands.palette_entries().size(),
                    setFrequency ? setFrequency->label.c_str() : "?", setFrequency ? viz::CommandModel::argument_controls(*setFrequency).size() : std::size_t{0});
        // Its control endpoint serves the whole registry; the history knows what edit.undo takes back
        const viz::WindowEndpoint& endpoint = frame.endpoint();
        std::printf("control endpoint '%s'; edit.undo would take back '%s'\n", endpoint.application().c_str(), application.history().undo_label().c_str());
        //! [frame_usage]

        //! [screenshot_usage]
        // Every application window draws itself offscreen, as ui.screenshot does; the frame statistics time it
        viz::ApplicationWindow& window = frame;
        const auto started = std::chrono::steady_clock::now();
        const std::optional<viz::Image> image = window.screenshot({}, 1200, 760, 1.0);
        viz::FrameStatistics statistics({"screenshot"});
        statistics.add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(), "screenshot");
        std::fputs(statistics.summary(window.title(), "software renderer").c_str(), stdout);
        //! [screenshot_usage]

        //! [window_layout_usage]
        // The window management (D57): the tiles a step shows, what a person changes in it, the inspector mode; the
        // ui.tiles.*, ui.layout.reset, ui.inspector.mode and ui.sidebar.toggle commands do the same, undoably
        viz::WindowLayout& layout = frame.window_layout();
        viz::StepLayout signalStep;
        signalStep.step = "signal";
        signalStep.tiles = {"signal"};
        layout.set_steps({signalStep});
        layout.enter("signal");
        const bool hidden = application.run("ui.tiles.hide", JSONObject{{"tile", "signal"}}).has_value() && frame.workspace().is_hidden("signal");
        const bool shown = application.run("edit.undo").has_value() && !frame.workspace().is_hidden("signal");
        const CommandOutcome always = application.run("ui.inspector.mode", JSONObject{{"mode", "always"}});
        const std::string mode = always ? (*always)["mode"].to_std_string() : std::string("?");
        static_cast<void>(application.run("edit.undo"));
        std::printf("step '%s': the signal hidden %s and shown again %s by edit.undo; inspector mode '%s' undone to '%s'\n", layout.step().c_str(), hidden ? "yes" : "no",
                    shown ? "yes" : "no", mode.c_str(), std::string(viz::inspector_mode_name(frame.shell().inspector_mode())).c_str());
        //! [window_layout_usage]

        //! [tool_registry_usage]
        // The tool palette in the rail and the context bar under the top bar: the tools, their keys and options; a
        // view that implements viz::ToolTarget gets the active one, and tool.<id> and ui.tool.* choose and use them
        viz::ToolRegistry& tools = frame.shell().tools();
        tools.set_tools({viz::ToolDescription{"navigate", "Navigate", viz::Icon::Pointer, U'V', viz::CursorShape::Default, {}, "Scroll and zoom."},
                         viz::ToolDescription{"measure", "Measure", viz::Icon::Ruler, U'M', viz::CursorShape::Crosshair, {}, "Two cursors."}});
        tools.options("measure")->add_bool("snap", "Snap to peaks", true);
        const bool chosen = application.run("tool.measure").has_value() && tools.active() == "measure";
        std::printf("tools: %zu, measure chosen by its command %s\n", tools.tools().size(), chosen ? "yes" : "no");
        tools.set_tools({});
        //! [tool_registry_usage]

        // The sweep as a job: its result arrives with the updates of the application's thread
        const CommandOutcome sweeping = application.run("example.sweep", JSONObject{{"to", 8}});
        const std::string job = sweeping ? (*sweeping)["job"].to_std_string() : std::string();
        for (int i = 0; i < 1000 && application.job(job) && application.job(job)->state == viz::JobState::Running; ++i) {
            application.process_posted();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (const std::optional<viz::JobStatus> swept = application.job(job)) {
            // Each whole frequency f crosses zero 2 f - 1 times within the second: 1 + 3 + ... + 15 = 64 up to 8 Hz
            std::printf("%s: %s, %lld zero crossings (closed form 64)\n", swept->label.c_str(), std::string(viz::job_state_name(swept->state)).c_str(),
                        static_cast<long long>(swept->result["crossings"].to_integer()));
        }

        const CommandOutcome signal = application.run("example.signal");
        if (!signal || !image) {
            return 1;
        }
        std::printf("frequency %g Hz, %lld zero crossings within 1 s (closed form 2 f - 1 = %g)\n", (*signal)["frequency"].to_double(),
                    static_cast<long long>((*signal)["zero_crossings"].to_integer()), 2.0 * (*signal)["frequency"].to_double() - 1.0);
        viz::FigureWriter::save(*image, "application",
                                "The window of a minimal application on the shared frame: a sine set to 4 Hz, doubled to 8 Hz, undone and redone through "
                                "the registry (8 periods, 15 zero crossings within the second).");
        return 0;
    }

    //! [window_usage]
    // The command line decides: --registry-json prints the registry, --headless --control serves it without a window,
    // otherwise the window opens in the backend of --backend among those this executable is built with
    const std::span<const viz::ApplicationBackend> backends = viz::application_backends();
    const viz::ApplicationArguments arguments = application.parse_arguments(argc, argv);
    if (arguments.window.error.empty() && !arguments.headless && !arguments.registry_json && backends.empty()) {
        std::fputs("ex_viz_application: built without a window backend; run it with --headless --control\n", stderr);
    }
    return application.run(argc, argv, backends, setup);
    //! [window_usage]
}
