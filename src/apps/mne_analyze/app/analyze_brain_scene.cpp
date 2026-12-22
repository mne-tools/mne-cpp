//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_brain_scene.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeBrainScene: a brain scene of MNE Analyze that follows the session.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_brain_scene.h"

#include <mne/base/base.h>
#include <mne/fwd/fwd.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <string_view>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The camera preset of a view direction, as MNE-Python names them, for the hemispheres shown. */
int preset_of(const std::string& direction, const std::string& hemisphere)
{
    const bool right = hemisphere == "rh";
    if (direction == "lateral") {
        return static_cast<int>(right ? viz::ViewPreset::Right : viz::ViewPreset::Left);
    }
    if (direction == "medial") {
        return static_cast<int>(right ? viz::ViewPreset::Left : viz::ViewPreset::Right);
    }
    if (direction == "dorsal") {
        return static_cast<int>(viz::ViewPreset::Top);
    }
    if (direction == "ventral") {
        return static_cast<int>(viz::ViewPreset::Bottom);
    }
    if (direction == "rostral") {
        return static_cast<int>(viz::ViewPreset::Front);
    }
    if (direction == "caudal") {
        return static_cast<int>(viz::ViewPreset::Back);
    }
    return static_cast<int>(viz::ViewPreset::Perspective);
}

/** @return The shader of a shading of the view state. */
std::string shader_name(const std::string& shading)
{
    if (shading == "holographic") {
        return "Holographic";
    }
    if (shading == "anatomical") {
        return "Anatomical";
    }
    if (shading == "xray") {
        return "XRay";
    }
    return "Standard";
}

/** @return The colour of a BEM layer: each its own, as MNE's BEM plots tell them apart, or one fixed bone colour. */
viz::Color bem_color(const std::string& layer, bool fixed)
{
    if (fixed) {
        return viz::Color{226, 218, 198};
    }
    if (layer == "head") {
        return viz::Color{128, 77, 77};
    }
    if (layer == "outer_skull") {
        return viz::Color{77, 128, 77};
    }
    if (layer == "inner_skull") {
        return viz::Color{77, 77, 128};
    }
    return viz::Color{100, 100, 100};
}

std::string bem_name(int id)
{
    switch (id) {
        case FIFFV_BEM_SURF_ID_HEAD:
            return "head";
        case FIFFV_BEM_SURF_ID_SKULL:
            return "outer_skull";
        case FIFFV_BEM_SURF_ID_BRAIN:
            return "inner_skull";
        default:
            return std::format("surface_{}", id);
    }
}

