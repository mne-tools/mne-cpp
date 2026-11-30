// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_mne_library.cpp — Comprehensive tests for the MNE library
//
// Covers: MNESourceSpace, MNESourceSpaces, InvSourceEstimate, MNEBem,
//         MNECTFCompDataSet, MNEInverseOperator, MNESurfaceOrVolume,
//         MNEMshDisplaySurface, MNEMshDisplaySurfaceSet, MNEForwardSolution,
//         MNENamedMatrix, MNEHemisphere, MNEEpochDataList, misc types
//=============================================================================================================

#include <QtTest/QtTest>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <QFile>
#include <QBuffer>
#include <QTemporaryDir>
#include <QCoreApplication>
#include <QDir>
#include <Eigen/Dense>
#include <Eigen/Sparse>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/core/transform.h>
#include <mne/core/dig_point.h>
#include <mne/core/digitizer_data.h>

#include <mne/mne/mne.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/mne/mne_event_list.h>
#include <mne/mne/mne_layout.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/mne/mne_source_spaces.h>
#include <mne/mne/mne_source_space.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/mne/mne_bem.h>
#include <mne/mne/mne_bem_surface.h>
#include <mne/mne/mne_surface_or_volume.h>
#include <mne/mne/mne_surface.h>
#include <mne/mne/mne_triangle.h>
#include <mne/mne/mne_msh_display_surface.h>
#include <mne/mne/mne_msh_display_surface_set.h>
#include <mne/mne/mne_ctf_comp_data_set.h>
#include <mne/mne/mne_ctf_comp_data.h>
#include <mne/mne/mne_named_matrix.h>
#include <mne/mne/mne_epoch_data_list.h>
#include <mne/mne/mne_epoch_data.h>
#include <mne/mne/mne_hemisphere.h>
#include <mne/mne/mne_cluster_info.h>
#include <mne/mne/mne_vol_geom.h>
#include <mne/mne/mne_msh_color_scale_def.h>
#include <mne/mne/mne_msh_light.h>
#include <mne/mne/mne_msh_picked.h>

#include <mne/fwd/fwd_bem_model.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <algorithm>
#include <cmath>
#include <numbers>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestMneLibrary : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;
    bool hasData() const
    {
        return !m_sDataPath.isEmpty();
    }

    QString bemPath() const
    {
        return m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
    }
    QString rawPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    QString avePath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    QString covPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }
    QString fwdPath() const
    {
        return m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }
    QString srcPath() const
    {
        return m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
    }
    QString transPath() const
    {
        return m_sDataPath + "/MEG/sample/all-trans.fif";
    }

    bool readSourceSpaces(const QString& path, MNESourceSpaces& out)
    {
        auto read = MNESourceSpaces::read(path.toStdU16String(), false);
        if (read) {
            out = std::move(*read);
        }
        return read.has_value();
    }

private slots:
    void initTestCase();
    void cleanupTestCase();

    // ── MNESourceSpace ──
    void sourceSpace_createAndBasicOps();
    void sourceSpace_readFromFile();
    void sourceSpace_cloneAndMethods();
    void sourceSpace_transform();
    void sourceSpace_rearrange();
    void sourceSpace_addPatchStats();

    // ── MNESourceSpaces ──
    void sourceSpaces_getVertno();
    void sourceSpaces_clearAndAccess();
    void sourceSpaces_readWithGeometry();
    void sourceSpaces_filterAndTransform();
    void sourceSpaces_readAddGeom();
    void sourceSpaces_geometryMatchesDirectComputation();
    void hemisphere_copyComparesEqual();
    void hemisphere_volumeWithoutTrianglesGetsGeometry();
    void volumeSourceSpace_fromSurfaceWithoutTriangleData();
    void volumeSourceSpace_readKeepsItsType();
    void volumeSourceSpace_writesItsParentMriBlock();
    void hemisphere_moveKeepsEverything();

    // ── InvSourceEstimate ──
    void sourceEstimate_fullLifecycle();
    void sourceEstimate_writeReadBuffer();
    void sourceEstimate_writeRefusesMismatchedVertices();
    void sourceEstimate_writeReadFile();

    // ── MNEBem ──
    void bem_constructAndOperators();
    void writersRefuseUnwritablePath();
    void bem_readFromFile();
    void bem_transformOps();

    // ── MNECTFCompDataSet ──
    void ctfComp_staticHelpers();
    void ctfComp_readFromRawFile();
    void ctfComp_constructCopyDestroy();
    void ctfComp_makeComp();
    void ctfComp_explainAndMap();

    // ── MNEInverseOperator ──
    void inverseOp_readFromFile();
    void inverseOp_basicGetters();
    void inverseOp_readFullFile();

    // ── MNESurfaceOrVolume ──
    void surfOrVol_solidAngle();
    void surfOrVol_computeCm();
    void surfOrVol_nearestData();
    void surfOrVol_addUniformCurv();
    void surfOrVol_realBemMethods();

    // ── MNEMshDisplaySurface ──
    void displaySurf_basicOps();
    void displaySurf_decideCurvDisplay();
    void displaySurf_decideExtent();
    void displaySurf_setupCurvatureColors();
    void displaySurf_alignment();
    void displaySurf_alignFiducials_data();
    void displaySurf_alignFiducials();

    // ── MNEMshDisplaySurfaceSet ──
    void displaySurfSet_load();
    void displaySurfSet_addBem();

    // ── MNEForwardSolution ──
    void forwardSolution_pickTypes();
    void forwardSolution_clusterInfo();
    void forwardSolution_reduceForward();
    void forwardSolution_orientPrior();
    void forwardSolution_restrictGainMatrix();
    void forwardSolution_prepareForward();
    void forwardSolution_toFixedOri();
    void forwardSolution_pickChannels();
    void forwardSolution_computeDepthPrior();
    void forwardSolution_pickRegions();

    // ── MNENamedMatrix ──
    void namedMatrix_lifecycle();
    void namedMatrix_readFromStream();
    void namedMatrix_methods();

    // ── MNEEpochDataList ──
    void epochData_baselineCorrectionAndDrop();
    void epochData_pickChannels();
    void epochData_average();
    void epochData_readEpochs();

    // ── Volume source space ──
    void volumeSourceSpace_create();

    // ── Layouts ──
    void layout_read_data();
    void layout_read();
    void layout_matchAndConfine();

    // ── Event lists ──
    void eventList_text();
    void eventList_fifRoundTrip();

    // ── Misc small types ──
    void misc_hemisphere();
    void misc_volGeom();
    void misc_mshPicked();
    void misc_mshLight();
    void misc_colorScaleDef();
    void misc_ctfCompData();
    void misc_epochDataList();
    void misc_bemRead();

    // ── MNESurface/BEM exercises (from boost) ──
    void bemSurface_readSingleLayer();
    void bemSurface_readThreeLayer();
    void bemSurface_sumSolids();
    void bemSurface_triangleCoords();
    void bemSurface_nearestTrianglePoint();
    void bemSurface_projectToTriangle();
    void bemSurface_projectToSurface();
    void bemSurface_geometryInfo();

    // ── MNEForwardSolution extras (from boost) ──
    void forwardSolution_tripletSelection();
    void forwardSolution_readVerify();

    // ── MNEInverseOperator extras (from boost) ──
    void inverseOp_makeSmallChannelSet();
    void inverseOp_writeReadRoundTrip();
    void inverseOp_checkChNames();
};

//=============================================================================================================

void TestMneLibrary::initTestCase()
{
    QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    if (QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))
        m_sDataPath = base;
}

void TestMneLibrary::cleanupTestCase()
{
}

//=============================================================================================================
// MNESourceSpace
//=============================================================================================================

void TestMneLibrary::sourceSpace_createAndBasicOps()
{
    MNESourceSpace ss0;
    QCOMPARE(ss0.np, 0);

    auto ss1 = MNESourceSpace::create_source_space(100);
    QVERIFY(ss1 != nullptr);
    QCOMPARE(ss1->np, 100);

    ss1->enable_all_sources();
    QCOMPARE(ss1->nuse, ss1->np);

    int hemi = ss1->is_left_hemi();
    Q_UNUSED(hemi);
    qint32 hemiResult = ss1->find_source_space_hemi();
    Q_UNUSED(hemiResult);

    VectorXi newInuse = VectorXi::Zero(100);
    newInuse.head(50).setOnes();
    ss1->update_inuse(newInuse);
    QCOMPARE(ss1->nuse, 50);
}

void TestMneLibrary::sourceSpace_readFromFile()
{
    if (!hasData())
        QSKIP("No test data");
    QString path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
    if (!QFile::exists(path))
        QSKIP("Source space file not found");

    std::vector<std::unique_ptr<MNESourceSpace>> spaces;
    int res = MNESourceSpace::read_source_spaces(path.toStdU16String(), spaces);
    Q_UNUSED(res);
    QVERIFY(spaces.size() >= 1);

    for (auto& sp : spaces) {
        QVERIFY(sp->np > 0);
        QVERIFY(sp->nuse > 0);
        qint32 hemi = sp->find_source_space_hemi();
        Q_UNUSED(hemi);
    }
}

void TestMneLibrary::sourceSpace_cloneAndMethods()
{
    auto ss = MNESourceSpace::create_source_space(50);
    QVERIFY(ss != nullptr);

    ss->rr = Eigen::MatrixXf::Random(50, 3).eval();
    ss->nn = Eigen::MatrixXf::Zero(50, 3);
    ss->nn.col(2).setOnes();

    auto cloned = ss->clone();
    QVERIFY(cloned != nullptr);
    QCOMPARE(cloned->np, 50);

    ss->compute_surface_cm();
    ss->add_uniform_curv();

    VectorXi nearIdx = VectorXi::LinSpaced(50, 0, 49);
    VectorXd nearDist = VectorXd::Ones(50) * 0.01;
    ss->setNearestData(nearIdx, nearDist);
    QCOMPARE(ss->nearestVertIdx().size(), 50);
    QCOMPARE(ss->nearestDistVec().size(), 50);
}

