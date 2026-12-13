// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_mne_library.cpp — Comprehensive tests for the MNE library
//
// Covers: SourceSpace, SourceSpaces, SourceEstimate, BEMSurfaceSet,
//         InverseOperator, SurfaceOrVolume,
//         Forward,
//         SourceSpaceHemisphere, Epochs, misc types
//=============================================================================================================

#include "../common/mne_test.h"
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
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

#include <mne/fwd/source_space/source_patch.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/inv/minimum_norm/snr_estimate.h>
#include <mne/core/events.h>
#include <mne/channels/layout.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/surface/surface_or_volume.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/surface/mesh_triangle.h>
#include <mne/core/epochs.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/forward_cluster_info.h>

#include <mne/fwd/bem/conductor_model.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <format>
#include <string>
#include <filesystem>
#include <utility>
#include <map>
#include <cstdint>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestMneLibrary
{
private:
    std::string m_sDataPath;
    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

    std::string bemPath() const
    {
        return m_sDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
    }
    std::string rawPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    std::string avePath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    std::string covPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }
    std::string fwdPath() const
    {
        return m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }
    std::string srcPath() const
    {
        return m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
    }
    std::string transPath() const
    {
        return m_sDataPath + "/MEG/sample/all-trans.fif";
    }

    bool readSourceSpaces(const std::string& path, SourceSpaces& out)
    {
        auto read = SourceSpaces::read(path, false);
        if (read) {
            out = std::move(*read);
        }
        return read.has_value();
    }

public:
    void initTestCase();
    void cleanupTestCase();

    // ── SourceSpace ──
    void sourceSpace_createAndBasicOps();
    void sourceSpace_readFromFile();
    void sourceSpace_cloneAndMethods();
    void sourceSpace_transform();
    void sourceSpace_rearrange();
    void sourceSpace_addPatchStats();

    // ── SourceSpaces ──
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

    // ── SourceEstimate ──
    void sourceEstimate_fullLifecycle();
    void sourceEstimate_writeReadBuffer();
    void sourceEstimate_writeRefusesMismatchedVertices();
    void sourceEstimate_writeReadFile();

    // ── BEMSurfaceSet ──
    void bem_constructAndOperators();
    void writersRefuseUnwritablePath();
    void bem_readFromFile();
    void bem_transformOps();

    // ── InverseOperator ──
    void inverseOp_readFromFile();
    void inverseOp_basicGetters();
    void inverseOp_readFullFile();

    // ── SurfaceOrVolume ──
    void surfOrVol_solidAngle();
    void surfOrVol_computeCm();
    void surfOrVol_nearestData();
    void surfOrVol_addUniformCurv();
    void surfOrVol_realBemMethods();


    // ── Forward ──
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

    // ── NamedMatrix ──
    void namedMatrix_readFromStream();

    // ── Epochs ──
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

    // ── Misc small types ──
    void misc_hemisphere();
    void misc_epochDataList();
    void misc_bemRead();

    // ── Surface/BEM exercises (from boost) ──
    void bemSurface_readSingleLayer();
    void bemSurface_readThreeLayer();
    void bemSurface_sumSolids();
    void bemSurface_triangleCoords();
    void bemSurface_nearestTrianglePoint();
    void bemSurface_projectToTriangle();
    void bemSurface_projectToSurface();
    void bemSurface_geometryInfo();

    // ── Forward extras (from boost) ──
    void forwardSolution_tripletSelection();
    void forwardSolution_readVerify();

    // ── InverseOperator extras (from boost) ──
    void inverseOp_makeSmallChannelSet();
    void inverseOp_writeReadRoundTrip();
    void inverseOp_checkChNames();
};

//=============================================================================================================

void TestMneLibrary::initTestCase()
{
    std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif")))
        m_sDataPath = base;
}

void TestMneLibrary::cleanupTestCase()
{
}

//=============================================================================================================
// SourceSpace
//=============================================================================================================

void TestMneLibrary::sourceSpace_createAndBasicOps()
{
    SourceSpace ss0;
    MNE_COMPARE(ss0.np, 0);

    auto ss1 = SourceSpace::create_source_space(100);
    MNE_VERIFY(ss1 != nullptr);
    MNE_COMPARE(ss1->np, 100);

    ss1->enable_all_sources();
    MNE_COMPARE(ss1->nuse, ss1->np);

    int hemi = ss1->is_left_hemi();
    static_cast<void>(hemi);
    std::int32_t hemiResult = ss1->find_source_space_hemi();
    static_cast<void>(hemiResult);

    VectorXi newInuse = VectorXi::Zero(100);
    newInuse.head(50).setOnes();
    ss1->update_inuse(newInuse);
    MNE_COMPARE(ss1->nuse, 50);
}

void TestMneLibrary::sourceSpace_readFromFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string path = m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(path)))
        MNE_SKIP("Source space file not found");

    std::vector<std::unique_ptr<SourceSpace>> spaces;
    int res = SourceSpace::read_source_spaces(path, spaces);
    static_cast<void>(res);
    MNE_VERIFY(spaces.size() >= 1);

    for (auto& sp : spaces) {
        MNE_VERIFY(sp->np > 0);
        MNE_VERIFY(sp->nuse > 0);
        std::int32_t hemi = sp->find_source_space_hemi();
        static_cast<void>(hemi);
    }
}

void TestMneLibrary::sourceSpace_cloneAndMethods()
{
    auto ss = SourceSpace::create_source_space(50);
    MNE_VERIFY(ss != nullptr);

    ss->rr = Eigen::MatrixXf::Random(50, 3).eval();
    ss->nn = Eigen::MatrixXf::Zero(50, 3);
    ss->nn.col(2).setOnes();

    auto cloned = ss->clone();
    MNE_VERIFY(cloned != nullptr);
    MNE_COMPARE(cloned->np, 50);

    ss->compute_surface_cm();
    ss->add_uniform_curv();

    VectorXi nearIdx = VectorXi::LinSpaced(50, 0, 49);
    VectorXd nearDist = VectorXd::Ones(50) * 0.01;
    ss->setNearestData(nearIdx, nearDist);
    MNE_COMPARE(ss->nearestVertIdx().size(), 50);
    MNE_COMPARE(ss->nearestDistVec().size(), 50);
}

void TestMneLibrary::sourceSpace_transform()
{
    if (!hasData())
        MNE_SKIP("No test data");
    SourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        MNE_SKIP("Could not read source spaces");

    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();
    t.invtrans = Matrix4f::Identity();

    int oldNp = srcSpaces[0].np;
    srcSpaces[0].transform_source_space(t);
    MNE_COMPARE(srcSpaces[0].np, oldNp);
}

void TestMneLibrary::sourceSpace_rearrange()
{
    if (!hasData())
        MNE_SKIP("No test data");
    SourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        MNE_SKIP("Could not read source spaces");

    srcSpaces[0].rearrange_source_space();
    MNE_VERIFY(srcSpaces[0].np > 0);
}

