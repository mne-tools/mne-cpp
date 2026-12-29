//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_cov_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests for the noise covariance of the dipole fit (picking without MEG-EEG cross terms,
 *           classification, regularisation, diagonal form, projection, eigendecomposition, whitening).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/inv/dipole_fit/detail/noise_covariance.h>
#include <mne/inv/dipole_fit/dipole_fit_data.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <cmath>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

/** A full covariance over named channels. */
Covariance fullCov(const StringList& names, const MatrixXd& data)
{
    Covariance cov;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.dim = static_cast<int>(names.size());
    cov.names = names;
    cov.data = data;
    return cov;
}

/** A channel of a kind and unit. */
ChannelInfo channel(const std::string& name, int kind, int unit)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.unit = unit;
    return ch;
}

} // namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestMNECovMatrix
{
private:
    std::string m_sResourcePath;

public:
    void initTestCase()
    {
        // Locate test data relative to the executable
        m_sResourcePath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/";
    }

    //=========================================================================================================
    // Picking keeps the order of the names and can drop the MEG-EEG cross terms
    //=========================================================================================================

    void testPickOmitsMegEeg()
    {
        MatrixXd data(3, 3);
        data << 1.0, 0.1, 0.2,
            0.1, 2.0, 0.3,
            0.2, 0.3, 3.0;
        Covariance cov = fullCov({"MEG 0111", "EEG 001", "MEG 0121"}, data);
        cov.bads = {"EEG 001"};

        const StringList names = {"MEG 0121", "EEG 001", "MEG 0111"};
        const auto picked = detail::pick_noise_cov(cov, names, true);
        MNE_VERIFY(picked);
        MNE_COMPARE(picked->names, names);
        MNE_COMPARE(picked->bads, cov.bads);
        MNE_COMPARE(picked->data(0, 0), 3.0);
        MNE_COMPARE(picked->data(0, 2), 0.2);
        MNE_COMPARE(picked->data(2, 0), 0.2);
        MNE_COMPARE(picked->data(0, 1), 0.0); // MEG-EEG
        MNE_COMPARE(picked->data(1, 2), 0.0);

        const auto kept = detail::pick_noise_cov(cov, names, false);
        MNE_VERIFY(kept);
        MNE_COMPARE(kept->data(0, 1), 0.3);
        MNE_VERIFY(!detail::pick_noise_cov(cov, StringList{"MEG 9999"}, false));
        MNE_VERIFY(!detail::pick_noise_cov(cov, StringList{}, false));
    }

    //=========================================================================================================
    // Regularisation adds a fraction of the average variance of each channel type
    //=========================================================================================================

    void testClassifyAndRegularize()
    {
        Covariance cov = fullCov({"MEG 0111", "MEG 0112", "MEG 0113", "EEG 001"}, Vector4d(1.0, 3.0, 4.0, 8.0).asDiagonal());
        const std::vector<ChannelInfo> chs = {channel("MEG 0111", FIFFV_MEG_CH, FIFF_UNIT_T),
                                              channel("MEG 0112", FIFFV_MEG_CH, FIFF_UNIT_T_M),
                                              channel("MEG 0113", FIFFV_MEG_CH, FIFF_UNIT_T_M),
                                              channel("EEG 001", FIFFV_EEG_CH, FIFF_UNIT_V)};
        MNE_VERIFY(!detail::classify_noise_channels(cov, {}));
        MNE_VERIFY(detail::classify_noise_channels(cov, chs));
        MNE_COMPARE(cov.chClass, Vector4i(FIFFV_MNE_COV_CH_MEG_MAG, FIFFV_MNE_COV_CH_MEG_GRAD, FIFFV_MNE_COV_CH_MEG_GRAD, FIFFV_MNE_COV_CH_EEG));

        detail::regularize_noise_cov(cov, Vector3f(0.5f, 0.1f, 0.25f));
        MNE_VERIFY(std::abs(cov.data(0, 0) - 1.5) < 1e-6);
        MNE_VERIFY(std::abs(cov.data(1, 1) - 3.35) < 1e-6);
        MNE_VERIFY(std::abs(cov.data(2, 2) - 4.35) < 1e-6);
        MNE_VERIFY(std::abs(cov.data(3, 3) - 10.0) < 1e-6);
        MNE_COMPARE(cov.data(0, 1), 0.0);
    }

    //=========================================================================================================
    // Revert to diag
    //=========================================================================================================

    void testRevertToDiag()
    {
        MatrixXd data(3, 3);
        data << 4.0, 0.5, 0.5,
            0.5, 9.0, 0.5,
            0.5, 0.5, 16.0;
        Covariance cov = fullCov({"a", "b", "c"}, data);
        cov.eig = Vector3d::Ones();
        cov.eigvec = Matrix3d::Identity();

        detail::revert_noise_cov_to_diag(cov);
        MNE_VERIFY(cov.diag);
        MNE_COMPARE(cov.data.cols(), Index{1});
        MNE_COMPARE(VectorXd(cov.data.col(0)), Vector3d(4.0, 9.0, 16.0));
        MNE_COMPARE(cov.eig.size(), Index{0});
        MNE_COMPARE(detail::noise_whitener(cov).diagonal(), Vector3d(0.5, 1.0 / 3.0, 0.25));
    }

    //=========================================================================================================
    // A new selection always starts from the single-trial covariance, not the previous average.
    //=========================================================================================================

    void testReselectEegNoise()
    {
        constexpr int count = 21;
        Evoked meas;
        meas.nave = 16;
        meas.info.nchan = count;
        DipoleFitData fit;
        auto& original = fit.noise_orig.emplace();
        original.diag = true;
        original.dim = count;
        original.data = VectorXd::Constant(count, 9e-12); // 3 µV single-trial standard deviation
        original.chClass = VectorXi::Constant(count, FIFFV_MNE_COV_CH_EEG);
        for (int k = 0; k < count; ++k) {
            original.names.push_back("EEG " + std::to_string(k));
            meas.info.chs.push_back(channel("EEG " + std::to_string(count - k - 1), FIFFV_EEG_CH, FIFF_UNIT_V));
        }

        // Omit the first measurement channel, the last covariance channel. The other 20 are sufficient.
        std::vector<int> selected(count, 1);
        selected.front() = 0;
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, selected.data()), 0);
        MNE_COMPARE(fit.whitener(0, 0), 4e6 / 3.0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 4e6 / 90.0);

        // Clearing the mask at the same nave must remove the 30-fold standard-deviation penalty.
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, nullptr), 0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 4e6 / 3.0);
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, 4, selected.data()), 0);
        MNE_COMPARE(fit.whitener(0, 0), 2e6 / 3.0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 2e6 / 90.0);

        // A rejected selection must not leave a stale whitener without its matching covariance.
        selected[1] = 0;
        MNE_VERIFY(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, selected.data()) < 0);
        MNE_VERIFY(fit.noise);
        MNE_COMPARE(fit.nave, 4);
        MNE_COMPARE(fit.noise->data(count - 1, 0) * 1e12, 2025.0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 2e6 / 90.0);
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, nullptr, -1, nullptr), 0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 1e6 / 3.0);

        // Fixed noise still follows the mask, but its variance is independent of the trial count.
        fit.fixed_noise = true;
        selected[1] = 1;
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, selected.data()), 0);
        MNE_COMPARE(DipoleFitData::scale_dipole_fit_noise_cov(&fit, 4), 0);
        MNE_COMPARE(fit.whitener(0, 0), 1e6 / 3.0);
        MNE_COMPARE(fit.whitener(count - 1, count - 1), 1e6 / 90.0);
        original.chClass.resize(0);
        MNE_VERIFY(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, selected.data()) < 0);
    }

    void testCorrelatedAverageNoise()
    {
        // In µV² the difference mode has eigenvalue 4 - 1 = 3. A [1, -1] µV field
        // therefore has whitened squared norm 2 * nave / 3, independent of eigenvector signs.
        Matrix2d data;
        data << 4e-12, 1e-12, 1e-12, 4e-12;
        DipoleFitData fit;
        fit.noise_orig = fullCov({"EEG 1", "EEG 2"}, data);
        fit.noise_orig->chClass = Vector2i::Constant(FIFFV_MNE_COV_CH_EEG);
        Evoked meas;
        meas.nave = 3;
        const Vector2d field(1e-6, -1e-6);
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, nullptr), 0);
        MNE_VERIFY(std::abs((fit.whitener * field).squaredNorm() - 2.0) < 1e-6);
        MNE_COMPARE(DipoleFitData::scale_noise_cov(&fit, 12), 0);
        MNE_VERIFY(std::abs((fit.whitener * field).squaredNorm() - 8.0) < 1e-6);
        MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, 6, nullptr), 0);
        MNE_VERIFY(std::abs((fit.whitener * field).squaredNorm() - 4.0) < 1e-6);
        MNE_VERIFY(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, 0, nullptr) < 0);
        MNE_VERIFY(DipoleFitData::scale_noise_cov(&fit, 0) < 0);
        MNE_VERIFY(DipoleFitData::scale_dipole_fit_noise_cov(&fit, -1) < 0);

        // A full covariance that cannot be decomposed must not replace the last working one.
        fit.noise_orig->chClass.resize(0);
        MNE_VERIFY(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, nullptr) < 0);
        MNE_VERIFY(fit.noise && fit.noise->eig.size() == 2);
        MNE_COMPARE(fit.nave, 6);
        MNE_VERIFY(std::abs((fit.whitener * field).squaredNorm() - 4.0) < 1e-6);
    }

    //=========================================================================================================
    // Projection from both sides
    //=========================================================================================================

    void testProject()
    {
        Covariance cov = fullCov({"a", "b"}, Matrix2d::Identity());
        Matrix2d proj;
        proj << 0.5, -0.5,
            -0.5, 0.5; // removes (1, 1) / sqrt(2)
        MNE_VERIFY(detail::project_noise_cov(cov, proj));
        MNE_VERIFY((cov.data - proj).cwiseAbs().maxCoeff() < 1e-15);
        MNE_VERIFY(!detail::project_noise_cov(cov, Matrix3d::Identity()));
    }

    //=========================================================================================================
    // File I/O and decomposition: sample_audvis-cov.fif as mne.read_cov reads it
    //=========================================================================================================

    void testReadSampleCov()
    {
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(covFile))) {
            MNE_SKIP("Test data not available");
        }

        const auto cov = read_cov(covFile);
        MNE_VERIFY(cov);
        MNE_COMPARE(cov->dim, 366);
        MNE_COMPARE(static_cast<int>(cov->names.size()), cov->dim);

        bool hasMEG = false, hasEEG = false;
        for (const auto& name : cov->names) {
            if (name.starts_with("MEG"))
                hasMEG = true;
            if (name.starts_with("EEG"))
                hasEEG = true;
        }
        MNE_VERIFY(hasMEG);
        MNE_VERIFY(hasEEG);
    }

    //=========================================================================================================
    // Eigendecomposition and whitening
    //=========================================================================================================

    void testDecomposeEigen()
    {
        // A well-conditioned covariance whitens to unit variance
        Matrix3d data;
        data << 4.0, 1.0, 0.0,
            1.0, 3.0, 0.5,
            0.0, 0.5, 2.0;
        Covariance cov = fullCov({"ch1", "ch2", "ch3"}, data);
        MNE_VERIFY(detail::noise_whitener(cov).size() == 0); // not decomposed
        MNE_VERIFY(!detail::decompose_noise_cov(cov));       // not classified

        cov.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_MAG);
        MNE_VERIFY(detail::decompose_noise_cov(cov));
        MNE_COMPARE(cov.eig.size(), Index{3});
        MNE_VERIFY(cov.eig[0] <= cov.eig[1] && cov.eig[1] <= cov.eig[2]);
        const MatrixXd whitener = detail::noise_whitener(cov);
        MNE_VERIFY((whitener * data * whitener.transpose() - Matrix3d::Identity()).cwiseAbs().maxCoeff() < 1e-6);

        // A rank-deficient one keeps a zero component, and a requested rank drops more
        Covariance deficient = fullCov({"ch1", "ch2", "ch3"}, Vector3d(1.0, 1.0, 1.0) * Vector3d(1.0, 1.0, 1.0).transpose() + Vector3d(1.0, -1.0, 0.0) * Vector3d(1.0, -1.0, 0.0).transpose());
        deficient.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_GRAD);
        MNE_VERIFY(detail::decompose_noise_cov(deficient));
        MNE_COMPARE(deficient.eig[0], 0.0);
        MNE_VERIFY(deficient.eig[1] > 0.0);
        MNE_COMPARE(detail::noise_whitener(deficient).row(0).norm(), 0.0);

        Covariance ranked = fullCov({"ch1", "ch2", "ch3"}, data);
        ranked.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_MAG);
        MNE_VERIFY(detail::decompose_noise_cov(ranked, 2));
        MNE_COMPARE(ranked.eig[0], 0.0);
        MNE_VERIFY(ranked.eig[1] > 0.0);
    }
};

MNE_TEST_MAIN(TestMNECovMatrix, MNE_TEST(testPickOmitsMegEeg), MNE_TEST(testClassifyAndRegularize), MNE_TEST(testRevertToDiag), MNE_TEST(testReselectEegNoise), MNE_TEST(testCorrelatedAverageNoise), MNE_TEST(testProject), MNE_TEST(testReadSampleCov), MNE_TEST(testDecomposeEigen))
