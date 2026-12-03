//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     evoked_values.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the measured values of a dipole fit (MNE-C mne_get_values_from_data, mne_adjust_baselines).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "evoked_values.h"

#include <mne/base/log.h>
#include <mne/core/channel_info.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::optional<EvokedValues> EvokedValues::pick(const Evoked& evoked, std::span<const std::string> names)
{
    const std::vector<ChannelInfo>& chs = evoked.info.chs;
    const auto nchan_file = static_cast<int>(chs.size());
    const auto sfreq = static_cast<float>(evoked.info.sfreq);

    std::vector<int> sel;
    if (!names.empty()) {
        sel.assign(names.size(), -1);
        for (int c = 0; c < nchan_file; c++) {
            for (std::size_t k = 0; k < names.size(); k++) {
                if (sel[k] == -1 && chs[c].ch_name == names[k]) {
                    sel[k] = c;
                    break;
                }
            }
        }
        for (std::size_t k = 0; k < names.size(); k++) {
            if (sel[k] == -1) {
                mne::Log::critical("All channels needed were not in the MEG/EEG data file (first missing: {}).", names[k]);
                return std::nullopt;
            }
        }
    } else {
        for (int c = 0; c < nchan_file; c++)
            if (chs[c].kind == FIFFV_MEG_CH || chs[c].kind == FIFFV_EEG_CH)
                sel.push_back(c);
    }

    EvokedValues values;
    values.np = evoked.last - evoked.first + 1;
    values.tmin = static_cast<float>(evoked.first) / sfreq;
    values.tstep = static_cast<float>(1.0 / sfreq);
    values.nave = evoked.nave;
    values.data.resize(values.np, static_cast<Eigen::Index>(sel.size()));
    for (std::size_t k = 0; k < sel.size(); k++)
        values.data.col(static_cast<Eigen::Index>(k)) = evoked.data.row(sel[k]).head(values.np).transpose().cast<float>();
    return values;
}

//=============================================================================================================

