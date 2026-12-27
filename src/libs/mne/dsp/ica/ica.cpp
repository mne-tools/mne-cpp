//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ica.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of the ICA class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ica.h"
#include "infomax.h"

#include <mne/base/log.h>
#include <mne/base/portable_random.h>
#include <mne/core/constants.h>
#include <mne/core/projection.h>
#include <mne/dsp/artifacts/artifact_detector.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/math/random_state.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <format>
#include <limits>
#include <numbers>
#include <numeric>
#include <random>
#include <set>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC MEMBER DEFINITIONS
//=============================================================================================================

//=============================================================================================================
// PRIVATE HELPERS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * @brief Gram–Schmidt orthogonalise w against the first iComp rows of W.
 */
void gramSchmidt(VectorXd& w, const MatrixXd& W, int iComp)
{
    for (int j = 0; j < iComp; ++j) {
        w -= w.dot(W.row(j)) * W.row(j).transpose();
    }
}

//=============================================================================================================
/** The pseudo-inverse of a square matrix by SVD, as scipy.linalg.pinv. */
MatrixXd pseudo_inverse(const MatrixXd& m)
{
    const JacobiSVD<MatrixXd, ComputeFullU | ComputeFullV> svd(m);
    const VectorXd& s = svd.singularValues();
    const double cutoff = s.size() > 0 ? s(0) * std::numeric_limits<double>::epsilon() * static_cast<double>(std::max(m.rows(), m.cols())) : 0.0;
    VectorXd inverse = VectorXd::Zero(s.size());
    for (Index k = 0; k < s.size(); ++k) {
        if (s(k) > cutoff) {
            inverse(k) = 1.0 / s(k);
        }
    }
    return svd.matrixV() * inverse.asDiagonal() * svd.matrixU().transpose();
}

//=============================================================================================================
/** W (W^T W)^(-1/2) from the left, as scikit-learn's _sym_decorrelation. */
MatrixXd sym_decorrelation(const Eigen::Ref<const MatrixXd>& w)
{
    const SelfAdjointEigenSolver<MatrixXd> eig(w * w.transpose());
    VectorXd s = eig.eigenvalues().cwiseMax(std::numeric_limits<double>::min());
    const MatrixXd& u = eig.eigenvectors();
    return u * s.cwiseSqrt().cwiseInverse().asDiagonal() * u.transpose() * w;
}

//=============================================================================================================
/** Parallel FastICA with logcosh (alpha 1) on whitened data (components x samples), as scikit-learn's _ica_par. */
MatrixXd fastica_parallel(const MatrixXd& x, const Eigen::Ref<const MatrixXd>& wInit, double tol, int maxIter, int& iterations)
{
    MatrixXd w = sym_decorrelation(wInit);
    const double p = static_cast<double>(x.cols());
    iterations = 0;
    for (int ii = 0; ii < maxIter; ++ii) {
        const MatrixXd gwtx = (w * x).array().tanh().matrix();
        const VectorXd gWtx = (1.0 - gwtx.array().square()).rowwise().mean();
        const MatrixXd w1 = sym_decorrelation(gwtx * x.transpose() / p - gWtx.asDiagonal() * w);
        const double lim = ((w1.cwiseProduct(w).rowwise().sum()).cwiseAbs().array() - 1.0).abs().maxCoeff();
        w = w1;
        iterations = ii + 1;
        if (lim < tol) {
            break;
        }
    }
    return w;
}

//=============================================================================================================
/** Pearson's correlation of two equally long rows, as scipy.stats.pearsonr(x, y)[0]. */
double pearson(const RowVectorXd& x, const RowVectorXd& y)
{
    const RowVectorXd xm = x.array() - x.mean();
    const RowVectorXd ym = y.array() - y.mean();
    const double nx = xm.norm();
    const double ny = ym.norm();
    if (nx == 0.0 || ny == 0.0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    return std::clamp((xm / nx).dot(ym / ny), -1.0, 1.0);
}

//=============================================================================================================
/** The outliers of iterated absolute z-scores, as mne.preprocessing.bads._find_outliers(x, threshold, 2, 0). */
std::vector<int> find_outliers(const VectorXd& x, double threshold, int maxIter = 2)
{
    std::vector<bool> mask(static_cast<std::size_t>(x.size()), false);
    for (int it = 0; it < maxIter; ++it) {
        double sum = 0.0;
        int count = 0;
        for (Index k = 0; k < x.size(); ++k) {
            if (!mask[static_cast<std::size_t>(k)]) {
                sum += x(k);
                ++count;
            }
        }
        if (count == 0) {
            break;
        }
        const double mean = sum / count;
        double var = 0.0;
        for (Index k = 0; k < x.size(); ++k) {
            if (!mask[static_cast<std::size_t>(k)]) {
                var += (x(k) - mean) * (x(k) - mean);
            }
        }
        const double sd = std::sqrt(var / count);
        bool localBad = false;
        for (Index k = 0; k < x.size(); ++k) {
            if (!mask[static_cast<std::size_t>(k)] && sd > 0.0 && std::abs((x(k) - mean) / sd) > threshold) {
                mask[static_cast<std::size_t>(k)] = true;
                localBad = true;
            }
        }
        if (!localBad) {
            break;
        }
    }
    std::vector<int> bad;
    for (std::size_t k = 0; k < mask.size(); ++k) {
        if (mask[k]) {
            bad.push_back(static_cast<int>(k));
        }
    }
    return bad;
}

//=============================================================================================================
/** @p indices ordered by descending |score| as numpy's argsort()[::-1] of up to 16 values (ties: the later first). */
std::vector<int> by_descending_score(const std::vector<int>& indices, const std::vector<double>& scores)
{
    std::vector<std::size_t> order(indices.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&scores](std::size_t a, std::size_t b) { return std::abs(scores[a]) < std::abs(scores[b]); });
    std::vector<int> sorted;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        sorted.push_back(indices[*it]);
    }
    return sorted;
}

