//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_scene.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of DigitizeScene.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_scene.h"

#include <mne/fwd/fwd.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The skin of the scalp, as MNE Analyze draws the scalp of its Alignment step. */
constexpr Color kSkin{214, 176, 152};

/** The teal of MNE Digitize for the electrodes. */
constexpr Color kElectrode{0, 150, 140};

JSONArray json_mm(const Vector3d& r)
{
    return JSONArray{r.x() * 1000.0, r.y() * 1000.0, r.z() * 1000.0};
}

/** The camera looking at the head from a direction (head frame: x right, y to the nasion, z up), the vertex up. */
Quaternionf camera_from(const std::string& direction)
{
    Vector3f from = Vector3f::UnitY();
    Vector3f up = Vector3f::UnitZ();
    if (direction == "left") {
        from = Vector3f(-1.0F, 0.12F, 0.12F);
    } else if (direction == "right") {
        from = Vector3f(1.0F, 0.12F, 0.12F);
    } else if (direction == "back") {
        from = Vector3f(0.2F, -1.0F, 0.25F);
    } else if (direction == "top") {
        from = Vector3f::UnitZ();
        up = Vector3f::UnitY();
    }
    from.normalize();
    up = (up - from * from.dot(up)).normalized();
    Matrix3f rotation;
    rotation.col(0) = up.cross(from);
    rotation.col(1) = up;
    rotation.col(2) = from;
    return Quaternionf(rotation);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Color mne::digitize_point_color(const DigitizationPoint& point)
{
    switch (point.kind) {
        case FIFFV_POINT_CARDINAL:
            return point.ident == 1 ? Color{220, 50, 47} : (point.ident == 2 ? Color{40, 170, 70} : Color{40, 100, 220});
        case FIFFV_POINT_HPI:
            return Color{240, 170, 30};
        case FIFFV_POINT_EEG:
            return kElectrode;
        default:
            break;
    }
    return Color{150, 150, 150};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigitizeScene::DigitizeScene(DigitizeSession& session, Dispatcher dispatcher)
: m_session(session)
, m_tree(std::make_unique<BrainSceneTree>())
, m_view(std::make_unique<BrainSceneView>(std::move(dispatcher)))
, m_theme(Theme::light(ThemeAccent::Teal))
{
    m_view->setTree(m_tree.get());
    m_view->setInfoPanelVisible(false);
    m_view->setBemShaderMode("Standard");
    m_view->setInitialCameraRotation(camera_from(session.view()) * perspective_preset_rotation().inverse());
    rebuild_surface();
    place_points();
    place_live();
}

//=============================================================================================================

DigitizeScene::~DigitizeScene()
{
    m_view->setTree(nullptr);
}

//=============================================================================================================

void DigitizeScene::set_theme(const Theme& theme)
{
    m_theme = theme;
    place_points();
}

//=============================================================================================================

void DigitizeScene::update(DigitizeSession::Change change)
{
    switch (change) {
        case DigitizeSession::Change::Surface:
            m_scaleShown.clear();
            rebuild_surface();
            place_points();
            place_live();
            break;
        case DigitizeSession::Change::Points:
            rebuild_surface();
            place_points();
            place_live();
            break;
        case DigitizeSession::Change::Device:
        case DigitizeSession::Change::Stylus:
            place_live();
            break;
        case DigitizeSession::Change::View:
            m_view->setInitialCameraRotation(camera_from(m_session.view()) * perspective_preset_rotation().inverse());
            break;
        case DigitizeSession::Change::Saved:
            break;
    }
}

//=============================================================================================================

void DigitizeScene::rebuild_surface()
{
    const std::optional<DigitizeHeadSurface>& surface = m_session.surface();
    if (!surface) {
        if (m_headNode >= 0) {
            m_tree->remove(m_headNode);
            m_headNode = -1;
        }
        return;
    }
    // The template follows the fiducials taken: rebuilt when they change
    const HeadDigitization& digitization = m_session.digitization();
    std::vector<double> key;
    for (const char* label : {"LPA", "Nasion", "RPA"}) {
        if (const std::optional<std::size_t> found = digitization.find(label)) {
            if (const std::optional<Vector3d> position = digitization.head_position(digitization.points()[*found])) {
                key.insert(key.end(), {position->x(), position->y(), position->z()});
            }
        }
    }
    // Refine height at eight non-fiducial points, then when their number doubles.
    std::size_t bucket = 0;
    for (std::size_t count = digitization.points().size() - static_cast<std::size_t>(digitization.count(FIFFV_POINT_CARDINAL)); count >= 8; count /= 2) {
        ++bucket;
    }
    key.push_back(static_cast<double>(bucket));
    key.push_back(surface->is_template ? 1.0 : 0.0);
    key.push_back(static_cast<double>(surface->vertices.rows()));
    if (m_headNode >= 0 && key == m_scaleShown) {
        return;
    }
    m_scaleShown = key;
    if (m_headNode >= 0) {
        m_tree->remove(m_headNode);
    }
    BEMSurface scalp;
    scalp.id = FIFFV_BEM_SURF_ID_HEAD;
    scalp.coord_frame = FIFFV_COORD_HEAD;
    const MatrixX3f vertices = surface->head_vertices(digitization);
    scalp.np = static_cast<int>(vertices.rows());
    scalp.rr = vertices;
    scalp.ntri = static_cast<int>(surface->triangles.rows());
    scalp.itris = surface->triangles;
    m_headNode = m_tree->addBemSurface("head", "head", scalp);
    m_tree->setColor(m_headNode, kSkin);
    m_view->setBemVisible("head", true);
    frame_camera();
}

//=============================================================================================================

void DigitizeScene::frame_camera()
{
    // The head, and the helmet around it when it is shown
    Vector3f low = Vector3f::Constant(std::numeric_limits<float>::max());
    Vector3f high = Vector3f::Constant(std::numeric_limits<float>::lowest());
    if (m_headNode >= 0) {
        const auto& scalp = std::get<std::shared_ptr<const BEMSurface>>(m_tree->node(m_headNode).payload);
        low = scalp->rr.colwise().minCoeff().transpose();
        high = scalp->rr.colwise().maxCoeff().transpose();
    }
    if (m_helmet && m_helmet->vertices.rows() > 0) {
        low = low.cwiseMin(m_helmet->vertices.colwise().minCoeff().transpose());
        high = high.cwiseMax(m_helmet->vertices.colwise().maxCoeff().transpose());
    }
    if ((high - low).minCoeff() > 0.0F) {
        m_view->setCameraFocusOverride((low + high) * 0.5F, (high - low).maxCoeff());
    }
}

//=============================================================================================================

void DigitizeScene::set_helmet(const std::optional<DigitizeHelmet>& helmet)
{
    m_helmet = helmet;
    // The helmet as the MEG sensors' helmet of a recording: a translucent shell around the head
    BEMSurface surface;
    surface.coord_frame = FIFFV_COORD_HEAD;
    if (helmet) {
        surface.np = static_cast<int>(helmet->vertices.rows());
        surface.rr = helmet->vertices;
        surface.ntri = static_cast<int>(helmet->triangles.rows());
        surface.itris = helmet->triangles;
    }
    m_view->setMegHelmet(surface);
    m_view->setSensorVisible("MEG Helmet", helmet.has_value());
    frame_camera();
}

//=============================================================================================================

void DigitizeScene::place_points()
{
    const HeadDigitization& digitization = m_session.digitization();
    std::vector<std::string> flagged;
    for (const DigitizationWarning& warning : digitization.warnings()) {
        flagged.push_back(warning.label);
    }
    m_markers.clear();
    for (const DigitizationPoint& point : digitization.points()) {
        const std::optional<Vector3d> position = digitization.head_position(point);
        if (!position) {
            continue;
        }
        // The fiducials large, as landmarks: a preauricular point digitized in front of the tragus may lie a few mm under the
        // skin of the MRI
        BrainMarker marker;
        marker.position = position->cast<float>();
        marker.color = digitize_point_color(point);
        marker.radius = point.kind == FIFFV_POINT_CARDINAL ? 0.008F : (point.kind == FIFFV_POINT_HPI ? 0.0045F : (point.kind == FIFFV_POINT_EEG ? 0.0038F : 0.0026F));
        m_markers.push_back(marker);
        // A point a check found is ringed in the negative colour of the theme
        if (std::ranges::find(flagged, point.label) != flagged.end()) {
            BrainMarker ring;
            ring.position = marker.position;
            ring.color = with_alpha(m_theme.negative, 130);
            ring.radius = point.kind == FIFFV_POINT_CARDINAL ? 0.012F : 0.0095F;
            ring.transparent = true;
            m_markers.push_back(ring);
        }
    }
    m_view->setStaticMarkers(m_markers);
    std::vector<BrainViewOverlay::LegendEntry> legend;
    if (m_session.surface() && m_session.surface()->is_template) {
        legend.push_back({"fsaverage template", kSkin, false, 1.0});
    }
    legend.push_back({"LPA", Color{220, 50, 47}, false, 0.9});
    legend.push_back({"Nasion", Color{40, 170, 70}, false, 0.9});
    legend.push_back({"RPA", Color{40, 100, 220}, false, 0.9});
    legend.push_back({"HPI coil", Color{240, 170, 30}, false, 0.75});
    legend.push_back({"EEG electrode", kElectrode, false, 0.65});
    legend.push_back({"Head shape point", Color{150, 150, 150}, false, 0.45});
    legend.push_back({"Next point", with_alpha(m_theme.accent, 120), true, 1.0});
    legend.push_back({"Stylus", Color{255, 255, 255}, false, 0.55});
    if (!flagged.empty()) {
        legend.push_back({"Found by a check", with_alpha(m_theme.negative, 130), true, 1.0});
    }
    m_view->setLegend(std::move(legend));
}

//=============================================================================================================

void DigitizeScene::place_live()
{
    m_live.clear();
    const DigitizationTarget target = m_session.digitization().next_target();
    if (const std::optional<Vector3d> expected = m_session.expected_position(target)) {
        BrainMarker next;
        next.position = expected->cast<float>();
        next.color = with_alpha(m_theme.accent, 120);
        next.radius = 0.009F;
        next.transparent = true;
        m_live.push_back(next);
    }
    if (const std::optional<Vector3d> stylus = m_session.stylus_head()) {
        BrainMarker tip;
        tip.position = stylus->cast<float>();
        tip.color = Color{255, 255, 255};
        tip.radius = 0.003F;
        m_live.push_back(tip);
    }
    m_view->setLiveMarkers(m_live);
}

//=============================================================================================================

JSONObject DigitizeScene::inspect() const
{
    JSONObject state{{"surface", m_session.surface() ? m_session.surface()->source : std::string()},
                     {"scaled_to_fiducials", m_session.surface() && m_session.surface()->is_template && m_session.digitization().reference_to_head().has_value()},
                     {"points_shown", static_cast<std::int64_t>(m_markers.size())},
                     {"frame", "head"}};
    const DigitizationTarget target = m_session.digitization().next_target();
    JSONObject next{{"label", target.label}};
    if (const std::optional<Vector3d> expected = m_session.expected_position(target)) {
        next.insert("position_mm", json_mm(*expected));
    }
    state.insert("next", next);
    if (const std::optional<Vector3d> stylus = m_session.stylus_head()) {
        state.insert("stylus_mm", json_mm(*stylus));
    }
    if (m_helmet && m_helmet->vertices.rows() > 0) {
        const Vector3d centre = m_helmet->vertices.colwise().mean().transpose().cast<double>();
        state.insert("helmet", JSONObject{{"system", m_helmet->system}, {"centre_mm", json_mm(centre)}, {"top_mm", m_helmet->vertices.col(2).maxCoeff() * 1000.0}});
    }
    return state;
}
