//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_view_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq view in a Qt window (viz_qt), for builds without viz_sdl.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_view.h"

#include <mne/viz/backends/qt/kit/render_surface_view.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <print>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int runAcqView(int& argc, char** argv, AcquisitionDevice& device, double window, double duration, const std::string& screenshot)
{
    const QApplication app(argc, argv);
    AcqView view(device, window);
    if (const std::string error = view.open(); !error.empty()) {
        std::print(stderr, "mne_acq: {}\n", error);
        return 2;
    }
    RenderSurfaceView surface;
    surface.setWindowTitle(QString::fromStdString(view.title()));
    surface.resize(1200, 700);
    surface.setClient(&view.browser());
    surface.show();

    if (const std::string error = view.start(); !error.empty()) {
        std::print(stderr, "mne_acq: {}\n", error);
        return 2;
    }
    bool shotSaved = true;
    const auto startTime = std::chrono::steady_clock::now();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        view.poll();
        const bool timeUp = duration > 0.0 && std::chrono::steady_clock::now() - startTime >= std::chrono::duration<double>(duration);
        if (view.ended() || timeUp || !surface.isVisible()) {
            timer.stop();
            shotSaved = screenshot.empty() || view.save_screenshot(screenshot, surface.width(), surface.height());
            QCoreApplication::quit();
        }
    });
    timer.start(33);
    QApplication::exec();
    device.close();

    if (!shotSaved) {
        std::print(stderr, "mne_acq: cannot write {}\n", screenshot);
        return 2;
    }
    std::print("Showed {} samples\n", view.samples());
    return 0;
}