viz::Image image_of(const RasterImage& raster)
{
    viz::Image image = viz::Image::transparent(raster.width(), raster.height());
    for (int y = 0; y < raster.height(); ++y) {
        for (int x = 0; x < raster.width(); ++x) {
            const RGB c = raster.pixel(x, y);
            image.set_pixel(x, y, viz::Color{c.r, c.g, c.b, 255});
        }
    }
    return image;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Eigen::Quaternionf mne::analyze_view_rotation(const std::string& direction, const std::string& hemisphere, const Eigen::Matrix3d& talairach)
{
    // The preset in the Talairach-aligned axes, taken back to the MRI as mne's _set_3d_view(rigid=...) does
    const Eigen::Quaternionf aligned(Eigen::Matrix3f(talairach.transpose().cast<float>()));
    return (aligned * viz::view_preset_rotation(preset_of(direction, hemisphere))).normalized();
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeBrainScene::AnalyzeBrainScene(AnalyzeSession& session, Mode mode, viz::Dispatcher dispatcher)
: m_session(session)
, m_mode(mode)
, m_tree(std::make_unique<viz::BrainSceneTree>())
, m_view(std::make_unique<viz::BrainSceneView>(std::move(dispatcher)))
{
    m_view->setInfoPanelVisible(false);
    m_view->setSensorTransEnabled(true);
    m_view->callbacks().source_estimate_loaded = [this](int) {
        m_estimateShown = true;
        apply_view();
    };
    rebuild();
}

//=============================================================================================================

AnalyzeBrainScene::~AnalyzeBrainScene()
{
    m_view->stopAllStreaming();
    m_view->setElectrodes(nullptr);
    for (int i = 0; i < 3; ++i) {
        m_view->setSlice(i, nullptr);
    }
    m_view->setTree(nullptr);
}

//=============================================================================================================

void AnalyzeBrainScene::update(AnalyzeSession::Change change)
{
    switch (change) {
        case AnalyzeSession::Change::Subject:
            rebuild();
            break;
        case AnalyzeSession::Change::Files:
            if (scene_files() != m_sceneFiles) {
                rebuild();
            } else if (m_mode == Mode::Multimodal && m_session.mri() != m_slicedVolume) {
                slice_mri();
                apply_view();
            }
            break;
        case AnalyzeSession::Change::Estimate:
            load_estimate();
            apply_view();
            break;
        case AnalyzeSession::Change::View:
        case AnalyzeSession::Change::Pick:
            slice_mri();
            apply_view();
            break;
        case AnalyzeSession::Change::Step:
            apply_view();
            break;
        case AnalyzeSession::Change::Selection:
            break;
        case AnalyzeSession::Change::Labels:
            load_network();
            apply_view();
            break;
        case AnalyzeSession::Change::Dipoles:
            place_dipoles();
            apply_view();
            break;
        case AnalyzeSession::Change::Coregistration: {
            // A new scalp or the first points rebuild the scene; a new transform moves what is in head coordinates
            const AnalyzeCoregistration& coreg = m_session.coregistration();
            const std::filesystem::path head = coreg.active() ? coreg.head_file : std::filesystem::path();
            if (head != m_coregHead || m_session.head_to_mri().has_value() != m_headToMri) {
                rebuild();
                break;
            }
            if (const std::optional<Transform> headToMri = m_session.head_to_mri()) {
                m_view->setTransformation(*headToMri);
            }
            place_dipoles();
            place_coreg();
            apply_view();
            break;
        }
    }
}

//=============================================================================================================

AnalyzeBrainScene::SceneFiles AnalyzeBrainScene::scene_files() const
{
    // Only files used by place_subject_data can change the geometry. Estimates, networks and the subject's
    // own surfaces have separate notifications. A project can add or remove several inputs at once.
    SceneFiles inputs;
    if (m_session.morph_shown()) {
        return inputs;
    }
    const auto include = [&inputs](const AnalyzeSession::File* file) {
        if (file) {
            inputs.push_back(file->content);
        }
    };
    for (const AnalyzeFileKind kind : {AnalyzeFileKind::Transform, AnalyzeFileKind::Inverse, AnalyzeFileKind::Forward}) {
        include(m_session.latest_of_subject(kind));
    }
    include(m_session.latest(AnalyzeFileKind::Evoked));
    if (!m_session.coregistration().active() && !m_session.latest(AnalyzeFileKind::Evoked)) {
        const auto* raw = m_session.latest(AnalyzeFileKind::Raw);
        include(raw ? raw : m_session.latest(AnalyzeFileKind::Digitizer));
    }
    include(m_session.latest(AnalyzeFileKind::Dipoles));
    include(m_session.latest(AnalyzeFileKind::SourceSpace));
    for (const auto& file : m_session.files()) {
        if (file.content->bem) {
            include(&file);
        }
    }
    if (m_mode == Mode::Multimodal) {
        include(m_session.latest(AnalyzeFileKind::Image));
        if (const auto* electrodes = m_session.latest(AnalyzeFileKind::Electrodes)) {
            include(electrodes);
            include(m_session.latest(AnalyzeFileKind::ContactValues));
            if (electrodes->content->electrode_frame == "scanner") {
                include(m_session.latest(AnalyzeFileKind::MriVolume));
            }
        }
    }
    return inputs;
}

//=============================================================================================================

void AnalyzeBrainScene::rebuild()
{
    m_sceneFiles = scene_files();
    m_view->stopAllStreaming();
    m_view->setElectrodes(nullptr);
    m_view->clearEvoked();
    m_view->setVideoOverlayEnabled(false);
    // Attach the complete cortex in one pass instead of refreshing bounds and transforms after every insertion.
    m_view->setTree(nullptr);
    m_tree->clear();
    m_view->clearTransformation();
    m_notes.clear();
    m_placed.clear();
    m_bemNames.clear();
    m_bemNodes.clear();
    m_bemColors.clear();
    m_scalpForField = false;
    m_fieldMegSurface.clear();
    m_coregMarkers.clear();
    m_dipoleMarkers.clear();
    m_dipoleNode = -1;
    m_coregHead.clear();
    m_headNode = -1;
    m_view->clearStaticMarkers();
    m_hasSensors = false;
    m_hasField = false;
    m_hasVideo = false;
    m_fieldCondition = -1;
    m_estimateShown = false;
    m_headToMri = m_session.head_to_mri().has_value();
    m_preset.clear();
    m_hemisphere.clear();
    m_viewportDirections.clear();
    m_electrodes.reset();

    const AnalyzeSubject& subject = m_session.subject();
    const std::string name = subject.empty() ? std::string("subject") : subject.name;
    for (const auto& [key, surface] : subject.surfaces) {
        const std::string hemi = key.substr(0, 2);
        const std::string type = key.substr(3);
        // The multimodal scene lies in the MRI: no inflated or sphere surface there
        if (m_mode == Mode::Multimodal && (type == "inflated" || type == "sphere")) {
            continue;
        }
        m_tree->addSurface(name, hemi, type, *surface);
    }
    for (int hemi = 0; hemi < 2; ++hemi) {
        if (const auto& aparc = subject.aparc.at(static_cast<std::size_t>(hemi))) {
            m_tree->addAnnotation(name, hemi == 0 ? "lh" : "rh", *aparc);
        }
    }
    m_view->setTree(m_tree.get());
    if (!subject.empty()) {
        m_placed.push_back("cortex");
    }

    // An estimate morphed to another subject is shown on that subject's cortex alone: the measurement, the BEM, the
    // alignment and the source space belong to the subject it came from (D45)
    if (m_session.morph_shown()) {
        m_notes.push_back(std::format("The estimate is morphed to {}: the measurement, BEM and alignment of {} are not shown on it", name, m_session.morph_other_subject()));
    } else {
        place_subject_data(name);
    }
    m_slicedVolume.reset();
    m_slicedAt = {1e9, 1e9, 1e9};
    slice_mri();
    load_estimate();
    place_coreg();
    m_networkShown = nullptr;
    load_network();
    apply_view();
}

//=============================================================================================================

void AnalyzeBrainScene::load_network()
{
    // The network of the label time courses, its nodes at the labels' centroids in MRI surface RAS
    const ConnectivityNetwork* network = m_mode == Mode::Cortex && !m_session.morph_shown() ? m_session.network() : nullptr;
    if (network == m_networkShown) {
        return;
    }
    m_view->clearNetwork();
    m_networkShown = network;
    m_networkMax = 0.0;
    if (network == nullptr) {
        return;
    }
    if (m_view->loadNetwork(*network, "Network")) {
        for (const NetworkEdge& edge : network->edges()) {
            if (edge.source() != edge.target()) {
                m_networkMax = std::max(m_networkMax, std::abs(edge.weight()));
            }
        }
        m_placed.emplace_back("network");
    } else {
        m_networkShown = nullptr;
        m_notes.emplace_back("The connectivity network is not in MRI coordinates");
    }
}

//=============================================================================================================

void AnalyzeBrainScene::place_subject_data(const std::string& name)
{
    // Head coordinates move to the MRI with the session's transform, or stay out
    const std::optional<Transform> headToMri = m_session.head_to_mri();
    if (headToMri) {
        m_view->setTransformation(*headToMri);
    }
    const auto needs_transform = [&](const std::string& what) {
        m_notes.push_back(std::format("{} are in head coordinates: open a -trans.fif (or an inverse operator) to place them on the MRI", what));
    };
    // The sensors of the coregistration's measurement while there is one, else of the measurement opened last
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    std::filesystem::path measurement = coreg.active() ? coreg.digitization : std::filesystem::path();
    for (const AnalyzeFileKind kind : {AnalyzeFileKind::Evoked, AnalyzeFileKind::Raw, AnalyzeFileKind::Digitizer}) {
        if (const AnalyzeSession::File* file = m_session.latest(kind); file != nullptr && measurement.empty()) {
            measurement = file->content->path;
        }
    }
    if (!measurement.empty()) {
        if (!headToMri) {
            needs_transform("Sensors and digitizer points");
        } else if (m_view->loadSensors(measurement)) {
            m_hasSensors = true;
            m_placed.push_back("sensors");
        }
    }
    if (!headToMri && (m_session.dipoles() != nullptr || m_session.latest(AnalyzeFileKind::Dipoles) != nullptr)) {
        needs_transform("Dipoles");
    }
    place_dipoles();
    // Every BEM surface opened, the newest of each name: a model's three layers and a dense head surface together
    for (auto file = m_session.files().rbegin(); file != m_session.files().rend(); ++file) {
        if ((file->content->kind != AnalyzeFileKind::Bem && file->content->kind != AnalyzeFileKind::BemSolution) || !file->content->bem) {
            continue;
        }
        for (const BEMSurface& surface : *file->content->bem) {
            if (surface.coord_frame != FIFFV_COORD_MRI) {
                m_notes.push_back(std::format("The BEM surface {} is not in MRI coordinates", BEMSurface::id_name(surface.id)));
                continue;
            }
            const std::string bemName = bem_name(surface.id);
            if (std::ranges::find(m_bemNames, bemName) == m_bemNames.end()) {
                const int node = m_tree->addBemSurface(name, bemName, surface);
                m_headNode = bemName == "head" ? node : m_headNode;
                m_bemNames.push_back(bemName);
                m_bemNodes[bemName] = node;
            }
        }
        if (std::ranges::find(m_placed, "bem") == m_placed.end()) {
            m_placed.push_back("bem");
        }
    }
    // The scalp of the coregistration, unless a head surface of a file is there
    if (coreg.active() && coreg.head && m_mode == Mode::Cortex) {
        m_coregHead = coreg.head_file;
        if (std::ranges::find(m_bemNames, "head") == m_bemNames.end()) {
            m_headNode = m_tree->addBemSurface(name, "head", *coreg.head);
            m_bemNames.emplace_back("head");
            m_bemNodes["head"] = m_headNode;
        }
        m_placed.emplace_back("scalp");
    }
    // The EEG field (and the MEG field on the scalp) lies on the subject's head surface, the one mne.make_field_map
    // takes (read_analyze_head_surface()), in MRI coordinates; without it the EEG field is not shown
    if (m_mode == Mode::Cortex && headToMri && std::ranges::find(m_bemNames, "head") == m_bemNames.end() && m_session.latest(AnalyzeFileKind::Evoked) != nullptr &&
        !m_session.subject().empty()) {
        if (Expected<BEMSurface> head = read_analyze_head_surface(m_session.subject().subjects_dir, m_session.subject().name); head && head->coord_frame == FIFFV_COORD_MRI) {
            m_headNode = m_tree->addBemSurface(name, "head", *head);
            m_bemNames.emplace_back("head");
            m_bemNodes["head"] = m_headNode;
            m_scalpForField = true;
        }
    }
    if (const AnalyzeSession::File* spaces = m_session.latest(AnalyzeFileKind::SourceSpace)) {
        const SourceSpaceHemisphere* first = spaces->content->source_spaces->hemisphereAt(0);
        if (first != nullptr && first->coord_frame == FIFFV_COORD_MRI) {
            m_tree->addSourceSpace(*spaces->content->source_spaces);
            m_placed.push_back("source_space");
        } else {
            m_notes.push_back("The source space is not in MRI coordinates");
        }
    }
    if (m_mode == Mode::Multimodal) {
        if (const AnalyzeSession::File* electrodes = m_session.latest(AnalyzeFileKind::Electrodes)) {
            IEEGImplantation implantation = *electrodes->content->electrodes;
            bool placed = true;
            if (electrodes->content->electrode_frame == "scanner") {
                // Scanner RAS of the T1 to surface RAS, as MNE's convert_montage_to_mri
                const std::shared_ptr<const MRIVolume> t1 = m_session.mri();
                if (t1) {
                    implantation = implantation.transformed(t1->computeVox2RasTkr() * t1->computeVox2Ras().inverse(), "surface RAS");
                } else {
                    placed = false;
                    m_notes.push_back("The electrodes are in scanner RAS: open the subject (its T1) to place them");
                }
            }
            if (placed) {
                m_electrodes = std::make_unique<viz::ElectrodeObject>();
                m_electrodes->setImplantation(implantation);
                if (const AnalyzeSession::File* values = m_session.latest(AnalyzeFileKind::ContactValues)) {
                    m_electrodes->setContactValues(*values->content->contact_values);
                }
                m_view->setElectrodes(m_electrodes.get());
                m_placed.push_back("electrodes");
            }
        }
        if (const AnalyzeSession::File* image = m_session.latest(AnalyzeFileKind::Image)) {
            Eigen::Vector3f top;
            const Eigen::Vector3f focus = m_view->bemTopVertexInMri(top) ? Eigen::Vector3f(top + Eigen::Vector3f(0.0f, 0.0f, 0.02f)) : Eigen::Vector3f(0.0f, 0.0f, 0.13f);
            m_view->setVideoOverlayFocusPosition(focus);
            m_view->setVideoOverlaySize(0.08f);
            m_view->setVideoOverlayOpacity(0.92f);
            m_view->pushVideoOverlayFrame(image_of(*image->content->image));
            m_hasVideo = true;
            m_placed.push_back("video");
        }
    }
}

//=============================================================================================================

void AnalyzeBrainScene::place_coreg()
{
    // The digitized points where the coregistration puts them in the MRI, coloured by their distance to the scalp;
    // the digitized fiducials larger, the MRI fiducials as glass spheres around where they should land
    m_coregMarkers.clear();
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    if (!coreg.active() || m_mode != Mode::Cortex || m_session.morph_shown()) {
        return;
    }
    const auto color_of = [](const std::array<std::uint8_t, 3>& rgb, std::uint8_t alpha = 255) {
        return viz::Color{rgb[0], rgb[1], rgb[2], alpha};
    };
    for (const HeadPoint& point : coreg.fit->points()) {
        viz::BrainMarker marker;
        marker.position = point.mri.cast<float>();
        switch (point.kind) {
            case HeadPointKind::Lpa:
            case HeadPointKind::Nasion:
            case HeadPointKind::Rpa:
                marker.color = color_of(analyze_fiducial_color(point.kind));
                marker.radius = 0.005f;
                break;
            case HeadPointKind::Hpi:
                marker.color = color_of(analyze_distance_color(point.distance));
                marker.radius = 0.0035f;
                break;
            case HeadPointKind::Eeg:
                marker.color = color_of(analyze_distance_color(point.distance));
                marker.radius = 0.0028f;
                break;
            case HeadPointKind::HeadShape:
                marker.color = point.omitted ? viz::Color{150, 150, 150, 140} : color_of(analyze_distance_color(point.distance));
                marker.radius = 0.0025f;
                marker.transparent = point.omitted;
                break;
        }
        m_coregMarkers.push_back(marker);
    }
    if (coreg.mri_fiducials) {
        for (int f = 0; f < 3; ++f) {
            viz::BrainMarker marker;
            marker.position = coreg.mri_fiducials->row(f).transpose().cast<float>();
            marker.color = color_of(analyze_fiducial_color(f == 0 ? HeadPointKind::Lpa : (f == 1 ? HeadPointKind::Nasion : HeadPointKind::Rpa)), 110);
            marker.radius = 0.008f;
            marker.transparent = true;
            m_coregMarkers.push_back(marker);
        }
    }
}

//=============================================================================================================

std::vector<viz::BrainViewOverlay::LegendEntry> AnalyzeBrainScene::coreg_legend() const
{
    // What the markers of place_coreg() are, with their colours and sizes
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    const auto color_of = [](const std::array<std::uint8_t, 3>& rgb) {
        return viz::Color{rgb[0], rgb[1], rgb[2]};
    };
    std::vector<viz::BrainViewOverlay::LegendEntry> legend;
    legend.push_back({"point on the scalp", color_of(analyze_distance_color(0.0)), false, 0.5});
    legend.push_back({"5 mm off", color_of(analyze_distance_color(0.005)), false, 0.5});
    if (coreg.fit && coreg.fit->omittedCount() > 0) {
        legend.push_back({"omitted", viz::Color{150, 150, 150}, false, 0.5});
    }
    legend.push_back({"digitized LPA", color_of(analyze_fiducial_color(HeadPointKind::Lpa)), false, 0.8});
    legend.push_back({"digitized nasion", color_of(analyze_fiducial_color(HeadPointKind::Nasion)), false, 0.8});
    legend.push_back({"digitized RPA", color_of(analyze_fiducial_color(HeadPointKind::Rpa)), false, 0.8});
    if (coreg.mri_fiducials) {
        const std::string text = coreg.fiducials_source == "estimated" ? "MRI fiducials, fsaverage estimate"
            : coreg.fiducials_source == "picked"                       ? "MRI fiducials, picked"
                                                                       : "MRI fiducials of the subject";
        legend.push_back({text, viz::Color{220, 220, 220}, true, 1.0});
    }
    return legend;
}

//=============================================================================================================

void AnalyzeBrainScene::load_estimate()
{
    m_estimateShown = false;
    m_view->clearSourceEstimate();
    const AnalyzeEstimate* estimate = m_session.estimate();
    if (estimate == nullptr || m_session.subject().empty()) {
        return;
    }
    // Every surface type shows the estimate; the active one is set before loading
    m_view->setActiveSurface(m_mode == Mode::Multimodal ? "pial" : m_session.view().surface);
    if (estimate->src) {
        if (const Expected<void> loaded = m_view->loadSourceEstimate(estimate->stc, *estimate->src); !loaded) {
            m_notes.push_back(std::format("The estimate is not shown: {}", loaded.error().what()));
        }
    } else if (!estimate->files[0].empty() || !estimate->files[1].empty()) {
        m_view->loadSourceEstimate(estimate->files[0], estimate->files[1]);
    }
}

//=============================================================================================================

void AnalyzeBrainScene::settle()
{
    m_view->finishSourceEstimateLoading();
}

//=============================================================================================================

void AnalyzeBrainScene::slice_mri()
{
    if (m_mode != Mode::Multimodal) {
        return;
    }
    const std::shared_ptr<const MRIVolume> volume = m_session.mri();
    const std::array<double, 3>& at = m_session.view().crosshair;
    if (volume == m_slicedVolume && at == m_slicedAt) {
        return;
    }
    for (int i = 0; i < 3; ++i) {
        m_view->setSlice(i, nullptr);
    }
    m_slicedVolume = volume;
    m_slicedAt = at;
    m_slices.clear();
    if (!volume) {
        return;
    }
    m_slices = viz::MRISliceObject::orthogonal(*volume, Eigen::Vector3f(static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])));
    for (std::size_t i = 0; i < m_slices.size(); ++i) {
        m_slices[i].setOpacity(0.92f);
        m_view->setSlice(static_cast<int>(i), &m_slices[i]);
    }
}

