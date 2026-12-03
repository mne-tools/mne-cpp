//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dipole_fit.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2005
 * @brief    High-level driver for sequential equivalent-current-dipole (ECD) fitting at every time point of an evoked or raw recording.
 *
 * @ref mne::DipoleFit orchestrates the full mne-c
 * @c mne_dipole_fit pipeline: it consumes a populated
 * @ref mne::DipoleFitSettings, builds the forward-model workspace via
 * @ref mne::DipoleFitData, generates the initial-guess grid via
 * @ref mne::DipoleGuessGrid, and then fits one ECD per requested time bin
 * returning the result as an @ref mne::Dipole. Refactored from
 * @c fit_dipoles.c / @c dipole_fit_setup.c (MNE-C) while preserving the
 * sphere-model and BEM forward-model code paths used by the original
 * mne-c tooling.
 */

#ifndef INV_DIPOLE_FIT_H
#define INV_DIPOLE_FIT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include "dipole.h"
#include "dipole_fit_settings.h"
#include "dipole_fit_data.h"
#include <mne/inv/dipole_fit/inv_raw_data.h>


//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

struct ChannelSelection;
class Evoked;

//=============================================================================================================
/**
 * @brief High-level driver for sequential dipole fitting.
 *
 * DipoleFit orchestrates the complete dipole-fit pipeline: it sets up
 * the forward model via DipoleFitData, computes initial guess grids
 * via DipoleGuessGrid, reads averaged or raw data, and fits an equivalent
 * current dipole (ECD) at each requested time point.
 *
 * Refactored from fit_dipoles.c / dipole_fit_setup.c (MNE-C).
 *
 * @snippet ex_inv_dipole_fit/main.cpp inv_dipole_fit_usage
 */
class INVSHARED_EXPORT DipoleFit
{
public:
    //=========================================================================================================
    /**
     * Constructs Dipole Fit algorithm.
     *
     * @param[in] p_settings     The dipole fit settings.
     */
    explicit DipoleFit(DipoleFitSettings* p_settings);

    //=========================================================================================================
    /**
     * Destructs the Dipole Fit.
     */
    virtual ~DipoleFit() = default;

    //=========================================================================================================
    /**
     * Execute the dipole fit using the stored settings.
     *
     * @return The fitted dipole set.
     */
    Dipole calculateFit() const;

public:
    //=========================================================================================================
    /**
     * Fit a single dipole to each time point of averaged data.
     *
     * Refactored: fit_dipoles (fit_dipoles.c)
     *
     * @param[in] dataname   Data file name.
     * @param[in] data       The averaged data; the fit channels are picked by name and read in single precision.
     * @param[in] fit        Precomputed fitting data.
     * @param[in] guess      The initial guesses.
     * @param[in] tmin       Fit start time (s).
     * @param[in] tmax       Fit end time (s).
     * @param[in] tstep      Time step to use (s).
     * @param[in] integ      Integration time (s).
     * @param[in] verbose    Verbose output.
     * @param[out] p_set     The fitted dipole set.
     *
     * @return true when successful.
     */
    static bool fit_dipoles(const std::string& dataname, const mne::Evoked& data, DipoleFitData* fit, DipoleGuessGrid* guess, float tmin, float tmax, float tstep, float integ, int verbose, Dipole& p_set);

    //=========================================================================================================
    /**
     * Fit a single dipole to each time point of raw data.
     *
     * Reads data in overlapping segments of @c SEG_LEN seconds and
     * extracts values at each requested time point.
     *
     * Refactored: fit_dipoles_raw (fit_dipoles.c)
     *
     * @param[in] dataname   Data file name.
     * @param[in] raw        The raw data description.
     * @param[in] sel        The channels to fit, matched to the raw data with InvRawData::match_channels().
     * @param[in] fit        Precomputed fitting data.
     * @param[in] guess      The initial guesses.
     * @param[in] tmin       Fit start time (s).
     * @param[in] tmax       Fit end time (s).
     * @param[in] tstep      Time step to use (s).
     * @param[in] integ      Integration time (s).
     * @param[in] verbose    Verbose output.
     * @param[out] p_set     The fitted dipole set.
     *
     * @return true when successful.
     */
    static bool fit_dipoles_raw(const std::string& dataname, mne::InvRawData* raw, const mne::ChannelSelection& sel, DipoleFitData* fit, DipoleGuessGrid* guess, float tmin, float tmax, float tstep, float integ, int verbose, Dipole& p_set);

    //=========================================================================================================
    /**
     * Fit dipoles to raw data (convenience overload without output set).
     *
     * Refactored: fit_dipoles_raw (fit_dipoles.c)
     *
     * @param[in] dataname   Data file name.
     * @param[in] raw        The raw data description.
     * @param[in] sel        The channels to fit, matched to the raw data with InvRawData::match_channels().
     * @param[in] fit        Precomputed fitting data.
     * @param[in] guess      The initial guesses.
     * @param[in] tmin       Fit start time (s).
     * @param[in] tmax       Fit end time (s).
     * @param[in] tstep      Time step to use (s).
     * @param[in] integ      Integration time (s).
     * @param[in] verbose    Verbose output.
     *
     * @return true when successful.
     */
    static bool fit_dipoles_raw(const std::string& dataname, mne::InvRawData* raw, const mne::ChannelSelection& sel, DipoleFitData* fit, DipoleGuessGrid* guess, float tmin, float tmax, float tstep, float integ, int verbose);

private:
    DipoleFitSettings* settings; /**< Non-owning pointer to the dipole fit settings. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} //NAMESPACE

#endif // INV_DIPOLE_FIT_H
