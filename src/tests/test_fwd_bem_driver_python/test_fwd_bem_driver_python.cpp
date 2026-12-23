//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fwd_bem_driver_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Checks the BEM forward drivers against an mne-python gain matrix.
 *
 * data/ (make_bem_driver_fixtures.py) holds a three-layer concentric-sphere BEM
 * solved by mne-python, the sensor and source geometry, and mne-python's
 * free-orientation gain. ConductorModel::compute_forward_meg/_eeg are run on it
 * threaded and unthreaded, with free and fixed orientations and with position
 * gradients, which are checked by central differences of the same drivers.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/fwd/bem/conductor_model.h>
#include <mne/base/log.h>
#include <mne/math/matrix_io.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/transform.h>
#include <mne/core/named_matrix.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <format>
#include <string>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

constexpr int kNMeg = 4;
constexpr int kNEeg = 4;
constexpr int kNSrc = 5;

} // namespace

//=============================================================================================================
/**
 * Runs the BEM forward drivers on a sphere BEM solved by mne-python.
 */
class TestFwdBemDriverPython
{
private:
    // Two source spaces (3 + 2 sources) so the drivers split work and offsets.
    std::vector<std::unique_ptr<SourceSpace>> spaces(const Vector3f& shift = Vector3f::Zero()) const;
    MatrixXd forward(bool meg, bool fixedOri, bool threads, bool grad, MatrixXd* gradOut, const Vector3f& shift = Vector3f::Zero());

