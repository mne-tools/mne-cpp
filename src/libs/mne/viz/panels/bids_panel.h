//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_panel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    BidsPanel browses and edits the subjects, sessions and data items of a BidsTree.
 */

#ifndef VIZ_BIDS_PANEL_H
#define VIZ_BIDS_PANEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "../models/bids_tree.h"
#include "panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class ItemTree;

//=============================================================================================================
/**
 * @brief Tool panel of a BIDS browser: the subjects, sessions, data-type folders and data items of a BidsTree as an
 * item tree, with actions to add subjects and sessions, rename, move and remove nodes.
 *
 * The panel shows a copy of the tree, which its owner hands over with set_bids_tree() after every change. Selecting a node
 * and the actions report through the callbacks with BidsTree node ids; the owner edits its tree and hands it over
 * again. Without a callback for an action the panel edits its own copy instead. "Add Subject" adds a subject called
 * as the name field, "Add Session" adds such a session to the subject of the selected node, "Rename" renames the
 * selected node. Sessions move to another subject and functional, anatomical and behavioral data to another session
 * with "Move". "Remove" removes the selected node; Delete in the tree does so for all nodes but subjects.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT BidsPanel : public Panel
{
public:
    /** Key of the item tree. */
    static constexpr const char* tree_key = "data";

    /** What the panel reports to its owner. */
    struct Callbacks
    {
        std::function<void(int node)> selection_changed;                       /**< The user selected a node; -1 for none. */
        std::function<void(const std::string& name)> add_subject;              /**< Add a subject. */
        std::function<void(int subject, const std::string& name)> add_session; /**< Add a session to a subject. */
        std::function<void(int node, const std::string& name)> rename;         /**< Rename a node. */
        std::function<void(int session, int subject)> move_session;            /**< Move a session to a subject. */
        std::function<void(int item, int session)> move_data;                  /**< Move a data item to a session. */
        std::function<void(int node)> remove;                                  /**< Remove a node and all below it. */
    };

    //=========================================================================================================
    /**
     * Constructs the panel with an empty tree.
     */
    BidsPanel();

    ~BidsPanel() override;

    //=========================================================================================================
    /**
     * @param[in] callbacks   What to call on user actions.
     */
    void set_callbacks(Callbacks callbacks);

    //=========================================================================================================
    /**
     * Shows a BIDS tree; silent. Nodes keep their expansion and the selection stays if its node is still there; new
     * nodes are expanded.
     *
     * @param[in] tree   The tree, copied.
     */
    void set_bids_tree(const BidsTree& tree);

    //=========================================================================================================
    /**
     * @return The tree shown.
     */
    const BidsTree& bids_tree() const
    {
        return m_tree;
    }

    //=========================================================================================================
    /**
     * Selects a node and expands its ancestors; silent.
     *
     * @param[in] node   A node of the tree, or -1 for none.
     */
    void select(int node);

    //=========================================================================================================
    /**
     * @return The selected node, or -1.
     */
    int selected() const;

    //=========================================================================================================
    /**
     * @return The item tree the hosts show; its node ids are those of the BidsTree.
     */
    ItemTree& items() const
    {
        return *m_items;
    }

private:
    void rebuild();
    void update_actions();
    void changed(const std::string& key);
    void selection_changed();
    void picked(int node);

    BidsTree m_tree;                   /**< The tree shown. */
    std::shared_ptr<ItemTree> m_items; /**< The tree as hosts show it. */
    Callbacks m_callbacks;             /**< What to call on user actions. */
    int m_formListener = 0;            /**< Listener on the form. */
    int m_itemsListener = 0;           /**< Listener on the item tree. */
    bool m_updating = false;           /**< Whether the panel changes its own state. */
};

} // namespace mne::viz

#endif // VIZ_BIDS_PANEL_H
