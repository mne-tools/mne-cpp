//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_riemannian_mdm.cpp
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Closed-form affine-invariant geometry and supervised drift tests for Riemannian MDM.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/ml/decoding/riemannian_mdm.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <stdexcept>

using mne::RiemannianMDM;

namespace
{

using Matrix = std::array<double, 4>;

bool close_to(std::span<const double> actual, const Matrix& expected)
{
    return std::ranges::equal(actual, expected, [](double a, double b) { return std::abs(a - b) < 1e-9; });
}

} // namespace

class TestRiemannianMDM
{
public:
    void geometricMeansAndLabels()
    {
        RiemannianMDM model;
        model.fit(std::array{1., 0., 0., 4., 9., 0., 0., 9., 16., 0., 0., 1., 64., 0., 0., 64.}, 2, std::array{7, -3, 7, 42});
        MNE_VERIFY(close_to(model.classMean(7), {4., 0., 0., 2.}));
        const Matrix query{2., 0., 0., 8.};
        const auto distances = model.distances(query);
        MNE_VERIFY(std::abs(distances.at(7) - std::hypot(std::log(0.5), std::log(4.0))) < 1e-10);
        MNE_COMPARE(model.predict(query), -3);
        MNE_COMPARE(model.predict(Matrix{50., 0., 0., 50.}), 42);
        MNE_COMPARE(model.predict(Matrix{5., 0., 0., 2.}), 7);
        model.fit(std::array{1e-24, 1e-24}, 1, std::array{7, -3});
        MNE_COMPARE(model.predict(std::array{1e-24}), -3);
    }

    void noncommutingGeodesic()
    {
        // Apply the same shear [[1,1],[0,1]] by congruence to diag(1,4), diag(9,1) and their
        // geometric midpoint diag(3,2). Distances must be unchanged although A B != B A.
        const Matrix a{5., 4., 4., 4.};
        const Matrix b{10., 1., 1., 1.};
        const Matrix midpoint{5., 2., 2., 2.};
        const double length = std::hypot(std::log(9.), std::log(4.));
        RiemannianMDM model;
        model.fit(std::array{5., 4., 4., 4., 10., 1., 1., 1., 5., 4., 4., 4.}, 2, std::array{2, 2, 5});
        MNE_VERIFY(close_to(model.classMean(2), midpoint));
        MNE_COMPARE(model.predict(midpoint), 2);
        MNE_COMPARE(model.predict(a), 5);
        MNE_VERIFY(std::abs(model.distances(b).at(5) - length) < 1e-10);
        MNE_VERIFY(std::abs(model.distances(a).at(2) - 0.5 * length) < 1e-10);
        model.updateSupervised(b, 5, 0.25);
        MNE_VERIFY(std::abs(model.distances(b).at(5) - 0.75 * length) < 1e-10);
        MNE_VERIFY(close_to(model.classMean(2), midpoint));
        model.updateSupervised(b, 5, 1.0);
        MNE_VERIFY(std::ranges::equal(model.classMean(5), b));
    }

    void threeWayMean()
    {
        // Rotate diag(4,1/4) by 0 and +/-60 degrees. The traceless logarithms cancel at I,
        // unlike the arithmetic mean (17/8 I) or a sequence of pairwise running means.
        const double off = 15.0 * std::sqrt(3.0) / 16.0;
        RiemannianMDM model;
        model.fit(std::array{4., 0., 0., 0.25, 1.1875, off, off, 3.0625, 1.1875, -off, -off, 3.0625, 2., 0., 0., 2.}, 2, std::array{9, 9, 9, 1});
        const Matrix identity{1., 0., 0., 1.};
        MNE_VERIFY(close_to(model.classMean(9), identity));
        MNE_COMPARE(model.predict(identity), 9);
    }

