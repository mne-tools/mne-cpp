//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     layout_port.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    One viewport of an @ref mne::Layout, i.e. a box in layout coordinates and the channels drawn in it.
 */

#ifndef CHANNELS_LAYOUT_PORT_H
#define CHANNELS_LAYOUT_PORT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Single viewport of a plotter layout (one line of an MNE-C @c .lout file).
 *
 * Channel names are stored in matching form: lower case, without spaces and without
 * anything after a dash (MNE-C @c mne_lout_clean_name), so "MEG 0113" and "meg0113"
 * select the same port and a CTF "MLC11-2622" matches "MLC11".
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_layout_usage
 */
class CHANNELSSHARED_EXPORT LayoutPort
{
public:
    //=========================================================================================================
    /**
     * Returns @p name in matching form.
     *
     * @param[in] name   A channel name.
     *
     * @return The name in lower case, without spaces and cut at the first dash.
     */
    static std::string cleanName(std::string_view name);

    //=========================================================================================================
    /**
     * Returns whether @p channel (any spelling) is one of the port's channels.
     *
     * @param[in] channel   A channel name.
     *
     * @return True if the cleaned name equals one of the port's channel names.
     */
    bool contains(std::string_view channel) const;

    //=========================================================================================================
    /**
     * Returns the viewport box.
     *
     * @return The box from (xmin, ymin) to (xmax, ymax).
     */
    Eigen::AlignedBox2d rect() const
    {
        return Eigen::AlignedBox2d(Eigen::Vector2d(xmin, ymin), Eigen::Vector2d(xmax, ymax));
    }

    int portno = 0;        /**< Running number of this viewport. */
    bool invert = false;   /**< Draw the signal upside down (negative height in the file). */
    float xmin = 0;        /**< Viewport left bound. */
    float xmax = 0;        /**< Viewport right bound. */
    float ymin = 0;        /**< Viewport bottom bound. */
    float ymax = 0;        /**< Viewport top bound. */
    std::string label;     /**< Channel names as written in the file (e.g. "MEG 0113"). */
    mne::StringList names; /**< Channel names in matching form (see cleanName()). */
    bool matched = false;  /**< Set by the last Layout::matchPorts call. */
};

} // namespace mne

#endif // CHANNELS_LAYOUT_PORT_H
