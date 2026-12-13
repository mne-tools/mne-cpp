//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_eloreta_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates inverse operator construction and the eLORETA kernel against mne-python.
 *
 * makeInverse_matchesPython builds 70-source (lh.V1) inverse operators with
 * MNE-CPP and compares them with mne-python's own on the same inputs:
 *
 *   inv = make_inverse_operator(info, restrict_forward_to_label(fwd, v1), cov,
 *                               loose=..., depth=..., fixed=...)
 *   (info = evoked.copy().pick(['mag', 'eeg'] | 'eeg').info for the rows without gradiometers)
 *   p = prepare_inverse_operator(inv, nave, 1/9, 'MNE')
 *   np.abs(p['sing']).sum(), per-source Frobenius norm sum of _assemble_kernel(p, None, 'MNE', None)[0]
 *   np.sum(1 / prepare_inverse_operator(inv, nave, 1/9, 'dSPM')['noisenorm'])
 *
 * The remaining slots build the operators once (loose and fixed) and
 * assemble the eLORETA kernel. Their reference values are mne-python run on
 * the very inverse operators MNE-CPP writes, so both sides start from the
 * same input:
 *
 *   inv = mne.minimum_norm.read_inverse_operator(<written by this test>)
 *   p = prepare_inverse_operator(inv, nave, 1/9, 'eLORETA',
 *                                method_params=dict(eps=1e-6, max_iter=100,
 *                                                   force_equal=fe))
 *   K = _assemble_kernel(p, None, 'eLORETA', None)[0]
 *   np.abs(K).sum(), np.abs(p['sing']).sum(), p['reginv'].sum()
 *
 * The same free operator feeds mne.minimum_norm.estimate_snr (sample evoked,
 * and a ramp of source 10's z column) and apply_inverse_raw on samples
 * 1000-1099 of sample_audvis_trunc_raw.fif, and the SNREstimate slots (SNR and
 * lambda2 per time against the MNE-C regularization run in numpy, predicted
 * data against apply_inverse's residual). mne-python reads the data with
 * the spaces dropped from the channel names, as MNE-CPP reads all names.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/inv/inv_convenience.h>
#include <mne/base/string_utils.h>
#include <mne/base/log.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/core/channel_name.h>
#include <mne/core/raw.h>
#include <mne/fs/label.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <vector>
#include <string>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestInvEloretaPython
 *
 * @brief Checks the eLORETA kernel against mne-python.
 */
class TestInvEloretaPython
{
private:
    static std::string data(const std::string& file);

    InverseOperator m_loose;
    InverseOperator m_fixed;
    Forward m_freeFwd;
    Evoked m_evoked;
    Info m_info;
    Covariance m_cov;
    Label m_v1;
    int m_nave = 0;

public:
    void initTestCase();
    void makeInverse_matchesPython_data();
    void makeInverse_matchesPython();
    void estimateSnr_matchesPython_data();
    void estimateSnr_matchesPython();
    void mneData_matchesPython_data();
    void mneData_matchesPython();
    void mneData_predictedMatchesPython();
    void applyInverseRaw_matchesPython_data();
    void applyInverseRaw_matchesPython();
    void kernel_matchesPython_data();
    void kernel_matchesPython();
    void noiseNorm_matchesPython_data();
    void noiseNorm_matchesPython();
    void writtenOperator_readsBack_data();
    void writtenOperator_readsBack();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

std::string TestInvEloretaPython::data(const std::string& file)
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/" + file;
}

//=============================================================================================================

void TestInvEloretaPython::initTestCase()
{
    const std::string fwdPath = data("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath))) {
        MNE_SKIP("Reference forward solution not found");
    }

    Label v1;
    MNE_VERIFY(Label::read(data("subjects/sample/label/lh.V1.label"), v1));
    m_v1 = v1;

    const Covariance cov = read_cov(data("MEG/sample/sample_audvis-cov.fif")).value();
    m_cov = cov;
    const Evoked evoked = read_evoked(data("MEG/sample/sample_audvis-ave.fif"), 0).value();
    m_nave = evoked.nave;
    m_info = evoked.info;
    m_evoked = evoked;

    const Forward freeFwd = Forward(fwdPath).pick_regions({v1});
    m_freeFwd = freeFwd;
    m_loose = InverseOperator::make_inverse_operator(evoked.info, freeFwd, cov, 0.2f, 0.8f, false, true);

    const Forward fixedFwd = Forward(fwdPath, {.force_fixed = true}).pick_regions({v1});
    MNE_VERIFY(fixedFwd.isFixedOrient());
    m_fixed = InverseOperator::make_inverse_operator(evoked.info, fixedFwd, cov, 0.0f, 0.8f, true, true);

    MNE_COMPARE(m_loose.nsource, 70);
    MNE_COMPARE(m_fixed.nsource, 70);
    // One depth weight per fixed-orientation source, three per free one.
    MNE_COMPARE(static_cast<int>(m_fixed.source_cov.data.rows()), 70);
    MNE_COMPARE(static_cast<int>(m_loose.source_cov.data.rows()), 210);
}

//=============================================================================================================

void TestInvEloretaPython::makeInverse_matchesPython_data()
{
    mne::test::add_column<std::string>("channels");
    mne::test::add_column<bool>("surfOri");
    mne::test::add_column<float>("loose");
    mne::test::add_column<float>("depth");
    mne::test::add_column<bool>("fixed");
    mne::test::add_column<int>("rows");
    mne::test::add_column<double>("singSum");
    mne::test::add_column<double>("kernelNormSum");
    mne::test::add_column<double>("dspmNormSum");
    mne::test::add_column<double>("nnZSum");
    mne::test::add_column<bool>("fixedFwd");
    mne::test::add_column<bool>("limitDepthChs");

    // The last column is the z sum of the source normals, inv['source_nn'][2::3, 2]
    // for free orientations (the tangential vectors are not unique) and all rows
    // for fixed ones; surface-oriented operators use the patch normals.
    mne::test::new_row("loose 0.2") << "all" << true << 0.2f << 0.8f << false << 210
                                    << 70.71887643595808 << 12172144.218271181 << 8.033782202042283e-08 << -2.3680535720497407 << false << true;
    // make_inverse_operator rotates a Cartesian forward to the surface itself, as mne-python does.
    mne::test::new_row("loose 0.2, Cartesian forward") << "all" << false << 0.2f << 0.8f << false << 210
                                                       << 70.71887643595808 << 12172144.218271181 << 8.033782202042283e-08 << -2.3680535720497407 << false << true;
    mne::test::new_row("free") << "all" << false << 1.0f << 0.8f << false << 210
                               << 71.9772089624631 << 10247045.448053062 << 6.85092011400161e-08 << 70.0 << false << true;
    mne::test::new_row("free, no depth") << "all" << false << 1.0f << 0.0f << false << 210
                                         << 68.06095753009956 << 7684027.38083116 << 4.63638351561198e-08 << 70.0 << false << true;
    mne::test::new_row("fixed from free") << "all" << true << 0.0f << 0.8f << true << 70
                                          << 67.61900529555693 << 17118113.357613612 << 1.1110428823216728e-07 << -2.3680535720497407 << false << true;
    // Without gradiometers the depth prior uses the magnetometers only, without MEG the EEG.
    mne::test::new_row("free, mag + EEG") << "mag+eeg" << false << 1.0f << 0.8f << false << 210
                                          << 45.03222412248094 << 8128373.9402625915 << 4.502307626683172e-08 << 70.0 << false << true;
    mne::test::new_row("free, EEG") << "eeg" << false << 1.0f << 0.8f << false << 210
                                    << 19.947459515348005 << 0.31427885424231744 << 2.9093402426567023e-08 << 70.0 << false << true;
    // Out-of-range loose and depth are clamped to 1 (mne-python loose=1, depth=1, surface-oriented).
    mne::test::new_row("loose and depth clamped") << "all" << true << 1.5f << 1.5f << false << 210
                                                  << 72.50986836150066 << 10989858.85323278 << 7.537441585025587e-08 << -2.3680535720497407 << false << true;
    // A fixed forward forces fixed = true; mne-python make_inverse_operator(fixed=True, depth=None).
    mne::test::new_row("fixed forward") << "all" << true << 0.0f << 0.0f << false << 70
                                        << 63.40034546591413 << 12939542.625511399 << 7.626999899259236e-08 << -2.3680535720497407 << true << true;
    // depth=dict(exp=0.8, limit_depth_chs=False): the depth prior uses gradiometers, magnetometers and EEG.
    mne::test::new_row("free, all depth channels") << "all" << false << 1.0f << 0.8f << false << 210
                                                   << 68.40798828918075 << 7903442.255312738 << 4.806491030935612e-08 << 70.0 << false << false;
}

//=============================================================================================================

void TestInvEloretaPython::makeInverse_matchesPython()
{
    MNE_FETCH(std::string, channels);
    MNE_FETCH(bool, surfOri);
    MNE_FETCH(float, loose);
    MNE_FETCH(float, depth);
    MNE_FETCH(bool, fixed);
    MNE_FETCH(int, rows);
    MNE_FETCH(double, singSum);
    MNE_FETCH(double, kernelNormSum);
    MNE_FETCH(double, dspmNormSum);
    MNE_FETCH(double, nnZSum);
    MNE_FETCH(bool, fixedFwd);
    MNE_FETCH(bool, limitDepthChs);

    const Forward fwd = Forward(data("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"), {.force_fixed = fixedFwd, .surf_ori = surfOri}).pick_regions({m_v1});
    Info info = m_info;
    if (channels == "mag+eeg")
        info = m_info.pick_info(m_info.pick_types("mag", true));
    else if (channels == "eeg")
        info = m_info.pick_info(m_info.pick_types(false, true));
    const InverseOperator inv = InverseOperator::make_inverse_operator(info, fwd, m_cov, loose, depth, fixed, limitDepthChs);
    MNE_COMPARE(inv.nsource, 70);
    MNE_COMPARE(static_cast<int>(inv.source_nn.rows()), rows);
    double nnZ = 0.0;
    for (int i = rows / 70 - 1; i < rows; i += rows / 70)
        nnZ += inv.source_nn(i, 2);
    MNE_VERIFY2(std::fabs(nnZ - nnZSum) <= 1e-5 * 70, std::format("normal z sum {:.17g}", nnZ));

    MinimumNorm mn(inv, 1.0f / 9.0f, "MNE");
    mn.doInverseSetup(m_nave, false);
    const MatrixXd& K = mn.getKernel();
    MNE_COMPARE(static_cast<int>(K.rows()), rows);
    // The forward and covariance are float32 on disk; 1e-5 is that precision
    // carried through the SVD, a wrong prior or orientation moves these by percent.
    const double gotSing = mn.getPreparedInverseOperator().sing.cwiseAbs().sum();
    MNE_VERIFY2(std::fabs(gotSing - singSum) <= 1e-5 * singSum, std::format("sing sum {:.17g}", gotSing));
    // Sum over sources of the Frobenius norm of their kernel rows, which does not
    // depend on the (non-unique) tangential basis of loose operators.
    const int nOri = rows / 70;
    double gotK = 0.0;
    for (int s = 0; s < 70; ++s)
        gotK += K.middleRows(s * nOri, nOri).norm();
    MNE_VERIFY2(std::fabs(gotK - kernelNormSum) <= 1e-5 * kernelNormSum, std::format("kernel norm sum {:.17g}", gotK));

    const InverseOperator dspm = inv.prepare_inverse_operator(m_nave, 1.0f / 9.0f, true);
    double normSum = 0.0;
    for (int i = 0; i < 70; ++i)
        normSum += 1.0 / dspm.noisenorm.coeff(i, i);
    MNE_VERIFY2(std::fabs(normSum - dspmNormSum) <= 1e-5 * dspmNormSum, std::format("sum 1/noisenorm {:.17g}", normSum));
}

//=============================================================================================================

void TestInvEloretaPython::estimateSnr_matchesPython_data()
{
    mne::test::add_column<double>("amplitude");
    mne::test::add_column<double>("snrSum");
    mne::test::add_column<double>("snr100");
    mne::test::add_column<double>("snr400");
    mne::test::add_column<double>("estSum");
    mne::test::add_column<double>("est100");
    mne::test::add_column<double>("est400");
    mne::test::add_column<int>("zeros");

    // V1 alone cannot explain the auditory response: snr_est never passes the
    // chi^2 test and stops at 1/sqrt(10 * 0.99^1000).
    mne::test::new_row("sample evoked") << 0.0 << 7857.236725834051 << 18.832819845852956 << 18.52793729689679
                                        << 20262.11598655369 << 48.12854153575698 << 48.12854153575698 << 0;
    // data = G[:, 32] * 3e-9 * (1..421): the first three samples have snr <= 1. The
    // closest chi^2 decision is 1e-5 relative away from the threshold.
    mne::test::new_row("source ramp") << 3e-9 << 22241.730511764537 << 25.288635517873463 << 100.40339448185408
                                      << 2850.5600179457488 << 2.772030260790861 << 13.980787564056596 << 3;
}

//=============================================================================================================

void TestInvEloretaPython::estimateSnr_matchesPython()
{
    MNE_FETCH(double, amplitude);
    MNE_FETCH(double, snrSum);
    MNE_FETCH(double, snr100);
    MNE_FETCH(double, snr400);
    MNE_FETCH(double, estSum);
    MNE_FETCH(double, est100);
    MNE_FETCH(double, est400);
    MNE_FETCH(int, zeros);

    Evoked evoked = m_evoked;
    if (amplitude > 0.0) {
        const VectorXd g = m_freeFwd.sol.data.col(32);
        const RowVectorXd ramp = RowVectorXd::LinSpaced(evoked.data.cols(), 1.0, static_cast<double>(evoked.data.cols())) * amplitude;
        evoked.data.setZero();
        for (int i = 0; i < g.size(); ++i)
            evoked.data.row(mne::channel_index(evoked.info.ch_names, m_freeFwd.sol.row_names[i])) = g(i) * ramp;
    }

    ScopedLogCapture capture;
    const auto [snr, est] = estimate_snr(evoked, m_loose);
    // Without a signal the estimation does not converge
    if (amplitude <= 0.0) {
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "[estimate_snr] SNR estimation did not converge."), capture.dump().c_str());
    }
    MNE_COMPARE(static_cast<int>(snr.size()), 421);
    MNE_COMPARE(static_cast<int>(est.size()), 421);
    MNE_VERIFY2(std::fabs(snr.sum() - snrSum) <= 1e-6 * snrSum, std::format("snr sum {:.17g}", snr.sum()));
    MNE_VERIFY(std::fabs(snr(100) - snr100) <= 1e-6 * snr100);
    MNE_VERIFY(std::fabs(snr(400) - snr400) <= 1e-6 * snr400);
    // snr_est is 1/sqrt(10 * 0.99^k), so an off-by-one iteration moves a value by 0.5%.
    MNE_VERIFY2(std::fabs(est.sum() - estSum) <= 1e-9 * estSum, std::format("est sum {:.17g}", est.sum()));
    MNE_VERIFY(std::fabs(est(100) - est100) <= 1e-9 * est100);
    MNE_VERIFY(std::fabs(est(400) - est400) <= 1e-9 * est400);
    MNE_COMPARE(static_cast<int>((est.array() == 0.0).count()), zeros);
}