void TestMneLibrary::sourceSpace_transform()
{
    if (!hasData())
        QSKIP("No test data");
    MNESourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        QSKIP("Could not read source spaces");

    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();
    t.invtrans = Matrix4f::Identity();

    int oldNp = srcSpaces[0].np;
    srcSpaces[0].transform_source_space(t);
    QCOMPARE(srcSpaces[0].np, oldNp);
}

void TestMneLibrary::sourceSpace_rearrange()
{
    if (!hasData())
        QSKIP("No test data");
    MNESourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        QSKIP("Could not read source spaces");

    srcSpaces[0].rearrange_source_space();
    QVERIFY(srcSpaces[0].np > 0);
}

void TestMneLibrary::sourceSpace_addPatchStats()
{
    if (!hasData())
        QSKIP("No test data");
    MNESourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        QSKIP("Could not read source spaces");

    int result = srcSpaces[0].add_patch_stats();
    Q_UNUSED(result);
}

//=============================================================================================================
// MNESourceSpaces
//=============================================================================================================

void TestMneLibrary::sourceSpaces_getVertno()
{
    if (!hasData())
        QSKIP("No test data");
    MNESourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        QSKIP("Could not read source spaces");

    std::vector<VectorXi> vertno = srcSpaces.get_vertno();
    QCOMPARE(vertno.size(), srcSpaces.size());
    for (int i = 0; i < std::ssize(vertno); i++)
        QVERIFY(vertno[i].size() > 0);
}

void TestMneLibrary::sourceSpaces_clearAndAccess()
{
    if (!hasData())
        QSKIP("No test data");
    MNESourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        QSKIP("Could not read source spaces");

    MNESourceSpace& lh = srcSpaces[0];
    QVERIFY(lh.np > 0);
    MNESourceSpace& lhByName = srcSpaces["lh"];
    Q_UNUSED(lhByName);
    MNESourceSpace& rhByName = srcSpaces["rh"];
    Q_UNUSED(rhByName);

    MNEHemisphere* hemi0 = srcSpaces.hemisphereAt(0);
    QVERIFY(hemi0 != nullptr);
    MNEHemisphere* hemiNull = srcSpaces.hemisphereAt(99);
    QVERIFY(hemiNull == nullptr);

    MNESourceSpaces copy(srcSpaces);
    copy.clear();
    QCOMPARE(copy.size(), 0);
}

void TestMneLibrary::sourceSpaces_readWithGeometry()
{
    if (!hasData())
        QSKIP("No test data");

    const MNESourceSpaces srcSpaces(srcPath().toStdU16String());
    QVERIFY(srcSpaces.size() >= 2);
    QVERIFY(srcSpaces[0].np > 0);
    QVERIFY(srcSpaces[0].nuse > 0);
}

void TestMneLibrary::sourceSpaces_filterAndTransform()
{
    if (!hasData())
        QSKIP("No test data");

    const MNESourceSpaces srcSpaces(srcPath().toStdU16String());

    std::vector<VectorXi> vertno = srcSpaces.get_vertno();
    QVERIFY(vertno.size() >= 2);
    QVERIFY(vertno[0].size() > 0);

    QVERIFY(!srcSpaces.empty());
}

void TestMneLibrary::sourceSpaces_readAddGeom()
{
    if (!hasData())
        QSKIP("No test data");

    MNESourceSpaces srcSpaces(srcPath().toStdU16String());
    QVERIFY(srcSpaces.size() >= 2);

    MNESourceSpace& lh = srcSpaces[0];
    QVERIFY(lh.np > 0);
    QVERIFY(lh.nuse > 0);

    MNEHemisphere* hemi0 = srcSpaces.hemisphereAt(0);
    QVERIFY(hemi0 != nullptr);

    std::vector<VectorXi> vertno = srcSpaces.get_vertno();
    QVERIFY(vertno.size() >= 2);
    QVERIFY(lh.neighbor_vert.size() > 0 || lh.np > 0);
}

//=============================================================================================================

void TestMneLibrary::sourceSpaces_geometryMatchesDirectComputation()
{
    if (!hasData())
        QSKIP("No test data");

    MNESourceSpaces srcSpaces(srcPath().toStdU16String());
    const MNEHemisphere* hemi = srcSpaces.hemisphereAt(0);
    QVERIFY(hemi != nullptr && hemi->ntri > 0);

    // Triangle by triangle, vertex by vertex, as the geometry was computed before it ran in parallel
    for (int i = 0; i < hemi->ntri; ++i) {
        Matrix3d r;
        Vector3d cent = Vector3d::Zero();
        for (int j = 0; j < 3; ++j) {
            const int k = hemi->itris(i, j);
            r.row(j) = hemi->rr.row(k).cast<double>();
            cent += hemi->rr.row(k).cast<double>().transpose();
        }
        cent /= 3.0f;
        const Vector3d a = (r.row(1) - r.row(0)).transpose();
        const Vector3d b = (r.row(2) - r.row(0)).transpose();
        Vector3d nn(a(1) * b(2) - a(2) * b(1), a(2) * b(0) - a(0) * b(2), a(0) * b(1) - a(1) * b(0));
        float size = nn.transpose() * nn;
        size = std::pow(size, 0.5f);
        QCOMPARE(hemi->tri_area(i), static_cast<double>(size / 2.0f));
        QVERIFY(hemi->tri_cent.row(i) == cent.transpose());
        QVERIFY(hemi->tri_nn.row(i) == (nn / size).transpose());
    }
    std::vector<std::vector<int>> tris(static_cast<std::size_t>(hemi->np));
    for (int t = 0; t < hemi->ntri; ++t)
        for (int c = 0; c < 3; ++c)
            tris[static_cast<std::size_t>(hemi->itris(t, c))].push_back(t);
    QCOMPARE(hemi->neighbor_tri.size(), tris.size());
    for (int v = 0; v < hemi->np; ++v) {
        const auto vertex = static_cast<std::size_t>(v);
        QVERIFY(std::vector<int>(hemi->neighbor_tri[vertex].begin(), hemi->neighbor_tri[vertex].end()) == tris[vertex]);
        std::vector<int> verts;
        for (const int t : tris[vertex])
            for (int c = 0; c < 3; ++c)
                if (const int w = hemi->itris(t, c); w != v && std::ranges::find(verts, w) == verts.end())
                    verts.push_back(w);
        QVERIFY(std::vector<int>(hemi->neighbor_vert[vertex].begin(), hemi->neighbor_vert[vertex].end()) == verts);
    }
}

//=============================================================================================================