void TestMneLibrary::sourceSpace_addPatchStats()
{
    if (!hasData())
        MNE_SKIP("No test data");
    SourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        MNE_SKIP("Could not read source spaces");

    int result = srcSpaces[0].add_patch_stats();
    static_cast<void>(result);
}

//=============================================================================================================
// SourceSpaces
//=============================================================================================================

void TestMneLibrary::sourceSpaces_getVertno()
{
    if (!hasData())
        MNE_SKIP("No test data");
    SourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        MNE_SKIP("Could not read source spaces");

    std::vector<std::vector<VertexIndex>> vertno = srcSpaces.get_vertno();
    MNE_COMPARE(vertno.size(), srcSpaces.size());
    for (int i = 0; i < std::ssize(vertno); i++)
        MNE_VERIFY(vertno[i].size() > 0);
}

void TestMneLibrary::sourceSpaces_clearAndAccess()
{
    if (!hasData())
        MNE_SKIP("No test data");
    SourceSpaces srcSpaces;
    if (!readSourceSpaces(srcPath(), srcSpaces))
        MNE_SKIP("Could not read source spaces");

    SourceSpace& lh = srcSpaces[0];
    MNE_VERIFY(lh.np > 0);
    SourceSpace& lhByName = srcSpaces["lh"];
    static_cast<void>(lhByName);
    SourceSpace& rhByName = srcSpaces["rh"];
    static_cast<void>(rhByName);

    SourceSpaceHemisphere* hemi0 = srcSpaces.hemisphereAt(0);
    MNE_VERIFY(hemi0 != nullptr);
    SourceSpaceHemisphere* hemiNull = srcSpaces.hemisphereAt(99);
    MNE_VERIFY(hemiNull == nullptr);

    SourceSpaces copy(srcSpaces);
    copy.clear();
    MNE_COMPARE(copy.size(), 0);
}

void TestMneLibrary::sourceSpaces_readWithGeometry()
{
    if (!hasData())
        MNE_SKIP("No test data");

    const SourceSpaces srcSpaces(srcPath());
    MNE_VERIFY(srcSpaces.size() >= 2);
    MNE_VERIFY(srcSpaces[0].np > 0);
    MNE_VERIFY(srcSpaces[0].nuse > 0);
}

void TestMneLibrary::sourceSpaces_filterAndTransform()
{
    if (!hasData())
        MNE_SKIP("No test data");

    const SourceSpaces srcSpaces(srcPath());

    std::vector<std::vector<VertexIndex>> vertno = srcSpaces.get_vertno();
    MNE_VERIFY(vertno.size() >= 2);
    MNE_VERIFY(vertno[0].size() > 0);

    MNE_VERIFY(!srcSpaces.empty());
}

void TestMneLibrary::sourceSpaces_readAddGeom()
{
    if (!hasData())
        MNE_SKIP("No test data");

    SourceSpaces srcSpaces(srcPath());
    MNE_VERIFY(srcSpaces.size() >= 2);

    SourceSpace& lh = srcSpaces[0];
    MNE_VERIFY(lh.np > 0);
    MNE_VERIFY(lh.nuse > 0);

    SourceSpaceHemisphere* hemi0 = srcSpaces.hemisphereAt(0);
    MNE_VERIFY(hemi0 != nullptr);

    std::vector<std::vector<VertexIndex>> vertno = srcSpaces.get_vertno();
    MNE_VERIFY(vertno.size() >= 2);
    MNE_VERIFY(lh.neighbor_vert.size() > 0 || lh.np > 0);
}

//=============================================================================================================

void TestMneLibrary::sourceSpaces_geometryMatchesDirectComputation()
{
    if (!hasData())
        MNE_SKIP("No test data");

    SourceSpaces srcSpaces(srcPath());
    const SourceSpaceHemisphere* hemi = srcSpaces.hemisphereAt(0);
    MNE_VERIFY(hemi != nullptr && hemi->ntri > 0);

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
        MNE_COMPARE(hemi->tri_area(i), static_cast<double>(size / 2.0f));
        MNE_VERIFY(hemi->tri_cent.row(i) == cent.transpose());
        MNE_VERIFY(hemi->tri_nn.row(i) == (nn / size).transpose());
    }
    std::vector<std::vector<int>> tris(static_cast<std::size_t>(hemi->np));
    for (int t = 0; t < hemi->ntri; ++t)
        for (int c = 0; c < 3; ++c)
            tris[static_cast<std::size_t>(hemi->itris(t, c))].push_back(t);
    MNE_COMPARE(hemi->neighbor_tri.size(), tris.size());
    for (int v = 0; v < hemi->np; ++v) {
        const auto vertex = static_cast<std::size_t>(v);
        MNE_VERIFY(std::vector<int>(hemi->neighbor_tri[vertex].begin(), hemi->neighbor_tri[vertex].end()) == tris[vertex]);
        std::vector<int> verts;
        for (const int t : tris[vertex])
            for (int c = 0; c < 3; ++c)
                if (const int w = hemi->itris(t, c); w != v && std::ranges::find(verts, w) == verts.end())
                    verts.push_back(w);
        MNE_VERIFY(std::vector<int>(hemi->neighbor_vert[vertex].begin(), hemi->neighbor_vert[vertex].end()) == verts);
    }
}

//=============================================================================================================

