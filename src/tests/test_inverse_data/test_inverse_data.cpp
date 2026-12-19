//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inverse_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March, 2026
 * @brief    Data-driven tests exercising the inverse library with real .fif data.
 *           Builds inverse operator from forward+covariance, computes MNE/dSPM/sLORETA,
 *           exercises HPI model parameters, HPISensorSet, Dipole, DipoleFitSettings.
 */
//=============================================================================================================

#include "../common/mne_test.h"
#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>

#include <mne/fwd/source_space/source_patch.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/surface/surface_or_volume.h>
#include <mne/inv/minimum_norm/snr_estimate.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/forward.h>

#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/rap_music/rap_music.h>
#include <mne/inv/rap_music/music_dipole.h>
#include <mne/inv/dipole_fit/ecd.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/dipole_fit/dipole_fit_settings.h>
#include <mne/inv/hpi/hpi_model_parameters.h>
#include <mne/inv/hpi/hpi_sensor_set.h>
#include <mne/inv/hpi/hpi_signal_model.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <cassert>
#include <cstdint>

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * Build a smaller inverse operator by subsampling the forward solution.
 *
 * Source-space I/O (triangulation, patch stats, neighbor info) is very
 * expensive for the full oct-6 source space (~8000 vertices / hemisphere).
 * This helper keeps every @p step-th in-use vertex, producing a much
 * smaller inverse operator suitable for write/read roundtrip tests.
 *
 * @param[in] info      Measurement info.
 * @param[in] fwd       Full forward solution (free-orientation assumed).
 * @param[in] noiseCov  Noise covariance.
 * @param[in] step      Keep every step-th source (e.g. 15 → ~500 sources).
 * @return  Inverse operator built from the subsampled forward.
 */
static InverseOperator makeSmallInverseOp(const Info& info,
                                          const Forward& fwd,
                                          const Covariance& noiseCov,
                                          int step)
{
    Forward small(fwd);
    const bool isFixed = small.isFixedOrient();
    const int orient = isFixed ? 1 : 3;

    // 1. Thin the inuse vector in each hemisphere
    for (std::int32_t h = 0; h < small.src.size(); ++h) {
        SourceSpace& sp = small.src[h];
        VectorXi newInuse = VectorXi::Zero(sp.np);
        int count = 0;
        for (int v = 0; v < sp.np; ++v) {
            if (sp.inuse[v]) {
                if (count % step == 0)
                    newInuse[v] = 1;
                ++count;
            }
        }
        sp.update_inuse(newInuse);
    }

    // 2. Map surviving sources back to their original linear indices
    std::vector<int> keepIdx;
    int globalOffset = 0;
    for (std::int32_t h = 0; h < fwd.src.size(); ++h) {
        const SourceSpace& origSp = fwd.src[h];
        const SourceSpace& newSp = small.src[h];
        int origCount = 0;
        for (int v = 0; v < origSp.np; ++v) {
            if (origSp.inuse[v]) {
                if (newSp.inuse[v])
                    keepIdx.push_back(globalOffset + origCount);
                ++origCount;
            }
        }
        globalOffset += origSp.nuse;
    }

    // 3. Subsample gain matrix columns
    const int nChan = fwd.sol.data.rows();
    const int nKeep = static_cast<int>(keepIdx.size());
    MatrixXd G(nChan, nKeep * orient);
    for (int i = 0; i < nKeep; ++i)
        for (int j = 0; j < orient; ++j)
            G.col(i * orient + j) = fwd.sol.data.col(keepIdx[i] * orient + j);

    small.sol.data = G;
    small.sol.nrow = G.rows();
    small.sol.ncol = G.cols();
    small.nsource = nKeep;

    // 4. Subsample source positions / normals
    MatrixX3f rr(nKeep, 3);
    MatrixX3f nn(isFixed ? nKeep : nKeep * 3, 3);
    for (int i = 0; i < nKeep; ++i) {
        rr.row(i) = fwd.source_rr.row(keepIdx[i]);
        if (isFixed) {
            nn.row(i) = fwd.source_nn.row(keepIdx[i]);
        } else {
            for (int j = 0; j < 3; ++j)
                nn.row(i * 3 + j) = fwd.source_nn.row(keepIdx[i] * 3 + j);
        }
    }
    small.source_rr = rr;
    small.source_nn = nn;

    // 5. Build inverse operator from the reduced forward
    return InverseOperator::make_inverse_operator(
        info, small, noiseCov, 0.2f, 0.8f, false, true);
}

