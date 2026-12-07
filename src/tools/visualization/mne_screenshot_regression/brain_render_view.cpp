//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Renders FreeSurfer surfaces offscreen in the brain view (mne::viz::BrainSceneView::savePng()).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_render.h"

#include <mne/viz/viz.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string renderBrainView(const std::string& subject,
                            const std::vector<HemisphereSurface>& surfaces,
                            const std::filesystem::path& out,
                            int width,
                            int height)
{
    BrainSceneTree tree;
    BrainSceneView view;
    view.setTree(&tree);

    // After setTree, so that the view builds what the tree adds
    for (const HemisphereSurface& hemisphere : surfaces) {
        if (hemisphere.surface) {
            tree.addSurface(subject, hemisphere.hemi, "white", *hemisphere.surface);
        }
        if (hemisphere.annotation) {
            tree.addAnnotation(subject, hemisphere.hemi, *hemisphere.annotation);
        }
    }
    return view.savePng(out, width, height, "white") ? std::string() : std::string("offscreen render failed.");
}
