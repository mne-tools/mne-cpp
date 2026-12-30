//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     test_core_covariance.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     April, 2017
 * @brief    Test for I/O of a Covariance
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/raw.h>
#include <mne/core/average_description.h>
#include <mne/core/constants.h>
#include <mne/math/matrix_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iostream>
#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

std::string sampleDataPath()
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample";
}

MatrixXi deriveStimEvents(const Raw& raw)
{
    int stimIdx = -1;
    for (int channelIndex = 0; channelIndex < raw.info.nchan; ++channelIndex) {
        if (raw.info.chs[channelIndex].kind == FIFFV_STIM_CH) {
            stimIdx = channelIndex;
            if (raw.info.ch_names[channelIndex] == "STI 014") {
                break;
            }
        }
    }

    if (stimIdx < 0) {
        return MatrixXi();
    }

    RowVectorXi picks(1);
    picks << stimIdx;

    MatrixXd stimData;
    MatrixXd stimTimes;
    if (!raw.read_raw_segment(stimData, stimTimes, raw.first_samp, raw.last_samp, picks) || stimData.rows() != 1) {
        return MatrixXi();
    }

    std::vector<Vector3i> detectedEvents;
    int previousValue = 0;
    for (int sampleOffset = 0; sampleOffset < stimData.cols(); ++sampleOffset) {
        const int currentValue = static_cast<int>(std::lround(stimData(0, sampleOffset)));
        if (currentValue != previousValue && currentValue != 0) {
            detectedEvents.push_back(Vector3i(raw.first_samp + sampleOffset,
                                              previousValue,
                                              currentValue));
        }
        previousValue = currentValue;
    }

    MatrixXi events(std::ssize(detectedEvents), 3);
    for (Eigen::Index row = 0; row < events.rows(); ++row) {
        events(row, 0) = detectedEvents.at(static_cast<std::size_t>(row))(0);
        events(row, 1) = detectedEvents.at(static_cast<std::size_t>(row))(1);
        events(row, 2) = detectedEvents.at(static_cast<std::size_t>(row))(2);
    }

    return events;
}

std::vector<int> uniqueEventCodes(const MatrixXi& events, int maxCodes = -1)
{
    std::vector<int> codes;
    for (int row = 0; row < events.rows(); ++row) {
        const int code = events(row, 2);
        if (code == 0 || std::ranges::contains(codes, code)) {
            continue;
        }

        codes.push_back(code);
        if (maxCodes > 0 && std::ssize(codes) >= maxCodes) {
            break;
        }
    }

    return codes;
}

}

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreCovariance
 *
 * @brief The TestCoreCovariance class provides covariance reading verification tests
 *
 */
class TestCoreCovariance
{
public:
    TestCoreCovariance();

public:
    void initTestCase();
    void compareData();
    void compareKind();
    void compareDiag();
    void compareDim();
    void compareNfree();
    void computeFromEpochs_sampleRaw();
    void computeFromEpochs_matchesPython_data();
    void computeFromEpochs_matchesPython();
    void saveRoundTrip_computedCovariance();
    void cleanupTestCase();

private:
    double dEpsilon;

    Covariance covLoaded;
    Covariance covResult;
};

//=============================================================================================================

TestCoreCovariance::TestCoreCovariance()
: dEpsilon(0.000001)
{
}

//=============================================================================================================

