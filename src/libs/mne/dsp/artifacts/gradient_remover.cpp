//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gradient_remover.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of GradientRemover and remove_fmri_gradient_artifact().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gradient_remover.h"

#include <mne/core/info.h>
#include <mne/dsp/raw_processing.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::VectorXd;

namespace
{

//=============================================================================================================
/**
 * np.median of the spacings, rounded as np.round (half to even).
 */
Index median_spacing(const std::vector<Index>& onsets, double* median)
{
    std::vector<Index> spacings;
    for (std::size_t k = 1; k < onsets.size(); ++k) {
        spacings.push_back(onsets[k] - onsets[k - 1]);
    }
    std::ranges::sort(spacings);
    const std::size_t m = spacings.size() / 2;
    *median = spacings.size() % 2 == 1 ? static_cast<double>(spacings[m]) : 0.5 * static_cast<double>(spacings[m - 1] + spacings[m]);
    return static_cast<Index>(std::nearbyint(*median));
}

//=============================================================================================================
/**
 * scipy.signal.detrend(epoch, type="linear") along the samples: every row minus its least-squares line.
 */
MatrixXd detrend(const MatrixXd& epoch)
{
    const Index n = epoch.cols();
    if (n < 2) {
        return epoch.colwise() - epoch.rowwise().mean();
    }
    const VectorXd x = VectorXd::LinSpaced(n, 0.0, static_cast<double>(n - 1));
    const double meanX = x.mean();
    const VectorXd centred = x.array() - meanX;
    const double sxx = centred.squaredNorm();
    MatrixXd out(epoch.rows(), n);
    for (Index r = 0; r < epoch.rows(); ++r) {
        const double meanY = epoch.row(r).mean();
        const double slope = (epoch.row(r).transpose().array() - meanY).matrix().dot(centred) / sxx;
        out.row(r) = (epoch.row(r).array() - meanY - slope * centred.transpose().array()).matrix();
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<GradientRemover> GradientRemover::create(const MatrixXd& data, const std::vector<Index>& tr_onsets, GradientTemplateWindow window, int tr_tolerance)
{
    if (window.before < 0 || window.after < 0 || window.before + window.after == 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument,
                                     std::format("GradientRemover: the window must average at least one TR and no negative number (received {}, {})", window.before, window.after)));
    }
    if (tr_tolerance < 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("GradientRemover: the TR tolerance must not be negative (received {})", tr_tolerance)));
    }
    if (tr_onsets.size() < 2) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "GradientRemover: at least two TRs are needed to know their spacing"));
    }
    for (std::size_t k = 0; k < tr_onsets.size(); ++k) {
        if (tr_onsets[k] < 0 || (k > 0 && tr_onsets[k] <= tr_onsets[k - 1])) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, "GradientRemover: the TR onsets must be samples of the data in increasing order"));
        }
    }
    double median = 0.0;
    const Index spacing = median_spacing(tr_onsets, &median);
    for (std::size_t k = 1; k < tr_onsets.size(); ++k) {
        if (std::abs(static_cast<double>(tr_onsets[k] - tr_onsets[k - 1]) - median) > static_cast<double>(tr_tolerance)) {
            return std::unexpected(Error(ErrorCode::InvalidArgument,
                                         std::format("GradientRemover: the TR spacings are not consistent (median spacing {}, tolerance {} samples; TR {} follows after {})",
                                                     median,
                                                     tr_tolerance,
                                                     k,
                                                     tr_onsets[k] - tr_onsets[k - 1])));
        }
    }
    if (tr_onsets.back() + spacing > data.cols()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument,
                                     std::format("GradientRemover: the last TR begins at sample {} but the data has only {} samples", tr_onsets.back(), data.cols())));
    }
    GradientRemover remover;
    remover.m_data = data;
    remover.m_onsets = tr_onsets;
    remover.m_window = window;
    remover.m_spacing = spacing;
    return remover;
}

//=============================================================================================================

Expected<MatrixXd> GradientRemover::trData(int n) const
{
    if (n < 0 || n >= trCount()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("GradientRemover: TR {} is not in [0, {}]", n, trCount() - 1)));
    }
    return MatrixXd(m_data.middleCols(m_onsets[static_cast<std::size_t>(n)], m_spacing));
}

