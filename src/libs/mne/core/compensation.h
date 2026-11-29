//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     compensation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2012
 * @brief    CTF / 4D Neuroimaging software gradient-compensation matrix block (FIFFB_MNE_CTF_COMP_DATA).
 *
 * CTF reference-gradient compensation suppresses environmental
 * interference by subtracting a linear combination of reference-channel
 * signals from each gradiometer. The compensation state is stored as a
 * list of named matrices under @c FIFFB_MNE_CTF_COMP /
 * @c FIFFB_MNE_CTF_COMP_DATA, one matrix per supported compensation
 * grade. @ref mne::Compensation is the C++ wrapper for one of those matrices: a
 * kind tag selecting the grade, save-as-calibrated flag, and a
 * @ref mne::NamedMatrix whose rows are the gradiometer channel names and
 * columns the reference channels.
 *
 * Combined with the source / destination grade fields tracked in
 * @ref mne::FiffInfo this lets @c FiffRawData::compensate move continuously
 * recorded data between compensation grades on demand, matching the
 * @c mne.io.ctf.RawCTF._comp behaviour in MNE-Python.
 */

#ifndef CORE_COMPENSATION_H
#define CORE_COMPENSATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "channel_info.h"
#include "named_matrix.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <vector>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One CTF software-gradient compensation matrix: grade kind, calibration flag and the gradiometer × reference named matrix.
 *
 * A list of @ref Compensation lives inside @ref FiffInfo and lets raw /
 * evoked data be moved between compensation grades by chaining the
 * appropriate matrices. The @c save_calibrated flag controls whether the
 * matrix was stored already-calibrated (and therefore must not be
 * re-multiplied by the channel cals on apply).
 *
 * @snippet ex_fiff_structure/main.cpp fiff_ctf_comp_usage
 */
class CORESHARED_EXPORT Compensation
{
public:
    //=========================================================================================================
    /**
     * Constructs the CTF software compensation data
     */
    Compensation();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_Compensation   CTF software compensation data which should be copied.
     */
    Compensation(const Compensation& p_Compensation);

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
    Compensation& operator=(const Compensation& other) = default;

    //=========================================================================================================
    /**
     * Destroys the CTF software compensation data.
     */
    ~Compensation();

    //=========================================================================================================
    /**
     * Initializes the CTF software compensation data.
     */
    void clear();

    //=========================================================================================================
    /**
     * Brings a compensator stored uncalibrated into calibrated units, as mne _read_ctf_comp does: each
     * matrix element is scaled by its row channel's range * cal and divided by its column channel's.
     * The factors are kept in rowcals and colcals so that write_ctf_comp can undo them. A compensator
     * saved calibrated is left as it is.
     *
     * @param[in] chs   The channels the compensator refers to by name.
     *
     * @return false if a row or column channel is missing from, or ambiguous in, chs.
     */
    bool calibrate(const std::vector<ChannelInfo>& chs);

public:
    std::int32_t ctfkind;    /**< CTF kind. */
    std::int32_t kind;       /**< Fiff kind -> fiff_constants.h. */
    bool save_calibrated;    /**< If data should be saved calibrated. */
    Eigen::MatrixXd rowcals; /**< Row calibrations. */
    Eigen::MatrixXd colcals; /**< Column calibrations. */
    NamedMatrix data;        /**< Compensation data. */
};
} // NAMESPACE

#endif // CORE_COMPENSATION_H
