//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_window_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A brain scene of the examples in a Qt window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QElapsedTimer>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int show_brain_scene_qt(mne::viz::BrainSceneView& view, int frames)
{
    // A Qt example has its application already
    int argc = 1;
    char name[] = "mne_brain_scene";
    char* argv[] = {name, nullptr};
    std::unique_ptr<QApplication> own;
    if (!QApplication::instance()) {
        own = std::make_unique<QApplication>(argc, argv);
    }
    //! [brain_scene_view_qt_usage]
    mne::viz::qt::RenderSurfaceView surface; // a QRhiWidget showing any render surface client
    surface.setWindowTitle(QStringLiteral("MNE-CPP brain scene (Qt)"));
    surface.resize(960, 640);
    surface.setClient(&view);
    surface.show();
    //! [brain_scene_view_qt_usage]
    if (frames >= 0) {
        // Close after the frames, or after five seconds where the platform draws none (offscreen)
        QElapsedTimer clock;
        clock.start();
        QTimer* poll = new QTimer(&surface);
        QObject::connect(poll, &QTimer::timeout, &surface, [&]() {
            if (surface.frameCount() >= frames || clock.elapsed() > 5000) {
                QApplication::quit();
            }
        });
        poll->start(20);
    }
    const int result = QApplication::exec();
    surface.setClient(nullptr);
    return result;
}
