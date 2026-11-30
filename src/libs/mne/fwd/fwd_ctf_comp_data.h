//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_ctf_comp_data.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Single CTF reference-sensor compensation matrix labelled by kind.
 *
 * @ref mne::FwdCTFCompData stores one entry of the CTF software
 * compensation chain (1st / 2nd / 3rd gradient) as a labelled matrix
 * operating from reference to primary channels. FIFF tags:
 * @c FIFFB_MNE_CTF_COMP_DATA, @c FIFF_MNE_CTF_COMP_KIND,
 * @c FIFF_MNE_CTF_COMP_CALIBRATED, @c FIFF_MNE_CTF_COMP_DATA.
 */

#ifndef FWD_CTF_COMP_DATA_H
#define FWD_CTF_COMP_DATA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"
#include <mne/mne/mne_named_matrix.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// CTF / 4D COMPENSATION CONSTANTS
//=============================================================================================================

/**
 * @name CTF compensation grades
 * Software gradient-compensation levels for CTF systems.
 * @{
 */
inline constexpr auto MNE_CTFV_NOGRAD = 0; /**< No gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD1 = 1;  /**< 1st-order gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD2 = 2;  /**< 2nd-order gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD3 = 3;  /**< 3rd-order gradient compensation. */
/** @} */

/**
 * @name CTF compensation grades as stored in CTF channel info (ASCII "G1BR", "G2OI", ...)
 * @{
 */
inline constexpr auto MNE_CTFV_COMP_UNKNOWN = -1;      /**< Grade not recognized. */
inline constexpr auto MNE_CTFV_COMP_NONE = 0;          /**< No compensation. */
inline constexpr auto MNE_CTFV_COMP_G1BR = 0x47314252; /**< 1st-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G2BR = 0x47324252; /**< 2nd-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G3BR = 0x47334252; /**< 3rd-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G2OI = 0x47324f49; /**< 2nd-order gradient, off-diagonal. */
inline constexpr auto MNE_CTFV_COMP_G3OI = 0x47334f49; /**< 3rd-order gradient, off-diagonal. */
/** @} */

/**
 * @name 4D Neuroimaging compensation
 * @{
 */
inline constexpr auto MNE_4DV_COMP1 = 101; /**< 4D Neuroimaging 1st-order compensation. */
/** @} */

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * @brief Represents a single CTF compensation data element.
 *
 * Holds the compensation matrix together with optional sparse
 * pre-/post-selectors and intermediate computation buffers used
 * by FwdCTFCompDataSet::apply() and apply_transpose().
 *
 * @snippet ex_mne_api/main.cpp mne_ctf_comp_data_set_usage
 */
class FWDSHARED_EXPORT FwdCTFCompData
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty MNE CTF Compensation Data object.
     */
    FwdCTFCompData();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] comp  The compensation data to copy.
     */
    FwdCTFCompData(const FwdCTFCompData& comp);

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~FwdCTFCompData();

    /**
     * Apply or remove channel calibration to/from the compensation matrix
     * by scaling each element by (row_cal / col_cal) or its inverse.
     *
     * @param[in] chs    Channel information used for calibration factors.
     * @param[in] nch    Number of channels.
     * @param[in] do_it  If true, apply calibration; if false, remove it.
     *
     * @return OK on success, FAIL if a channel is not found.
     */
    int calibrate(const std::vector<mne::ChannelInfo>& chs,
                  int nch,
                  bool do_it);

public:
    int kind;                                       /**< The CTF compensation kind constant. */
    int mne_kind;                                   /**< MNE-internal compensation kind. */
    bool calibrated;                                /**< Whether the coefficients are already calibrated. */
    std::unique_ptr<MNENamedMatrix> data;           /**< The compensation matrix. */
    std::unique_ptr<mne::FiffSparseMatrix> presel;  /**< Sparse selector applied before compensation. */
    std::unique_ptr<mne::FiffSparseMatrix> postsel; /**< Sparse selector applied after compensation. */
    Eigen::VectorXf presel_data;                    /**< Intermediate buffer for pre-selection results. */
    Eigen::VectorXf comp_data;                      /**< Intermediate buffer for compensation results. */
    Eigen::VectorXf postsel_data;                   /**< Intermediate buffer for post-selection results. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_CTF_COMP_DATA_H
