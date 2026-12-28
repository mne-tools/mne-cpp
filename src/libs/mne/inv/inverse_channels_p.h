//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inverse_channels_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private channel selection shared by the minimum-norm solvers.
 */

#ifndef INV_INVERSE_CHANNELS_P_H
#define INV_INVERSE_CHANNELS_P_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

namespace mne
{
class Evoked;
class Info;
class InverseOperator;

namespace detail
{
/** @return Measurement rows in inverse kernel order, empty on mismatch. @since 3.0.0 */
std::vector<int> inverse_channels(const InverseOperator& inverse, const Info& info);

/** @return As above, checking that channel names describe the data rows. @since 3.0.0 */
std::vector<int> inverse_channels(const InverseOperator& inverse, const Evoked& evoked);
} // namespace detail
} // namespace mne

#endif // INV_INVERSE_CHANNELS_P_H