//=============================================================================================================
/** The phase of the analytic signal of every row normalised to [0, 1], as ctps_._compute_normalized_phase. */
MatrixXd normalized_phase(const MatrixXd& x)
{
    const Index n = x.cols();
    FFT<double> fft;
    VectorXd h = VectorXd::Zero(n);
    h(0) = 1.0;
    if (n % 2 == 0) {
        h(n / 2) = 1.0;
        h.segment(1, n / 2 - 1).setConstant(2.0);
    } else {
        h.segment(1, (n + 1) / 2 - 1).setConstant(2.0);
    }
    MatrixXd phase(x.rows(), n);
    VectorXcd spectrum;
    VectorXcd analytic;
    for (Index r = 0; r < x.rows(); ++r) {
        const VectorXd row = x.row(r).transpose();
        fft.fwd(spectrum, row);
        spectrum = spectrum.cwiseProduct(h.cast<std::complex<double>>());
        fft.inv(analytic, spectrum);
        for (Index t = 0; t < n; ++t) {
            phase(r, t) = (std::arg(analytic(t)) + std::numbers::pi) / (2.0 * std::numbers::pi);
        }
    }
    return phase;
}

//=============================================================================================================
/** The normalised Kuiper probability of every time of the phases (trials x times), as ctps_.kuiper and _prob_kuiper. */
RowVectorXd kuiper_probability(const MatrixXd& phases)
{
    const Index nTrials = phases.rows();
    RowVectorXd pk(phases.cols());
    const double en = std::sqrt(static_cast<double>(nTrials));
    for (Index t = 0; t < phases.cols(); ++t) {
        VectorXd column = phases.col(t);
        std::sort(column.data(), column.data() + column.size());
        double d1 = -std::numeric_limits<double>::infinity();
        double d2 = -std::numeric_limits<double>::infinity();
        for (Index k = 0; k < nTrials; ++k) {
            d1 = std::max(d1, (static_cast<double>(k) + 1.0) / static_cast<double>(nTrials) - column(k));
            d2 = std::max(d2, column(k) - static_cast<double>(k) / static_cast<double>(nTrials));
        }
        const double lambda = (en + 0.155 + 0.24 / en) * (d1 + d2);
        if (lambda < 0.4) {
            pk(t) = 0.0;
            continue;
        }
        // -logsumexp(-2 j^2 l2, b=2 (4 j^2 l2 - 1)) / (2 n_trials), the largest exponent (j = 1) factored out
        const double l2 = lambda * lambda;
        const double aMax = -2.0 * l2;
        double sum = 0.0;
        for (int j = 1; j <= 100; ++j) {
            const double j2 = static_cast<double>(j) * static_cast<double>(j);
            sum += 2.0 * (4.0 * j2 * l2 - 1.0) * std::exp(-2.0 * j2 * l2 - aMax);
        }
        const double value = -(std::log(sum) + aMax) / (2.0 * static_cast<double>(nTrials));
        pk(t) = value > 1.0 ? 1.0 : value;
    }
    return pk;
}

//=============================================================================================================
/** The good channels of a kind. */
std::vector<int> good_channels_of_kind(const Info& info, int kind)
{
    std::vector<int> picks;
    for (int k = 0; k < info.nchan; ++k) {
        if (info.chs[static_cast<std::size_t>(k)].kind == kind && !info.isBad(info.ch_names[static_cast<std::size_t>(k)])) {
            picks.push_back(k);
        }
    }
    return picks;
}

//=============================================================================================================
/** A one-channel Info of a kind, for the event detectors of ArtifactDetector. */
Info single_channel_info(double sfreq, int kind)
{
    Info info;
    info.sfreq = sfreq;
    info.nchan = 1;
    ChannelInfo channel;
    channel.kind = kind;
    channel.ch_name = kind == FIFFV_ECG_CH ? "ECG" : "EOG";
    info.chs = {channel};
    info.ch_names = {channel.ch_name};
    return info;
}

//=============================================================================================================
/** The ECG of a recording, as find_ecg_events: the channel named or the first good ECG channel, else the mean of the good magnetometers (gradiometers). */
std::optional<RowVectorXd> ecg_signal(const Info& info, const MatrixXd& data, const std::string& name, std::string& label)
{
    if (!name.empty()) {
        const int idx = info.channelIndex(name);
        if (idx < 0) {
            return std::nullopt;
        }
        label = name;
        return RowVectorXd(data.row(idx));
    }
    const std::vector<int> ecg = good_channels_of_kind(info, FIFFV_ECG_CH);
    if (!ecg.empty()) {
        label = info.ch_names[static_cast<std::size_t>(ecg.front())];
        return RowVectorXd(data.row(ecg.front()));
    }
    std::vector<int> mags;
    std::vector<int> grads;
    for (const int k : good_channels_of_kind(info, FIFFV_MEG_CH)) {
        (info.chs[static_cast<std::size_t>(k)].unit == FIFF_UNIT_T ? mags : grads).push_back(k);
    }
    const std::vector<int>& meg = mags.empty() ? grads : mags;
    if (meg.empty()) {
        return std::nullopt;
    }
    label = "ECG-MAG";
    RowVectorXd mean = RowVectorXd::Zero(data.cols());
    for (const int k : meg) {
        mean += data.row(k);
    }
    return RowVectorXd(mean / static_cast<double>(meg.size()));
}

} // anonymous namespace

//=============================================================================================================
// MEMBER DEFINITIONS
//=============================================================================================================

