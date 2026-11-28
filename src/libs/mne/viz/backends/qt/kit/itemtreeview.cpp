//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     itemtreeview.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ItemTreeView class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "itemtreeview.h"
#include <mne/viz/models/item_tree.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAbstractItemModel>
#include <QItemSelectionModel>
#include <QKeyEvent>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The nodes of the tree as a Qt item model; the internal id of an index is the node id. */
class ItemTreeView::Model : public QAbstractItemModel
{
public:
    Model(const ItemTree& tree, QObject* parent)
    : QAbstractItemModel(parent)
    , m_tree(tree)
    {
    }

    QModelIndex index(int row, int column, const QModelIndex& parent) const override
    {
        if (column != 0 || row < 0 || (parent.isValid() && parent.column() != 0)) {
            return {};
        }
        const std::vector<int>& level = m_tree.children(nodeOf(parent));
        if (row >= static_cast<int>(level.size())) {
            return {};
        }
        return createIndex(row, 0, static_cast<quintptr>(level[static_cast<std::size_t>(row)]));
    }

    QModelIndex parent(const QModelIndex& child) const override
    {
        const int node = nodeOf(child);
        return node < 0 || !m_tree.contains(node) ? QModelIndex() : indexOf(m_tree.node(node).parent);
    }

    int rowCount(const QModelIndex& parent) const override
    {
        if (parent.isValid() && parent.column() != 0) {
            return 0;
        }
        return static_cast<int>(m_tree.children(nodeOf(parent)).size());
    }

    int columnCount(const QModelIndex&) const override
    {
        return 1;
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        const int node = nodeOf(index);
        if (role != Qt::DisplayRole || !m_tree.contains(node)) {
            return {};
        }
        return QString::fromStdString(m_tree.node(node).text);
    }

    QModelIndex indexOf(int node) const
    {
        if (!m_tree.contains(node)) {
            return {};
        }
        const std::vector<int>& level = m_tree.children(m_tree.node(node).parent);
        const auto it = std::ranges::find(level, node);
        return it == level.end() ? QModelIndex() : createIndex(static_cast<int>(it - level.begin()), 0, static_cast<quintptr>(node));
    }

    static int nodeOf(const QModelIndex& index)
    {
        return index.isValid() ? static_cast<int>(index.internalId()) : -1;
    }

    void reset()
    {
        beginResetModel();
        endResetModel();
    }

private:
    const ItemTree& m_tree;
};

//=============================================================================================================

ItemTreeView::ItemTreeView(std::shared_ptr<ItemTree> tree, QWidget* parent)
: QTreeView(parent)
, m_tree(std::move(tree))
, m_model(new Model(*m_tree, this))
{
    setModel(m_model);
    setHeaderHidden(true);
    setSelectionMode(m_tree->selection_mode() == ItemTree::SelectionMode::None ? QAbstractItemView::NoSelection
                                                                               : QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    const int rowHeight = fontMetrics().height() + 6;
    setMinimumHeight(rowHeight * m_tree->visible_rows() + 2 * frameWidth());

    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        pushSelection();
    });
    connect(this, &QTreeView::expanded, this, [this](const QModelIndex& index) {
        if (!m_syncing) {
            m_tree->set_expanded(Model::nodeOf(index), true);
        }
    });
    connect(this, &QTreeView::collapsed, this, [this](const QModelIndex& index) {
        if (!m_syncing) {
            m_tree->set_expanded(Model::nodeOf(index), false);
        }
    });
    m_listener = m_tree->add_listener([this](ItemTree::Change change) {
        if (m_syncing) {
            return;
        }
        if (change == ItemTree::Change::Items) {
            m_model->reset();
        }
        if (change != ItemTree::Change::Selection) {
            pullExpansion();
        }
        pullSelection();
    });
    pullExpansion();
    pullSelection();
}

//=============================================================================================================

ItemTreeView::~ItemTreeView()
{
    m_tree->remove_listener(m_listener);
}

//=============================================================================================================

QModelIndex ItemTreeView::indexOf(int node) const
{
    return m_model->indexOf(node);
}

//=============================================================================================================

void ItemTreeView::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && m_tree->request_remove()) {
        event->accept();
        return;
    }
    QTreeView::keyPressEvent(event);
}

//=============================================================================================================

void ItemTreeView::pullExpansion()
{
    m_syncing = true;
    std::vector<int> pending(m_tree->roots().begin(), m_tree->roots().end());
    while (!pending.empty()) {
        const int node = pending.back();
        pending.pop_back();
        const ItemTree::Node& current = m_tree->node(node);
        if (!current.children.empty()) {
            setExpanded(m_model->indexOf(node), current.expanded);
            pending.insert(pending.end(), current.children.begin(), current.children.end());
        }
    }
    m_syncing = false;
}

//=============================================================================================================

void ItemTreeView::pullSelection()
{
    m_syncing = true;
    const QModelIndex current = m_model->indexOf(m_tree->current());
    if (current.isValid()) {
        // scrollTo(), also on a new current index, expands collapsed ancestors, which the tree may keep collapsed
        const bool autoScrolls = hasAutoScroll();
        setAutoScroll(false);
        selectionModel()->setCurrentIndex(current, QItemSelectionModel::ClearAndSelect);
        setAutoScroll(autoScrolls);
        bool shown = true;
        for (int parent = m_tree->node(m_tree->current()).parent; parent >= 0; parent = m_tree->node(parent).parent) {
            shown = shown && m_tree->is_expanded(parent);
        }
        if (shown) {
            scrollTo(current);
        }
    } else {
        selectionModel()->clearSelection();
    }
    m_syncing = false;
}

//=============================================================================================================

void ItemTreeView::pushSelection()
{
    if (m_syncing) {
        return;
    }
    const QModelIndexList selected = selectionModel()->selectedIndexes();
    m_syncing = true;
    m_tree->select(selected.isEmpty() ? -1 : Model::nodeOf(selected.first()));
    m_syncing = false;
    // Selecting may expand the ancestors of the node
    pullExpansion();
}
