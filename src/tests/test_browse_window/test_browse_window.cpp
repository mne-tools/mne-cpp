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
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/views/trace_browser.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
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
    for (const char* panel : {"recording", "selections", "events", "projectors", "help"}) {
        CHECK(window.chrome_command(std::string("rail.") + panel));
        CHECK(frame.inspect()["state"]["side_panel"].to_std_string() == panel);
        CHECK(window.chrome_command(std::string("rail.") + panel));
    }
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

    // The rail: the tools in every step, and in a step with settings of its own an entry named after the step. No two
    // entries show the same panel; a click on an entry shows its panel, a click on the active one collapses it
    for (const BrowseStep& step : browse_steps()) {
        CHECK(application.run("browse.step", JSONObject{{"step", step.id}}).has_value());
        const std::vector<RailEntry> rail = frame.shell().rail_entries();
        const bool tool = step.id == "data" || step.id == "channels" || step.id == "events" || step.id == "ssp";
        const auto own = std::ranges::find(rail, std::string("step"), &RailEntry::id);
        CHECK((own == rail.end()) == tool);
        if (own != rail.end()) {
            CHECK(own->label == step.label && frame.shell().rail_active() == "step");
        } else {
            const std::map<std::string, std::string> tools{{"data", "recording"}, {"channels", "selections"}, {"events", "events"}, {"ssp", "projectors"}};
            CHECK(frame.shell().rail_active() == tools.at(step.id));
        }
        std::set<std::string> titles;
        for (const RailEntry& entry : rail) {
            const std::string before = frame.shell().side_panel_title();
            if (entry.id == frame.shell().rail_active()) {
                frame.trigger("rail." + entry.id);
                CHECK(frame.shell().side_collapsed() && !frame.shell().side_panel_shown());
                frame.trigger("rail." + entry.id);
                CHECK(!frame.shell().side_collapsed());
            } else {
                frame.trigger("rail." + entry.id);
                CHECK(frame.shell().rail_active() == entry.id && frame.shell().side_panel_title() != before && frame.shell().side_panel_shown());
            }
            titles.insert(frame.shell().side_panel_title());
        }
        CHECK(titles.size() == rail.size());
        if (titles.size() != rail.size()) {
            std::fprintf(stderr, "step %s: two rail entries show the same panel\n", step.id.c_str());
        }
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
    CHECK(application.run("browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{1, 2, 3, 4}}, {"tmax", 0.0}}).has_value());
    frame.update(now_ms());
    CHECK(tile_shown(frame.inspect(), "covariance"));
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
