//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tile_layout.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the TileLayout.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tile_layout.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

namespace
{

constexpr int kVersion = 1;

std::string_view side_name(DockSide side)
{
    switch (side) {
        case DockSide::Left:
            return "left";
        case DockSide::Right:
            return "right";
        case DockSide::Top:
            return "top";
        case DockSide::Bottom:
            return "bottom";
        case DockSide::Center:
            break;
    }
    return "center";
}

DockSide side_from(std::string_view name)
{
    if (name == "left") {
        return DockSide::Left;
    }
    if (name == "top") {
        return DockSide::Top;
    }
    if (name == "bottom") {
        return DockSide::Bottom;
    }
    if (name == "center") {
        return DockSide::Center;
    }
    return DockSide::Right;
}

DockSide opposite(DockSide side)
{
    switch (side) {
        case DockSide::Left:
            return DockSide::Right;
        case DockSide::Right:
            return DockSide::Left;
        case DockSide::Top:
            return DockSide::Bottom;
        case DockSide::Bottom:
            return DockSide::Top;
        case DockSide::Center:
            break;
    }
    return DockSide::Center;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool TileLayout::find(const Node& node, const std::string& tile, std::vector<int>& path)
{
    if (!node.split) {
        return std::ranges::find(node.tiles, tile) != node.tiles.end();
    }
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        path.push_back(static_cast<int>(i));
        if (find(node.children[i], tile, path)) {
            return true;
        }
        path.pop_back();
    }
    return false;
}

//=============================================================================================================

TileLayout::Node* TileLayout::node_at(const std::vector<int>& path)
{
    if (!m_root) {
        return nullptr;
    }
    Node* node = &*m_root;
    for (const int i : path) {
        if (!node->split || i < 0 || i >= static_cast<int>(node->children.size())) {
            return nullptr;
        }
        node = &node->children[static_cast<std::size_t>(i)];
    }
    return node;
}

//=============================================================================================================

const TileLayout::Node* TileLayout::node_at(const std::vector<int>& path) const
{
    if (!m_root) {
        return nullptr;
    }
    const Node* node = &*m_root;
    for (const int i : path) {
        if (!node->split || i < 0 || i >= static_cast<int>(node->children.size())) {
            return nullptr;
        }
        node = &node->children[static_cast<std::size_t>(i)];
    }
    return node;
}

//=============================================================================================================

void TileLayout::collect(const Node& node, std::vector<std::string>& tiles)
{
    if (!node.split) {
        tiles.insert(tiles.end(), node.tiles.begin(), node.tiles.end());
        return;
    }
    for (const Node& child : node.children) {
        collect(child, tiles);
    }
}

//=============================================================================================================

void TileLayout::normalise(Node& node)
{
    node.weights.resize(node.children.size(), 1.0);
    double sum = 0.0;
    for (double& w : node.weights) {
        w = std::max(w, 1e-3);
        sum += w;
    }
    for (double& w : node.weights) {
        w /= sum;
    }
}

//=============================================================================================================

void TileLayout::collapse(Node& node)
{
    if (!node.split) {
        return;
    }
    for (Node& child : node.children) {
        collapse(child);
    }
    // Drop empty stacks and empty splits
    for (std::size_t i = node.children.size(); i-- > 0;) {
        const Node& child = node.children[i];
        if ((!child.split && child.tiles.empty()) || (child.split && child.children.empty())) {
            node.children.erase(node.children.begin() + static_cast<std::ptrdiff_t>(i));
            node.weights.erase(node.weights.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
    // A child split in the same direction merges into this one
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        Node& child = node.children[i];
        if (child.split && child.orientation == node.orientation) {
            const double weight = node.weights[i];
            Node merged = std::move(child);
            normalise(merged);
            node.children.erase(node.children.begin() + static_cast<std::ptrdiff_t>(i));
            node.weights.erase(node.weights.begin() + static_cast<std::ptrdiff_t>(i));
            for (std::size_t k = 0; k < merged.children.size(); ++k) {
                node.children.insert(node.children.begin() + static_cast<std::ptrdiff_t>(i + k), std::move(merged.children[k]));
                node.weights.insert(node.weights.begin() + static_cast<std::ptrdiff_t>(i + k), weight * merged.weights[k]);
            }
        }
    }
    if (node.children.size() == 1) {
        Node only = std::move(node.children.front());
        node = std::move(only);
        return;
    }
    normalise(node);
}

//=============================================================================================================

bool TileLayout::add_tile(const std::string& tile, const std::string& target, DockSide side, int index)
{
    if (tile.empty() || contains(tile)) {
        return false;
    }
    if (!m_root) {
        Node stack;
        stack.tiles = {tile};
        m_root = std::move(stack);
        m_focus = tile;
        return true;
    }

    std::vector<int> path;
    if (!target.empty() && !find(*m_root, target, path)) {
        return false;
    }
    if (target.empty() && side == DockSide::Center) {
        // Onto the first stack
        Node* node = &*m_root;
        while (node->split) {
            path.push_back(0);
            node = &node->children.front();
        }
    }

    Node stack;
    stack.tiles = {tile};
    if (side == DockSide::Center) {
        Node* node = node_at(path);
        const int position = index < 0 ? node->active + 1 : std::min(index, static_cast<int>(node->tiles.size()));
        node->tiles.insert(node->tiles.begin() + position, tile);
        node->active = position;
    } else {
        const SplitOrientation orientation = (side == DockSide::Left || side == DockSide::Right) ? SplitOrientation::Horizontal : SplitOrientation::Vertical;
        const bool before = side == DockSide::Left || side == DockSide::Top;
        Node* parent = path.empty() ? nullptr : node_at(std::vector<int>(path.begin(), path.end() - 1));
        if (parent && parent->split && parent->orientation == orientation) {
            // A sibling in the parent split; the target gives half its room
            const auto at = static_cast<std::size_t>(path.back());
            const double half = parent->weights[at] / 2.0;
            parent->weights[at] = half;
            const std::size_t insert = before ? at : at + 1;
            parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(insert), std::move(stack));
            parent->weights.insert(parent->weights.begin() + static_cast<std::ptrdiff_t>(insert), half);
            normalise(*parent);
        } else {
            // The target becomes one half of a new split
            Node* node = node_at(path);
            Node split;
            split.split = true;
            split.orientation = orientation;
            split.weights = {0.5, 0.5};
            if (before) {
                split.children.push_back(std::move(stack));
                split.children.push_back(std::move(*node));
            } else {
                split.children.push_back(std::move(*node));
                split.children.push_back(std::move(stack));
            }
            *node = std::move(split);
        }
    }
    m_focus = tile;
    return true;
}

//=============================================================================================================

bool TileLayout::remove_tile(const std::string& tile)
{
    // A parked tile is forgotten
    const bool parked = std::erase_if(m_detached, [&tile](const ParkedTile& d) { return d.tile == tile; }) +
            std::erase_if(m_hidden, [&tile](const ParkedTile& d) { return d.tile == tile; }) >
        0;
    std::vector<int> path;
    if (!m_root || !find(*m_root, tile, path)) {
        return parked;
    }
    Node* node = node_at(path);
    const auto it = std::ranges::find(node->tiles, tile);
    const int removed = static_cast<int>(it - node->tiles.begin());
    node->tiles.erase(it);
    if (node->active > removed || node->active >= static_cast<int>(node->tiles.size())) {
        node->active = std::max(0, node->active - 1);
    }
    if (m_root->split) {
        collapse(*m_root);
    }
    if (!m_root->split && m_root->tiles.empty()) {
        m_root.reset();
    }
    if (m_maximised == tile) {
        m_maximised.clear();
    }
    if (m_focus == tile) {
        m_focus.clear();
        if (m_root) {
            if (const Node* stack = node_at(path); stack && !stack->split && !stack->tiles.empty()) {
                m_focus = stack->tiles[static_cast<std::size_t>(stack->active)];
            } else {
                m_focus = tiles().front();
            }
        }
    }
    return true;
}

//=============================================================================================================

bool TileLayout::move_tile(const std::string& tile, const std::string& target, DockSide side, int index)
{
    if (!contains(tile) || !contains(target)) {
        return false;
    }
    std::vector<int> from;
    std::vector<int> to;
    find(*m_root, tile, from);
    find(*m_root, target, to);
    const Node* source = node_at(from);
    if (tile == target && (side == DockSide::Center || source->tiles.size() == 1)) {
        return false;
    }
    if (side == DockSide::Center && from == to) {
        // Reorder within the stack
        Node* node = node_at(from);
        auto& tabs = node->tiles;
        const auto it = std::ranges::find(tabs, tile);
        const int current = static_cast<int>(it - tabs.begin());
        tabs.erase(it);
        const int position = index < 0 ? static_cast<int>(tabs.size()) : std::clamp(index > current ? index - 1 : index, 0, static_cast<int>(tabs.size()));
        tabs.insert(tabs.begin() + position, tile);
        node->active = position;
        m_focus = tile;
        return position != current;
    }
    // Split off from its own stack: placed relative to another tab of that stack
    std::string anchor = target;
    if (tile == target) {
        anchor = source->tiles.front() == tile ? source->tiles[1] : source->tiles.front();
    }
    const std::string maximised = m_maximised;
    remove_tile(tile);
    if (!add_tile(tile, anchor, side, index)) {
        return false;
    }
    if (maximised == tile) {
        m_maximised = tile;
    }
    return true;
}

//=============================================================================================================

bool TileLayout::gather_into(const std::string& tile)
{
    std::vector<int> path;
    if (!m_root || !find(*m_root, tile, path) || !m_root->split) {
        return false;
    }
    const Node* own = node_at(path);
    std::vector<std::string> tabs = own->tiles;
    const std::string shown = own->tiles[static_cast<std::size_t>(std::clamp(own->active, 0, static_cast<int>(own->tiles.size()) - 1))];
    for (const std::string& other : tiles()) {
        if (std::ranges::find(tabs, other) == tabs.end()) {
            tabs.push_back(other);
        }
    }
    const std::string focus = m_focus.empty() ? shown : m_focus;
    Node stack;
    stack.tiles = std::move(tabs);
    stack.active = static_cast<int>(std::ranges::find(stack.tiles, focus) - stack.tiles.begin());
    if (stack.active >= static_cast<int>(stack.tiles.size())) {
        stack.active = static_cast<int>(std::ranges::find(stack.tiles, shown) - stack.tiles.begin());
    }
    m_root = std::move(stack);
    m_focus = m_root->tiles[static_cast<std::size_t>(m_root->active)];
    m_maximised.clear();
    return true;
}

//=============================================================================================================

bool TileLayout::tile_all(TileGrid grid)
{
    if (!m_root) {
        return false;
    }
    const std::vector<std::string> all = tiles();
    const auto stack_of_one = [](const std::string& tile) {
        Node stack;
        stack.tiles = {tile};
        return stack;
    };
    const auto split_of = [](SplitOrientation orientation, std::vector<Node> children) {
        Node split;
        split.split = true;
        split.orientation = orientation;
        split.weights.assign(children.size(), 1.0 / static_cast<double>(children.size()));
        split.children = std::move(children);
        return split;
    };
    Node root;
    if (all.size() == 1) {
        root = stack_of_one(all.front());
    } else if (grid == TileGrid::Columns || grid == TileGrid::Rows) {
        std::vector<Node> children;
        children.reserve(all.size());
        for (const std::string& tile : all) {
            children.push_back(stack_of_one(tile));
        }
        root = split_of(grid == TileGrid::Columns ? SplitOrientation::Horizontal : SplitOrientation::Vertical, std::move(children));
    } else {
        // Rows of ceil(sqrt(n)) columns: 4 tiles in 2 x 2, 5 in 3 + 2, 7 in 3 + 3 + 1
        const auto columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(all.size()))));
        std::vector<Node> rows;
        for (std::size_t first = 0; first < all.size(); first += columns) {
            std::vector<Node> row;
            for (std::size_t i = first; i < std::min(all.size(), first + columns); ++i) {
                row.push_back(stack_of_one(all[i]));
            }
            rows.push_back(row.size() == 1 ? std::move(row.front()) : split_of(SplitOrientation::Horizontal, std::move(row)));
        }
        root = rows.size() == 1 ? std::move(rows.front()) : split_of(SplitOrientation::Vertical, std::move(rows));
    }
    const std::string before = to_json();
    m_root = std::move(root);
    m_maximised.clear();
    return to_json() != before;
}

