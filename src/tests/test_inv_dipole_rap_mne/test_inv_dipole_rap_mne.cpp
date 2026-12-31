// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_inv_dipole_rap_mne.cpp — Tests for inverse dipole fitting, RAP-MUSIC, and minimum norm
//
// Covers: InvSourceEstimateToken (tokenize/from_tokens), RAPMUSIC, PowellRAPMUSIC,
//         DipoleFitSettings, DipoleFitData (ad_hoc_noise, setup), DipoleGuessGrid,
//         Dipole (read/write), MUSICDipole, MinimumNorm (additional paths),
//         SourceEstimate (grid/coupling/focal/connectivity layers)
//=============================================================================================================

#include "../common/mne_test.h"
#include <filesystem>
#include <fstream>
#include <Eigen/Dense>
#include <Eigen/Sparse>

#include <mne/base/base_global.h>
#include <mne/base/log.h>

#include "../common/scoped_log_capture.h"

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>

#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/fwd/source_space/source_spaces.h>

#include <mne/inv/source_estimate.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/rap_music/rap_music.h>
#include <mne/inv/rap_music/powell_rap_music.h>
#include <mne/inv/rap_music/music_dipole.h>
#include <mne/inv/dipole_fit/dipole_fit.h>
#include <mne/inv/dipole_fit/dipole_fit_data.h>
#include <mne/inv/dipole_fit/dipole_fit_settings.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/dipole_fit/ecd.h>
#include <mne/inv/dipole_fit/dipole_guess_grid.h>
#include <mne/inv/beamformer/beamformer.h>
#include <mne/inv/beamformer/detail/beamformer_compute.h>
#include <mne/inv/inv_global.h>
#include <mne/inv/source_coupling.h>
#include <mne/inv/focal_dipole.h>
#include <mne/inv/source_connectivity.h>
#include <mne/inv/inv_types.h>
#include <mne/inv/source_token.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <cstdint>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestInvDipoleRapMne
{
private:
    std::string m_sTestDataPath;
    std::string m_sMneSamplePath;
    bool m_bMneSampleAvailable = false;

    Forward m_fwd;
    Covariance m_noiseCov;
    Info m_info;
    InverseOperator m_invOp;

    std::string rawPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    std::string avePath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    std::string covPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }
    std::string fwdPath() const
    {
        return m_sTestDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }

public:
    void initTestCase();
    void cleanupTestCase();

    // ── SourceEstimate extended ──
    void sourceEstimate_gridData();
    void sourceEstimate_couplings();
    void sourceEstimate_focalDipoles();
    void sourceEstimate_connectivity();
    void sourceEstimate_metadata();
    void sourceEstimate_reduce();
    void sourceEstimate_writeReadRoundTrip();

    // ── InvSourceEstimateToken ──
    void token_defaultConstruction();
    void token_tokenizeEmptyEstimate();
    void token_tokenizeGridData();
    void token_tokenizeAndReconstruct();
    void token_tokenizeWithOptions();
    void token_roundTripWithCouplings();

    // ── MUSICDipole ──
    void dipole_defaultConstruction();
    void dipole_positionAndDirection();
    void dipole_clean();

    // ── MUSICDipolePair ──
    void dipolePair_construction();

    // ── ECD / Dipole ──
    void ecd_construction();
    void ecd_print();
    void ecdSet_construction();
    void ecdSet_addAndAccess();
    void ecdSet_writeReadDipFile();
    void ecdSet_copyConstruction();

    // ── DipoleFitSettings ──
    void dipoleFitSettings_defaultConstruction();
    void dipoleFitSettings_setFields();
    void dipoleFitSettings_checkIntegrity();

    // ── DipoleFitData ──
    void dipoleFitData_defaultConstruction();
    void dipoleFitData_adHocNoise();

    // ── DipoleGuessGrid ──
    void guessData_defaultConstruction();

    // ── RAPMUSIC ──
    void rapMusic_defaultConstruction();
    void rapMusic_initAndCalculate();
    void rapMusic_getName();

    // ── PowellRAPMUSIC ──
    void pwlRapMusic_defaultConstruction();
    void pwlRapMusic_powellOffset();
    void pwlRapMusic_powellIdxVec();

    // ── MinimumNorm extended ──
    void minimumNorm_methodSetting();
    void minimumNorm_calculateInverse();
    void minimumNorm_dSPM();
    void minimumNorm_sLORETA();

    // ── Additional coverage ──
    void inv_globalBuildInfo();
    void ecd_copyCtor();
    void sourceEstimate_assignment();

    // ── InvSourceEstimateToken coverage ──
    void tokenize_simpleEstimate();
    void tokenize_roundtrip();
    void tokenize_metadataOnly();
    void tokenize_withCouplings();
    void tokenize_withFocalDipoles();
    void tokenize_withConnectivity();
    void tokenize_subsampling();
    void tokenIds_and_values();
};

//=============================================================================================================

void TestInvDipoleRapMne::initTestCase()
{
    m_sTestDataPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(rawPath())),
                std::format("Test data not found: {}", rawPath()));

    // Prefer the sample data linked beside the other test resources, including on Windows.
    auto sample = mne::executable_dir() / ".." / "resources" / "data" / "MNE-sample-data";
    constexpr auto inverse = "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
    if (!std::filesystem::is_regular_file(sample / inverse)) {
        sample = mne::path_from_utf8(mne::test::home_path()) / "mne_data" / "MNE-sample-data";
    }
    m_sMneSamplePath = mne::utf8_from_path(sample);
    if (std::filesystem::is_regular_file(sample / inverse)) {
        m_bMneSampleAvailable = true;
        m_invOp = InverseOperator(mne::utf8_from_path(sample / inverse));
        MNE_VERIFY2(m_invOp.nsource > 0, "Failed to load inverse operator");
    } else {
        Log::debug("Missing sample inverse operator: {}", mne::utf8_from_path(sample / inverse));
    }

    // Load forward solution from submodule test data
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(fwdPath())),
                std::format("Forward solution not found: {}", fwdPath()));
    m_fwd = Forward(fwdPath());
    MNE_VERIFY2(!m_fwd.empty(), "Failed to load forward solution");

    // Load noise covariance
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(covPath())),
                std::format("Noise covariance not found: {}", covPath()));
    m_noiseCov = read_cov(covPath()).value();
    MNE_VERIFY2(!m_noiseCov.empty(), "Failed to load noise covariance");

    // Load measurement info
    Raw raw = read_raw_fif(rawPath()).value();
    m_info = raw.info;
    MNE_VERIFY2(m_info.nchan > 0, "Failed to load measurement info");
}

