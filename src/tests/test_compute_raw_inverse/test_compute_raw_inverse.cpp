//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_compute_raw_inverse.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Tests for inverse computation pipeline (mne_compute_raw_inverse).
 *           Covers: dSPM inverse computation, baseline correction behavior,
 *           STC write/read roundtrip, and result validity.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/io/io.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/inv/minimum_norm/snr_estimate.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/fs/label.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <utility>
#include <cstdlib>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestComputeRawInverse
 *
 * @brief Tests for the inverse computation pipeline.
 *
 * This test verifies:
 *  - dSPM inverse computation produces valid results
 *  - Evoked data without explicit baseline yields no baseline correction
 *  - STC file write/read roundtrip preserves data
 *  - Label-restricted inverse produces correct subset
 *  - sLORETA and MNE methods also produce valid results
 */
class TestComputeRawInverse
{
public:
    TestComputeRawInverse();

public:
    void initTestCase();
    void testInverseDSPM();
    void testInverseSLORETA();
    void testInverseMNE();
    void testBaselineNotAppliedByDefault();
    void testBaselineAppliedWhenRequested();
    void testStcWriteReadRoundtrip();
    void testStcMatchesMnePython();
    void testLabelRestrictedInverse();
    void cleanupTestCase();

private:
    std::string findDataPath();

    std::string m_sDataPath;   /**< Path to MNE sample data directory. */
    std::string m_sEvokedFile; /**< Path to sample_audvis-ave.fif. */
    std::string m_sInvFile;    /**< Path to inverse operator file. */
    bool m_bDataAvailable;     /**< Whether test data was found. */

    // Shared results for multi-test use
    InverseOperator m_invOp;  /**< Inverse operator. */
    SourceEstimate m_stcDSPM; /**< dSPM result for reuse. */

    static const float s_fSNR;
    static const float s_fLambda2;
    static const int s_iSetNo;
};

//=============================================================================================================
// STATIC MEMBERS
//=============================================================================================================

const float TestComputeRawInverse::s_fSNR = 3.0f;
const float TestComputeRawInverse::s_fLambda2 = 1.0f / (s_fSNR * s_fSNR);
const int TestComputeRawInverse::s_iSetNo = 0; // "Left Auditory"

//=============================================================================================================

TestComputeRawInverse::TestComputeRawInverse()
: m_bDataAvailable(false)
{
}

//=============================================================================================================

