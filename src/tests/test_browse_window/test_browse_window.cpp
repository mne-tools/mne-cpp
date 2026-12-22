//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_browse_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The window of MNE Browse without a toolkit: welcome screen, the MNE sample data, steps, rail, tiles,
 *           inspector, themes, and the screenshots of ui.screenshot (written to MNE_CPP_FIGURE_DIR when it is set).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <browse_commands.h>
#include <browse_session.h>
#include <browse_window.h>

#include "../common/fake_window_host.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/thread_pool.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/views/trace_browser.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

double now_ms()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Prints where the test is and since when it runs: a test ended at its timeout shows how far it got. */
void section(const char* name)
{
    static const double start = now_ms();
    std::printf("[%7.1f s] %s\n", (now_ms() - start) / 1000.0, name);
}

/** Updates the frame until @p done or @p limit has passed. @return Whether @p done. */
bool pump(ApplicationFrame& frame, const std::function<bool()>& done, std::chrono::milliseconds limit = 5s)
{
    const auto until = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < until) {
        frame.update(now_ms());
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

/** @return Whether more than @p fraction of the pixels differ from the first pixel by more than @p delta. */
bool has_content(const Image& image, double fraction = 0.02, int delta = 24)
{
    if (image.width <= 0 || image.height <= 0) {
        return false;
    }
    const Color first = image.pixel(0, 0);
    std::size_t different = 0;
    for (int y = 0; y < image.height; y += 2) {
        for (int x = 0; x < image.width; x += 2) {
            const Color c = image.pixel(x, y);
            different += std::abs(c.r - first.r) + std::abs(c.g - first.g) + std::abs(c.b - first.b) > delta ? 1 : 0;
        }
    }
    return static_cast<double>(different) > fraction * (image.width / 2.0) * (image.height / 2.0);
}

/** Draws the window or a tile through ui.screenshot; into MNE_CPP_FIGURE_DIR if it is set. */
void shoot(Application& application, ApplicationFrame& frame, const std::string& name, const std::string& tile = {}, int width = 1600, int height = 1000)
{
    // Side panels and the inspector slide in: the shot shows where they come to rest
    pump(frame, [] { return false; }, 500ms);
    const std::optional<Image> image = frame.screenshot(tile, width, height, 1.0);
    CHECK(image && has_content(*image, 0.01));
    if (!image || !has_content(*image, 0.01)) {
        std::fprintf(stderr, "%s: the screenshot is empty\n", name.c_str());
    }
    const char* dir = std::getenv("MNE_CPP_FIGURE_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    if (dir == nullptr || *dir == '\0') {
        return;
    }
    std::filesystem::create_directories(path_from_utf8(dir));
    const std::string file = utf8_from_path(path_from_utf8(dir) / (name + ".png"));
    JSONObject params{{"width", width}, {"height", height}, {"scale", 1.0}, {"file", file}};
    if (!tile.empty()) {
        params.insert("tile", tile);
    }
    CHECK(application.run("ui.screenshot", params).has_value());
    std::printf("wrote %s\n", file.c_str());
}

bool tile_shown(const JSONValue& inspected, const std::string& id)
{
    const JSONArray tiles = inspected["state"]["tiles"].to_array(JSONArray());
    return std::ranges::any_of(tiles, [&](const JSONValue& tile) { return tile["id"].to_std_string() == id && tile["shown"].to_bool(); });
}

/**
 * Drags through the whole recording, through the overview bar or with the thumb of the time scroll bar, as a person
 * does: a pointer move and a frame every 16 ms. Prints the time the window's thread spends on a move and its frame
 * (without rasterising it, which the application does on the GPU). The traces follow the pointer at once, the drag
 * reaches the session once (one browse.view at the release, no entry in the undo history) and ends at the sample under
 * the pointer with the samples of the session there. Only the frame where the drag ends is rasterised, in software: a
 * frame of 2000 x 1400 pixels per move made the test outrun its timeout in a coverage build.
 */
void drag_through_the_recording(Application& application, ApplicationFrame& frame, BrowseWindow& window, BrowseSession& session, bool overview, const char* what)
{
    TraceBrowserClient& client = window.traces().client();
    RenderSurfaceSize size;
    size.width = size.pixel_width = 1000;
    size.height = size.pixel_height = 700;
    client.resize(size);
    CHECK(application.run("browse.view", JSONObject{{"start", 0.0}, {"duration", 10.0}}).has_value());
    frame.update(now_ms());
    const int visible = client.visible_sample_count();
    const Rect bar = overview ? client.layout().overview : client.layout().time_scrollbar;
    TraceScrollBar thumb;
    thumb.minimum = session.first_sample();
    thumb.maximum = session.last_sample() - visible + 1;
    thumb.page = visible;
    thumb.value = session.first_sample();
    const Rect grip = thumb.thumb(bar);
    const double y = bar.y + bar.height / 2.0;
    const double from = overview ? bar.x + bar.width * 0.02 : grip.x + grip.width / 2.0;
    const double to = overview ? bar.x + bar.width * 0.97 : bar.right() - grip.width;
    constexpr int kMoves = 120;

    int views = 0;
    const int listener = session.add_listener([&views](BrowseSession::Change change) { views += change == BrowseSession::Change::View ? 1 : 0; });
    const JSONObject history = application.history().to_json();
    GPUFrameTarget target;
    target.pixel_width = 2 * size.width;
    target.pixel_height = 2 * size.height;
    target.device_pixel_ratio = 2.0;
    std::int64_t clock = 1'000'000;
    double worst = 0.0;
    double total = 0.0;
    int behind = 0;
    const auto event = [&](PointerEvent::Type type, double x) {
        PointerEvent e;
        e.type = type;
        e.x = x;
        e.y = y;
        e.button = type == PointerEvent::Type::Move ? MouseButton::None : MouseButton::Left;
        e.buttons = type == PointerEvent::Type::Release ? MouseButtons::None : MouseButtons::Left;
        e.timestamp_ms = clock;
        return e;
    };
    CHECK(client.handle_pointer(event(PointerEvent::Type::Press, from)));
    for (int move = 1; move <= kMoves; ++move) {
        clock += 16;
        const double start = now_ms();
        client.handle_pointer(event(PointerEvent::Type::Move, from + (to - from) * move / kMoves));
        client.tick(clock);
        frame.update(clock);
        const GPUFrame drawn = client.frame(target);
        const double took = now_ms() - start;
        worst = std::max(worst, took);
        total += took;
        // The traces show the samples where the pointer is, not a window of the session's last view
        const int shown = client.first_visible_sample();
        behind += !drawn.passes.empty() && shown >= window.traces().loaded().first && shown + visible - 1 <= window.traces().loaded().second ? 0 : 1;
    }
    std::printf("%s drag across %d moves: %.1f ms per move and frame on average, %.1f ms at most; %d frames without the samples shown "
                "loaded; %d view changes reached the session during the drag\n",
                what, kMoves, total / kMoves, worst, behind, views);
    CHECK(views == 0);
    CHECK(client.handle_pointer(event(PointerEvent::Type::Release, to)));
    clock += 400;
    client.tick(clock);
    pump(frame, [&] { return session.view().start > 0.0; });
    // One browse.view, at the sample under the pointer
    CHECK(views == 1);
    int want = 0;
    if (overview) {
        const double fraction = (to - bar.x) / bar.width;
        want = static_cast<int>(std::clamp(session.first_sample() + fraction * (session.last_sample() - session.first_sample()) - visible * 0.5,
                                           static_cast<double>(session.first_sample()), static_cast<double>(session.last_sample() - visible + 1)));
    } else {
        want = static_cast<int>(std::lround(thumb.value_at(bar, to - (from - grip.x))));
    }
    const int first = session.first_sample() + static_cast<int>(std::lround(session.view().start * session.sfreq()));
    CHECK(std::abs(client.first_visible_sample() - want) <= 1 && std::abs(first - client.first_visible_sample()) <= 1);
    if (std::abs(client.first_visible_sample() - want) > 1) {
        std::fprintf(stderr, "the drag ended at sample %d, not %d\n", client.first_visible_sample(), want);
    }
    CHECK(application.history().to_json() == history);
    // The samples where the drag ended arrive a few frames later on a busy pool of one worker; until then they are
    // unknown (0), never those of another time
    const int ended = client.first_visible_sample();
    CHECK(pump(frame, [&] {
        clock += 16;
        client.tick(clock);
        const auto loaded = window.traces().loaded();
        return ended >= loaded.first && ended + visible - 1 <= loaded.second; }, 30s));
    // The samples shown are those of the session
    const TraceSource* source = client.source();
    const Eigen::MatrixXd samples = session.segment(client.first_visible_sample(), client.first_visible_sample() + visible - 1);
    double largest = 0.0;
    double worstDifference = 0.0;
    for (int ch = 0; source != nullptr && ch < static_cast<int>(samples.rows()); ch += 7) {
        for (int s = 0; s < samples.cols(); s += 13) {
            largest = std::max(largest, std::abs(samples(ch, s)));
            worstDifference = std::max(worstDifference, std::abs(source->value_at(ch, client.first_visible_sample() + s) - samples(ch, s)) / std::max(std::abs(samples(ch, s)), 1e-30));
        }
    }
    CHECK(source != nullptr && largest > 0.0 && worstDifference < 1e-6);
    // The frame where the drag ended draws the traces
    const Image image = SoftwareRenderer().render(client.frame(target), client.resources());
    CHECK(image.width == target.pixel_width && image.height == target.pixel_height && has_content(image));
    session.remove_listener(listener);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_browse_window");
    Application application(browse_application_description(), dir.path() / "settings");
    BrowseSession session;
    BrowseCommands commands(application, session);

    // The window outlives its frame, as in mne_browse
    std::unique_ptr<BrowseWindow> owner;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    owner = std::make_unique<BrowseWindow>(frame, application, session, commands);
    BrowseWindow& window = *owner;
    frame.start();
    frame.update(now_ms());

    // test_browse_window_one_thread and _two_threads run on a global pool of MNE_CPP_THREADS workers: the sample
    // cache, the overview, the filter and the drawing go on as on a machine with so few cores
    const char* threads = std::getenv("MNE_CPP_THREADS"); // NOLINT(concurrency-mt-unsafe): read-only
    std::printf("the global thread pool has %zu workers\n", ThreadPool::global().thread_count());
    CHECK(threads == nullptr || *threads == '\0' || std::to_string(ThreadPool::global().thread_count()) == threads);

    // The green accent of the MNE Browse icon
    CHECK(frame.theme().name == "Light" && frame.theme().accent.r == 33 && frame.theme().accent.g == 118 && frame.theme().accent.b == 44);

    section("welcome screen");
    // The welcome screen: no tiles, the steps of mne_browse_raw
    JSONObject inspected = frame.inspect();
    CHECK(!inspected["state"]["open"].to_bool(true) && inspected["state"]["step"].to_std_string() == "data");
    CHECK(!tile_shown(JSONValue(inspected), "raw"));
    shoot(application, frame, "mne_browse_welcome");
    for (const char* panel : {"recording", "selections", "events", "projectors"}) {
        CHECK(window.chrome_command(std::string("rail.") + panel));
        CHECK(frame.inspect()["state"]["side_panel"].to_std_string() == panel);
        CHECK(window.chrome_command(std::string("rail.") + panel));
    }
    // Help is a panel of its own in the dock, beside the step's; its entry at the rail's foot shows and closes it
    CHECK(window.chrome_command("rail.help"));
    frame.update(now_ms());
    CHECK(frame.shell().panel_shown("help") && frame.shell().dock().group_of("help") >= 0);
    CHECK(window.chrome_command("rail.help") && frame.shell().dock().group_of("help") < 0);
    CHECK(!window.chrome_command("nothing.of.mine"));

    section("the sample data");
    // The sample data through its card: the raw traces with the events of the file
    CHECK(window.chrome_command("welcome.preset.sample"));
    CHECK(session.is_open() && session.events().rows() == 320);
    if (!session.is_open()) {
        std::fprintf(stderr, "the MNE sample data are not there\n");
        return 1;
    }
    frame.update(now_ms());
    inspected = frame.inspect();
    CHECK(inspected["state"]["open"].to_bool() && tile_shown(JSONValue(inspected), "raw"));
    const JSONArray loaded = inspected["state"]["loaded"].to_array(JSONArray());
    CHECK(loaded.size() == 2 && loaded.at(0).to_integer() >= session.first_sample() && loaded.at(1).to_integer() > loaded.at(0).to_integer());
    CHECK(window.traces().client().first_visible_sample() == session.first_sample());
    shoot(application, frame, "mne_browse_raw");

    section("overview");
    // The overview bar shows the whole recording, computed on a thread of its own: the bins of the session's overview,
    // and a column far from the samples the traces hold is not empty
    CHECK(pump(frame, [&window] { return window.traces().overview_ready(); }, 60s) && frame.inspect()["state"]["overview_ready"].to_bool());
    {
        const std::shared_ptr<const TraceOverview>& overview = window.traces().client().overview();
        CHECK(overview && overview->valid() && overview->first_sample == session.first_sample() && overview->sample_count == session.samples());
        CHECK(overview && overview->channels == session.info().nchan);
        if (overview && window.traces().client().source() != nullptr) {
            const TraceOverviewEnvelope envelope =
                trace_overview_envelope(*window.traces().client().source(), overview.get(), session.first_sample(), session.last_sample() + 1, 400);
            CHECK(!envelope.types.empty() && envelope.levels.front()[380] > 0.f);
            const TraceOverviewEnvelope held = trace_overview_envelope(*window.traces().client().source(), nullptr, session.first_sample(), session.last_sample() + 1, 400);
            CHECK(!held.types.empty() && held.levels.front()[380] == 0.f);
        }
    }

    section("drags");
    // A drag through the overview bar and one of the time scroll bar's thumb
    drag_through_the_recording(application, frame, window, session, true, "overview");
    drag_through_the_recording(application, frame, window, session, false, "scroll bar");
    section("filtered overview");
    CHECK(application.run("browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{60.0}}, {"active", true}}).has_value());
    CHECK(pump(frame, [&window] { return window.traces().overview_ready(); }, 60s));
    drag_through_the_recording(application, frame, window, session, true, "filtered overview");
    CHECK(application.run("edit.undo").has_value() && !session.filter().applies());

    section("inspector and rail");
    // The inspector is titled after the file it shows
    CHECK(frame.shell().inspector_title() == "sample_audvis_raw.fif" && frame.shell().inspector_shown());
    CHECK(!frame.shell().inspector_sections().empty() && frame.shell().inspector_sections().front().title == "Measurement");

    // The rail is the tool palette, with Help at its foot; each step shows its panel at the left, a click on the
    // current step of the stepper hides it and shows it again. No two steps with panels of their own show the same
    CHECK(frame.shell().rail_entries().size() == 1 && frame.shell().rail_entries().front().id == "help" && frame.shell().tools().tools().size() == 8);
    std::map<std::string, std::string> panels;
    for (const BrowseStep& step : browse_steps()) {
        CHECK(application.run("browse.step", JSONObject{{"step", step.id}}).has_value());
        CHECK(frame.shell().side_panel_shown());
        panels[step.id] = frame.shell().side_panel_title();
        frame.trigger("step." + step.id);
        CHECK(frame.shell().side_collapsed() && !frame.shell().side_panel_shown());
        frame.trigger("step." + step.id);
        CHECK(!frame.shell().side_collapsed() && frame.shell().side_panel_shown());
    }
    CHECK(panels["data"] == "Recording" && panels["events"] != panels["ssp"] && panels["filter"] != panels["average"] && panels["channels"] != panels["data"]);
    // The panels of the former rail entries are still chrome commands
    for (const char* panel : {"recording", "selections", "events", "projectors"}) {
        CHECK(window.chrome_command(std::string("rail.") + panel) && frame.inspect()["state"]["side_panel"].to_std_string() == panel);
    }
    CHECK(application.run("browse.step", JSONObject{{"step", "data"}}).has_value() && frame.shell().side_panel_title() == "Recording");
    // The Recording panel holds the file actions, the inspector what is in the file, titled after it; nothing else in
    // the window is called Recording
    CHECK(frame.shell().side_panel_shown() && frame.shell().inspector_shown() && frame.shell().inspector_title() == "sample_audvis_raw.fif");
    CHECK(std::ranges::none_of(frame.shell().inspector_sections(), [](const InspectorSection& section) { return section.title.find("Recording") != std::string::npos; }));
    {
        const std::function<bool(const std::vector<MenuItemDescription>&)> mentions = [&mentions](const std::vector<MenuItemDescription>& items) {
            return std::ranges::any_of(items, [&mentions](const MenuItemDescription& item) { return item.label.find("Recording") != std::string::npos || mentions(item.children); });
        };
        CHECK(!mentions(frame.menus()));
        CHECK(std::ranges::none_of(frame.palette_entries(), [](const PaletteEntry& entry) { return entry.group == "Recording" || entry.label.find("Recording") != std::string::npos; }));
    }
    shoot(application, frame, "mne_browse_recording_panel");

    section("tools");
    // The tools of the palette on the traces, with values computed with MNE-Python 1.11 on the sample data with its
    // three projectors applied (raw.apply_proj()), as the traces show it
    CHECK(application.run("browse.step", JSONObject{{"step", "data"}}).has_value());
    CHECK(application.run("browse.view", JSONObject{{"start", 40.0}, {"duration", 10.0}}).has_value());
    frame.workspace().focus_tile("raw");
    frame.update(now_ms());
    {
        const JSONObject listed = application.run("ui.tool.list")->to_object();
        CHECK(listed["tile"].to_std_string() == "raw" && listed["tools"].to_array().size() == 8);
        CHECK(application.run("tool.measure").has_value() && frame.shell().tools().active() == "measure");
        frame.update(now_ms());
        // Measure: samples round(44.0 sfreq) and round(44.6 sfreq) from the first, MEG 0111 (a magnetometer, in fT)
        const CommandOutcome measured =
            application.run("ui.tool.apply", JSONObject{{"tool", "measure"}, {"params", JSONObject{{"t0", 44.0}, {"t1", 44.6}, {"channel", "MEG 0111"}}}});
        CHECK(measured.has_value());
        if (measured) {
            CHECK((*measured)["first_sample"].to_integer() == session.first_sample() + 26427 && (*measured)["second_sample"].to_integer() == session.first_sample() + 26787);
            CHECK(std::abs((*measured)["dt"].to_double() - 0.5993856394751635) < 1e-9 && (*measured)["unit"].to_std_string() == "fT");
            CHECK(std::abs((*measured)["peak_to_peak"].to_double() - 2497.672429550024) < 0.05);
            CHECK(std::abs((*measured)["rms"].to_double() - 322.51492841761933) < 0.01);
            CHECK(std::abs((*measured)["delta"].to_double() - 300.0586479495822) < 0.01);
        }
        const JSONArray readout = application.run("ui.tool.readout")->to_object()["readout"].to_array();
        CHECK(readout.size() == 6 && readout[0]["value"].to_std_string() == "MEG 0111" && readout[5]["value"].to_std_string() == "322.5 fT");
        shoot(application, frame, "mne_browse_tool_measure");

        // Select span and its spectrum: Raw.compute_psd(method="welch", tmin=42, tmax=47, picks="grad") of the 203 good
        // gradiometers, 1025 frequencies 0.2933 Hz apart; at 9.971 Hz MEG 0113 19.854 dB and the mean 20.847 dB re 1 fT²/cm²/Hz
        CHECK(application.run("tool.span").has_value());
        frame.update(now_ms());
        CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "span"}, {"params", JSONObject{{"t0", 42.0}, {"t1", 47.0}, {"action", "spectrum"}}}}).has_value());
        frame.update(now_ms());
        CHECK(tile_shown(frame.inspect(), "spectrum") && frame.workspace().layout().focused_tile() == "raw");
        const BrowseAnalysis& analysis = window.analysis();
        CHECK(analysis.psd().rows() == 203 && analysis.frequencies().size() == 1025 && std::abs(analysis.frequencies()(1) - 0.2932690382003784) < 1e-9);
        if (analysis.psd().rows() == 203 && analysis.frequencies().size() == 1025) {
            const auto bin = static_cast<Eigen::Index>(34);
            CHECK(std::abs(analysis.frequencies()(bin) - 9.971147298812866) < 1e-6);
            const auto row = std::ranges::find(analysis.psd_channels(), std::string("MEG 0113")) - analysis.psd_channels().begin();
            CHECK(std::abs(10.0 * std::log10(analysis.psd()(row, bin) * 1e26) - 19.854336267664177) < 0.01);
            CHECK(std::abs(10.0 * std::log10(analysis.psd().col(bin).mean() * 1e26) - 20.846539521070735) < 0.01);
        }
        shoot(application, frame, "mne_browse_tool_spectrum");

        // The span as a file of its own: raw.crop(42, 47) keeps 3004 samples from 51026 on
        const TemporaryDirectory spanDir;
        const std::filesystem::path cropped = spanDir.path() / "span_raw.fif";
        CHECK(application.run("browse.raw.save", JSONObject{{"file", utf8_from_path(cropped)}, {"tmin", 42.0}, {"tmax", 47.0}}).has_value());
        {
            BrowseSession reread;
            CHECK(reread.open(cropped).has_value() && reread.first_sample() == 51026 && reread.samples() == 3004);
        }

        // Probe: the topography of the magnetometers at a time, at the positions of mne.viz.plot_topomap (sphere fitted
        // to the head shape: radius 0.0911773 m; MEG 0111 at (-0.16016642, 0.06038181), MEG 0331 at (-0.0512135,
        // 0.06053638) in device x/y)
        CHECK(application.run("tool.probe").has_value());
        frame.update(now_ms());
        CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "probe"}, {"params", JSONObject{{"t", 44.1}, {"channel", "MEG 0111"}, {"topomap", true}}}}).has_value());
        frame.update(now_ms());
        const BrowseTopomapSensors& sensors = analysis.topomap_sensors();
        CHECK(tile_shown(frame.inspect(), "topomap") && sensors.type == "mag" && sensors.sensors.size() == 102 && std::abs(sensors.radius - 0.0911773) < 1e-5);
        for (const auto& [name, x, y] : {std::tuple{"MEG 0111", -0.16016642, 0.06038181}, std::tuple{"MEG 0331", -0.0512135, 0.06053638}}) {
            const auto found = std::ranges::find(sensors.sensors, std::string(name), &SensorLayout::Sensor::name);
            CHECK(found != sensors.sensors.end() && std::abs(found->position.x - x) < 1e-5 && std::abs(found->position.y - y) < 1e-5);
        }
        // EEG 001 at (-0.03339353, 0.09498734) in head x/y about the sphere's centre
        const BrowseTopomapSensors eeg = browse_topomap_sensors(session.info(), "eeg");
        const auto first = std::ranges::find(eeg.sensors, std::string("EEG 001"), &SensorLayout::Sensor::name);
        CHECK(eeg.sensors.size() == 59 && first != eeg.sensors.end() && std::abs(first->position.x + 0.03339353) < 1e-5 && std::abs(first->position.y - 0.09498734) < 1e-5);
        shoot(application, frame, "mne_browse_tool_probe");

        // Annotate, mark bad and add an event with the tools, each one undoable step
        CHECK(application.run("tool.annotate").has_value());
        frame.update(now_ms());
        const std::size_t annotations = session.annotations().size();
        CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "annotate"}, {"params", JSONObject{{"t0", 43.0}, {"t1", 44.5}}}}).has_value());
        CHECK(session.annotations().size() == annotations + 1 && std::prev(session.annotations().end())->description == "BAD_blink");
        CHECK(application.run("edit.undo").has_value() && session.annotations().size() == annotations);
        const Eigen::Index events = session.events().rows();
        CHECK(application.run("tool.event").has_value());
        frame.update(now_ms());
        CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "event"}, {"params", JSONObject{{"t", 45.0}}}}).has_value() && session.events().rows() == events + 1);
        CHECK(application.run("edit.undo").has_value() && session.events().rows() == events);
        CHECK(application.run("tool.bad").has_value());
        frame.update(now_ms());
        CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "bad"}, {"params", JSONObject{{"channel", "MEG 0113"}}}}).has_value());
        CHECK(std::ranges::contains(session.bads(), std::string("MEG 0113")));
        CHECK(application.run("edit.undo").has_value() && !std::ranges::contains(session.bads(), std::string("MEG 0113")));
        CHECK(application.run("tool.navigate").has_value());
        frame.workspace().remove_tile("spectrum");
        frame.workspace().remove_tile("topomap");
    }

    section("view and channels");
    // The view follows its commands; scroll and pages
    CHECK(application.run("browse.view", JSONObject{{"start", 40.0}, {"duration", 5.0}}).has_value());
    frame.update(now_ms());
    CHECK(window.traces().client().first_visible_sample() == session.first_sample() + static_cast<int>(std::lround(40.0 * session.sfreq())));
    CHECK(window.chrome_command("step.channels") && commands.step() == "channels");
    CHECK(application.run("browse.bads.set", JSONObject{{"channel", "MEG 1332"}, {"bad", true}}).has_value());
    CHECK(application.run("browse.selection", JSONObject{{"name", "Left-temporal"}}).has_value());
    shoot(application, frame, "mne_browse_channels");
    CHECK(application.run("edit.undo").has_value() && session.bads().size() == 2);
    CHECK(application.run("browse.selection", JSONObject{{"name", "All"}}).has_value() && session.view().selection == "All");

    section("analysis job");
    const auto processing = application.start("browse.covariance.raw");
    CHECK(processing && frame.inspect()["state"]["analysis"]["job"].to_std_string() == *processing);
    CHECK(window.chrome_command("status.analysis"));
    CHECK(frame.inspect()["state"]["analysis"]["cancelling"].to_bool());
    CHECK(pump(frame, [&] { return frame.inspect()["state"]["analysis"]["job"].to_std_string().empty(); }, 60s));
    CHECK(processing && application.job(*processing) && application.job(*processing)->state == JobState::Cancelled);
    CHECK(!session.covariance());

    section("filter");
    // The filter and its response
    CHECK(window.chrome_command("step.filter") && commands.step() == "filter");
    CHECK(application.run("browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{60.0}}, {"active", true}}).has_value());
    frame.update(now_ms());
    CHECK(tile_shown(frame.inspect(), "filter"));
    // The Filter step shows the traces and the filter's response only (D57)
    CHECK(frame.workspace().layout().tiles() == (std::vector<std::string>{"raw", "filter"}) && frame.workspace().is_hidden("averages"));
    shoot(application, frame, "mne_browse_filter");
    shoot(application, frame, "mne_browse_filter_response", "filter", 900, 500);

    // A narrow edge asks before it designs or changes anything. Dismissing it restores the edited field.
    const RawFilter previousFilter = session.filter();
    auto* filterPanel = frame.shell().side_panel_client();
    CHECK(filterPanel && filterPanel->settings_form() && filterPanel->settings_form()->set_value("filter.highpass", 0.01));
    frame.update(now_ms());
    CHECK(frame.inspect()["dialog"]["id"].to_std_string() == "browse.long_filter" && session.filter() == previousFilter);
    frame.trigger("dialog.cancel.browse.long_filter");
    frame.update(now_ms());
    CHECK(frame.inspect()["dialog"].is_null() && session.filter() == previousFilter);
    filterPanel = frame.shell().side_panel_client();
    CHECK(filterPanel && filterPanel->settings_form() && filterPanel->settings_form()->get<double>("filter.highpass") == previousFilter.highpass);

    section("events");
    // Events and annotations
    CHECK(window.chrome_command("step.events") && commands.step() == "events");
    CHECK(application.run("browse.annotations.add", JSONObject{{"onset", 42.0}, {"duration", 1.0}, {"description", "BAD_blink"}}).has_value());
    shoot(application, frame, "mne_browse_events");

    section("ssp");
    // SSP: the projectors of the file and the EEG reference
    CHECK(window.chrome_command("step.ssp") && commands.step() == "ssp");
    CHECK(window.chrome_command("health.ssp"));
    shoot(application, frame, "mne_browse_ssp");

    section("averaging preferences and condition editor");
    CHECK(application.run("browse.average.parameters", JSONObject{{"baseline_min", -0.12}, {"flat_eog", 30.0}}).has_value());
    frame.trigger("browse.average.parameters");
    frame.update(now_ms());
    CHECK(commands.step() == "average" && frame.shell().side_panel_shown());
    const auto editor = [&frame]() -> SettingsForm* {
        auto* panel = frame.shell().side_panel_client();
        return panel ? panel->settings_form() : nullptr;
    };
    if (SettingsForm* form = editor()) {
        CHECK(form->get<double>("average.baseline_min") == -0.12 && std::abs(form->get<double>("average.flat_eog") - 30.0) < 1e-10);
        CHECK(form->get<bool>("condition.1.on") && !form->get<bool>("condition.32.on"));
        CHECK(form->get<std::string>("condition.32.name") == "buttonpress");
        CHECK(form->set_value("average.tmax", 0.4));
        frame.update(now_ms());
        CHECK(session.epoch_parameters().tmax == 0.4 && session.epoch_parameters().baseline_min == -0.12 && session.epoch_parameters().flat.contains("eog"));
        for (const char* key : {"condition.1.name", "condition.2.name"}) {
            CHECK(editor() && editor()->set_value(key, std::string("auditory")));
            frame.update(now_ms());
        }
        const auto conditions = session.conditions();
        CHECK((conditions.size() == 3 && conditions.front().name == "auditory" && conditions.front().event_ids == std::vector<int>{1, 2}));
        CHECK(window.chrome_command("step.covariance"));
        CHECK(editor() && editor()->field("covariance.choose"));
        if (SettingsForm* covarianceForm = editor()) {
            covarianceForm->trigger("covariance.choose");
            frame.update(now_ms());
            CHECK(commands.step() == "average" && editor() && editor()->get<std::string>("condition.2.name") == "auditory");
        }
    } else {
        CHECK(false);
    }
    CHECK(application.run("browse.average.conditions", JSONObject{{"defaults", true}}).has_value());
    CHECK(application.run("browse.average.parameters", JSONObject{{"baseline_min", nullptr}, {"flat_eog", 0.0}, {"tmax", 0.5}}).has_value());

    section("averages");
    // Averages of the four conditions, as a butterfly plot and on the helmet. The person closed the inspector before:
    // it stays closed when the averages arrive, its toggle marked with a dot until it is opened again
    CHECK(window.chrome_command("step.average") && commands.step() == "average");
    frame.trigger("panel.inspector");
    CHECK(!frame.shell().inspector_shown() && frame.shell().inspector_closed());
    // Rows changing are not new content
    CHECK(application.run("browse.bads.set", JSONObject{{"channel", "MEG 0111"}, {"bad", true}}).has_value());
    CHECK(!frame.shell().inspector_shown() && !frame.shell().inspector_has_unseen_content());
    CHECK(application.run("edit.undo").has_value() && session.bads().size() == 2);
    CHECK(application.run("browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}, JSONObject{{"name", "auditory/right"}, {"id", 2}}, JSONObject{{"name", "visual/left"}, {"id", 3}}, JSONObject{{"name", "visual/right"}, {"id", 4}}}}})
              .has_value());
    frame.update(now_ms());
    CHECK(!frame.shell().inspector_shown() && frame.shell().inspector_has_unseen_content());
    shoot(application, frame, "mne_browse_inspector_closed");
    frame.trigger("panel.inspector");
    CHECK(frame.shell().inspector_shown() && !frame.shell().inspector_has_unseen_content());
    CHECK(tile_shown(frame.inspect(), "averages"));
    CHECK(frame.workspace().layout().tiles() == (std::vector<std::string>{"raw", "averages"}) && frame.workspace().layout().focused_tile() == "averages");
    // A tile the person hides stays hidden in the step, after another step and back; Reset shows it again
    CHECK(application.run("ui.tiles.hide", JSONObject{{"tile", "raw"}}).has_value() && frame.workspace().is_hidden("raw"));
    CHECK(window.chrome_command("step.filter") && !frame.workspace().is_hidden("raw"));
    CHECK(window.chrome_command("step.average") && frame.workspace().is_hidden("raw") && !frame.workspace().is_hidden("averages"));
    CHECK(application.run("ui.layout.reset").has_value() && !frame.workspace().is_hidden("raw"));
    // Refused parameters change nothing, not the tiles either
    {
        const JSONValue before = frame.inspect();
        const std::vector<std::string> shownBefore = frame.workspace().layout().tiles();
        CHECK(!application.run("browse.average.parameters", JSONObject{{"tmin", 0.5}, {"tmax", -0.2}}).has_value());
        frame.update(now_ms());
        const JSONValue after = frame.inspect();
        CHECK(after["tiles"] == before["tiles"] && after["focused"] == before["focused"] && after["state"]["tiles"] == before["state"]["tiles"]);
        CHECK(frame.workspace().layout().tiles() == shownBefore && commands.step() == "average");
    }
    // Averaging shows the averages, also after the person hid their tile (mne-browse/live-journey)
    CHECK(application.run("ui.tiles.hide", JSONObject{{"tile", "averages"}}).has_value() && frame.workspace().is_hidden("averages"));
    CHECK(application.run("browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}, JSONObject{{"name", "auditory/right"}, {"id", 2}}, JSONObject{{"name", "visual/left"}, {"id", 3}}, JSONObject{{"name", "visual/right"}, {"id", 4}}}}})
              .has_value());
    frame.update(now_ms());
    CHECK(!frame.workspace().is_hidden("averages") && tile_shown(frame.inspect(), "averages") && frame.workspace().layout().focused_tile() == "averages");
    // The averages undock into a window of their own and dock back when it closes (T18.12)
    {
        mne::test::FakeWindowHost host;
        const mne::test::HostConnection connection(frame.window_layout(), host);
        const CommandOutcome undocked = application.run("ui.tiles.undock", JSONObject{{"tile", "averages"}});
        CHECK(undocked && (*undocked)["undocked"].to_bool() && host.windows.size() == 1 && !frame.workspace().layout().contains("averages"));
        CHECK(frame.workspace().layout().tiles() == std::vector<std::string>{"raw"});
        const std::optional<Image> undockedShot = frame.screenshot("averages", 900, 600);
        CHECK(undockedShot && has_content(*undockedShot, 0.01));
        // The view stays live: what the session shows reaches the window
        CHECK(application.run("browse.average.show", JSONObject{{"type", "mag"}, {"layout", "butterfly"}, {"condition", "visual/left"}}).has_value());
        frame.update(now_ms());
        const std::optional<Image> changedShot = frame.screenshot("averages", 900, 600);
        CHECK(changedShot && undockedShot && changedShot->rgba != undockedShot->rgba);
        host.user_closes(host.detached_tile_window("averages"));
        host.run_posted();
        CHECK(frame.workspace().layout().contains("averages") && host.windows.empty());
        // Maximise works on the docked tile again
        CHECK(application.run("view.maximise", JSONObject{{"tile", "averages"}}).has_value() && frame.workspace().layout().maximised() == "averages");
        CHECK(application.run("view.maximise", JSONObject{{"tile", "averages"}}).has_value() && frame.workspace().layout().maximised().empty());
    }
    shoot(application, frame, "mne_browse_average");
    shoot(application, frame, "mne_browse_average_butterfly", "averages", 900, 600);
    for (const char* type : {"mag", "eeg"}) {
        CHECK(application.run("browse.average.show", JSONObject{{"type", type}, {"layout", "butterfly"}, {"condition", "visual/left"}}).has_value());
        frame.update(now_ms());
        shoot(application, frame, std::string("mne_browse_average_") + type, "averages", 900, 600);
    }
    CHECK(application.run("browse.average.show", JSONObject{{"type", "grad"}, {"layout", "topography"}}).has_value());
    frame.update(now_ms());
    CHECK(frame.inspect()["state"]["view"]["evoked_layout"].to_std_string() == "topography");
    shoot(application, frame, "mne_browse_average_topography", "averages", 1000, 800);

    section("covariance");
    // The noise covariance
    CHECK(window.chrome_command("step.covariance") && commands.step() == "covariance");
    // Computing it shows the covariance, also after the person hid its tile
    CHECK(application.run("ui.tiles.hide", JSONObject{{"tile", "covariance"}}).has_value() && frame.workspace().is_hidden("covariance"));
    CHECK(editor() && editor()->field("covariance.epochs"));
    if (auto* panel = editor()) {
        panel->trigger("covariance.epochs");
    }
    frame.update(now_ms());
    CHECK(pump(frame, [&] { return session.covariance().has_value(); }, 240s));
    CHECK(tile_shown(frame.inspect(), "covariance") && !frame.workspace().is_hidden("covariance"));
    shoot(application, frame, "mne_browse_covariance");
    shoot(application, frame, "mne_browse_covariance_tile", "covariance", 900, 600);

    section("save and themes");
    // Save, the status bar chips, the dark theme
    CHECK(window.chrome_command("step.save") && commands.step() == "save");
    shoot(application, frame, "mne_browse_save");
    for (const char* chip : {"status.filter", "status.events", "status.ssp", "status.bads"}) {
        CHECK(window.chrome_command(chip));
    }
    CHECK(window.chrome_command("status.theme"));
    pump(frame, [] { return false; }, 200ms);
    CHECK(frame.theme().name == "Dark");
    CHECK(application.run("browse.step", JSONObject{{"step", "average"}}).has_value());
    shoot(application, frame, "mne_browse_average_dark");
    CHECK(application.run("browse.step", JSONObject{{"step", "data"}}).has_value());
    shoot(application, frame, "mne_browse_raw_dark");
    CHECK(window.chrome_command("status.theme"));

    section("confirmations");
    // Apply Bad Channels asks first, naming the file it changes; Cancel writes nothing
    frame.trigger("browse.bads.apply");
    frame.update(now_ms());
    JSONValue dialog = frame.inspect()["dialog"];
    CHECK(dialog["id"].to_std_string() == "browse.bads.apply" && dialog["title"].to_std_string().find("sample_audvis_raw.fif") != std::string::npos);
    CHECK(dialog["buttons"]["confirm"].to_std_string() == "Write into the file" && dialog["buttons"]["alternative"].to_std_string() == "Save As\xE2\x80\xA6");
    frame.trigger("dialog.cancel.browse.bads.apply");
    frame.update(now_ms());
    CHECK(frame.inspect()["dialog"].is_null());

    // Closing with work that is not saved asks first and names it; Save… shows the Save step and keeps the recording
    CHECK(!session.unsaved().empty());
    frame.trigger("browse.close");
    frame.update(now_ms());
    dialog = frame.inspect()["dialog"];
    CHECK(dialog["id"].to_std_string() == "browse.unsaved" && session.is_open());
    CHECK(dialog["details"].to_array(JSONArray()).size() == session.unsaved().size() && dialog["buttons"]["confirm"].to_std_string() == "Discard changes");
    frame.trigger("dialog.alternative.browse.unsaved");
    frame.update(now_ms());
    CHECK(session.is_open() && commands.step() == "save");
    // Quitting asks about the same work
    CHECK(!frame.request_close());
    dialog = frame.inspect()["dialog"];
    CHECK(dialog["id"].to_std_string() == "close" && dialog["details"].to_array(JSONArray()).size() >= session.unsaved().size());
    frame.trigger("dialog.cancel.close");

    // Closed after discarding: back to the welcome screen
    frame.trigger("browse.close");
    frame.update(now_ms());
    frame.trigger("dialog.confirm.browse.unsaved");
    frame.update(now_ms());
    CHECK(!frame.inspect()["state"]["open"].to_bool(true) && !tile_shown(frame.inspect(), "raw"));

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_browse_window: all checks passed\n");
    return 0;
}
