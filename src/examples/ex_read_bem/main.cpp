//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     Mai, 2015
 * @brief    Read a BEM model from FIFF, write it back and verify the round trip.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/base/log.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * Writes the surfaces of @p bem, from the front, the left and above, as a figure.
 *
 * @param[in] bem    The BEM.
 * @param[in] file   Name of the file it was read from.
 */
void write_bem_figure(const BEMSurfaceSet& bem, const std::string& file)
{
    // Each layer under its brain view key, the outer ones translucent around the inner ones
    struct Layer
    {
        int id;
        const char* key;
        viz::BrainSurface::TissueType tissue;
        viz::Color color;
        const char* name;
    };
    constexpr std::array<Layer, 3> kLayers{{{FIFFV_BEM_SURF_ID_BRAIN, "bem_inner_skull", viz::BrainSurface::TissueInnerSkull, {230, 150, 90, 255}, "inner skull"},
                                            {FIFFV_BEM_SURF_ID_SKULL, "bem_outer_skull", viz::BrainSurface::TissueOuterSkull, {120, 170, 230, 255}, "outer skull"},
                                            {FIFFV_BEM_SURF_ID_HEAD, "bem_head", viz::BrainSurface::TissueSkin, {230, 200, 170, 255}, "head"}}};
    viz::BrainSnapshot snapshot;
    std::string described;
    for (std::size_t i = 0; i < bem.size(); ++i) {
        const BEMSurface& surface = bem[i];
        for (const Layer& layer : kLayers) {
            if (layer.id == surface.id) {
                auto mesh = std::make_shared<viz::BrainSurface>();
                mesh->fromBemSurface(surface, layer.color);
                mesh->setTissueType(layer.tissue);
                snapshot.set_surface(layer.key, mesh);
                described += std::format("{}{} ({} vertices, {} triangles)", described.empty() ? "" : ", ", layer.name, surface.np, surface.ntri);
            }
        }
    }
    if (described.empty()) {
        return;
    }
    snapshot.view().visibility.lh = snapshot.view().visibility.rh = false;
    snapshot.view().bemShader = viz::ShaderMode::Holographic;

    const viz::Font font{"", 0.0, 13.0};
    constexpr double kView = 320.0;
    constexpr double kHeight = 340.0;
    constexpr double kTitle = 30.0;
    viz::Canvas canvas(3.0 * kView, kTitle + kHeight, viz::Color::black());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<viz::ViewPreset, const char*>, 3> views{{{viz::ViewPreset::Front, "from the front"}, {viz::ViewPreset::Left, "from the left"}, {viz::ViewPreset::Top, "from above"}}};
    for (std::size_t v = 0; v < views.size(); ++v) {
        snapshot.view().preset = static_cast<int>(views[v].first);
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        canvas.draw_image(viz::Rect{static_cast<double>(v) * kView, kTitle, kView, kHeight}, image, true);
        canvas.set_pen(viz::Color{230, 230, 230});
        canvas.draw_text(viz::Rect{static_cast<double>(v) * kView, 0.0, kView, kTitle}, viz::Align::Center, views[v].second);
    }
    viz::FigureWriter::save(canvas.take(), "bem_surfaces",
                            std::format("The BEM surfaces of {} as read back from the written copy, {}, from the front, the left and above.", file, described));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the program.
 * By default, main has the storage class extern.
 *
 * @param[in] argc (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Read BEM Example");
    parser.addHelpOption();
    QCommandLineOption bemFileInOption("bem", "Path to BEM <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif");
    QCommandLineOption bemFileOutOption("bemOut", "Path to BEM <file>, which is to be written.", "file", QDir::temp().filePath("ex_read_bem-bem.fif"));

    //    QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif"
    //    QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-all-src.fif"
    //    QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-bem-sol.fif"
    //    QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-bem.fif"

    parser.addOption(bemFileInOption);
    parser.addOption(bemFileOutOption);
    parser.process(app);

    // Read the BEM
    BEMSurfaceSet t_Bem(parser.value(bemFileInOption).toStdU16String());

    if (t_Bem.size() > 0) {
        Log::debug("Loaded BEM");
        Log::debug("t_Bem[0].tri_nn: {} {} {}", t_Bem[0].tri_nn(0, 0), t_Bem[0].tri_nn(0, 1), t_Bem[0].tri_nn(0, 2));
        Log::debug("t_Bem[0].tri_nn: {} {} {}", t_Bem[0].tri_nn(2, 0), t_Bem[0].tri_nn(2, 1), t_Bem[0].tri_nn(2, 2));
        Log::debug("t_Bem[0].rr: {} {} {}", t_Bem[0].rr(2, 0), t_Bem[0].rr(2, 1), t_Bem[0].rr(2, 2));
    }

    // Write the BEM
    if (auto written = t_Bem.write(parser.value(bemFileOutOption).toStdU16String()); !written) {
        Log::critical("{}", written.error().what());
        return 1;
    }

    BEMSurfaceSet t_BemTest(parser.value(bemFileOutOption).toStdU16String());

    if (t_BemTest.size() > 0) {
        Log::debug("Loaded written BEM");
        Log::debug("t_BemTest[0].tri_nn: {} {} {}", t_BemTest[0].tri_nn(0, 0), t_BemTest[0].tri_nn(0, 1), t_BemTest[0].tri_nn(0, 2));
        Log::debug("t_BemTest[0].tri_nn: {} {} {}", t_BemTest[0].tri_nn(2, 0), t_BemTest[0].tri_nn(2, 1), t_BemTest[0].tri_nn(2, 2));
        Log::debug("t_BemTest[0].rr: {} {} {}", t_BemTest[0].rr(2, 0), t_BemTest[0].rr(2, 1), t_BemTest[0].rr(2, 2));
    }

    if (viz::FigureWriter::enabled()) {
        write_bem_figure(t_BemTest, QFileInfo(parser.value(bemFileInOption)).fileName().toStdString());
    }

    return t_BemTest.size() == t_Bem.size() && t_Bem.size() > 0 ? 0 : 1;
}