void TestMneLibrary::hemisphere_volumeWithoutTrianglesGetsGeometry()
{
    // A volume source space has points but no triangles; completing it read past the empty triangle neighbours
    SourceSpaceHemisphere volume;
    volume.np = 5;
    volume.ntri = 0;
    volume.nuse_tri = 0;
    volume.rr = SurfaceOrVolume::PointsT::Random(5, 3);
    volume.itris = SurfaceOrVolume::TrianglesT(0, 3);
    MNE_VERIFY(volume.complete_source_space_info());
    MNE_COMPARE(volume.neighbor_tri.size(), std::size_t(5));
    MNE_COMPARE(volume.neighbor_vert.size(), std::size_t(5));
    for (int v = 0; v < 5; ++v) {
        MNE_COMPARE(volume.neighbor_tri[static_cast<std::size_t>(v)].size(), Eigen::Index(0));
        MNE_COMPARE(volume.neighbor_vert[static_cast<std::size_t>(v)].size(), Eigen::Index(0));
    }
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_fromSurfaceWithoutTriangleData()
{
    if (!hasData())
        MNE_SKIP("No test data");

    // A surface assembled from vertices and triangle indices only, as mne_volume_source_space builds it
    auto bem = MeshSurface::read_bem_surface2(bemPath(), -1, 1);
    MNE_VERIFY(bem != nullptr);
    MeshSurface surf;
    surf.np = bem->np;
    surf.ntri = bem->ntri;
    surf.rr = bem->rr;
    surf.nn = bem->nn;
    surf.itris = bem->itris;
    surf.id = bem->id;
    surf.coord_frame = bem->coord_frame;
    MNE_VERIFY(surf.tris.empty());

    const auto space = SourceSpace::make_volume_source_space(surf, 0.02f, 0.0f, 0.005f);
    MNE_VERIFY(space != nullptr);
    MNE_VERIFY(space->nuse > 0);
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_readKeepsItsType()
{
    if (!hasData())
        MNE_SKIP("No test data");

    auto bem = MeshSurface::read_bem_surface2(bemPath(), -1, 1);
    MNE_VERIFY(bem != nullptr);
    const auto space = SourceSpace::make_volume_source_space(*bem, 0.02f, 0.0f, 0.005f);
    MNE_VERIFY(space != nullptr);
    MNE_COMPARE(space->type, FIFFV_MNE_SPACE_VOLUME);

    mne::TemporaryDirectory dir;
    const std::string path = mne::utf8_from_path(dir.file_path("volume-src.fif"));
    {
        auto stream = FIFFStream::start_file(path);
        MNE_VERIFY(stream != nullptr);
        stream->start_block(FIFFB_MNE);
        MNE_VERIFY(space->writeToStream(*stream, false) != FIFF_FAIL);
        stream->end_block(FIFFB_MNE);
        stream->end_file();
    }
    auto read = SourceSpaces::read(path);
    MNE_VERIFY(read.has_value());
    MNE_COMPARE((*read)[0].type, FIFFV_MNE_SPACE_VOLUME);
}

//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_writesItsParentMriBlock()
{
    if (!hasData())
        MNE_SKIP("No test data");

    // MNE-Python reads a volume source space only with a parent-MRI block holding the voxel and RAS transforms,
    // also when the space was made from a surface alone
    auto bem = MeshSurface::read_bem_surface2(bemPath(), -1, 1);
    MNE_VERIFY(bem != nullptr);
    const auto space = SourceSpace::make_volume_source_space(*bem, 0.02f, 0.0f, 0.005f);
    MNE_VERIFY(space != nullptr);

    mne::TemporaryDirectory dir;
    const std::string path = mne::utf8_from_path(dir.file_path("volume-src.fif"));
    {
        auto stream = FIFFStream::start_file(path);
        MNE_VERIFY(stream != nullptr);
        stream->start_block(FIFFB_MNE);
        MNE_VERIFY(space->writeToStream(*stream, false) != FIFF_FAIL);
        stream->end_block(FIFFB_MNE);
        stream->end_file();
    }
    auto stream = FIFFStream::open(path);
    MNE_VERIFY(stream.has_value());
    const auto parents = stream->dirtree()->dir_tree_find(FIFFB_MNE_PARENT_MRI_FILE);
    MNE_COMPARE(parents.size(), std::size_t(1));
    bool voxelToMri = false;
    bool mriToRas = false;
    for (const FIFFDirEntry& entry : parents[0]->dir) {
        if (entry.kind != FIFF_COORD_TRANS)
            continue;
        const auto tag = stream->read_tag(entry.pos);
        MNE_VERIFY(tag.has_value());
        const mne::Transform trans = tag->to_coord_trans();
        voxelToMri |= trans.from == FIFFV_MNE_COORD_MRI_VOXEL && trans.to == FIFFV_COORD_MRI;
        mriToRas |= trans.from == FIFFV_COORD_MRI && trans.to == FIFFV_MNE_COORD_RAS;
    }
    MNE_VERIFY(voxelToMri);
    MNE_VERIFY(mriToRas);
    for (const fiff_int_t kind : {FIFF_MRI_WIDTH, FIFF_MRI_HEIGHT, FIFF_MRI_DEPTH, FIFF_MNE_SOURCE_SPACE_INTERPOLATOR})
        MNE_VERIFY2(parents[0]->has_tag(kind), std::format("{}", kind));
}

//=============================================================================================================

void TestMneLibrary::hemisphere_copyComparesEqual()
{
    if (!hasData())
        MNE_SKIP("No test data");

    // The source space has patch statistics, so its sparse distance matrix is np x np
    SourceSpaces srcSpaces(srcPath());
    const SourceSpaceHemisphere original(*srcSpaces.hemisphereAt(0));
    MNE_VERIFY(original.dist.eigen().rows() == original.np);
    MNE_VERIFY(SourceSpaceHemisphere(original) == original);
}

//=============================================================================================================

void TestMneLibrary::hemisphere_moveKeepsEverything()
{
    if (!hasData())
        MNE_SKIP("No test data");

    SourceSpaces srcSpaces(srcPath());
    const SourceSpaceHemisphere original(*srcSpaces.hemisphereAt(0));
    SourceSpaceHemisphere source(original);
    const SourceSpaceHemisphere moved(std::move(source));
    MNE_VERIFY(moved == original);
    SourceSpaceHemisphere assigned;
    SourceSpaceHemisphere again(original);
    assigned = std::move(again);
    MNE_VERIFY(assigned == original);
}

//=============================================================================================================
// SourceEstimate
//=============================================================================================================

void TestMneLibrary::sourceEstimate_fullLifecycle()
{
    SourceEstimate stc0;
    MNE_VERIFY(stc0.empty());
    MNE_COMPARE(stc0.samples(), 0);

    MatrixXd sol = MatrixXd::Random(20, 10);
    VectorXi verts(20);
    for (int i = 0; i < 20; i++)
        verts[i] = i;

    SourceEstimate stc1(sol, make_indices<VertexIndex>(verts), 0.0f, 0.001f);
    MNE_VERIFY(!stc1.empty());
    MNE_COMPARE(stc1.samples(), 10);

    SourceEstimate stc2(stc1);
    MNE_COMPARE(stc2.samples(), 10);

    SourceEstimate stc3;
    stc3 = stc1;
    MNE_COMPARE(stc3.samples(), 10);

    SourceEstimate reduced = stc1.reduce(2, 5);
    MNE_COMPARE(reduced.samples(), 5);

    stc1.clear();
    MNE_COMPARE(stc1.data.rows(), 0);
    MNE_COMPARE(stc1.data.cols(), 0);
}

void TestMneLibrary::sourceEstimate_writeReadBuffer()
{
    MatrixXd sol = MatrixXd::Random(10, 5);
    VectorXi verts = VectorXi::LinSpaced(10, 0, 9);
    SourceEstimate stc(sol, make_indices<VertexIndex>(verts), 0.0f, 0.001f);

    mne::TemporaryDirectory dir;
    const std::filesystem::path path = dir.file_path("buffer.stc");
    MNE_VERIFY(stc.write(path));
    MNE_COMPARE(SourceEstimate::read(path).value().samples(), 5);
}

void TestMneLibrary::sourceEstimate_writeRefusesMismatchedVertices()
{
    SourceEstimate stc(MatrixXd::Random(10, 5), index_range<VertexIndex>(20), 0.0f, 0.001f);

    mne::TemporaryDirectory dir;
    MNE_VERIFY(!stc.write(dir.file_path("mismatch.stc")));
}

void TestMneLibrary::sourceEstimate_writeReadFile()
{
    int nSources = 50, nTimes = 10;
    MatrixXd data = MatrixXd::Random(nSources, nTimes);
    VectorXi vertices = VectorXi::LinSpaced(nSources, 0, nSources - 1);
    SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.01f);
    MNE_VERIFY(!stc.empty());

    mne::TemporaryDirectory scratch;
    std::string tmpPath = mne::utf8_from_path(scratch.file_path("test_stc_tmp.stc"));
    MNE_VERIFY(stc.write(tmpPath));
    const SourceEstimate stcRead(tmpPath);
    std::filesystem::remove(mne::path_from_utf8(tmpPath));
    MNE_VERIFY(stcRead.vertices == stc.vertices);
    MNE_VERIFY(stcRead.data.isApprox(stc.data, 1e-6));
    MNE_VERIFY(std::fabs(stcRead.tstep - stc.tstep) < 1e-7f);
}

//=============================================================================================================
// BEMSurfaceSet
//=============================================================================================================

void TestMneLibrary::writersRefuseUnwritablePath()
{
    mne::TemporaryDirectory dir;
    const std::string path = mne::utf8_from_path(dir.file_path("no/such/dir/out.fif"));
    MNE_VERIFY(!BEMSurfaceSet().write(path));
    MNE_VERIFY(!InverseOperator().write(path));
    MNE_VERIFY(!Forward().write(path));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(path)));
}

