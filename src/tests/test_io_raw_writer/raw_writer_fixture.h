//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_writer_fixture.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The recording the tests of the raw-data writers write: a Raw held in memory.
 */

#ifndef TESTS_RAW_WRITER_FIXTURE_H
#define TESTS_RAW_WRITER_FIXTURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/annotations.h>
#include <mne/core/raw.h>
#include <mne/io/channel_kinds_p.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * A recording held in memory, read by Raw::read_raw_segment() like a file.
 */
class MatrixRawSource : public RawSource
{
public:
    /** @param[in] data   Channels x samples in SI units, from first_samp on. */
    explicit MatrixRawSource(Eigen::MatrixXd data)
    : m_data(std::move(data))
    {
    }

    bool read_segment(const Raw& raw, Eigen::MatrixXd& data, Eigen::MatrixXd& times, Eigen::SparseMatrix<double>& multSegment,
                      std::int32_t from, std::int32_t to, const Eigen::RowVectorXi& sel, bool /*do_debug*/) const override
    {
        from = from < 0 ? raw.first_samp : from;
        to = to < 0 ? raw.last_samp : to;
        if (from < raw.first_samp || to > raw.last_samp || from > to) {
            return false;
        }
        const Eigen::Index first = from - raw.first_samp;
        const Eigen::Index count = to - from + 1;
        if (sel.size() == 0) {
            data = m_data.middleCols(first, count);
        } else {
            data.resize(sel.size(), count);
            for (Eigen::Index i = 0; i < sel.size(); ++i) {
                data.row(i) = m_data.row(sel[i]).segment(first, count);
            }
        }
        times.resize(1, count);
        for (Eigen::Index i = 0; i < count; ++i) {
            times(0, i) = static_cast<double>(from + i) / static_cast<double>(raw.info.sfreq);
        }
        multSegment.resize(data.rows(), data.rows());
        multSegment.setIdentity();
        return true;
    }

private:
    Eigen::MatrixXd m_data;
};

//=============================================================================================================
/**
 * @param[in] samples   Samples per channel.
 *
 * @return Four EEG channels (sines of 10 to 13 Hz up to +-80 uV on +-20 uV of deterministic noise), an EOG
 *         channel (+-400 uV), a stim channel with codes 1 and 2, sampled at 1000 Hz from first_samp 500, a
 *         measurement date of 21 Dec 2026 12:00:00.123456 UTC and three annotations.
 */
inline Raw make_recording(Eigen::Index samples = 3500)
{
    Raw raw;
    raw.info.sfreq = 1000.0f;
    raw.info.lowpass = 500.0f;
    raw.info.highpass = 0.0f;
    raw.info.linefreq = 50.0f;
    const char* names[] = {"Fp1", "Fp2", "Cz", "Oz", "EOG", "STI 014"};
    const char* types[] = {"eeg", "eeg", "eeg", "eeg", "eog", "stim"};
    for (int c = 0; c < 6; ++c) {
        raw.info.chs.push_back(mne::detail::make_channel(names[c], types[c], c));
        raw.info.ch_names.push_back(names[c]);
    }
    raw.info.nchan = 6;
    raw.info.set_meas_date(std::chrono::sys_days{std::chrono::year{2026} / 12 / 21} + std::chrono::hours{12} + std::chrono::microseconds{123456});
    raw.first_samp = 500;
    raw.last_samp = 500 + static_cast<std::int32_t>(samples) - 1;
    raw.cals = Eigen::RowVectorXd::Ones(6);
    Eigen::MatrixXd data(6, samples);
    std::uint32_t state = 12345;
    for (Eigen::Index s = 0; s < samples; ++s) {
        const double t = static_cast<double>(s) / 1000.0;
        for (Eigen::Index c = 0; c < 4; ++c) {
            state = state * 1664525U + 1013904223U;
            const double noise = (static_cast<double>(state >> 8U) / 16777216.0 - 0.5) * 40e-6;
            data(c, s) = 80e-6 * std::sin(2.0 * 3.14159265358979323846 * (10.0 + static_cast<double>(c)) * t) + noise;
        }
        data(4, s) = 400e-6 * std::sin(2.0 * 3.14159265358979323846 * 0.5 * t);
        data(5, s) = (s % 1000 >= 250 && s % 1000 < 255) ? (s / 1000 % 2 == 0 ? 1.0 : 2.0) : 0.0;
    }
    raw.source = std::make_unique<MatrixRawSource>(std::move(data));
    // Onsets from meas_date, where the first sample lies at first_samp / sfreq = 0.5 s.
    raw.annotations.append(0.75, 0.0, "standard");
    raw.annotations.append(1.75, 0.25, "target");
    raw.annotations.append(2.5, 0.5, "BAD_motion");
    return raw;
}

} // namespace mne::test

#endif // TESTS_RAW_WRITER_FIXTURE_H