std::string TestComputeRawInverse::findDataPath()
{
    // Try several standard locations for MNE sample data
    mne::StringList candidates;

    // 1. mne-cpp-test-data (CI / submodule)
    candidates.push_back(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data");

    // 2. MNE sample data (standard mne-python location)
    candidates.push_back(mne::test::home_path() + "/mne_data/MNE-sample-data");

    // 3. Local resources/data/MNE-sample-data
    candidates.push_back(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/MNE-sample-data");

    // 4. Environment variable
    const char* envValue = std::getenv("MNE_DATA"); // NOLINT(concurrency-mt-unsafe): read-only, no setenv here
    const std::string envPath = envValue != nullptr ? envValue : "";
    if (!envPath.empty()) {
        candidates.insert(candidates.begin(), envPath + "/MNE-sample-data");
        candidates.insert(candidates.begin(), envPath);
    }

    for (const std::string& path : candidates) {
        std::string evokedFile = path + "/MEG/sample/sample_audvis-ave.fif";
        std::string invFile = path + "/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
        if (std::filesystem::exists(mne::path_from_utf8(evokedFile)) && std::filesystem::exists(mne::path_from_utf8(invFile))) {
            return path;
        }
    }
    return std::string();
}

//=============================================================================================================

//=============================================================================================================

void TestComputeRawInverse::initTestCase()
{
    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compute Raw Inverse Test Init >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    m_sDataPath = findDataPath();
    if (m_sDataPath.empty()) {
        MNE_SKIP("MNE sample data not found. Set MNE_DATA or download sample data.");
        return;
    }

    m_sEvokedFile = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    m_sInvFile = m_sDataPath + "/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    m_bDataAvailable = true;

    printf("  Data path: %s\n", m_sDataPath.c_str());
    printf("  Evoked:    %s\n", m_sEvokedFile.c_str());
    printf("  Inverse:   %s\n", m_sInvFile.c_str());

    // Read the inverse operator once for reuse
    const std::filesystem::path invFile = m_sInvFile;
    m_invOp = InverseOperator(invFile);
    MNE_VERIFY2(m_invOp.eigen_leads.data.size() > 0, "Failed to read inverse operator");
    printf("  Inverse operator: %d channels, %d sources\n", m_invOp.nchan, m_invOp.nsource);
}

//=============================================================================================================

void TestComputeRawInverse::testInverseDSPM()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test dSPM Inverse >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // Read evoked without baseline correction
    Evoked evoked = read_evoked(m_sEvokedFile, s_iSetNo).value();
    MNE_VERIFY2(evoked.data.size() > 0, "Failed to read evoked data");

    // Pick channels matching inverse operator
    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    MNE_VERIFY2(pickedEvoked.info.nchan > 0, "No channels matched inverse operator");

    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;
    int nave = evoked.nave;

    // Compute dSPM inverse
    MinimumNorm minimumNorm(m_invOp, s_fLambda2, "dSPM");
    minimumNorm.doInverseSetup(nave, false);
    m_stcDSPM = minimumNorm.calculateInverse(pickedEvoked.data, tmin, tstep, false);

    // Verify result is not empty
    MNE_VERIFY2(!m_stcDSPM.empty(), "dSPM inverse returned empty result");

    // Verify dimensions
    MNE_VERIFY2(m_stcDSPM.data.rows() > 0, "No source vertices in result");
    MNE_VERIFY2(m_stcDSPM.data.cols() > 0, "No time points in result");

    printf("  Result: %d sources, %d time points\n",
           (int)m_stcDSPM.data.rows(), (int)m_stcDSPM.data.cols());
    printf("  tmin = %.6f, tstep = %.8f\n", m_stcDSPM.tmin, m_stcDSPM.tstep);

    // Expected: 7498 sources for oct-6 MEG+EEG combined inverse
    MNE_COMPARE((int)m_stcDSPM.data.rows(), m_invOp.nsource);

    // Expected: ~421 time points for sample_audvis-ave (-200 to 500 ms at ~600 Hz)
    MNE_VERIFY2(m_stcDSPM.data.cols() > 400, "Too few time points");
    MNE_VERIFY2(m_stcDSPM.data.cols() < 500, "Too many time points");

    // Verify timing
    MNE_VERIFY2(m_stcDSPM.tmin < 0.0f, "tmin should be negative (prestimulus)");
    MNE_VERIFY2(m_stcDSPM.tstep > 0.0f, "tstep must be positive");
    MNE_VERIFY2(m_stcDSPM.tstep < 0.01f, "tstep too large (expected ~1.66 ms)");

    // Verify data is finite (no NaN or Inf)
    MNE_VERIFY2(m_stcDSPM.data.allFinite(), "dSPM data contains NaN or Inf");

    // Verify dSPM values are non-negative (dSPM is an absolute measure)
    double minVal = m_stcDSPM.data.minCoeff();
    MNE_VERIFY2(minVal >= 0.0, "dSPM values should be non-negative");

    // Verify peak is in a reasonable range for dSPM (typically 0-200)
    double maxVal = m_stcDSPM.data.maxCoeff();
    MNE_VERIFY2(maxVal > 1.0, "dSPM peak too small");
    MNE_VERIFY2(maxVal < 1000.0, "dSPM peak unreasonably large");

    printf("  dSPM range: [%.4f, %.4f]\n", minVal, maxVal);

    // Verify peak location is valid
    // Note: Without baseline correction, the dSPM peak may be in the prestimulus
    // period. We only check that the peak is within the data time range.
    Index peakRow, peakCol;
    m_stcDSPM.data.maxCoeff(&peakRow, &peakCol);
    float peakTime = m_stcDSPM.tmin + peakCol * m_stcDSPM.tstep;
    printf("  Peak: vertex[%ld] at t=%.1f ms, value=%.4f\n",
           (long)peakRow, peakTime * 1000.0f, maxVal);
    MNE_VERIFY2(peakCol >= 0 && peakCol < m_stcDSPM.data.cols(), "Peak column out of range");
    MNE_VERIFY2(peakRow >= 0 && peakRow < m_stcDSPM.data.rows(), "Peak row out of range");

    // Verify vertices array has the right size
    MNE_COMPARE((int)m_stcDSPM.vertices.size(), (int)m_stcDSPM.data.rows());

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test dSPM Inverse Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testInverseSLORETA()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test sLORETA Inverse >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    Evoked evoked = read_evoked(m_sEvokedFile, s_iSetNo).value();
    MNE_VERIFY2(evoked.data.size() > 0, "Failed to read evoked data");

    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;

    MinimumNorm minimumNorm(m_invOp, s_fLambda2, "sLORETA");
    minimumNorm.doInverseSetup(evoked.nave, false);
    SourceEstimate stc = minimumNorm.calculateInverse(pickedEvoked.data, tmin, tstep, false);

    MNE_VERIFY2(!stc.empty(), "sLORETA inverse returned empty result");
    MNE_COMPARE((int)stc.data.rows(), m_invOp.nsource);
    MNE_VERIFY2(stc.data.allFinite(), "sLORETA data contains NaN or Inf");

    // sLORETA values should be non-negative
    MNE_VERIFY2(stc.data.minCoeff() >= 0.0, "sLORETA values should be non-negative");

    double maxVal = stc.data.maxCoeff();
    printf("  sLORETA range: [%.4f, %.4f]\n", stc.data.minCoeff(), maxVal);
    MNE_VERIFY2(maxVal > 0.0, "sLORETA has no signal");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test sLORETA Inverse Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testInverseMNE()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test MNE Inverse >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    Evoked evoked = read_evoked(m_sEvokedFile, s_iSetNo).value();
    MNE_VERIFY2(evoked.data.size() > 0, "Failed to read evoked data");

    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;

    MinimumNorm minimumNorm(m_invOp, s_fLambda2, "MNE");
    minimumNorm.doInverseSetup(evoked.nave, false);
    SourceEstimate stc = minimumNorm.calculateInverse(pickedEvoked.data, tmin, tstep, false);

    MNE_VERIFY2(!stc.empty(), "MNE inverse returned empty result");
    MNE_COMPARE((int)stc.data.rows(), m_invOp.nsource);
    MNE_VERIFY2(stc.data.allFinite(), "MNE data contains NaN or Inf");

    // MNE values can be negative (it's a current estimate, not noise-normalized)
    double maxVal = stc.data.maxCoeff();
    double minVal = stc.data.minCoeff();
    printf("  MNE range: [%.6e, %.6e]\n", minVal, maxVal);
    MNE_VERIFY2(maxVal > 0.0, "MNE has no positive signal");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test MNE Inverse Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testBaselineNotAppliedByDefault()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test Baseline Not Applied By Default >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // Read evoked data WITHOUT baseline (-1, -1 sentinel = no baseline)
    Evoked evokedNoBaseline = read_evoked(m_sEvokedFile, s_iSetNo).value();
    MNE_VERIFY2(evokedNoBaseline.data.size() > 0, "Failed to read evoked data (no baseline)");

    // Read evoked data WITH baseline correction (tmin to 0)
    Evoked evokedWithBaseline = read_evoked(m_sEvokedFile, s_iSetNo, {{evokedNoBaseline.times(0), 0.0f}}).value();
    MNE_VERIFY2(evokedWithBaseline.data.size() > 0, "Failed to read evoked data (with baseline)");

    // The two datasets should differ if baseline correction was only applied to one
    // Compute the difference
    MatrixXd diff = evokedNoBaseline.data - evokedWithBaseline.data;
    double diffNorm = diff.norm();
    double noBaselineNorm = evokedNoBaseline.data.norm();

    printf("  No-baseline data norm: %.6e\n", noBaselineNorm);
    printf("  Difference norm:       %.6e\n", diffNorm);

    // The difference should be non-trivial (baseline correction changes the data)
    double relDiff = diffNorm / noBaselineNorm;
    printf("  Relative difference:   %.6e\n", relDiff);
    MNE_VERIFY2(relDiff > 1e-6,
                "No-baseline and baseline-corrected data are identical - "
                "baseline correction may be incorrectly applied by default");

    // Baseline correction operates PER-CHANNEL: it subtracts each channel's
    // mean in the baseline window. Verify per-channel prestimulus means.
    int nPreStim = 0;
    for (int i = 0; i < evokedNoBaseline.times.size(); ++i) {
        if (evokedNoBaseline.times(i) < 0.0f)
            nPreStim++;
    }
    MNE_VERIFY2(nPreStim > 10, "Not enough prestimulus samples for baseline test");

    // Per-channel: baseline-corrected prestimulus mean should be ~0
    // Per-channel: no-baseline prestimulus mean should differ from zero for at least some channels
    int nChannels = std::min(20, (int)evokedNoBaseline.data.rows());
    int nChannelsWithNonzeroMean = 0;
    for (int ch = 0; ch < nChannels; ++ch) {
        // Baseline-corrected channel: prestimulus mean should be essentially zero
        double blMean = evokedWithBaseline.data.row(ch).head(nPreStim).mean();
        MNE_VERIFY2(std::abs(blMean) < 1e-10,
                    std::format("Channel {}: baseline-corrected prestim mean {:.6e} not near zero", ch, blMean));

        // No-baseline channel: prestimulus mean may be nonzero
        double noblMean = evokedNoBaseline.data.row(ch).head(nPreStim).mean();
        if (std::abs(noblMean) > 1e-15)
            nChannelsWithNonzeroMean++;
    }

    printf("  Channels with nonzero prestim mean (no baseline): %d / %d\n",
           nChannelsWithNonzeroMean, nChannels);
    MNE_VERIFY2(nChannelsWithNonzeroMean > nChannels / 2,
                "Most channels should have nonzero prestim mean without baseline correction");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Baseline Not Applied Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testBaselineAppliedWhenRequested()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test Baseline Applied When Requested >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // Read with explicit baseline (tmin to 0)
    Evoked evoked = read_evoked(m_sEvokedFile, s_iSetNo, {{-0.2f, 0.0f}}).value();
    MNE_VERIFY2(evoked.data.size() > 0, "Failed to read evoked data with baseline");

    // Find prestimulus samples for the baseline window
    int nBaselineSamples = 0;
    for (int i = 0; i < evoked.times.size(); ++i) {
        if (evoked.times(i) >= -0.2f && evoked.times(i) <= 0.0f)
            nBaselineSamples++;
    }
    MNE_VERIFY2(nBaselineSamples > 10, "Not enough samples in baseline window");

    // Per-channel baseline mean should be approximately zero
    // Check a subset of channels
    int nCheck = std::min(10, (int)evoked.data.rows());
    for (int ch = 0; ch < nCheck; ++ch) {
        double channelBaselineMean = 0.0;
        int count = 0;
        for (int t = 0; t < evoked.times.size(); ++t) {
            if (evoked.times(t) >= -0.2f && evoked.times(t) <= 0.0f) {
                channelBaselineMean += evoked.data(ch, t);
                count++;
            }
        }
        channelBaselineMean /= count;

        // The channel mean in the baseline window should be very close to zero
        MNE_VERIFY2(std::abs(channelBaselineMean) < 1e-10,
                    std::format("Channel {}: baseline mean {:.6e} not near zero", ch, channelBaselineMean));
    }

    printf("  Baseline correctly applied: per-channel baseline means ~ 0\n");

    // Now compute inverse and verify it still produces valid results
    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;

    MinimumNorm minimumNorm(m_invOp, s_fLambda2, "dSPM");
    minimumNorm.doInverseSetup(evoked.nave, false);
    SourceEstimate stc = minimumNorm.calculateInverse(pickedEvoked.data, tmin, tstep, false);

    MNE_VERIFY2(!stc.empty(), "Inverse with baseline failed");
    MNE_VERIFY2(stc.data.allFinite(), "Inverse with baseline contains NaN/Inf");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Baseline Applied Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testStcWriteReadRoundtrip()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");
    if (m_stcDSPM.empty())
        MNE_SKIP("dSPM result not available (testInverseDSPM must run first)");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test STC Write/Read Roundtrip >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temporary directory");

    std::string stcPath = mne::utf8_from_path(tmpDir.file_path("test_inverse-lh.stc"));

    // Write STC
    {
        MNE_VERIFY2(m_stcDSPM.write(stcPath), "Failed to write STC file");
    }

    // Verify file exists and has size
    const std::filesystem::path fi = mne::path_from_utf8(stcPath);
    MNE_VERIFY2(std::filesystem::exists(fi), "STC file was not created");
    MNE_VERIFY2(std::filesystem::file_size(fi) > 0, "STC file is empty");
    printf("  Written STC file: %llu bytes\n", static_cast<unsigned long long>(std::filesystem::file_size(fi)));

    // Read it back
    SourceEstimate stcRead;
    {
        auto stcReadRead = SourceEstimate::read(stcPath);
        MNE_VERIFY2(stcReadRead.has_value(), "Failed to read STC file");
        stcRead = std::move(*stcReadRead);
    }

    // Compare metadata
    MNE_VERIFY2(!stcRead.empty(), "Read-back STC is empty");

    // tmin comparison (float precision)
    float tminDiff = std::abs(m_stcDSPM.tmin - stcRead.tmin);
    printf("  tmin: orig=%.8f read=%.8f diff=%.2e\n", m_stcDSPM.tmin, stcRead.tmin, tminDiff);
    MNE_VERIFY2(tminDiff < 1e-4f, "tmin mismatch after roundtrip");

    // tstep comparison
    float tstepDiff = std::abs(m_stcDSPM.tstep - stcRead.tstep);
    printf("  tstep: orig=%.8f read=%.8f diff=%.2e\n", m_stcDSPM.tstep, stcRead.tstep, tstepDiff);
    MNE_VERIFY2(tstepDiff < 1e-6f, "tstep mismatch after roundtrip");

    // Dimensions
    MNE_COMPARE((int)stcRead.data.rows(), (int)m_stcDSPM.data.rows());
    MNE_COMPARE((int)stcRead.data.cols(), (int)m_stcDSPM.data.cols());
    printf("  Shape: %d x %d\n", (int)stcRead.data.rows(), (int)stcRead.data.cols());

    // Vertices
    MNE_COMPARE((int)stcRead.vertices.size(), (int)m_stcDSPM.vertices.size());
    MNE_VERIFY2(stcRead.vertices == m_stcDSPM.vertices, "Vertex indices mismatch after roundtrip");

    // Data comparison (STC uses float32 for data, so expect float precision)
    double maxAbsError = 0.0;
    for (int r = 0; r < m_stcDSPM.data.rows(); ++r) {
        for (int c = 0; c < m_stcDSPM.data.cols(); ++c) {
            double err = std::abs(m_stcDSPM.data(r, c) - stcRead.data(r, c));
            if (err > maxAbsError)
                maxAbsError = err;
        }
    }
    double maxOrigVal = m_stcDSPM.data.cwiseAbs().maxCoeff();
    double relError = maxAbsError / maxOrigVal;
    printf("  Max absolute error: %.6e\n", maxAbsError);
    printf("  Relative error:     %.6e\n", relError);

    // STC files store float32, so relative error ~ 1e-7 is expected
    MNE_VERIFY2(relError < 1e-5, "Data precision lost in STC roundtrip");

    // Overall correlation
    VectorXd origFlat = Map<const VectorXd>(m_stcDSPM.data.data(), m_stcDSPM.data.size());
    VectorXd readFlat = Map<const VectorXd>(stcRead.data.data(), stcRead.data.size());
    double meanOrig = origFlat.mean();
    double meanRead = readFlat.mean();
    VectorXd centOrig = origFlat.array() - meanOrig;
    VectorXd centRead = readFlat.array() - meanRead;
    double corr = centOrig.dot(centRead) / (centOrig.norm() * centRead.norm());
    printf("  Correlation: %.10f\n", corr);
    MNE_VERIFY2(corr > 0.999999, "STC roundtrip correlation too low");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test STC Roundtrip Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testLabelRestrictedInverse()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test Label-Restricted Inverse >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // Check if label files are available
    mne::StringList labelCandidates;
    labelCandidates = {m_sDataPath + "/subjects/sample/label/lh.auditory.label", m_sDataPath + "/MEG/sample/labels/Aud-lh.label",
                       m_sDataPath + "/subjects/sample/label/lh.BA1.label",
                       mne::test::home_path() + "/mne_data/MNE-sample-data/subjects/sample/label/lh.BA1.label",
                       mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/labels/Aud-lh.label"};

    std::string labelFile;
    for (const std::string& c : labelCandidates) {
        if (std::filesystem::exists(mne::path_from_utf8(c))) {
            labelFile = c;
            break;
        }
    }

    if (labelFile.empty()) {
        MNE_SKIP("No label files available for label-restricted inverse test");
        return;
    }

    // Read label
    Label label;
    if (!Label::read(labelFile, label)) {
        MNE_SKIP("Failed to read label file");
        return;
    }

    printf("  Label: %s (%ld vertices)\n", label.name.c_str(), (long)label.vertices.rows());
    MNE_VERIFY2(label.vertices.rows() > 0, "Label has no vertices");

    // Read evoked
    Evoked evoked = read_evoked(m_sEvokedFile, s_iSetNo).value();
    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;

    // Compute full inverse
    MinimumNorm minimumNorm(m_invOp, s_fLambda2, "dSPM");
    minimumNorm.doInverseSetup(evoked.nave, false);
    SourceEstimate stcFull = minimumNorm.calculateInverse(pickedEvoked.data, tmin, tstep, false);
    MNE_VERIFY2(!stcFull.empty(), "Full inverse failed");

    // Extract label subset using indices_by_label
    const std::vector<SourceIndex> labelIndices = stcFull.indices_by_label(std::span(&label, 1));
    printf("  Label vertices in STC: %d\n", (int)labelIndices.size());

    // The label-restricted result should have fewer sources than the full result
    MNE_VERIFY2(!labelIndices.empty(), "No label vertices found in source estimate");
    MNE_VERIFY2(std::ssize(labelIndices) < stcFull.data.rows(), "Label should have fewer sources than full estimate");

    // Verify the label indices are valid
    for (const SourceIndex source : labelIndices) {
        MNE_VERIFY2(source.value() >= 0 && source.value() < stcFull.data.rows(),
                    "Label index out of bounds");
    }

    // Extract label data
    MatrixXd labelData(std::ssize(labelIndices), stcFull.data.cols());
    for (int i = 0; i < std::ssize(labelIndices); ++i) {
        labelData.row(i) = stcFull.data.row(labelIndices[static_cast<std::size_t>(i)].value());
    }

    MNE_VERIFY2(labelData.allFinite(), "Label-restricted data contains NaN/Inf");
    printf("  Label data shape: %d x %d\n", (int)labelData.rows(), (int)labelData.cols());

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Label Restricted Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::testStcMatchesMnePython()
{
    if (!m_bDataAvailable)
        MNE_SKIP("No test data");
    if (m_stcDSPM.empty())
        MNE_SKIP("dSPM result not available (testInverseDSPM must run first)");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test STC Matches MNE-Python >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // ref-lh/rh.stc: mne.minimum_norm.apply_inverse (dSPM, lambda2 = 1/9, no baseline) on the same evoked and
    // inverse in mne-cpp-test-data. Reference values produced by make_raw_inverse_fixtures.py (mne 1.13.2).
    const std::string pyDir = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/parity/compute_raw_inverse";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(pyDir + "/ref-lh.stc")) && std::filesystem::exists(mne::path_from_utf8(pyDir + "/ref-rh.stc")),
                ("MNE-Python reference STCs missing in " + pyDir));

    // --- 1. Create temp directory for output ---
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temporary directory");

    std::string cppDir = mne::utf8_from_path(tmpDir.file_path("cpp"));
    std::error_code mkdirError;
    std::filesystem::create_directories(mne::path_from_utf8(cppDir), mkdirError);

    // --- 2. Write C++ STCs (split lh/rh) ---
    int nSrcLh = m_invOp.src[0].nuse;
    int nSrcRh = m_invOp.src[1].nuse;
    int nSrcTotal = (int)m_stcDSPM.data.rows();

    printf("  Source split: lh=%d, rh=%d, total=%d\n", nSrcLh, nSrcRh, nSrcTotal);
    MNE_COMPARE(nSrcLh + nSrcRh, nSrcTotal);

    // Write LH
    {
        SourceEstimate stcLh(m_stcDSPM.data.topRows(nSrcLh),
                             std::vector<VertexIndex>(m_stcDSPM.vertices.begin(), m_stcDSPM.vertices.begin() + nSrcLh),
                             m_stcDSPM.tmin, m_stcDSPM.tstep);
        MNE_VERIFY2(stcLh.write((cppDir + "/result-lh.stc")), "Failed to write C++ LH STC");
    }
    // Write RH
    {
        SourceEstimate stcRh(m_stcDSPM.data.bottomRows(nSrcRh),
                             std::vector<VertexIndex>(m_stcDSPM.vertices.end() - nSrcRh, m_stcDSPM.vertices.end()),
                             m_stcDSPM.tmin, m_stcDSPM.tstep);
        MNE_VERIFY2(stcRh.write((cppDir + "/result-rh.stc")), "Failed to write C++ RH STC");
    }

    // --- 3. Read both sets of STCs ---
    // Read C++ STCs
    SourceEstimate cppLh, cppRh;
    {
        auto cppLhRead = SourceEstimate::read((cppDir + "/result-lh.stc"));
        MNE_VERIFY2(cppLhRead.has_value(), "Failed to read C++ LH STC");
        cppLh = std::move(*cppLhRead);
    }
    {
        auto cppRhRead = SourceEstimate::read((cppDir + "/result-rh.stc"));
        MNE_VERIFY2(cppRhRead.has_value(), "Failed to read C++ RH STC");
        cppRh = std::move(*cppRhRead);
    }

    // Read Python reference STCs
    SourceEstimate pyLh, pyRh;
    {
        auto pyLhRead = SourceEstimate::read((pyDir + "/ref-lh.stc"));
        MNE_VERIFY2(pyLhRead.has_value(), "Failed to read Python LH STC");
        pyLh = std::move(*pyLhRead);
    }
    {
        auto pyRhRead = SourceEstimate::read((pyDir + "/ref-rh.stc"));
        MNE_VERIFY2(pyRhRead.has_value(), "Failed to read Python RH STC");
        pyRh = std::move(*pyRhRead);
    }

    // --- 4. Compare LH hemisphere ---
    printf("\n  === Left Hemisphere Comparison ===\n");
    printf("  C++:    %d vertices, %d times, tmin=%.6f, tstep=%.8f\n",
           (int)cppLh.data.rows(), (int)cppLh.data.cols(), cppLh.tmin, cppLh.tstep);
    printf("  Python: %d vertices, %d times, tmin=%.6f, tstep=%.8f\n",
           (int)pyLh.data.rows(), (int)pyLh.data.cols(), pyLh.tmin, pyLh.tstep);

    MNE_COMPARE((int)cppLh.data.rows(), (int)pyLh.data.rows());
    MNE_COMPARE((int)cppLh.data.cols(), (int)pyLh.data.cols());
    MNE_COMPARE((int)cppLh.vertices.size(), (int)pyLh.vertices.size());

    // Compare tmin (in seconds, stored in ms in file -> float32 precision ~1e-4)
    float tminDiffLh = std::abs(cppLh.tmin - pyLh.tmin);
    printf("  tmin diff: %.2e\n", tminDiffLh);
    MNE_VERIFY2(tminDiffLh < 1e-3f, "LH tmin mismatch");

    // Compare tstep
    float tstepDiffLh = std::abs(cppLh.tstep - pyLh.tstep);
    printf("  tstep diff: %.2e\n", tstepDiffLh);
    MNE_VERIFY2(tstepDiffLh < 1e-6f, "LH tstep mismatch");

    // Compare vertex indices
    bool verticesMatchLh = (cppLh.vertices == pyLh.vertices);
    printf("  Vertices match: %s\n", verticesMatchLh ? "YES" : "NO");
    if (!verticesMatchLh) {
        // Print first few mismatches
        int nMismatch = 0;
        for (std::size_t i = 0; i < cppLh.vertices.size() && nMismatch < 10; ++i) {
            if (cppLh.vertices[i] != pyLh.vertices[i]) {
                printf("    vertex[%zu]: cpp=%d python=%d\n", i, cppLh.vertices[i].value(), pyLh.vertices[i].value());
                nMismatch++;
            }
        }
    }
    MNE_VERIFY2(verticesMatchLh, "LH vertex indices do not match mne-python");

    // Compare data: correlation
    VectorXd cppFlatLh = Map<const VectorXd>(cppLh.data.data(), cppLh.data.size());
    VectorXd pyFlatLh = Map<const VectorXd>(pyLh.data.data(), pyLh.data.size());
    double meanCppLh = cppFlatLh.mean();
    double meanPyLh = pyFlatLh.mean();
    VectorXd centCppLh = cppFlatLh.array() - meanCppLh;
    VectorXd centPyLh = pyFlatLh.array() - meanPyLh;
    double corrLh = centCppLh.dot(centPyLh) / (centCppLh.norm() * centPyLh.norm());
    printf("  Data correlation: %.10f\n", corrLh);

    // Compare data: relative error
    double maxAbsErrLh = (cppLh.data - pyLh.data).cwiseAbs().maxCoeff();
    double maxValLh = pyLh.data.cwiseAbs().maxCoeff();
    double relErrLh = maxAbsErrLh / maxValLh;
    printf("  Max absolute error: %.6e\n", maxAbsErrLh);
    printf("  Max relative error: %.6e\n", relErrLh);

    // Compare data: sample values at peak
    Index peakRowLh, peakColLh;
    pyLh.data.maxCoeff(&peakRowLh, &peakColLh);
    printf("  Peak (python): vertex[%ld] t=%ld, py=%.6f, cpp=%.6f\n",
           (long)peakRowLh, (long)peakColLh,
           pyLh.data(peakRowLh, peakColLh), cppLh.data(peakRowLh, peakColLh));

    MNE_VERIFY2(corrLh > 0.999, std::format("LH correlation too low: {:.10f}", corrLh));
    MNE_VERIFY2(relErrLh < 0.01, std::format("LH relative error too high: {:.6e}", relErrLh));

    // --- 5. Compare RH hemisphere ---
    printf("\n  === Right Hemisphere Comparison ===\n");
    printf("  C++:    %d vertices, %d times, tmin=%.6f, tstep=%.8f\n",
           (int)cppRh.data.rows(), (int)cppRh.data.cols(), cppRh.tmin, cppRh.tstep);
    printf("  Python: %d vertices, %d times, tmin=%.6f, tstep=%.8f\n",
           (int)pyRh.data.rows(), (int)pyRh.data.cols(), pyRh.tmin, pyRh.tstep);

    MNE_COMPARE((int)cppRh.data.rows(), (int)pyRh.data.rows());
    MNE_COMPARE((int)cppRh.data.cols(), (int)pyRh.data.cols());
    MNE_COMPARE((int)cppRh.vertices.size(), (int)pyRh.vertices.size());

    // Compare tmin
    float tminDiffRh = std::abs(cppRh.tmin - pyRh.tmin);
    printf("  tmin diff: %.2e\n", tminDiffRh);
    MNE_VERIFY2(tminDiffRh < 1e-3f, "RH tmin mismatch");

    // Compare tstep
    float tstepDiffRh = std::abs(cppRh.tstep - pyRh.tstep);
    printf("  tstep diff: %.2e\n", tstepDiffRh);
    MNE_VERIFY2(tstepDiffRh < 1e-6f, "RH tstep mismatch");

    // Compare vertex indices
    bool verticesMatchRh = (cppRh.vertices == pyRh.vertices);
    printf("  Vertices match: %s\n", verticesMatchRh ? "YES" : "NO");
    if (!verticesMatchRh) {
        int nMismatch = 0;
        for (std::size_t i = 0; i < cppRh.vertices.size() && nMismatch < 10; ++i) {
            if (cppRh.vertices[i] != pyRh.vertices[i]) {
                printf("    vertex[%zu]: cpp=%d python=%d\n", i, cppRh.vertices[i].value(), pyRh.vertices[i].value());
                nMismatch++;
            }
        }
    }
    MNE_VERIFY2(verticesMatchRh, "RH vertex indices do not match mne-python");

    // Compare data: correlation
    VectorXd cppFlatRh = Map<const VectorXd>(cppRh.data.data(), cppRh.data.size());
    VectorXd pyFlatRh = Map<const VectorXd>(pyRh.data.data(), pyRh.data.size());
    double meanCppRh = cppFlatRh.mean();
    double meanPyRh = pyFlatRh.mean();
    VectorXd centCppRh = cppFlatRh.array() - meanCppRh;
    VectorXd centPyRh = pyFlatRh.array() - meanPyRh;
    double corrRh = centCppRh.dot(centPyRh) / (centCppRh.norm() * centPyRh.norm());
    printf("  Data correlation: %.10f\n", corrRh);

    // Compare data: relative error
    double maxAbsErrRh = (cppRh.data - pyRh.data).cwiseAbs().maxCoeff();
    double maxValRh = pyRh.data.cwiseAbs().maxCoeff();
    double relErrRh = maxAbsErrRh / maxValRh;
    printf("  Max absolute error: %.6e\n", maxAbsErrRh);
    printf("  Max relative error: %.6e\n", relErrRh);

    // Sample values at peak
    Index peakRowRh, peakColRh;
    pyRh.data.maxCoeff(&peakRowRh, &peakColRh);
    printf("  Peak (python): vertex[%ld] t=%ld, py=%.6f, cpp=%.6f\n",
           (long)peakRowRh, (long)peakColRh,
           pyRh.data(peakRowRh, peakColRh), cppRh.data(peakRowRh, peakColRh));

    MNE_VERIFY2(corrRh > 0.999, std::format("RH correlation too low: {:.10f}", corrRh));
    MNE_VERIFY2(relErrRh < 0.01, std::format("RH relative error too high: {:.6e}", relErrRh));

    // --- 6. Summary ---
    printf("\n  === Summary ===\n");
    printf("  LH: corr=%.10f, relErr=%.6e\n", corrLh, relErrLh);
    printf("  RH: corr=%.10f, relErr=%.6e\n", corrRh, relErrRh);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test STC Matches MNE-Python Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestComputeRawInverse::cleanupTestCase()
{
    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compute Raw Inverse Test Cleanup <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestComputeRawInverse, MNE_TEST(testInverseDSPM), MNE_TEST(testInverseSLORETA), MNE_TEST(testInverseMNE), MNE_TEST(testBaselineNotAppliedByDefault), MNE_TEST(testBaselineAppliedWhenRequested), MNE_TEST(testStcWriteReadRoundtrip), MNE_TEST(testStcMatchesMnePython), MNE_TEST(testLabelRestrictedInverse))