//=============================================================================================================

std::vector<std::string> TileLayout::stack_of(const std::string& tile) const
{
    std::vector<int> path;
    if (!m_root || !find(*m_root, tile, path)) {
        return {};
    }
    return node_at(path)->tiles;
}

//=============================================================================================================

bool TileLayout::activate(const std::string& tile)
{
    std::vector<int> path;
    if (!m_root || !find(*m_root, tile, path)) {
        return false;
    }
    Node* node = node_at(path);
    node->active = static_cast<int>(std::ranges::find(node->tiles, tile) - node->tiles.begin());
    m_focus = tile;
    return true;
}

//=============================================================================================================

bool TileLayout::contains(const std::string& tile) const
{
    std::vector<int> path;
    return m_root && find(*m_root, tile, path);
}

//=============================================================================================================

std::vector<std::string> TileLayout::tiles() const
{
    std::vector<std::string> result;
    if (m_root) {
        collect(*m_root, result);
    }
    return result;
}

//=============================================================================================================

bool TileLayout::maximise(const std::string& tile)
{
    if (!activate(tile)) {
        return false;
    }
    m_maximised = tile;
    return true;
}

//=============================================================================================================

void TileLayout::restore()
{
    m_maximised.clear();
}

//=============================================================================================================

std::optional<TileLayout::ParkedTile> TileLayout::park(const std::string& tile)
{
    std::vector<int> path;
    if (!m_root || !find(*m_root, tile, path)) {
        return std::nullopt;
    }
    ParkedTile record;
    record.tile = tile;
    const Node* stack = node_at(path);
    if (stack->tiles.size() > 1) {
        // A tab returns onto its stack
        for (const std::string& other : stack->tiles) {
            if (other != tile) {
                record.anchor = other;
                break;
            }
        }
        record.side = DockSide::Center;
    } else if (!path.empty()) {
        // A stack returns beside its neighbour in the parent split
        const Node* parent = node_at(std::vector<int>(path.begin(), path.end() - 1));
        const int at = path.back();
        const int neighbour = at > 0 ? at - 1 : at + 1;
        std::vector<std::string> neighbours;
        collect(parent->children[static_cast<std::size_t>(neighbour)], neighbours);
        record.anchor = neighbours.empty() ? std::string() : neighbours.front();
        const bool horizontal = parent->orientation == SplitOrientation::Horizontal;
        const DockSide after = horizontal ? DockSide::Right : DockSide::Bottom;
        record.side = at > 0 ? after : opposite(after);
    }
    remove_tile(tile);
    return record;
}