//=============================================================================================================

void TestMneLibrary::bem_constructAndOperators()
{
    BEMSurfaceSet bem;
    MNE_VERIFY(bem.empty());

    BEMSurface surf1;
    surf1.id = 1;
    bem.push_back(surf1);
    MNE_COMPARE(bem.size(), 1);

    BEMSurface surf2;
    surf2.id = 2;
    bem.push_back(surf2);
    MNE_COMPARE(bem.size(), 2);

    BEMSurfaceSet bem2(bem);
    MNE_COMPARE(bem2.size(), 2);

    bem.clear();
    MNE_VERIFY(bem.empty());
}

void TestMneLibrary::bem_readFromFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(path)))
        MNE_SKIP("BEM file not found");

    BEMSurfaceSet bem(path);
    MNE_VERIFY(!bem.empty());
}

void TestMneLibrary::bem_transformOps()
{
    BEMSurfaceSet bem;
    BEMSurface surf;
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
// InverseOperator
//=============================================================================================================

void TestMneLibrary::inverseOp_readFromFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    MNE_VERIFY(!fwd.empty());

    InverseOperator invOp;
    MNE_VERIFY(!invOp.isFixedOrient());

    // A forward solution holds no inverse solution
    MNE_COMPARE(InverseOperator::read(fwdPath()).error().code, mne::ErrorCode::NotFound);
    MNE_COMPARE(InverseOperator::read("no-such-inv.fif").error().code, mne::ErrorCode::Io);
}

void TestMneLibrary::inverseOp_basicGetters()
{
    InverseOperator invOp;
    MNE_VERIFY(!invOp.isFixedOrient());

    MatrixXd& kernel = invOp.getKernel();
    static_cast<void>(kernel);

    const InverseOperator& constRef = invOp;
    MatrixXd kernelConst = constRef.getKernel();
    static_cast<void>(kernelConst);

    InverseOperator invOp2(invOp);
    MNE_VERIFY(!invOp2.isFixedOrient());
}

void TestMneLibrary::inverseOp_readFullFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string invPath = m_sDataPath + "/Result/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
        invPath = m_sDataPath + "/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
    }
    if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
        // Try MNE sample data
        std::string mneData = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
        if (std::filesystem::exists(mne::path_from_utf8(mneData)))
            invPath = mneData;
        else
            MNE_SKIP("Inverse operator file not found");
    }

    const InverseOperator inv(invPath);

    MNE_VERIFY(inv.eigen_fields.data.rows() > 0);
    MNE_VERIFY(inv.source_cov.data.rows() > 0);
}

//=============================================================================================================
// SurfaceOrVolume
//=============================================================================================================

void TestMneLibrary::surfOrVol_solidAngle()
{
    MeshTriangle tri;
    tri.r1 = Vector3f(0, 0, 0);
    tri.r2 = Vector3f(1, 0, 0);
    tri.r3 = Vector3f(0, 1, 0);
    tri.r12 = Vector3f(1, 0, 0);
    tri.r13 = Vector3f(0, 1, 0);
    tri.nn = Vector3f(0, 0, 1);
    tri.area = 0.5f;

    Vector3f from(0.1f, 0.1f, 1.0f);
    double omega = SurfaceOrVolume::solid_angle(from, tri);
    MNE_VERIFY(omega != 0.0 && std::isfinite(omega));

    Vector3f from2(0.1f, 0.1f, -1.0f);
    double omega2 = SurfaceOrVolume::solid_angle(from2, tri);
    MNE_VERIFY(omega * omega2 < 0.0);
}

void TestMneLibrary::surfOrVol_computeCm()
{
    MatrixXf rr(4, 3);
    rr << 1, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1, 0;
    float cm[3];
    SurfaceOrVolume::compute_cm(rr, 4, cm);
    MNE_VERIFY(std::abs(cm[0]) < 1e-6f);
    MNE_VERIFY(std::abs(cm[1]) < 1e-6f);
    MNE_VERIFY(std::abs(cm[2]) < 1e-6f);
}

void TestMneLibrary::surfOrVol_nearestData()
{
    SurfaceOrVolume sov;
    VectorXi idx = VectorXi::LinSpaced(10, 0, 9);
    VectorXd dist = VectorXd::Constant(10, 0.05);
    sov.setNearestData(idx, dist);
    MNE_COMPARE(sov.nearestVertIdx().size(), 10);
    MNE_COMPARE(sov.nearestVertIdx()[5], 5);
}

void TestMneLibrary::surfOrVol_addUniformCurv()
{
    SurfaceOrVolume sov;
    sov.np = 5;
    sov.add_uniform_curv();
    MNE_VERIFY(sov.curv.size() > 0);
}

void TestMneLibrary::surfOrVol_realBemMethods()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface2(bemPath(), -1, 1);
    MNE_VERIFY(surf != nullptr);

    float cm[3];
    SurfaceOrVolume::compute_cm(surf->rr, surf->np, cm);
    MNE_VERIFY(std::abs(cm[0]) < 0.2f && std::abs(cm[1]) < 0.2f && std::abs(cm[2]) < 0.2f);

    SurfaceOrVolume::PointsT query(1, 3);
    query << cm[0], cm[1], cm[2];
    VectorXi nearest_tri = VectorXi::Constant(1, -1);
    VectorXf dist = VectorXf::Zero(1);
    surf->find_closest_on_surface_approx(query, 1, nearest_tri, dist, 3);
    MNE_VERIFY(nearest_tri[0] >= 0);
}

//=============================================================================================================
// Forward
//=============================================================================================================

void TestMneLibrary::forwardSolution_pickTypes()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    Forward fwdMeg = fwd.pick_types(true, false);
    MNE_VERIFY(!fwdMeg.empty());
    Forward fwdEeg = fwd.pick_types(false, true);
    static_cast<void>(fwdEeg);

    if (!fwd.isFixedOrient() && fwd.surf_ori) {
        Forward fwdCopy(fwd);
        fwdCopy.to_fixed_ori();
        MNE_VERIFY(fwdCopy.isFixedOrient());
    }
}

