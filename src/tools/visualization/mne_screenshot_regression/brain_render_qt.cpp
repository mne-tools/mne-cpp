//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Renders FreeSurfer surfaces offscreen with the brain view of mne_viz_qt (BrainView::savePng()).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_render.h"

#include <mne/viz/backends/qt/3d/model/braintreemodel.h>
#include <mne/viz/backends/qt/3d/view/brainview.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string renderBrainScreenshot(int& argc,
                                  char** argv,
                                  const std::string& subject,
                                  const std::vector<HemisphereSurface>& surfaces,
                                  const std::filesystem::path& out,
                                  int width,
                                  int height)
{
    const QApplication app(argc, argv);
    BrainTreeModel model;
    BrainView view;
    view.setModel(&model);

    // After setModel, so that rowsInserted reaches the view
    const QString subjectName = QString::fromStdString(subject);
    for (const HemisphereSurface& hemisphere : surfaces) {
        const QString hemi = QString::fromStdString(hemisphere.hemi);
        if (hemisphere.surface) {
            model.addSurface(subjectName, hemi, QStringLiteral("white"), *hemisphere.surface);
        }
        if (hemisphere.annotation) {
            model.addAnnotation(subjectName, hemi, *hemisphere.annotation);
        }
    }
    return view.savePng(out, width, height, "white") ? std::string() : std::string("offscreen render failed.");
}
