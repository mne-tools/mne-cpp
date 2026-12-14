//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     field_map.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Sphere-model field mapping.
 *
 * The computations in this file are a C++ port of the MNE-Python field
 * mapping code, which is BSD-3-Clause licensed:
 *
 *     mne/forward/_lead_dots.py        – Legendre series & sphere dot products
 *     mne/forward/_field_interpolation.py – mapping matrix (SVD pseudo-inverse)
 *
 * Original Python authors: The MNE-Python contributors.
 * Copyright the MNE-Python contributors.
 * License: BSD-3-Clause
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "field_map.h"

#include <mne/core/projection.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <regex>
#include <algorithm>
#include <cmath>
#include <vector>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// LOCAL CONSTANTS AND HELPERS
//=============================================================================================================

namespace
{

constexpr int kMaxCoeff = 100;                               // Legendre polynomial terms of the accurate series
constexpr double kMegConst = 4e-14 * std::numbers::pi;       // mu_0^2 / (4*pi)
constexpr double kEegConst = 1.0 / (4.0 * std::numbers::pi); // 1 / (4*pi)
constexpr double kEegIntradScale = 0.7;                      // EEG integration radius scale

constexpr float kGradStd = 5e-13f; // gradiometer noise std (5 fT/cm)
constexpr float kMagStd = 20e-15f; // magnetometer noise std (20 fT)
constexpr float kEegStd = 1e-6f;   // EEG noise std (1 µV)

//=============================================================================================================

// Legendre polynomial P_n(x) with first and second derivatives for n = 0..ncoeff-1.
void computeLegendreDer(double x, int ncoeff,
                        double* p, double* pd, double* pdd)
{
    p[0] = 1.0;
    pd[0] = 0.0;
    pdd[0] = 0.0;
    if (ncoeff < 2)
        return;
    p[1] = x;
    pd[1] = 1.0;
    pdd[1] = 0.0;
    for (int n = 2; n < ncoeff; ++n) {
        double old_p = p[n - 1];
        double old_pd = pd[n - 1];
        p[n] = ((2 * n - 1) * x * old_p - (n - 1) * p[n - 2]) / n;
        pd[n] = n * old_p + x * old_pd;
        pdd[n] = (n + 1) * old_pd + x * pdd[n - 1];
    }
}

//=============================================================================================================

// Legendre polynomial P_n(x) for n = 0..ncoeff-1 (three-term recurrence).
void computeLegendreVal(double x, int ncoeff, double* p)
{
    p[0] = 1.0;
    if (ncoeff < 2)
        return;
    p[1] = x;
    for (int n = 2; n < ncoeff; ++n) {
        p[n] = ((2 * n - 1) * x * p[n - 1] - (n - 1) * p[n - 2]) / n;
    }
}

//=============================================================================================================

// MEG Legendre series sums (four components, n = 1..nCoeff-1).
void compSumsMeg(double beta, double ctheta, int nCoeff, double sums[4])
{
    double p[kMaxCoeff], pd[kMaxCoeff], pdd[kMaxCoeff];
    computeLegendreDer(ctheta, nCoeff, p, pd, pdd);

    sums[0] = sums[1] = sums[2] = sums[3] = 0.0;
    double betan = beta; // accumulates beta^(n+1)
    for (int n = 1; n < nCoeff; ++n) {
        betan *= beta; // beta^(n+1)
        double dn = static_cast<double>(n);
        double multn = dn / (2.0 * dn + 1.0); // n / (2n+1)
        double mult = multn / (dn + 1.0);     // n / ((2n+1)(n+1))

        sums[0] += (dn + 1.0) * multn * p[n] * betan;
        sums[1] += multn * pd[n] * betan;
        sums[2] += mult * pd[n] * betan;
        sums[3] += mult * pdd[n] * betan;
    }
}

//=============================================================================================================

// EEG Legendre series sum (n = 1..nCoeff-1).
double compSumEeg(double beta, double ctheta, int nCoeff)
{
    double p[kMaxCoeff];
    computeLegendreVal(ctheta, nCoeff, p);

    double sum = 0.0;
    double betan = 1.0;
    for (int n = 1; n < nCoeff; ++n) {
        betan *= beta; // beta^n
        double dn = static_cast<double>(n);
        double factor = 2.0 * dn + 1.0;
        sum += p[n] * betan * factor * factor / dn;
    }
    return sum;
}

//=============================================================================================================

// MEG sphere dot product for two integration points.
double sphereDotMeg(double intrad,
                    const Vector3d& rr1, double lr1, const Vector3d& cosmag1,
                    const Vector3d& rr2, double lr2, const Vector3d& cosmag2,
                    int nCoeff = kMaxCoeff)
{
    if (lr1 == 0.0 || lr2 == 0.0)
        return 0.0;

    double beta = (intrad * intrad) / (lr1 * lr2);
    double ct = std::clamp(rr1.dot(rr2), -1.0, 1.0);

    double sums[4];
    compSumsMeg(beta, ct, nCoeff, sums);

    double n1c1 = cosmag1.dot(rr1);
    double n1c2 = cosmag1.dot(rr2);
    double n2c1 = cosmag2.dot(rr1);
    double n2c2 = cosmag2.dot(rr2);
    double n1n2 = cosmag1.dot(cosmag2);

    double part1 = ct * n1c1 * n2c2;
    double part2 = n1c1 * n2c1 + n1c2 * n2c2;

    double result = n1c1 * n2c2 * sums[0] + (2.0 * part1 - part2) * sums[1] + (n1n2 + part1 - part2) * sums[2] + (n1c2 - ct * n1c1) * (n2c1 - ct * n2c2) * sums[3];

    result *= kMegConst / (lr1 * lr2);
    return result;
}

//=============================================================================================================

// EEG sphere dot product for two integration points.
double sphereDotEeg(double intrad,
                    const Vector3d& rr1, double lr1,
                    const Vector3d& rr2, double lr2,
                    int nCoeff = kMaxCoeff)
{
    if (lr1 == 0.0 || lr2 == 0.0)
        return 0.0;

    double beta = (intrad * intrad) / (lr1 * lr2);
    double ct = std::clamp(rr1.dot(rr2), -1.0, 1.0);

    double sum = compSumEeg(beta, ct, nCoeff);
    return kEegConst * sum / (lr1 * lr2);
}

//=============================================================================================================

// Per-coil data: normalised positions relative to sphere origin.
struct CoilData
{
    Eigen::MatrixX3d rmag;   // normalised position vectors (np × 3)
    Eigen::VectorXd rlen;    // magnitudes (np)
    Eigen::MatrixX3d cosmag; // direction vectors (np × 3)
    Eigen::VectorXd w;       // integration weights (np)

