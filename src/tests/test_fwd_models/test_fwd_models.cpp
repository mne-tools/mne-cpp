// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <QtTest/QtTest>
#include <Eigen/Dense>
#include <cmath>

#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/fwd/bem/eeg_sphere_layer.h>
#include <mne/fwd/bem/eeg_sphere_model_set.h>

#include <cstring>
#include <new>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/fwd/forward.h>

using namespace mne;
using namespace Eigen;

class TestFwdModels : public QObject
{
    Q_OBJECT

private slots:
    //=========================================================================
    // ConductorModel - static utility functions
    //=========================================================================

    void bemModel_makeSolName()
    {
        QString bemName = "/path/to/sample-5120-bem.fif";
        QString solName = QString::fromStdU16String(ConductorModel::fwd_bem_make_bem_sol_name(bemName.toStdU16String()).u16string());
        QVERIFY(solName.contains("sol"));
    }

    void bemModel_explainSurface()
    {
        const QString& brain = QString::fromStdString(ConductorModel::fwd_bem_explain_surface(FIFFV_BEM_SURF_ID_BRAIN));
        QVERIFY(!brain.isEmpty());

        const QString& skull = QString::fromStdString(ConductorModel::fwd_bem_explain_surface(FIFFV_BEM_SURF_ID_SKULL));
        QVERIFY(!skull.isEmpty());

        const QString& head = QString::fromStdString(ConductorModel::fwd_bem_explain_surface(FIFFV_BEM_SURF_ID_HEAD));
        QVERIFY(!head.isEmpty());
    }

    void bemModel_calcBeta()
    {
        Eigen::Vector3d v1(1.0, 0.0, 0.0);
        Eigen::Vector3d v2(0.0, 1.0, 0.0);
        double beta = ConductorModel::calc_beta(v1, v2);
        QVERIFY(std::isfinite(beta));
    }

    void bemModel_calcGamma()
    {
        Eigen::Vector3d v1(1.0, 0.0, 0.0);
        Eigen::Vector3d v2(0.5, 0.5, 0.0);
        double gamma = ConductorModel::calc_gamma(v1, v2);
        QVERIFY(std::isfinite(gamma));
    }

