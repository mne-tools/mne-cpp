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
#include <mne/base/error.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class Evoked;

//=============================================================================================================
/**
 * Told how far a dipole fit has come: the fraction done, 0 to 1, and what it does. It returns false to cancel the fit,
 * which then returns no dipoles.
 *
 * @since 3.0.0
 */
using DipoleFitProgress = std::function<bool(float fraction, const std::string& message)>;

//=============================================================================================================
/**
 * @brief The amplitudes of dipoles of fixed place and orientation fitted together to evoked responses, a multi-dipole
 * model: what DipoleFit::calculateFixedFit() finds.
 *
 * @since 3.0.0
 */
struct INVSHARED_EXPORT DipoleCourses
{
    StringList channels;          /**< The channels fitted to. */
    Eigen::RowVectorXd times;     /**< The time of every sample fitted, s. */
    Eigen::MatrixXd amplitude;    /**< Each dipole's amplitude at every time, Am, signed along its orientation (dipoles x times). */
    Eigen::MatrixXd gof;          /**< Each dipole's share of the goodness of fit at every time, % (dipoles x times), as MNE-Python's _split_gof. */
    Eigen::RowVectorXd total_gof; /**< The goodness of fit of all dipoles together at every time, %. */
    double explained = 0.0;       /**< The variance of the whitened data the dipoles explain together over all times, %. */
};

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
     * @param[in] progress   Told how far the fit is, before each time point is fitted; it cancels the fit by returning
     *                       false. Empty for no reports. @since 3.0.0
     *
     * @return The fitted dipole set; empty if the fit failed or was cancelled.
     */
    Dipole calculateFit(const DipoleFitProgress& progress = {}) const;

    //=========================================================================================================
    /**
     * Fits the amplitudes of dipoles of fixed place and orientation together to the averaged data at every time of
     * the settings' window, as xfit's multi-dipole model: the data and the field of each dipole (through the model of
     * the settings, along its orientation) are projected and whitened as for calculateFit(), and the amplitudes are
     * the least-squares fit of the fields to the data. With one dipole the amplitudes and the goodness of fit are those
     * of mne.fit_dipole(evoked, cov, bem, trans, pos=pos, ori=ori).
     *
     * @param[in] dipoles    The dipoles: positions in head coordinates, orientations along their moments.
     * @param[in] progress   Told how far the fit is; returning false cancels. Empty for no reports.
     *
     * @return The courses; ErrorCode::InvalidArgument without dipoles, with a dipole without moment or for raw data,
     *         ErrorCode::Format when the inputs cannot be read or do not belong together, ErrorCode::Cancelled.
     *
     * @since 3.0.0
     */
    Expected<DipoleCourses> calculateFixedFit(const Dipole& dipoles, const DipoleFitProgress& progress = {}) const;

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
     * @param[in] progress   Told the fraction of the time points fitted; returning false cancels. @since 3.0.0
     *
     * @return true when successful; false on an error or when cancelled.
     */
    static bool fit_dipoles(const std::string& dataname, const mne::Evoked& data, DipoleFitData* fit, DipoleGuessGrid* guess, float tmin, float tmax, float tstep, float integ, int verbose, Dipole& p_set,
                            const DipoleFitProgress& progress = {});

private:
    //=========================================================================================================
    /**
     * @return The forward model, channels, projection and noise covariance of the settings; nullptr on an error.
     */
    std::unique_ptr<DipoleFitData> setupFitData() const;

    DipoleFitSettings* settings; /**< Non-owning pointer to the dipole fit settings. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} //NAMESPACE

#endif // INV_DIPOLE_FIT_H
