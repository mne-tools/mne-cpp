//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fwd_bem_field_integrals.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    BEM field integrals, EEG and MEG sensor frames, and layered potential solutions.
 *
 * The BEM field coefficients integrate the Biot-Savart kernel
 *
 *     K(r') = ((dest - r') x n) . dir / |dest - r'|^3
 *
 * over a surface triangle, either alone (constant collocation, one_field_coeff)
 * or weighted with the linear basis function of each vertex (linear
 * collocation: Ferguson and Urankar closed forms, and the "simple" one-point
 * rule). The oracle is a 160 000-point centroid rule on a uniform
 * subdivision of each triangle, done in double precision.
 *
 * The Ferguson and Urankar forms integrate by parts: per triangle they differ
 * from the direct integral by edge terms that only cancel on a closed surface.
 * The linear coefficients are therefore compared per vertex, summed over a
 * closed irregular octahedron.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/base/log.h>
#include <mne/core/channel_info.h>
#include <mne/core/transform.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/surface/mesh_triangle.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

//=============================================================================================================
/**
 * Integrals of K over the triangle: (constant, vertex 1, vertex 2, vertex 3).
 */
Vector4d quadrature(const MeshTriangle& tri, const Vector3d& dest, const Vector3d& dir)
{
    constexpr int kN = 400;
    const Vector3d r1 = tri.r1.cast<double>();
    const Vector3d e1 = (tri.r2 - tri.r1).cast<double>() / kN;
    const Vector3d e2 = (tri.r3 - tri.r1).cast<double>() / kN;
    const Vector3d nn = tri.nn.cast<double>();
    const double dA = static_cast<double>(tri.area) / (kN * kN);

    Vector4d sum = Vector4d::Zero();
    auto add = [&](double u, double v) {
        const Vector3d r = r1 + u * e1 + v * e2;
        const Vector3d d = dest - r;
        const double k = d.cross(nn).dot(dir) / std::pow(d.norm(), 3) * dA;
        const double b = u / kN, c = v / kN;
        sum += k * Vector4d(1.0, 1.0 - b - c, b, c);
    };
    for (int i = 0; i < kN; ++i) {
        for (int j = 0; i + j < kN; ++j) {
            add(i + 1.0 / 3.0, j + 1.0 / 3.0);
            if (i + j + 1 < kN)
                add(i + 2.0 / 3.0, j + 2.0 / 3.0);
        }
    }
    return sum;
}

//=============================================================================================================
/**
 * Closed octahedron with uneven vertex radii and outward normals, centred at the origin.
 */
struct Mesh
{
    Mesh()
    {
        const Vector3f dirs[6] = {Vector3f::UnitX(), -Vector3f::UnitX(), Vector3f::UnitY(), -Vector3f::UnitY(), Vector3f::UnitZ(), -Vector3f::UnitZ()};
        const float radius[6] = {0.010f, 0.012f, 0.009f, 0.011f, 0.013f, 0.008f};
        for (int v = 0; v < 6; ++v)
            rr[v] = radius[v] * dirs[v];
        const int faces[8][3] = {{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}};
        for (int t = 0; t < 8; ++t) {
            for (int k = 0; k < 3; ++k)
                vert[t][k] = faces[t][k];
            tris[t].vert = vert[t];
            tris[t].r1 = rr[faces[t][0]];
            tris[t].r2 = rr[faces[t][1]];
            tris[t].r3 = rr[faces[t][2]];
            tris[t].compute_data();
        }
    }

    std::shared_ptr<MeshSurface> surface(int id, float scale) const
    {
        auto layer = std::make_shared<MeshSurface>();
        layer->type = MNE_SOURCE_SPACE_SURFACE;
        layer->id = id;
        layer->coord_frame = FIFFV_COORD_MRI;
        layer->np = 6;
        layer->ntri = 8;
        layer->rr.resize(layer->np, 3);
        layer->itris.resize(layer->ntri, 3);
        for (int v = 0; v < layer->np; ++v)
            layer->point(v) = scale * rr[v];
        for (int t = 0; t < layer->ntri; ++t)
            layer->itris.row(t) = Eigen::Map<const RowVector3i>(vert[t]);
        layer->add_triangle_data();
        layer->nneighbor_tri = VectorXi::Constant(layer->np, 4);
        return layer;
    }