void TestMneLibrary::forwardSolution_clusterInfo()
{
    ForwardClusterInfo ci;
    ci.clusterLabelNames.push_back("V1");
    ci.clusterLabelIds.emplace_back(7);
    ci.centroidVertno.emplace_back(42);
    ci.centroidSource_rr.push_back(Vector3f(0.5f, 0.25f, 0.125f));
    ci.clusterVertnos.push_back({VertexIndex(41), VertexIndex(42)});
    MatrixX3f rr(2, 3);
    rr << 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f;
    ci.clusterSource_rr.push_back(rr);
    ci.clusterDistances.push_back(VectorXd::Zero(2));

    // The centroid line holds the centroid, and the centroid list lands next to the file.
    mne::TemporaryDirectory dir;
    MNE_VERIFY(ci.write(dir.file_path("clusters.txt")));
    const auto text = mne::read_text_file(dir.file_path("clusters.txt"));
    MNE_VERIFY(text.has_value());
    MNE_VERIFY(text->contains("Centroid rr : 0.5, 0.25, 0.125\n"));
    const auto centroids = mne::read_text_file(dir.file_path("centroids_clusters.txt"));
    MNE_VERIFY(centroids.has_value());
    MNE_COMPARE(*centroids, std::string("42, "));
}

void TestMneLibrary::forwardSolution_reduceForward()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    MatrixXd D;
    Forward reduced = fwd.reduce_forward_solution(100, D);
    MNE_VERIFY(!reduced.empty());
}

void TestMneLibrary::forwardSolution_orientPrior()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    Covariance orient_prior = fwd.compute_orient_prior(0.2f);
    MNE_VERIFY(orient_prior.data.rows() > 0);
}

void TestMneLibrary::forwardSolution_restrictGainMatrix()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(rawPath())))
        MNE_SKIP("Raw file not found");

    Raw raw = read_raw_fif(rawPath()).value();

    MatrixXd G = MatrixXd::Ones(raw.info.nchan, 30);
    Forward::restrict_gain_matrix(G, raw.info);
    MNE_VERIFY(G.rows() > 0);
    MNE_VERIFY(G.cols() == 30);
}

void TestMneLibrary::forwardSolution_prepareForward()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())) || !std::filesystem::exists(mne::path_from_utf8(rawPath())) || !std::filesystem::exists(mne::path_from_utf8(covPath())))
        MNE_SKIP("Required files not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    Raw raw = read_raw_fif(rawPath()).value();

    Covariance noise_cov = read_cov(covPath()).value();

    Info fwdInfo;
    MatrixXd gain;
    Covariance outCov;
    MatrixXd whitener;
    std::int32_t numNonZero;

    fwd.prepare_forward(raw.info, noise_cov, false, fwdInfo, gain, outCov, whitener, numNonZero);
    MNE_VERIFY(gain.rows() > 0 && gain.cols() > 0);
    MNE_VERIFY(numNonZero > 0);
}

void TestMneLibrary::forwardSolution_toFixedOri()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    Forward fwdMeg = fwd.pick_types(true, false);
    MNE_VERIFY(!fwdMeg.empty());
    int origCols = fwdMeg.sol.ncol;
    fwdMeg.to_fixed_ori();
    MNE_VERIFY(fwdMeg.sol.ncol > 0 && fwdMeg.sol.ncol <= origCols);
}

void TestMneLibrary::forwardSolution_pickChannels()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    StringList include;
    if (fwd.sol.row_names.size() >= 10) {
        for (int i = 0; i < 10; i++)
            include.push_back(fwd.sol.row_names[i]);
    }
    if (include.size() > 0) {
        Forward fwdPicked = fwd.pick_channels(include);
        MNE_VERIFY(!fwdPicked.empty());
    }
}

void TestMneLibrary::forwardSolution_computeDepthPrior()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())) || !std::filesystem::exists(mne::path_from_utf8(rawPath())))
        MNE_SKIP("Required files not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    Raw raw = read_raw_fif(rawPath()).value();

    Forward fwdMeg = fwd.pick_types(true, false);
    if (fwdMeg.empty())
        MNE_SKIP("No MEG forward");

    Eigen::MatrixXd Gain = fwdMeg.sol.data.cast<double>();
    Covariance depth_prior = Forward::compute_depth_prior(
        Gain, raw.info, fwdMeg.isFixedOrient(), 0.8, 10.0);
    MNE_VERIFY(depth_prior.data.rows() > 0);
}

void TestMneLibrary::forwardSolution_pickRegions()
{
    if (!hasData())
        MNE_SKIP("No test data");

    Forward fwd(fwdPath());
    MNE_VERIFY(!fwd.empty());

    Forward fwdMeg = fwd.pick_types(true, false);
    MNE_VERIFY(!fwdMeg.empty());
    Forward fwdEeg = fwd.pick_types(false, true);
    MNE_VERIFY(!fwdEeg.empty());
    Forward fwdBoth = fwd.pick_types(true, true);
    MNE_VERIFY(!fwdBoth.empty());

    Raw raw = read_raw_fif(rawPath()).value();
    Covariance depthPrior = Forward::compute_depth_prior(
        fwd.sol.data, raw.info, (fwd.source_ori == FIFFV_MNE_FIXED_ORI));
    MNE_VERIFY(depthPrior.data.rows() > 0);

    Covariance orientPrior = fwd.compute_orient_prior(0.2f);
    MNE_VERIFY(orientPrior.data.rows() > 0);
}

//=============================================================================================================
// NamedMatrix
//=============================================================================================================

void TestMneLibrary::namedMatrix_readFromStream()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward solution");

    MNE_VERIFY(fwd.sol.data.rows() > 0);
    MNE_VERIFY(fwd.sol.nrow > 0);
    MNE_VERIFY(fwd.sol.ncol > 0);
}

//=============================================================================================================
// Epochs
//=============================================================================================================

void TestMneLibrary::epochData_baselineCorrectionAndDrop()
{
    Epochs list;
    for (int i = 0; i < 5; i++) {
        std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
        epoch->data = MatrixXd::Random(3, 100) + MatrixXd::Constant(3, 100, 10.0);
        epoch->tmin = -0.1f;
        epoch->tmax = 0.3f;
        epoch->bReject = (i == 2);
        list.push_back(epoch);
    }

    std::pair<float, float> baseline(-0.1f, 0.0f);
    list.applyBaselineCorrection(baseline);
    list.dropRejected();
    MNE_COMPARE(list.size(), 4);
}

void TestMneLibrary::epochData_pickChannels()
{
    Epochs list;
    for (int i = 0; i < 3; i++) {
        std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
        epoch->data = MatrixXd::Random(5, 50);
        list.push_back(epoch);
    }

    RowVectorXi sel(3);
    sel << 0, 2, 4;
    list.pick_channels(sel);
    MNE_COMPARE(list[0]->data.rows(), 3);
}

