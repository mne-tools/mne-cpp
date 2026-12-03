//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     inv_cov_matrix.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Legacy MNE-C noise covariance container preserved for cross-toolchain compatibility.
 *
 * @ref mne::InvCovMatrix mirrors the @c mneCovMatrixRec struct of the
 * original MNE C tooling: a dense or diagonal noise covariance kept as a
 * vector plus eigen-decomposition, used internally by routines ported
 * verbatim from @c mne_inverse_operator. New code should prefer
 * @ref mne::Covariance; this class exists so legacy algorithms can be
 * translated without rewriting their algebra.
 */

#ifndef INV_COV_MATRIX_H
#define INV_COV_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>
#include <mne/core/channel_info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <vector>
#include <memory>
#include <span>

/**
 * Channel-type classification constants for the ch_class field in InvCovMatrix.
 */
inline constexpr auto MNE_COV_CH_UNKNOWN = -1; /**< Unknown channel type. */
inline constexpr auto MNE_COV_CH_MEG_MAG = 0;  /**< Axial gradiometer or magnetometer [T]. */
inline constexpr auto MNE_COV_CH_MEG_GRAD = 1; /**< Planar gradiometer [T/m]. */
inline constexpr auto MNE_COV_CH_EEG = 2;      /**< EEG [V]. */

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class FIFFSparseMatrix;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class InvProjOp;
class SSSInfo;

//=============================================================================================================
/**
 * @brief Covariance matrix storage.
 *
 * Stores a noise or source covariance matrix in dense (packed lower-triangle),
 * diagonal, or sparse form together with its eigendecomposition and associated
 * metadata (projection operator, SSS info, channel classification, bad channels).
 *
 * @snippet ex_mne_api/main.cpp mne_cov_matrix_usage
 */
class INVSHARED_EXPORT InvCovMatrix
{
public:
    //=========================================================================================================
    /**
     * Construct a covariance matrix.
     *
     * @param[in] p_kind        Covariance kind (sensor or source).
     * @param[in] p_ncov        Dimension (number of channels).
     * @param[in] p_names       Channel names.
     * @param[in] p_cov         Packed lower-triangle data (may be empty).
     * @param[in] p_cov_diag    Diagonal data (may be empty).
     * @param[in] p_cov_sparse  Sparse covariance data (may be nullptr).
     */
    InvCovMatrix(int p_kind, int p_ncov, const StringList& p_names, const Eigen::VectorXd& p_cov, const Eigen::VectorXd& p_cov_diag, mne::FIFFSparseMatrix* p_cov_sparse);

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~InvCovMatrix();

    //=========================================================================================================
    /**
     * Create a deep copy of this covariance matrix including data,
     * channel classes, bad channel list, projection, and SSS info.
     *
     * @return A newly allocated copy.
     */
    std::unique_ptr<InvCovMatrix> dup() const;

    //=========================================================================================================
    /**
     * Create a dense (full lower-triangle packed) covariance matrix.
     *
     * @param[in] kind   Covariance kind (sensor or source).
     * @param[in] ncov   Dimension (number of channels).
     * @param[in] names  Channel names.
     * @param[in] cov    Packed lower-triangle data (length ncov*(ncov+1)/2). Ownership transferred.
     *
     * @return A new covariance matrix.
     */
    static std::unique_ptr<InvCovMatrix> create_dense(int kind,
                                                      int ncov,
                                                      const StringList& names,
                                                      const Eigen::VectorXd& cov)
    {
        return std::unique_ptr<InvCovMatrix>(new InvCovMatrix(kind, ncov, names, cov, Eigen::VectorXd(), nullptr));
    }

    //=========================================================================================================
    /**
     * Create a diagonal covariance matrix.
     *
     * @param[in] kind      Covariance kind (sensor or source).
     * @param[in] ncov      Dimension (number of channels).
     * @param[in] names     Channel names.
     * @param[in] cov_diag  Diagonal data (ncov elements).
     *
     * @return A new covariance matrix.
     */
    static std::unique_ptr<InvCovMatrix> create_diag(int kind,
                                                     int ncov,
                                                     const StringList& names,
                                                     const Eigen::VectorXd& cov_diag)
    {
        return std::unique_ptr<InvCovMatrix>(new InvCovMatrix(kind, ncov, names, Eigen::VectorXd(), cov_diag, nullptr));
    }