//=============================================================================================================

void AnalyzeBrainScene::place_dipoles()
{
    // The dipoles of the Dipoles step, else those of the dipole file opened last; in head coordinates, placed in the
    // MRI by the session's transform or not at all
    if (m_dipoleNode >= 0) {
        m_tree->remove(m_dipoleNode);
        m_dipoleNode = -1;
    }
    std::erase(m_placed, std::string("dipoles"));
    m_dipoleMarkers.clear();
    if (m_session.morph_shown() || !m_session.head_to_mri()) {
        return;
    }
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    const Dipole* set = dipoles != nullptr ? &dipoles->set : nullptr;
    if (set == nullptr) {
        if (const AnalyzeSession::File* file = m_session.latest(AnalyzeFileKind::Dipoles)) {
            set = file->content->dipoles.get();
        }
    }
    if (set == nullptr || set->empty()) {
        return;
    }
    m_dipoleNode = m_tree->addDipoles(*set);
    m_placed.emplace_back("dipoles");
    // The selected dipole in a ring of glass, so it stands out among the arrows of the other times
    if (dipoles != nullptr && dipoles->selected >= 0) {
        if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(dipoles->selected); place && place->mri) {
            viz::BrainMarker marker;
            marker.position = place->mri->cast<float>();
            marker.color = viz::Color{255, 255, 255, 90};
            marker.radius = 0.008f;
            marker.transparent = true;
            m_dipoleMarkers.push_back(marker);
        }
    }
}

