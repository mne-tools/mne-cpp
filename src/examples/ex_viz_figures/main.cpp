//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Figures of viz without a GUI toolkit: draw a figure on a Canvas, plot a line chart, and write both as SVG and PNG without Qt.
 *
 * Every step checks its result and the example exits non-zero on a mismatch.
 * All files are written to a temporary directory; with MNE_CPP_FIGURE_DIR set, the line chart, a topographic map
 * and a 3-D brain scene are written there as figures, too.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <format>
#include <print>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

/**
 * Draws a figure and a line plot and writes them as SVG and PNG files.
 *
 * @return EXIT_SUCCESS if every step gave the expected result.
 */
int main()
{
    bool ok = true;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "mne_cpp_ex_viz_figures";
    std::filesystem::create_directories(dir);

    //! [scene_usage]
    // Qt:   QPainter p(&widget); p.setPen(...); p.drawRect(...); p.drawText(...);
    Canvas canvas(200, 120, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_pen(Pen{{50, 100, 150}, 1.5});
    canvas.set_brush(Brush::solid({70, 130, 180}));
    canvas.draw_rounded_rect({20, 20, 80, 50}, 6, 6);
    canvas.set_pen(Color::black());
    canvas.draw_text(Rect{0, 80, 200, 30}, Align::Center, "Hello scene");
    const DisplayList figure = canvas.take();

    // A plot: the same model a viz_qt widget shows on screen
    std::vector<double> x;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        x.push_back(i * 0.01);
        y.push_back(std::sin(2 * 3.14159265358979 * 5 * x.back()));
    }
    LineChart plot;
    plot.set_title("5 Hz sine");
    plot.set_x_label("time (s)");
    plot.add_series(x, y, "signal");
    const ApproximateTextMetrics metrics;
    const DisplayList chart = plot.render(480, 320, metrics, Font{"", 0.0, 13.0});

    const Expected<void> svg = write_svg(chart, dir / "plot.svg");
    const Expected<void> png = to_raster(chart).save_png(dir / "plot.png");
    //! [scene_usage]

    //! [filter_response_usage]
    // Magnitude of a 5-pole Butterworth low pass at 30 Hz, sampled at 250 Hz
    std::vector<double> magnitude(501);
    for (std::size_t i = 0; i < magnitude.size(); ++i) {
        magnitude[i] = 1.0 / std::sqrt(1.0 + std::pow(static_cast<double>(i) * 0.25 / 30.0, 10));
    }
    FilterResponsePlot response;
    response.set_title("Low pass 30 Hz");
    response.set_response(magnitude, 125.0);
    response.set_cutoffs({30.0});
    const DisplayList responseFigure = response.render(480, 320, metrics, Font{"", 0.0, 13.0});
    //! [filter_response_usage]
    ok &= expect(std::abs(response.magnitude_db()[120] + 3.0103) < 1e-3 && !responseFigure.commands.empty(),
                 "the filter response is -3 dB at its cut-off");
    ok &= expect(figure.commands.size() == 2 && svg && png && std::filesystem::file_size(dir / "plot.svg") > 0,
                 "a figure was recorded and a line plot written as SVG and PNG");
    ok &= expect(to_svg(figure).find("Hello scene") != std::string::npos, "the figure's text is in its SVG document");
    ok &= expect(to_raster(figure).pixel(60, 45) == RGB{70, 130, 180}, "the figure's rectangle is filled in its image");

    //! [sensor_layout_usage]
    // Three sensors of an .lout layout; the click selects the middle one, as in the channel selection view
    SensorLayout sensors;
    sensors.set_sensors({{"MEG 0111", {0.0, 0.0}}, {"MEG 0121", {6.0, 0.0}}, {"MEG 0131", {12.0, 0.0}}});
    sensors.click(sensors.scene_position(1), false);
    Canvas sensorCanvas(240, 100, Color::white());
    sensorCanvas.translate(40, 60);
    sensors.draw(sensorCanvas, metrics, Font{"", 0.0, 13.0});
    //! [sensor_layout_usage]
    ok &= expect(sensors.selected() == std::vector<std::size_t>{1}, "a click selects the sensor under it");

    //! [topo_map_usage]
    // mne.viz.plot_topomap: a left-right gradient over six sensors, interpolated as MNE does (Clough-Tocher)
    TopoMapFigure topoMap;
    topoMap.set_sensors({{"Fz", {0.0, 0.6}}, {"C3", {-0.6, 0.0}}, {"Cz", {0.0, 0.0}}, {"C4", {0.6, 0.0}}, {"Pz", {0.0, -0.6}}, {"Oz", {0.0, -0.95}}});
    topoMap.set_head({0.0, 0.0}, 1.0);
    topoMap.set_values({0.0, -2.0, 0.0, 2.0, 0.0, 0.0});
    topoMap.set_colorbar_label("uV");
    const Expected<void> topoPng = to_raster(topoMap.picture(360, 300, metrics, Font{"", 0.0, 13.0})).save_png(dir / "topomap.png");
    // The interpolator alone, e.g. for a fixed grid re-evaluated for every sample
    TopoInterpolatorOptions options;
    options.interpolation = TopoInterpolation::Cubic; // MNE's image_interp="cubic"
    options.extrapolation = TopoExtrapolation::Head;  // MNE's extrapolate="head", as for EEG
    TopoInterpolator field({{0.0, 0.6}, {-0.6, 0.0}, {0.6, 0.0}, {0.0, -0.6}}, {0.0, 0.0}, 1.0, options);
    field.set_values(std::vector<double>{0.0, -1.0, 1.0, 0.0});
    const double atCentre = field.value_at({0.0, 0.0});
    //! [topo_map_usage]
    ok &= expect(topoPng && topoMap.color_max() == 2.0 && std::abs(atCentre) < 1e-6, "the topomap is symmetric around 0 and zero between opposite sensors");

    //! [average_layout_usage]
    // One tile per channel at its layout position, as plot_evoked_topo arranges them
    AverageTile tile;
    tile.box = AverageLayout::box_at({0.5, 0.25});
    tile.name = "EEG 001";
    tile.columns = 100;
    tile.traces.push_back({std::vector<double>(100, 0.5), Color{0, 80, 180}});
    AverageLayout topo;
    topo.set_tiles({tile});
    //! [average_layout_usage]
    ok &= expect(topo.tile_at(topo.tiles()[0].box.center()) == 0, "the tile is found at its centre");

    //! [settings_form_usage]
    // A settings panel described once; FormView draws and edits it in every backend
    SettingsForm form("Averaging");
    form.add_int("trials", "Number of trials", 10, 1, 1000, 1, {}, "General");
    form.add_bool("baseline", "Baseline correction", false, "Baseline");
    SettingField from;
    from.key = "baseline_from";
    from.kind = SettingField::Kind::Int;
    from.label = "From";
    from.unit = " ms";
    from.minimum = -1000;
    from.maximum = 0;
    from.group = "Baseline";
    from.enabled_if = "baseline";
    form.add(from);
    int heard = 0;
    form.add_listener([&heard](const std::string&, const std::optional<SettingValue>&) {
        ++heard;
    });
    form.set_value("trials", 5000);
    //! [settings_form_usage]
    ok &= expect(form.get<int>("trials") == 1000 && heard == 1, "a value beyond the range is clamped and heard once");
    ok &= expect(!form.is_enabled("baseline_from"), "the baseline range waits for the baseline switch");

    //! [panel_usage]
    // A tool panel holds its state and rules once; PanelView shows it in every backend and it is stored through a
    // SettingsStore
    std::vector<mne::Compensation> comps(2);
    comps[0].kind = 1;
    comps[1].kind = 3;
    CompensatorPanel compensators;
    int grade = -1;
    compensators.set_selection_callback([&grade](int to) {
        grade = to;
    });
    compensators.set_compensators(comps);
    compensators.form().set_value(CompensatorPanel::field_key(3), true);
    MemorySettingsStore settings;
    compensators.save(settings, "ex_viz_figures");
    //! [panel_usage]
    ok &= expect(grade == 3 && compensators.selected() == 3, "a click on a compensator's check box chooses its grade");

    //! [panel_view_usage]
    // One view shows any panel - its form, item lists and figure - in a qt::RenderSurfaceView, an SDL window or a tile
    auto shownPanel = std::make_shared<CompensatorPanel>();
    shownPanel->set_compensators(comps);
    PanelView panelView(shownPanel);
    panelView.resize(RenderSurfaceSize{320, 200, 320, 200, 1.0});
    //! [panel_view_usage]
    ok &= expect(panelView.figure_view() == nullptr && panelView.form_rect().height == 200.0, "PanelView gives a panel without a figure the whole view");

    //! [font_library_usage]
    // Text in the bundled Source Sans 3, laid out with the metrics of what is drawn; without RasterOptions::fonts
    // the bitmap font draws, as above
    const std::shared_ptr<const FontLibrary> fonts = FontLibrary::shared();
    const FontTextMetrics fontMetrics(fonts);
    const DisplayList typeset = plot.render(480, 320, fontMetrics, Font{"", 0.0, 13.0});
    RasterOptions fontOptions;
    fontOptions.fonts = fonts.get();
    const Expected<void> typesetPng = to_raster(typeset, fontOptions).save_png(dir / "plot_fonts.png");
    //! [font_library_usage]
    //! [font_face_usage]
    // One face: glyphs, advances and pair kerning in font units
    const std::shared_ptr<const FontFace> face = FontLibrary::sans();
    const std::uint32_t t = face->glyph_index(U'T');
    const double kerning = face->kerning(t, face->glyph_index(U'o')) * 13.0 / face->units_per_em(); // pixels at 13 px
    //! [font_face_usage]
    //! [system_fonts_usage]
    // Installed fonts, found without a font service; FontLibrary falls back to them
    const std::shared_ptr<const FontFace> installed = SystemFonts::shared()->face(Font{});
    //! [system_fonts_usage]
    ok &= expect(typesetPng && face->family() == "Source Sans 3" && kerning < 0.0, "text is typeset in the bundled font, kerned");
    std::println("        installed UI font: {}", installed ? installed->family() : std::string("none"));

    //! [figure_writer_usage]
    // Figures of examples: with MNE_CPP_FIGURE_DIR set they are written there as NN_<name>.png with their caption,
    // rendered at twice their size with the bundled fonts; otherwise nothing is written
    FigureWriter::save(typeset, "line_chart", "A 5 Hz sine on a LineChart, typeset in the bundled Source Sans 3.");
    // A figure that places data in space writes where it puts them next to it, for the check against the anatomy
    FigurePlacement topoPlacement;
    for (const SensorLayout::Sensor& sensor : topoMap.sensors()) {
        topoPlacement.add("sensor").on_layout(sensor.position.x, sensor.position.y).with_name(sensor.name);
    }
    topoPlacement.save(FigureWriter::save(topoMap.picture(480, 400, fontMetrics, Font{"", 0.0, 13.0}), "topo_map",
                                          "TopoMapFigure of a left-right gradient over six EEG sensors, interpolated as mne.viz.plot_topomap does."));
    //! [figure_writer_usage]

    //! [brain_snapshot_usage]
    // A 3-D brain scene rendered on the CPU, without a window system or GPU: two hemispheres in a translucent head
    BrainSnapshot brain;
    brain.set_surface("lh_pial", MeshFactory::createSphere(Eigen::Vector3f(-0.032f, 0.f, 0.f), 0.03f, Color{200, 190, 180}, 3));
    brain.set_surface("rh_pial", MeshFactory::createSphere(Eigen::Vector3f(0.032f, 0.f, 0.f), 0.03f, Color{200, 190, 180}, 3));
    const std::shared_ptr<BrainSurface> head = MeshFactory::createSphere(Eigen::Vector3f::Zero(), 0.085f, Color{230, 190, 160}, 3);
    head->setTissueType(BrainSurface::TissueSkin);
    brain.set_surface("bem_head", head);

    // A source estimate on the left hemisphere: one packed colour per vertex (red in the low byte), opaque where active
    std::shared_ptr<BrainSurface> lh = brain.surfaces().at("lh_pial");
    const Eigen::MatrixX3f positions = lh->vertexPositions();
    std::vector<std::uint32_t> activity(static_cast<std::size_t>(positions.rows()), 0u);
    for (Eigen::Index v = 0; v < positions.rows(); ++v) {
        const double distance = (positions.row(v).transpose() - Eigen::Vector3f(-0.045f, 0.01f, 0.025f)).norm();
        if (distance < 0.03) {
            const Color c = map_color(Colormap::Hot, 1.0 - 0.6 * distance / 0.03);
            activity[static_cast<std::size_t>(v)] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (0xFFu << 24);
        }
    }
    lh->applySourceEstimateColors(activity);

    // As a pane of the brain view: source estimate colours, the head as a translucent shell, the perspective
    // camera a little closer than the fitted distance
    brain.view().overlayMode = ModeSourceEstimate;
    brain.view().bemShader = ShaderMode::Holographic;
    brain.view().preset = static_cast<int>(ViewPreset::Perspective);
    brain.view().zoom = 6.f;
    const Image picture = brain.render(480, 360, 2.0);
    FigureWriter::save(picture, "brain_snapshot", "BrainSnapshot of two hemispheres in a translucent head, a source estimate on the left one.");
    //! [brain_snapshot_usage]
    int lit = 0;
    for (int row = 0; row < picture.height; ++row) {
        for (int column = 0; column < picture.width; ++column) {
            lit += picture.pixel(column, row) == Color::black() ? 0 : 1;
        }
    }
    ok &= expect(picture.width == 960 && lit > picture.width * picture.height / 10, "the brain scene is rendered on the CPU");

    std::error_code removeError;
    std::filesystem::remove_all(dir, removeError);
    ok &= expect(!removeError, std::format("the example's files were removed{}", removeError ? ": " + removeError.message() : std::string()));
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