    //=========================================================================================================
    /**
     * Create a sparse covariance matrix.
     *
     * @param[in] kind        Covariance kind (sensor or source).
     * @param[in] ncov        Dimension (number of channels).
     * @param[in] names       Channel names.
     * @param[in] cov_sparse  Sparse covariance data (note: data are floats).
     *
     * @return A new covariance matrix.
     */
    static std::unique_ptr<InvCovMatrix> create_sparse(int kind,
                                                       int ncov,
                                                       const StringList& names,
                                                       mne::FIFFSparseMatrix* cov_sparse)
    {
        return std::unique_ptr<InvCovMatrix>(new InvCovMatrix(kind, ncov, names, Eigen::VectorXd(), Eigen::VectorXd(), cov_sparse));
    }

    //=========================================================================================================
    /**
     * Create a covariance matrix from either dense or diagonal data.
     *
     * @param[in] kind      Covariance kind (sensor or source).
     * @param[in] ncov      Dimension (number of channels).
     * @param[in] names     Channel names.
     * @param[in] cov       Packed lower-triangle data (may be empty).
     * @param[in] cov_diag  Diagonal data (may be empty).
     *
     * @return A new covariance matrix.
     */
    static std::unique_ptr<InvCovMatrix> create(int kind,
                                                int ncov,
                                                const StringList& names,
                                                const Eigen::VectorXd& cov,
                                                const Eigen::VectorXd& cov_diag)
    {
        return std::unique_ptr<InvCovMatrix>(new InvCovMatrix(kind, ncov, names, cov, cov_diag, nullptr));
    }

    //=========================================================================================================
    /**
     * Read a covariance matrix of the specified kind from a FIFF file.
     *
     * @param[in] name  Path to the FIFF file.
     * @param[in] kind  Covariance kind (e.g. FIFFV_MNE_SENSOR_COV).
     *
     * @return The covariance matrix, or nullptr on failure.
     */
    static std::unique_ptr<InvCovMatrix> read(const std::filesystem::path& name, int kind);

    //=========================================================================================================
    /**
     * Check whether this covariance matrix is stored in diagonal form.
     *
     * @return Non-zero if diagonal, zero if full or sparse.
     */
    int is_diag() const;

    //=========================================================================================================
    /**
     * Compute the inverse square-root of eigenvalues (or diagonal elements)
     * for whitening, storing the result in inv_lambda.
     *
     * @return OK on success, FAIL if neither diagonal nor decomposed.
     */
    int add_inv();

    //=========================================================================================================
    /**
     * Condition the covariance matrix by eigendecomposition with per-channel-type
     * scaling, zeroing sub-threshold eigenvalues, and reconstructing.
     *
     * @param[in] rank_threshold  Eigenvalue threshold ratio for rank estimation.
     * @param[in] use_rank        If positive, override the automatic rank estimate.
     *
     * @return The estimated rank, or FAIL on error.
     */
    int condition(float rank_threshold, int use_rank);

    //=========================================================================================================
    /**
     * Perform eigenvalue decomposition of the covariance matrix, zero
     * sub-threshold eigenvalues, classify eigenvectors by channel type,
     * and compute inverse square-roots for whitening.
     *
     * @param[in] p_small   Eigenvalue threshold (negative uses default).
     * @param[in] use_rank  If positive, override automatic rank estimate.
     *
     * @return OK on success, FAIL on error.
     */
    int decompose_eigen_small(float p_small, int use_rank);

    //=========================================================================================================
    /**
     * Convenience wrapper for decompose_eigen_small() with default threshold
     * and no rank override.
     *
     * @return OK on success, FAIL on error.
     */
    int decompose_eigen();

