//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The window of MNE Analyze without a toolkit: the welcome screen, the sample data through the welcome
 *           card, the views (brain, multimodal scene, MRI, evoked responses, raw data, File contents), the steps,
 *           the rail, the inspector's generated view controls, picks in the brain and the MRI, both themes and the
 *           screenshots of ui.screenshot. With MNE_CPP_FIGURE_DIR set the screenshots are written there.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_brain_scene.h>
#include <analyze_commands.h>
#include <analyze_session.h>
#include <analyze_views.h>
#include <analyze_window.h>

#include "../common/fake_window_host.h"
#include "../common/test_deadline.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>
#include <mne/fs/label.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/panels/figure_view.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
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

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/**
 * Updates the frame until @p done or the time is up: @p limit, or for a job or an estimate the deadline of the test's
 * time limit, which a slow runner (the coverage job) may need.
 */
bool pump(ApplicationFrame& frame, const std::function<bool()>& done, std::optional<std::chrono::milliseconds> limit = std::nullopt)
{
    const auto until = limit ? std::chrono::steady_clock::now() + *limit : mne::test::deadline();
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

/** @return The share of pixels in the warm colours (red to yellow) of the colour map "hot". */
double warm_share(const Image& image)
{
    std::size_t warm = 0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            warm += c.r > 180 && c.b < 90 && c.r > c.g + 40 ? 1 : 0;
        }
    }
    return static_cast<double>(warm) / std::max(1, image.width * image.height);
}

/** @return The centre of the warm pixels as a fraction of the image's width and height. */
std::pair<double, double> warm_centre(const Image& image)
{
    double sx = 0.0;
    double sy = 0.0;
    double n = 0.0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            if (c.r > 180 && c.b < 90 && c.r > c.g + 40) {
                sx += x;
                sy += y;
                n += 1.0;
            }
        }
    }
    return n > 0.0 ? std::pair{sx / n / image.width, sy / n / image.height} : std::pair{-1.0, -1.0};
}

/**
 * Where the brain tile draws the fiducials of the coregistration (D45): the centre of each marker's sphere against
 * its position in the MRI, and the pixel the camera projects the position to in a frame of the tile, with the
 * colour drawn there. Prints a row per fiducial; returns the largest offset of a drawn marker of any kind, m.
 */
double coreg_marker_placement(AnalyzeWindow& window, ApplicationFrame& frame, const std::string& label, int width, int height, std::vector<std::pair<std::string, Color>>& seen)
{
    AnalyzeBrainScene& brain = window.brain();
    const std::vector<BrainMarker>& markers = brain.coreg_markers();
    const std::optional<Image> image = frame.screenshot("brain", width, height, 1.0);
    double worst = markers.empty() ? 1.0 : 0.0;
    seen.clear();
    for (std::size_t i = 0; i < markers.size(); ++i) {
        const auto found = brain.view().surfaces().find(std::format("{}{}", markers[i].transparent ? "dig_static_t_" : "dig_static_", i));
        if (found == brain.view().surfaces().end() || !found->second) {
            worst = 1.0;
            continue;
        }
        Eigen::Vector3f low;
        Eigen::Vector3f high;
        found->second->boundingBox(low, high);
        const Eigen::Vector3f centre = (low + high) * 0.5f;
        worst = std::max(worst, static_cast<double>((centre - markers[i].position).norm()));
        // The fiducials: digitized ones are opaque 5 mm spheres, the MRI fiducials glass 8 mm spheres
        const bool digitized = !markers[i].transparent && markers[i].radius == 0.005f;
        const bool mri = markers[i].transparent && markers[i].radius == 0.008f;
        if (!digitized && !mri) {
            continue;
        }
        const std::optional<Point> at = brain.view().projectToPixel(markers[i].position, width, height);
        const std::optional<Point> drawnAt = brain.view().projectToPixel(centre, width, height);
        Color colour{};
        if (image && at && at->x >= 0 && at->y >= 0 && at->x < image->width && at->y < image->height) {
            colour = image->pixel(static_cast<int>(at->x), static_cast<int>(at->y));
        }
        const char* name = markers[i].color.r > markers[i].color.g && markers[i].color.r > markers[i].color.b ? "LPA" : (markers[i].color.g > markers[i].color.b ? "nasion" : "RPA");
        seen.emplace_back(std::format("{} {}", digitized ? "digitized" : "MRI", name), colour);
        std::printf("%s: %-9s %-6s MRI (%7.2f %7.2f %7.2f) mm, drawn (%7.2f %7.2f %7.2f) mm, pixel (%6.1f %6.1f), drawn at (%6.1f %6.1f), colour there %3d %3d %3d\n",
                    label.c_str(), digitized ? "digitized" : "MRI", name, 1000.0 * markers[i].position.x(), 1000.0 * markers[i].position.y(),
                    1000.0 * markers[i].position.z(), 1000.0 * centre.x(), 1000.0 * centre.y(), 1000.0 * centre.z(), at ? at->x : -1.0, at ? at->y : -1.0,
                    drawnAt ? drawnAt->x : -1.0, drawnAt ? drawnAt->y : -1.0, colour.r, colour.g, colour.b);
    }
    return worst;
}

