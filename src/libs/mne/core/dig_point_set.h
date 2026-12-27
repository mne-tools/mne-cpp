//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     dig_point_set.h
 * @author   Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July 2016
 * @brief    Container for the FIFF_DIG_POINT records of a measurement (a parsed FIFFB_ISOTRAK block).
 *
 * @ref mne::DigPointSet holds the head-coordinate point cloud associated
 * with one recording: cardinal fiducials, HPI coil positions, EEG
 * electrodes and the extra head-shape samples. It is what
 * @ref mne::FIFFStream returns when asked for the contents of an
 * @c FIFFB_ISOTRAK / @c FIFFB_HPI_MEAS block, and what
 * @ref mne::DigitizerData consumes when constructing a digitization
 * view for the registration GUIs. Round-trips with the @c info['dig']
 * list in MNE-Python.
 */

#ifndef CORE_DIG_POINT_SET_H
#define CORE_DIG_POINT_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/string_utils.h>
#include "dig_point.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class DigPoint;
class Transform;

//=============================================================================================================
/**
 * @brief Collection of @ref DigPoint records as parsed from a FIFFB_ISOTRAK block.
 *
 * A contiguous range of points with the container interface of std::vector, plus
 * the selection, transformation and file operations of mne.io.Info["dig"].
 *
 * @snippet ex_core_api/main.cpp fiff_dig_point_set_usage
 */

class CORESHARED_EXPORT DigPointSet
{
public:
    using value_type = DigPoint;                                  /**< Element type. */
    using iterator = std::vector<DigPoint>::iterator;             /**< Iterator. */
    using const_iterator = std::vector<DigPoint>::const_iterator; /**< Constant iterator. */

    //=========================================================================================================
    /**
     * Constructs an empty set.
     */
    DigPointSet() = default;

    //=========================================================================================================
    /**
     * Constructs a set holding @p points.
     *
     * @param[in] points   The digitizer points.
     */
    explicit DigPointSet(std::vector<DigPoint> points);

    /** @return Whether the set holds no point. */
    bool empty() const noexcept
    {
        return m_points.empty();
    }

    /** @return The number of points. */
    std::size_t size() const noexcept
    {
        return m_points.size();
    }

    /** Removes every point. */
    void clear() noexcept
    {
        m_points.clear();
    }

    /**
     * Appends a point.
     *
     * @param[in] point   The point.
     */
    void push_back(const DigPoint& point)
    {
        m_points.push_back(point);
    }

    /** @return The first point; the set must not be empty. */
    const DigPoint& front() const
    {
        return m_points.front();
    }

    /** @return The last point; the set must not be empty. */
    const DigPoint& back() const
    {
        return m_points.back();
    }

    /**
     * @param[in] idx   Index below size().
     *
     * @return Point @p idx.
     */
    const DigPoint& operator[](std::size_t idx) const
    {
        return m_points[idx];
    }

    /**
     * @param[in] idx   Index below size().
     *
     * @return Point @p idx.
     */
    DigPoint& operator[](std::size_t idx)
    {
        return m_points[idx];
    }

    iterator begin() noexcept
    {
        return m_points.begin();
    } /**< @return First point. */
    iterator end() noexcept
    {
        return m_points.end();
    } /**< @return Past the last point. */
    const_iterator begin() const noexcept
    {
        return m_points.begin();
    } /**< @return First point. */
    const_iterator end() const noexcept
    {
        return m_points.end();
    } /**< @return Past the last point. */

    /** @return The points, contiguous in memory. */
    std::span<const DigPoint> points() const noexcept
    {
        return m_points;
    }

    //=========================================================================================================
    /**
     * @param[in] kinds   Point kinds to keep: FIFFV_POINT_CARDINAL, FIFFV_POINT_HPI, FIFFV_POINT_EEG,
     *                    FIFFV_POINT_EXTRA or FIFFV_POINT_ECG.
     *
     * @return The points of those kinds, in their order in this set.
     */
    DigPointSet pick_types(std::span<const int> kinds) const;

    /** @copydoc pick_types(std::span<const int>) const */
    DigPointSet pick_types(std::initializer_list<int> kinds) const
    {
        return pick_types(std::span<const int>(kinds.begin(), kinds.size()));
    }

    //=========================================================================================================
    /**
     * Transforms all positions in metres, preserving point order and identifiers. If the transform names
     * frames, every point must be in the source frame or the set is left unchanged with a frame-mismatch
     * warning. The points take the destination frame. A transform without frame IDs leaves the frames alone.
     *
     * @param[in] coordTrans   The transformation.
     * @param[in] inverse      Apply its inverse instead.
     */
    void apply_transform(const Transform& coordTrans, bool inverse = false);

    //=========================================================================================================
    /**
     * Moves every point that shares the frame of the LPA, nasion and RPA points into the Neuromag head
     * frame defined by these fiducials (mne.channels.transform_to_head).
     *
     * @return false if a fiducial is missing or the fiducials are in different frames.
     */
    bool transform_to_head();

private:
    std::vector<DigPoint> m_points;
};

} // namespace mne

#endif // CORE_DIG_POINT_SET_H
