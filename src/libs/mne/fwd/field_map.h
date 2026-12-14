//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     field_map.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Sphere-model field interpolator that maps measured MEG/EEG values onto a dense scalp or cortical surface.
 *
 * Field mapping is the dual of source estimation: instead of recovering
 * cortical currents, it produces a smooth continuous field on a target
 * surface that exactly reproduces the recorded sensor values. The
 * classical MNE approach (Hamalainen 1994; Ahlfors et al. 2010) treats
 * every sensor as a dipole layer on a sphere fitted to the head and
 * evaluates the Legendre-series lead-field dot products
 * @c ⟨L_i, L_j⟩ between sensor pairs (@c self_dots) and between sensors
 * and surface vertices (@c surface_dots). Solving the regularised system
 * @c (Gᵢⱼ + λI) x = b yields per-vertex interpolation weights.
 *
 * FieldMap implements that recipe for the spherical-model special
 * case: fast @c _fast_sphere_dot_r0 lead-field dots, an SVD-based
 * pseudo-inverse with eigenvalue truncation (@c miss) for regularisation,
 * and optional pre-projection through the SSP operator to keep the map
 * orthogonal to projected-out noise subspaces. The output matrix is
 * channel-to-vertex and is reused across every sample of a recording.
 *
 * Ported from MNE-Python (BSD-3-Clause):
 *   @c _do_self_dots, @c _do_surface_dots, @c _fast_sphere_dot_r0
 *   (@c mne/forward/_lead_dots.py);
 *   @c _compute_mapping_matrix, @c _pinv_trunc
 *   (@c mne/forward/_field_interpolation.py).
 */

#ifndef FWD_FIELD_MAP_H
#define FWD_FIELD_MAP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"
#include "compute/sensor_coil_set.h"
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Computes the per-vertex sensor-to-surface mapping matrix used to render a continuous scalp/cortex field that exactly reproduces the recorded MEG/EEG values.
 *
 * Uses Legendre-series lead-field dot products evaluated on a sphere
 * fitted to the head together with an SVD-based pseudo-inverse with
 * eigenvalue truncation — the classic MNE field-interpolation recipe.
 *
 * Ported from MNE-Python (BSD-3-Clause):
 *   @c _do_self_dots, @c _do_surface_dots, @c _fast_sphere_dot_r0
 *   (@c _lead_dots.py);
 *   @c _compute_mapping_matrix, @c _pinv_trunc
 *   (@c _field_interpolation.py).
 *
 * @snippet ex_fwd_api/main.cpp fwd_field_map_usage
 */
class FWDSHARED_EXPORT FieldMap
{
public:
    /**
     * Compute MEG sensor-to-surface mapping matrix.
     *
     * @param[in] coils     MEG coils (already transformed to target coordinate frame).
     * @param[in] vertices  FreeSurferSurface vertex positions (nvert × 3).
     * @param[in] normals   FreeSurferSurface vertex normals (nvert × 3).
     * @param[in] origin    Sphere origin in the target coordinate frame.
     * @param[in] intrad    Integration radius (default 0.06, matching MNE-Python _setup_dots).
     * @param[in] miss      Eigenvalue truncation threshold (default 1e-4, matching _make_surface_mapping).
     * @return Mapping matrix (nvert × nchan), or null on failure.
     */
    static std::unique_ptr<Eigen::MatrixXf> computeMegMapping(const SensorCoilSet& coils,
                                                              const Eigen::MatrixX3f& vertices,
                                                              const Eigen::MatrixX3f& normals,
                                                              const Eigen::Vector3f& origin,
                                                              float intrad = 0.06f,
                                                              float miss = 1e-4f);

    /**
     * Compute MEG sensor-to-surface mapping matrix with SSP projection.
     *
     * @param[in] coils     MEG coils (already transformed to target coordinate frame).
     * @param[in] vertices  FreeSurferSurface vertex positions (nvert × 3).
     * @param[in] normals   FreeSurferSurface vertex normals (nvert × 3).
     * @param[in] origin    Sphere origin in the target coordinate frame.
     * @param[in] info      Info with SSP projectors and channel names.
     * @param[in] chNames   Channel names corresponding to the coils (for projector matching).
     * @param[in] intrad    Integration radius (default 0.06).
     * @param[in] miss      Eigenvalue truncation threshold (default 1e-4).
     * @return Mapping matrix (nvert × nchan), or null on failure.
     */
    static std::unique_ptr<Eigen::MatrixXf> computeMegMapping(const SensorCoilSet& coils,
                                                              const Eigen::MatrixX3f& vertices,
                                                              const Eigen::MatrixX3f& normals,
                                                              const Eigen::Vector3f& origin,
                                                              const mne::Info& info,
                                                              const StringList& chNames,
                                                              float intrad = 0.06f,
                                                              float miss = 1e-4f);

