//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     dipole_fit_data.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December 2016
 * @brief    Dipole-fit workspace bundling sensor geometry, forward-model function pointers, noise covariance and SSP projection.
 *
 * @ref mne::DipoleFitData replaces the @c dipoleFitDataRec record
 * of MNE-C and aggregates everything that the dipole-fit objective
 * function needs to evaluate a candidate dipole: coordinate transforms,
 * channel selection, MEG coil and EEG electrode definitions, the
 * forward-model function pointers (sphere model and/or BEM), the
 * regularised noise covariance and the SSP projector. The static
 * @c setup_dipole_fit_data factory reads every input from disk and
 * returns a fully-initialised workspace ready to be passed into the
 * fitting loop.
 */

#ifndef INV_DIPOLE_FIT_DATA_H
#define INV_DIPOLE_FIT_DATA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include "dipole_forward.h"
#include <mne/io/fiff/fiff_types.h>
#include <mne/core/covariance.h>
#include <mne/core/projection.h>
#include <mne/fwd/fwd_types.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/compute/forward_compensator.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <ostream>
#include <memory>
#include <optional>

namespace mne
{
class Transform;
}
namespace mne
{
class Evoked;
class FIFFSparseMatrix;
}

constexpr int COLUMN_NORM_NONE = 0; /**< No column normalization requested. */
constexpr int COLUMN_NORM_COMP = 1; /**< Componentwise normalization. */
constexpr int COLUMN_NORM_LOC = 2;  /**< Dipole locationwise normalization. */

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/**
 * @brief Forward field computation functions and client data of one model (sphere, BEM or magnetic dipole);
 *        defined in the implementation.
 */
struct dipoleFitFuncsRec;

/**
 * @brief Pointer alias for dipoleFitFuncsRec, used throughout the dipole fitting module.
 */
using dipoleFitFuncs = dipoleFitFuncsRec*;

/**
 * @brief Workspace of the dipole fitting objective function; defined in the implementation.
 */
struct FitDipUserRec;

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class DipoleGuessGrid;
class ECD;

//=============================================================================================================
/**
 * @brief Dipole fit workspace holding sensor geometry, forward model, noise
 *        covariance, and projection data.
 *
 * DipoleFitData aggregates everything needed to evaluate the dipole
 * fitting objective function: coordinate transforms, channel lists, coil/
 * electrode definitions, forward-model function pointers (sphere or BEM),
 * noise covariance, and SSP projection.  The static factory
 * setup_dipole_fit_data() reads all inputs from disk and returns a
 * fully initialised instance.
 *
 * Refactored from dipoleFitDataRec / fit_types.h (MNE-C).
 *
 * @snippet ex_inv_dipole_fit/main.cpp inv_dipole_fit_data_usage
 */
class INVSHARED_EXPORT DipoleFitData
{
public:
    //=========================================================================================================
    /**
     * Default Constructor
     */
    explicit DipoleFitData();

    //=========================================================================================================
    /**
     * Destructs the Dipole Fit Data
     * Refactored: free_dipole_fit_data (dipole_fit_setup.c)
     */
    virtual ~DipoleFitData();

    //=========================================================================================================
    /**
     * @brief Set up the sphere-model and (optionally) BEM forward functions.
     *
     * Initialises sphere_funcs, bem_funcs, and mag_dipole_funcs, applies
     * CTF compensation if needed, and selects the active forward model.
     *
     * Refactored: setup_forward_model (dipole_fit_setup.c)
     *
     * @param[in,out] d           Dipole fit data to populate.
     * @param[in]     comps       CTF compensation matrices of the measurement info (empty for none).
     * @param[in]     comp_coils  Compensation coil set (may be nullptr).
     *
     * @return OK on success, FAIL on error.
     */
    static int setup_forward_model(DipoleFitData* d, const std::vector<mne::Compensation>& comps, mne::SensorCoilSet* comp_coils);