ICA ICA::run(const MatrixXd& matData,
             int nComponents,
             int maxIter,
             double tol,
             int randomSeed)
{
    const int nCh = static_cast<int>(matData.rows());
    const int nSamples = static_cast<int>(matData.cols());

    if (nComponents <= 0 || nComponents > nCh) {
        nComponents = nCh;
    }

    //----------------------------------------------------------------------------------------------------------
    // 1. Center: subtract per-channel mean
    //----------------------------------------------------------------------------------------------------------
    ICA result;
    result.vecMean = matData.rowwise().mean();
    MatrixXd matCentered = matData.colwise() - result.vecMean;

    //----------------------------------------------------------------------------------------------------------
    // 2. Whiten
    //----------------------------------------------------------------------------------------------------------
    MatrixXd matWhitening, matDewhitening;
    MatrixXd matWhite = whiten(matCentered, nComponents, matWhitening, matDewhitening);

    //----------------------------------------------------------------------------------------------------------
    // 3. FastICA — deflationary approach with logcosh (tanh) nonlinearity
    //
    //    For each component i, iterate:
    //      g   = tanh(W[i]^T * X_white)                    [1 x nSamples]
    //      g'  = 1 - g^2                                    [1 x nSamples]
    //      w_new = (1/n) * X_white * g^T - mean(g') * w_i
    //      Gram-Schmidt orthogonalise against already-found rows
    //      Normalise
    //      Convergence: |w_new · w_old| ≥ 1 - tol
    //----------------------------------------------------------------------------------------------------------
    std::mt19937 rng(static_cast<unsigned>(randomSeed));

    MatrixXd W_ica(nComponents, nComponents); // unmixing in whitened space
    result.bConverged = true;

    for (int i = 0; i < nComponents; ++i) {
        // Random unit-vector initialisation
        VectorXd w(nComponents);
        for (int k = 0; k < nComponents; ++k) {
            w(k) = random_normal(rng);
        }
        w.normalize();

        bool compConverged = false;
        for (int iter = 0; iter < maxIter; ++iter) {
            // g = tanh(w^T * X_white)  →  row vector (1 x nSamples)
            RowVectorXd u = w.transpose() * matWhite;
            RowVectorXd g = u.array().tanh();
            RowVectorXd gPrime = 1.0 - g.array().square(); // derivative of tanh

            // Newton update
            VectorXd wNew = (matWhite * g.transpose()) / nSamples - gPrime.mean() * w;

            // Deflation: orthogonalise against already-converged components
            gramSchmidt(wNew, W_ica, i);

            // Normalise
            double norm = wNew.norm();
            if (norm < 1e-12) {
                // Degenerate — reinitialise randomly and restart this component
                for (int k = 0; k < nComponents; ++k) {
                    w(k) = random_normal(rng);
                }
                w.normalize();
                continue;
            }
            wNew /= norm;

            // Convergence check: |w_new · w_old| should approach 1
            double delta = std::abs(wNew.dot(w)) - 1.0;
            w = wNew;

            if (std::abs(delta) < tol) {
                compConverged = true;
                break;
            }
        }

        if (!compConverged) {
            result.bConverged = false;
            Log::warning("ICA::run: component {} did not converge within {} iterations.", i, maxIter);
        }

        W_ica.row(i) = w.transpose();
    }

    //----------------------------------------------------------------------------------------------------------
    // 4. Compose full (sensor-space) unmixing and mixing matrices
    //
    //    W_full = W_ica * W_whitening      (n_comp x n_ch)
    //    A_full = W_dewhitening * W_ica^T  (n_ch x n_comp)  — exact inverse when n_comp == n_ch,
    //                                                          pseudo-inverse otherwise
    //----------------------------------------------------------------------------------------------------------
    result.matUnmixing = W_ica * matWhitening;             // n_comp x n_ch
    result.matMixing = matDewhitening * W_ica.transpose(); // n_ch   x n_comp

    //----------------------------------------------------------------------------------------------------------
    // 5. Compute source time series
    //----------------------------------------------------------------------------------------------------------
    result.matSources = result.matUnmixing * matCentered; // n_comp x n_samples

    return result;
}

//=============================================================================================================

MatrixXd ICA::applyUnmixing(const MatrixXd& matData) const
{
    // Centre using the training mean, then project
    MatrixXd matCentered = matData.colwise() - vecMean;
    return matUnmixing * matCentered;
}

//=============================================================================================================

MatrixXd ICA::excludeComponents(const MatrixXd& matData,
                                const std::vector<int>& excludedComponents) const
{
    if (excludedComponents.empty()) {
        return matData;
    }

    // Subtract only the contribution of excluded components from the original data:
    //   artifact = A[:, excluded] * W[excluded, :] * (data - mean)
    //   cleaned  = data - artifact
    //
    // This preserves the full-rank original signal and removes only the estimated
    // artifact, matching the approach used by MNE-Python's ica.apply().

    MatrixXd matCentered = matData.colwise() - vecMean;

    // Build partial mixing and partial sources for only the excluded components
    const int nExcl = static_cast<int>(excludedComponents.size());
    const int nCh = static_cast<int>(matMixing.rows());
    const int nSamps = static_cast<int>(matCentered.cols());

    MatrixXd partialMixing(nCh, nExcl);
    MatrixXd partialSources(nExcl, nSamps);

    for (int i = 0; i < nExcl; ++i) {
        int idx = excludedComponents[i];
        if (idx >= 0 && idx < static_cast<int>(matUnmixing.rows())) {
            partialMixing.col(i) = matMixing.col(idx);
            partialSources.row(i) = matUnmixing.row(idx) * matCentered;
        } else {
            partialMixing.col(i).setZero();
            partialSources.row(i).setZero();
        }
    }

    return matData - partialMixing * partialSources;
}