//=============================================================================================================

bool TileLayout::unpark(const ParkedTile& record, const std::vector<ParkedTile>& others)
{
    // An anchor that is parked itself stands for the tile it returns to
    std::string anchor = record.anchor;
    DockSide side = record.side;
    for (std::size_t hops = 0; !anchor.empty() && !contains(anchor) && hops <= others.size(); ++hops) {
        const auto next = std::ranges::find(others, anchor, &ParkedTile::tile);
        if (next == others.end()) {
            anchor.clear();
            break;
        }
        anchor = next->anchor;
        side = side == DockSide::Center ? next->side : side;
    }
    if (!anchor.empty() && contains(anchor)) {
        return add_tile(record.tile, anchor, side);
    }
    return add_tile(record.tile, {}, m_root ? DockSide::Right : DockSide::Center);
}

//=============================================================================================================

bool TileLayout::detach(const std::string& tile)
{
    std::optional<ParkedTile> record = park(tile);
    if (!record) {
        return false;
    }
    m_detached.push_back(std::move(*record));
    return true;
}

//=============================================================================================================

bool TileLayout::redock(const std::string& tile)
{
    const auto it = std::ranges::find(m_detached, tile, &ParkedTile::tile);
    if (it == m_detached.end()) {
        return false;
    }
    const ParkedTile record = std::move(*it);
    m_detached.erase(it);
    return unpark(record, m_hidden);
}

