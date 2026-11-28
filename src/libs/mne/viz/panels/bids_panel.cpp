//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_panel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    BidsPanel class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_panel.h"
#include "../models/item_tree.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <charconv>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

constexpr const char* kAdd = "Add";
constexpr const char* kSelected = "Selected item";
constexpr const char* kName = "name";
constexpr const char* kAddSubject = "addSubject";
constexpr const char* kAddSession = "addSession";
constexpr const char* kRename = "rename";
constexpr const char* kTarget = "target";
constexpr const char* kMove = "move";
constexpr const char* kRemove = "remove";
constexpr const char* kHasSelection = "hasSelection";
constexpr const char* kCanMove = "canMove";

SettingField action(const char* key, const char* label, const char* group, const char* condition)
{
    SettingField f;
    f.key = key;
    f.kind = SettingField::Kind::Action;
    f.label = label;
    f.group = group;
    f.enabled_if = condition;
    return f;
}

bool is_movable_data(int type)
{
    return type == BidsTree::Functional || type == BidsTree::Anatomical || type == BidsTree::Behavioral;
}

void collect(const BidsTree& tree, const ItemTree& shown, int node, std::vector<ItemTree::Item>& items)
{
    ItemTree::Item item;
    item.id = node;
    item.text = tree.node(node).name;
    item.parent = tree.node(node).parent;
    item.expanded = !shown.contains(node) || shown.is_expanded(node);
    items.push_back(std::move(item));
    for (const int child : tree.node(node).children) {
        collect(tree, shown, child, items);
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BidsPanel::BidsPanel()
: Panel("BidsView", "Data")
, m_items(std::make_shared<ItemTree>())
{
    m_items->set_visible_rows(12);
    add_tree(tree_key, {}, m_items);

    SettingsForm& f = form();
    f.add_flag(kHasSelection);
    f.add_flag(kCanMove);

    SettingField name;
    name.key = kName;
    name.kind = SettingField::Kind::Text;
    name.label = "Name";
    name.default_value = std::string();
    name.group = kAdd;
    name.persistent = false;
    f.add(std::move(name));
    f.add(action(kAddSubject, "Add Subject", kAdd, ""));
    f.add(action(kAddSession, "Add Session", kAdd, kHasSelection));
    f.add(action(kRename, "Rename", kAdd, kHasSelection));

    SettingField target;
    target.key = kTarget;
    target.kind = SettingField::Kind::Choice;
    target.label = "Move to";
    target.default_value = std::string();
    target.group = kSelected;
    target.visible_if = kCanMove;
    target.persistent = false;
    f.add(std::move(target));
    SettingField move = action(kMove, "Move", kSelected, "");
    move.visible_if = kCanMove;
    f.add(std::move(move));
    f.add(action(kRemove, "Remove", kSelected, kHasSelection));

    m_formListener = f.add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (!m_updating && !value) {
            changed(key);
        }
    });
    m_itemsListener = m_items->add_listener([this](ItemTree::Change change) {
        if (change == ItemTree::Change::Selection && !m_updating) {
            selection_changed();
        }
    });
    m_items->set_remove_handler([this](int node) {
        if (!m_tree.contains(node) || m_tree.node(node).type == BidsTree::Subject) {
            return false;
        }
        changed(kRemove);
        return true;
    });
}

//=============================================================================================================

BidsPanel::~BidsPanel()
{
    m_items->set_remove_handler({});
    m_items->remove_listener(m_itemsListener);
    form().remove_listener(m_formListener);
}

//=============================================================================================================

void BidsPanel::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

void BidsPanel::set_bids_tree(const BidsTree& tree)
{
    m_tree = tree;
    rebuild();
}

//=============================================================================================================

void BidsPanel::select(int node)
{
    m_updating = true;
    m_items->select(m_tree.contains(node) ? node : -1);
    m_updating = false;
    update_actions();
}

//=============================================================================================================