//=============================================================================================================

std::vector<viz::BrainViewOverlay::LegendEntry> AnalyzeBrainScene::dipole_legend() const
{
    // The colour of each dipole's time, as the Dipoles tile draws them; up to ten, and the selected one
    std::vector<viz::BrainViewOverlay::LegendEntry> legend;
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    if (dipoles == nullptr) {
        return legend;
    }
    if (dipoles->set.size() <= 10) {
        for (int i = 0; i < dipoles->set.size(); ++i) {
            legend.push_back({std::format("{:.1f} ms \xC2\xB7 {:.1f} %", dipoles->set[i].time * 1000.0f, dipoles->set[i].good * 100.0f), viz::DipoleObject::paletteColor(static_cast<std::size_t>(i)), false, 0.6});
        }
    }
    if (dipoles->selected >= 0) {
        legend.push_back({std::format("selected: {:.1f} ms", dipoles->set[dipoles->selected].time * 1000.0f), viz::Color{235, 235, 235}, true, 1.0});
    }
    return legend;
}

//=============================================================================================================

void AnalyzeBrainScene::apply_view()
{
    // Several views of the brain tile each show the view state, each from its own direction (analyze.view.viewport)
    const AnalyzeViewState& state = m_session.view();
    const int views = m_mode == Mode::Cortex ? std::clamp(state.views, 1, 4) : 1;
    if (views != m_views) {
        m_view->setViewCount(views);
        m_views = views;
        m_viewportDirections.clear();
    }
    if (views == 1) {
        m_view->setVisualizationEditTarget(-1);
        apply_view_target();
        return;
    }
    // Each view looks from its direction along the subject's Talairach axes, as the single view; it is turned only when
    // its direction changes, so a user's turn stays until the next direction
    m_viewportDirections.resize(4);
    for (int i = 0; i < views; ++i) {
        m_view->setVisualizationEditTarget(i);
        apply_view_target();
        const std::string& direction = state.viewport_presets.at(static_cast<std::size_t>(i));
        std::string& last = m_viewportDirections[static_cast<std::size_t>(i)];
        if (last != direction + "/" + state.hemisphere) {
            last = direction + "/" + state.hemisphere;
            const Eigen::Quaternionf target = analyze_view_rotation(direction, state.hemisphere, m_session.subject().talairach_rotation);
            // Named by the side it looks from (the medial view of both hemispheres sees the right one from the right)
            const std::string name(viz::view_preset_name(preset_of(direction, state.hemisphere)));
            m_view->setViewportCameraRotation(i, target * viz::perspective_preset_rotation().inverse(), name);
        }
    }
    // A drag turns the view under the pointer; the first is the one the controls name
    m_view->setVisualizationEditTarget(0);
}

