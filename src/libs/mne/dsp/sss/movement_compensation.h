//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     movement_compensation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Maxwell movement compensation for MEG.
 *
 * Implements head movement compensation via SSS. Equivalent to
 * MNE-Python's mne.preprocessing.maxwell_filter with head_pos parameter.
 *
 * Approach: For each time window, compute the SSS basis at the actual head
 * position, project data into multipole space, then reconstruct at the
 * reference head position.
 */

#ifndef DSP_MOVEMENT_COMPENSATION_H
#define DSP_MOVEMENT_COMPENSATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include "maxwell_filter.h"
#include <mne/base/error.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <span>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Annotations;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A head position entry (time, translation, rotation quaternion).
 *
 * @snippet ex_dsp_maxwell/main.cpp maxwell_movement_comp_usage
 */
struct DSPSHARED_EXPORT HeadPosition
{
    double dTime = 0.0;                      /**< Time in seconds. */
    Eigen::Vector3d translation{0, 0, 0};    /**< Translation from device to head (metres). */
    Eigen::Quaterniond rotation{1, 0, 0, 0}; /**< Rotation quaternion (device → head). */
    double dGof = 0.0;                       /**< Goodness of fit for this head position. */
    double dError = 0.0;                     /**< Mean coil position error (metres). */
    double dVelocity = 0.0;                  /**< Head velocity (metres per second). */
};

//=============================================================================================================
/**
 * @brief Parameters for Maxwell movement compensation.
 *
 * @snippet ex_dsp_maxwell/main.cpp maxwell_movement_comp_usage
 */
struct DSPSHARED_EXPORT MovementCompensationParams
{
    MaxwellFilterParams maxwell{}; /**< The Maxwell filter (origin, orders, regularisation, calibration, cross-talk). @since 3.0.0 */
    int iRefIdx = 0;               /**< Index of reference head position in headPos list. Use -1 for mean position. */
};

//=============================================================================================================
/**
 * @brief Maxwell movement compensation using SSS.
 *
 * @snippet ex_dsp_maxwell/main.cpp maxwell_movement_comp_usage
 */
class DSPSHARED_EXPORT MovementCompensation
{
public:
    //=========================================================================================================
    /**
     * @brief Apply movement compensation via SSS.
     *
     * For each time segment (defined by headPos entries), the data is:
     * 1. Projected into SSS multipole space using the actual head position.
     * 2. Reconstructed at the reference head position.
     *
     * @param[in] matData   Full sensor data (n_channels × n_samples).
     * @param[in] fiffInfo  Measurement info (channel positions, etc.).
     * @param[in] headPos   Head positions over time (from cHPI).
     * @param[in] dSFreq    Sampling frequency (Hz).
     * @param[in] params    Compensation parameters.
     *
     * @return Movement-compensated data (n_channels × n_samples).
     */
    static Eigen::MatrixXd apply(const Eigen::MatrixXd& matData,
                                 const mne::Info& fiffInfo,
                                 const std::vector<HeadPosition>& headPos,
                                 double dSFreq,
                                 const MovementCompensationParams& params = MovementCompensationParams());

    //=========================================================================================================
    /**
     * @brief Reads a MaxFilter head position file (maxfilter -headpos), like mne.chpi.read_head_pos.
     *
     * After a header line, each line holds time, q1 q2 q3 (rotation quaternion without its scalar part),
     * q4 q5 q6 (translation), goodness of fit, error and velocity; lines starting with '#' are skipped.
     *
     * @param[in] path   Path to the .pos file.
     *
     * @return The head positions, or an error if the file cannot be read or a line has another layout.
     */
    static Expected<std::vector<HeadPosition>> read_head_pos(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * @brief Writes a MaxFilter head position file, like mne.chpi.write_head_pos.
     *
     * @param[in] path      Output file path.
     * @param[in] headPos   Head positions to write.
     *
     * @return Nothing, or an error if the file cannot be written.
     */
    static Expected<void> write_head_pos(const std::filesystem::path& path, std::span<const HeadPosition> headPos);
};

//=============================================================================================================
/**
 * @brief The head positions as transforms, as the result of mne.chpi.head_pos_to_trans_rot_t.
 *
 * @snippet ex_dsp_maxwell/main.cpp annotate_movement_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT HeadPositionTransforms
{
    std::vector<Eigen::Vector3d> translation; /**< Device to head translations (m). */
    std::vector<Eigen::Matrix3d> rotation;    /**< Device to head rotations. */
    std::vector<double> time;                 /**< Times (s). */
};

