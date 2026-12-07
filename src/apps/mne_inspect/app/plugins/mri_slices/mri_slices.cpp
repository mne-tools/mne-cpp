//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     mri_slices.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 *
 * @brief    MriSlicesPlugin implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/mri/mri.h>
#include "mri_slices.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFileInfo>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MRISLICESPLUGIN;
using namespace mne::viz;
using namespace mne;


//=============================================================================================================

MriSlicesPlugin::MriSlicesPlugin(QObject* parent)
: QObject(parent)
{
}

//=============================================================================================================

MriSlicesPlugin::~MriSlicesPlugin()
{
    if (m_scene) {
        m_scene->removeListener(m_sceneListener);
    }
}

//=============================================================================================================

std::array<QString, 3> MriSlicesPlugin::sceneLayerIds()
{
    return {
        QStringLiteral("mri_axial"),
        QStringLiteral("mri_coronal"),
        QStringLiteral("mri_sagittal"),
    };
}

//=============================================================================================================

bool MriSlicesPlugin::loadVolume(const QString& path)
{
    const QString lower = path.toLower();
    const bool supported =
        lower.endsWith(QStringLiteral(".mgh")) ||
        lower.endsWith(QStringLiteral(".mgz")) ||
        lower.endsWith(QStringLiteral(".nii")) ||
        lower.endsWith(QStringLiteral(".nii.gz"));
    if (!supported) {
        Log::warning("MriSlicesPlugin::loadVolume: unsupported format {} \u2014 supported: .mgh, .mgz, .nii, .nii.gz", path.toStdString());
        return false;
    }

    auto vol = std::make_unique<MRIVolume>();
    if (!vol->read(path.toStdString()) || !vol->isValid()) {
        Log::warning("MriSlicesPlugin::loadVolume: failed to read {}", path.toStdString());
        return false;
    }

    m_volume = std::move(vol);
    m_sourcePath = path;
    m_crosshair = volumeCenter();
    rebuildSlices();
    emit volumeChanged();
    emit crosshairChanged(QVector3D(m_crosshair.x(), m_crosshair.y(), m_crosshair.z()));
    return true;
}

//=============================================================================================================

bool MriSlicesPlugin::setVolume(std::unique_ptr<MRIVolume> volume)
{
    if (!volume || !volume->isValid()) {
        Log::warning("MriSlicesPlugin::setVolume: rejecting null / invalid volume");
        return false;
    }

    m_volume = std::move(volume);
    m_sourcePath.clear();
    m_crosshair = volumeCenter();
    rebuildSlices();
    emit volumeChanged();
    emit crosshairChanged(QVector3D(m_crosshair.x(), m_crosshair.y(), m_crosshair.z()));
    return true;
}

//=============================================================================================================

void MriSlicesPlugin::setCrosshair(const Eigen::Vector3f& rasPoint)
{
    if ((rasPoint - m_crosshair).norm() < 1e-6f) {
        return;
    }
    m_crosshair = rasPoint;
    rebuildSlices();
    emit crosshairChanged(QVector3D(m_crosshair.x(), m_crosshair.y(), m_crosshair.z()));
}

//=============================================================================================================

void MriSlicesPlugin::setCrosshair(const QVector3D& rasPoint)
{
    setCrosshair(Eigen::Vector3f(rasPoint.x(), rasPoint.y(), rasPoint.z()));
}

//=============================================================================================================

void MriSlicesPlugin::setVoxelOfInterest(const QVector3D& worldPosition)
{
    setCrosshair(worldPosition);
}

//=============================================================================================================

Eigen::Vector3f MriSlicesPlugin::voxelFromWorld(const QVector3D& worldPosition) const
{
    if (!m_volume) {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        return Eigen::Vector3f(nan, nan, nan);
    }
    const Eigen::Matrix4f ras2vox = m_volume->computeVox2RasTkr().inverse();
    const Eigen::Vector4f w(worldPosition.x(), worldPosition.y(), worldPosition.z(), 1.0f);
    const Eigen::Vector4f v = ras2vox * w;
    return Eigen::Vector3f(v.x(), v.y(), v.z());
}