    Vector3f rr[6];
    int vert[8][3];
    MeshTriangle tris[8];
};

} // namespace

//=============================================================================================================
/**
 * Checks BEM field integrals, sensor placement and layered scalp potentials.
 */
class TestFwdBemFieldIntegrals
{
public:
    void integrals_data();
    void integrals();
    void coilFrames_data();
    void coilFrames();
    void layeredPotentials();
};

//=============================================================================================================

void TestFwdBemFieldIntegrals::integrals_data()
{
    mne::test::add_column<Vector3f>("dest");
    mne::test::add_column<Vector3f>("dir");
    mne::test::add_column<double>("simpleTol");
    mne::test::add_column<double>("closedTol");

    const Vector3f oblique = Vector3f(0.3f, -0.5f, 0.8f).normalized();
    // The one-point rule's error falls with distance / triangle size; numpy gives 0.30 at 7 cm, 0.025 at 63 cm.
    mne::test::new_row("close outside, oblique") << Vector3f(0.008f, 0.007f, 0.009f) << oblique << -1.0 << 1e-4;
    mne::test::new_row("close outside, tangential") << Vector3f(0.009f, -0.004f, -0.006f) << Vector3f(1.0f, 0.0f, 0.0f) << -1.0 << 1e-4;
    mne::test::new_row("inside") << Vector3f(0.001f, -0.002f, 0.003f) << Vector3f(0.0f, 0.6f, 0.8f) << -1.0 << 1e-4;
    mne::test::new_row("sensor distance") << Vector3f(0.03f, -0.02f, 0.06f) << oblique << 0.35 << 1e-4;
    // At 63 cm float32 cancellation costs Urankar 5 % (a float64 numpy port is exact), so only the simple rule is checked.
    mne::test::new_row("far") << Vector3f(0.27f, -0.18f, 0.54f) << oblique << 0.03 << -1.0;
}

void TestFwdBemFieldIntegrals::integrals()
{
    MNE_FETCH(Vector3f, dest);
    MNE_FETCH(Vector3f, dir);
    MNE_FETCH(double, simpleTol);
    MNE_FETCH(double, closedTol);

    Mesh mesh;
    VectorXd lin = VectorXd::Zero(6), ferg = VectorXd::Zero(6), uran = VectorXd::Zero(6), simple = VectorXd::Zero(6);
    for (MeshTriangle& tri : mesh.tris) {
        const Vector4d ref = quadrature(tri, dest.cast<double>(), dir.cast<double>());

        const double constant = ConductorModel::one_field_coeff(dest, dir, tri);
        MNE_VERIFY2(std::abs(constant - ref[0]) < 1e-4 * ref.head<1>().cwiseAbs().maxCoeff() + 1e-6 * ref.cwiseAbs().maxCoeff(),
                    std::format("constant {:.10g} vs {:.10g}", constant, ref[0]));

        Vector3d one;
        for (int k = 0; k < 3; ++k)
            lin[tri.vert[k]] += ref[k + 1];
        ConductorModel::fwd_bem_one_lin_field_coeff_ferg(dest, dir, tri, one);
        for (int k = 0; k < 3; ++k)
            ferg[tri.vert[k]] += one[k];
        ConductorModel::fwd_bem_one_lin_field_coeff_uran(dest, dir, tri, one);
        for (int k = 0; k < 3; ++k)
            uran[tri.vert[k]] += one[k];
        ConductorModel::fwd_bem_one_lin_field_coeff_simple(dest, dir, tri, one);
        for (int k = 0; k < 3; ++k)
            simple[tri.vert[k]] += one[k];
    }

    const double scale = lin.cwiseAbs().maxCoeff();
    MNE_VERIFY(scale > 0.0);
    auto show = [](const VectorXd& v) {
        std::string s;
        for (int i = 0; i < v.size(); ++i)
            s += std::format("{:.6g} ", v[i]);
        return s;
    };
    if (closedTol > 0.0)
        MNE_VERIFY2((ferg - lin).cwiseAbs().maxCoeff() < closedTol * scale, ("Ferguson " + show(ferg) + "vs " + show(lin)));
    if (closedTol > 0.0)
        MNE_VERIFY2((uran - lin).cwiseAbs().maxCoeff() < closedTol * scale, ("Urankar " + show(uran) + "vs " + show(lin)));
    if (simpleTol > 0.0)
        MNE_VERIFY2((simple - lin).cwiseAbs().maxCoeff() < simpleTol * scale, ("simple " + show(simple) + "vs " + show(lin)));
}

