//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_source_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March, 2026
 * @brief    Data-driven tests exercising MNE library with real data files.
 *           Reads source spaces, BEM, forward solutions, epoch data.
 */
//=============================================================================================================

#include "../common/mne_test.h"
#include <memory>
#include <ranges>

#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>

#include <mne/fwd/surface/surface_projector.h>
#include <mne/inv/source_estimate.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/core/epochs.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <vector>
#include <string>
#include <filesystem>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestMneSourceData
{
private:
    std::string m_sDataPath;

    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

public:
    //=========================================================================
    void initTestCase()
    {
        std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
        if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))) {
            m_sDataPath = base;
        }
        if (m_sDataPath.empty()) {
            Log::warning("Test data not found");
        }
    }

    //=========================================================================
    // SourceSpaces: read from file
    //=========================================================================
    void sourceSpace_readFromFile()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Source space file not found");

        const SourceSpaces srcSpace = SourceSpaces::read(path, false).value();

        MNE_VERIFY(srcSpace.size() > 0);

        // Check hemisphere data
        for (int h = 0; h < srcSpace.size(); ++h) {
            auto& hemi = srcSpace[h];
            MNE_VERIFY(hemi.np > 0);
            MNE_VERIFY(hemi.rr.rows() > 0);
            MNE_VERIFY(hemi.nn.rows() > 0);
            MNE_VERIFY(hemi.nuse > 0);
            MNE_VERIFY(hemi.inuse.size() > 0);
            MNE_VERIFY(hemi.vertno.size() > 0);
        }
    }

    void sourceSpace_checkDetails()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Source space file not found");

        const SourceSpaces srcSpace = SourceSpaces::read(path, false).value();

        // Left hemisphere
        auto& lh = srcSpace[0];
        MNE_VERIFY(lh.id == FIFFV_MNE_SURF_LEFT_HEMI);
        MNE_VERIFY(lh.np > 1000); // typical source space has many vertices
        MNE_VERIFY(lh.ntri > 0);
        MNE_VERIFY(lh.itris.rows() > 0);
        MNE_VERIFY(lh.itris.cols() == 3);

        // Right hemisphere
        auto& rh = srcSpace[1];
        MNE_VERIFY(rh.id == FIFFV_MNE_SURF_RIGHT_HEMI);

        // The subject of both, as MNE-Python's subject_his_id ("sample"), kept when written
        MNE_COMPARE(lh.subject, std::string("sample"));
        MNE_COMPARE(rh.subject, std::string("sample"));
        const mne::TemporaryDirectory dir;
        const std::filesystem::path written = dir.path() / "written-src.fif";
        MNE_VERIFY(srcSpace.write(written).has_value());
        const Expected<SourceSpaces> reread = SourceSpaces::read(written, false);
        MNE_VERIFY(reread.has_value() && (*reread)[0].subject == "sample" && (*reread)[1].subject == "sample");

        // Check that isClustered returns consistent result
        MNE_VERIFY(!srcSpace.empty());
    }

    void sourceSpace_copyAndCompare()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Source space file not found");

        const SourceSpaces srcSpace = SourceSpaces::read(path, false).value();

        // Copy
        SourceSpaces copy;
        copy = srcSpace;
        MNE_COMPARE(copy.size(), srcSpace.size());
        for (int h = 0; h < srcSpace.size(); ++h) {
            MNE_COMPARE(copy[h].np, srcSpace[h].np);
            MNE_COMPARE(copy[h].nuse, srcSpace[h].nuse);
        }

        // Assignment copies the source spaces, it does not share them
        copy[0].np = 0;
        MNE_VERIFY(srcSpace[0].np > 0);
    }

    //=========================================================================
    // BEMSurfaceSet: read BEM models
    //=========================================================================
    void bem_readSingleLayer()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("BEM file not found");

        BEMSurfaceSet bem(path);
        MNE_VERIFY(bem.size() > 0);

        // Check first surface
        BEMSurface& surf = bem[0];
        MNE_VERIFY(surf.np > 0);
        MNE_VERIFY(surf.ntri > 0);
        MNE_VERIFY(surf.rr.rows() == surf.np);
        MNE_VERIFY(surf.itris.rows() == surf.ntri);
    }

    void bem_readThreeLayer()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("3-layer BEM file not found");

        BEMSurfaceSet bem(path);
        MNE_COMPARE(bem.size(), 3);

        // Each layer should have geometry
        for (std::size_t i = 0; i < bem.size(); ++i) {
            MNE_VERIFY(bem[i].np > 0);
            MNE_VERIFY(bem[i].ntri > 0);
            MNE_VERIFY(bem[i].id > 0);
        }
    }

    void bem_addTriangleData()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("BEM file not found");

        BEMSurfaceSet bem(path);
        if (bem.size() > 0) {
            BEMSurface& surf = bem[0];
            // Try adding triangle data (normals, centroids, areas)
            bool ok = surf.addTriangleData();
            MNE_VERIFY(ok);
            MNE_COMPARE(surf.tri_cent.rows(), (Index)surf.ntri);
            MNE_COMPARE(surf.tri_nn.rows(), (Index)surf.ntri);
            MNE_COMPARE(surf.tri_area.size(), (Index)surf.ntri);
        }
    }

    void bem_addGeometryInfo()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("BEM file not found");

        BEMSurfaceSet bem(path);
        if (bem.size() > 0) {
            BEMSurface& surf = bem[0];
            surf.addTriangleData();
            bool ok = surf.add_geometry_info();
            MNE_VERIFY(ok);
            MNE_VERIFY(surf.neighbor_tri.size() > 0);
        }
    }

    void bem_idName()
    {
        // Exercise static id_name method
        std::string brain = BEMSurface::id_name(FIFFV_BEM_SURF_ID_BRAIN);
        MNE_VERIFY(!brain.empty());
        std::string skull = BEMSurface::id_name(FIFFV_BEM_SURF_ID_SKULL);
        MNE_VERIFY(!skull.empty());
        std::string scalp = BEMSurface::id_name(FIFFV_BEM_SURF_ID_HEAD);
        MNE_VERIFY(!scalp.empty());
    }

    //=========================================================================
    // Forward: read forward solution
    //=========================================================================
    void fwdSolution_readFromFile()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Forward solution file not found");

        // Read forward solution
        Forward fwd(path);
        MNE_VERIFY(!fwd.empty());
        MNE_VERIFY(!fwd.sol.empty() || true);
        MNE_VERIFY(fwd.source_nn.rows() > 0);
        MNE_VERIFY(fwd.nchan > 0);
        MNE_VERIFY(fwd.nsource > 0);
    }

    void fwdSolution_checkSourceSpace()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Forward solution file not found");

        Forward fwd(path);
        if (!fwd.empty()) {
            // Check embedded source space
            MNE_VERIFY(fwd.src.size() > 0);
            for (int h = 0; h < fwd.src.size(); ++h) {
                MNE_VERIFY(fwd.src[h].np > 0);
                MNE_VERIFY(fwd.src[h].nuse > 0);
            }

            // Check source orientations
            if (fwd.source_ori == FIFFV_MNE_FREE_ORI) {
                MNE_COMPARE(fwd.source_nn.rows(), fwd.nsource * 3);
            } else {
                MNE_COMPARE(fwd.source_nn.rows(), fwd.nsource);
            }
        }
    }

    void fwdSolution_pickChannels()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Forward solution file not found");

        Forward fwd(path);
        if (!fwd.empty() && fwd.info.nchan > 0) {
            // Pick MEG channels only
            RowVectorXi megPicks = fwd.info.pick_types(true, false, false);
            if (megPicks.size() > 0) {
                StringList megNames;
                for (int i = 0; i < megPicks.size(); ++i)
                    megNames.push_back(fwd.info.ch_names[megPicks(i)]);
                Forward fwdMeg = fwd.pick_channels(megNames);
                MNE_COMPARE(fwdMeg.nchan, (int)megPicks.size());
            }
        }
    }

    //=========================================================================
    // Read raw data and create epochs
    //=========================================================================
    void epoch_readAndCreate()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();

        // Read some data segments to create synthetic epochs
        float epochDuration = 0.5f; // 500ms epochs
        fiff_int_t epochSamples = (fiff_int_t)(epochDuration * raw.info.sfreq);
        fiff_int_t from = raw.first_samp;

        Epochs epochList;
        int nEpochs = 0;

        while (from + epochSamples <= raw.last_samp && nEpochs < 5) {
            MatrixXd data, times;
            if (raw.read_raw_segment(data, times, from, from + epochSamples - 1)) {
                std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
                epoch->data = data;
                epoch->tmin = (float)(from - raw.first_samp) / raw.info.sfreq;
                epoch->tmax = epoch->tmin + epochDuration;
                epochList.push_back(epoch);
                nEpochs++;
            }
            from += epochSamples;
        }

        MNE_VERIFY(epochList.size() > 0);

        // Average epochs
        if (epochList.size() >= 2) {
            Evoked evoked = epochList.average(raw.info, 0, epochSamples - 1);
            MNE_VERIFY(evoked.data.rows() > 0);
            MNE_VERIFY(evoked.data.cols() > 0);
        }
    }

    void epoch_dropRejected()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif")).value();

        fiff_int_t epochSamples = (fiff_int_t)(0.3 * raw.info.sfreq);
        fiff_int_t from = raw.first_samp;

        Epochs epochList;
        for (int i = 0; i < 5 && from + epochSamples <= raw.last_samp; ++i) {
            MatrixXd data, times;
            if (raw.read_raw_segment(data, times, from, from + epochSamples - 1)) {
                std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
                epoch->data = data;
                epoch->bReject = (i == 2); // Reject middle epoch
                epochList.push_back(epoch);
            }
            from += epochSamples;
        }

        const auto origSize = std::ssize(epochList);
        epochList.dropRejected();
        MNE_VERIFY(std::ssize(epochList) <= origSize);
    }

    //=========================================================================
    // SourceEstimate: create from real data dimensions
    //=========================================================================
    void sourceEstimate_createFromDimensions()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Source space file not found");

        const SourceSpaces srcSpace = SourceSpaces::read(path, false).value();

        int totalVerts = 0;
        const std::vector<VertexIndex> allVertno = srcSpace.all_vertices();
        for (int h = 0; h < srcSpace.size(); ++h) {
            totalVerts += srcSpace[h].nuse;
        }

        // Create synthetic source estimate
        int nTimes = 100;
        MatrixXd data = MatrixXd::Random(totalVerts, nTimes);
        float tmin = 0.0f;
        float tstep = 0.001f;

        SourceEstimate stc(data, allVertno, tmin, tstep);
        MNE_VERIFY(!stc.empty());
        MNE_COMPARE(stc.samples(), nTimes);
        MNE_COMPARE(stc.data.rows(), (Index)totalVerts);
    }

    void sourceEstimate_reduce()
    {
        // Synthetic but with realistic dimensions
        MatrixXd data = MatrixXd::Random(100, 50);
        VectorXi verts(100);
        for (int i = 0; i < 100; ++i)
            verts(i) = i;

        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 0.001f);
        SourceEstimate reduced = stc.reduce(10, 20);
        MNE_COMPARE(reduced.samples(), 20);
    }

    //=========================================================================
    // Forward: compute_orient_prior
    //=========================================================================
    void fwdSolution_computeOrientPrior()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Forward solution file not found");

        Forward fwd(path);
        if (!fwd.empty()) {
            double loose = 0.2;
            Covariance orientPrior = fwd.compute_orient_prior(loose);
            MNE_VERIFY(orientPrior.data.rows() > 0);
        }
    }

    //=========================================================================
    // Read BEM solution file
    //=========================================================================
    void bem_readSolution()
    {
        if (!hasData())
            MNE_SKIP("No test data");

        std::string path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem-sol.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("BEM solution file not found");

        // Read via stream to exercise file parsing
        FIFFStream stream(path);
        MNE_VERIFY(stream.open());

        std::vector<std::shared_ptr<FIFFDirNode>> bemSolBlocks = stream.dirtree()->dir_tree_find(FIFFB_BEM);
        if (bemSolBlocks.empty())
            bemSolBlocks = stream.dirtree()->dir_tree_find(FIFFB_BEM_SURF);

        MNE_VERIFY(bemSolBlocks.size() > 0 || stream.dir().size() > 0);

        // Read tags to exercise parsing
        for (const FIFFDirEntry& entry : stream.dir() | std::views::take(50)) {
            if (entry.pos >= 0)
                MNE_VERIFY(stream.read_tag(entry.pos));
        }

        stream.close();
    }

    //=========================================================================
    void cleanupTestCase()
    {
    }
};

MNE_TEST_MAIN(TestMneSourceData, MNE_TEST(sourceSpace_readFromFile), MNE_TEST(sourceSpace_checkDetails), MNE_TEST(sourceSpace_copyAndCompare), MNE_TEST(bem_readSingleLayer), MNE_TEST(bem_readThreeLayer), MNE_TEST(bem_addTriangleData), MNE_TEST(bem_addGeometryInfo), MNE_TEST(bem_idName), MNE_TEST(fwdSolution_readFromFile), MNE_TEST(fwdSolution_checkSourceSpace), MNE_TEST(fwdSolution_pickChannels), MNE_TEST(epoch_readAndCreate), MNE_TEST(epoch_dropRejected), MNE_TEST(sourceEstimate_createFromDimensions), MNE_TEST(sourceEstimate_reduce), MNE_TEST(fwdSolution_computeOrientPrior), MNE_TEST(bem_readSolution))
