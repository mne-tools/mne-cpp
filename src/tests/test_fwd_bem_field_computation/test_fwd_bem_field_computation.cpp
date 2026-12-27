//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2010-2026 MNE-CPP Authors
 *

 * @file     test_fwd_bem_field_computation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @brief    Tests for BEM field/potential computation, sphere model fields,
 *           guess-point generation, and forward computation pipeline.
 */
//=============================================================================================================

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/compute/forward_compensator.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/compute/forward_solver.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/core/raw.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/core/transform.h>
#include <mne/base/string_utils.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <cmath>
#include <format>
#include <string>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestFwdBemFieldComputation
{
public:
    TestFwdBemFieldComputation()
    {
    }

private:
    std::string testDataPath() const
    {
        return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    }
    std::string coilDefPath() const
    {
        return mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/coilDefinitions/coil_def.dat";
    }
    std::string bemPath() const
    {
        return testDataPath() + "/subjects/sample/bem/sample-5120-bem.fif";
    }
    std::string bemSolPath() const
    {
        return testDataPath() + "/subjects/sample/bem/sample-5120-bem-sol.fif";
    }
    std::string bem3Path() const
    {
        return testDataPath() + "/subjects/sample/bem/sample-1280-1280-1280-bem.fif";
    }
    std::string bem3SolPath() const
    {
        return testDataPath() + "/subjects/sample/bem/sample-1280-1280-1280-bem-sol.fif";
    }
    std::string rawPath() const
    {
        return testDataPath() + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    std::string srcPath() const
    {
        return testDataPath() + "/subjects/sample/bem/sample-oct-6-src.fif";
    }
    std::string transPath() const
    {
        return testDataPath() + "/MEG/sample/all-trans.fif";
    }

public:
    void initTestCase()
    {
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(rawPath())),
                    std::format("Test data not found: {}", rawPath()));
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(bemPath())),
                    std::format("BEM data not found: {}", bemPath()));
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(srcPath())),
                    std::format("Source space not found: {}", srcPath()));
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(coilDefPath())),
                    std::format("Coil definitions not found: {}", coilDefPath()));
    }

    // ---- ConductorModel: BEM Solution Computation ----

    void testBemComputeSolution_linear()
    {
        // Test computing a linear collocation BEM solution from loaded surfaces

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        MNE_VERIFY(model->nsurf == 1);

        // Compute linear collocation solution
        int result = model->fwd_bem_compute_solution(FWD_BEM_LINEAR_COLL);
        MNE_VERIFY2(result == 0, "fwd_bem_compute_solution(LINEAR_COLL) should succeed");
        MNE_VERIFY(model->nsol > 0);
        MNE_VERIFY(model->solution.rows() > 0);
        MNE_VERIFY(model->solution.cols() > 0);
    }

    void testBemComputeSolution_constant()
    {
        // Test computing a constant collocation BEM solution.
        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);

        int result = model->fwd_bem_compute_solution(FWD_BEM_CONSTANT_COLL);
        MNE_VERIFY2(result == 0, "fwd_bem_compute_solution(CONSTANT_COLL) should succeed");
        MNE_VERIFY(model->nsol > 0);
    }

    // ---- ConductorModel: Coil/Electrode Specification ----

    void testBemSpecifyCoils()
    {
        // Test specifying MEG coils for BEM forward computation

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        // Load coil definitions and create MEG coils from raw data
        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        MNE_VERIFY(coilDefs != nullptr);

        Raw raw = read_raw_fif(rawPath()).value();

        // Collect MEG channels
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH) {
                megChs.push_back(raw.info.chs[i]);
            }
        }

        // Create coils using dev->head transform so coord_frame is set
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()),
                                                FWD_COIL_ACCURACY_NORMAL,
                                                raw.info.dev_head_t);
        MNE_VERIFY(coils != nullptr);
        MNE_VERIFY(coils->ncoil() > 0);

        // Load head->MRI transform and pass it to the model
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        MNE_VERIFY(!head_mri_t.empty());
        model->fwd_bem_set_head_mri_t(head_mri_t);

        int result = model->fwd_bem_specify_coils(coils.get());
        MNE_VERIFY2(result == 0, "fwd_bem_specify_coils should succeed");
    }

    void testBemSpecifyEls()
    {
        // Test specifying EEG electrodes for BEM forward computation

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        Raw raw = read_raw_fif(rawPath()).value();

        // Collect only EEG channels
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH) {
                eegChs.push_back(raw.info.chs[i]);
            }
        }
        MNE_VERIFY(eegChs.size() > 0);

        auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        MNE_VERIFY(eegEls != nullptr);
        MNE_VERIFY(eegEls->ncoil() > 0);

        // Load head->MRI transform
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        MNE_VERIFY(!head_mri_t.empty());
        model->fwd_bem_set_head_mri_t(head_mri_t);

        int result = model->fwd_bem_specify_els(eegEls.get());
        MNE_VERIFY2(result == 0, "fwd_bem_specify_els should succeed");
    }

    // ---- ConductorModel: Field/Potential Calculation ----

    void testBemFieldCalc()
    {
        // Test constant-collocation BEM field calculation for a single dipole.
        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_CONSTANT_COLL, 0);

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, raw.info.dev_head_t);
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_coils(coils.get());

        // Place a dipole inside the BEM surface
        Vector3f rd(0.0f, 0.0f, 0.06f); // ~6cm deep
        Vector3f Q(0.0f, 0.0f, 1e-8f);  // z-directed, 10 nAm

        VectorXf B = VectorXf::Zero(coils->ncoil());
        model->fwd_bem_field_calc(rd, Q, *coils, B);

        // Verify non-zero field at MEG sensors
        MNE_VERIFY2(B.norm() > 0, "BEM field should be non-zero for dipole inside head");
    }

    void testBemLinFieldCalc()
    {
        // Test linear-collocation BEM field calculation

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, raw.info.dev_head_t);
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_coils(coils.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);

        VectorXf B = VectorXf::Zero(coils->ncoil());
        model->fwd_bem_lin_field_calc(rd, Q, *coils, B);

        MNE_VERIFY2(B.norm() > 0, "Linear BEM field should be non-zero");
    }

    void testBemPotCalc()
    {
        // Test constant-collocation BEM potential calculation for EEG electrodes.
        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_CONSTANT_COLL, 0);

        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH)
                eegChs.push_back(raw.info.chs[i]);
        }
        auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_els(eegEls.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);

        VectorXf pot = VectorXf::Zero(eegEls->ncoil());
        model->fwd_bem_pot_calc(rd, Q, eegEls.get(), 0, pot);

        MNE_VERIFY2(pot.norm() > 0, "BEM potential should be non-zero for dipole");
    }

    void testBemLinPotCalc()
    {
        // Test linear-collocation BEM potential calculation

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        MNE_VERIFY(model != nullptr);
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH)
                eegChs.push_back(raw.info.chs[i]);
        }
        auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_els(eegEls.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);

        VectorXf pot = VectorXf::Zero(eegEls->ncoil());
        model->fwd_bem_lin_pot_calc(rd, Q, eegEls.get(), 0, pot);

        MNE_VERIFY2(pot.norm() > 0, "Linear BEM potential should be non-zero");
    }

    // ---- ConductorModel: Gradient Calculations ----

    void testBemFieldGradCalc()
    {
        // Test gradient of BEM MEG field with respect to dipole position.
        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_CONSTANT_COLL, 0);

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, raw.info.dev_head_t);
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_coils(coils.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);
        int nc = coils->ncoil();

        VectorXf xgrad = VectorXf::Zero(nc);
        VectorXf ygrad = VectorXf::Zero(nc);
        VectorXf zgrad = VectorXf::Zero(nc);

        model->fwd_bem_field_grad_calc(rd, Q, *coils, xgrad, ygrad, zgrad);

        // Gradients should be non-zero for a dipole inside the model
        float gradNorm = xgrad.norm() + ygrad.norm() + zgrad.norm();
        MNE_VERIFY2(gradNorm > 0, "BEM field gradients should be non-zero");
    }

    void testBemPotGradCalc()
    {
        // Test gradient of BEM EEG potential.
        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_CONSTANT_COLL, 0);

        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH)
                eegChs.push_back(raw.info.chs[i]);
        }
        auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_els(eegEls.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);
        int nc = eegEls->ncoil();

        VectorXf xgrad = VectorXf::Zero(nc);
        VectorXf ygrad = VectorXf::Zero(nc);
        VectorXf zgrad = VectorXf::Zero(nc);

        model->fwd_bem_pot_grad_calc(rd, Q, eegEls.get(), 0, xgrad, ygrad, zgrad);

        float gradNorm = xgrad.norm() + ygrad.norm() + zgrad.norm();
        MNE_VERIFY2(gradNorm > 0, "BEM potential gradients should be non-zero");
    }

    // ---- ConductorModel: Static Callbacks ----

    void testBemFieldCallback()
    {
        // Test the static callback interface used during forward computation

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, raw.info.dev_head_t);
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_coils(coils.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);
        VectorXf B = VectorXf::Zero(coils->ncoil());

        int ret = ConductorModel::fwd_bem_field(rd, Q, *coils, B, (void*)model.get());
        MNE_VERIFY(ret == 0);
        MNE_VERIFY(B.norm() > 0);
    }

    void testBemPotElsCallback()
    {
        // Test the static EEG potential callback

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath());
        model->fwd_bem_load_recompute_solution(bemSolPath(), FWD_BEM_LINEAR_COLL, 0);

        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH)
                eegChs.push_back(raw.info.chs[i]);
        }
        auto eegEls = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        mne::Transform head_mri_t = read_trans(transPath(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        model->fwd_bem_set_head_mri_t(head_mri_t);
        model->fwd_bem_specify_els(eegEls.get());

        Vector3f rd(0.0f, 0.0f, 0.06f);
        Vector3f Q(0.0f, 0.0f, 1e-8f);
        VectorXf pot = VectorXf::Zero(eegEls->ncoil());

        int ret = ConductorModel::fwd_bem_pot_els(rd, Q, *eegEls, pot, (void*)model.get());
        MNE_VERIFY(ret == 0);
        MNE_VERIFY(pot.norm() > 0);
    }

    // ---- ConductorModel: Sphere Field Functions ----

    void testSphereField()
    {
        // Test spherical head model MEG field computation

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL);

        Vector3f rd(0.0f, 0.02f, 0.06f);
        Vector3f Q(1e-8f, 0.0f, 0.0f);
        VectorXf Bval = VectorXf::Zero(coils->ncoil());

        // Sphere model origin
        float r0[3] = {0.0f, 0.0f, 0.04f};
        int ret = ConductorModel::fwd_sphere_field(rd, Q, *coils, Bval, r0);
        MNE_VERIFY(ret == 0);
        MNE_VERIFY2(Bval.norm() > 0, "Sphere model field should be non-zero");
    }

    void testSphereFieldVec()
    {
        // Test vectorized sphere field computation (3 dipole orientations)

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL);

        Vector3f rd(0.0f, 0.02f, 0.06f);
        MatrixXf Bval = MatrixXf::Zero(3, coils->ncoil());

        // Sphere model origin
        float r0[3] = {0.0f, 0.0f, 0.04f};
        int ret = ConductorModel::fwd_sphere_field_vec(rd, *coils, Bval, r0);
        MNE_VERIFY(ret == 0);
        MNE_VERIFY2(Bval.norm() > 0, "Vectorized sphere field should be non-zero");
    }

    void testSphereFieldGrad()
    {
        // Test sphere field with spatial gradients

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL);

        Vector3f rd(0.0f, 0.02f, 0.06f);
        Vector3f Q(1e-8f, 0.0f, 0.0f);
        int nc = coils->ncoil();
        VectorXf Bval = VectorXf::Zero(nc);
        VectorXf xgrad = VectorXf::Zero(nc);
        VectorXf ygrad = VectorXf::Zero(nc);
        VectorXf zgrad = VectorXf::Zero(nc);

        // Sphere model origin
        float r0[3] = {0.0f, 0.0f, 0.04f};
        int ret = ConductorModel::fwd_sphere_field_grad(rd, Q, *coils, Bval,
                                                        xgrad, ygrad, zgrad, r0);
        MNE_VERIFY(ret == 0);
        MNE_VERIFY(Bval.norm() > 0);
        float gradNorm = xgrad.norm() + ygrad.norm() + zgrad.norm();
        MNE_VERIFY2(gradNorm > 0, "Sphere field gradients should be non-zero");
    }

    // ---- ConductorModel: Magnetic Dipole Field ----

    void testMagDipoleField()
    {
        // Test magnetic dipole field computation (used for MEG sensor modeling)

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL);

        // Magnetic dipole at origin with z-directed moment
        Vector3f rm(0.0f, 0.0f, 0.0f);
        Vector3f M(0.0f, 0.0f, 1.0f);
        VectorXf Bval = VectorXf::Zero(coils->ncoil());

        int ret = ConductorModel::fwd_mag_dipole_field(rm, M, *coils, Bval, nullptr);
        MNE_VERIFY(ret == 0);
        MNE_VERIFY2(Bval.norm() > 0, "Magnetic dipole field should be non-zero");
    }

    void testMagDipoleFieldVec()
    {
        // Test vectorized magnetic dipole field (3 orientations simultaneously)

        auto coilDefs = SensorCoilSet::read_coil_defs(coilDefPath());
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> megChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_MEG_CH)
                megChs.push_back(raw.info.chs[i]);
        }
        auto coils = coilDefs->create_meg_coils(megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL);

        Vector3f rm(0.0f, 0.0f, 0.0f);
        MatrixXf Bval = MatrixXf::Zero(3, coils->ncoil());

        int ret = ConductorModel::fwd_mag_dipole_field_vec(rm, *coils, Bval, nullptr);
        MNE_VERIFY(ret == 0);
        MNE_VERIFY(Bval.norm() > 0);
    }

    struct MagneticFields
    {
        explicit MagneticFields(int n)
        : B(VectorXf::Zero(n))
        , Bvec(MatrixXf::Zero(3, n))
        , gx(VectorXf::Zero(n))
        , gy(VectorXf::Zero(n))
        , gz(VectorXf::Zero(n))
        {
        }

        VectorXf B;
        MatrixXf Bvec;
        VectorXf gx, gy, gz;
    };

    static SensorCoil& addCoil(SensorCoilSet& coils, int kind, int points = 1)
    {
        auto& coil = *coils.coils.emplace_back(std::make_unique<SensorCoil>(points));
        coil.coord_frame = coils.coord_frame;
        coil.coil_class = kind;
        coil.cosmag.col(2).setOnes();
        coil.w.setOnes();
        return coil;
    }

    void testSphereFieldLimits()
    {
        float origin[3] = {0.0f, 0.0f, 0.04f};
        constexpr float radius = 0.10f;
        constexpr float moment = 1e-8f; // 10 nA m along +x
        SensorCoilSet coils;
        coils.coord_frame = FIFFV_COORD_HEAD;
        auto& singular = addCoil(coils, FWD_COILC_MAG, 3);
        singular.rmag.col(2).setConstant(origin[2]);
        addCoil(coils, FWD_COILC_MAG).rmag(0, 2) = origin[2] + radius;
        addCoil(coils, FWD_COILC_EEG);
        auto& radialY = addCoil(coils, FWD_COILC_MAG);
        radialY.rmag.row(0) << 0, radius, origin[2];
        radialY.cosmag.row(0) << 0, 1, 0;

        auto [B, Bvec, gx, gy, gz] = MagneticFields(coils.ncoil());
        for (float d : {0.03f, 5e-6f, 0.0f}) {
            // Coincident point, antiparallel radius and zero radius must not affect subsequent sensors.
            singular.rmag(0, 1) = d;
            singular.rmag(1, 1) = d / 2;
            const auto source = singular.pos(0);
            MNE_COMPARE(ConductorModel::fwd_sphere_field(source, {moment, 0, 0}, coils, B, origin), 0);
            MNE_COMPARE(ConductorModel::fwd_sphere_field_vec(source, coils, Bvec, origin), 0);

            // For radial pick-ups the spherical volume currents contribute no radial field.
            // At +z the primary field is -mu0/(4 pi) Qx d / (R^2 + d^2)^(3/2).
            const double a = std::hypot(double(radius), double(d));
            const double gain = -1e-7 * d / std::pow(a, 3);
            MNE_VERIFY(std::abs(B[1] - moment * gain) <= 4e-6 * std::abs(moment * gain));
            MNE_VERIFY(std::abs(Bvec(0, 1) - gain) <= 4e-6 * std::abs(gain));
            MNE_COMPARE(Bvec(1, 1), 0.0f);
            MNE_COMPARE(Bvec(2, 1), 0.0f);
            for (int k : {0, 2, 3}) {
                MNE_COMPARE(B[k], 0.0f);
                MNE_VERIFY(Bvec.col(k).isZero(0));
            }

            B.setZero();
            MNE_COMPARE(ConductorModel::fwd_sphere_field_grad(source, {moment, 0, 0}, coils, B, gx, gy, gz, origin), 0);
            MNE_VERIFY(std::abs(B[1] - moment * gain) <= 4e-6 * std::abs(moment * gain));
            const double scale = -1e-7 * moment / std::pow(a, 5);
            const double dy = scale * (radius * radius - 2 * d * d);
            const double dz = scale * 3 * d * radius;
            const double axial = 1e-7 * moment / std::pow(radius - d, 3);
            MNE_VERIFY(std::abs(gy[1] - dy) <= 4e-6 * std::abs(dy));
            MNE_VERIFY(std::abs(gz[1] - dz) <= 4e-6 * std::abs(dz));
            MNE_VERIFY(std::abs(gz[3] - axial) <= 4e-6 * axial);
            MNE_VERIFY(gx.isZero(0));
            for (int k : {0, 2, 3}) {
                MNE_COMPARE(B[k], 0.0f);
                MNE_COMPARE(gy[k], 0.0f);
                if (k != 3)
                    MNE_COMPARE(gz[k], 0.0f);
            }
        }
    }

    void testMagneticDipoleLimits()
    {
        SensorCoilSet coils;
        coils.coord_frame = FIFFV_COORD_HEAD;
        addCoil(coils, FWD_COILC_UNKNOWN).rmag(0, 2) = 0.10f;
        // The coincident third point must not contaminate the axial difference.
        auto& axial = addCoil(coils, FWD_COILC_AXIAL_GRAD, 3);
        axial.rmag.col(2) << 0.10f, 0.20f, 0.0f;
        axial.w[1] = -1;
        addCoil(coils, FWD_COILC_MAG).rmag(0, 0) = 0.10f;
        addCoil(coils, FWD_COILC_EEG).rmag(0, 2) = 0.10f;

        MagneticFields fields(coils.ncoil());
        fields.B.setOnes();
        fields.Bvec.setOnes();
        constexpr float moment = 2e-9f; // A m^2 along +z
        MNE_COMPARE(ConductorModel::fwd_mag_dipole_field({0, 0, 0}, {0, 0, moment}, coils, fields.B, nullptr), 0);
        MNE_COMPARE(ConductorModel::fwd_mag_dipole_field_vec({0, 0, 0}, coils, fields.Bvec, nullptr), 0);

        // Gains in T/(A m^2): (mu0 / 4 pi) / r^3 times 2 on axis and -1 on the equator.
        const double gain[] = {0, 2e-7 * (1000 - 125), -1e-7 * 1000, 0};
        for (int k = 0; k < coils.ncoil(); ++k) {
            MNE_VERIFY(std::abs(fields.B[k] - moment * gain[k]) <= 1e-6 * std::abs(moment * gain[k]));
            MNE_COMPARE(fields.Bvec(0, k), 0.0f);
            MNE_COMPARE(fields.Bvec(1, k), 0.0f);
            MNE_VERIFY(std::abs(fields.Bvec(2, k) - gain[k]) <= 1e-6 * std::abs(gain[k]));
        }
    }

    void testMagneticFieldsSkipEegElectrodes()
    {
        // A magnetic dipole has no electric potential: the magnetic dipole fit uses these functions as its EEG model.
        // The sphere-model fields likewise apply to MEG coils only.
        Raw raw = read_raw_fif(rawPath()).value();
        std::vector<ChannelInfo> eegChs;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].kind == FIFFV_EEG_CH)
                eegChs.push_back(raw.info.chs[i]);
        }
        auto els = SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()));
        MNE_VERIFY(els && els->ncoil() > 0);
        const int n = els->ncoil();
        const Vector3f rd(0.0f, 0.02f, 0.06f);
        const Vector3f Q(1e-8f, 0.0f, 1e-8f);
        float r0[3] = {0.0f, 0.0f, 0.04f};

        auto [B, Bvec, gx, gy, gz] = MagneticFields(n);
        MNE_COMPARE(ConductorModel::fwd_mag_dipole_field(rd, Q, *els, B, nullptr), 0);
        MNE_COMPARE(B.norm(), 0.0f);
        MNE_COMPARE(ConductorModel::fwd_mag_dipole_field_vec(rd, *els, Bvec, nullptr), 0);
        MNE_COMPARE(Bvec.norm(), 0.0f);
        MNE_COMPARE(ConductorModel::fwd_sphere_field(rd, Q, *els, B, r0), 0);
        MNE_COMPARE(B.norm(), 0.0f);
        MNE_COMPARE(ConductorModel::fwd_sphere_field_grad(rd, Q, *els, B, gx, gy, gz, r0), 0);
        MNE_COMPARE(B.norm() + gx.norm() + gy.norm() + gz.norm(), 0.0f);
    }

    // ---- ConductorModel: make_guesses ----

    void testMakeGuesses()
    {
        // Test generating a guess point grid for dipole fitting.
        // Creates a regular grid of points inside a sphere and
        // excludes points too close to surfaces.
        float guessrad = 0.080f;        // 80mm sphere radius
        Vector3f r0(0.0f, 0.0f, 0.04f); // center of sphere
        float grid = 0.010f;            // 10mm grid spacing
        float exclude = 0.020f;         // exclude 20mm from surface
        float mindist = 0.005f;

        auto guess = ConductorModel::make_guesses(nullptr, guessrad, r0, grid, exclude, mindist);
        MNE_VERIFY(guess != nullptr);
        MNE_VERIFY2(guess->np > 0, "Should generate guess points");
        MNE_VERIFY2(guess->nuse > 0, "Should have in-use guess points");
        MNE_VERIFY(guess->rr.rows() == guess->np);
        MNE_VERIFY(guess->rr.cols() == 3);

        // All in-use guess points should be inside the sphere (within guessrad)
        // and at least 'exclude' away from the surface, and at least 'mindist' inside
        for (int i = 0; i < guess->np; ++i) {
            if (!guess->inuse[i])
                continue;
            float dist = (guess->rr.row(i).transpose().cast<float>() - r0).norm();
            MNE_VERIFY2(dist <= guessrad,
                        std::format("In-use guess point {} at distance {} exceeds sphere radius {}", i, dist, guessrad));
            MNE_VERIFY2(dist >= exclude,
                        std::format("In-use guess point {} at distance {} is closer than exclude {}", i, dist, exclude));
        }
    }

    // ---- ForwardCompensator ----

    void testFwdCompDataMembers()
    {
        // Test ForwardCompensator default construction and member initialization
        ForwardCompensator compData;
        MNE_VERIFY(!compData.is_compensated());
        MNE_VERIFY(compData.comp_coils == nullptr);
        MNE_VERIFY(compData.client == nullptr);
    }

    // ---- Full Forward Computation Pipeline ----

    void testComputeFwdPipeline()
    {
        // Test the complete forward computation pipeline using ForwardSolver.
        // This exercises forward_solver.cpp (initFwd, calculateFwd, populateMetadata)
        // which showed 0% coverage in existing reports.
        auto pSettings = std::make_shared<ForwardSolverSettings>();
        pSettings->include_meg = true;
        pSettings->include_eeg = true;
        pSettings->accurate = true;
        pSettings->srcname = srcPath();
        pSettings->measname = rawPath();
        pSettings->mriname = transPath();
        pSettings->transname.clear();
        pSettings->bemname = bem3Path();
        pSettings->mindist = 5.0f / 1000.0f;

        // Use a temporary output file
        std::string tmpDir = mne::utf8_from_path(std::filesystem::temp_directory_path());
        pSettings->solname = (tmpDir + "/test_fwd_coverage_output.fif");

        Raw raw = read_raw_fif(rawPath()).value();
        pSettings->pInfo = std::make_shared<Info>(raw.info);
        pSettings->checkIntegrity();

        auto pFwdComputer = std::make_shared<ForwardSolver>(pSettings);
        auto pFwd = pFwdComputer->calculateFwd();

        MNE_VERIFY(pFwd != nullptr);
        MNE_VERIFY(pFwd->nsource > 0);
        MNE_VERIFY(pFwd->nchan > 0);
        MNE_VERIFY(pFwd->sol.data.rows() > 0);
        MNE_VERIFY(pFwd->sol.data.cols() > 0);

        // Test updateHeadPos
        bool updated = pFwdComputer->updateHeadPos(raw.info.dev_head_t, *pFwd);
        MNE_VERIFY(updated);

        // Clean up temp file
        std::filesystem::remove(pSettings->solname);
    }
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFwdBemFieldComputation, MNE_TEST(testBemComputeSolution_linear), MNE_TEST(testBemComputeSolution_constant), MNE_TEST(testBemSpecifyCoils), MNE_TEST(testBemSpecifyEls), MNE_TEST(testBemFieldCalc), MNE_TEST(testBemLinFieldCalc), MNE_TEST(testBemPotCalc), MNE_TEST(testBemLinPotCalc), MNE_TEST(testBemFieldGradCalc), MNE_TEST(testBemPotGradCalc), MNE_TEST(testBemFieldCallback), MNE_TEST(testBemPotElsCallback), MNE_TEST(testSphereField), MNE_TEST(testSphereFieldVec), MNE_TEST(testSphereFieldGrad), MNE_TEST(testSphereFieldLimits), MNE_TEST(testMagDipoleField), MNE_TEST(testMagDipoleFieldVec), MNE_TEST(testMagneticDipoleLimits), MNE_TEST(testMagneticFieldsSkipEegElectrodes), MNE_TEST(testMakeGuesses), MNE_TEST(testFwdCompDataMembers), MNE_TEST(testComputeFwdPipeline))

#include <vector>
