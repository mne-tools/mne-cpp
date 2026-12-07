//=============================================================================================================
/**
 * @file     shot_scene_only.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 *
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * Copyright (C) 2026, Christoph Dinh. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided
 * that the following conditions are met:
 *     * Redistributions of source code must retain the above copyright notice, this list of conditions and
 *       the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright notice, this list of conditions
 *       and the following disclaimer in the documentation and/or other materials provided with the
 *       distribution.
 *     * Neither the name of MNE-CPP authors nor the names of its contributors may be used to endorse or
 *       promote products derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
 * ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
 * TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
 * ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * @brief    "scene_only" shot kind: the multimodal brain scene of MNE Inspect without its window.
 *
 *           Builds the demo scene of the mne_inspect_app shots (the MRI slab cut by the three orthogonal slices and
 *           the four-array electrode montage) in a toolkit-free mne::viz::BrainSceneView and renders it with the
 *           software renderer (BrainSceneView::snapshot()), the frame description every backend draws. Unlike
 *           the app shots, whose 3-D view the offscreen platform cannot draw (no QRhi), this shows the scene itself,
 *           identically on every platform. Setup keys: "panes" (1 or 4, default 1), "mri_dim" (voxels per side of
 *           the slab, default 48), "focus_size" (metres the camera frames, default 0.11).
 */

#include "shot_capture.h"
#include "shot_kinds.h"

#include "fixtures/inspect_demo_fixtures.h"

#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

#include <QImage>
#include <QJsonObject>
#include <QString>

#include <Eigen/Core>

#include <cstring>
#include <memory>
#include <vector>

namespace DOCSHOTS
{

bool renderSceneOnly(const ShotSpec& spec, const QString& outPath, bool& skipped, QString& err)
{
    using namespace mne::viz;
    skipped = false;

    const int panes = spec.setup.value(QStringLiteral("panes")).toInt(1);
    const int mriDim = spec.setup.value(QStringLiteral("mri_dim")).toInt(48);
    const float focusSize = static_cast<float>(spec.setup.value(QStringLiteral("focus_size")).toDouble(0.11));
    if (panes != 1 && panes != 4) {
        err = QStringLiteral("scene_only: \"panes\" must be 1 or 4, not %1").arg(panes);
        return false;
    }

    const std::unique_ptr<mne::MRIVolume> volume = MNEINSPECT::demoMriSlab(mriDim);
    if (!volume || !volume->isValid()) {
        err = QStringLiteral("scene_only: demoMriSlab() produced an invalid MRIVolume");
        return false;
    }
    const std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(*volume, Eigen::Vector3f::Zero());
    ElectrodeObject electrodes;
    electrodes.setImplantation(MNEINSPECT::demoFourArrayMontage());

    BrainSceneView view;
    for (std::size_t i = 0; i < slices.size(); ++i) {
        view.setSlice(static_cast<int>(i), &slices[i]);
    }
    view.setElectrodes(&electrodes);
    view.setCameraFocusOverride(Eigen::Vector3f::Zero(), focusSize);
    if (panes == 4) {
        view.setViewCount(4);
    } else {
        view.showSingleView();
    }

    const Image frame = view.snapshot(spec.size.width(), spec.size.height());
    if (frame.width != spec.size.width() || frame.height != spec.size.height()) {
        err = QStringLiteral("scene_only: the software renderer drew no %1x%2 frame").arg(spec.size.width()).arg(spec.size.height());
        return false;
    }
    QImage image(frame.width, frame.height, QImage::Format_RGBA8888);
    for (int y = 0; y < frame.height; ++y) {
        std::memcpy(image.scanLine(y), frame.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.width) * 4,
                    static_cast<std::size_t>(frame.width) * 4);
    }
    return savePng(image, outPath, err);
}

} // namespace DOCSHOTS
