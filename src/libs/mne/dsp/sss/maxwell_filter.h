//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     maxwell_filter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     December 2026
 * @brief    Signal-space separation (SSS) and temporal SSS (tSSS) of MEG data, as mne.preprocessing.maxwell_filter.
 *
 * SSS represents the magnetic field measured by the MEG sensors as a series expansion in vector spherical harmonics
 * around an origin inside the head. Maxwell's equations separate the field of sources inside the expansion sphere
 * (the brain) from the field of sources outside it (environmental interference); reconstructing the data from the
 * internal expansion alone suppresses the interference. tSSS additionally projects out the temporal subspace the
 * internal and the residual expansions share in windows of a few seconds, which removes interference from sources
 * close to the sensors.
 *
 * MaxwellFilter follows MNE-Python's implementation (mne/preprocessing/maxwell.py) step by step: the coils of the
 * channels with their "accurate" integration points of coil_def.dat, the real spherical harmonic basis of
 * _sss_basis in the head frame, the information-theoretic regularisation of the internal expansion ("in"), the
 * column-normalised pseudo-inverse with its condition check, the fine calibration (sensor orientations, gradiometer
 * imbalance as point magnetometers, magnetometer calibration), the cross-talk compensation and tSSS with its
 * constant-overlap-add windows. The results equal MNE-Python's maxwell_filter, compute_maxwell_basis and
 * find_bad_channels_maxwell (test_dsp_maxwell_python).
 *
 * References:
 *   Taulu, S. & Kajola, M., "Presentation of electromagnetic multichannel data: The signal space separation
 *   method." J. Appl. Phys. 97, 124905 (2005).
 *   Taulu, S. & Simola, J., "Spatiotemporal signal space separation method for rejecting nearby interference in MEG
 *   measurements." Phys. Med. Biol. 51, 1759-1768 (2006).
 */

#ifndef DSP_MAXWELL_FILTER_H
#define DSP_MAXWELL_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/core/info.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The parameters of mne.preprocessing.maxwell_filter, with its defaults.
 *
 * @snippet ex_dsp_maxwell/main.cpp sss_usage
 */
struct DSPSHARED_EXPORT MaxwellFilterParams
{
    std::optional<Eigen::Vector3d> origin{}; /**< Expansion origin in the head frame (m); none for "auto", the sphere fitted to the head shape. @since 3.0.0 */
    int int_order = 8;                       /**< Order of the internal expansion. @since 3.0.0 */
    int ext_order = 3;                       /**< Order of the external expansion. @since 3.0.0 */
    bool regularize = true;                  /**< Regularise the internal expansion ("in"). @since 3.0.0 */
    std::filesystem::path calibration{};     /**< Fine calibration file (MaxFilter's .dat); empty for none. @since 3.0.0 */
    std::filesystem::path cross_talk{};      /**< Cross-talk compensation file (FIFF); empty for none. @since 3.0.0 */
    std::optional<double> st_duration{};     /**< tSSS window in s; none for SSS. @since 3.0.0 */
    double st_correlation = 0.98;            /**< tSSS: the correlation above which a shared component is projected out. @since 3.0.0 */
    double mag_scale = 100.0;                /**< Scale of the magnetometers relative to the gradiometers (1/m). @since 3.0.0 */
    std::string bad_condition = "error";     /**< A condition number of 1000 or more: "error", "warning" or "ignore". @since 3.0.0 */
    bool ignore_ref = false;                 /**< Leave out the reference channels. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Signal-space separation of MEG data: the basis of a sensor array and its application.
 *
 * @snippet ex_dsp_maxwell/main.cpp sss_usage
 *
 * @snippet ex_dsp_maxwell/main.cpp sss_apply
 */
class DSPSHARED_EXPORT MaxwellFilter
{
public:
    using Params = MaxwellFilterParams; /**< MaxwellFilter::Params. */

    //=========================================================================================================
    /**
     * @brief The SSS decomposition of a sensor array at one head position, as MNE-Python's _get_decomp.
     *
     * The matrices are in SI units (T, T/m): S_decomp maps multipole moments to the good channels, pS_decomp the
     * good channels to the moments.
     *
     * @since 3.0.0
     */
    struct Basis
    {
        std::vector<int> meg_picks;    /**< The MEG channels (indices in the info), bad ones too. */
        std::vector<bool> good_mask;   /**< Of each MEG channel whether it is good (used for the decomposition). */
        Eigen::Vector3d origin{};      /**< The expansion origin in the head frame (m). */
        Eigen::MatrixXd S_decomp;      /**< Good channels x moments kept (internal first). */
        Eigen::MatrixXd S_decomp_full; /**< Every MEG channel x moments kept. */
        Eigen::MatrixXd pS_decomp;     /**< Moments kept x good channels: the pseudo-inverse. */
        Eigen::MatrixXd S_recon;       /**< Every MEG channel x internal moments, of the uncalibrated sensors: the reconstruction. */
        std::vector<int> reg_moments;  /**< The moments kept (internal ones first, then external ones). */
        int n_use_in = 0;              /**< The internal moments kept. */
        double condition = 0.0;        /**< Condition number of the column-normalised S_decomp. */
        Eigen::VectorXd coil_scale;    /**< Scale of each MEG channel (mag_scale for magnetometers, 1 else). */
        Eigen::MatrixXd cross_talk;    /**< Cross-talk compensation of the good channels; empty for none. */
    };

