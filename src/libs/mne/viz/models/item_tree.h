//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     item_tree.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ItemTree: a tree of texts with expanded nodes and a selection, which hosts show as a tree view.
 */

#ifndef VIZ_ITEM_TREE_H
#define VIZ_ITEM_TREE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Toolkit-free model of a tree view: its nodes, which of them are expanded, and the selected node.
 *
 * Panels hold item trees and hosts show them, e.g. viz::qt::ItemTreeView in Qt and FormView without a toolkit. Nodes
 * are addressed by ids that stay valid until the node is removed; owners may choose the ids, e.g. those of their own
 * model, with set_items(). The rows a host shows are the visible nodes: the roots and the children of expanded nodes,
 * depth first. One node at a time is selected. Up and Down move the selection between the visible nodes, Right
 * expands a node or goes to its first child and Left collapses it or goes to its parent. Delete asks the remove
 * handler, if any, to remove the selected node; the tree itself does not remove it.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ItemTree
{
public:
    /** How nodes are selected. */
    enum class SelectionMode
    {
        None,  /**< Nodes are only shown. */
        Single /**< One node at a time. */
    };

    /** What changed. */
    enum class Change
    {
        Items,     /**< The nodes or their texts, and with them maybe the selection and expansion. */
        Selection, /**< Only the selection. */
        Expansion  /**< Only which nodes are expanded. */
    };

    /** A node as handed to set_items(). */
    struct Item
    {
        int id = -1;          /**< Id of the node, 0 or greater. */
        std::string text;     /**< Displayed text. */
        int parent = -1;      /**< Id of the parent, which comes earlier; -1 for a root. */
        bool expanded = true; /**< Whether the children are shown. */
    };

    /** A node of the tree. */
    struct Node
    {
        std::string text;          /**< Displayed text. */
        int parent = -1;           /**< Id of the parent; -1 for a root. */
        std::vector<int> children; /**< Ids of the children in display order. */
        bool expanded = true;      /**< Whether the children are shown. */
    };

    //=========================================================================================================
    /**
     * Constructs an empty tree.
     *
     * @param[in] mode   How nodes are selected.
     */
    explicit ItemTree(SelectionMode mode = SelectionMode::Single);

    //=========================================================================================================
    /**
     * @return How nodes are selected.
     */
    SelectionMode selection_mode() const
    {
        return m_mode;
    }

    //=========================================================================================================
    /**
     * Replaces the nodes. Items with a negative or repeated id are skipped; items whose parent is unknown become
     * roots. The selection stays if its node is still there.
     *
     * @param[in] items   The nodes, parents before their children.
     */
    void set_items(const std::vector<Item>& items);

    //=========================================================================================================
    /**
     * Adds a node after the other children of @p parent.
     *
     * @param[in] text     Displayed text.
     * @param[in] parent   Id of the parent; -1 or an unknown id for a root.
     *
     * @return Id of the new node.
     */
    int add(std::string text, int parent = -1);

    //=========================================================================================================
    /**
     * Removes a node and everything below it.
     *
     * @param[in] id   Id of the node; unknown ids are ignored.
     */
    void remove(int id);

    //=========================================================================================================
    /**
     * Removes all nodes.
     */
    void clear();

    //=========================================================================================================
    /**
     * @param[in] id     Id of a node; unknown ids are ignored.
     * @param[in] text   New text.
     */
    void set_text(int id, std::string text);

    //=========================================================================================================
    /**
     * @param[in] id   A node id.
     *
     * @return Whether the node exists.
     */
    bool contains(int id) const
    {
        return m_nodes.contains(id);
    }

    //=========================================================================================================
    /**
     * @param[in] id   Id of an existing node.
     *
     * @return The node; throws std::out_of_range for unknown ids.
     */
    const Node& node(int id) const;

    //=========================================================================================================
    /**
     * @return Ids of the roots in display order.
     */
    const std::vector<int>& roots() const
    {
        return m_roots;
    }

    //=========================================================================================================
    /**
     * @param[in] id   Id of a node, or -1 for the roots.
     *
     * @return Ids of its children in display order; empty for unknown ids.
     */
    const std::vector<int>& children(int id) const;

    //=========================================================================================================
    /**
     * @return The number of nodes.
     */
    int count() const
    {
        return static_cast<int>(m_nodes.size());
    }

    //=========================================================================================================
    /**
     * @param[in] id   Id of an existing node.
     *
     * @return Its depth; 0 for roots.
     */
    int depth(int id) const;

    //=========================================================================================================
    /**
     * Expands or collapses a node.
     *
     * @param[in] id         Id of a node; unknown ids are ignored.
     * @param[in] expanded   Whether its children are shown.
     */
    void set_expanded(int id, bool expanded);

    //=========================================================================================================
    /**
     * @param[in] id   A node id.
     *
     * @return Whether the node exists and is expanded.
     */
    bool is_expanded(int id) const;

    //=========================================================================================================
    /**
     * Expands a collapsed node and collapses an expanded one, as a click on its marker does.
     *
     * @param[in] id   Id of a node.
     *
     * @return Whether the node has children, so that something changed.
     */
    bool toggle(int id);

    //=========================================================================================================
    /**
     * Expands or collapses every node.
     *
     * @param[in] expanded   Whether the children are shown.
     */
    void set_all_expanded(bool expanded);

    //=========================================================================================================
    /**
     * @return Ids of the nodes a host shows, depth first: the roots and the children of expanded nodes.
     */
    std::vector<int> visible_nodes() const;

    //=========================================================================================================
    /**
     * Selects a node and expands its ancestors, so that it shows; -1 or an unknown id clears the selection.
     *
     * @param[in] id   Id of the node.
     */
    void select(int id);

    //=========================================================================================================
    /**
     * @return Id of the selected node, or -1.
     */
    int current() const
    {
        return m_current;
    }

    //=========================================================================================================
    /**
     * @param[in] id   A node id.
     *
     * @return Whether the node is selected.
     */
    bool is_selected(int id) const
    {
        return id >= 0 && id == m_current;
    }

    //=========================================================================================================
    /**
     * Moves the selection between the visible nodes, as Up and Down do; without a selection the first visible node
     * is selected.
     *
     * @param[in] steps   Rows to move; negative moves up.
     *
     * @return Whether the selection changed.
     */
    bool move_current(int steps);

    //=========================================================================================================
    /**
     * Expands the selected node or, if it is expanded, selects its first child, as Right does.
     *
     * @return Whether something changed.
     */
    bool expand_or_descend();

    //=========================================================================================================
    /**
     * Collapses the selected node or, if it is collapsed or has no children, selects its parent, as Left does.
     *
     * @return Whether something changed.
     */
    bool collapse_or_ascend();

    //=========================================================================================================
    /**
     * @param[in] handler   Called with the selected node when the user asks to remove it (Delete); returns whether
     *                      the request was taken. Null for trees whose nodes are not removed by the user.
     */
    void set_remove_handler(std::function<bool(int id)> handler)
    {
        m_removeHandler = std::move(handler);
    }

    //=========================================================================================================
    /**
     * Asks the remove handler to remove the selected node, as Delete does.
     *
     * @return Whether the handler took the request; false without a handler or a selection.
     */
    bool request_remove() const;

    //=========================================================================================================
    /**
     * @param[in] rows   Rows a host shows without scrolling.
     */
    void set_visible_rows(int rows)
    {
        m_visibleRows = rows > 0 ? rows : 1;
    }

    //=========================================================================================================
    /**
     * @return Rows a host shows without scrolling.
     */
    int visible_rows() const
    {
        return m_visibleRows;
    }

    //=========================================================================================================
    /**
     * @param[in] listener   Called after every change.
     *
     * @return An id for remove_listener().
     */
    int add_listener(std::function<void(Change)> listener);

    //=========================================================================================================
    /**
     * @param[in] id   Id from add_listener(); unknown ids are ignored.
     */
    void remove_listener(int id);

private:
    void erase_subtree(int id);
    void notify(Change change) const;

    SelectionMode m_mode;                                   /**< How nodes are selected. */
    std::map<int, Node> m_nodes;                            /**< Nodes by id. */
    std::vector<int> m_roots;                               /**< Ids of the roots in display order. */
    std::vector<int> m_noChildren;                          /**< Children of unknown nodes. */
    int m_nextId = 0;                                       /**< Id of the next node added. */
    int m_current = -1;                                     /**< Id of the selected node. */
    int m_visibleRows = 8;                                  /**< Rows shown without scrolling. */
    std::function<bool(int)> m_removeHandler;               /**< Takes remove requests. */
    std::map<int, std::function<void(Change)>> m_listeners; /**< Listeners by id. */
    int m_nextListener = 1;                                 /**< Id of the next listener. */
};

} // namespace mne::viz

#endif // VIZ_ITEM_TREE_H
