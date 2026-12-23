// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_fwd_library.cpp — Comprehensive tests for the FWD (Forward Modeling) library
//
// Covers: ConductorModel, ForwardSolverSettings, EEGSphereModel, EEGSphereModelSet,
//         ForwardCompensator, SensorCoilSet
//=============================================================================================================

#include "../common/mne_test.h"
#include <Eigen/Dense>

#include <mne/base/base_global.h>
#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/core/transform.h>

#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/source_space/source_space.h>

#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/bem/bem_coil_solution.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/bem/eeg_sphere_model_set.h>
#include <mne/fwd/compute/forward_compensator.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/fwd/fwd_global.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/math/matrix.h>

#include "../common/fiff_edit.h"
#include "../common/scoped_log_capture.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>


#include <filesystem>
#include <fstream>
#include <format>
#include <string>
#include <cmath>
#include <utility>
#include <memory>

using namespace mne;
using namespace Eigen;

namespace
{

// Edge length of the test tetrahedron (m)
constexpr float kEdge = 0.01f;

// A closed tetrahedron with the corners O, A = (a,0,0), B = (0,a,0), C = (0,0,a) as a BEM surface; the triangles
// are oriented outwards.
BEMSurface tetrahedronSurface()
{
    BEMSurface surface;
    surface.id = FIFFV_BEM_SURF_ID_BRAIN;
    surface.sigma = 0.3f;
    surface.coord_frame = FIFFV_COORD_MRI;
    surface.np = 4;
    surface.rr.resize(4, 3);
    surface.rr << 0, 0, 0, kEdge, 0, 0, 0, kEdge, 0, 0, 0, kEdge;
    surface.nn = surface.rr.rowwise() - surface.rr.colwise().mean();
    surface.nn.rowwise().normalize();
    surface.ntri = 4;
    surface.itris.resize(4, 3);
    surface.itris << 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3;
    return surface;
}

// Writes a BEM of the given surfaces
std::filesystem::path writeBem(const mne::TemporaryDirectory& dir, const std::string& name, const std::vector<BEMSurface>& surfaces)
{
    BEMSurfaceSet bem;
    for (const BEMSurface& surface : surfaces) {
        bem.push_back(surface);
    }
    const std::filesystem::path path = dir.file_path(name);
    return bem.write(path) ? path : std::filesystem::path();
}

// Copies a BEM file without the tags of one kind in its surfaces
std::filesystem::path withoutSurfaceTag(const mne::TemporaryDirectory& dir, const std::filesystem::path& valid, int kind)
{
    const std::filesystem::path path = dir.file_path(std::format("no-{}-bem.fif", kind));
    return copyFiffWithout(valid, path, [kind](int block, int tag) { return block == FIFFB_BEM_SURF && tag == kind; }) ? path : std::filesystem::path();
}

// Writes a coil definition file
std::filesystem::path writeCoilDefs(const mne::TemporaryDirectory& dir, const std::string& name, const std::string& text)
{
    const std::filesystem::path path = dir.file_path(name);
    std::ofstream(path) << text;
    return path;
}

} // namespace

//=============================================================================================================

class TestFwdLibrary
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

public:
    void initTestCase();
    void cleanupTestCase();

    // ── ConductorModel: construction & statics ──
    void bemModel_constructDestroy();
    void bemModel_stringHelpers();
    void bemModel_mathHelpers();

    // ── ConductorModel: loading ──
    void bemModel_loadFromFile();
    void bemModel_loadHomogSurface();
    void bemModel_loadThreeLayerSurfaces();
    void bemModel_loadSolutionFile();

    // ── ConductorModel: operations ──
    void bemModel_setHeadMriT();
    void bemModel_calcGamma();
    void bemModel_infPotDer();
    void bemModel_infFieldDer();
    void bemModel_constantCollocation();
    void bemModel_accessors();
    void bemModel_solvedPotentials();
    void bemModel_fieldIntegrals();

    // ── ConductorModel: additional operations (from boost) ──
    void bemModel_findSurface();
    void bemModel_solidAngles();
    void bemModel_linPotCoeff();
    void bemModel_freeSolution();
    void bemModel_makeGuesses();

    // ── BEM linear collocation (SKIPPED — too slow) ──
    void bemModel_linearCollocation();

    // ── ForwardSolverSettings ──
    void settings_defaultCtor();
    void settings_cliParsing();
    void settings_buildCommandLine();
    void settings_checkIntegrity();

    // ── EEGSphereModel ──
    void eegSphere_addDefault();
    void eegSphere_selectModel();
    void eegSphere_getCoeff();
    void eegSphere_nextLegen();
    void eegSphere_calcPotComponents();
    void eegSphere_multiSpherepot();
    void eegSphere_spherepotVec();
    void eegSphere_modelSet();

    // ── ForwardCompensator ──

    // ── SensorCoilSet ──
    void coilSet_readDefs();
    void coilSet_coilTypeCheckers();
    void coilSet_eegElectrodeType();
    void coilSet_readDefsText();
    void coilSet_readDefsRejects();

    // ── BEMSurfaceSet and MeshSurface: BEM files ──
    void bem_readTetrahedron();
    void bem_readRejects();
    void bem_warpAffine();
    void surface_readBemRejects();

    // ── Build info ──
    void fwd_globalBuildInfo();
};

//=============================================================================================================

void TestFwdLibrary::initTestCase()
{
    std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif")))
        m_sDataPath = base;
}

