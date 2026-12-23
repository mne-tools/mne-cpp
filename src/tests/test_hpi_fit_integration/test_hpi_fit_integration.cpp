//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     test_hpi_fit_integration.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     February, 2020
 * @brief     Integration tests for the HPI fitting
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <math.h>
#include <mne/io/io.h>
#include <mne/core/info.h>
#include <mne/core/dig_point_set.h>
#include <mne/inv/hpi/hpi_fit.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/math/matrix_io.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <iostream>
#include <vector>
#include <string>
#include <cmath>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestHPIFitIntegration
 *
 * @brief The TestHPIFitIntegration class provides hpi fit verifivcation tests
 *
 */
class TestHPIFitIntegration
{
public:
    TestHPIFitIntegration();

public:
    void initTestCase();
    void compareFrequencies();
    void compareTranslation();
    void compareRotation();
    void compareAngle();
    void compareMove();
    void compareDetect();
    void compareTime();
    void cleanupTestCase();

private:
    double dErrorTrans;
    double dErrorQuat;
    double dErrorTime;
    double dErrorAngle;
    double dErrorDetect;
    MatrixXd mRefPos;
    MatrixXd mHpiPos;
    MatrixXd mRefResult;
    MatrixXd mHpiResult;
    std::vector<int> vFreqs;
};

//=============================================================================================================

TestHPIFitIntegration::TestHPIFitIntegration()
: dErrorTrans(0.0003)
, dErrorQuat(0.002)
, dErrorTime(0.00000001)
, dErrorAngle(0.1)
, dErrorDetect(0.0)
{
}

//=============================================================================================================