    //=========================================================================================================
    /**
     * @brief Create an ad-hoc diagonal noise-covariance matrix.
     *
     * Builds a diagonal noise covariance from fixed standard deviations
     * for gradiometers, magnetometers, and EEG channels.
     *
     * Refactored: ad_hoc_noise (dipole_fit_setup.c)
     *
     * @param[in] meg       MEG coil set (used to classify grad vs. mag channels).
     * @param[in] eeg       EEG electrode set.
     * @param[in] grad_std  Standard deviation for planar gradiometers (T/m).
     * @param[in] mag_std   Standard deviation for magnetometers (T).
     * @param[in] eeg_std   Standard deviation for EEG channels (V).
     *
     * @return The diagonal noise covariance.
     */
    static mne::Covariance ad_hoc_noise(mne::SensorCoilSet* meg,
                                        mne::SensorCoilSet* eeg,
                                        float grad_std,
                                        float mag_std,
                                        float eeg_std);

    //=========================================================================================================
    /**
     * @brief Scale the noise-covariance matrix for a given number of averages.
     *
     * Rescales the active covariance and its eigenvalues by nave_old / nave_new
     * and rebuilds the whitener. Both average counts must be positive.
     *
     * Refactored: scale_noise_cov (dipole_fit_setup.c)
     *
     * @param[in,out] f     Dipole fit data whose noise member is scaled.
     * @param[in]     nave  Number of averages in the current data.
     *
     * @return OK on success, FAIL on error.
     */
    static int scale_noise_cov(DipoleFitData* f, int nave);

    //=========================================================================================================
    /**
     * @brief Scale dipole-fit noise covariance for a given number of averages.
     *
     * Scales the active covariance as scale_noise_cov() does, unless the
     * noise levels are fixed, in which case the current weighting is kept.
     *
     * Refactored: scale_dipole_fit_noise_cov (dipole_fit_setup.c)
     *
     * @param[in,out] f     Dipole fit data whose noise member is scaled.
     * @param[in]     nave  Number of averages.
     *
     * @return OK on success, FAIL on error.
     */
    static int scale_dipole_fit_noise_cov(DipoleFitData* f, int nave);

    //=========================================================================================================
    /**
     * @brief Select and weight the noise-covariance for the active channel set.
     *
     * Each call starts from the original single-trial covariance. Omitted
     * channels have their noise standard deviation multiplied by 30.
     * Passing a null @p sels clears any previous weighting. Fixed noise
     * and null @p meas use nave = 1; otherwise nave must be positive.
     * A failed selection leaves the active covariance and whitener intact.
     *
     * Refactored: select_dipole_fit_noise_cov (dipole_fit_setup.c)
     *
     * @param[in,out] f     Dipole fit data whose noise_orig is used to
     *                       build the weighted noise member.
     * @param[in]     meas  The evoked response with its channels (may be nullptr).
     * @param[in]     nave  Number of averages override (< 0 to use meas->nave).
     * @param[in]     sels  Per-channel selection flags, one per channel of @p meas (may be nullptr).
     *
     * @return OK on success, FAIL on error.
     */
    static int select_dipole_fit_noise_cov(DipoleFitData* f,
                                           const mne::Evoked* meas,
                                           int nave,
                                           const int* sels);

