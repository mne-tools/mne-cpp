//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_crossval_covariance.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Exemplary cross-validation test: MNE-CPP Ledoit-Wolf covariance
 *           vs. scikit-learn reference via MNE-Python.
 *
 *           This test demonstrates the canonical pattern for comparing a
 *           C++ algorithm output against a Python reference implementation.
 *           It can serve as a template for future cross-validation tests.
 *
 *  Pattern overview:
 *  -----------------------------------------------------------------
 *    1. Both sides load the same raw FIFF file (sample data).
 *    2. C++  computes the result using the library under test.
 *    3. Python computes the reference via numpy.savetxt → temp file.
 *    4. C++  reads the file-based result with mne::read_matrix.
 *    5. Element-wise comparison within a numeric tolerance.
 *  -----------------------------------------------------------------
 *
 *  When Python / MNE-Python / scikit-learn are not available the test
 *  gracefully skips rather than failing CI.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/python_guard.h"
#include "../common/python_test_helper.h"
#include <mne/base/log.h>
#include <mne/base/temporary_directory.h>
#include <mne/stats/covariance_estimator.h>
#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/math/matrix_io.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestCrossvalCovariance
 *
 * @brief Cross-validates MNE-CPP Ledoit-Wolf covariance against scikit-learn.
 *
 * This test is designed as a *template* — copy it and swap out:
 *   - The C++ algorithm call
 *   - The Python reference snippet
 *   - The comparison tolerance
 * to create new cross-validation tests for any algorithm.
 */
class TestCrossvalCovariance
{
public:
    void initTestCase();

    //--- Cross-validation tests (require Python + mne + sklearn) ---
    void testLedoitWolfCovarianceVsPython();
    void testLedoitWolfShrinkageVsPython();

    //--- Standalone smoke test (always runs) ---
    void testLedoitWolfSmokeTest();

    void cleanupTestCase();

private:
    /** @brief MNE-CPP side: load raw data and compute Ledoit-Wolf covariance. */
    void computeCppCovariance();

    /** @brief Python side: compute reference Ledoit-Wolf covariance via scikit-learn. */
    void computePythonCovariance();

    // Shared test state
    std::string m_sDataPath;
    std::string m_sRawFile;
    TemporaryDirectory m_tempDir{"test_crossval_covariance"};

    PythonTestHelper m_pyHelper;
    bool m_bPythonAvailable = false;

    // C++ results
    MatrixXd m_cppCov;
    double m_cppAlpha = -1.0;

    // Python results
    mne::Matrix<double> m_pyCov;
    double m_pyAlpha = -1.0;

    // Number of MEG channels used (for sanity checks)
    int m_nChannels = 0;
};

//=============================================================================================================

void TestCrossvalCovariance::initTestCase()
{
    // --- Paths ---
    // Forward slashes: the path goes into Python string literals, where a backslash starts an escape
    m_sDataPath = mne::utf8_from_path(PythonTestHelper::test_data_path().generic_u8string()) + "/";
    m_sRawFile = m_sDataPath + "MEG/sample/sample_audvis_trunc_raw.fif";

    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_sRawFile)), std::format("Test data not found: {}", m_sRawFile));
    MNE_VERIFY(m_tempDir.is_valid());

    // --- Python availability ---
    // Report status explicitly so test output always shows what was found.
    bool hasPython = m_pyHelper.is_python_available();
    bool hasMne = hasPython && m_pyHelper.has_package("mne");
    bool hasSklearn = hasPython && m_pyHelper.has_package("sklearn");
    m_bPythonAvailable = hasMne && hasSklearn;

    Log::debug("Python detection: python3= {} mne= {} sklearn= {} MNE_REQUIRE_PYTHON= {}", hasPython, hasMne, hasSklearn, PythonTestHelper::is_python_required());

    // --- C++ covariance (always computed) ---
    computeCppCovariance();

    // --- Python covariance (if available) ---
    if (m_bPythonAvailable) {
        computePythonCovariance();
    }
}

//=============================================================================================================