//=============================================================================================================

void TestFwdBemFieldIntegrals::coilFrames_data()
{
    mne::test::add_column<int>("method");
    mne::test::new_row("constant collocation") << FWD_BEM_CONSTANT_COLL;
    mne::test::new_row("linear collocation") << FWD_BEM_LINEAR_COLL;
}

void TestFwdBemFieldIntegrals::coilFrames()
{
    MNE_FETCH(int, method);
    const bool linear = method == FWD_BEM_LINEAR_COLL;
    Mesh mesh;
    auto surface = mesh.surface(FIFFV_BEM_SURF_ID_HEAD, 1.0f);

    // Identity transfer isolates the two field kernels from the BEM inversion.
    constexpr double sigma = 0.3; // S/m
    ConductorModel model;
    model.surfs.push_back(surface);
    model.nsurf = 1;
    model.bem_method = method;
    model.nsol = linear ? surface->np : surface->ntri;
    model.solution = MatrixXf::Identity(model.nsol, model.nsol);
    model.source_mult = VectorXf::Constant(1, static_cast<float>(2.0 / sigma));
    model.field_mult = VectorXf::Constant(1, static_cast<float>(sigma));

    // Head -> MRI: quarter turn about z, then (-2, 1, 1) mm. The source lies inside the octahedron.
    Matrix3f rotation;
    rotation << 0, -1, 0, 1, 0, 0, 0, 0, 1;
    const mne::Transform headToMri(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, rotation, Vector3f(-0.002f, 0.001f, 0.001f));
    const Vector3f rd(0.002f, -0.003f, 0.001f), moment(3e-9f, 4e-9f, 0);
    const Vector3d source(0.001, 0.003, 0.002), dipole(-4e-9, 3e-9, 0);
    const Vector3d dest(0.03, -0.02, 0.06), dir(0, 0.6, 0.8);
    MNE_COMPARE(model.fwd_bem_set_head_mri_t(headToMri), 0);

    // Potential kernel and its source gradient, expressed along the original head axes.
    auto kernel = [&](const Vector3d& point, const Vector3d& q) {
        const Vector3d diff = point - source;
        const Vector3d unit = diff.normalized();
        const Matrix3d hessian = 3.0 * unit * unit.transpose() - Matrix3d::Identity();
        Vector4d result;
        result[0] = diff.dot(q);
        result.tail<3>() = rotation.cast<double>().transpose() * hessian * q;
        result /= std::pow(diff.norm(), 3);
        return result;
    };
    MatrixXd potentials(model.nsol, 4);
    for (int i = 0; i < model.nsol; ++i) {
        const Vector3d point = (linear ? mesh.rr[i] : mesh.tris[i].cent).cast<double>();
        potentials.row(i) = kernel(point, dipole).transpose() / (2.0 * std::numbers::pi * sigma);
    }
    MatrixXf actual(model.nsol, 4);
    if (linear) {
        model.fwd_bem_lin_pot_calc(rd, moment, nullptr, true, actual.col(0));
        model.fwd_bem_lin_pot_grad_calc(rd, moment, nullptr, true, actual.col(1), actual.col(2), actual.col(3));
    } else {
        model.fwd_bem_pot_calc(rd, moment, nullptr, true, actual.col(0));
        model.fwd_bem_pot_grad_calc(rd, moment, nullptr, true, actual.col(1), actual.col(2), actual.col(3));
    }
    for (int j = 0; j < 4; ++j)
        MNE_VERIFY(actual.col(j).cast<double>().isApprox(potentials.col(j), 2e-6));

    // Bipolar EEG: in MRI coordinates the contacts are (2, 2.7, 6.5) and (-3, -5.5, -2) mm,
    // on faces 0 and 6. Linear collocation interpolates their vertex potentials before subtraction.
    ChannelInfo channel;
    channel.kind = FIFFV_EEG_CH;
    channel.chpos.coil_type = FIFFV_COIL_EEG;
    channel.chpos.r0 << 0.0017f, -0.004f, 0.0055f;
    channel.chpos.ex << -0.0065f, 0.001f, -0.003f;
    VectorXd contacts(model.nsol);
    if (linear)
        contacts << 0.2, -0.25, 0.3, -0.5, 0.5, -0.25;
    else
        contacts << 1, 0, 0, 0, 0, 0, -1, 0;
    const Vector4d bipolar = potentials.transpose() * contacts;
    auto headEls = SensorCoilSet::create_eeg_els({channel}, 1);
    auto mriEls = SensorCoilSet::create_eeg_els({channel}, 1, headToMri);
    MNE_VERIFY(headEls && mriEls);
    VectorXf voltage(1), dx(1), dy(1), dz(1);
    ScopedLogCapture capture;
    for (auto* els : {headEls.get(), mriEls.get()}) {
        MNE_COMPARE(model.fwd_bem_specify_els(els), 0);
        MNE_COMPARE(ConductorModel::fwd_bem_pot_els(rd, moment, *els, voltage, &model), 0);
        MNE_VERIFY2(std::abs(voltage[0] - bipolar[0]) < 5e-6 * std::abs(bipolar[0]),
                    std::format("EEG frame {}: {} vs {} V", els->coord_frame, voltage[0], bipolar[0]));
        MNE_COMPARE(ConductorModel::fwd_bem_pot_grad_els(rd, moment, *els, voltage, dx, dy, dz, &model), 0);
        const Vector4d measured(voltage[0], dx[0], dy[0], dz[0]);
        for (int j = 0; j < 4; ++j)
            MNE_VERIFY2(std::abs(measured[j] - bipolar[j]) < 5e-6 * std::abs(bipolar[j]),
                        std::format("EEG frame {}, component {}: {} vs {}", els->coord_frame, j, measured[j], bipolar[j]));
    }

    VectorXd weights = VectorXd::Zero(model.nsol);
    for (int t = 0; t < surface->ntri; ++t) {
        const auto& tri = mesh.tris[t];
        if (linear) {
            // The simple linear rule assigns one third of the oriented area to each vertex.
            const Vector3d area = tri.r12.cast<double>().cross(tri.r13.cast<double>()) / 2.0;
            for (int k = 0; k < 3; ++k) {
                const int v = tri.vert[k];
                const Vector3d d = dest - mesh.rr[v].cast<double>();
                weights[v] += d.dot(area.cross(dir)) / (3.0 * std::pow(d.norm(), 3));
            }
        } else {
            weights[t] = quadrature(tri, dest, dir)[0];
        }
    }
    // Biot-Savart primary and volume currents: T, then T/m along the three head axes.
    const Vector4d expected = 1e-7 * (kernel(dest, dir.cross(dipole)) + sigma * potentials.transpose() * weights);
    SensorCoilSet coils;
    auto& coil = *coils.coils.emplace_back(std::make_unique<SensorCoil>(1));
    coil.coil_class = FWD_COILC_MAG;
    coil.type = FWD_COIL_UNKNOWN;
    coil.w[0] = 1;
    VectorXf field(1);
    for (int frame : {FIFFV_COORD_HEAD, FIFFV_COORD_MRI}) {
        coils.coord_frame = coil.coord_frame = frame;
        if (frame == FIFFV_COORD_HEAD) {
            coil.rmag << -0.021f, -0.032f, 0.059f;
            coil.cosmag << 0.6f, 0, 0.8f;
        } else {
            coil.rmag = dest.cast<float>().transpose();
            coil.cosmag = dir.cast<float>().transpose();
        }
        MNE_COMPARE(model.fwd_bem_specify_coils(&coils), 0);
        MNE_COMPARE(ConductorModel::fwd_bem_field_grad(rd, moment, coils, field, dx, dy, dz, &model), 0);
        const Vector4d measured(field[0], dx[0], dy[0], dz[0]);
        for (int j = 0; j < 4; ++j)
            MNE_VERIFY2(std::abs(measured[j] - expected[j]) < 5e-5 * std::abs(expected[j]),
                        std::format("Frame {}, component {}: {} vs {}", frame, j, measured[j], expected[j]));
    }

    // Without a transform the same MRI coil reads the same field, but the gradient is now in MRI axes.
    model.head_mri_t = mne::Transform();
    MNE_COMPARE(ConductorModel::fwd_bem_field_grad(source.cast<float>(), dipole.cast<float>(), coils, field, dx, dy, dz, &model), 0);
    MNE_VERIFY(std::abs(field[0] - expected[0]) < 5e-5 * std::abs(expected[0]));
    MNE_VERIFY(Vector3d(dx[0], dy[0], dz[0]).isApprox(rotation.cast<double>() * expected.tail<3>(), 5e-5));
    MNE_COMPARE(model.fwd_bem_specify_els(mriEls.get()), 0);
    MNE_COMPARE(ConductorModel::fwd_bem_pot_grad_els(source.cast<float>(), dipole.cast<float>(), *mriEls, voltage, dx, dy, dz, &model), 0);
    MNE_VERIFY(std::abs(voltage[0] - bipolar[0]) < 5e-6 * std::abs(bipolar[0]));
    MNE_VERIFY(Vector3d(dx[0], dy[0], dz[0]).isApprox(rotation.cast<double>() * bipolar.tail<3>(), 5e-6));
    MNE_VERIFY2(!capture.contains(Log::Level::Warning), capture.dump());

    // A failed respecification must not leave a usable solution in the previous frame.
    MNE_COMPARE(model.fwd_bem_specify_els(headEls.get()), -1);
    MNE_VERIFY(capture.contains(Log::Level::Warning, "[placement/missing-transform]"));
    MNE_COMPARE(ConductorModel::fwd_bem_pot_els(rd, moment, *headEls, voltage, &model), -1);
    mriEls->coord_frame = mriEls->coils[0]->coord_frame = FIFFV_COORD_DEVICE;
    MNE_COMPARE(model.fwd_bem_specify_els(mriEls.get()), -1);
    MNE_VERIFY(capture.contains(Log::Level::Warning, "[placement/frame-mismatch]"));
    MNE_COMPARE(ConductorModel::fwd_bem_pot_grad_els(rd, moment, *mriEls, voltage, dx, dy, dz, &model), -1);
    capture.clear();
    coils.coord_frame = coil.coord_frame = FIFFV_COORD_DEVICE;
    MNE_COMPARE(model.fwd_bem_specify_coils(&coils), -1);
    MNE_VERIFY(capture.contains(Log::Level::Warning, "[placement/frame-mismatch]"));
    MNE_COMPARE(ConductorModel::fwd_bem_field(rd, moment, coils, field, &model), -1);
    coils.coord_frame = coil.coord_frame = FIFFV_COORD_HEAD;
    MNE_COMPARE(model.fwd_bem_specify_coils(&coils), -1);
    MNE_VERIFY(capture.contains(Log::Level::Warning, "[placement/missing-transform]"));
    MNE_COMPARE(ConductorModel::fwd_bem_field_grad(rd, moment, coils, field, dx, dy, dz, &model), -1);
}

