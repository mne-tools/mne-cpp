//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_noise_whitener.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests NoiseWhitener, which whitens a forward solution and its data before RAP-MUSIC.
 *
 * On the 'Left Auditory' average, the noise covariance (regularised with 0.1 for every channel type, as the
 * RAP-MUSIC examples do) and the MEG+EEG forward solution of mne-cpp-test-data, whose channels are named "MEG0113"
 * where the measurement has "MEG 0113": the whitened channels are the good channels all three share, matched by
 * same_channel(), in the order of the forward solution; the whitener turns the prepared noise
 * covariance into a projection of the rank compute_whitener reports (identity on the signal space); the whitened
 * gain matrix and data are exactly the products the examples formed before, also for data whose rows are in
 * another order; and input without the channels is an error.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/channel_name.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inv_convenience.h>
#include <mne/inv/noise_whitener.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <ranges>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

/** A file of mne-cpp-test-data. */
std::filesystem::path test_data(const char* path)
{
    return (QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/") + QString::fromUtf8(path)).toStdU16String();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestInvNoiseWhitener
 *
 * @brief Tests NoiseWhitener on the sample average, noise covariance and forward solution.
 */
class TestInvNoiseWhitener : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testChannels();
    void testWhitensNoise();
    void testSameAsExamples();
    void testErrors();

private:
    Evoked m_evoked;
    Covariance m_noiseCov;
    Forward m_fwd;
};

//=============================================================================================================

void TestInvNoiseWhitener::initTestCase()
{
    m_evoked = read_evoked(test_data("MEG/sample/sample_audvis-ave.fif"), 0, {{-0.2f, 0.0f}}).value();
    m_noiseCov = read_cov(test_data("MEG/sample/sample_audvis-cov.fif")).value().regularize(m_evoked.info, 0.1, 0.1, 0.1, true);
    m_fwd = Forward(test_data("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"));
    QVERIFY(!m_fwd.empty());
}

//=============================================================================================================

void TestInvNoiseWhitener::testChannels()
{
    const auto whitener = NoiseWhitener::compute(m_fwd, m_noiseCov, m_evoked.info);
    QVERIFY2(whitener.has_value(), whitener ? "" : whitener.error().what());
    const StringList& channels = whitener->channels();
    QVERIFY(!channels.empty());
    QCOMPARE(whitener->matrix().rows(), static_cast<Index>(channels.size()));
    QCOMPARE(whitener->matrix().cols(), static_cast<Index>(channels.size()));
    // Good channels of all three, in the order of the forward solution
    auto previous = m_fwd.sol.row_names.begin();
    for (const std::string& name : channels) {
        const auto at = std::ranges::find(m_fwd.sol.row_names, name);
        QVERIFY(at != m_fwd.sol.row_names.end() && at >= previous);
        previous = at;
        QVERIFY(has_channel(m_evoked.info.ch_names, name) && !has_channel(m_evoked.info.bads, name));
        QVERIFY(has_channel(m_noiseCov.names, name) && !has_channel(m_noiseCov.bads, name));
    }
    std::size_t expected = 0;
    for (const std::string& name : m_fwd.sol.row_names) {
        const bool good = has_channel(m_evoked.info.ch_names, name) && !has_channel(m_evoked.info.bads, name) &&
            has_channel(m_noiseCov.names, name) && !has_channel(m_noiseCov.bads, name);
        expected += good ? 1 : 0;
    }
    QCOMPARE(channels.size(), expected);
    QVERIFY(!m_evoked.info.bads.empty() && channels.size() < m_fwd.sol.row_names.size());
}

//=============================================================================================================

void TestInvNoiseWhitener::testWhitensNoise()
{
    const NoiseWhitener whitener = NoiseWhitener::compute(m_fwd, m_noiseCov, m_evoked.info).value();
    const Covariance prepared = m_noiseCov.prepare_noise_cov(m_evoked.info, whitener.channels());
    const int rank = compute_whitener(prepared).second;
    // The whitened noise covariance is a projection of that rank: identity on the space the whitener keeps
    MatrixXd covariance = prepared.data;
    if (prepared.eig.size() > 0 && prepared.eigvec.size() > 0) {
        covariance = prepared.eigvec.transpose() * prepared.eig.asDiagonal() * prepared.eigvec;
    }
    const MatrixXd whitened = whitener.matrix() * covariance * whitener.matrix().transpose();
    QVERIFY((whitened * whitened - whitened).cwiseAbs().maxCoeff() < 1e-6);
    QVERIFY(std::abs(whitened.trace() - rank) < 1e-6 * rank);
    qInfo("%zu channels whitened to rank %d", whitener.channels().size(), rank);
}

//=============================================================================================================

void TestInvNoiseWhitener::testSameAsExamples()
{
    const NoiseWhitener whitener = NoiseWhitener::compute(m_fwd, m_noiseCov, m_evoked.info).value();

    // What ex_inverse_rap_music computed before NoiseWhitener, with the names matched as the library matches them
    StringList channels;
    for (const std::string& name : m_fwd.sol.row_names) {
        if (has_channel(m_evoked.info.ch_names, name) && !has_channel(m_evoked.info.bads, name) && has_channel(m_noiseCov.names, name) &&
            !has_channel(m_noiseCov.bads, name)) {
            channels.push_back(name);
        }
    }
    const MatrixXd matrix = compute_whitener(m_noiseCov.prepare_noise_cov(m_evoked.info, channels)).first;
    Forward expectedFwd = m_fwd.pick_channels(channels);
    Evoked expectedEvoked = m_evoked.pick_channels(channels);
    expectedFwd.sol.data = matrix * expectedFwd.sol.data;
    expectedEvoked.data = matrix * expectedEvoked.data;

    QVERIFY(whitener.channels() == channels);
    QVERIFY(whitener.matrix() == matrix);
    const Forward whitenedFwd = whitener.apply(m_fwd).value();
    const Evoked whitenedEvoked = whitener.apply(m_evoked).value();
    QVERIFY(whitenedFwd.sol.row_names == channels && whitenedFwd.sol.data == expectedFwd.sol.data);
    QVERIFY(std::ranges::equal(whitenedEvoked.info.ch_names, channels, [](const std::string& a, const std::string& b) { return same_channel(a, b); }));
    QVERIFY(whitenedEvoked.data == expectedEvoked.data);

    // Data whose rows are in reverse order, with channels that are not whitened, give the same whitened rows
    StringList reversed = m_evoked.info.ch_names;
    std::ranges::reverse(reversed);
    const MatrixXd data = m_evoked.data.colwise().reverse();
    const MatrixXd whitenedData = whitener.apply(data, reversed).value();
    QCOMPARE(whitenedData.rows(), static_cast<Index>(channels.size()));
    QVERIFY(whitenedData == expectedEvoked.data);
}

//=============================================================================================================

void TestInvNoiseWhitener::testErrors()
{
    // No channel in common with the noise covariance
    Covariance foreign = m_noiseCov;
    for (std::string& name : foreign.names) {
        name += "-foreign";
    }
    const auto none = NoiseWhitener::compute(m_fwd, foreign, m_evoked.info);
    QVERIFY(!none && none.error().code == ErrorCode::InvalidArgument);

    const NoiseWhitener whitener = NoiseWhitener::compute(m_fwd, m_noiseCov, m_evoked.info).value();
    // A forward solution and evoked data without the EEG channels
    const auto meg = whitener.apply(m_fwd.pick_types(true, false));
    QVERIFY(!meg && meg.error().code == ErrorCode::InvalidArgument);
    StringList megNames;
    for (const std::string& name : m_evoked.info.ch_names) {
        if (!name.starts_with("EEG")) {
            megNames.push_back(name);
        }
    }
    QVERIFY(!whitener.apply(m_evoked.pick_channels(megNames)).has_value());
    // Data rows without names, or without a whitened channel
    QVERIFY(!whitener.apply(m_evoked.data, StringList(m_evoked.info.ch_names.begin(), m_evoked.info.ch_names.end() - 1)).has_value());
    StringList renamed = m_evoked.info.ch_names;
    renamed[static_cast<std::size_t>(channel_index(renamed, whitener.channels().front()))] = "MEG 9999";
    QVERIFY(!whitener.apply(m_evoked.data, renamed).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestInvNoiseWhitener)
#include "test_inv_noise_whitener.moc"
