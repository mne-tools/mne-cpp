//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     noise_covariance.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Definition of the noise covariance of a dipole fit (MNE-C mne_cov_matrix.c, mne_decompose.c).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "noise_covariance.h"

#include <mne/base/log.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

/**
 * Eigen decomposition of a symmetric matrix scaled by its largest lower-triangle element, as MNE-C's
 * @c mne_decompose_eigen: ascending eigenvalues and the eigenvectors as rows, rounded to single precision.
 */
void decompose_scaled(const MatrixXd& mat, VectorXd& lambda, MatrixXd& vectors)
{
    const auto dim = mat.rows();
    double maxval = mat(0, 0);
    for (Index i = 0; i < dim; ++i)
        for (Index j = 0; j <= i; ++j)
            if (std::fabs(mat(i, j)) > std::fabs(maxval))
                maxval = mat(i, j);

    double scale = 1.0 / maxval;
    MatrixXd scaled(dim, dim);
    for (Index i = 0; i < dim; ++i) {
        for (Index j = 0; j <= i; ++j) {
            const double val = mat(i, j) * scale;
            scaled(i, j) = val;
            scaled(j, i) = val;
        }
    }
    const SelfAdjointEigenSolver<MatrixXd> es(scaled);

    scale = 1.0 / scale;
    lambda = es.eigenvalues() * scale;
    vectors = es.eigenvectors().transpose().cast<float>().cast<double>();
}

/**
 * Rank of a full covariance scaled to unit average variance per channel type; the covariance is
 * rebuilt from the components above the rank (MNE-C @c condition_cov).
 *
 * @return The rank, or -1 if the channels are not classified.
 */