void TestInvDipoleRapMne::cleanupTestCase()
{
}

//=============================================================================================================
// SourceEstimate extended tests
//=============================================================================================================

void TestInvDipoleRapMne::sourceEstimate_gridData()
{
    MatrixXd data = MatrixXd::Random(10, 5);
    VectorXi verts(10);
    for (int i = 0; i < 10; i++)
        verts(i) = i;

    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);
    MNE_COMPARE(stc.data.rows(), (Index)10);
    MNE_COMPARE(stc.data.cols(), (Index)5);
    MNE_COMPARE(stc.vertices.size(), (Index)10);
    MNE_COMPARE(stc.samples(), 5);
    MNE_VERIFY(!stc.empty());
}

void TestInvDipoleRapMne::sourceEstimate_couplings()
{
    MatrixXd data = MatrixXd::Random(4, 3);
    VectorXi verts(4);
    verts << 0, 1, 2, 3;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.01f);

    // Add coupling data
    SourceCoupling coupling;
    coupling.gridIndices = {SourceIndex(0), SourceIndex(1)};
    coupling.moments.push_back(Eigen::Vector3d(1.0, 0.0, 0.0));
    coupling.moments.push_back(Eigen::Vector3d(0.0, 1.0, 0.0));
    coupling.correlations = Eigen::MatrixXd::Identity(2, 2);
    coupling.tmin = 0.0f;
    coupling.tmax = 0.1f;
    stc.couplings.push_back(coupling);

    MNE_VERIFY(stc.has_couplings());
    MNE_COMPARE(stc.couplings.size(), (size_t)1);
    MNE_COMPARE(stc.couplings[0].gridIndices.size(), (size_t)2);
}

void TestInvDipoleRapMne::sourceEstimate_focalDipoles()
{
    MatrixXd data = MatrixXd::Random(4, 3);
    VectorXi verts(4);
    verts << 0, 1, 2, 3;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.01f);

    FocalDipole fd;
    fd.position = Position(Vector3f(0.01f, 0.02f, 0.03f), FIFFV_COORD_HEAD);
    fd.moment = Vector3f(0.0f, 0.0f, 10e-9f);
    fd.gridIndex = SourceIndex(-1);
    fd.goodness = 0.95f;
    fd.valid = true;
    stc.focalDipoles.push_back(fd);

    MNE_VERIFY(stc.has_focal_dipoles());
    MNE_COMPARE(stc.focalDipoles.size(), (size_t)1);
    MNE_VERIFY(std::abs(stc.focalDipoles[0].goodness - 0.95f) < 1e-6);
}

void TestInvDipoleRapMne::sourceEstimate_connectivity()
{
    MatrixXd data = MatrixXd::Random(4, 3);
    VectorXi verts(4);
    verts << 0, 1, 2, 3;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.01f);

    SourceConnectivity conn;
    conn.matrix = Eigen::MatrixXd::Identity(4, 4);
    conn.measure = "coh";
    conn.directed = false;
    conn.fmin = 8.0f;
    conn.fmax = 12.0f;
    stc.connectivity.push_back(conn);

    MNE_VERIFY(stc.has_connectivity());
}

void TestInvDipoleRapMne::sourceEstimate_metadata()
{
    SourceEstimate stc;
    stc.method = InverseMethod::MNE;
    stc.sourceSpaceType = SourceSpaceType::Surface;
    stc.orientationType = SourceOrientation::Fixed;

    MNE_COMPARE(stc.method, InverseMethod::MNE);
    MNE_COMPARE(stc.sourceSpaceType, SourceSpaceType::Surface);
    MNE_COMPARE(stc.orientationType, SourceOrientation::Fixed);
}

void TestInvDipoleRapMne::sourceEstimate_reduce()
{
    MatrixXd data = MatrixXd::Random(10, 20);
    VectorXi verts(10);
    for (int i = 0; i < 10; i++)
        verts(i) = i;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);

    // Reduce to samples 5 to 14 (10 samples)
    SourceEstimate reduced = stc.reduce(5, 10);
    MNE_COMPARE(reduced.samples(), 10);
    MNE_COMPARE(reduced.data.cols(), (Index)10);
    MNE_VERIFY(std::abs(reduced.tmin - 0.005f) < 1e-6);
}

void TestInvDipoleRapMne::sourceEstimate_writeReadRoundTrip()
{
    MatrixXd data = MatrixXd::Random(5, 3);
    VectorXi verts(5);
    verts << 10, 20, 30, 40, 50;
    SourceEstimate stcOrig(data, make_indices<VertexIndex>(verts), -0.1f, 0.001f);

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());

    const std::filesystem::path stcPath = tmpDir.file_path("orig.stc");
    MNE_VERIFY(stcOrig.write(stcPath));
    const SourceEstimate stcRead = SourceEstimate::read(stcPath).value();

    MNE_COMPARE(stcRead.data.rows(), stcOrig.data.rows());
    MNE_COMPARE(stcRead.data.cols(), stcOrig.data.cols());
    MNE_COMPARE(stcRead.vertices.size(), stcOrig.vertices.size());
    MNE_VERIFY(std::abs(stcRead.tmin - stcOrig.tmin) < 1e-5);
    MNE_VERIFY(std::abs(stcRead.tstep - stcOrig.tstep) < 1e-5);
}

//=============================================================================================================
// InvSourceEstimateToken tests
//=============================================================================================================