void TestCoreCovariance::initTestCase()
{
    Log::debug("Epsilon {}", dEpsilon);
    //Read the results produced with MNE-CPP
    covLoaded = read_cov(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif").value();

    //Read the result data produced with mne_matlab
    mne::Matrix<double> data;
    MNE_VERIFY(mne::read_matrix(data, mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref_data_sample_audvis-cov.dat"));
    MNE_COMPARE(data.extent(0), static_cast<std::size_t>(covLoaded.data.rows()));
    MNE_COMPARE(data.extent(1), static_cast<std::size_t>(covLoaded.data.cols()));
    covResult.data = Eigen::Map<const MatrixXd>(data.data_handle(), data.extent(0), data.extent(1));

    covResult.kind = 1;
    covResult.diag = 0;
    covResult.dim = 366;
    covResult.nfree = 15972;
}

//=============================================================================================================

void TestCoreCovariance::compareData()
{
    //Make the values a little bit bigger
    MatrixXd mDataDiff = covResult.data * 1000000 - covLoaded.data * 1000000;

    //    qDebug()<<"abs(covResult.data.sum()) "<<covResult.data.normalized().sum();
    //    qDebug()<<"abs(covLoaded.data.sum()) "<<covLoaded.data.normalized().sum();
    //    qDebug()<<"abs(mDataDiff.sum()) "<<abs(mDataDiff.sum());
    //    qDebug()<<"epsilon "<<epsilon;

    MNE_VERIFY(std::abs(mDataDiff.sum()) < dEpsilon);
}

//=============================================================================================================

void TestCoreCovariance::compareKind()
{
    MNE_VERIFY(covResult.kind == covLoaded.kind);
}

//=============================================================================================================

void TestCoreCovariance::compareDiag()
{
    MNE_VERIFY(covResult.diag == covLoaded.diag);
}

//=============================================================================================================

void TestCoreCovariance::compareDim()
{
    MNE_VERIFY(covResult.dim == covLoaded.dim);
}

//=============================================================================================================

void TestCoreCovariance::compareNfree()
{
    MNE_VERIFY(covResult.nfree == covLoaded.nfree);
}

//=============================================================================================================

void TestCoreCovariance::computeFromEpochs_sampleRaw()
{
    const std::filesystem::path rawFile = mne::path_from_utf8(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!std::filesystem::exists(rawFile)) {
        MNE_SKIP("Sample raw file not found");
    }

    Raw raw = read_raw_fif(sampleDataPath() + "/sample_audvis_trunc_raw.fif").value();
    const MatrixXi events = deriveStimEvents(raw);
    MNE_VERIFY(events.rows() > 0);

    const std::vector<int> codes = uniqueEventCodes(events, 4);
    MNE_VERIFY(!codes.empty());

    const Covariance cov = Covariance::compute_from_epochs(raw,
                                                           events,
                                                           codes,
                                                           -0.2f,
                                                           0.0f,
                                                           -0.2f,
                                                           0.0f,
                                                           true,
                                                           true);

    MNE_VERIFY(!cov.empty());
    MNE_COMPARE(cov.dim, raw.info.nchan);
    MNE_COMPARE(cov.data.rows(), static_cast<Index>(raw.info.nchan));
    MNE_COMPARE(cov.data.cols(), static_cast<Index>(raw.info.nchan));
    MNE_VERIFY(cov.nfree > 0);
}

//=============================================================================================================

void TestCoreCovariance::computeFromEpochs_matchesPython_data()
{
    // mne.compute_covariance(mne.Epochs(raw, find_events(raw), event_id=codes, tmin, tmax, baseline, proj=False,
    // reject) with events shifted by round(delay * sfreq), keep_sample_mean=not removeMean, method="empirical",
    // rank="full") (mne 1.11.0). C[MEG0113], C[EEG001], C[MEG0113,EEG001].
    mne::test::add_column<std::vector<int>>("codes");
    mne::test::add_column<float>("tmin");
    mne::test::add_column<float>("tmax");
    mne::test::add_column<bool>("baseline");
    mne::test::add_column<float>("bmax");
    mne::test::add_column<bool>("removeMean");
    mne::test::add_column<float>("delay");
    mne::test::add_column<int>("nfree");
    mne::test::add_column<Vector3d>("ref");
    mne::test::add_column<double>("eegReject");
    mne::test::new_row("baseline whole window") << std::vector<int>{1, 2} << -0.2f << 0.0f << true << 0.0f << true << 0.0f << 731
                                                << Vector3d(2.856341475350943e-23, 7.511984661709244e-10, 5.82138716385531e-17) << 0.0;
    mne::test::new_row("pre-stimulus baseline, mean kept") << std::vector<int>{3} << -0.1f << 0.1f << true << 0.0f << false << 0.0f << 365
                                                           << Vector3d(1.5669641496512997e-23, 6.454530953715647e-11, 2.74876829057775e-18) << 0.0;
    mne::test::new_row("no baseline, 50 ms delay") << std::vector<int>{1, 2, 3, 4} << -0.2f << 0.0f << false << 0.0f << true << 0.05f << 1402
                                                   << Vector3d(3.2099704227765737e-23, 1.7827298560087966e-09, 9.893502257084542e-17) << 0.0;
    // reject=dict(eeg=4.663142766920579e-05), the median EEG peak-to-peak
    // np.median(np.ptp(epochs.get_data(picks="eeg"), axis=2).max(axis=1)) of the 12 epochs: 6 of them kept
    mne::test::new_row("EEG rejection") << std::vector<int>{1, 2} << -0.2f << 0.0f << false << 0.0f << true << 0.0f << 365
                                        << Vector3d(2.0981312589354267e-23, 9.431970843797748e-11, -2.380880038072566e-18) << 4.663142766920579e-05;
}

void TestCoreCovariance::computeFromEpochs_matchesPython()
{
    MNE_FETCH(std::vector<int>, codes);
    MNE_FETCH(float, tmin);
    MNE_FETCH(float, tmax);
    MNE_FETCH(bool, baseline);
    MNE_FETCH(float, bmax);
    MNE_FETCH(bool, removeMean);
    MNE_FETCH(float, delay);
    MNE_FETCH(int, nfree);
    MNE_FETCH(Vector3d, ref);
    MNE_FETCH(double, eegReject);

    const std::filesystem::path rawFile = mne::path_from_utf8(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!std::filesystem::exists(rawFile)) {
        MNE_SKIP("Sample raw file not found");
    }
    Raw raw = read_raw_fif(sampleDataPath() + "/sample_audvis_trunc_raw.fif").value();
    const MatrixXi events = deriveStimEvents(raw);

    RejectionParams rej; // 0 turns a limit off; only the EEG one is under test
    rej.megGradReject = rej.megMagReject = rej.eegReject = rej.eogReject = 0.0f;
    rej.eegReject = static_cast<float>(eegReject);
    const Covariance cov = Covariance::compute_from_epochs(raw, events, codes, tmin, tmax, tmin, bmax, baseline, removeMean, 0, delay, eegReject > 0.0 ? &rej : nullptr);
    MNE_COMPARE(cov.nfree, nfree);
    const int i = mne::index_of(cov.names, "MEG 0113");
    const int e = mne::index_of(cov.names, "EEG 001");
    const Vector3d got(cov.data(i, i), cov.data(e, e), cov.data(i, e));
    for (int k = 0; k < 3; ++k)
        MNE_VERIFY2(std::abs(got[k] - ref[k]) <= 1e-6 * std::abs(ref[k]), std::format("entry {}: {:.17g} vs {:.17g}", k, got[k], ref[k]));
}

//=============================================================================================================

void TestCoreCovariance::saveRoundTrip_computedCovariance()
{
    const std::filesystem::path rawFile = mne::path_from_utf8(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!std::filesystem::exists(rawFile)) {
        MNE_SKIP("Sample raw file not found");
    }

    Raw raw = read_raw_fif(sampleDataPath() + "/sample_audvis_trunc_raw.fif").value();
    const MatrixXi events = deriveStimEvents(raw);
    MNE_VERIFY(events.rows() > 0);

    const std::vector<int> codes = uniqueEventCodes(events, 4);
    MNE_VERIFY(!codes.empty());

    const Covariance cov = Covariance::compute_from_epochs(raw,
                                                           events,
                                                           codes,
                                                           -0.2f,
                                                           0.0f,
                                                           -0.2f,
                                                           0.0f,
                                                           true,
                                                           true);
    MNE_VERIFY(!cov.empty());

    mne::TemporaryDirectory tempDir;
    MNE_VERIFY(tempDir.is_valid());

    const std::string outPath = mne::utf8_from_path(tempDir.file_path("computed-cov.fif"));
    MNE_VERIFY(write_cov(outPath, cov));

    const auto roundTrip = read_cov(outPath);
    MNE_VERIFY(roundTrip);
    MNE_VERIFY(!roundTrip->empty());
    MNE_COMPARE(roundTrip->dim, cov.dim);
    MNE_COMPARE(roundTrip->names, cov.names);
    MNE_VERIFY(roundTrip->data.isApprox(cov.data, 1e-9));

    // A raw file is FIFF but holds no covariance.
    const auto noCov = read_cov(mne::utf8_from_path(rawFile));
    MNE_VERIFY(!noCov);
    MNE_COMPARE(noCov.error().code, mne::ErrorCode::NotFound);
    MNE_VERIFY(std::string_view(noCov.error().what()).contains(mne::utf8_from_path(rawFile)));
    MNE_VERIFY_THROWS_EXCEPTION(mne::Error, read_cov(mne::utf8_from_path(rawFile)).value());
    const auto missing = read_cov(tempDir.file_path("missing-cov.fif"));
    MNE_VERIFY(!missing);
    MNE_COMPARE(missing.error().code, mne::ErrorCode::Io);
    const auto unwritable = write_cov(tempDir.file_path("no/dir/cov.fif"), cov);
    MNE_VERIFY(!unwritable);
    MNE_COMPARE(unwritable.error().code, mne::ErrorCode::Io);
}

//=============================================================================================================

void TestCoreCovariance::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestCoreCovariance, MNE_TEST(compareData), MNE_TEST(compareKind), MNE_TEST(compareDiag), MNE_TEST(compareDim), MNE_TEST(compareNfree), MNE_TEST(computeFromEpochs_sampleRaw), MNE_TEST_DATA(computeFromEpochs_matchesPython), MNE_TEST(saveRoundTrip_computedCovariance))
