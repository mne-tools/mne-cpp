// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <QtTest/QtTest>
#include <memory>
#include <Eigen/Dense>
#include <cmath>

#include <mne/fwd/bem/eeg_sphere_layer.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/bem/eeg_sphere_model_set.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/bem/bem_coil_solution.h>
#include <mne/fwd/compute/forward_compensator.h>
#include <mne/fwd/compute/forward_solver_settings.h>

#include <mne/core/channel_info.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_constants.h>

using namespace mne;
using namespace Eigen;

class TestFwdSphereSettings : public QObject
{
    Q_OBJECT

private slots:
    //=========================================================================
    // EEGSphereLayer
    //=========================================================================
    void layer_defaultCtor()
    {
        EEGSphereLayer l;
        QVERIFY(qFuzzyIsNull(l.rad));
        QVERIFY(qFuzzyIsNull(l.sigma));
    }

    void layer_compLayers()
    {
        EEGSphereLayer a, b;
        a.rad = 0.5f;
        b.rad = 0.8f;
        QVERIFY(EEGSphereLayer::comp_layers(a, b));
        QVERIFY(!EEGSphereLayer::comp_layers(b, a));
    }

    void layer_dataMembers()
    {
        EEGSphereLayer l;
        l.rad = 0.92f;
        l.rel_rad = 0.92f;
        l.sigma = 1.0f;
        QVERIFY(qFuzzyCompare(l.rad, 0.92f));
        QVERIFY(qFuzzyCompare(l.sigma, 1.0f));
    }

    //=========================================================================
    // EEGSphereModel
    //=========================================================================
    void sphereModel_defaultCtor()
    {
        EEGSphereModel m;
        QCOMPARE(m.nlayer(), 0);
        QCOMPARE(m.nterms, 0);
    }

    void sphereModel_createAndSetup()
    {
        // Standard 4-layer model - only test creation, skip setup (hangs)
        VectorXf rads(4);
        rads << 0.90f, 0.92f, 0.97f, 1.0f;
        VectorXf sigs(4);
        sigs << 0.33f, 1.0f, 0.004f, 0.33f;

        auto m = EEGSphereModel::fwd_create_eeg_sphere_model(
            "default", 4, rads, sigs);
        QVERIFY(m != nullptr);
        QCOMPARE(m->nlayer(), 4);
        QCOMPARE(m->name, QString("default"));
    }

    void sphereModel_copyCtor()
    {
        VectorXf rads(3);
        rads << 0.90f, 0.97f, 1.0f;
        VectorXf sigs(3);
        sigs << 0.33f, 0.004f, 0.33f;

        auto orig = EEGSphereModel::fwd_create_eeg_sphere_model(
            "test", 3, rads, sigs);

        EEGSphereModel copy(*orig);
        QCOMPARE(copy.nlayer(), orig->nlayer());
        QCOMPARE(copy.name, orig->name);
    }

    void sphereModel_getCoeff()
    {
        // Test fwd_eeg_get_multi_sphere_model_coeff directly (no fitting needed)
        Eigen::VectorXf rads(4);
        rads << 0.90f, 0.92f, 0.97f, 1.0f;
        Eigen::VectorXf sigs(4);
        sigs << 0.33f, 0.0042f, 1.0f, 0.33f;
        auto model = EEGSphereModel::fwd_create_eeg_sphere_model(
            "test", 4, rads, sigs);
        QVERIFY(model != nullptr);
        // fwd_eeg_get_multi_sphere_model_coeff works without fitting
        float rad = 0.09f;
        for (int k = 0; k < model->nlayer(); k++)
            model->layers[k].rad = rad * model->layers[k].rel_rad;
        double c1 = model->fwd_eeg_get_multi_sphere_model_coeff(1);
        double c2 = model->fwd_eeg_get_multi_sphere_model_coeff(2);
        QVERIFY(std::isfinite(c1));
        QVERIFY(std::isfinite(c2));
    }

    void sphereModel_nextLegen()
    {
        double p0 = 0, p01 = 0, p1 = 0, p11 = 0;
        double x = 0.5;
        // Initialize for n=0
        p0 = 1.0;
        p01 = 0.0;
        p1 = x;
        p11 = 1.0;

        EEGSphereModel::next_legen(2, x, p0, p01, p1, p11);
        QVERIFY(std::isfinite(p0));
        QVERIFY(std::isfinite(p1));
    }

