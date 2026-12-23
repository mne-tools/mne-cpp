//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     minimum_norm.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     February 2013
 * @brief    Implementation of the linear minimum-norm solver including the eLORETA weight-iteration loop.
 *
 * Implements @c doInverseSetup (whitener × SSP × whitened-leadfield
 * SVD), the kernel assembly that combines source covariance and noise
 * normalisation for the selected method, the @c calculateInverse
 * fast path (one matmul per input epoch) and the iterative
 * @c computeELoreta loop that updates the source-covariance weights
 * until the per-vertex point-spread is uniform across cortical depth.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "minimum_norm.h"

#include <mne/base/log.h>
#include <mne/inv/source_estimate.h>
#include <mne/core/evoked.h>
#include <mne/core/projection.h>
#include <mne/math/linalg.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Dense>
#include <Eigen/Eigenvalues>
#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <algorithm>
#include <iterator>
#include <memory>
#include <numeric>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

static_assert(!MatrixXd::IsRowMajor);

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MinimumNorm::MinimumNorm(const InverseOperator& p_inverseOperator, float lambda, std::string_view method)
: m_inverseOperator(p_inverseOperator)
, m_beLoreta(false)
, m_iELoretaMaxIter(20)
, m_dELoretaEps(1e-6)
, m_bELoretaForceEqual(false)
, inverseSetup(false)
{
    this->setRegularization(lambda);
    this->setMethod(method);
}

//=============================================================================================================

MinimumNorm::MinimumNorm(const InverseOperator& p_inverseOperator, float lambda, bool dSPM, bool sLORETA)
: m_inverseOperator(p_inverseOperator)
, m_beLoreta(false)
, m_iELoretaMaxIter(20)
, m_dELoretaEps(1e-6)
, m_bELoretaForceEqual(false)
, inverseSetup(false)
{
    this->setRegularization(lambda);
    this->setMethod(dSPM, sLORETA);
}

//=============================================================================================================

SourceEstimate MinimumNorm::calculateInverse(const Evoked& p_fiffEvoked, bool pick_normal)
{
    //
    //   Set up the inverse according to the parameters
    //
    int nave = p_fiffEvoked.nave;

    if (!m_inverseOperator.check_ch_names(p_fiffEvoked.info)) {
        Log::warning("Channel name check failed.");
        return SourceEstimate();
    }

    doInverseSetup(nave, pick_normal);

    //
    //   Pick the correct channels from the data
    //
    Evoked t_fiffEvoked = p_fiffEvoked.pick_channels(inv.noise_cov.names);

    Log::info("Picked {} channels from the data", t_fiffEvoked.info.nchan);

    //Results
    float tmin = p_fiffEvoked.times[0];
    float tstep = 1 / t_fiffEvoked.info.sfreq;

    return calculateInverse(t_fiffEvoked.data, tmin, tstep, pick_normal);
}

//=============================================================================================================

SourceEstimate MinimumNorm::calculateInverse(const MatrixXd& data, float tmin, float tstep, bool pick_normal) const
{
    if (!inverseSetup) {
        Log::warning("MinimumNorm::calculateInverse - Inverse not setup -> call doInverseSetup first!");
        return SourceEstimate();
    }

    if (K.cols() != data.rows()) {
        Log::warning("MinimumNorm::calculateInverse - Dimension mismatch between K.cols() and data.rows() - {} and {}", K.cols(), data.rows());
        return SourceEstimate();
    }

    MatrixXd sol = K * data; //apply imaging kernel

    if (inv.source_ori == FIFFV_MNE_FREE_ORI && pick_normal == false) {
        Log::info("combining the current components...");

        MatrixXd sol1(sol.rows() / 3, sol.cols());
        for (Eigen::Index i = 0; i < sol.cols(); ++i) {
            const auto squared = Linalg::combine_xyz({sol.col(i).data(), static_cast<std::size_t>(sol.rows())});
            sol1.col(i) = Map<const VectorXd>(squared.data_handle(), static_cast<Index>(squared.size())).cwiseSqrt();
        }
        sol = std::move(sol1);
    }

    if (m_bdSPM) {
        Log::info("(dSPM)...");
        sol = inv.noisenorm * sol;
    } else if (m_bsLORETA) {
        Log::info("(sLORETA)...");
        sol = inv.noisenorm * sol;
    }
    Log::info("[done]");

    //Results
    // One volume source space, two hemispheres, or both in a mixed source space
    SourceEstimate stc(sol, inv.src.all_vertices(), tmin, tstep);

    // Record where the left hemisphere ends so the estimate can be written as
    // an MNE-C / MNE-Python compatible -lh.stc / -rh.stc pair.
    if (inv.src.size() == 2) {
        stc.nVerticesLh = static_cast<int>(inv.src[0].vertno.size());
    }

    return stc;
}

