//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ica_label.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for ICALabel (ICA component auto-classification).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/matrix.h>
#include <mne/ml/decoding/ica_label.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <random>
#include <numbers>
#include <format>
#include <vector>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

class TestICALabel
{
public:
    void initTestCase();
    void testEmptyInput();
    void testEogDetection();
    void testEcgDetection();
    void testBrainDefault();
    void testArtifactComponents();
    void testMaxAbsCorrelation();
    void testMuscleScore();
    void testLabelToString();
    void testNoReferences();
    void testMultipleArtifacts();
    void cleanupTestCase();

private:
    Matrix<double> m_sources;
    Matrix<double> m_eogRef;
    Matrix<double> m_ecgRef;
    double m_sFreq;
};

//=============================================================================================================

void TestICALabel::initTestCase()
{
    m_sFreq = 250.0;
    constexpr std::size_t nSamples = 500;

    std::mt19937 gen(42);
    std::normal_distribution<double> noise(0.0, 0.1);

    // Component 0: brain-like (10 Hz alpha)
    // Component 1: EOG-like (correlated with EOG ref)
    // Component 2: ECG-like (correlated with ECG ref)
    m_sources = Matrix<double>(3, nSamples);
    m_eogRef = Matrix<double>(1, nSamples);
    m_ecgRef = Matrix<double>(1, nSamples);

    for (std::size_t t = 0; t < nSamples; ++t) {
        const double time = static_cast<double>(t) / m_sFreq;
        m_sources[0, t] = std::sin(2.0 * std::numbers::pi * 10.0 * time) + noise(gen);
        m_eogRef[0, t] = std::sin(2.0 * std::numbers::pi * 0.5 * time) + noise(gen) * 0.1;
        m_sources[1, t] = m_eogRef[0, t] * 2.0 + noise(gen) * 0.05;
        m_ecgRef[0, t] = std::sin(2.0 * std::numbers::pi * 1.2 * time) + noise(gen) * 0.1;
        m_sources[2, t] = m_ecgRef[0, t] * 1.5 + noise(gen) * 0.05;
    }
}

//=============================================================================================================

void TestICALabel::testEmptyInput()
{
    const ICALabel labels = ICALabel::classify({}, m_eogRef, m_ecgRef, m_sFreq);
    MNE_COMPARE(labels.size(), std::size_t(0));
    MNE_VERIFY(labels.artifactComponents().empty());
}

//=============================================================================================================

void TestICALabel::testEogDetection()
{
    const ICALabel labels = ICALabel::classify(m_sources, m_eogRef, m_ecgRef, m_sFreq);
    MNE_COMPARE(labels.size(), std::size_t(3));

    // Component 1 should be classified as EOG
    MNE_COMPARE(labels.labels()[1], ICAComponentLabel::Eog);
    MNE_VERIFY(labels.confidences()[1] > 0.3);
}

//=============================================================================================================

void TestICALabel::testEcgDetection()
{
    const ICALabel labels = ICALabel::classify(m_sources, m_eogRef, m_ecgRef, m_sFreq);

    // Component 2 should be classified as ECG
    MNE_COMPARE(labels.labels()[2], ICAComponentLabel::Ecg);
    MNE_VERIFY(labels.confidences()[2] > 0.3);
}

//=============================================================================================================

void TestICALabel::testBrainDefault()
{
    const ICALabel labels = ICALabel::classify(m_sources, m_eogRef, m_ecgRef, m_sFreq);

    // Component 0 (10 Hz alpha) should be brain
    MNE_COMPARE(labels.labels()[0], ICAComponentLabel::Brain);
}

//=============================================================================================================

void TestICALabel::testArtifactComponents()
{
    const ICALabel labels = ICALabel::classify(m_sources, m_eogRef, m_ecgRef, m_sFreq);
    const std::vector<int> artifacts = labels.artifactComponents();

    // Should find components 1 (EOG) and 2 (ECG) as artifacts
    MNE_COMPARE(artifacts, std::vector<int>({1, 2}));
}

//=============================================================================================================