void TestMneLibrary::hemisphere_volumeWithoutTrianglesGetsGeometry()
{
    // A volume source space has points but no triangles; completing it read past the empty triangle neighbours
    MNEHemisphere volume;
    volume.np = 5;
    volume.ntri = 0;
    volume.nuse_tri = 0;
    volume.rr = MNESurfaceOrVolume::PointsT::Random(5, 3);
    volume.itris = MNESurfaceOrVolume::TrianglesT(0, 3);
    QVERIFY(volume.complete_source_space_info());
    QCOMPARE(volume.neighbor_tri.size(), std::size_t(5));
    QCOMPARE(volume.neighbor_vert.size(), std::size_t(5));
    for (int v = 0; v < 5; ++v) {
        QCOMPARE(volume.neighbor_tri[static_cast<std::size_t>(v)].size(), Eigen::Index(0));
        QCOMPARE(volume.neighbor_vert[static_cast<std::size_t>(v)].size(), Eigen::Index(0));
    }
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_fromSurfaceWithoutTriangleData()
{
    if (!hasData())
        QSKIP("No test data");

    // A surface assembled from vertices and triangle indices only, as mne_volume_source_space builds it
    auto bem = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(bem != nullptr);
    MNESurface surf;
    surf.np = bem->np;
    surf.ntri = bem->ntri;
    surf.rr = bem->rr;
    surf.nn = bem->nn;
    surf.itris = bem->itris;
    surf.id = bem->id;
    surf.coord_frame = bem->coord_frame;
    QVERIFY(surf.tris.empty());

    const auto space = MNESourceSpace::make_volume_source_space(surf, 0.02f, 0.0f, 0.005f);
    QVERIFY(space != nullptr);
    QVERIFY(space->nuse > 0);
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_readKeepsItsType()
{
    if (!hasData())
        QSKIP("No test data");

    auto bem = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(bem != nullptr);
    const auto space = MNESourceSpace::make_volume_source_space(*bem, 0.02f, 0.0f, 0.005f);
    QVERIFY(space != nullptr);
    QCOMPARE(space->type, FIFFV_MNE_SPACE_VOLUME);

    QTemporaryDir dir;
    const std::string path = dir.filePath("volume-src.fif").toStdString();
    {
        auto stream = FiffStream::start_file(path);
        QVERIFY(stream != nullptr);
        stream->start_block(FIFFB_MNE);
        QVERIFY(space->writeToStream(*stream, false) != FIFF_FAIL);
        stream->end_block(FIFFB_MNE);
        stream->end_file();
    }
    auto read = MNESourceSpaces::read(path);
    QVERIFY(read.has_value());
    QCOMPARE((*read)[0].type, FIFFV_MNE_SPACE_VOLUME);
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_writesItsParentMriBlock()
{
    if (!hasData())
        QSKIP("No test data");

    // MNE-Python reads a volume source space only with a parent-MRI block holding the voxel and RAS transforms,
    // also when the space was made from a surface alone
    auto bem = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(bem != nullptr);
    const auto space = MNESourceSpace::make_volume_source_space(*bem, 0.02f, 0.0f, 0.005f);
    QVERIFY(space != nullptr);

    QTemporaryDir dir;
    const std::string path = dir.filePath("volume-src.fif").toStdString();
    {
        auto stream = FiffStream::start_file(path);
        QVERIFY(stream != nullptr);
        stream->start_block(FIFFB_MNE);
        QVERIFY(space->writeToStream(*stream, false) != FIFF_FAIL);
        stream->end_block(FIFFB_MNE);
        stream->end_file();
    }
    auto stream = FiffStream::open(path);
    QVERIFY(stream.has_value());
    const auto parents = stream->dirtree()->dir_tree_find(FIFFB_MNE_PARENT_MRI_FILE);
    QCOMPARE(parents.size(), std::size_t(1));
    bool voxelToMri = false;
    bool mriToRas = false;
    for (const FiffDirEntry& entry : parents[0]->dir) {
        if (entry.kind != FIFF_COORD_TRANS)
            continue;
        const auto tag = stream->read_tag(entry.pos);
        QVERIFY(tag.has_value());
        const mne::Transform trans = tag->to_coord_trans();
        voxelToMri |= trans.from == FIFFV_MNE_COORD_MRI_VOXEL && trans.to == FIFFV_COORD_MRI;
        mriToRas |= trans.from == FIFFV_COORD_MRI && trans.to == FIFFV_MNE_COORD_RAS;
    }
    QVERIFY(voxelToMri);
    QVERIFY(mriToRas);
    for (const fiff_int_t kind : {FIFF_MRI_WIDTH, FIFF_MRI_HEIGHT, FIFF_MRI_DEPTH, FIFF_MNE_SOURCE_SPACE_INTERPOLATOR})
        QVERIFY2(parents[0]->has_tag(kind), qPrintable(QString::number(kind)));
}

//=============================================================================================================

void TestMneLibrary::hemisphere_copyComparesEqual()
{
    if (!hasData())
        QSKIP("No test data");

    // The source space has patch statistics, so its sparse distance matrix is np x np
    MNESourceSpaces srcSpaces(srcPath().toStdU16String());
    const MNEHemisphere original(*srcSpaces.hemisphereAt(0));
    QVERIFY(original.dist.eigen().rows() == original.np);
    QVERIFY(MNEHemisphere(original) == original);
}

//=============================================================================================================

void TestMneLibrary::hemisphere_moveKeepsEverything()
{
    if (!hasData())
        QSKIP("No test data");

    MNESourceSpaces srcSpaces(srcPath().toStdU16String());
    const MNEHemisphere original(*srcSpaces.hemisphereAt(0));
    MNEHemisphere source(original);
    const MNEHemisphere moved(std::move(source));
    QVERIFY(moved == original);
    MNEHemisphere assigned;
    MNEHemisphere again(original);
    assigned = std::move(again);
    QVERIFY(assigned == original);
}

//=============================================================================================================
// InvSourceEstimate
//=============================================================================================================

void TestMneLibrary::sourceEstimate_fullLifecycle()
{
    InvSourceEstimate stc0;
    QVERIFY(stc0.empty());
    QCOMPARE(stc0.samples(), 0);

    MatrixXd sol = MatrixXd::Random(20, 10);
    VectorXi verts(20);
    for (int i = 0; i < 20; i++)
        verts[i] = i;

    InvSourceEstimate stc1(sol, verts, 0.0f, 0.001f);
    QVERIFY(!stc1.empty());
    QCOMPARE(stc1.samples(), 10);

    InvSourceEstimate stc2(stc1);
    QCOMPARE(stc2.samples(), 10);

    InvSourceEstimate stc3;
    stc3 = stc1;
    QCOMPARE(stc3.samples(), 10);

    InvSourceEstimate reduced = stc1.reduce(2, 5);
    QCOMPARE(reduced.samples(), 5);

    stc1.clear();
    QCOMPARE(stc1.data.rows(), 0);
    QCOMPARE(stc1.data.cols(), 0);
}

void TestMneLibrary::sourceEstimate_writeReadBuffer()
{
    MatrixXd sol = MatrixXd::Random(10, 5);
    VectorXi verts = VectorXi::LinSpaced(10, 0, 9);
    InvSourceEstimate stc(sol, verts, 0.0f, 0.001f);

    QTemporaryDir dir;
    const std::filesystem::path path = dir.filePath("buffer.stc").toStdU16String();
    QVERIFY(stc.write(path));
    QCOMPARE(InvSourceEstimate::read(path).value().samples(), 5);
}

void TestMneLibrary::sourceEstimate_writeRefusesMismatchedVertices()
{
    InvSourceEstimate stc(MatrixXd::Random(10, 5), VectorXi::LinSpaced(20, 0, 19), 0.0f, 0.001f);

    QTemporaryDir dir;
    QVERIFY(!stc.write(dir.filePath("mismatch.stc").toStdU16String()));
}

void TestMneLibrary::sourceEstimate_writeReadFile()
{
    int nSources = 50, nTimes = 10;
    MatrixXd data = MatrixXd::Random(nSources, nTimes);
    VectorXi vertices = VectorXi::LinSpaced(nSources, 0, nSources - 1);
    InvSourceEstimate stc(data, vertices, 0.0f, 0.01f);
    QVERIFY(!stc.empty());

    QTemporaryDir scratch;
    QString tmpPath = scratch.filePath("test_stc_tmp.stc");
    QVERIFY(stc.write(tmpPath.toStdU16String()));
    const InvSourceEstimate stcRead(tmpPath.toStdU16String());
    QFile::remove(tmpPath);
    QCOMPARE(stcRead.vertices, stc.vertices);
    QVERIFY(stcRead.data.isApprox(stc.data, 1e-6));
    QVERIFY(std::fabs(stcRead.tstep - stc.tstep) < 1e-7f);
}

//=============================================================================================================
// MNEBem
//=============================================================================================================

void TestMneLibrary::writersRefuseUnwritablePath()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("no/such/dir/out.fif"));
    QVERIFY(!MNEBem().write(path.toStdU16String()));
    QVERIFY(!MNEInverseOperator().write(path.toStdU16String()));
    QVERIFY(!MNEForwardSolution().write(path.toStdU16String()));
    QVERIFY(!QFileInfo::exists(path));
}

//=============================================================================================================

void TestMneLibrary::bem_constructAndOperators()
{
    MNEBem bem;
    QVERIFY(bem.empty());

    MNEBemSurface surf1;
    surf1.id = 1;
    bem.push_back(surf1);
    QCOMPARE(bem.size(), 1);

    MNEBemSurface surf2;
    surf2.id = 2;
    bem.push_back(surf2);
    QCOMPARE(bem.size(), 2);

    MNEBem bem2(bem);
    QCOMPARE(bem2.size(), 2);

    bem.clear();
    QVERIFY(bem.empty());
}

void TestMneLibrary::bem_readFromFile()
{
    if (!hasData())
        QSKIP("No test data");
    QString path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!QFile::exists(path))
        QSKIP("BEM file not found");

    MNEBem bem(path.toStdU16String());
    QVERIFY(!bem.empty());
}

void TestMneLibrary::bem_transformOps()
{
    MNEBem bem;
    MNEBemSurface surf;
    surf.id = 1;
    surf.np = 3;
    surf.rr = MatrixXf::Identity(3, 3);
    surf.nn = MatrixXf::Identity(3, 3);
    bem.push_back(surf);

    mne::Transform trans;
    trans.from = FIFFV_COORD_MRI;
    trans.to = FIFFV_COORD_HEAD;
    trans.trans = Matrix4f::Identity();
    trans.invtrans = Matrix4f::Identity();

    bem.transform(trans);
    bem.inverse_transform(trans);
}

//=============================================================================================================
// MNECTFCompDataSet
//=============================================================================================================

void TestMneLibrary::ctfComp_staticHelpers()
{
    for (int g = 0; g < 5; g++) {
        int k = MNECTFCompDataSet::map_comp_kind(g);
        Q_UNUSED(k);
    }

    std::string desc = MNECTFCompDataSet::explain_comp(101);
    QVERIFY(!desc.empty());
    desc = MNECTFCompDataSet::explain_comp(201);
    QVERIFY(!desc.empty());
    desc = MNECTFCompDataSet::explain_comp(301);
    QVERIFY(!desc.empty());
    MNECTFCompDataSet::explain_comp(0);
    MNECTFCompDataSet::explain_comp(999);

    std::vector<ChannelInfo> chs;
    for (int i = 0; i < 5; i++) {
        ChannelInfo ch;
        ch.kind = FIFFV_MEG_CH;
        ch.chpos.coil_type = (2 << 16) | 3022;
        chs.push_back(ch);
    }
    int comp = MNECTFCompDataSet::get_comp(chs, 5);
    QCOMPARE(comp, 2);

    std::vector<ChannelInfo> chs2;
    for (int i = 0; i < 3; i++) {
        ChannelInfo ch;
        ch.chpos.coil_type = 3022;
        chs2.push_back(ch);
    }
    MNECTFCompDataSet::set_comp(chs2, 3, 1);
}

void TestMneLibrary::ctfComp_readFromRawFile()
{
    if (!hasData())
        QSKIP("No test data");
    auto compSet = MNECTFCompDataSet::read(rawPath().toStdU16String());
    QVERIFY(compSet != nullptr);
}

void TestMneLibrary::ctfComp_constructCopyDestroy()
{
    MNECTFCompDataSet set;
    QCOMPARE(set.ncomp, 0);

    MNECTFCompDataSet set2(set);
    QCOMPARE(set2.ncomp, 0);

    MNECTFCompData comp;
    QCOMPARE(comp.kind, -1);
}

void TestMneLibrary::ctfComp_makeComp()
{
    if (!hasData())
        QSKIP("No test data");
    auto compSet = MNECTFCompDataSet::read(rawPath().toStdU16String());
    if (!compSet)
        QSKIP("No compensation data read");

    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    std::vector<ChannelInfo> compchs;
    for (const auto& ch : raw.info.chs) {
        if (ch.kind == FIFFV_REF_MEG_CH)
            compchs.push_back(ch);
    }

    if (compchs.size() > 0) {
        int res = compSet->make_comp(raw.info.chs, raw.info.nchan, compchs, static_cast<int>(compchs.size()));
        Q_UNUSED(res);
    }
}