int EvokedValues::values_at_time(float time, float integ, bool use_abs, Eigen::Ref<Eigen::VectorXf> value) const
{
    constexpr float EPS = 0.05f;
    const float sfreq = 1.0f / tstep;
    const auto nch = static_cast<int>(value.size());

    if (value.size() > data.cols()) {
        mne::Log::warning("Cannot pick {} values from data with {} channels", value.size(), data.cols());
        return -1;
    }

    for (int ch = 0; ch < nch; ch++) {
        float sum;
        if (std::fabs(sfreq * integ) < EPS) {
            /* Single-sample case */
            float s1 = sfreq * (time - tmin);
            int n1 = static_cast<int>(std::floor(s1));
            float f1 = 1.0f + n1 - s1;
            if (n1 < 0 || n1 > np - 1) {
                mne::Log::warning("Sample value out of range {} (0..{})", n1, np - 1);
                return -1;
            }
            if (n1 == np - 1) {
                if (std::fabs(f1 - 1.0f) < 1e-3f)
                    f1 = 1.0f;
            }
            if (f1 < 1.0f && n1 > np - 2) {
                mne::Log::warning("Sample value out of range {} (0..{}) {:.4f}", n1, np - 1, f1);
                return -1;
            }
            if (f1 < 1.0f) {
                if (use_abs)
                    sum = f1 * std::fabs(data(n1, ch)) + (1.0f - f1) * std::fabs(data(n1 + 1, ch));
                else
                    sum = f1 * data(n1, ch) + (1.0f - f1) * data(n1 + 1, ch);
            } else {
                sum = use_abs ? std::fabs(data(n1, ch)) : data(n1, ch);
            }
        } else {
            /* Multiple samples */
            float s1 = sfreq * (time - 0.5f * integ - tmin);
            float s2 = sfreq * (time + 0.5f * integ - tmin);
            int n1 = static_cast<int>(std::ceil(s1));
            int n2 = static_cast<int>(std::floor(s2));
            if (n2 < n1) {
                /* Within one sample interval */
                n1 = static_cast<int>(std::floor(s1));
                if (n1 < 0 || n1 > np - 2)
                    return -1;
                float f1 = s1 - n1;
                float f2 = s2 - n1;
                if (use_abs)
                    sum = 0.5f * ((f1 + f2) * std::fabs(data(n1 + 1, ch)) + (2.0f - f1 - f2) * std::fabs(data(n1, ch)));
                else
                    sum = 0.5f * ((f1 + f2) * data(n1 + 1, ch) + (2.0f - f1 - f2) * data(n1, ch));
            } else {
                float f1 = n1 - s1;
                float f2 = s2 - n2;
                if (n1 < 0 || n1 > np - 1) {
                    mne::Log::warning("Sample value out of range {} (0..{})", n1, np - 1);
                    return -1;
                }
                if (n2 < 0 || n2 > np - 1) {
                    mne::Log::warning("Sample value out of range {} (0..{})", n2, np - 1);
                    return -1;
                }
                if (f1 != 0.0f && n1 < 1)
                    return -1;
                if (f2 != 0.0f && n2 > np - 2)
                    return -1;
                sum = 0.0f;
                float width = 0.0f;
                if (n2 > n1) {
                    if (use_abs) {
                        sum = 0.5f * std::fabs(data(n1, ch));
                        for (int k = n1 + 1; k < n2; k++)
                            sum += std::fabs(data(k, ch));
                        sum += 0.5f * std::fabs(data(n2, ch));
                    } else {
                        sum = 0.5f * data(n1, ch);
                        for (int k = n1 + 1; k < n2; k++)
                            sum += data(k, ch);
                        sum += 0.5f * data(n2, ch);
                    }
                    width = static_cast<float>(n2 - n1);
                }
                if (use_abs) {
                    if (f1 != 0.0f)
                        sum += 0.5f * f1 * (f1 * std::fabs(data(n1 - 1, ch)) + (2.0f - f1) * std::fabs(data(n1, ch)));
                    if (f2 != 0.0f)
                        sum += 0.5f * f2 * (f2 * std::fabs(data(n2 + 1, ch)) + (2.0f - f2) * std::fabs(data(n2, ch)));
                } else {
                    if (f1 != 0.0f)
                        sum += 0.5f * f1 * (f1 * data(n1 - 1, ch) + (2.0f - f1) * data(n1, ch));
                    if (f2 != 0.0f)
                        sum += 0.5f * f2 * (f2 * data(n2 + 1, ch) + (2.0f - f2) * data(n2, ch));
                }
                width += f1 + f2;
                sum /= width;
            }
        }
        value[ch] = sum;
    }
    return 0;
}

//=============================================================================================================

