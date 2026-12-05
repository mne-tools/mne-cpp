//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hit_regions.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HitRegions: the interactive rectangles a component records while it draws, for hit tests, hover,
 *           tooltips and keyboard focus order.
 */

#ifndef VIZ_HIT_REGIONS_H
#define VIZ_HIT_REGIONS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/geometry.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief One interactive rectangle.
 *
 * @since 3.0.0
 */
struct HitRegion
{
    Rect rect;                                 /**< Where it reacts. */
    std::string id;                            /**< What it is, e.g. "tile:raw:close". */
    std::string tooltip;                       /**< Text shown on hover, empty for none. */
    bool focusable = false;                    /**< Whether Tab reaches it. */
    CursorShape cursor = CursorShape::Default; /**< Pointer shape over it. */
};

//=============================================================================================================
/**
 * @brief The interactive rectangles of a drawn component, in drawing order: a later region lies on top of an earlier
 * one. Components record them while they draw, so hit tests always match what is seen; the focusable regions in
 * drawing order are the Tab order.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT HitRegions
{
public:
    //=========================================================================================================
    /**
     * Forgets all regions, before drawing again.
     *
     * @since 3.0.0
     */
    void clear()
    {
        m_regions.clear();
    }

    //=========================================================================================================
    /**
     * Records a region.
     *
     * @param[in] region    The region.
     *
     * @since 3.0.0
     */
    void add(HitRegion region)
    {
        m_regions.push_back(std::move(region));
    }

    //=========================================================================================================
    /**
     * @param[in] point     A point.
     *
     * @return The topmost region containing @p point, or nullptr.
     *
     * @since 3.0.0
     */
    const HitRegion* at(Point point) const;

    //=========================================================================================================
    /**
     * @param[in] id    A region id.
     *
     * @return The region with that id, or nullptr.
     *
     * @since 3.0.0
     */
    const HitRegion* find(const std::string& id) const;

    //=========================================================================================================
    /**
     * @param[in] current   Id of the focused region, empty for none.
     * @param[in] backward  Whether to go back (Shift+Tab).
     *
     * @return Id of the next focusable region in drawing order, wrapping around; empty if there is none.
     *
     * @since 3.0.0
     */
    std::string next_focus(const std::string& current, bool backward = false) const;

    //=========================================================================================================
    /**
     * @return All regions in drawing order.
     *
     * @since 3.0.0
     */
    const std::vector<HitRegion>& regions() const
    {
        return m_regions;
    }

private:
    std::vector<HitRegion> m_regions;
};

} // namespace mne::viz

#endif // VIZ_HIT_REGIONS_H