//=============================================================================================================

MatrixXd ICA::whiten(const MatrixXd& matCentered,
                     int nComponents,
                     MatrixXd& matWhitening,
                     MatrixXd& matDewhitening)
{
    const int nSamples = static_cast<int>(matCentered.cols());

    // Sample covariance (unscaled)
    MatrixXd cov = matCentered * matCentered.transpose() / static_cast<double>(nSamples);

    // Eigendecomposition — SelfAdjointEigenSolver returns eigenvalues in ascending order
    SelfAdjointEigenSolver<MatrixXd> eig(cov);

    // Take the nComponents largest eigenvalues/vectors (rightmost columns)
    VectorXd eigenvalues = eig.eigenvalues().tail(nComponents).cwiseMax(1e-12);
    MatrixXd eigenvectors = eig.eigenvectors().rightCols(nComponents); // n_ch x n_comp

    // Whitening  : W_w = D^{-1/2} * V^T   (n_comp x n_ch)
    // Dewhitening: W_d = V * D^{1/2}       (n_ch   x n_comp)
    VectorXd sqrtEig = eigenvalues.cwiseSqrt();
    VectorXd invSqrtEig = sqrtEig.cwiseInverse();

    matWhitening = invSqrtEig.asDiagonal() * eigenvectors.transpose();
    matDewhitening = eigenvectors * sqrtEig.asDiagonal();

    return matWhitening * matCentered;
}

//=============================================================================================================

