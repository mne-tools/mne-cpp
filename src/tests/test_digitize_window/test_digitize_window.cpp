//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_digitize_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The window of MNE Digitize without a toolkit (T25.2): the welcome screen, the simulated digitizer, the
 *           steps following the digitization, undo and redo of points through edit.undo and edit.redo, the chrome
 *           (steps, points selected, rail, theme), the views and the head drawn, the session saved and opened, and the
 *           screenshots of ui.screenshot (written to MNE_CPP_FIGURE_DIR when it is set); the Save step without the
 *           fiducials says why instead of asking for a file.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <digitize_commands.h>
#include <digitize_scene.h>
#include <digitize_templates.h>
#include <digitize_session.h>
#include <digitize_views.h>
#include <digitize_window.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/raster_renderer.h>
#include <mne/viz/views/camera.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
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

std::filesystem::path sample_dir()
{
    return resource_path("data") / "MNE-sample-data";
}

/** Lets the frame run what the window posted and its panels slide in. */
void settle(viz::ApplicationFrame& frame)
{
    static std::int64_t now = 0;
    for (int i = 0; i < 4; ++i) {
        now += 400;
        frame.update(now);
    }
}

/** Writes a screenshot of the window into MNE_CPP_FIGURE_DIR, or into @p fallback. @return Whether it was drawn. */
bool screenshot(viz::ApplicationFrame& frame, const std::filesystem::path& fallback, const std::string& name, const std::string& tile = {})
{
    const char* figures = std::getenv("MNE_CPP_FIGURE_DIR");
    const std::filesystem::path dir = figures != nullptr && *figures != '\0' ? path_from_utf8(figures) : fallback;
    std::filesystem::create_directories(dir);
    const std::optional<viz::Image> image = frame.screenshot(tile, 1440, 900, 1.0);
    if (!image) {
        return false;
    }
    const std::vector<std::uint8_t> png = viz::png_of(*image, "MNE Digitize");
    std::ofstream(dir / (name + ".png"), std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
    std::printf("wrote %s\n", utf8_from_path(dir / (name + ".png")).c_str());
    return !png.empty();
}

/** Draws @p figure at @p width x @p height. @return The number of draw commands. */
std::size_t draw(const DigitizeFigure& figure, double width, double height)
{
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::Canvas canvas(static_cast<int>(width), static_cast<int>(height));
    figure.draw(canvas, metrics, viz::Font{});
    return canvas.take().commands.size();
}

std::string step_of(const DigitizeWindow& window)
{
    return window.inspect()["step"].to_std_string();
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests of the window of MNE Digitize.
 */
class TestDigitizeWindow
{
public:
    void viewsOnTheirOwn()
    {
        // Empty, during the fiducials, with points and a check that found something, narrow and dark
        DigitizeSession session;
        DigitizeNextFigure next(session);
        DigitizePointsFigure points(session);
        for (DigitizeFigure* figure : {static_cast<DigitizeFigure*>(&next), static_cast<DigitizeFigure*>(&points)}) {
            figure->resize(600.0, 900.0);
            MNE_VERIFY(draw(*figure, 600.0, 900.0) > 0);
        }
        MNE_VERIFY(session.connect_simulated({}, 2).has_value());
        MNE_VERIFY(session.take().has_value());
        MNE_VERIFY(draw(next, 600.0, 900.0) > 0);
        MNE_VERIFY(draw(points, 600.0, 900.0) > 0);
        while (session.digitization().count(FIFFV_POINT_EEG) < 3) {
            MNE_VERIFY(session.take().has_value());
        }
        MNE_VERIFY(session.edit("test", "skip", [](HeadDigitization& d) { return d.skip("Cz"); }).has_value());
        MNE_VERIFY(session.simulated()->head().size() > 20);
        (void)session.move_simulated_head(Eigen::Isometry3d::Identity(), Eigen::Vector3d(0.0, 0.01, 0.0));
        MNE_VERIFY(session.verify("Nasion").has_value());
        MNE_COMPARE(session.digitization().warnings().size(), std::size_t(1));
        points.set_selected("Nasion");
        MNE_COMPARE(points.selected(), std::string("Nasion"));
        next.set_theme(viz::Theme::dark(viz::ThemeAccent::Teal));
        points.set_theme(viz::Theme::dark(viz::ThemeAccent::Teal));
        for (DigitizeFigure* figure : {static_cast<DigitizeFigure*>(&next), static_cast<DigitizeFigure*>(&points)}) {
            figure->refresh();
            MNE_VERIFY(draw(*figure, 600.0, 900.0) > 0);
            figure->resize(180.0, 200.0);
            MNE_VERIFY(draw(*figure, 180.0, 200.0) > 0);
            MNE_VERIFY(!figure->zoomable());
            MNE_VERIFY(figure->bounds().height >= 200.0);
        }
        // A click on a row names its point
        std::string clicked;
        points.set_click_handler([&clicked](const std::string& label) { clicked = label; });
        points.resize(600.0, 900.0);
        MNE_VERIFY(draw(points, 600.0, 900.0) > 0);
        MNE_VERIFY(points.press(viz::Point{100.0, 45.0}, viz::Modifier::None));
        MNE_VERIFY(!clicked.empty());
        MNE_VERIFY(!points.press(viz::Point{100.0, 5000.0}, viz::Modifier::None));

        // The head in 3-D: the points placed, the next one and the stylus, from every side
        DigitizeScene scene(session, viz::immediate_dispatcher());
        session.ensure_surface();
        scene.update(DigitizeSession::Change::Surface);
        const JSONObject inspected = scene.inspect();
        MNE_COMPARE(inspected["surface"].to_std_string(), std::string("fsaverage"));
        MNE_VERIFY(inspected["scaled_to_fiducials"].to_bool());
        MNE_COMPARE(inspected["points_shown"].to_integer(), std::int64_t(session.digitization().points().size() + 1)); // and the ring of the nasion
        MNE_VERIFY(inspected.contains("stylus_mm"));
        for (const char* direction : {"left", "right", "top", "back", "front"}) {
            MNE_VERIFY(session.set_view(direction).has_value());
            scene.update(DigitizeSession::Change::View);
            const viz::Image image = scene.view().snapshot(320, 240);
            MNE_COMPARE(image.width, 320);
        }
        // Front looks straight down the nasion axis, without yaw or tilt relative to the fiducial plane.
        const Eigen::Quaternionf front = scene.view().cameraRotation() * viz::perspective_preset_rotation();
        MNE_VERIFY((front * Eigen::Vector3f::UnitZ()).isApprox(Eigen::Vector3f::UnitY(), 1e-5F));
        MNE_VERIFY((front * Eigen::Vector3f::UnitY()).isApprox(Eigen::Vector3f::UnitZ(), 1e-5F));
        MNE_VERIFY(!session.set_view("inside").has_value());
        scene.set_theme(viz::Theme::dark(viz::ThemeAccent::Teal));
        scene.update(DigitizeSession::Change::Saved);
        scene.update(DigitizeSession::Change::Device);

        // The MEG helmet around the head where a fit of the head position puts it, and gone again
        Eigen::Matrix4d dev_head_t = Eigen::Matrix4d::Identity();
        dev_head_t(2, 3) = -0.04;
        const Expected<DigitizeHelmet> helmet = meg_helmet_surface("306m", dev_head_t);
        MNE_VERIFY(helmet.has_value());
        scene.set_helmet(*helmet);
        MNE_COMPARE(scene.inspect()["helmet"]["system"].to_std_string(), std::string("306m"));
        MNE_COMPARE(scene.view().snapshot(320, 240).width, 320);
        scene.set_helmet(std::nullopt);
        MNE_VERIFY(!scene.inspect().contains("helmet"));
    }

    //=========================================================================================================

    void windowDigitizesAHead()
    {
        const TemporaryDirectory dir("test_digitize_window");
        viz::Application application(digitize_application_description(), dir.path() / "settings");
        DigitizeSession session;
        MNE_VERIFY(register_digitize_commands(application, session).has_value());
        MNE_VERIFY(application.description().accent == viz::ThemeAccent::Teal);
        MNE_COMPARE(application.description().program, std::string("mne_digitize"));

        // The window outlives its frame, as in mne_digitize: the frame lets go of its views first
        std::unique_ptr<DigitizeWindow> owned;
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        owned = std::make_unique<DigitizeWindow>(frame, application, session);
        DigitizeWindow& window = *owned;
        frame.start();
        settle(frame);

        // The welcome screen while nothing is connected; the scalp of fsaverage is read in the first frame
        MNE_VERIFY(!window.inspect()["tiles_shown"].to_bool(true));
        MNE_COMPARE(step_of(window), std::string("connect"));
        MNE_VERIFY(session.surface().has_value());
        MNE_VERIFY(screenshot(frame, dir.path(), "mne_digitize_welcome"));
        MNE_VERIFY(window.chrome_command("rail.order"));
        settle(frame);
        MNE_COMPARE(window.inspect()["side_panel"].to_std_string(), std::string("order"));
        MNE_VERIFY(window.chrome_command("rail.help"));
        MNE_COMPARE(window.inspect()["side_panel"].to_std_string(), std::string("help"));
        MNE_VERIFY(!window.chrome_command("rail.unknown") || window.inspect()["side_panel"].to_std_string() == "help");
        MNE_VERIFY(!window.chrome_command("unknown.command"));

        // The simulated digitizer from the welcome screen
        MNE_VERIFY(window.chrome_command("welcome.preset.simulated"));
        settle(frame);
        MNE_VERIFY(window.inspect()["tiles_shown"].to_bool());
        MNE_COMPARE(step_of(window), std::string("fiducials"));
        const JSONObject state = frame.inspect();
        MNE_VERIFY(state["state"]["inspector"].to_array().contains(JSONValue("digitizer")));
        // Titled after what it shows, not after the application
        MNE_COMPARE(frame.shell().inspector_title(), std::string("Head digitization"));

        // The fiducials: the window follows into the HPI step; undo and redo through the application
        MNE_VERIFY(application.run("digitize.take", JSONObject{{"count", 3}}).has_value());
        settle(frame);
        MNE_COMPARE(step_of(window), std::string("hpi"));
        MNE_VERIFY(window.inspect()["scene"]["scaled_to_fiducials"].to_bool());
        MNE_VERIFY(application.run("edit.undo").has_value());
        settle(frame);
        MNE_VERIFY(session.digitization().points().empty());
        MNE_COMPARE(step_of(window), std::string("fiducials"));
        MNE_VERIFY(application.run("edit.redo").has_value());
        MNE_COMPARE(session.digitization().points().size(), std::size_t(3));
        // The buttons of the inspector run the commands
        window.actions_form().trigger("take");
        settle(frame);
        MNE_COMPARE(session.digitization().points().size(), std::size_t(4));

        // A step clicked whose points are not taken yet: its first point is next
        MNE_VERIFY(window.chrome_command("step.eeg"));
        settle(frame);
        MNE_COMPARE(session.digitization().next_target().label, std::string("Fp1"));
        MNE_VERIFY(window.chrome_command("step.fiducials"));
        MNE_VERIFY(window.chrome_command("step.head_shape"));
        MNE_VERIFY(application.run("digitize.take", JSONObject{{"count", 110}}).has_value());
        settle(frame);
        MNE_COMPARE(step_of(window), std::string("head_shape"));

        // A point selected in the list: taken again, removed
        MNE_VERIFY(window.chrome_command("point.select.Cz"));
        settle(frame);
        MNE_COMPARE(window.inspect()["selected"].to_std_string(), std::string("Cz"));
        MNE_VERIFY(window.inspect()["inspector"].to_array().contains(JSONValue("point")));
        MNE_VERIFY(window.chrome_command("point.repeat"));
        settle(frame);
        MNE_COMPARE(session.digitization().next_target().label, std::string("Cz"));
        MNE_VERIFY(window.chrome_command("point.remove"));
        settle(frame);
        MNE_VERIFY(!session.digitization().find("Cz").has_value());
        MNE_VERIFY(window.inspect()["selected"].to_std_string().empty());
        window.point_form().trigger("repeat");
        settle(frame);
        MNE_VERIFY(window.chrome_command("point.select.Nowhere"));
        MNE_VERIFY(application.run("digitize.take").has_value());
        MNE_VERIFY(session.digitization().find("Cz").has_value());

        // The montage and the coils from the generated form
        MNE_VERIFY(window.setup_form().set_value("count", 5.0));
        settle(frame);
        MNE_COMPARE(session.digitization().hpi_count(), 5);
        MNE_VERIFY(application.run("edit.undo").has_value());
        MNE_COMPARE(session.digitization().hpi_count(), 4);
        // A standard montage chosen in the form is used, and the choices list it once
        MNE_VERIFY(window.setup_form().set_value("montage", std::string("colin27_1010")));
        settle(frame);
        MNE_COMPARE(session.montage_source(), std::string("colin27_1010"));
        MNE_COMPARE(window.setup_form().field("montage")->choices.size(), static_cast<std::size_t>(4));
        MNE_VERIFY(application.run("edit.undo").has_value());
        MNE_COMPARE(session.montage_source(), std::string("colin27_1020"));

        // The reference check from the inspector, and a slip it finds
        window.actions_form().trigger("verify");
        settle(frame);
        MNE_VERIFY(session.digitization().verification().has_value());
        MNE_VERIFY(application.run("digitize.simulate", JSONObject{{"reference_slip_mm", JSONArray{6.0, 0.0, 0.0}}}).has_value());
        MNE_VERIFY(application.run("digitize.verify", JSONObject{{"label", "Nasion"}}).has_value());
        settle(frame);
        MNE_VERIFY(screenshot(frame, dir.path(), "mne_digitize_reference_check"));

        // Saved: the Save step; then Dark, from the left, the head tile alone
        MNE_VERIFY(application.run("digitize.save", JSONObject{{"file", utf8_from_path(dir.file_path("head-dig.fif"))}}).has_value());
        settle(frame);
        MNE_COMPARE(step_of(window), std::string("save"));
        MNE_VERIFY(window.inspect()["inspector"].to_array().contains(JSONValue("saved")));
        MNE_VERIFY(application.run("view.theme").has_value());
        MNE_VERIFY(application.run("digitize.view", JSONObject{{"direction", "left"}}).has_value());
        settle(frame);
        MNE_VERIFY(frame.theme().is_dark);
        MNE_VERIFY(screenshot(frame, dir.path(), "mne_digitize_dark"));
        MNE_VERIFY(screenshot(frame, dir.path(), "mne_digitize_head", "head"));
        MNE_VERIFY(window.chrome_command("status.theme"));

        // The session document: saved, the points cleared, opened again
        const std::filesystem::path document = dir.file_path("digitize.json");
        MNE_VERIFY(application.run("app.save", JSONObject{{"file", utf8_from_path(document)}}).has_value());
        const std::size_t taken = session.digitization().points().size();
        MNE_VERIFY(application.run("digitize.clear").has_value());
        MNE_VERIFY(session.digitization().points().empty());
        MNE_VERIFY(application.run("app.open", JSONObject{{"file", utf8_from_path(document)}}).has_value());
        settle(frame);
        MNE_COMPARE(session.digitization().points().size(), taken);

        // Disconnected with points: the tiles stay; without points the welcome screen comes back
        window.actions_form().trigger("connect");
        settle(frame);
        MNE_VERIFY(session.device().empty());
        MNE_VERIFY(window.inspect()["tiles_shown"].to_bool());
        MNE_VERIFY(application.run("digitize.clear").has_value());
        settle(frame);
        MNE_VERIFY(!window.inspect()["tiles_shown"].to_bool(true));
        // Save without the LPA, nasion and RPA says why instead of asking for a file
        MNE_VERIFY(window.chrome_command("step.save"));
        settle(frame);
        const std::vector<std::string> toasts = frame.shell().toast_titles();
        MNE_VERIFY(std::ranges::find(toasts, std::string("Nothing to save yet")) != toasts.end());
        MNE_VERIFY(window.chrome_command("welcome.preset.polhemus"));
        MNE_VERIFY(window.chrome_command("step.connect"));
        MNE_VERIFY(window.chrome_command("welcome.recent.0"));
        settle(frame);
    }

    //=========================================================================================================

    void sampleOnItsScalp()
    {
        const std::filesystem::path raw = sample_dir() / "MEG" / "sample" / "sample_audvis_raw.fif";
        const std::filesystem::path scalp = sample_dir() / "subjects" / "sample" / "bem" / "sample-head.fif";
        if (!std::filesystem::exists(raw) || !std::filesystem::exists(scalp)) {
            MNE_SKIP("the MNE sample data is not there");
        }
        const TemporaryDirectory dir("test_digitize_window_sample");
        viz::Application application(digitize_application_description(), dir.path() / "settings");
        DigitizeSession session;
        MNE_VERIFY(register_digitize_commands(application, session).has_value());
        std::unique_ptr<DigitizeWindow> owned;
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        owned = std::make_unique<DigitizeWindow>(frame, application, session);
        frame.start();
        MNE_VERIFY(application.run("digitize.connect", JSONObject{{"device", "simulated"}, {"head", utf8_from_path(raw)}, {"seed", 7}}).has_value());
        MNE_VERIFY(application.run("digitize.montage", JSONObject{{"file", utf8_from_path(raw)}}).has_value());
        MNE_VERIFY(application.run("digitize.take", JSONObject{{"count", 146}}).has_value());
        MNE_VERIFY(application.run("digitize.surface", JSONObject{{"surface", utf8_from_path(scalp)}, {"trans", utf8_from_path(sample_dir() / "MEG" / "sample" / "sample_audvis_raw-trans.fif")}})
                       .has_value());
        settle(frame);
        const JSONObject scene = owned->inspect()["scene"].to_object();
        MNE_VERIFY(!scene["scaled_to_fiducials"].to_bool(true));
        MNE_COMPARE(scene["points_shown"].to_integer(), std::int64_t(146));
        MNE_VERIFY(screenshot(frame, dir.path(), "mne_digitize_sample", "head"));
    }
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDigitizeWindow, MNE_TEST(viewsOnTheirOwn), MNE_TEST(windowDigitizesAHead), MNE_TEST(sampleOnItsScalp))
