//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     sensor_coil.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     December 2016
 * @brief    Single MEG sensor coil or EEG electrode described by a set of weighted integration points in its own coordinate frame.
 *
 * In the Biot-Savart formulation used for MEG, the signal a coil records
 * is the surface integral of the dipole's magnetic field over the coil
 * area projected along the coil normal. The CTF / Elekta coil-definition
 * file approximates that integral as a weighted sum at a handful of
 * integration points; each SensorCoil stores those points as @c rmag
 * (positions), @c cosmag (orientations) and @c w (Gauss-Legendre or
 * trapezoidal weights). A magnetometer reduces to a single point; an
 * axial gradiometer uses two opposing loops with weights ±1; a planar
 * gradiometer uses four points encoding a finite-difference baseline.
 *
 * For EEG, SensorCoil collapses to a single point with @c cosmag = (0,0,0)
 * — the electrode is a potential probe, not a field probe — and @c w
 * carries the reference-electrode subtraction coefficient. The class is
 * a direct refactor of the MNE-C @c fwdCoilRec struct with raw
 * C-pointers replaced by Eigen matrices.
 */

#ifndef FWD_SENSOR_COIL_H
#define FWD_SENSOR_COIL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// COIL TYPE AND ACCURACY CONSTANTS
//=============================================================================================================

constexpr int FWD_COIL_UNKNOWN = 0;

constexpr int FWD_COILC_UNKNOWN = 0;
constexpr int FWD_COILC_EEG = 1000;
constexpr int FWD_COILC_MAG = 1;
constexpr int FWD_COILC_AXIAL_GRAD = 2;
constexpr int FWD_COILC_PLANAR_GRAD = 3;
constexpr int FWD_COILC_AXIAL_GRAD2 = 4;

constexpr int FWD_COIL_ACCURACY_POINT = 0;
constexpr int FWD_COIL_ACCURACY_NORMAL = 1;
constexpr int FWD_COIL_ACCURACY_ACCURATE = 2;

inline constexpr bool FWD_IS_MEG_COIL(int x)
{
    return (x != FWD_COILC_EEG && x != FWD_COILC_UNKNOWN);
}

//=============================================================================================================
/**
 * Implements SensorCoil (replaces @c fwdCoil / @c fwdCoilRec from MNE-C @c fwd_types.h).
 *
 * @brief Single MEG sensor coil or EEG electrode — stores the coil-local frame and the @c (r_mag, cos_mag, w) integration-point triples that approximate the Biot-Savart surface integral over the coil area.
 *
 * @snippet ex_fwd_api/main.cpp fwd_coil_set_usage
 */
class FWDSHARED_EXPORT SensorCoil
{
public:
    //=========================================================================================================
    /**
     * Constructs the sensor coil
     *
     * @param[in] p_np   Number of integration points; rmag, cosmag and w are zero-initialized to this size.
     */
    SensorCoil(int p_np);

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_FwdCoil      Coil which should be copied.
     */
    SensorCoil(const SensorCoil& p_FwdCoil);

    //=========================================================================================================
    /**
     * Destroys the sensor coil description
     */
    ~SensorCoil();

    //=========================================================================================================
    /**
     * Create an electrode definition. Transform coordinate frame if so desired.
     *
     * @param[in] ch     Channel information to use.
     * @param[in] t      Transform the points using this.
     *
     * @return   The created coil.
     */
    static std::unique_ptr<SensorCoil> create_eeg_el(const mne::ChannelInfo& ch,
                                                     const mne::Transform& t = mne::Transform());

    //=========================================================================================================
    /**
     * Checks if this is an axial coil.
     *
     * @return   True if axial coil, false otherwise.
     */
    bool is_axial_coil() const;

    //=========================================================================================================
    /**
     * Checks if this is an magnetometer.
     *
     * @return   True if magnetometer, false otherwise.
     */
    bool is_magnetometer_coil() const;

    //=========================================================================================================
    /**
     * Checks if this is an planar coil.
     *
     * @return   True if planar coil, false otherwise.
     */
    bool is_planar_coil() const;

    //=========================================================================================================
    /**
     * Checks if this is an EEG electrode.
     *
     * @return   True if EEG electrode, false otherwise.
     */
    bool is_eeg_electrode() const;

public:
    std::string chname;                                              /**< Name of this channel. */
    int coord_frame;                                                 /**< Which coordinate frame are we in? */
    std::string desc;                                                /**< Description for this type of a coil. */
    int coil_class;                                                  /**< Coil class. */
    int type;                                                        /**< Coil type. */
    int accuracy;                                                    /**< Accuracy. */
    float size;                                                      /**< Coil size. */
    float base;                                                      /**< Baseline. */
    Eigen::Vector3f r0;                                              /**< Coil coordinate system origin. */
    Eigen::Vector3f ex;                                              /**< Coil coordinate system x unit vector. */
    Eigen::Vector3f ey;                                              /**< Coil coordinate system y unit vector. */
    Eigen::Vector3f ez;                                              /**< Coil coordinate system z unit vector. */
    int np;                                                          /**< Number of integration points. */
    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> rmag;   /**< The field point locations (np x 3). */
    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> cosmag; /**< The corresponding direction cosines (np x 3). */
    Eigen::VectorXf w;                                               /**< The weighting coefficients. */

    /**
     * Return a read-only map to the j-th integration point position (3 contiguous floats).
     *
     * @param[in] j      Integration point index (0 to np - 1).
     * @return Read-only view of row j of rmag, in m.
     */
    Eigen::Map<const Eigen::Vector3f> pos(int j) const
    {
        return Eigen::Map<const Eigen::Vector3f>(rmag.row(j).data());
    }
    /**
     * Return a read-only map to the j-th integration point direction cosine.
     *
     * @param[in] j      Integration point index (0 to np - 1).
     * @return Read-only view of row j of cosmag (unit direction vector).
     */
    Eigen::Map<const Eigen::Vector3f> dir(int j) const
    {
        return Eigen::Map<const Eigen::Vector3f>(cosmag.row(j).data());
    }
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_fwd

#endif // FWD_SENSOR_COIL_H
