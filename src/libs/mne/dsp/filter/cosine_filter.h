//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     cosine_filter.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     November 2014
 * @brief    Frequency-domain cosine-tapered (raised-cosine) FIR filter design.
 *
 * CosineFilter assembles an FIR magnitude response directly in the frequency
 * domain by raising a rectangular pass-band to a cosine-tapered transition
 * region and then mapping the result back to the time domain via an inverse
 * FFT. The taper width controls the trade-off between transition steepness
 * and stop-band ripple: wide transitions give a smoother roll-off and very
 * low side-lobes, narrow transitions sharpen the cutoff at the cost of
 * Gibbs-style ringing.
 *
 * Because the design is symmetric in frequency, the resulting impulse
 * response is linear-phase (Type I), so any DC group delay can be removed
 * exactly by a forward / time-reverse pass — see
 * @c FilterKernel::applyFFTFilter and @ref mne::FIRFilter::applyZeroPhase "FIRFilter::applyZeroPhase".
 * The class produces both the time-domain coefficients (@c m_vecCoeff) and
 * their zero-padded FFT (@c m_vecFftCoeff) ready for overlap-add use.
 */

#ifndef DSP_COSINE_FILTER_H
#define DSP_COSINE_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Creates a cosine filter response in the frequency domain.
 *
 * @brief Creates a cosine filter response in the frequency domain.
 *
 * @snippet ex_dsp_filter/main.cpp cosine_filter_design
 */
class DSPSHARED_EXPORT CosineFilter
{
public:
    enum TPassType
    {
        LPF,
        HPF,
        BPF,
        NOTCH
    };

    //=========================================================================================================
    /**
     * Constructs a CosineFilter object.
     *
     */
    CosineFilter();

    //=========================================================================================================
    /**
     * Constructs a CosineFilter object.
     *
     * @param[in] fftLength length of the fft (multiple integer of 2^x).
     * @param[in] lowpass low cutoff frequency in Hz (not normed to sampling freq).
     * @param[in] lowpass_width determines the width of the filter slopes (steepness) in Hz (not normed to sampling freq).
     * @param[in] highpass highpass high cutoff frequency in Hz (not normed to sampling freq).
     * @param[in] highpass_width determines the width of the filter slopes (steepness) in Hz (not normed to sampling freq).
     * @param[in] sFreq sampling frequency.
     * @param[in] type filter type (lowpass, highpass, etc.).
     */
    CosineFilter(int fftLength,
                 float lowpass,
                 float lowpass_width,
                 float highpass,
                 float highpass_width,
                 double sFreq,
                 TPassType type);

    Eigen::RowVectorXcd m_vecFftCoeff; /**< the FFT-transformed forward filter coefficient set, required for frequency-domain filtering, zero-padded to m_iFftLength. */
    Eigen::RowVectorXd m_vecCoeff;     /**< the time filter coefficient set*/

    int m_iFilterOrder;
};
} // NAMESPACE mne_dsp

#endif // DSP_COSINE_FILTER_H
