//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     test_hpi_sensor_set.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.9
 * @date     November, 2021
 * @brief     Test for the sensor set class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/inv/hpi/hpi_sensor_set.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/fwd/compute/sensor_coil_set.h>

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
 * DECLARE CLASS TestHPISensorSet
 *
 * @brief The TestHPISensorSet class provides tests for HPISensorSet
 *
 */
class TestHPISensorSet : public QObject
{
    Q_OBJECT

public:
    TestHPISensorSet();

private slots:
    void initTestCase();
    void testSensorSet_defaultConstructor();
    void testSensorSet_constructor_nullptr();
    void testSensorSet_constructor_accuracyLow();
    void testSensorSet_constructor_accuracyMedium();
    void testSensorSet_constructor_accuracyHigh();
    void testSensorSet_equal();
    void testSensorSet_notequal();
    void testSensorSetCreator_channelList_empty();
    void testSensorSetCreator_channelList_medium();
    void cleanupTestCase();

private:
    // declare your thresholds, variables and error values here
    std::vector<mne::ChannelInfo> m_lChannels;
    std::shared_ptr<mne::SensorCoilSet> m_pCoilDefinitions{nullptr};
};

//=============================================================================================================

TestHPISensorSet::TestHPISensorSet()
{
}

//=============================================================================================================

void TestHPISensorSet::initTestCase()
{
    QString qPath = QString(QCoreApplication::applicationDirPath() + "/../resources/general/coilDefinitions/coil_def.dat");
    m_pCoilDefinitions = std::shared_ptr<SensorCoilSet>(SensorCoilSet::read_coil_defs(qPath.toStdU16String()).release());

    // Setup for reading the raw data
    Raw raw = read_raw_fif((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif").toStdString()).value();
    std::shared_ptr<Info> pInfo = std::make_shared<Info>(raw.info);

    // create meg channel list
    int iNumCh = pInfo->nchan;
    for (int i = 0; i < iNumCh; ++i) {
        if (pInfo->chs[i].chpos.coil_type == FIFFV_COIL_BABY_MAG ||
            pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T1 ||
            pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T2 ||
            pInfo->chs[i].chpos.coil_type == FIFFV_COIL_VV_PLANAR_T3) {
            // Check if the sensor is bad, if not append to innerind
            if (!(std::ranges::contains(pInfo->bads, pInfo->ch_names.at(i)))) {
                m_lChannels.push_back(pInfo->chs[i]);
            }
        }
    }
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_defaultConstructor()
{
    int iNChan = 0;
    int iNp = 0;
    int iNRmag = 0;
    int iNCosmag = 0;
    int iNTra = 0;
    int iNW = 0;

    /// act
    HPISensorSet sensorsActual = HPISensorSet();

    /// assert
    QVERIFY2(iNp == sensorsActual.np(), "Number of integration points does not match.");
    QVERIFY2(iNChan == sensorsActual.ncoils(), "Number of channels does not match.");
    QVERIFY2(iNRmag == sensorsActual.rmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNCosmag == sensorsActual.cosmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNTra == sensorsActual.tra().size(), "Size of square matrix does not match.");
    QVERIFY2(iNW == sensorsActual.w().size(), "Number of iweights does not match");
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_constructor_nullptr()
{
    int iNChan = 0;
    int iNp = 0;
    int iNRmag = 0;
    int iNCosmag = 0;
    int iNTra = 0;
    int iNW = 0;

    /// act
    HPISensorSet sensorsActual = HPISensorSet(nullptr);

    /// assert
    QVERIFY2(iNp == sensorsActual.np(), "Number of integration points does not match.");
    QVERIFY2(iNChan == sensorsActual.ncoils(), "Number of channels does not match.");
    QVERIFY2(iNRmag == sensorsActual.rmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNCosmag == sensorsActual.cosmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNTra == sensorsActual.tra().size(), "Size of square matrix does not match.");
    QVERIFY2(iNW == sensorsActual.w().size(), "Number of iweights does not match");
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_constructor_accuracyLow()
{
    int iNChan = 204;            // number of channels (204 gradiometers)
    int iNp = 2;                 // 1 integration points for each coil (gradiometers -> x2) accuracy low
    int iNRmag = iNp * iNChan;   // expected number of points for computation
    int iNCosmag = iNp * iNChan; // same as rmag
    int iNTra = iNChan * iNChan; // size square matrix 204*204
    int iNW = iNp * iNChan;      // one weight for each point
    CoilAccuracy accuracy = CoilAccuracy::low;
    auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy)).release());

    /// act
    HPISensorSet sensorsActual = HPISensorSet(pCoilMeg);

    /// assert
    QVERIFY2(iNp == sensorsActual.np(), "Number of integration points does not match.");
    QVERIFY2(iNChan == sensorsActual.ncoils(), "Number of channels does not match.");
    QVERIFY2(iNRmag == sensorsActual.rmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNCosmag == sensorsActual.cosmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNTra == sensorsActual.tra().size(), "Size of square matrix does not match.");
    QVERIFY2(iNW == sensorsActual.w().size(), "Number of iweights does not match");
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_constructor_accuracyMedium()
{
    int iNChan = 204;            // number of channels (204 gradiometers)
    int iNp = 4;                 // 4 integration points for accuracy medium
    int iNRmag = iNp * iNChan;   // expected number of points for computation
    int iNCosmag = iNp * iNChan; // same as rmag
    int iNTra = iNChan * iNChan; // size square matrix 204*204
    int iNW = iNp * iNChan;      // one weight for each point
    int iAcc = 1;

    auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), iAcc).release());

    /// act
    HPISensorSet sensorsActual = HPISensorSet(pCoilMeg);

    /// assert
    QVERIFY2(iNp == sensorsActual.np(), "Number of integration points does not match.");
    QVERIFY2(iNChan == sensorsActual.ncoils(), "Number of channels does not match.");
    QVERIFY2(iNRmag == sensorsActual.rmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNCosmag == sensorsActual.cosmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNTra == sensorsActual.tra().size(), "Size of square matrix does not match.");
    QVERIFY2(iNW == sensorsActual.w().size(), "Number of iweights does not match");
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_constructor_accuracyHigh()
{
    int iNChan = 204;            // number of channels (204 gradiometers)
    int iNp = 8;                 // 8 integration points for accuracy high
    int iNRmag = iNp * iNChan;   // expected number of points for computation, 8 for each sensor -> 8*204
    int iNCosmag = iNp * iNChan; // same as rmag
    int iNTra = iNChan * iNChan; // size square matrix 204*204
    int iNW = iNp * iNChan;      // one weight for each point
    CoilAccuracy accuracy = CoilAccuracy::high;
    auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy)).release());

    /// act
    HPISensorSet sensorsActual = HPISensorSet(pCoilMeg);

    /// assert
    QVERIFY2(iNp == sensorsActual.np(), "Number of integration points does not match.");
    QVERIFY2(iNChan == sensorsActual.ncoils(), "Number of channels does not match.");
    QVERIFY2(iNRmag == sensorsActual.rmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNCosmag == sensorsActual.cosmag().rows(), "Number of points for computation does not match.");
    QVERIFY2(iNTra == sensorsActual.tra().size(), "Size of square matrix does not match.");
    QVERIFY2(iNW == sensorsActual.w().size(), "Number of iweights does not match");
}

