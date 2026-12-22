//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_tree.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainSceneTree definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_tree.h"

#include <mne/base/log.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/dig_point.h>
#include <mne/core/position_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrainSceneTree::BrainSceneTree()
: m_items(ItemTree::SelectionMode::Single)
{
}

//=============================================================================================================

BrainSceneTree::~BrainSceneTree() = default;

//=============================================================================================================

int BrainSceneTree::add(const std::string& text, int parent, Node node)
{
    const int id = m_items.add(text, parent);
    m_nodes.emplace(id, std::move(node));
    return id;
}

//=============================================================================================================

int BrainSceneTree::childNamed(int parent, const std::string& text) const
{
    for (const int child : children(parent)) {
        if (m_items.node(child).text == text) {
            return child;
        }
    }
    return -1;
}

//=============================================================================================================

int BrainSceneTree::subjectNode(const std::string& subject)
{
    const int existing = childNamed(-1, subject);
    if (existing >= 0) {
        return existing;
    }
    const int id = add(subject, -1, Node{});
    notify({Change::Type::Inserted, id, Property::Visible});
    return id;
}

//=============================================================================================================

int BrainSceneTree::addSurface(const std::string& subject, const std::string& hemi, const std::string& surfType, const mne::FreeSurferSurface& surface)
{
    const int subjectId = subjectNode(subject);
    int hemiId = childNamed(subjectId, hemi);
    if (hemiId < 0) {
        hemiId = add(hemi, subjectId, Node{});
        notify({Change::Type::Inserted, hemiId, Property::Visible});
    }
    Node node;
    node.kind = Kind::Surface;
    node.payload = SurfaceData{std::make_shared<const mne::FreeSurferSurface>(surface), nullptr};
    const int id = add(surfType, hemiId, std::move(node));
    notify({Change::Type::Inserted, id, Property::Visible});
    return id;
}

//=============================================================================================================

bool BrainSceneTree::addAnnotation(const std::string& subject, const std::string& hemi, const mne::FreeSurferAnnotation& annotation)
{
    const int subjectId = childNamed(-1, subject);
    const int hemiId = subjectId < 0 ? -1 : childNamed(subjectId, hemi);
    if (hemiId < 0) {
        return false;
    }
    const auto shared = std::make_shared<const mne::FreeSurferAnnotation>(annotation);
    bool applied = false;
    for (const int child : children(hemiId)) {
        Node& node = m_nodes.at(child);
        if (auto* surface = std::get_if<SurfaceData>(&node.payload)) {
            surface->annotation = shared;
            applied = true;
            notify({Change::Type::Changed, child, Property::Annotation});
        }
    }
    return applied;
}

//=============================================================================================================

int BrainSceneTree::addBemSurface(const std::string& subject, const std::string& bemName, const mne::BEMSurface& bemSurf)
{
    const int subjectId = subjectNode(subject);
    Node node;
    node.kind = Kind::BEM;
    // Colours by id: 4 head, 3 outer skull, 1 inner skull
    switch (bemSurf.id) {
        case 4:
            node.color = Color{128, 77, 77};
            break;
        case 3:
            node.color = Color{77, 128, 77};
            break;
        case 1:
            node.color = Color{77, 77, 128};
            break;
        default:
            node.color = Color{100, 100, 100};
            break;
    }
    node.payload = std::make_shared<const mne::BEMSurface>(bemSurf);
    const int id = add(bemName, subjectId, std::move(node));
    notify({Change::Type::Inserted, id, Property::Visible});
    return id;
}

//=============================================================================================================

mne::Expected<int> BrainSceneTree::addSensors(const std::string& type, std::span<const Sensor> sensors, std::int32_t frame)
{
    // The scene is in MRI coordinates; head coordinates reach it through the view's head to MRI transform
    if (frame != FIFFV_COORD_HEAD && frame != FIFFV_COORD_MRI) {
        return mne::frame_mismatch(std::format("BrainSceneTree::addSensors: the {} sensors", type), frame, FIFFV_COORD_HEAD);
    }
    Node groupNode;
    groupNode.frame = frame;
    const int group = add(type, -1, std::move(groupNode));
    for (const Sensor& sensor : sensors) {
        Node node;
        node.kind = Kind::Sensor;
        node.color = sensor.color;
        node.frame = frame;
        node.payload = sensor.data;
        add(sensor.name, group, std::move(node));
    }
    notify({Change::Type::Inserted, group, Property::Visible});
    return group;
}

//=============================================================================================================

