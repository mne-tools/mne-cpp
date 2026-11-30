//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inv_ch_selection.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Named subset of channels (e.g. @c "Left-temporal") loaded from an MNE @c .sel file.
 *
 * @ref mne::InvChSelection represents one entry of the channel
 * selection files shipped with the MNE C tools (per-region groupings of
 * MEG / EEG channels). Used by browsers and analyzers to drive
 * topographic layouts and quick channel subsets.
 */

#ifndef INV_CH_SELECTION_H
#define INV_CH_SELECTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>
#include <string>
#include <vector>

namespace mne
{
class ChannelInfo;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// CHANNEL-SELECTION KIND CONSTANTS
//=============================================================================================================

/**
 * @name Channel-selection kinds
 * Origin tag for InvChSelection records.
 * @{
 */
inline constexpr auto MNE_CH_SELECTION_UNKNOWN = 0; /**< Unknown origin. */
inline constexpr auto MNE_CH_SELECTION_FILE = 1;    /**< Loaded from file. */
inline constexpr auto MNE_CH_SELECTION_USER = 2;    /**< Created interactively. */
/** @} */

class InvDeriv;

/**
 * Channel selection.
 *
 * @snippet ex_mne_api/main.cpp mne_raw_data_usage
 */
class INVSHARED_EXPORT InvChSelection
{
public:
    InvChSelection() = default;
    ~InvChSelection() = default;

    //=========================================================================================================
    /**
     * Create a user selection of the given channel names (MNE-C @c mne_ch_selection_these).
     *
     * @param[in] selname  Name of the selection.
     * @param[in] names    Channel names.
     *
     * @return The selection; call assign_channels() before picking with it.
     */
    static InvChSelection these(std::string selname, std::span<const std::string> names);

    //=========================================================================================================
    /**
     * Match the defined channels against the channels of a recording
     * (MNE-C @c mne_ch_selection_assign_chs and @c mne_ch_selection_assign_chs_info).
     *
     * A definition matches a channel name ignoring case, with or without the
     * definition's own spaces, and also the part of a channel name before a dash.
     * Definitions without such a channel are looked up among the valid derived channels.
     *
     * @param[in] chs     Channels of the recording.
     * @param[in] deriv   Derivations matched to the recording, or nullptr.
     *
     * @return The number of definitions matched to a recorded channel (derivations excluded).
     */
    int assign_channels(std::span<const mne::ChannelInfo> chs, const InvDeriv* deriv = nullptr);

    //=========================================================================================================
    /**
     * @return The number of picked channels (entries of @ref chspick).
     */
    int nchan() const
    {
        return static_cast<int>(chspick.size());
    }

    //=========================================================================================================
    /**
     * @return The number of channels picked from the derivations (entries of @ref pick_deriv >= 0).
     */
    int nderiv() const
    {
        return static_cast<int>((pick_deriv.array() >= 0).count());
    }

    std::string name;           /**< Name of this selection. */
    StringList chdef;           /**< Channel definitions (may contain regular expressions). */
    StringList chspick;         /**< Translated into channel names using the present data. */
    StringList chspick_nospace; /**< The same without spaces. */
    Eigen::VectorXi pick;       /**< Corresponding channels in raw data (< 0 indicates missing). */
    Eigen::VectorXi pick_deriv; /**< Corresponding derivations in raw data (< 0 where not derived). */
    Eigen::VectorXi ch_kind;    /**< Kinds of the channels corresponding to picks. */
    int kind = 0;               /**< Loaded from file or created here? */
};

} // namespace mne

#endif // INV_CH_SELECTION_H
