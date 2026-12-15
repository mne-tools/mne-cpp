//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eog_regression.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of EOGRegression.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "eog_regression.h"

#include <mne/core/channel_name.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Cholesky>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

MatrixXd demeanedRows(const MatrixXd& data, const std::vector<int>& rows)
{
    MatrixXd out(rows.size(), data.cols());
    for (int i = 0; i < std::ssize(rows); ++i)
        out.row(i) = data.row(rows[i]).array() - data.row(rows[i]).mean();
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void EOGRegression::fit(const MatrixXd& data,
                        const Info& info,
                        const StringList& eogChannels)
{
    m_bFitted = false;
    m_eogNames.clear();
    m_targetNames.clear();
    m_info.reset();
    std::vector<int> eog;
    std::vector<int> targets;

    if (eogChannels.empty()) {
        for (int i = 0; i < std::ssize(info.chs); ++i) {
            if (info.chs[i].kind == FIFFV_EOG_CH && !mne::has_channel(info.bads, info.ch_names[i]))
                eog.push_back(i);
        }
    } else {
        for (const std::string& name : eogChannels) {
            const int idx = static_cast<int>(mne::channel_index(info.ch_names, name));
            if (idx >= 0)
                eog.push_back(idx);
            else
                Log::warning("[EOGRegression::fit] EOG channel not found: {}", name);
        }
    }
    if (eog.empty()) {
        Log::warning("[EOGRegression::fit] No EOG channels found. Data will not be modified.");
        return;
    }

    // mne's default picks: the good data channels
    for (const int i : info.pick_data_channels(info.bads))
        targets.push_back(i);

    // Least squares on the time-demeaned signals, as mne.preprocessing.EOGRegression
    const MatrixXd E = demeanedRows(data, eog);
    const MatrixXd T = demeanedRows(data, targets);
    m_matBeta = (E * E.transpose()).ldlt().solve(E * T.transpose()).transpose();
    for (const int i : eog)
        m_eogNames.push_back(info.ch_names[i]);
    for (const int i : targets)
        m_targetNames.push_back(info.ch_names[i]);
    m_info = std::make_shared<const Info>(info);
    m_bFitted = true;
}

//=============================================================================================================

EOGRegression EOGRegression::fromCoefficients(MatrixXd coefficients, StringList targetNames, StringList eogNames, std::shared_ptr<const Info> info)
{
    EOGRegression reg;
    if (coefficients.rows() != std::ssize(targetNames) || coefficients.cols() != std::ssize(eogNames) || eogNames.empty()) {
        Log::warning("[EOGRegression::fromCoefficients] {} x {} coefficients for {} data and {} artifact channels.", coefficients.rows(), coefficients.cols(), targetNames.size(), eogNames.size());
        return reg;
    }
    reg.m_matBeta = std::move(coefficients);
    reg.m_targetNames = std::move(targetNames);
    reg.m_eogNames = std::move(eogNames);
    reg.m_info = std::move(info);
    reg.m_bFitted = true;
    return reg;
}

//=============================================================================================================

void EOGRegression::apply(MatrixXd& data,
                          const Info& info) const
{
    if (!m_bFitted) {
        Log::warning("[EOGRegression::apply] Not fitted yet. Call fit() first.");
        return;
    }
    std::vector<int> eog;
    std::vector<int> targets;
    for (const auto& [names, rows] : {std::pair(&m_eogNames, &eog), std::pair(&m_targetNames, &targets)}) {
        for (const std::string& name : *names) {
            const int row = static_cast<int>(mne::channel_index(info.ch_names, name));
            if (row < 0 || row >= data.rows()) {
                Log::warning("[EOGRegression::apply] The fitted channel {} is missing from the data.", name);
                return;
            }
            rows->push_back(row);
        }
    }
    const MatrixXd E = demeanedRows(data, eog);
    for (int i = 0; i < std::ssize(targets); ++i)
        data.row(targets[i]) -= m_matBeta.row(i) * E;
}

//=============================================================================================================

void EOGRegression::fitApply(MatrixXd& data,
                             const Info& info,
                             const StringList& eogChannels)
{
    EOGRegression reg;
    reg.fit(data, info, eogChannels);
    reg.apply(data, info);
}