    void supervisedDriftAndReplay()
    {
        RiemannianMDM calibration;
        calibration.fit(std::array{1., 16.}, 1, std::array{3, 8});
        const RiemannianMDM frozen = calibration;
        RiemannianMDM adaptive = frozen;
        RiemannianMDM replay = frozen;
        const std::array stream{8., 128., 7., 112., 9., 144., 8., 128.};
        const std::array labels{3, 8, 3, 8, 3, 8, 3, 8};
        int frozenCorrect = 0;
        int adaptiveCorrect = 0;
        std::array<int, stream.size()> predictions{};
        for (std::size_t i = 0; i < stream.size(); ++i) {
            const std::array trial{stream[i]};
            frozenCorrect += frozen.predict(trial) == labels[i];
            predictions[i] = adaptive.predict(trial);
            adaptiveCorrect += predictions[i] == labels[i];
            adaptive.updateSupervised(trial, labels[i], 0.5);
            if (i == 0) {
                MNE_COMPARE(predictions[i], 8);
                MNE_COMPARE(adaptive.classMean(3).front(), std::sqrt(8.));
                MNE_COMPARE(adaptive.classMean(8).front(), 16.);
            }
        }
        MNE_COMPARE(frozenCorrect, 4);
        MNE_COMPARE(adaptiveCorrect, 7);
        MNE_COMPARE(frozen.classMean(3).front(), 1.);
        MNE_COMPARE(frozen.classMean(8).front(), 16.);
        for (std::size_t i = 0; i < stream.size(); ++i) {
            const std::array trial{stream[i]};
            MNE_COMPARE(replay.predict(trial), predictions[i]);
            replay.updateSupervised(trial, labels[i], 0.5);
        }
        const double before = replay.classMean(3).front();
        replay.updateSupervised(std::array{200.}, 3, 0.0);
        MNE_VERIFY(replay.classMean(3).front() == before);
        MNE_VERIFY(std::ranges::equal(replay.classMean(3), adaptive.classMean(3)));
        MNE_VERIFY(std::ranges::equal(replay.classMean(8), adaptive.classMean(8)));
    }

    void transactionalRejection()
    {
        RiemannianMDM model;
        const Matrix a{1., 0., 0., 1.};
        const Matrix b{4., 0., 0., 4.};
        MNE_VERIFY_THROWS_EXCEPTION(std::logic_error, static_cast<void>(model.predict(a)));
        MNE_VERIFY_THROWS_EXCEPTION(std::logic_error, model.updateSupervised(a, 1, 0.5));
        const std::array labels{1, 2};
        model.fit(std::array{1., 0., 0., 1., 4., 0., 0., 4.}, 2, labels);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        for (const Matrix& bad : {Matrix{1., 1., 1., 1.}, Matrix{1., 2., 2., 1.}, Matrix{1., 1., 0., 1.}, Matrix{nan, 0., 0., 1.}, Matrix{1., inf, inf, 1.}}) {
            MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(model.predict(bad)));
            MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.updateSupervised(bad, 1, 0.5));
            MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.fit(std::array{3., 0., 0., 3., bad[0], bad[1], bad[2], bad[3]}, 2, labels));
        }
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.fit({}, 0, {}));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.fit(a, std::numeric_limits<std::size_t>::max(), labels));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.fit(a, 2, labels));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.fit(std::array{2., 3.}, 1, std::array{4, 4}));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.updateSupervised(a, 99, 0.5));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.updateSupervised(std::array{3.}, 1, 0.5));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(model.predict({})));
        for (double step : {-0.1, 1.1, inf, nan}) {
            MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, model.updateSupervised(b, 1, step));
        }
        // Both values are SPD, but their relative spectrum exceeds the representable range.
        MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, model.fit(std::array{3., 1e-200, 1e200}, 1, std::array{1, 2, 2}));
        MNE_VERIFY(std::ranges::equal(model.classMean(1), a));
        MNE_VERIFY(std::ranges::equal(model.classMean(2), b));
        MNE_COMPARE(model.predict(a), 1);
        MNE_COMPARE(model.predict(b), 2);
    }
};

MNE_TEST_MAIN(TestRiemannianMDM, MNE_TEST(geometricMeansAndLabels), MNE_TEST(noncommutingGeodesic), MNE_TEST(threeWayMean), MNE_TEST(supervisedDriftAndReplay), MNE_TEST(transactionalRejection))