//=============================================================================================================

void AnalyzeBrainScene::apply_view_target()
{
    const AnalyzeViewState& state = m_session.view();
    const auto shown = [&state](const std::string& layer) {
        const auto found = state.layers.find(layer);
        return found != state.layers.end() && found->second;
    };
    // The Forward step shows what the gain connects: the sources on the white matter surface and the sensors, in the head
    const bool forward = m_mode == Mode::Cortex && m_session.step() == "forward";
    // The Dipoles step shows the arrows inside a glass cortex: the inflated surface has no place in the head
    const bool dipoleStep = m_mode == Mode::Cortex && m_session.step() == "dipoles";
    // The inflated and sphere surfaces lie outside the head; the others lie in the MRI
    const bool anatomical = state.surface != "inflated" && state.surface != "sphere";
    const std::string surface = m_mode == Mode::Multimodal ? (anatomical ? state.surface : std::string("pial"))
        : forward                                          ? std::string("white")
        : dipoleStep && !anatomical                        ? std::string("pial")
                                                           : state.surface;
    m_view->setActiveSurface(surface);
    if (surface != m_activeSurface) {
        m_activeSurface = surface;
        if (m_surfaceChanged) {
            m_surfaceChanged();
        }
    }
    // The Alignment step shows the scalp with the digitized points, the helmet and the sensors: the cortex lies hidden
    // under the opaque scalp, and what lies in the head is placed whatever cortical surface is chosen
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    const bool alignment = m_session.step() == "alignment" && coreg.active() && m_mode == Mode::Cortex;
    m_view->setHemiVisible(0, shown("cortex") && !alignment && state.hemisphere != "rh");
    m_view->setHemiVisible(1, shown("cortex") && !alignment && state.hemisphere != "lh");
    // The Anatomy step shows the anatomy alone: the source space, the BEM and the cortex, not what was measured
    const bool anatomy = m_session.step() == "anatomy";
    // Labels, Morph and Movie show the estimate on the cortex with the parcellation, not the head of the Alignment
    const bool cortex = m_mode == Mode::Cortex && (m_session.step() == "labels" || m_session.step() == "morph" || m_session.step() == "movie");
    const bool estimate = !anatomy && !alignment && !forward && !dipoleStep && shown("estimate") && m_session.estimate() != nullptr;
    m_view->setVisualizationMode(estimate ? "Source Estimate" : (shown("annotation") ? "Annotation" : "Surface"));
    m_view->setSourceColormap(m_session.shown_colormap());
    const std::array<double, 3> limits = m_session.effective_thresholds();
    if (limits[2] > 0.0) {
        m_view->setSourceThresholds(static_cast<float>(limits[0]), static_cast<float>(limits[1]), static_cast<float>(limits[2]));
    }
    if (m_estimateShown && m_view->stcNumTimePoints() > 0) {
        m_view->setTimePoint(m_view->closestStcIndex(static_cast<float>(state.time)));
    }
    // The inflated cortex and the sphere have no place in the head: what lies in the MRI is shown with the others only
    const bool inHead = (alignment || (surface != "inflated" && surface != "sphere")) && !cortex;
    m_view->setDipoleVisible(!anatomy && !alignment && !forward && inHead && shown("dipoles"));
    // The Dipoles step shows the dipoles in the brain alone, without the sensors and points of the measurement; each
    // type of sensor and kind of digitized point can be hidden on its own
    const auto flag = [](const std::map<std::string, bool>& map, const std::string& name) {
        const auto found = map.find(name);
        return found == map.end() || found->second;
    };
    const bool sensors = forward || (!anatomy && !dipoleStep && inHead && shown("sensors"));
    m_view->setSensorVisible("MEG", sensors && flag(state.sensor_types, "meg"));
    m_view->setSensorVisible("EEG", sensors && flag(state.sensor_types, "eeg"));
    // The coregistration draws the digitized points itself, coloured by their distance to the scalp
    const bool digitizer = !anatomy && !forward && !dipoleStep && inHead && shown("digitizer") && !coreg.active();
    m_view->setSensorVisible("Digitizer", digitizer);
    for (const auto& [kind, type] : {std::pair<std::string, std::string>{"cardinal", "Digitizer/Cardinal"}, std::pair<std::string, std::string>{"hpi", "Digitizer/HPI"},
                                     std::pair<std::string, std::string>{"eeg", "Digitizer/EEG"}, std::pair<std::string, std::string>{"extra", "Digitizer/Extra"}}) {
        m_view->setSensorVisible(type, digitizer && flag(state.digitizer_kinds, kind));
    }
    const bool dipolesShown = !anatomy && !alignment && !forward && inHead && shown("dipoles") && m_dipoleNode >= 0;
    if (!anatomy && !forward && !dipoleStep && inHead && shown("digitizer") && !m_coregMarkers.empty()) {
        m_view->setStaticMarkers(m_coregMarkers);
        m_view->setLegend(coreg_legend());
    } else if (dipolesShown && dipoleStep) {
        m_view->setStaticMarkers(m_dipoleMarkers);
        m_view->setLegend(dipole_legend());
    } else {
        m_view->clearStaticMarkers();
        m_view->setLegend({});
    }
    // The field of the evoked responses at the time shown: MEG on the helmet or the scalp, EEG on the scalp
    const AnalyzeSession::File* evoked = m_session.latest(AnalyzeFileKind::Evoked);
    const bool fieldShown = !anatomy && !cortex && shown("field") && evoked != nullptr && m_session.head_to_mri() && m_mode == Mode::Cortex;
    const bool hasScalp = m_bemNodes.contains("head");
    const bool megOnScalp = state.field_meg_surface == "scalp" && hasScalp;
    const bool scalpField = fieldShown && ((state.field_eeg && hasScalp) || (state.field_meg && megOnScalp));
    // The dipoles of the step lie inside the inner skull: its glass is shown with them; the scalp a field lies on is
    // shown with it, each layer of the BEM can be hidden on its own
    for (const std::string& name : m_bemNames) {
        const bool layer = !forward && inHead && shown("bem") && flag(state.bem_layers, name);
        m_view->setBemVisible(name, (alignment && name == "head") || layer || (dipoleStep && name == "inner_skull") || (name == "head" && scalpField));
    }
    const bool sourceSpaceShown = forward || (inHead && shown("source_space") && std::ranges::find(m_placed, "source_space") != m_placed.end());
    m_view->setSourceSpaceVisible(sourceSpaceShown);
    // The network of the labels: the edges of at least a fraction of the strongest. It lies in the brain, so it is shown in
    // the Labels step too (which hides what lies in the head), on every surface but the inflated one and the sphere
    const bool inBrain = surface != "inflated" && surface != "sphere";
    const bool networkShown = m_networkShown != nullptr && !anatomy && !alignment && !forward && !dipoleStep && inBrain && shown("network");
    if (m_networkShown != nullptr) {
        m_view->setNetworkVisible(networkShown);
        m_view->setNetworkThreshold(state.network_threshold * m_networkMax);
        m_view->setNetworkColormap(state.network_colormap);
    }
    m_view->setMriSlicesVisible(m_mode == Mode::Multimodal && shown("mri"));
    if (m_electrodes) {
        m_electrodes->setVisible(shown("electrodes"));
    }
    m_view->setVideoOverlayEnabled(m_hasVideo && shown("video"));
    // The helmet a field lies on is shown with it
    m_view->setSensorVisible("MEG Helmet", forward || (!anatomy && !dipoleStep && inHead && shown("helmet")) || (fieldShown && state.field_meg && !megOnScalp));
    // The BEM surfaces are glass around the brain by default; the scalp of the Alignment step is skin the points sit on,
    // and a field on the scalp is drawn on opaque skin, as MNE-Python's plot_field draws it. A new colour repaints the
    // surface, so it is set before the field paints it (in every update) and only when it changes
    m_view->setBemShaderMode(alignment || scalpField ? "Standard" : shader_name(state.bem_shading));
    for (const auto& [name, node] : m_bemNodes) {
        const viz::Color color = alignment && name == "head" ? viz::Color{214, 176, 152} : bem_color(name, state.bem_color == "fixed");
        if (const auto painted = m_bemColors.find(name); painted == m_bemColors.end() || painted->second != color) {
            m_tree->setColor(node, color);
            m_bemColors[name] = color;
        }
    }
    if (fieldShown) {
        // The mapping is made for the surface the MEG field lies on, before the field is read
        const std::string megSurface = megOnScalp ? "scalp" : "helmet";
        if (m_fieldMegSurface != megSurface) {
            m_view->setMegFieldMapOnHead(megOnScalp);
            m_fieldMegSurface = megSurface;
        }
        if (m_fieldCondition != state.condition) {
            m_hasField = m_view->loadSensorField(evoked->content->path, state.condition);
            m_fieldCondition = state.condition;
        }
        if (m_hasField) {
            m_view->setSensorFieldVisible("MEG", state.field_meg);
            m_view->setSensorFieldVisible("EEG", state.field_eeg && hasScalp);
            m_view->setSensorFieldContourVisible("MEG", state.field_meg && state.field_contours);
            m_view->setSensorFieldContourVisible("EEG", state.field_eeg && hasScalp && state.field_contours);
            const int index = m_view->closestSensorFieldIndex(static_cast<float>(state.time));
            if (index >= 0) {
                m_view->setSensorFieldTimePoint(index);
            }
        }
    } else if (m_hasField) {
        for (const char* type : {"MEG", "EEG"}) {
            m_view->setSensorFieldVisible(type, false);
            m_view->setSensorFieldContourVisible(type, false);
        }
    }
    // The multimodal scene shows the cortex as a glass shell around the slices and contacts
    if (m_mode == Mode::Multimodal) {
        for (const int id : m_tree->nodes()) {
            if (m_tree->node(id).kind == viz::BrainSceneTree::Kind::Surface) {
                m_tree->setAlpha(id, shown("mri") && m_slicedVolume ? 0.35f : 1.0f);
            }
        }
    }
    // The Dipoles step sees through the cortex to the dipoles in its sulci
    if (m_mode == Mode::Cortex) {
        // as the network's nodes and edges between the labels inside it
        // and as the sources of a source space on the white matter surface, under any other surface
        m_view->setShaderMode((dipoleStep && dipolesShown) || networkShown || (sourceSpaceShown && surface != "white") ? "XRay" : shader_name(state.cortex_shading));
    }
    // The camera frames the hemispheres shown of the surface shown
    if (alignment) {
        // The scalp with room for the helmet around it
        if (const auto found = m_view->surfaces().find("bem_head"); found != m_view->surfaces().end() && found->second) {
            Eigen::Vector3f low;
            Eigen::Vector3f high;
            found->second->boundingBox(low, high);
            m_view->setCameraFocusOverride((low + high) * 0.5f, (high - low).maxCoeff() * 1.15f);
        }
    } else if (m_mode == Mode::Cortex) {
        Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
        Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
        for (const char* hemi : {"lh", "rh"}) {
            if (state.hemisphere != "both" && state.hemisphere != hemi) {
                continue;
            }
            if (const auto found = m_view->surfaces().find(std::string(hemi) + "_" + surface); found != m_view->surfaces().end() && found->second) {
                Eigen::Vector3f a;
                Eigen::Vector3f b;
                found->second->boundingBox(a, b);
                low = low.cwiseMin(a);
                high = high.cwiseMax(b);
            }
        }
        // The BEM surfaces shown are framed with the cortex
        if (inHead && shown("bem")) {
            for (const std::string& name : m_bemNames) {
                if (!flag(state.bem_layers, name)) {
                    continue;
                }
                if (const auto found = m_view->surfaces().find("bem_" + name); found != m_view->surfaces().end() && found->second) {
                    Eigen::Vector3f a;
                    Eigen::Vector3f b;
                    found->second->boundingBox(a, b);
                    low = low.cwiseMin(a);
                    high = high.cwiseMax(b);
                }
            }
        }
        // A field is framed whole: the helmet or the scalp it lies on
        if (fieldShown && m_hasField) {
            for (const char* key : {"sens_surface_meg", "bem_head"}) {
                const bool on = std::string_view(key) == "bem_head" ? scalpField : state.field_meg && !megOnScalp;
                if (const auto found = m_view->surfaces().find(key); on && found != m_view->surfaces().end() && found->second) {
                    Eigen::Vector3f a;
                    Eigen::Vector3f b;
                    found->second->boundingBox(a, b);
                    low = low.cwiseMin(a);
                    high = high.cwiseMax(b);
                }
            }
        }
        if ((high - low).minCoeff() > 0.0f) {
            // The sensors of the Forward step lie in the helmet, about 1.6 times as wide as the cortex
            m_view->setCameraFocusOverride((low + high) * 0.5f, (high - low).maxCoeff() * (forward ? 1.6f : 1.0f));
        } else {
            m_view->clearCameraFocusOverride();
        }
    }
    // The direction: a camera preset of the single view, without a user rotation; changed only when it changes,
    // so a user's turn stays until the next direction
    if (state.preset != m_preset || state.hemisphere != m_hemisphere) {
        m_preset = state.preset;
        m_hemisphere = state.hemisphere;
        const Eigen::Quaternionf target = analyze_view_rotation(state.preset, state.hemisphere, m_session.subject().talairach_rotation);
        m_view->setInitialCameraRotation(target * viz::perspective_preset_rotation().inverse());
    }
}