void TestMneLibrary::epochData_average()
{
    auto pInfo = std::make_shared<Info>();
    pInfo->sfreq = 1000.0;
    pInfo->nchan = 3;
    for (int i = 0; i < 3; i++) {
        ChannelInfo ch;
        ch.ch_name = std::format("CH{}", i);
        ch.kind = FIFFV_MEG_CH;
        pInfo->chs.push_back(ch);
        pInfo->ch_names.push_back(ch.ch_name);
    }

    Epochs list;
    for (int i = 0; i < 10; i++) {
        std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
        epoch->data = MatrixXd::Ones(3, 100) * (i + 1);
        epoch->tmin = 0.0f;
        epoch->tmax = 0.099f;
        list.push_back(epoch);
    }

    Evoked avg = list.average(*pInfo, 0, 99);
    MNE_COMPARE(avg.data.rows(), 3);
    MNE_COMPARE(avg.data.cols(), 100);
}

void TestMneLibrary::epochData_readEpochs()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();

    MatrixXi events(5, 3);
    for (int i = 0; i < 5; i++) {
        events(i, 0) = raw.first_samp + 500 + i * 200;
        events(i, 1) = 0;
        events(i, 2) = 1;
    }

    std::map<std::string, double> reject;
    Epochs epochList = Epochs::readEpochs(raw, events, -0.1f, 0.3f, 1, reject);
    // epochs = mne.Epochs(raw, events, 1, tmin=-0.1, tmax=0.3, baseline=None, proj=False): 5 x 376 x 121, both ends
    // rounded; epochs.get_data(picks=np.arange(376))[0, 0, 0] and [4, 0, 120], and
    // np.linalg.norm(epochs.average(picks=np.arange(306)).data) (mne 1.11)
    MNE_COMPARE(epochList.size(), 5);
    MNE_COMPARE(epochList[0]->data.cols(), 121);
    MNE_VERIFY(std::abs(epochList[0]->data(0, 0) - -1.0928389706055265e-11) < 1e-6 * 1.0928389706055265e-11);
    MNE_VERIFY(std::abs(epochList[4]->data(0, 120) - -1.5557345308696523e-11) < 1e-6 * 1.5557345308696523e-11);
    const Evoked evoked = epochList.average(raw.info, 0, 120);
    MNE_VERIFY(std::abs(evoked.data.topRows(306).norm() - 2.025643261639736e-09) < 1e-6 * 2.025643261639736e-09);
    MNE_COMPARE(evoked.times.size(), 121);
    MNE_COMPARE(evoked.times[30], 0.0f);
    MNE_VERIFY(std::abs(evoked.times[0] - -0.09989760657919393) < 1e-6);
}

//=============================================================================================================
// Volume source space
//=============================================================================================================

void TestMneLibrary::volumeSourceSpace_create()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface2(bemPath(), -1, 1);
    MNE_VERIFY(surf != nullptr);

    auto vol = SourceSpace::make_volume_source_space(*surf, 0.020f, 0.0f, 0.005f);
    MNE_VERIFY(vol != nullptr);
    MNE_VERIFY(vol->np > 0);
}

//=============================================================================================================
// Misc small types
//=============================================================================================================

void TestMneLibrary::layout_read_data()
{
    mne::test::add_column<std::string>("file");
    mne::test::add_column<int>("nport");
    mne::test::add_column<Eigen::AlignedBox2d>("extent");
    mne::test::add_column<std::string>("channel");
    mne::test::add_column<Eigen::AlignedBox2d>("box");
    mne::test::add_column<int>("portno");

    // mne.channels.read_layout(file, scale=False): names, pos (x, y, w, h), box and ids
    mne::test::new_row("Vectorview") << "Vectorview-all" << 306 << Eigen::AlignedBox2d(Eigen::Vector2d(-85.0, -83.0), Eigen::Vector2d(90.0, 75.0)) << "MEG 0113" << Eigen::AlignedBox2d(Eigen::Vector2d(-73.416206, 33.416687), Eigen::Vector2d(-67.416206, 38.416687)) << 113;
    mne::test::new_row("CTF") << "CTF-275" << 275 << Eigen::AlignedBox2d(Eigen::Vector2d(-42.27, -39.99), Eigen::Vector2d(42.33, 31.8)) << "MLC11-2622" << Eigen::AlignedBox2d(Eigen::Vector2d(-4.09, 10.91), Eigen::Vector2d(-0.09, 13.91)) << 1;
}

