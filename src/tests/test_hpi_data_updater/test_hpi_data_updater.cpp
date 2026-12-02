//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     test_hpi_data_updater.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.9
 * @date     December, 2021
 * @brief     Unit test for the HPIDataUpdater class..
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/inv/hpi/hpi_sensor_set.h>
#include <mne/io/io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <memory>
#include <iostream>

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
 * DECLARE CLASS TestHPIDataUpdater
 *
 * @brief The TestFiffRWR class provides read write read fiff verification tests
 *
 */
class TestHPIDataUpdater : public QObject
{
    Q_OBJECT

public:
    TestHPIDataUpdater();

private slots:
    void initTestCase();
    void init();
    void testPrepareProj_size(); // add other compareFunctions here
    void testprepareDataAndProjectors();
    void testprepareDataAndProjectors_bads();
    void testPrepareData_bads();
    void testPrepareData();
    void testGetSensors();
    void testGetSensors_bads();
    void testCheckForUpdates_sensors();
    void testCheckForUpdates_data();
    void testCheckForUpdates_projectors();
    void cleanupTestCase();

private:
    // declare your thresholds, variables and error values here
    Raw m_raw;
    std::shared_ptr<Info> m_pInfo;
    MatrixXd m_matData;
    MatrixXd m_matProjectors;
    std::vector<mne::ChannelInfo> m_lChannelsWithoutBads;
    std::vector<mne::ChannelInfo> m_lChannelsWithBads;
    QVector<int> m_vecInnerindWithBads;    /**< index of inner channels . */
    QVector<int> m_vecInnerindWithoutBads; /**< index of inner channels . */
};

//=============================================================================================================

TestHPIDataUpdater::TestHPIDataUpdater()
{
}

//=============================================================================================================

void TestHPIDataUpdater::initTestCase()
{
    QFile t_fileIn(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif");

    // Make sure test folder exists
    QFileInfo t_fileInInfo(t_fileIn);
    QDir().mkdir(t_fileInInfo.path());

    // Setup for reading the raw data
    m_raw = read_raw_fif((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif").toStdString()).value();
    m_pInfo = std::make_shared<Info>(m_raw.info);

    // read data segment (200 samples)
    int iBuffer = 200;
    MatrixXd matTimes;
    if (!m_raw.read_raw_segment(m_matData, matTimes, m_raw.first_samp, m_raw.first_samp + iBuffer - 1)) {
        Log::critical("error during read_raw_segment");
    }

    // Prepare channel lists without bads
    int iNumCh = m_pInfo->nchan;
    for (int i = 0; i < iNumCh; ++i) {
        if (m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_BABY_MAG ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T1 ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T2 ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T3) {
            // Check if the sensor is bad, if not append to innerind
            if (!(std::ranges::contains(m_pInfo->bads, m_pInfo->ch_names.at(i)))) {
                m_lChannelsWithoutBads.push_back(m_pInfo->chs[i]);
                m_vecInnerindWithoutBads.append(i);
            }
        }
    }

    // Prepare channel lists with bads
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    for (int i = 0; i < iNumCh; ++i) {
        if (m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_BABY_MAG ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T1 ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T2 ||
            m_pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T3) {
            // Check if the sensor is bad, if not append to innerind
            if (!(std::ranges::contains(m_pInfo->bads, m_pInfo->ch_names.at(i)))) {
                m_lChannelsWithBads.push_back(m_pInfo->chs[i]);
                m_vecInnerindWithBads.append(i);
            }
        }
    }
    m_matProjectors = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());
}

//=============================================================================================================

void TestHPIDataUpdater::init()
{
    // run at beginning of each test
    m_pInfo = std::make_shared<Info>(m_raw.info);
}

//=============================================================================================================

void TestHPIDataUpdater::testPrepareProj_size()
{
    // prepare
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);

    int iSizeExpected = 204; // number of channels (204 gradiometers)

    MatrixXd matProj = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());

    // act
    hpiData.prepareDataAndProjectors(m_matData, matProj);
    MatrixXd matProjPrepared = hpiData.getProjectors();
    int iSizeActual = matProjPrepared.cols();

    // assert
    QVERIFY(iSizeExpected == iSizeActual);
}

//=============================================================================================================

