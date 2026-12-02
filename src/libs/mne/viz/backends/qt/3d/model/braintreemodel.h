//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     braintreemodel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    QStandardItemModel hierarchy that organises every 3-D scene object (surfaces, sensors, sources, networks) for a QTreeView.
 *
 * BrainTreeModel is the single source of truth for what is in the
 * scene: each renderable owns a @ref mne::viz::qt::AbstractTreeItem "AbstractTreeItem"-derived row
 * and exposes its visibility, transform, colour and alpha through
 * the standard Qt item-data roles. The tree is structured by
 * subject &rarr; modality &rarr; instance so a multi-subject study can
 * be browsed and toggled from a single side-panel.
 *
 * BrainView listens to @c dataChanged / @c rowsInserted on the
 * model, rebuilds its scene-map entries on the fly and pushes the
 * resulting render-state into the QRhi pipeline &mdash; no other
 * controller needs to know that a surface was added or hidden.
 */

#ifndef BRAINTREEMODEL_H
#define BRAINTREEMODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../../viz_qt_global.h"
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/core/dig_point.h>
#include <mne/connectivity/network/connectivity_network.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QStandardItemModel>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <span>
#include <vector>

namespace mne
{
class InvEcdSet;
}

namespace mne::viz::qt
{

class NetworkTreeItem;
class SurfaceTreeItem;
class BemTreeItem;

/**
 * @brief Hierarchical item model organizing all 3-D scene objects (surfaces, sensors, sources, networks) for QTreeView.
 */
class VIZQTSHARED_EXPORT BrainTreeModel : public QStandardItemModel
{
    Q_OBJECT
public:
    explicit BrainTreeModel(QObject* parent = nullptr);
    ~BrainTreeModel() override = default;

    // Helper functions to populate the tree
    SurfaceTreeItem* addSurface(const QString& subject, const QString& hemi, const QString& surfType, const mne::FreeSurferSurface& surface);

    // Add annotation to an existing surface item? Or separate item?
    // Usually annotation is property of a surface or child of surface.
    // Let's attach it to the surface item for now or find the surface item and update it.
    bool addAnnotation(const QString& subject, const QString& hemi, const mne::FreeSurferAnnotation& annotation);

    // Add BEM surface
    BemTreeItem* addBemSurface(const QString& subject, const QString& bemName, const mne::BEMSurface& bemSurf);

    // Helpers to populate the tree
    // Takes ownership of the sensor items and files them under a new checkable group item named @p type
    void addSensors(const QString& type, std::vector<std::unique_ptr<QStandardItem>> items);
    void addDipoles(const mne::InvEcdSet& set);

    // Add digitizer points with proper categorization (Cardinal, HPI, EEG, Extra)
    void addDigitizerData(std::span<const mne::DigPoint> digitizerPoints);

    // Add source space points
    void addSourceSpace(const mne::SourceSpaces& srcSpace);

    // Add connectivity network
    NetworkTreeItem* addNetwork(const mne::ConnectivityNetwork& network, const QString& name = "Network");

private:
    // Helpers to find specific items
    QStandardItem* getSubjectItem(const QString& subject);
};

} // namespace mne::viz::qt

#endif // BRAINTREEMODEL_H
