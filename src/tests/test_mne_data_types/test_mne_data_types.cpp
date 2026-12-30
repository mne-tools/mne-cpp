// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <memory>
#include <sstream>
#include <Eigen/Dense>
#include <Eigen/SparseCore>

#include <mne/base/base_global.h>
#include <mne/base/log.h>
#include <mne/math/matrix.h>
#include <mne/math/linalg.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/core/epochs.h>
#include <mne/fwd/forward_cluster_info.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/source_space/source_patch.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/surface/surface_or_volume.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/inv/dipole_fit/detail/evoked_values.h>
#include <mne/inv/minimum_norm/snr_estimate.h>
#include <mne/core/channel_name.h>
#include <mne/core/info.h>
#include <mne/core/covariance.h>
#include <mne/core/transform.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/average_description.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/projection.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <string>
#include <cmath>
#include <filesystem>
#include <utility>
#include <cstdint>

using namespace mne;
using namespace Eigen;

class TestMneDataTypes
{
private:
    std::string dataPath;

public:
    void initTestCase()
    {
        dataPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    }

    static void makeOctahedron(MeshSurface& skull, float radius, const Vector3f& center)
    {
        skull.type = FIFFV_MNE_SPACE_SURFACE;
        skull.coord_frame = FIFFV_COORD_MRI;
        skull.np = 6;
        skull.rr.resize(6, 3);
        skull.rr << 1, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1;
        skull.rr *= radius;
        skull.rr.rowwise() += center.transpose();
        skull.ntri = 8;
        skull.nuse_tri = 0;
        skull.itris.resize(8, 3);
        skull.itris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5;
        skull.add_triangle_data();
    }