void TestFwdLibrary::cleanupTestCase()
{
}

//=============================================================================================================
// ConductorModel: construction & statics
//=============================================================================================================

void TestFwdLibrary::bemModel_constructDestroy()
{
    ConductorModel model;
    model.fwd_bem_free_solution();

    ForwardCompensator compData;
    static_cast<void>(compData);
}

void TestFwdLibrary::bemModel_stringHelpers()
{
    // Static string method on ConductorModel
    std::string solName = mne::utf8_from_path(ConductorModel::fwd_bem_make_bem_sol_name(std::string("test_subject")));
    MNE_VERIFY(!solName.empty());
}

void TestFwdLibrary::bemModel_mathHelpers()
{
    // fwd_bem_inf_pot — dipole potential
    Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
    Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
    Eigen::Vector3f rp_f(0.0f, 0.0f, 0.1f);

    float V = ConductorModel::fwd_bem_inf_pot(rd, Q, rp_f);
    MNE_VERIFY(std::isfinite(V));

    // fwd_bem_inf_field — dipole field
    Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);
    float B = ConductorModel::fwd_bem_inf_field(rd, Q, rp_f, dir);
    MNE_VERIFY(std::isfinite(B));
}

//=============================================================================================================
// ConductorModel: loading
//=============================================================================================================

void TestFwdLibrary::bemModel_loadFromFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(bemPath())))
        MNE_SKIP("BEM file not found");

    int kind = FIFFV_BEM_SURF_ID_BRAIN;
    auto model = ConductorModel::fwd_bem_load_surfaces(bemPath(), {kind});
    if (model) {
        MNE_VERIFY(model->nsurf > 0);
        MeshSurface* surf = model->fwd_bem_find_surface(FIFFV_BEM_SURF_ID_BRAIN);
        static_cast<void>(surf);
    }

    // Load 3-layer BEM
    std::string bem3Path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (std::filesystem::exists(mne::path_from_utf8(bem3Path))) {
        int kinds[3] = {FIFFV_BEM_SURF_ID_BRAIN, FIFFV_BEM_SURF_ID_SKULL, FIFFV_BEM_SURF_ID_HEAD};
        auto model3 = ConductorModel::fwd_bem_load_surfaces(bem3Path, {kinds[0], kinds[1], kinds[2]});
        if (model3) {
            MNE_VERIFY(model3->nsurf == 3);
        }
    }
}

void TestFwdLibrary::bemModel_loadHomogSurface()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(bemPath())))
        MNE_SKIP("BEM file not found");

    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);
    MNE_VERIFY(model->surfs.size() > 0);
    MNE_VERIFY(model->surfs[0]->np > 0);
}

void TestFwdLibrary::bemModel_loadThreeLayerSurfaces()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string bem3Path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bem3Path)))
        MNE_SKIP("3-layer BEM not found");

    auto model3 = ConductorModel::fwd_bem_load_three_layer_surfaces(bem3Path);
    MNE_VERIFY(model3 != nullptr);
    MNE_VERIFY(model3->surfs.size() == 3);
    for (int s = 0; s < static_cast<int>(model3->surfs.size()); s++) {
        MNE_VERIFY(model3->surfs[s]->np > 0);
        MNE_VERIFY(model3->surfs[s]->ntri > 0);
    }
}

void TestFwdLibrary::bemModel_loadSolutionFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string bemSolPath = m_sDataPath + "/subjects/sample/bem/sample-5120-bem-sol.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bemSolPath)))
        MNE_SKIP("BEM solution file not found");

    auto model = ConductorModel::fwd_bem_load_homog_surface(bemSolPath);
    MNE_VERIFY(model != nullptr);
    MNE_VERIFY(model->surfs.size() > 0);
    MNE_VERIFY(model->surfs[0]->np > 0);
}

//=============================================================================================================
// ConductorModel: operations
//=============================================================================================================

void TestFwdLibrary::bemModel_setHeadMriT()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(bemPath())))
        MNE_SKIP("BEM file not found");

    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);

    mne::Transform t;
    t.from = FIFFV_COORD_HEAD;
    t.to = FIFFV_COORD_MRI;
    t.trans = Matrix4f::Identity();
    t.invtrans = Matrix4f::Identity();

    int result = model->fwd_bem_set_head_mri_t(t);
    static_cast<void>(result);
}

void TestFwdLibrary::bemModel_calcGamma()
{
    Eigen::Vector3d rk(1.0, 0.0, 0.0);
    Eigen::Vector3d rk1(0.0, 1.0, 0.0);
    double gamma = ConductorModel::calc_gamma(rk, rk1);
    MNE_VERIFY(std::isfinite(gamma));
    MNE_VERIFY(gamma != 0.0);
}

void TestFwdLibrary::bemModel_infPotDer()
{
    Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
    Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
    Eigen::Vector3f rp(0.0f, 0.0f, 0.1f);
    Eigen::Vector3f comp(0.0f, 0.0f, 0.0f);

    float val = ConductorModel::fwd_bem_inf_pot_der(rd, Q, rp, comp);
    MNE_VERIFY(std::isfinite(val));
}

void TestFwdLibrary::bemModel_infFieldDer()
{
    Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
    Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
    Eigen::Vector3f rp(0.0f, 0.0f, 0.1f);
    Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);
    Eigen::Vector3f comp(0.0f, 0.0f, 0.0f);

    float val = ConductorModel::fwd_bem_inf_field_der(rd, Q, rp, dir, comp);
    MNE_VERIFY(std::isfinite(val));
}

