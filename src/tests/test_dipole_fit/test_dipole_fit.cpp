//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     test_dipole_fit.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     December, 2016
 * @brief    The dipole fit test implementation
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/inv/dipole_fit/dipole_fit_settings.h>
#include <mne/inv/dipole_fit/dipole_fit.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <string>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestDipoleFit
 *
 * @brief The TestDipoleFit class provides dipole fit tests
 *
 */
class TestDipoleFit
{
public:
    TestDipoleFit();

public:
    void initTestCase();
    void dipoleFitSimple();
    void dipoleFitAdvanced();
    void setupThatFailsWithEeg();
    void cleanupTestCase();

private:
    void compareFit();

    double epsilon;

    Dipole m_ECDSet;
    Dipole m_refECDSet;
};

//=============================================================================================================

TestDipoleFit::TestDipoleFit()
: epsilon(0.000001)
{
}

//=============================================================================================================

void TestDipoleFit::initTestCase()
{
    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Dipole Fit Init >>>>>>>>>>>>>>>>>>>>>>>>>\n");
}

//=============================================================================================================

void TestDipoleFit::dipoleFitSimple()
{
    printf("[checkpoint] dipoleFitSimple() entered\n");
    fflush(stdout);
    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Dipole FitSimple >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref_dip_fit.dat");
    std::string testFile;

    //*********************************************************************************************************
    // Dipole Fit Settings
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Dipole Fit Settings >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    //Following is equivalent to: --meas ../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif --set 1 --meg
    //--eeg --tmin 32 --tmax 148 --bmin -100 --bmax 0 --dip ../resources/data/mne-cpp-test-data/Result/dip_fit.dat
    DipoleFitSettings settings;
    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.measname = testFile;
    settings.is_raw = false;
    settings.setno = 1;
    settings.include_meg = true;
    settings.include_eeg = true;
    settings.tmin = 32.0f / 1000.0f;
    settings.tmax = 148.0f / 1000.0f;
    settings.bmin = -100.0f / 1000.0f;
    settings.bmax = 0.0f / 1000.0f;
    settings.dipname = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/dip_fit.dat";

    settings.checkIntegrity();

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Dipole Fit Settings Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Compute Dipole Fit
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compute Dipole Fit >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);

    printf("[checkpoint] Creating DipoleFit (simple)...\n");
    fflush(stdout);
    DipoleFit dipFit(&settings);
    printf("[checkpoint] DipoleFit created, calling calculateFit() (simple)...\n");
    fflush(stdout);
    Dipole set = dipFit.calculateFit();

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compute Dipole Fit Finished (simple, set size=%d) <<<<<<<<<<<<<<<<<<<<<<<<<\n", set.size());
    fflush(stdout);

    //*********************************************************************************************************
    // Write Read Dipole Fit
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Write Read Dipole Fit >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);

    MNE_VERIFY(set.save_dipoles_dip(mne::path_from_utf8(settings.dipname)));
    printf("[checkpoint] dipole file written (simple)\n");
    fflush(stdout);
    m_ECDSet = Dipole::read_dipoles_dip(mne::path_from_utf8(settings.dipname));
    printf("[checkpoint] dipole file read back (simple, size=%d)\n", m_ECDSet.size());
    fflush(stdout);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Write Read Dipole Fit Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Load reference MUSICDipole Set
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Load Dipole Fit Reference Set >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);
    m_refECDSet = Dipole::read_dipoles_dip(refFileName);
    printf("[checkpoint] reference loaded (simple, size=%d)\n", m_refECDSet.size());
    fflush(stdout);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Dipole Fit Reference Set Loaded <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Compare Fit
    //*********************************************************************************************************

    compareFit();
}

//=============================================================================================================

void TestDipoleFit::dipoleFitAdvanced()
{
    std::string refFileName(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref_dip-5120-bem-result.dat");
    std::string testFile;

    //*********************************************************************************************************
    // Dipole Fit Settings
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Dipole Fit Settings >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    //Following is equivalent to: --meas ../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif --set 1
    //--noise ../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif --bem ../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif
    //--mri ../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif --meg --tmin 150 --tmax 250 --tstep 10 --dip ../resources/data/mne-cpp-test-data/Result/dip-5120-bem_fit.dat
    //--mindist 0 --guessrad 100
    DipoleFitSettings settings;

    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.measname = testFile;

    settings.is_raw = false;
    settings.setno = 1;
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.tmin = 0.15f;
    settings.tmax = 0.25f;
    settings.tstep = 0.01f;

    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.bemname = testFile;

    settings.bmin = 1000000.0f;
    settings.bmax = 1000000.0f;

    settings.dipname = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/dip-5120-bem_fit.dat";

    settings.guess_mindist = 0.0f;
    settings.guess_rad = 0.1f;

    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.mriname = testFile;

    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.noisename = testFile;

    testFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(testFile)));
    settings.projnames.push_back(testFile);

    settings.checkIntegrity();

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Dipole Fit Settings Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Compute Dipole Fit
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compute Dipole Fit >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);

    printf("[checkpoint] Creating DipoleFit (advanced)...\n");
    fflush(stdout);
    DipoleFit dipFit(&settings);
    printf("[checkpoint] DipoleFit created, calling calculateFit() (advanced)...\n");
    fflush(stdout);
    Dipole set = dipFit.calculateFit();

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compute Dipole Fit Finished (advanced, set size=%d) <<<<<<<<<<<<<<<<<<<<<<<<<\n", set.size());
    fflush(stdout);

    //*********************************************************************************************************
    // Write Read Dipole Fit
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Write Read Dipole Fit >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);

    MNE_VERIFY(set.save_dipoles_dip(mne::path_from_utf8(settings.dipname)));
    printf("[checkpoint] dipole file written (advanced)\n");
    fflush(stdout);
    m_ECDSet = Dipole::read_dipoles_dip(mne::path_from_utf8(settings.dipname));
    printf("[checkpoint] dipole file read back (advanced, size=%d)\n", m_ECDSet.size());
    fflush(stdout);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Write Read Dipole Fit Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Load reference MUSICDipole Set
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Load Dipole Fit Reference Set >>>>>>>>>>>>>>>>>>>>>>>>>\n");
    fflush(stdout);
    m_refECDSet = Dipole::read_dipoles_dip(refFileName);
    printf("[checkpoint] reference loaded (advanced, size=%d)\n", m_refECDSet.size());
    fflush(stdout);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Dipole Fit Reference Set Loaded <<<<<<<<<<<<<<<<<<<<<<<<<\n");
    fflush(stdout);

    //*********************************************************************************************************
    // Compare Fit
    //*********************************************************************************************************

    compareFit();
}