//=============================================================================================================

void TestInvEloretaPython::mneData_matchesPython_data()
{
    mne::test::add_column<double>("amplitude");
    mne::test::add_column<double>("datapAbsSum");
    mne::test::add_column<double>("snrSum");
    mne::test::add_column<double>("snr100");
    mne::test::add_column<double>("lambda2Sum");
    mne::test::add_column<double>("lambda2_100");
    mne::test::add_column<double>("lambda2_400");
    mne::test::add_column<int>("hundreds");

    // p = prepare_inverse_operator(inv, nave, 1/9, 'MNE'); white = p['whitener'] @ p['proj'] @ data,
    // datap = p['eigen_fields']['data'] @ white, SNR = (white**2).sum(0) / 360 (= estimate_snr's snr**2)
    // and MNE-C noise_regularization in numpy: lambda2 = 10 * 0.9**k until
    // sum((datap[:, t] * lambda2 / (sing**2 + lambda2))**2) < chi2.isf(1e-3, 209), 100 where SNR < 1.
    mne::test::new_row("sample evoked") << 0.0 << 1380634.501489471 << 146652.3428555677 << 354.67510619465145
                                        << 3.26430206181887e-11 << 7.259979873896993e-14 << 8.066644304329992e-14 << 0;
    mne::test::new_row("source ramp") << 3e-9 << 1337443.740125139 << 1564872.3486447309 << 639.5150849852365
                                      << 460.038001613079 << 0.0706965049015105 << 0.0026972160559060807 << 3;
}