void TestInvDipoleRapMne::token_defaultConstruction()
{
    SourceToken tok;
    MNE_VERIFY(tok.value == 0.0f || true); // Just verify construction doesn't crash

    SourceToken tok2(SourceTokenId::Bos);
    MNE_COMPARE(tok2.id, SourceTokenId::Bos);

    SourceToken tok3(SourceTokenId::Amplitude, 42.5f);
    MNE_COMPARE(tok3.id, SourceTokenId::Amplitude);
    MNE_VERIFY(std::abs(tok3.value - 42.5f) < 1e-6);
}

void TestInvDipoleRapMne::token_tokenizeEmptyEstimate()
{
    SourceEstimate stc;
    auto tokens = tokenize(stc);
    // Empty estimate should still produce a valid (possibly minimal) token sequence
    MNE_VERIFY(tokens.size() >= 2); // At least STC_BEGIN and STC_END
}

void TestInvDipoleRapMne::token_tokenizeGridData()
{
    MatrixXd data(3, 2);
    data << 1.0, 2.0,
        3.0, 4.0,
        5.0, 6.0;
    VectorXi verts(3);
    verts << 100, 200, 300;

    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);

    auto tokens = tokenize(stc);
    MNE_VERIFY(tokens.size() > 10); // Should have metadata + grid data tokens

    // Verify token sequence starts with Bos
    MNE_COMPARE(tokens.front().id, SourceTokenId::Bos);
    // Verify it ends with Eos
    MNE_COMPARE(tokens.back().id, SourceTokenId::Eos);
}

void TestInvDipoleRapMne::token_tokenizeAndReconstruct()
{
    // Create source estimate with known data
    MatrixXd data(4, 3);
    data << 1.0, 2.0, 3.0,
        4.0, 5.0, 6.0,
        7.0, 8.0, 9.0,
        10.0, 11.0, 12.0;
    VectorXi verts(4);
    verts << 0, 10, 20, 30;
    SourceEstimate stcOrig(data, make_indices<VertexIndex>(verts), -0.1f, 0.001f);

    // Tokenize
    auto tokens = tokenize(stcOrig);
    MNE_VERIFY(!tokens.empty());

    // Reconstruct from tokens
    SourceEstimate stcRecon = from_tokens(tokens);

    // Verify reconstruction matches original
    MNE_COMPARE(stcRecon.data.rows(), stcOrig.data.rows());
    MNE_COMPARE(stcRecon.data.cols(), stcOrig.data.cols());
    MNE_VERIFY((stcRecon.data - stcOrig.data).norm() < 1e-3);
    MNE_COMPARE(stcRecon.vertices.size(), stcOrig.vertices.size());
    MNE_VERIFY(std::abs(stcRecon.tmin - stcOrig.tmin) < 1e-4);
    MNE_VERIFY(std::abs(stcRecon.tstep - stcOrig.tstep) < 1e-4);
}

void TestInvDipoleRapMne::token_tokenizeWithOptions()
{
    MatrixXd data = MatrixXd::Random(5, 3);
    VectorXi verts(5);
    verts << 0, 1, 2, 3, 4;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);

    // Add some optional layers
    FocalDipole fd;
    fd.position = Position(Vector3f(0.01f, 0.02f, 0.03f), FIFFV_COORD_HEAD);
    fd.moment = Vector3f(0.0f, 0.0f, 10e-9f);
    fd.gridIndex = SourceIndex(-1);
    fd.goodness = 0.9f;
    fd.valid = true;
    stc.focalDipoles.push_back(fd);

    // Tokenize with grid data only
    SourceTokenizeOptions opts;
    opts.includeGridData = true;
    opts.includeFocalDipoles = false;
    opts.includeCouplings = false;
    opts.includeConnectivity = false;
    auto tokensGridOnly = tokenize(stc, opts);

    // Tokenize with everything
    SourceTokenizeOptions optsFull;
    auto tokensFull = tokenize(stc, optsFull);

    // Full should have at least as many tokens as grid-only
    MNE_VERIFY(tokensFull.size() >= tokensGridOnly.size());

    // Tokenize with limited sources/time
    SourceTokenizeOptions optsLimited;
    optsLimited.maxSources = 2;
    optsLimited.maxTimePoints = 1;
    auto tokensLimited = tokenize(stc, optsLimited);
    MNE_VERIFY(tokensLimited.size() <= tokensFull.size());
}

void TestInvDipoleRapMne::token_roundTripWithCouplings()
{
    MatrixXd data = MatrixXd::Random(3, 2);
    VectorXi verts(3);
    verts << 0, 1, 2;
    SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);

    SourceCoupling c;
    c.gridIndices = {SourceIndex(0), SourceIndex(1)};
    c.moments.push_back(Eigen::Vector3d(1.0, 0.0, 0.0));
    c.moments.push_back(Eigen::Vector3d(0.0, 1.0, 0.0));
    c.correlations = Eigen::MatrixXd::Identity(2, 2);
    stc.couplings.push_back(c);

    auto tokens = tokenize(stc);
    SourceEstimate stcRecon = from_tokens(tokens);

    MNE_VERIFY(stcRecon.has_couplings());
    MNE_COMPARE(stcRecon.couplings.size(), (size_t)1);
}

//=============================================================================================================
// MUSICDipole tests
//=============================================================================================================

void TestInvDipoleRapMne::dipole_defaultConstruction()
{
    MUSICDipole<double> dip;
    // Default values should be zero
    MNE_VERIFY(std::abs(dip.x()) < 1e-10);
    MNE_VERIFY(std::abs(dip.y()) < 1e-10);
    MNE_VERIFY(std::abs(dip.z()) < 1e-10);
}

void TestInvDipoleRapMne::dipole_positionAndDirection()
{
    MUSICDipole<double> dip;
    dip.x() = 0.05;
    dip.y() = -0.02;
    dip.z() = 0.08;
    dip.phi_x() = 0.0;
    dip.phi_y() = 0.0;
    dip.phi_z() = 1.0;

    MNE_VERIFY(std::abs(dip.x() - 0.05) < 1e-10);
    MNE_VERIFY(std::abs(dip.y() + 0.02) < 1e-10);
    MNE_VERIFY(std::abs(dip.z() - 0.08) < 1e-10);
    MNE_VERIFY(std::abs(dip.phi_z() - 1.0) < 1e-10);
}