void TestMneLibrary::layout_read()
{
    MNE_FETCH(std::string, file);
    MNE_FETCH(int, nport);
    MNE_FETCH(Eigen::AlignedBox2d, extent);
    MNE_FETCH(std::string, channel);
    MNE_FETCH(Eigen::AlignedBox2d, box);
    MNE_FETCH(int, portno);

    const auto layout = Layout::read((mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/2DLayouts/" + file + ".lout"));
    MNE_VERIFY(layout);
    MNE_COMPARE(static_cast<int>(layout->ports.size()), nport);
    MNE_VERIFY(layout->extent().isApprox(extent, 1e-6));
    const auto it = std::find_if(layout->ports.cbegin(), layout->ports.cend(), [&channel](const LayoutPort& p) { return p.label == channel; });
    MNE_VERIFY(it != layout->ports.cend());
    MNE_COMPARE(it->portno, portno);
    MNE_VERIFY((it->rect().min() - box.min()).lpNorm<1>() < 1e-4 && (it->rect().sizes() - box.sizes()).lpNorm<1>() < 1e-5);
    MNE_COMPARE(static_cast<int>(layout->channelPositions().size()), nport);
    MNE_VERIFY((layout->channelPositions().at(channel) - box.min()).lpNorm<1>() < 1e-4);

    MNE_VERIFY(!Layout::read("/nonexistent.lout"));
}

void TestMneLibrary::layout_matchAndConfine()
{
    // Two channels share port 2, port 3 is drawn inverted (negative height), comments and blank lines are skipped.
    mne::TemporaryDirectory dir;
    const std::filesystem::path file = dir.file_path("test.lout");
    MNE_VERIFY(mne::write_text_file(file, "# test layout\n0 100 0 50\n\n1 10 10 10 5 MEG 0113\n2 30 10 10 5 MEG 0112:MEG 0111\n3 60 30 10 -5 MLC11-2622\n"));
    auto layout = Layout::read(file);
    MNE_VERIFY(layout);
    MNE_COMPARE(static_cast<int>(layout->ports.size()), 3);
    MNE_VERIFY(layout->ports[2].invert);
    MNE_VERIFY(layout->ports[2].rect().isApprox(Eigen::AlignedBox2d(Eigen::Vector2d(60, 30), Eigen::Vector2d(70, 35))));
    MNE_COMPARE(layout->ports[1].names, (mne::StringList{"meg0112", "meg0111"}));
    MNE_COMPARE(layout->channelPositions().at("MEG 0111"), Eigen::Vector2d(30, 10));

    // Names match in any spelling; a CTF suffix after the dash is ignored.
    MNE_COMPARE(layout->matchPorts("meg0111"), 1);
    MNE_VERIFY(layout->ports[1].matched && !layout->ports[0].matched);
    MNE_COMPARE(layout->matchPorts("MLC11"), 1);
    MNE_COMPARE(layout->matchPorts("MEG 011"), 0);
    MNE_COMPARE(layout->matchPorts({"MEG 0113", "MEG 0111", "EEG 001", "MEG 0112"}), 3);
    MNE_COMPARE(layout->matches().rows(), 3);
    MNE_COMPARE(layout->matches().cols(), 4);
    MNE_VERIFY(layout->matches()(0, 0) == 1 && layout->matches()(1, 1) == 1 && layout->matches()(1, 3) == 1 && layout->matches().col(2).sum() == 0);

    // The interior of a port, not its border, selects it.
    MNE_COMPARE(layout->portAt(Eigen::Vector2d(35, 12)), 1);
    MNE_COMPARE(layout->portAt(Eigen::Vector2d(30, 12)), -1);
    MNE_COMPARE(layout->portAt(Eigen::Vector2d(90, 45)), -1);

    // Zoom to the ports inside the area plus 1 % of the width; hidden ports no longer match.
    MNE_COMPARE(layout->confine(Eigen::AlignedBox2d(Eigen::Vector2d(0, 0), Eigen::Vector2d(45, 20))), 2);
    MNE_VERIFY(layout->visibleArea().isApprox(Eigen::AlignedBox2d(Eigen::Vector2d(9.7, 9.7), Eigen::Vector2d(40.3, 15.3)), 1e-12));
    MNE_VERIFY(!layout->isVisible(layout->ports[2]));
    MNE_COMPARE(layout->matchPorts("MLC11"), 0);
    MNE_COMPARE(layout->confine(Eigen::AlignedBox2d(Eigen::Vector2d(80, 40), Eigen::Vector2d(85, 45))), 0);
    MNE_VERIFY(std::abs(layout->visibleArea().min().x() - 9.7) < 1e-9);
    layout->resetConfine();
    MNE_VERIFY(layout->visibleArea().isApprox(layout->extent()));
    MNE_COMPARE(layout->matchPorts("MLC11"), 1);
}

//=============================================================================================================

void TestMneLibrary::misc_hemisphere()
{
    SourceSpaceHemisphere hemi;
    MNE_COMPARE(hemi.np, -1);
    hemi.np = 5;
    hemi.rr = MatrixX3f::Random(5, 3);
    hemi.nn = MatrixX3f::Zero(5, 3);
    hemi.nn.col(2).setOnes();
    hemi.inuse = VectorXi::Ones(5);
    hemi.nuse = 5;
}

void TestMneLibrary::misc_epochDataList()
{
    Epochs list;
    MNE_VERIFY(list.empty());

    std::shared_ptr<EpochData> epoch = std::make_shared<EpochData>();
    epoch->data = MatrixXd::Random(5, 100);
    epoch->tmin = 0.0f;
    epoch->tmax = 0.1f;
    list.push_back(epoch);
    MNE_COMPARE(list.size(), 1);
}

void TestMneLibrary::misc_bemRead()
{
    if (!hasData())
        MNE_SKIP("No test data");
    BEMSurfaceSet bem(bemPath());
    MNE_VERIFY(bem.size() > 0);
    MNE_VERIFY(bem[0].np > 0);
    MNE_VERIFY(bem[0].ntri > 0);
    MNE_VERIFY(bem[0].rr.rows() > 0);
    MNE_VERIFY(bem[0].itris.rows() > 0);
}

//=============================================================================================================
// Surface / BEM exercises (from boost)
//=============================================================================================================

void TestMneLibrary::bemSurface_readSingleLayer()
{
    if (!hasData())
        MNE_SKIP("No test data");
    float sigma = 0.0f;
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true, sigma);
    MNE_VERIFY(surf != nullptr);
    MNE_VERIFY(surf->np > 0);
    MNE_VERIFY(surf->ntri > 0);
    MNE_VERIFY(surf->rr.rows() == surf->np);
    MNE_VERIFY(surf->itris.rows() == surf->ntri);
    Log::debug("Single-layer BEM: {} verts, {} tris, sigma= {}", surf->np, surf->ntri, sigma);
}

void TestMneLibrary::bemSurface_readThreeLayer()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string bem3File = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bem3File))) {
        MNE_SKIP("Three-layer BEM file not available");
    }
    float sigma = 0.0f;
    auto surf = MeshSurface::read_bem_surface(bem3File, 1, true, sigma);
    MNE_VERIFY(surf != nullptr);
    MNE_VERIFY(surf->np > 0);
    Log::debug("Three-layer BEM brain: {} verts", surf->np);
}

void TestMneLibrary::bemSurface_sumSolids()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr);
    Vector3f inside(surf->cm[0], surf->cm[1], surf->cm[2]);
    double total = surf->sum_solids(inside);
    Log::debug("Sum of solid angles from CM: {}", total);
    MNE_VERIFY(std::abs(std::abs(total) - 4.0 * std::numbers::pi) < 1.0);
}

void TestMneLibrary::bemSurface_triangleCoords()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr && surf->ntri > 0);
    int v0 = surf->itris(0, 0);
    Vector3f r(surf->rr(v0, 0), surf->rr(v0, 1), surf->rr(v0, 2));
    float x, y, z;
    surf->triangle_coords(r, 0, x, y, z);
    MNE_VERIFY(std::isfinite(x) && std::isfinite(y) && std::isfinite(z));
}

void TestMneLibrary::bemSurface_nearestTrianglePoint()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr);
    int v0 = surf->itris(0, 0);
    Vector3f r(surf->rr(v0, 0) + 0.001f, surf->rr(v0, 1), surf->rr(v0, 2));
    float x, y, z;
    int result = surf->nearest_triangle_point(r, 0, x, y, z);
    MNE_VERIFY(result >= 0);
    MNE_VERIFY(std::isfinite(x));
}

void TestMneLibrary::bemSurface_projectToTriangle()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr);
    Vector3f projected = surf->project_to_triangle(0, 0.3f, 0.3f);
    MNE_VERIFY(std::isfinite(projected(0)));
}

void TestMneLibrary::bemSurface_projectToSurface()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr);
    Vector3f r(surf->cm[0] + 0.01f, surf->cm[1], surf->cm[2]);
    float dist = 0.0f;
    int tri = surf->project_to_surface(r, dist);
    MNE_VERIFY(tri >= 0);
    MNE_VERIFY(dist > 0.0f);
}

void TestMneLibrary::bemSurface_geometryInfo()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto surf = MeshSurface::read_bem_surface(bemPath(), -1, true);
    MNE_VERIFY(surf != nullptr);
    MNE_VERIFY(surf->ntri > 0 && surf->np > 0);
    MNE_VERIFY(surf->tris.size() == static_cast<size_t>(surf->ntri));
    MNE_VERIFY(surf->tris[0].area > 0.0f);
    MNE_VERIFY(surf->tris[0].nn.norm() > 0.0f);
}

//=============================================================================================================
// Forward extras (from boost)
//=============================================================================================================

