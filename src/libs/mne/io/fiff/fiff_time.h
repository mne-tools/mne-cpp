//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_time.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Compact seconds + microseconds time record used by FIFF measurement, event and HPI tags.
 *
 * Replaces the legacy @c fiffTimeRec struct from MNE-C with a small C++
 * class whose layout matches the on-disk pair of 32-bit integers stored in
 * @c FIFF_MEAS_DATE, @c FIFF_DATA_BUFFER timestamps and continuous-HPI
 * position records. Times are represented as Unix seconds since the
 * 1970-01-01T00:00:00 UTC epoch plus a microsecond fraction, the same
 * convention used by @c mne.io.meas_info in MNE-Python so date round-trip
 * between the two libraries is loss-less to microsecond resolution.
 */

#ifndef IO_FIFF_TIME_H
#define IO_FIFF_TIME_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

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
 * @brief FIFF time stamp: Unix seconds plus a microsecond fraction matching the on-disk @c fiffTimeRec record.
 *
 * Layout is two 32-bit fields (secs, usecs) — the exact representation
 * used by @c FIFF_MEAS_DATE and the per-buffer timestamps embedded in raw
 * data blocks, so an instance can be streamed in and out without
 * per-field marshalling.
 *
 * @snippet ex_fiff_structure/main.cpp fiff_dir_entry_usage
 */

class IOSHARED_EXPORT FIFFTime
{
public:
    //=========================================================================================================
    /**
     * Default constructor. Initializes both fields to zero.
     */
    FIFFTime()
    : secs(0)
    , usecs(0)
    {
    }

    //=========================================================================================================
    /**
     * Parameterized constructor.
     *
     * @param[in] p_secs    GMT time in seconds since epoch.
     * @param[in] p_usecs   Fraction of seconds in microseconds.
     */
    FIFFTime(std::int32_t p_secs, std::int32_t p_usecs)
    : secs(p_secs)
    , usecs(p_usecs)
    {
    }

    //=========================================================================================================
    /**
     * Destroys the FIFFTime.
     */
    ~FIFFTime() = default;

    //=========================================================================================================
    /**
     * Size of the old struct (fiffTimeRec) 2*int = 2*4 = 8.
     *
     * @return the size of the old struct fiffTimeRec.
     */
    inline static std::int32_t storage_size();

public:
    std::int32_t secs;  /**< GMT time in seconds since epoch. */
    std::int32_t usecs; /**< Fraction of seconds in microseconds. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline std::int32_t FIFFTime::storage_size()
{
    return sizeof(FIFFTime::secs) + sizeof(FIFFTime::usecs);
}

//=============================================================================================================

/**
 * Compares two FIFFTime instances for equality.
 *
 * @param[in] a   First time value.
 * @param[in] b   Second time value.
 *
 * @return true if both secs and usecs are equal.
 */
inline bool operator==(const FIFFTime& a, const FIFFTime& b)
{
    return (a.secs == b.secs && a.usecs == b.usecs);
}

//=============================================================================================================

/**
 * Compares two FIFFTime instances for inequality.
 *
 * @param[in] a   First time value.
 * @param[in] b   Second time value.
 *
 * @return true if secs or usecs differ.
 */
inline bool operator!=(const FIFFTime& a, const FIFFTime& b)
{
    return !(a == b);
}

} // NAMESPACE mne_io

#endif // IO_FIFF_TIME_H
