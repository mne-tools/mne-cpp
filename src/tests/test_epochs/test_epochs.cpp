//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_epochs.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for Epochs (epoch convenience utilities).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/epochs.h>
#include <mne/core/evoked.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <cmath>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestEpochs
{
public:
    void initTestCase();
    void testFixedLengthBasic();
    void testFixedLengthCount();
    void testFixedLengthOverlap();
    void testFixedLengthDropLast();
    void testFixedLengthKeepLast();
    void testConcatenate();
    void testAverage();
    void testToMatrixList();
    void testTimestamps();
    void testEmptyInput();
    void testInvalidParams();
    void testFixedLengthMatchesMnePython_data();
    void testFixedLengthMatchesMnePython();
    void cleanupTestCase();

private:
    MatrixXd m_data;
    double m_sFreq;
    int m_nCh;
    int m_nTimes;
};

//=============================================================================================================

void TestEpochs::initTestCase()
{
    m_nCh = 4;
    m_sFreq = 100.0;
    m_nTimes = 1000; // 10 seconds

    // Create simple ramp data for easy verification
    m_data = MatrixXd(m_nCh, m_nTimes);
    for (int ch = 0; ch < m_nCh; ++ch)
        m_data.row(ch) = RowVectorXd::LinSpaced(m_nTimes, 0.0, 9.99);
}

//=============================================================================================================

void TestEpochs::testFixedLengthMatchesMnePython_data()
{
    // Reference values produced by mne.make_fixed_length_epochs(RawArray(x), duration, overlap) (mne 1.11) with
    // x = [arange(n), -arange(n)]: epoch count, samples per epoch and each epoch's first sample;
    // mne.concatenate_epochs([epochs, epochs]) keeps the order.
    mne::test::add_column<double>("sfreq");
    mne::test::add_column<int>("n");
    mne::test::add_column<double>("duration");
    mne::test::add_column<double>("overlap");
    mne::test::add_column<int>("samples");
    mne::test::add_column<std::vector<int>>("starts");
    mne::test::new_row("1 s, 0.3 s overlap") << 100.0 << 450 << 1.0 << 0.3 << 100 << std::vector<int>{0, 70, 140, 210, 280, 350};
    mne::test::new_row("0.5 s at 250 Hz") << 250.0 << 1000 << 0.5 << 0.0 << 125 << std::vector<int>{0, 125, 250, 375, 500, 625, 750, 875};
    mne::test::new_row("0.73 s, 0.25 s overlap") << 100.0 << 333 << 0.73 << 0.25 << 73 << std::vector<int>{0, 48, 96, 144, 192, 240};
}

//=============================================================================================================

void TestEpochs::testFixedLengthMatchesMnePython()
{
    MNE_FETCH(double, sfreq);
    MNE_FETCH(int, n);
    MNE_FETCH(double, duration);
    MNE_FETCH(double, overlap);
    MNE_FETCH(int, samples);
    MNE_FETCH(std::vector<int>, starts);

    MatrixXd x(2, n);
    x.row(0) = RowVectorXd::LinSpaced(n, 0.0, n - 1.0);
    x.row(1) = -x.row(0);
    const std::vector<EpochData> epochs = Epochs::makeFixedLengthEpochs(x, sfreq, duration, overlap);
    MNE_COMPARE(epochs.size(), starts.size());
    for (int e = 0; e < std::ssize(epochs); ++e) {
        MNE_COMPARE(epochs[e].data.cols(), Eigen::Index(samples));
        MNE_COMPARE(epochs[e].data(0, 0), double(starts[e]));
        MNE_COMPARE(epochs[e].data(1, samples - 1), -double(starts[e] + samples - 1));
    }
    const std::vector<EpochData> both = Epochs::concatenateEpochs({epochs, epochs});
    MNE_COMPARE(both.size(), 2 * starts.size());
    MNE_COMPARE(both[starts.size()].data, epochs[0].data);
}

//=============================================================================================================

void TestEpochs::testFixedLengthBasic()
{
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0);

    // 10 seconds / 2 second epochs = 5 epochs
    MNE_COMPARE(epochs.size(), 5);

    // Each epoch should have 200 samples
    for (const auto& ep : epochs) {
        MNE_COMPARE(static_cast<int>(ep.data.rows()), m_nCh);
        MNE_COMPARE(static_cast<int>(ep.data.cols()), 200);
    }
}

//=============================================================================================================

void TestEpochs::testFixedLengthCount()
{
    // 10 seconds, 3 second epochs → 3 full epochs, remainder dropped
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 3.0);
    MNE_COMPARE(epochs.size(), 3);
}

//=============================================================================================================