//=============================================================================================================

std::string AnalyzeBrainScene::layer_unavailable(const std::string& layer) const
{
    const AnalyzeViewState& state = m_session.view();
    const std::string& step = m_session.step();
    const auto step_label = [&step]() {
        const auto found = std::ranges::find(analyze_steps(), step, &AnalyzeStep::id);
        return found != analyze_steps().end() ? found->label : step;
    };
    const auto shown = [&state](const char* name) {
        const auto found = state.layers.find(name);
        return found != state.layers.end() && found->second;
    };
    const bool multimodal = m_mode == Mode::Multimodal;
    if (layer == "mri" || layer == "electrodes") {
        if (!multimodal) {
            return "Shown in the Multimodal view, not on the brain";
        }
        if (layer == "mri") {
            return m_slicedVolume || m_session.mri() ? std::string() : "No MRI: open the subject's T1 (mri/T1.mgz)";
        }
        return m_electrodes ? std::string() : "No electrodes: open intracranial electrodes (_electrodes.tsv)";
    }
    if (multimodal && layer != "annotation" && layer != "estimate") {
        return "Shown on the brain, not in the Multimodal view";
    }
    if (m_session.subject().empty()) {
        return "No subject: open a subject or the MNE sample data";
    }
    if (m_session.morph_shown() && layer != "annotation" && layer != "estimate") {
        return std::format("The estimate is morphed to {}: the head of {} is not shown on it", m_session.subject().name, m_session.morph_other_subject());
    }
    // As apply_view_target() shows the layers
    const bool forward = step == "forward";
    const bool dipoleStep = step == "dipoles";
    const bool anatomy = step == "anatomy";
    const bool alignment = step == "alignment" && m_session.coregistration().active();
    const bool cortexStep = step == "labels" || step == "morph" || step == "movie";
    const bool anatomical = state.surface != "inflated" && state.surface != "sphere";
    const std::string surface = forward ? std::string("white") : dipoleStep && !anatomical ? std::string("pial")
                                                                                           : state.surface;
    const bool inHead = (alignment || (surface != "inflated" && surface != "sphere")) && !cortexStep;
    const std::string noTransform = "Needs the head to MRI transform: open a -trans.fif (or an inverse operator)";
    const std::string noMeasurement = "Needs a measurement: open a raw or evoked file";
    const auto in_head = [&]() -> std::string {
        if (cortexStep) {
            return std::format("The {} step shows the cortex alone: go to Results to see what lies in the head", step_label());
        }
        if (!inHead) {
            return std::format("Lies in the head: choose the pial or white surface (the {} cortex has no place in it)", surface);
        }
        return {};
    };
    const bool hasMeasurement = m_session.latest(AnalyzeFileKind::Evoked) != nullptr || m_session.latest(AnalyzeFileKind::Raw) != nullptr ||
        m_session.latest(AnalyzeFileKind::Digitizer) != nullptr || m_session.coregistration().active();
    if (layer == "annotation") {
        if (!m_session.subject().aparc[0] && !m_session.subject().aparc[1]) {
            return "No parcellation: open a subject with its label/?h.aparc.annot";
        }
        if (!anatomy && !alignment && !forward && !dipoleStep && shown("estimate") && m_session.estimate() != nullptr) {
            return "Hidden under the source estimate: switch the Source estimate layer off";
        }
        return {};
    }
    if (layer == "estimate") {
        if (m_session.estimate() == nullptr) {
            return "No source estimate: compute one in the Inverse step or open an -lh.stc";
        }
        if (anatomy || alignment || forward || dipoleStep) {
            return std::format("The {} step shows no estimate: go to Results", step_label());
        }
        return {};
    }
    if (layer == "network") {
        if (m_session.network() == nullptr) {
            return "No connectivity network: compute one in the Connectivity step";
        }
        if (anatomy || alignment || forward || dipoleStep) {
            return std::format("The {} step shows no network: go to Results or Labels", step_label());
        }
        return anatomical ? std::string() : std::format("Lies in the brain: choose the pial or white surface (the {} cortex has no place in it)", state.surface);
    }
    if (layer == "dipoles") {
        if (m_dipoleNode < 0) {
            const bool any = m_session.dipoles() != nullptr || m_session.latest(AnalyzeFileKind::Dipoles) != nullptr;
            return !any ? std::string("No dipoles: fit them in the Dipoles step or open a .dip or .bdip file") : !m_session.head_to_mri() ? noTransform
                                                                                                                                          : std::string("No dipoles to show");
        }
        if (anatomy || alignment || forward) {
            return std::format("The {} step shows no dipoles: go to Dipoles or Results", step_label());
        }
        return in_head();
    }
    if (layer == "sensors" || layer == "helmet" || layer == "digitizer") {
        const bool helmet = layer == "helmet";
        if (forward && layer != "digitizer") {
            return std::format("The Forward step always shows the {}", helmet ? "helmet" : "sensors");
        }
        if (!hasMeasurement) {
            return helmet ? std::string("Needs a MEG measurement: open a raw or evoked file") : noMeasurement;
        }
        if (!m_session.head_to_mri()) {
            return noTransform;
        }
        if (anatomy || dipoleStep || (forward && layer == "digitizer")) {
            return std::format("The {} step shows no {}: go to Alignment or Results", step_label(), helmet ? "helmet" : layer == "sensors" ? "sensors"
                                                                                                                                           : "digitized points");
        }
        if (helmet && !m_view->surfaces().contains("sens_surface_meg")) {
            return m_hasSensors ? std::string("The measurement has no MEG helmet (no MEG channels, or no helmet surface for its system)") : std::string("Needs a MEG measurement: open a raw or evoked file");
        }
        if (layer == "sensors" && !m_hasSensors) {
            return "The measurement's sensors could not be placed";
        }
        if (layer == "digitizer" && m_coregMarkers.empty() &&
            std::ranges::none_of(m_tree->nodes(), [this](int id) { return m_tree->node(id).kind == viz::BrainSceneTree::Kind::Digitizer; })) {
            return "The measurement holds no digitized points";
        }
        if (helmet && shown("field") && state.field_meg && state.field_meg_surface != "scalp" && m_hasField && !anatomy && !cortexStep) {
            return "Shown with the MEG field on it: switch the Sensor field off to hide it";
        }
        return in_head();
    }
    if (layer == "bem") {
        if (forward) {
            return "The Forward step shows no BEM: go to Anatomy or Results";
        }
        if (m_bemNames.empty()) {
            return "No BEM: open a -bem.fif or make one in the Anatomy step";
        }
        return in_head();
    }
    if (layer == "source_space") {
        if (forward) {
            return "The Forward step always shows the source space";
        }
        if (std::ranges::find(m_placed, "source_space") == m_placed.end()) {
            return "No source space: open a -src.fif or set one up in the Anatomy step";
        }
        return in_head();
    }
    if (layer == "field") {
        if (m_session.latest(AnalyzeFileKind::Evoked) == nullptr) {
            return "Needs evoked responses and a field map: open an -ave.fif";
        }
        if (!m_session.head_to_mri()) {
            return noTransform;
        }
        if (anatomy || cortexStep) {
            return std::format("The {} step shows no field: go to Results", step_label());
        }
        if (!state.field_meg && !state.field_eeg) {
            return "Choose the MEG or the EEG field below";
        }
        const bool hasScalp = m_bemNodes.contains("head");
        const bool megShown = state.field_meg && (state.field_meg_surface == "scalp" ? hasScalp : m_view->surfaces().contains("sens_surface_meg"));
        if (!megShown && !(state.field_eeg && hasScalp)) {
            return state.field_eeg || state.field_meg_surface == "scalp" ? std::string("Lies on the scalp: the subject has no head surface (bem/<subject>-head.fif)")
                                                                         : std::string("Lies on the MEG helmet, which the measurement has not");
        }
        if (m_fieldCondition >= 0 && !m_hasField) {
            return "The field of the evoked responses could not be mapped (see the log)";
        }
        return {};
    }
    return {};
}