//=============================================================================================================

void TestInvEloretaPython::mneData_matchesPython()
{
    MNE_FETCH(double, amplitude);
    MNE_FETCH(double, datapAbsSum);
    MNE_FETCH(double, snrSum);
    MNE_FETCH(double, snr100);
    MNE_FETCH(double, lambda2Sum);
    MNE_FETCH(double, lambda2_100);
    MNE_FETCH(double, lambda2_400);
    MNE_FETCH(int, hundreds);

    Evoked evoked = m_evoked;
    if (amplitude > 0.0) {
        const VectorXd g = m_freeFwd.sol.data.col(32);
        const RowVectorXd ramp = RowVectorXd::LinSpaced(evoked.data.cols(), 1.0, static_cast<double>(evoked.data.cols())) * amplitude;
        evoked.data.setZero();
        for (int i = 0; i < g.size(); ++i)
            evoked.data.row(mne::channel_index(evoked.info.ch_names, m_freeFwd.sol.row_names[i])) = g(i) * ramp;
    }

    MinimumNorm mn(m_loose, 1.0f / 9.0f, "MNE");
    const SNREstimate mne = mn.estimateSNR(evoked);
    MNE_COMPARE(static_cast<int>(mne.datap.rows()), 210);
    MNE_COMPARE(static_cast<int>(mne.datap.cols()), 421);
    const double gotDatap = mne.datap.cwiseAbs().sum();
    MNE_VERIFY2(std::fabs(gotDatap - datapAbsSum) <= 1e-6 * datapAbsSum, std::format("datap sum {:.17g}", gotDatap));
    MNE_VERIFY2(std::fabs(mne.SNR.sum() - snrSum) <= 1e-6 * snrSum, std::format("SNR sum {:.17g}", mne.SNR.sum()));
    MNE_VERIFY(std::fabs(mne.SNR(100) - snr100) <= 1e-6 * snr100);
    // lambda2 is 10 * 0.9^k: one iteration off moves a value by 10%.
    const double gotLambda2 = mne.lambda2_est.sum();
    MNE_VERIFY2(std::fabs(gotLambda2 - lambda2Sum) <= 1e-6 * lambda2Sum, std::format("lambda2 sum {:.17g}", gotLambda2));
    MNE_VERIFY(std::fabs(mne.lambda2_est(100) - lambda2_100) <= 1e-6 * lambda2_100);
    MNE_VERIFY(std::fabs(mne.lambda2_est(400) - lambda2_400) <= 1e-6 * lambda2_400);
    MNE_COMPARE(static_cast<int>((mne.lambda2_est.array() == 100.0).count()), hundreds);
    MNE_COMPARE(mne.lambda2, mne.lambda2_est);
}

