//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fwd_bem_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March, 2026
 * @brief    Data-driven tests exercising the fwd library with real BEM/source/forward data files.
 *           Reads BEM models, BEM solutions, forward solutions, and exercises ConductorModel,
 *           SensorCoilSet, ForwardSolverSettings, and sphere model computations.
 */
//=============================================================================================================

#include <QtTest/QtTest>
#include <memory>
#include <ranges>

#include <QFile>
#include <QDir>
#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/transform.h>
#include <mne/core/info.h>

#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>

#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/bem/bem_coil_solution.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/bem/eeg_sphere_model_set.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestFwdBemData : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;

    bool hasData() const
    {
        return !m_sDataPath.isEmpty();
    }

private slots:

    //=========================================================================
    void initTestCase()
    {
        QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
        if (QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))
            m_sDataPath = base;
        if (m_sDataPath.isEmpty())
            Log::warning("Test data not found");
    }

    //=========================================================================
    // ConductorModel: load single-layer BEM surfaces
    //=========================================================================
    void bemModel_loadSingleLayer()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        if (!QFile::exists(path))
            QSKIP("BEM file not found");

        auto model = ConductorModel::fwd_bem_load_homog_surface(path.toStdU16String());
        QVERIFY(model != nullptr);

        QVERIFY(model->nsurf > 0);
        QVERIFY(model->ntri.size() > 0);
        QVERIFY(model->np.size() > 0);

        for (int i = 0; i < model->nsurf; ++i) {
            QVERIFY(model->ntri[i] > 0);
            QVERIFY(model->np[i] > 0);
        }
    }

    //=========================================================================
    // ConductorModel: load three-layer BEM surfaces
    //=========================================================================
    void bemModel_loadThreeLayer()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
        if (!QFile::exists(path))
            QSKIP("3-layer BEM file not found");

        auto model = ConductorModel::fwd_bem_load_three_layer_surfaces(path.toStdU16String());
        QVERIFY(model != nullptr);
        QCOMPARE(model->nsurf, 3);

        for (int i = 0; i < model->nsurf; ++i) {
            QVERIFY(model->ntri[i] > 0);
            QVERIFY(model->np[i] > 0);
        }
    }

    //=========================================================================
    // ConductorModel: load with generic surface loader
    //=========================================================================
    void bemModel_loadSurfaces()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        if (!QFile::exists(path))
            QSKIP("BEM file not found");

        auto model = ConductorModel::fwd_bem_load_surfaces(path.toStdU16String(), {FIFFV_BEM_SURF_ID_BRAIN});
        QVERIFY(model != nullptr);
        QVERIFY(model->nsurf > 0);
    }

    //=========================================================================
    // ConductorModel: load BEM solution
    //=========================================================================
    void bemModel_loadSolution()
    {
        if (!hasData())
            QSKIP("No test data");

        QString bemPath = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        QString solPath = m_sDataPath + "/subjects/sample/bem/sample-5120-bem-sol.fif";
        if (!QFile::exists(bemPath) || !QFile::exists(solPath))
            QSKIP("BEM files not found");

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath.toStdU16String());
        QVERIFY(model != nullptr);

        int result = model->fwd_bem_load_recompute_solution(
            solPath.toStdU16String(), FWD_BEM_LINEAR_COLL, 0);

        QVERIFY(result == 0 || result == 1); // 0=ok, 1=recomputed
    }

    //=========================================================================
    // Forward solution: read and verify structure
    //=========================================================================
    void fwdSolution_readAndVerify()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Forward solution file not found");

        Forward fwd(path.toStdU16String());
        QVERIFY(!fwd.empty());
        QVERIFY(fwd.nchan > 0);
        QVERIFY(fwd.nsource > 0);
        QVERIFY(!fwd.sol.empty());
        QVERIFY(fwd.sol.data.rows() > 0);
        QVERIFY(fwd.sol.data.cols() > 0);

        // Check source space
        QVERIFY(fwd.src.size() > 0);
        for (int h = 0; h < fwd.src.size(); ++h) {
            QVERIFY(fwd.src[h].np > 0);
            QVERIFY(fwd.src[h].nuse > 0);
        }

        // Check info
        QVERIFY(fwd.info.nchan > 0);
    }

    //=========================================================================
    // Forward solution: pick MEG-only channels
    //=========================================================================
    void fwdSolution_pickMegOnly()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Forward solution not found");

        Forward fwd(path.toStdU16String());
        if (fwd.empty())
            QSKIP("Fwd load failed");

        // Pick MEG channels
        RowVectorXi megIdx = fwd.info.pick_types(true, false, false);
        if (megIdx.size() == 0)
            QSKIP("No MEG channels in fwd");

        StringList megNames;
        for (int i = 0; i < megIdx.size(); ++i)
            megNames.push_back(fwd.info.ch_names[megIdx(i)]);
        Forward fwdMeg = fwd.pick_channels(megNames);
        QCOMPARE(fwdMeg.nchan, (int)megIdx.size());
        QCOMPARE(fwdMeg.nsource, fwd.nsource); // sources unchanged
    }

    //=========================================================================
    // Forward solution: pick EEG-only channels
    //=========================================================================
    void fwdSolution_pickEegOnly()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Forward solution not found");

        Forward fwd(path.toStdU16String());
        if (fwd.empty())
            QSKIP("Fwd load failed");

        RowVectorXi eegIdx = fwd.info.pick_types(false, true, false);
        if (eegIdx.size() == 0)
            QSKIP("No EEG channels");

        StringList eegNames;
        for (int i = 0; i < eegIdx.size(); ++i)
            eegNames.push_back(fwd.info.ch_names[eegIdx(i)]);
        Forward fwdEeg = fwd.pick_channels(eegNames);
        QCOMPARE(fwdEeg.nchan, (int)eegIdx.size());
    }

    //=========================================================================
    // Forward solution: compute orient prior with real data
    //=========================================================================
    void fwdSolution_computeOrientPrior()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Forward solution not found");

        Forward fwd(path.toStdU16String());
        if (fwd.empty())
            QSKIP("Fwd load failed");

        Covariance orientPrior = fwd.compute_orient_prior(0.2f);
        QVERIFY(orientPrior.data.rows() > 0);
    }

    //=========================================================================
    // Forward solution: compute depth prior with real data
    //=========================================================================
    void fwdSolution_computeDepthPrior()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        QFile fwdFile(fwdPath);
        QFile rawFile(rawPath);
        if (!fwdFile.exists() || !rawFile.exists())
            QSKIP("Files not found");

        Forward fwd(fwdPath.toStdU16String());
        if (fwd.empty())
            QSKIP("Fwd load failed");

        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        // Compute depth prior using raw info
        Covariance depth_prior = fwd.compute_depth_prior(
            fwd.sol.data, raw.info, fwd.isFixedOrient(), 0.8, 10.0);

        QVERIFY(depth_prior.data.rows() > 0 || depth_prior.data.cols() > 0);
    }

    //=========================================================================
    // Source space: read from file
    //=========================================================================
    void sourceSpace_readVerify()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Source space not found");

        const SourceSpaces srcSpace = SourceSpaces::read(path.toStdU16String(), false).value();
        QCOMPARE(srcSpace.size(), 2);

        // Check vertices consistency
        int totalNuse = 0;
        for (int h = 0; h < srcSpace.size(); ++h) {
            totalNuse += srcSpace[h].nuse;
            QVERIFY(srcSpace[h].vertno.size() == srcSpace[h].nuse);
            // All vertex indices should be within [0, np)
            for (int v = 0; v < srcSpace[h].vertno.size(); ++v)
                QVERIFY(srcSpace[h].vertno(v) >= 0 && srcSpace[h].vertno(v) < srcSpace[h].np);
        }
        QVERIFY(totalNuse > 0);
    }

    //=========================================================================
    // BEM surfaces via BEMSurfaceSet: verify triangle data computation
    //=========================================================================
    void mneBem_triangleDataFromFile()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("BEM file not found");

        BEMSurfaceSet bem(path.toStdU16String());
        QVERIFY(bem.size() > 0);

        BEMSurface& surf = bem[0];
        bool ok = surf.addTriangleData();
        QVERIFY(ok);

        // centroids
        QCOMPARE(surf.tri_cent.rows(), (Index)surf.ntri);
        QCOMPARE(surf.tri_cent.cols(), (Index)3);

        // normals
        QCOMPARE(surf.tri_nn.rows(), (Index)surf.ntri);
        QCOMPARE(surf.tri_nn.cols(), (Index)3);

        // areas should be positive
        QCOMPARE(surf.tri_area.size(), (Index)surf.ntri);
        for (int i = 0; i < surf.ntri; ++i)
            QVERIFY(surf.tri_area(i) > 0.0);
    }

    //=========================================================================
    // BEM solution: read tags via FiffStream
    //=========================================================================
    void bemSolution_readViaTags()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/subjects/sample/bem/sample-5120-bem-sol.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("BEM solution not found");

        FiffStream stream(path.toStdU16String());
        QVERIFY(stream.open());

        // Navigate the tree
        QVERIFY(stream.dir().size() > 0);
        QVERIFY(stream.dirtree() != nullptr);

        // Find BEM blocks
        std::vector<std::shared_ptr<FiffDirNode>> bemBlocks = stream.dirtree()->dir_tree_find(FIFFB_BEM);
        if (bemBlocks.empty())
            bemBlocks = stream.dirtree()->dir_tree_find(FIFFB_BEM_SURF);

        // Read tags to exercise parsing
        for (const FiffDirEntry& entry : stream.dir() | std::views::take(100)) {
            if (entry.pos < 0)
                continue;
            const auto tag = stream.read_tag(entry.pos);
            QVERIFY(tag);
            QCOMPARE(tag->kind, entry.kind);
        }

        stream.close();
    }

    //=========================================================================
    // CoordTrans from file
    //=========================================================================
    void coordTrans_readFromFile()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/MEG/sample/all-trans.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Transform file not found");

        mne::Transform trans;
        FiffStream stream(path.toStdU16String());
        QVERIFY(stream.open());

        std::vector<std::shared_ptr<FiffDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_PARENT_MRI_FILE);
        if (nodes.empty())
            nodes = stream.dirtree()->dir_tree_find(FIFFB_MEAS_INFO);

        // Read any coord transform tags
        for (std::size_t i = 0; i < stream.dir().size(); ++i) {
            if (stream.dir()[i].kind == FIFF_COORD_TRANS) {
                std::optional<FiffTag> tag;
                tag = stream.read_tag(stream.dir()[i].pos);
                trans = tag->to_coord_trans();
                break;
            }
        }

        if (trans.from > 0 && trans.to > 0) {
            QVERIFY(trans.trans.rows() == 4);
            QVERIFY(trans.trans.cols() == 4);

            // Inverse should roundtrip
            mne::Transform inv = trans.inverted();
            QVERIFY(inv.from == trans.to);
            QVERIFY(inv.to == trans.from);
        }

        stream.close();
    }

    //=========================================================================
    // ForwardSolverSettings: set paths from real data
    //=========================================================================
    void computeFwdSettings_withRealPaths()
    {
        if (!hasData())
            QSKIP("No test data");

        ForwardSolverSettings settings;
        settings.measname = (m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").toStdString();
        settings.srcname = (m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif").toStdString();
        settings.bemname = (m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif").toStdString();
        settings.transname = (m_sDataPath + "/MEG/sample/all-trans.fif").toStdString();
        settings.include_meg = true;
        settings.include_eeg = false;
        settings.accurate = false;

        QVERIFY(std::filesystem::exists(settings.measname));
        QVERIFY(std::filesystem::exists(settings.srcname));
        QVERIFY(std::filesystem::exists(settings.bemname));

        settings.solname = "fwd.fif";
        QVERIFY(settings.checkIntegrity());
    }

    //=========================================================================
    // SensorCoilSet: create default MEG coils
    //=========================================================================
    void coilSet_createFromTemplate()
    {
        // No channels give an empty coil set, not a null one
        SensorCoilSet coilDefs;
        auto coils = coilDefs.create_meg_coils(std::vector<ChannelInfo>(), 0, FWD_COIL_ACCURACY_NORMAL);
        QVERIFY(coils);
        QCOMPARE(coils->ncoil(), 0);
    }


    //=========================================================================
    void cleanupTestCase()
    {
    }
};

QTEST_GUILESS_MAIN(TestFwdBemData)
#include "test_fwd_bem_data.moc"

#include <vector>
