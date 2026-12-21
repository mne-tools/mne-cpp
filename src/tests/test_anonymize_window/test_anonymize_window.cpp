//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_anonymize_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The window of MNE Anonymize without a toolkit: the welcome screen, files opened, the fields, the options
 *           and output generated from the registry and their undo, the Write button, the confirmation before the
 *           inputs are replaced, the chrome (steps, rail, theme) and the screenshots of ui.screenshot (written to
 *           MNE_CPP_FIGURE_DIR when it is set).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <anonymize_commands.h>
#include <anonymize_session.h>
#include <anonymize_views.h>
#include <anonymize_window.h>

#include "../common/fake_window_host.h"

#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_id.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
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

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

std::filesystem::path phi_file()
{
    return std::filesystem::path(ANONYMIZE_DATA_DIR) / "phi_raw.fif";
}

std::filesystem::path sample_file()
{
    return resource_path("data") / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
}

std::string sha256_of(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return to_hex(SHA256::hash(text));
}

/** Writes a screenshot of the window into MNE_CPP_FIGURE_DIR, or into @p fallback. */
void screenshot(viz::ApplicationFrame& frame, const std::filesystem::path& fallback, const std::string& name)
{
    const char* figures = std::getenv("MNE_CPP_FIGURE_DIR");
    const std::filesystem::path dir = figures != nullptr && *figures != '\0' ? path_from_utf8(figures) : fallback;
    std::filesystem::create_directories(dir);
    const std::optional<viz::Image> image = frame.screenshot({}, 1600, 1000, 1.0);
    CHECK(image.has_value());
    if (!image) {
        return;
    }
    const std::vector<std::uint8_t> png = viz::png_of(*image, "MNE Anonymize");
    std::ofstream(dir / (name + ".png"), std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    std::printf("wrote %s\n", utf8_from_path(dir / (name + ".png")).c_str());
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

/** Writes a small FIFF file with a subject (sex only, kept with keep_sex) and an MRI slice. */
bool write_mri_file(const std::filesystem::path& path)
{
    const std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path.u16string());
    if (!stream) {
        return false;
    }
    stream->start_block(FIFFB_MEAS);
    stream->start_block(FIFFB_MEAS_INFO);
    stream->write_string(FIFF_EXPERIMENTER, "Dr. Alice Example");
    stream->start_block(FIFFB_SUBJECT);
    const fiff_int_t sex = 2;
    stream->write_int(FIFF_SUBJ_SEX, &sex);
    stream->end_block(FIFFB_SUBJECT);
    stream->end_block(FIFFB_MEAS_INFO);
    stream->start_block(FIFFB_MRI_SLICE);
    const std::array<fiff_int_t, 4> pixels{1, 2, 3, 4};
    stream->write_int(FIFF_MRI_PIXEL_DATA, pixels.data(), 4);
    stream->end_block(FIFFB_MRI_SLICE);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
    return true;
}

/** Draws @p figure at @p width x @p height. @return The number of draw commands. */
std::size_t draw(const AnonymizeFigure& figure, double width, double height)
{
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::Canvas canvas(static_cast<int>(width), static_cast<int>(height));
    figure.draw(canvas, metrics, viz::Font{});
    return canvas.take().commands.size();
}

/** The views on their own: empty, a file with MRI data and kept fields, a file that is no FIFF file, narrow. */
void check_views(const std::filesystem::path& dir)
{
    AnonymizeSession session;
    AnonymizeFieldsFigure fields(session);
    AnonymizeFilesFigure files(session);
    AnonymizeLogFigure log(session);
    for (AnonymizeFigure* figure : std::array<AnonymizeFigure*, 3>{&fields, &files, &log}) {
        figure->resize(700.0, 1600.0);
        CHECK(draw(*figure, 700.0, 1600.0) > 0);
    }

    const std::filesystem::path mri = dir / "mri_raw.fif";
    CHECK(write_mri_file(mri));
    const std::filesystem::path broken = dir / "broken_raw.fif";
    std::ofstream(broken, std::ios::binary) << "no FIFF file";
    CHECK(!session.open({utf8_from_path(broken)}).has_value());
    const std::filesystem::path cut = dir / "cut_raw.fif";
    std::filesystem::copy_file(phi_file(), cut);
    CHECK(session.open({utf8_from_path(cut), utf8_from_path(mri)}).has_value());
    CHECK(session.files().size() == 2 && session.files().back().preview.mri);
    // A file cut short after it was opened fails to anonymize; one gone fails to open
    std::filesystem::resize_file(cut, 100);
    CHECK(!session.write(utf8_from_path(cut), {}, session.options(), false).has_value());
    CHECK(session.files().front().state() == "failed");
    for (AnonymizeFigure* figure : std::array<AnonymizeFigure*, 3>{&fields, &files, &log}) {
        figure->refresh();
        CHECK(draw(*figure, 700.0, 1600.0) > 0);
        figure->resize(160.0, 300.0);
        CHECK(draw(*figure, 160.0, 300.0) > 0);
        figure->resize(700.0, 1600.0);
    }
    CHECK(session.select(session.files().front().id));
    CHECK(draw(fields, 700.0, 1600.0) > 0);
    std::filesystem::remove(mri);
    CHECK(!session.write(utf8_from_path(mri), {}, session.options(), false).has_value());
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_anonymize_window");
    check_views(dir.path());
    viz::Application application(anonymize_application_description(), dir.path() / "settings");
    AnonymizeSession session;
    CHECK(register_anonymize_commands(application, session).has_value());
    CHECK(application.description().accent == viz::ThemeAccent::Violet);

    // The window outlives its frame, as in mne_anonymize_gui: the frame lets go of its views first
    std::unique_ptr<AnonymizeWindow> owned;
    viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
    owned = std::make_unique<AnonymizeWindow>(frame, application, session);
    AnonymizeWindow& window = *owned;
    frame.start();
    settle(frame);

    // The welcome screen while nothing is open
    CHECK(!window.inspect()["tiles_shown"].to_bool(true));
    CHECK(frame.theme().name == "Light");
    screenshot(frame, dir.path(), "mne_anonymize_welcome");
    CHECK(window.chrome_command("welcome.preset.fields"));
    settle(frame);
    CHECK(window.inspect()["side_panel"].to_std_string() == "fields" && frame.shell().panel_shown("fields"));
    // Help opens as a tab of the dock from the rail's foot, and its entry closes it again
    CHECK(window.chrome_command("rail.help"));
    settle(frame);
    CHECK(window.inspect()["side_panel"].to_std_string() == "help" && frame.shell().panel_shown("help") && !frame.shell().panel_shown("fields"));
    frame.trigger("rail.help");
    CHECK(frame.shell().dock().group_of("help") < 0);
    settle(frame);
    CHECK(frame.shell().panel_shown("fields"));
    CHECK(!window.chrome_command("unknown.command"));

    // Files opened as the file dialog opens them
    const CommandOutcome opened = application.run("anonymize.open", JSONObject{{"file", utf8_from_path(phi_file())}, {"files", JSONArray{utf8_from_path(sample_file())}}});
    CHECK(opened.has_value());
    settle(frame);
    const JSONObject inspected = frame.inspect();
    CHECK(inspected["state"]["tiles_shown"].to_bool());
    CHECK(inspected["tiles"].to_array().size() == 3);
    CHECK(inspected["state"]["inspector"].to_array().size() == 3);
    // Titled after what it shows: the files
    CHECK(frame.shell().inspector_title() == "2 files");
    // On a laptop screen the form of the options reaches below the inspector; its top is drawn in the first frame,
    // before any scroll (it was left out until a scroll made the whole section fit)
    for (const double ratio : {1.0, 2.0}) {
        const std::optional<viz::Image> laptop = frame.screenshot({}, 1280, 720, ratio);
        CHECK(laptop.has_value());
        if (laptop) {
            std::set<std::uint32_t> colors;
            for (int y = static_cast<int>(480.0 * ratio); y < static_cast<int>(680.0 * ratio); ++y) {
                for (int x = static_cast<int>(990.0 * ratio); x < static_cast<int>(1270.0 * ratio); ++x) {
                    const viz::Color c = laptop->pixel(x, y);
                    colors.insert((static_cast<std::uint32_t>(c.r) << 16) | (static_cast<std::uint32_t>(c.g) << 8) | c.b);
                }
            }
            CHECK(colors.size() > 20);
        }
    }
    // A click on the first file shows it
    CHECK(window.chrome_command("step.review"));
    screenshot(frame, dir.path(), "mne_anonymize_sample");
    CHECK(window.files().press(viz::Point{60.0, 40.0}, viz::Modifier{}));
    settle(frame);
    CHECK(session.selected() == "1");
    CHECK(window.inspect()["fields_shown"].to_integer() > 15);

    // The fields undock into a window of their own, e.g. on a second screen, and dock back when it closes (T18.12)
    CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "fields"}}).error().code == "no_window_support");
    {
        test::FakeWindowHost host;
        const mne::test::HostConnection connection(frame.window_layout(), host);
        const CommandOutcome undocked = application.run("ui.tiles.undock", JSONObject{{"tile", "fields"}});
        CHECK(undocked && (*undocked)["undocked"].to_bool() && host.windows.size() == 1 && !frame.workspace().layout().contains("fields"));
        // The window shows the same view, with the tile's title bar
        const std::optional<viz::Image> undockedShot = frame.screenshot("fields", 700, 500);
        CHECK(undockedShot && undockedShot->width == 700);
        CHECK(window.inspect()["fields_shown"].to_integer() > 15);
        host.user_closes(host.detached_tile_window("fields"));
        host.run_posted();
        CHECK(frame.workspace().layout().contains("fields") && host.windows.empty() && application.history().undo_label().starts_with("Dock "));
        CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "fields"}}).has_value() && application.run("ui.tiles.dock", JSONObject{{"tile", "fields"}}).has_value());
        CHECK(frame.workspace().layout().contains("fields") && host.windows.empty());
    }

    // The options generated from anonymize.options, with undo and redo
    CHECK(window.options_form().field("keep_sex") != nullptr && window.options_form().field("measurement_date_offset") != nullptr);
    CHECK(window.options_form().field("source_space_subject") != nullptr && window.options_form().field("keep_mne_environment") != nullptr);
    CHECK(!window.options_form().is_enabled("measurement_date_offset"));
    window.options_form().set_value("keep_sex", true);
    settle(frame);
    CHECK(session.options().keep_sex);
    // A measurement date that names no day stays in the form, stops writing and changes no option (AZ-013)
    window.options_form().set_value("measurement_date", "2000-13-45");
    settle(frame);
    CHECK(session.options().measurement_date == "2000-01-01" && !window.write_form().is_enabled("write"));
    CHECK(window.write_form().disabled_reason("write").find("2000-13-45") != std::string::npos);
    screenshot(frame, dir.path(), "mne_anonymize_invalid_date");
    window.options_form().set_value("measurement_date", "2010-05-06");
    settle(frame);
    CHECK(session.options().measurement_date == "2010-05-06" && window.write_form().is_enabled("write"));
    window.options_form().set_value("measurement_date", "2000-01-01");
    settle(frame);
    window.options_form().set_value("shift_measurement_date", true);
    settle(frame);
    window.options_form().set_value("measurement_date_offset", 35);
    settle(frame);
    CHECK(session.options().shift_measurement_date && session.options().measurement_date_offset == 35);
    CHECK(window.options_form().is_enabled("measurement_date_offset") && !window.options_form().is_enabled("measurement_date"));
    CHECK(application.history().undo_label() == "Change the options");
    CHECK(application.run("edit.undo").has_value());
    settle(frame);
    CHECK(session.options().measurement_date_offset == 0);
    CHECK(application.run("edit.redo").has_value());
    settle(frame);
    CHECK(session.options().measurement_date_offset == 35);
    screenshot(frame, dir.path(), "mne_anonymize_phi_light");

    // The output generated from anonymize.output; the Write button writes every file
    const std::filesystem::path folder = dir.path() / "written";
    std::filesystem::create_directories(folder);
    window.output_form().set_value("folder", utf8_from_path(folder));
    settle(frame);
    window.output_form().set_value("mode", std::string("folder"));
    settle(frame);
    CHECK(session.output().mode == AnonymizeOutput::Mode::Folder && session.output().folder == utf8_from_path(folder));
    window.write_form().trigger("write");
    settle(frame);
    const std::filesystem::path phiOut = folder / "phi_raw_anonymized.fif";
    CHECK(std::filesystem::exists(phiOut) && std::filesystem::exists(folder / "sample_audvis_trunc_raw_anonymized.fif"));
    // The bytes of the core with the same options
    const AnonymizeReport expected = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, session.options(), "phi");
    CHECK(sha256_of(phiOut) == expected.sha256);
    CHECK(window.inspect()["inspector"].to_array().size() == 4);
    CHECK(window.chrome_command("status.theme"));
    settle(frame);
    CHECK(frame.theme().is_dark && frame.theme().name == "Dark");
    screenshot(frame, dir.path(), "mne_anonymize_written_dark");
    CHECK(window.chrome_command("status.theme"));
    settle(frame);

    // Over the inputs: only after a confirmation
    const std::filesystem::path copy = dir.path() / "copy_raw.fif";
    std::filesystem::copy_file(phi_file(), copy);
    CHECK(application.run("anonymize.close").has_value());
    settle(frame);
    CHECK(!window.inspect()["tiles_shown"].to_bool(true));
    CHECK(application.run("anonymize.open", JSONObject{{"file", utf8_from_path(copy)}}).has_value());
    CHECK(application.run("anonymize.output", JSONObject{{"mode", "overwrite"}}).has_value());
    settle(frame);
    const std::string before = sha256_of(copy);
    CHECK(window.chrome_command("step.write"));
    settle(frame);
    CHECK(frame.inspect()["dialog"]["id"].to_std_string() == "overwrite");
    CHECK(sha256_of(copy) == before);
    screenshot(frame, dir.path(), "mne_anonymize_overwrite");
    CHECK(window.chrome_command("dialog.confirm.overwrite"));
    settle(frame);
    CHECK(sha256_of(copy) == expected.sha256);
    CHECK(session.files().front().state() == "written");

    // The session document keeps files, options and output
    const std::filesystem::path document = dir.path() / "anonymize_session.json";
    CHECK(application.run("app.save", JSONObject{{"file", utf8_from_path(document)}}).has_value());
    CHECK(application.run("anonymize.close").has_value());
    CHECK(application.run("app.open", JSONObject{{"file", utf8_from_path(document)}}).has_value());
    settle(frame);
    CHECK(session.files().size() == 1 && session.options().keep_sex && session.output().mode == AnonymizeOutput::Mode::Overwrite);

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_anonymize_window: all checks passed\n");
    return 0;
}