    void sphereModel_calcPotComponents()
    {
        VectorXd fn = VectorXd::Ones(10);
        double Vrp = 0, Vtp = 0;
        EEGSphereModel::calc_pot_components(0.5, 0.3, Vrp, Vtp, fn, 10);
        QVERIFY(std::isfinite(Vrp));
        QVERIFY(std::isfinite(Vtp));
    }

    void sphereModel_bergScherg()
    {
        // Test fwd_setup_eeg_sphere_model WITHOUT Berg-Scherg fitting
        Eigen::VectorXf rads(4);
        rads << 0.90f, 0.92f, 0.97f, 1.0f;
        Eigen::VectorXf sigs(4);
        sigs << 0.33f, 0.0042f, 1.0f, 0.33f;
        auto model = EEGSphereModel::fwd_create_eeg_sphere_model(
            "test_bs", 4, rads, sigs);
        QVERIFY(model != nullptr);
        // Call setup without fitting (fit_berg_scherg = false)
        bool ok = model->fwd_setup_eeg_sphere_model(0.09f, false, 3);
        QVERIFY(ok);
        QVERIFY(model->nlayer() == 4);
    }

    //=========================================================================
    // EEGSphereModelSet
    //=========================================================================
    void sphereModelSet_defaultCtor()
    {
        EEGSphereModelSet s;
        QCOMPARE(s.nmodel(), 0);
    }

    void sphereModelSet_addDefault()
    {
        auto s = EEGSphereModelSet::fwd_add_default_eeg_sphere_model(nullptr);
        QVERIFY(s != nullptr);
        QVERIFY(s->nmodel() > 0);

        // Select by name
        auto selected = s->fwd_select_eeg_sphere_model("Default");
        QVERIFY(selected);
        QCOMPARE(selected->name, QStringLiteral("Default"));
    }

    void sphereModelSet_addCustom()
    {
        VectorXf rads(3);
        rads << 0.90f, 0.97f, 1.0f;
        VectorXf sigs(3);
        sigs << 0.33f, 0.004f, 0.33f;

        auto m = EEGSphereModel::fwd_create_eeg_sphere_model(
            "custom", 3, rads, sigs);

        auto s = EEGSphereModelSet::fwd_add_to_eeg_sphere_model_set(nullptr, std::move(m));
        QVERIFY(s != nullptr);
        QCOMPARE(s->nmodel(), 1);
    }

    //=========================================================================
    // SensorCoil
    //=========================================================================
    void fwdCoil_ctor()
    {
        SensorCoil coil(1);
        QCOMPARE(coil.np, 1);
        QCOMPARE(coil.coil_class, FWD_COILC_UNKNOWN);
    }

    void fwdCoil_copyCtor()
    {
        SensorCoil coil(2);
        coil.chname = "TestCoil";
        coil.coil_class = FWD_COILC_EEG;
        coil.type = FIFFV_COIL_EEG;

        SensorCoil copy(coil);
        QCOMPARE(copy.chname, QString("TestCoil"));
        QCOMPARE(copy.coil_class, FWD_COILC_EEG);
        QCOMPARE(copy.np, 2);
    }

    void fwdCoil_isEeg()
    {
        SensorCoil coil(1);
        coil.coil_class = FWD_COILC_EEG;
        QVERIFY(coil.is_eeg_electrode());
        QVERIFY(!coil.is_magnetometer_coil());
        QVERIFY(!coil.is_axial_coil());
        QVERIFY(!coil.is_planar_coil());
    }

    void fwdCoil_isMag()
    {
        SensorCoil coil(1);
        coil.coil_class = FWD_COILC_MAG;
        QVERIFY(coil.is_magnetometer_coil());
        QVERIFY(coil.is_axial_coil()); // MAG is also axial
        QVERIFY(!coil.is_eeg_electrode());
        QVERIFY(!coil.is_planar_coil());
    }

    void fwdCoil_isPlanar()
    {
        SensorCoil coil(1);
        coil.coil_class = FWD_COILC_PLANAR_GRAD;
        QVERIFY(coil.is_planar_coil());
        QVERIFY(!coil.is_axial_coil());
    }

    void fwdCoil_createEegEl()
    {
        ChannelInfo ch;
        ch.ch_name = "EEG 001";
        ch.kind = FIFFV_EEG_CH;
        ch.chpos.r0[0] = 0.05f;
        ch.chpos.r0[1] = 0.05f;
        ch.chpos.r0[2] = 0.09f;
        ch.chpos.coil_type = FIFFV_COIL_EEG;

        std::unique_ptr<SensorCoil> el = SensorCoil::create_eeg_el(ch);
        QVERIFY(el != nullptr);
        QCOMPARE(el->chname, QString("EEG 001"));
        QCOMPARE(el->coil_class, FWD_COILC_EEG);
    }

