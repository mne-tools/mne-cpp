//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inv_filter_def.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Lightweight filter specification (kind, cutoff frequencies, length).
 *
 * @ref mne::InvFilterDef captures the parameters needed by the
 * legacy MNE-C raw browser to instantiate a band-pass / band-stop
 * filter; used here to feed the filter thread machinery in
 * @ref fwd_filter_thread_arg.h.
 */

#ifndef INV_FILTER_DEF_H
#define INV_FILTER_DEF_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

#ifndef MNEFILTERDEF
#define MNEFILTERDEF
/**
 * Filter definition parameters.
 *
 * @snippet ex_mne_api/main.cpp mne_raw_data_usage
 */
class INVSHARED_EXPORT InvFilterDef
{
public:
    InvFilterDef() = default;
    ~InvFilterDef() = default;

    bool filter_on = false;       /**< Is it on? */
    int size = 0;                 /**< Length in samples (must be a power of 2). */
    int taper_size = 0;           /**< How long a taper in the beginning and end. */
    float highpass = 0;           /**< Highpass in Hz. */
    float highpass_width = 0;     /**< Highpass transition width in Hz. */
    float lowpass = 0;            /**< Lowpass in Hz. */
    float lowpass_width = 0;      /**< Lowpass transition width in Hz. */
    float eog_highpass = 0;       /**< EOG highpass in Hz. */
    float eog_highpass_width = 0; /**< EOG highpass transition width in Hz. */
    float eog_lowpass = 0;        /**< EOG lowpass in Hz. */
    float eog_lowpass_width = 0;  /**< EOG lowpass transition width in Hz. */
};

#endif

} // namespace mne

#endif // INV_FILTER_DEF_H