    void sourceSpace_filterInMriAndHead()
    {
        // In MRI coordinates: |x| + |y| + |z| < 80 mm.
        MeshSurface skull;
        makeOctahedron(skull, 0.08f, Vector3f::Zero());
        Matrix3f rotation;
        rotation << 0, -1, 0, 1, 0, 0, 0, 0, 1;
        const mne::Transform mriHead(FIFFV_COORD_MRI, FIFFV_COORD_HEAD, rotation, Vector3f(0.012f, -0.021f, 0.033f));
        std::vector<std::unique_ptr<SourceSpace>> spaces;
        for (int frame : {FIFFV_COORD_MRI, FIFFV_COORD_HEAD}) {
            auto space = SourceSpace::create_source_space(5);
            space->coord_frame = frame;
            if (frame == FIFFV_COORD_MRI)
                space->rr << 12, 20, 10, 90, -10, 2, 0, 0, 0, 0, -78, 0, -20, 10, 15;
            else
                space->rr << -8, -9, 43, 22, 69, 35, 12, -21, 33, 90, -21, 33, 2, -41, 48;
            space->rr /= 1000.0f;
            space->update_inuse((VectorXi(5) << 0, 1, 1, 1, 1).finished());
            spaces.push_back(std::move(space));
        }

        // A missing or reversed transform for the second space must not partially filter the first.
        std::ostringstream log;
        {
            ScopedLogCapture capture;
            MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.005f, {}, spaces, &log), -1);
            MNE_VERIFY(capture.contains(Log::Level::Critical, "[placement/missing-transform]"));
            MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.005f, mriHead.inverted(), spaces, &log), -1);
            MNE_VERIFY(capture.contains(Log::Level::Critical, "[placement/frame-mismatch]"));
            MNE_VERIFY(log.str().empty());
            MNE_COMPARE(spaces.front()->nuse, 4);
        }

        // MNE-Python 1.13.2 _filter_source_spaces(limit=5.) separately in each frame:
        // vertex 1 is outside, vertex 3 is 2 mm from the -Y tip. Vertex 0 was already inactive.
        const auto headPositions = spaces.back()->rr;
        MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.005f, mriHead, spaces, &log), 0);
        for (const auto& space : spaces) {
            MNE_COMPARE(space->nuse, 2);
            MNE_VERIFY(space->inuse == (VectorXi(5) << 0, 0, 1, 0, 1).finished());
            MNE_VERIFY(space->vertno == std::vector<VertexIndex>({VertexIndex(2), VertexIndex(4)}));
        }
        MNE_COMPARE(spaces.back()->coord_frame, FIFFV_COORD_HEAD);
        MNE_VERIFY(spaces.back()->rr == headPositions);
        std::istringstream omitted(log.str());
        for (int i = 0; i < 2; ++i) {
            float x = 0, y = 0, z = 0;
            MNE_VERIFY(omitted >> x >> y >> z);
            MNE_VERIFY(x == 90 && y == -10 && z == 2);
            MNE_VERIFY(omitted >> x >> y >> z);
            MNE_VERIFY(x == 0 && y == -78 && z == 0);
        }
        MNE_VERIFY((omitted >> std::ws).eof());
    }

    void sourceSpace_offCenterVolume()
    {
        MeshSurface skull;
        const Vector3f center(0.06f, -0.06f, 0.0f);
        makeOctahedron(skull, 0.026f, center);
        const auto volume = SourceSpace::make_volume_source_space(skull, 0.020f, 0.001f, 0.005f);
        MNE_VERIFY(volume);
        // MNE-Python 1.13.2 _make_volume_source_space: 4 x 4 x 5, X fastest. The -X and +Y tips
        // of the retained shell lie on grid boundaries. The excluded centre is vertex 41.
        const std::array<int, 6> vertices{25, 37, 40, 42, 45, 57};
        const std::array<Vector3f, 6> offsets{-Vector3f::UnitZ(), -Vector3f::UnitY(), -Vector3f::UnitX(), Vector3f::UnitX(), Vector3f::UnitY(), Vector3f::UnitZ()};
        MNE_COMPARE(volume->np, 80);
        MNE_COMPARE(volume->nuse, 6);
        MNE_COMPARE(volume->vertno.size(), vertices.size());
        MNE_VERIFY(volume->voxel_surf_RAS_t);
        MNE_VERIFY(volume->voxel_surf_RAS_t->trans.col(3).head<3>().isApprox(Vector3f(0.04f, -0.10f, -0.04f)));
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const int vertex = vertices[i];
            MNE_COMPARE(volume->vertno[i].value(), vertex);
            MNE_VERIFY(volume->point(vertex).isApprox(center + 0.02f * offsets[i]));
            // Each tip is adjacent to all but the opposite tip and itself.
            const auto& neighbors = volume->neighbor_vert[vertex];
            MNE_COMPARE((neighbors.array() != -1).count(), 4);
            for (std::size_t j = 0; j < vertices.size(); ++j)
                MNE_COMPARE((neighbors.array() == vertices[j]).count(), offsets[i].dot(offsets[j]) == 0 ? 1 : 0);
        }
    }

    void sourceSpace_patchMembershipAfterFiltering()
    {
        // Regular tetrahedron: each vertex owns one face area, 2 sqrt(3) * (10 mm)^2.
        std::vector<std::unique_ptr<SourceSpace>> spaces;
        spaces.push_back(SourceSpace::create_source_space(4));
        auto& space = *spaces.front();
        space.rr << 1, 1, 1, 1, -1, -1, -1, 1, -1, -1, -1, 1;
        space.nn = space.rr / std::sqrt(3.0f);
        space.rr *= 0.01f;
        space.ntri = 4;
        space.itris.resize(4, 3);
        space.itris << 0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2;
        space.update_inuse((VectorXi(4) << 0, 1, 1, 0).finished());
        const VectorXi nearest = (VectorXi(4) << 2, 1, 2, 1).finished();
        const double edge = std::sqrt(8.0) * 0.01;
        const VectorXd distances = (VectorXd(4) << edge, 0, 0, edge).finished();
        space.setNearestData(nearest, distances);
        MNE_COMPARE(space.add_patch_stats(), 0);

        // MNE-Python 1.13.2 _add_patch_info: dense vertices [1, 3] and [0, 2], not source rows.
        MNE_VERIFY(space.nearestVertIdx() == nearest);
        MNE_VERIFY(space.nearestDistVec().isApprox(distances, 1e-6));
        MNE_COMPARE(space.patches.size(), 2);
        MNE_VERIFY(space.patches[0] && space.patches[1]);
        MNE_VERIFY(space.patches[0]->memb_vert == Vector2i(1, 3));
        MNE_VERIFY(space.patches[1]->memb_vert == Vector2i(0, 2));
        for (const auto& patch : space.patches) {
            MNE_VERIFY(std::abs(patch->area - 4e-4 * std::sqrt(3.0)) < 1e-9);
            MNE_VERIFY(std::abs(patch->dev_nn - std::acos(1.0 / std::sqrt(3.0))) < 1e-6);
        }

        // Vertex 1 is 40 mm in L1 distance from vertex 2, outside this 30 mm octahedron.
        MeshSurface skull;
        makeOctahedron(skull, 0.03f, space.point(2));
        MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.0f, {}, spaces, nullptr), 0);
        MNE_COMPARE(space.patches.size(), 1);
        MNE_VERIFY(space.patches[0]);
        MNE_COMPARE(space.patches[0]->vert, 2);
        MNE_VERIFY(Map<const Vector3f>(space.patches[0]->ave_nn).isApprox(Vector3f::UnitY()));
        MNE_VERIFY(space.nearest[0].patch == &*space.patches[0] && space.nearest[2].patch == &*space.patches[0]);
        MNE_VERIFY(!space.nearest[1].patch && !space.nearest[3].patch);
        space.enable_all_sources();
        MNE_VERIFY(space.patches.empty() && space.nearest.empty());
        MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.0f, {}, spaces, nullptr), 0);
        MNE_VERIFY(space.vertno == std::vector<VertexIndex>({VertexIndex(2)}));
        space.setNearestData(nearest, distances);
        MNE_COMPARE(space.add_patch_stats(), 0);
        MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.031f, {}, spaces, nullptr), 0);
        MNE_VERIFY(space.vertno.empty());
        MNE_VERIFY(space.patches.empty());
        for (const auto& entry : space.nearest)
            MNE_VERIFY(!entry.patch);

        // A mismatched map must not produce a partial set of patches or attach one to the wrong source.
        ScopedLogCapture capture;
        space.update_inuse((VectorXi(4) << 1, 0, 1, 0).finished());
        MNE_COMPARE(space.add_patch_stats(), -1);
        MNE_VERIFY(capture.contains(Log::Level::Critical, "[placement/empty-cluster]"));
        MNE_VERIFY(space.patches.empty());
        space.nearest[0].nearest = space.np;
        MNE_COMPARE(SourceSpace::filter_source_spaces(skull, 0.0f, {}, spaces, nullptr), -1);
        MNE_VERIFY(capture.contains(Log::Level::Critical, "[placement/vertex-not-in-source-space]"));
    }

    void sourceSpace_filterLogsOmittedPoints()
    {
        const std::string src = dataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
        const std::string bem = dataPath + "/subjects/sample/bem/sample-5120-bem.fif";
        const std::string trans = dataPath + "/MEG/sample/all-trans.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(src)) || !std::filesystem::exists(mne::path_from_utf8(bem)) || !std::filesystem::exists(mne::path_from_utf8(trans)))
            MNE_SKIP("Sample source space, BEM or transformation not found");
        const mne::Transform mriHeadT = read_trans(trans, FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();

        // The threaded filter must log the same points in the same order as the serial one.
        std::string logs[2];
        for (const bool threads : {false, true}) {
            std::vector<std::unique_ptr<SourceSpace>> spaces;
            MNE_COMPARE(SourceSpace::read_source_spaces(src, spaces), 0);
            std::ostringstream log;
            MNE_COMPARE(SourceSpace::filter_source_spaces(0.005f, bem, mriHeadT, spaces, &log, threads), 0);
            MNE_COMPARE(spaces[0]->nuse + spaces[1]->nuse, 3732 + 3766);
            logs[threads] = log.str();
        }
        MNE_COMPARE(logs[1], logs[0]);

        // MNE-C mne_filter_source_spaces: one "%10.3f %10.3f %10.3f\n" line per omitted point, in mm
        std::istringstream lines(logs[0]);
        int count = 0;
        for (std::string line; std::getline(lines, line); ++count) {
            MNE_COMPARE(line.size(), std::size_t{32});
            float xyz[3] = {};
            for (std::size_t c = 0; c < 3; ++c) {
                const std::string_view field = std::string_view(line).substr(11 * c, 10);
                const char* first = field.data() + field.find_first_not_of(' ');
                MNE_VERIFY2(std::from_chars(first, field.data() + field.size(), xyz[c]).ec == std::errc(), line.c_str());
            }
            MNE_COMPARE(std::format("{:10.3f} {:10.3f} {:10.3f}", xyz[0], xyz[1], xyz[2]), line);
        }
        MNE_COMPARE(count, 2 * 4098 - 3732 - 3766);
    }

    //=========================================================================
    // SourceSpaces
    //=========================================================================
    void sourceSpace_defaultCtor()
    {
        SourceSpaces ss;
        MNE_VERIFY(ss.empty());
        MNE_COMPARE(ss.size(), 0);
    }

    void sourceSpace_copyCtor()
    {
        SourceSpaces ss;
        SourceSpaces copy(ss);
        MNE_VERIFY(copy.empty());
    }

    void sourceSpace_clear()
    {
        SourceSpaces ss;
        ss.clear();
        MNE_VERIFY(ss.empty());
    }

    void sourceSpace_equality()
    {
        SourceSpaces ss1, ss2;
        MNE_VERIFY(ss1 == ss2);
    }

    void sourceSpace_getVertno()
    {
        SourceSpaces ss;
        std::vector<std::vector<VertexIndex>> vertno = ss.get_vertno();
        MNE_COMPARE(vertno.size(), 0);
    }

    void sourceSpace_readFromFile()
    {
        std::string srcPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcPath))) {
            MNE_SKIP("Source space file not found");
        }

        const SourceSpaces ss(srcPath);
        MNE_COMPARE(ss.size(), 2);
        std::vector<std::vector<VertexIndex>> vertno = ss.get_vertno();
        MNE_COMPARE(vertno.size(), 2);
        MNE_VERIFY(vertno[0].size() > 0);
    }

    //=========================================================================
    // BEMSurfaceSet
    //=========================================================================
    void bem_defaultCtor()
    {
        BEMSurfaceSet bem;
        MNE_VERIFY(bem.empty());
        MNE_COMPARE(bem.size(), 0);
    }

    void bem_copyCtor()
    {
        BEMSurfaceSet bem;
        BEMSurfaceSet copy(bem);
        MNE_VERIFY(copy.empty());
    }

    void bem_addSurface()
    {
        BEMSurfaceSet bem;
        BEMSurface surf;
        surf.id = 1;
        surf.np = 100;
        surf.ntri = 50;
        surf.rr = MatrixX3f::Random(100, 3);
        surf.itris = MatrixX3i::Zero(50, 3);
        surf.nn = MatrixX3f::Random(100, 3);
        bem.push_back(surf);
        MNE_COMPARE(bem.size(), 1);
        MNE_VERIFY(!bem.empty());
    }

    void bem_clear()
    {
        BEMSurfaceSet bem;
        BEMSurface surf;
        surf.id = 1;
        bem.push_back(surf);
        bem.clear();
        MNE_VERIFY(bem.empty());
    }

    void bem_readFromFile()
    {
        std::string bemPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemPath))) {
            MNE_SKIP("BEM file not found");
        }
        BEMSurfaceSet bem(bemPath);
        MNE_VERIFY(!bem.empty());
        MNE_VERIFY(bem.size() > 0);
    }

    void bem_transformInvTransform()
    {
        BEMSurfaceSet bem;
        BEMSurface surf;
        surf.id = 1;
        surf.np = 3;
        surf.ntri = 1;
        surf.coord_frame = FIFFV_COORD_MRI;
        surf.rr.resize(3, 3);
        surf.rr << 1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f;
        surf.nn = MatrixX3f::Zero(3, 3);
        surf.itris.resize(1, 3);
        surf.itris << 0, 1, 2;
        bem.push_back(surf);

        mne::Transform trans;
        trans.from = FIFFV_COORD_MRI;
        trans.to = FIFFV_COORD_HEAD;
        trans.trans = Matrix4f::Identity();
        trans.trans(0, 3) = 0.1f;
        trans.invtrans = trans.trans.inverse();

        bem.transform(trans);
        MNE_VERIFY(std::abs(bem[0].rr(0, 0) - 1.1f) < 0.01f);

        bem.inverse_transform(trans);
        MNE_VERIFY(std::abs(bem[0].rr(0, 0) - 1.0f) < 0.01f);
    }

    void bem_writeToBuffer()
    {
        BEMSurfaceSet bem;
        BEMSurface surf;
        surf.id = FIFFV_BEM_SURF_ID_BRAIN;
        surf.np = 3;
        surf.ntri = 1;
        surf.coord_frame = FIFFV_COORD_MRI;
        surf.rr.resize(3, 3);
        surf.rr << 0.01f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.01f;
        surf.nn.resize(3, 3);
        surf.nn << 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f;
        surf.itris.resize(1, 3);
        surf.itris << 0, 1, 2;
        bem.push_back(surf);

        mne::TemporaryDirectory dir;
        const std::filesystem::path path = dir.file_path("bem.fif");
        MNE_VERIFY(bem.write(path));
        MNE_COMPARE(BEMSurfaceSet(path).size(), 1);
    }

    //=========================================================================
    // Forward with real data
    //=========================================================================
    void fwd_readFromFile()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath))) {
            MNE_SKIP("Forward solution file not found");
        }
        Forward fwd(fwdPath);
        if (fwd.empty()) {
            MNE_SKIP("Failed to read forward solution");
        }

        MNE_VERIFY(!fwd.empty());
        MNE_VERIFY(!fwd.isFixedOrient());
        MNE_VERIFY(fwd.sol.data.rows() > 0);

        VectorXi testSel(2);
        testSel << 0, 1;
        VectorXi triplets = fwd.tripletSelection(testSel);
        MNE_COMPARE(triplets.size(), 6);

        Forward fwdMeg = fwd.pick_types(true, false);
        MNE_VERIFY(fwdMeg.sol.data.rows() > 0);
    }

    void fwd_restrictGainMatrix()
    {
        int nSensors = 10;
        int nSources = 6;
        MatrixXd gain = MatrixXd::Random(nSensors, nSources);

        Info info;
        info.nchan = nSensors;
        for (int i = 0; i < nSensors; ++i) {
            ChannelInfo ch;
            ch.ch_name = "CH" + std::to_string(i);
            ch.kind = FIFFV_MEG_CH;
            ch.unit = FIFF_UNIT_T;
            ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
            ch.range = 1.0;
            ch.cal = 1.0;
            info.chs.push_back(ch);
            info.ch_names.push_back(ch.ch_name);
        }
        info.bads.clear();

        Forward::restrict_gain_matrix(gain, info);
        MNE_COMPARE(gain.rows(), nSensors);
    }

    //=========================================================================
    // InverseOperator
    //=========================================================================
    void invOp_defaultCtor()
    {
        InverseOperator inv;
        MNE_VERIFY(!inv.isFixedOrient());
    }

    void invOp_copyCtor()
    {
        InverseOperator inv;
        InverseOperator copy(inv);
        MNE_VERIFY(!copy.isFixedOrient());
    }

    void invOp_kernel()
    {
        InverseOperator inv;
        MatrixXd kernel = inv.getKernel();
        MNE_COMPARE(kernel.rows(), 0);
    }

    //=========================================================================
    // SourceEstimate
    //=========================================================================
    void sourceEstimate_defaultCtor()
    {
        SourceEstimate stc;
        MNE_VERIFY(stc.empty());
    }

    void sourceEstimate_paramCtor()
    {
        MatrixXd data = MatrixXd::Random(100, 10);
        VectorXi vertices(100);
        for (int i = 0; i < 100; ++i)
            vertices(i) = i;
        float tmin = 0.0f;
        float tstep = 0.001f;

        SourceEstimate stc(data, make_indices<VertexIndex>(vertices), tmin, tstep);
        MNE_VERIFY(!stc.empty());
        MNE_COMPARE(stc.data.rows(), 100);
        MNE_COMPARE(stc.data.cols(), 10);
    }

    //=========================================================================
    // EpochData
    //=========================================================================
    void epochData_fromEvoked()
    {
        // mne.Epochs(tmin=-0.1, tmax=0.3, baseline=(-0.1, 0)) at 300 Hz averages samples -30..0 (31 samples),
        // the stimulus sample included; a ramp's baseline mean is then 15
        EpochData ramp;
        ramp.data = RowVectorXd::LinSpaced(121, 0.0, 120.0);
        ramp.tmin = -0.1f;
        ramp.tmax = 0.3f;
        ramp.applyBaselineCorrection(std::pair<float, float>(-0.1f, 0.0f));
        MNE_COMPARE(ramp.data(0, 0), -15.0);

        std::string avePath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(avePath))) {
            MNE_SKIP("Sample evoked file not found");
        }
        EvokedSet es = read_evokeds(avePath).value();
        if (es.evoked.empty()) {
            MNE_SKIP("Failed to read evoked set");
        }

        Evoked ev = es.evoked[0];
        std::shared_ptr<EpochData> epoch(new EpochData());
        epoch->data = ev.data;
        epoch->tmin = ev.times(0);
        epoch->tmax = ev.times(ev.times.size() - 1);
        epoch->bReject = false;

        MNE_VERIFY(epoch->data.rows() > 0);
        MNE_VERIFY(epoch->data.cols() > 0);

        epoch->applyBaselineCorrection(std::pair<float, float>(epoch->tmin, 0.0f));
    }

    //=========================================================================
    // ForwardClusterInfo
    //=========================================================================
    void clusterInfo_basic()
    {
        ForwardClusterInfo ci;
        ci.clusterVertnos.push_back(index_range<VertexIndex>(5));
        ci.clusterVertnos.push_back(make_indices<VertexIndex>(std::vector<int>{10, 11, 12}));
        MNE_COMPARE(ci.clusterVertnos.size(), 2);

        ci.clusterVertnos.clear();
        MNE_COMPARE(ci.clusterVertnos.size(), 0);
    }

    //=========================================================================
    // SourceEstimate — extended (reduce, clear, copy)
    //=========================================================================
    void sourceEstimate_copyCtor()
    {
        MatrixXd data = MatrixXd::Random(50, 5);
        VectorXi vertices(50);
        for (int i = 0; i < 50; ++i)
            vertices(i) = i;
        SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

        SourceEstimate copy(stc);
        MNE_VERIFY(!copy.empty());
        MNE_COMPARE(copy.data.rows(), 50);
        MNE_COMPARE(copy.data.cols(), 5);
    }

    void sourceEstimate_reduce()
    {
        MatrixXd data = MatrixXd::Random(50, 10);
        VectorXi vertices(50);
        for (int i = 0; i < 50; ++i)
            vertices(i) = i;
        SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);

        SourceEstimate reduced = stc.reduce(2, 5);
        MNE_COMPARE(reduced.data.cols(), 5);
    }

    void sourceEstimate_clear()
    {
        MatrixXd data = MatrixXd::Random(10, 5);
        VectorXi vertices(10);
        for (int i = 0; i < 10; ++i)
            vertices(i) = i;
        SourceEstimate stc(data, make_indices<VertexIndex>(vertices), 0.0f, 0.001f);
        MNE_VERIFY(!stc.empty());

        stc.clear();
        // After clear, data is reset to empty matrix
        MNE_COMPARE(stc.data.rows(), 0);
        MNE_COMPARE(stc.vertices.size(), 0);
    }

    //=========================================================================
    // SourceSpaces — additional coverage (transform, find_hemi)
    //=========================================================================
    void sourceSpace_readAndTransform()
    {
        std::string srcPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcPath)))
            MNE_SKIP("Source space file not found");
        SourceSpaces ss(srcPath);
        MNE_VERIFY(!ss.empty());

        // Test hemisphere IDs
        for (int i = 0; i < ss.size(); ++i) {
            MNE_VERIFY(ss[i].id == FIFFV_MNE_SURF_LEFT_HEMI || ss[i].id == FIFFV_MNE_SURF_RIGHT_HEMI);
        }
    }

    //=========================================================================
    // Forward — additional coverage
    //=========================================================================
    void fwd_clusterForward()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward solution file not found");
        Forward fwd(fwdPath);
        if (fwd.empty())
            MNE_SKIP("Failed to read forward solution");

        // Test pick_types for EEG only
        Forward fwdEeg = fwd.pick_types(false, true);
        MNE_VERIFY(fwdEeg.sol.data.rows() > 0);

        // Test nchan, nsource accessors
        MNE_VERIFY(fwd.nchan > 0);
        MNE_VERIFY(fwd.nsource > 0);

        // Test isClustered
        MNE_VERIFY(!fwd.isClustered());
    }

    void fwd_prepareForward()
    {
        // Tests prepare_forward with a small synthetic forward
        int nSensors = 10;
        int nSources = 6; // 2 sources with 3 orientations each

        Forward fwd;
        fwd.source_ori = FIFFV_MNE_FREE_ORI;
        fwd.coord_frame = FIFFV_COORD_HEAD;
        fwd.nsource = 2;
        fwd.nchan = nSensors;

        NamedMatrix solData;
        solData.data = MatrixXd::Random(nSensors, nSources);
        solData.nrow = nSensors;
        solData.ncol = nSources;
        for (int i = 0; i < nSensors; ++i)
            solData.row_names.push_back(std::format("CH{}", i));
        fwd.sol = solData;

        Info info;
        info.nchan = nSensors;
        for (int i = 0; i < nSensors; ++i) {
            ChannelInfo ch;
            ch.ch_name = std::format("CH{}", i);
            ch.kind = FIFFV_MEG_CH;
            ch.unit = FIFF_UNIT_T;
            ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
            ch.range = 1.0;
            ch.cal = 1.0;
            info.chs.push_back(ch);
            info.ch_names.push_back(ch.ch_name);
        }

        // Test restrict_gain_matrix
        MatrixXd gain = fwd.sol.data;
        Forward::restrict_gain_matrix(gain, info);
        MNE_COMPARE(gain.rows(), nSensors);
    }

    //=========================================================================
    // InverseOperator — extended coverage
    //=========================================================================
    void invOp_readFromFile()
    {
        std::string invPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-oct-6-meg-inv.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            // Try MNE sample data
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            // Try fixed orientation variant
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-fixed-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath)))
            MNE_SKIP("Inverse operator file not found");
        InverseOperator inv(invPath);

        // Verify construction loaded data
        MNE_VERIFY(inv.noise_cov.data.rows() > 0);
    }

    //=========================================================================
    // Epochs — coverage
    //=========================================================================
    void epochDataList_basic()
    {
        Epochs list;
        MNE_VERIFY(list.empty());

        std::shared_ptr<EpochData> epoch(new EpochData());
        epoch->data = MatrixXd::Random(5, 10);
        epoch->tmin = 0.0;
        epoch->tmax = 0.01f;
        epoch->bReject = false;

        list.push_back(epoch);
        MNE_COMPARE(list.size(), 1);
    }

    //=========================================================================
    // Label — coverage
    //=========================================================================
    void fsLabel_defaultCtor()
    {
        Label label;
        MNE_COMPARE(label.label_id, -1);
    }

    void fsLabel_readFromFile()
    {
        // Try to find a label file
        std::string labelPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/label/lh.aparc.a2009s.annot";
        // Labels in the test data might be annotation files, try a regular label
        const char* mneData = std::getenv("MNE_DATA"); // NOLINT(concurrency-mt-unsafe): read-only, no setenv here
        std::string labelPath2 = mneData != nullptr ? mneData : "";
        if (labelPath2.empty())
            labelPath2 = mne::test::home_path() + "/mne_data/MNE-sample-data";
        std::string lhLabel = labelPath2 + "/subjects/sample/label/lh.BA1.label";
        if (std::filesystem::exists(mne::path_from_utf8(lhLabel))) {
            Label label;
            Label::read(lhLabel, label);
            MNE_VERIFY(label.vertices.size() > 0);
            MNE_VERIFY(label.hemi == 0); // left hemisphere
        }
    }

    //=========================================================================
    // FreeSurferSurface — coverage
    //=========================================================================
    void fsSurface_defaultCtor()
    {
        FreeSurferSurface surf;
        MNE_COMPARE(surf.rr().rows(), 0);
    }

    //=========================================================================
    // FreeSurferAnnotation — coverage
    //=========================================================================
    void fsAnnotation_defaultCtor()
    {
        FreeSurferAnnotation annot;
        MNE_VERIFY(annot.empty());
    }

    void fsAnnotation_readFromFile()
    {
        std::string annotPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/label/lh.aparc.annot";
        if (!std::filesystem::exists(mne::path_from_utf8(annotPath)))
            MNE_SKIP("Annotation file not found");
        FreeSurferAnnotation annot;
        FreeSurferAnnotation::read(annotPath, annot);
        MNE_VERIFY(!annot.empty());
    }

    void fsAnnotationSet_defaultCtor()
    {
        FreeSurferAnnotationSet aset;
        MNE_VERIFY(aset.empty());
    }

    //=========================================================================
    // NamedMatrix — additional coverage
    //=========================================================================
    void namedMatrix_construction()
    {
        NamedMatrix nm;
        MNE_COMPARE(nm.nrow, -1);
        MNE_COMPARE(nm.ncol, -1);
        MNE_VERIFY(nm.data.rows() == 0);

        // Build a populated named matrix
        nm.nrow = 3;
        nm.ncol = 4;
        nm.data = MatrixXd::Random(3, 4);
        for (int i = 0; i < 3; ++i)
            nm.row_names.push_back(std::format("r{}", i));
        for (int j = 0; j < 4; ++j)
            nm.col_names.push_back(std::format("c{}", j));

        MNE_COMPARE(nm.row_names.size(), 3);
        MNE_COMPARE(nm.col_names.size(), 4);

        // Copy constructor
        NamedMatrix nm2(nm);
        MNE_COMPARE(nm2.nrow, 3);
        MNE_COMPARE(nm2.ncol, 4);
        MNE_COMPARE(nm2.data.rows(), 3);
        MNE_COMPARE(nm2.data.cols(), 4);
        MNE_COMPARE(nm2.row_names.size(), 3);
    }

    void namedMatrix_transpose()
    {
        NamedMatrix nm;
        nm.nrow = 2;
        nm.ncol = 3;
        nm.data = MatrixXd::Random(2, 3);
        nm.row_names.push_back("r0");
        nm.row_names.push_back("r1");
        nm.col_names.push_back("c0");
        nm.col_names.push_back("c1");
        nm.col_names.push_back("c2");

        nm.transpose_named_matrix();
        MNE_COMPARE(nm.nrow, 3);
        MNE_COMPARE(nm.ncol, 2);
        MNE_COMPARE(nm.row_names.size(), 3);
        MNE_COMPARE(nm.col_names.size(), 2);
        MNE_COMPARE(nm.row_names[0], std::string("c0"));
        MNE_COMPARE(nm.col_names[0], std::string("r0"));
    }

    //=========================================================================
    // SourceSpace — factory and operations
    //=========================================================================
    void sourceSpace_createFactory()
    {
        auto sp = SourceSpace::create_source_space(100);
        MNE_VERIFY(sp != nullptr);
        MNE_COMPARE(sp->np, 100);
        MNE_COMPARE(sp->nuse, 0);
    }

    void sourceSpace_enableAllSources()
    {
        auto sp = SourceSpace::create_source_space(50);
        sp->enable_all_sources();
        MNE_COMPARE(sp->nuse, 50);
        MNE_COMPARE(sp->inuse.size(), 50);
        MNE_COMPARE(sp->vertno.size(), 50);
        for (int i = 0; i < 50; ++i) {
            MNE_COMPARE(sp->inuse(i), 1);
            MNE_COMPARE(sp->vertno[i].value(), i);
        }
    }

    void sourceSpace_isLeftHemi()
    {
        SourceSpace sp(10);
        sp.rr = MatrixX3f::Zero(10, 3);
        // All x < 0 → left hemisphere
        for (int i = 0; i < 10; ++i)
            sp.rr(i, 0) = -0.05f;
        MNE_COMPARE(sp.is_left_hemi(), 1);

        // All x > 0 → right hemisphere
        for (int i = 0; i < 10; ++i)
            sp.rr(i, 0) = 0.05f;
        MNE_COMPARE(sp.is_left_hemi(), 0);
    }

    void sourceSpace_updateInuseAndRearrange()
    {
        auto sp = SourceSpace::create_source_space(10);
        sp->enable_all_sources();
        MNE_COMPARE(sp->nuse, 10);

        // Deselect some
        VectorXi newInuse = VectorXi::Zero(10);
        newInuse(0) = 1;
        newInuse(3) = 1;
        newInuse(7) = 1;
        sp->update_inuse(newInuse);
        MNE_COMPARE(sp->nuse, 3);

        sp->rearrange_source_space();
        MNE_COMPARE(sp->vertno.size(), 3);
        MNE_COMPARE(sp->vertno[0].value(), 0);
        MNE_COMPARE(sp->vertno[1].value(), 3);
        MNE_COMPARE(sp->vertno[2].value(), 7);
    }

    void sourceSpaces_appendAndAccess()
    {
        SourceSpaces ss;
        MNE_VERIFY(ss.empty());

        SourceSpace lh(5);
        lh.id = FIFFV_MNE_SURF_LEFT_HEMI;
        lh.rr = MatrixX3f::Zero(5, 3);
        for (int i = 0; i < 5; ++i)
            lh.rr(i, 0) = -0.05f;

        SourceSpace rh(5);
        rh.id = FIFFV_MNE_SURF_RIGHT_HEMI;
        rh.rr = MatrixX3f::Zero(5, 3);
        for (int i = 0; i < 5; ++i)
            rh.rr(i, 0) = 0.05f;

        ss.append(lh);
        ss.append(rh);
        MNE_COMPARE(ss.size(), 2);
        MNE_VERIFY(!ss.empty());

        MNE_COMPARE(ss[0].id, FIFFV_MNE_SURF_LEFT_HEMI);
        MNE_COMPARE(ss[1].id, FIFFV_MNE_SURF_RIGHT_HEMI);
    }

    //=========================================================================
    // Forward — write/read roundtrip + to_fixed_ori
    //=========================================================================
    void fwd_writeReadRoundtrip()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward solution file not found");

        Forward fwdOrig(fwdPath);
        if (fwdOrig.empty())
            MNE_SKIP("Failed to read forward solution");

        mne::TemporaryDirectory dir;
        const std::filesystem::path path = dir.file_path("round-trip-fwd.fif");
        MNE_VERIFY(fwdOrig.write(path));
        const Forward fwdRead(path);
        MNE_VERIFY(!fwdRead.empty());
        MNE_COMPARE(fwdRead.nchan, fwdOrig.nchan);
        MNE_COMPARE(fwdRead.nsource, fwdOrig.nsource);
    }

    void fwd_toFixedOri()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward solution file not found");

        Forward fwd(fwdPath);
        if (fwd.empty())
            MNE_SKIP("Failed to read forward solution");

        MNE_VERIFY(!fwd.isFixedOrient());

        // to_fixed_ori requires surface-oriented source space
        // If it cannot convert, it prints a warning and does nothing — verify at least it doesn't crash
        fwd.to_fixed_ori();

        // The test data may or may not be surface-oriented, so just verify the call works
        // (coverage is the goal, not necessarily changing orientation)
    }

    void fwd_computeOrientPrior()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward solution file not found");

        Forward fwd(fwdPath);
        if (fwd.empty())
            MNE_SKIP("Failed to read forward solution");

        Covariance orientPrior = fwd.compute_orient_prior(0.2f);
        MNE_VERIFY(orientPrior.data.rows() > 0);
    }

    //=========================================================================
    // InverseOperator — prepare and write
    //=========================================================================
    void invOp_prepareAndKernel()
    {
        std::string invPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-oct-6-meg-inv.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-fixed-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath)))
            MNE_SKIP("Inverse operator file not found");

        InverseOperator invOp(invPath);
        MNE_VERIFY(invOp.noise_cov.data.rows() > 0);

        // Prepare inverse operator
        float lambda2 = 1.0f / 9.0f;
        InverseOperator prepared = invOp.prepare_inverse_operator(1, lambda2, false, false);
        MNE_VERIFY(prepared.eigen_leads.data.rows() > 0);
    }

    void invOp_writeReadRoundtrip()
    {
        std::string invPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-oct-6-meg-inv.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath))) {
            invPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-fixed-inv.fif";
        }
        if (!std::filesystem::exists(mne::path_from_utf8(invPath)))
            MNE_SKIP("Inverse operator file not found");

        const InverseOperator invOp(invPath);

        mne::TemporaryDirectory dir;
        const std::filesystem::path path = dir.file_path("round-trip-inv.fif");
        MNE_VERIFY(invOp.write(path));
        const InverseOperator invRead(path);

        // Comparing only nsource would pass even if every other field were
        // lost. The unit in particular used to be dropped, because the writer
        // never emitted FIFF_MNE_INVERSE_SOURCE_UNIT, so an operator that
        // passed through MNE-CPP came out of mne-python with units of None.
        MNE_COMPARE(invRead.nsource, invOp.nsource);
        MNE_COMPARE(invRead.nchan, invOp.nchan);
        MNE_COMPARE(invRead.coord_frame, invOp.coord_frame);
        MNE_COMPARE(invRead.source_ori, invOp.source_ori);
        MNE_COMPARE(invRead.methods, invOp.methods);
        MNE_COMPARE(invRead.units, invOp.units);
        MNE_COMPARE(invRead.src.size(), invOp.src.size());
        MNE_COMPARE(invRead.projs.size(), invOp.projs.size());

        MNE_COMPARE(invRead.sing.size(), invOp.sing.size());
        MNE_VERIFY(invRead.sing.isApprox(invOp.sing, 1e-5f));
        MNE_VERIFY(invRead.source_nn.isApprox(invOp.source_nn, 1e-5f));
        MNE_VERIFY(invRead.eigen_fields.data.isApprox(invOp.eigen_fields.data, 1e-5f));
        MNE_VERIFY(invRead.eigen_leads.data.isApprox(invOp.eigen_leads.data, 1e-5f));
    }

    //=========================================================================
    // MNE global / MNE wrapper (0% coverage files)
    //=========================================================================

    void mneGlobal_buildInfo()
    {
        const char* dt = mne::build_date_time();
        MNE_VERIFY(dt != nullptr && dt[0] != '\0');

        const char* hash = mne::build_hash();
        MNE_VERIFY(hash != nullptr);
    }

    void mne_setupCompensators()
    {
        // Load raw data file
        std::string rawPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawPath)))
            MNE_SKIP("sample_audvis_raw.fif not found");

        Raw raw = read_raw_fif(rawPath).value();
        MNE_VERIFY(raw.info.ch_names.size() > 0);

        // activate_projections activates the projectors and builds the operator
        MNE_VERIFY(raw.activate_projections() > 0);
        MNE_COMPARE(raw.proj.rows(), static_cast<Eigen::Index>(raw.info.nchan));
        for (int k = 0; k < std::ssize(raw.info.projs); ++k) {
            MNE_VERIFY(raw.info.projs[k].active);
        }

        // Neuromag data has no CTF compensation: grade 0 is a no-op, another grade cannot be made
        MNE_VERIFY(raw.apply_gradient_compensation(0));
        MNE_COMPARE(raw.apply_gradient_compensation(1).error().code, mne::ErrorCode::Format);
    }

    void mne_combineXyz()
    {
        // combine_xyz takes a vector of length 3*nsrc, returns nsrc values
        // It computes x^2 + y^2 + z^2 for each triplet (NOT sqrt)
        const double vec[]{1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
        const auto result = mne::Linalg::combine_xyz(vec);
        MNE_COMPARE(result.size(), std::size_t{2});
        double exp0 = 1.0 + 4.0 + 9.0;    // 14
        double exp1 = 16.0 + 25.0 + 36.0; // 77
        MNE_VERIFY(std::abs(result[0] - exp0) < 1e-10);
        MNE_VERIFY(std::abs(result[1] - exp1) < 1e-10);
    }

    void mne_makeBlockDiag()
    {
        // make_block_diag splits columns into blocks of n columns each
        const double values[]{1, 3, 2, 4, 5, 7, 6, 8};
        const auto blocks = mne::Linalg::make_block_diag(mne::MatrixView<const double>(values, 2, 4), 2);
        MNE_COMPARE(blocks.extent(0), std::size_t{4});
        MNE_COMPARE(blocks.extent(1), std::size_t{4});
        // Exactly two entries per column, all in the diagonal 2x2 blocks.
        MNE_VERIFY(std::ranges::equal(blocks.outer_starts(), std::array{0, 2, 4, 6, 8}));
        MNE_VERIFY(std::ranges::equal(blocks.inner_indices(), std::array{0, 1, 0, 1, 2, 3, 2, 3}));
        MNE_VERIFY(std::ranges::equal(blocks.values(), values));
    }

    //=========================================================================
    // SourceSpaces writeToStream / readFromStream roundtrip
    //=========================================================================

    void sourceSpaces_writeReadRoundtrip()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward file not found");

        Forward fwd(fwdPath);
        MNE_VERIFY(fwd.src.size() >= 2);

        // mne.write_source_spaces round trip
        mne::TemporaryDirectory dir;
        const std::filesystem::path path = dir.file_path("round-trip-src.fif");
        MNE_VERIFY(fwd.src.write(path));
        const SourceSpaces back = SourceSpaces::read(path, false).value();
        MNE_COMPARE(back.size(), fwd.src.size());
        MNE_COMPARE(back[0].nuse, fwd.src[0].nuse);
        MNE_VERIFY(back.get_vertno()[1] == fwd.src.get_vertno()[1]);
        MNE_COMPARE(SourceSpaces::read(path.parent_path() / "missing-src.fif").error().code, mne::ErrorCode::Io);
    }

    void sourceSpaces_getVertno()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward file not found");

        Forward fwd(fwdPath);

        std::vector<std::vector<VertexIndex>> vertno = fwd.src.get_vertno();
        MNE_COMPARE(vertno.size(), fwd.src.size());
        for (int i = 0; i < std::ssize(vertno); ++i) {
            MNE_VERIFY(vertno[i].size() > 0);
        }
    }

    void sourceSpaces_findHemi()
    {
        std::string fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            fwdPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdPath)))
            MNE_SKIP("Forward file not found");

        Forward fwd(fwdPath);
        MNE_VERIFY(fwd.src.size() >= 2);

        // find_source_space_hemi identifies hemisphere ID
        std::int32_t hemi = fwd.src[0].find_source_space_hemi();
        MNE_VERIFY(hemi == FIFFV_MNE_SURF_LEFT_HEMI || hemi == FIFFV_MNE_SURF_RIGHT_HEMI);
    }

    //=========================================================================
    // EvokedSet additional coverage
    //=========================================================================

    void evokedSet_readAndPickChannels()
    {
        // Read the evoked set
        std::string avePath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(avePath)))
            MNE_SKIP("sample_audvis-ave.fif not found");

        EvokedSet evokedSet = read_evokeds(avePath).value();
        MNE_VERIFY(evokedSet.evoked.size() > 0);

        // Test pick_channels with include list
        StringList include;
        if (evokedSet.info.ch_names.size() >= 3) {
            include.assign(evokedSet.info.ch_names.begin(), evokedSet.info.ch_names.begin() + 3);
        }
        EvokedSet picked = evokedSet.pick_channels(include);
        MNE_COMPARE(picked.info.ch_names.size(), 3);
        MNE_COMPARE(picked.evoked.size(), evokedSet.evoked.size());
    }

    void evokedSet_save()
    {
        std::string avePath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(avePath)))
            MNE_SKIP("sample_audvis-ave.fif not found");

        EvokedSet evokedSet = read_evokeds(avePath).value();

        // Save to temp file
        mne::TemporaryDirectory scratch;
        std::string tmpPath = mne::utf8_from_path(scratch.file_path("test_evoked_set_save.fif"));
        MNE_VERIFY(write_evokeds(tmpPath, evokedSet));

        // Read back and verify
        EvokedSet readBack = read_evokeds(tmpPath).value();
        MNE_COMPARE(readBack.evoked.size(), evokedSet.evoked.size());

        std::filesystem::remove(mne::path_from_utf8(tmpPath));
    }

    void evokedSet_clear()
    {
        EvokedSet evokedSet;
        evokedSet.clear();
        MNE_COMPARE(evokedSet.evoked.size(), 0);
    }

    //=========================================================================
    // Projection additional coverage
    //=========================================================================

    void fiffProj_constructorWithData()
    {
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 3;
        data.row_names.push_back("vec1");
        data.col_names.push_back("MEG 001");
        data.col_names.push_back("MEG 002");
        data.col_names.push_back("MEG 003");
        data.data = MatrixXd(1, 3);
        data.data << 0.577, 0.577, 0.577;

        Projection proj(FIFFV_PROJ_ITEM_FIELD, true, "Test SSP", data);
        MNE_COMPARE(proj.kind, static_cast<fiff_int_t>(FIFFV_PROJ_ITEM_FIELD));
        MNE_VERIFY(proj.active);
        MNE_COMPARE(proj.desc, std::string("Test SSP"));
    }

    void fiffProj_copyCtor()
    {
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 2;
        data.row_names.push_back("v1");
        data.col_names.push_back("ch1");
        data.col_names.push_back("ch2");
        data.data = MatrixXd(1, 2);
        data.data << 1.0, 0.0;

        Projection proj(FIFFV_PROJ_ITEM_FIELD, false, "CopyTest", data);
        Projection copy(proj);
        MNE_COMPARE(copy.kind, proj.kind);
        MNE_COMPARE(copy.active, proj.active);
        MNE_COMPARE(copy.desc, proj.desc);
    }

    void fiffProj_activateProjs()
    {
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 2;
        data.row_names.push_back("v1");
        data.col_names.push_back("ch1");
        data.col_names.push_back("ch2");
        data.data = MatrixXd(1, 2);
        data.data << 1.0, 0.0;

        std::vector<Projection> projs;
        projs.push_back(Projection(FIFFV_PROJ_ITEM_FIELD, false, "P1", data));
        projs.push_back(Projection(FIFFV_PROJ_ITEM_FIELD, false, "P2", data));

        MNE_VERIFY(!projs[0].active);
        MNE_VERIFY(!projs[1].active);
        Projection::activate_projs(projs);
        MNE_VERIFY(projs[0].active);
        MNE_VERIFY(projs[1].active);
    }

    void fiffProj_makeProjector()
    {
        // Create a simple projection vector and make a projector matrix
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 3;
        data.row_names.push_back("v1");
        data.col_names.push_back("ch1");
        data.col_names.push_back("ch2");
        data.col_names.push_back("ch3");
        data.data = MatrixXd(1, 3);
        data.data << 1.0, 0.0, 0.0;

        std::vector<Projection> projs;
        projs.push_back(Projection(FIFFV_PROJ_ITEM_FIELD, true, "TestProj", data));

        StringList ch_names{"ch1", "ch2", "ch3"};
        MatrixXd proj;
        fiff_int_t nproj = Projection::make_projector(projs, ch_names, proj);
        MNE_VERIFY(nproj >= 0);
        if (nproj > 0) {
            MNE_COMPARE(proj.rows(), static_cast<Eigen::Index>(3));
            MNE_COMPARE(proj.cols(), static_cast<Eigen::Index>(3));
        }
    }

    //=========================================================================
    // EvokedValues coverage
    //=========================================================================

    void measDataSet_construction()
    {
        detail::EvokedValues ds;
        MNE_COMPARE(ds.np, 0);
        MNE_COMPARE(ds.nave, 1);
        MNE_COMPARE(ds.data.size(), Index(0));
    }

    void measDataSet_getValuesAtTime()
    {
        detail::EvokedValues ds;
        ds.np = 5;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f; // 10 Hz: times 0.0, 0.1, 0.2, 0.3, 0.4

        // data layout is [np x nchan] — samples as rows, channels as columns
        ds.data = MatrixXf(5, 3);
        ds.data << 1, 10, 100,
            2, 20, 200,
            3, 30, 300,
            4, 40, 400,
            5, 50, 500;

        VectorXf values(3);

        // Point query at time=0.2, integ=0 → single sample at index 2
        int ok = ds.values_at_time(0.2f, 0.0f, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(values[0] - 3.0f) < 1e-5f);
        MNE_VERIFY(std::abs(values[1] - 30.0f) < 1e-5f);
        MNE_VERIFY(std::abs(values[2] - 300.0f) < 1e-5f);

        // Like MNE-C, a shorter output picks the first channels; a longer one is refused, not overrun
        VectorXf first(2);
        MNE_COMPARE(ds.values_at_time(0.2f, 0.0f, false, first), 0);
        MNE_COMPARE(first, Eigen::Vector2f(3.0f, 30.0f));
        VectorXf longer = VectorXf::Constant(4, -7.0f);
        mne::LogCapture log;
        MNE_COMPARE(ds.values_at_time(0.2f, 0.0f, false, longer), -1);
        MNE_COMPARE(log.count(mne::Log::Level::Warning, "values"), 1);
        MNE_VERIFY((longer.array() == -7.0f).all());
    }

    void measDataSet_getValuesAtTimeAbsInteg()
    {
        detail::EvokedValues ds;
        ds.np = 4;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f;

        // data layout [np x nch]
        ds.data = MatrixXf(4, 2);
        ds.data << -1, -10,
            2, 20,
            -3, -30,
            4, 40;

        VectorXf values(2);

        // Query with use_abs=true, integ=0.3 → integration over multiple samples
        int ok = ds.values_at_time(0.15f, 0.3f, true, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(values[0] > 0.0f);
        MNE_VERIFY(values[1] > 0.0f);
    }

    void measDataSet_getValuesFromChannelData()
    {
        // Set up a simple 2-channel, 5-sample dataset
        int nch = 2;
        int nsamp = 5;
        float tmin = 0.0f;
        float sfreq = 10.0f; // tstep = 0.1

        Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> data(nch, nsamp);
        data << 1.0f, 2.0f, 3.0f, 4.0f, 5.0f,
            10.0f, 20.0f, 30.0f, 40.0f, 50.0f;

        Eigen::VectorXf values(nch);
        int ok = detail::EvokedValues::values_from_channel_data(0.2f, 0.0f, data, tmin, sfreq, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(values[0] - 3.0f) < 1e-5f);
        MNE_VERIFY(std::abs(values[1] - 30.0f) < 1e-5f);

        // An output vector that does not hold one value per channel is refused, not overrun
        for (const int size : {nch - 1, nch + 1}) {
            Eigen::VectorXf wrong = Eigen::VectorXf::Constant(size, -7.0f);
            mne::LogCapture log;
            MNE_COMPARE(detail::EvokedValues::values_from_channel_data(0.2f, 0.0f, data, tmin, sfreq, false, wrong), -1);
            MNE_COMPARE(log.count(mne::Log::Level::Warning, "values"), 1);
            MNE_VERIFY((wrong.array() == -7.0f).all());
        }
    }

    //=========================================================================
    // Events coverage (ascii roundtrip + num_events + is_empty)
    //=========================================================================

    void fiffEvents_emptyConstruction()
    {
        Events ev;
        MNE_VERIFY(ev.empty());
        MNE_COMPARE(ev.num_events(), 0);
    }

    void fiffEvents_asciiRoundtrip()
    {
        // Create events matrix: N x 3 (sample, prev, event_id)
        MatrixXi evMat(3, 3);
        evMat << 100, 0, 1,
            200, 0, 2,
            300, 0, 1;

        Events evWrite;
        evWrite.events = evMat;
        MNE_VERIFY(!evWrite.empty());
        MNE_COMPARE(evWrite.num_events(), 3);

        mne::TemporaryDirectory dir;
        const std::string path = mne::utf8_from_path(dir.file_path("events.eve"));
        MNE_VERIFY(write_events_ascii(path, evWrite, 1000.0f).has_value());
        MNE_VERIFY(read_events_ascii(path).value().events == evMat);
    }

    void fiffEvents_fifRoundtrip()
    {
        MatrixXi evMat(2, 3);
        evMat << 500, 0, 3,
            600, 0, 4;

        Events evWrite;
        evWrite.events = evMat;

        mne::TemporaryDirectory dir;
        const std::string path = mne::utf8_from_path(dir.file_path("events-eve.fif"));
        MNE_VERIFY(write_events_fif(path, evWrite).has_value());
        MNE_VERIFY(read_events_fif(path).value().events == evMat);
    }

    //=========================================================================
    // EvokedValues::values_at_time — interpolation branch (f1 < 1.0)
    //=========================================================================

    void measDataSet_getValuesAtTimeInterp()
    {
        detail::EvokedValues ds;
        ds.np = 10;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f; // sfreq = 10 Hz

        // data [np x nch], 1 channel
        ds.data = MatrixXf(10, 1);
        for (int i = 0; i < 10; ++i)
            ds.data(i, 0) = static_cast<float>(i * 10); // 0,10,20,...,90

        VectorXf values(1);
        float& value = values[0];
        // time=0.15 → s1=1.5, n1=1, f1=0.5 — interpolates between sample 1 (10) and 2 (20)
        int ok = ds.values_at_time(0.15f, 0.0f, false, values);
        MNE_COMPARE(ok, 0);
        // expected: 0.5 * 10 + 0.5 * 20 = 15
        MNE_VERIFY(std::abs(value - 15.0f) < 1e-4f);
    }

    void measDataSet_getValuesAtTimeInterpUseAbs()
    {
        detail::EvokedValues ds;
        ds.np = 10;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f;

        ds.data = MatrixXf(10, 1);
        for (int i = 0; i < 10; ++i)
            ds.data(i, 0) = static_cast<float>((i % 2 == 0) ? -10 : 10);

        VectorXf values(1);
        float& value = values[0];
        // time = 0.05 → s1=0.5, n1=0, f1=0.5
        // data[0] = -10, data[1] = 10
        // use_abs: 0.5 * abs(-10) + 0.5 * abs(10) = 10
        int ok = ds.values_at_time(0.05f, 0.0f, true, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value - 10.0f) < 1e-4f);

        // without use_abs: 0.5 * (-10) + 0.5 * 10 = 0
        ok = ds.values_at_time(0.05f, 0.0f, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value - 0.0f) < 1e-4f);
    }

    //=========================================================================
    // EvokedValues::values_at_time — last sample snap (n1 == np-1)
    //=========================================================================

    void measDataSet_getValuesAtTimeLastSample()
    {
        detail::EvokedValues ds;
        ds.np = 5;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f;

        ds.data = MatrixXf(5, 1);
        ds.data << 1.0f, 2.0f, 3.0f, 4.0f, 5.0f;

        VectorXf values(1);
        float& value = values[0];
        // time=0.4 → s1=4.0, n1=4=np-1, f1=1.0 → snaps to sample 4
        int ok = ds.values_at_time(0.4f, 0.0f, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value - 5.0f) < 1e-4f);
    }

    //=========================================================================
    // EvokedValues::values_at_time — out of range
    //=========================================================================

    void measDataSet_getValuesAtTimeOutOfRange()
    {
        detail::EvokedValues ds;
        ds.np = 5;
        ds.tmin = 0.0f;
        ds.tstep = 0.1f;
        ds.data = MatrixXf(5, 1);
        ds.data << 1, 2, 3, 4, 5;

        VectorXf values(1);
        // time = -0.5 → n1 = -5 → out of range
        int ok = ds.values_at_time(-0.5f, 0.0f, false, values);
        MNE_VERIFY(ok != 0);
    }

    //=========================================================================
    // EvokedValues::values_at_time — integration (n2 < n1, within one sample)
    //=========================================================================

    void measDataSet_getValuesAtTimeIntegWithinSample()
    {
        detail::EvokedValues ds;
        ds.np = 10;
        ds.tmin = 0.0f;
        ds.tstep = 0.01f; // sfreq = 100

        ds.data = MatrixXf(10, 1);
        for (int i = 0; i < 10; ++i)
            ds.data(i, 0) = static_cast<float>(i);

        VectorXf values(1);
        float& value = values[0];
        // time = 0.055, integ = 0.005
        // sfreq*integ = 100*0.005 = 0.5, |0.5| >= 0.05, so multi-sample path
        // s1 = 100*(0.055 - 0.0025) = 5.25
        // s2 = 100*(0.055 + 0.0025) = 5.75
        // n1 = ceil(5.25) = 6, n2 = floor(5.75) = 5
        // n2 < n1: within one sample interval
        // floored n1 = 5, f1 = 5.25-5 = 0.25, f2 = 5.75-5 = 0.75
        // sum = 0.5 * ((0.25+0.75)*data[6] + (2-0.25-0.75)*data[5])
        //     = 0.5 * (1.0*6 + 1.0*5) = 5.5
        int ok = ds.values_at_time(0.055f, 0.005f, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value - 5.5f) < 1e-3f);
    }

    //=========================================================================
    // EvokedValues::values_at_time — integration multi-sample (n2 > n1)
    //=========================================================================

    void measDataSet_getValuesAtTimeIntegMultiSample()
    {
        detail::EvokedValues ds;
        ds.np = 10;
        ds.tmin = 0.0f;
        ds.tstep = 0.01f; // sfreq = 100

        ds.data = MatrixXf(10, 1);
        for (int i = 0; i < 10; ++i)
            ds.data(i, 0) = static_cast<float>(i);

        VectorXf values(1);
        float& value = values[0];
        // time = 0.05, integ = 0.05
        // sfreq*integ = 100*0.05 = 5.0, |5.0| >= 0.05
        // s1 = 100*(0.05 - 0.025) = 2.5
        // s2 = 100*(0.05 + 0.025) = 7.5
        // n1 = ceil(2.5) = 3, n2 = floor(7.5) = 7
        // f1 = n1 - s1 = 3 - 2.5 = 0.5
        // f2 = s2 - n2 = 7.5 - 7 = 0.5
        // n2 > n1: multi-sample trapezoid
        // sum = 0.5*data[3] + data[4] + data[5] + data[6] + 0.5*data[7]
        //     = 0.5*3 + 4 + 5 + 6 + 0.5*7 = 1.5 + 4 + 5 + 6 + 3.5 = 20
        // width = n2-n1 = 4
        // f1 edge: 0.5*0.5*(0.5*data[2] + 1.5*data[3]) = 0.25*(1+4.5)=1.375
        // f2 edge: 0.5*0.5*(0.5*data[8] + 1.5*data[7]) = 0.25*(4+10.5)=3.625
        // total sum = 20 + 1.375 + 3.625 = 25
        // total width = 4 + 0.5 + 0.5 = 5
        // result = 25/5 = 5.0
        int ok = ds.values_at_time(0.05f, 0.05f, false, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value - 5.0f) < 1e-3f);
    }

    void measDataSet_getValuesAtTimeIntegMultiSampleUseAbs()
    {
        detail::EvokedValues ds;
        ds.np = 10;
        ds.tmin = 0.0f;
        ds.tstep = 0.01f; // sfreq = 100

        ds.data = MatrixXf(10, 1);
        for (int i = 0; i < 10; ++i)
            ds.data(i, 0) = static_cast<float>((i % 2 == 0) ? -i : i);
        // data: 0, 1, -2, 3, -4, 5, -6, 7, -8, 9

        VectorXf values(1);
        float& value = values[0];
        // Same integration window but with use_abs=true
        // This exercises the use_abs branches in the multi-sample path
        int ok = ds.values_at_time(0.05f, 0.05f, true, values);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(value > 0.0f); // Should be positive since we take abs
    }

    //=========================================================================
    // EvokedValues::values_from_channel_data — interpolation branch
    //=========================================================================

    void measDataSet_channelDataInterp()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>(i * 10); // 0,10,...,90
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        // time=0.15, sfreq=10 → s1=1.5, n1=1, f1=0.5 → interp sample 1 and 2
        int ok = detail::EvokedValues::values_from_channel_data(
            0.15f, 0.0f, data, 0.0f, 10.0f, false, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value[0] - 15.0f) < 1e-4f);
    }

    void measDataSet_channelDataInterpUseAbs()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>((i % 2 == 0) ? -10 : 10);
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        // time=0.05, sfreq=10 → interp between sample 0 and 1
        int ok = detail::EvokedValues::values_from_channel_data(
            0.05f, 0.0f, data, 0.0f, 10.0f, true, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value[0] - 10.0f) < 1e-4f);
    }

    //=========================================================================
    // EvokedValues::values_from_channel_data — integration within one sample
    //=========================================================================

    void measDataSet_channelDataIntegWithinSample()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>(i);
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        // sfreq=100, time=0.055, integ=0.005 → within one sample interval
        int ok = detail::EvokedValues::values_from_channel_data(
            0.055f, 0.005f, data, 0.0f, 100.0f, false, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value[0] - 5.5f) < 1e-3f);
    }

    void measDataSet_channelDataIntegWithinSampleUseAbs()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>((i % 2 == 0) ? -i : i);
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        int ok = detail::EvokedValues::values_from_channel_data(
            0.055f, 0.005f, data, 0.0f, 100.0f, true, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(value[0] >= 0.0f);
    }

    //=========================================================================
    // EvokedValues::values_from_channel_data — integration multi-sample
    //=========================================================================

    void measDataSet_channelDataIntegMultiSample()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>(i);
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        // sfreq=100, time=0.05, integ=0.05 → multi-sample trapezoid
        int ok = detail::EvokedValues::values_from_channel_data(
            0.05f, 0.05f, data, 0.0f, 100.0f, false, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(std::abs(value[0] - 5.0f) < 1e-3f);
    }

    void measDataSet_channelDataIntegMultiSampleUseAbs()
    {
        int nsamp = 10, nch = 1;
        float ch0[10];
        for (int i = 0; i < nsamp; ++i)
            ch0[i] = static_cast<float>((i % 2 == 0) ? -i : i);
        const Eigen::Map<const Eigen::RowVectorXf> data(ch0, nsamp);

        Eigen::VectorXf value(nch);
        int ok = detail::EvokedValues::values_from_channel_data(
            0.05f, 0.05f, data, 0.0f, 100.0f, true, value);
        MNE_COMPARE(ok, 0);
        MNE_VERIFY(value[0] > 0.0f);
    }

    //=========================================================================
    // Events::match_event coverage
    //=========================================================================

    void fiffEvents_matchEventBasicMatch()
    {
        // events matrix: [N x 3] = sample, from, to
        MatrixXi events(3, 3);
        events << 100, 0, 1,
            200, 0, 2,
            300, 0, 1;

        AverageCategory cat;
        cat.events = {1};
        cat.ignore = 0;
        cat.prevEvent = 0;
        cat.nextEvent = 0;

        // Event 0: from=0, to=1 → matches cat.events[0]=1
        MNE_VERIFY(Events::match_event(cat, events, 0));
        // Event 1: from=0, to=2 → no match
        MNE_VERIFY(!Events::match_event(cat, events, 1));
        // Event 2: from=0, to=1 → matches
        MNE_VERIFY(Events::match_event(cat, events, 2));
    }

    void fiffEvents_matchEventOutOfRange()
    {
        MatrixXi events(2, 3);
        events << 100, 0, 1,
            200, 0, 2;

        AverageCategory cat;
        cat.events = {1};
        cat.ignore = 0;
        cat.prevEvent = 0;
        cat.nextEvent = 0;

        // Out of range indices
        MNE_VERIFY(!Events::match_event(cat, events, -1));
        MNE_VERIFY(!Events::match_event(cat, events, 2));
    }

    void fiffEvents_matchEventWithPrevEvent()
    {
        // events: ev0=(100, 0, 1), ev1=(200, 0, 2), ev2=(300, 0, 1)
        MatrixXi events(3, 3);
        events << 100, 0, 1,
            200, 0, 2,
            300, 0, 1;

        AverageCategory cat;
        cat.events = {1};
        cat.ignore = 0;
        cat.prevEvent = 2; // must have previous event with to==2
        cat.prevIgnore = 0;
        cat.nextEvent = 0;

        // Event 0: to=1 matches events, but no previous event → false
        MNE_VERIFY(!Events::match_event(cat, events, 0));
        // Event 2: to=1 matches events, prev event 1 has from=0, to=2 → prevEvent==2 ✓
        MNE_VERIFY(Events::match_event(cat, events, 2));
    }

    void fiffEvents_matchEventWithNextEvent()
    {
        MatrixXi events(3, 3);
        events << 100, 0, 1,
            200, 0, 2,
            300, 0, 3;

        AverageCategory cat;
        cat.events = {1};
        cat.ignore = 0;
        cat.prevEvent = 0;
        cat.nextEvent = 2; // must have next event with to==2
        cat.nextIgnore = 0;

        // Event 0: to=1 matches, next event 1 has from=0 (from & ~ignore==0 ✓), to=2==nextEvent ✓
        MNE_VERIFY(Events::match_event(cat, events, 0));
    }

    void fiffEvents_matchEventNextNotFound()
    {
        MatrixXi events(2, 3);
        events << 100, 0, 1,
            200, 5, 2; // from=5, so (5 & ~0) != 0 → "found" is true but match fails

        AverageCategory cat;
        cat.events = {1};
        cat.ignore = 0;
        cat.prevEvent = 0;
        cat.nextEvent = 99; // require next event == 99
        cat.nextIgnore = 0;

        // Event 0: to=1 matches events, but next event 1 has from=5 (non-zero) and to=2≠99
        // The loop finds j=1 where (events(1,1) & ~0) = 5 ≠ 0, so found stays false
        // Actually: found = true only when (from & ~ignore) == 0. from=5, ~0=0xFFFF..→ 5≠0 → found stays false
        // So "if (!found) match = false" → false
        MNE_VERIFY(!Events::match_event(cat, events, 0));
    }
};