    int np() const
    {
        return static_cast<int>(rlen.size());
    }
};

//=============================================================================================================

// Extract and normalise coil integration-point data relative to sphere origin.
CoilData extractCoilData(const SensorCoil* coil, const Vector3d& r0)
{
    CoilData cd;
    const int n = coil->np;
    cd.rmag.resize(n, 3);
    cd.rlen.resize(n);
    cd.cosmag.resize(n, 3);
    cd.w.resize(n);

    for (int i = 0; i < n; ++i) {
        Vector3d rel = coil->rmag.row(i).cast<double>().transpose() - r0;
        double len = rel.norm();
        if (len > 0.0)
            cd.rmag.row(i) = (rel / len).transpose();
        else
            cd.rmag.row(i).setZero();
        cd.rlen(i) = len;
        cd.cosmag.row(i) = coil->cosmag.row(i).cast<double>();
        cd.w(i) = static_cast<double>(coil->w[i]);
    }
    return cd;
}

//=============================================================================================================

// The lead-field dot product of two coils, the sum over their integration points.
double coilDot(double intrad, const CoilData& c1, const CoilData& c2, bool isMeg, int nCoeff)
{
    double dot = 0.0;
    for (int i = 0; i < c1.np(); ++i) {
        for (int j = 0; j < c2.np(); ++j) {
            double ww = c1.w(i) * c2.w(j);
            if (isMeg) {
                dot += ww * sphereDotMeg(intrad, c1.rmag.row(i).transpose(), c1.rlen(i), c1.cosmag.row(i).transpose(), c2.rmag.row(j).transpose(), c2.rlen(j), c2.cosmag.row(j).transpose(), nCoeff);
            } else {
                dot += ww * sphereDotEeg(intrad, c1.rmag.row(i).transpose(), c1.rlen(i), c2.rmag.row(j).transpose(), c2.rlen(j), nCoeff);
            }
        }
    }
    return dot;
}

//=============================================================================================================

std::vector<CoilData> extractCoilSetData(const SensorCoilSet& coils, const Vector3d& r0)
{
    std::vector<CoilData> cdata(coils.ncoil());
    for (int i = 0; i < coils.ncoil(); ++i) {
        cdata[i] = extractCoilData(coils.coils[i].get(), r0);
    }
    return cdata;
}

//=============================================================================================================

// Compute sensor self-dot-product matrix (nchan x nchan, symmetric).
MatrixXd doSelfDots(double intrad, const SensorCoilSet& coils, const Vector3d& r0, bool isMeg, int nCoeff = kMaxCoeff)
{
    const int nc = coils.ncoil();
    const std::vector<CoilData> cdata = extractCoilSetData(coils, r0);

    MatrixXd products = MatrixXd::Zero(nc, nc);
    for (int ci1 = 0; ci1 < nc; ++ci1) {
        for (int ci2 = 0; ci2 <= ci1; ++ci2) {
            const double dot = coilDot(intrad, cdata[ci1], cdata[ci2], isMeg, nCoeff);
            products(ci1, ci2) = dot;
            products(ci2, ci1) = dot;
        }
    }
    return products;
}

//=============================================================================================================

// Compute the dot products from the sensors @p coilsFrom to the sensors @p coilsTo (nto x nfrom), as the transposed
// _do_cross_dots of MNE-Python.
MatrixXd doCrossDots(double intrad, const SensorCoilSet& coilsFrom, const SensorCoilSet& coilsTo, const Vector3d& r0, bool isMeg, int nCoeff)
{
    const std::vector<CoilData> from = extractCoilSetData(coilsFrom, r0);
    const std::vector<CoilData> to = extractCoilSetData(coilsTo, r0);

    MatrixXd products(to.size(), from.size());
    for (Index ct = 0; ct < products.rows(); ++ct) {
        for (Index cf = 0; cf < products.cols(); ++cf) {
            products(ct, cf) = coilDot(intrad, from[cf], to[ct], isMeg, nCoeff);
        }
    }
    return products;
}

//=============================================================================================================

// Compute surface-to-sensor dot-product matrix (nvert x nchan).
MatrixXd doSurfaceDots(double intrad, const SensorCoilSet& coils,
                       const MatrixX3f& rr, const MatrixX3f& nn,
                       const Vector3d& r0, bool isMeg)
{
    const int nc = coils.ncoil();
    const int nv = rr.rows();

    std::vector<CoilData> cdata(nc);
    for (int i = 0; i < nc; ++i) {
        cdata[i] = extractCoilData(coils.coils[i].get(), r0);
    }

    MatrixXd products = MatrixXd::Zero(nv, nc);
    for (int vi = 0; vi < nv; ++vi) {
        // Vertex position relative to origin (normalised)
        Vector3d rel = rr.row(vi).cast<double>() - r0.transpose();
        double lsurf = rel.norm();
        Vector3d rsurf = (lsurf > 0.0) ? Vector3d(rel / lsurf) : Vector3d::Zero();
        Vector3d nsurf = nn.row(vi).cast<double>(); // surface normal (MEG cosmag)

        for (int ci = 0; ci < nc; ++ci) {
            const CoilData& c = cdata[ci];
            double dot = 0.0;
            for (int j = 0; j < c.np(); ++j) {
                if (isMeg) {
                    dot += c.w(j) * sphereDotMeg(intrad, rsurf, lsurf, nsurf, c.rmag.row(j).transpose(), c.rlen(j), c.cosmag.row(j).transpose());
                } else {
                    dot += c.w(j) * sphereDotEeg(intrad, rsurf, lsurf, c.rmag.row(j).transpose(), c.rlen(j));
                }
            }
            products(vi, ci) = dot;
        }
    }
    return products;
}

//=============================================================================================================

// MEG ad-hoc noise standard deviations.
VectorXd adHocMegStds(const SensorCoilSet& coils)
{
    VectorXd stds(coils.ncoil());
    for (int k = 0; k < coils.ncoil(); ++k) {
        stds(k) = coils.coils[k]->is_axial_coil() ? static_cast<double>(kMagStd)
                                                  : static_cast<double>(kGradStd);
    }
    return stds;
}

//=============================================================================================================

// EEG ad-hoc noise standard deviation (uniform).
VectorXd adHocEegStds(int ncoil)
{
    return VectorXd::Constant(ncoil, static_cast<double>(kEegStd));
}

//=============================================================================================================

// How the whitened dot products are inverted, as the pinv_method of MNE-Python's _compute_mapping_matrix.
enum class PseudoInverse
{
    Tsvd,     // truncated: the components that explain at least 1 - miss of the sum of the singular values
    Tikhonov, // regularised by miss times the mean singular value on the diagonal, as _reg_pinv(x, reg=miss, rank=None)
    Rank      // the largest miss singular values, as _reg_pinv(x, reg=0, rank=miss)
};

//=============================================================================================================

// Compute mapping matrix via whitened SVD pseudo-inverse in double precision; empty on failure.
MatrixXd mappingMatrix(const MatrixXd& selfDots,
                       const MatrixXd& surfaceDots,
                       const VectorXd& noiseStds,
                       double miss,
                       const MatrixXd& projOp,
                       bool applyAvgRef,
                       PseudoInverse method)
{
    if (selfDots.rows() == 0 || surfaceDots.rows() == 0) {
        return MatrixXd();
    }

    const Index nchan = selfDots.rows();

    // Apply SSP projector to self-dots
    MatrixXd projDots;
    bool hasProj = (projOp.rows() == nchan && projOp.cols() == nchan);
    if (hasProj) {
        projDots = projOp.transpose() * selfDots * projOp;
    } else {
        projDots = selfDots;
    }

    // Build whitener
    VectorXd whitener(nchan);
    for (Index i = 0; i < nchan; ++i) {
        whitener(i) = (noiseStds(i) > 0.0) ? (1.0 / noiseStds(i)) : 0.0;
    }

    // Whiten self-dots
    MatrixXd whitenedDots = whitener.asDiagonal() * projDots * whitener.asDiagonal();

    // SVD pseudo-inverse with eigenvalue truncation
    JacobiSVD<MatrixXd, ComputeFullU | ComputeFullV> svd(whitenedDots);
    VectorXd s = svd.singularValues();
    if (s.size() == 0 || s(0) <= 0.0) {
        return MatrixXd();
    }

    Index n = s.size(); // keep all by default
    if (method == PseudoInverse::Rank) {
        n = std::clamp<Index>(static_cast<Index>(miss), 0, s.size());
    } else if (method == PseudoInverse::Tsvd) {
        // Eigenvalue truncation: keep components explaining >= (1-miss) of total variance
        VectorXd varexp(s.size());
        varexp(0) = s(0);
        for (Index i = 1; i < s.size(); ++i) {
            varexp(i) = varexp(i - 1) + s(i);
        }
        double totalVar = varexp(s.size() - 1);
        for (Index i = 0; i < s.size(); ++i) {
            if (varexp(i) / totalVar >= (1.0 - miss)) {
                n = i + 1;
                break;
            }
        }
    } else {
        // The rank before the regularisation (singular values above 1e-15 of the largest), then the singular values
        // of the loaded matrix
        n = (s.array() > 1e-15 * s(0)).count();
        const double loading = miss * s.mean();
        svd = JacobiSVD<MatrixXd, ComputeFullU | ComputeFullV>(MatrixXd(whitenedDots + loading * MatrixXd::Identity(nchan, nchan)));
        s = svd.singularValues();
    }

    // Truncated pseudo-inverse
    VectorXd sinv = VectorXd::Zero(s.size());
    for (Index i = 0; i < n; ++i) {
        sinv(i) = (s(i) > 0.0) ? (1.0 / s(i)) : 0.0;
    }
    MatrixXd inv = svd.matrixV() * sinv.asDiagonal() * svd.matrixU().transpose();

    // Unwhiten inverse
    MatrixXd invWhitened = whitener.asDiagonal() * inv * whitener.asDiagonal();

    // Apply projector to inverse
    MatrixXd invWhitenedProj;
    if (hasProj) {
        invWhitenedProj = projOp.transpose() * invWhitened;
    } else {
        invWhitenedProj = invWhitened;
    }

    // Compute final mapping
    MatrixXd mapping = surfaceDots * invWhitenedProj;

    // Apply average reference for EEG
    if (applyAvgRef) {
        VectorXd colMeans = mapping.colwise().mean();
        mapping.rowwise() -= colMeans.transpose();
    }
    return mapping;
}

//=============================================================================================================

// Compute mapping matrix via whitened SVD pseudo-inverse.
// Returns float for GPU-friendly rendering; all internal math is double.
std::unique_ptr<MatrixXf> computeMappingMatrix(const MatrixXd& selfDots,
                                               const MatrixXd& surfaceDots,
                                               const VectorXd& noiseStds,
                                               double miss,
                                               const MatrixXd& projOp = MatrixXd(),
                                               bool applyAvgRef = false)
{
    const MatrixXd mapping = mappingMatrix(selfDots, surfaceDots, noiseStds, miss, projOp, applyAvgRef, PseudoInverse::Tsvd);
    if (mapping.size() == 0) {
        return nullptr;
    }
    return std::make_unique<MatrixXf>(mapping.cast<float>());
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::unique_ptr<MatrixXf> FieldMap::computeMegMapping(
    const SensorCoilSet& coils,
    const MatrixX3f& vertices,
    const MatrixX3f& normals,
    const Vector3f& origin,
    float intrad,
    float miss)
{
    if (coils.ncoil() <= 0 || vertices.rows() == 0 || normals.rows() != vertices.rows()) {
        return nullptr;
    }

    const Vector3d r0 = origin.cast<double>();

    MatrixXd selfDots = doSelfDots(intrad, coils, r0, /*isMeg=*/true);
    MatrixXd surfaceDots = doSurfaceDots(intrad, coils, vertices, normals, r0, /*isMeg=*/true);
    VectorXd stds = adHocMegStds(coils);

    return computeMappingMatrix(selfDots, surfaceDots, stds, static_cast<double>(miss));
}

//=============================================================================================================

std::unique_ptr<MatrixXf> FieldMap::computeMegMapping(
    const SensorCoilSet& coils,
    const MatrixX3f& vertices,
    const MatrixX3f& normals,
    const Vector3f& origin,
    const mne::Info& info,
    const StringList& chNames,
    float intrad,
    float miss)
{
    if (coils.ncoil() <= 0 || vertices.rows() == 0 || normals.rows() != vertices.rows()) {
        return nullptr;
    }

    const Vector3d r0 = origin.cast<double>();

    MatrixXd selfDots = doSelfDots(intrad, coils, r0, /*isMeg=*/true);
    MatrixXd surfaceDots = doSurfaceDots(intrad, coils, vertices, normals, r0, /*isMeg=*/true);
    VectorXd stds = adHocMegStds(coils);

    // Build SSP projector
    MatrixXd projOp;
    mne::Projection::make_projector(info.projs, chNames, projOp, info.bads);

    return computeMappingMatrix(selfDots, surfaceDots, stds,
                                static_cast<double>(miss), projOp, false);
}

//=============================================================================================================

std::unique_ptr<MatrixXf> FieldMap::computeEegMapping(
    const SensorCoilSet& coils,
    const MatrixX3f& vertices,
    const Vector3f& origin,
    float intrad,
    float miss)
{
    if (coils.ncoil() <= 0 || vertices.rows() == 0) {
        return nullptr;
    }

    const double eegIntrad = intrad * kEegIntradScale;
    const Vector3d r0 = origin.cast<double>();

    // EEG sphere dot does not use surface normals, so pass zeros
    MatrixX3f dummyNormals = MatrixX3f::Zero(vertices.rows(), 3);

    MatrixXd selfDots = doSelfDots(eegIntrad, coils, r0, /*isMeg=*/false);
    MatrixXd surfaceDots = doSurfaceDots(eegIntrad, coils, vertices, dummyNormals, r0, /*isMeg=*/false);
    VectorXd stds = adHocEegStds(coils.ncoil());

    return computeMappingMatrix(selfDots, surfaceDots, stds, static_cast<double>(miss));
}

//=============================================================================================================

std::unique_ptr<MatrixXf> FieldMap::computeEegMapping(
    const SensorCoilSet& coils,
    const MatrixX3f& vertices,
    const Vector3f& origin,
    const mne::Info& info,
    const StringList& chNames,
    float intrad,
    float miss)
{
    if (coils.ncoil() <= 0 || vertices.rows() == 0) {
        return nullptr;
    }

    const double eegIntrad = intrad * kEegIntradScale;
    const Vector3d r0 = origin.cast<double>();

    MatrixX3f dummyNormals = MatrixX3f::Zero(vertices.rows(), 3);
    MatrixXd selfDots = doSelfDots(eegIntrad, coils, r0, /*isMeg=*/false);
    MatrixXd surfaceDots = doSurfaceDots(eegIntrad, coils, vertices, dummyNormals, r0, /*isMeg=*/false);
    VectorXd stds = adHocEegStds(coils.ncoil());

    // Build SSP projector
    MatrixXd projOp;
    mne::Projection::make_projector(info.projs, chNames, projOp, info.bads);

    // Check for average EEG reference projection
    bool hasAvgRef = false;
    for (const auto& proj : info.projs) {
        if (proj.kind == FIFFV_PROJ_ITEM_EEG_AVREF ||
            std::regex_match(proj.desc, std::regex("Average .* reference", std::regex::icase))) {
            hasAvgRef = true;
            break;
        }
    }

    return computeMappingMatrix(selfDots, surfaceDots, stds,
                                static_cast<double>(miss), projOp, hasAvgRef);
}

//=============================================================================================================

MatrixXd FieldMap::computeSensorMapping(const SensorCoilSet& coilsFrom,
                                        const SensorCoilSet& coilsTo,
                                        const Vector3d& origin,
                                        const MatrixXd& projOp,
                                        bool isMeg,
                                        bool averageReference,
                                        int nCoeff)
{
    const int nfrom = coilsFrom.ncoil();
    if (nfrom <= 0 || coilsTo.ncoil() <= 0 || nCoeff < 2 || nCoeff > kMaxCoeff || (projOp.size() > 0 && (projOp.rows() != nfrom || projOp.cols() != nfrom))) {
        return MatrixXd();
    }

    constexpr double intrad = 0.06;
    const double radius = isMeg ? intrad : intrad * kEegIntradScale;
    const MatrixXd selfDots = doSelfDots(radius, coilsFrom, origin, isMeg, nCoeff);
    const MatrixXd crossDots = doCrossDots(radius, coilsFrom, coilsTo, origin, isMeg, nCoeff);
    const VectorXd stds = isMeg ? adHocMegStds(coilsFrom) : adHocEegStds(nfrom);

    return isMeg ? mappingMatrix(selfDots, crossDots, stds, 1e-4, projOp, false, PseudoInverse::Tsvd)
                 : mappingMatrix(selfDots, crossDots, stds, 1e-1, projOp, averageReference, PseudoInverse::Tikhonov);
}

//=============================================================================================================

MatrixXd FieldMap::computeFieldCovarianceMapping(const MatrixXd& fieldCovariance,
                                                 const VectorXd& noiseStds,
                                                 const MatrixXd& projOp,
                                                 int rank,
                                                 bool averageReference)
{
    const Index n = fieldCovariance.rows();
    if (n == 0 || fieldCovariance.cols() != n || noiseStds.size() != n || rank < 1 || rank > n || (projOp.size() > 0 && (projOp.rows() != n || projOp.cols() != n))) {
        return MatrixXd();
    }
    return mappingMatrix(fieldCovariance, fieldCovariance, noiseStds, static_cast<double>(rank), projOp, averageReference, PseudoInverse::Rank);
}