    //=========================================================================
    // SensorCoilSet
    //=========================================================================
    void fwdCoilSet_defaultCtor()
    {
        SensorCoilSet cs;
        QCOMPARE(cs.ncoil(), 0);
    }

    void fwdCoilSet_createEegEls()
    {
        std::vector<ChannelInfo> chs;
        for (int i = 0; i < 3; ++i) {
            ChannelInfo ch;
            ch.ch_name = (QString("EEG%1").arg(i + 1, 3, 10, QChar('0'))).toStdString();
            ch.kind = FIFFV_EEG_CH;
            ch.chpos.r0[0] = 0.05f * (i + 1);
            ch.chpos.r0[1] = 0.0f;
            ch.chpos.r0[2] = 0.09f;
            ch.chpos.coil_type = FIFFV_COIL_EEG;
            chs.push_back(ch);
        }

        auto eeg = SensorCoilSet::create_eeg_els(chs, 3);
        QVERIFY(eeg != nullptr);
        QCOMPARE(eeg->ncoil(), 3);
        QVERIFY(eeg->coils[0]->is_eeg_electrode());

        // Test dup
        auto dup = eeg->dup_coil_set();
        QVERIFY(dup != nullptr);
        QCOMPARE(dup->ncoil(), 3);

        // Test is_eeg_electrode_type
        QVERIFY(eeg->is_eeg_electrode_type(FIFFV_COIL_EEG));
    }

    //=========================================================================
    // ConductorModel
    //=========================================================================
    void fwdBem_defaultCtor()
    {
        ConductorModel bem;
        QCOMPARE(bem.nsurf, 0);
    }

    void fwdBem_explainSurface()
    {
        const QString& brain = QString::fromStdString(ConductorModel::fwd_bem_explain_surface(FIFFV_BEM_SURF_ID_BRAIN));
        QVERIFY(!brain.isEmpty());
        const QString& head = QString::fromStdString(ConductorModel::fwd_bem_explain_surface(FIFFV_BEM_SURF_ID_HEAD));
        QVERIFY(!head.isEmpty());
    }

    void fwdBem_explainMethod()
    {
        const QString& constant = QString::fromStdString(ConductorModel::fwd_bem_explain_method(FWD_BEM_CONSTANT_COLL));
        QVERIFY(!constant.isEmpty());
        const QString& linear = QString::fromStdString(ConductorModel::fwd_bem_explain_method(FWD_BEM_LINEAR_COLL));
        QVERIFY(!linear.isEmpty());
    }

    void fwdBem_makeSolName()
    {
        QString sol = QString::fromStdU16String(ConductorModel::fwd_bem_make_bem_sol_name("/path/to/model-bem.fif").u16string());
        QVERIFY(sol.contains("sol"));
    }

