//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December, 2016
 * @brief    Implements the mne_dipole_fit application.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <fstream>
#include <memory>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the mne_dipole_fit application.
 * By default, main has the storage class extern.
 *
 * @param[in] argc  (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv  (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */
int main(int argc, char* argv[])
{
    // #ifdef STATICBUILD
    // Q_INIT_RESOURCE(mne_disp3d);
    // #endif

    // Qt only for the viewer: the application object exists when --gui is given
    bool guiRequested = false;
    for (int index = 1; index < argc; ++index) {
        if (std::string_view(argv[index]) == "--gui") {
            guiRequested = true;
            break;
        }
    }
    auto app = guiRequested ? std::make_unique<QApplication>(argc, argv) : nullptr;
    if (app) {
        app->setApplicationName("mne_dipole_fit");
        app->setApplicationVersion(PROGRAM_VERSION);
    }

    DipoleFitSettings settings(&argc, argv);
    if (settings.measname.empty() || (!settings.include_meg && !settings.include_eeg)) {
        return 1;
    }
    if (settings.dipname.empty() && settings.bdipname.empty()) {
        Log::critical("Output file name missing. Please use the --dip or --bdip options to do this.");
        return 1;
    }
    if (!std::ifstream(mne::path_from_utf8(settings.measname)).is_open()) {
        Log::critical("Measurement data file is not readable: {}", settings.measname);
        return 1;
    }

    DipoleFit dipFit(&settings);
    Dipole set = dipFit.calculateFit();
    if (set.size() == 0) {
        Log::critical("Dipole fitting failed: no dipoles were fitted.");
        return 1;
    }

    // The tree outlives the view that shows it, the view the widget that draws it
    std::unique_ptr<BrainSceneTree> pModel;
    std::unique_ptr<BrainSceneView> pView;
    std::unique_ptr<RenderSurfaceView> pViewer;
    if (settings.gui && app) {
        pModel = std::make_unique<BrainSceneTree>();
        pView = std::make_unique<BrainSceneView>(queued_dispatcher(app.get()));
        pViewer = std::make_unique<RenderSurfaceView>();
        pModel->addDipoles(set);

        // Load brain surface if available
        if (!settings.bemname.empty()) {
            BEMSurfaceSet bem(mne::path_from_utf8(settings.bemname));
            for (std::size_t i = 0; i < bem.size(); ++i) {
                pModel->addBemSurface("Subject", "BEM", bem[i]);
            }
        }

        pView->setTree(pModel.get());
        // The BEM as translucent shells, so that the dipoles inside stay visible
        pView->setBemShaderMode("Holographic");
        pViewer->setClient(pView.get());
        pViewer->resize(800, 600);
        pViewer->show();
    }

    /*
     * Saving...
     */
    if (!settings.dipname.empty() && !set.save_dipoles_dip(mne::path_from_utf8(settings.dipname))) {
        Log::critical("Dipoles could not be saved to {}.", settings.dipname);
        return 1;
    }
    if (!settings.bdipname.empty() && !set.save_dipoles_bdip(mne::path_from_utf8(settings.bdipname))) {
        Log::critical("Dipoles could not be saved to {}.", settings.bdipname);
        return 1;
    }

    return pViewer ? app->exec() : 0;
}