    //=========================================================================================================
    /**
     * @brief Master setup: read all inputs and build a ready-to-use fit workspace.
     *
     * Reads coordinate transforms, channel info, BEM/sphere model, noise
     * covariance, SSP projections, and compiles the forward model.
     *
     * Refactored: setup_dipole_fit_data (dipole_fit_setup.c)
     *
     * @param[in] mriname         MRI-to-head transform file.
     * @param[in] measname        Measurement file (provides MEG-to-head transform and channels).
     * @param[in] bemname         BEM model file (empty string to use sphere model only).
     * @param[in] r0              Sphere-model origin in head coordinates (may be nullptr).
     * @param[in] eeg_model       EEG sphere model definition (may be nullptr); the fit data owns it, and frees it when the setup fails.
     * @param[in] accurate_coils  Use accurate coil definitions.
     * @param[in] badname         Bad-channel list file (empty to skip).
     * @param[in] noisename       Noise-covariance file (empty for ad-hoc noise).
     * @param[in] grad_std        Ad-hoc noise std for planar gradiometers (T/m).
     * @param[in] mag_std         Ad-hoc noise std for magnetometers (T).
     * @param[in] eeg_std         Ad-hoc noise std for EEG channels (V).
     * @param[in] mag_reg         Magnetometer noise-covariance regularization factor.
     * @param[in] grad_reg        Gradiometer noise-covariance regularization factor.
     * @param[in] eeg_reg         EEG noise-covariance regularization factor.
     * @param[in] diagnoise       Use only the diagonal of the noise covariance.
     * @param[in] projnames       SSP projection file paths.
     * @param[in] include_meg     Include MEG channels in the fit.
     * @param[in] include_eeg     Include EEG channels in the fit.
     * @param[in] ch_names        The MEG and EEG channels to fit to; empty for all of them (@since 3.0.0).
     *
     * @return Fully initialised fit data, or nullptr on error. Caller takes ownership.
     */
    static DipoleFitData* setup_dipole_fit_data(
        const std::string& mriname,
        const std::string& measname,
        const std::string& bemname,
        Eigen::Vector3f* r0,
        mne::EEGSphereModel* eeg_model,
        int accurate_coils,
        const std::string& badname,
        const std::string& noisename,
        float grad_std,
        float mag_std,
        float eeg_std,
        float mag_reg,
        float grad_reg,
        float eeg_reg,
        int diagnoise,
        const std::vector<std::string>& projnames,
        int include_meg,
        int include_eeg,
        const std::vector<std::string>& ch_names = {});

    //=========================================================================================================
    /**
     * @brief Fit a single dipole to the given data.
     *
     * Refactored: fit_one (fit_dipoles.c)
     *
     * @param[in]     fit        Precomputed fitting data.
     * @param[in]     guess      The initial guesses.
     * @param[in]     time       Time point (s).
     * @param[in,out] B          The field to fit (modified in-place by projection and whitening).
     * @param[in]     verbose    Verbose output flag.
     * @param[out]    res        The fitted dipole.
     *
     * @return true on success, false on fitting failure.
     */
    static bool fit_one(DipoleFitData* fit, DipoleGuessGrid* guess, float time, Eigen::Ref<Eigen::VectorXf> B, int verbose, ECD& res);

    //=========================================================================================================
    /**
     * @brief Compute the forward field for a dipole at the given location.
     *
     * Evaluates the MEG and/or EEG forward model at position @p rd and
     * optionally applies noise whitening.
     *
     * Refactored: compute_dipole_field (fit_dipoles.c)
     *
     * @param[in]     d        Dipole fit workspace.
     * @param[in]     rd       Dipole position in head coordinates (m).
     * @param[in]     whiten   If non-zero, whiten the result using the noise covariance.
     * @param[in,out] fwd      Forward field matrix (nchan x 3), filled on output.
     *
     * @return OK on success, FAIL on error.
     */
    static int compute_dipole_field(DipoleFitData& d, const Eigen::Vector3f& rd, int whiten, Eigen::Ref<Eigen::MatrixXf> fwd);

    //=========================================================================================================
    /**
     * @brief Write the measured and the predicted field of a dipole, channel by channel.
     *
     * A debugging aid: one line per fit channel with its name, the measured value at @p time and
     * the value predicted by the dipole (MEG x 1e15, EEG x 1e6), both after projection.
     *
     * Refactored: print_fields (fit_dipoles.c), which printed only CTF reference gradiometers.
     *
     * @param[in]  rd     Dipole position in head coordinates (m).
     * @param[in]  Q      Dipole moment (A m).
     * @param[in]  time   Time point (s).
     * @param[in]  integ  Integration window (s).
     * @param[in]  fit    Dipole fit workspace.
     * @param[in]  data   The evoked response holding the fit channels (picked by name).
     * @param[out] out    Stream the table is written to.
     *
     * @return true on success, false if the time cannot be picked or the channels do not match.
     */
    static bool print_fields(const Eigen::Vector3f& rd,
                             const Eigen::Vector3f& Q,
                             float time,
                             float integ,
                             DipoleFitData& fit,
                             const mne::Evoked& data,
                             std::ostream& out);