void TestHPIDataUpdater::testprepareDataAndProjectors()
{
    // prepare
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);
    MatrixXd matProj = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());

    //Create new projector based on the excluded channels, first exclude the rows then the columns
    MatrixXd matProjectorsRows(m_vecInnerindWithoutBads.size(), matProj.cols());
    MatrixXd matProjectorsExpected(m_vecInnerindWithoutBads.size(), m_vecInnerindWithoutBads.size());

    for (int i = 0; i < matProjectorsRows.rows(); ++i) {
        matProjectorsRows.row(i) = matProj.row(m_vecInnerindWithoutBads.at(i));
    }

    for (int i = 0; i < matProjectorsExpected.cols(); ++i) {
        matProjectorsExpected.col(i) = matProjectorsRows.col(m_vecInnerindWithoutBads.at(i));
    }

    // act
    hpiData.prepareDataAndProjectors(m_matData, matProj);
    MatrixXd matProjPrepared = hpiData.getProjectors();

    // assert
    QVERIFY(matProjectorsExpected == matProjPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::testprepareDataAndProjectors_bads()
{
    // prepare
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");

    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);
    MatrixXd matProj = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());

    //Create new projector based on the excluded channels, first exclude the rows then the columns
    MatrixXd matProjectorsRows(m_vecInnerindWithBads.size(), matProj.cols());
    MatrixXd matProjectorsExpected(m_vecInnerindWithBads.size(), m_vecInnerindWithBads.size());

    for (int i = 0; i < matProjectorsRows.rows(); ++i) {
        matProjectorsRows.row(i) = matProj.row(m_vecInnerindWithBads.at(i));
    }

    for (int i = 0; i < matProjectorsExpected.cols(); ++i) {
        matProjectorsExpected.col(i) = matProjectorsRows.col(m_vecInnerindWithBads.at(i));
    }

    // act
    hpiData.prepareDataAndProjectors(m_matData, matProj);
    MatrixXd matProjPrepared = hpiData.getProjectors();

    // assert
    QVERIFY(matProjectorsExpected == matProjPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::testPrepareData()
{
    // prepare
    // extract data for channels to use
    MatrixXd matDataExpected = MatrixXd(m_vecInnerindWithoutBads.size(), m_matData.cols());

    for (int j = 0; j < m_vecInnerindWithoutBads.size(); ++j) {
        matDataExpected.row(j) << m_matData.row(m_vecInnerindWithoutBads[j]);
    }

    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);

    // act
    hpiData.prepareDataAndProjectors(m_matData, m_matProjectors);
    MatrixXd matDataPrepared = hpiData.getData();

    // assert
    QVERIFY(matDataExpected == matDataPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::testPrepareData_bads()
{
    // extract data for channels to use
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    MatrixXd matDataExpected = MatrixXd(m_vecInnerindWithBads.size(), m_matData.cols());

    for (int j = 0; j < m_vecInnerindWithBads.size(); ++j) {
        matDataExpected.row(j) << m_matData.row(m_vecInnerindWithBads[j]);
    }

    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);

    /// act
    hpiData.prepareDataAndProjectors(m_matData, m_matProjectors);
    MatrixXd matDataPrepared = hpiData.getData();

    /// assert
    QVERIFY(matDataExpected == matDataPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::testGetSensors()
{
    // extract data for channels to use
    HPISensorSetCreator sensorCreator;
    HPISensorSet sensorsExpected = sensorCreator.updateSensorSet(m_lChannelsWithoutBads, CoilAccuracy::high);

    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);

    /// act
    HPISensorSet sensorsActual = hpiData.getSensors();

    /// assert
    QVERIFY(sensorsExpected == sensorsActual);
}

//=============================================================================================================

void TestHPIDataUpdater::testGetSensors_bads()
{
    // extract data for channels to use
    [[maybe_unused]] int iAccuracy = 2;

    HPISensorSetCreator sensorCreator;
    HPISensorSet sensorsExpected = sensorCreator.updateSensorSet(m_lChannelsWithBads, CoilAccuracy::high);

    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);

    /// act
    HPISensorSet sensorsActual = hpiData.getSensors();

    /// assert
    QVERIFY(sensorsExpected == sensorsActual);
}

//=============================================================================================================

void TestHPIDataUpdater::testCheckForUpdates_sensors()
{
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    HPISensorSetCreator sensorCreator;
    HPISensorSet sensorsExpected = sensorCreator.updateSensorSet(m_lChannelsWithBads, CoilAccuracy::high);

    /// act
    hpiData.checkForUpdate(m_pInfo);
    HPISensorSet sensorsActual = hpiData.getSensors();

    /// assert
    QVERIFY(sensorsExpected == sensorsActual);
}

//=============================================================================================================

void TestHPIDataUpdater::testCheckForUpdates_data()
{
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    MatrixXd matDataExpected = MatrixXd(m_vecInnerindWithBads.size(), m_matData.cols());

    for (int j = 0; j < m_vecInnerindWithBads.size(); ++j) {
        matDataExpected.row(j) << m_matData.row(m_vecInnerindWithBads[j]);
    }

    /// act
    hpiData.checkForUpdate(m_pInfo);
    hpiData.prepareDataAndProjectors(m_matData, m_matProjectors);
    MatrixXd matDataPrepared = hpiData.getData();

    /// assert
    QVERIFY(matDataExpected == matDataPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::testCheckForUpdates_projectors()
{
    HPIDataUpdater hpiData = HPIDataUpdater(m_pInfo);
    m_pInfo->bads.push_back("MEG0113");
    m_pInfo->bads.push_back("MEG0112");
    MatrixXd matProj = MatrixXd::Identity(m_pInfo->chs.size(), m_pInfo->chs.size());

    //Create new projector based on the excluded channels, first exclude the rows then the columns
    MatrixXd matProjectorsRows(m_vecInnerindWithBads.size(), matProj.cols());
    MatrixXd matProjectorsExpected(m_vecInnerindWithBads.size(), m_vecInnerindWithBads.size());

    for (int i = 0; i < matProjectorsRows.rows(); ++i) {
        matProjectorsRows.row(i) = matProj.row(m_vecInnerindWithBads.at(i));
    }

    for (int i = 0; i < matProjectorsExpected.cols(); ++i) {
        matProjectorsExpected.col(i) = matProjectorsRows.col(m_vecInnerindWithBads.at(i));
    }

    // act
    hpiData.checkForUpdate(m_pInfo);
    hpiData.prepareDataAndProjectors(m_matData, matProj);
    MatrixXd matProjPrepared = hpiData.getProjectors();

    // assert
    QVERIFY(matProjectorsExpected == matProjPrepared);
}

//=============================================================================================================

void TestHPIDataUpdater::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestHPIDataUpdater)
#include "test_hpi_data_updater.moc"

#include <vector>