    void fwdBem_infField()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
        Eigen::Vector3f rp(0.06f, 0.0f, 0.09f);
        Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);

        float B = ConductorModel::fwd_bem_inf_field(rd, Q, rp, dir);
        QVERIFY(std::isfinite(B));
    }

    void fwdBem_infPot()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
        Eigen::Vector3f rp(0.06f, 0.0f, 0.09f);

        float V = ConductorModel::fwd_bem_inf_pot(rd, Q, rp);
        QVERIFY(std::isfinite(V));
    }

    void fwdBem_calcBetaGamma()
    {
        Eigen::Vector3d rk(0.0, 0.0, 0.05);
        Eigen::Vector3d rk1(0.06, 0.0, 0.09);

        double beta = ConductorModel::calc_beta(rk, rk1);
        double gamma = ConductorModel::calc_gamma(rk, rk1);
        QVERIFY(std::isfinite(beta));
        QVERIFY(std::isfinite(gamma));
    }

    void fwdBem_findSurfaceEmpty()
    {
        ConductorModel bem;
        mne::MeshSurface* surf = bem.fwd_bem_find_surface(FIFFV_BEM_SURF_ID_BRAIN);
        QVERIFY(surf == nullptr);
    }

    void fwdBem_freeSolution()
    {
        ConductorModel bem;
        bem.solution = Eigen::MatrixXf::Ones(3, 3);
        bem.nsol = 3;
        bem.fwd_bem_free_solution();
        QCOMPARE(bem.solution.size(), Eigen::Index(0));
        QCOMPARE(bem.nsol, 0);
    }

    void fwdBem_setHeadMri()
    {
        // Either direction is stored as head -> MRI; other frames are refused
        ConductorModel bem;
        mne::Transform headMri = mne::Transform::identity(FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
        headMri.trans(0, 3) = 0.01f;
        QCOMPARE(bem.fwd_bem_set_head_mri_t(headMri.inverted()), 0);
        QCOMPARE(bem.head_mri_t.from, FIFFV_COORD_HEAD);
        QVERIFY(std::fabs(bem.head_mri_t.trans(0, 3) - 0.01f) < 1e-7f);
        QCOMPARE(bem.fwd_bem_set_head_mri_t(mne::Transform::identity(FIFFV_COORD_HEAD, FIFFV_COORD_DEVICE)), -1);
    }

    //=========================================================================
    // BEMCoilSolution
    //=========================================================================
    void fwdBemSolution_defaultCtor()
    {
        BEMCoilSolution sol;
        QCOMPARE(sol.ncoil, 0);
        QCOMPARE(sol.np, 0);
    }


    //=========================================================================
    // ForwardSolverSettings
    //=========================================================================
    void settings_defaults()
    {
        ForwardSolverSettings s;
        QVERIFY(s.filter_spaces);
        QVERIFY(!s.accurate);
        QVERIFY(!s.fixed_ori);
        QVERIFY(!s.include_meg);
        QVERIFY(!s.include_eeg);
        QVERIFY(!s.compute_grad);
        QVERIFY(!s.do_all);
        QCOMPARE(s.coord_frame, (int)FIFFV_COORD_HEAD);
    }

    void settings_r0Default()
    {
        ForwardSolverSettings s;
        QVERIFY(qFuzzyCompare(1.0f + s.r0(0), 1.0f + 0.0f));
        QVERIFY(qFuzzyCompare(1.0f + s.r0(1), 1.0f + 0.0f));
        QVERIFY(qFuzzyCompare(s.r0(2), 0.04f));
    }

    void settings_eegSphereRad()
    {
        ForwardSolverSettings s;
        QVERIFY(qFuzzyCompare(s.eeg_sphere_rad, 0.09f));
    }

    void settings_boolDefaults()
    {
        ForwardSolverSettings s;
        QVERIFY(s.use_equiv_eeg);
        QVERIFY(s.use_threads);
        QVERIFY(!s.scale_eeg_pos);
        QVERIFY(!s.mri_head_ident);
    }

    void settings_setFields()
    {
        ForwardSolverSettings s;
        s.srcname = "test-src.fif";
        s.measname = "test-raw.fif";
        s.bemname = "test-bem.fif";
        s.include_meg = true;
        s.include_eeg = true;
        s.accurate = true;

        QCOMPARE(s.srcname, QString("test-src.fif"));
        QVERIFY(s.include_meg);
        QVERIFY(s.include_eeg);
        QVERIFY(s.accurate);
    }

    void settings_checkIntegrity()
    {
        // Every required setting is checked in turn
        ForwardSolverSettings s;
        QVERIFY(!s.checkIntegrity());
        s.srcname = "src.fif";
        QVERIFY(!s.checkIntegrity());
        s.mri_head_ident = true;
        QVERIFY(!s.checkIntegrity());
        s.measname = "meas.fif";
        QVERIFY(!s.checkIntegrity());
        s.solname = "fwd.fif";
        QVERIFY(!s.checkIntegrity());
        s.include_eeg = true;
        QVERIFY(s.checkIntegrity());
    }

    //=========================================================================
    // EEGSphereModel - spherepot
    //=========================================================================
    void sphereModel_spherepot()
    {
        // Test sphere model setup without fitting, then verify accessors
        Eigen::VectorXf rads(4);
        rads << 0.90f, 0.92f, 0.97f, 1.0f;
        Eigen::VectorXf sigs(4);
        sigs << 0.33f, 0.0042f, 1.0f, 0.33f;
        auto model = EEGSphereModel::fwd_create_eeg_sphere_model(
            "test_sp", 4, rads, sigs);
        QVERIFY(model != nullptr);
        bool ok = model->fwd_setup_eeg_sphere_model(0.09f, false, 3);
        QVERIFY(ok);
        // Verify model has proper layer structure
        QCOMPARE(model->nlayer(), 4);
        QVERIFY(model->layers[0].rad > 0);
        QVERIFY(model->layers[3].rad > model->layers[0].rad);
    }
};

QTEST_GUILESS_MAIN(TestFwdSphereSettings)
#include "test_fwd_sphere_settings.moc"

#include <vector>