//=============================================================================================================

void TestHPISensorSet::testSensorSet_equal()
{
    CoilAccuracy accuracy = CoilAccuracy::medium;
    auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy)).release());
    HPISensorSet sensorsA = HPISensorSet(pCoilMeg);
    HPISensorSet sensorsB = HPISensorSet(pCoilMeg);
    QVERIFY(sensorsA == sensorsB);
}
//=============================================================================================================

void TestHPISensorSet::testSensorSet_notequal()
{
    CoilAccuracy accuracy1 = CoilAccuracy::medium;
    CoilAccuracy accuracy2 = CoilAccuracy::high;

    auto pCoilMeg1 = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy1)).release());
    auto pCoilMeg2 = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy2)).release());

    HPISensorSet sensorsA = HPISensorSet(pCoilMeg1);
    HPISensorSet sensorsB = HPISensorSet(pCoilMeg2);
    QVERIFY(sensorsA != sensorsB);
}

//=============================================================================================================

void TestHPISensorSet::testSensorSetCreator_channelList_empty()
{
    // act
    HPISensorSetCreator sensorSetCreator;
    std::vector<mne::ChannelInfo> lChannels;
    CoilAccuracy accuracy = CoilAccuracy::medium;

    HPISensorSet sensorsActual = sensorSetCreator.updateSensorSet(lChannels, accuracy);
    HPISensorSet sensorsExpected = HPISensorSet();

    // assert
    QVERIFY(sensorsActual == sensorsExpected);
}

//=============================================================================================================

void TestHPISensorSet::testSensorSetCreator_channelList_medium()
{
    CoilAccuracy accuracy = CoilAccuracy::medium;
    auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(m_lChannels, static_cast<int>(m_lChannels.size()), static_cast<int>(accuracy)).release());
    HPISensorSet sensorsExpected(pCoilMeg);

    HPISensorSetCreator sensorSetCreator;
    HPISensorSet sensorsActual = sensorSetCreator.updateSensorSet(m_lChannels, accuracy);

    /// assert
    QVERIFY(sensorsActual == sensorsExpected);
}

//=============================================================================================================

void TestHPISensorSet::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestHPISensorSet)
#include "test_hpi_sensor_set.moc"

#include <vector>