int condition_noise_cov(Covariance& cov, float rank_threshold, int use_rank)
{
    const int ncov = cov.dim;
    if (cov.chClass.size() == 0) {
        mne::Log::critical("Channels not classified. Rank cannot be determined.");
        return -1;
    }
    double magscale = 0.0;
    double gradscale = 0.0;
    double eegscale = 0.0;
    int nmag = 0;
    int ngrad = 0;
    int neeg = 0;
    for (int k = 0; k < ncov; k++) {
        if (cov.chClass[k] == FIFFV_MNE_COV_CH_MEG_MAG) {
            magscale += cov.data(k, k);
            nmag++;
        } else if (cov.chClass[k] == FIFFV_MNE_COV_CH_MEG_GRAD) {
            gradscale += cov.data(k, k);
            ngrad++;
        } else if (cov.chClass[k] == FIFFV_MNE_COV_CH_EEG) {
            eegscale += cov.data(k, k);
            neeg++;
        }
    }
    if (nmag > 0)
        magscale = magscale > 0.0 ? std::sqrt(nmag / magscale) : 0.0;
    if (ngrad > 0)
        gradscale = gradscale > 0.0 ? std::sqrt(ngrad / gradscale) : 0.0;
    if (neeg > 0)
        eegscale = eegscale > 0.0 ? std::sqrt(neeg / eegscale) : 0.0;

    VectorXd scale_vec(ncov);
    for (int k = 0; k < ncov; k++) {
        if (cov.chClass[k] == FIFFV_MNE_COV_CH_MEG_MAG)
            scale_vec[k] = magscale;
        else if (cov.chClass[k] == FIFFV_MNE_COV_CH_MEG_GRAD)
            scale_vec[k] = gradscale;
        else if (cov.chClass[k] == FIFFV_MNE_COV_CH_EEG)
            scale_vec[k] = eegscale;
        else
            scale_vec[k] = 1.0;
    }
    MatrixXd cov_local(ncov, ncov);
    for (int j = 0; j < ncov; j++) {
        for (int k = 0; k <= j; k++) {
            const double val = cov.data(j, k) * scale_vec[j] * scale_vec[k];
            cov_local(j, k) = val;
            cov_local(k, j) = val;
        }
    }
    VectorXd lambda_local;
    MatrixXd local_eigen;
    decompose_scaled(cov_local, lambda_local, local_eigen);

    int nok = 0;
    for (int k = ncov - 1; k >= 0; k--) {
        if (lambda_local[k] >= rank_threshold * lambda_local[ncov - 1])
            nok++;
        else
            break;
    }
    mne::Log::info("\n\tEstimated covariance matrix rank = {} ({:g})\n", nok, lambda_local[ncov - nok] / lambda_local[ncov - 1]);
    if (use_rank > 0 && use_rank < nok) {
        nok = use_rank;
        mne::Log::info("\tUser-selected covariance matrix rank = {} ({:g})\n", nok, lambda_local[ncov - nok] / lambda_local[ncov - 1]);
    }
    for (int j = 0; j < ncov - nok; j++)
        lambda_local[j] = 0.0;
    MatrixXd data1(ncov, ncov);
    for (int j = 0; j < ncov; j++)
        for (int k = 0; k < ncov; k++)
            data1(j, k) = std::sqrt(lambda_local[j]) * local_eigen(j, k);
    const MatrixXd data2 = data1.transpose() * data1;

    for (int k = 0; k < ncov; k++)
        if (scale_vec[k] > 0.0)
            scale_vec[k] = 1.0 / scale_vec[k];
    for (int j = 0; j < ncov; j++) {
        for (int k = 0; k <= j; k++) {
            if (cov.data(j, k) != 0.0) {
                const double val = scale_vec[j] * scale_vec[k] * data2(j, k);
                cov.data(j, k) = val;
                cov.data(k, j) = val;
            }
        }
    }
    return nok;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::optional<Covariance> detail::pick_noise_cov(const Covariance& cov,
                                                 std::span<const std::string> names,
                                                 bool omit_meg_eeg,
                                                 std::span<const ChannelInfo> chs)
{
    const auto new_ncov = static_cast<int>(names.size());
    if (new_ncov == 0) {
        mne::Log::critical("No channels specified for picking in pick_noise_cov");
        return std::nullopt;
    }
    if (cov.names.empty()) {
        mne::Log::critical("No names in covariance matrix. Cannot do picking.");
        return std::nullopt;
    }
    if (!chs.empty() && chs.size() < names.size()) {
        mne::Log::critical("pick_noise_cov got {} channel infos for {} channels", chs.size(), names.size());
        return std::nullopt;
    }
    std::vector<int> pick(names.size(), -1);
    for (int j = 0; j < new_ncov; j++) {
        for (int k = 0; k < std::ssize(cov.names); k++) {
            if (cov.names[k] == names[j]) {
                pick[j] = k;
                break;
            }
        }
        if (pick[j] < 0) {
            mne::Log::warning("All desired channels not found in the covariance matrix (at least missing {}).", names[j]);
            return std::nullopt;
        }
    }
    std::vector<bool> is_meg(names.size(), false);
    for (int j = 0; j < new_ncov; j++)
        is_meg[j] = chs.empty() ? names[j].starts_with("MEG") : chs[j].kind == FIFFV_MEG_CH;

    Covariance res;
    res.kind = cov.kind;
    res.diag = cov.diag;
    res.dim = new_ncov;
    res.names.assign(names.begin(), names.end());
    res.projs = cov.projs;
    res.bads = cov.bads;
    res.nfree = cov.nfree;
    if (cov.diag) {
        res.data.resize(new_ncov, 1);
        for (int j = 0; j < new_ncov; j++)
            res.data(j, 0) = cov.data(pick[j], 0);
    } else {
        res.data.resize(new_ncov, new_ncov);
        for (int j = 0; j < new_ncov; j++) {
            for (int k = 0; k <= j; k++) {
                // The lower triangle, as MNE-C keeps it
                double val = cov.data(std::max(pick[j], pick[k]), std::min(pick[j], pick[k]));
                if (omit_meg_eeg && is_meg[j] != is_meg[k])
                    val = 0.0;
                res.data(j, k) = val;
                res.data(k, j) = val;
            }
        }
    }
    if (cov.chClass.size() > 0) {
        res.chClass.resize(new_ncov);
        for (int k = 0; k < new_ncov; k++)
            res.chClass[k] = cov.chClass[pick[k]];
    }
    return res;
}

//=============================================================================================================

bool detail::classify_noise_channels(Covariance& cov, std::span<const ChannelInfo> chs)
{
    if (chs.empty()) {
        mne::Log::critical("Channel information not available in classify_noise_channels");
        return false;
    }
    cov.chClass.resize(cov.dim);
    for (int k = 0; k < cov.dim; k++) {
        cov.chClass[k] = FIFFV_MNE_COV_CH_UNKNOWN;
        for (const ChannelInfo& ch : chs) {
            if (ch.ch_name == cov.names[k]) {
                if (ch.kind == FIFFV_MEG_CH)
                    cov.chClass[k] = ch.unit == FIFF_UNIT_T ? FIFFV_MNE_COV_CH_MEG_MAG : FIFFV_MNE_COV_CH_MEG_GRAD;
                else if (ch.kind == FIFFV_EEG_CH)
                    cov.chClass[k] = FIFFV_MNE_COV_CH_EEG;
                break;
            }
        }
    }
    return true;
}

//=============================================================================================================

void detail::regularize_noise_cov(Covariance& cov, const Vector3f& regs)
{
    if (cov.diag || cov.data.size() == 0 || cov.chClass.size() == 0)
        return;

    // The averages in single precision, as MNE-C
    std::array<float, 3> sums{};
    std::array<float, 3> nn{};
    for (int j = 0; j < cov.dim; j++) {
        if (cov.chClass[j] >= 0) {
            sums[cov.chClass[j]] = static_cast<float>(sums[cov.chClass[j]] + cov.data(j, j));
            nn[cov.chClass[j]]++;
        }
    }
    mne::Log::info("Average noise-covariance matrix diagonals:");
    for (int j = 0; j < 3; j++) {
        if (nn[j] > 0) {
            sums[j] = sums[j] / nn[j];
            if (j == FIFFV_MNE_COV_CH_MEG_MAG)
                mne::Log::info("\tMagnetometers       : {:<7.2f} fT    reg = {:<6.2f}", 1e15 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            else if (j == FIFFV_MNE_COV_CH_MEG_GRAD)
                mne::Log::info("\tPlanar gradiometers : {:<7.2f} fT/cm reg = {:<6.2f}", 1e13 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            else
                mne::Log::info("\tEEG                 : {:<7.2f} uV    reg = {:<6.2f}", 1e6 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            sums[j] = regs[j] * sums[j];
        }
    }
    for (int j = 0; j < cov.dim; j++)
        if (cov.chClass[j] >= 0)
            cov.data(j, j) += sums[cov.chClass[j]];

    mne::Log::info("Noise-covariance regularized as requested.");
}

//=============================================================================================================

void detail::revert_noise_cov_to_diag(Covariance& cov)
{
    if (cov.diag || cov.data.size() == 0)
        return;
    const VectorXd variances = cov.data.diagonal();
    cov.data = variances;
    cov.diag = true;
    cov.eig.resize(0);
    cov.eigvec.resize(0, 0);
}

//=============================================================================================================

bool detail::project_noise_cov(Covariance& cov, const MatrixXd& proj)
{
    if (proj.rows() != cov.dim || proj.cols() != cov.dim) {
        mne::Log::critical("Incompatible data in project_noise_cov");
        return false;
    }
    const MatrixXd full = cov.diag ? MatrixXd(cov.data.col(0).asDiagonal()) : cov.data;
    const MatrixXd projected = proj * full * proj.transpose();
    if (cov.diag) {
        cov.data = projected.diagonal();
    } else {
        for (int j = 0; j < cov.dim; j++) {
            for (int k = 0; k <= j; k++) {
                cov.data(j, k) = projected(j, k);
                cov.data(k, j) = projected(j, k);
            }
        }
    }
    return true;
}

//=============================================================================================================

bool detail::decompose_noise_cov(Covariance& cov, int use_rank)
{
    constexpr float rank_threshold = 1e-6f;

    if (cov.diag)
        return true;
    if (cov.eig.size() > 0 && cov.eigvec.size() > 0) {
        mne::Log::info("\n\tEigenvalue decomposition had been precomputed.\n");
        return true;
    }
    cov.eig.resize(0);
    cov.eigvec.resize(0, 0);

    const int rank = condition_noise_cov(cov, rank_threshold, use_rank);
    if (rank < 0)
        return false;

    decompose_scaled(cov.data, cov.eig, cov.eigvec);
    const int nzero = cov.dim - rank;
    for (int k = 0; k < nzero; k++)
        cov.eig[k] = 0.0;

    // Which eigenvectors correspond to MEG and which to EEG
    int nmeg = 0;
    int neeg = 0;
    for (int k = nzero; k < cov.dim; k++) {
        float meglike = 0.0f;
        float eeglike = 0.0f;
        for (int p = 0; p < cov.dim; p++) {
            if (cov.chClass[p] == FIFFV_MNE_COV_CH_EEG)
                eeglike += static_cast<float>(std::fabs(cov.eigvec(k, p)));
            else if (cov.chClass[p] == FIFFV_MNE_COV_CH_MEG_MAG || cov.chClass[p] == FIFFV_MNE_COV_CH_MEG_GRAD)
                meglike += static_cast<float>(std::fabs(cov.eigvec(k, p)));
        }
        if (meglike > eeglike)
            nmeg++;
        else
            neeg++;
    }
    mne::Log::info("\t{} MEG and {} EEG-like channels remain in the whitened data\n", nmeg, neeg);
    return true;
}

//=============================================================================================================

MatrixXd detail::noise_whitener(const Covariance& cov)
{
    const VectorXd src = cov.diag ? VectorXd(cov.data.col(0)) : cov.eig;
    if (src.size() == 0 || (!cov.diag && cov.eigvec.rows() != src.size())) {
        mne::Log::critical("Covariance matrix is not diagonal or not decomposed.");
        return {};
    }
    VectorXd inv_lambda(src.size());
    for (Index k = 0; k < src.size(); k++)
        inv_lambda[k] = src[k] <= 0.0 ? 0.0 : 1.0 / std::sqrt(src[k]);
    if (cov.diag)
        return inv_lambda.asDiagonal();
    return inv_lambda.asDiagonal() * cov.eigvec;
}
