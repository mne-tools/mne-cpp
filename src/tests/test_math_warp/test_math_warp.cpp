// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <mne/base/temporary_directory.h>
#include <mne/math/warp.h>

#include <cmath>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <vector>

using namespace mne;

namespace
{
Matrix<float> points(std::initializer_list<Vec3<float>> rows)
{
    Matrix<float> result(rows.size(), 3);
    std::size_t i = 0;
    for (const auto& row : rows) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            result[i, axis] = row[axis];
        }
        ++i;
    }
    return result;
}

bool same_positions(MatrixView<const float> actual, MatrixView<const float> expected, float tolerance = 1e-6f)
{
    if (actual.extents() != expected.extents()) {
        return false;
    }
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (!(std::abs(actual.data_handle()[i] - expected.data_handle()[i]) < tolerance)) {
            return false;
        }
    }
    return true;
}
} // namespace

class TestMathWarp
{
public:
    void testIdentityWarp()
    {
        const auto landmarks = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}});
        const auto vertices = points({{0.5f, 0.5f, 0}, {0, 0.5f, 0.5f}, {0.5f, 0, 0.5f}});
        const auto result = Warp().calculate(landmarks, landmarks, vertices);
        MNE_VERIFY(same_positions(result, vertices));
    }

    void testTranslationWarp()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        const auto destination = points({{1, 0, 0}, {2, 0, 0}, {1, 1, 0}, {1, 0, 1}});
        const auto vertices = points({{0.5f, 0.5f, 0}, {0.2f, 0.3f, 0.4f}});
        const auto expected = points({{1.5f, 0.5f, 0}, {1.2f, 0.3f, 0.4f}});
        const auto result = Warp().calculate(source, destination, vertices);
        MNE_VERIFY(same_positions(result, expected));
    }

    void testNonAffinePlacement()
    {
        // Six MRI landmarks in metres. Raise both x poles by 4 mm, lower both y poles by 4 mm.
        constexpr float a = 0.08f;
        constexpr float bump = 0.004f;
        const auto source = points({{a, 0, 0}, {-a, 0, 0}, {0, a, 0}, {0, -a, 0}, {0, 0, a}, {0, 0, -a}});
        const auto destination = points({{a, 0, bump}, {-a, 0, bump}, {0, a, -bump}, {0, -a, -bump}, {0, 0, a}, {0, 0, -a}});

        // For U(r)=r the weights (+1,+1,-1,-1,0,0) have zero sum and first moments.
        // The signed sum of distances is a(2-2√2) at an x pole and a(2-√5) halfway to it.
        const float lift = bump * (2.0f - std::sqrt(5.0f)) / (2.0f - 2.0f * std::sqrt(2.0f));
        const auto interior = points({{a / 2, 0, 0}, {0, -a / 2, 0}});
        const auto expected = points({{a / 2, 0, lift}, {0, -a / 2, -lift}});

        // Borrow the first surface as the source; the second must still use the original landmarks.
        std::vector<Matrix<float>> surfaces{source, interior};
        Warp warp;
        warp.calculate(surfaces.front(), destination, surfaces);
        MNE_VERIFY(same_positions(surfaces[0], destination, 1e-7f));
        MNE_VERIFY(same_positions(surfaces[1], expected, 1e-7f));
        const auto single = warp.calculate(source, destination, interior);
        MNE_VERIFY(same_positions(single, expected, 1e-7f));
    }

    void testCoplanarLandmarks()
    {
        // An out-of-plane slope is undetermined, but the on-plane translation is unique.
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
        const auto destination = points({{0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}});
        const auto vertices = points({{0.2f, 0.3f, 0}});
        const auto expected = points({{0.2f, 0.3f, 1}});
        const auto result = Warp().calculate(source, destination, vertices);
        MNE_VERIFY(same_positions(result, expected));
    }

    void testCalculateIdentity()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        const auto vertices = points({{0.1f, 0.2f, 0.3f}, {0.4f, 0.5f, 0.6f}, {0.7f, 0.8f, 0.9f}});
        std::vector<Matrix<float>> surfaces{vertices};
        Warp().calculate(source, source, surfaces);
        MNE_VERIFY(same_positions(surfaces[0], vertices));
    }

    void testCalculateTranslation()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        const auto destination = points({{1, 0, 0}, {2, 0, 0}, {1, 1, 0}, {1, 0, 1}});
        std::vector<Matrix<float>> surfaces{points({{0.5f, 0.5f, 0.5f}})};
        Warp().calculate(source, destination, surfaces);
        const auto expected = points({{1.5f, 0.5f, 0.5f}});
        MNE_VERIFY(same_positions(surfaces[0], expected));
    }

    void testCalculateList()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        const auto first = points({{0.1f, 0.2f, 0.3f}, {0.4f, 0.5f, 0.6f}, {0.7f, 0.8f, 0.9f}});
        const auto second = points({{0.5f, 0.5f, 0.5f}, {0.2f, 0.2f, 0.2f}});
        std::vector<Matrix<float>> surfaces{first, second, Matrix<float>(0, 3)};
        Warp().calculate(source, source, surfaces);
        MNE_COMPARE(surfaces.size(), std::size_t{3});
        MNE_VERIFY(same_positions(surfaces[0], first));
        MNE_VERIFY(same_positions(surfaces[1], second));
        MNE_COMPARE(surfaces[2].extent(0), std::size_t{0});
        MNE_COMPARE(surfaces[2].extent(1), std::size_t{3});
    }

    void testInvalidDimensions()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        const auto destination = points({{1, 0, 0}, {2, 0, 0}, {1, 1, 0}, {1, 0, 1}});
        const Matrix<float> wrongColumns(4, 2), wrongRows(3, 3);
        Warp warp;
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, warp.calculate(source, wrongRows, source));
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, warp.calculate(source, destination, wrongColumns));
        std::vector<Matrix<float>> surfaces{source, wrongColumns};
        MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, warp.calculate(source, destination, surfaces));
        MNE_VERIFY(same_positions(surfaces.front(), source));
    }

    void testReadsLmMetres()
    {
        // Create a temp electrode file
        const mne::TemporaryDirectory dir("test_math_warp");
        const std::filesystem::path tmpFile = dir.file_path("electrodes.txt");
        std::ofstream out(tmpFile);
        MNE_VERIFY(out.is_open());
        out << "3\n";
        out << "Fp1 -0.0309 0.0838 -0.0017\n";
        out << "Fp2 0.0303 0.0838 -0.0017\n";
        out << "F3 -0.0537 0.0556 0.0404\n";
        out.close();

        Warp warp;
        const auto electrodes = warp.readsLm(tmpFile.string());
        const auto expected = points({{-0.0309f, 0.0838f, -0.0017f}, {0.0303f, 0.0838f, -0.0017f}, {-0.0537f, 0.0556f, 0.0404f}});
        MNE_VERIFY(same_positions(electrodes, expected, 1e-7f));
    }

    void testReadsLmStdString()
    {
        const mne::TemporaryDirectory dir("test_math_warp");
        const std::filesystem::path tmpFile = dir.file_path("electrodes.txt");
        std::ofstream out(tmpFile);
        MNE_VERIFY(out.is_open());
        out << "2\n";
        out << "E1 1.0 2.0 3.0\n";
        out << "E2 4.0 5.0 6.0\n";
        out.close();

        Warp warp;
        const auto electrodes = warp.readsLm(tmpFile.string());
        const auto expected = points({{1, 2, 3}, {4, 5, 6}});
        MNE_VERIFY(same_positions(electrodes, expected, 1e-7f));

        std::ofstream(tmpFile, std::ios::app) << "E3 7 8 9\n";
        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, warp.readsLm(tmpFile.string()));
    }

    void testScalingWarp()
    {
        const auto source = points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}});
        const auto destination = points({{0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {0, 0, 2}, {2, 2, 2}});
        const auto vertices = points({{0.5f, 0.5f, 0.5f}});
        const auto result = Warp().calculate(source, destination, vertices);
        const auto expected = points({{1, 1, 1}});
        MNE_VERIFY(same_positions(result, expected));
    }
};

MNE_TEST_MAIN(TestMathWarp, MNE_TEST(testIdentityWarp), MNE_TEST(testTranslationWarp), MNE_TEST(testNonAffinePlacement), MNE_TEST(testCoplanarLandmarks), MNE_TEST(testCalculateIdentity), MNE_TEST(testCalculateTranslation), MNE_TEST(testCalculateList), MNE_TEST(testInvalidDimensions), MNE_TEST(testReadsLmMetres), MNE_TEST(testReadsLmStdString), MNE_TEST(testScalingWarp))