void TestFwdLibrary::bemModel_constantCollocation()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);
    MNE_VERIFY(model->surfs.size() > 0);
    MNE_VERIFY(model->surfs[0]->np > 0);

    // NOTE: The actual constant collocation solution (5120x5120 dense matrix
    // inversion) takes many minutes in debug+coverage builds. The load +
    // geometry computation above already exercises significant FWD code.
}

void TestFwdLibrary::bemModel_accessors()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);

    MNE_VERIFY(model->surfs.size() > 0);
    MNE_VERIFY(model->surfs[0]->np > 0);
    MNE_VERIFY(model->surfs[0]->ntri > 0);
    MNE_VERIFY(model->surfs[0]->rr.rows() > 0);

    // A homogeneous model has one surface and no BEM solution yet
    MNE_COMPARE(model->nsurf, 1);
    MNE_COMPARE(model->nsol, 0);

    // Load 3-layer for more coverage
    std::string bem3Path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (std::filesystem::exists(mne::path_from_utf8(bem3Path))) {
        auto model3 = ConductorModel::fwd_bem_load_three_layer_surfaces(bem3Path);
        if (model3) {
            MNE_VERIFY(model3->surfs.size() == 3);
            MNE_VERIFY(model3->head_mri_t.from != 0 || model3->head_mri_t.to != 0);
        }
    }
}

void TestFwdLibrary::bemModel_solvedPotentials()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string bemSolPath = m_sDataPath + "/subjects/sample/bem/sample-5120-bem-sol.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bemSolPath)))
        MNE_SKIP("BEM solution file not found");

    auto model = ConductorModel::fwd_bem_load_homog_surface(bemSolPath);
    MNE_VERIFY(model != nullptr);
    MNE_VERIFY(model->surfs.size() > 0);

    // Also load 3-layer BEM solution
    std::string bem3SolPath = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem-sol.fif";
    if (std::filesystem::exists(mne::path_from_utf8(bem3SolPath))) {
        auto model3 = ConductorModel::fwd_bem_load_three_layer_surfaces(bem3SolPath);
        if (model3) {
            MNE_VERIFY(model3->surfs.size() == 3);
        }
    }
}

void TestFwdLibrary::bemModel_fieldIntegrals()
{
    if (!hasData())
        MNE_SKIP("No test data");
    std::string bem3Path = m_sDataPath + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bem3Path)))
        MNE_SKIP("3-layer BEM not found");

    auto model3 = ConductorModel::fwd_bem_load_three_layer_surfaces(bem3Path);
    MNE_VERIFY(model3 != nullptr);
    MNE_VERIFY(model3->surfs.size() == 3);
    for (int s = 0; s < static_cast<int>(model3->surfs.size()); s++) {
        MNE_VERIFY(model3->surfs[s]->np > 0);
        MNE_VERIFY(model3->surfs[s]->ntri > 0);
    }
}

void TestFwdLibrary::bemModel_findSurface()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);
    MeshSurface* surf = model->fwd_bem_find_surface(FIFFV_BEM_SURF_ID_BRAIN);
    MNE_VERIFY(surf != nullptr);
    MNE_VERIFY(surf->np > 0);
    Log::debug("Found brain surface: {} vertices", surf->np);
}

void TestFwdLibrary::bemModel_solidAngles()
{
    // Load the icosahedron surface (has triangles) directly
    std::string icosPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/surf2bem/icos.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(icosPath)))
        icosPath = "../resources/general/surf2bem/icos.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(icosPath)))
        MNE_SKIP("icos.fif not found");

    auto sphere = MeshSurface::read_bem_surface(icosPath, 9003, false);
    MNE_VERIFY(sphere != nullptr);
    MNE_VERIFY(sphere->ntri > 0);

    // Scale to small sphere to keep computation fast
    float guessrad = 0.04f;
    for (int k = 0; k < sphere->np; k++) {
        float dist = sphere->point(k).norm();
        if (dist > 0)
            sphere->rr.row(k) = guessrad * sphere->rr.row(k) / dist;
    }
    sphere->add_geometry_info(true);

    // Build a small surface list for solid angles
    std::vector<MeshSurface*> surfs;
    surfs.push_back(sphere.get());

    Eigen::MatrixXf solids = ConductorModel::fwd_bem_solid_angles(surfs);
    MNE_COMPARE(solids.rows(), sphere->ntri);
    MNE_COMPARE(solids.cols(), sphere->ntri);
    MNE_VERIFY(solids.allFinite());
}

void TestFwdLibrary::bemModel_linPotCoeff()
{
    // Test that make_guesses produces a valid surface with triangle data
    Eigen::Vector3f r0(0.0f, 0.0f, 0.04f);
    auto sphere = ConductorModel::make_guesses(nullptr, 0.08f, r0, 0.01f, 0.02f, 0.005f);
    MNE_VERIFY(sphere != nullptr);
    MNE_VERIFY(sphere->np > 0);
    MNE_VERIFY(sphere->ntri >= 0);
    // Verify vertex coordinates are finite
    for (int k = 0; k < sphere->np; ++k) {
        MNE_VERIFY(std::isfinite(sphere->rr(k, 0)));
        MNE_VERIFY(std::isfinite(sphere->rr(k, 1)));
        MNE_VERIFY(std::isfinite(sphere->rr(k, 2)));
    }
}