int BrainSceneTree::addDipoles(const mne::Dipole& set)
{
    Node node;
    node.kind = Kind::Dipoles;
    // Dipole fits are in head coordinates
    node.frame = FIFFV_COORD_HEAD;
    node.payload = std::make_shared<const mne::Dipole>(set);
    const int id = add("Dipoles", -1, std::move(node));
    notify({Change::Type::Inserted, id, Property::Visible});
    return id;
}

//=============================================================================================================

mne::Expected<int> BrainSceneTree::addDigitizerData(std::span<const mne::DigPoint> digitizerPoints)
{
    if (digitizerPoints.empty()) {
        return -1;
    }
    // One frame for all points: head coordinates, which the view moves to MRI, or MRI coordinates
    const std::int32_t frame = digitizerPoints.front().coord_frame;
    for (const mne::DigPoint& point : digitizerPoints) {
        if (point.coord_frame != frame || (frame != FIFFV_COORD_HEAD && frame != FIFFV_COORD_MRI)) {
            return mne::frame_mismatch("BrainSceneTree::addDigitizerData: digitizer points", point.coord_frame, frame == FIFFV_COORD_MRI ? FIFFV_COORD_MRI : FIFFV_COORD_HEAD);
        }
    }

    // Cardinal points by ident, the others numbered within their kind
    std::array<PointData, 4> categories;
    categories[0].kind = DigitizerKind::Cardinal;
    categories[1].kind = DigitizerKind::HPI;
    categories[2].kind = DigitizerKind::EEG;
    categories[3].kind = DigitizerKind::Extra;
    for (const mne::DigPoint& point : digitizerPoints) {
        const Eigen::Vector3f position(point.r[0], point.r[1], point.r[2]);
        switch (point.kind) {
            case FIFFV_POINT_CARDINAL: {
                std::string name = std::format("Cardinal {}", point.ident);
                if (point.ident == FIFFV_POINT_NASION) {
                    name = "Nasion";
                } else if (point.ident == FIFFV_POINT_LPA) {
                    name = "LPA";
                } else if (point.ident == FIFFV_POINT_RPA) {
                    name = "RPA";
                }
                categories[0].positions.push_back(position);
                categories[0].names.push_back(std::move(name));
                break;
            }
            case FIFFV_POINT_HPI:
                categories[1].positions.push_back(position);
                categories[1].names.push_back(std::format("HPI {}", categories[1].positions.size()));
                break;
            case FIFFV_POINT_EEG:
                categories[2].positions.push_back(position);
                categories[2].names.push_back(std::format("EEG {}", categories[2].positions.size()));
                break;
            case FIFFV_POINT_EXTRA:
                categories[3].positions.push_back(position);
                categories[3].names.push_back(std::format("Extra {}", categories[3].positions.size()));
                break;
            default:
                categories[3].positions.push_back(position);
                categories[3].names.push_back(std::format("Unknown {}", categories[3].positions.size()));
                break;
        }
    }

    struct Style
    {
        const char* text;
        Color color;
        float scale;
    };
    // Cardinal green 2 mm, HPI dark red 3 mm, EEG cyan 1 mm, extra magenta 1 mm
    static constexpr std::array<Style, 4> kStyles = {Style{"Cardinal", Color{0, 255, 0}, 0.002f}, Style{"HPI", Color{128, 0, 0}, 0.003f},
                                                     Style{"EEG", Color{0, 255, 255}, 0.001f}, Style{"Extra", Color{255, 0, 255}, 0.001f}};
    Node groupNode;
    groupNode.frame = frame;
    const int group = add("Digitizer", -1, std::move(groupNode));
    std::size_t total = 0;
    for (std::size_t i = 0; i < categories.size(); ++i) {
        if (categories[i].positions.empty()) {
            continue;
        }
        total += categories[i].positions.size();
        Node node;
        node.kind = Kind::Digitizer;
        node.color = kStyles[i].color;
        node.frame = frame;
        categories[i].scale = kStyles[i].scale;
        node.payload = std::move(categories[i]);
        add(kStyles[i].text, group, std::move(node));
    }
    mne::Log::info("BrainSceneTree: added digitizer set with {} points in {} categories", total, children(group).size());
    notify({Change::Type::Inserted, group, Property::Visible});
    return group;
}

//=============================================================================================================

int BrainSceneTree::addSourceSpace(const mne::SourceSpaces& srcSpace)
{
    const int group = add("Source Space", -1, Node{});
    for (int h = 0; h < srcSpace.size(); ++h) {
        const auto& hemi = srcSpace[h];
        PointData points;
        points.scale = 0.00075f;
        points.positions.reserve(hemi.vertno.size());
        for (const mne::VertexIndex vertexIndex : hemi.vertno) {
            const int vertex = vertexIndex.value();
            if (vertex < 0 || vertex >= hemi.rr.rows()) {
                continue;
            }
            points.positions.emplace_back(hemi.rr(vertex, 0), hemi.rr(vertex, 1), hemi.rr(vertex, 2));
        }
        Node node;
        node.kind = Kind::SourceSpace;
        // Pinkish red
        node.color = Color{212, 28, 92};
        node.payload = std::move(points);
        add(h == 0 ? "LH" : "RH", group, std::move(node));
    }
    notify({Change::Type::Inserted, group, Property::Visible});
    return group;
}