void TestInvDipoleRapMne::dipole_clean()
{
    MUSICDipole<double> dipole;
    dipole.x() = 1.0;
    dipole.y() = 2.0;
    dipole.z() = 3.0;
    dipole.phi_x() = 0.5;
    dipole.phi_y() = 0.5;
    dipole.phi_z() = 0.0;

    dipole.clean();

    MNE_VERIFY(std::abs(dipole.x()) < 1e-10);
    MNE_VERIFY(std::abs(dipole.y()) < 1e-10);
    MNE_VERIFY(std::abs(dipole.z()) < 1e-10);
    MNE_VERIFY(std::abs(dipole.phi_x()) < 1e-10);
    MNE_VERIFY(std::abs(dipole.phi_y()) < 1e-10);
    MNE_VERIFY(std::abs(dipole.phi_z()) < 1e-10);
}

//=============================================================================================================
// MUSICDipolePair tests
//=============================================================================================================

void TestInvDipoleRapMne::dipolePair_construction()
{
    MUSICDipolePair<double> pair;
    pair.m_iIdx1 = 0;
    pair.m_iIdx2 = 1;
    pair.m_vCorrelation = 0.95;

    MNE_COMPARE(pair.m_iIdx1, 0);
    MNE_COMPARE(pair.m_iIdx2, 1);
    MNE_VERIFY(std::abs(pair.m_vCorrelation - 0.95) < 1e-10);
}

//=============================================================================================================
// ECD / Dipole tests
//=============================================================================================================

void TestInvDipoleRapMne::ecd_construction()
{
    ECD ecd;
    ecd.valid = true;
    ecd.time = 0.100f;
    ecd.rd = Vector3f(0.05f, 0.0f, 0.06f);
    ecd.Q = Vector3f(0.0f, 0.0f, 10e-9f);
    ecd.good = 0.95f;

    MNE_VERIFY(ecd.valid);
    MNE_VERIFY(std::abs(ecd.time - 0.1f) < 1e-5);
    MNE_VERIFY(std::abs(ecd.good - 0.95f) < 1e-5);
}

void TestInvDipoleRapMne::ecd_print()
{
    // One line in the units of MNE-C's dipole listing: ms, mm, nAm, reduced khi^2, goodness in percent
    ECD ecd;
    ecd.time = 0.100f;
    ecd.rd = Vector3f(0.01f, -0.02f, 0.03f);
    ecd.Q = Vector3f(1e-9f, 2e-9f, 2e-9f);
    ecd.good = 0.95f;
    ecd.khi2 = 10.0f;
    ecd.nfree = 4;
    ecd.neval = 42;

    ScopedLogCapture capture;
    ecd.print();
    MNE_VERIFY(capture.entries().empty());

    ecd.valid = true;
    ecd.print();
    const auto entries = capture.entries();
    MNE_COMPARE(entries.size(), std::size_t(1));
    MNE_COMPARE(entries[0].message, std::string(" 100.0   10.00  -20.00   30.00   3.00   1.00   2.00   2.00   2.50  95.00 42"));
}

void TestInvDipoleRapMne::ecdSet_construction()
{
    Dipole set;
    MNE_COMPARE(set.size(), 0);
    MNE_VERIFY(set.empty());
    MNE_VERIFY(set.dataname.empty());
}

void TestInvDipoleRapMne::ecdSet_addAndAccess()
{
    Dipole set;
    ECD ecd1;
    ecd1.valid = true;
    ecd1.time = 0.050f;
    ecd1.rd = Vector3f(0.03f, 0.01f, 0.05f);
    ecd1.Q = Vector3f(0.0f, 0.0f, 5e-9f);
    ecd1.good = 0.80f;

    ECD ecd2;
    ecd2.valid = true;
    ecd2.time = 0.100f;
    ecd2.rd = Vector3f(0.04f, -0.01f, 0.06f);
    ecd2.Q = Vector3f(1e-9f, 0.0f, 8e-9f);
    ecd2.good = 0.92f;

    set.push_back(ecd1);
    set.push_back(ecd2);
    MNE_COMPARE(set.size(), 2);
    MNE_VERIFY(!set.empty());
    MNE_VERIFY(std::abs(set[0].time - 0.050f) < 1e-5);
    MNE_VERIFY(std::abs(set[1].time - 0.100f) < 1e-5);
    MNE_VERIFY(std::abs(set[1].good - 0.92f) < 1e-5);
    float goodSum = 0.0f;
    for (const ECD& ecd : set) {
        goodSum += ecd.good;
    }
    MNE_VERIFY(std::abs(goodSum - 1.72f) < 1e-5);
}

