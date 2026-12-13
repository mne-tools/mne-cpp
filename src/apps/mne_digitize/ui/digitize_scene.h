//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_scene.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DigitizeScene: the head of MNE Digitize in 3-D - the scalp (fsaverage scaled to the fiducials taken, or the
 *           subject's), the points taken, where the next point should be and the live stylus, all in head coordinates.
 */

#ifndef MNE_DIGITIZE_SCENE_H
#define MNE_DIGITIZE_SCENE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <digitize_session.h>
#include <digitize_templates.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @return The colour of a point of a digitization in the view: fiducials red (LPA), green (nasion) and blue (RPA) as
 *         MNE-Python's coregistration draws them, HPI coils amber, EEG electrodes the teal of MNE Digitize, head
 *         shape points grey.
 *
 * @param[in] point     The point.
 *
 * @since 3.0.0
 */
viz::Color digitize_point_color(const DigitizationPoint& point);

//=============================================================================================================
/**
 * @brief The head view of MNE Digitize: a BrainSceneView in head coordinates that follows the session.
 *
 * The scalp is drawn as skin; until the fiducials are taken it is the template in its own head frame, afterwards it is
 * scaled to the points (DigitizeHeadSurface::scale_to(); the subject's scalp is drawn as it is). Every point taken is a
 * sphere in the colour of its kind, ringed when a check found it, the next point a glass sphere where it should be (its
 * montage position, or a fiducial of the template), the stylus a small white sphere where it is. The camera looks from
 * the direction of the session's view.
 *
 * @since 3.0.0
 */
class DigitizeScene
{
public:
    //=========================================================================================================
    /**
     * @param[in] session       The session; it outlives the scene.
     * @param[in] dispatcher    Runs worker results on the thread that draws.
     */
    DigitizeScene(DigitizeSession& session, viz::Dispatcher dispatcher);
    ~DigitizeScene();

    DigitizeScene(const DigitizeScene&) = delete;
    DigitizeScene& operator=(const DigitizeScene&) = delete;

    /** @return The view, a render surface client for a tile. */
    [[nodiscard]] viz::BrainSceneView& view()
    {
        return *m_view;
    }

    /** @param[in] change   What changed in the session; the scene follows. */
    void update(DigitizeSession::Change change);

    /** @param[in] theme   The window's theme, for the colour of a flagged point. */
    void set_theme(const viz::Theme& theme);

    //=========================================================================================================
    /**
     * Shows the MEG helmet around the head where an HPI fit placed it (MNE Scan's Digitize step), or hides it.
     *
     * @param[in] helmet   The helmet in head coordinates (meg_helmet_surface()); none hides it.
     *
     * @since 3.0.0
     */
    void set_helmet(const std::optional<DigitizeHelmet>& helmet);

    /** @return What the scene shows: surface, points, the next point, the stylus and the helmet, in head coordinates. */
    [[nodiscard]] JSONObject inspect() const;

private:
    void rebuild_surface();
    void frame_camera();
    void place_points();
    void place_live();

    DigitizeSession& m_session;
    std::unique_ptr<viz::BrainSceneTree> m_tree;
    std::unique_ptr<viz::BrainSceneView> m_view;
    viz::Theme m_theme;
    int m_headNode = -1;
    std::optional<DigitizeHelmet> m_helmet;
    std::vector<double> m_scaleShown;
    std::vector<viz::BrainMarker> m_markers;
    std::vector<viz::BrainMarker> m_live;
};

} // namespace mne

#endif // MNE_DIGITIZE_SCENE_H
