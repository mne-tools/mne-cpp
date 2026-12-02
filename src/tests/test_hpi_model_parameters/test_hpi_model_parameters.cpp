//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2022-2026 MNE-CPP Authors
 *
 * @file     test_hpi_model_parameters.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.9
 * @date     February, 2022
 * @brief     Test the HPIModelParameters class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/inv/hpi/hpi_model_parameters.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QtTest>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestHPIModelParameters
 *
 * @brief The TestFiffRWR class provides read write read fiff verification tests
 *
 */
class TestHPIModelParameters : public QObject
{
    Q_OBJECT

public:
    TestHPIModelParameters();

private slots:
    void initTestCase();
    void testDefaultConsturctor();
    void testConstructor();
    void testConstructor_basicModel();
    void testCopyConstructor();
    void testCopyAssignment();
    void testCompare_equal();
    void testCompare_notequal();

    // add other compareFunctions here
    void cleanupTestCase();

private:
};

//=============================================================================================================

TestHPIModelParameters::TestHPIModelParameters()
{
}

//=============================================================================================================

void TestHPIModelParameters::initTestCase()
{
    // test your function here
}

//=============================================================================================================

void TestHPIModelParameters::testDefaultConsturctor()
{
    int iExpectedSampleFreq = 0;
    int iExpectedLineFreq = 0;
    std::vector<int> vecExpectedHpiFreqs;
    int iExpectedNHpiCoils = 0;
    bool bExpectedBasic = true;

    HPIModelParameters actualHpiModelParameters;
    QVERIFY2(actualHpiModelParameters.vecHpiFreqs() == vecExpectedHpiFreqs, "HPI frequencies do not match.");
    QVERIFY2(actualHpiModelParameters.iNHpiCoils() == iExpectedNHpiCoils, "Number of coils does not match.");
    QVERIFY2(actualHpiModelParameters.iSampleFreq() == iExpectedSampleFreq, "Sampling frequency does not match.");
    QVERIFY2(actualHpiModelParameters.iLineFreq() == iExpectedLineFreq, "Line frequency does not match.");
    QVERIFY2(actualHpiModelParameters.bBasic() == bExpectedBasic, "Model selection does not match.");
}

//=============================================================================================================

void TestHPIModelParameters::testConstructor()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 2;
    int iExpectedNHpiCoils = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};
    bool bExpectedBasic = false;

    HPIModelParameters actualHpiModelParameters(vecExpectedHpiFreqs,
                                                iExpectedSampleFreq,
                                                iExpectedLineFreq,
                                                bExpectedBasic);

    QVERIFY2(actualHpiModelParameters.vecHpiFreqs() == vecExpectedHpiFreqs, "HPI frequencies do not match.");
    QVERIFY2(actualHpiModelParameters.iNHpiCoils() == iExpectedNHpiCoils, "Number of coils does not match.");
    QVERIFY2(actualHpiModelParameters.iSampleFreq() == iExpectedSampleFreq, "Sampling frequency does not match.");
    QVERIFY2(actualHpiModelParameters.iLineFreq() == iExpectedLineFreq, "Line frequency does not match.");
    QVERIFY2(actualHpiModelParameters.bBasic() == bExpectedBasic, "Model selection does not match.");
}

//=============================================================================================================

void TestHPIModelParameters::testConstructor_basicModel()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 0;
    int iExpectedNHpiCoils = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};
    bool bExpectedBasic = true;

    HPIModelParameters actualHpiModelParameters(vecExpectedHpiFreqs,
                                                iExpectedSampleFreq,
                                                iExpectedLineFreq,
                                                false);

    QVERIFY2(actualHpiModelParameters.vecHpiFreqs() == vecExpectedHpiFreqs, "HPI frequencies do not match.");
    QVERIFY2(actualHpiModelParameters.iNHpiCoils() == iExpectedNHpiCoils, "Number of coils does not match.");
    QVERIFY2(actualHpiModelParameters.iSampleFreq() == iExpectedSampleFreq, "Sampling frequency does not match.");
    QVERIFY2(actualHpiModelParameters.iLineFreq() == iExpectedLineFreq, "Line frequency does not match.");
    QVERIFY2(actualHpiModelParameters.bBasic() == bExpectedBasic, "Model selection does not match.");
}

//=============================================================================================================

void TestHPIModelParameters::testCopyConstructor()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};
    bool bExpectedBasic = true;

    HPIModelParameters expectedHpiModelParameters(vecExpectedHpiFreqs,
                                                  iExpectedSampleFreq,
                                                  iExpectedLineFreq,
                                                  bExpectedBasic);

    HPIModelParameters actualHpiModelParameters(expectedHpiModelParameters);

    QVERIFY(expectedHpiModelParameters == actualHpiModelParameters);
}

//=============================================================================================================

void TestHPIModelParameters::testCopyAssignment()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};
    bool bExpectedBasic = true;

    HPIModelParameters expectedHpiModelParameters(vecExpectedHpiFreqs,
                                                  iExpectedSampleFreq,
                                                  iExpectedLineFreq,
                                                  bExpectedBasic);

    HPIModelParameters actualHpiModelParameters = expectedHpiModelParameters;

    QVERIFY(expectedHpiModelParameters == actualHpiModelParameters);
}

//=============================================================================================================

void TestHPIModelParameters::testCompare_equal()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};
    bool bExpectedBasic = true;

    HPIModelParameters expectedHpiModelParameters(vecExpectedHpiFreqs,
                                                  iExpectedSampleFreq,
                                                  iExpectedLineFreq,
                                                  bExpectedBasic);

    HPIModelParameters actualHpiModelParameters = expectedHpiModelParameters;

    QVERIFY(expectedHpiModelParameters == actualHpiModelParameters);
}

//=============================================================================================================

void TestHPIModelParameters::testCompare_notequal()
{
    int iExpectedSampleFreq = 1;
    int iExpectedLineFreq = 2;
    std::vector<int> vecExpectedHpiFreqs = {1, 2};

    HPIModelParameters expectedHpiModelParameters(vecExpectedHpiFreqs,
                                                  iExpectedSampleFreq,
                                                  iExpectedLineFreq,
                                                  true);

    HPIModelParameters actualHpiModelParameters(vecExpectedHpiFreqs,
                                                iExpectedSampleFreq,
                                                iExpectedLineFreq,
                                                false);

    QVERIFY(expectedHpiModelParameters != actualHpiModelParameters);
}

//=============================================================================================================

void TestHPIModelParameters::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestHPIModelParameters)
#include "test_hpi_model_parameters.moc"
