//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     music_dipoles.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    fit_music_dipoles(): RAP-MUSIC and TRAP-MUSIC as mne.beamformer.rap_music and trap_music.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "music_dipoles.h"

#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/fwd/forward.h>
#include <mne/inv/noise_whitener.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>
#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The subspace correlation of a source's gain columns with the signal subspace and its orientation, as MNE-Python's _compute_subcorr. */
struct Subcorr
{
    double correlation = 0.0;
    Eigen::VectorXd orientation;
};

Subcorr subspace_correlation(const Eigen::MatrixXd& gain, const Eigen::MatrixXd& signal)
{
    Subcorr result;
    result.orientation = Eigen::VectorXd::Zero(gain.cols());
    const Eigen::JacobiSVD<Eigen::MatrixXd> gainSvd(gain, Eigen::ComputeThinU | Eigen::ComputeThinV);
    const Eigen::VectorXd& sg = gainSvd.singularValues();
    Eigen::Index rank = 0;
    while (rank < sg.size() && sg(rank) > sg(0) * 1e-6) {
        ++rank;
    }
    if (rank == 0) {
        return result;
    }
    // MNE-Python takes at least two directions of a source with free orientations, e.g. MEG in a sphere
    rank = std::min<Eigen::Index>(std::max<Eigen::Index>(rank, 2), sg.size());
    const Eigen::MatrixXd tmp = gainSvd.matrixU().leftCols(rank).transpose() * signal;
    const Eigen::JacobiSVD<Eigen::MatrixXd> tmpSvd(tmp, Eigen::ComputeThinU);
    result.correlation = tmpSvd.singularValues()(0);
    const Eigen::VectorXd x = gainSvd.matrixV().leftCols(rank) * (tmpSvd.matrixU().col(0).array() / sg.head(rank).array()).matrix();
    result.orientation = x / x.norm();
    return result;
}

/** I - U U^T of the left singular vectors of @p topographies, as MNE-Python's _compute_proj. */
Eigen::MatrixXd orthogonal_projector(const Eigen::MatrixXd& topographies)
{
    const Eigen::JacobiSVD<Eigen::MatrixXd> svd(topographies, Eigen::ComputeThinU);
    return Eigen::MatrixXd::Identity(topographies.rows(), topographies.rows()) - svd.matrixU() * svd.matrixU().transpose();
}

/**
 * Each column's share of the variance of @p data that @p gain @p x explains, at every time, %, as MNE-Python's
 * _split_gof: the data and the residual in an orthonormal basis of the gain, weighted by the columns' parts in it.
 */