void TestICALabel::testMaxAbsCorrelation()
{
    const double source[]{1, 2, 3, 4};
    // Column-major: a constant channel and a negatively correlated step.
    const double values[]{7, 1, 7, 1, 7, 0, 7, 0};
    const MatrixView<const double> ref(values, 2, 4);
    const double corr = ICALabel::maxAbsCorrelation(source, ref);
    MNE_VERIFY(std::abs(corr - 2.0 / std::sqrt(5.0)) < 1e-14);
    MNE_COMPARE(ICALabel::maxAbsCorrelation(source, MatrixView<const double>(values, 2, 3)), 0.0);
    const std::vector<double> constant(2000, 0.1);
    MNE_COMPARE(ICALabel::maxAbsCorrelation(constant, MatrixView<const double>(constant.data(), 1, constant.size())), 0.0);
}

//=============================================================================================================

void TestICALabel::testMuscleScore()
{
    // Low-frequency signal should have low muscle score
    std::vector<double> lowFreq(500);
    for (int i = 0; i < 500; ++i)
        lowFreq[i] = std::sin(2.0 * std::numbers::pi * 5.0 * i / 250.0);

    double score = ICALabel::muscleScore(lowFreq, 250.0);
    MNE_VERIFY2(score < 0.5, std::format("Muscle score {} >= 0.5 for low freq", score));
    // Sample variance 4/3, mean squared second difference 4.
    const double pulse[]{0, 2, 2, 0};
    MNE_VERIFY(std::abs(ICALabel::muscleScore(pulse, 250.0) - 0.5) < 1e-14);
}

//=============================================================================================================

void TestICALabel::testLabelToString()
{
    MNE_COMPARE(ICALabel::labelToString(ICAComponentLabel::Brain), std::string("brain"));
    MNE_COMPARE(ICALabel::labelToString(ICAComponentLabel::Eog), std::string("eog"));
    MNE_COMPARE(ICALabel::labelToString(ICAComponentLabel::Ecg), std::string("ecg"));
    MNE_COMPARE(ICALabel::labelToString(ICAComponentLabel::Muscle), std::string("muscle"));
    MNE_COMPARE(ICALabel::labelToString(ICAComponentLabel::Other), std::string("other"));
}

//=============================================================================================================

void TestICALabel::testNoReferences()
{
    const ICALabel labels = ICALabel::classify(m_sources, {}, {}, m_sFreq);

    // Without references, all should be brain or other (no EOG/ECG detection possible)
    for (const ICAComponentLabel label : labels.labels()) {
        MNE_VERIFY(label != ICAComponentLabel::Eog);
        MNE_VERIFY(label != ICAComponentLabel::Ecg);
    }
}

//=============================================================================================================

void TestICALabel::testMultipleArtifacts()
{
    // Create data with 2 EOG components
    Matrix<double> sources(4, 500);
    for (std::size_t t = 0; t < 500; ++t) {
        double time = static_cast<double>(t) / m_sFreq;
        sources[0, t] = std::sin(2.0 * std::numbers::pi * 10.0 * time); // brain
        sources[1, t] = m_eogRef[0, t] * 3.0;                           // EOG 1
        sources[2, t] = m_eogRef[0, t] * -2.5;                          // EOG 2 (anti-correlated)
        sources[3, t] = m_ecgRef[0, t] * 2.0;                           // ECG
    }

    const ICALabel labels = ICALabel::classify(sources, m_eogRef, m_ecgRef, m_sFreq);
    const std::vector<int> artifacts = labels.artifactComponents();
    MNE_COMPARE(artifacts, std::vector<int>({1, 2, 3}));
    MNE_COMPARE(labels.labels()[2], ICAComponentLabel::Eog);
    MNE_VERIFY(std::abs(labels.confidences()[2] - 1.0) < 1e-14);
}

//=============================================================================================================

void TestICALabel::cleanupTestCase()
{
}

MNE_TEST_MAIN(TestICALabel, MNE_TEST(testEmptyInput), MNE_TEST(testEogDetection), MNE_TEST(testEcgDetection), MNE_TEST(testBrainDefault), MNE_TEST(testArtifactComponents), MNE_TEST(testMaxAbsCorrelation), MNE_TEST(testMuscleScore), MNE_TEST(testLabelToString), MNE_TEST(testNoReferences), MNE_TEST(testMultipleArtifacts))