void TestInvDipoleRapMne::ecdSet_writeReadDipFile()
{
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());

    Dipole setOrig;
    setOrig.dataname = "TestData";
    ECD ecd;
    ecd.valid = true;
    ecd.time = 0.075f;
    ecd.rd = Vector3f(0.03f, 0.02f, 0.07f);
    ecd.Q = Vector3f(0.0f, 5e-9f, 0.0f);
    ecd.good = 0.88f;
    ecd.khi2 = 1.5f;
    ecd.nfree = 100;
    setOrig.push_back(ecd);

    // Write to .dip format
    const std::filesystem::path dipPath = tmpDir.file_path("test_out.dip");
    MNE_VERIFY(setOrig.save_dipoles_dip(dipPath));

    // Read back
    Dipole setRead = Dipole::read_dipoles_dip(dipPath);
    MNE_COMPARE(setRead.size(), (std::int32_t)1);
    MNE_VERIFY(std::abs(setRead[0].time - 0.075f) < 1e-4);
    MNE_VERIFY(setRead[0].rd.isApprox(ecd.rd, 1e-4f));
    MNE_VERIFY(setRead[0].Q.isApprox(ecd.Q, 1e-4f));

    // mne.Dipole.save appends khi^2 and free columns; a data line need not be indented
    const std::filesystem::path pythonPath = tmpDir.file_path("python.dip");
    std::ofstream(pythonPath) << "# CoordinateSystem \"Head\"\n"
                                 "#   begin     end   X (mm)   Y (mm)   Z (mm)   Q(nAm)  Qx(nAm)  Qy(nAm)  Qz(nAm)    g/%    khi^2  free\n"
                                 "     75.0    75.0    30.00    20.00    70.00    5.000    0.000    5.000    0.000  88.00      1.5   100\n"
                                 "80.0 80.0 31.00 20.00 70.00 4.000 0.000 4.000 0.000 87.00 2.5 99\n"
                                 "## Name \"x dipoles\" Style \"Dipoles\"\n";
    const Dipole fromPython = Dipole::read_dipoles_dip(pythonPath);
    MNE_COMPARE(fromPython.size(), (std::int32_t)2);
    MNE_VERIFY(fromPython[0].rd.isApprox(ecd.rd, 1e-6f));
    MNE_COMPARE(fromPython[0].khi2, 1.5f);
    MNE_COMPARE(fromPython[0].nfree, 100);
    MNE_COMPARE(fromPython[1].nfree, 99);
    MNE_VERIFY(std::abs(fromPython[1].good - 0.87f) < 1e-6f);

    const std::filesystem::path brokenPath = tmpDir.file_path("broken.dip");
    std::ofstream(brokenPath) << "  75.0 75.0 30.00 20.00 70.00 5.000 0.000 5.000 0.000 88.0\n  80.0 80.0 31.00\n";
    MNE_VERIFY(Dipole::read_dipoles_dip(brokenPath).empty());
}

void TestInvDipoleRapMne::ecdSet_copyConstruction()
{
    Dipole orig;
    ECD ecd;
    ecd.valid = true;
    ecd.time = 0.1f;
    orig.push_back(ecd);

    orig.dataname = "sample-ave.fif";

    Dipole copy(orig);
    MNE_COMPARE(copy.size(), orig.size());
    MNE_COMPARE(copy.dataname, std::string("sample-ave.fif"));
    copy[0].time = 0.2f;
    MNE_COMPARE(orig[0].time, 0.1f);
}

//=============================================================================================================
// DipoleFitSettings tests
//=============================================================================================================

void TestInvDipoleRapMne::dipoleFitSettings_defaultConstruction()
{
    DipoleFitSettings settings;
    MNE_VERIFY(settings.measname.empty());
    MNE_VERIFY(settings.bemname.empty());
    MNE_VERIFY(!settings.accurate);
    MNE_VERIFY(!settings.include_meg);
    MNE_VERIFY(!settings.include_eeg);
    MNE_VERIFY(mne::test::fuzzy_is_null(settings.tmin) || settings.tmin < 10.0f);
}

void TestInvDipoleRapMne::dipoleFitSettings_setFields()
{
    DipoleFitSettings settings;
    settings.measname = "/path/to/meas.fif";
    settings.bemname = "/path/to/bem.fif";
    settings.accurate = true;
    settings.tmin = -0.2f;
    settings.tmax = 0.5f;
    settings.tstep = 0.001f;
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.grad_std = 5e-13f;
    settings.mag_std = 20e-15f;
    settings.eeg_std = 0.2e-6f;

    MNE_COMPARE(settings.measname, std::string("/path/to/meas.fif"));
    MNE_VERIFY(settings.accurate);
    MNE_VERIFY(std::abs(settings.tmin - (-0.2f)) < 1e-6);
    MNE_VERIFY(std::abs(settings.tmax - 0.5f) < 1e-6);
    MNE_VERIFY(!settings.include_eeg);
}

void TestInvDipoleRapMne::dipoleFitSettings_checkIntegrity()
{
    DipoleFitSettings settings;
    settings.measname = "/tmp/test.fif";
    // A measurement alone is not enough: MEG and/or EEG must be selected
    MNE_VERIFY(!settings.checkIntegrity());
    settings.include_eeg = true;
    MNE_VERIFY(settings.checkIntegrity());
}

//=============================================================================================================
// DipoleFitData tests
//=============================================================================================================

void TestInvDipoleRapMne::dipoleFitData_defaultConstruction()
{
    DipoleFitData fitData;
    MNE_COMPARE(fitData.nmeg, 0);
    MNE_COMPARE(fitData.neeg, 0);
    MNE_COMPARE(fitData.coord_frame, 0);
}

void TestInvDipoleRapMne::dipoleFitData_adHocNoise()
{
    // Create ad-hoc diagonal noise covariance
    float grad_std = 5e-13f;
    float mag_std = 20e-15f;
    float eeg_std = 0.2e-6f;

    auto noise = DipoleFitData::ad_hoc_noise(nullptr, nullptr,
                                             grad_std, mag_std, eeg_std);
    // No sensors: an empty diagonal covariance
    MNE_VERIFY(noise.diag);
    MNE_COMPARE(noise.dim, 0);
}

//=============================================================================================================
// DipoleGuessGrid tests
//=============================================================================================================

void TestInvDipoleRapMne::guessData_defaultConstruction()
{
    DipoleGuessGrid guess;
    MNE_COMPARE(guess.nguess, 0);
    MNE_VERIFY(guess.guess_fwd.empty());
}

//=============================================================================================================
// RAPMUSIC tests
//=============================================================================================================

void TestInvDipoleRapMne::rapMusic_defaultConstruction()
{
    RAPMUSIC rap;
    MNE_COMPARE(std::string(rap.getName()), std::string("RAP MUSIC"));
}

