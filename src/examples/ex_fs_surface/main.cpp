//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Load the pial, inflated, original and white FreeSurfer surfaces of a subject and show them in 3D.
 *
 * The surfaces are objects of a BrainSceneTree shown by the toolkit-free BrainSceneView, in a Qt RenderSurfaceView
 * or, with --backend sdl, in an SDL window.
 *
 * With MNE_CPP_FIGURE_DIR set, the pial, inflated and white surfaces are rendered on the CPU (BrainSnapshot) and
 * written as figures, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string>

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

//=============================================================================================================
/**
 * Renders one surface type of both hemispheres from above and from the left on the CPU and writes the views as
 * figures.
 *
 * @param[in] subject       Subject name.
 * @param[in] subjectPath   FreeSurfer subjects directory.
 * @param[in] type          Surface type, e.g. "pial".
 *
 * @return Whether the surfaces were read and the figure written.
 */
bool writeSurfaceFigure(const std::string& subject, const std::filesystem::path& subjectPath, const std::string& type)
{
    BrainSnapshot snapshot;
    FreeSurferSurfaceSet surfaces(subject, 2, type, subjectPath);
    for (const auto& [hemi, surface] : surfaces.data()) {
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(surface.hemi());
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        snapshot.set_surface(std::format("{}_{}", surface.hemi() == 0 ? "lh" : "rh", type), brainSurface);
    }
    const auto lh = snapshot.surfaces().find("lh_" + type);
    const auto rh = snapshot.surfaces().find("rh_" + type);
    if (lh == snapshot.surfaces().end() || rh == snapshot.surfaces().end()) {
        return false;
    }
    if (type == "inflated") {
        // Inflated hemispheres overlap; the brain view moves them 5 mm apart
        const float lhMaxX = lh->second->maxX();
        const float rhMinX = rh->second->minX();
        lh->second->translateX(-0.0025f - lhMaxX);
        rh->second->translateX(0.0025f - rhMinX);
    }
    snapshot.view().surfaceType = type;
    snapshot.set_background(Color::white());

    // From above and from the left, side by side
    constexpr int kWidth = 480;
    constexpr int kHeight = 400;
    constexpr double kScale = 2.0;
    std::array<Image, 2> views;
    const std::array<ViewPreset, 2> presets = {ViewPreset::Top, ViewPreset::Left};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(presets[i]);
        views[i] = snapshot.render(kWidth, kHeight, kScale);
    }
    RasterImage figure(views[0].width + views[1].width, views[0].height, RGB{255, 255, 255});
    for (std::size_t i = 0; i < views.size(); ++i) {
        const int left = static_cast<int>(i) * views[0].width;
        for (int y = 0; y < views[i].height; ++y) {
            for (int x = 0; x < views[i].width; ++x) {
                const Color c = views[i].pixel(x, y);
                figure.set_pixel(left + x, y, RGB{c.r, c.g, c.b});
            }
        }
    }
    const std::filesystem::path written = FigureWriter::save(
        figure, type, std::format("The {} surfaces of both hemispheres of '{}' from above and from the left, rendered on the CPU.", type, subject));
    return !written.empty();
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
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    // Command Line Parser
    CommandLineParser parser("FreeSurfer Surface Example");
    parser.add_help_option();
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_fs_surface", MNE_CPP_VERSION);

    int hemi = to_int(parser.value("hemi")).value_or(0);
    std::string subject = parser.value("subject");
    std::string subjectPath = parser.value("subjectPath");

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        bool written = true;
        for (const char* type : {"pial", "inflated", "white"}) {
            written &= writeSurfaceFigure(subject, path_from_utf8(subjectPath), type);
        }
        if (!written) {
            Log::critical("Cannot read the surfaces of {} in {}", subject, subjectPath);
        }
        return written ? 0 : 1;
    }

    //
    // pial
    //
    FreeSurferSurfaceSet tSurfSetPial(subject, hemi, "pial", path_from_utf8(subjectPath));

    //! [brain_scene_tree_usage]
    // The surfaces as objects of a scene tree, shown by the toolkit-free brain scene view in a window of either
    // backend: --backend qt (default) or sdl
    BrainSceneTree model;
    // The window host of the backend: its event loop runs the tasks the view hands over from its loading threads
    const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), "MNE-CPP brain scene");
    if (!host) {
        return 1;
    }
    BrainSceneView view(host_dispatcher(*host));
    view.setTree(&model);
    view.setActiveSurface("pial");
    //! [brain_scene_tree_usage]

    for (auto it = tSurfSetPial.data().cbegin(); it != tSurfSetPial.data().cend(); ++it) {
        std::string sHemi = (it->second.hemi() == 0) ? "lh" : "rh";
        model.addSurface(subject, sHemi, "pial", it->second);
    }

    //
    // inflated
    //
    FreeSurferSurfaceSet tSurfSetInflated(subject, hemi, "inflated", path_from_utf8(subjectPath));
    for (auto it = tSurfSetInflated.data().cbegin(); it != tSurfSetInflated.data().cend(); ++it) {
        std::string sHemi = (it->second.hemi() == 0) ? "lh" : "rh";
        model.addSurface(subject, sHemi, "inflated", it->second);
    }

    //
    // orig
    //
    FreeSurferSurfaceSet tSurfSetOrig(subject, hemi, "orig", path_from_utf8(subjectPath));
    for (auto it = tSurfSetOrig.data().cbegin(); it != tSurfSetOrig.data().cend(); ++it) {
        std::string sHemi = (it->second.hemi() == 0) ? "lh" : "rh";
        model.addSurface(subject, sHemi, "orig", it->second);
    }

    //
    // white
    //
    FreeSurferSurfaceSet tSurfSetWhite(subject, hemi, "white", path_from_utf8(subjectPath));
    for (auto it = tSurfSetWhite.data().cbegin(); it != tSurfSetWhite.data().cend(); ++it) {
        std::string sHemi = (it->second.hemi() == 0) ? "lh" : "rh";
        model.addSurface(subject, sHemi, "white", it->second);
    }

    return run_window(*host, view);
}