//=============================================================================================================

bool TileLayout::hide(const std::string& tile)
{
    std::optional<ParkedTile> record = park(tile);
    if (!record) {
        return false;
    }
    m_hidden.push_back(std::move(*record));
    return true;
}

//=============================================================================================================

bool TileLayout::show(const std::string& tile)
{
    const auto it = std::ranges::find(m_hidden, tile, &ParkedTile::tile);
    if (it == m_hidden.end()) {
        return false;
    }
    const ParkedTile record = std::move(*it);
    m_hidden.erase(it);
    return unpark(record, m_hidden);
}

//=============================================================================================================

bool TileLayout::is_hidden(const std::string& tile) const
{
    return std::ranges::find(m_hidden, tile, &ParkedTile::tile) != m_hidden.end();
}

//=============================================================================================================

void TileLayout::arrange_node(const Node& node, const Rect& rect, double gap, std::vector<int>& path, TileArrangement& out) const
{
    if (!node.split) {
        TileStackSlot slot;
        slot.rect = rect;
        slot.tiles = node.tiles;
        slot.active = std::clamp(node.active, 0, std::max(0, static_cast<int>(node.tiles.size()) - 1));
        out.stacks.push_back(std::move(slot));
        return;
    }
    const bool horizontal = node.orientation == SplitOrientation::Horizontal;
    const std::size_t n = node.children.size();
    const double total = horizontal ? rect.width : rect.height;
    const double extent = std::max(0.0, total - gap * static_cast<double>(n - 1));
    double position = horizontal ? rect.x : rect.y;
    std::vector<double> starts(n);
    std::vector<double> sizes(n);
    double consumed = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        // Whole units, the last child takes the rest
        const double size = i + 1 == n ? extent - consumed : std::round(extent * node.weights[i]);
        starts[i] = position;
        sizes[i] = size;
        consumed += size;
        position += size + gap;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Rect child = horizontal ? Rect{starts[i], rect.y, sizes[i], rect.height} : Rect{rect.x, starts[i], rect.width, sizes[i]};
        path.push_back(static_cast<int>(i));
        arrange_node(node.children[i], child, gap, path, out);
        path.pop_back();
        if (i + 1 < n) {
            TileDividerSlot divider;
            const double at = starts[i] + sizes[i];
            divider.rect = horizontal ? Rect{at, rect.y, gap, rect.height} : Rect{rect.x, at, rect.width, gap};
            divider.path = path;
            divider.index = static_cast<int>(i);
            divider.orientation = node.orientation;
            divider.first_start = starts[i];
            divider.pair_size = sizes[i] + sizes[i + 1];
            divider.extent = extent;
            out.dividers.push_back(std::move(divider));
        }
    }
}