Expected<ICA> ICA::fit(const Info& raw_info, const MatrixXd& data, const ICAParameters& parameters, const std::vector<int>& picks)
{
    // Adapted from mne.preprocessing.ICA.fit, _fit_raw, _compute_pre_whitener and _fit (MNE-Python, BSD-3-Clause)
    if (data.rows() != raw_info.nchan || data.cols() < 2) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.fit: {} rows of data for {} channels", data.rows(), raw_info.nchan)));
    }
    if (parameters.method != "fastica" && parameters.method != "infomax") {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.fit: unknown method '{}' (fastica or infomax)", parameters.method)));
    }
    std::vector<int> use = picks;
    if (use.empty()) {
        for (const Index k : raw_info.pick_data_channels(raw_info.bads)) {
            if (raw_info.channel_type(static_cast<std::int32_t>(k)) != "ref_meg") {
                use.push_back(static_cast<int>(k));
            }
        }
    }
    if (use.size() < 2) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "ICA.fit: fewer than two channels to fit"));
    }
    if (parameters.n_components > static_cast<int>(use.size()) || parameters.n_components == 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.fit: n_components {} for {} channels", parameters.n_components, use.size())));
    }
    RowVectorXi sel(static_cast<Index>(use.size()));
    MatrixXd picked(sel.size(), data.cols());
    std::set<int> selected;
    for (Index k = 0; k < sel.size(); ++k) {
        sel(k) = use[static_cast<std::size_t>(k)];
        if (sel(k) < 0 || sel(k) >= data.rows() || !selected.insert(sel(k)).second) {
            return fail(ErrorCode::InvalidArgument, "ICA.fit: invalid or repeated channel index {}", sel(k));
        }
        picked.row(k) = data.row(sel(k));
    }
    if (!picked.allFinite()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "ICA.fit: the data contain non-finite values"));
    }

    ICA ica;
    ica.method = parameters.method;
    ica.info = raw_info.pick_info(sel);
    ica.info.comps.clear();
    ica.n_samples = static_cast<int>(data.cols());

    // The pre-whitener: the standard deviation of each channel type after the active projectors
    MatrixXd projector;
    std::vector<Projection> active;
    for (const Projection& proj : ica.info.projs) {
        if (proj.active) {
            active.push_back(proj);
        }
    }
    if (!active.empty() && Projection::make_projector(active, ica.info.ch_names, projector) > 0) {
        picked = projector * picked;
    }
    ica.pre_whitener = VectorXd::Ones(sel.size());
    for (const auto& [type, members] : ica.info.channel_indices_by_type()) {
        if (members.empty()) {
            continue;
        }
        double sum = 0.0;
        for (const int k : members) {
            sum += picked.row(k).sum();
        }
        const double count = static_cast<double>(members.size()) * static_cast<double>(picked.cols());
        const double mean = sum / count;
        double var = 0.0;
        for (const int k : members) {
            var += (picked.row(k).array() - mean).square().sum();
        }
        const double sd = std::sqrt(var / count);
        if (!(sd > 0.0) || !std::isfinite(sd)) {
            return fail(ErrorCode::InvalidArgument, "ICA.fit: cannot whiten {} channels with standard deviation {}", type, sd);
        }
        for (const int k : members) {
            ica.pre_whitener(k) = sd;
        }
    }
    const MatrixXd whitened = picked.array().colwise() / ica.pre_whitener.array();

    // PCA of the samples (rows) with the signs of scikit-learn's svd_flip of U
    const Index nCh = whitened.rows();
    const Index nTimes = whitened.cols();
    ica.pca_mean = whitened.rowwise().mean();
    const MatrixXd centred = (whitened.colwise() - ica.pca_mean).transpose();
    const BDCSVD<MatrixXd, ComputeThinV> svd(centred);
    const VectorXd singular = svd.singularValues();
    MatrixXd v = svd.matrixV();
    const Index nPca = std::min(nCh, nTimes);
    for (Index j = 0; j < nPca; ++j) {
        const VectorXd u = centred * v.col(j);
        Index at = 0;
        u.cwiseAbs().maxCoeff(&at);
        if (u(at) < 0.0) {
            v.col(j) = -v.col(j);
        }
    }
    ica.pca_components = v.leftCols(nPca).transpose();
    ica.pca_explained_variance = singular.head(nPca).array().square() / static_cast<double>(nTimes - 1);

    const VectorXd& ev = ica.pca_explained_variance;
    const double total = ev.sum();
    if (!(total > 0.0) || !std::isfinite(total)) {
        return fail(ErrorCode::InvalidArgument, "ICA.fit: no usable variance after centering");
    }
    const auto by_variance = [&ev, total](double fraction) {
        double cumulative = 0.0;
        Index count = 0;
        for (Index k = 0; k < ev.size(); ++k) {
            cumulative += ev(k);
            if (cumulative / total <= fraction) {
                ++count;
            }
        }
        return static_cast<int>(std::min<Index>(count + 1, ev.size()));
    };
    if (parameters.n_components > 0) {
        ica.n_components = parameters.n_components;
    } else if (parameters.variance > 0.0 && parameters.variance < 1.0) {
        ica.n_components = by_variance(parameters.variance);
        if (ica.n_components == 1) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, "ICA.fit: one PCA component explains the variance asked for"));
        }
    } else {
        ica.n_components = std::min(static_cast<int>(nPca), by_variance(0.999999));
    }
    const Index n = ica.n_components;
    // Use the numerical rank of the centred samples (numpy.linalg.matrix_rank), before dividing by singular values.
    const double cutoff = singular(0) * static_cast<double>(std::max(nTimes, nCh)) * std::numeric_limits<double>::epsilon();
    const Index rank = (singular.array() > cutoff).count();
    if (n > rank) {
        return fail(ErrorCode::InvalidArgument, "ICA.fit: cannot whiten {} components from data of rank {}", n, rank);
    }
    const MatrixXd sources0 = (ica.pca_components.topRows(n) * centred.transpose()).array().colwise() / singular.head(n).array();
    const MatrixXd pcaData = sources0 * std::sqrt(static_cast<double>(nTimes - 1));

    // One numpy.random.RandomState(random_state) for the method, as check_random_state in ICA._fit
    const std::uint32_t seed = parameters.random_state ? *parameters.random_state : static_cast<std::uint32_t>(std::random_device{}());
    MatrixXd unmixing;
    if (parameters.method == "fastica") {
        const int maxIter = parameters.max_iter > 0 ? parameters.max_iter : 1000;
        RandomState rng(seed);
        const auto wInit = rng.normal(static_cast<std::size_t>(n), static_cast<std::size_t>(n));
        static_assert(!MatrixXd::IsRowMajor);
        unmixing = fastica_parallel(pcaData, Map<const MatrixXd>(wInit.data_handle(), n, n), parameters.tol, maxIter, ica.n_iter);
        ica.bConverged = ica.n_iter < maxIter;
    } else {
        InfomaxParameters infomaxParameters;
        infomaxParameters.extended = parameters.extended;
        infomaxParameters.max_iter = parameters.max_iter > 0 ? parameters.max_iter : 500;
        infomaxParameters.random_state = seed;
        Expected<MatrixXd> fitted = infomax(pcaData.transpose(), infomaxParameters, &ica.n_iter);
        if (!fitted) {
            return std::unexpected(fitted.error());
        }
        unmixing = std::move(*fitted);
        ica.bConverged = ica.n_iter < infomaxParameters.max_iter;
    }
    const VectorXd norms = ica.pca_explained_variance.head(n).cwiseSqrt();
    ica.unmixing_matrix = unmixing.array().rowwise() / norms.transpose().array();
    ica.mixing_matrix = pseudo_inverse(ica.unmixing_matrix);

    // Sorted by explained variance (mne.preprocessing.ica._ica_explained_variance, _sort_components)
    const MatrixXd fitSources = ica.unmixing_matrix * ica.pca_components.topRows(n) * centred.transpose();
    const VectorXd var = ica.mixing_matrix.colwise().squaredNorm().transpose().cwiseProduct(fitSources.rowwise().squaredNorm()) /
        (static_cast<double>(n) * static_cast<double>(nTimes) - 1.0);
    std::vector<Index> order(static_cast<std::size_t>(n));
    std::iota(order.begin(), order.end(), Index(0));
    std::ranges::stable_sort(order, [&var](Index a, Index b) { return var(a) < var(b); });
    std::ranges::reverse(order);
    MatrixXd sortedMixing(n, n);
    MatrixXd sortedUnmixing(n, n);
    for (Index k = 0; k < n; ++k) {
        sortedMixing.col(k) = ica.mixing_matrix.col(order[static_cast<std::size_t>(k)]);
        sortedUnmixing.row(k) = ica.unmixing_matrix.row(order[static_cast<std::size_t>(k)]);
    }
    ica.mixing_matrix = sortedMixing;
    ica.unmixing_matrix = sortedUnmixing;

    // The sensor-space view of the result
    ica.matUnmixing = ica.unmixing_matrix * ica.pca_components.topRows(n) * ica.pre_whitener.cwiseInverse().asDiagonal();
    ica.matMixing = ica.pre_whitener.asDiagonal() * ica.pca_components.topRows(n).transpose() * ica.mixing_matrix;
    ica.vecMean = ica.pca_mean.cwiseProduct(ica.pre_whitener);
    ica.matSources = ica.unmixing_matrix * ica.pca_components.topRows(n) * centred.transpose();
    ica.nIterations = ica.n_iter;
    return ica;
}

//=============================================================================================================