//=============================================================================================================

void TestInvEloretaPython::mneData_predictedMatchesPython()
{
    // lambda2 = trace_ratio / 9 = mean(sing**2) / 9 (power SNR 9, MNE-C op->nchan = number of
    // singular values); apply_inverse(evoked, inv, lambda2, 'MNE', return_residual=True):
    // predicted = data - residual.
    MinimumNorm mn(m_loose, 1.0f / 9.0f, "MNE");
    const SNREstimate mne = mn.estimateSNR(m_evoked, 9.0);
    MNE_VERIFY(std::fabs(mne.lambda2(0) - 0.19047619047619055) <= 1e-12);
    MNE_COMPARE(mne.lambda2.size(), mne.lambda2_est.size());
    MNE_COMPARE(static_cast<int>(mne.predicted.rows()), 364);
    const StringList& names = mn.getPreparedInverseOperator().noise_cov.names;
    MNE_COMPARE(names[5], std::string("MEG 0121"));
    MNE_COMPARE(names[300], std::string("MEG 2632"));
    const double absSum = mne.predicted.cwiseAbs().sum();
    MNE_VERIFY2(std::fabs(absSum - 0.047335931752795365) <= 1e-6 * 0.047335931752795365, std::format("predicted sum {:.17g}", absSum));
    MNE_VERIFY(std::fabs(mne.predicted(5, 100) - 1.2397408293656668e-13) <= 1e-6 * 1.2397408293656668e-13);
    MNE_VERIFY(std::fabs(mne.predicted(300, 250) - 3.511460530211612e-13) <= 1e-6 * 3.511460530211612e-13);
}

