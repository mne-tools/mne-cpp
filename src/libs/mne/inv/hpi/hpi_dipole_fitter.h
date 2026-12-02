//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     hpi_dipole_fitter.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Ruben Doerfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Per-coil magnetic-dipole fitting workspace — Nelder-Mead optimiser plus leadfield computation for HPI coil localisation.
 *
 * @ref mne::HPIDipoleFitter implements the inner loop of
 * @ref mne::HPIFit "HPIFit": for every HPI coil it computes the magnetic-dipole
 * leadfield in an infinite homogeneous medium, evaluates the residual
 * between the model field and the measured projection, and runs a
 * Nelder-Mead simplex search (@c fminsearch) to refine the coil
 * position; @ref mne::HPIDipoleFitter::FitError carries the residual error,
 * moment and iteration count of a fit. The leadfield and fit-error routines are validated against
 * the FieldTrip @c magnetic_dipole / @c ft_compute_leadfield reference
 * implementations.
 */

#ifndef INV_HPI_DIPOLE_FITTER_H
#define INV_HPI_DIPOLE_FITTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include "hpi_fit.h"
#include "hpi_sensor_set.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
class Transform;
class DigPointSet;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * Per-coil magnetic-dipole fitter: computes the infinite-medium leadfield
 * for a candidate coil position, evaluates the residual against the
 * projected MEG sample and refines the position with a Nelder-Mead simplex
 * search. Routines are validated against FieldTrip's @c magnetic_dipole
 * and @c ft_compute_leadfield reference implementations.
 *
 * @brief Per-coil magnetic-dipole fitter (leadfield, residual, Nelder-Mead refinement) for the HPI pipeline.
 *
 * @snippet ex_inv_hpi/main.cpp inv_hpi_fit_data_usage
 */
class INVSHARED_EXPORT HPIDipoleFitter
{
public:
    //=========================================================================================================
    /**
     * @brief Residual error and moment vector from a single magnetic dipole fit.
     *
     * @since 2.0.0
     */
    struct FitError
    {
        double error = 0.0;     /**< Relative residual error of the fit. */
        Eigen::MatrixXd moment; /**< Fitted dipole moment. */
        int numIterations = 0;  /**< Number of simplex iterations performed. */
    };

    //=========================================================================================================
    /**
     * Default constructor.
     */
    explicit HPIDipoleFitter();

    //=========================================================================================================
    /**
     * dipfit function is adapted from Fieldtrip Software.
     */
    void doDipfitConcurrent();

    Eigen::MatrixXd m_coilPos;
    Eigen::RowVectorXd m_sensorData;
    FitError m_errorInfo;
    HPISensorSet m_sensors;
    Eigen::MatrixXd m_matProjector;

    int m_iMaxIterations = 500;
    float m_fAbortError = 1e-9f;

protected:
    //=========================================================================================================
    /**
     * magnetic_dipole leadfield for a magnetic dipole in an infinite medium.
     * The function has been compared with matlab magnetic_dipole and it gives same output.
     *
     * @param[in] matPos   Dipole position (1 × 3), in m.
     * @param[in] matPnt   Sensor integration point positions (n_points × 3), in m.
     * @param[in] matOri   Sensor integration point orientations (n_points × 3), unit vectors.
     * @return Leadfield (n_points × 3) for unit x, y and z dipole moments.
     */
    Eigen::MatrixXd magnetic_dipole(Eigen::MatrixXd matPos,
                                    Eigen::MatrixXd matPnt,
                                    Eigen::MatrixXd matOri);

    //=========================================================================================================
    /**
     * compute_leadfield computes a forward solution for a dipole in a a volume
     * conductor model. The forward solution is expressed as the leadfield
     * matrix (Nchan*3), where each column corresponds with the potential or field
     * distributions on all sensors for one of the x,y,z-orientations of the dipole.
     * The function has been compared with matlab ft_compute_leadfield and it gives
     * same output.
     *
     * @param[in] matPos   Dipole position (1 × 3), in m.
     * @param[in] sensors  Sensor set providing integration point positions and orientations.
     * @return Leadfield (n_points × 3) evaluated at all sensor integration points.
     */
    Eigen::MatrixXd compute_leadfield(const Eigen::MatrixXd& matPos,
                                      const HPISensorSet& sensors);

    //=========================================================================================================
    /**
     * dipfitError computes the error between measured and model data
     * and can be used for non-linear fitting of dipole position.
     * The function has been compared with matlab dipfit_error and it gives
     * same output
     *
     * @param[in] matPos         Dipole position (1 × 3), in m.
     * @param[in] matData        Measured sensor data for one coil (n_channels values).
     * @param[in] sensors        Sensor set used to compute the leadfield.
     * @param[in] matProjectors  Projector matrix (n_channels × n_channels) applied to the model data.
     * @return Relative residual error and fitted dipole moment; numIterations is set to 0.
     */
    FitError dipfitError(const Eigen::MatrixXd& matPos,
                         const Eigen::MatrixXd& matData,
                         const HPISensorSet& sensors,
                         const Eigen::MatrixXd& matProjectors);

    //=========================================================================================================
    /**
     * fminsearch Multidimensional unconstrained nonlinear minimization (Nelder-Mead).
     * X = fminsearch(X0, iMaxiter, iMaxfun, iDisplay, matData, sensors) starts at X0 and
     * attempts to find a local minimizer
     *
     * @param[in] matPos            Initial dipole position (1 × 3), in m.
     * @param[in] iMaxiter          Maximum number of simplex iterations.
     * @param[in] iMaxfun           Maximum number of error function evaluations.
     * @param[in] iDisplay          Verbosity level (currently unused).
     * @param[in] matData           Measured sensor data for one coil.
     * @param[in] matProjectors     Projector matrix applied to the model data.
     * @param[in] sensors           Sensor set used to compute the leadfield.
     * @param[out] iSimplexNumitr   Number of simplex iterations performed.
     * @return Optimized dipole position (1 × 3), in m.
     */
    Eigen::MatrixXd fminsearch(const Eigen::MatrixXd& matPos,
                               int iMaxiter,
                               int iMaxfun,
                               int iDisplay,
                               const Eigen::MatrixXd& matData,
                               const Eigen::MatrixXd& matProjectors,
                               const HPISensorSet& sensors,
                               int& iSimplexNumitr);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} //NAMESPACE

#endif // INV_HPI_DIPOLE_FITTER_H
