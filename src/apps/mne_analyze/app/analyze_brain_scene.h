//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_brain_scene.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeBrainScene: a brain scene of MNE Analyze that follows the session - the cortex with its
 *           parcellation and source estimate, or the multimodal scene of MNE Inspect with the MRI slices,
 *           electrodes and a camera frame - and places every object in MRI coordinates or leaves it out (D45).
 */

#ifndef MNE_ANALYZE_BRAIN_SCENE_H
#define MNE_ANALYZE_BRAIN_SCENE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_session.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The rotation of the brain camera for a view direction, as mne.viz.Brain places its camera with align=True: the
 * direction (lateral and medial of the hemisphere shown, the left one for both) in the subject's Talairach-aligned
 * axes, so a head tilted in the scanner is seen from the side and not along the axes of the MRI.
 *
 * @param[in] direction     lateral, medial, dorsal, ventral, rostral or caudal (analyze.view.preset).
 * @param[in] hemisphere    The hemispheres shown: both, lh or rh.
 * @param[in] talairach     MRI surface RAS to the subject's Talairach-aligned axes (AnalyzeSubject::talairach_rotation).
 *
 * @return The rotation: the camera looks from rotation * +z towards the brain with rotation * +y up, in MRI surface RAS.
 *
 * @since 3.0.0
 */
Eigen::Quaternionf analyze_view_rotation(const std::string& direction, const std::string& hemisphere, const Eigen::Matrix3d& talairach);

//=============================================================================================================
/**
 * @brief A BrainSceneView that shows what the session holds and how the view state says.
 *
 * Objects in head coordinates - sensors, digitizer points, dipoles, the field on the helmet - enter the scene only
 * with the session's head to MRI transform; without it they stay out and notes() says why. In the Alignment step the
 * scene shows the scalp of the coregistration with its digitized points coloured by their distance to the scalp, the
 * digitized and MRI fiducials, the MEG helmet and sensors, all placed by the coregistration's transform. The multimodal scene
 * shows the pial surface (an inflated surface has no place in the MRI), half transparent, with the three MRI slices
 * through the crosshair, the electrode contacts and the camera frame. The Dipoles step shows the dipoles of the session
 * as arrows in the colours of their time (DipoleObject::paletteColor()) inside the cortex made translucent and the glass
 * inner skull, the selected one in a glass bubble, without the sensors and digitized points.
 *
 * @since 3.0.0
 */
class AnalyzeBrainScene
{
public:
    /** @brief What the scene shows. */
    enum class Mode
    {
        Cortex,    /**< The cortex with parcellation, estimate, dipoles, sensors, BEM and source space. */
        Multimodal /**< MNE Inspect's scene: MRI slices, electrodes and the camera frame around the pial surface. */
    };

    //=========================================================================================================
    /**
     * @param[in] session       The session; it outlives the scene.
     * @param[in] mode          What it shows.
     * @param[in] dispatcher    Runs worker results on the thread that draws.
     */
    AnalyzeBrainScene(AnalyzeSession& session, Mode mode, viz::Dispatcher dispatcher);

    ~AnalyzeBrainScene();

    AnalyzeBrainScene(const AnalyzeBrainScene&) = delete;
    AnalyzeBrainScene& operator=(const AnalyzeBrainScene&) = delete;

    /** @return The view, a render surface client for a tile. */
    [[nodiscard]] viz::BrainSceneView& view()
    {
        return *m_view;
    }

    /** @return The view. @since 3.0.0 */
    [[nodiscard]] const viz::BrainSceneView& view() const
    {
        return *m_view;
    }

    /** @param[in] change   What changed in the session; the scene follows. */
    void update(AnalyzeSession::Change change);

    /** @return Why objects of the session are not in the scene, e.g. "Sensors need a head to MRI transform". */
    [[nodiscard]] const std::vector<std::string>& notes() const
    {
        return m_notes;
    }

    /**
     * Why switching a layer of the view (analyze.view.layer) changes nothing the scene shows now, with what makes it
     * shown, e.g. "Needs a MEG measurement: open a raw or evoked file" or "Lies in the head: choose the pial or white
     * surface".
     *
     * @param[in] layer     A layer of analyze_layer_names(), e.g. "helmet".
     *
     * @return The reason; empty if switching the layer changes the scene.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string layer_unavailable(const std::string& layer) const;

    /** @return What the scene shows: surface, layers in the scene, estimate, slices, electrodes, notes. */
    [[nodiscard]] JSONObject inspect() const;