void TestMneLibrary::ctfComp_explainAndMap()
{
    for (int kind = 0; kind <= 4; kind++) {
        QString explanation = QString::fromStdString(MNECTFCompDataSet::explain_comp(kind));
        QVERIFY(!explanation.isEmpty());
    }
    MNECTFCompDataSet::map_comp_kind(0);
    MNECTFCompDataSet::map_comp_kind(1);
    MNECTFCompDataSet::map_comp_kind(2);
    MNECTFCompDataSet::map_comp_kind(3);
}

//=============================================================================================================
// MNEInverseOperator
//=============================================================================================================

void TestMneLibrary::inverseOp_readFromFile()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY(!fwd.empty());

    MNEInverseOperator invOp;
    QVERIFY(!invOp.isFixedOrient());

    // A forward solution holds no inverse solution
    QCOMPARE(MNEInverseOperator::read(fwdPath().toStdU16String()).error().code, mne::ErrorCode::NotFound);
    QCOMPARE(MNEInverseOperator::read("no-such-inv.fif").error().code, mne::ErrorCode::Io);
}

void TestMneLibrary::inverseOp_basicGetters()
{
    MNEInverseOperator invOp;
    QVERIFY(!invOp.isFixedOrient());

    MatrixXd& kernel = invOp.getKernel();
    Q_UNUSED(kernel);

    const MNEInverseOperator& constRef = invOp;
    MatrixXd kernelConst = constRef.getKernel();
    Q_UNUSED(kernelConst);

    MNEInverseOperator invOp2(invOp);
    QVERIFY(!invOp2.isFixedOrient());
}

void TestMneLibrary::inverseOp_readFullFile()
{
    if (!hasData())
        QSKIP("No test data");
    QString invPath = m_sDataPath + "/Result/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!QFile::exists(invPath)) {
        invPath = m_sDataPath + "/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
    }
    if (!QFile::exists(invPath)) {
        // Try MNE sample data
        QString mneData = QDir::homePath() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
        if (QFile::exists(mneData))
            invPath = mneData;
        else
            QSKIP("Inverse operator file not found");
    }

    const MNEInverseOperator inv(invPath.toStdU16String());

    QVERIFY(inv.eigen_fields.data.rows() > 0);
    QVERIFY(inv.source_cov.data.rows() > 0);
}

//=============================================================================================================
// MNESurfaceOrVolume
//=============================================================================================================

void TestMneLibrary::surfOrVol_solidAngle()
{
    MNETriangle tri;
    tri.r1 = Vector3f(0, 0, 0);
    tri.r2 = Vector3f(1, 0, 0);
    tri.r3 = Vector3f(0, 1, 0);
    tri.r12 = Vector3f(1, 0, 0);
    tri.r13 = Vector3f(0, 1, 0);
    tri.nn = Vector3f(0, 0, 1);
    tri.area = 0.5f;

    Vector3f from(0.1f, 0.1f, 1.0f);
    double omega = MNESurfaceOrVolume::solid_angle(from, tri);
    QVERIFY(omega != 0.0 && std::isfinite(omega));

    Vector3f from2(0.1f, 0.1f, -1.0f);
    double omega2 = MNESurfaceOrVolume::solid_angle(from2, tri);
    QVERIFY(omega * omega2 < 0.0);
}

void TestMneLibrary::surfOrVol_computeCm()
{
    MatrixXf rr(4, 3);
    rr << 1, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1, 0;
    float cm[3];
    MNESurfaceOrVolume::compute_cm(rr, 4, cm);
    QVERIFY(std::abs(cm[0]) < 1e-6f);
    QVERIFY(std::abs(cm[1]) < 1e-6f);
    QVERIFY(std::abs(cm[2]) < 1e-6f);
}

void TestMneLibrary::surfOrVol_nearestData()
{
    MNESurfaceOrVolume sov;
    VectorXi idx = VectorXi::LinSpaced(10, 0, 9);
    VectorXd dist = VectorXd::Constant(10, 0.05);
    sov.setNearestData(idx, dist);
    QCOMPARE(sov.nearestVertIdx().size(), 10);
    QCOMPARE(sov.nearestVertIdx()[5], 5);
}

void TestMneLibrary::surfOrVol_addUniformCurv()
{
    MNESurfaceOrVolume sov;
    sov.np = 5;
    sov.add_uniform_curv();
    QVERIFY(sov.curv.size() > 0);
}

void TestMneLibrary::surfOrVol_realBemMethods()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(surf != nullptr);

    float cm[3];
    MNESurfaceOrVolume::compute_cm(surf->rr, surf->np, cm);
    QVERIFY(qAbs(cm[0]) < 0.2f && qAbs(cm[1]) < 0.2f && qAbs(cm[2]) < 0.2f);

    MNESurfaceOrVolume::PointsT query(1, 3);
    query << cm[0], cm[1], cm[2];
    VectorXi nearest_tri = VectorXi::Constant(1, -1);
    VectorXf dist = VectorXf::Zero(1);
    surf->find_closest_on_surface_approx(query, 1, nearest_tri, dist, 3);
    QVERIFY(nearest_tri[0] >= 0);
}

//=============================================================================================================
// MNEMshDisplaySurface
//=============================================================================================================

void TestMneLibrary::displaySurf_basicOps()
{
    MNEMshDisplaySurface dsurf;
    dsurf.np = 3;
    dsurf.rr = MatrixXf::Ones(3, 3);
    dsurf.scale(Vector3f(2, 2, 2));
    QVERIFY(std::abs(dsurf.rr(0, 0) - 2.0f) < 1e-6f);
}

void TestMneLibrary::displaySurf_decideCurvDisplay()
{
    MNEMshDisplaySurface dsurf;
    dsurf.decide_curv_display("inflated");
    dsurf.decide_curv_display("sphere");
    dsurf.decide_curv_display("white");
    dsurf.decide_curv_display("orig");
    dsurf.decide_curv_display("pial");
    dsurf.decide_curv_display("unknown");
}

void TestMneLibrary::displaySurf_decideExtent()
{
    MNEMshDisplaySurface dsurf;
    dsurf.np = 4;
    dsurf.rr = MatrixXf(4, 3);
    dsurf.rr << -1, -1, -1, 1, 1, 1, 0, 0, 0, 0.5f, 0.5f, 0.5f;
    dsurf.decide_surface_extent("test");
}

void TestMneLibrary::displaySurf_setupCurvatureColors()
{
    MNEMshDisplaySurface surf;
    surf.np = 10;
    surf.curv = VectorXf::LinSpaced(10, -1.0f, 1.0f);

    // White/inflated/sphere show the curvature sign in two greys, other surfaces one grey
    surf.decide_curv_display("inflated");
    surf.setup_curvature_colors();
    QCOMPARE(surf.vertex_colors.size(), Eigen::Index(3 * 10));
    QVERIFY(surf.vertex_colors[0] != surf.vertex_colors[3 * 9]);
    QCOMPARE(surf.vertex_colors[0], surf.vertex_colors[3 * 1]);
    surf.decide_curv_display("pial");
    surf.setup_curvature_colors();
    QCOMPARE(surf.vertex_colors[0], surf.vertex_colors[3 * 9]);
}

void TestMneLibrary::displaySurf_alignFiducials_data()
{
    QTest::addColumn<int>("niter");
    QTest::addColumn<bool>("scaleHead");
    QTest::addColumn<double>("headScale");
    QTest::addColumn<double>("tiltDeg");
    QTest::addColumn<double>("tolMm");
    QTest::addColumn<int>("outliers");
    // The fiducials alone define the head frame exactly; ICP must keep it there. A digitization
    // tilted 3 degrees about the nasion is off by several mm until ICP pulls the points onto the
    // scalp; points may slide along it, so that row checks the distance to the surface instead.
    // Outliers are pushed 30 mm outward (16-30 mm from the scalp per scipy cKDTree on the
    // vertices) and must be discarded at a 10 mm limit before ICP.
    QTest::newRow("fiducials only") << 0 << false << 1.0 << 0.0 << 0.01 << 0;
    QTest::newRow("ICP from the exact start") << 10 << false << 1.0 << 0.0 << 0.3 << 0;
    QTest::newRow("ICP, tilted digitization") << 10 << false << 1.0 << 3.0 << 1.0 << 0;
    QTest::newRow("head 10% larger, scaled") << 0 << true << 1.1 << 0.0 << 2.0 << 0;
    QTest::newRow("ICP, outliers discarded") << 10 << false << 1.0 << 0.0 << 0.3 << 5;
}