//=============================================================================================================
/**
 * Converts head positions to translations, rotation matrices and times as mne.chpi.head_pos_to_trans_rot_t(quats)
 * (quat_to_rot of the quaternion's vector part, its scalar part the non-negative root).
 *
 * @param[in] head_pos   The head positions, e.g. of MovementCompensation::read_head_pos.
 *
 * @return The translations, rotations and times.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT HeadPositionTransforms head_pos_to_trans_rot_t(std::span<const HeadPosition> head_pos);

//=============================================================================================================
/**
 * The device to head transform averaged over the recording as mne.preprocessing.compute_average_dev_head_t(raw, pos):
 * each head position weighs as many good samples as it holds (up to the next position; samples in annotations
 * "BAD..." do not count), the rotations are averaged as quaternions (Markley et al. 2007), the translations
 * linearly.
 *
 * @param[in] head_pos      The head positions, their times in s of the recording (as in a .pos file).
 * @param[in] sfreq         The sampling frequency in Hz.
 * @param[in] first_samp    The first sample of the recording.
 * @param[in] n_times       The number of samples of the recording.
 * @param[in] annotations   The annotations of the recording (onsets in s from the first sample), if any.
 *
 * @return The 4 x 4 device to head transform, or why there is none: no head positions, positions not increasing
 *         in time or no good sample.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::Matrix4d> compute_average_dev_head_t(std::span<const HeadPosition> head_pos,
                                                                      double sfreq,
                                                                      int first_samp,
                                                                      Eigen::Index n_times,
                                                                      const Annotations* annotations = nullptr);

//=============================================================================================================
/**
 * @brief The limits of annotate_movement(); a limit that is not set is not checked.
 *
 * @snippet ex_dsp_maxwell/main.cpp annotate_movement_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT AnnotateMovementParams
{
    std::optional<double> rotation_velocity_limit;    /**< Head rotation velocity in degrees per s, "BAD_mov_rotat_vel" from it on. */
    std::optional<double> translation_velocity_limit; /**< Head translation velocity in m/s, "BAD_mov_trans_vel" from it on. */
    std::optional<double> mean_distance_limit;        /**< Distance of an HPI coil from its mean position in m, "BAD_mov_dist" above it. */
    bool use_average_dev_head_t = true;               /**< The mean position of the average transform ("average") or of dev_head_t ("info"). */
};

//=============================================================================================================
/**
 * Annotates the head movement as mne.preprocessing.annotate_movement(raw, pos, ...): the stretches between head
 * positions where the head turns or moves faster than the limits, and the head positions where an HPI coil is
 * farther than the limit from its position under the average transform (or dev_head_t).
 *
 * @param[in]  head_pos       The head positions, their times in s of the recording (as in a .pos file).
 * @param[in]  sfreq          The sampling frequency in Hz.
 * @param[in]  first_samp     The first sample of the recording.
 * @param[in]  n_times        The number of samples of the recording.
 * @param[in]  dev_head_t     The device to head transform of the info (used without use_average_dev_head_t).
 * @param[in]  coils          The HPI coil positions in device coordinates in the order of their idents
 *                            (info["hpi_results"][-1]["dig_points"]); needed for mean_distance_limit.
 * @param[in]  params         The limits.
 * @param[in]  annotations    The annotations of the recording, for the average transform.
 * @param[out] displacement   If not null, the distance of every coil from its mean position at every head
 *                            position (n_positions x n_coils); empty without mean_distance_limit.
 *
 * @return The annotations "BAD_mov_rotat_vel", "BAD_mov_trans_vel" and "BAD_mov_dist" sorted by onset (s from the
 *         first sample), or why there are none: fewer than two head positions, no coils for the distance or no
 *         average transform.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Annotations> annotate_movement(std::span<const HeadPosition> head_pos,
                                                         double sfreq,
                                                         int first_samp,
                                                         Eigen::Index n_times,
                                                         const Eigen::Matrix4d& dev_head_t,
                                                         const Eigen::MatrixX3d& coils,
                                                         const AnnotateMovementParams& params,
                                                         const Annotations* annotations = nullptr,
                                                         Eigen::MatrixXd* displacement = nullptr);

} // namespace mne

#endif // DSP_MOVEMENT_COMPENSATION_H