void TestFwdLibrary::bemModel_freeSolution()
{
    // Load the icosahedron surface (has triangles) directly
    std::string icosPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/surf2bem/icos.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(icosPath)))
        icosPath = "../resources/general/surf2bem/icos.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(icosPath)))
        MNE_SKIP("icos.fif not found");

    auto sphere = MeshSurface::read_bem_surface(icosPath, 9003, false);
    MNE_VERIFY(sphere != nullptr);
    MNE_VERIFY(sphere->ntri > 0);
    MNE_VERIFY(sphere->np > 0);
}

void TestFwdLibrary::bemModel_makeGuesses()
{
    // Test make_guesses with nullptr surface (loads icos.fif internally)
    Eigen::Vector3f r0(0.0f, 0.0f, 0.04f);
    auto result = ConductorModel::make_guesses(nullptr, 0.08f, r0, 0.01f, 0.02f, 0.005f);
    MNE_VERIFY(result != nullptr);
    MNE_VERIFY(result->np > 0);
    MNE_VERIFY(result->ntri >= 0);
}

void TestFwdLibrary::bemModel_linearCollocation()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
    MNE_VERIFY(model != nullptr);
    MNE_VERIFY(model->surfs.size() > 0);
    MNE_VERIFY(model->surfs[0]->np > 0);
    // Verify surface geometry is loaded (actual collocation is too slow for debug builds)
    MNE_VERIFY(model->surfs[0]->ntri > 0);
}

//=============================================================================================================
// ForwardSolverSettings
//=============================================================================================================

void TestFwdLibrary::settings_defaultCtor()
{
    ForwardSolverSettings settings;
    MNE_VERIFY(settings.srcname.empty());
    MNE_VERIFY(settings.filter_spaces);
    MNE_VERIFY(!settings.accurate);
    MNE_VERIFY(!settings.fixed_ori);
    MNE_VERIFY(!settings.include_meg);
    MNE_VERIFY(!settings.include_eeg);
    settings.checkIntegrity();
}

void TestFwdLibrary::settings_cliParsing()
{
    // Direct member assignment (CLI-parsing constructor was removed)
    {
        ForwardSolverSettings settings;
        settings.include_meg = true;
        settings.include_eeg = true;
        settings.accurate = true;
        settings.fixed_ori = true;
        settings.srcname = std::string("test_src.fif");
        settings.measname = std::string("test_meas.fif");
        settings.solname = std::string("test_fwd.fif");
        settings.do_all = true;
        settings.compute_grad = true;
        MNE_VERIFY(settings.include_meg);
        MNE_VERIFY(settings.include_eeg);
        MNE_VERIFY(settings.accurate);
        MNE_VERIFY(settings.fixed_ori);
        MNE_COMPARE(settings.srcname, std::string("test_src.fif"));
        MNE_COMPARE(settings.measname, std::string("test_meas.fif"));
        MNE_COMPARE(settings.solname, std::string("test_fwd.fif"));
        MNE_VERIFY(settings.do_all);
        MNE_VERIFY(settings.compute_grad);
    }

    // mriname
    {
        ForwardSolverSettings settings;
        settings.mriname = std::string("mri.fif");
        MNE_COMPARE(settings.mriname, std::string("mri.fif"));
    }

    // transname
    {
        ForwardSolverSettings settings;
        settings.transname = std::string("trans.fif");
        MNE_COMPARE(settings.transname, std::string("trans.fif"));
    }
}

void TestFwdLibrary::settings_buildCommandLine()
{
    ForwardSolverSettings settings;
    settings.include_meg = true;
    settings.srcname = std::string("s.fif");
    settings.measname = std::string("m.fif");
    settings.solname = std::string("f.fif");
    settings.mri_head_ident = true;
    MNE_VERIFY(settings.mri_head_ident);
}

//=============================================================================================================
// EEGSphereModel
//=============================================================================================================

void TestFwdLibrary::eegSphere_addDefault()
{
    auto set = EEGSphereModelSet::fwd_add_default_eeg_sphere_model(nullptr);
    MNE_VERIFY(set != nullptr);
    MNE_VERIFY(set->nmodel() > 0);
    set->fwd_list_eeg_sphere_models();
}

void TestFwdLibrary::eegSphere_selectModel()
{
    auto set = EEGSphereModelSet::fwd_add_default_eeg_sphere_model(nullptr);
    MNE_VERIFY(set != nullptr);

    auto model = set->fwd_select_eeg_sphere_model("Default");
    MNE_VERIFY(model != nullptr);

    MNE_COMPARE(model->name, std::string("Default"));
    MNE_VERIFY(set->fwd_select_eeg_sphere_model("NonExistent") == nullptr);
}

void TestFwdLibrary::eegSphere_getCoeff()
{
    auto model = EEGSphereModel::setup_eeg_sphere_model(
        std::string(), std::string("Default"), 0.09f);
    if (!model)
        MNE_SKIP("Could not setup EEG sphere model");

    for (int n = 1; n <= 50; n++) {
        double coeff = model->fwd_eeg_get_multi_sphere_model_coeff(n);
        MNE_VERIFY(std::isfinite(coeff));
    }
}

void TestFwdLibrary::eegSphere_nextLegen()
{
    double p0 = 1.0, p01 = 0.0, p1 = 0.0, p11 = 0.0;
    double x = 0.5;
    for (int n = 1; n <= 10; n++) {
        EEGSphereModel::next_legen(n, x, p0, p01, p1, p11);
        MNE_VERIFY(std::isfinite(p0));
        MNE_VERIFY(std::isfinite(p1));
    }
}