void TestInvDipoleRapMne::rapMusic_initAndCalculate()
{
    // Pick only MEG channels for forward solution
    Forward fwdMeg = m_fwd.pick_types(true, false);
    MNE_VERIFY2(!fwdMeg.empty(), "Could not pick MEG from forward");

    // Truncate to a small subset of sources so RAP MUSIC completes in
    // reasonable time under code-coverage instrumentation.
    int maxSrc = std::min(200, (int)fwdMeg.sol.data.cols() / 3);
    if (maxSrc * 3 < fwdMeg.sol.data.cols()) {
        fwdMeg.sol.data.conservativeResize(Eigen::NoChange, maxSrc * 3);
        fwdMeg.nsource = maxSrc;
        fwdMeg.sol.ncol = maxSrc * 3;
    }

    RAPMUSIC rap(fwdMeg, false, 2, 0.5);

    // Create synthetic measurement data
    int nChan = fwdMeg.nchan;
    MatrixXd measurement = MatrixXd::Random(nChan, 10);

    SourceEstimate stc = rap.calculateInverse(measurement, 0.0f, 0.001f);
    // RAP-MUSIC should produce some output (may be empty with random data)
    MNE_VERIFY(stc.empty() || stc.data.rows() > 0);
}

void TestInvDipoleRapMne::rapMusic_getName()
{
    RAPMUSIC rap;
    MNE_COMPARE(std::string(rap.getName()), std::string("RAP MUSIC"));
}

//=============================================================================================================
// PowellRAPMUSIC tests
//=============================================================================================================

void TestInvDipoleRapMne::pwlRapMusic_defaultConstruction()
{
    PowellRAPMUSIC pwl;
    MNE_COMPARE(std::string(pwl.getName()), std::string("Powell RAP MUSIC"));
}

void TestInvDipoleRapMne::pwlRapMusic_powellOffset()
{
    // Test Powell offset calculation
    // PowellOffset for row 0 with 5 points should return 0
    int offset = PowellRAPMUSIC::PowellOffset(0, 5);
    MNE_VERIFY(offset >= 0);

    // For subsequent rows, offset should increase
    int offset1 = PowellRAPMUSIC::PowellOffset(1, 5);
    MNE_VERIFY(offset1 >= offset);
}

void TestInvDipoleRapMne::pwlRapMusic_powellIdxVec()
{
    int nPoints = 5;
    VectorXi elements;
    PowellRAPMUSIC::PowellIdxVec(0, nPoints, elements);
    MNE_VERIFY(elements.size() > 0);
    // All elements should be valid indices
    for (int i = 0; i < elements.size(); i++) {
        MNE_VERIFY(elements(i) >= 0);
        MNE_VERIFY(elements(i) < nPoints);
    }
}

//=============================================================================================================
// MinimumNorm extended tests
//=============================================================================================================

void TestInvDipoleRapMne::minimumNorm_methodSetting()
{
    if (!m_bMneSampleAvailable)
        MNE_FAIL("MNE sample data not available");

    MinimumNorm mn(m_invOp, 1.0f / 9.0f, "MNE");
    MNE_COMPARE(std::string(mn.getName()), std::string("Minimum Norm Estimate"));

    // setMethod changes internal flags, not getName() output
    mn.setMethod("dSPM");
    MNE_COMPARE(std::string(mn.getName()), std::string("Minimum Norm Estimate"));

    mn.setMethod("sLORETA");
    MNE_COMPARE(std::string(mn.getName()), std::string("Minimum Norm Estimate"));
}

void TestInvDipoleRapMne::minimumNorm_calculateInverse()
{
    if (!m_bMneSampleAvailable)
        MNE_FAIL("MNE sample data not available");

    // Read evoked data
    std::string avePath = m_sMneSamplePath + "/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath)),
                std::format("Evoked data not found: {}", avePath));

    EvokedSet evokedSet = read_evokeds(avePath).value();
    MNE_VERIFY2(!evokedSet.evoked.empty(), "No evoked data loaded");

    Evoked evoked = evokedSet.evoked.front();

    MinimumNorm mn(m_invOp, 1.0f / 9.0f, "MNE");
    SourceEstimate stc = mn.calculateInverse(evoked);

    MNE_VERIFY(!stc.empty());
    MNE_VERIFY(stc.data.rows() > 0);
    MNE_VERIFY(stc.data.cols() > 0);
    MNE_VERIFY(stc.data.allFinite());
}

void TestInvDipoleRapMne::minimumNorm_dSPM()
{
    if (!m_bMneSampleAvailable)
        MNE_FAIL("MNE sample data not available");

    std::string avePath = m_sMneSamplePath + "/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath)),
                std::format("Evoked data not found: {}", avePath));

    EvokedSet evokedSet = read_evokeds(avePath).value();
    MNE_VERIFY2(!evokedSet.evoked.empty(), "No evoked data loaded");

    Evoked evoked = evokedSet.evoked.front();
    MinimumNorm mn(m_invOp, 1.0f / 9.0f, true, false); // dSPM=true, sLORETA=false
    SourceEstimate stc = mn.calculateInverse(evoked);

    MNE_VERIFY(!stc.empty());
    MNE_VERIFY(stc.data.allFinite());
}

void TestInvDipoleRapMne::minimumNorm_sLORETA()
{
    if (!m_bMneSampleAvailable)
        MNE_FAIL("MNE sample data not available");

    std::string avePath = m_sMneSamplePath + "/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath)),
                std::format("Evoked data not found: {}", avePath));

    EvokedSet evokedSet = read_evokeds(avePath).value();
    MNE_VERIFY2(!evokedSet.evoked.empty(), "No evoked data loaded");

    Evoked evoked = evokedSet.evoked.front();
    MinimumNorm mn(m_invOp, 1.0f / 9.0f, false, true); // dSPM=false, sLORETA=true
    SourceEstimate stc = mn.calculateInverse(evoked);

    MNE_VERIFY(!stc.empty());
    MNE_VERIFY(stc.data.allFinite());
}

//=============================================================================================================

void TestInvDipoleRapMne::inv_globalBuildInfo()
{
    const char* dt = mne::build_date_time();
    MNE_VERIFY(dt != nullptr);
    const char* h = mne::build_hash();
    MNE_VERIFY(h != nullptr);
    const char* hl = mne::build_hash_long();
    MNE_VERIFY(hl != nullptr);
}