MNE_TEST_MAIN(TestMneDataTypes, MNE_TEST(sourceSpace_filterInMriAndHead), MNE_TEST(sourceSpace_offCenterVolume), MNE_TEST(sourceSpace_patchMembershipAfterFiltering), MNE_TEST(sourceSpace_filterLogsOmittedPoints), MNE_TEST(sourceSpace_defaultCtor), MNE_TEST(sourceSpace_copyCtor), MNE_TEST(sourceSpace_clear), MNE_TEST(sourceSpace_equality), MNE_TEST(sourceSpace_getVertno), MNE_TEST(sourceSpace_readFromFile), MNE_TEST(bem_defaultCtor), MNE_TEST(bem_copyCtor), MNE_TEST(bem_addSurface), MNE_TEST(bem_clear), MNE_TEST(bem_readFromFile), MNE_TEST(bem_transformInvTransform), MNE_TEST(bem_writeToBuffer), MNE_TEST(fwd_readFromFile), MNE_TEST(fwd_restrictGainMatrix), MNE_TEST(invOp_defaultCtor), MNE_TEST(invOp_copyCtor), MNE_TEST(invOp_kernel), MNE_TEST(sourceEstimate_defaultCtor), MNE_TEST(sourceEstimate_paramCtor), MNE_TEST(epochData_fromEvoked), MNE_TEST(clusterInfo_basic), MNE_TEST(sourceEstimate_copyCtor), MNE_TEST(sourceEstimate_reduce), MNE_TEST(sourceEstimate_clear), MNE_TEST(sourceSpace_readAndTransform), MNE_TEST(fwd_clusterForward), MNE_TEST(fwd_prepareForward), MNE_TEST(invOp_readFromFile), MNE_TEST(epochDataList_basic), MNE_TEST(fsLabel_defaultCtor), MNE_TEST(fsLabel_readFromFile), MNE_TEST(fsSurface_defaultCtor), MNE_TEST(fsAnnotation_defaultCtor), MNE_TEST(fsAnnotation_readFromFile), MNE_TEST(fsAnnotationSet_defaultCtor), MNE_TEST(namedMatrix_construction), MNE_TEST(namedMatrix_transpose), MNE_TEST(sourceSpace_createFactory), MNE_TEST(sourceSpace_enableAllSources), MNE_TEST(sourceSpace_isLeftHemi), MNE_TEST(sourceSpace_updateInuseAndRearrange), MNE_TEST(sourceSpaces_appendAndAccess), MNE_TEST(fwd_writeReadRoundtrip), MNE_TEST(fwd_toFixedOri), MNE_TEST(fwd_computeOrientPrior), MNE_TEST(invOp_prepareAndKernel), MNE_TEST(invOp_writeReadRoundtrip), MNE_TEST(mneGlobal_buildInfo), MNE_TEST(mne_setupCompensators), MNE_TEST(mne_combineXyz), MNE_TEST(mne_makeBlockDiag), MNE_TEST(sourceSpaces_writeReadRoundtrip), MNE_TEST(sourceSpaces_getVertno), MNE_TEST(sourceSpaces_findHemi), MNE_TEST(evokedSet_readAndPickChannels), MNE_TEST(evokedSet_save), MNE_TEST(evokedSet_clear), MNE_TEST(fiffProj_constructorWithData), MNE_TEST(fiffProj_copyCtor), MNE_TEST(fiffProj_activateProjs), MNE_TEST(fiffProj_makeProjector), MNE_TEST(measDataSet_construction), MNE_TEST(measDataSet_getValuesAtTime), MNE_TEST(measDataSet_getValuesAtTimeAbsInteg), MNE_TEST(measDataSet_getValuesFromChannelData), MNE_TEST(fiffEvents_emptyConstruction), MNE_TEST(fiffEvents_asciiRoundtrip), MNE_TEST(fiffEvents_fifRoundtrip), MNE_TEST(measDataSet_getValuesAtTimeInterp), MNE_TEST(measDataSet_getValuesAtTimeInterpUseAbs), MNE_TEST(measDataSet_getValuesAtTimeLastSample), MNE_TEST(measDataSet_getValuesAtTimeOutOfRange), MNE_TEST(measDataSet_getValuesAtTimeIntegWithinSample), MNE_TEST(measDataSet_getValuesAtTimeIntegMultiSample), MNE_TEST(measDataSet_getValuesAtTimeIntegMultiSampleUseAbs), MNE_TEST(measDataSet_channelDataInterp), MNE_TEST(measDataSet_channelDataInterpUseAbs), MNE_TEST(measDataSet_channelDataIntegWithinSample), MNE_TEST(measDataSet_channelDataIntegWithinSampleUseAbs), MNE_TEST(measDataSet_channelDataIntegMultiSample), MNE_TEST(measDataSet_channelDataIntegMultiSampleUseAbs), MNE_TEST(fiffEvents_matchEventBasicMatch), MNE_TEST(fiffEvents_matchEventOutOfRange), MNE_TEST(fiffEvents_matchEventWithPrevEvent), MNE_TEST(fiffEvents_matchEventWithNextEvent), MNE_TEST(fiffEvents_matchEventNextNotFound))

#include <vector>