//=============================================================================================================

SNREstimate MinimumNorm::estimateSNR(const Evoked& p_fiffEvoked, double snr)
{
    if (!m_inverseOperator.check_ch_names(p_fiffEvoked.info)) {
        Log::warning("Channel name check failed.");
        return SNREstimate();
    }
    doInverseSetup(p_fiffEvoked.nave, false);
    return SNREstimate::compute(inv, p_fiffEvoked.pick_channels(inv.noise_cov.names).data, snr);
}

//=============================================================================================================

void MinimumNorm::doInverseSetup(int nave, bool pick_normal)
{
    //
    //   Set up the inverse according to the parameters
    //
    // eLORETA, like MNE, is not noise-normalised (mne.minimum_norm.prepare_inverse_operator computes no noisenorm for it)
    inv = m_inverseOperator.prepare_inverse_operator(nave, m_fLambda, m_bdSPM, m_bsLORETA);

    // For eLORETA: recompute source covariance weights before assembling kernel
    if (m_beLoreta) {
        computeELoreta();
    }

    Log::info("Computing inverse...");
    inv.assemble_kernel(label, m_sMethod, pick_normal, K, noise_norm, vertno);

    Log::info("K {} x {}", K.rows(), K.cols());

    inverseSetup = true;
}

//=============================================================================================================

const char* MinimumNorm::getName() const
{
    return "Minimum Norm Estimate";
}

//=============================================================================================================

const SourceSpaces& MinimumNorm::getSourceSpace() const
{
    return m_inverseOperator.src;
}

//=============================================================================================================

void MinimumNorm::setMethod(std::string_view method)
{
    if (method == "MNE")
        setMethod(false, false);
    else if (method == "dSPM")
        setMethod(true, false);
    else if (method == "sLORETA")
        setMethod(false, true);
    else if (method == "eLORETA")
        setMethod(false, false, true);
    else {
        Log::warning("Method not recognized!");
        setMethod(true, false);
    }

    Log::info("\tSet minimum norm method to {}.", m_sMethod);
}

//=============================================================================================================

void MinimumNorm::setMethod(bool dSPM, bool sLORETA, bool eLoreta)
{
    int nActive = (dSPM ? 1 : 0) + (sLORETA ? 1 : 0) + (eLoreta ? 1 : 0);
    if (nActive > 1) {
        Log::warning("Only one method can be active at a time! - Activating dSPM");
        dSPM = true;
        sLORETA = false;
        eLoreta = false;
    }

    m_bdSPM = dSPM;
    m_bsLORETA = sLORETA;
    m_beLoreta = eLoreta;

    if (dSPM)
        m_sMethod = "dSPM";
    else if (sLORETA)
        m_sMethod = "sLORETA";
    else if (eLoreta)
        m_sMethod = "eLORETA";
    else
        m_sMethod = "MNE";
}

//=============================================================================================================

void MinimumNorm::setRegularization(float lambda)
{
    m_fLambda = lambda;
}

//=============================================================================================================

void MinimumNorm::setELoretaOptions(int maxIter, double eps, bool forceEqual)
{
    m_iELoretaMaxIter = maxIter;
    m_dELoretaEps = eps;
    m_bELoretaForceEqual = forceEqual;
}

//=============================================================================================================

std::shared_ptr<const ELoretaWeights> MinimumNorm::eLoretaWeights() const
{
    return m_eLoretaWeights;
}

//=============================================================================================================

void MinimumNorm::setELoretaWeights(std::shared_ptr<const ELoretaWeights> weights)
{
    m_eLoretaWeights = std::move(weights);
}

//=============================================================================================================