void TestMneLibrary::displaySurf_alignFiducials()
{
    QFETCH(int, niter);
    QFETCH(bool, scaleHead);
    QFETCH(double, headScale);
    QFETCH(double, tiltDeg);
    QFETCH(double, tolMm);
    QFETCH(int, outliers);

    const QString dir = QCoreApplication::applicationDirPath() + "/../resources/general/hpiAlignment/";
    MNEMshDisplaySurfaceSet set;
    QCOMPARE(set.add_bem_surface((dir + "fsaverage-head.fif").toStdU16String(), FIFFV_BEM_SURF_ID_HEAD, "head", 1, 1), 0);
    MNEMshDisplaySurface* surf = set.surfs[0].get();
    const MatrixX3f mriRr = surf->rr;
    DigitizerData mriDig = read_digitizer_data((dir + "fsaverage-fiducials.fif").toStdString()).value();
    QCOMPARE(mriDig.points.size(), std::size_t{3});

    // mne-python get_ras_to_neuromag_trans(nasion, lpa, rpa) of the fsaverage fiducials.
    Matrix4f mriHead;
    mriHead << 0.999993682f, 0.003551874f, 0.000202048f, -0.001762732f,
        -0.003557634f, 0.998389125f, 0.056625858f, 0.031094351f,
        -0.000000595f, -0.056626219f, 0.998395443f, 0.039597249f,
        0.0f, 0.0f, 0.0f, 1.0f;
    const float s = static_cast<float>(headScale);
    Vector3f nasionHead = Vector3f::Zero();
    for (const DigPoint& fid : mriDig.points)
        if (fid.ident == FIFFV_POINT_NASION)
            nasionHead = s * (mriHead.topLeftCorner<3, 3>() * Map<const Vector3f>(fid.r) + mriHead.topRightCorner<3, 1>());
    const Matrix3f tilt = AngleAxisf(static_cast<float>(tiltDeg * std::numbers::pi / 180.0), Vector3f::UnitX()).toRotationMatrix();
    auto toHead = [&](const Vector3f& rMri) {
        const Vector3f h = s * (mriHead.topLeftCorner<3, 3>() * rMri + mriHead.topRightCorner<3, 1>());
        return Vector3f(tilt * (h - nasionHead) + nasionHead);
    };

    DigitizerData headDig;
    headDig.coord_frame = FIFFV_COORD_HEAD;
    for (const DigPoint& fid : mriDig.points) {
        DigPoint p = fid;
        Map<Vector3f>(p.r) = toHead(Map<const Vector3f>(fid.r));
        headDig.points.push_back(p);
    }
    for (int k = 0; k < surf->np; k += 20) {
        if (mriRr(k, 2) < 0.0f)
            continue;
        DigPoint p;
        p.kind = FIFFV_POINT_EXTRA;
        p.ident = k;
        Map<Vector3f>(p.r) = toHead(Vector3f(mriRr.row(k).transpose()));
        headDig.points.push_back(p);
    }
    for (int i = 0; i < outliers; ++i) {
        const Vector3f r = mriRr.row(350 * (i + 1)).transpose();
        DigPoint p;
        p.kind = FIFFV_POINT_EXTRA;
        p.ident = -1;
        Map<Vector3f>(p.r) = toHead(Vector3f(r + 0.03f * r.normalized()));
        headDig.points.push_back(p);
    }
    headDig.active.assign(headDig.points.size(), true);
    headDig.discard.assign(headDig.points.size(), false);
    headDig.head_mri_t = mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Matrix4f::Identity());

    Vector3f scales;
    QCOMPARE(surf->align_fiducials(headDig, mriDig, niter, scaleHead, outliers > 0 ? 0.01f : 0.0f, scales), 0);
    for (std::size_t k = 0; k < headDig.points.size(); ++k)
        QCOMPARE(static_cast<bool>(headDig.discard[k]), headDig.points[k].ident == -1);
    QVERIFY(headDig.head_mri_t_adj);
    QCOMPARE(headDig.nfids(), 3);
    if (scaleHead)
        QVERIFY2(std::abs(scales[0] - headScale) < 0.03, qPrintable(QString::number(scales[0])));

    if (tiltDeg > 0.0) {
        const double before = 1e3 * tiltDeg * std::numbers::pi / 180.0 * 0.1;
        const double surfRmsMm = 1e3 * surf->rms_digitizer_distance(headDig);
        QVERIFY2(surfRmsMm < tolMm, qPrintable(QString("surface rms %1 mm (tilt displaces ~%2 mm)").arg(surfRmsMm).arg(before)));
        return;
    }
    // Scalp points must land back on their MRI vertices (align_fiducials scales the surface in place).
    double sum2 = 0.0;
    const int nScalp = static_cast<int>(headDig.points.size()) - 3 - outliers;
    for (int k = 3; k < 3 + nScalp; ++k) {
        Vector3f r = Map<const Vector3f>(headDig.points[k].r);
        mne::Transform::apply_trans(r.data(), *headDig.head_mri_t_adj, FIFFV_MOVE);
        sum2 += (r - surf->rr.row(headDig.points[k].ident).transpose()).squaredNorm();
    }
    const double rmsMm = 1e3 * std::sqrt(sum2 / nScalp);
    QVERIFY2(rmsMm < tolMm, qPrintable(QString("rms %1 mm").arg(rmsMm)));
}

//=============================================================================================================

void TestMneLibrary::displaySurf_alignment()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(surf != nullptr);

    auto dispSurf = std::make_unique<MNEMshDisplaySurface>();
    static_cast<MNESurfaceOrVolume&>(*dispSurf) = std::move(static_cast<MNESurfaceOrVolume&>(*surf));
    QVERIFY(dispSurf->np > 0);

    DigitizerData headDig;
    headDig.coord_frame = FIFFV_COORD_HEAD;

    float cardinals[3][3] = {{-0.07f, 0, 0}, {0, 0.08f, 0}, {0.07f, 0, 0}};
    int cardIdents[3] = {FIFFV_POINT_LPA, FIFFV_POINT_NASION, FIFFV_POINT_RPA};
    for (int i = 0; i < 3; i++) {
        DigPoint pt;
        pt.kind = FIFFV_POINT_CARDINAL;
        pt.ident = cardIdents[i];
        pt.r[0] = cardinals[i][0];
        pt.r[1] = cardinals[i][1];
        pt.r[2] = cardinals[i][2];
        headDig.points.push_back(pt);
        headDig.active.push_back(true);
        headDig.discard.push_back(false);
    }
    for (int i = 0; i < 10; i++) {
        DigPoint pt;
        pt.kind = FIFFV_POINT_EXTRA;
        pt.ident = i;
        float theta = (float)i / 10 * 2.0f * (float)std::numbers::pi;
        pt.r[0] = 0.08f * cosf(theta);
        pt.r[1] = 0.08f * sinf(theta);
        pt.r[2] = 0.06f;
        headDig.points.push_back(pt);
        headDig.active.push_back(true);
        headDig.discard.push_back(false);
    }
    headDig.head_mri_t = mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Matrix4f::Identity());
    const auto npoint = static_cast<Index>(headDig.points.size());
    headDig.dist = VectorXf::Zero(npoint);
    headDig.closest = VectorXi::Constant(npoint, -1);
    headDig.closest_point.setZero(npoint, 3);
    headDig.dist_valid = false;

    dispSurf->calculate_digitizer_distances(headDig, 1, 0);
    QVERIFY(headDig.dist_valid);
    dispSurf->discard_outlier_digitizer_points(headDig, 0.1f);
    float rms = dispSurf->rms_digitizer_distance(headDig);
    QVERIFY(rms >= 0.0f);
}

//=============================================================================================================
// MNEMshDisplaySurfaceSet
//=============================================================================================================

void TestMneLibrary::displaySurfSet_load()
{
    if (!hasData())
        QSKIP("No test data");
    QString subjectsDir = m_sDataPath + "/subjects";
    if (!QFile::exists(subjectsDir + "/sample/surf/lh.white"))
        QSKIP("No FreeSurfer surfaces");

    auto surfSet = MNEMshDisplaySurfaceSet::load("sample", "white", subjectsDir.toStdU16String());
    if (surfSet) {
        QVERIFY(surfSet->nsurf > 0);
    }
}

void TestMneLibrary::displaySurfSet_addBem()
{
    if (!hasData())
        QSKIP("No test data");
    MNEMshDisplaySurfaceSet surfSet;
    int result = surfSet.add_bem_surface(bemPath().toStdU16String(), FIFFV_BEM_SURF_ID_BRAIN,
                                         QString("innerskull").toStdString(), 1, 0);
    QCOMPARE(result, 0);
    QCOMPARE(surfSet.surfs.size(), static_cast<size_t>(1));
}

//=============================================================================================================
// MNEForwardSolution
//=============================================================================================================

void TestMneLibrary::forwardSolution_pickTypes()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    MNEForwardSolution fwdMeg = fwd.pick_types(true, false);
    QVERIFY(!fwdMeg.empty());
    MNEForwardSolution fwdEeg = fwd.pick_types(false, true);
    Q_UNUSED(fwdEeg);

    if (!fwd.isFixedOrient() && fwd.surf_ori) {
        MNEForwardSolution fwdCopy(fwd);
        fwdCopy.to_fixed_ori();
        QVERIFY(fwdCopy.isFixedOrient());
    }
}

void TestMneLibrary::forwardSolution_clusterInfo()
{
    MNEClusterInfo ci;
    ci.clusterLabelNames.push_back("V1");
    ci.clusterLabelIds.push_back(7);
    ci.centroidVertno.push_back(42);
    ci.centroidSource_rr.push_back(Vector3f(0.5f, 0.25f, 0.125f));
    ci.clusterVertnos.push_back(VectorXi::LinSpaced(2, 41, 42));
    MatrixX3f rr(2, 3);
    rr << 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f;
    ci.clusterSource_rr.push_back(rr);
    ci.clusterDistances.push_back(VectorXd::Zero(2));

    // The centroid line holds the centroid, and the centroid list lands next to the file.
    QTemporaryDir dir;
    QVERIFY(ci.write(dir.filePath("clusters.txt").toStdU16String()));
    QFile text(dir.filePath("clusters.txt"));
    QVERIFY(text.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString(text.readAll()).contains("Centroid rr : 0.5, 0.25, 0.125\n"));
    QFile centroids(dir.filePath("centroids_clusters.txt"));
    QVERIFY(centroids.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString(centroids.readAll()), QString("42, "));
}

void TestMneLibrary::forwardSolution_reduceForward()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    MatrixXd D;
    MNEForwardSolution reduced = fwd.reduce_forward_solution(100, D);
    QVERIFY(!reduced.empty());
}

void TestMneLibrary::forwardSolution_orientPrior()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    Covariance orient_prior = fwd.compute_orient_prior(0.2f);
    QVERIFY(orient_prior.data.rows() > 0);
}