//=============================================================================================================

void TestDipoleFit::setupThatFailsWithEeg()
{
    // With EEG the setup makes an EEG sphere model; a noise covariance that cannot be read ends the setup after the fit
    // data took the model. It was freed by the fit data and by DipoleFit once more (MNE Analyze ended in
    // analyze.dipoles.fit); now the fit says that it found nothing
    DipoleFitSettings settings;
    settings.measname = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(settings.measname)));
    settings.is_raw = false;
    settings.setno = 1;
    settings.include_meg = true;
    settings.include_eeg = true;
    settings.tmin = 0.07f;
    settings.tmax = 0.08f;
    settings.noisename = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/no-such-cov.fif";
    settings.checkIntegrity();
    const DipoleFit fit(&settings);
    MNE_COMPARE(fit.calculateFit().size(), 0);
}

//=============================================================================================================

void TestDipoleFit::compareFit()
{
    //*********************************************************************************************************
    // Write Read Dipole Fit
    //*********************************************************************************************************

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Compare Dipole Fits >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    MNE_VERIFY(m_refECDSet.size() == m_ECDSet.size());

    for (int i = 0; i < m_refECDSet.size(); ++i) {
        printf("Compare orig Dipole %d: %7.1f %7.1f %8.2f %8.2f %8.2f %8.3f %8.3f %8.3f %8.3f %6.1f\n", i,
               1000 * m_ECDSet[i].time, 1000 * m_ECDSet[i].time,
               1000 * m_ECDSet[i].rd[0], 1000 * m_ECDSet[i].rd[1], 1000 * m_ECDSet[i].rd[2],
               1e9 * m_ECDSet[i].Q.norm(), 1e9 * m_ECDSet[i].Q[0], 1e9 * m_ECDSet[i].Q[1], 1e9 * m_ECDSet[i].Q[2], 100.0 * m_ECDSet[i].good);
        printf("         ref Dipole %d: %7.1f %7.1f %8.2f %8.2f %8.2f %8.3f %8.3f %8.3f %8.3f %6.1f\n", i,
               1000 * m_refECDSet[i].time, 1000 * m_refECDSet[i].time,
               1000 * m_refECDSet[i].rd[0], 1000 * m_refECDSet[i].rd[1], 1000 * m_refECDSet[i].rd[2],
               1e9 * m_refECDSet[i].Q.norm(), 1e9 * m_refECDSet[i].Q[0], 1e9 * m_refECDSet[i].Q[1], 1e9 * m_refECDSet[i].Q[2], 100.0 * m_refECDSet[i].good);

        // Verbose diagnostics for CI debugging
        double dt = std::abs(m_ECDSet[i].time - m_refECDSet[i].time);
        double drd = (m_ECDSet[i].rd - m_refECDSet[i].rd).norm();
        double dQ = (m_ECDSet[i].Q - m_refECDSet[i].Q).norm();
        double dgood = std::abs(m_ECDSet[i].good - m_refECDSet[i].good);
        double dkhi2 = std::abs(m_ECDSet[i].khi2 - m_refECDSet[i].khi2);
        printf("  [diag] dipole %d: dt=%.10e drd=%.10e dQ=%.10e dgood=%.10e dkhi2=%.10e nfree=%d/%d valid=%d/%d\n",
               i, dt, drd, dQ, dgood, dkhi2,
               m_ECDSet[i].nfree, m_refECDSet[i].nfree,
               m_ECDSet[i].valid, m_refECDSet[i].valid);
        fflush(stdout);

        MNE_VERIFY(m_ECDSet[i].valid == m_refECDSet[i].valid);
        MNE_VERIFY(std::abs(m_ECDSet[i].time - m_refECDSet[i].time) < epsilon);
        MNE_VERIFY((m_ECDSet[i].rd - m_refECDSet[i].rd).norm() < epsilon);
        MNE_VERIFY((m_ECDSet[i].Q - m_refECDSet[i].Q).norm() < epsilon);
        MNE_VERIFY(std::abs(m_ECDSet[i].good - m_refECDSet[i].good) < epsilon);
        MNE_VERIFY(std::abs(m_ECDSet[i].khi2 - m_refECDSet[i].khi2) < epsilon);
        MNE_VERIFY(m_ECDSet[i].nfree == m_refECDSet[i].nfree);
    }

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Compare Dipole Fits Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestDipoleFit::cleanupTestCase()
{
    std::string outFile(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/dip-5120-bem_fit.dat");
    std::filesystem::remove(mne::path_from_utf8(outFile));

    outFile = std::string(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/dip_fit.dat");
    std::filesystem::remove(mne::path_from_utf8(outFile));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDipoleFit, MNE_TEST(dipoleFitSimple), MNE_TEST(dipoleFitAdvanced), MNE_TEST(setupThatFailsWithEeg))
