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
#include <mne/fwd/forward.h>
#include <mne/fs/label.h>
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
    void selectedGradients();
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

void TestFwdBemDriverPython::selectedGradients()
{
    // MNE-Python 1.13.2: make_forward_solution on geometry.txt and sphere3-bem-sol.fif, projected onto
    // the two oblique normals below. Central differences of the projected gain with h = 0.1 mm in head
    // coordinates. Rows MEG1, MEG3, EEG1, EEG3; x/y/z derivatives per source in T or V per (A m) per metre.
    constexpr double gradients[4][6] = {
        {-2.34638232e-5, -5.37682252e-6, -6.01871366e-5, -1.22337622e-4, 2.45959254e-5, -1.09504275e-4},
        {1.30470646e-4, -1.29486268e-4, 1.94266989e-4, -2.52579262e-6, -2.56918685e-6, -8.34774468e-6},
        {181.943068, -175.710895, -39.2591204, -436.544051, -193.281264, -78.3571187},
        {283.725043, 395.291280, 72.5231430, -24.6886906, -227.152262, -372.328867},
    };
    const RowVector3f leftNormal(0.6f, 0.8f, 0.0f);
    const RowVector3f rightNormal = RowVector3f(-2, 1, 2) / 3.0f;
    Label left, right;
    left.hemi = 0;
    left.vertices = VectorXi::Constant(1, 2);
    right.hemi = 1;
    right.vertices = VectorXi::Constant(1, 0);
    for (const bool meg : {true, false}) {
        auto src = spaces();
        src[0]->nn.row(2) = leftNormal;
        src[1]->nn.row(0) = rightNormal;
        Forward fwd;
        const int status = meg ? m_model->compute_forward_meg(src, m_meg.get(), nullptr, {}, false, Vector3f::Zero(), false, fwd.sol, fwd.sol_grad, true)
                               : m_model->compute_forward_eeg(src, m_eeg.get(), false, nullptr, false, fwd.sol, fwd.sol_grad, true);
        MNE_COMPARE(status, 0);
        fwd.source_ori = FIFFV_MNE_FREE_ORI;
        fwd.coord_frame = FIFFV_COORD_HEAD;
        fwd.nsource = kNSrc;
        for (const auto& space : src) {
            space->update_inuse(space->inuse);
            fwd.src.append(*space);
        }
        fwd.nchan = fwd.info.nchan = fwd.sol.nrow;
        fwd.info.ch_names = fwd.sol.row_names;
        for (const auto& name : fwd.sol.row_names) {
            ChannelInfo ch;
            ch.ch_name = name;
            ch.kind = meg ? FIFFV_MEG_CH : FIFFV_EEG_CH;
            fwd.info.chs.push_back(ch);
        }
        const StringList names = meg ? StringList{"MEG1", "MEG3"} : StringList{"EEG1", "EEG3"};
        auto surface = fwd.pick_channels(names);
        surface.convert_to_surf_ori();
        MNE_COMPARE(surface.sol_grad.row_names, names);
        MNE_COMPARE(surface.sol_grad.nrow, 2);
        MNE_COMPARE(surface.sol_grad.ncol, 9 * kNSrc);
        for (int s = 0; s < kNSrc; ++s) {
            for (const char* axis : {"t1", "t2", "n"}) {
                const auto name = std::format("{}-{}", s, axis);
                surface.sol.col_names.push_back(name);
                for (const char derivative : {'x', 'y', 'z'})
                    surface.sol_grad.col_names.push_back(std::format("{}-{}", name, derivative));
            }
        }

        // The right label is listed first, but its vertex 0 is source 3, after left vertex 2.
        auto selected = surface.pick_regions({right, left});
        MNE_COMPARE(selected.nsource, 2);
        MNE_COMPARE(selected.sol_grad.data.cols(), 18);
        MNE_COMPARE(selected.sol_grad.ncol, 18);
        MNE_COMPARE(selected.sol_grad.data, surface.sol_grad.data.middleCols(18, 18));
        selected.to_fixed_ori();
        MNE_COMPARE(selected.sol_grad.ncol, 6);
        MNE_COMPARE(selected.sol_grad.data.cols(), 6);
        MNE_COMPARE(selected.sol_grad.data.rows(), 2);
        MNE_COMPARE(selected.sol.col_names, StringList({"2-n", "3-n"}));
        MNE_COMPARE(selected.sol_grad.col_names, StringList({"2-n-x", "2-n-y", "2-n-z", "3-n-x", "3-n-y", "3-n-z"}));
        MNE_COMPARE(selected.coord_frame, FIFFV_COORD_HEAD);
        MNE_COMPARE(selected.source_rr, m_srcRr.middleRows(2, 2));
        MNE_VERIFY((selected.source_nn.row(0) - leftNormal).norm() < 1e-6f);
        MNE_VERIFY((selected.source_nn.row(1) - rightNormal).norm() < 1e-6f);
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 6; ++c) {
                const double expected = gradients[(meg ? 0 : 2) + r][c];
                const double actual = selected.sol_grad.data(r, c);
                MNE_VERIFY2(std::abs(actual - expected) < 1e-3 * std::abs(expected),
                            std::format("{} derivative {}: {} vs {}", names[r], c, actual, expected));
            }
        }
        surface.sol.col_names.clear();
        surface.sol_grad.col_names.clear();
        surface.to_fixed_ori();
        const auto fixed = surface.pick_regions({right, left});
        MNE_COMPARE(fixed.sol_grad.data, selected.sol_grad.data);
        MNE_COMPARE(fixed.sol.data, selected.sol.data);

        // A partial gradient must not silently associate derivatives with the wrong channel or source.
        surface.sol_grad.data.conservativeResize(meg ? 1 : 2, meg ? 3 * kNSrc : 3 * kNSrc - 1);
        ScopedLogCapture capture;
        const auto partial = surface.pick_regions({right, left});
        MNE_VERIFY(partial.sol_grad.empty());
        MNE_COMPARE(partial.sol.data, fixed.sol.data);
        MNE_VERIFY(capture.contains(mne::Log::Level::Warning, "Omitting position gradients"));
    }
}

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

MNE_TEST_MAIN(TestFwdBemDriverPython, MNE_TEST_DATA(gain), MNE_TEST_DATA(gradient), MNE_TEST(selectedGradients), MNE_TEST(saveModel))