//=============================================================================================================

TileArrangement TileLayout::arrange(const Rect& area, double gap) const
{
    TileArrangement result;
    if (!m_root) {
        return result;
    }
    if (!m_maximised.empty()) {
        std::vector<int> path;
        if (find(*m_root, m_maximised, path)) {
            std::vector<int> unused;
            arrange_node(*node_at(path), area, gap, unused, result);
            return result;
        }
    }
    std::vector<int> path;
    arrange_node(*m_root, area, gap, path, result);
    return result;
}

//=============================================================================================================

bool TileLayout::drag_divider(const TileDividerSlot& divider, double position, double minimum)
{
    Node* node = node_at(divider.path);
    if (!node || !node->split || divider.index < 0 || divider.index + 1 >= static_cast<int>(node->children.size()) || divider.extent <= 0.0) {
        return false;
    }
    const double gap = divider.rect.width > 0.0 && divider.orientation == SplitOrientation::Horizontal ? divider.rect.width : divider.rect.height;
    const double low = std::min(minimum, divider.pair_size / 2.0);
    const double first = std::clamp(position - gap / 2.0 - divider.first_start, low, divider.pair_size - low);
    const auto i = static_cast<std::size_t>(divider.index);
    const double pairWeight = node->weights[i] + node->weights[i + 1];
    const double before = node->weights[i];
    node->weights[i] = pairWeight * first / divider.pair_size;
    node->weights[i + 1] = pairWeight - node->weights[i];
    return std::abs(node->weights[i] - before) > 1e-9;
}

//=============================================================================================================

std::vector<double> TileLayout::weights(const std::vector<int>& path) const
{
    const Node* node = node_at(path);
    return node && node->split ? node->weights : std::vector<double>();
}

//=============================================================================================================