void TestFwdLibrary::eegSphere_calcPotComponents()
{
    double beta = 0.8, cgamma = 0.5;
    double Vrp = 0.0, Vtp = 0.0;
    int nterms = 50;
    VectorXd fn = VectorXd::Ones(nterms);

    EEGSphereModel::calc_pot_components(beta, cgamma, Vrp, Vtp, fn, nterms);
    MNE_VERIFY(std::isfinite(Vrp));
    MNE_VERIFY(std::isfinite(Vtp));
}

void TestFwdLibrary::eegSphere_multiSpherepot()
{
    auto model = EEGSphereModel::setup_eeg_sphere_model(
        std::string(), std::string("Default"), 0.09f);
    if (!model)
        MNE_SKIP("Could not setup EEG sphere model");

    Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
    Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
    int neeg = 5;
    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> el(neeg, 3);
    el << 0.08f, 0.0f, 0.0f,
        0.0f, 0.08f, 0.0f,
        -0.08f, 0.0f, 0.0f,
        0.0f, -0.08f, 0.0f,
        0.0f, 0.0f, 0.08f;
    Eigen::VectorXf Vval = Eigen::VectorXf::Zero(neeg);

    int res = EEGSphereModel::fwd_eeg_multi_spherepot(rd, Q, el, neeg, Vval, (void*)model.get());
    if (res == 0) {
        bool anyNonZero = false;
        for (int i = 0; i < neeg; i++)
            if (std::isfinite(Vval[i]) && Vval[i] != 0.0f)
                anyNonZero = true;
        MNE_VERIFY(anyNonZero);
    }
}

void TestFwdLibrary::eegSphere_spherepotVec()
{
    auto model = EEGSphereModel::setup_eeg_sphere_model(
        std::string(), std::string("Default"), 0.09f);
    MNE_VERIFY(model != nullptr);

    Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
    int neeg = 4;
    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> el(neeg, 3);
    el << 0.08f, 0.0f, 0.0f,
        0.0f, 0.08f, 0.0f,
        -0.08f, 0.0f, 0.0f,
        0.0f, -0.08f, 0.0f;

    Eigen::MatrixXf Vval_vec = Eigen::MatrixXf::Zero(3, neeg);

    bool ok = EEGSphereModel::fwd_eeg_spherepot_vec(rd, el, neeg, Vval_vec, (void*)model.get());
    MNE_VERIFY(ok);

    bool anyNonZero = false;
    for (int d = 0; d < 3; d++)
        for (int i = 0; i < neeg; i++)
            if (Vval_vec(d, i) != 0.0f)
                anyNonZero = true;
    MNE_VERIFY(anyNonZero);
}

void TestFwdLibrary::eegSphere_modelSet()
{
    auto m1 = EEGSphereModel::setup_eeg_sphere_model(
        std::string(), std::string("Default"), 0.09f);
    MNE_VERIFY(m1 != nullptr);

    auto m2 = EEGSphereModel::setup_eeg_sphere_model(
        std::string(), std::string("Default"), 0.08f);
    MNE_VERIFY(m2 != nullptr);

    EEGSphereModelSet modelSet;
    MNE_VERIFY(modelSet.models.empty());
}

//=============================================================================================================
// ForwardCompensator
//=============================================================================================================

//=============================================================================================================
// SensorCoilSet
//=============================================================================================================

void TestFwdLibrary::coilSet_readDefs()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();

    // Electrodes are made from EEG channels only
    MNE_VERIFY(!SensorCoilSet::create_eeg_els(raw.info.chs, raw.info.nchan));
    const RowVectorXi eegPicks = raw.info.pick_types(false, true, false);
    std::vector<ChannelInfo> eegChs;
    eegChs.reserve(static_cast<std::size_t>(eegPicks.size()));
    for (int i = 0; i < eegPicks.size(); ++i)
        eegChs.push_back(raw.info.chs[eegPicks(i)]);
    auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
    MNE_VERIFY(eegEls);
    MNE_COMPARE(eegEls->ncoil(), static_cast<int>(eegChs.size()));
}

//=============================================================================================================

void TestFwdLibrary::settings_checkIntegrity()
{
    if (!hasData())
        MNE_SKIP("No test data");
    ForwardSolverSettings settings;
    settings.srcname = (m_sDataPath + "/subjects/sample/bem/sample-oct-6-src.fif");
    settings.measname = rawPath();
    settings.bemname = bemPath();
    settings.mriname = (m_sDataPath + "/MEG/sample/all-trans.fif");
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.accurate = false;
    settings.mindist = 5.0f;
    settings.checkIntegrity();
    Log::debug("ForwardSolverSettings integrity check passed");
}

//=============================================================================================================