void TestCrossvalCovariance::computeCppCovariance()
{
    // 1. Load raw FIFF file
    Raw raw = read_raw_fif(mne::path_from_utf8(m_sRawFile)).value();

    // 2. Pick MEG channels only
    RowVectorXi picks = raw.info.pick_types(true /*meg*/,
                                            false /*eeg*/,
                                            false /*stim*/);
    m_nChannels = picks.size();
    MNE_VERIFY2(m_nChannels > 0, "No MEG channels found in raw file");

    // 3. Read ~1 second of data (enough for stable covariance, fast in CI)
    fiff_int_t from = raw.first_samp;
    fiff_int_t to = std::min(raw.first_samp + static_cast<fiff_int_t>(raw.info.sfreq), raw.last_samp);

    MatrixXd data, times;
    raw.read_raw_segment(data, times, from, to, picks);

    MNE_COMPARE(data.rows(), static_cast<int>(m_nChannels));
    MNE_VERIFY(data.cols() > 0);

    // 4. Zero-mean the data (required by Ledoit-Wolf)
    data.colwise() -= data.rowwise().mean();

    // 5. Compute Ledoit-Wolf covariance
    auto [cov, alpha] = CovarianceEstimator::ledoitWolf(data);
    m_cppCov = cov;
    m_cppAlpha = alpha;

    MNE_COMPARE(m_cppCov.rows(), m_nChannels);
    MNE_COMPARE(m_cppCov.cols(), m_nChannels);
    MNE_VERIFY(m_cppAlpha >= 0.0 && m_cppAlpha <= 1.0);

    Log::debug("C++ Ledoit-Wolf: channels = {} , samples = {} , shrinkage = {}", m_nChannels, data.cols(), m_cppAlpha);
}

//=============================================================================================================

void TestCrossvalCovariance::computePythonCovariance()
{
    const std::filesystem::path covFilePath = m_tempDir.file_path("py_cov.txt");

    //
    // Python snippet: use the same data reading approach as C++ side
    // and compute Ledoit-Wolf via sklearn.covariance.ledoit_wolf().
    //
    // Key: we pick MEG channels, read ~1 second from first_samp, zero-mean,
    // and call ledoit_wolf(data.T) to get (covariance, shrinkage).
    //
    // The covariance matrix is saved to a file via np.savetxt for
    // full double-precision round-trip. The shrinkage scalar is printed
    // to stdout for evalDouble-style capture.
    //
    const std::string pyCode = std::format(
        "import mne\n"
        "import numpy as np\n"
        "from sklearn.covariance import ledoit_wolf\n"
        "\n"
        "raw = mne.io.read_raw_fif('{}', preload=True, verbose=False)\n"
        "raw.pick('meg')\n"
        "sfreq = raw.info['sfreq']\n"
        "first = raw.first_samp\n"
        "last  = min(first + int(sfreq), raw.last_samp)\n"
        "\n"
        "# Extract the same segment as C++: first_samp .. first_samp + sfreq\n"
        "data = raw.get_data(start=0, stop=last - first + 1)\n"
        "\n"
        "# Zero-mean (row-wise, matching C++ convention)\n"
        "data = data - data.mean(axis=1, keepdims=True)\n"
        "\n"
        "# Ledoit-Wolf (sklearn expects samples x features)\n"
        "cov, shrinkage = ledoit_wolf(data.T)\n"
        "\n"
        "# Save covariance matrix to file (full precision)\n"
        "np.savetxt('{}', cov, fmt='%.17e')\n"
        "\n"
        "# Print shrinkage to stdout\n"
        "print(f'{{shrinkage:.17e}}')\n",
        m_sRawFile, mne::utf8_from_path(covFilePath.generic_u8string()));

    // Run Python and capture both the file and stdout
    const PythonRunnerResult result = m_pyHelper.eval(pyCode, std::chrono::minutes(2));
    MNE_VERIFY2(result.success, std::format("Python failed (exit {}): {}", result.exit_code, result.std_err).c_str());

    // Parse shrinkage from stdout
    const std::optional<double> alpha = mne::to_double(mne::trimmed(result.std_out));
    MNE_VERIFY2(alpha, std::format("Could not parse shrinkage: '{}'", result.std_out).c_str());
    m_pyAlpha = *alpha;

    // Read covariance matrix from file
    MNE_VERIFY2(mne::read_matrix(m_pyCov, covFilePath), "Failed to read Python covariance matrix from file");

    MNE_COMPARE(m_pyCov.extent(0), static_cast<std::size_t>(m_nChannels));
    MNE_COMPARE(m_pyCov.extent(1), static_cast<std::size_t>(m_nChannels));

    Log::debug("Python Ledoit-Wolf: shrinkage = {}", m_pyAlpha);
}

