//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     test_hpi_fit.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.9
 * @date     February, 2020
 * @brief     Test for fitHpi function in inverse library.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/base/string_utils.h>
#include <mne/base/log.h>
#include <math.h>
#include <mne/io/io.h>
#include <mne/core/info.h>
#include <mne/core/dig_point_set.h>
#include <mne/inv/hpi/hpi_fit.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/inv/hpi/hpi_sensor_set.h>
#include <mne/fwd/compute/sensor_coil_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iostream>
#include <memory>
#include <vector>
#include <cstddef>
#include <cstring>
#include <new>
#include <filesystem>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestHPIFit
 *
 * @brief The TestHPIFit class provides hpi fit verifivcation tests
 *
 */
class TestHPIFit
{
public:
    TestHPIFit();

public:
    void initTestCase(); // run once at the very beginning
    void init();         // run before each test
    void testFit_dimensions_dataAndProjectors();
    void testFit_dimensions_nCoils();
    void testFit_dimensions_emptyData();
    void testFit_dimensions_dataAndSensors();
    void testFit_basic_gof();      // test with advanced model and projectors
    void testFit_advanced_gof();   // compare gof to specified value
    void testFit_basic_error();    // compare error to specified value
    void testFit_advanced_error(); // compare error to specified value
    void testCheckForUpdate();
    void testFindOrder(); // test with all possible frequency oders
    void testThreeCoilRegistration();
    void testFitResultStartsWithoutMovement();
    void cleanupTestCase(); // clean-up at the end

private:
    Raw m_raw;
    std::shared_ptr<Info> m_pInfo;
    MatrixXd m_matData;
    double dErrorTol;
    double dErrorEqualTol;
    double dLocalizationErrorTol;
    double dGofTol;
    MatrixXd m_matProjectors;
    std::vector<int> vFreqs;
};

//=============================================================================================================

TestHPIFit::TestHPIFit()
{
    dErrorEqualTol = 0.0000001;
    dErrorTol = 0.0001;
    dLocalizationErrorTol = 3.0; // mm
    dGofTol = 0.88;
}

//=============================================================================================================

void TestHPIFit::initTestCase()
{
    const std::filesystem::path t_fileIn = mne::path_from_utf8(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif");

    // Make sure test folder exists
    std::error_code error;
    std::filesystem::create_directory(t_fileIn.parent_path(), error);

    // Setup for reading the raw data
    m_raw = read_raw_fif(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif").value();
    m_pInfo = std::make_shared<Info>(m_raw.info);

    // read data segment (200 samples)
    int iBuffer = 200;
    MatrixXd matTimes;
    if (!m_raw.read_raw_segment(m_matData, matTimes, m_raw.first_samp, m_raw.first_samp + iBuffer - 1)) {
        Log::critical("error during read_raw_segment");
    }

    // Use SSP + SGM + calibration
    m_matProjectors = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());

    //Do a copy here because we are going to change the activity flags of the SSP's
    Info infoTemp = *(m_pInfo.get());

    //Turn on all SSP
    for (int i = 0; i < std::ssize(infoTemp.projs); ++i) {
        infoTemp.projs[i].active = true;
    }

    //Create the projector for all SSP's on
    infoTemp.make_projector(m_matProjectors);

    //set columns of matrix to zero depending on bad channels indexes
    for (std::int32_t j = 0; j < static_cast<int>(infoTemp.bads.size()); ++j) {
        m_matProjectors.col(mne::index_of(infoTemp.ch_names, infoTemp.bads.at(j))).setZero();
    }
}

//=============================================================================================================

void TestHPIFit::init()
{
    // run at beginning of each test
    m_pInfo = std::make_shared<Info>(m_raw.info);
}

//=============================================================================================================

void TestHPIFit::testFit_dimensions_dataAndProjectors()
{
    HPIModelParameters hpiModelParameters;
    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());

    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto matPreparedProjectors = MatrixXd::Zero(306, 306);
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    ScopedLogCapture capture;
    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "HPIFit::fit - Projector and data dimensions do not match. Returning."), capture.dump().c_str());

    MNE_VERIFY(HPI.errorDistances.empty());
}

//=============================================================================================================

void TestHPIFit::testFit_dimensions_nCoils()
{
    HPIModelParameters hpiModelParameters;
    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());

    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    ScopedLogCapture capture;
    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "HPIFit::fit - Number of coils and hpi digitizers do not match. Returning."), capture.dump().c_str());

    MNE_VERIFY(HPI.errorDistances.empty());
}

//=============================================================================================================