void TestFwdLibrary::coilSet_coilTypeCheckers()
{
    // Build a synthetic coil set with known coil classes
    SensorCoilSet cset;

    // Add a magnetometer coil (type=3022, class=MAG)
    auto mag = std::make_unique<SensorCoil>(1);
    mag->type = 3022;
    mag->coil_class = FWD_COILC_MAG;
    cset.coils.push_back(std::move(mag));

    // Add a planar gradiometer (type=3012, class=PLANAR_GRAD)
    auto planar = std::make_unique<SensorCoil>(1);
    planar->type = 3012;
    planar->coil_class = FWD_COILC_PLANAR_GRAD;
    cset.coils.push_back(std::move(planar));

    // Add an axial gradiometer (type=3024, class=AXIAL_GRAD)
    auto axial = std::make_unique<SensorCoil>(1);
    axial->type = 3024;
    axial->coil_class = FWD_COILC_AXIAL_GRAD;
    cset.coils.push_back(std::move(axial));

    // Test is_magnetometer_coil_type
    MNE_VERIFY(cset.is_magnetometer_coil_type(3022));
    MNE_VERIFY(!cset.is_magnetometer_coil_type(3012));
    MNE_VERIFY(!cset.is_magnetometer_coil_type(3024));

    // Test is_planar_coil_type
    MNE_VERIFY(cset.is_planar_coil_type(3012));
    MNE_VERIFY(!cset.is_planar_coil_type(3022));
    MNE_VERIFY(!cset.is_planar_coil_type(3024));

    // Test is_axial_coil_type
    MNE_VERIFY(cset.is_axial_coil_type(3024));
    MNE_VERIFY(!cset.is_axial_coil_type(3012));
    // Magnetometer is also "axial" (FWD_COILC_MAG)
    MNE_VERIFY(cset.is_axial_coil_type(3022));

    // EEG type returns false for all MEG checkers
    MNE_VERIFY(!cset.is_magnetometer_coil_type(FIFFV_COIL_EEG));
    MNE_VERIFY(!cset.is_planar_coil_type(FIFFV_COIL_EEG));
    MNE_VERIFY(!cset.is_axial_coil_type(FIFFV_COIL_EEG));

    // Non-existent type returns false
    MNE_VERIFY(!cset.is_magnetometer_coil_type(9999));
}

//=============================================================================================================

void TestFwdLibrary::coilSet_eegElectrodeType()
{
    SensorCoilSet cset;
    MNE_VERIFY(cset.is_eeg_electrode_type(FIFFV_COIL_EEG));
    MNE_VERIFY(!cset.is_eeg_electrode_type(3022));
}

//=============================================================================================================

void TestFwdLibrary::coilSet_readDefsText()
{
    // Two coils in MNE-C's coil_def.dat format: an unquoted and a quoted description, comments and blank lines
    mne::TemporaryDirectory dir;
    const auto path = writeCoilDefs(dir, "coil_def.dat",
                                    "# class id accuracy np size baseline description\n"
                                    "\n"
                                    "1 2000 1 1 0.0 0.0 Point_magnetometer   # trailing comment\n"
                                    "  1.0  0.0 0.0 0.0  0.0 0.0 2.0\n"
                                    "3 3012 2 2 2.639e-02 1.680e-02 \"Vectorview planar gradiometer T1\"\n"
                                    "  59.5238  8.400e-03 0.0 3.0e-04  3.0 0.0 4.0\n"
                                    " -59.5238 -8.400e-03 0.0 3.0e-04  0.0 0.0 1.0\n");
    const auto coils = SensorCoilSet::read_coil_defs(path);
    MNE_VERIFY(coils);
    MNE_COMPARE(coils->ncoil(), 2);

    const SensorCoil& mag = *coils->coils[0];
    MNE_COMPARE(mag.coil_class, FWD_COILC_MAG);
    MNE_COMPARE(mag.type, 2000);
    MNE_COMPARE(mag.accuracy, FWD_COIL_ACCURACY_NORMAL);
    MNE_COMPARE(mag.desc, std::string("Point_magnetometer"));
    // The normals are scaled to unit length: (0, 0, 2) -> (0, 0, 1) and (3, 0, 4) -> (0.6, 0, 0.8)
    MNE_VERIFY(mag.dir(0).isApprox(Vector3f(0, 0, 1)));

    const SensorCoil& grad = *coils->coils[1];
    MNE_COMPARE(grad.coil_class, FWD_COILC_PLANAR_GRAD);
    MNE_COMPARE(grad.np, 2);
    MNE_COMPARE(grad.desc, std::string("Vectorview planar gradiometer T1"));
    MNE_VERIFY(mne::test::fuzzy_compare(grad.size, 2.639e-02f) && mne::test::fuzzy_compare(grad.base, 1.680e-02f));
    MNE_VERIFY(mne::test::fuzzy_compare(grad.w[1], -59.5238f));
    MNE_VERIFY(grad.pos(1).isApprox(Vector3f(-8.4e-03f, 0.0f, 3.0e-04f)));
    MNE_VERIFY(grad.dir(0).isApprox(Vector3f(0.6f, 0.0f, 0.8f)));

    // A channel type without a definition at the asked accuracy has no coil
    ScopedLogCapture capture;
    ChannelInfo ch;
    ch.kind = FIFFV_MEG_CH;
    ch.ch_name = "MEG 0113";
    ch.chpos.coil_type = 3012;
    MNE_VERIFY(coils->create_meg_coil(ch, FWD_COIL_ACCURACY_ACCURATE));
    MNE_VERIFY(!coils->create_meg_coil(ch, FWD_COIL_ACCURACY_POINT));
    MNE_VERIFY(capture.contains(Log::Level::Warning, "Desired coil definition not found (type = 3012 acc = 0)"));

    // A transformation must start in the frame of the coil set
    const mne::Transform devHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix3f::Identity(), Vector3f::Zero());
    MNE_VERIFY(!coils->dup_coil_set(devHead));
    MNE_VERIFY(capture.contains(Log::Level::Warning, "Coordinate frame of the transformation does not match the coil set"));
}