//=============================================================================================================

void TestCrossvalCovariance::testLedoitWolfCovarianceVsPython()
{
    GUARD_PYTHON(m_bPythonAvailable,
                 "Python/MNE-Python/scikit-learn not available");

    //
    // Compare covariance matrices element-wise.
    //
    // Tolerance notes:
    //   - Both implementations follow the Ledoit & Wolf (2004) analytic formula.
    //   - Numerical differences arise from floating-point summation order and
    //     potential differences in how the sample covariance is normalized
    //     (1/n vs 1/(n-1)). sklearn uses 1/(n-1) by default (assume_centered=False).
    //   - We use a relative tolerance on the Frobenius norm.
    //
    double frobCpp = m_cppCov.norm();
    const Eigen::Map<const MatrixXd> reference(m_pyCov.data_handle(), m_pyCov.extent(0), m_pyCov.extent(1));
    double frobDiff = (m_cppCov - reference).norm();
    double relDiff = frobDiff / frobCpp;

    Log::debug("Covariance Frobenius norm (C++): {}  diff: {}  relative: {}", frobCpp, frobDiff, relDiff);

    // Relative tolerance: 2% — generous enough for minor implementation
    // differences (e.g. normalization 1/n vs 1/(n-1)) but tight enough to
    // catch real bugs.
    const double kRelTol = 0.02;
    MNE_VERIFY2(relDiff < kRelTol,
                std::format("Covariance matrices differ by {} relative (tolerance: {})", relDiff, kRelTol));
}

//=============================================================================================================

void TestCrossvalCovariance::testLedoitWolfShrinkageVsPython()
{
    GUARD_PYTHON(m_bPythonAvailable,
                 "Python/MNE-Python/scikit-learn not available");

    //
    // Compare shrinkage coefficients.
    //
    double absDiff = std::abs(m_cppAlpha - m_pyAlpha);

    Log::debug("Shrinkage C++: {} Python: {} |diff|: {}", m_cppAlpha, m_pyAlpha, absDiff);

    // Absolute tolerance: 0.02 — both should agree on the shrinkage
    // coefficient within 2 percentage points.
    const double kAbsTol = 0.02;
    MNE_VERIFY2(absDiff < kAbsTol,
                std::format("Shrinkage coefficients differ by {} (C++={}, Python={}, tolerance={})", absDiff, m_cppAlpha,
                            m_pyAlpha, kAbsTol));
}

//=============================================================================================================

void TestCrossvalCovariance::testLedoitWolfSmokeTest()
{
    //
    // This test always runs (no Python dependency).
    // Validates basic properties of the C++ computation.
    //
    MNE_VERIFY(m_cppCov.rows() == m_nChannels);
    MNE_VERIFY(m_cppCov.cols() == m_nChannels);

    // Symmetric
    double asymmetry = (m_cppCov - m_cppCov.transpose()).norm();
    MNE_VERIFY2(asymmetry < 1e-12,
                std::format("Covariance not symmetric: asym={}", asymmetry));

    // Positive diagonal
    for (int i = 0; i < m_nChannels; ++i) {
        MNE_VERIFY2(m_cppCov(i, i) > 0.0,
                    std::format("Negative diagonal at index {}: {}", i, m_cppCov(i, i)));
    }

    // Shrinkage in [0, 1]
    MNE_VERIFY(m_cppAlpha >= 0.0);
    MNE_VERIFY(m_cppAlpha <= 1.0);
}

//=============================================================================================================

void TestCrossvalCovariance::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestCrossvalCovariance, MNE_TEST(testLedoitWolfCovarianceVsPython), MNE_TEST(testLedoitWolfShrinkageVsPython), MNE_TEST(testLedoitWolfSmokeTest))