int EvokedValues::values_from_channel_data(float time, float integ, const Eigen::Ref<const RowMajorMatrixXf>& data,
                                           float tmin, float sfreq, bool use_abs, Eigen::Ref<Eigen::VectorXf> value)
{
    constexpr float EPS = 0.05f;
    const auto nch = static_cast<int>(data.rows());
    const auto nsamp = static_cast<int>(data.cols());

    if (value.size() != data.rows()) {
        mne::Log::warning("Cannot pick channel values: the output holds {} values for {} channels", value.size(), nch);
        return -1;
    }

    for (int ch = 0; ch < nch; ch++) {
        float sum;
        if (std::fabs(sfreq * integ) < EPS) {
            float s1 = sfreq * (time - tmin);
            int n1 = static_cast<int>(std::floor(s1));
            float f1 = 1.0f + n1 - s1;
            if (n1 < 0 || n1 > nsamp - 1)
                return -1;
            if (f1 < 1.0f && n1 > nsamp - 2)
                return -1;
            if (f1 < 1.0f) {
                if (use_abs)
                    sum = f1 * std::fabs(data(ch, n1)) + (1.0f - f1) * std::fabs(data(ch, n1 + 1));
                else
                    sum = f1 * data(ch, n1) + (1.0f - f1) * data(ch, n1 + 1);
            } else {
                sum = use_abs ? std::fabs(data(ch, n1)) : data(ch, n1);
            }
        } else {
            float s1 = sfreq * (time - 0.5f * integ - tmin);
            float s2 = sfreq * (time + 0.5f * integ - tmin);
            int n1 = static_cast<int>(std::ceil(s1));
            int n2 = static_cast<int>(std::floor(s2));
            if (n2 < n1) {
                n1 = static_cast<int>(std::floor(s1));
                if (n1 < 0 || n1 > nsamp - 2)
                    return -1;
                float f1 = s1 - n1;
                float f2 = s2 - n1;
                if (use_abs)
                    sum = 0.5f * ((f1 + f2) * std::fabs(data(ch, n1 + 1)) + (2.0f - f1 - f2) * std::fabs(data(ch, n1)));
                else
                    sum = 0.5f * ((f1 + f2) * data(ch, n1 + 1) + (2.0f - f1 - f2) * data(ch, n1));
            } else {
                float f1 = n1 - s1;
                float f2 = s2 - n2;
                if (n1 < 0 || n1 > nsamp - 1 || n2 < 0 || n2 > nsamp - 1)
                    return -1;
                if (f1 != 0.0f && n1 < 1)
                    return -1;
                if (f2 != 0.0f && n2 > nsamp - 2)
                    return -1;
                sum = 0.0f;
                float width = 0.0f;
                if (n2 > n1) {
                    if (use_abs) {
                        sum = 0.5f * std::fabs(data(ch, n1));
                        for (int k = n1 + 1; k < n2; k++)
                            sum += std::fabs(data(ch, k));
                        sum += 0.5f * std::fabs(data(ch, n2));
                    } else {
                        sum = 0.5f * data(ch, n1);
                        for (int k = n1 + 1; k < n2; k++)
                            sum += data(ch, k);
                        sum += 0.5f * data(ch, n2);
                    }
                    width = static_cast<float>(n2 - n1);
                }
                if (use_abs) {
                    if (f1 != 0.0f)
                        sum += 0.5f * f1 * (f1 * std::fabs(data(ch, n1 - 1)) + (2.0f - f1) * std::fabs(data(ch, n1)));
                    if (f2 != 0.0f)
                        sum += 0.5f * f2 * (f2 * std::fabs(data(ch, n2 + 1)) + (2.0f - f2) * std::fabs(data(ch, n2)));
                } else {
                    if (f1 != 0.0f)
                        sum += 0.5f * f1 * (f1 * data(ch, n1 - 1) + (2.0f - f1) * data(ch, n1));
                    if (f2 != 0.0f)
                        sum += 0.5f * f2 * (f2 * data(ch, n2 + 1) + (2.0f - f2) * data(ch, n2));
                }
                width += f1 + f2;
                sum /= width;
            }
        }
        value[ch] = sum;
    }
    return 0;
}

//=============================================================================================================

void mne::detail::adjust_baseline(Evoked& evoked, float bmin, float bmax)
{
    const auto sfreq = static_cast<float>(evoked.info.sfreq);
    const int np = evoked.last - evoked.first + 1;
    const float tstep = static_cast<float>(1.0 / sfreq);
    const float currentSfreq = 1.0f / tstep;
    const float tmin = static_cast<float>(evoked.first) / sfreq;
    const float tmax = tmin + (np - 1) / currentSfreq;

    int b1, b2;
    if (bmin < tmin)
        b1 = 0;
    else if (bmin > tmax)
        b1 = np;
    else {
        for (b1 = 0; b1 / currentSfreq + tmin < bmin; b1++)
            ;
        b1 = std::clamp(b1, 0, np);
    }
    if (bmax < tmin)
        b2 = 0;
    else if (bmax > tmax)
        b2 = np;
    else {
        for (b2 = np; b2 / currentSfreq + tmin > bmax; b2--)
            ;
        b2 = std::clamp(b2, 0, np);
    }

    if (b2 > b1) {
        for (Eigen::Index c = 0; c < evoked.data.rows(); c++) {
            float ave = 0.0f;
            for (int s = b1; s < b2; s++)
                ave += static_cast<float>(evoked.data(c, s));
            ave /= static_cast<float>(b2 - b1);
            for (int s = 0; s < np; s++)
                evoked.data(c, s) = static_cast<double>(static_cast<float>(evoked.data(c, s)) - ave);
        }
        mne::Log::info("\t{} : using baseline {:7.1f} ... {:7.1f} ms\n", evoked.comment.empty() ? std::string("unknown") : evoked.comment,
                       1000 * (tmin + b1 / sfreq), 1000 * (tmin + b2 / sfreq));
    }
}