//=============================================================================================================

int BrainSceneTree::addNetwork(const mne::ConnectivityNetwork& network, const std::string& name)
{
    std::string displayName = name;
    if (displayName.empty()) {
        displayName = network.method().empty() ? std::string("Network") : network.method();
    }
    std::string key = displayName;
    std::ranges::transform(key, key.begin(), [](unsigned char c) { return c == ' ' ? '_' : static_cast<char>(std::tolower(c)); });
    Node node;
    node.kind = Kind::Network;
    node.payload = "net_" + key;
    const int id = add(displayName, -1, std::move(node));
    notify({Change::Type::Inserted, id, Property::Visible});
    return id;
}

//=============================================================================================================

void BrainSceneTree::remove(int id)
{
    if (!contains(id)) {
        return;
    }
    notify({Change::Type::Removed, id, Property::Visible});
    forgetSubtree(id);
    m_items.remove(id);
}

//=============================================================================================================

void BrainSceneTree::clear()
{
    const std::vector<int> roots = m_items.roots();
    for (const int root : roots) {
        remove(root);
    }
}

//=============================================================================================================

const BrainSceneTree::Node& BrainSceneTree::node(int id) const
{
    return m_nodes.at(id);
}

//=============================================================================================================

int BrainSceneTree::find(std::span<const std::string> path) const
{
    int id = -1;
    for (const std::string& text : path) {
        id = childNamed(id, text);
        if (id < 0) {
            return -1;
        }
    }
    return id;
}

//=============================================================================================================

void BrainSceneTree::forgetSubtree(int id)
{
    // Recursively, without a growing work list: GCC 14 reports a false -Wstringop-overflow for one
    for (const int kid : m_items.children(id)) {
        forgetSubtree(kid);
    }
    m_nodes.erase(id);
}

//=============================================================================================================

void BrainSceneTree::appendPreorder(int id, std::vector<int>& result) const
{
    result.push_back(id);
    for (const int kid : m_items.children(id)) {
        appendPreorder(kid, result);
    }
}

//=============================================================================================================

std::vector<int> BrainSceneTree::nodes() const
{
    std::vector<int> result;
    result.reserve(m_nodes.size());
    for (const int root : m_items.roots()) {
        appendPreorder(root, result);
    }
    return result;
}

//=============================================================================================================

void BrainSceneTree::setVisible(int id, bool visible)
{
    if (!contains(id)) {
        return;
    }
    Node& node = m_nodes.at(id);
    if (node.visible != visible) {
        node.visible = visible;
        notify({Change::Type::Changed, id, Property::Visible});
    }
    // A group shows or hides what it holds
    for (const int child : children(id)) {
        setVisible(child, visible);
    }
}

//=============================================================================================================

void BrainSceneTree::setColor(int id, Color color)
{
    if (!contains(id)) {
        return;
    }
    m_nodes.at(id).color = color;
    notify({Change::Type::Changed, id, Property::Color});
}

//=============================================================================================================

void BrainSceneTree::setAlpha(int id, float alpha)
{
    if (!contains(id)) {
        return;
    }
    Node& node = m_nodes.at(id);
    const float opacity = std::clamp(alpha, 0.0f, 1.0f);
    if (node.alpha != opacity) {
        node.alpha = opacity;
        notify({Change::Type::Changed, id, Property::Color});
    }
}

//=============================================================================================================

void BrainSceneTree::setTransform(int id, const Eigen::Matrix4f& transform)
{
    if (!contains(id)) {
        return;
    }
    m_nodes.at(id).transform = transform;
    notify({Change::Type::Changed, id, Property::Transform});
}

//=============================================================================================================

Color BrainSceneTree::effectiveColor(int id) const
{
    const Node& n = m_nodes.at(id);
    Color color = n.color;
    color.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(color.a) * n.alpha));
    return color;
}

//=============================================================================================================

int BrainSceneTree::addListener(std::function<void(const Change&)> listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void BrainSceneTree::removeListener(int id)
{
    m_listeners.erase(id);
}

//=============================================================================================================

void BrainSceneTree::notify(const Change& change) const
{
    // A listener may remove itself or others; call a copy
    const auto listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}
