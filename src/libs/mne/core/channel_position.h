//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     channel_position.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Coil-frame position record embedded inside FIFF_CH_INFO: coil location and 3x3 EX/EY/EZ orientation triad.
 *
 * A FIFF channel info record carries a sub-record describing where the
 * sensing element sits in the device coordinate frame (@c FIFFV_COORD_DEVICE)
 * and how it is oriented. @ref mne::ChannelPosition owns that sub-record: a 3-vector
 * @c r0 with the coil origin in metres plus three orthonormal 3-vectors
 * @c ex, @c ey, @c ez encoding the coil-local axes (typically used by the
 * forward solution to integrate over the coil pickup area).
 *
 * Field layout matches the @c fiffChPosRec struct exactly so the record
 * can be streamed without per-field marshalling, and it is the C++
 * counterpart of the @c loc array stored in @c mne.io.Info channel
 * entries in MNE-Python.
 */

#ifndef CORE_CHANNEL_POSITION_H
#define CORE_CHANNEL_POSITION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Channel coil-frame placement: origin @c r0 (m) and orthonormal axes @c ex / @c ey / @c ez in @c FIFFV_COORD_DEVICE.
 *
 * Twelve floats laid out exactly like the @c fiffChPosRec struct: three
 * for @c r0 and three each for @c ex, @c ey, @c ez. Consumed by
 * forward-solution coil integration and by sensor visualization to draw
 * oriented coil glyphs in the device frame.
 *
 * @snippet ex_fiff_api/main.cpp fiff_info_usage
 */
class CORESHARED_EXPORT ChannelPosition
{
public:
    //=========================================================================================================
    /**
     * Constructs the coil position descriptor.
     */
    ChannelPosition();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_ChannelPosition  Coil position descriptor which should be copied.
     */
    ChannelPosition(const ChannelPosition& p_ChannelPosition);

    //=========================================================================================================
    /**
     * Copy assignment. Every member has value semantics, so the
     * compiler-generated member-wise assignment is correct. It is declared
     * explicitly because declaring a copy constructor and/or a destructor
     * deprecates the implicitly generated one.
     *
     * @param[in] other   Object to assign from.
     *
     * @return reference to this object.
     */
    ChannelPosition& operator=(const ChannelPosition& other) = default;

    //=========================================================================================================
    /**
     * Destroys the coil position descriptor.
     */
    ~ChannelPosition();

    //=========================================================================================================
    /**
     * Overloaded == operator to compare an object to this instance.
     *
     * @param[in] a    The object which should be compared to.
     * @param[in] b Right-hand channel position.
     *
     * @return true if equal, false otherwise.
     */
    friend bool operator==(const ChannelPosition& a, const ChannelPosition& b);

public:
    std::int32_t coil_type; /**< What kind of coil. */
    Eigen::Vector3f r0;     /**< Coil coordinate system origin. */
    Eigen::Vector3f ex;     /**< Coil coordinate system x-axis unit vector. */
    Eigen::Vector3f ey;     /**< Coil coordinate system y-axis unit vector. */
    Eigen::Vector3f ez;     /**< Coil coordinate system z-axis unit vector. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline bool operator==(const ChannelPosition& a, const ChannelPosition& b)
{
    return (a.coil_type == b.coil_type &&
            a.r0.isApprox(b.r0, 0.0001f) &&
            a.ex.isApprox(b.ex, 0.0001f) &&
            a.ey.isApprox(b.ey, 0.0001f) &&
            a.ez.isApprox(b.ez, 0.0001f));
}
} // NAMESPACE

#endif // CORE_CHANNEL_POSITION_H
