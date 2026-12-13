//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_bad_channels_maxwell.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests of BadChannelsMaxwell on a synthetic array of point magnetometers: a noisy and a flat channel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/sss/bad_channels_maxwell.h>
#include <mne/dsp/sss/maxwell_filter.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <random>
#include <numbers>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Helper: create a synthetic Info of point magnetometers on a hemisphere around (0, 0, 0.04).
 */
static Info createSyntheticMegInfo(int nChannels = 102)
{
    Info info;
    info.sfreq = 1000.0;
    info.nchan = nChannels;
    for (int i = 0; i < nChannels; ++i) {
        ChannelInfo ch;
        ch.ch_name = std::format("MEG{:04}", i + 1);
        ch.kind = FIFFV_MEG_CH;
        ch.unit = FIFF_UNIT_T;
        ch.chpos.coil_type = FIFFV_COIL_POINT_MAGNETOMETER;
        const double theta = std::numbers::pi * 0.6 * (static_cast<double>(i) / nChannels);
        const double phi = 2.0 * std::numbers::pi * i * 0.618033988749895; // golden angle
        const double r = 0.12;
        ch.chpos.r0 << static_cast<float>(r * std::sin(theta) * std::cos(phi)), static_cast<float>(r * std::sin(theta) * std::sin(phi)),
            static_cast<float>(r * std::cos(theta) + 0.04);
        // Radial for every third coil, tangential otherwise (Neuromag-like triplets)
        const Eigen::Vector3f radial = (ch.chpos.r0 - Eigen::Vector3f(0.0f, 0.0f, 0.04f)).normalized();
        Eigen::Vector3f tangent = radial.cross(std::abs(radial.x()) < 0.9f ? Eigen::Vector3f::UnitX() : Eigen::Vector3f::UnitY()).normalized();
        if (i % 3 == 2)
            tangent = radial.cross(tangent).normalized();
        ch.chpos.ez = (i % 3 == 0) ? radial : tangent;
        ch.chpos.ex = (i % 3 == 0) ? tangent : radial;
        ch.chpos.ey = ch.chpos.ez.cross(ch.chpos.ex).normalized();
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.dev_head_t = mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix4f::Identity());
    return info;
}

/** Three dipoles inside the array with random time courses, and white sensor noise. */
static MatrixXd brainData(const Info& info, int nSamples, unsigned seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> normal(0.0, 1.0);
    const Vector3d positions[] = {{0.02, 0.0, 0.07}, {-0.03, 0.02, 0.06}, {0.0, -0.03, 0.08}};
    const Vector3d moments[] = {{1e-8, 0.0, 0.0}, {0.0, 1e-8, 0.0}, {1e-8, 1e-8, 0.0}};
    MatrixXd data = MatrixXd::Zero(info.nchan, nSamples);
    for (int d = 0; d < 3; ++d) {
        VectorXd field(info.nchan);
        for (int i = 0; i < info.nchan; ++i) {
            const Vector3d rr = info.chs[i].chpos.r0.cast<double>() - positions[d];
            const double dist = rr.norm();
            // mu0 / (4 pi) (3 r (r . m) / r^2 - m) / r^3: a few pT
            field(i) = 1e-7 * info.chs[i].chpos.ez.cast<double>().dot((3.0 * rr * rr.dot(moments[d]) / (dist * dist) - moments[d]) / (dist * dist * dist));
        }
        RowVectorXd course(nSamples);
        for (int t = 0; t < nSamples; ++t) {
            course(t) = normal(rng);
        }
        data += field * course;
    }
    for (Index k = 0; k < data.size(); ++k) {
        data.data()[k] += 1e-15 * normal(rng);
    }
    return data;
}

//=============================================================================================================

class TestDspBadChannelsMaxwell
{
public:
    void findsNoisyAndFlatChannels()
    {
        Info info = createSyntheticMegInfo(102);
        MatrixXd data = brainData(info, 5000, 1);
        std::mt19937 rng(2);
        std::normal_distribution<double> normal(0.0, 1.0);
        for (Index t = 0; t < data.cols(); ++t) {
            data(5, t) += 2e-11 * normal(rng);
        }
        data.row(9).setZero();

        BadChannelsMaxwellParams params;
        params.maxwell.origin = Vector3d(0.0, 0.0, 0.04);
        params.maxwell.int_order = 6;
        params.maxwell.ext_order = 2;
        params.duration = 1.0;
        params.min_count = 3;
        Expected<BadChannelsMaxwell> result = BadChannelsMaxwell::find(data, info, params);
        MNE_VERIFY(result.has_value());
        MNE_COMPARE(result->noisy, StringList{"MEG0006"});
        MNE_COMPARE(result->flat, StringList{"MEG0010"});
        MNE_COMPARE(result->ch_names.size(), static_cast<std::size_t>(102));
        MNE_COMPARE(result->bins.rows(), 5);
        MNE_COMPARE(result->scores_noisy.cols(), 5);
        MNE_VERIFY(result->scores_noisy(5, 0) > params.limit);
        MNE_VERIFY(std::isnan(result->scores_noisy(9, 0)));
        MNE_VERIFY(result->scores_flat(9, 0) < 1e-17);

        // Channels already bad are left out; a recording shorter than a chunk has no bad channels
        info.bads = {"MEG0006"};
        params.h_freq.reset();
        Expected<BadChannelsMaxwell> without = BadChannelsMaxwell::find(data, info, params);
        MNE_VERIFY(without.has_value());
        MNE_VERIFY(without->noisy.empty());
        MNE_VERIFY(std::isnan(without->scores_noisy(5, 0)));
        Expected<BadChannelsMaxwell> shortData = BadChannelsMaxwell::find(data.leftCols(500), info, params);
        MNE_VERIFY(shortData.has_value());
        MNE_VERIFY(shortData->noisy.empty() && shortData->flat.empty() && shortData->bins.rows() == 0);
    }

    void allFlatStops()
    {
        Info info = createSyntheticMegInfo(102);
        BadChannelsMaxwellParams params;
        params.maxwell.origin = Vector3d(0.0, 0.0, 0.04);
        params.maxwell.int_order = 6;
        params.maxwell.ext_order = 2;
        params.duration = 1.0;
        params.min_count = 1;
        params.h_freq.reset();
        Expected<BadChannelsMaxwell> result = BadChannelsMaxwell::find(MatrixXd::Zero(102, 3000), info, params);
        MNE_VERIFY(result.has_value());
        MNE_COMPARE(result->flat.size(), static_cast<std::size_t>(102));
        MNE_VERIFY(!BadChannelsMaxwell::find(MatrixXd::Zero(5, 3000), info, params).has_value());
        params.maxwell.int_order = 0;
        MNE_VERIFY(!BadChannelsMaxwell::find(MatrixXd::Zero(102, 3000), info, params).has_value());
    }
};

MNE_TEST_MAIN(TestDspBadChannelsMaxwell, MNE_TEST(findsNoisyAndFlatChannels), MNE_TEST(allFlatStops))