    //=========================================================================================================
    /**
     * Compute the linear index into a symmetric lower-triangular packed
     * storage array for element (j, k).
     *
     * @param[in] j   Row index.
     * @param[in] k   Column index.
     *
     * @return The packed storage index.
     */
    static int lt_packed_index(int j, int k);

    //=========================================================================================================
    /**
     * Assign channel-type classifications (MEG mag, MEG grad, EEG) to channels
     * in this covariance matrix, based on channel information.
     *
     * @param[in] chs    Channel information list.
     * @param[in] nchan  Number of channels in chs.
     *
     * @return OK on success, FAIL if channel information is not available.
     */
    int classify_channels(const std::vector<mne::ChannelInfo>& chs, int nchan);

    //=========================================================================================================
    /**
     * Apply whitening to a data vector using the inverse square-root
     * eigenvalues stored in this covariance matrix.
     *
     * @param[in]  data           Input data vector.
     * @param[out] whitened_data  Whitened output vector (may alias data for in-place).
     * @param[in]  nchan          Number of channels.
     *
     * @return OK on success, FAIL if dimensions are incompatible.
     */
    int whiten_vector(Eigen::Ref<Eigen::VectorXf> data, Eigen::Ref<Eigen::VectorXf> whitened_data, int nchan) const;

    //=========================================================================================================
    /**
     * Regularize different channel types of the covariance matrix by adding
     * a fraction of the average diagonal value for each channel class.
     *
     * @param[in] regs  Regularization fractions for [MEG_MAG, MEG_GRAD, EEG].
     */
    void regularize(const Eigen::Vector3f& regs);

    //=========================================================================================================
    /**
     * Revert a full (lower-triangle packed) covariance matrix to its diagonal
     * elements, discarding off-diagonal data and eigendecomposition.
     */
    void revert_to_diag();

    //=========================================================================================================
    /**
     * Pick designated channels from this covariance matrix, optionally
     * omitting MEG-EEG cross-correlations.
     *
     * @param[in] new_names      Names of channels to pick.
     * @param[in] omit_meg_eeg   If true, zero out MEG-EEG cross entries.
     * @param[in] chs            One channel info per name in @p new_names (for MEG/EEG classification);
     *                           when empty, names starting with "MEG" are MEG channels.
     *
     * @return A new covariance matrix with only the selected channels, or nullptr on error.
     */
    std::unique_ptr<InvCovMatrix> pick_chs_omit(std::span<const std::string> new_names,
                                                bool omit_meg_eeg,
                                                std::span<const mne::ChannelInfo> chs = {}) const;

    int kind;                                                                    /**< Covariance kind: sensor or source. */
    int ncov;                                                                    /**< Dimension (number of channels). */
    int nfree;                                                                   /**< Number of degrees of freedom used in estimation. */
    int nproj;                                                                   /**< Number of dimensions projected out. */
    int nzero;                                                                   /**< Number of zero or small eigenvalues. */
    StringList names;                                                            /**< Channel names (optional). */
    Eigen::VectorXd cov;                                                         /**< Packed lower-triangle covariance data (ncov*(ncov+1)/2 elements). */
    Eigen::VectorXd cov_diag;                                                    /**< Diagonal covariance data (ncov elements). */
    std::unique_ptr<mne::FIFFSparseMatrix> cov_sparse;                           /**< Sparse covariance matrix (note: data are floats). */
    Eigen::VectorXd lambda;                                                      /**< Eigenvalues of the covariance matrix. */
    Eigen::VectorXd inv_lambda;                                                  /**< Inverse square-roots of eigenvalues (for whitening). */
    Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> eigen; /**< Eigenvectors of the covariance matrix (nzero columns removed). */
    std::unique_ptr<InvProjOp> proj;                                             /**< The projection operator active when this matrix was computed. */
    std::unique_ptr<SSSInfo> sss;                                                /**< SSS data from the associated raw data file. */
    Eigen::VectorXi ch_class;                                                    /**< Per-channel type classification for regularization (MEG grad, MEG mag, EEG). */
    StringList bads;                                                             /**< Channel names designated bad during computation. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // INV_COV_MATRIX_H
