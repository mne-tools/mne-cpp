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

#include "../common/mne_test.h"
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
#include <mne/base/string_utils.h>
#include <mne/base/json.h>
#include <mne/base/byte_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdio>
#include <vector>
#include <string>
#include <filesystem>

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
class TestSpectralConnectivity
{
public:
    TestSpectralConnectivity();

public:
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
    void compareConnectivity(const char* method = nullptr);
    std::vector<MatrixXd> readConnectivityData();
    mne::JSONObject m_oracle;
    /** MNE-CPP's value agrees with MNE-Python's within this. */
    static constexpr double kTolerance = 1e-10;
    double m_dConnectivityOutput = 0.0;
    double m_dRefConnectivityOutput = 0.0;
    ConnectivityData m_connectivitySettings;
};

//=============================================================================================================

TestSpectralConnectivity::TestSpectralConnectivity()
{
}

//=============================================================================================================

void TestSpectralConnectivity::initTestCase()
{
    //*********************************************************************************************************
    // Load and Setup Testing Data
    //*********************************************************************************************************

    // The expected values were generated with MNE-Python 1.13.2 and mne-connectivity 0.9.0
    // (data/make_connectivity_oracle.py, connectivity_oracle.json): mne_connectivity.spectral_connectivity_epochs with
    // mode="fourier" (Hann taper) at every frequency of the trial, for method="coh", "imcoh", "plv", "pli",
    // "pli2_unbiased", "wpli" and "wpli2_debiased", averaged over the frequencies as the ConnectivityNetwork of the
    // pair is. The reference files of mne-cpp-test-data, from an earlier MNE-Python, agree with them within 1.1e-12
    // at every frequency.
    m_oracle = mne::JSONDocument::from_json(mne::read_text_file(CONNECTIVITY_TEST_DATA_DIR "/connectivity_oracle.json").value_or(std::string())).object();
    MNE_COMPARE(m_oracle["mne_connectivity"].to_std_string(), std::string("0.9.0"));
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_coh.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************
    compareConnectivity("coh");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_imagcoh.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("imcoh");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_plv.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("plv");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_pli.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("pli");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_pli2.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("pli2_unbiased");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_wpli.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("wpli");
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
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_wpli2.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity.col(0).mean();

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity("wpli2_debiased");
}

//=============================================================================================================

void TestSpectralConnectivity::spectralConnectivityXCOR()
{
    //*********************************************************************************************************
    // Compute Connectivity
    //*********************************************************************************************************

    std::string outputResultFile("ref_spectral_connectivity_xcorr.txt");
    ConnectivityNetwork network = CrossCorrelation::calculate(m_connectivitySettings);
    m_dConnectivityOutput = network.connectivity_matrix()(0, 1);
    mne::write_matrix(network.connectivity_matrix(), outputResultFile);

    //*********************************************************************************************************
    // Load Results As Reference
    //*********************************************************************************************************

    MatrixXd refConnectivity;
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/Connectivity/ref_spectral_connectivity_xcor.txt");
    mne::read_matrix(refConnectivity, refFileName);
    m_dRefConnectivityOutput = refConnectivity(0, 1);

    //*********************************************************************************************************
    // Compare Connectivity
    //*********************************************************************************************************

    compareConnectivity();

    //*********************************************************************************************************
    // Cleanup
    //*********************************************************************************************************

    if (std::filesystem::exists(mne::path_from_utf8(outputResultFile))) {
        std::filesystem::remove(mne::path_from_utf8(outputResultFile));
    }
}

//=============================================================================================================

std::vector<MatrixXd> TestSpectralConnectivity::readConnectivityData()
{
    MatrixXd inputTrials;
    std::string dataFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/data_spectral_connectivity.txt");
    mne::read_matrix(inputTrials, dataFileName);
    int iNTrials = inputTrials.rows() / 2;

    std::vector<MatrixXd> matDataList;
    matDataList.reserve(iNTrials);
    for (int i = 0; i < iNTrials; ++i) {
        matDataList.push_back(inputTrials.middleRows(i * 2, 2));
    }

    return matDataList;
}

//=============================================================================================================

void TestSpectralConnectivity::compareConnectivity(const char* method)
{
    if (method != nullptr) {
        const double expected = m_oracle["methods"].to_object()[method].to_object()["mean"].to_double();
        std::printf("%s: MNE-CPP %.17g, mne_connectivity %.17g\n", method, m_dConnectivityOutput, expected);
        MNE_VERIFY2(std::fabs(m_dConnectivityOutput - expected) < kTolerance, method);
    }
    //*********************************************************************************************************
    // Compare Spectral Connectvitity Result to MNE-PYTHON
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compare Spectral Connectivities >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    //*********************************************************************************************************
    // Compare connectivity estimate
    //*********************************************************************************************************

    MNE_VERIFY((fabs(m_dConnectivityOutput - m_dRefConnectivityOutput)) < kTolerance);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compare Spectral Connectivities Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestSpectralConnectivity::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestSpectralConnectivity, MNE_TEST(spectralConnectivityPLV), MNE_TEST(spectralConnectivityPLI), MNE_TEST(spectralConnectivityPLI2), MNE_TEST(spectralConnectivityWPLI), MNE_TEST(spectralConnectivityWPLI2), MNE_TEST(spectralConnectivityCoherence), MNE_TEST(spectralConnectivityImagCoherence), MNE_TEST(spectralConnectivityXCOR))
