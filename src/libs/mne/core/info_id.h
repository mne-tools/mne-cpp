//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     info_id.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The identifier of a measurement or a file in the measurement info, as info["meas_id"] in MNE-Python.
 */

#ifndef CORE_INFO_ID_H
#define CORE_INFO_ID_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Identifier of a measurement or a file: version, machine ID and creation time, as the dictionaries
 * info["meas_id"] and info["file_id"] of MNE-Python. File formats with such an identifier (FIFF) convert theirs.
 *
 * @since 3.0.0
 */
struct InfoId
{
    std::int32_t version = -1;         /**< Format version; -1 if the identifier is not set. */
    std::int32_t machid[2] = {-1, -1}; /**< Unique machine ID. */
    std::int32_t secs = -1;            /**< Creation time, seconds since the epoch. */
    std::int32_t usecs = -1;           /**< Creation time, microseconds. */

    /** @return Whether the identifier is not set (no positive version). */
    bool empty() const
    {
        return version <= 0;
    }

    /** @return Whether both identifiers are equal in every field. */
    bool operator==(const InfoId&) const = default;
};

} // namespace mne

#endif // CORE_INFO_ID_H