std::string TileLayout::to_json() const
{
    const auto write = [](const auto& self, const Node& node) -> JSONObject {
        JSONObject object;
        if (!node.split) {
            object.insert("tabs", JSONArray::from_string_list(node.tiles));
            object.insert("active", node.active);
            return object;
        }
        object.insert("split", node.orientation == SplitOrientation::Horizontal ? "horizontal" : "vertical");
        JSONArray weights;
        JSONArray children;
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            // Named values: moving a JSONValue temporary into the array trips GCC 14's -Wmaybe-uninitialized at -O1
            const JSONValue weight(std::round(node.weights[i] * 1e4) / 1e4);
            weights.append(weight);
            const JSONValue child(self(self, node.children[i]));
            children.append(child);
        }
        object.insert("weights", std::move(weights));
        object.insert("children", std::move(children));
        return object;
    };
    JSONObject document;
    document.insert("version", kVersion);
    document.insert("focus", m_focus);
    document.insert("maximised", m_maximised);
    if (m_root) {
        document.insert("root", write(write, *m_root));
    } else {
        document.insert("root", JSONValue(nullptr));
    }
    const auto parked = [](const std::vector<ParkedTile>& records) {
        JSONArray list;
        for (const ParkedTile& d : records) {
            JSONObject entry;
            entry.insert("tile", d.tile);
            entry.insert("anchor", d.anchor);
            entry.insert("side", std::string(side_name(d.side)));
            list.append(std::move(entry));
        }
        return list;
    };
    document.insert("detached", parked(m_detached));
    document.insert("hidden", parked(m_hidden));
    return JSONDocument(std::move(document)).to_json(JSONDocument::Compact);
}

//=============================================================================================================

std::optional<TileLayout> TileLayout::from_json(std::string_view json)
{
    JSONParseError error;
    const JSONDocument document = JSONDocument::from_json(json, &error);
    if (error.error != JSONParseError::NoError || !document.is_object() || document["version"].to_int() != kVersion) {
        return std::nullopt;
    }
    std::vector<std::string> seen;
    bool valid = true;
    const auto read = [&seen, &valid](const auto& self, const JSONValue& value) -> Node {
        Node node;
        const JSONObject& object = value.to_object();
        if (object.contains("tabs")) {
            node.tiles = object["tabs"].to_array().to_string_list();
            node.active = std::clamp(object["active"].to_int(), 0, std::max(0, static_cast<int>(node.tiles.size()) - 1));
            for (const std::string& tile : node.tiles) {
                valid = valid && !tile.empty() && std::ranges::find(seen, tile) == seen.end();
                seen.push_back(tile);
            }
            valid = valid && !node.tiles.empty();
            return node;
        }
        node.split = true;
        node.orientation = object["split"].to_string() == "vertical" ? SplitOrientation::Vertical : SplitOrientation::Horizontal;
        const JSONArray& children = object["children"].to_array();
        const JSONArray& weights = object["weights"].to_array();
        valid = valid && children.size() >= 2 && weights.size() == children.size();
        for (std::size_t i = 0; i < children.size() && valid; ++i) {
            node.children.push_back(self(self, children[i]));
            node.weights.push_back(i < weights.size() ? weights[i].to_double(1.0) : 1.0);
        }
        normalise(node);
        return node;
    };
    TileLayout layout;
    if (document["root"].is_object()) {
        layout.m_root = read(read, document["root"]);
    }
    if (!valid) {
        return std::nullopt;
    }
    layout.m_focus = document["focus"].to_std_string();
    layout.m_maximised = document["maximised"].to_std_string();
    if (!layout.m_focus.empty() && !layout.contains(layout.m_focus)) {
        layout.m_focus.clear();
    }
    if (!layout.m_maximised.empty() && !layout.contains(layout.m_maximised)) {
        layout.m_maximised.clear();
    }
    for (const auto& [key, records] : {std::pair{"detached", &layout.m_detached}, std::pair{"hidden", &layout.m_hidden}}) {
        for (const JSONValue& entry : document[key].to_array(JSONArray())) {
            ParkedTile d;
            d.tile = entry["tile"].to_std_string();
            d.anchor = entry["anchor"].to_std_string();
            d.side = side_from(entry["side"].to_string());
            if (d.tile.empty() || layout.contains(d.tile) || std::ranges::find(seen, d.tile) != seen.end()) {
                return std::nullopt;
            }
            seen.push_back(d.tile);
            records->push_back(std::move(d));
        }
    }
    return layout;
}

//=============================================================================================================

const std::vector<TileLayout::ParkedTile>& TileLayout::hidden() const
{
    return m_hidden;
}

//=============================================================================================================

const std::string& TileLayout::focused_tile() const
{
    return m_focus;
}

//=============================================================================================================

bool TileLayout::empty() const
{
    return !m_root.has_value();
}

//=============================================================================================================

const std::string& TileLayout::maximised() const
{
    return m_maximised;
}

//=============================================================================================================

const std::vector<TileLayout::ParkedTile>& TileLayout::detached() const
{
    return m_detached;
}
