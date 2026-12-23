//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_math_sphere.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for Sphere fitting — unit sphere, offset sphere, noisy data, simplex fit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/sphere.h>
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <random>
#include <cmath>
#include <numbers>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{
float center_error(const Vec3<float>& actual, const Vec3<float>& expected)
{
    return std::hypot(actual[0] - expected[0], actual[1] - expected[1], actual[2] - expected[2]);
}
} // namespace

//=============================================================================================================
/**
 * @brief Tests for Sphere fitting. Uses known-geometry point clouds (on a sphere of known center/radius)
 *        and validates that the fitting algorithms recover those parameters.
 *        Inspired by mne-python test_surface.py which tests geometric fitting with known ground truth.
 */
class TestSphere
{
public:
    TestSphere();

public:
    void initTestCase();

    // Constructor and accessors
    void testConstructor();

    // Analytical fit on perfect sphere (known center + radius)
    void testFitSphereExact();
    void testFitSphereUnitSphere();
    void testFitSphereOffsetSphere();

    // Fit with noisy data
    void testFitSphereNoisyData();

    // Simplex-based fit
    void testFitSphereSimplex();

    void testDegenerateClouds();
    void testFitSphereToPoints();

    // fit_sphere_to_points (raw pointer interface)
    void testFitSphereToPointsRawPtr();

    void cleanupTestCase();

private:
    /** Generate N points uniformly on a sphere of given center and radius */
    Matrix<float> generateSpherePoints(const Vec3<float>& center, float radius, int nPoints, unsigned int seed = 42);

    float m_fEpsilon;
};

//=============================================================================================================

TestSphere::TestSphere()
: m_fEpsilon(1e-3f)
{
}

//=============================================================================================================

void TestSphere::initTestCase()
{
}

//=============================================================================================================

Matrix<float> TestSphere::generateSpherePoints(const Vec3<float>& center, float radius, int nPoints, unsigned int seed)
{
    Matrix<float> points(static_cast<std::size_t>(nPoints), 3);
    std::mt19937 gen(seed);
    std::uniform_real_distribution<float> dist_theta(0.0f, 2.0f * static_cast<float>(std::numbers::pi));
    std::uniform_real_distribution<float> dist_phi(-1.0f, 1.0f);

    for (int i = 0; i < nPoints; ++i) {
        float theta = dist_theta(gen);
        float phi = acos(dist_phi(gen));

        points[i, 0] = center[0] + radius * sin(phi) * cos(theta);
        points[i, 1] = center[1] + radius * sin(phi) * sin(theta);
        points[i, 2] = center[2] + radius * cos(phi);
    }

    return points;
}

//=============================================================================================================

void TestSphere::testConstructor()
{
    Vec3<float> c{1.0f, 2.0f, 3.0f};
    Sphere s(c, 5.0f);

    MNE_VERIFY(center_error(s.center(), c) < m_fEpsilon);
    MNE_VERIFY(std::abs(s.radius() - 5.0f) < m_fEpsilon);
}

//=============================================================================================================

void TestSphere::testFitSphereExact()
{
    // Opposite endpoints of three orthogonal diameters, by coordinate column.
    const float xyz[] = {3, -1, 1, 1, 1, 1,
                         2, 2, 4, 0, 2, 2,
                         -3, -3, -3, -3, -1, -5};
    const Sphere fitted = Sphere::fit_sphere(MatrixView<const float>(xyz, 6, 3));
    const Vec3<float> midpoint{1, 2, -3};
    MNE_COMPARE(fitted.center(), midpoint);
    MNE_COMPARE(fitted.radius(), 2.0f);
}

//=============================================================================================================

void TestSphere::testFitSphereUnitSphere()
{
    // Generate points on unit sphere centered at origin
    Vec3<float> center{0.0f, 0.0f, 0.0f};
    float radius = 1.0f;
    Matrix<float> points = generateSpherePoints(center, radius, 500);

    Sphere fitted = Sphere::fit_sphere(points);

    MNE_VERIFY(center_error(fitted.center(), center) < m_fEpsilon);
    MNE_VERIFY(std::abs(fitted.radius() - radius) < m_fEpsilon);
}

//=============================================================================================================

void TestSphere::testFitSphereOffsetSphere()
{
    // Sphere centered at (0.01, -0.02, 0.03), radius 0.08 (typical head coords in meters)
    Vec3<float> center{0.01f, -0.02f, 0.03f};
    float radius = 0.08f;
    Matrix<float> points = generateSpherePoints(center, radius, 1000);

    Sphere fitted = Sphere::fit_sphere(points);

    MNE_VERIFY(center_error(fitted.center(), center) < m_fEpsilon);
    MNE_VERIFY(std::abs(fitted.radius() - radius) < m_fEpsilon);
}

//=============================================================================================================

void TestSphere::testFitSphereNoisyData()
{
    // Add Gaussian noise to sphere surface points
    Vec3<float> center{0.0f, 0.0f, 0.04f};
    float radius = 0.09f;
    int nPoints = 2000;

    Matrix<float> points = generateSpherePoints(center, radius, nPoints, 123);

    // Add noise (sigma = 0.5mm = 0.0005m, typical for digitization)
    std::mt19937 gen(456);
    std::normal_distribution<float> noise(0.0f, 0.0005f);
    for (int i = 0; i < nPoints; ++i) {
        points[i, 0] += noise(gen);
        points[i, 1] += noise(gen);
        points[i, 2] += noise(gen);
    }

    Sphere fitted = Sphere::fit_sphere(points);

    // With noise, allow 1mm tolerance
    MNE_VERIFY(center_error(fitted.center(), center) < 0.001f);
    MNE_VERIFY(std::abs(fitted.radius() - radius) < 0.001f);
}