//=============================================================================================================

void TestInvEloretaPython::applyInverseRaw_matchesPython_data()
{
    mne::test::add_column<std::string>("method");
    mne::test::add_column<double>("absSum");
    mne::test::add_column<double>("value10_5");
    mne::test::add_column<double>("value60_50");

    // apply_inverse_raw(raw, inv, 1/9, method, start=1000, stop=1100) with mne-python's own
    // inv = make_inverse_operator(evoked.info, restrict_forward_to_label(fwd, v1), cov, loose=0.2, depth=0.8), all
    // channel names without spaces (it gives the values of the operator MNE-CPP writes to 1e-8)
    mne::test::new_row("dSPM") << "dSPM" << 17077.106710312397 << 3.192832668631093 << 0.9112627081324507;
    mne::test::new_row("MNE") << "MNE" << 0.00015185017745504757 << 2.4291241563018935e-08 << 6.904126653216157e-09;
}

//=============================================================================================================

void TestInvEloretaPython::applyInverseRaw_matchesPython()
{
    MNE_FETCH(std::string, method);
    MNE_FETCH(double, absSum);
    MNE_FETCH(double, value10_5);
    MNE_FETCH(double, value60_50);

    const Raw raw = read_raw_fif(data("MEG/sample/sample_audvis_trunc_raw.fif")).value();
    const int from = raw.first_samp + 1000;

    const SourceEstimate stc = apply_inverse_raw(raw, m_loose, 1.0f / 9.0f, method, from, from + 99);
    MNE_COMPARE(static_cast<int>(stc.data.rows()), 70);
    MNE_COMPARE(static_cast<int>(stc.data.cols()), 100);
    MNE_COMPARE(stc.tmin, static_cast<float>(from) / raw.info.sfreq);
    MNE_VERIFY2(std::fabs(stc.data.cwiseAbs().sum() - absSum) <= 1e-5 * absSum,
                std::format("abs sum {:.17g}", stc.data.cwiseAbs().sum()));
    MNE_VERIFY(std::fabs(stc.data(10, 5) - value10_5) <= 1e-5 * value10_5);
    MNE_VERIFY(std::fabs(stc.data(60, 50) - value60_50) <= 1e-5 * value60_50);

    // mne.minimum_norm.apply_inverse_epochs uses nave=1 like apply_inverse_raw, so an epoch holding these samples
    // gets the same values; the second epoch is the same data with the opposite sign
    MatrixXd segment, times;
    raw.read_raw_segment(segment, times, from, from + 99, Info::pick_channels(raw.info.ch_names, m_loose.noise_cov.names));
    const std::vector<SourceEstimate> epochs = apply_inverse_epochs({segment, -segment}, m_loose, 1.0f / 9.0f, method, -0.1f, 0.002f);
    MNE_COMPARE(epochs.size(), std::size_t{2});
    for (const SourceEstimate& epoch : epochs) {
        MNE_COMPARE(epoch.tmin, -0.1f);
        MNE_COMPARE(epoch.tstep, 0.002f);
        MNE_VERIFY(std::fabs(epoch.data.cwiseAbs().sum() - absSum) <= 1e-5 * absSum);
    }
    MNE_VERIFY(std::fabs(epochs[0].data(10, 5) - value10_5) <= 1e-5 * value10_5);
    // dSPM/MNE on a free inverse report the norm over the three orientations, so the sign does not change it
    MNE_VERIFY(std::fabs(epochs[1].data(60, 50) - value60_50) <= 1e-5 * value60_50);
}