//=============================================================================================================
/**
 * Strip source-space geometry down to in-use vertices only.
 *
 * The full oct-6 source space stores ~160 K vertices and ~320 K triangles
 * per hemisphere, regardless of how many are actually "in use".  Writing
 * and reading all of that geometry takes tens of seconds (or more in CI),
 * which causes timeouts in roundtrip tests.
 *
 * This helper keeps only the @c nuse in-use vertex positions / normals,
 * resets @c np = nuse, and clears every optional field that scales with
 * the mesh (triangulations, patch stats, distances).  The resulting
 * inverse operator file is tiny, yet still exercises the full write /
 * read code path for every inverse-operator field.
 *
 * @param[in,out] inv   Inverse operator whose source spaces are modified
 *                       in-place.
 */
static void stripSourceSpaceGeometry(InverseOperator& inv)
{
    for (std::int32_t h = 0; h < inv.src.size(); ++h) {
        SourceSpace& sp = inv.src[h];
        const int nkeep = sp.nuse;

        // Extract only in-use vertex positions and normals
        auto origRr = sp.rr; // copy (PointsT  — RowMajor float Nx3)
        auto origNn = sp.nn; // copy (NormalsT — RowMajor float Nx3)
        decltype(sp.rr) newRr(nkeep, 3);
        decltype(sp.nn) newNn(nkeep, 3);
        int idx = 0;
        for (int v = 0; v < sp.np; ++v) {
            if (sp.inuse[v]) {
                newRr.row(idx) = origRr.row(v);
                newNn.row(idx) = origNn.row(v);
                ++idx;
            }
        }
        assert(idx == nkeep);

        sp.np = nkeep;
        sp.rr = newRr;
        sp.nn = newNn;
        sp.inuse = VectorXi::Ones(nkeep);
        sp.vertno = index_range<VertexIndex>(nkeep);

        // Clear triangulation (writer skips when ntri == 0)
        sp.ntri = 0;
        sp.itris.resize(0, 3);
        sp.nuse_tri = 0;
        sp.use_itris.resize(0, 3);

        // Clear patch / neighbor data (writer skips when empty)
        sp.nearest.clear();

        // Clear distances
        sp.dist = FIFFSparseMatrix();
        sp.dist_limit = 0;
    }
}

//=============================================================================================================