Expected<MatrixXd> ICA::fitted_data(const Info& raw_info, const MatrixXd& data) const
{
    if (info.ch_names.empty() || pca_components.rows() == 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "ICA: not fitted (ICA::fit)"));
    }
    if (data.rows() != raw_info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA: {} rows of data for {} channels", data.rows(), raw_info.nchan)));
    }
    MatrixXd fitted(static_cast<Index>(info.ch_names.size()), data.cols());
    for (std::size_t k = 0; k < info.ch_names.size(); ++k) {
        const int row = raw_info.channelIndex(info.ch_names[k]);
        if (row < 0) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("ICA: the data have no channel {} the ICA was fitted to", info.ch_names[k])));
        }
        fitted.row(static_cast<Index>(k)) = data.row(row);
    }
    // ICA._pre_whiten: the active projectors, then the scale of each channel
    std::vector<Projection> active;
    for (const Projection& proj : info.projs) {
        if (proj.active) {
            active.push_back(proj);
        }
    }
    MatrixXd projector;
    if (!active.empty() && Projection::make_projector(active, info.ch_names, projector) > 0) {
        fitted = projector * fitted;
    }
    return MatrixXd(fitted.array().colwise() / pre_whitener.array());
}

//=============================================================================================================

MatrixXd ICA::transform(const MatrixXd& fittedData) const
{
    return unmixing_matrix * (pca_components.topRows(n_components) * (fittedData.colwise() - pca_mean));
}

//=============================================================================================================

MatrixXd ICA::pick_sources(const MatrixXd& fittedData, const std::vector<int>& keep, int n_pca_components) const
{
    // Adapted from mne.preprocessing.ICA._pick_sources (MNE-Python, BSD-3-Clause)
    const Index nPca = n_pca_components;
    const Index n = n_components;
    const MatrixXd pcs = pca_components.topRows(nPca);
    MatrixXd unmixingFull = MatrixXd::Identity(nPca, nPca);
    unmixingFull.topLeftCorner(n, n) = unmixing_matrix;
    unmixingFull = unmixingFull * pcs;
    MatrixXd mixingFull = MatrixXd::Identity(nPca, nPca);
    mixingFull.topLeftCorner(n, n) = mixing_matrix;
    mixingFull = pcs.transpose() * mixingFull;
    std::vector<Index> selected;
    for (const int k : keep) {
        selected.push_back(k);
    }
    for (Index k = n; k < nPca; ++k) {
        selected.push_back(k);
    }
    MatrixXd mixingKept(mixingFull.rows(), static_cast<Index>(selected.size()));
    MatrixXd unmixingKept(static_cast<Index>(selected.size()), unmixingFull.cols());
    for (std::size_t k = 0; k < selected.size(); ++k) {
        mixingKept.col(static_cast<Index>(k)) = mixingFull.col(selected[k]);
        unmixingKept.row(static_cast<Index>(k)) = unmixingFull.row(selected[k]);
    }
    MatrixXd out = (mixingKept * unmixingKept) * (fittedData.colwise() - pca_mean);
    out.colwise() += pca_mean;
    return out.array().colwise() * pre_whitener.array();
}

//=============================================================================================================

Expected<MatrixXd> ICA::get_sources(const Info& raw_info, const MatrixXd& data) const
{
    Expected<MatrixXd> fitted = fitted_data(raw_info, data);
    if (!fitted) {
        return std::unexpected(fitted.error());
    }
    return transform(*fitted);
}

//=============================================================================================================

Expected<MatrixXd> ICA::apply(const Info& raw_info, const MatrixXd& data, const std::optional<std::vector<int>>& removed, const std::vector<int>& kept) const
{
    Expected<MatrixXd> fitted = fitted_data(raw_info, data);
    if (!fitted) {
        return std::unexpected(fitted.error());
    }
    // np.unique(include), else np.setdiff1d(arange(n_components_), exclude)
    std::set<int> keep;
    if (!kept.empty()) {
        for (const int k : kept) {
            if (k < 0 || k >= n_components) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.apply: no component {}", k)));
            }
            keep.insert(k);
        }
    } else {
        for (int k = 0; k < n_components; ++k) {
            keep.insert(k);
        }
        for (const int k : removed.value_or(exclude)) {
            keep.erase(k);
        }
    }
    const MatrixXd cleaned = pick_sources(*fitted, std::vector<int>(keep.begin(), keep.end()), static_cast<int>(pca_components.rows()));
    MatrixXd out = data;
    for (std::size_t k = 0; k < info.ch_names.size(); ++k) {
        out.row(raw_info.channelIndex(info.ch_names[k])) = cleaned.row(static_cast<Index>(k));
    }
    return out;
}

//=============================================================================================================

MatrixXd ICA::get_components() const
{
    return (mixing_matrix.leftCols(n_components).transpose() * pca_components.topRows(n_components)).transpose();
}

//=============================================================================================================

std::vector<std::string> ICA::get_channel_types() const
{
    std::vector<std::string> types;
    for (int k = 0; k < static_cast<int>(info.chs.size()); ++k) {
        types.push_back(info.channel_type(k));
    }
    return types;
}

//=============================================================================================================