//=============================================================================================================

void TestInvEloretaPython::kernel_matchesPython_data()
{
    mne::test::add_column<std::string>("method");
    mne::test::add_column<bool>("fixed");
    mne::test::add_column<bool>("forceEqual");
    mne::test::add_column<int>("rows");
    mne::test::add_column<double>("kernelAbsSum");
    mne::test::add_column<double>("singSum");
    mne::test::add_column<double>("reginvSum");

    // MNE rows check the shared preparation; their sing/reginv are not compared (zero marks "skip").
    mne::test::new_row("MNE loose") << "MNE" << false << false << 210 << 110682612.61671561 << 0.0 << 0.0;
    mne::test::new_row("MNE fixed") << "MNE" << true << false << 70 << 106006220.75199796 << 0.0 << 0.0;
    mne::test::new_row("eLORETA loose independent") << "eLORETA" << false << false << 210 << 96478643.23133183 << 67.98721846773766 << 42.853400214515;
    mne::test::new_row("eLORETA loose force equal") << "eLORETA" << false << true << 210 << 96866113.76862757 << 67.8697853708028 << 42.10190537427339;
    mne::test::new_row("eLORETA fixed") << "eLORETA" << true << false << 70 << 96220687.40176067 << 65.19578191146573 << 35.54620323396668;
}