void TestMneLibrary::forwardSolution_restrictGainMatrix()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(rawPath()))
        QSKIP("Raw file not found");

    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    MatrixXd G = MatrixXd::Ones(raw.info.nchan, 30);
    MNEForwardSolution::restrict_gain_matrix(G, raw.info);
    QVERIFY(G.rows() > 0);
    QVERIFY(G.cols() == 30);
}

void TestMneLibrary::forwardSolution_prepareForward()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()) || !QFile::exists(rawPath()) || !QFile::exists(covPath()))
        QSKIP("Required files not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    Covariance noise_cov = read_cov(covPath().toStdString()).value();

    Info fwdInfo;
    MatrixXd gain;
    Covariance outCov;
    MatrixXd whitener;
    qint32 numNonZero;

    fwd.prepare_forward(raw.info, noise_cov, false, fwdInfo, gain, outCov, whitener, numNonZero);
    QVERIFY(gain.rows() > 0 && gain.cols() > 0);
    QVERIFY(numNonZero > 0);
}

void TestMneLibrary::forwardSolution_toFixedOri()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    MNEForwardSolution fwdMeg = fwd.pick_types(true, false);
    QVERIFY(!fwdMeg.empty());
    int origCols = fwdMeg.sol.ncol;
    fwdMeg.to_fixed_ori();
    QVERIFY(fwdMeg.sol.ncol > 0 && fwdMeg.sol.ncol <= origCols);
}

void TestMneLibrary::forwardSolution_pickChannels()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    StringList include;
    if (fwd.sol.row_names.size() >= 10) {
        for (int i = 0; i < 10; i++)
            include.push_back(fwd.sol.row_names[i]);
    }
    if (include.size() > 0) {
        MNEForwardSolution fwdPicked = fwd.pick_channels(include);
        QVERIFY(!fwdPicked.empty());
    }
}

void TestMneLibrary::forwardSolution_computeDepthPrior()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()) || !QFile::exists(rawPath()))
        QSKIP("Required files not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    MNEForwardSolution fwdMeg = fwd.pick_types(true, false);
    if (fwdMeg.empty())
        QSKIP("No MEG forward");

    Eigen::MatrixXd Gain = fwdMeg.sol.data.cast<double>();
    Covariance depth_prior = MNEForwardSolution::compute_depth_prior(
        Gain, raw.info, fwdMeg.isFixedOrient(), 0.8, 10.0);
    QVERIFY(depth_prior.data.rows() > 0);
}

void TestMneLibrary::forwardSolution_pickRegions()
{
    if (!hasData())
        QSKIP("No test data");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY(!fwd.empty());

    MNEForwardSolution fwdMeg = fwd.pick_types(true, false);
    QVERIFY(!fwdMeg.empty());
    MNEForwardSolution fwdEeg = fwd.pick_types(false, true);
    QVERIFY(!fwdEeg.empty());
    MNEForwardSolution fwdBoth = fwd.pick_types(true, true);
    QVERIFY(!fwdBoth.empty());

    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    Covariance depthPrior = MNEForwardSolution::compute_depth_prior(
        fwd.sol.data, raw.info, (fwd.source_ori == FIFFV_MNE_FIXED_ORI));
    QVERIFY(depthPrior.data.rows() > 0);

    Covariance orientPrior = fwd.compute_orient_prior(0.2f);
    QVERIFY(orientPrior.data.rows() > 0);
}

//=============================================================================================================
// MNENamedMatrix
//=============================================================================================================

void TestMneLibrary::namedMatrix_lifecycle()
{
    MNENamedMatrix nm;
    QCOMPARE(nm.nrow(), 0);
    QCOMPARE(nm.ncol(), 0);

    MNENamedMatrix nm2;
    nm2.data = MatrixXf::Random(3, 4).eval();
    nm2.rowlist = {"r0", "r1", "r2"};
    nm2.collist = {"c0", "c1", "c2", "c3"};

    MNENamedMatrix nm3(nm2);
    QCOMPARE(nm3.nrow(), 3);
}

void TestMneLibrary::namedMatrix_readFromStream()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(fwdPath()))
        QSKIP("Forward file not found");

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    if (fwd.empty())
        QSKIP("Could not read forward solution");

    QVERIFY(fwd.sol.data.rows() > 0);
    QVERIFY(fwd.sol.nrow > 0);
    QVERIFY(fwd.sol.ncol > 0);
}

void TestMneLibrary::namedMatrix_methods()
{
    MNENamedMatrix m;
    QCOMPARE(m.nrow(), 0);

    StringList rows, cols;
    rows.push_back("r1");
    rows.push_back("r2");
    cols.push_back("c1");
    cols.push_back("c2");
    cols.push_back("c3");
    MatrixXf matData = MatrixXf::Identity(2, 3);

    auto m2 = MNENamedMatrix::build(rows, cols, matData);
    QVERIFY(m2 != nullptr);
    QCOMPARE(m2->nrow(), 2);

    MNENamedMatrix m3(*m2);
    QCOMPARE(m3.nrow(), 2);
}

//=============================================================================================================
// MNEEpochDataList
//=============================================================================================================

void TestMneLibrary::epochData_baselineCorrectionAndDrop()
{
    MNEEpochDataList list;
    for (int i = 0; i < 5; i++) {
        std::shared_ptr<MNEEpochData> epoch = std::make_shared<MNEEpochData>();
        epoch->epoch = MatrixXd::Random(3, 100) + MatrixXd::Constant(3, 100, 10.0);
        epoch->tmin = -0.1f;
        epoch->tmax = 0.3f;
        epoch->bReject = (i == 2);
        list.push_back(epoch);
    }

    QPair<float, float> baseline(-0.1f, 0.0f);
    list.applyBaselineCorrection(baseline);
    list.dropRejected();
    QCOMPARE(list.size(), 4);
}

void TestMneLibrary::epochData_pickChannels()
{
    MNEEpochDataList list;
    for (int i = 0; i < 3; i++) {
        std::shared_ptr<MNEEpochData> epoch = std::make_shared<MNEEpochData>();
        epoch->epoch = MatrixXd::Random(5, 50);
        list.push_back(epoch);
    }

    RowVectorXi sel(3);
    sel << 0, 2, 4;
    list.pick_channels(sel);
    QCOMPARE(list[0]->epoch.rows(), 3);
}

void TestMneLibrary::epochData_average()
{
    auto pInfo = std::make_shared<Info>();
    pInfo->sfreq = 1000.0;
    pInfo->nchan = 3;
    for (int i = 0; i < 3; i++) {
        ChannelInfo ch;
        ch.ch_name = (QString("CH%1").arg(i)).toStdString();
        ch.kind = FIFFV_MEG_CH;
        pInfo->chs.push_back(ch);
        pInfo->ch_names.push_back(ch.ch_name);
    }

    MNEEpochDataList list;
    for (int i = 0; i < 10; i++) {
        std::shared_ptr<MNEEpochData> epoch = std::make_shared<MNEEpochData>();
        epoch->epoch = MatrixXd::Ones(3, 100) * (i + 1);
        epoch->tmin = 0.0f;
        epoch->tmax = 0.099f;
        list.push_back(epoch);
    }

    Evoked avg = list.average(*pInfo, 0, 99);
    QCOMPARE(avg.data.rows(), 3);
    QCOMPARE(avg.data.cols(), 100);
}

void TestMneLibrary::epochData_readEpochs()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    MatrixXi events(5, 3);
    for (int i = 0; i < 5; i++) {
        events(i, 0) = raw.first_samp + 500 + i * 200;
        events(i, 1) = 0;
        events(i, 2) = 1;
    }

    std::map<std::string, double> reject;
    MNEEpochDataList epochList = MNEEpochDataList::readEpochs(raw, events, -0.1f, 0.3f, 1, reject);
    // mne.Epochs(tmin=-0.1, tmax=0.3, baseline=None, proj=False): 5 x 376 x 121, both ends rounded
    QCOMPARE(epochList.size(), 5);
    QCOMPARE(epochList[0]->epoch.cols(), 121);
    QVERIFY(std::abs(epochList[0]->epoch(0, 0) - -3.3350798663498733e-15) < 1e-6 * 3.3350798663498733e-15);
    QVERIFY(std::abs(epochList[4]->epoch(0, 120) - -4.747725008757484e-15) < 1e-6 * 4.747725008757484e-15);
    const Evoked evoked = epochList.average(raw.info, 0, 120);
    QVERIFY(std::abs(evoked.data.topRows(306).norm() - 6.181772649047045e-13) < 1e-6 * 6.181772649047045e-13);
    QCOMPARE(evoked.times.size(), 121);
    QCOMPARE(evoked.times[30], 0.0f);
    QVERIFY(std::abs(evoked.times[0] - -0.09989760657919393) < 1e-6);
}

//=============================================================================================================
// Volume source space
//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_create()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface2(bemPath().toStdU16String(), -1, 1);
    QVERIFY(surf != nullptr);

    auto vol = MNESourceSpace::make_volume_source_space(*surf, 0.020f, 0.0f, 0.005f);
    QVERIFY(vol != nullptr);
    QVERIFY(vol->np > 0);
}

//=============================================================================================================
// Misc small types
//=============================================================================================================

void TestMneLibrary::layout_read_data()
{
    QTest::addColumn<QString>("file");
    QTest::addColumn<int>("nport");
    QTest::addColumn<Eigen::AlignedBox2d>("extent");
    QTest::addColumn<QString>("channel");
    QTest::addColumn<Eigen::AlignedBox2d>("box");
    QTest::addColumn<int>("portno");

    // mne.channels.read_layout(file, scale=False): names, pos (x, y, w, h), box and ids
    QTest::newRow("Vectorview") << "Vectorview-all" << 306 << Eigen::AlignedBox2d(Eigen::Vector2d(-85.0, -83.0), Eigen::Vector2d(90.0, 75.0)) << "MEG 0113" << Eigen::AlignedBox2d(Eigen::Vector2d(-73.416206, 33.416687), Eigen::Vector2d(-67.416206, 38.416687)) << 113;
    QTest::newRow("CTF") << "CTF-275" << 275 << Eigen::AlignedBox2d(Eigen::Vector2d(-42.27, -39.99), Eigen::Vector2d(42.33, 31.8)) << "MLC11-2622" << Eigen::AlignedBox2d(Eigen::Vector2d(-4.09, 10.91), Eigen::Vector2d(-0.09, 13.91)) << 1;
}