void TestEpochs::testFixedLengthOverlap()
{
    // 10 seconds, 2 second epochs, 1 second overlap → step = 1 second
    // Epochs: 0-2, 1-3, 2-4, 3-5, 4-6, 5-7, 6-8, 7-9, 8-10 = 9 epochs
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0, 1.0);
    MNE_COMPARE(epochs.size(), 9);
}

//=============================================================================================================

void TestEpochs::testFixedLengthDropLast()
{
    // 10 seconds, 3 second epochs, drop last (default)
    auto epochsDrop = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 3.0, 0.0, true);
    MNE_COMPARE(epochsDrop.size(), 3);
}

//=============================================================================================================

void TestEpochs::testFixedLengthKeepLast()
{
    // 10 seconds, 3 second epochs, keep last
    auto epochsKeep = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 3.0, 0.0, false);
    MNE_COMPARE(epochsKeep.size(), 4); // 3 full + 1 partial

    // Last epoch should be shorter (100 samples = 1 second)
    MNE_COMPARE(static_cast<int>(epochsKeep.back().data.cols()), 100);
}

//=============================================================================================================

void TestEpochs::testConcatenate()
{
    auto set1 = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0);
    auto set2 = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 5.0);

    std::vector<std::vector<EpochData>> sets;
    sets.push_back(set1);
    sets.push_back(set2);

    auto combined = Epochs::concatenateEpochs(sets);
    MNE_COMPARE(combined.size(), set1.size() + set2.size());
}

//=============================================================================================================

void TestEpochs::testAverage()
{
    // Create epochs with known values
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0);

    Evoked evoked = Epochs::averageEpochs(epochs, m_sFreq);
    MNE_COMPARE(static_cast<int>(evoked.data.rows()), m_nCh);
    MNE_COMPARE(static_cast<int>(evoked.data.cols()), 200);
    MNE_VERIFY(evoked.data.allFinite());

    // Verify evoked metadata
    MNE_COMPARE(evoked.nave, epochs.size());
    MNE_COMPARE(evoked.aspect_kind, static_cast<std::int32_t>(FIFFV_ASPECT_AVERAGE));
    MNE_COMPARE(evoked.comment, std::string("Average"));

    // Verify times vector
    MNE_COMPARE(static_cast<int>(evoked.times.size()), 200);
    MNE_VERIFY(std::abs(evoked.times(0) - static_cast<float>(epochs[0].tmin)) < 1e-5f);
}

//=============================================================================================================

void TestEpochs::testToMatrixList()
{
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0);
    auto matrices = Epochs::toMatrixList(epochs);

    MNE_COMPARE(matrices.size(), epochs.size());
    for (int i = 0; i < std::ssize(matrices); ++i) {
        MNE_COMPARE(matrices[i].rows(), epochs[i].data.rows());
        MNE_COMPARE(matrices[i].cols(), epochs[i].data.cols());
    }
}

//=============================================================================================================

void TestEpochs::testTimestamps()
{
    auto epochs = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0);

    // First epoch: 0.0 to ~1.99
    MNE_VERIFY(std::abs(epochs[0].tmin - 0.0) < 1e-10);

    // Second epoch starts at 2.0 seconds
    MNE_VERIFY(std::abs(epochs[1].tmin - 2.0) < 1e-10);

    // Third epoch starts at 4.0 seconds
    MNE_VERIFY(std::abs(epochs[2].tmin - 4.0) < 1e-10);
}

//=============================================================================================================

void TestEpochs::testEmptyInput()
{
    MatrixXd empty;
    auto epochs = Epochs::makeFixedLengthEpochs(empty, m_sFreq, 2.0);
    MNE_VERIFY(epochs.empty());
}

//=============================================================================================================

void TestEpochs::testInvalidParams()
{
    // Zero duration
    auto e1 = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 0.0);
    MNE_VERIFY(e1.empty());

    // Negative sFreq
    auto e2 = Epochs::makeFixedLengthEpochs(m_data, -1.0, 2.0);
    MNE_VERIFY(e2.empty());

    // Overlap >= duration
    auto e3 = Epochs::makeFixedLengthEpochs(m_data, m_sFreq, 2.0, 3.0);
    MNE_VERIFY(e3.empty());
}

//=============================================================================================================

void TestEpochs::cleanupTestCase()
{
}

MNE_TEST_MAIN(TestEpochs, MNE_TEST(testFixedLengthBasic), MNE_TEST(testFixedLengthCount), MNE_TEST(testFixedLengthOverlap), MNE_TEST(testFixedLengthDropLast), MNE_TEST(testFixedLengthKeepLast), MNE_TEST(testConcatenate), MNE_TEST(testAverage), MNE_TEST(testToMatrixList), MNE_TEST(testTimestamps), MNE_TEST(testEmptyInput), MNE_TEST(testInvalidParams), MNE_TEST_DATA(testFixedLengthMatchesMnePython))
