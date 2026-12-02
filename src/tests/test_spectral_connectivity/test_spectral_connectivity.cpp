//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     test_spectral_connectivity.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     May, 2018
 * @brief    The spectral connectivity test implementation
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>

#include <mne/math/matrix_io.h>
#include <mne/connectivity/metrics/coherency.h>
#include <mne/connectivity/metrics/coherence.h>
#include <mne/connectivity/metrics/imag_coherence.h>
#include <mne/connectivity/metrics/phase_locking_value.h>
#include <mne/connectivity/metrics/phase_lag_index.h>
#include <mne/connectivity/metrics/unbiased_squared_phase_lag_index.h>
#include <mne/connectivity/metrics/weighted_phase_lag_index.h>
#include <mne/connectivity/metrics/debiased_squared_weighted_phase_lag_index.h>
#include <mne/connectivity/metrics/cross_correlation.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/network/connectivity_network.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestSpectralConnectivity
 *
 * @brief The TestSpectralConnectivity class provides spectral connectivity tests
 *
 */
class TestSpectralConnectivity : public QObject
{
    Q_OBJECT

public:
    TestSpectralConnectivity();

private slots:
    void initTestCase();
    void spectralConnectivityPLV();
    void spectralConnectivityPLI();
    void spectralConnectivityPLI2();
    void spectralConnectivityWPLI();
    void spectralConnectivityWPLI2();
    void spectralConnectivityCoherence();
    void spectralConnectivityImagCoherence();
    void spectralConnectivityXCOR();
    void cleanupTestCase();

private:
    void compareConnectivity();
    std::vector<MatrixXd> readConnectivityData();
    double dEpsilon;
    double m_dConnectivityOutput;
    double m_dRefConnectivityOutput;
    ConnectivityData m_connectivitySettings;
};

//=============================================================================================================

TestSpectralConnectivity::TestSpectralConnectivity()
: dEpsilon(0.0000000001)
{
}

//=============================================================================================================

void TestSpectralConnectivity::initTestCase()
{
    //*********************************************************************************************************
    // Load and Setup Testing Data
    //*********************************************************************************************************

    std::vector<MatrixXd> matDataList = readConnectivityData();
    m_connectivitySettings.setFFTSize(matDataList.at(0).cols());
    m_connectivitySettings.setWindowType("hanning");
    m_connectivitySettings.append(matDataList);
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityCoherence()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = Coherence::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_coh.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************
    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityImagCoherence()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = ImagCoherence::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_imagcoh.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityPLV()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = PhaseLockingValue::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_plv.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityPLI()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = PhaseLagIndex::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_pli.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityPLI2()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = UnbiasedSquaredPhaseLagIndex::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_pli2.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityWPLI()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = WeightedPhaseLagIndex::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_wpli.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityWPLI2()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    ConnectivityNetwork network = DebiasedSquaredWeightedPhaseLagIndex::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);

    //*********************************************************************************************************
    // Load MNE-PYTHON Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_wpli2.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityXCOR()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    QString outputResultFile("ref_spectral_connectivity_xcorr.txt");
    ConnectivityNetwork network = CrossCorrelation::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);
    mne::write_matrix(network.connectivity_matrix(), outputResultFile.toStdString());

    //*********************************************************************************************************
    // Load Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    QString refFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_xcor.txt");
    mne::read_matrix(refConnectivity, refFileName.toStdString());
    m_dRefConnectivityOutput = refConnectivity(0, 1);

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();

    //*********************************************************************************************************
    // Cleanup
    //*********************************************************************************************************

    if (QFile::exists(outputResultFile)) {
        QFile::remove(outputResultFile);
    }
}

//=============================================================================================================

std::vector<MatrixXd> TestSpectralConnectivity::readConnectivityData()
{
    MatrixXd inputTrials;
    QString dataFileName(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/data_spectral_connectivity.txt");
    mne::read_matrix(inputTrials, dataFileName.toStdString());
    int iNTrials = inputTrials.rows() / 2;

    std::vector<MatrixXd> matDataList;
    matDataList.reserve(iNTrials);
    for (int i = 0; i < iNTrials; ++i) {
        matDataList.push_back(inputTrials.middleRows(i * 2, 2));
    }

    return matDataList;
}

//=============================================================================================================

void TestSpectralConnectivity::compareConnectivity()
{
    //*********************************************************************************************************
    // Compare Spectral Connectvitity Result to MNE-PYTHON
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compare Spectral Connectivities >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    //*********************************************************************************************************
    // Compare connectivity estimate
    //*********************************************************************************************************

    QVERIFY((fabs(m_dConnectivityOutput - m_dRefConnectivityOutput)) < dEpsilon);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compare Spectral Connectivities Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestSpectralConnectivity::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestSpectralConnectivity)
#include "test_spectral_connectivity.moc"