Expected<std::map<std::string, double>> ICA::get_explained_variance_ratio(const Info& raw_info, const MatrixXd& data, const std::vector<int>& components,
                                                                          const std::vector<std::string>& ch_types) const
{
    // Adapted from mne.preprocessing.ICA.get_explained_variance_ratio (MNE-Python, BSD-3-Clause)
    Expected<MatrixXd> fitted = fitted_data(raw_info, data);
    if (!fitted) {
        return std::unexpected(fitted.error());
    }
    std::vector<std::string> types = ch_types;
    if (types.empty()) {
        for (int k = 0; k < raw_info.nchan; ++k) {
            const std::string type = raw_info.channel_type(k);
            if ((type == "mag" || type == "grad" || type == "eeg") && std::ranges::find(types, type) == types.end()) {
                types.push_back(type);
            }
        }
    }
    std::set<int> keep;
    for (const int k : components) {
        if (k < 0 || k >= n_components) {
            return fail(ErrorCode::InvalidArgument, "ICA.get_explained_variance_ratio: no component {}", k);
        }
        keep.insert(k);
    }
    if (components.empty()) {
        for (int k = 0; k < n_components; ++k) {
            keep.insert(k);
        }
    }
    // apply(include=components, exclude=[], n_pca_components=0): the ICA components only
    const MatrixXd recon = pick_sources(*fitted, std::vector<int>(keep.begin(), keep.end()), n_components);
    MatrixXd reconstructed = data;
    for (std::size_t k = 0; k < info.ch_names.size(); ++k) {
        reconstructed.row(raw_info.channelIndex(info.ch_names[k])) = recon.row(static_cast<Index>(k));
    }
    std::map<std::string, double> ratios;
    for (const std::string& type : types) {
        if (type != "mag" && type != "grad" && type != "eeg") {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.get_explained_variance_ratio: channel type '{}' (mag, grad or eeg)", type)));
        }
        std::vector<int> rowsOfType;
        for (int k = 0; k < raw_info.nchan; ++k) {
            if (raw_info.channel_type(k) == type) {
                rowsOfType.push_back(k);
            }
        }
        if (rowsOfType.empty()) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("ICA.get_explained_variance_ratio: no {} channel", type)));
        }
        MatrixXd orig(static_cast<Index>(rowsOfType.size()), data.cols());
        MatrixXd diff(orig.rows(), data.cols());
        for (std::size_t k = 0; k < rowsOfType.size(); ++k) {
            orig.row(static_cast<Index>(k)) = data.row(rowsOfType[k]);
            diff.row(static_cast<Index>(k)) = data.row(rowsOfType[k]) - reconstructed.row(rowsOfType[k]);
        }
        // The variance across channels at each time, averaged over time
        const auto mean_variance = [](const MatrixXd& m) {
            const RowVectorXd mean = m.colwise().mean();
            return ((m.rowwise() - mean).array().square().colwise().sum() / static_cast<double>(m.rows())).mean();
        };
        ratios[type] = 1.0 - mean_variance(diff) / mean_variance(orig);
    }
    return ratios;
}

//=============================================================================================================

Expected<VectorXd> ICA::score_sources(const Info& raw_info, const MatrixXd& data, const RowVectorXd& target, double l_freq, double h_freq) const
{
    Expected<MatrixXd> sources = get_sources(raw_info, data);
    if (!sources) {
        return std::unexpected(sources.error());
    }
    if (target.size() != sources->cols()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "ICA.score_sources: sources and target do not have the same number of time slices"));
    }
    MatrixXd src = *sources;
    RowVectorXd tgt = target;
    if (l_freq > 0.0 && h_freq > 0.0) {
        // mne.preprocessing.ica._band_pass_filter
        src = FIRFilter::filterDataZeroDouble(src, raw_info.sfreq, l_freq, h_freq, FIRFilter::FirWindow::Hann);
        tgt = FIRFilter::filterDataZeroDouble(tgt, raw_info.sfreq, l_freq, h_freq, FIRFilter::FirWindow::Hann);
    }
    VectorXd scores(src.rows());
    for (Index k = 0; k < src.rows(); ++k) {
        scores(k) = pearson(src.row(k), tgt);
    }
    return scores;
}

//=============================================================================================================

Expected<ICABads> ICA::find_bads_channels(const Info& raw_info, const MatrixXd& data, const std::vector<RowVectorXd>& targets, const std::vector<std::string>& target_names,
                                          double threshold, double l_freq, double h_freq, const std::string& prefix, const std::string& measure)
{
    // Adapted from mne.preprocessing.ICA._find_bads_ch (MNE-Python, BSD-3-Clause)
    if (measure != "zscore" && measure != "correlation") {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA: unknown measure '{}' (zscore or correlation)", measure)));
    }
    ICABads bads;
    std::vector<int> found;
    std::vector<double> foundScores;
    for (std::size_t ii = 0; ii < targets.size(); ++ii) {
        Expected<VectorXd> scores = score_sources(raw_info, data, targets[ii], l_freq, h_freq);
        if (!scores) {
            return std::unexpected(scores.error());
        }
        std::vector<int> these;
        if (measure == "zscore") {
            these = find_outliers(*scores, threshold);
        } else {
            for (Index k = 0; k < scores->size(); ++k) {
                if (std::abs((*scores)(k)) > threshold) {
                    these.push_back(static_cast<int>(k));
                }
            }
        }
        labels[std::format("{}/{}/{}", prefix, ii, target_names[ii])] = these;
        for (const int k : these) {
            found.push_back(k);
            foundScores.push_back((*scores)(k));
        }
        bads.scores.push_back(std::move(*scores));
    }
    for (const int k : by_descending_score(found, foundScores)) {
        if (std::ranges::find(bads.indices, k) == bads.indices.end()) {
            bads.indices.push_back(k);
        }
    }
    return bads;
}

//=============================================================================================================

Expected<ICABads> ICA::find_bads_eog(const Info& raw_info, const MatrixXd& data, const std::vector<std::string>& ch_names, double threshold, double l_freq, double h_freq,
                                     const std::string& measure)
{
    if (data.rows() != raw_info.nchan) {
        return fail(ErrorCode::InvalidArgument, "ICA.find_bads_eog: {} rows of data for {} channels", data.rows(), raw_info.nchan);
    }
    std::vector<std::string> names = ch_names;
    if (names.empty()) {
        for (const int k : good_channels_of_kind(raw_info, FIFFV_EOG_CH)) {
            names.push_back(raw_info.ch_names[static_cast<std::size_t>(k)]);
        }
    }
    if (names.empty()) {
        return std::unexpected(Error(ErrorCode::NotFound, "ICA.find_bads_eog: no EOG channel found"));
    }
    std::vector<RowVectorXd> targets;
    for (const std::string& name : names) {
        const int row = raw_info.channelIndex(name);
        if (row < 0) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("ICA.find_bads_eog: no channel {}", name)));
        }
        targets.emplace_back(data.row(row));
    }
    const double limit = threshold >= 0.0 ? threshold : (measure == "correlation" ? 0.9 : 3.0);
    Expected<ICABads> bads = find_bads_channels(raw_info, data, targets, names, limit, l_freq, h_freq, "eog", measure);
    if (bads) {
        labels["eog"] = bads->indices;
    }
    return bads;
}