    //=========================================================================================================
    /**
     * @brief Compute the forward solution for a single dipole position.
     *
     * Returns a fully initialised DipoleForward with the forward
     * field, its SVD, and noise-normalised goodness-of-fit limit.  An
     * existing object may be recycled via @p old.
     *
     * Refactored: dipole_forward_one (fit_dipoles.c)
     *
     * @param[in]     d    Dipole fit workspace.
     * @param[in]     rd   Dipole position in head coordinates (m).
     * @param[in]     old  Existing forward to recycle when its size matches (may be nullptr).
     *
     * @return The populated forward object, or nullptr on error.
     */
    static std::unique_ptr<DipoleForward> dipole_forward_one(DipoleFitData* d,
                                                             const Eigen::Vector3f& rd,
                                                             std::unique_ptr<DipoleForward> old);

public:
    std::unique_ptr<mne::Transform> mri_head_t;    /**< MRI <-> head coordinate transformation. */
    std::unique_ptr<mne::Transform> meg_head_t;    /**< MEG <-> head coordinate transformation. */
    int coord_frame;                               /**< Common coordinate frame. */
    std::vector<mne::ChannelInfo> chs;             /**< Channels. */
    int nmeg;                                      /**< How many MEG. */
    int neeg;                                      /**< How many EEG. */
    StringList ch_names;                           /**< List of all channel names. */
    std::unique_ptr<mne::FIFFSparseMatrix> pick;   /**< Matrix to pick data from the full data set which may contain channels we are not interested in (currently unused). */
    std::unique_ptr<mne::SensorCoilSet> meg_coils; /**< MEG coil definitions. */
    std::unique_ptr<mne::SensorCoilSet> eeg_els;   /**< EEG electrode definitions. */
    Eigen::Vector3f r0;                            /**< Sphere model origin. */
    std::string bemname;                           /**< Using a BEM? */

    std::unique_ptr<mne::EEGSphereModel> eeg_model; /**< EEG sphere model definition. */
    std::unique_ptr<mne::ConductorModel> bem_model; /**< BEM model definition. */

    std::unique_ptr<dipoleFitFuncsRec> sphere_funcs;     /**< These are the sphere model forward functions. */
    std::unique_ptr<dipoleFitFuncsRec> bem_funcs;        /**< These are the BEM forward functions. */
    dipoleFitFuncsRec* funcs = nullptr;                  /**< Non-owning alias — points to one of the two above. */
    std::unique_ptr<dipoleFitFuncsRec> mag_dipole_funcs; /**< Functions to fit a magnetic dipole. */

    int fixed_noise;                           /**< Were fixed noise values used rather than a noise-covariance matrix read from a file. */
    std::optional<mne::Covariance> noise_orig; /**< Single-trial covariance before channel selection and averaging. */
    std::optional<mne::Covariance> noise;      /**< Noise covariance over the fit channels: picked, projected, regularised and decomposed. */
    Eigen::MatrixXd whitener;                  /**< Whitener of @ref noise (one row per component, one column per fit channel); since 3.0.0. */
    int nave;                                  /**< How many averages does this correspond to? */
    std::vector<mne::Projection> projs;        /**< The SSP projection items of the fit, all active; since 3.0.0. */
    Eigen::MatrixXd proj;                      /**< The SSP projector over the fit channels, made by Projection::make_projector as the proj of Raw; empty if none. */
    int nproj = 0;                             /**< Number of projection vectors in @ref proj; since 3.0.0. */
    int column_norm;                           /**< What kind of column normalization to apply to the forward solution. */
    int fit_mag_dipoles;                       /**< Fit magnetic dipoles? */
    float fit_tol = 0.0f;                      /**< Final accuracy of the positions, m: fit_one() refines MNE-C's two simplex passes on the full model until the simplex is this small; 0 for the two passes alone. @since 3.0.0 */
    FitDipUserRec* user;                       /**< Non-owning pointer to dipole fit workspace (set during fit_one). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} //NAMESPACE

#endif // INV_DIPOLE_FIT_DATA_H