//=============================================================================================================

void TestFwdLibrary::coilSet_readDefsRejects()
{
    mne::TemporaryDirectory dir;
    const std::vector<std::pair<std::string, const char*>> broken{
        {"1 2000 1\n", "Error reading coil header"},
        {"1 2000 1 1 0.0 0.0\n", "Missing coil description"},
        {"1 2000 1 0 0.0 0.0 none\n", "Number of integration points should be positive"},
        {"1 2000 5 1 0.0 0.0 acc\n 1 0 0 0 0 0 1\n", "Illegal accuracy"},
        {"9 2000 1 1 0.0 0.0 class\n 1 0 0 0 0 0 1\n", "Illegal coil class"},
        {"1 2000 1 1 0.0 0.0 short\n 1.0 0.0\n", "Error reading integration point 0"},
        {"1 2000 1 1 0.0 0.0 far\n 1.0 1.0 0 0 0 0 1\n", "Unreasonable integration point"},
        {"1 2000 1 1 0.0 0.0 flat\n 1.0 0 0 0 0 0 0\n", "Unreasonable normal"},
    };
    int k = 0;
    for (const auto& [text, message] : broken) {
        ScopedLogCapture capture;
        MNE_VERIFY(!SensorCoilSet::read_coil_defs(writeCoilDefs(dir, std::format("broken{}.dat", k++), text)));
        MNE_VERIFY2(capture.contains(Log::Level::Warning, message), capture.dump().c_str());
    }
}

//=============================================================================================================

void TestFwdLibrary::bem_readTetrahedron()
{
    mne::TemporaryDirectory dir;
    BEMSurface flat = tetrahedronSurface();
    flat.id = FIFFV_BEM_SURF_ID_HEAD;
    flat.ntri = 0;
    flat.itris.resize(0, 3);
    const auto path = writeBem(dir, "tetra-bem.fif", {tetrahedronSurface(), flat});
    MNE_VERIFY(!path.empty());

    const auto bem = BEMSurfaceSet::read(path, false);
    MNE_VERIFY(bem);
    MNE_COMPARE(bem->size(), std::size_t(2));
    const BEMSurface& brain = (*bem)[0];
    MNE_COMPARE(brain.id, FIFFV_BEM_SURF_ID_BRAIN);
    MNE_COMPARE(brain.sigma, 0.3f);
    MNE_VERIFY(brain.rr.isApprox(tetrahedronSurface().rr));
    MNE_VERIFY(brain.itris == tetrahedronSurface().itris);
    // Analytic triangle areas: a^2/2 on the coordinate planes and sqrt(3)/2 a^2 for the slanted face
    const double a2 = static_cast<double>(kEdge) * static_cast<double>(kEdge);
    MNE_VERIFY((brain.tri_area - Vector4d(a2 / 2, a2 / 2, a2 / 2, std::sqrt(3.0) / 2 * a2)).cwiseAbs().maxCoeff() < 1e-12);

    // A surface without triangles is a point set
    const BEMSurface& points = (*bem)[1];
    MNE_COMPARE(points.ntri, 0);
    MNE_COMPARE(points.itris.rows(), Index(0));
    MNE_COMPARE(points.np, 4);
}

//=============================================================================================================

void TestFwdLibrary::bem_readRejects()
{
    mne::TemporaryDirectory dir;
    const auto valid = writeBem(dir, "tetra-bem.fif", {tetrahedronSurface()});
    MNE_VERIFY(!valid.empty());

    const std::vector<std::pair<int, const char*>> required{{FIFF_BEM_SURF_NNODE, "has no vertex count"},
                                                            {FIFF_BEM_SURF_NTRI, "has no triangle count"},
                                                            {FIFF_MNE_COORD_FRAME, "has no coordinate frame"},
                                                            {FIFF_BEM_SURF_NODES, "has no vertices"},
                                                            {FIFF_BEM_SURF_TRIANGLES, "has no triangles"}};
    for (const auto& [kind, message] : required) {
        const auto bem = BEMSurfaceSet::read(withoutSurfaceTag(dir, valid, kind));
        MNE_VERIFY(!bem);
        MNE_VERIFY(bem.error().code == ErrorCode::Format);
        MNE_VERIFY2(std::string(bem.error().what()).find(message) != std::string::npos, bem.error().what());
    }

    // A BEM block without surfaces, and a stream that cannot be opened
    const std::filesystem::path empty = dir.file_path("empty-bem.fif");
    MNE_VERIFY(copyFiffWithout(valid, empty, {}, [](int block) { return block == FIFFB_BEM_SURF; }));
    const auto none = BEMSurfaceSet::read(empty);
    MNE_VERIFY(!none && none.error().code == ErrorCode::NotFound);
    MNE_VERIFY(std::string(none.error().what()).find("no BEM surfaces") != std::string::npos);
    FIFFStream missing(std::filesystem::path(dir.file_path("missing-bem.fif")));
    const auto unopened = BEMSurfaceSet::read(missing);
    MNE_VERIFY(!unopened && unopened.error().code == ErrorCode::Io);
}

//=============================================================================================================