void TestMneLibrary::layout_read()
{
    QFETCH(QString, file);
    QFETCH(int, nport);
    QFETCH(Eigen::AlignedBox2d, extent);
    QFETCH(QString, channel);
    QFETCH(Eigen::AlignedBox2d, box);
    QFETCH(int, portno);

    const auto layout = MNELayout::read((QCoreApplication::applicationDirPath() + "/../resources/general/2DLayouts/" + file + ".lout").toStdU16String());
    QVERIFY(layout);
    QCOMPARE(static_cast<int>(layout->ports.size()), nport);
    QVERIFY(layout->extent().isApprox(extent, 1e-6));
    const auto it = std::find_if(layout->ports.cbegin(), layout->ports.cend(), [&channel](const MNELayoutPort& p) { return p.label == channel.toStdString(); });
    QVERIFY(it != layout->ports.cend());
    QCOMPARE(it->portno, portno);
    QVERIFY((it->rect().min() - box.min()).lpNorm<1>() < 1e-4 && (it->rect().sizes() - box.sizes()).lpNorm<1>() < 1e-5);
    QCOMPARE(static_cast<int>(layout->channelPositions().size()), nport);
    QVERIFY((layout->channelPositions().at(channel.toStdString()) - box.min()).lpNorm<1>() < 1e-4);

    QVERIFY(!MNELayout::read("/nonexistent.lout"));
}

void TestMneLibrary::layout_matchAndConfine()
{
    // Two channels share port 2, port 3 is drawn inverted (negative height), comments and blank lines are skipped.
    QTemporaryDir dir;
    QFile file(dir.filePath("test.lout"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("# test layout\n0 100 0 50\n\n1 10 10 10 5 MEG 0113\n2 30 10 10 5 MEG 0112:MEG 0111\n3 60 30 10 -5 MLC11-2622\n");
    file.close();
    auto layout = MNELayout::read(file.fileName().toStdU16String());
    QVERIFY(layout);
    QCOMPARE(static_cast<int>(layout->ports.size()), 3);
    QVERIFY(layout->ports[2].invert);
    QVERIFY(layout->ports[2].rect().isApprox(Eigen::AlignedBox2d(Eigen::Vector2d(60, 30), Eigen::Vector2d(70, 35))));
    QCOMPARE(layout->ports[1].names, (mne::StringList{"meg0112", "meg0111"}));
    QCOMPARE(layout->channelPositions().at("MEG 0111"), Eigen::Vector2d(30, 10));

    // Names match in any spelling; a CTF suffix after the dash is ignored.
    QCOMPARE(layout->matchPorts("meg0111"), 1);
    QVERIFY(layout->ports[1].matched && !layout->ports[0].matched);
    QCOMPARE(layout->matchPorts("MLC11"), 1);
    QCOMPARE(layout->matchPorts("MEG 011"), 0);
    QCOMPARE(layout->matchPorts({"MEG 0113", "MEG 0111", "EEG 001", "MEG 0112"}), 3);
    QCOMPARE(layout->matches().rows(), 3);
    QCOMPARE(layout->matches().cols(), 4);
    QVERIFY(layout->matches()(0, 0) == 1 && layout->matches()(1, 1) == 1 && layout->matches()(1, 3) == 1 && layout->matches().col(2).sum() == 0);

    // The interior of a port, not its border, selects it.
    QCOMPARE(layout->portAt(Eigen::Vector2d(35, 12)), 1);
    QCOMPARE(layout->portAt(Eigen::Vector2d(30, 12)), -1);
    QCOMPARE(layout->portAt(Eigen::Vector2d(90, 45)), -1);

    // Zoom to the ports inside the area plus 1 % of the width; hidden ports no longer match.
    QCOMPARE(layout->confine(Eigen::AlignedBox2d(Eigen::Vector2d(0, 0), Eigen::Vector2d(45, 20))), 2);
    QVERIFY(layout->visibleArea().isApprox(Eigen::AlignedBox2d(Eigen::Vector2d(9.7, 9.7), Eigen::Vector2d(40.3, 15.3)), 1e-12));
    QVERIFY(!layout->isVisible(layout->ports[2]));
    QCOMPARE(layout->matchPorts("MLC11"), 0);
    QCOMPARE(layout->confine(Eigen::AlignedBox2d(Eigen::Vector2d(80, 40), Eigen::Vector2d(85, 45))), 0);
    QVERIFY(std::abs(layout->visibleArea().min().x() - 9.7) < 1e-9);
    layout->resetConfine();
    QVERIFY(layout->visibleArea().isApprox(layout->extent()));
    QCOMPARE(layout->matchPorts("MLC11"), 1);
}

//=============================================================================================================

void TestMneLibrary::eventList_text()
{
    // MNE-C text event files: the current format starts with a line of zero trigger values that
    // gives the first sample of the data; old files have none and use an extra offset instead.
    QTemporaryDir dir;
    QFile current(dir.filePath("current.eve"));
    QVERIFY(current.open(QIODevice::WriteOnly | QIODevice::Text));
    current.write("# events\n 1000   3.330 0 0\n 1300   4.329 0 1   left ear\n 1310   4.363 1 0\n   -1   5.000 0 2\n"
                  "1600 5.33 0 4\tright  ear \r\n 1700 x 0 8\n 1800 6.0 0 8\n");
    current.close();
    const auto list = MNEEventList::read_text(current.fileName().toStdU16String(), 1000, 0, 300.0f);
    QVERIFY(list);
    QCOMPARE(list->nevent(), 4); // reading stops at the line that is not an event, like MNE-C
    QCOMPARE(list->events[0], (MNEEvent{300, 0, 1, false, false, "left ear"}));
    QCOMPARE(list->events[1].sample, 310);
    QVERIFY(list->events[1].comment.empty());
    QCOMPARE(list->events[2].sample, 500); // from the time: 5 s * 300 Hz - 1000
    QCOMPARE(list->events[3], (MNEEvent{600, 0, 4, false, false, "right  ear"}));

    QFile old(dir.filePath("old.eve"));
    QVERIFY(old.open(QIODevice::WriteOnly | QIODevice::Text));
    old.write(" 300 1.0 0 1\n 400 1.3 0 2\n");
    old.close();
    const auto oldList = MNEEventList::read_text(old.fileName().toStdU16String(), 1000, 950, 300.0f);
    QVERIFY(oldList);
    QCOMPARE(oldList->to_matrix(), (Eigen::MatrixXi(2, 3) << 250, 0, 1, 350, 0, 2).finished());

    QVERIFY(!MNEEventList::read_text(dir.filePath("missing.eve").toStdU16String(), 0, 0, 300.0f));
}

void TestMneLibrary::eventList_fifRoundTrip()
{
    // Comments are written as Latin-1 bytes like MNE-C; events without a comment get an empty entry.
    QTemporaryDir dir;
    MNEEventList list = MNEEventList::from_matrix((Eigen::MatrixXi(4, 3) << 14385, 0, 1, 13988, 0, 2, 14172, 0, 3, 14180, 3, 0).finished());
    list.events[0].comment = "first left";
    list.events[2].comment = "réponse";
    QVERIFY(list.write_fif(dir.filePath("t-eve.fif").toStdU16String(), 12900));

    const auto back = MNEEventList::read_fif(dir.filePath("t-eve.fif").toStdU16String(), 12900);
    QVERIFY(back);
    QCOMPARE(back->events, list.events);

    // Events reads the same block, without comments and without the offset.
    const Events plain = read_events_fif(dir.filePath("t-eve.fif").toStdString()).value();
    QCOMPARE(plain.events.col(0), (list.to_matrix().col(0).array() + 12900).matrix());

    MNEEventList sorted = *back;
    sorted.sort();
    QCOMPARE(sorted.events[0].sample, 13988);
    QCOMPARE(sorted.events[3].comment, QString("first left"));
    QCOMPARE(sorted.select_onsets(3).nevent(), 1);
    QCOMPARE(sorted.select_onsets().nevent(), 3);
    QCOMPARE(sorted.max_onset(), 3u);
    sorted.append(*back);
    QCOMPARE(sorted.nevent(), 8);

    QVERIFY(!MNEEventList::read_fif(dir.filePath("missing.fif").toStdU16String()));
}

//=============================================================================================================

void TestMneLibrary::misc_hemisphere()
{
    MNEHemisphere hemi;
    QCOMPARE(hemi.np, -1);
    hemi.np = 5;
    hemi.rr = MatrixX3f::Random(5, 3);
    hemi.nn = MatrixX3f::Zero(5, 3);
    hemi.nn.col(2).setOnes();
    hemi.inuse = VectorXi::Ones(5);
    hemi.nuse = 5;
}

void TestMneLibrary::misc_volGeom()
{
    MNEVolGeom vg;
    QVERIFY(vg.valid == 0);
}

void TestMneLibrary::misc_mshPicked()
{
    // Construct over 0xFF bytes so a member the constructor skips cannot read as zero by chance.
    alignas(MNEMshPicked) std::byte storage[sizeof(MNEMshPicked)];
    std::memset(storage, 0xFF, sizeof storage);
    const auto* p = new (storage) MNEMshPicked;
    QCOMPARE(p->vert, 0);
    QVERIFY(!p->sparse);
    p->~MNEMshPicked();
}

void TestMneLibrary::misc_mshLight()
{
    alignas(MNEMshLight) std::byte storage[sizeof(MNEMshLight)];
    std::memset(storage, 0xFF, sizeof storage);
    const auto* light = new (storage) MNEMshLight;
    QVERIFY(!light->state);
    for (int k = 0; k < 3; ++k) {
        QCOMPARE(light->pos[k], 0.0f);
        QCOMPARE(light->diff[k], 0.0f);
    }
    light->~MNEMshLight();

    const MNEMshLight on(true, 0.6f, -1.0f, -1.0f, 0.6f, 0.5f, 0.4f);
    QVERIFY(on.state);
    QCOMPARE(on.pos[1], -1.0f);
    QCOMPARE(on.diff[2], 0.4f);
    const MNEMshLight copy(on);
    QCOMPARE(copy.pos[0], 0.6f);
    QCOMPARE(copy.diff[1], 0.5f);
}

void TestMneLibrary::misc_colorScaleDef()
{
    alignas(MNEMshColorScaleDef) std::byte storage[sizeof(MNEMshColorScaleDef)];
    std::memset(storage, 0xFF, sizeof storage);
    const auto* c = new (storage) MNEMshColorScaleDef;
    QCOMPARE(c->type, 0);
    QCOMPARE(c->mult, 0.0f);
    QCOMPARE(c->fthresh, 0.0f);
    QCOMPARE(c->fmid, 0.0f);
    QCOMPARE(c->fslope, 0.0f);
    QCOMPARE(c->tc_mult, 0.0f);
    QVERIFY(!c->relative);
    c->~MNEMshColorScaleDef();
}

void TestMneLibrary::misc_ctfCompData()
{
    MNECTFCompData comp;
    QCOMPARE(comp.kind, -1);
    QCOMPARE(comp.calibrated, 0);
}

void TestMneLibrary::misc_epochDataList()
{
    MNEEpochDataList list;
    QVERIFY(list.empty());

    std::shared_ptr<MNEEpochData> epoch = std::make_shared<MNEEpochData>();
    epoch->epoch = MatrixXd::Random(5, 100);
    epoch->tmin = 0.0f;
    epoch->tmax = 0.1f;
    list.push_back(epoch);
    QCOMPARE(list.size(), 1);
}

void TestMneLibrary::misc_bemRead()
{
    if (!hasData())
        QSKIP("No test data");
    MNEBem bem(bemPath().toStdU16String());
    QVERIFY(bem.size() > 0);
    QVERIFY(bem[0].np > 0);
    QVERIFY(bem[0].ntri > 0);
    QVERIFY(bem[0].rr.rows() > 0);
    QVERIFY(bem[0].itris.rows() > 0);
}

//=============================================================================================================
// MNESurface / BEM exercises (from boost)
//=============================================================================================================

void TestMneLibrary::bemSurface_readSingleLayer()
{
    if (!hasData())
        QSKIP("No test data");
    float sigma = 0.0f;
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true, sigma);
    QVERIFY(surf != nullptr);
    QVERIFY(surf->np > 0);
    QVERIFY(surf->ntri > 0);
    QVERIFY(surf->rr.rows() == surf->np);
    QVERIFY(surf->itris.rows() == surf->ntri);
    Log::debug("Single-layer BEM: {} verts, {} tris, sigma= {}", surf->np, surf->ntri, sigma);
}

void TestMneLibrary::bemSurface_readThreeLayer()
{
    if (!hasData())
        QSKIP("No test data");
    QString bem3File = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!QFile::exists(bem3File)) {
        QSKIP("Three-layer BEM file not available");
    }
    float sigma = 0.0f;
    auto surf = MNESurface::read_bem_surface(bem3File.toStdU16String(), 1, true, sigma);
    QVERIFY(surf != nullptr);
    QVERIFY(surf->np > 0);
    Log::debug("Three-layer BEM brain: {} verts", surf->np);
}

