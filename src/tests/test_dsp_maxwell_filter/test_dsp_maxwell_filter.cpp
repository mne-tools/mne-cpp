//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_maxwell_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests of MaxwellFilter on a synthetic array of point magnetometers: dimensions, projections, the
 *           suppression of external and the preservation of internal fields, bad channels and tSSS.
 */

#include "../common/mne_test.h"
#include <Eigen/Dense>
#include <cmath>

#include <mne/dsp/sss/maxwell_filter.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <numbers>
#include <format>

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// Helper: build a synthetic Info with point magnetometers arranged on a sphere
static Info makeSyntheticMegInfo(int nSensors, double radius = 0.12)
{
    Info info;
    info.nchan = nSensors;
    info.chs.resize(nSensors);

    // Distribute sensors roughly uniformly on a sphere of given radius using
    // the Fibonacci lattice (golden-angle spiral).
    const double golden = std::numbers::pi * (3.0 - std::sqrt(5.0)); // golden angle

    for (int i = 0; i < nSensors; ++i) {
        double y = 1.0 - (static_cast<double>(i) / (nSensors - 1)) * 2.0;
        double r2d = std::sqrt(1.0 - y * y);
        double phi = golden * i;

        // Sensor position on sphere
        double x = std::cos(phi) * r2d * radius;
        double z = std::sin(phi) * r2d * radius + 0.04; // 4 cm superior
        double yy = y * radius;

        // Every third coil is radial, the others tangential: a radial-only array cannot tell
        // internal from external fields, a Neuromag-like triplet layout can
        Vector3f pos(static_cast<float>(x), static_cast<float>(yy), static_cast<float>(z));
        const Vector3f radial = (pos - Vector3f(0.0f, 0.0f, 0.04f)).normalized();
        Vector3f tangent = radial.cross(std::abs(radial.x()) < 0.9f ? Vector3f::UnitX() : Vector3f::UnitY()).normalized();
        if (i % 3 == 2)
            tangent = radial.cross(tangent).normalized();

        Vector3f ez = (i % 3 == 0) ? radial : tangent;
        Vector3f ex = (i % 3 == 0) ? tangent : radial;
        Vector3f ey = ez.cross(ex).normalized();

        ChannelInfo ch;
        ch.kind = FIFFV_MEG_CH;
        ch.unit = FIFF_UNIT_T;
        ch.chpos.coil_type = FIFFV_COIL_POINT_MAGNETOMETER;
        ch.chpos.r0 = pos;
        ch.chpos.ex = ex;
        ch.chpos.ey = ey;
        ch.chpos.ez = ez;
        ch.ch_name = std::format("MEG{:04}", i + 1);
        info.chs[i] = ch;
        info.ch_names.push_back(ch.ch_name);
    }

    info.sfreq = 1000.0;
    info.dev_head_t = mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix4f::Identity());
    return info;
}

/** The parameters with the origin at the centre of the synthetic array. */
static MaxwellFilter::Params centredParams(int intOrder = 8, int extOrder = 3)
{
    MaxwellFilter::Params p;
    p.origin = Eigen::Vector3d(0.0, 0.0, 0.04);
    p.int_order = intOrder;
    p.ext_order = extOrder;
    return p;
}

/** The field along each coil normal of a magnetic dipole @p moment at @p dipolePos. */
static VectorXd dipoleField(const Info& info, const Vector3d& dipolePos, const Vector3d& moment)
{
    VectorXd field(info.nchan);
    for (int i = 0; i < info.nchan; ++i) {
        const Vector3d r = info.chs[i].chpos.r0.cast<double>() - dipolePos;
        const double d = r.norm();
        field(i) = info.chs[i].chpos.ez.cast<double>().dot((3.0 * r * r.dot(moment) / (d * d) - moment) / (d * d * d));
    }
    return field;
}

//=============================================================================================================

class TestDspMaxwellFilter
{
public:
    //=========================================================================
    // Basis dimensions
    //=========================================================================
    void basisDimensions_standard()
    {
        Info info = makeSyntheticMegInfo(102);
        MaxwellFilter::Params p = centredParams();
        p.regularize = false;
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, p);
        MNE_VERIFY(basis.has_value());

        const int nMeg = 102;
        const int Nin = 8 * (8 + 2);  // 80
        const int Nout = 3 * (3 + 2); // 15

