// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <Eigen/Dense>
#include <mne/base/temporary_directory.h>
#include <mne/math/warp.h>

#include <cmath>
#include <fstream>
#include <vector>

using namespace mne;
using namespace Eigen;

class TestMathWarp
{
public:
    void testIdentityWarp()
    {
        // When source and destination landmarks are the same, warp should be identity
        MatrixXf landmarks(5, 3);
        landmarks << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1;
        MatrixXf vertices(3, 3);
        vertices << 0.5f, 0.5f, 0.0f,
            0.0f, 0.5f, 0.5f,
            0.5f, 0.0f, 0.5f;

        Warp warp;
        MatrixXf result = warp.calculate(landmarks, landmarks, vertices);
        MNE_COMPARE(result.rows(), 3);
        MNE_COMPARE(result.cols(), 3);
        // Result should be close to vertices
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                MNE_VERIFY(std::abs(result(i, j) - vertices(i, j)) < 0.01f);
            }
        }
    }

    void testTranslationWarp()
    {
        // Shift all landmarks by +1 in X
        MatrixXf sLm(4, 3);
        sLm << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        MatrixXf dLm = sLm;
        dLm.col(0).array() += 1.0f;

        MatrixXf vertices(2, 3);
        vertices << 0.5f, 0.5f, 0.0f,
            0.2f, 0.3f, 0.4f;

        Warp warp;
        MatrixXf result = warp.calculate(sLm, dLm, vertices);
        MNE_COMPARE(result.rows(), 2);
        // X coordinates should be shifted by ~1
        for (int i = 0; i < 2; ++i) {
            MNE_VERIFY(std::abs(result(i, 0) - (vertices(i, 0) + 1.0f)) < 0.5f);
        }
    }

    void testNonAffinePlacement()
    {
        // Six MRI landmarks in metres. Raise both x poles by 4 mm, lower both y poles by 4 mm.
        constexpr float a = 0.08f;
        constexpr float bump = 0.004f;
        MatrixXf source(6, 3);
        source << a, 0, 0, -a, 0, 0, 0, a, 0, 0, -a, 0, 0, 0, a, 0, 0, -a;
        MatrixXf destination = source;
        destination.col(2) += (VectorXf(6) << bump, bump, -bump, -bump, 0, 0).finished();

        // For U(r)=r the weights (+1,+1,-1,-1,0,0) have zero sum and first moments.
        // The signed sum of distances is a(2-2√2) at an x pole and a(2-√5) halfway to it.
        const float lift = bump * (2.0f - std::sqrt(5.0f)) / (2.0f - 2.0f * std::sqrt(2.0f));
        MatrixXf interior(2, 3);
        interior << a / 2, 0, 0, 0, -a / 2, 0;
        MatrixXf expected = interior;
        expected(0, 2) = lift;
        expected(1, 2) = -lift;

        std::vector<MatrixXf> surfaces{source, interior};
        Warp warp;
        warp.calculate(source, destination, surfaces);
        MNE_VERIFY((surfaces[0] - destination).cwiseAbs().maxCoeff() < 1e-7f);
        MNE_VERIFY((surfaces[1] - expected).cwiseAbs().maxCoeff() < 1e-7f);
    }

    void testCalculateIdentity()
    {
        // When source and destination landmarks are the same,
        // warp should be approximately identity
        MatrixXf sLm(4, 3);
        sLm << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        MatrixXf dLm = sLm; // identity warp

        std::vector<MatrixXf> vertList;
        MatrixXf v1(3, 3);
        v1 << 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f;
        vertList.push_back(v1);

        Warp warp;
        warp.calculate(sLm, dLm, vertList);
        // After identity warp, vertices should be close to original
        MNE_COMPARE(vertList[0].rows(), 3);
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                MNE_VERIFY(std::abs(vertList[0](i, j) - v1(i, j)) < 0.1f);
            }
        }
    }

    void testCalculateTranslation()
    {
        // When destination landmarks are shifted, vertices should shift too
        MatrixXf sLm(4, 3);
        sLm << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        MatrixXf dLm(4, 3);
        dLm << 1, 0, 0, 2, 0, 0, 1, 1, 0, 1, 0, 1; // shifted +1 in x

        std::vector<MatrixXf> vertList;
        MatrixXf v1(1, 3);
        v1 << 0.5f, 0.5f, 0.5f;
        vertList.push_back(v1);

        Warp warp;
        warp.calculate(sLm, dLm, vertList);
        // The result should be shifted approximately +1 in x
        MNE_VERIFY(vertList[0](0, 0) > 1.0f);
    }

    void testCalculateList()
    {
        MatrixXf sLm(4, 3);
        sLm << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        MatrixXf dLm = sLm;

        std::vector<MatrixXf> vertList;
        MatrixXf v1(3, 3);
        v1 << 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f;
        MatrixXf v2(2, 3);
        v2 << 0.5f, 0.5f, 0.5f, 0.2f, 0.2f, 0.2f;
        vertList.push_back(v1);
        vertList.push_back(v2);

        Warp warp;
        warp.calculate(sLm, dLm, vertList);
        MNE_COMPARE(vertList.size(), std::size_t{2});
        MNE_COMPARE(vertList[0].rows(), 3);
        MNE_COMPARE(vertList[1].rows(), 2);
    }

    void testReadsLmQString()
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
        MatrixXf electrodes = warp.readsLm(tmpFile.string());
        MNE_COMPARE(electrodes.rows(), 3);
        MNE_COMPARE(electrodes.cols(), 3);
        MNE_VERIFY(std::abs(electrodes(0, 0) - (-0.0309f)) < 0.001f);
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
        MatrixXf electrodes = warp.readsLm(tmpFile.string());
        MNE_COMPARE(electrodes.rows(), 2);
        MNE_COMPARE(electrodes.cols(), 3);
        MNE_VERIFY(std::abs(electrodes(1, 2) - 6.0f) < 0.001f);
    }

    void testScalingWarp()
    {
        // Scale by factor 2: dLm = 2 * sLm
        MatrixXf sLm(5, 3);
        sLm << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1;
        MatrixXf dLm = sLm * 2.0f;

        MatrixXf vertices(1, 3);
        vertices << 0.5f, 0.5f, 0.5f;

        Warp warp;
        MatrixXf result = warp.calculate(sLm, dLm, vertices);
        // Result should be approximately (1,1,1)
        for (int j = 0; j < 3; ++j) {
            MNE_VERIFY(std::abs(result(0, j) - 1.0f) < 0.5f);
        }
    }
};

MNE_TEST_MAIN(TestMathWarp, MNE_TEST(testIdentityWarp), MNE_TEST(testTranslationWarp), MNE_TEST(testNonAffinePlacement), MNE_TEST(testCalculateIdentity), MNE_TEST(testCalculateTranslation), MNE_TEST(testCalculateList), MNE_TEST(testReadsLmQString), MNE_TEST(testReadsLmStdString), MNE_TEST(testScalingWarp))