Eigen::MatrixXd split_gof(const Eigen::MatrixXd& data, const Eigen::MatrixXd& x, const Eigen::MatrixXd& gain)
{
    const Eigen::Index times = data.cols();
    const Eigen::Index columns = gain.cols();
    const Eigen::MatrixXd residual = data - gain * x;
    const Eigen::JacobiSVD<Eigen::MatrixXd> svd(gain, Eigen::ComputeThinU);
    const Eigen::VectorXd& s = svd.singularValues();
    Eigen::Index kept = 0;
    while (kept < s.size() && s(kept) >= s(0) * 1e-6) {
        ++kept;
    }
    const Eigen::MatrixXd basis = svd.matrixU().leftCols(kept);
    const Eigen::MatrixXd fit = basis.transpose() * data;
    const Eigen::MatrixXd rest = basis.transpose() * residual;
    const Eigen::MatrixXd parts = basis.transpose() * gain;
    Eigen::MatrixXd gof = Eigen::MatrixXd::Zero(columns, times);
    for (Eigen::Index t = 0; t < times; ++t) {
        const double norm = data.col(t).squaredNorm();
        for (Eigen::Index i = 0; i < kept; ++i) {
            // The weights of the columns in this direction of the basis, of unit norm
            Eigen::VectorXd w = parts.row(i).transpose().cwiseProduct(x.col(t));
            const double wNorm = w.norm();
            w /= wNorm == 0.0 ? 1.0 : wNorm;
            for (Eigen::Index j = 0; j < columns; ++j) {
                const double f = fit(i, t) * w(j);
                const double r = rest(i, t) * w(j);
                gof(j, t) += f * f - r * r;
            }
        }
        gof.col(t) *= norm == 0.0 ? 0.0 : 100.0 / norm;
    }
    return gof;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::music_scan_name(MusicScan scan) noexcept
{
    return scan == MusicScan::Trap ? "trap_music" : "rap_music";
}

//=============================================================================================================

Expected<MusicDipoles> mne::fit_music_dipoles(const Forward& fwd, const Evoked& evoked, const Covariance& noise_cov, int n_dipoles, MusicScan scan,
                                              const std::function<bool(double fraction)>& progress)
{
    if (fwd.surf_ori && !fwd.isFixedOrient()) {
        return fail(ErrorCode::InvalidArgument, "the forward solution is surface-oriented; read it with its orientations in head coordinates");
    }
    const Expected<NoiseWhitener> whitener = NoiseWhitener::compute(fwd, noise_cov, evoked.info);
    if (!whitener) {
        return std::unexpected(whitener.error());
    }
    const Expected<Forward> whitenedFwd = whitener->apply(fwd);
    if (!whitenedFwd) {
        return std::unexpected(whitenedFwd.error());
    }
    const Expected<Eigen::MatrixXd> whitenedData = whitener->apply(evoked.data, evoked.info.ch_names);
    if (!whitenedData) {
        return std::unexpected(whitenedData.error());
    }
    const Eigen::MatrixXd& gainWhite = whitenedFwd->sol.data;
    const Eigen::MatrixXd& data = *whitenedData;
    const Eigen::Index channels = gainWhite.rows();
    if (n_dipoles < 1 || n_dipoles >= channels) {
        return fail(ErrorCode::InvalidArgument, "{} dipoles cannot be found with {} channels: 1 to {}", n_dipoles, channels, channels - 1);
    }
    const int orient = fwd.isFixedOrient() ? 1 : 3;
    const Eigen::Index sources = gainWhite.cols() / orient;
    if (sources == 0 || fwd.source_rr.rows() != sources || fwd.source_nn.rows() != gainWhite.cols()) {
        return fail(ErrorCode::InvalidArgument, "the forward solution has {} gain columns for {} sources", gainWhite.cols(), fwd.source_rr.rows());
    }

    // The signal subspace: the eigenvectors of the largest eigenvalues of M M^T, in ascending order as numpy's eigh
    const Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> eigen(data * data.transpose());
    const Eigen::MatrixXd signal = eigen.eigenvectors().rightCols(n_dipoles);

    MusicDipoles found;
    found.channels = whitener->channels();
    found.times = evoked.times.cast<double>();
    Eigen::MatrixXd topographies(channels, n_dipoles);
    Eigen::MatrixXd projectedGain = gainWhite;
    Eigen::MatrixXd projectedSignal = signal;
    for (int k = 0; k < n_dipoles; ++k) {
        MusicDipole dipole;
        double best = -1.0;
        for (Eigen::Index s = 0; s < sources; ++s) {
            const Subcorr candidate = subspace_correlation(projectedGain.middleCols(s * orient, orient), projectedSignal);
            if (candidate.correlation > best) {
                best = candidate.correlation;
                dipole.source = static_cast<int>(s);
                if (orient == 3) {
                    // Signed as the source's third direction, as MNE-Python aligns it
                    const Eigen::Vector3d normal = fwd.source_nn.row(3 * s + 2).transpose().cast<double>();
                    const double sign = candidate.orientation.dot(normal);
                    dipole.orientation = candidate.orientation * (sign < 0.0 ? -1.0 : 1.0);
                } else {
                    dipole.orientation = fwd.source_nn.row(s).transpose().cast<double>();
                }
            }
            if (progress && s % 512 == 0 && !progress((static_cast<double>(k) + static_cast<double>(s) / static_cast<double>(sources)) / n_dipoles)) {
                return fail(ErrorCode::Cancelled, "the scan for dipoles was cancelled");
            }
        }
        dipole.correlation = best;
        dipole.position = fwd.source_rr.row(dipole.source).transpose().cast<double>();
        const Eigen::MatrixXd columns = gainWhite.middleCols(static_cast<Eigen::Index>(dipole.source) * orient, orient);
        topographies.col(k) = orient == 3 ? Eigen::VectorXd(columns * dipole.orientation) : Eigen::VectorXd(columns.col(0));
        found.dipoles.push_back(std::move(dipole));

        // The topographies found leave the gain and the signal subspace; TRAP-MUSIC keeps one dimension less of it
        const Eigen::MatrixXd projector = orthogonal_projector(topographies.leftCols(k + 1));
        projectedGain.noalias() = projector * gainWhite;
        const Eigen::MatrixXd projected = projector * signal;
        projectedSignal = scan == MusicScan::Trap ? Eigen::MatrixXd(projected.rightCols(n_dipoles - k)) : projected;
    }
    if (progress && !progress(1.0)) {
        return fail(ErrorCode::Cancelled, "the scan for dipoles was cancelled");
    }

    // The amplitudes: the least-squares fit of the topographies to the whitened data
    const Eigen::MatrixXd amplitudes = topographies.completeOrthogonalDecomposition().solve(data);
    const Eigen::MatrixXd explained = topographies * amplitudes;
    const double power = data.squaredNorm();
    found.explained = power > 0.0 ? 100.0 * (1.0 - (data - explained).squaredNorm() / power) : 0.0;

    // The share of each dipole: its gain columns weighted by its moment at every time, split as MNE-Python splits it
    Eigen::MatrixXd activeGain(channels, static_cast<Eigen::Index>(n_dipoles) * orient);
    Eigen::MatrixXd moments(static_cast<Eigen::Index>(n_dipoles) * orient, data.cols());
    for (int k = 0; k < n_dipoles; ++k) {
        const MusicDipole& dipole = found.dipoles[static_cast<std::size_t>(k)];
        activeGain.middleCols(static_cast<Eigen::Index>(k) * orient, orient) = gainWhite.middleCols(static_cast<Eigen::Index>(dipole.source) * orient, orient);
        if (orient == 3) {
            moments.middleRows(static_cast<Eigen::Index>(k) * orient, orient) = dipole.orientation * amplitudes.row(k);
        } else {
            moments.row(k) = amplitudes.row(k);
        }
    }
    const Eigen::MatrixXd gof = split_gof(data, moments, activeGain);
    for (int k = 0; k < n_dipoles; ++k) {
        MusicDipole& dipole = found.dipoles[static_cast<std::size_t>(k)];
        dipole.amplitude = amplitudes.row(k);
        dipole.gof = gof.middleRows(static_cast<Eigen::Index>(k) * orient, orient).colwise().sum();
    }
    return found;
}