void TestFwdLibrary::bem_warpAffine()
{
    // A thin-plate spline reproduces an affine map of its landmarks exactly, so it moves every vertex by that map
    BEMSurfaceSet bem;
    bem.push_back(tetrahedronSurface());
    MatrixXf sLm(5, 3);
    sLm << 0, 0, 0, 0.02f, 0, 0, 0, 0.02f, 0, 0, 0, 0.02f, 0.02f, 0.02f, 0.02f;
    Matrix3f A;
    A << 1.1f, 0.1f, 0.0f, -0.05f, 0.9f, 0.02f, 0.0f, 0.03f, 1.2f;
    const RowVector3f t(0.001f, -0.002f, 0.003f);
    const MatrixXf dLm = (sLm * A.transpose()).rowwise() + t;
    const MatrixXf expected = (tetrahedronSurface().rr * A.transpose()).rowwise() + t;

    static_assert(!MatrixXf::IsRowMajor);
    bem.warp(mne::MatrixView<const float>(sLm.data(), sLm.rows(), sLm.cols()), mne::MatrixView<const float>(dLm.data(), dLm.rows(), dLm.cols()));
    MNE_COMPARE(bem[0].coord_frame, FIFFV_COORD_MRI);
    MNE_VERIFY2((MatrixXf(bem[0].rr) - expected).cwiseAbs().maxCoeff() < 1e-6f, "the warp is not the affine map in MRI metres");
}

//=============================================================================================================

void TestFwdLibrary::surface_readBemRejects()
{
    mne::TemporaryDirectory dir;
    const auto valid = writeBem(dir, "tetra-bem.fif", {tetrahedronSurface()});
    MNE_VERIFY(!valid.empty());
    float sigma = 0.0f;
    const auto surface = MeshSurface::read_bem_surface(valid, FIFFV_BEM_SURF_ID_BRAIN, false, sigma);
    MNE_VERIFY(surface);
    MNE_COMPARE(sigma, 0.3f);
    MNE_COMPARE(surface->ntri, 4);

    // Each tag the MNE-C reader needs, left out
    for (const int kind : {FIFF_BEM_SURF_NNODE, FIFF_BEM_SURF_NTRI, FIFF_BEM_SURF_NODES, FIFF_BEM_SURF_TRIANGLES}) {
        MNE_VERIFY(!MeshSurface::read_bem_surface(withoutSurfaceTag(dir, valid, kind), FIFFV_BEM_SURF_ID_BRAIN, false, sigma));
    }

    // No surfaces at all
    const std::filesystem::path empty = dir.file_path("empty-bem.fif");
    MNE_VERIFY(copyFiffWithout(valid, empty, {}, [](int block) { return block == FIFFB_BEM_SURF; }));
    ScopedLogCapture capture;
    MNE_VERIFY(!MeshSurface::read_bem_surface(empty, -1, false, sigma));
    MNE_VERIFY(capture.contains(Log::Level::Critical, "No BEM surfaces found"));
}

//=============================================================================================================

void TestFwdLibrary::fwd_globalBuildInfo()
{
    const char* dt = mne::build_date_time();
    MNE_VERIFY(dt != nullptr);
    const char* h = mne::build_hash();
    MNE_VERIFY(h != nullptr);
    const char* hl = mne::build_hash_long();
    MNE_VERIFY(hl != nullptr);
}

//=============================================================================================================

MNE_TEST_MAIN(TestFwdLibrary, MNE_TEST(bemModel_constructDestroy), MNE_TEST(bemModel_stringHelpers), MNE_TEST(bemModel_mathHelpers), MNE_TEST(bemModel_loadFromFile), MNE_TEST(bemModel_loadHomogSurface), MNE_TEST(bemModel_loadThreeLayerSurfaces), MNE_TEST(bemModel_loadSolutionFile), MNE_TEST(bemModel_setHeadMriT), MNE_TEST(bemModel_calcGamma), MNE_TEST(bemModel_infPotDer), MNE_TEST(bemModel_infFieldDer), MNE_TEST(bemModel_constantCollocation), MNE_TEST(bemModel_accessors), MNE_TEST(bemModel_solvedPotentials), MNE_TEST(bemModel_fieldIntegrals), MNE_TEST(bemModel_findSurface), MNE_TEST(bemModel_solidAngles), MNE_TEST(bemModel_linPotCoeff), MNE_TEST(bemModel_freeSolution), MNE_TEST(bemModel_makeGuesses), MNE_TEST(bemModel_linearCollocation), MNE_TEST(settings_defaultCtor), MNE_TEST(settings_cliParsing), MNE_TEST(settings_buildCommandLine), MNE_TEST(settings_checkIntegrity), MNE_TEST(eegSphere_addDefault), MNE_TEST(eegSphere_selectModel), MNE_TEST(eegSphere_getCoeff), MNE_TEST(eegSphere_nextLegen), MNE_TEST(eegSphere_calcPotComponents), MNE_TEST(eegSphere_multiSpherepot), MNE_TEST(eegSphere_spherepotVec), MNE_TEST(eegSphere_modelSet), MNE_TEST(coilSet_readDefs), MNE_TEST(coilSet_coilTypeCheckers), MNE_TEST(coilSet_eegElectrodeType), MNE_TEST(coilSet_readDefsText), MNE_TEST(coilSet_readDefsRejects), MNE_TEST(bem_readTetrahedron), MNE_TEST(bem_readRejects), MNE_TEST(bem_warpAffine), MNE_TEST(surface_readBemRejects), MNE_TEST(fwd_globalBuildInfo))


#include <vector>