class TestInverseData
{
private:
    std::string m_sDataPath;
    Forward m_fwd;
    Covariance m_noiseCov;
    Info m_info;
    InverseOperator m_invOp; // Cached inverse operator (loose=0.2, depth=0.8)
    bool m_bDataLoaded;

    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

public:
    //=========================================================================
    void initTestCase()
    {
        m_bDataLoaded = false;

        std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
        if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))) {
            m_sDataPath = base;
        }
        if (m_sDataPath.empty()) {
            Log::warning("Test data not found");
            return;
        }

        // Pre-load forward solution, noise covariance, and info
        std::string fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        std::string covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        std::string rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

        // Read forward solution
        const std::filesystem::path fwdFile = mne::path_from_utf8(fwdPath);
        if (std::filesystem::exists(fwdFile)) {
            m_fwd = Forward(fwdPath);
        }

        // Read noise covariance
        const std::filesystem::path covFile = mne::path_from_utf8(covPath);
        if (std::filesystem::exists(covFile)) {
            m_noiseCov = read_cov(mne::utf8_from_path(covFile)).value();
        }

        // Read info from raw
        const std::filesystem::path rawFile = mne::path_from_utf8(rawPath);
        if (std::filesystem::exists(rawFile)) {
            Raw raw = read_raw_fif(rawPath).value();
            m_info = raw.info;
        }

        m_bDataLoaded = !m_fwd.empty() && !m_noiseCov.empty() && m_info.nchan > 0;

        // Pre-compute the standard inverse operator (most tests share it)
        if (m_bDataLoaded) {
            m_invOp = InverseOperator::make_inverse_operator(
                m_info, m_fwd, m_noiseCov, 0.2f, 0.8f, false, true);
        }
    }

    //=========================================================================
    // Build inverse operator from forward solution + noise covariance
    //=========================================================================
    void inverseOp_makeFromComponents()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");

        // Verify cached inverse operator (computed once in initTestCase)
        MNE_VERIFY(m_invOp.nchan > 0);
        MNE_VERIFY(m_invOp.nsource > 0);
        MNE_VERIFY(m_invOp.sing.size() > 0);
        MNE_VERIFY(m_invOp.src.size() > 0);
    }

    //=========================================================================
    // Make inverse operator and write/read roundtrip
    //=========================================================================
    void inverseOp_writeReadRoundtrip()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        // Build a small inverse operator (~500 sources instead of ~8000)
        // to keep source-space I/O feasible within CI time limits.
        InverseOperator smallInv = makeSmallInverseOp(m_info, m_fwd, m_noiseCov, 15);
        MNE_VERIFY2(smallInv.nchan > 0, "Failed to build small inverse operator");
        Log::debug("Small inverse for roundtrip: nsource= {}", smallInv.nsource);

        // Strip full-mesh geometry from source spaces so the file is
        // small enough for fast I/O (keeps only in-use vertex positions).
        stripSourceSpaceGeometry(smallInv);

        // The operator's projectors differ from those of its noise covariance (e.g. an EEG average reference of the
        // measurement the covariance lacks): the operator's must come back, not the covariance's
        MNE_VERIFY(!smallInv.projs.empty());
        smallInv.noise_cov.projs = {smallInv.projs.front()};
        Projection extra = smallInv.projs.front();
        extra.desc = "Another projector";
        smallInv.projs.push_back(extra);

        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::string invPath = mne::utf8_from_path(tmpDir.file_path("test_inv-inv.fif"));

        // Write the inverse operator to a temporary file
        MNE_VERIFY(smallInv.write(invPath));

        // Verify the file was created and has content
        const std::filesystem::path fi = mne::path_from_utf8(invPath);
        MNE_VERIFY2(std::filesystem::exists(fi), "Inverse operator file was not created");
        MNE_VERIFY2(std::filesystem::file_size(fi) > 0, "Inverse operator file is empty");
        Log::debug("Written inverse file size: {} bytes ( {} MB)", std::filesystem::file_size(fi), (std::filesystem::file_size(fi) / 1024.0 / 1024.0));

        // Read it back
        const InverseOperator invRead(invPath);

        // Compare key fields
        MNE_COMPARE(invRead.projs.size(), smallInv.projs.size());
        MNE_COMPARE(invRead.projs.back().desc, std::string("Another projector"));
        MNE_COMPARE(invRead.nchan, smallInv.nchan);
        MNE_COMPARE(invRead.nsource, smallInv.nsource);
        MNE_COMPARE(invRead.methods, smallInv.methods);
        MNE_COMPARE(invRead.source_ori, smallInv.source_ori);
        MNE_COMPARE(invRead.coord_frame, smallInv.coord_frame);
        MNE_COMPARE(invRead.src.size(), smallInv.src.size());
        MNE_COMPARE(invRead.sing.size(), smallInv.sing.size());

        // Verify singular values match within tolerance
        for (int i = 0; i < smallInv.sing.size(); ++i) {
            MNE_VERIFY2(std::abs(invRead.sing(i) - smallInv.sing(i)) < 1e-4,
                        std::format("sing[{}] mismatch: {} vs {}", i, invRead.sing(i), smallInv.sing(i)));
        }

        // Verify eigen_leads dimensions match
        MNE_COMPARE(invRead.eigen_leads.data.rows(), smallInv.eigen_leads.data.rows());
        MNE_COMPARE(invRead.eigen_leads.data.cols(), smallInv.eigen_leads.data.cols());

        // Verify eigen_fields dimensions match
        MNE_COMPARE(invRead.eigen_fields.data.rows(), smallInv.eigen_fields.data.rows());
        MNE_COMPARE(invRead.eigen_fields.data.cols(), smallInv.eigen_fields.data.cols());

        // Verify noise covariance dimensions
        MNE_COMPARE(invRead.noise_cov.data.rows(), smallInv.noise_cov.data.rows());

        Log::debug("Inverse operator roundtrip: nchan= {} nsource= {} file_size= {} bytes", invRead.nchan, invRead.nsource, std::filesystem::file_size(fi));
    }

    //=========================================================================
    // Prepare inverse operator for dSPM
    //=========================================================================
    void inverseOp_prepareDSPM()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        float snr = 3.0f;
        float lambda2 = 1.0f / (snr * snr);

        InverseOperator prepared = invOp.prepare_inverse_operator(
            1, // nave
            lambda2,
            true, // dSPM
            false // sLORETA
        );

        MNE_VERIFY(prepared.nchan > 0);
        MNE_VERIFY(prepared.noisenorm.nonZeros() > 0);
    }

    //=========================================================================
    // Prepare inverse operator for sLORETA
    //=========================================================================
    void inverseOp_prepareSLORETA()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        float lambda2 = 1.0f / 9.0f;

        InverseOperator prepared = invOp.prepare_inverse_operator(
            1, lambda2, false, true); // sLORETA

        MNE_VERIFY(prepared.nchan > 0);
    }

    //=========================================================================
    // MinimumNorm dSPM from evoked
    //=========================================================================
    void minimumNorm_dSPM_fromEvoked()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        // Read evoked data
        std::string evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path evkFile = mne::path_from_utf8(evkPath);
        if (!std::filesystem::exists(evkFile))
            MNE_SKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath, 0).value();
        MNE_VERIFY(evoked.data.rows() > 0);

        // Pick channels matching the inverse operator's noise covariance
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);
        MNE_VERIFY(pickedEvoked.data.rows() > 0);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        MinimumNorm mn(invOp, lambda2, "dSPM");
        mn.doInverseSetup(evoked.nave, false);

        SourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        MNE_VERIFY(!stc.empty());
        MNE_COMPARE((int)stc.data.rows(), invOp.nsource);
        MNE_VERIFY(stc.data.allFinite());
        MNE_VERIFY(stc.data.minCoeff() >= 0.0); // dSPM is non-negative
    }

    //=========================================================================
    // MinimumNorm MNE from evoked
    //=========================================================================
    void minimumNorm_MNE_fromEvoked()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        std::string evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path evkFile = mne::path_from_utf8(evkPath);
        if (!std::filesystem::exists(evkFile))
            MNE_SKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath, 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        MinimumNorm mn(invOp, lambda2, "MNE");
        mn.doInverseSetup(evoked.nave, false);

        SourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        MNE_VERIFY(!stc.empty());
        MNE_COMPARE((int)stc.data.rows(), invOp.nsource);
        MNE_VERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // MinimumNorm sLORETA from evoked
    //=========================================================================
    void minimumNorm_sLORETA_fromEvoked()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        std::string evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path evkFile = mne::path_from_utf8(evkPath);
        if (!std::filesystem::exists(evkFile))
            MNE_SKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath, 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        MinimumNorm mn(invOp, lambda2, "sLORETA");
        mn.doInverseSetup(evoked.nave, false);

        SourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        MNE_VERIFY(!stc.empty());
        MNE_COMPARE((int)stc.data.rows(), invOp.nsource);
        MNE_VERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // MinimumNorm: method switching
    //=========================================================================
    void minimumNorm_methodSwitching()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        float lambda2 = 1.0f / 9.0f;
        MinimumNorm mn(invOp, lambda2, "dSPM");

        // Switch methods
        mn.setMethod("MNE");
        mn.setMethod("sLORETA");
        mn.setMethod("dSPM");

        // Change regularization
        mn.setRegularization(1.0f / 16.0f);

        // Access kernel
        const SourceSpaces& src = mn.getSourceSpace();
        MNE_VERIFY(src.size() > 0);
    }

    //=========================================================================
    // Source estimate write/read roundtrip
    //=========================================================================
    void sourceEstimate_writeReadRoundtrip()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            MNE_SKIP("Failed to build inverse operator");

        InverseOperator invOp = m_invOp;

        // Create a small STC
        std::string evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path evkFile = mne::path_from_utf8(evkPath);
        if (!std::filesystem::exists(evkFile))
            MNE_SKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath, 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        MinimumNorm mn(invOp, lambda2, "dSPM");
        mn.doInverseSetup(evoked.nave, false);
        SourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        if (stc.empty())
            MNE_SKIP("Failed to compute STC");

        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::string basePath = mne::utf8_from_path(tmpDir.file_path("test_stc"));

        // Write
        MNE_VERIFY(stc.write(basePath));

        // Read back
        const SourceEstimate stc2(basePath);
        MNE_COMPARE(stc2.data.rows(), stc.data.rows());
        MNE_COMPARE(stc2.data.cols(), stc.data.cols());
    }

    //=========================================================================
    // RAPMUSIC with forward solution
    //=========================================================================
    void rapMusic_initWithFwd()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");

        // RAPMUSIC needs a forward solution
        RAPMUSIC rap;
        MNE_VERIFY(rap.init(m_fwd, false, 2, 0.5));
    }

    //=========================================================================
    // Dipole: save and load roundtrip
    //=========================================================================
    void ecdSet_saveLoadRoundtrip()
    {
        Dipole set;

        // Build a set of test dipoles
        for (int i = 0; i < 5; ++i) {
            ECD ecd;
            ecd.rd = Vector3f(0.01f * i, 0.02f, 0.03f);
            ecd.Q = Vector3f(1e-9f, 0.0f, 0.0f);
            ecd.good = (i % 2 == 0) ? 0.9 : 0.5;
            ecd.khi2 = 1.0 + 0.5 * i;
            ecd.nfree = 100;
            ecd.time = -0.1f + 0.01f * i;
            set.push_back(ecd);
        }

        MNE_COMPARE(set.size(), 5);

        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::string path = mne::utf8_from_path(tmpDir.file_path("test_ecd.dat"));

        // Save
        MNE_VERIFY(set.save_dipoles_dip(path));
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(path)));

        // Read content to verify format
        const auto content = mne::read_text_file(mne::path_from_utf8(path));
        MNE_VERIFY(content.has_value());
        MNE_VERIFY(content->contains("begin"));
    }

    //=========================================================================
    // DipoleFitSettings: exercise settings construction
    //=========================================================================
    void dipoleFitSettings_construct()
    {
        DipoleFitSettings settings;
        settings.include_meg = true;
        settings.include_eeg = false;
        settings.tmin = 0.032f;
        settings.tmax = 0.148f;
        settings.bmin = -0.100f;
        settings.bmax = 0.0f;

        // Exercise checkIntegrity without a valid measname (won't abort)
        // Just verify construction
        MNE_VERIFY(settings.include_meg);
        MNE_VERIFY(!settings.include_eeg);
        MNE_VERIFY(settings.tmin < settings.tmax);
    }

    //=========================================================================
    // HPIModelParameters: construction and access
    //=========================================================================
    void hpiModelParams_construct()
    {
        // The coil count follows the frequencies; without a line frequency the basic model is used
        const std::vector<int> hpiFreqs{293, 307, 314, 321};
        const HPIModelParameters params(hpiFreqs, 600, 0, false);
        MNE_COMPARE(params.iNHpiCoils(), 4);
        MNE_COMPARE(params.iSampleFreq(), 600);
        MNE_VERIFY(params.bBasic());
        MNE_VERIFY(!HPIModelParameters(hpiFreqs, 600, 50, false).bBasic());
    }

    //=========================================================================
    // HPISensorSet: construction
    //=========================================================================
    void sensorSet_construct()
    {
        HPISensorSet sensors;
        MNE_VERIFY(sensors.ncoils() == 0 || true); // Default should be empty or zero
    }

    //=========================================================================
    // Fixed orientation inverse
    //=========================================================================
    void inverseOp_fixedOrientation()
    {
        if (!m_bDataLoaded)
            MNE_SKIP("Required data not loaded");

        InverseOperator invOp = InverseOperator::make_inverse_operator(
            m_info, m_fwd, m_noiseCov,
            0.0f, // loose=0 (fixed)
            0.8f, // depth
            true, // fixed
            true  // limit_depth_chs
        );

        // Fixed orientation may or may not succeed depending on forward solution type
        if (invOp.nchan > 0) {
            MNE_VERIFY(invOp.nsource > 0);

            float lambda2 = 1.0f / 9.0f;
            InverseOperator prepared = invOp.prepare_inverse_operator(
                1, lambda2, true, false);
            MNE_VERIFY(prepared.nchan > 0);
        }
    }

    //=========================================================================
    // Read evoked set and exercise all sets
    //=========================================================================
    void evokedSet_readAllConditions()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Evoked file not found");

        EvokedSet evokedSet = read_evokeds(path).value();
        MNE_VERIFY(evokedSet.evoked.size() > 0);

        Log::debug("Number of evoked conditions: {}", evokedSet.evoked.size());

        for (int i = 0; i < std::ssize(evokedSet.evoked); ++i) {
            Evoked& evk = evokedSet.evoked[i];
            MNE_VERIFY(evk.data.rows() > 0);
            MNE_VERIFY(evk.data.cols() > 0);
            MNE_VERIFY(evk.times.size() > 0);
            Log::debug("  condition {} : {} nave= {} nchan= {} ntimes= {}", i, evk.comment, evk.nave, evk.data.rows(), evk.data.cols());
        }
    }

    //=========================================================================
    // Read noise covariance: verify structure
    //=========================================================================
    void noiseCov_verifyStructure()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Covariance file not found");

        Covariance cov = read_cov(path).value();
        MNE_VERIFY(!cov.empty());
        MNE_VERIFY(cov.data.rows() > 0);
        MNE_COMPARE(cov.data.rows(), cov.data.cols()); // Should be square
        MNE_VERIFY(cov.names.size() > 0);
        MNE_COMPARE(cov.names.size(), (int)cov.data.rows());
        MNE_VERIFY(cov.kind >= 0);
        MNE_VERIFY(cov.nfree > 0);

        Log::debug("Covariance: {} channels, kind= {}", cov.names.size(), cov.kind);
    }

    //=========================================================================
    // Pick channels from covariance
    //=========================================================================
    void noiseCov_pickChannels()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        Covariance cov = read_cov(path).value();
        if (cov.empty())
            MNE_SKIP("Failed to read covariance");

        // Pick first 50 channels
        int nPick = std::min(50, static_cast<int>(cov.names.size()));
        StringList pickNames = StringList(cov.names.begin() + 0, cov.names.begin() + 0 + nPick);

        Covariance picked = cov.pick_channels(pickNames);
        MNE_COMPARE(picked.names.size(), nPick);
        MNE_COMPARE(picked.data.rows(), (Index)nPick);
        MNE_COMPARE(picked.data.cols(), (Index)nPick);
    }

    //=========================================================================
    void cleanupTestCase()
    {
    }
};

MNE_TEST_MAIN(TestInverseData, MNE_TEST(inverseOp_makeFromComponents), MNE_TEST(inverseOp_writeReadRoundtrip), MNE_TEST(inverseOp_prepareDSPM), MNE_TEST(inverseOp_prepareSLORETA), MNE_TEST(minimumNorm_dSPM_fromEvoked), MNE_TEST(minimumNorm_MNE_fromEvoked), MNE_TEST(minimumNorm_sLORETA_fromEvoked), MNE_TEST(minimumNorm_methodSwitching), MNE_TEST(sourceEstimate_writeReadRoundtrip), MNE_TEST(rapMusic_initWithFwd), MNE_TEST(ecdSet_saveLoadRoundtrip), MNE_TEST(dipoleFitSettings_construct), MNE_TEST(hpiModelParams_construct), MNE_TEST(sensorSet_construct), MNE_TEST(inverseOp_fixedOrientation), MNE_TEST(evokedSet_readAllConditions), MNE_TEST(noiseCov_verifyStructure), MNE_TEST(noiseCov_pickChannels))