    //=========================================================================================================
    /**
     * Computes the SSS decomposition of the MEG channels of @p info at the head position of info.dev_head_t (or at
     * @p head_position), with the good channels of info.bads; the reconstruction (S_recon) is at info.dev_head_t.
     *
     * @param[in] info            The measurement info: channels with positions, bads, dev_head_t and the digitization.
     * @param[in] params          The parameters.
     * @param[in] head_position   The device to head transform of the decomposition; none for info.dev_head_t.
     *                            (@since 3.0.0)
     *
     * @return The decomposition, or why there is none (no MEG channels, too few good ones, no head shape for the
     *         origin, a bad condition, an unreadable calibration or cross-talk file).
     *
     * @since 3.0.0
     */
    static Expected<Basis> computeBasis(const mne::Info& info, const Params& params = Params(), const std::optional<Eigen::Matrix4d>& head_position = std::nullopt);

    //=========================================================================================================
    /**
     * Applies SSS: every MEG channel (bad ones reconstructed) from the internal expansion of the good channels
     * (after the cross-talk compensation); the other channels pass through.
     *
     * @param[in] data    The data, one row per channel of the info of the basis.
     * @param[in] basis   The decomposition.
     *
     * @return The filtered data.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd apply(const Eigen::MatrixXd& data, const Basis& basis);

    //=========================================================================================================
    /**
     * Applies tSSS: in constant-overlap-add windows of @p st_duration samples (Hann, half overlap), projects out of
     * the good channels the temporal components shared by the internal and the residual expansion with a
     * correlation of at least @p st_correlation, then applies SSS.
     *
     * @param[in] data             The data, one row per channel of the info of the basis.
     * @param[in] basis            The decomposition.
     * @param[in] st_duration      The window in samples.
     * @param[in] st_correlation   The correlation limit.
     *
     * @return The filtered data.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd applyTemporal(const Eigen::MatrixXd& data, const Basis& basis, int st_duration, double st_correlation = 0.98);
};

//=============================================================================================================
/**
 * Fits a sphere to the head shape as mne.bem.fit_sphere_to_headshape(info, dig_kinds="auto"): the extra
 * digitization points (with the EEG points when there are fewer than 4), without those on the nose (z < 0, y > 0),
 * by linear least squares.
 *
 * @param[in]  info            The measurement info with its digitization (head frame) and dev_head_t.
 * @param[out] origin_device   If given, the centre in the device frame (m).
 *
 * @return The radius and the centre in the head frame (m), or why there is none.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::pair<double, Eigen::Vector3d>> fit_sphere_to_headshape(const mne::Info& info, Eigen::Vector3d* origin_device = nullptr);

//=============================================================================================================
/**
 * The SSS basis of mne.preprocessing.compute_maxwell_basis(info, origin, int_order, ext_order, calibration, ...).
 *
 * @param[in] info     The measurement info.
 * @param[in] params   The parameters (cross_talk and the tSSS ones do not enter).
 *
 * @return The decomposition: S_decomp_full, pS_decomp, reg_moments and n_use_in are MNE-Python's (S, pS,
 *         reg_moments, n_use_in).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<MaxwellFilter::Basis> compute_maxwell_basis(const mne::Info& info, const MaxwellFilterParams& params = {});

//=============================================================================================================
/**
 * Maxwell-filters a recording as mne.preprocessing.maxwell_filter(raw, origin, int_order, ext_order, calibration,
 * cross_talk, st_duration, st_correlation, ...): SSS, or tSSS with st_duration, at the head position of the info.
 *
 * @param[in]  info            The measurement info of @p data.
 * @param[in]  data            The recording, one row per channel of @p info.
 * @param[in]  params          The parameters.
 * @param[out] filtered_info   If given, the info of the result: the MEG channels no longer bad, the projectors
 *                             of the MEG channels removed, as MNE-Python.
 *
 * @return The filtered recording, or why it cannot be filtered.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXd> maxwell_filter(const mne::Info& info, const Eigen::MatrixXd& data, const MaxwellFilterParams& params = {},
                                                          mne::Info* filtered_info = nullptr);

} // namespace mne

#endif // DSP_MAXWELL_FILTER_H