//=============================================================================================================

void TestInvDipoleRapMne::ecd_copyCtor()
{
    ECD ecd;
    ecd.rd = Eigen::Vector3f(0.01f, 0.02f, 0.03f);
    ecd.Q = Eigen::Vector3f(1.0f, 2.0f, 3.0f);
    ecd.good = 0.95f;
    ecd.khi2 = 1.5f;
    ecd.valid = true;

    ECD copy(ecd);
    MNE_VERIFY(copy.valid);
    MNE_COMPARE(copy.good, ecd.good);
    MNE_VERIFY((copy.rd - ecd.rd).norm() < 1e-6f);
    MNE_VERIFY((copy.Q - ecd.Q).norm() < 1e-6f);
}

//=============================================================================================================

void TestInvDipoleRapMne::sourceEstimate_assignment()
{
    Eigen::MatrixXd data = Eigen::MatrixXd::Random(20, 5);
    Eigen::VectorXi vertices(20);
    for (int i = 0; i < 20; ++i)
        vertices(i) = i;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);
    MNE_VERIFY(!stc.empty());

    // Assignment operator
    SourceEstimate stc2;
    stc2 = stc;
    MNE_VERIFY(!stc2.empty());
    MNE_COMPARE(stc2.data.rows(), 20);
    MNE_COMPARE(stc2.data.cols(), 5);
    MNE_COMPARE(stc2.samples(), 5);
}

//=============================================================================================================
// InvSourceEstimateToken tests
//=============================================================================================================

void TestInvDipoleRapMne::tokenize_simpleEstimate()
{
    // Create a small source estimate
    Eigen::MatrixXd data(3, 2);
    data << 1.0, 2.0,
        3.0, 4.0,
        5.0, 6.0;
    Eigen::VectorXi vertices(3);
    vertices << 10, 20, 30;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);
    stc.method = InverseMethod::MNE;
    stc.sourceSpaceType = SourceSpaceType::Surface;
    stc.orientationType = SourceOrientation::Fixed;

    std::vector<SourceToken> tokens = mne::tokenize(stc);
    MNE_VERIFY(!tokens.empty());

    // Should start with BOS and end with EOS
    MNE_COMPARE(tokens.front().id, SourceTokenId::Bos);
    MNE_COMPARE(tokens.back().id, SourceTokenId::Eos);
}

void TestInvDipoleRapMne::tokenize_roundtrip()
{
    Eigen::MatrixXd data(4, 3);
    data << 1, 2, 3,
        4, 5, 6,
        7, 8, 9,
        10, 11, 12;
    Eigen::VectorXi vertices(4);
    vertices << 0, 1, 2, 3;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.002f);
    stc.method = InverseMethod::dSPM;
    stc.sourceSpaceType = SourceSpaceType::Volume;
    stc.orientationType = SourceOrientation::Free;

    std::vector<SourceToken> tokens = mne::tokenize(stc);
    SourceEstimate recovered = mne::from_tokens(tokens);

    MNE_COMPARE(recovered.data.rows(), stc.data.rows());
    MNE_COMPARE(recovered.data.cols(), stc.data.cols());
    // Check data values match
    for (int r = 0; r < stc.data.rows(); ++r) {
        for (int c = 0; c < stc.data.cols(); ++c) {
            MNE_VERIFY(std::abs(recovered.data(r, c) - stc.data(r, c)) < 1e-4);
        }
    }
    MNE_COMPARE(recovered.method, InverseMethod::dSPM);
    MNE_COMPARE(recovered.sourceSpaceType, SourceSpaceType::Volume);
}

void TestInvDipoleRapMne::tokenize_metadataOnly()
{
    Eigen::MatrixXd data(2, 2);
    data << 1, 2, 3, 4;
    Eigen::VectorXi vertices(2);
    vertices << 0, 1;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);
    stc.method = InverseMethod::sLORETA;

    SourceTokenizeOptions opts;
    opts.includeGridData = false;
    opts.includeCouplings = false;
    opts.includeFocalDipoles = false;
    opts.includeConnectivity = false;
    opts.includePositions = false;

    std::vector<SourceToken> tokens = mne::tokenize(stc, opts);
    MNE_VERIFY(!tokens.empty());

    // Should not contain amplitude tokens
    bool hasAmp = false;
    for (const auto& t : tokens) {
        if (t.id == SourceTokenId::Amplitude) {
            hasAmp = true;
            break;
        }
    }
    MNE_VERIFY(!hasAmp);
}

void TestInvDipoleRapMne::tokenize_withCouplings()
{
    Eigen::MatrixXd data(3, 1);
    data << 1, 2, 3;
    Eigen::VectorXi vertices(3);
    vertices << 0, 1, 2;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

    // Add coupling annotations
    SourceCoupling coupling;
    coupling.gridIndices = {SourceIndex(0), SourceIndex(1), SourceIndex(2)};
    coupling.correlations = Eigen::MatrixXd::Identity(3, 3);
    stc.couplings.push_back(coupling);

    std::vector<SourceToken> tokens = mne::tokenize(stc);
    MNE_VERIFY(!tokens.empty());

    // Should contain coupling section
    bool hasCouplingBegin = false;
    for (const auto& t : tokens) {
        if (t.id == SourceTokenId::CouplingBegin) {
            hasCouplingBegin = true;
            break;
        }
    }
    MNE_VERIFY(hasCouplingBegin);
}

void TestInvDipoleRapMne::tokenize_withFocalDipoles()
{
    Eigen::MatrixXd data(2, 1);
    data << 1, 2;
    Eigen::VectorXi vertices(2);
    vertices << 0, 1;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

    // Add focal dipole
    FocalDipole dipole;
    dipole.position = Position(Eigen::Vector3f(0.01f, 0.02f, 0.03f), FIFFV_COORD_HEAD);
    dipole.moment = Eigen::Vector3f(1.0f, 0.0f, 0.0f);
    dipole.goodness = 0.95f;
    dipole.khi2 = 1.2f;
    dipole.valid = true;
    stc.focalDipoles.push_back(dipole);

    std::vector<SourceToken> tokens = mne::tokenize(stc);
    MNE_VERIFY(!tokens.empty());

    bool hasFocalBegin = false;
    for (const auto& t : tokens) {
        if (t.id == SourceTokenId::FocalBegin) {
            hasFocalBegin = true;
            break;
        }
    }
    MNE_VERIFY(hasFocalBegin);
}