void TestHPIFitIntegration::initTestCase()
{
    Log::info("Error Translation {}", dErrorTrans);
    Log::info("Error Quaternion {}", dErrorQuat);
    const std::filesystem::path t_fileIn = mne::path_from_utf8(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif");

    // Make sure test folder exists
    std::error_code error;
    std::filesystem::create_directory(t_fileIn.parent_path(), error);

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Read Raw and HPI fit >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // Setup for reading the raw data
    Raw raw;
    raw = read_raw_fif(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif").value();
    std::shared_ptr<Info> pInfo = std::make_shared<Info>(raw.info);

    // Only filter MEG channels
    RowVectorXi picks = raw.info.pick_types(true, false, false);
    RowVectorXd cals;

    mne::Transform devHeadT = pInfo->dev_head_t;

    // Set up the reading parameters
    fiff_int_t from;
    fiff_int_t to;
    fiff_int_t first = raw.first_samp;
    fiff_int_t last = raw.last_samp;
    MatrixXd mData, mTimes;

    float quantum_sec = 0.2f; //read and write in 200 ms junks
    fiff_int_t quantum = ceil(quantum_sec * pInfo->sfreq);

    // Read Quaternion File from maxfilter and calculated movements/rotations with python
    mne::Matrix<double> positions, results;
    const auto dir = mne::executable_dir().parent_path() / "resources/data/mne-cpp-test-data/Result";
    MNE_VERIFY(mne::read_matrix(positions, dir / "ref_hpiFit_pos.txt"));
    MNE_VERIFY(mne::read_matrix(results, dir / "ref_angle_move.txt"));
    MNE_VERIFY(positions.extent(0) > 0 && positions.extent(1) >= 7);
    MNE_VERIFY(results.extent(0) == positions.extent(0) && results.extent(1) >= 3);
    mRefPos = Eigen::Map<const MatrixXd>(positions.data_handle(), positions.extent(0), positions.extent(1));
    mRefResult = Eigen::Map<const MatrixXd>(results.data_handle(), results.extent(0), results.extent(1));
    mHpiResult = mRefResult;

    // define thresholds for big head movement detection
    float threshRot = 2.0f;
    float threshTrans = 0.002f;

    // Setup informations for HPI fit
    vFreqs = {154, 158, 161, 166};
    Eigen::MatrixXd mProjectors = Eigen::MatrixXd::Identity(pInfo->chs.size(), pInfo->chs.size());
    std::string sHPIResourceDir = mne::utf8_from_path(mne::executable_dir()) + "/HPIFittingDebug";

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    int iSampleFreq = pInfo->sfreq;
    int iLineFreq = pInfo->linefreq;
    HPIModelParameters hpiModelParameters(vFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          true);

    from = first + mRefPos(0, 0) * pInfo->sfreq;
    to = from + quantum;
    if (!raw.read_raw_segment(mData, mTimes, from, to)) {
        Log::critical("error during read_raw_segment");
    }

    Log::info("Order Frequecies: ...");
    hpiDataUpdater.prepareDataAndProjectors(mData, mProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();

    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    hpiModelParameters = HPIModelParameters(HPI.hpiFreqs,
                                            pInfo->sfreq,
                                            pInfo->linefreq,
                                            true);
    vFreqs = HPI.hpiFreqs;

    Log::info("[done]");

    for (int i = 0; i < mRefPos.rows(); i++) {
        from = first + mRefPos(i, 0) * pInfo->sfreq;
        to = from + quantum;
        if (to > last) {
            to = last;
        }

        if (!raw.read_raw_segment(mData, mTimes, from, to)) {
            Log::warning("error during read_raw_segment\n");
        }

        hpiDataUpdater.prepareDataAndProjectors(mData, mProjectors);
        const auto& matProjectedDataLoop = hpiDataUpdater.getProjectedData();
        const auto& matPreparedProjectorsLoop = hpiDataUpdater.getProjectors();
        HPI.fit(matProjectedDataLoop,
                matPreparedProjectorsLoop,
                hpiModelParameters,
                matCoilsHead);

        if (HPIFit::compareTransformation(devHeadT.trans, HPI.devHeadTrans.trans, threshRot, threshTrans)) {
            mHpiResult(i, 2) = 1;
        }

        HPIFit::storeHeadPosition(mRefPos(i, 0), HPI.devHeadTrans.trans, mHpiPos, HPI.GoF, HPI.errorDistances);
        mHpiResult(i, 0) = devHeadT.translation_to(HPI.devHeadTrans.trans);
        mHpiResult(i, 1) = devHeadT.angle_to(HPI.devHeadTrans.trans);
    }
}

//=============================================================================================================

void TestHPIFitIntegration::compareFrequencies()
{
    std::vector<int> vFreqRef{166, 154, 161, 158};
    MNE_VERIFY(vFreqRef == vFreqs);
}

//=============================================================================================================

void TestHPIFitIntegration::compareTranslation()
{
    RowVector3d vDiffTrans;
    vDiffTrans(0) = (mRefPos.col(4) - mHpiPos.col(4)).mean();
    vDiffTrans(1) = (mRefPos.col(5) - mHpiPos.col(5)).mean();
    vDiffTrans(2) = (mRefPos.col(6) - mHpiPos.col(6)).mean();
    Log::debug("ErrorTrans x: {}", std::abs(vDiffTrans(0)));
    Log::debug("ErrorTrans y: {}", std::abs(vDiffTrans(1)));
    Log::debug("ErrorTrans z: {}", std::abs(vDiffTrans(2)));
    MNE_VERIFY(std::abs(vDiffTrans(0)) < dErrorTrans);
    MNE_VERIFY(std::abs(vDiffTrans(1)) < dErrorTrans);
    MNE_VERIFY(std::abs(vDiffTrans(2)) < dErrorTrans);
}

//=============================================================================================================

void TestHPIFitIntegration::compareRotation()
{
    RowVector3d vDiffQuat;
    vDiffQuat(0) = (mRefPos.col(1) - mHpiPos.col(1)).mean();
    vDiffQuat(1) = (mRefPos.col(2) - mHpiPos.col(2)).mean();
    vDiffQuat(2) = (mRefPos.col(3) - mHpiPos.col(3)).mean();
    Log::debug("ErrorQuat q1: {}", std::abs(vDiffQuat(0)));
    Log::debug("ErrorQuat q2: {}", std::abs(vDiffQuat(1)));
    Log::debug("ErrorQuat q3: {}", std::abs(vDiffQuat(2)));
    MNE_VERIFY(std::abs(vDiffQuat(0)) < dErrorQuat);
    MNE_VERIFY(std::abs(vDiffQuat(1)) < dErrorQuat);
    MNE_VERIFY(std::abs(vDiffQuat(2)) < dErrorQuat);
}

//=============================================================================================================

void TestHPIFitIntegration::compareMove()
{
    float fDiffMove = (mRefResult.col(0) - mHpiResult.col(0)).mean();
    fDiffMove = std::abs(fDiffMove);

    Log::debug("DiffMove: [m] {}", fDiffMove);
    MNE_VERIFY(std::abs(fDiffMove) < dErrorTrans);
}

//=============================================================================================================

void TestHPIFitIntegration::compareAngle()
{
    float fDiffAngle = (mRefResult.col(1) - mHpiResult.col(1)).mean();
    fDiffAngle = std::abs(fDiffAngle);

    Log::debug("DiffAngle: [degree] {}", fDiffAngle);
    MNE_VERIFY(std::abs(fDiffAngle) < dErrorAngle);
}

//=============================================================================================================

void TestHPIFitIntegration::compareDetect()
{
    float fDiffCompare = (mRefResult.col(2) - mHpiResult.col(2)).mean();
    fDiffCompare = std::abs(fDiffCompare);

    Log::debug("DiffCompare: {}", fDiffCompare);
    MNE_VERIFY(std::abs(fDiffCompare) == dErrorDetect);
}

//=============================================================================================================

void TestHPIFitIntegration::compareTime()
{
    MatrixXd mDiff = MatrixXd::Zero(mRefPos.rows(), 1);
    mDiff.col(0) = mRefPos.col(0) - mHpiPos.col(0);
    float fDiffTime = mDiff.col(0).mean();

    Log::debug("ErrorTime: {}", fDiffTime);
    MNE_VERIFY(std::abs(fDiffTime) < dErrorTime);
}

//=============================================================================================================

void TestHPIFitIntegration::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestHPIFitIntegration, MNE_TEST(compareFrequencies), MNE_TEST(compareTranslation), MNE_TEST(compareRotation), MNE_TEST(compareAngle), MNE_TEST(compareMove), MNE_TEST(compareDetect), MNE_TEST(compareTime))