void TestHPIFit::testFit_dimensions_emptyData()
{
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = true;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);
    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    ScopedLogCapture capture;
    HPI.fit(MatrixXd(),
            MatrixXd(),
            hpiModelParameters,
            matCoilsHead);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "HPIFit::fit - No data or Projectors passed. Returning."), capture.dump().c_str());

    MNE_VERIFY(HPI.errorDistances.empty());
}

//=============================================================================================================

void TestHPIFit::testFit_dimensions_dataAndSensors()
{
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = true;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());

    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    hpiDataUpdater.checkForUpdate(m_pInfo);

    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    ScopedLogCapture capture;
    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "HPIFit::fit - Number of channels in sensors and data do not match. Returning."), capture.dump().c_str());

    MNE_VERIFY(HPI.errorDistances.empty());
}

//=============================================================================================================

void TestHPIFit::testFit_basic_gof()
{
    /// prepare
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = true;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);

    VectorXd vecGoF = HPI.GoF;

    /// Assert
    double meanGoF = vecGoF.mean();
    MNE_VERIFY(meanGoF > dGofTol);
}

//=============================================================================================================

void TestHPIFit::testFit_advanced_gof()
{
    /// prepare
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = false;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);

    VectorXd vecGoF = HPI.GoF;

    /// Assert
    double meanGoF = vecGoF.mean();
    MNE_VERIFY(meanGoF > dGofTol);
}

//=============================================================================================================

void TestHPIFit::testFit_basic_error()
{
    /// prepare
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = true;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);

    std::vector<double> vecError = HPI.errorDistances;

    /// assert
    double dLocalizationErrorMean = 1000.0 * std::accumulate(vecError.begin(), vecError.end(), .0) / vecError.size();
    MNE_VERIFY(dLocalizationErrorMean < dLocalizationErrorTol);
}

//=============================================================================================================

void TestHPIFit::testFit_advanced_error()
{
    /// prepare
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = false;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);

    std::vector<double> vecError = HPI.errorDistances;

    /// assert
    double dLocalizationErrorMean = 1000.0 * std::accumulate(vecError.begin(), vecError.end(), .0) / vecError.size();
    MNE_VERIFY(dLocalizationErrorMean < dLocalizationErrorTol);
}

//=============================================================================================================

void TestHPIFit::testCheckForUpdate()
{
    /// prepare
    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = false;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());

    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    hpiDataUpdater.checkForUpdate(m_pInfo);

    HPI.checkForUpdate(hpiDataUpdater.getSensors());

    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    HPI.fit(matProjectedData,
            matPreparedProjectors,
            hpiModelParameters,
            matCoilsHead);

    std::vector<double> vecError = HPI.errorDistances;

    /// assert
    double dLocalizationErrorMean = 1000.0 * std::accumulate(vecError.begin(), vecError.end(), .0) / vecError.size();
    MNE_VERIFY(dLocalizationErrorMean < dLocalizationErrorTol);
}

//=============================================================================================================

void TestHPIFit::testFindOrder()
{
    /// prepare
    std::vector<int> vecFreqsActual01 = {154, 158, 161, 166};
    std::vector<int> vecFreqsActual02 = {158, 154, 161, 166};
    std::vector<int> vecFreqsActual03 = {161, 154, 158, 166};
    std::vector<int> vecFreqsActual04 = {154, 161, 158, 166};
    std::vector<int> vecFreqsActual05 = {158, 161, 154, 166};
    std::vector<int> vecFreqsActual06 = {161, 158, 154, 166};
    std::vector<int> vecFreqsActual07 = {161, 158, 166, 154};
    std::vector<int> vecFreqsActual08 = {158, 161, 166, 154};
    std::vector<int> vecFreqsActual09 = {166, 161, 158, 154};
    std::vector<int> vecFreqsActual10 = {161, 166, 158, 154};
    std::vector<int> vecFreqsActual11 = {158, 166, 161, 154};
    std::vector<int> vecFreqsActual12 = {166, 158, 161, 154};
    std::vector<int> vecFreqsActual13 = {166, 154, 161, 158};
    std::vector<int> vecFreqsActual14 = {154, 166, 161, 158};
    std::vector<int> vecFreqsActual15 = {161, 166, 154, 158};
    std::vector<int> vecFreqsActual16 = {166, 161, 154, 158};
    std::vector<int> vecFreqsActual17 = {154, 161, 166, 158};
    std::vector<int> vecFreqsActual18 = {161, 154, 166, 158};
    std::vector<int> vecFreqsActual19 = {158, 154, 166, 161};
    std::vector<int> vecFreqsActual20 = {154, 158, 166, 161};
    std::vector<int> vecFreqsActual21 = {166, 158, 154, 161};
    std::vector<int> vecFreqsActual22 = {158, 166, 154, 161};
    std::vector<int> vecFreqsActual23 = {154, 166, 158, 161};
    std::vector<int> vecFreqsActual24 = {166, 154, 158, 161};

    std::vector<int> vecFreqsExpected = {166, 154, 161, 158};
    std::vector<bool> vecResultExpected(24, true);

    /// act
    HPIDataUpdater hpiDataUpdater = HPIDataUpdater(m_pInfo);
    HPIFit HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiDataUpdater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();


    int iSampleFreq = m_pInfo->sfreq;
    int iLineFreq = m_pInfo->linefreq;
    std::vector<int> vecHpiFreqs = {166, 154, 161, 158};
    bool bBasic = false;
    HPIModelParameters hpiModelParameters(vecHpiFreqs,
                                          iSampleFreq,
                                          iLineFreq,
                                          bBasic);

    hpiModelParameters = HPIModelParameters(vecFreqsActual01, iSampleFreq, iLineFreq, bBasic);
    std::vector<bool> vecResultActual;
    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual01, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);
    const VectorXd reorderedGoF = HPI.GoF;

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual02, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual03, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual04, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual05, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual06, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual07, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual08, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual09, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual10, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual11, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual12, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual13, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);
    // Starting in digitized order must give the same per-coil scores as matching the measured tones.
    MNE_VERIFY(HPI.GoF.isApprox(reorderedGoF, dErrorEqualTol));

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual14, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual15, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual16, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual17, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual18, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual19, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual20, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual21, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual22, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual23, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    HPI = HPIFit(hpiDataUpdater.getSensors());
    hpiModelParameters = HPIModelParameters(vecFreqsActual24, iSampleFreq, iLineFreq, bBasic);
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true);
    vecResultActual.push_back(vecFreqsExpected == HPI.hpiFreqs);

    /// assert
    MNE_VERIFY(vecResultExpected == vecResultActual);
}