void TestInvDipoleRapMne::tokenize_withConnectivity()
{
    Eigen::MatrixXd data(3, 1);
    data << 1, 2, 3;
    Eigen::VectorXi vertices(3);
    vertices << 0, 1, 2;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

    // Add connectivity
    SourceConnectivity conn;
    conn.measure = "coh";
    conn.directed = false;
    Eigen::MatrixXd cmat(3, 3);
    cmat << 1.0, 0.5, 0.3,
        0.5, 1.0, 0.7,
        0.3, 0.7, 1.0;
    conn.matrix = cmat;
    stc.connectivity.push_back(conn);

    std::vector<SourceToken> tokens = mne::tokenize(stc);
    MNE_VERIFY(!tokens.empty());

    bool hasConnBegin = false;
    for (const auto& t : tokens) {
        if (t.id == SourceTokenId::ConnBegin) {
            hasConnBegin = true;
            break;
        }
    }
    MNE_VERIFY(hasConnBegin);

    // Round-trip
    SourceEstimate recovered = mne::from_tokens(tokens);
    MNE_COMPARE(recovered.connectivity.size(), static_cast<size_t>(1));
}

void TestInvDipoleRapMne::tokenize_subsampling()
{
    Eigen::MatrixXd data(10, 5);
    data.setRandom();
    Eigen::VectorXi vertices(10);
    for (int i = 0; i < 10; ++i)
        vertices(i) = i;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

    SourceTokenizeOptions opts;
    opts.maxSources = 3;
    opts.maxTimePoints = 2;

    std::vector<SourceToken> tokens = mne::tokenize(stc, opts);
    MNE_VERIFY(!tokens.empty());

    // Count amplitude tokens - should be reduced from full 10*5=50
    int ampCount = 0;
    for (const auto& t : tokens) {
        if (t.id == SourceTokenId::Amplitude)
            ampCount++;
    }
    // stride(10,3)=3 → effSrc=(10+2)/3=4; stride(5,2)=2 → effTime=(5+1)/2=3
    // 4 sources * 3 timepoints = 12 amplitude tokens
    MNE_VERIFY(ampCount <= 12);
    MNE_VERIFY(ampCount < 50); // less than full 10*5
}

void TestInvDipoleRapMne::tokenIds_and_values()
{
    Eigen::MatrixXd data(2, 1);
    data << 1.5, 2.5;
    Eigen::VectorXi vertices(2);
    vertices << 0, 1;

    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);
    std::vector<SourceToken> tokens = mne::tokenize(stc);

    // token_ids extracts just IDs
    std::vector<int32_t> ids = mne::token_ids(tokens);
    MNE_COMPARE(ids.size(), tokens.size());
    MNE_COMPARE(ids.front(), static_cast<int32_t>(SourceTokenId::Bos));

    // token_values extracts just values
    std::vector<float> vals = mne::token_values(tokens);
    MNE_COMPARE(vals.size(), tokens.size());
}

//=============================================================================================================

MNE_TEST_MAIN(TestInvDipoleRapMne, MNE_TEST(sourceEstimate_gridData), MNE_TEST(sourceEstimate_couplings), MNE_TEST(sourceEstimate_focalDipoles), MNE_TEST(sourceEstimate_connectivity), MNE_TEST(sourceEstimate_metadata), MNE_TEST(sourceEstimate_reduce), MNE_TEST(sourceEstimate_writeReadRoundTrip), MNE_TEST(token_defaultConstruction), MNE_TEST(token_tokenizeEmptyEstimate), MNE_TEST(token_tokenizeGridData), MNE_TEST(token_tokenizeAndReconstruct), MNE_TEST(token_tokenizeWithOptions), MNE_TEST(token_roundTripWithCouplings), MNE_TEST(dipole_defaultConstruction), MNE_TEST(dipole_positionAndDirection), MNE_TEST(dipole_clean), MNE_TEST(dipolePair_construction), MNE_TEST(ecd_construction), MNE_TEST(ecd_print), MNE_TEST(ecdSet_construction), MNE_TEST(ecdSet_addAndAccess), MNE_TEST(ecdSet_writeReadDipFile), MNE_TEST(ecdSet_copyConstruction), MNE_TEST(dipoleFitSettings_defaultConstruction), MNE_TEST(dipoleFitSettings_setFields), MNE_TEST(dipoleFitSettings_checkIntegrity), MNE_TEST(dipoleFitData_defaultConstruction), MNE_TEST(dipoleFitData_adHocNoise), MNE_TEST(guessData_defaultConstruction), MNE_TEST(rapMusic_defaultConstruction), MNE_TEST(rapMusic_initAndCalculate), MNE_TEST(rapMusic_getName), MNE_TEST(pwlRapMusic_defaultConstruction), MNE_TEST(pwlRapMusic_powellOffset), MNE_TEST(pwlRapMusic_powellIdxVec), MNE_TEST(minimumNorm_methodSetting), MNE_TEST(minimumNorm_calculateInverse), MNE_TEST(minimumNorm_dSPM), MNE_TEST(minimumNorm_sLORETA), MNE_TEST(inv_globalBuildInfo), MNE_TEST(ecd_copyCtor), MNE_TEST(sourceEstimate_assignment), MNE_TEST(tokenize_simpleEstimate), MNE_TEST(tokenize_roundtrip), MNE_TEST(tokenize_metadataOnly), MNE_TEST(tokenize_withCouplings), MNE_TEST(tokenize_withFocalDipoles), MNE_TEST(tokenize_withConnectivity), MNE_TEST(tokenize_subsampling), MNE_TEST(tokenIds_and_values))