void MinimumNorm::computeELoreta()
{
    //
    // eLORETA: Iteratively compute optimized source covariance weights R
    // so that lambda2 acts consistently across depth.
    //
    // Reference: Pascual-Marqui (2007), Discrete, 3D distributed, linear imaging
    //            methods of electric neuronal activity.
    // Adapted from MNE-Python: mne.minimum_norm._eloreta._compute_eloreta()
    //

    Log::info("Computing eLORETA source weights...");

    // Reassemble the whitened gain matrix G = eigen_fields^T * diag(sing) * eigen_leads^T,
    // with eigen_fields (n_comp, n_channels) and eigen_leads (n_sources*n_orient, n_comp).
    if (inv.eigen_fields.empty() || inv.eigen_leads.empty()) {
        Log::warning("MinimumNorm::computeELoreta - Inverse operator missing eigen structures!");
        return;
    }

    const MatrixXd& eigenFields = inv.eigen_fields.data;
    const MatrixXd& eigenLeads = inv.eigen_leads.data;
    const VectorXd& sing = inv.sing;

    MatrixXd G = eigenFields.transpose() * sing.asDiagonal() * eigenLeads.transpose();

    const int nChan = static_cast<int>(G.rows());
    const int nSrc = inv.nsource;
    const int nOrient = static_cast<int>(G.cols()) / nSrc;

    if (nOrient != 1 && nOrient != 3) {
        Log::warning("MinimumNorm::computeELoreta - Unexpected n_orient: {}", nOrient);
        return;
    }

    // Divide by sqrt(source_cov) to undo source covariance weighting
    if (inv.source_cov.data.size() > 0) {
        for (int i = 0; i < G.cols(); ++i) {
            double sc = inv.source_cov.data(i, 0);
            if (sc > 0)
                G.col(i) /= std::sqrt(sc);
        }
    }

    // Restore orientation prior
    VectorXd sourceStd = VectorXd::Ones(G.cols());
    if (inv.orient_prior.data.size() > 0) {
        for (int i = 0; i < G.cols() && i < inv.orient_prior.data.rows(); ++i) {
            double op = inv.orient_prior.data(i, 0);
            if (op > 0)
                sourceStd(i) *= std::sqrt(op);
        }
    }
    for (int i = 0; i < G.cols(); ++i) {
        G.col(i) *= sourceStd(i);
    }

    // Rank of the inverse as mne-python compute_rank_inverse: from the noise covariance, not from sing.
    int nNonZero = 0;
    if (!inv.noise_cov.empty() && !inv.noise_cov.diag) {
        for (int i = 0; i < inv.noise_cov.eig.size(); ++i) {
            if (inv.noise_cov.eig(i) > 0)
                ++nNonZero;
        }
    } else if (!inv.noise_cov.empty()) {
        MatrixXd proj;
        nNonZero = inv.noise_cov.dim - Projection::make_projector(inv.projs, inv.noise_cov.names, proj);
    }
    nNonZero = std::min(nNonZero, nChan);

    double lambda2 = static_cast<double>(m_fLambda);

    // Initialize weight matrix R
    // For fixed orientation (or force_equal): R is a diagonal vector (nSrc * nOrient)
    // For free orientation: R is block-diagonal (nSrc x 3 x 3)
    const bool useScalar = (nOrient == 1 || m_bELoretaForceEqual);

    VectorXd R_vec;              // For scalar mode: (nSrc * nOrient)
    std::vector<Matrix3d> R_mat; // For matrix mode: nSrc x (3x3)

    if (useScalar) {
        R_vec = VectorXd::Ones(static_cast<Eigen::Index>(nSrc) * nOrient);
        // Apply prior: R *= sourceStd^2
        for (int i = 0; i < R_vec.size(); ++i) {
            R_vec(i) *= sourceStd(i) * sourceStd(i);
        }
    } else {
        R_mat.resize(nSrc);
        for (int s = 0; s < nSrc; ++s) {
            R_mat[s] = Matrix3d::Identity();
            // Apply prior as outer product
            for (int a = 0; a < 3; ++a) {
                for (int b = 0; b < 3; ++b) {
                    R_mat[s](a, b) *= sourceStd(s * 3 + a) * sourceStd(s * 3 + b);
                }
            }
        }
    }

    // Weights of an earlier setup of this operator, lambda2 and options replace the iteration: it is invariant to the
    // scale the number of averages gives G, which the renormalisation below takes out
    const std::shared_ptr<const ELoretaWeights>& given = m_eLoretaWeights;
    const bool reuse = given && given->lambda2 == m_fLambda && given->max_iter == m_iELoretaMaxIter && given->eps == m_dELoretaEps &&
        given->force_equal == m_bELoretaForceEqual && given->sing.size() == m_inverseOperator.sing.size() &&
        given->sing == m_inverseOperator.sing &&
        (useScalar ? given->diagonal.size() == R_vec.size() : std::ssize(given->blocks) == static_cast<std::ptrdiff_t>(nSrc));
    if (reuse) {
        Log::info("    Reusing the eLORETA weights of an earlier setup of this inverse operator");
        if (useScalar) {
            R_vec = given->diagonal;
        } else {
            R_mat = given->blocks;
        }
    } else {
        Log::info("    Fitting up to {} iterations (n_orient={}, force_equal={})...", m_iELoretaMaxIter, nOrient, m_bELoretaForceEqual ? "true" : "false");
    }

    // G R G^T, normalised: as (G R^{1/2}) (G R^{1/2})^T with a factor of R per source, a symmetric product of half the
    // work of G (R G^T), on all cores
    MatrixXd GB(G.rows(), G.cols());
    auto computeGRGt = [&]() {
        if (useScalar) {
            GB.noalias() = G * R_vec.cwiseMax(0.0).cwiseSqrt().asDiagonal();
        } else {
            for (int s = 0; s < nSrc; ++s) {
                // R_s = B B^T with B = V sqrt(eig): R_s is symmetric positive semi-definite
                const SelfAdjointEigenSolver<Matrix3d> eigR(R_mat[s]);
                const Matrix3d B = eigR.eigenvectors() * eigR.eigenvalues().cwiseMax(0.0).cwiseSqrt().asDiagonal();
                GB.middleCols(s * 3, 3).noalias() = G.middleCols(s * 3, 3) * B;
            }
        }
        auto gram = Linalg::parallel_gram(MatrixView<const double>(GB.data(), GB.rows(), GB.cols()));
        Map<MatrixXd> GRGt(gram.data_handle(), GB.rows(), GB.rows());
        // Normalize so trace(GRGt) / nNonZero = 1
        double trace = GRGt.trace();
        double norm = trace / static_cast<double>(nNonZero);
        if (norm > 1e-30) {
            GRGt /= norm;
            if (useScalar)
                R_vec /= norm;
            else
                for (auto& Rm : R_mat)
                    Rm /= norm;
        }
        return gram;
    };

    auto GRGt = computeGRGt();

    for (int kk = 0; kk < (reuse ? 0 : m_iELoretaMaxIter); ++kk) {
        // 1. Compute inverse of GRGt (stabilized eigendecomposition)
        SelfAdjointEigenSolver<MatrixXd> eig(Map<const MatrixXd>(GRGt.data_handle(), nChan, nChan));
        VectorXd s = eig.eigenvalues().cwiseAbs();
        MatrixXd u = eig.eigenvectors();

        // Keep top nNonZero eigenvalues
        // Sort descending
        std::vector<int> idx(s.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::sort(idx.begin(), idx.end(), [&s](int a, int b) { return s(a) > s(b); });

        MatrixXd uKeep(nChan, nNonZero);
        VectorXd sKeep(nNonZero);
        for (int i = 0; i < nNonZero && i < static_cast<int>(idx.size()); ++i) {
            uKeep.col(i) = u.col(idx[i]);
            sKeep(i) = s(idx[i]);
        }

        // N = u * diag(1/(s + lambda2)) * u^T
        VectorXd sInv(nNonZero);
        for (int i = 0; i < nNonZero; ++i) {
            sInv(i) = (sKeep(i) > 0) ? 1.0 / (sKeep(i) + lambda2) : 0.0;
        }
        MatrixXd N = uKeep * sInv.asDiagonal() * uKeep.transpose();

        // Save old R for convergence check
        VectorXd R_old_vec;
        std::vector<Matrix3d> R_old_mat;
        if (useScalar)
            R_old_vec = R_vec;
        else
            R_old_mat = R_mat;

        // 2. Update R
        const auto product = Linalg::parallel_product(MatrixView<const double>(N.data(), N.rows(), N.cols()),
                                                      MatrixView<const double>(G.data(), G.rows(), G.cols()));
        const Map<const MatrixXd> NG(product.data_handle(), N.rows(), G.cols()); // (nChan, nDipoles)
        if (nOrient == 1) {
            // R_i = 1 / sqrt(sum_j(N * G)_ij * G_ij)
            for (int i = 0; i < nSrc; ++i) {
                double val = (NG.col(i).array() * G.col(i).array()).sum();
                R_vec(i) = (val > 1e-30) ? 1.0 / std::sqrt(val) : 1.0;
            }
        } else if (m_bELoretaForceEqual) {
            // For force_equal: compute M_s = G_s^T N G_s, then average eigenvalues of M_s^{-1/2}; N G for every source
            // in one product on all cores, then 3 x 3 blocks
            for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
                const Matrix3d M = G.middleCols(s_idx * 3, 3).transpose() * NG.middleCols(s_idx * 3, 3);

                // mne-python: R = 1 / mean(sqrt(eig)); an eigenvalue <= 1e-7 * max counts as infinite, giving R = 0.
                SelfAdjointEigenSolver<Matrix3d> eigM(M);
                Vector3d mEig = eigM.eigenvalues();
                const double limit = mEig(2) * 1e-7;
                double meanSqrt = 0;
                bool degenerate = false;
                for (int d = 0; d < 3; ++d) {
                    if (mEig(d) > limit)
                        meanSqrt += std::sqrt(mEig(d));
                    else
                        degenerate = true;
                }
                meanSqrt /= 3.0;
                for (int d = 0; d < 3; ++d) {
                    R_vec(s_idx * 3 + d) = (degenerate || meanSqrt <= 0) ? 0.0 : 1.0 / meanSqrt;
                }
            }
        } else {
            // Free orientation, independent: R_s = sqrtm(G_s^T N G_s)^{-1/2}; N G for every source in one product
            for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
                const Matrix3d M = G.middleCols(s_idx * 3, 3).transpose() * NG.middleCols(s_idx * 3, 3);

                // Symmetric matrix power: M^{-1/2}
                SelfAdjointEigenSolver<Matrix3d> eigM(M);
                Vector3d mEig = eigM.eigenvalues();
                Matrix3d mVec = eigM.eigenvectors();
                Vector3d mPow;
                for (int d = 0; d < 3; ++d) {
                    mPow(d) = (mEig(d) > 1e-7 * mEig(2)) ? std::pow(mEig(d), -0.5) : 0.0; // mne _sym_mat_pow rcond
                }
                R_mat[s_idx] = mVec * mPow.asDiagonal() * mVec.transpose();
            }
        }

        // Reapply prior
        if (useScalar) {
            for (int i = 0; i < R_vec.size(); ++i) {
                R_vec(i) *= sourceStd(i) * sourceStd(i);
            }
        } else {
            for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
                for (int a = 0; a < 3; ++a) {
                    for (int b = 0; b < 3; ++b) {
                        R_mat[s_idx](a, b) *= sourceStd(s_idx * 3 + a) * sourceStd(s_idx * 3 + b);
                    }
                }
            }
        }

        GRGt = computeGRGt();

        // 3. Check convergence
        double deltaNum = 0.0, deltaDen = 0.0;
        if (useScalar) {
            deltaNum = (R_vec - R_old_vec).norm();
            deltaDen = R_old_vec.norm();
        } else {
            for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
                Matrix3d diff = R_mat[s_idx] - R_old_mat[s_idx];
                deltaNum += diff.squaredNorm();
                deltaDen += R_old_mat[s_idx].squaredNorm();
            }
            deltaNum = std::sqrt(deltaNum);
            deltaDen = std::sqrt(deltaDen);
        }
        double delta = (deltaDen > 1e-30) ? deltaNum / deltaDen : 0.0;

        if (delta < m_dELoretaEps) {
            Log::info("    eLORETA converged on iteration {} (delta={:.2e} < eps={:.2e})", kk + 1, delta, m_dELoretaEps);
            break;
        }
        if (kk == m_iELoretaMaxIter - 1) {
            Log::warning("    eLORETA weight fitting did not converge after {} iterations (delta={:.2e})", m_iELoretaMaxIter, delta);
        }
    }

    // The converged weights, for further setups of this operator (normalised against the gain of this one)
    if (!reuse) {
        auto fitted = std::make_shared<ELoretaWeights>();
        fitted->lambda2 = m_fLambda;
        fitted->max_iter = m_iELoretaMaxIter;
        fitted->eps = m_dELoretaEps;
        fitted->force_equal = m_bELoretaForceEqual;
        fitted->sing = m_inverseOperator.sing;
        fitted->diagonal = R_vec;
        fitted->blocks = R_mat;
        m_eLoretaWeights = std::move(fitted);
    }

    // Undo source_std weighting on G and renormalize R against the unbiased gain, as mne-python does
    for (int i = 0; i < G.cols(); ++i) {
        G.col(i) /= sourceStd(i);
    }
    computeGRGt();

    // Compute R^{1/2}
    VectorXd R_sqrt_vec;
    std::vector<Matrix3d> R_sqrt_mat;
    if (useScalar) {
        R_sqrt_vec = R_vec.cwiseSqrt();
    } else {
        R_sqrt_mat.resize(nSrc);
        for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
            SelfAdjointEigenSolver<Matrix3d> eigR(R_mat[s_idx]);
            Vector3d rEig = eigR.eigenvalues();
            Matrix3d rVec = eigR.eigenvectors();
            Vector3d rSqrt;
            for (int d = 0; d < 3; ++d) {
                rSqrt(d) = (rEig(d) > 1e-7 * rEig(2)) ? std::sqrt(rEig(d)) : 0.0;
            }
            R_sqrt_mat[s_idx] = rVec * rSqrt.asDiagonal() * rVec.transpose();
        }
    }

    // Compute weighted gain: A = G * R^{1/2}
    MatrixXd& A = GB;
    if (useScalar) {
        for (int i = 0; i < A.cols(); ++i) {
            A.col(i) = G.col(i) * R_sqrt_vec(i);
        }
    } else {
        for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
            A.middleCols(s_idx * 3, 3).noalias() = G.middleCols(s_idx * 3, 3) * R_sqrt_mat[s_idx];
        }
    }

    // SVD of A = G * R^{1/2}, shape (nChan, nSrc*nOrient)
    // A = U * Σ * V^T  →  U: (nChan, ncomp), V: (nSrc*nOrient, ncomp)
    const auto svd = Linalg::thin_svd(MatrixView<const double>(A.data(), A.rows(), A.cols()));
    const Map<const VectorXd> newSing(svd.singularValues.data_handle(), static_cast<Index>(svd.singularValues.size()));
    const Map<const MatrixXd> newU(svd.U.data_handle(), static_cast<Index>(svd.U.extent(0)), static_cast<Index>(svd.U.extent(1)));
    const Map<const MatrixXd> newV(svd.V.data_handle(), static_cast<Index>(svd.V.extent(0)), static_cast<Index>(svd.V.extent(1)));

    // Build R^{1/2}-weighted eigen_leads: weightedLeads[i,:] = R_sqrt[i] * V[i,:]
    MatrixXd& weightedLeads = inv.eigen_leads.data;
    weightedLeads.resize(newV.rows(), newV.cols());
    if (useScalar) {
        for (int i = 0; i < weightedLeads.rows(); ++i) {
            weightedLeads.row(i) = newV.row(i) * R_sqrt_vec(i);
        }
    } else {
        // For each source s: rows [s*3, s*3+3) = R_sqrt_mat[s] * V[s*3, s*3+3)
        for (int s_idx = 0; s_idx < nSrc; ++s_idx) {
            weightedLeads.middleRows(s_idx * 3, 3).noalias() = R_sqrt_mat[s_idx] * newV.middleRows(s_idx * 3, 3);
        }
    }

    // eigen_fields is stored (ncomp, nChan); weighted eigen leads make assemble_kernel use them directly.
    inv.sing = newSing;
    inv.eigen_fields.data = newU.transpose();
    inv.eigen_fields.nrow = static_cast<int>(newU.cols());
    inv.eigen_fields.ncol = static_cast<int>(newU.rows());
    inv.eigen_leads.ncol = static_cast<int>(weightedLeads.cols());
    inv.eigen_leads_weighted = true;

    // reginv = sing / (sing^2 + lambda2) for the first nNonZero components, zero beyond (mne-python _compute_reginv).
    VectorXd reginv = VectorXd::Zero(newSing.size());
    for (int i = 0; i < std::min<int>(nNonZero, static_cast<int>(newSing.size())); ++i) {
        if (newSing(i) > 0)
            reginv(i) = newSing(i) / (newSing(i) * newSing(i) + lambda2);
    }
    inv.reginv = reginv;

    Log::info("    eLORETA inverse operator updated. [done]");
}
