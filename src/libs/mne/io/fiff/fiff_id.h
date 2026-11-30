//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_id.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2012
 * @brief    128-bit FIFF identifier record (machine ID + creation time) used to stamp files, blocks and parent references.
 *
 * Every FIFF file carries a @c FIFF_FILE_ID tag at its head and every
 * significant block (measurement, raw data, evoked, epochs, projection,
 * covariance, ...) carries a @c FIFF_BLOCK_ID tag; in addition each child
 * file can carry @c FIFF_PARENT_FILE_ID / @c FIFF_PARENT_BLOCK_ID
 * back-references so that derived data sets remain provenance-traceable
 * to their source recording. All four are physically the same record:
 * the legacy @c fiffIdRec.
 *
 * @ref mne::FiffId is the C++ wrapper for that record. It exposes the version
 * word, the 2x32-bit @c machid hardware identifier and a @ref mne::FiffTime
 * creation time, plus convenience constructors that synthesize a fresh
 * ID for a newly written file (mirroring @c mne.io.write.write_id in
 * MNE-Python).
 */

#ifndef IO_FIFF_ID_H
#define IO_FIFF_ID_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "fiff_types.h"
#include <mne/core/info_id.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <memory>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief 128-bit FIFF identifier: hardware machine ID plus creation time, stamped on every file and block.
 *
 * On-disk layout is a 20-byte record (version + 2x4-byte machine ID +
 * 8-byte @ref FiffTime). The @c machid is filled from the host MAC
 * address by @c FiffStream::write_id when generating new identifiers,
 * matching the Neuromag acquisition stack so file lineage stays
 * reconstructible.
 *
 * @snippet ex_fiff_api/main.cpp fiff_stream_usage
 */

class IOSHARED_EXPORT FiffId
{
public:
    //=========================================================================================================
    /**
     * Default Constructor
     */
    FiffId();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_FiffId   Universially unique identifier which should be copied.
     */
    FiffId(const FiffId& p_FiffId);

    //=========================================================================================================
    /**
     * Constructs the FIFF ID of the identifier of a measurement or file in the measurement info.
     *
     * @param[in] id   The identifier.
     *
     * @since 3.0.0
     */
    FiffId(const InfoId& id); // NOLINT(google-explicit-constructor): the info stores its IDs as InfoId

    //=========================================================================================================
    /**
     * @return The identifier of the measurement info with the fields of this ID.
     *
     * @since 3.0.0
     */
    InfoId to_info_id() const;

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
    FiffId& operator=(const FiffId& other) = default;

    //=========================================================================================================
    /**
     * Destroys the universially unique identifier.
     */
    ~FiffId();

    //=========================================================================================================
    /**
     * Constructs a (hopefully) unique file id.
     *
     * @return A new unique FiffId.
     */
    static FiffId new_file_id();

    //=========================================================================================================
    /**
     * Resets the File identifier.
     */
    void clear();

    //=========================================================================================================
    /**
     * Returns the machine ID consisting of a two integer number.
     *
     * @param[out] fixed_id   Pointer to an array of at least 2 ints to receive the machine ID.
     *
     * @return true if succeeded, false otherwise.
     */
    static bool get_machid(int* fixed_id);

    //=========================================================================================================
    /**
     * Returns a default FiffId object to be used as a mutable placeholder for a default instance of the class.
     *
     * @return Reference to the default FiffId instance.
     */
    static FiffId& getDefault();

    //=========================================================================================================
    /**
     * Prints the id.
     */
    void print() const;

    //=========================================================================================================
    /**
     * True if FIFF id is empty.
     *
     * @return true if FIFF id is empty.
     */
    inline bool empty() const;

    //=========================================================================================================
    /**
     * Size of the old struct (fiffIdRec) 5*int = 5*4 = 20
     *
     * @return the size of the old struct fiffIdRec.
     */
    inline static std::int32_t storage_size();

    //=========================================================================================================
    /**
     * Returns the machine ID as a human-readable string.
     *
     * @return The machine ID formatted as a string.
     */
    std::string toMachidString() const;

    //=========================================================================================================
    /**
     * Returns a human-readable string representation of this ID.
     *
     * Format: "major.minor 0xMACHID1MACHID2 timestamp"
     *
     * @return Formatted string describing the ID.
     */
    std::string to_string() const;

    /**
     * Compares two FiffId instances for equality.
     *
     * @param[in] a   First FiffId.
     * @param[in] b   Second FiffId.
     *
     * @return true if both IDs are equal, false otherwise.
     */
    friend bool operator==(const FiffId& a, const FiffId& b);

public:
    fiff_int_t version;   /**< File version. */
    fiff_int_t machid[2]; /**< Unique machine ID. */
    FiffTime time;        /**< Time of the ID creation. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline bool FiffId::empty() const
{
    return this->version <= 0;
}

//=============================================================================================================

inline std::int32_t FiffId::storage_size()
{
    return sizeof(FiffId::version) + sizeof(FiffId::machid) + FiffTime::storage_size();
}

//=============================================================================================================

inline bool operator==(const FiffId& a, const FiffId& b)
{
    return (a.version == b.version &&
            a.machid[0] == b.machid[0] &&
            a.machid[1] == b.machid[1] &&
            a.time.secs == b.time.secs &&
            a.time.usecs == b.time.usecs);
}
} // NAMESPACE

#endif // IO_FIFF_ID_H