//=============================================================================================================

void TestHPIFit::testThreeCoilRegistration()
{
    HPIDataUpdater updater(m_pInfo);
    updater.prepareDataAndProjectors(m_matData, m_matProjectors);
    const MatrixXd head = updater.getHpiDigitizer()(std::vector<int>{0, 1, 3}, Eigen::placeholders::all);
    const HPIModelParameters model({166, 154, 158}, m_pInfo->sfreq, m_pInfo->linefreq, false);
    HPIFit fit(updater.getSensors());
    fit.fit(updater.getProjectedData(), updater.getProjectors(), model, head);

    // Even for a noisy, off-centre triangle the rigid least-squares fit must map its centroid exactly.
    MNE_COMPARE(fit.fittedCoils.size(), std::size_t{3});
    Vector3f centroid = Vector3f::Zero();
    for (const auto& coil : fit.fittedCoils) {
        centroid += Vector3f(coil.r[0], coil.r[1], coil.r[2]) / 3.0F;
    }
    const Matrix3f rotation = fit.devHeadTrans.trans.topLeftCorner<3, 3>();
    const Vector3f placed = rotation * centroid + fit.devHeadTrans.trans.topRightCorner<3, 1>();
    MNE_VERIFY(std::abs(rotation.determinant() - 1.0F) < 1e-6F);
    MNE_VERIFY((placed.cast<double>() - head.colwise().mean().transpose()).norm() < 1e-7);
}

//=============================================================================================================

void TestHPIFit::testFitResultStartsWithoutMovement()
{
    // Construct over 0xFF bytes so a member the constructor skips cannot read as zero by chance
    alignas(HPIFit) std::byte storage[sizeof(HPIFit)];
    std::memset(storage, 0xFF, sizeof storage);
    const auto* result = new (storage) HPIFit;
    MNE_VERIFY(!result->bIsLargeHeadMovement);
    MNE_COMPARE(result->fHeadMovementDistance, 0.0f);
    MNE_COMPARE(result->fHeadMovementAngle, 0.0f);
    result->~HPIFit();
}

//=============================================================================================================

void TestHPIFit::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN

//=============================================================================================================

MNE_TEST_MAIN(TestHPIFit, MNE_TEST(testFit_dimensions_dataAndProjectors), MNE_TEST(testFit_dimensions_nCoils), MNE_TEST(testFit_dimensions_emptyData), MNE_TEST(testFit_dimensions_dataAndSensors), MNE_TEST(testFit_basic_gof), MNE_TEST(testFit_advanced_gof), MNE_TEST(testFit_basic_error), MNE_TEST(testFit_advanced_error), MNE_TEST(testCheckForUpdate), MNE_TEST(testFindOrder), MNE_TEST(testThreeCoilRegistration), MNE_TEST(testFitResultStartsWithoutMovement))