    /**
     * Finishes loading the estimate that is being loaded on its thread and shows it now, as its loading would on a
     * later frame, so a screenshot drawn next shows the estimate the session holds.
     *
     * @since 3.0.0
     */
    void settle();

    /** @return Whether the estimate's colours are on the cortex (its loading finished). */
    [[nodiscard]] bool estimate_shown() const
    {
        return m_estimateShown;
    }

    /** @return The number of objects of the session placed in the scene. */
    [[nodiscard]] int placed() const
    {
        return static_cast<int>(m_placed.size());
    }

    /** @return The objects placed, by the layer that shows them, e.g. "cortex", "bem", "sensors". @since 3.0.0 */
    [[nodiscard]] const std::vector<std::string>& placed_objects() const
    {
        return m_placed;
    }

    /** @return The cortical surface the scene shows, e.g. "inflated" or "pial". @since 3.0.0 */
    [[nodiscard]] const std::string& active_surface() const noexcept
    {
        return m_activeSurface;
    }

    /** @param[in] changed Called when the scene shows another cortical surface. @since 3.0.0 */
    void set_surface_handler(std::function<void()> changed)
    {
        m_surfaceChanged = std::move(changed);
    }

    /** @return The markers of the coregistration in the scene: digitized points coloured by their distance to the scalp, and the fiducials. */
    [[nodiscard]] const std::vector<viz::BrainMarker>& coreg_markers() const
    {
        return m_coregMarkers;
    }

private:
    using SceneFiles = std::vector<std::shared_ptr<const AnalyzeFileContent>>;
    [[nodiscard]] SceneFiles scene_files() const;
    void rebuild();
    void load_estimate();
    void slice_mri();
    void place_subject_data(const std::string& name);
    void place_coreg();
    void place_dipoles();
    void apply_view();
    void apply_view_target();
    void load_network();
    std::vector<viz::BrainViewOverlay::LegendEntry> coreg_legend() const;
    std::vector<viz::BrainViewOverlay::LegendEntry> dipole_legend() const;

    AnalyzeSession& m_session;
    Mode m_mode;
    SceneFiles m_sceneFiles; /**< Immutable inputs of the current placement; a reread replaces the content even for the same file id. */
    std::unique_ptr<viz::BrainSceneTree> m_tree;
    std::unique_ptr<viz::BrainSceneView> m_view;
    std::vector<viz::MRISliceObject> m_slices;
    std::unique_ptr<viz::ElectrodeObject> m_electrodes;
    std::shared_ptr<const MRIVolume> m_slicedVolume;
    std::array<double, 3> m_slicedAt{1e9, 1e9, 1e9};
    std::vector<std::string> m_notes;
    std::vector<std::string> m_placed;
    std::vector<std::string> m_bemNames;
    std::map<std::string, int> m_bemNodes;         /**< The tree node of each BEM layer by name. */
    bool m_scalpForField = false;                  /**< Whether the head surface was read from the subject for the field alone. */
    std::string m_fieldMegSurface;                 /**< Where the field shown maps the MEG field: "helmet" or "scalp". */
    std::map<std::string, viz::Color> m_bemColors; /**< The colour each BEM layer was painted in. */
    std::vector<viz::BrainMarker> m_coregMarkers;
    std::vector<viz::BrainMarker> m_dipoleMarkers;
    int m_dipoleNode = -1;
    std::filesystem::path m_coregHead;
    int m_headNode = -1;
    std::string m_preset;
    std::string m_activeSurface;
    std::function<void()> m_surfaceChanged;
    std::string m_hemisphere;
    bool m_hasSensors = false;
    bool m_hasField = false;
    bool m_hasVideo = false;
    bool m_estimateShown = false;
    bool m_headToMri = false;
    int m_fieldCondition = -1;
    int m_views = 1;                                     /**< The views of the brain tile shown. */
    std::vector<std::string> m_viewportDirections;       /**< The direction and hemisphere each view was last turned to. */
    const ConnectivityNetwork* m_networkShown = nullptr; /**< The session's network the view holds. */
    double m_networkMax = 0.0;                           /**< Its largest |weight| between two nodes. */
};

} // namespace mne

#endif // MNE_ANALYZE_BRAIN_SCENE_H