void TestMneLibrary::forwardSolution_tripletSelection()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Forward fwd(fwdPath());
    MNE_VERIFY(!fwd.empty());
    VectorXi sel(10);
    for (int i = 0; i < 10; ++i)
        sel(i) = i;
    VectorXi tripSel = fwd.tripletSelection(sel);
    MNE_COMPARE(tripSel.size(), 30);
    MNE_COMPARE(tripSel(0), 0);
    MNE_COMPARE(tripSel(3), 3);
}

void TestMneLibrary::forwardSolution_readVerify()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Forward fwd(fwdPath());
    MNE_VERIFY(!fwd.empty());
    MNE_VERIFY(fwd.sol.nrow > 0);
    MNE_VERIFY(fwd.sol.ncol > 0);
    MNE_VERIFY(fwd.nsource > 0);
    MNE_VERIFY(fwd.src.size() > 0);
    int totalVerts = 0;
    for (int i = 0; i < fwd.src.size(); ++i)
        totalVerts += fwd.src[i].nuse;
    Log::debug("Fwd: {} chs, {} src, {} verts", fwd.sol.nrow, fwd.nsource, totalVerts);
}

//=============================================================================================================
// InverseOperator extras (from boost)
//=============================================================================================================

void TestMneLibrary::inverseOp_makeSmallChannelSet()
{
    // Read forward solution
    std::string mneBase = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/";
    std::string fwdPath = mneBase + "sample_audvis-meg-eeg-oct-6-fwd.fif";
    std::string covPath = mneBase + "sample_audvis-cov.fif";
    std::string rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)) || !std::filesystem::exists(mne::path_from_utf8(covPath)) || !std::filesystem::exists(mne::path_from_utf8(rawPath)))
        MNE_SKIP("Required MNE sample data files not found");

    // Read raw info
    Raw raw = read_raw_fif(rawPath).value();
    Info info = raw.info;

    // Read forward solution
    const Forward fwd(fwdPath);
    MNE_VERIFY(!fwd.empty());

    // Read noise covariance
    Covariance noiseCov = read_cov(covPath).value();

    // Make inverse operator
    InverseOperator inv = InverseOperator::make_inverse_operator(info, fwd, noiseCov, 0.2f, 0.8f);
    MNE_VERIFY(inv.eigen_fields.data.rows() > 0);
}

void TestMneLibrary::inverseOp_writeReadRoundTrip()
{
    // Read an existing inverse op and write/read it
    std::string invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(invPath)))
        MNE_SKIP("Inverse operator file not found");

    const InverseOperator inv(invPath);
    MNE_VERIFY(inv.eigen_fields.data.rows() > 0);

    mne::TemporaryDirectory dir;
    const std::filesystem::path path = dir.file_path("round-trip-inv.fif");
    MNE_VERIFY(inv.write(path));
    const InverseOperator inv2(path);
    MNE_COMPARE(inv2.eigen_fields.data.rows(), inv.eigen_fields.data.rows());
    MNE_COMPARE(inv2.source_cov.data.rows(), inv.source_cov.data.rows());
}

void TestMneLibrary::inverseOp_checkChNames()
{
    std::string invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(invPath)))
        MNE_SKIP("Inverse operator file not found");

    const InverseOperator inv(invPath);

    // Inverse operator should have channel names
    MNE_VERIFY(inv.eigen_fields.data.rows() > 0);
    MNE_VERIFY(inv.noise_cov.names.size() > 0);
}

//=============================================================================================================

MNE_TEST_MAIN(TestMneLibrary, MNE_TEST(sourceSpace_createAndBasicOps), MNE_TEST(sourceSpace_readFromFile), MNE_TEST(sourceSpace_cloneAndMethods), MNE_TEST(sourceSpace_transform), MNE_TEST(sourceSpace_rearrange), MNE_TEST(sourceSpace_addPatchStats), MNE_TEST(sourceSpaces_getVertno), MNE_TEST(sourceSpaces_clearAndAccess), MNE_TEST(sourceSpaces_readWithGeometry), MNE_TEST(sourceSpaces_filterAndTransform), MNE_TEST(sourceSpaces_readAddGeom), MNE_TEST(sourceSpaces_geometryMatchesDirectComputation), MNE_TEST(hemisphere_copyComparesEqual), MNE_TEST(hemisphere_volumeWithoutTrianglesGetsGeometry), MNE_TEST(volumeSourceSpace_fromSurfaceWithoutTriangleData), MNE_TEST(volumeSourceSpace_readKeepsItsType), MNE_TEST(volumeSourceSpace_writesItsParentMriBlock), MNE_TEST(hemisphere_moveKeepsEverything), MNE_TEST(sourceEstimate_fullLifecycle), MNE_TEST(sourceEstimate_writeReadBuffer), MNE_TEST(sourceEstimate_writeRefusesMismatchedVertices), MNE_TEST(sourceEstimate_writeReadFile), MNE_TEST(bem_constructAndOperators), MNE_TEST(writersRefuseUnwritablePath), MNE_TEST(bem_readFromFile), MNE_TEST(bem_transformOps), MNE_TEST(inverseOp_readFromFile), MNE_TEST(inverseOp_basicGetters), MNE_TEST(inverseOp_readFullFile), MNE_TEST(surfOrVol_solidAngle), MNE_TEST(surfOrVol_computeCm), MNE_TEST(surfOrVol_nearestData), MNE_TEST(surfOrVol_addUniformCurv), MNE_TEST(surfOrVol_realBemMethods), MNE_TEST(forwardSolution_pickTypes), MNE_TEST(forwardSolution_clusterInfo), MNE_TEST(forwardSolution_reduceForward), MNE_TEST(forwardSolution_orientPrior), MNE_TEST(forwardSolution_restrictGainMatrix), MNE_TEST(forwardSolution_prepareForward), MNE_TEST(forwardSolution_toFixedOri), MNE_TEST(forwardSolution_pickChannels), MNE_TEST(forwardSolution_computeDepthPrior), MNE_TEST(forwardSolution_pickRegions), MNE_TEST(namedMatrix_readFromStream), MNE_TEST(epochData_baselineCorrectionAndDrop), MNE_TEST(epochData_pickChannels), MNE_TEST(epochData_average), MNE_TEST(epochData_readEpochs), MNE_TEST(volumeSourceSpace_create), MNE_TEST_DATA(layout_read), MNE_TEST(layout_matchAndConfine), MNE_TEST(misc_hemisphere), MNE_TEST(misc_epochDataList), MNE_TEST(misc_bemRead), MNE_TEST(bemSurface_readSingleLayer), MNE_TEST(bemSurface_readThreeLayer), MNE_TEST(bemSurface_sumSolids), MNE_TEST(bemSurface_triangleCoords), MNE_TEST(bemSurface_nearestTrianglePoint), MNE_TEST(bemSurface_projectToTriangle), MNE_TEST(bemSurface_projectToSurface), MNE_TEST(bemSurface_geometryInfo), MNE_TEST(forwardSolution_tripletSelection), MNE_TEST(forwardSolution_readVerify), MNE_TEST(inverseOp_makeSmallChannelSet), MNE_TEST(inverseOp_writeReadRoundTrip), MNE_TEST(inverseOp_checkChNames))


#include <vector>