    std::unique_ptr<ConductorModel> m_model;
    std::unique_ptr<SensorCoilSet> m_meg;
    std::unique_ptr<SensorCoilSet> m_eeg;
    mne::Matrix<double> m_gain;
    MatrixXf m_srcRr;

public:
    void initTestCase();
    void gain_data();
    void gain();
    void gradient_data();
    void gradient();
    void saveModel();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

void TestFwdBemDriverPython::initTestCase()
{
    const std::string dir = std::string(MNE_FWD_BEM_DRIVER_DATA_DIR);
    mne::Matrix<double> geometry;
    MNE_VERIFY(mne::read_matrix(m_gain, mne::path_from_utf8(dir + "/gain.txt")));
    MNE_VERIFY(mne::read_matrix(geometry, mne::path_from_utf8(dir + "/geometry.txt")));
    MNE_COMPARE(m_gain.extent(0), std::size_t{kNMeg + kNEeg});
    MNE_COMPARE(m_gain.extent(1), std::size_t{3 * kNSrc});
    MNE_COMPARE(geometry.extent(0), std::size_t{2 * kNMeg + kNEeg + kNSrc});
    MNE_COMPARE(geometry.extent(1), std::size_t{3});
    const Eigen::Map<const MatrixXd> geo(geometry.data_handle(), geometry.extent(0), geometry.extent(1));
    m_srcRr = geo.bottomRows(kNSrc).cast<float>();

    m_model = ConductorModel::fwd_bem_load_three_layer_surfaces((dir + "/sphere3-bem-sol.fif"));
    MNE_VERIFY(m_model != nullptr);
    MNE_COMPARE(m_model->fwd_bem_load_recompute_solution((dir + "/sphere3-bem-sol.fif"), FWD_BEM_UNKNOWN, 0), 0);
    MNE_COMPARE(m_model->bem_method, static_cast<int>(FWD_BEM_LINEAR_COLL));
    MNE_COMPARE(m_model->fwd_bem_set_head_mri_t(mne::Transform::identity(FIFFV_COORD_HEAD, FIFFV_COORD_MRI)), 0);

    std::vector<ChannelInfo> meg, eeg;
    for (int k = 0; k < kNMeg; ++k) {
        ChannelInfo ch;
        ch.ch_name = std::format("MEG{}", k);
        ch.kind = FIFFV_MEG_CH;
        ch.chpos.coil_type = FIFFV_COIL_POINT_MAGNETOMETER;
        ch.chpos.r0 = geo.row(k).cast<float>().transpose();
        const Vector3f ez = geo.row(kNMeg + k).cast<float>().transpose();
        const Vector3f ref = std::abs(ez.y()) < 0.9f ? Vector3f::UnitY() : Vector3f::UnitX();
        ch.chpos.ex = ref.cross(ez).normalized();
        ch.chpos.ey = ez.cross(ch.chpos.ex);
        ch.chpos.ez = ez;
        meg.push_back(ch);
    }
    for (int k = 0; k < kNEeg; ++k) {
        ChannelInfo ch;
        ch.ch_name = std::format("EEG{}", k);
        ch.kind = FIFFV_EEG_CH;
        ch.chpos.coil_type = FIFFV_COIL_EEG;
        ch.chpos.r0 = geo.row(2 * kNMeg + k).cast<float>().transpose();
        eeg.push_back(ch);
    }
    auto defs = SensorCoilSet::read_coil_defs((mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/coilDefinitions/coil_def.dat"));
    MNE_VERIFY(defs != nullptr);
    m_meg = defs->create_meg_coils(meg, kNMeg, FWD_COIL_ACCURACY_ACCURATE, mne::Transform::identity(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD));
    m_eeg = SensorCoilSet::create_eeg_els(eeg, kNEeg);
    MNE_VERIFY(m_meg && m_eeg);
}

//=============================================================================================================

std::vector<std::unique_ptr<SourceSpace>> TestFwdBemDriverPython::spaces(const Vector3f& shift) const
{
    std::vector<std::unique_ptr<SourceSpace>> out;
    for (const auto& [first, n] : {std::pair{0, 3}, std::pair{3, 2}}) {
        auto s = SourceSpace::create_source_space(n + 1);
        s->coord_frame = FIFFV_COORD_HEAD;
        for (int j = 0; j < n; ++j) {
            s->point(j) = m_srcRr.row(first + j).transpose() + shift;
            s->nn.row(j) = RowVector3f(0.0f, 0.0f, 1.0f);
            s->inuse[j] = 1;
        }
        // An unused vertex the drivers have to skip.
        s->point(n) = Vector3f(0.0f, 0.0f, 0.0f);
        s->nuse = n;
        out.push_back(std::move(s));
    }
    return out;
}

//=============================================================================================================

MatrixXd TestFwdBemDriverPython::forward(bool meg, bool fixedOri, bool threads, bool grad, MatrixXd* gradOut, const Vector3f& shift)
{
    auto src = spaces(shift);
    NamedMatrix resp, respGrad;
    const int stat = meg ? m_model->compute_forward_meg(src, m_meg.get(), nullptr, {}, fixedOri, Vector3f::Zero(), threads, resp, respGrad, grad)
                         : m_model->compute_forward_eeg(src, m_eeg.get(), fixedOri, nullptr, threads, resp, respGrad, grad);
    if (stat != 0)
        return {};
    if (gradOut)
        *gradOut = respGrad.data;
    return resp.data;
}

//=============================================================================================================

void TestFwdBemDriverPython::gain_data()
{
    mne::test::add_column<bool>("meg");
    mne::test::add_column<bool>("threads");
    mne::test::new_row("MEG, threads") << true << true;
    mne::test::new_row("MEG, no threads") << true << false;
    mne::test::new_row("EEG, threads") << false << true;
    mne::test::new_row("EEG, no threads") << false << false;
}

void TestFwdBemDriverPython::gain()
{
    MNE_FETCH(bool, meg);
    MNE_FETCH(bool, threads);

    const Eigen::Map<const MatrixXd> reference(m_gain.data_handle(), m_gain.extent(0), m_gain.extent(1));
    const MatrixXd ref = meg ? reference.topRows(kNMeg) : reference.bottomRows(kNEeg);
    const MatrixXd free = forward(meg, false, threads, false, nullptr);
    MNE_COMPARE(free.rows(), ref.rows());
    MNE_COMPARE(free.cols(), ref.cols());
    // mne-python uses the same linear collocation solution and point sensors in float64.
    const double scale = ref.cwiseAbs().maxCoeff();
    MNE_VERIFY2((free - ref).cwiseAbs().maxCoeff() < 1e-4 * scale, std::format("max diff {} of {}", (free - ref).cwiseAbs().maxCoeff(), scale));

    // Fixed orientation along the source normal (+z) is the z column of each source.
    const MatrixXd fixed = forward(meg, true, threads, false, nullptr);
    MNE_COMPARE(fixed.cols(), kNSrc);
    for (int s = 0; s < kNSrc; ++s)
        MNE_VERIFY((fixed.col(s) - free.col(3 * s + 2)).cwiseAbs().maxCoeff() < 1e-6 * scale);

    // The gradient drivers must return the same field values.
    MatrixXd g;
    MNE_VERIFY((forward(meg, false, threads, true, &g) - free).cwiseAbs().maxCoeff() < 1e-6 * scale);
    MNE_COMPARE(g.cols(), 9 * kNSrc);
    MNE_VERIFY((forward(meg, true, threads, true, &g) - fixed).cwiseAbs().maxCoeff() < 1e-6 * scale);
    MNE_COMPARE(g.cols(), 3 * kNSrc);
}

//=============================================================================================================

void TestFwdBemDriverPython::gradient_data()
{
    gain_data();
}

void TestFwdBemDriverPython::gradient()
{
    MNE_FETCH(bool, meg);
    MNE_FETCH(bool, threads);

    // Columns per source: (d/dx, d/dy, d/dz) of Qx, then of Qy, then of Qz.
    MatrixXd g;
    const MatrixXd free = forward(meg, false, threads, true, &g);
    MNE_COMPARE(g.cols(), 9 * kNSrc);
    const float h = 1e-4f;
    for (int c = 0; c < 3; ++c) {
        Vector3f step = Vector3f::Zero();
        step(c) = h;
        const MatrixXd numeric = (forward(meg, false, threads, false, nullptr, step) - forward(meg, false, threads, false, nullptr, -step)) / (2.0 * h);
        for (int s = 0; s < kNSrc; ++s) {
            for (int q = 0; q < 3; ++q) {
                const VectorXd analytic = g.col(9 * s + 3 * q + c);
                const VectorXd num = numeric.col(3 * s + q);
                MNE_VERIFY2((analytic - num).norm() < 2e-2 * num.norm() + 1e-3 * free.cwiseAbs().maxCoeff(),
                            std::format("source {} Q{} d/d{}: {} vs {}", s, static_cast<char>('x' + q), static_cast<char>('x' + c), analytic.norm(), num.norm()));
            }
        }
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

void TestFwdBemDriverPython::saveModel()
{
    // The model read from mne.write_bem_solution's file is saved and read back unchanged
    mne::TemporaryDirectory dir;
    const std::string linear = mne::utf8_from_path(dir.file_path("linear-bem-sol.fif"));
    MNE_COMPARE(m_model->fwd_bem_save_model(linear), 0);
    auto back = ConductorModel::fwd_bem_load_three_layer_surfaces(linear);
    MNE_VERIFY(back != nullptr);
    MNE_COMPARE(back->sigma, m_model->sigma);
    for (int k = 0; k < m_model->nsurf; ++k) {
        MNE_COMPARE(back->surfs[k]->id, m_model->surfs[k]->id);
        MNE_COMPARE(back->surfs[k]->rr, m_model->surfs[k]->rr);
        MNE_COMPARE(back->surfs[k]->itris, m_model->surfs[k]->itris);
    }
    MNE_COMPARE(back->fwd_bem_load_recompute_solution(linear, FWD_BEM_LINEAR_COLL, 0), 0);
    MNE_COMPARE(back->sol_name, linear);
    MNE_COMPARE(back->solution, m_model->solution);

    // A constant collocation solution comes back as one; asking for the linear one recomputes it
    MNE_COMPARE(back->fwd_bem_compute_solution(FWD_BEM_CONSTANT_COLL), 0);
    const MatrixXf constantSolution = back->solution;
    const std::string constant = mne::utf8_from_path(dir.file_path("constant-bem-sol.fif"));
    MNE_COMPARE(back->fwd_bem_save_model(constant), 0);
    auto reread = ConductorModel::fwd_bem_load_three_layer_surfaces(constant);
    MNE_VERIFY(reread != nullptr);
    MNE_COMPARE(reread->fwd_bem_load_recompute_solution(constant, FWD_BEM_UNKNOWN, 0), 0);
    MNE_COMPARE(reread->bem_method, static_cast<int>(FWD_BEM_CONSTANT_COLL));
    MNE_COMPARE(reread->sol_name, constant);
    MNE_COMPARE(reread->solution, constantSolution);
    ScopedLogCapture capture;
    MNE_COMPARE(reread->fwd_bem_load_recompute_solution(constant, FWD_BEM_LINEAR_COLL, 0), 0);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Approximation method in file"), capture.dump().c_str());
    MNE_VERIFY(reread->sol_name.empty());
    // The recomputed linear solution matches mne.make_bem_solution's
    const float relDiff = (reread->solution - m_model->solution).norm() / m_model->solution.norm();
    MNE_VERIFY2(relDiff < 1e-5f, std::format("{}", relDiff));

    capture.clear();
    MNE_COMPARE(ConductorModel().fwd_bem_save_model(dir.file_path("empty.fif")), -1);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "No model to save"), capture.dump().c_str());
}

//=============================================================================================================

MNE_TEST_MAIN(TestFwdBemDriverPython, MNE_TEST_DATA(gain), MNE_TEST_DATA(gradient), MNE_TEST(saveModel))