int BidsPanel::selected() const
{
    return m_items->current();
}

//=============================================================================================================

void BidsPanel::rebuild()
{
    std::vector<ItemTree::Item> items;
    for (const int subject : m_tree.subjects()) {
        collect(m_tree, *m_items, subject, items);
    }
    m_updating = true;
    m_items->set_items(items);
    m_updating = false;
    update_actions();
}

//=============================================================================================================

void BidsPanel::update_actions()
{
    SettingsForm& f = form();
    const int node = selected();
    const bool has = m_tree.contains(node);
    std::vector<SettingChoice> choices;
    std::string label = "Move to";
    if (has && m_tree.node(node).type == BidsTree::Session) {
        label = "Move session to";
        for (const int subject : m_tree.subjects()) {
            if (subject != m_tree.node(node).subject) {
                choices.push_back({std::to_string(subject), m_tree.node(subject).name});
            }
        }
    } else if (has && is_movable_data(m_tree.node(node).type)) {
        label = "Move data to";
        for (const int subject : m_tree.subjects()) {
            for (const int session : m_tree.node(subject).children) {
                if (session != m_tree.node(node).session && m_tree.node(session).type == BidsTree::Session) {
                    choices.push_back({std::to_string(session), m_tree.node(subject).name + "/" + m_tree.node(session).name});
                }
            }
        }
    }
    m_updating = true;
    f.set_value(kHasSelection, has);
    f.set_value(kCanMove, !choices.empty());
    f.set_label(kTarget, label);
    if (const SettingField* target = f.field(kTarget); target && target->choices != choices) {
        f.set_choices(kTarget, std::move(choices));
    }
    m_updating = false;
}

//=============================================================================================================

void BidsPanel::changed(const std::string& key)
{
    const std::string name = form().get<std::string>(kName);
    const int node = selected();
    const bool has = m_tree.contains(node);
    if (key == kAddSubject && !name.empty()) {
        if (m_callbacks.add_subject) {
            m_callbacks.add_subject(name);
        } else {
            const int subject = m_tree.add_subject(name);
            rebuild();
            picked(subject);
        }
    } else if (key == kAddSession && has && !name.empty()) {
        const int subject = m_tree.node(node).subject;
        if (m_callbacks.add_session) {
            m_callbacks.add_session(subject, name);
        } else {
            const int session = m_tree.add_session(subject, name);
            rebuild();
            picked(session);
        }
    } else if (key == kRename && has && !name.empty()) {
        if (m_callbacks.rename) {
            m_callbacks.rename(node, name);
        } else {
            m_tree.rename(node, name);
            rebuild();
        }
    } else if (key == kMove && has && form().get<bool>(kCanMove)) {
        const std::string value = form().get<std::string>(kTarget);
        int target = -1;
        std::from_chars(value.data(), value.data() + value.size(), target);
        if (!m_tree.contains(target)) {
            return;
        }
        if (m_tree.node(node).type == BidsTree::Session) {
            if (m_callbacks.move_session) {
                m_callbacks.move_session(node, target);
                return;
            }
            m_tree.move_session(node, target);
        } else {
            if (m_callbacks.move_data) {
                m_callbacks.move_data(node, target);
                return;
            }
            m_tree.move_data(node, target);
        }
        rebuild();
        picked(node);
    } else if (key == kRemove && has) {
        if (m_callbacks.remove) {
            m_callbacks.remove(node);
        } else {
            m_tree.remove(node);
            rebuild();
            picked(-1);
        }
    }
}

//=============================================================================================================

void BidsPanel::selection_changed()
{
    update_actions();
    if (m_callbacks.selection_changed) {
        m_callbacks.selection_changed(selected());
    }
}

//=============================================================================================================

void BidsPanel::picked(int node)
{
    // Edits of the panel's own tree select the edited node as if the user did
    select(node);
    if (m_callbacks.selection_changed) {
        m_callbacks.selection_changed(selected());
    }
}