//=============================================================================================================

void TestFwdBemFieldIntegrals::layeredPotentials()
{
    Mesh mesh;
    ConductorModel model;
    model.surfs = {mesh.surface(FIFFV_BEM_SURF_ID_HEAD, 10), mesh.surface(FIFFV_BEM_SURF_ID_SKULL, 9), mesh.surface(FIFFV_BEM_SURF_ID_BRAIN, 8)};
    model.nsurf = 3;
    model.np = Vector3i::Constant(6);
    model.ntri = Vector3i::Constant(8);
    model.sigma = Vector3f(0.3f, 0.006f, 0.3f); // S/m; skull/brain = 1/50 requires the isolated problem (IP).
    VectorXf outside = VectorXf::Zero(model.nsurf);
    outside.tail(2) = model.sigma.head(2);
    model.source_mult = 2.0f * (model.sigma + outside).cwiseInverse();
    model.gamma = (model.sigma + outside).cwiseInverse() * (model.sigma - outside).transpose();
    const Vector3f source(0.01f, 0.03f, 0.02f), moment(-4e-9f, 3e-9f, 0); // MRI, m and A m
    ScopedLogCapture capture;

    // Stop after the full inverse and during the inner-skull solve. Neither partial solution is usable.
    for (double stop : {0.8, 0.9}) {
        MNE_COMPARE(model.fwd_bem_compute_solution(FWD_BEM_LINEAR_COLL, [stop](double fraction, std::string_view) { return fraction < stop; }), -1);
        MNE_COMPARE(model.solution.size(), 0);
        MNE_COMPARE(model.nsol, 0);
        MNE_COMPARE(model.bem_method, FWD_BEM_UNKNOWN);
    }

    // Scalp voltages in nV generated with MNE-Python 1.13.2: mne.make_bem_solution on these MRI
    // shells, applied to source_mult * Q.dot(r - source) / (4 pi |r - source|^3). Peak at +y.
    MNE_COMPARE(model.fwd_bem_compute_solution(FWD_BEM_LINEAR_COLL), 0);
    VectorXf vertices(6);
    model.fwd_bem_lin_pot_calc(source, moment, nullptr, false, vertices);
    const double linear[] = {-16.514211, 30.972533, 76.755382, -17.755663, 13.393450, 10.127280};
    for (int i = 0; i < vertices.size(); ++i)
        MNE_VERIFY2(std::abs(1e9 * vertices[i] - linear[i]) < 0.005, std::format("Vertex {}: {} vs {} nV", i, 1e9 * vertices[i], linear[i]));

    // Constant basis: independent float64 solve using signed spherical excess at each face centre
    // for solid angles (self term zero), deflation by 1/N and the same 1/50 IP correction.
    MNE_COMPARE(model.fwd_bem_compute_solution(FWD_BEM_CONSTANT_COLL), 0);
    VectorXf faces(8);
    model.fwd_bem_pot_calc(source, moment, nullptr, false, faces);
    const double constant[] = {-1153.271823, 337.987498, 134.084457, -350.484340, -356.095649, 356.987183, 209.548412, -156.613537};
    for (int i = 0; i < faces.size(); ++i)
        MNE_VERIFY2(std::abs(1e9 * faces[i] - constant[i]) < 0.05, std::format("Face {}: {} vs {} nV", i, 1e9 * faces[i], constant[i]));
    MNE_VERIFY2(!capture.contains(Log::Level::Warning), capture.dump());

    // Reversing the shell order exchanges interior (4 pi) and exterior (zero) solid angles.
    std::swap(model.surfs.front(), model.surfs.back());
    MNE_COMPARE(model.fwd_bem_compute_solution(FWD_BEM_CONSTANT_COLL), -1);
    MNE_VERIFY(capture.contains(Log::Level::Warning, "solid angle"));
    MNE_COMPARE(model.solution.size(), 0);
    MNE_COMPARE(model.nsol, 0);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFwdBemFieldIntegrals, MNE_TEST_DATA(integrals), MNE_TEST_DATA(coilFrames), MNE_TEST(layeredPotentials))