//=============================================================================================================

void TestSphere::testFitSphereSimplex()
{
    Vec3<float> center{0.0f, 0.0f, 0.04f};
    float radius = 0.09f;
    // Use 1000 points so the cost surface is smooth enough for the simplex
    // to converge within the hard-coded 500-evaluation budget on all platforms.
    Matrix<float> points = generateSpherePoints(center, radius, 1000);

    // A smaller simplex_size (5 mm) lets the Nelder-Mead simplex converge
    // well within the internal 500-evaluation limit.  The centroid of the
    // point cloud is already a good initial guess, so a large simplex just
    // wastes evaluations shrinking back down.
    Sphere fitted = Sphere::fit_sphere_simplex(points, 0.005);

    // Simplex fit should recover center and radius within 5mm.
    // The Nelder-Mead simplex is less precise than the analytical fit;
    // 5 mm is still a meaningful accuracy check.
    MNE_VERIFY2(fitted.radius() > 0.0f, "Simplex fit did not converge");
    MNE_VERIFY(center_error(fitted.center(), center) < 0.005f);
    MNE_VERIFY(std::abs(fitted.radius() - radius) < 0.005f);
}

//=============================================================================================================

void TestSphere::testDegenerateClouds()
{
    const Vec3<float> zero{};
    const Vec3<float> sentinel{11, 12, 13};
    Vec3<float> center = sentinel;
    float radius = -1.0f;
    const Matrix<float> empty(0, 3), wrongWidth(4, 2);
    for (const auto points : {empty.view(), wrongWidth.view()}) {
        const Sphere algebraic = Sphere::fit_sphere(points);
        MNE_COMPARE(algebraic.center(), zero);
        MNE_COMPARE(algebraic.radius(), 0.0f);
        const Sphere simplex = Sphere::fit_sphere_simplex(points);
        MNE_COMPARE(simplex.center(), zero);
        MNE_COMPARE(simplex.radius(), 0.0f);
        MNE_VERIFY(!Sphere::fit_sphere_to_points(points, 0.005f, center, radius));
        MNE_COMPARE(center, sentinel);
        MNE_COMPARE(radius, -1.0f);
    }

    // The rank-deficient algebraic fit retains the zero component along the unconstrained axis.
    const float coplanar[] = {3, -1, 1, 1, 2, 2, 4, 0, -3, -3, -3, -3};
    const Sphere planar = Sphere::fit_sphere(MatrixView<const float>(coplanar, 4, 3));
    const Vec3<float> planarCenter{1, 2, 0};
    MNE_COMPARE(planar.center(), planarCenter);
    MNE_COMPARE(planar.radius(), std::sqrt(13.0f));

    // A single point has zero distance spread everywhere: no relative simplex convergence.
    const float single[] = {3, 2, -3};
    const MatrixView<const float> point(single, 1, 3);
    MNE_VERIFY(!Sphere::fit_sphere_to_points(point, 0.02f, center, radius));
    MNE_COMPARE(center, sentinel);
    MNE_COMPARE(radius, -1.0f);
    const Sphere failed = Sphere::fit_sphere_simplex(point);
    MNE_COMPARE(failed.center(), zero);
    MNE_COMPARE(failed.radius(), 0.0f);
}

//=============================================================================================================

void TestSphere::testFitSphereToPoints()
{
    Vec3<float> center{0.005f, -0.01f, 0.05f};
    float radius = 0.085f;
    Matrix<float> points = generateSpherePoints(center, radius, 800);

    Vec3<float> r0{};
    float R = 0.0f;

    bool success = Sphere::fit_sphere_to_points(points, 0.02f, r0, R);
    MNE_VERIFY(success);
    MNE_VERIFY(std::abs(R - radius) < 0.005f);

    MNE_VERIFY(center_error(r0, center) < 0.005f);
}

//=============================================================================================================

void TestSphere::testFitSphereToPointsRawPtr()
{
    Vec3<float> center{0.0f, 0.0f, 0.04f};
    float radius = 0.09f;
    int np = 300;
    Matrix<float> points = generateSpherePoints(center, radius, np);

    std::vector<Vec3<float>> rows(np);
    std::vector<float*> rr(np);
    for (int i = 0; i < np; ++i) {
        rows[i] = {points[i, 0], points[i, 1], points[i, 2]};
        rr[i] = rows[i].data();
    }

    Vec3<float> r0{};
    float R = 0.0f;
    MNE_VERIFY(Sphere::fit_sphere_to_points(rr.data(), np, 0.02f, r0.data(), &R));
    MNE_VERIFY(std::abs(R - radius) < 0.005f);
    MNE_VERIFY(center_error(r0, center) < 0.005f);
    MNE_VERIFY(!Sphere::fit_sphere_to_points(rr.data(), 0, 0.02f, r0.data(), &R));
    rr[0] = nullptr;
    MNE_VERIFY(!Sphere::fit_sphere_to_points(rr.data(), np, 0.02f, r0.data(), &R));
}

//=============================================================================================================

void TestSphere::cleanupTestCase()
{
    Log::info("TestSphere: All tests completed");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestSphere, MNE_TEST(testConstructor), MNE_TEST(testFitSphereExact), MNE_TEST(testFitSphereUnitSphere), MNE_TEST(testFitSphereOffsetSphere), MNE_TEST(testFitSphereNoisyData), MNE_TEST(testFitSphereSimplex), MNE_TEST(testDegenerateClouds), MNE_TEST(testFitSphereToPoints), MNE_TEST(testFitSphereToPointsRawPtr))
