//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     item_tree.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ItemTree class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "item_tree.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <stdexcept>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ItemTree::ItemTree(SelectionMode mode)
: m_mode(mode)
{
}

//=============================================================================================================

void ItemTree::set_items(const std::vector<Item>& items)
{
    m_nodes.clear();
    m_roots.clear();
    m_nextId = 0;
    for (const Item& item : items) {
        if (item.id < 0 || m_nodes.contains(item.id)) {
            continue;
        }
        Node node;
        node.text = item.text;
        node.expanded = item.expanded;
        if (const auto parent = m_nodes.find(item.parent); parent != m_nodes.end()) {
            node.parent = item.parent;
            parent->second.children.push_back(item.id);
        } else {
            m_roots.push_back(item.id);
        }
        m_nodes.emplace(item.id, std::move(node));
        m_nextId = std::max(m_nextId, item.id + 1);
    }
    if (!contains(m_current)) {
        m_current = -1;
    }
    notify(Change::Items);
}

//=============================================================================================================

int ItemTree::add(std::string text, int parent)
{
    const int id = m_nextId++;
    Node node;
    node.text = std::move(text);
    if (const auto it = m_nodes.find(parent); it != m_nodes.end()) {
        node.parent = parent;
        it->second.children.push_back(id);
    } else {
        m_roots.push_back(id);
    }
    m_nodes.emplace(id, std::move(node));
    notify(Change::Items);
    return id;
}

//=============================================================================================================

void ItemTree::remove(int id)
{
    const auto it = m_nodes.find(id);
    if (it == m_nodes.end()) {
        return;
    }
    const int parent = it->second.parent;
    std::erase(parent < 0 ? m_roots : m_nodes.at(parent).children, id);
    erase_subtree(id);
    if (!contains(m_current)) {
        m_current = -1;
    }
    notify(Change::Items);
}

//=============================================================================================================

void ItemTree::clear()
{
    m_nodes.clear();
    m_roots.clear();
    m_current = -1;
    notify(Change::Items);
}

//=============================================================================================================

void ItemTree::set_text(int id, std::string text)
{
    if (const auto it = m_nodes.find(id); it != m_nodes.end() && it->second.text != text) {
        it->second.text = std::move(text);
        notify(Change::Items);
    }
}

//=============================================================================================================

const ItemTree::Node& ItemTree::node(int id) const
{
    const auto it = m_nodes.find(id);
    if (it == m_nodes.end()) {
        throw std::out_of_range("ItemTree: no node " + std::to_string(id));
    }
    return it->second;
}

//=============================================================================================================

const std::vector<int>& ItemTree::children(int id) const
{
    if (id < 0) {
        return m_roots;
    }
    const auto it = m_nodes.find(id);
    return it == m_nodes.end() ? m_noChildren : it->second.children;
}

//=============================================================================================================

int ItemTree::depth(int id) const
{
    int levels = 0;
    for (int parent = node(id).parent; parent >= 0; parent = node(parent).parent) {
        ++levels;
    }
    return levels;
}

//=============================================================================================================

void ItemTree::set_expanded(int id, bool expanded)
{
    if (const auto it = m_nodes.find(id); it != m_nodes.end() && it->second.expanded != expanded) {
        it->second.expanded = expanded;
        notify(Change::Expansion);
    }
}

//=============================================================================================================

bool ItemTree::is_expanded(int id) const
{
    const auto it = m_nodes.find(id);
    return it != m_nodes.end() && it->second.expanded;
}

//=============================================================================================================

bool ItemTree::toggle(int id)
{
    const auto it = m_nodes.find(id);
    if (it == m_nodes.end() || it->second.children.empty()) {
        return false;
    }
    set_expanded(id, !it->second.expanded);
    return true;
}

//=============================================================================================================

void ItemTree::set_all_expanded(bool expanded)
{
    bool changed = false;
    for (auto& [id, node] : m_nodes) {
        changed = changed || node.expanded != expanded;
        node.expanded = expanded;
    }
    if (changed) {
        notify(Change::Expansion);
    }
}

//=============================================================================================================

std::vector<int> ItemTree::visible_nodes() const
{
    std::vector<int> visible;
    visible.reserve(m_nodes.size());
    // Depth first with an explicit stack, children pushed in reverse so they come out in order
    std::vector<int> pending(m_roots.rbegin(), m_roots.rend());
    while (!pending.empty()) {
        const int id = pending.back();
        pending.pop_back();
        visible.push_back(id);
        const Node& current = m_nodes.at(id);
        if (current.expanded) {
            pending.insert(pending.end(), current.children.rbegin(), current.children.rend());
        }
    }
    return visible;
}

//=============================================================================================================

void ItemTree::select(int id)
{
    if (m_mode == SelectionMode::None || !contains(id)) {
        id = -1;
    }
    bool expanded = false;
    for (int parent = id >= 0 ? node(id).parent : -1; parent >= 0; parent = node(parent).parent) {
        Node& ancestor = m_nodes.at(parent);
        expanded = expanded || !ancestor.expanded;
        ancestor.expanded = true;
    }
    if (expanded) {
        notify(Change::Expansion);
    }
    if (id != m_current) {
        m_current = id;
        notify(Change::Selection);
    }
}

//=============================================================================================================

bool ItemTree::move_current(int steps)
{
    const std::vector<int> visible = visible_nodes();
    if (visible.empty() || m_mode == SelectionMode::None) {
        return false;
    }
    const auto it = std::ranges::find(visible, m_current);
    const int row = it == visible.end() ? 0 : std::clamp(static_cast<int>(it - visible.begin()) + steps, 0, static_cast<int>(visible.size()) - 1);
    const int before = m_current;
    select(visible[static_cast<std::size_t>(row)]);
    return m_current != before;
}

//=============================================================================================================

bool ItemTree::expand_or_descend()
{
    if (!contains(m_current)) {
        return move_current(0);
    }
    const Node& current = m_nodes.at(m_current);
    if (current.children.empty()) {
        return false;
    }
    if (!current.expanded) {
        set_expanded(m_current, true);
    } else {
        select(current.children.front());
    }
    return true;
}

//=============================================================================================================

bool ItemTree::collapse_or_ascend()
{
    if (!contains(m_current)) {
        return move_current(0);
    }
    const Node& current = m_nodes.at(m_current);
    if (current.expanded && !current.children.empty()) {
        set_expanded(m_current, false);
        return true;
    }
    if (current.parent < 0) {
        return false;
    }
    select(current.parent);
    return true;
}

//=============================================================================================================

bool ItemTree::request_remove() const
{
    return m_removeHandler && m_current >= 0 && m_removeHandler(m_current);
}

//=============================================================================================================

int ItemTree::add_listener(std::function<void(Change)> listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void ItemTree::remove_listener(int id)
{
    m_listeners.erase(id);
}

//=============================================================================================================

void ItemTree::erase_subtree(int id)
{
    const std::vector<int> children = m_nodes.at(id).children;
    for (const int child : children) {
        erase_subtree(child);
    }
    m_nodes.erase(id);
}

//=============================================================================================================

void ItemTree::notify(Change change) const
{
    // A listener may remove itself or others
    const auto listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}