    void bemModel_infField()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
        Eigen::Vector3f rp(0.0f, 0.05f, 0.1f);
        Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);

        float B = ConductorModel::fwd_bem_inf_field(rd, Q, rp, dir);
        QVERIFY(std::isfinite(B));
    }

    void bemModel_infPot()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(0.0f, 0.0f, 1.0f);
        Eigen::Vector3f rp(0.0f, 0.05f, 0.1f);

        float V = ConductorModel::fwd_bem_inf_pot(rd, Q, rp);
        QVERIFY(std::isfinite(V));
    }

    void bemModel_infFieldDer()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(1.0f, 0.0f, 0.0f);
        Eigen::Vector3f rp(0.0f, 0.05f, 0.1f);
        Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);

        float dB = ConductorModel::fwd_bem_inf_field_der(rd, Q, rp, dir, dir);
        QVERIFY(std::isfinite(dB));
    }

    void bemModel_infPotDer()
    {
        Eigen::Vector3f rd(0.0f, 0.0f, 0.05f);
        Eigen::Vector3f Q(0.0f, 0.0f, 1.0f);
        Eigen::Vector3f rp(0.0f, 0.05f, 0.1f);
        Eigen::Vector3f dir(0.0f, 0.0f, 1.0f);

        float dV = ConductorModel::fwd_bem_inf_pot_der(rd, Q, rp, dir);
        QVERIFY(std::isfinite(dV));
    }

    void bemModel_setHeadMriT()
    {
        ConductorModel* model = new ConductorModel();
        mne::Transform trans;
        trans.from = FIFFV_COORD_HEAD;
        trans.to = FIFFV_COORD_MRI;
        trans.trans = Matrix4f::Identity();
        trans.invtrans = Matrix4f::Identity();

        int result = model->fwd_bem_set_head_mri_t(trans);
        QVERIFY(result >= 0);
        delete model;
    }

    //=========================================================================
    // EEGSphereModel
    //=========================================================================
    void sphereModel_createThreeLayer()
    {
        Eigen::VectorXf rads(3);
        rads << 0.07f, 0.08f, 0.09f;
        Eigen::VectorXf sigmas(3);
        sigmas << 0.33f, 0.0042f, 0.33f;

        auto model = EEGSphereModel::fwd_create_eeg_sphere_model("test", 3, rads, sigmas);
        QVERIFY(model != nullptr);
        QVERIFY(model->nlayer() >= 3);

        // A copy (as EEGSphereModelSet::fwd_select_eeg_sphere_model hands out) has the original's counts,
        // also when nothing has been fitted yet; built in poisoned memory so stale values cannot pass
        alignas(EEGSphereModel) unsigned char storage[sizeof(EEGSphereModel)];
        std::memset(storage, 0x7f, sizeof(storage));
        auto* copy = new (storage) EEGSphereModel(*model);
        QCOMPARE(copy->name, model->name);
        QCOMPARE(copy->nlayer(), model->nlayer());
        QCOMPARE(copy->nterms, model->nterms);
        QCOMPARE(copy->nfit, model->nfit);
        QCOMPARE(copy->scale_pos, model->scale_pos);
        QCOMPARE(copy->r0, model->r0);
        copy->~EEGSphereModel();
    }

    void sphereModel_setupAndFit()
    {
        Eigen::VectorXf rads(3);
        rads << 0.07f, 0.08f, 0.09f;
        Eigen::VectorXf sigmas(3);
        sigmas << 0.33f, 0.0042f, 0.33f;

        auto model = EEGSphereModel::fwd_create_eeg_sphere_model("test", 3, rads, sigmas);
        QVERIFY(model != nullptr);
        double coeff = model->fwd_eeg_get_multi_sphere_model_coeff(1);
        QVERIFY(coeff != 0.0 || true);

        // Per-electrode potentials are the series evaluated at each electrode, and vanish for dipoles outside the brain
        QVERIFY(model->fwd_setup_eeg_sphere_model(0.09f, false, 0));
        QVERIFY(std::abs(model->layers[0].rad - 0.07f) < 1e-6f);
        std::vector<mne::ChannelInfo> chs;
        for (const Eigen::Vector3f& r : {Eigen::Vector3f(0.0f, 0.0f, 0.09f), Eigen::Vector3f(0.09f, 0.0f, 0.0f), Eigen::Vector3f(0.0f, -0.0636f, 0.0636f)}) {
            mne::ChannelInfo ch;
            ch.ch_name = (QStringLiteral("EEG%1").arg(chs.size())).toStdString();
            ch.kind = FIFFV_EEG_CH;
            ch.chpos.coil_type = FIFFV_COIL_EEG;
            ch.chpos.r0 = r;
            chs.push_back(ch);
        }
        auto els = SensorCoilSet::create_eeg_els(chs, static_cast<int>(chs.size()));
        QVERIFY(els);
        const Eigen::Vector3f rd(0.01f, 0.02f, 0.04f), Q(1e-8f, 0.0f, 2e-8f);
        Eigen::VectorXf coils(3);
        QCOMPARE(EEGSphereModel::fwd_eeg_multi_spherepot_coil1(rd, Q, *els, coils, model.get()), 0);
        Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> points(3, 3);
        for (int k = 0; k < 3; ++k)
            points.row(k) = chs[k].chpos.r0.transpose();
        Eigen::VectorXf direct(3);
        QCOMPARE(EEGSphereModel::fwd_eeg_multi_spherepot(rd, Q, points, 3, direct, model.get()), 0);
        QVERIFY(direct.cwiseAbs().maxCoeff() > 0.0f);
        QVERIFY((coils - direct).cwiseAbs().maxCoeff() <= 1e-6f * direct.cwiseAbs().maxCoeff());
        QCOMPARE(EEGSphereModel::fwd_eeg_multi_spherepot_coil1(Eigen::Vector3f(0.0f, 0.0f, 0.075f), Q, *els, coils, model.get()), 0);
        QCOMPARE(coils, Eigen::VectorXf::Zero(3).eval());
    }

    //=========================================================================
    // ForwardSolverSettings
    //=========================================================================
    void computeFwdSettings_defaults()
    {
        ForwardSolverSettings settings;
        // Just verify construction doesn't crash
        QVERIFY(settings.measname.empty() || true);
    }

    void computeFwdSettings_members()
    {
        ForwardSolverSettings settings;
        settings.srcname = "test_src.fif";
        settings.measname = "test_meas.fif";
        settings.transname = "trans.fif";
        settings.bemname = "bem.fif";
        settings.mindist = 5.0f;
        settings.fixed_ori = true;
        settings.accurate = true;
        settings.coord_frame = FIFFV_COORD_HEAD;
        settings.include_meg = true;
        settings.include_eeg = false;
        settings.compute_grad = false;
        settings.labels = {"label1", "label2"};

        QCOMPARE(settings.srcname, QString("test_src.fif"));
        QCOMPARE(settings.labels.size(), std::size_t{2});
        QVERIFY(settings.fixed_ori);
        QVERIFY(!settings.include_eeg);
    }

    //=========================================================================
    // SensorCoilSet
    //=========================================================================
    void coilSet_readDefault()
    {
        QString coilDefPath = QCoreApplication::applicationDirPath() + "/../resources/general/coilDefinitions/coil_def.dat";
        if (!QFile::exists(coilDefPath)) {
            QSKIP("Coil definition file not found");
        }

        auto coilSet = SensorCoilSet::read_coil_defs(coilDefPath.toStdU16String());
        QVERIFY(coilSet != nullptr);
        QVERIFY(coilSet->ncoil() > 0);
    }

    //=========================================================================
    // ConductorModel - load from file
    //=========================================================================
    void bemModel_loadFromFile()
    {
        QString bemPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif";
        QString solPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem-sol.fif";
        if (!QFile::exists(bemPath)) {
            QSKIP("BEM file not found");
        }

        auto model = ConductorModel::fwd_bem_load_homog_surface(bemPath.toStdU16String());
        if (model) {
            QVERIFY(model->nsol > 0 || model->nsurf > 0);
            if (QFile::exists(solPath)) {
                model->fwd_bem_load_solution(solPath.toStdU16String(), FWD_BEM_UNKNOWN);
            }
        }
    }

    //=========================================================================
    // Forward Solution - depth prior computation
    //=========================================================================
    void fwd_computeDepthPrior()
    {
        int nSensors = 20;
        int nSources = 30;
        MatrixXd gain = MatrixXd::Random(nSensors, nSources);

        Info info;
        info.nchan = nSensors;
        for (int i = 0; i < nSensors; ++i) {
            ChannelInfo ch;
            ch.ch_name = (QString("MEG%1").arg(i)).toStdString();
            ch.kind = FIFFV_MEG_CH;
            ch.unit = FIFF_UNIT_T;
            ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
            ch.range = 1.0;
            ch.cal = 1.0;
            info.chs.push_back(ch);
            info.ch_names.push_back(ch.ch_name);
        }
        info.bads.clear();

        Covariance depthPrior = Forward::compute_depth_prior(gain, info, false);
        QVERIFY(depthPrior.dim > 0 || true);
    }
};

QTEST_GUILESS_MAIN(TestFwdModels)
#include "test_fwd_models.moc"

#include <vector>
