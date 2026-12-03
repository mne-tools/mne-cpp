//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dipole_fit_filter_settings.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Settings of the band-pass filter a dipole fit applies to raw data.
 *
 * @ref mne::DipoleFitFilterSettings holds MNE-C's filter definition (@c mneFilterDefRec): the
 * highpass and lowpass with their transition widths, separately for EOG channels, and the FFT
 * length and taper of the overlap-add filter that the dipole fit of raw data applies
 * (@ref mne::DipoleFitSettings::filter).
 */

#ifndef INV_DIPOLE_FIT_FILTER_SETTINGS_H
#define INV_DIPOLE_FIT_FILTER_SETTINGS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Band-pass filter of the raw data of a dipole fit (MNE-C @c mneFilterDefRec): raised-cosine
 * transitions applied in the frequency domain by an overlap-add FFT filter.
 *
 * @brief Settings of the raw-data filter of a dipole fit
 */
class INVSHARED_EXPORT DipoleFitFilterSettings
{
public:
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

} // namespace mne

#endif // INV_DIPOLE_FIT_FILTER_SETTINGS_H