//=============================================================================================================

void TestInvEloretaPython::kernel_matchesPython()
{
    MNE_FETCH(std::string, method);
    MNE_FETCH(bool, fixed);
    MNE_FETCH(bool, forceEqual);
    MNE_FETCH(int, rows);
    MNE_FETCH(double, kernelAbsSum);
    MNE_FETCH(double, singSum);
    MNE_FETCH(double, reginvSum);

    MinimumNorm mn(fixed ? m_fixed : m_loose, 1.0f / 9.0f, method);
    mn.setELoretaOptions(100, 1e-6, forceEqual);
    mn.doInverseSetup(m_nave, false);

    const MatrixXd& K = mn.getKernel();
    MNE_COMPARE(static_cast<int>(K.rows()), rows);
    MNE_COMPARE(static_cast<int>(K.cols()), 364);

    // Both sides iterate to eps = 1e-6 on the weights from the same float32
    // operator, so the kernels agree to roughly 1e-6 relative; 1e-4 leaves a
    // margin for the different eigensolvers while a wrong update rule moves
    // the sums by percent.
    const double gotK = K.cwiseAbs().sum();
    MNE_VERIFY2(std::fabs(gotK - kernelAbsSum) <= 1e-4 * kernelAbsSum, std::format("|K| sum {:.17g}, mne-python {:.17g}", gotK, kernelAbsSum));

    // The estimate is the kernel applied, the three components of a free source combined; dSPM and sLORETA are
    // noise-normalised, MNE and eLORETA are not (mne.minimum_norm.apply_inverse)
    if (method == std::string("eLORETA") || method == std::string("MNE")) {
        const MatrixXd data = MatrixXd::Random(364, 4);
        const SourceEstimate estimate = mn.calculateInverse(data, 0.0f, 0.001f, false);
        const MatrixXd applied = K * data;
        const int nOri = rows / 70;
        MatrixXd expected(70, 4);
        for (int s = 0; s < 70; ++s) {
            expected.row(s) = nOri == 1 ? MatrixXd(applied.row(s)) : MatrixXd(applied.middleRows(s * nOri, nOri).colwise().norm());
        }
        MNE_COMPARE(estimate.data.rows(), expected.rows());
        MNE_VERIFY((estimate.data - expected).cwiseAbs().maxCoeff() <= 1e-12 * expected.cwiseAbs().maxCoeff());
    }

    if (method == std::string("eLORETA")) {
        // Two iterations are not enough: mne-python warns as well and keeps the unconverged weights.
        MinimumNorm early(fixed ? m_fixed : m_loose, 1.0f / 9.0f, method);
        early.setELoretaOptions(2, 1e-6, forceEqual);
        ScopedLogCapture capture;
        early.doInverseSetup(m_nave, false);
        MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "eLORETA weight fitting did not converge after 2 iterations"), capture.dump().c_str());
        MNE_COMPARE(static_cast<int>(early.getKernel().rows()), rows);
        MNE_VERIFY(std::fabs(early.getKernel().cwiseAbs().sum() - kernelAbsSum) > 1e-4 * kernelAbsSum);
    }

    if (singSum == 0.0) {
        return;
    }
    InverseOperator& inv = mn.getPreparedInverseOperator();
    const double gotSing = inv.sing.cwiseAbs().sum();
    MNE_VERIFY2(std::fabs(gotSing - singSum) <= 1e-4 * singSum, std::format("sing sum {:.17g}, mne-python {:.17g}", gotSing, singSum));
    const double gotReginv = inv.reginv.sum();
    MNE_VERIFY2(std::fabs(gotReginv - reginvSum) <= 1e-4 * reginvSum, std::format("reginv sum {:.17g}, mne-python {:.17g}", gotReginv, reginvSum));
}