void TestMneLibrary::bemSurface_sumSolids()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr);
    Vector3f inside(surf->cm[0], surf->cm[1], surf->cm[2]);
    double total = surf->sum_solids(inside);
    Log::debug("Sum of solid angles from CM: {}", total);
    QVERIFY(std::abs(std::abs(total) - 4.0 * std::numbers::pi) < 1.0);
}

void TestMneLibrary::bemSurface_triangleCoords()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr && surf->ntri > 0);
    int v0 = surf->itris(0, 0);
    Vector3f r(surf->rr(v0, 0), surf->rr(v0, 1), surf->rr(v0, 2));
    float x, y, z;
    surf->triangle_coords(r, 0, x, y, z);
    QVERIFY(std::isfinite(x) && std::isfinite(y) && std::isfinite(z));
}

void TestMneLibrary::bemSurface_nearestTrianglePoint()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr);
    int v0 = surf->itris(0, 0);
    Vector3f r(surf->rr(v0, 0) + 0.001f, surf->rr(v0, 1), surf->rr(v0, 2));
    float x, y, z;
    int result = surf->nearest_triangle_point(r, 0, x, y, z);
    QVERIFY(result >= 0);
    QVERIFY(std::isfinite(x));
}

void TestMneLibrary::bemSurface_projectToTriangle()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr);
    Vector3f projected = surf->project_to_triangle(0, 0.3f, 0.3f);
    QVERIFY(std::isfinite(projected(0)));
}

void TestMneLibrary::bemSurface_projectToSurface()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr);
    Vector3f r(surf->cm[0] + 0.01f, surf->cm[1], surf->cm[2]);
    float dist = 0.0f;
    int tri = surf->project_to_surface(nullptr, r, dist);
    QVERIFY(tri >= 0);
    QVERIFY(dist > 0.0f);
}

void TestMneLibrary::bemSurface_geometryInfo()
{
    if (!hasData())
        QSKIP("No test data");
    auto surf = MNESurface::read_bem_surface(bemPath().toStdU16String(), -1, true);
    QVERIFY(surf != nullptr);
    QVERIFY(surf->ntri > 0 && surf->np > 0);
    QVERIFY(surf->tris.size() == static_cast<size_t>(surf->ntri));
    QVERIFY(surf->tris[0].area > 0.0f);
    QVERIFY(surf->tris[0].nn.norm() > 0.0f);
}

//=============================================================================================================
// MNEForwardSolution extras (from boost)
//=============================================================================================================

void TestMneLibrary::forwardSolution_tripletSelection()
{
    if (!hasData())
        QSKIP("No test data");
    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY(!fwd.empty());
    VectorXi sel(10);
    for (int i = 0; i < 10; ++i)
        sel(i) = i;
    VectorXi tripSel = fwd.tripletSelection(sel);
    QCOMPARE(tripSel.size(), 30);
    QCOMPARE(tripSel(0), 0);
    QCOMPARE(tripSel(3), 3);
}

void TestMneLibrary::forwardSolution_readVerify()
{
    if (!hasData())
        QSKIP("No test data");
    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY(!fwd.empty());
    QVERIFY(fwd.sol.nrow > 0);
    QVERIFY(fwd.sol.ncol > 0);
    QVERIFY(fwd.nsource > 0);
    QVERIFY(fwd.src.size() > 0);
    int totalVerts = 0;
    for (int i = 0; i < fwd.src.size(); ++i)
        totalVerts += fwd.src[i].nuse;
    Log::debug("Fwd: {} chs, {} src, {} verts", fwd.sol.nrow, fwd.nsource, totalVerts);
}

//=============================================================================================================
// MNEInverseOperator extras (from boost)
//=============================================================================================================

void TestMneLibrary::inverseOp_makeSmallChannelSet()
{
    // Read forward solution
    QString mneBase = QDir::homePath() + "/mne_data/MNE-sample-data/MEG/sample/";
    QString fwdPath = mneBase + "sample_audvis-meg-eeg-oct-6-fwd.fif";
    QString covPath = mneBase + "sample_audvis-cov.fif";
    QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

    if (!QFile::exists(fwdPath) || !QFile::exists(covPath) || !QFile::exists(rawPath))
        QSKIP("Required MNE sample data files not found");

    // Read raw info
    Raw raw = read_raw_fif(rawPath.toStdString()).value();
    Info info = raw.info;

    // Read forward solution
    const MNEForwardSolution fwd(fwdPath.toStdU16String());
    QVERIFY(!fwd.empty());

    // Read noise covariance
    Covariance noiseCov = read_cov(covPath.toStdString()).value();

    // Make inverse operator
    MNEInverseOperator inv = MNEInverseOperator::make_inverse_operator(info, fwd, noiseCov, 0.2f, 0.8f);
    QVERIFY(inv.eigen_fields.data.rows() > 0);
}

void TestMneLibrary::inverseOp_writeReadRoundTrip()
{
    // Read an existing inverse op and write/read it
    QString invPath = QDir::homePath() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!QFile::exists(invPath))
        QSKIP("Inverse operator file not found");

    const MNEInverseOperator inv(invPath.toStdU16String());
    QVERIFY(inv.eigen_fields.data.rows() > 0);

    QTemporaryDir dir;
    const std::filesystem::path path = dir.filePath("round-trip-inv.fif").toStdU16String();
    QVERIFY(inv.write(path));
    const MNEInverseOperator inv2(path);
    QCOMPARE(inv2.eigen_fields.data.rows(), inv.eigen_fields.data.rows());
    QCOMPARE(inv2.source_cov.data.rows(), inv.source_cov.data.rows());
}

void TestMneLibrary::inverseOp_checkChNames()
{
    QString invPath = QDir::homePath() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!QFile::exists(invPath))
        QSKIP("Inverse operator file not found");

    const MNEInverseOperator inv(invPath.toStdU16String());

    // Inverse operator should have channel names
    QVERIFY(inv.eigen_fields.data.rows() > 0);
    QVERIFY(inv.noise_cov.names.size() > 0);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneLibrary)

#include "test_mne_library.moc"

#include <vector>
