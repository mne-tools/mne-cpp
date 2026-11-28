//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     itemtreeview.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ItemTreeView shows any toolkit-free viz::ItemTree as a QTreeView.
 */

#ifndef VIZ_QT_ITEMTREEVIEW_H
#define VIZ_QT_ITEMTREEVIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_qt_global.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTreeView>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class ItemTree;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * @brief The Qt view of a viz::ItemTree: its nodes, their expansion and the selection kept in sync both ways, and
 * Delete asking the tree to remove the selected node.
 *
 * @since 3.0.0
 */
class VIZQTSHARED_EXPORT ItemTreeView : public QTreeView
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Shows a tree.
     *
     * @param[in] tree     The tree, shared with its owner.
     * @param[in] parent   Parent widget.
     */
    explicit ItemTreeView(std::shared_ptr<viz::ItemTree> tree, QWidget* parent = nullptr);

    ~ItemTreeView() override;

    //=========================================================================================================
    /**
     * @return The tree.
     */
    viz::ItemTree& tree() const
    {
        return *m_tree;
    }

    //=========================================================================================================
    /**
     * @param[in] node   Id of a node of the tree.
     *
     * @return Its index in the view's model; invalid for unknown ids.
     */
    QModelIndex indexOf(int node) const;

protected:
    //=========================================================================================================
    /**
     * Asks the tree to remove the selected node on Delete or Backspace.
     *
     * @param[in] event   The key event.
     */
    void keyPressEvent(QKeyEvent* event) override;

private:
    class Model;

    void pullExpansion();
    void pullSelection();
    void pushSelection();

    std::shared_ptr<viz::ItemTree> m_tree; /**< The tree. */
    Model* m_model = nullptr;              /**< Qt model of the tree. */
    int m_listener = 0;                    /**< Listener on the tree. */
    bool m_syncing = false;                /**< Whether state is being copied. */
};

} // namespace mne::viz::qt

#endif // VIZ_QT_ITEMTREEVIEW_H