//=============================================================================================================

Expected<ICABads> ICA::find_bads_ecg(const Info& raw_info, const MatrixXd& data, const std::string& ch_name, double threshold, const std::string& score_method,
                                     double l_freq, double h_freq, const std::string& measure)
{
    // Adapted from mne.preprocessing.ICA.find_bads_ecg, create_ecg_epochs and ctps_.ctps (MNE-Python, BSD-3-Clause)
    if (data.rows() != raw_info.nchan) {
        return fail(ErrorCode::InvalidArgument, "ICA.find_bads_ecg: {} rows of data for {} channels", data.rows(), raw_info.nchan);
    }
    if (measure != "zscore" && measure != "correlation") {
        return fail(ErrorCode::InvalidArgument, "ICA.find_bads_ecg: unknown measure '{}' (zscore or correlation)", measure);
    }
    std::string label;
    const std::optional<RowVectorXd> ecg = ecg_signal(raw_info, data, ch_name, label);
    if (!ecg) {
        return std::unexpected(Error(ErrorCode::NotFound, ch_name.empty() ? "ICA.find_bads_ecg: no ECG channel and no MEG channels to make one of" : std::format("ICA.find_bads_ecg: no channel {}", ch_name)));
    }
    if (score_method == "correlation") {
        const double limit = threshold >= 0.0 ? threshold : (measure == "correlation" ? 0.9 : 3.0);
        Expected<ICABads> bads = find_bads_channels(raw_info, data, {*ecg}, {label}, limit, l_freq, h_freq, "ecg", measure);
        if (bads) {
            labels["ecg"] = bads->indices;
        }
        return bads;
    }
    if (score_method != "ctps") {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("ICA.find_bads_ecg: unknown method '{}' (ctps or correlation)", score_method)));
    }
    const double limit = threshold >= 0.0 ? threshold : CTPS_AUTO_THRESHOLD;
    const MatrixXd ecgRow = *ecg;
    ECGEventParams detect;
    detect.dFilterLow = l_freq;
    detect.dFilterHigh = h_freq;
    const std::vector<int> beats = ArtifactDetector::detectEcg(ecgRow, single_channel_info(raw_info.sfreq, FIFFV_ECG_CH), raw_info.sfreq, detect);
    Expected<MatrixXd> fitted = fitted_data(raw_info, data);
    if (!fitted) {
        return std::unexpected(fitted.error());
    }
    // Epochs of -0.5 to 0.5 s without baseline; those beyond the data are dropped
    const int first = static_cast<int>(std::nearbyint(-0.5 * raw_info.sfreq));
    const int last = static_cast<int>(std::nearbyint(0.5 * raw_info.sfreq));
    std::vector<MatrixXd> epochSources;
    for (const int beat : beats) {
        if (beat + first < 0 || beat + last >= fitted->cols()) {
            continue;
        }
        epochSources.push_back(transform(fitted->middleCols(beat + first, last - first + 1)));
    }
    if (epochSources.empty()) {
        return std::unexpected(Error(ErrorCode::NotFound, "ICA.find_bads_ecg: no ECG activity detected"));
    }
    ICABads bads;
    VectorXd scores(n_components);
    for (Index c = 0; c < n_components; ++c) {
        MatrixXd trials(static_cast<Index>(epochSources.size()), last - first + 1);
        for (std::size_t e = 0; e < epochSources.size(); ++e) {
            trials.row(static_cast<Index>(e)) = epochSources[e].row(c);
        }
        scores(c) = kuiper_probability(normalized_phase(trials)).maxCoeff();
    }
    std::vector<int> found;
    std::vector<double> foundScores;
    for (Index c = 0; c < n_components; ++c) {
        if (scores(c) >= limit) {
            found.push_back(static_cast<int>(c));
            foundScores.push_back(scores(c));
        }
    }
    bads.indices = by_descending_score(found, foundScores);
    bads.scores.push_back(scores);
    labels["ecg"] = bads.indices;
    labels["ecg/" + (ch_name.empty() ? std::string("ECG-MAG") : ch_name)] = bads.indices;
    return bads;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<int> mne::ica_find_ecg_events(double sfreq, int first_samp, const RowVectorXd& ecg_source, double l_freq, double h_freq)
{
    ECGEventParams detect;
    detect.dFilterLow = l_freq;
    detect.dFilterHigh = h_freq;
    std::vector<int> events = ArtifactDetector::detectEcg(MatrixXd(ecg_source), single_channel_info(sfreq, FIFFV_ECG_CH), sfreq, detect);
    for (int& sample : events) {
        sample += first_samp;
    }
    return events;
}

//=============================================================================================================

std::vector<int> mne::ica_find_eog_events(double sfreq, int first_samp, const RowVectorXd& eog_source, double l_freq, double h_freq)
{
    EOGEventParams detect;
    detect.dFilterLow = l_freq;
    detect.dFilterHigh = h_freq;
    std::vector<int> events = ArtifactDetector::detectEog(MatrixXd(eog_source), single_channel_info(sfreq, FIFFV_EOG_CH), sfreq, detect);
    for (int& sample : events) {
        sample += first_samp;
    }
    return events;
}