//=============================================================================================================

void TestInvEloretaPython::noiseNorm_matchesPython_data()
{
    mne::test::add_column<bool>("fixed");
    mne::test::add_column<bool>("sLORETA");
    mne::test::add_column<double>("normSum");

    // np.sum(1 / prepare_inverse_operator(inv, nave, 1/9, method)['noisenorm'])
    mne::test::new_row("dSPM loose") << false << false << 8.033782240825505e-08;
    mne::test::new_row("sLORETA loose") << false << true << 1.9790974939286774e-07;
    mne::test::new_row("dSPM fixed") << true << false << 1.0650605045089541e-07;
    mne::test::new_row("sLORETA fixed") << true << true << 2.5912461249407486e-07;
}

//=============================================================================================================

void TestInvEloretaPython::noiseNorm_matchesPython()
{
    MNE_FETCH(bool, fixed);
    MNE_FETCH(bool, sLORETA);
    MNE_FETCH(double, normSum);

    const InverseOperator prepared = (fixed ? m_fixed : m_loose).prepare_inverse_operator(m_nave, 1.0f / 9.0f, !sLORETA, sLORETA);

    // One factor per source location, also for fixed orientation.
    MNE_COMPARE(static_cast<int>(prepared.noisenorm.rows()), 70);
    double sum = 0.0;
    for (int i = 0; i < 70; ++i) {
        const double v = prepared.noisenorm.coeff(i, i);
        MNE_VERIFY(v > 0.0);
        sum += 1.0 / v;
    }
    MNE_VERIFY2(std::fabs(sum - normSum) <= 1e-4 * normSum, std::format("sum 1/noisenorm {:.17g}, mne-python {:.17g}", sum, normSum));
}

//=============================================================================================================

void TestInvEloretaPython::writtenOperator_readsBack_data()
{
    mne::test::add_column<bool>("fixed");
    mne::test::new_row("loose") << false;
    mne::test::new_row("fixed") << true;
}

void TestInvEloretaPython::writtenOperator_readsBack()
{
    MNE_FETCH(bool, fixed);
    const InverseOperator& inv = fixed ? m_fixed : m_loose;

    mne::TemporaryDirectory dir;
    const std::filesystem::path path = dir.file_path("label-inv.fif");
    MNE_VERIFY(inv.write(path));
    const InverseOperator read(path);

    MNE_COMPARE(read.isFixedOrient(), fixed);
    MNE_COMPARE(read.nsource, inv.nsource);
    MNE_VERIFY(read.sing.isApprox(inv.sing, 1e-6));
    MNE_VERIFY(read.eigen_fields.data.isApprox(inv.eigen_fields.data, 1e-6));
    MNE_VERIFY(read.eigen_leads.data.isApprox(inv.eigen_leads.data, 1e-6));
    MNE_VERIFY(read.source_cov.data.isApprox(inv.source_cov.data, 1e-6));
    MNE_VERIFY(read.noise_cov.data.isApprox(inv.noise_cov.data, 1e-6));
    MNE_COMPARE(read.source_nn.rows(), inv.source_nn.rows());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestInvEloretaPython, MNE_TEST_DATA(makeInverse_matchesPython), MNE_TEST_DATA(estimateSnr_matchesPython), MNE_TEST_DATA(mneData_matchesPython), MNE_TEST(mneData_predictedMatchesPython), MNE_TEST_DATA(applyInverseRaw_matchesPython), MNE_TEST_DATA(kernel_matchesPython), MNE_TEST_DATA(noiseNorm_matchesPython), MNE_TEST_DATA(writtenOperator_readsBack))