        MNE_COMPARE(basis->meg_picks.size(), static_cast<std::size_t>(nMeg));
        MNE_COMPARE(basis->n_use_in, Nin);
        MNE_COMPARE(basis->reg_moments.size(), static_cast<std::size_t>(Nin + Nout));
        MNE_COMPARE(basis->S_decomp.rows(), nMeg);
        MNE_COMPARE(basis->S_decomp.cols(), Nin + Nout);
        MNE_COMPARE(basis->pS_decomp.rows(), Nin + Nout);
        MNE_COMPARE(basis->pS_decomp.cols(), nMeg);
        MNE_COMPARE(basis->S_recon.rows(), nMeg);
        MNE_COMPARE(basis->S_recon.cols(), Nin);
        MNE_VERIFY(basis->condition >= 1.0);

        // The regularisation keeps at most the internal moments
        p.regularize = true;
        Expected<MaxwellFilter::Basis> regularized = MaxwellFilter::computeBasis(info, p);
        MNE_VERIFY(regularized.has_value());
        MNE_VERIFY(regularized->n_use_in > 0 && regularized->n_use_in <= Nin);
        MNE_COMPARE(regularized->reg_moments.size(), static_cast<std::size_t>(regularized->n_use_in + Nout));
    }

    void basisDimensions_reducedOrder()
    {
        Info info = makeSyntheticMegInfo(60);
        MaxwellFilter::Params p = centredParams(4, 2);
        p.regularize = false;
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, p);
        MNE_VERIFY(basis.has_value());

        const int Nin = 4 * 6;  // 24
        const int Nout = 2 * 4; // 8

        MNE_COMPARE(basis->n_use_in, Nin);
        MNE_COMPARE(basis->S_decomp.cols(), Nin + Nout);
        MNE_COMPARE(basis->S_decomp.rows(), 60);
    }

    void basisEmpty_noMegChannels()
    {
        Info info;
        info.nchan = 3;
        info.chs.resize(3);
        for (auto& ch : info.chs)
            ch.kind = FIFFV_EEG_CH;
        info.ch_names = {"EEG 001", "EEG 002", "EEG 003"};

        MNE_VERIFY(!MaxwellFilter::computeBasis(info, centredParams()).has_value());
        // Fewer good channels than bases, and no head shape for the "auto" origin
        MNE_VERIFY(!MaxwellFilter::computeBasis(makeSyntheticMegInfo(40), centredParams()).has_value());
        MNE_VERIFY(!MaxwellFilter::computeBasis(makeSyntheticMegInfo(102), MaxwellFilter::Params()).has_value());
    }

    //=========================================================================
    // The internal-space operator is an idempotent projection: P^2 = P
    //=========================================================================
    void projectorIdempotent()
    {
        Info info = makeSyntheticMegInfo(102);
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, centredParams());
        MNE_VERIFY(basis.has_value());

        const MatrixXd P = basis->S_decomp.leftCols(basis->n_use_in) * basis->pS_decomp.topRows(basis->n_use_in);
        const double maxErr = (P * P - P).cwiseAbs().maxCoeff();

        MNE_VERIFY2(maxErr < 1e-6, std::format("P^2 != P: max error {}", maxErr));
    }

    //=========================================================================
    // SSS apply: output has correct dimensions, non-MEG channels unchanged
    //=========================================================================
    void apply_dimensionsAndNonMegPassthrough()
    {
        Info info = makeSyntheticMegInfo(102);
        ChannelInfo eeg;
        eeg.kind = FIFFV_EEG_CH;
        eeg.ch_name = "EEG 001";
        info.chs.push_back(eeg);
        info.ch_names.push_back(eeg.ch_name);
        info.nchan = 103;
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, centredParams());
        MNE_VERIFY(basis.has_value());

        const MatrixXd data = MatrixXd::Random(103, 50);
        const MatrixXd out = MaxwellFilter::apply(data, *basis);

        MNE_COMPARE(out.rows(), data.rows());
        MNE_COMPARE(out.cols(), data.cols());
        const double diff = (out.row(102) - data.row(102)).cwiseAbs().maxCoeff();
        MNE_VERIFY2(diff == 0.0, "Non-MEG channel was modified by MaxwellFilter::apply");
    }

    //=========================================================================
    // SSS suppresses external fields and keeps internal ones
    //=========================================================================
    void apply_suppressesExternalField()
    {
        Info info = makeSyntheticMegInfo(102);
        MaxwellFilter::Params p = centredParams();
        p.regularize = false;
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, p);
        MNE_VERIFY(basis.has_value());

        const int nSamp = 200;
        MatrixXd data(102, nSamp);

        // External interference: a random signal through the first external moment
        const VectorXd externalPattern = basis->S_decomp.col(basis->n_use_in);
        const RowVectorXd externalSignal = RowVectorXd::Random(nSamp);
        for (int i = 0; i < 102; ++i) {
            data.row(i) = externalPattern(i) * externalSignal;
        }

        const MatrixXd cleaned = MaxwellFilter::apply(data, *basis);
        const double normIn = data.norm();
        const double normOut = cleaned.norm();
        MNE_VERIFY2(normIn > 1e-30, "Input signal is zero");
        MNE_VERIFY2(normOut < normIn * 1e-6, std::format("SSS did not suppress the external field: ratio = {}", normOut / normIn));

        // The closed-form field of a dipole inside the array passes unchanged
        const VectorXd brain = dipoleField(info, Vector3d(0.01, -0.01, 0.06), Vector3d(1e-9, 2e-9, 0.0));
        const double brainError = (MaxwellFilter::apply(brain, *basis) - brain).norm() / brain.norm();
        MNE_VERIFY2(brainError < 1e-3, std::format("SSS distorted an internal dipole field: relative error {}", brainError));
    }

    //=========================================================================
    // A bad channel is left out of the decomposition and reconstructed
    //=========================================================================
    void apply_reconstructsBadChannel()
    {
        Info info = makeSyntheticMegInfo(102);
        info.bads = {info.ch_names[7]};
        MaxwellFilter::Params p = centredParams();
        p.regularize = false;
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, p);
        MNE_VERIFY(basis.has_value());
        MNE_COMPARE(basis->pS_decomp.cols(), 101);
        const VectorXd brain = dipoleField(info, Vector3d(-0.02, 0.01, 0.07), Vector3d(0.0, 1e-9, 1e-9));
        VectorXd corrupted = brain;
        corrupted(7) += 100.0 * brain.cwiseAbs().maxCoeff();
        const VectorXd cleaned = MaxwellFilter::apply(corrupted, *basis);
        MNE_VERIFY2(std::abs(cleaned(7) - brain(7)) < 1e-3 * brain.cwiseAbs().maxCoeff(), std::format("bad channel {} reconstructed as {}", brain(7), cleaned(7)));
    }

    //=========================================================================
    // applyTemporal: returns same dimensions; without a shared component it is SSS
    //=========================================================================
    void applyTemporal_dimensions()
    {
        Info info = makeSyntheticMegInfo(102);
        Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, centredParams());
        MNE_VERIFY(basis.has_value());

        const MatrixXd data = MatrixXd::Random(102, 2000);
        const MatrixXd out = MaxwellFilter::applyTemporal(data, *basis, 500, 0.98);

        MNE_COMPARE(out.rows(), data.rows());
        MNE_COMPARE(out.cols(), data.cols());
        // The windows sum to one: with a correlation limit no component reaches, tSSS equals SSS
        const double unchanged = (MaxwellFilter::applyTemporal(data, *basis, 500, 1.0 + 1e-9) - MaxwellFilter::apply(data, *basis)).cwiseAbs().maxCoeff();
        MNE_VERIFY2(unchanged < 1e-9 * data.cwiseAbs().maxCoeff(), std::format("tSSS without projection differs from SSS by {}", unchanged));
        // A window longer than the data: SSS
        MNE_VERIFY((MaxwellFilter::applyTemporal(data.leftCols(300), *basis, 500, 0.98) - MaxwellFilter::apply(data.leftCols(300), *basis)).cwiseAbs().maxCoeff() < 1e-9);

        // A source close to the sensors seen by both expansions: tSSS removes it, SSS leaves part of it
        const VectorXd nearField = dipoleField(info, Vector3d(0.0, 0.0, 0.04 + 0.115), Vector3d(1e-9, 0.0, 0.0));
        RowVectorXd course(2000);
        for (int t = 0; t < 2000; ++t) {
            course(t) = std::sin(0.013 * t) * std::sin(0.0021 * t);
        }
        const MatrixXd near = nearField * course;
        const double sss = MaxwellFilter::apply(near, *basis).norm();
        const double tsss = MaxwellFilter::applyTemporal(near, *basis, 1000, 0.9).norm();
        MNE_VERIFY2(tsss < 1e-6 * sss, std::format("tSSS left {} of the near field SSS left ({})", tsss, sss));
    }
};

MNE_TEST_MAIN(TestDspMaxwellFilter,
              MNE_TEST(basisDimensions_standard),
              MNE_TEST(basisDimensions_reducedOrder),
              MNE_TEST(basisEmpty_noMegChannels),
              MNE_TEST(projectorIdempotent),
              MNE_TEST(apply_dimensionsAndNonMegPassthrough),
              MNE_TEST(apply_suppressesExternalField),
              MNE_TEST(apply_reconstructsBadChannel),
              MNE_TEST(applyTemporal_dimensions))