//=============================================================================================================

Expected<MatrixXd> GradientRemover::detrendedTr(int n) const
{
    Expected<MatrixXd> tr = trData(n);
    if (!tr) {
        return tr;
    }
    return detrend(*tr);
}

//=============================================================================================================

MatrixXd GradientRemover::templateOf(int n, const std::vector<MatrixXd>& detrended) const
{
    if (n < m_window.before || n >= trCount() - m_window.after) {
        return MatrixXd::Zero(m_data.rows(), m_spacing);
    }
    const double total = static_cast<double>(m_window.before + m_window.after);
    const auto mean_of = [this, &detrended](int start, int stop) {
        MatrixXd sum = MatrixXd::Zero(m_data.rows(), m_spacing);
        for (int k = start; k < stop; ++k) {
            sum += detrended[static_cast<std::size_t>(k)];
        }
        return MatrixXd(sum / static_cast<double>(stop - start));
    };
    MatrixXd out = MatrixXd::Zero(m_data.rows(), m_spacing);
    if (m_window.before > 0) {
        out += static_cast<double>(m_window.before) / total * mean_of(n - m_window.before, n);
    }
    if (m_window.after > 0) {
        out += static_cast<double>(m_window.after) / total * mean_of(n + 1, n + m_window.after + 1);
    }
    return out;
}

//=============================================================================================================

Expected<MatrixXd> GradientRemover::trTemplate(int n) const
{
    if (n < 0 || n >= trCount()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("GradientRemover: TR {} is not in [0, {}]", n, trCount() - 1)));
    }
    std::vector<MatrixXd> detrended(static_cast<std::size_t>(trCount()));
    const int first = std::max(0, n - m_window.before);
    const int last = std::min(trCount() - 1, n + m_window.after);
    for (int k = first; k <= last; ++k) {
        detrended[static_cast<std::size_t>(k)] = *detrendedTr(k);
    }
    return templateOf(n, detrended);
}

//=============================================================================================================

Expected<MatrixXd> GradientRemover::correctedTr(int n) const
{
    Expected<MatrixXd> detrended = detrendedTr(n);
    if (!detrended) {
        return detrended;
    }
    return MatrixXd(*detrended - *trTemplate(n));
}

//=============================================================================================================

MatrixXd GradientRemover::correct() const
{
    std::vector<MatrixXd> detrended;
    detrended.reserve(m_onsets.size());
    for (int k = 0; k < trCount(); ++k) {
        detrended.push_back(*detrendedTr(k));
    }
    MatrixXd corrected = m_data;
    for (int k = 0; k < trCount(); ++k) {
        corrected.middleCols(m_onsets[static_cast<std::size_t>(k)], m_spacing) = detrended[static_cast<std::size_t>(k)] - templateOf(k, detrended);
    }
    return corrected;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<void> mne::remove_fmri_gradient_artifact(MatrixXd& data,
                                                  const Info& info,
                                                  const std::vector<Index>& tr_onsets,
                                                  GradientTemplateWindow window,
                                                  int tr_tolerance,
                                                  const std::vector<int>& picks)
{
    const std::vector<int> rows = picks.empty() ? data_channel_picks(info, false) : picks;
    if (rows.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "remove_fmri_gradient_artifact: no data channels to correct"));
    }
    MatrixXd picked(static_cast<Index>(rows.size()), data.cols());
    for (std::size_t k = 0; k < rows.size(); ++k) {
        if (rows[k] < 0 || rows[k] >= data.rows()) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("remove_fmri_gradient_artifact: channel {} is not in the data", rows[k])));
        }
        picked.row(static_cast<Index>(k)) = data.row(rows[k]);
    }
    Expected<GradientRemover> remover = GradientRemover::create(picked, tr_onsets, window, tr_tolerance);
    if (!remover) {
        return std::unexpected(remover.error());
    }
    const MatrixXd corrected = remover->correct();
    for (std::size_t k = 0; k < rows.size(); ++k) {
        data.row(rows[k]) = corrected.row(static_cast<Index>(k));
    }
    return {};
}