    /**
     * Compute EEG electrode-to-surface mapping matrix.
     *
     * The effective integration radius is intrad * 0.7, matching MNE-Python's
     * internal scaling in _do_self_dots / _do_surface_dots for EEG.
     *
     * @param[in] coils     EEG electrodes (already transformed to target coordinate frame).
     * @param[in] vertices  FreeSurferSurface vertex positions (nvert × 3).
     * @param[in] origin    Sphere origin in the target coordinate frame.
     * @param[in] intrad    Base integration radius (default 0.06, matching MNE-Python _setup_dots).
     * @param[in] miss      Eigenvalue truncation threshold (default 1e-3, matching _make_surface_mapping).
     * @return Mapping matrix (nvert × nchan), or null on failure.
     */
    static std::unique_ptr<Eigen::MatrixXf> computeEegMapping(const SensorCoilSet& coils,
                                                              const Eigen::MatrixX3f& vertices,
                                                              const Eigen::Vector3f& origin,
                                                              float intrad = 0.06f,
                                                              float miss = 1e-3f);

    /**
     * Compute EEG electrode-to-surface mapping matrix with SSP projection
     * and average reference.
     *
     * @param[in] coils     EEG electrodes (already transformed to target coordinate frame).
     * @param[in] vertices  FreeSurferSurface vertex positions (nvert × 3).
     * @param[in] origin    Sphere origin in the target coordinate frame.
     * @param[in] info      Info with SSP projectors and channel names.
     * @param[in] chNames   Channel names corresponding to the coils (for projector matching).
     * @param[in] intrad    Base integration radius (default 0.06).
     * @param[in] miss      Eigenvalue truncation threshold (default 1e-3).
     * @return Mapping matrix (nvert × nchan), or null on failure.
     */
    static std::unique_ptr<Eigen::MatrixXf> computeEegMapping(const SensorCoilSet& coils,
                                                              const Eigen::MatrixX3f& vertices,
                                                              const Eigen::Vector3f& origin,
                                                              const mne::Info& info,
                                                              const StringList& chNames,
                                                              float intrad = 0.06f,
                                                              float miss = 1e-3f);

    /**
     * The mapping from the sensors @p coilsFrom to the sensors @p coilsTo through the field of a sphere about
     * @p origin, as the geometry-based _map_meg_or_eeg_channels of MNE-Python: the lead-field dot products of the
     * sensors (integration radius 0.06 m, for EEG 0.7 of it) projected by @p projOp, whitened by the ad hoc noise
     * (gradiometers 5e-13 T/m, magnetometers 20e-15 T, EEG 1e-6 V) and inverted, for MEG truncated where the
     * singular values left out sum to less than 1e-4 of all, for EEG regularised by 0.1 of the mean singular value
     * (Tikhonov); then the cross dot products of the two sets. With @p averageReference the columns of the EEG
     * mapping are centred, as the data of an average reference are.
     *
     * @param[in] coilsFrom          The sensors the data are measured by (coils or electrodes), all of one kind.
     * @param[in] coilsTo            The sensors the data are mapped to, in the frame of @p coilsFrom.
     * @param[in] origin             The origin of the sphere in that frame (m).
     * @param[in] projOp             The SSP operator of the data of @p coilsFrom (nfrom x nfrom); empty for none.
     * @param[in] isMeg              Whether the sensors are MEG coils, else EEG electrodes.
     * @param[in] averageReference   Whether the data carry an average EEG reference (EEG only).
     * @param[in] nCoeff             The terms of the Legendre series: 100 for mode "accurate", 50 for "fast".
     *
     * @return The mapping (nto x nfrom), or an empty matrix if there are no sensors, the operator does not fit or
     *         @p nCoeff is not in 2 ... 100.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd computeSensorMapping(const SensorCoilSet& coilsFrom,
                                                const SensorCoilSet& coilsTo,
                                                const Eigen::Vector3d& origin,
                                                const Eigen::MatrixXd& projOp,
                                                bool isMeg,
                                                bool averageReference,
                                                int nCoeff = 100);

    /**
     * The mapping of sensors onto themselves through a field covariance, as the forward-based
     * _map_meg_or_eeg_channels of MNE-Python: @p fieldCovariance (the gain matrix times its transpose) projected by
     * @p projOp, whitened by @p noiseStds and inverted through its @p rank largest singular values, then multiplied
     * by @p fieldCovariance. With @p averageReference the columns are centred, as the data of an average EEG
     * reference are.
     *
     * @param[in] fieldCovariance    The field covariance of the sensors (n x n), L Lᵀ of their gain matrix L.
     * @param[in] noiseStds          The ad hoc noise of every sensor (gradiometers 5e-13 T/m, magnetometers 20e-15 T,
     *                               EEG 1e-6 V).
     * @param[in] projOp             The SSP operator of the data (n x n); empty for none.
     * @param[in] rank               The singular values kept, 1 ... n.
     * @param[in] averageReference   Whether the data carry an average EEG reference.
     *
     * @return The mapping (n x n), or an empty matrix if the sizes do not fit or the rank is out of range.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd computeFieldCovarianceMapping(const Eigen::MatrixXd& fieldCovariance,
                                                         const Eigen::VectorXd& noiseStds,
                                                         const Eigen::MatrixXd& projOp,
                                                         int rank,
                                                         bool averageReference);
};

//=============================================================================================================
} // NAMESPACE mne_fwd

#endif // FWD_FIELD_MAP_H