/** Draws the window or a tile through ui.screenshot; into MNE_CPP_FIGURE_DIR if it is set. */
void shoot(Application& application, ApplicationFrame& frame, const std::string& name, const std::string& tile = {}, int width = 1600, int height = 1000)
{
    // Side panels and the inspector slide in: the shot shows where they come to rest
    pump(frame, [] { return false; }, 500ms);
    const std::optional<Image> image = frame.screenshot(tile, width, height, 1.0);
    CHECK(image && has_content(*image, 0.01));
    const char* dir = std::getenv("MNE_CPP_FIGURE_DIR");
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

SettingsForm* view_form(ApplicationFrame& frame)
{
    for (const InspectorSection& section : frame.shell().inspector_sections()) {
        if (section.id == "view" && section.client != nullptr) {
            if (auto* view = dynamic_cast<FormView*>(section.client)) {
                return &view->form();
            }
        }
    }
    return nullptr;
}

/** The cookbook in the side panel scrolls from its first step at the top to its last at the bottom, and no further. */
void check_cookbook_scroll()
{
    const FontTextMetrics metrics(FontLibrary::shared());
    AnalyzeSession session;
    AnalyzeCookbookFigure figure(session);
    FigureView view(figure);
    view.set_text_metrics(&metrics);
    // It lays itself out to the panel: the wheel scrolls it and does not zoom it (an empty gap opened above step 1)
    CHECK(!figure.zoomable());
    view.set_view_size(280.0, 400.0);
    static_cast<void>(view.draw());
    static_cast<void>(view.draw());
    const double content = figure.bounds().height;
    CHECK(content > 1000.0);
    WheelEvent down;
    down.x = 140.0;
    down.y = 200.0;
    down.angle_delta_y = -120.0;
    for (int i = 0; i < 200; ++i) {
        view.handle_wheel(down);
    }
    // At the end the last step's bottom is the view's bottom, at the top the first step's top is the view's top
    CHECK(std::abs(view.map_to_scene({0.0, 400.0}).y - content) < 0.5);
    CHECK(std::abs(view.zoom() - 1.0) < 1e-9);
    WheelEvent up = down;
    up.angle_delta_y = 120.0;
    for (int i = 0; i < 200; ++i) {
        view.handle_wheel(up);
    }
    CHECK(std::abs(view.map_to_scene({0.0, 0.0}).y) < 0.5);
    // Wider, the text takes fewer lines: the content is shorter and the scroll stays within it
    for (int i = 0; i < 200; ++i) {
        view.handle_wheel(down);
    }
    view.set_view_size(700.0, 400.0);
    static_cast<void>(view.draw());
    static_cast<void>(view.draw());
    CHECK(figure.bounds().height < content);
    CHECK(view.map_to_scene({0.0, 400.0}).y <= figure.bounds().bottom() + 0.5);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    static_cast<void>(mne::test::started());
    const TemporaryDirectory dir("test_analyze_window");
    check_cookbook_scroll();
    Application application(analyze_application_description(), dir.path() / "settings");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, resource_path("data/MNE-sample-data"));
    CHECK(commands.errors().empty() && !commands.sample_data().empty());

    // The window outlives its frame, as in mne_analyze
    std::unique_ptr<AnalyzeWindow> owner;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    owner = std::make_unique<AnalyzeWindow>(frame, application, session);
    AnalyzeWindow& window = *owner;
    frame.start();
    frame.update(now_ms());

    // The brand mark is the application icon compiled into the program: its "An" and wave in the magenta of the icon
    const std::shared_ptr<const Image>& mark = frame.shell().brand_image();
    CHECK(mark && mark->width == static_cast<int>(2.0 * WorkbenchShell::brand_mark_size));
    int magenta = 0;
    for (int y = 0; mark && y < mark->height; ++y) {
        for (int x = 0; x < mark->width; ++x) {
            const Color c = mark->pixel(x, y);
            magenta += c.r > 170 && c.g < 90 && c.b > 60 && c.b < 160 ? 1 : 0;
        }
    }
    CHECK(magenta > 100);
    // The magenta accent of the MNE Analyze icon
    CHECK(frame.theme().name == "Light" && frame.theme().accent.r == 206 && frame.theme().accent.b == 88);

    // The welcome screen: no tiles, the steps of the cookbook
    JSONObject inspected = frame.inspect();
    CHECK(!inspected["state"]["tiles_shown"].to_bool(true) && inspected["tiles"].to_array().empty());
    CHECK(inspected["state"]["step"].to_string() == "data");
    shoot(application, frame, "mne_analyze_welcome");
    // At a device pixel ratio of 2 the brand mark takes its 60 pixels one to one
    {
        const std::optional<Image> sharp = frame.screenshot({}, 800, 500, 2.0);
        CHECK(sharp && sharp->width == 1600 && sharp->height == 1000);
        if (const char* figures = std::getenv("MNE_CPP_FIGURE_DIR"); figures != nullptr && *figures != '\0') {
            const std::string file = utf8_from_path(path_from_utf8(figures) / "mne_analyze_welcome_2x.png");
            CHECK(application.run("ui.screenshot", JSONObject{{"width", 800}, {"height", 500}, {"scale", 2.0}, {"file", file}}).has_value());
        }
    }
    // The cookbook and the files are tabs of the dock at the right
    CHECK(window.chrome_command("rail.cookbook"));
    frame.update(now_ms());
    CHECK(frame.shell().panel_shown("cookbook") && frame.shell().panel_client("cookbook") != nullptr);
    shoot(application, frame, "mne_analyze_cookbook");
    frame.trigger("dock.tab.files");
    frame.update(now_ms());
    CHECK(frame.shell().panel_shown("files") && !frame.shell().panel_shown("cookbook") && frame.shell().panel_client("files") != nullptr);
    frame.trigger("dock.tab.cookbook");
    CHECK(frame.shell().panel_shown("cookbook") && frame.shell().dock().group_of("files") == frame.shell().dock().group_of("cookbook"));
    CHECK(window.chrome_command("rail.help") && window.chrome_command("rail.help"));
    CHECK(!window.chrome_command("nothing.of.mine"));

    // The sample data through its card: the dSPM of the left auditory response at its peak, computed in the background
    // as a job while the window keeps updating, and shown at the update after it
    CHECK(window.chrome_command("welcome.preset.sample"));
    CHECK(session.estimate() == nullptr && application.jobs().back().command == "analyze.sample.open");
    CHECK(pump(frame, [&]() { return session.estimate() != nullptr; }));
    CHECK(session.estimate() != nullptr && session.step() == "results" && application.jobs().back().state == JobState::Done);
    // Drawn at once, the brain shows the estimate: a screenshot waits for the estimate that loads on its own thread
    const std::optional<Image> atOnce = frame.screenshot("brain", 800, 600, 1.0);
    std::printf("brain drawn at once: %.2f %% warm pixels\n", atOnce ? 100.0 * warm_share(*atOnce) : 0.0);
    CHECK(atOnce && warm_share(*atOnce) > 0.002 && window.brain().estimate_shown());
    CHECK(pump(frame, [&]() { return window.brain().estimate_shown(); }));
    frame.update(now_ms());
    inspected = frame.inspect();
    // The Results step shows the brain, the MRI, the responses and the multimodal scene; the others are hidden
    CHECK(inspected["state"]["tiles_shown"].to_bool() && inspected["tiles"].to_array().size() == 4);
    CHECK(frame.workspace().tile_ids().size() == 8 && frame.workspace().is_hidden("files") && frame.workspace().is_hidden("labels") && frame.workspace().is_hidden("dipoles"));
    CHECK(inspected["state"]["brain"]["estimate_shown"].to_bool());
    const JSONArray placed = inspected["state"]["brain"]["placed"].to_array();
    CHECK(std::ranges::any_of(placed, [](const JSONValue& v) { return v.to_string() == "sensors"; }));
    CHECK(inspected["state"]["brain"]["notes"].to_array().empty());
    CHECK(inspected["state"]["mri"]["loaded"].to_bool() && inspected["state"]["multimodal"]["slices"].to_integer() == 3);
    CHECK(inspected["state"]["evoked"]["channels"].to_integer() > 300);
    // The gradiometers drawn are those of MNE-Python's Evoked.plot(): the bad ones left out, the same values at 100 ms
    {
        std::ifstream in(ORACLE_FILE);
        const JSONDocument oracle = JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        const JSONValue want = oracle["evoked_grad"];
        const std::vector<std::string> drawn = window.evoked().drawn_channels();
        CHECK(static_cast<std::int64_t>(drawn.size()) == want["drawn"].to_integer());
        const JSONArray gradBads = want["grad_bads"].to_array(JSONArray());
        CHECK(!gradBads.empty());
        for (const JSONValue& bad : gradBads) {
            CHECK(std::ranges::find(drawn, bad.to_std_string()) == drawn.end());
        }
        double worst = 0.0;
        double largest = 0.0;
        const JSONObject values = want["values_100ms"].to_object(JSONObject());
        for (const auto& [name, value] : values) {
            const std::optional<double> got = window.evoked().value(name, want["time"].to_double());
            CHECK(got.has_value());
            worst = std::max(worst, std::abs(got.value_or(0.0) - value.to_double()));
            largest = std::max(largest, std::abs(value.to_double()));
        }
        std::printf("evoked: %zu gradiometers drawn (MNE-Python %lld), largest difference at 100 ms %.3g T/m of %.3g\n", drawn.size(),
                    static_cast<long long>(want["drawn"].to_integer()), worst, largest);
        CHECK(worst < 1e-6 * largest);
        // Nothing drawn exceeds the largest good gradiometer before the stimulus
        double baseline = 0.0;
        for (const std::string& name : drawn) {
            for (double t = -0.2; t < 0.0; t += 0.005) {
                baseline = std::max(baseline, std::abs(window.evoked().value(name, t).value_or(0.0)));
            }
        }
        CHECK(baseline <= want["largest_baseline"].to_double() * 1.001);
        CHECK(window.evoked().title().find("1 bad left out") != std::string::npos);
    }
    const JSONArray sections = inspected["state"]["inspector"].to_array();
    CHECK(std::ranges::any_of(sections, [](const JSONValue& v) { return v.to_string() == "view"; }));
    CHECK(std::ranges::any_of(sections, [](const JSONValue& v) { return v.to_string() == "estimate"; }));

    // The left lateral view shows the estimate in the colours of "hot" on the temporal lobe: below the middle of the
    // brain, behind the frontal pole (anterior is on the left of a left lateral view)
    const std::optional<Image> brain = frame.screenshot("brain", 800, 600, 1.0);
    CHECK(brain && warm_share(*brain) > 0.002);
    const auto [cx, cy] = brain ? warm_centre(*brain) : std::pair{-1.0, -1.0};
    std::printf("brain: %.2f %% warm pixels, centred at (%.2f, %.2f) of the tile\n", brain ? 100.0 * warm_share(*brain) : 0.0, cx, cy);
    CHECK(cx > 0.3 && cx < 0.75 && cy > 0.45);
    // The camera of that view is MNE-Python's (mne.viz.Brain(views="lateral", hemi="lh"), aligned with the subject's
    // Talairach transform): it looks from and up where the oracle generated with MNE-Python by make_coreg_oracle.py
    // says, so anterior lies straight to the left of the tile and superior straight up - the sample head is pitched by
    // about 23 degrees in the MRI, which a camera along the axes of the MRI shows as a rolled brain
    {
        std::ifstream in(COREG_ORACLE_FILE);
        const JSONDocument coreg = JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        const auto vector_of = [](const JSONValue& value) {
            const JSONArray a = value.to_array(JSONArray());
            return a.size() == 3 ? Eigen::Vector3f(static_cast<float>(a.at(0).to_double()), static_cast<float>(a.at(1).to_double()), static_cast<float>(a.at(2).to_double()))
                                 : Eigen::Vector3f::Zero();
        };
        const Eigen::Quaternionf lateral = analyze_view_rotation("lateral", "lh", session.subject().talairach_rotation);
        const float fromOff = (lateral * Eigen::Vector3f::UnitZ() - vector_of(coreg["talairach"]["lateral_lh_from"])).cwiseAbs().maxCoeff();
        const float upOff = (lateral * Eigen::Vector3f::UnitY() - vector_of(coreg["talairach"]["lateral_lh_up"])).cwiseAbs().maxCoeff();
        CHECK(fromOff < 1e-5f && upOff < 1e-5f);
        const Eigen::Matrix3f toMri = session.subject().talairach_rotation.transpose().cast<float>();
        const Eigen::Vector3f at = session.peak() ? Eigen::Vector3f(session.peak()->position.cast<float>()) : Eigen::Vector3f::Zero();
        const std::optional<Point> centre = window.brain().view().projectToPixel(at, 800, 600);
        const std::optional<Point> anterior = window.brain().view().projectToPixel(at + toMri * Eigen::Vector3f(0.0f, 0.03f, 0.0f), 800, 600);
        const std::optional<Point> superior = window.brain().view().projectToPixel(at + toMri * Eigen::Vector3f(0.0f, 0.0f, 0.03f), 800, 600);
        CHECK(centre && anterior && superior);
        if (centre && anterior && superior) {
            const double roll = std::atan2(anterior->y - centre->y, centre->x - anterior->x) * 180.0 / std::numbers::pi;
            const double lean = std::atan2(superior->x - centre->x, centre->y - superior->y) * 180.0 / std::numbers::pi;
            std::printf("left lateral view: from and up off MNE-Python's by %.1e and %.1e; anterior %.2f degrees off the left, superior %.2f degrees off the top\n",
                        fromOff, upOff, roll, lean);
            CHECK(anterior->x < centre->x && superior->y < centre->y && std::abs(roll) < 0.5 && std::abs(lean) < 0.5);
        }
    }
    shoot(application, frame, "mne_analyze_results");
    shoot(application, frame, "mne_analyze_brain", "brain", 900, 700);
    shoot(application, frame, "mne_analyze_mri", "mri", 900, 360);
    shoot(application, frame, "mne_analyze_evoked", "evoked", 900, 420);

    // The inspector's view controls, generated from the analyze.view.* commands, run them; they undo
    SettingsForm* form = view_form(frame);
    CHECK(form != nullptr);
    if (form != nullptr) {
        CHECK(form->get<std::string>("analyze.view.surface") == "inflated");
        form->set_value("analyze.view.surface", std::string("pial"));
        CHECK(session.view().surface == "pial");
        form->set_value("layer:annotation", true);
        CHECK(session.view().layers.at("annotation"));
        form->set_value("analyze.view.condition", std::string("1"));
        CHECK(session.view().condition == 1);
        form->set_value("analyze.view.time", 0.05);
        CHECK(std::abs(session.view().time - 0.05) < 1e-9);
    }
    CHECK(application.run("edit.undo").has_value() && application.run("edit.undo").has_value() && application.run("edit.undo").has_value());
    CHECK(!session.view().layers.at("annotation") && session.view().condition == 0);
    CHECK(application.run("edit.undo").has_value() && session.view().surface == "inflated");
    // The form follows commands from elsewhere
    CHECK(application.run("analyze.view.preset", JSONObject{{"preset", "dorsal"}}).has_value());
    form = view_form(frame);
    CHECK(form != nullptr && form->get<std::string>("analyze.view.preset") == "dorsal");
    shoot(application, frame, "mne_analyze_brain_dorsal", "brain", 800, 700);
    CHECK(application.run("analyze.view.layer", JSONObject{{"layer", "annotation"}, {"visible", true}}).has_value());
    CHECK(application.run("analyze.view.layer", JSONObject{{"layer", "estimate"}, {"visible", false}}).has_value());
    CHECK(application.run("analyze.view.surface", JSONObject{{"surface", "pial"}}).has_value());
    CHECK(application.run("analyze.view.preset", JSONObject{{"preset", "lateral"}}).has_value());
    shoot(application, frame, "mne_analyze_brain_aparc", "brain", 800, 700);
    for (int i = 0; i < 5; ++i) {
        CHECK(application.run("edit.undo").has_value());
    }
    CHECK(session.view().preset == "lateral" && session.view().layers.at("estimate"));

    // A click in the MRI moves the crosshair into the left hemisphere; undone it returns
    const std::array<Rect, 3> rects = window.mri().plane_rects();
    CHECK(rects[0].width > 0.0);
    CHECK(window.mri().press(Point{rects[0].x + rects[0].width * 0.25, rects[0].y + rects[0].height * 0.5}, Modifier{}));
    std::printf("MRI click: rect (%.0f, %.0f, %.0f, %.0f), crosshair (%.4f, %.4f, %.4f)\n", rects[0].x, rects[0].y, rects[0].width, rects[0].height, session.view().crosshair[0],
                session.view().crosshair[1], session.view().crosshair[2]);
    CHECK(session.view().crosshair[0] < -0.05);
    CHECK(application.run("edit.undo").has_value() && session.view().crosshair[0] > -0.05);
    // A pick of the peak vertex names its label in the inspector
    const std::optional<AnalyzePeak> peak = session.peak();
    CHECK(peak && application.run("analyze.pick", JSONObject{{"hemisphere", "lh"}, {"vertex", peak->vertex}}).has_value());
    CHECK(std::ranges::any_of(frame.inspect()["state"]["inspector"].to_array(), [](const JSONValue& v) { return v.to_string() == "pick"; }));
    pump(frame, [] { return false; }, 1s);
    shoot(application, frame, "mne_analyze_multimodal", "inspect", 900, 700);
    shoot(application, frame, "mne_analyze_mri_pick", "mri", 900, 360);

    // The tools in the brain and the MRI, against MNE-Python 1.11 on the sample subject: vertex 1000 of lh.white lies at
    // MNI (-20.43, -97.03, 12.40) mm (mne.vertex_to_mni) and grows into a label of 517 vertices within 10 mm
    // (mne.grow_labels(surface="white")), whose file mne.read_label reads
    {
        const std::string before = session.view().surface;
        CHECK(application.run("analyze.view.surface", JSONObject{{"surface", "white"}}).has_value());
        frame.workspace().focus_tile("brain");
        CHECK(application.run("tool.probe").has_value());
        frame.update(now_ms());
        const CommandOutcome probed = application.run("ui.tool.apply", JSONObject{{"tool", "probe"}, {"params", JSONObject{{"hemisphere", "lh"}, {"vertex", 1000}}}});
        CHECK(probed.has_value());
        if (probed) {
            const JSONArray mni = (*probed)["mni_mm"].to_array(JSONArray());
            CHECK(mni.size() == 3 && std::abs(mni.at(0).to_double() + 20.43476825) < 0.01 && std::abs(mni.at(1).to_double() + 97.02972146) < 0.01 &&
                  std::abs(mni.at(2).to_double() - 12.40023267) < 0.01);
        }
        const JSONArray readout = application.run("ui.tool.readout")->to_object()["readout"].to_array();
        CHECK(std::ranges::any_of(readout, [](const JSONValue& v) { return v["label"].to_string() == "MNI"; }));
        // Measure: the distance of two points, sqrt(3^2 + 4^2 + 12^2) = 13 mm
        CHECK(application.run("tool.measure").has_value());
        frame.update(now_ms());
        const CommandOutcome measured = application.run("ui.tool.apply", JSONObject{{"tool", "measure"}, {"params", JSONObject{{"a", JSONArray{10.0, 20.0, 30.0}}, {"b", JSONArray{13.0, 24.0, 42.0}}}}});
        CHECK(measured && std::abs((*measured)["distance_mm"].to_double() - 13.0) < 1e-9);
        // Draw label: grown and written as MNE-Python writes it
        CHECK(application.run("tool.label").has_value());
        frame.update(now_ms());
        const std::filesystem::path labelFile = dir.path() / "roi";
        const CommandOutcome drawn = application.run("ui.tool.apply", JSONObject{{"tool", "label"}, {"params", JSONObject{{"hemisphere", "lh"}, {"vertex", 1000}, {"radius", 10.0}, {"file", utf8_from_path(labelFile)}}}});
        CHECK(drawn && (*drawn)["vertices"].to_integer() == 517 && (*drawn)["file"].to_std_string().ends_with("roi-lh.label"));
        Label reread;
        CHECK(Label::read(dir.path() / "roi-lh.label", reread) && reread.vertices.size() == 517 && reread.hemi == 0 && reread.name == "roi");
        shoot(application, frame, "mne_analyze_tool_label", {}, 1440, 900);
        // Opening labels changes the file list, not the cortex, its estimate or the MRI scene.
        const auto white = window.brain().view().surfaces().at("lh_white");
        const auto pialMesh = window.multimodal().view().surfaces().at("lh_pial");
        const std::string selected = session.selected_file();
        const auto opened = session.open_file(dir.path() / "roi-lh.label");
        CHECK(opened && window.brain().estimate_shown());
        if (opened) {
            CHECK(session.close_file(opened->front()));
            session.select_file(selected);
        }
        CHECK(window.brain().view().surfaces().at("lh_white") == white);
        CHECK(window.multimodal().view().surfaces().at("lh_pial") == pialMesh);
        // MNE-Python 1.13.2 apply_inverse, baseline (None, 0), SNR 3; position from sample's lh.white.
        const auto retained = session.peak();
        CHECK(retained && retained->hemisphere == 0 && retained->vertex == 70819 && std::abs(retained->time - 0.0998976066) < 1e-6 &&
              std::abs(retained->value - 33.16812118) < 1e-4 && (retained->position * 1000.0 - Eigen::Vector3d(-42.6623, -20.7327, 29.8729)).norm() < 0.01);
        frame.workspace().focus_tile("brain");
        // On the inflated surface two vertices are as far apart as on the pial one, where they lie in the head:
        // lh vertices 77873 and 62686 of lh.pial are 31.7675 mm apart (mne.read_surface)
        CHECK(application.run("analyze.view.surface", JSONObject{{"surface", "inflated"}}).has_value());
        CHECK(application.run("tool.measure").has_value());
        frame.update(now_ms());
        const CommandOutcome apart = application.run("ui.tool.apply", JSONObject{{"tool", "measure"}, {"params", JSONObject{{"a", JSONObject{{"hemisphere", "lh"}, {"vertex", 77873}}}, {"b", JSONObject{{"hemisphere", "lh"}, {"vertex", 62686}}}}}});
        CHECK(apart && std::abs((*apart)["distance_mm"].to_double() - 31.76753) < 1e-3);
        // A probe on the inflated surface reads the vertex on the pial one: lh vertex 77873 at MNI (-43.562, -25.056,
        // 10.152) mm, mne.transforms.apply_trans(mne.read_talxfm("sample"), pial position)
        CHECK(application.run("tool.probe").has_value());
        frame.update(now_ms());
        const CommandOutcome pial = application.run("ui.tool.apply", JSONObject{{"tool", "probe"}, {"params", JSONObject{{"hemisphere", "lh"}, {"vertex", 77873}}}});
        CHECK(pial.has_value());
        if (pial) {
            const JSONArray mni = (*pial)["mni_mm"].to_array(JSONArray());
            CHECK(mni.size() == 3 && std::abs(mni.at(0).to_double() + 43.5622801) < 0.01 && std::abs(mni.at(1).to_double() + 25.0558154) < 0.01 &&
                  std::abs(mni.at(2).to_double() - 10.1516677) < 0.01);
        }
        CHECK(application.run("tool.navigate").has_value());
        CHECK(application.run("analyze.view.surface", JSONObject{{"surface", before}}).has_value());
    }

    // The Anatomy step: its panel runs the source space and the BEM model as jobs, with their progress in the status bar
    CHECK(window.chrome_command("step.anatomy") && session.step() == "anatomy" && frame.inspect()["state"]["side_panel"].to_string() == "anatomy");
    // The rail is the tool palette; the step's panel opens from the stepper, whose current step hides and shows it
    CHECK(std::ranges::none_of(frame.shell().rail_entries(), [](const RailEntry& entry) { return entry.id == "step"; }) && !frame.shell().tools().empty());
    CHECK(frame.shell().panel_shown("step") && frame.shell().side_panel_shown());
    frame.trigger("step.anatomy");
    CHECK(frame.shell().side_collapsed());
    frame.trigger("step.anatomy");
    CHECK(!frame.shell().side_collapsed() && frame.shell().side_panel_shown());
    SettingsForm* anatomy = window.anatomy_form();
    CHECK(anatomy != nullptr && anatomy->field("analyze.anatomy.source_space|run") != nullptr && anatomy->field("analyze.anatomy.recon_all|run") != nullptr);
    CHECK(anatomy && !anatomy->is_enabled("analyze.anatomy.recon_all|run") && !anatomy->is_enabled("anatomy.cancel"));
    const auto job_ended = [&application]() {
        return !application.jobs().empty() && std::ranges::none_of(application.jobs(), [](const JobStatus& job) { return job.state == JobState::Running; });
    };
    if (anatomy != nullptr) {
        anatomy->set_value("analyze.anatomy.source_space|spacing", std::string("ico3"));
        anatomy->set_value("analyze.anatomy.source_space|file", utf8_from_path(dir.path() / "sample-ico-3-src.fif"));
        anatomy->trigger("analyze.anatomy.source_space|run");
        bool progress = false;
        CHECK(pump(frame, [&]() {
            progress = progress || frame.inspect()["state"]["job"]["state"].to_string() == "running";
            return job_ended();
        }));
        std::printf("source space job: status bar showed progress: %s\n", progress ? "yes" : "no");
        CHECK(session.latest(AnalyzeFileKind::SourceSpace) != nullptr && std::filesystem::exists(dir.path() / "sample-ico-3-src.fif"));
        CHECK(frame.inspect()["state"]["job"]["state"].to_string() == "done");
    }
    anatomy = window.anatomy_form();
    if (anatomy != nullptr) {
        anatomy->set_value("analyze.anatomy.bem_model|file", utf8_from_path(dir.path() / "sample-5120-5120-5120-bem.fif"));
        anatomy->trigger("analyze.anatomy.bem_model|run");
        // The jobs of the sample data (computed in the background), the source space and the BEM model
        CHECK(pump(frame, [&]() { return job_ended() && application.jobs().size() == 3; }));
        CHECK(window.anatomy_form() != nullptr && window.anatomy_form()->value("anatomy.job").has_value());
        // What was entered survives the panel's rebuild after a job
        CHECK(window.anatomy_form() != nullptr && window.anatomy_form()->get<std::string>("analyze.anatomy.source_space|spacing") == "ico3");
    }
    CHECK(application.run("analyze.view.crosshair", JSONObject{{"x", -42.7}, {"y", -20.7}, {"z", 29.9}}).has_value());
    frame.update(now_ms());
    // The BEM surfaces cut the three planes, the sources lie near them; the scalp around the inner skull
    CHECK(window.mri().contours().size() == 3 && std::ranges::all_of(window.mri().contours(), [](const auto& c) { return !c.segments[0].empty() && !c.segments[1].empty(); }));
    CHECK(!window.mri().sources()[0].empty() && !window.mri().sources()[2].empty());
    shoot(application, frame, "mne_analyze_step_anatomy");
    shoot(application, frame, "mne_analyze_anatomy_mri", "mri", 900, 360);
    shoot(application, frame, "mne_analyze_anatomy_brain", "brain", 900, 700);
    // The Alignment step: its panel loads the digitized points and fits them, the ICP as a job; while it picks a
    // fiducial a click in the MRI sets it instead of moving the crosshair
    CHECK(window.chrome_command("step.alignment") && session.step() == "alignment" && frame.inspect()["state"]["side_panel"].to_string() == "alignment");
    SettingsForm* alignment = window.alignment_form();
    CHECK(alignment != nullptr && alignment->field("analyze.coreg.digitization|run") != nullptr && !alignment->is_enabled("analyze.coreg.fit_icp|run"));
    if (alignment != nullptr) {
        alignment->set_value("analyze.coreg.digitization|file", utf8_from_path(resource_path("data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif")));
        alignment->trigger("analyze.coreg.digitization|run");
        CHECK(pump(frame, [&]() { return session.coregistration().active(); }));
    }
    alignment = window.alignment_form();
    CHECK(alignment != nullptr && alignment->is_enabled("analyze.coreg.fit_icp|run"));
    if (alignment != nullptr) {
        alignment->trigger("analyze.coreg.fit_fiducials|run");
        CHECK(pump(frame, [&]() { return session.coregistration().last_fit == "fiducials"; }));
        window.alignment_form()->trigger("analyze.coreg.fit_icp|run");
        CHECK(pump(frame, [&]() { return session.coregistration().last_fit == "icp" && job_ended(); }));
    }
    const AnalyzeCoregistration& coreg = session.coregistration();
    CHECK(coreg.active() && coreg.fit->distances().mean() < 0.003);
    const std::size_t points = static_cast<std::size_t>(coreg.fit->headShapeCount() + 3 + coreg.fit->eegHpiCount()[0] + coreg.fit->eegHpiCount()[1]);
    CHECK(window.brain().coreg_markers().size() == points + 3);
    CHECK(std::ranges::any_of(frame.inspect()["state"]["inspector"].to_array(), [](const JSONValue& v) { return v.to_string() == "coreg"; }));
    if (window.alignment_form() != nullptr) {
        window.alignment_form()->set_value("coreg.pick", std::string("nasion"));
    }
    CHECK(window.picking_fiducial() == "nasion");
    const std::array<double, 3> crosshair = session.view().crosshair;
    const std::array<Rect, 3> planes = window.mri().plane_rects();
    CHECK(window.mri().press(Point{planes[2].x + planes[2].width * 0.2, planes[2].y + planes[2].height * 0.4}, Modifier{}));
    frame.update(now_ms());
    CHECK(coreg.fiducials_source == "picked" && session.view().crosshair == crosshair);
    CHECK(application.run("edit.undo").has_value() && session.coregistration().fiducials_source == "estimated");
    if (window.alignment_form() != nullptr) {
        window.alignment_form()->set_value("coreg.pick", std::string());
    }
    CHECK(window.picking_fiducial().empty());
    shoot(application, frame, "mne_analyze_step_alignment");
    shoot(application, frame, "mne_analyze_alignment_brain", "brain", 900, 700);
    // The 3-D view draws every point where the MRI views put it (D45), after the fit and with the shipped transform:
    // each marker's sphere is centred on its MRI position, and the frame shows the fiducials' colours at the pixels
    // the camera projects them to (the MRI nasion's glass from the side, the digitized nasion from the front)
    {
        const auto colour_of = [](const std::vector<std::pair<std::string, Color>>& seen, const std::string& name) {
            const auto found = std::ranges::find(seen, name, &std::pair<std::string, Color>::first);
            return found == seen.end() ? Color{} : found->second;
        };
        const auto greenish = [](Color c, int margin) {
            return c.g > c.r + margin && c.g > c.b + margin;
        };
        std::vector<std::pair<std::string, Color>> seen;
        for (const char* preset : {"lateral", "rostral"}) {
            CHECK(application.run("analyze.view.preset", JSONObject{{"preset", preset}}).has_value());
            frame.update(now_ms());
            CHECK(coreg_marker_placement(window, frame, std::format("fit {}", preset), 900, 700, seen) < 1e-4);
            CHECK(seen.size() == 6);
            if (std::string_view(preset) == "lateral") {
                CHECK(greenish(colour_of(seen, "MRI nasion"), 10));
            }
            shoot(application, frame, std::format("mne_analyze_alignment_fit_{}", preset), "brain", 900, 700);
        }
        CHECK(window.brain().view().legend().size() >= 6);
        CHECK(application.run("analyze.coreg.trans", JSONObject{{"file", utf8_from_path(resource_path("data/MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif"))}}).has_value());
        for (const char* preset : {"lateral", "rostral"}) {
            CHECK(application.run("analyze.view.preset", JSONObject{{"preset", preset}}).has_value());
            frame.update(now_ms());
            CHECK(coreg_marker_placement(window, frame, std::format("shipped {}", preset), 900, 700, seen) < 1e-4);
            if (std::string_view(preset) == "rostral") {
                CHECK(greenish(colour_of(seen, "digitized nasion"), 40));
            }
            shoot(application, frame, std::format("mne_analyze_alignment_shipped_{}", preset), "brain", 900, 700);
        }
    }

    // The steps of A4 and A5 have their panels, generated from their commands
    for (const char* step : {"forward", "covariance", "inverse", "labels", "morph", "dipoles", "movie"}) {
        CHECK(window.chrome_command(std::format("step.{}", step)) && frame.inspect()["state"]["side_panel"].to_string() == std::format("cookbook.{}", step));
        CHECK(window.cookbook_form() != nullptr && window.cookbook_form()->field("cookbook.job") != nullptr);
    }
    CHECK(window.cookbook_form() != nullptr && window.cookbook_form()->field("analyze.movie.export|run") != nullptr);
    CHECK(window.chrome_command("step.inverse") && window.cookbook_form() != nullptr && window.cookbook_form()->field("analyze.inverse.make|run") != nullptr &&
          window.cookbook_form()->field("analyze.results.apply_inverse|run") != nullptr);
    // Its Apply button computes in the background: the button is busy and the job shows while the window updates, the
    // estimate comes at a later update and is undone like any other
    if (SettingsForm* inverse = window.cookbook_form(); inverse != nullptr && session.estimate() != nullptr) {
        const std::string methodBefore = session.estimate()->method;
        inverse->set_value("analyze.results.apply_inverse|method", std::string("sLORETA"));
        inverse->trigger("analyze.results.apply_inverse|run");
        frame.update(now_ms());
        CHECK(window.cookbook_form() != nullptr && !window.cookbook_form()->is_enabled("analyze.results.apply_inverse|run") &&
              window.cookbook_form()->field("analyze.results.apply_inverse|run")->label == "Running\xE2\x80\xA6");
        CHECK(application.jobs().back().command == "analyze.results.apply_inverse" && application.jobs().back().state == JobState::Running);
        CHECK(session.estimate()->method == methodBefore);
        CHECK(pump(frame, [&]() { return session.estimate() != nullptr && session.estimate()->method == "sLORETA"; }));
        CHECK(application.jobs().back().state == JobState::Done && application.history().undo_label() == "Compute source estimate");
        CHECK(application.run("edit.undo").has_value() && session.estimate()->method == methodBefore);
        CHECK(window.chrome_command("step.inverse"));
    }
    // The labels of the estimate shown in the labels tile, from the panel's button; undone
    CHECK(application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"pick_ori", "normal"}}).has_value());
    CHECK(window.chrome_command("step.labels") && window.cookbook_form() != nullptr);
    if (window.cookbook_form() != nullptr) {
        window.cookbook_form()->trigger("analyze.labels.time_courses|run");
        CHECK(pump(frame, [&]() { return session.label_courses() != nullptr; }));
    }
    CHECK(window.labels().lines().size() == 3);
    frame.update(now_ms());
    // The Labels step shows the estimate on the cortex and the label time courses, not the head, the points and the
    // helmet of the Alignment, whose coregistration is still active (D57)
    CHECK(frame.workspace().layout().tiles() == (std::vector<std::string>{"brain", "labels"}));
    // The estimate loads on its own thread, which takes longer than the label time courses on a slow (sanitized) build
    CHECK(pump(frame, [&]() { return window.brain().estimate_shown(); }));
    CHECK(session.coregistration().active() && window.brain().estimate_shown() && window.brain().view().legend().empty());
    // The inspector is titled by what it shows, never like the step's panel
    CHECK(frame.shell().side_panel_title() == "Labels" && frame.shell().inspector_title() != "Labels");
    // The panel shows the step's own last job, not the fit of the Alignment
    CHECK(window.cookbook_form() != nullptr && window.cookbook_form()->get<std::string>("cookbook.job") == "Idle");
    // A tile the person hides stays hidden after another step and back
    CHECK(application.run("ui.tiles.hide", JSONObject{{"tile", "brain"}}).has_value() && frame.workspace().is_hidden("brain"));
    CHECK(window.chrome_command("step.alignment") && !frame.workspace().is_hidden("brain") && !window.brain().view().legend().empty());
    CHECK(window.chrome_command("step.labels") && frame.workspace().is_hidden("brain") && !frame.workspace().is_hidden("labels"));
    const JSONObject listed = application.run("ui.tiles.list")->to_object();
    CHECK(listed["step"].to_string() == "labels" && listed["changed"].to_bool());
    CHECK(application.run("ui.layout.reset").has_value() && !frame.workspace().is_hidden("brain"));
    // The layout's changes are undone like every other: the reset, then the hiding
    CHECK(application.history().undo_label() == "Reset the layout");
    CHECK(application.run("edit.undo").has_value() && frame.workspace().is_hidden("brain"));
    CHECK(application.run("edit.undo").has_value() && !frame.workspace().is_hidden("brain"));
    shoot(application, frame, "mne_analyze_step_labels");
    shoot(application, frame, "mne_analyze_labels", "labels", 900, 520);
    // The brain undocks into a window of its own, e.g. on a second screen (T18.12): the same view with the estimate,
    // the tile's title bar in the window's theme; closing the window docks it where it was
    CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "brain"}}).error().code == "no_window_support");
    {
        test::FakeWindowHost host;
        const mne::test::HostConnection connection(frame.window_layout(), host);
        const CommandOutcome undocked = application.run("ui.tiles.undock", JSONObject{{"tile", "brain"}});
        CHECK(undocked && (*undocked)["undocked"].to_bool() && host.windows.size() == 1);
        CHECK(frame.workspace().layout().tiles() == std::vector<std::string>{"labels"});
        CHECK(host.windows.begin()->second.client == frame.workspace().detached_view("brain") && window.brain().estimate_shown());
        CHECK(application.run("view.maximise", JSONObject{{"tile", "brain"}}).error().code == "undocked");
        const std::optional<Image> light = frame.screenshot("brain", 900, 700);
        CHECK(light && has_content(*light));
        shoot(application, frame, "mne_analyze_undocked_brain", "brain", 900, 700);
        // The window follows the theme
        frame.set_dark(true);
        const std::optional<Image> dark = frame.screenshot("brain", 900, 700);
        CHECK(light && dark && light->pixel(6, 6) != dark->pixel(6, 6));
        frame.set_dark(false);
        const JSONObject layout = application.run("ui.inspect")->to_object()["layout"].to_object();
        CHECK(std::ranges::any_of(layout["tiles"].to_array(), [](const JSONValue& t) { return t["id"].to_string() == "brain" && t["undocked"].to_bool() && t["window"].is_object(); }));
        host.user_closes(host.detached_tile_window("brain"));
        host.run_posted();
        CHECK(frame.workspace().layout().tiles() == (std::vector<std::string>{"brain", "labels"}) && host.windows.empty());
        CHECK(application.history().undo_label().starts_with("Dock "));
        // Undone twice: undocked again, then docked as before
        CHECK(application.run("edit.undo").has_value() && host.windows.size() == 1);
        CHECK(application.run("edit.undo").has_value() && host.windows.empty() && frame.workspace().layout().contains("brain"));
    }
    CHECK(application.run("edit.undo").has_value() && session.label_courses() == nullptr);
    // The Dipoles step (A5): its panel fits the dipoles of the left auditory N100 as a job, placed in the MRI by the
    // coregistration of the Alignment step; the step shows the brain, the MRI and the dipoles over time (D57)
    CHECK(window.chrome_command("step.dipoles") && window.cookbook_form() != nullptr && window.cookbook_form()->field("analyze.dipoles.fit|run") != nullptr);
    if (window.cookbook_form() != nullptr) {
        window.cookbook_form()->trigger("analyze.dipoles.fit|run");
        CHECK(pump(frame, [&]() { return session.dipoles() != nullptr; }));
    }
    frame.update(now_ms());
    CHECK(frame.workspace().layout().tiles() == (std::vector<std::string>{"brain", "mri", "dipoles"}));
    CHECK(window.dipole_courses().count() == 7 && session.dipoles() != nullptr && session.dipoles()->selected == session.dipoles()->best());
    CHECK(frame.inspect()["state"]["mri"]["dipoles"].to_integer() > 0 && frame.shell().side_panel_title() == "Dipoles");
    CHECK(std::ranges::any_of(frame.inspect()["state"]["brain"]["placed"].to_array(), [](const JSONValue& v) { return v.to_string() == "dipoles"; }));
    shoot(application, frame, "mne_analyze_step_dipoles");
    CHECK(application.run("edit.undo").has_value() && session.dipoles() == nullptr);
    CHECK(window.chrome_command("step.data") && session.step() == "data");
    // The files side panel lists the files; a click shows one in the File contents tile
    CHECK(window.chrome_command("rail.files") && frame.shell().panel_shown("files"));
    CHECK(window.chrome_command("file.f1") && session.selected_file() == "f1");
    frame.update(now_ms());
    CHECK(frame.inspect()["state"]["structure_nodes"].to_integer() > 10);
    shoot(application, frame, "mne_analyze_data");
    CHECK(window.chrome_command("rail.files"));

    // A raw file: its traces in the raw tile
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(resource_path("data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"))}}).has_value());
    const auto* rawTile = frame.workspace().tile("raw");
    const auto* browser = rawTile ? dynamic_cast<const TraceBrowserClient*>(rawTile->client) : nullptr;
    const auto* traces = browser ? browser->source() : nullptr;
    CHECK(traces && traces->channel_count() == 376 && traces->sample_count() == 0);
    frame.update(now_ms());
    CHECK(frame.inspect()["state"]["raw"].to_bool());
    shoot(application, frame, "mne_analyze_raw", "raw", 900, 600);
    // MNE-Python 1.13.2: raw.get_data() on the truncated recording, MEG 0113 minus its mean, STI 014 unchanged.
    if (traces) {
        CHECK(traces->first_sample() == 12900 && traces->sample_count() == 6007);
        CHECK(std::abs(traces->value_at(0, 14074) - 3.8841376183e-11) < 1e-17);
        CHECK(traces->value_at(312, 17324) == 32.0f);
    }

    // Comparing the input and a resampled branch must change both the inspector and the traces.
    const auto originalId = session.selected_file();
    frame.trigger("dock.tab.workspace");
    frame.update(now_ms());
    const auto workspace = [&frame]() -> SettingsForm* {
        auto* panel = dynamic_cast<FormView*>(frame.shell().panel_client("workspace"));
        return panel ? &panel->form() : nullptr;
    };
    CHECK(frame.shell().panel_shown("workspace") && workspace() && workspace()->field("analyze.preprocess.filter|run"));
    if (workspace()) {
        workspace()->set_value("workspace.operation", std::string("analyze.preprocess.resample"));
        frame.update(now_ms());
        CHECK(workspace() && workspace()->field("analyze.preprocess.resample|run"));
        workspace()->set_value("analyze.preprocess.resample|measurement", originalId);
        workspace()->set_value("analyze.preprocess.resample|sfreq", 100.0);
        workspace()->set_value("analyze.preprocess.resample|file", utf8_from_path(dir.path() / "preview_raw.fif"));
        frame.trigger("dock.tab.cookbook");
        frame.trigger("dock.tab.workspace");
        frame.update(now_ms());
        CHECK(session.selected_file() == originalId && workspace()->get<std::string>("analyze.preprocess.resample|measurement") == originalId);
        shoot(application, frame, "mne_analyze_workspace");
        workspace()->trigger("analyze.preprocess.resample|run");
    }
    CHECK(pump(frame, job_ended));
    const auto resampledId = session.selected_file();
    CHECK(resampledId != originalId);
    if (workspace()) {
        const auto recipe = dir.path() / "resample.json";
        const auto root = dir.path() / "study";
        const auto batch = dir.path() / "batch";
        const auto recording = root / "sub-01/meg/sub-01_task-test_meg.fif";
        std::filesystem::create_directories(recording.parent_path());
        CHECK(std::filesystem::copy_file(session.file(originalId)->content->path, recording));
        workspace()->set_value("workspace.section", std::string("Recipes"));
        frame.update(now_ms());
        workspace()->set_value("workspace.operation", std::string("analyze.recipe.save"));
        frame.update(now_ms());
        workspace()->set_value("analyze.recipe.save|result", resampledId);
        workspace()->set_value("analyze.recipe.save|file", utf8_from_path(recipe));
        workspace()->trigger("analyze.recipe.save|run");
        frame.update(now_ms());
        CHECK(std::filesystem::is_regular_file(recipe));
        workspace()->set_value("workspace.operation", std::string("analyze.recipe.apply"));
        frame.update(now_ms());
        workspace()->set_value("analyze.recipe.apply|recipe", utf8_from_path(recipe));
        workspace()->set_value("analyze.recipe.apply|measurement", originalId);
        workspace()->set_value("analyze.recipe.apply|file", utf8_from_path(dir.path() / "another_raw.fif"));
        shoot(application, frame, "mne_analyze_recipe");
        workspace()->trigger("analyze.recipe.apply|run");
        CHECK(pump(frame, [&] { return job_ended() && application.jobs().back().command == "analyze.recipe.apply"; }));
        CHECK(std::filesystem::is_regular_file(dir.path() / "another_raw.fif") && session.selected_file() != resampledId);
        CHECK(application.run("edit.undo").has_value() && session.selected_file() == resampledId);
        workspace()->set_value("workspace.section", std::string("Batch"));
        frame.update(now_ms());
        CHECK(workspace()->field("analyze.batch.run|run"));
        workspace()->set_value("analyze.batch.run|recipe", utf8_from_path(recipe));
        workspace()->set_value("analyze.batch.run|bids_root", utf8_from_path(root));
        workspace()->set_value("analyze.batch.run|directory", utf8_from_path(batch));
        workspace()->set_value("analyze.batch.run|subject", std::string("01"));
        workspace()->trigger("analyze.batch.run|run");
        CHECK(pump(frame, job_ended));
        CHECK(std::filesystem::is_regular_file(batch / "sub-01_task-test_meg/result_raw.fif"));
        CHECK(session.selected_file() == resampledId);
        shoot(application, frame, "mne_analyze_batch");
    }
    const auto check_preview = [&](const std::string& id, int first, int count, bool history) {
        CHECK(session.select_file(id));
        frame.update(now_ms());
        // A raw preview reads its samples lazily on the first rendered frame.
        shoot(application, frame, "mne_analyze_preview_" + id, "raw", 900, 600);
        const auto* tile = frame.workspace().tile("raw");
        const auto* preview = tile ? dynamic_cast<const TraceBrowserClient*>(tile->client) : nullptr;
        const auto* visible = preview ? preview->source() : nullptr;
        CHECK(visible && visible->first_sample() == first && visible->sample_count() == count);
        CHECK(std::ranges::any_of(frame.shell().inspector_sections(), [](const InspectorSection& section) { return section.id == "processing"; }) == history);
    };
    check_preview(resampledId, 4296, 2000, true);
    shoot(application, frame, "mne_analyze_processing");
    check_preview(originalId, 12900, 6007, false);
    check_preview(resampledId, 4296, 2000, true);
    CHECK(application.run("analyze.evoked.average", JSONObject{{"measurement", resampledId}, {"events", JSONArray{1, 2, 3, 4}}, {"file", utf8_from_path(dir.path() / "slow-ave.fif")}}).has_value());
    CHECK(pump(frame, job_ended));
    const auto slowId = session.selected_file();
    CHECK(window.chrome_command("rail.history") && frame.shell().panel_shown("history"));
    if (auto* history = window.history_form()) {
        CHECK(history->get<double>("step.1.sfreq") == 100.0 && history->get<bool>("step.1.enabled"));
        CHECK(history->field("step.2.run") == nullptr && history->get<std::string>("measurement").empty());
        history->set_value("measurement", originalId);
        history->set_value("step.1.sfreq", 200.0);
        history->set_value("file", utf8_from_path(dir.path() / "fast-ave.fif"));
        shoot(application, frame, "mne_analyze_history");
        history->trigger("step.1.run");
    } else {
        CHECK(false);
    }
    CHECK(pump(frame, job_ended));
    const auto fastId = session.selected_file();
    CHECK(fastId != slowId);
    // MNE-Python 1.13.2: resample, reopen single-precision FIFF, average events 1–4, MEG 0113 at 100 ms.
    const auto check_average = [&](const std::string& id, double period, double amplitude) {
        CHECK(session.select_file(id));
        frame.update(now_ms());
        const auto clock = session.timeline();
        CHECK(clock && clock->source == "evoked" && std::abs(clock->tstep - period) < 1e-7);
        const auto value = window.evoked().value("MEG 0113", 0.1);
        CHECK(value && std::abs(*value - amplitude) < 1e-17);
    };
    check_average(slowId, 0.01, 3.589550606e-13);
    check_average(fastId, 0.005, 9.985837293e-14);
    shoot(application, frame, "mne_analyze_evoked_branch");
    if (auto* history = window.history_form()) {
        auto cursor = session.view();
        cursor.time = 0.1;
        session.set_view(cursor);
        history->set_value("compare.reference", slowId);
        history->set_value("compare.channel", std::string("MEG 0113"));
        history->trigger("compare.show");
        frame.update(now_ms());
        const auto comparison = frame.inspect()["state"]["evoked"]["comparison"];
        CHECK(comparison["reference"].to_string() == slowId && comparison["result"].to_string() == fastId && comparison["unit"].to_string() == "T/m");
        CHECK(comparison["selected_sample"]["sample"].to_integer() == 60 && comparison["reference_sample"]["sample"].to_integer() == 30);
        CHECK(std::abs(comparison["selected_sample"]["value"].to_double() - 9.985837293e-14) < 1e-17);
        CHECK(std::abs(comparison["reference_sample"]["value"].to_double() - 3.589550606e-13) < 1e-17);
        CHECK(window.evoked().drawn_channels() == std::vector<std::string>{"MEG 0113"});
        shoot(application, frame, "mne_analyze_compare", "evoked", 900, 500);
        for (const auto& invalid : {JSONObject{{"result", slowId}, {"reference", fastId}, {"channel", "MEG 0113"}},
                                    JSONObject{{"result", fastId}, {"reference", originalId}, {"channel", "MEG 0113"}},
                                    JSONObject{{"result", fastId}, {"reference", slowId}, {"channel", "MEG 2443"}}}) {
            CHECK(!application.run("analyze.history.compare", invalid));
            CHECK(window.evoked().comparison() == comparison.to_object());
        }
        CHECK(application.run("analyze.history.compare", JSONObject{{"result", fastId}, {"reference", slowId}, {"channel", "EEG 001"}}).has_value());
        CHECK(window.evoked().drawn_channels() == std::vector<std::string>{"EEG 001"});
        CHECK(window.evoked().comparison()["unit"].to_string() == "V");
        history->trigger("compare.clear");
        frame.update(now_ms());
        CHECK(window.evoked().comparison().empty() && window.evoked().drawn_channels().size() == 203);
        history->trigger("compare.show");
        frame.update(now_ms());
        CHECK(!window.evoked().comparison().empty());
        CHECK(history->get<double>("step.1.sfreq") == 200.0 && history->get<std::string>("file").empty());
        history->set_value("measurement", originalId);
        history->set_value("step.1.enabled", false);
        history->set_value("file", utf8_from_path(dir.path() / "native-ave.fif"));
        history->trigger("step.1.run");
    } else {
        CHECK(false);
    }
    CHECK(pump(frame, job_ended));
    const auto nativeId = session.selected_file();
    CHECK(nativeId != fastId && window.evoked().comparison().empty());
    check_average(nativeId, 1.0 / 300.3074951171875, -5.381006569e-14);
    shoot(application, frame, "mne_analyze_evoked_bypass");
    CHECK(application.run("edit.undo").has_value() && session.selected_file() == fastId);
    CHECK(application.run("edit.redo").has_value() && session.selected_file() == nativeId);
    check_average(nativeId, 1.0 / 300.3074951171875, -5.381006569e-14);
    CHECK(application.run("edit.undo").has_value() && session.selected_file() == fastId);
    CHECK(application.run("edit.undo").has_value() && session.selected_file() == slowId);
    CHECK(application.run("edit.undo").has_value() && session.selected_file() == resampledId);
    CHECK(application.run("edit.undo").has_value());

    frame.trigger("dock.tab.workspace");
    frame.update(now_ms());
    if (workspace()) {
        workspace()->set_value("workspace.section", std::string("Decoding"));
        frame.update(now_ms());
        const std::string speech = "analyze.decode.speech_envelope";
        workspace()->set_value("workspace.operation", speech);
        frame.update(now_ms());
        workspace()->set_value(speech + "|file", std::string(DECODING_DIR "/speech-envelope.json"));
        workspace()->set_value(speech + "|first_lag", -1);
        workspace()->set_value(speech + "|last_lag", 1);
        workspace()->set_value(speech + "|warmup", 2);
        workspace()->set_value(speech + "|ridge", std::string("2e-12"));
        workspace()->trigger(speech + "|run");
        CHECK(pump(frame, [&] { return job_ended() && application.jobs().back().command == speech; }));
        CHECK(application.jobs().back().state == JobState::Done);
        CHECK(workspace()->get<std::string>("workspace.score").contains("r(A) 0.357"));
        shoot(application, frame, "mne_analyze_speech_envelope");
        std::ifstream input(DECODING_DIR "/speech-envelope.json");
        const auto fixture = JSONDocument::from_json(std::string(std::istreambuf_iterator<char>(input), {}));
        for (const auto& change : JSONObject{{"begin", 25810}, {"channels", JSONArray{"Pz", "Cz"}}, {"data", JSONArray{JSONArray{1, 2}, JSONArray{1}}}}) {
            auto block = fixture["held_out"].to_object();
            block.insert(change.key(), change.value());
            auto altered = fixture.object();
            altered.insert("held_out", block);
            const auto file = dir.path() / "invalid-speech.json";
            std::ofstream(file) << JSONDocument(altered).to_json();
            workspace()->set_value(speech + "|file", utf8_from_path(file));
            CHECK(!workspace()->get<std::string>("workspace.score").contains("r(A)"));
            workspace()->trigger(speech + "|run");
            CHECK(pump(frame, job_ended));
            CHECK(application.jobs().back().state == JobState::Failed && application.jobs().back().error == "invalid_params");
            CHECK(!workspace()->get<std::string>("workspace.score").contains("r(A)"));
        }
        const std::string retrieval = "analyze.decode.image_retrieval";
        workspace()->set_value("workspace.operation", retrieval);
        frame.update(now_ms());
        workspace()->set_value(retrieval + "|file", std::string(DECODING_DIR "/image-retrieval.json"));
        workspace()->set_value(retrieval + "|k", 5);
        workspace()->trigger(retrieval + "|run");
        CHECK(pump(frame, [&] { return job_ended() && application.jobs().back().command == retrieval; }));
        CHECK(application.jobs().back().state == JobState::Done);
        CHECK(workspace()->get<std::string>("workspace.score").contains("Top-5 87.5%"));
        shoot(application, frame, "mne_analyze_image_retrieval");
        std::ifstream imageInput(DECODING_DIR "/image-retrieval.json");
        auto overlap = JSONDocument::from_json(std::string(std::istreambuf_iterator<char>(imageInput), {})).object();
        overlap.insert("training_ids", JSONArray{0, 7, 4});
        const auto overlapFile = dir.path() / "overlap.json";
        std::ofstream(overlapFile) << JSONDocument(overlap).to_json();
        workspace()->set_value(retrieval + "|file", utf8_from_path(overlapFile));
        CHECK(!workspace()->get<std::string>("workspace.score").contains("Top-5"));
        workspace()->trigger(retrieval + "|run");
        CHECK(pump(frame, job_ended));
        CHECK(application.jobs().back().state == JobState::Failed && application.jobs().back().error == "invalid_params");
        CHECK(application.jobs().back().error_message.contains("image 4 also occurs in training"));
        const std::string ssvep = "analyze.decode.ssvep";
        workspace()->set_value("workspace.operation", ssvep);
        frame.update(now_ms());
        workspace()->set_value(ssvep + "|file", std::string(DECODING_DIR "/ssvep.json"));
        workspace()->set_value(ssvep + "|frequencies", std::string("12, 16, 8"));
        workspace()->set_value(ssvep + "|harmonics", 1);
        workspace()->set_value(ssvep + "|threshold", 0.8);
        workspace()->trigger(ssvep + "|run");
        CHECK(pump(frame, [&] { return job_ended() && application.jobs().back().command == ssvep; }));
        CHECK(application.jobs().back().state == JobState::Done);
        CHECK(workspace()->get<std::string>("workspace.score").contains("16 Hz"));
        shoot(application, frame, "mne_analyze_ssvep");
        workspace()->set_value(ssvep + "|file", std::string(DECODING_DIR "/ssvep-mixture.json"));
        workspace()->set_value(ssvep + "|filter_bank", std::string("6, 14, 25"));
        workspace()->trigger(ssvep + "|run");
        CHECK(pump(frame, job_ended));
        CHECK(application.jobs().back().result["frequency_hz"].is_null());
        CHECK(application.jobs().back().result["filter_bank"]["frequency_hz"].to_double() == 16.0);
        CHECK(workspace()->get<std::string>("workspace.score").contains("FBCCA 0.824"));
        shoot(application, frame, "mne_analyze_fbcca");
        for (const char* edges : {"6, 25", "14, 6, 25", "6, 6, 25", "6, 14, 32"}) {
            workspace()->set_value(ssvep + "|filter_bank", std::string(edges));
            CHECK(!workspace()->get<std::string>("workspace.score").contains("FBCCA"));
            workspace()->trigger(ssvep + "|run");
            CHECK(pump(frame, job_ended));
            CHECK(application.jobs().back().state == JobState::Failed && application.jobs().back().error == "invalid_params");
        }
    } else {
        CHECK(false);
    }

    // The dark theme
    CHECK(application.run("view.theme", JSONObject{{"theme", "dark"}}).has_value() && frame.theme().name == "Dark");
    CHECK(window.chrome_command("step.results"));
    frame.update(now_ms());
    shoot(application, frame, "mne_analyze_results_dark");
    CHECK(window.chrome_command("status.theme") && !frame.theme().is_dark);

    // Closing everything brings the welcome screen back
    session.clear();
    frame.update(now_ms());
    CHECK(!frame.inspect()["state"]["tiles_shown"].to_bool(true));
    CHECK(!frame.inspect()["state"]["raw"].to_bool(true));

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_analyze_window: all checks passed\n");
    return 0;
}
