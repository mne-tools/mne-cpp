//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_transforms.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of detrend(), savgol_filter(), apply_hilbert(), hilbert_envelope() and next_fast_len().
 *
 * Adapted from mne/filter.py of MNE-Python and scipy.signal (detrend, savgol_coeffs, savgol_filter, hilbert)
 * (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "signal_transforms.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <format>
#include <limits>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::RowVectorXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The least-squares solution of a x = b by SVD, as numpy.linalg.lstsq. */
VectorXd least_squares(const MatrixXd& a, const VectorXd& b)
{
    const Eigen::JacobiSVD<MatrixXd, Eigen::ComputeThinU | Eigen::ComputeThinV> svd(a);
    return svd.solve(b);
}

/** The coefficients of a polynomial of degree @p order fitted to y(0), ..., y(n - 1), highest power first, as
 *  numpy.polyfit (columns of the Vandermonde matrix scaled to unit norm). */
VectorXd polyfit(const RowVectorXd& y, int order)
{
    const Index n = y.size();
    MatrixXd lhs(n, order + 1);
    for (Index i = 0; i < n; ++i) {
        for (int p = 0; p <= order; ++p) {
            lhs(i, p) = std::pow(static_cast<double>(i), order - p);
        }
    }
    const VectorXd scale = lhs.colwise().norm().transpose();
    const MatrixXd scaled = lhs * scale.cwiseInverse().asDiagonal();
    return least_squares(scaled, y.transpose()).cwiseQuotient(scale);
}

/** A polynomial (highest power first) at @p x, as numpy.polyval (Horner). */
double polyval(const VectorXd& coefficients, double x)
{
    double value = 0.0;
    for (Index k = 0; k < coefficients.size(); ++k) {
        value = value * x + coefficients(k);
    }
    return value;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<MatrixXd> mne::detrend(const MatrixXd& data, int order)
{
    if (order != 0 && order != 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("detrend: order {} (0 or 1)", order)));
    }
    MatrixXd out = data;
    const Index n = data.cols();
    if (n == 0) {
        return out;
    }
    if (order == 0) {
        out.colwise() -= data.rowwise().mean();
        return out;
    }
    // scipy.signal.detrend(type="linear"): A = [(1..n) / n, 1]
    MatrixXd a(n, 2);
    for (Index i = 0; i < n; ++i) {
        a(i, 0) = static_cast<double>(i + 1) / static_cast<double>(n);
        a(i, 1) = 1.0;
    }
    const Eigen::JacobiSVD<MatrixXd, Eigen::ComputeThinU | Eigen::ComputeThinV> svd(a);
    for (Index r = 0; r < data.rows(); ++r) {
        const VectorXd coefficients = svd.solve(data.row(r).transpose());
        out.row(r) -= (a * coefficients).transpose();
    }
    return out;
}

//=============================================================================================================

Expected<MatrixXd> mne::savgol_filter(const MatrixXd& data, double sfreq, double h_freq)
{
    if (!(h_freq > 0.0) || h_freq >= sfreq / 2.0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("savgol_filter: h_freq {} Hz (0 < h_freq < {} Hz)", h_freq, sfreq / 2.0)));
    }
    constexpr int polyorder = 5;
    // (int(np.round(sfreq / h_freq)) // 2) * 2 + 1, np.round rounding half to even
    const int window = (static_cast<int>(std::nearbyint(sfreq / h_freq)) / 2) * 2 + 1;
    const int half = window / 2;
    if (window <= polyorder) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("savgol_filter: a window of {} samples for polyorder {}", window, polyorder)));
    }
    if (data.cols() < window) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("savgol_filter: {} samples, shorter than the window of {}", data.cols(), window)));
    }
    // savgol_coeffs(window, polyorder): the least-squares smoothing weights of the samples -half ... half
    MatrixXd a(polyorder + 1, window);
    for (int p = 0; p <= polyorder; ++p) {
        for (int j = 0; j < window; ++j) {
            a(p, j) = std::pow(static_cast<double>(j - half), p);
        }
    }
    VectorXd unit = VectorXd::Zero(polyorder + 1);
    unit(0) = 1.0;
    const VectorXd weights = least_squares(a, unit);

    const Index n = data.cols();
    MatrixXd out = MatrixXd::Zero(data.rows(), n);
    for (Index r = 0; r < data.rows(); ++r) {
        for (Index i = half; i < n - half; ++i) {
            out(r, i) = data.row(r).segment(i - half, window).dot(weights.transpose());
        }
        // mode "interp": the ends from the polynomial fitted to the first and the last window
        const VectorXd first = polyfit(data.row(r).head(window), polyorder);
        const VectorXd last = polyfit(data.row(r).tail(window), polyorder);
        for (int i = 0; i < half; ++i) {
            out(r, i) = polyval(first, i);
            out(r, n - half + i) = polyval(last, window - half + i);
        }
    }
    return out;
}

//=============================================================================================================

Expected<Eigen::MatrixXcd> mne::apply_hilbert(const MatrixXd& data, Index n_fft)
{
    const Index n = data.cols();
    const Index length = n_fft == 0 ? next_fast_len(n) : n_fft;
    if (length < n) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("apply_hilbert: n_fft {} for {} samples", length, n)));
    }
    Eigen::MatrixXcd out(data.rows(), n);
    if (n == 0) {
        return out;
    }
    // scipy.signal.hilbert: X(f) doubled for the positive frequencies, kept at 0 and Nyquist, zeroed for the negative
    VectorXd h = VectorXd::Zero(length);
    h(0) = 1.0;
    if (length % 2 == 0) {
        h(length / 2) = 1.0;
        h.segment(1, length / 2 - 1).setConstant(2.0);
    } else {
        h.segment(1, (length - 1) / 2).setConstant(2.0);
    }
    Eigen::FFT<double> fft;
    std::vector<double> row(static_cast<std::size_t>(length));
    std::vector<std::complex<double>> spectrum;
    std::vector<std::complex<double>> analytic;
    for (Index r = 0; r < data.rows(); ++r) {
        std::fill(row.begin(), row.end(), 0.0);
        for (Index i = 0; i < n; ++i) {
            row[static_cast<std::size_t>(i)] = data(r, i);
        }
        fft.fwd(spectrum, row);
        for (Index k = 0; k < length; ++k) {
            spectrum[static_cast<std::size_t>(k)] *= h(k);
        }
        fft.inv(analytic, spectrum);
        for (Index i = 0; i < n; ++i) {
            out(r, i) = analytic[static_cast<std::size_t>(i)];
        }
    }
    return out;
}

//=============================================================================================================

Expected<MatrixXd> mne::hilbert_envelope(const MatrixXd& data, Index n_fft)
{
    Expected<Eigen::MatrixXcd> analytic = apply_hilbert(data, n_fft);
    if (!analytic) {
        return std::unexpected(analytic.error());
    }
    return MatrixXd(analytic->cwiseAbs());
}

//=============================================================================================================

Index mne::next_fast_len(Index target)
{
    if (target <= 6) {
        return target;
    }
    Index best = std::numeric_limits<Index>::max();
    for (Index p5 = 1; p5 < 5 * target; p5 *= 5) {
        for (Index p35 = p5; p35 < 3 * target; p35 *= 3) {
            Index candidate = p35;
            while (candidate < target) {
                candidate *= 2;
            }
            best = std::min(best, candidate);
        }
    }
    return best;
}