//=============================================================================================================

JSONObject AnalyzeBrainScene::inspect() const
{
    JSONArray notes;
    for (const std::string& note : m_notes) {
        notes.append(note);
    }
    // The points and sensors of the scene by kind, with whether each is drawn, and the BEM layers and fields shown
    JSONObject digitizer;
    JSONObject sensors;
    for (const int id : m_tree->nodes()) {
        const viz::BrainSceneTree::Node& node = m_tree->node(id);
        if (node.kind == viz::BrainSceneTree::Kind::Digitizer) {
            const auto* points = std::get_if<viz::BrainSceneTree::PointData>(&node.payload);
            std::string kind = m_tree->text(id);
            std::ranges::transform(kind, kind.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            digitizer.insert(kind, JSONObject{{"points", points != nullptr ? static_cast<std::int64_t>(points->positions.size()) : 0}, {"shown", m_view->objectVisibleForTarget("dig", -1) && m_view->objectVisibleForTarget("dig_" + kind, -1)}});
        } else if (node.kind == viz::BrainSceneTree::Kind::Group && m_tree->parent(id) < 0 && (m_tree->text(id).starts_with("MEG") || m_tree->text(id) == "EEG")) {
            const std::string type = m_tree->text(id);
            const std::string key = type == "EEG" ? "eeg" : (type == "MEG/Grad" ? "meg_grad" : "meg_mag");
            sensors.insert(key, JSONObject{{"sensors", static_cast<std::int64_t>(m_tree->children(id).size())}, {"shown", m_view->objectVisibleForTarget(type == "EEG" ? "sens_eeg" : (type == "MEG/Grad" ? "sens_meg_grad" : "sens_meg_mag"), -1)}});
        }
    }
    JSONArray bem;
    for (const std::string& name : m_bemNames) {
        if (m_view->objectVisibleForTarget("bem_" + name, -1)) {
            bem.append(name);
        }
    }
    const JSONObject field{{"meg", m_hasField && m_view->objectVisibleForTarget("field_meg", -1)},
                           {"eeg", m_hasField && m_view->objectVisibleForTarget("field_eeg", -1)},
                           {"contours", m_hasField && (m_view->objectVisibleForTarget("contour_meg", -1) || m_view->objectVisibleForTarget("contour_eeg", -1))},
                           {"meg_surface", m_fieldMegSurface},
                           {"helmet", m_view->objectVisibleForTarget("sens_meg_helmet", -1)}};
    return JSONObject{{"mode", std::string(m_mode == Mode::Cortex ? "cortex" : "multimodal")},
                      {"placed", JSONArray::from_string_list(m_placed)},
                      {"surface", m_view->activeSurfaceForTarget(-1)},
                      {"digitizer", digitizer},
                      {"sensors", sensors},
                      {"bem_shown", bem},
                      {"field", field},
                      {"estimate_shown", m_estimateShown},
                      {"slices", static_cast<std::int64_t>(m_slices.size())},
                      {"electrodes", m_electrodes ? m_electrodes->totalContactCount() : 0},
                      {"coreg_markers", static_cast<std::int64_t>(m_coregMarkers.size())},
                      {"notes", notes}};
}