//=============================================================================================================

float MriSlicesPlugin::intensityAt(const QVector3D& worldPosition) const
{
    if (!m_volume) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const Eigen::Vector3f voxF = voxelFromWorld(worldPosition);
    const int ix = static_cast<int>(std::lround(voxF.x()));
    const int iy = static_cast<int>(std::lround(voxF.y()));
    const int iz = static_cast<int>(std::lround(voxF.z()));
    const int nx = m_volume->dimX();
    const int ny = m_volume->dimY();
    const int nz = m_volume->dimZ();
    if (ix < 0 || iy < 0 || iz < 0 || ix >= nx || iy >= ny || iz >= nz) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const std::vector<float> data = m_volume->voxelDataAsFloat();
    const std::size_t idx = (static_cast<std::size_t>(iz) * static_cast<std::size_t>(ny) + static_cast<std::size_t>(iy)) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(ix);
    if (idx >= data.size()) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return data[idx];
}

//=============================================================================================================

void MriSlicesPlugin::attachScene(SceneState* scene)
{
    if (m_scene == scene) {
        return;
    }

    if (m_scene) {
        m_scene->removeListener(m_sceneListener);
        for (const QString& id : sceneLayerIds()) {
            m_scene->removeLayer(id.toStdString());
        }
    }

    m_scene = scene;

    if (m_scene) {
        SceneState::Listener listener;
        listener.picked = [this](const PickResult& pick) {
            handlePick(pick);
        };
        m_sceneListener = m_scene->addListener(std::move(listener));
        publishToScene();
    }
}

//=============================================================================================================

void MriSlicesPlugin::handlePick(const PickResult& pick)
{
    if (pick.kind != PickKind::MriVoxel) {
        return;
    }
    setCrosshair(pick.world);
}

//=============================================================================================================

Eigen::Vector3f MriSlicesPlugin::volumeCenter() const
{
    if (!m_volume) {
        return Eigen::Vector3f::Zero();
    }
    const Eigen::Matrix4f vox2ras = m_volume->computeVox2RasTkr();
    const Eigen::Vector4f vc(m_volume->dimX() * 0.5f,
                             m_volume->dimY() * 0.5f,
                             m_volume->dimZ() * 0.5f,
                             1.0f);
    const Eigen::Vector4f ras = vox2ras * vc;
    return Eigen::Vector3f(ras.x(), ras.y(), ras.z());
}

//=============================================================================================================

void MriSlicesPlugin::rebuildSlices()
{
    for (auto& s : m_slices) {
        s.reset();
    }

    if (!m_volume) {
        publishToScene();
        return;
    }

    // The axial, coronal and sagittal slices through the crosshair
    std::vector<MRISliceObject> ortho = MRISliceObject::orthogonal(*m_volume, m_crosshair);
    if (ortho.size() != 3) {
        Log::warning("MriSlicesPlugin: unexpected ortho slice count {}", ortho.size());
        publishToScene();
        return;
    }
    for (std::size_t i = 0; i < ortho.size(); ++i) {
        m_slices[i] = std::make_unique<MRISliceObject>(std::move(ortho[i]));
    }
    publishToScene();
}

//=============================================================================================================

void MriSlicesPlugin::publishToScene()
{
    if (!m_scene) {
        return;
    }

    const std::array<QString, 3> ids = sceneLayerIds();
    const std::array<const char*, 3> names{
        "MRI Axial", "MRI Coronal", "MRI Sagittal"};

    for (int i = 0; i < 3; ++i) {
        if (!m_slices[i]) {
            m_scene->removeLayer(ids[i].toStdString());
            continue;
        }
        SceneLayer layer;
        layer.id = ids[i].toStdString();
        layer.displayName = names[i];
        layer.kind = SceneLayerKind::MRISlice;
        layer.drawOrder = i;
        // Non-owning shared_ptr: the plugin retains ownership of the object.
        MRISliceObject* raw = m_slices[i].get();
        layer.payload = std::shared_ptr<void>(raw, [](void*) {});
        m_scene->addLayer(std::move(layer));
    }
}
