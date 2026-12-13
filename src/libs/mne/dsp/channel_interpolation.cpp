//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_interpolation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of make_interpolation_matrix() and interpolate_bads().
 *
 * Adapted from mne/channels/interpolation.py of MNE-Python (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channel_interpolation.h"
#include "sss/maxwell_filter.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <limits>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixX3d;
using Eigen::MatrixXd;
using Eigen::Vector3d;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The spline g of _calc_g(cosang, stiffness=4, n_legendre_terms=50), by numpy.polynomial.legendre.legval. */
double spline_g(double cosang)
{
    constexpr int terms = 50;
    static const std::vector<double> coefficients = [] {
        std::vector<double> c{0.0};
        for (int n = 1; n <= terms; ++n) {
            const double dn = n;
            c.push_back((2.0 * dn + 1.0) / (std::pow(dn, 4) * std::pow(dn + 1.0, 4) * 4.0 * std::numbers::pi));
        }
        return c;
    }();
    // legval: Clenshaw's recursion as numpy
    const std::size_t size = coefficients.size();
    double c0 = coefficients[size - 2];
    double c1 = coefficients[size - 1];
    double nd = static_cast<double>(size);
    for (std::size_t i = 3; i <= size; ++i) {
        const double tmp = c0;
        nd -= 1.0;
        c0 = coefficients[size - i] - (c1 * (nd - 1.0)) / nd;
        c1 = tmp + (c1 * cosang * (2.0 * nd - 1.0)) / nd;
    }
    return c0 + c1 * cosang;
}

/** The rows scaled to unit length (zero rows stay), as mne.surface._normalize_vectors. */
MatrixX3d unit_rows(const MatrixX3d& positions)
{
    MatrixX3d unit = positions;
    for (Index r = 0; r < unit.rows(); ++r) {
        const double norm = unit.row(r).norm();
        if (norm > 0.0) {
            unit.row(r) /= norm;
        }
    }
    return unit;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

MatrixXd mne::make_interpolation_matrix(const MatrixX3d& pos_from, const MatrixX3d& pos_to, double alpha)
{
    const MatrixX3d from = unit_rows(pos_from);
    const MatrixX3d to = unit_rows(pos_to);
    const Index nFrom = from.rows();
    const MatrixXd cosFrom = from * from.transpose();
    const MatrixXd cosToFrom = to * from.transpose();
    MatrixXd c = MatrixXd::Zero(nFrom + 1, nFrom + 1);
    c.topLeftCorner(nFrom, nFrom) = cosFrom.unaryExpr(&spline_g);
    c.topLeftCorner(nFrom, nFrom).diagonal().array() += alpha;
    c.topRightCorner(nFrom, 1).setOnes();
    c.bottomLeftCorner(1, nFrom).setOnes();
    // scipy.linalg.pinv: the singular values above max(M, N) eps times the largest
    const Eigen::JacobiSVD<MatrixXd, Eigen::ComputeFullU | Eigen::ComputeFullV> svd(c);
    const VectorXd& s = svd.singularValues();
    const double tol = static_cast<double>(c.rows()) * std::numeric_limits<double>::epsilon() * (s.size() > 0 ? s(0) : 0.0);
    VectorXd inverse = VectorXd::Zero(s.size());
    for (Index k = 0; k < s.size(); ++k) {
        inverse(k) = s(k) > tol ? 1.0 / s(k) : 0.0;
    }
    const MatrixXd cInv = svd.matrixV() * inverse.asDiagonal() * svd.matrixU().transpose();
    MatrixXd g(to.rows(), nFrom + 1);
    g.leftCols(nFrom) = cosToFrom.unaryExpr(&spline_g);
    g.col(nFrom).setOnes();
    return g * cInv.leftCols(nFrom);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::interpolate_bads(Info& info, MatrixXd& data, bool reset_bads, const std::optional<Vector3d>& origin, const std::vector<std::string>& exclude)
{
    if (data.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("interpolate_bads: {} rows of data for {} channels", data.rows(), info.nchan)));
    }
    // pick_types(meg=False, eeg=True, exclude=exclude): the EEG channels, bad ones too
    std::vector<int> goods;
    std::vector<int> bads;
    for (int k = 0; k < info.nchan; ++k) {
        const std::string& name = info.ch_names[static_cast<std::size_t>(k)];
        if (info.chs[static_cast<std::size_t>(k)].kind != FIFFV_EEG_CH || info.channel_type(k) != "eeg" || has_channel(exclude, name)) {
            continue;
        }
        (info.isBad(name) ? bads : goods).push_back(k);
    }
    std::vector<std::string> interpolated;
    if (bads.empty()) {
        return interpolated;
    }
    if (goods.empty()) {
        return std::unexpected(Error(ErrorCode::NotFound, "interpolate_bads: no good EEG channel to interpolate from"));
    }
    Vector3d center = Vector3d::Zero();
    if (origin) {
        center = *origin;
    } else {
        Expected<std::pair<double, Vector3d>> sphere = fit_sphere_to_headshape(info);
        if (!sphere) {
            return std::unexpected(sphere.error());
        }
        center = sphere->second;
    }
    const auto positions = [&info, &center](const std::vector<int>& picks) {
        MatrixX3d rows(static_cast<Index>(picks.size()), 3);
        for (std::size_t k = 0; k < picks.size(); ++k) {
            rows.row(static_cast<Index>(k)) = info.chs[static_cast<std::size_t>(picks[k])].chpos.r0.cast<double>().transpose() - center.transpose();
        }
        return rows;
    };
    const MatrixX3d from = positions(goods);
    const MatrixX3d to = positions(bads);
    // The spherical fit: the distances of the sensors from the origin should be about equal
    VectorXd distance(from.rows() + to.rows());
    distance << from.rowwise().norm(), to.rowwise().norm();
    if (std::abs(1.0 - (distance / distance.mean()).mean()) > 0.1) {
        Log::warning("interpolate_bads: the spherical fit is poor, the interpolation is likely to be inaccurate");
    }
    const MatrixXd interpolation = make_interpolation_matrix(from, to);
    MatrixXd good(static_cast<Index>(goods.size()), data.cols());
    for (std::size_t k = 0; k < goods.size(); ++k) {
        good.row(static_cast<Index>(k)) = data.row(goods[k]);
    }
    const MatrixXd values = interpolation * good;
    for (std::size_t k = 0; k < bads.size(); ++k) {
        data.row(bads[k]) = values.row(static_cast<Index>(k));
        interpolated.push_back(info.ch_names[static_cast<std::size_t>(bads[k])]);
    }
    if (reset_bads) {
        std::erase_if(info.bads, [&interpolated](const std::string& name) { return has_channel(interpolated, name); });
    }
    return interpolated;
}
