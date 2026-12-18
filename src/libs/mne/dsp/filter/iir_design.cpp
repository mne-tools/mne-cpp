//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     iir_design.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Analogue prototypes, band transformations, bilinear transform, second-order sections, order selection
 *           and the notch, adapted from scipy.signal (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "iir_design.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

using Complex = std::complex<double>;
using Roots = std::vector<Complex>;

constexpr double kPi = std::numbers::pi;
constexpr double kEpsilon = 2e-16;                             // scipy.signal._filter_design.EPSILON
constexpr double kMachineEpsilon = 1.11022302462515654042e-16; // MACHEP of Cephes

Complex product(const Roots& values, Complex factor)
{
    Complex result(1.0, 0.0);
    for (const Complex& v : values) {
        result *= factor * v;
    }
    return result;
}

/** prod(-values): with the sign applied to each factor, as numpy's prod(-p). */
Complex product_negated(const Roots& values)
{
    return product(values, Complex(-1.0, 0.0));
}

/** prod(shift - values). */
Complex product_shifted(double shift, const Roots& values)
{
    Complex result(1.0, 0.0);
    for (const Complex& v : values) {
        result *= Complex(shift, 0.0) - v;
    }
    return result;
}

//=============================================================================================================
// Complete elliptic integral and Jacobi elliptic functions (Cephes ellpk, ellpj, as scipy.special)

double agm(double a, double b)
{
    for (int i = 0; i < 100 && std::abs(a - b) > 1e-17 * a; ++i) {
        const double next = 0.5 * (a + b);
        b = std::sqrt(a * b);
        a = next;
    }
    return 0.5 * (a + b);
}

/** K(m) = pi / (2 AGM(1, sqrt(1 - m))). */
double ellipk(double m)
{
    if (m >= 1.0) {
        return std::numeric_limits<double>::infinity();
    }
    return kPi / (2.0 * agm(1.0, std::sqrt(1.0 - m)));
}

/** K(1 - p), accurate for small p. */
double ellipkm1(double p)
{
    if (p <= 0.0) {
        return std::numeric_limits<double>::infinity();
    }
    return kPi / (2.0 * agm(1.0, std::sqrt(p)));
}

struct Jacobi
{
    double sn = 0.0;
    double cn = 1.0;
    double dn = 1.0;
};

/** The Jacobi elliptic functions sn, cn, dn of u and parameter m by the descending AGM of Cephes ellpj. */
Jacobi ellipj(double u, double m)
{
    Jacobi out;
    if (m < 1.0e-9) {
        const double t = std::sin(u);
        const double b = std::cos(u);
        const double ai = 0.25 * m * (u - t * b);
        out.sn = t - ai * b;
        out.cn = b + ai * t;
        out.dn = 1.0 - 0.5 * m * t * t;
        return out;
    }
    if (m >= 0.9999999999) {
        double ai = 0.25 * (1.0 - m);
        const double b = std::cosh(u);
        const double t = std::tanh(u);
        const double phi = 1.0 / b;
        const double twon = b * std::sinh(u);
        out.sn = t + ai * (twon - u) / (b * b);
        ai *= t * phi;
        out.cn = phi - ai * (twon - u);
        out.dn = phi + ai * (twon + u);
        return out;
    }
    double a[9] = {};
    double c[9] = {};
    a[0] = 1.0;
    double b = std::sqrt(1.0 - m);
    c[0] = std::sqrt(m);
    double twon = 1.0;
    int i = 0;
    while (std::abs(c[i] / a[i]) > kMachineEpsilon) {
        if (i > 7) {
            break;
        }
        const double ai = a[i];
        ++i;
        c[i] = (ai - b) / 2.0;
        const double t = std::sqrt(ai * b);
        a[i] = (ai + b) / 2.0;
        b = t;
        twon *= 2.0;
    }
    double phi = twon * a[i] * u;
    double previous = 0.0;
    do {
        const double t = c[i] * std::sin(phi) / a[i];
        previous = phi;
        phi = (std::asin(t) + phi) / 2.0;
    } while (--i);
    out.sn = std::sin(phi);
    const double t = std::cos(phi);
    out.cn = t;
    out.dn = t / std::cos(phi - previous);
    return out;
}

/** scipy.signal._filter_design._ellipdeg: the degree m of an elliptic filter of order n from m1. */
double ellipdeg(int n, double m1)
{
    const double k1 = ellipk(m1);
    const double k1p = ellipkm1(m1);
    const double q1 = std::exp(-kPi * k1p / k1);
    const double q = std::pow(q1, 1.0 / n);
    double num = 0.0;
    for (int m = 0; m <= 7; ++m) {
        num += std::pow(q, m * (m + 1));
    }
    double den = 0.0;
    for (int m = 1; m <= 8; ++m) {
        den += std::pow(q, m * m);
    }
    den = 1.0 + 2.0 * den;
    return 16.0 * q * std::pow(num / den, 4);
}

/** scipy.signal._filter_design._arc_jac_sn: the inverse Jacobian sn by Landen transformations. */
Expected<Complex> arc_jac_sn(Complex w, double m)
{
    const auto complement = [](Complex kx) {
        return std::sqrt((1.0 - kx) * (1.0 + kx));
    };
    const double k = std::sqrt(m);
    if (k > 1.0) {
        return fail(ErrorCode::InvalidArgument, "elliptic design: modulus above 1");
    }
    if (k == 1.0) {
        return std::atanh(w);
    }
    std::vector<double> ks{k};
    int niter = 0;
    while (ks.back() != 0.0) {
        const double kp = complement(Complex(ks.back(), 0.0)).real();
        ks.push_back((1.0 - kp) / (1.0 + kp));
        if (++niter > 10) {
            return fail(ErrorCode::InvalidArgument, "elliptic design: Landen transformation not converging");
        }
    }
    double kk = 1.0;
    for (std::size_t i = 1; i < ks.size(); ++i) {
        kk *= 1.0 + ks[i];
    }
    kk *= kPi / 2.0;
    Complex wn = w;
    for (std::size_t i = 0; i + 1 < ks.size(); ++i) {
        wn = 2.0 * wn / ((1.0 + ks[i + 1]) * (1.0 + complement(ks[i] * wn)));
    }
    const Complex u = 2.0 / kPi * std::asin(wn);
    return kk * u;
}

//=============================================================================================================
// The analogue prototypes (scipy.signal buttap, cheb1ap, cheb2ap, ellipap, besselap)

ZeroPoleGain buttap(int n)
{
    ZeroPoleGain zpk;
    for (int m = -n + 1; m < n; m += 2) {
        zpk.poles.push_back(-std::exp(Complex(0.0, kPi * m / (2.0 * n))));
    }
    return zpk;
}

ZeroPoleGain cheb1ap(int n, double rp)
{
    ZeroPoleGain zpk;
    const double eps = std::sqrt(std::pow(10.0, 0.1 * rp) - 1.0);
    const double mu = 1.0 / n * std::asinh(1.0 / eps);
    for (int m = -n + 1; m < n; m += 2) {
        const double theta = kPi * m / (2.0 * n);
        zpk.poles.push_back(-std::sinh(Complex(mu, theta)));
    }
    zpk.gain = product_negated(zpk.poles).real();
    if (n % 2 == 0) {
        zpk.gain /= std::sqrt(1.0 + eps * eps);
    }
    return zpk;
}

ZeroPoleGain cheb2ap(int n, double rs)
{
    ZeroPoleGain zpk;
    const double de = 1.0 / std::sqrt(std::pow(10.0, 0.1 * rs) - 1.0);
    const double mu = std::asinh(1.0 / de) / n;
    for (int m = -n + 1; m < n; m += 2) {
        if (n % 2 == 1 && m == 0) {
            continue;
        }
        zpk.zeros.push_back(Complex(0.0, 1.0) / std::sin(m * kPi / (2.0 * n)));
    }
    for (int m = -n + 1; m < n; m += 2) {
        const double theta = kPi * m / (2.0 * n);
        zpk.poles.push_back(-1.0 / std::sinh(Complex(mu, theta)));
    }
    zpk.gain = (product_negated(zpk.poles) / product_negated(zpk.zeros)).real();
    return zpk;
}

double pow10m1(double x)
{
    return std::expm1(std::numbers::ln10 * x);
}

Expected<ZeroPoleGain> ellipap(int n, double rp, double rs)
{
    ZeroPoleGain zpk;
    if (n == 1) {
        const double p = -std::sqrt(1.0 / pow10m1(0.1 * rp));
        zpk.poles.emplace_back(p, 0.0);
        zpk.gain = -p;
        return zpk;
    }
    const double epsSq = pow10m1(0.1 * rp);
    const double eps = std::sqrt(epsSq);
    const double ck1Sq = epsSq / pow10m1(0.1 * rs);
    if (ck1Sq == 0.0) {
        return fail(ErrorCode::InvalidArgument, "cannot design an elliptic filter with rp {} dB and rs {} dB", rp, rs);
    }
    const double val0 = ellipk(ck1Sq);
    const double m = ellipdeg(n, ck1Sq);
    const double capk = ellipk(m);
    std::vector<Jacobi> scd;
    for (int j = 1 - n % 2; j < n; j += 2) {
        scd.push_back(ellipj(j * capk / n, m));
    }
    Roots zeros;
    for (const Jacobi& e : scd) {
        if (std::abs(e.sn) > kEpsilon) {
            zeros.push_back(Complex(0.0, 1.0) * (1.0 / (std::sqrt(m) * e.sn)));
        }
    }
    const std::size_t nz = zeros.size();
    for (std::size_t i = 0; i < nz; ++i) {
        zeros.push_back(std::conj(zeros[i]));
    }
    Expected<Complex> sn = arc_jac_sn(Complex(0.0, 1.0 / eps), ck1Sq);
    if (!sn) {
        return std::unexpected(sn.error());
    }
    if (std::abs(sn->real()) > 1e-14) {
        return fail(ErrorCode::InvalidArgument, "elliptic design: inverse sc is not real");
    }
    const double r = sn->imag();
    const double v0 = capk * r / (n * val0);
    const Jacobi v = ellipj(v0, 1.0 - m);
    Roots poles;
    for (const Jacobi& e : scd) {
        poles.push_back(-(Complex(e.cn * e.dn * v.sn * v.cn, 0.0) + Complex(0.0, e.sn * v.dn)) / (1.0 - std::pow(e.dn * v.sn, 2.0)));
    }
    const std::size_t np = poles.size();
    if (n % 2 == 1) {
        double norm = 0.0;
        for (const Complex& p : poles) {
            norm += (p * std::conj(p)).real();
        }
        for (std::size_t i = 0; i < np; ++i) {
            if (std::abs(poles[i].imag()) > kEpsilon * std::sqrt(norm)) {
                poles.push_back(std::conj(poles[i]));
            }
        }
    } else {
        for (std::size_t i = 0; i < np; ++i) {
            poles.push_back(std::conj(poles[i]));
        }
    }
    zpk.zeros = zeros;
    zpk.poles = poles;
    zpk.gain = (product_negated(poles) / product_negated(zeros)).real();
    if (n % 2 == 0) {
        zpk.gain /= std::sqrt(1.0 + epsSq);
    }
    return zpk;
}

/** The roots of the reverse Bessel polynomial scaled to Butterworth's asymptotes (besselap(norm="phase")). */
ZeroPoleGain besselap(int n)
{
    // theta_n(s) = sum c_j s^j with c_j = (2n - j)! / (2^(n - j) (n - j)! j!), monic; with s = sigma t and
    // sigma = c_0^(1/n) the roots t are the poles of norm "phase" (scipy multiplies by 10^(-log10(c_0) / n))
    std::vector<double> c(static_cast<std::size_t>(n) + 1, 0.0);
    c[static_cast<std::size_t>(n)] = 1.0;
    for (int j = n; j >= 1; --j) {
        c[static_cast<std::size_t>(j) - 1] = c[static_cast<std::size_t>(j)] * (2.0 * n - j + 1.0) * j / (2.0 * (n - j + 1.0));
    }
    const double sigma = std::pow(10.0, std::log10(c[0]) / n);
    std::vector<double> d(c.size());
    for (int j = 0; j <= n; ++j) {
        d[static_cast<std::size_t>(j)] = c[static_cast<std::size_t>(j)] / std::pow(sigma, n - j);
    }
    // Roots: eigenvalues of the companion matrix, then polished by Newton's method
    Eigen::MatrixXd companion = Eigen::MatrixXd::Zero(n, n);
    for (int i = 0; i < n; ++i) {
        companion(0, i) = -d[static_cast<std::size_t>(n - 1 - i)];
        if (i + 1 < n) {
            companion(i + 1, i) = 1.0;
        }
    }
    const Eigen::VectorXcd eig = Eigen::EigenSolver<Eigen::MatrixXd>(companion, false).eigenvalues();
    Roots roots(eig.data(), eig.data() + eig.size());
    for (Complex& t : roots) {
        for (int it = 0; it < 50; ++it) {
            Complex value = 1.0;
            Complex slope = 0.0;
            for (int j = n - 1; j >= 0; --j) {
                slope = slope * t + value;
                value = value * t + d[static_cast<std::size_t>(j)];
            }
            const Complex step = value / slope;
            t -= step;
            if (std::abs(step) <= 1e-17 * std::abs(t)) {
                break;
            }
        }
    }
    // Exact conjugate symmetry: pair each root with its conjugate and average
    std::ranges::sort(roots, [](const Complex& a, const Complex& b) { return a.real() != b.real() ? a.real() < b.real() : a.imag() < b.imag(); });
    Roots symmetric;
    std::vector<bool> used(roots.size(), false);
    for (std::size_t i = 0; i < roots.size(); ++i) {
        if (used[i]) {
            continue;
        }
        used[i] = true;
        if (std::abs(roots[i].imag()) <= 1e-12 * std::abs(roots[i])) {
            symmetric.emplace_back(roots[i].real(), 0.0);
            continue;
        }
        std::size_t best = i;
        double distance = std::numeric_limits<double>::infinity();
        for (std::size_t k = 0; k < roots.size(); ++k) {
            if (!used[k] && std::abs(roots[k] - std::conj(roots[i])) < distance) {
                distance = std::abs(roots[k] - std::conj(roots[i]));
                best = k;
            }
        }
        used[best] = true;
        const Complex mean = 0.5 * (roots[i] + std::conj(roots[best]));
        symmetric.push_back(mean);
        symmetric.push_back(std::conj(mean));
    }
    ZeroPoleGain zpk;
    zpk.poles = symmetric;
    zpk.gain = 1.0;
    return zpk;
}

//=============================================================================================================
// zpk2sos (pairing "nearest") and its helpers

/** scipy.signal._filter_design._cplxreal: the conjugate pairs (positive imaginary part) and the real values. */
std::pair<Roots, std::vector<double>> cplxreal(Roots z)
{
    if (z.empty()) {
        return {};
    }
    const double tol = 100.0 * std::numeric_limits<double>::epsilon();
    std::ranges::stable_sort(z, [](const Complex& a, const Complex& b) {
        return a.real() != b.real() ? a.real() < b.real() : std::abs(a.imag()) < std::abs(b.imag());
    });
    std::vector<double> reals;
    Roots positive;
    Roots negative;
    for (const Complex& v : z) {
        if (std::abs(v.imag()) <= tol * std::abs(v)) {
            reals.push_back(v.real());
        } else if (v.imag() > 0.0) {
            positive.push_back(v);
        } else {
            negative.push_back(v);
        }
    }
    // Runs of the same real part sorted by the imaginary part
    const auto sortRuns = [&](Roots& values) {
        std::size_t start = 0;
        while (start < positive.size()) {
            std::size_t stop = start + 1;
            while (stop < positive.size() && positive[stop].real() - positive[stop - 1].real() <= tol * std::abs(positive[stop - 1])) {
                ++stop;
            }
            if (stop - start > 1 && stop <= values.size()) {
                std::stable_sort(values.begin() + static_cast<std::ptrdiff_t>(start), values.begin() + static_cast<std::ptrdiff_t>(stop),
                                 [](const Complex& a, const Complex& b) { return std::abs(a.imag()) < std::abs(b.imag()); });
            }
            start = stop;
        }
    };
    sortRuns(negative);
    sortRuns(positive);
    Roots pairs;
    for (std::size_t i = 0; i < positive.size() && i < negative.size(); ++i) {
        pairs.push_back((positive[i] + std::conj(negative[i])) / 2.0);
    }
    return {pairs, reals};
}

bool is_real(const Complex& v)
{
    return v.imag() == 0.0;
}

/** scipy's _nearest_real_complex_idx: the index of the value nearest @p to of the kind asked for. */
std::size_t nearest(const Roots& from, Complex to, int which /* 0 any, 1 real, 2 complex */)
{
    std::vector<std::size_t> order(from.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return std::abs(from[a] - to) < std::abs(from[b] - to); });
    for (const std::size_t i : order) {
        if (which == 0 || (which == 1) == is_real(from[i])) {
            return i;
        }
    }
    return order.front();
}

std::size_t worst(const Roots& p, const std::vector<std::size_t>& among)
{
    std::size_t best = among.front();
    for (const std::size_t i : among) {
        if (std::abs(1.0 - std::abs(p[i])) < std::abs(1.0 - std::abs(p[best]))) {
            best = i;
        }
    }
    return best;
}

/** One section from up to two zeros and poles (numpy.poly, right-aligned as scipy's _single_zpksos). */
IIRBiquad single_section(const Roots& z, const Roots& p)
{
    const auto poly = [](const Roots& roots) {
        std::vector<Complex> c{Complex(1.0, 0.0)};
        for (const Complex& r : roots) {
            std::vector<Complex> next(c.size() + 1, Complex(0.0, 0.0));
            for (std::size_t i = 0; i < c.size(); ++i) {
                next[i] += c[i];
                next[i + 1] -= c[i] * r;
            }
            c = next;
        }
        std::vector<double> real(c.size());
        for (std::size_t i = 0; i < c.size(); ++i) {
            real[i] = c[i].real();
        }
        return real;
    };
    const std::vector<double> b = poly(z);
    const std::vector<double> a = poly(p);
    double sb[3] = {0.0, 0.0, 0.0};
    double sa[3] = {0.0, 0.0, 0.0};
    for (std::size_t i = 0; i < b.size(); ++i) {
        sb[3 - b.size() + i] = b[i];
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        sa[3 - a.size() + i] = a[i];
    }
    IIRBiquad s;
    s.b0 = sb[0];
    s.b1 = sb[1];
    s.b2 = sb[2];
    // a0 is 1 for two poles; a first-order denominator is right-aligned as [0, 1, -p] by scipy, normalised here
    const double a0 = sa[0] != 0.0 ? sa[0] : 1.0;
    s.a1 = sa[0] != 0.0 ? sa[1] / a0 : sa[2];
    s.a2 = sa[0] != 0.0 ? sa[2] / a0 : 0.0;
    return s;
}

//=============================================================================================================
// scipy.optimize.fminbound (_minimize_scalar_bounded) with xatol 1e-5 and maxfun 500

double fminbound(const std::function<double(double)>& func, double x1, double x2)
{
    constexpr double xatol = 1e-5;
    constexpr int maxfun = 500;
    const double sqrtEps = std::sqrt(2.2e-16);
    const double goldenMean = 0.5 * (3.0 - std::sqrt(5.0));
    double a = x1;
    double b = x2;
    double fulc = a + goldenMean * (b - a);
    double nfc = fulc;
    double xf = fulc;
    double rat = 0.0;
    double e = 0.0;
    double x = xf;
    double fx = func(x);
    int num = 1;
    double ffulc = fx;
    double fnfc = fx;
    double xm = 0.5 * (a + b);
    double tol1 = sqrtEps * std::abs(xf) + xatol / 3.0;
    double tol2 = 2.0 * tol1;
    const auto sign = [](double v) {
        return static_cast<double>((v > 0.0) - (v < 0.0));
    };
    while (std::abs(xf - xm) > (tol2 - 0.5 * (b - a))) {
        bool golden = true;
        if (std::abs(e) > tol1) {
            golden = false;
            double r = (xf - nfc) * (fx - ffulc);
            double q = (xf - fulc) * (fx - fnfc);
            double p = (xf - fulc) * q - (xf - nfc) * r;
            q = 2.0 * (q - r);
            if (q > 0.0) {
                p = -p;
            }
            q = std::abs(q);
            r = e;
            e = rat;
            if ((std::abs(p) < std::abs(0.5 * q * r)) && (p > q * (a - xf)) && (p < q * (b - xf))) {
                rat = (p + 0.0) / q;
                x = xf + rat;
                if (((x - a) < tol2) || ((b - x) < tol2)) {
                    const double si = sign(xm - xf) + ((xm - xf) == 0.0 ? 1.0 : 0.0);
                    rat = tol1 * si;
                }
            } else {
                golden = true;
            }
        }
        if (golden) {
            e = xf >= xm ? a - xf : b - xf;
            rat = goldenMean * e;
        }
        const double si = sign(rat) + (rat == 0.0 ? 1.0 : 0.0);
        x = xf + si * std::max(std::abs(rat), tol1);
        const double fu = func(x);
        ++num;
        if (fu <= fx) {
            if (x >= xf) {
                a = xf;
            } else {
                b = xf;
            }
            fulc = nfc;
            ffulc = fnfc;
            nfc = xf;
            fnfc = fx;
            xf = x;
            fx = fu;
        } else {
            if (x < xf) {
                a = x;
            } else {
                b = x;
            }
            if ((fu <= fnfc) || (nfc == xf)) {
                fulc = nfc;
                ffulc = fnfc;
                nfc = x;
                fnfc = fu;
            } else if ((fu <= ffulc) || (fulc == xf) || (fulc == nfc)) {
                fulc = x;
                ffulc = fu;
            }
        }
        xm = 0.5 * (a + b);
        tol1 = sqrtEps * std::abs(xf) + xatol / 3.0;
        tol2 = 2.0 * tol1;
        if (num >= maxfun) {
            break;
        }
    }
    return xf;
}

/** scipy.signal._filter_design.band_stop_obj. */
double band_stop_obj(double wp, int ind, const std::vector<double>& passb, const std::vector<double>& stopb, double gpass, double gstop, IirFamily family)
{
    std::vector<double> passbC = passb;
    passbC[static_cast<std::size_t>(ind)] = wp;
    double nat = std::numeric_limits<double>::infinity();
    for (const double s : stopb) {
        nat = std::min(nat, std::abs(s * (passbC[0] - passbC[1]) / (s * s - passbC[0] * passbC[1])));
    }
    if (family == IirFamily::Butterworth) {
        const double gs = std::pow(10.0, 0.1 * std::abs(gstop));
        const double gp = std::pow(10.0, 0.1 * std::abs(gpass));
        return std::log10((gs - 1.0) / (gp - 1.0)) / (2.0 * std::log10(nat));
    }
    if (family == IirFamily::Elliptic) {
        const double gs = std::pow(10.0, 0.1 * gstop);
        const double gp = std::pow(10.0, 0.1 * gpass);
        const double arg1 = std::sqrt((gp - 1.0) / (gs - 1.0));
        const double arg0 = 1.0 / nat;
        return ellipk(arg0 * arg0) * ellipk(1.0 - arg1 * arg1) / (ellipk(1.0 - arg0 * arg0) * ellipk(arg1 * arg1));
    }
    const double gs = std::pow(10.0, 0.1 * std::abs(gstop));
    const double gp = std::pow(10.0, 0.1 * std::abs(gpass));
    return std::acosh(std::sqrt((gs - 1.0) / (gp - 1.0))) / std::acosh(nat);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::filter_band_name(FilterBand band)
{
    switch (band) {
        case FilterBand::LowPass:
            return "lowpass";
        case FilterBand::HighPass:
            return "highpass";
        case FilterBand::BandPass:
            return "bandpass";
        case FilterBand::BandStop:
            return "bandstop";
    }
    return "lowpass";
}

//=============================================================================================================

std::string_view mne::iir_family_name(IirFamily family)
{
    switch (family) {
        case IirFamily::Butterworth:
            return "butter";
        case IirFamily::ChebyshevI:
            return "cheby1";
        case IirFamily::ChebyshevII:
            return "cheby2";
        case IirFamily::Elliptic:
            return "ellip";
        case IirFamily::Bessel:
            return "bessel";
    }
    return "butter";
}

//=============================================================================================================

Expected<ZeroPoleGain> mne::iir_prototype(IirFamily family, int order, double rp, double rs)
{
    if (order < 1) {
        return fail(ErrorCode::InvalidArgument, "the order must be at least 1, got {}", order);
    }
    const bool needsRp = family == IirFamily::ChebyshevI || family == IirFamily::Elliptic;
    const bool needsRs = family == IirFamily::ChebyshevII || family == IirFamily::Elliptic;
    if (needsRp && !(rp > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "the pass-band ripple must be above 0 dB, got {} dB", rp);
    }
    if (needsRs && !(rs > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "the stop-band attenuation must be above 0 dB, got {} dB", rs);
    }
    switch (family) {
        case IirFamily::Butterworth:
            return buttap(order);
        case IirFamily::ChebyshevI:
            return cheb1ap(order, rp);
        case IirFamily::ChebyshevII:
            return cheb2ap(order, rs);
        case IirFamily::Elliptic:
            return ellipap(order, rp, rs);
        case IirFamily::Bessel:
            if (order > 25) {
                return fail(ErrorCode::InvalidArgument, "Bessel filters of order above 25 are not supported, got {}", order);
            }
            return besselap(order);
    }
    return buttap(order);
}

//=============================================================================================================

Expected<ZeroPoleGain> mne::iirfilter_zpk(int order, const std::vector<double>& wn, FilterBand band, IirFamily family, double rp, double rs)
{
    // Adapted from scipy.signal.iirfilter, lp2lp_zpk, lp2hp_zpk, lp2bp_zpk, lp2bs_zpk and bilinear_zpk (BSD-3-Clause)
    const bool twoEdges = band == FilterBand::BandPass || band == FilterBand::BandStop;
    if (wn.size() != (twoEdges ? 2U : 1U)) {
        return fail(ErrorCode::InvalidArgument, "a {} needs {} edge(s)", filter_band_name(band), twoEdges ? 2 : 1);
    }
    for (const double w : wn) {
        if (!(w > 0.0 && w < 1.0)) {
            return fail(ErrorCode::InvalidArgument, "digital filter critical frequencies must be within (0, Nyquist), got {} of Nyquist", w);
        }
    }
    if (twoEdges && !(wn[0] < wn[1])) {
        return fail(ErrorCode::InvalidArgument, "the lower edge must be below the upper edge");
    }
    Expected<ZeroPoleGain> prototype = iir_prototype(family, order, rp, rs);
    if (!prototype) {
        return prototype;
    }
    Roots z = prototype->zeros;
    Roots p = prototype->poles;
    double k = prototype->gain;
    constexpr double fs = 2.0;
    std::vector<double> warped;
    warped.reserve(wn.size());
    for (const double w : wn) {
        warped.push_back(2.0 * fs * std::tan(kPi * w / fs));
    }
    const std::size_t degree = p.size() - z.size();
    switch (band) {
        case FilterBand::LowPass: {
            const double wo = warped[0];
            for (Complex& v : z) {
                v *= wo;
            }
            for (Complex& v : p) {
                v *= wo;
            }
            k *= std::pow(wo, static_cast<double>(degree));
            break;
        }
        case FilterBand::HighPass: {
            const double wo = warped[0];
            const double gainChange = (product_negated(z) / product_negated(p)).real();
            for (Complex& v : z) {
                v = wo / v;
            }
            for (Complex& v : p) {
                v = wo / v;
            }
            z.insert(z.end(), degree, Complex(0.0, 0.0));
            k *= gainChange;
            break;
        }
        case FilterBand::BandPass:
        case FilterBand::BandStop: {
            const double bw = warped[1] - warped[0];
            const double wo = std::sqrt(warped[0] * warped[1]);
            const bool pass = band == FilterBand::BandPass;
            const double gainChange = pass ? std::pow(bw, static_cast<double>(degree)) : (product_negated(z) / product_negated(p)).real();
            const auto shift = [&](const Roots& in) {
                Roots scaled;
                for (const Complex& v : in) {
                    scaled.push_back(pass ? v * bw / 2.0 : (bw / 2.0) / v);
                }
                Roots out;
                for (const Complex& v : scaled) {
                    out.push_back(v + std::sqrt(v * v - wo * wo));
                }
                for (const Complex& v : scaled) {
                    out.push_back(v - std::sqrt(v * v - wo * wo));
                }
                return out;
            };
            z = shift(z);
            p = shift(p);
            if (pass) {
                z.insert(z.end(), degree, Complex(0.0, 0.0));
            } else {
                z.insert(z.end(), degree, Complex(0.0, wo));
                z.insert(z.end(), degree, Complex(0.0, -wo));
            }
            k *= gainChange;
            break;
        }
    }
    // The bilinear transform; the zeros at infinity go to Nyquist
    constexpr double fs2 = 2.0 * fs;
    const std::size_t relative = p.size() - z.size();
    const double gainChange = (product_shifted(fs2, z) / product_shifted(fs2, p)).real();
    ZeroPoleGain digital;
    for (const Complex& v : z) {
        digital.zeros.push_back((fs2 + v) / (fs2 - v));
    }
    digital.zeros.insert(digital.zeros.end(), relative, Complex(-1.0, 0.0));
    for (const Complex& v : p) {
        digital.poles.push_back((fs2 + v) / (fs2 - v));
    }
    digital.gain = k * gainChange;
    return digital;
}

//=============================================================================================================

std::vector<IIRBiquad> mne::zpk_to_sos(const ZeroPoleGain& zpk)
{
    // Adapted from scipy.signal.zpk2sos (BSD-3-Clause), pairing "nearest", digital
    if (zpk.zeros.empty() && zpk.poles.empty()) {
        IIRBiquad s;
        s.b0 = zpk.gain;
        return {s};
    }
    Roots p = zpk.poles;
    Roots z = zpk.zeros;
    while (p.size() < z.size()) {
        p.emplace_back(0.0, 0.0);
    }
    while (z.size() < p.size()) {
        z.emplace_back(0.0, 0.0);
    }
    const std::size_t sections = (std::max(p.size(), z.size()) + 1) / 2;
    if (p.size() % 2 == 1) {
        p.emplace_back(0.0, 0.0);
        z.emplace_back(0.0, 0.0);
    }
    const auto conjugateHalves = [](const Roots& values) {
        auto [pairs, reals] = cplxreal(values);
        Roots out = pairs;
        for (const double r : reals) {
            out.emplace_back(r, 0.0);
        }
        return out;
    };
    z = conjugateHalves(z);
    p = conjugateHalves(p);
    std::vector<IIRBiquad> sos(sections);
    const auto all = [](const Roots& values) {
        std::vector<std::size_t> idx(values.size());
        std::iota(idx.begin(), idx.end(), std::size_t{0});
        return idx;
    };
    const auto countReal = [](const Roots& values) {
        return std::ranges::count_if(values, is_real);
    };
    for (std::size_t si = sections; si-- > 0;) {
        const std::size_t p1Index = worst(p, all(p));
        const Complex p1 = p[p1Index];
        p.erase(p.begin() + static_cast<std::ptrdiff_t>(p1Index));
        if (is_real(p1) && countReal(p) == 0) {
            // The last remaining real pole
            const std::size_t z1Index = nearest(z, p1, 1);
            const Complex z1 = z[z1Index];
            z.erase(z.begin() + static_cast<std::ptrdiff_t>(z1Index));
            sos[si] = single_section({z1, Complex(0.0, 0.0)}, {p1, Complex(0.0, 0.0)});
        } else if (p.size() + 1 == z.size() && !is_real(p1) && countReal(p) == 1 && countReal(z) == 1) {
            // One real pole and one real zero left: pair with a complex zero
            const std::size_t z1Index = nearest(z, p1, 2);
            const Complex z1 = z[z1Index];
            z.erase(z.begin() + static_cast<std::ptrdiff_t>(z1Index));
            sos[si] = single_section({z1, std::conj(z1)}, {p1, std::conj(p1)});
        } else {
            Complex p2 = std::conj(p1);
            if (is_real(p1)) {
                std::vector<std::size_t> realIndex;
                for (std::size_t i = 0; i < p.size(); ++i) {
                    if (is_real(p[i])) {
                        realIndex.push_back(i);
                    }
                }
                const std::size_t p2Index = worst(p, realIndex);
                p2 = p[p2Index];
                p.erase(p.begin() + static_cast<std::ptrdiff_t>(p2Index));
            }
            if (!z.empty()) {
                const std::size_t z1Index = nearest(z, p1, 0);
                const Complex z1 = z[z1Index];
                z.erase(z.begin() + static_cast<std::ptrdiff_t>(z1Index));
                if (!is_real(z1)) {
                    sos[si] = single_section({z1, std::conj(z1)}, {p1, p2});
                } else if (!z.empty()) {
                    const std::size_t z2Index = nearest(z, p1, 1);
                    const Complex z2 = z[z2Index];
                    z.erase(z.begin() + static_cast<std::ptrdiff_t>(z2Index));
                    sos[si] = single_section({z1, z2}, {p1, p2});
                } else {
                    sos[si] = single_section({z1}, {p1, p2});
                }
            } else {
                sos[si] = single_section({}, {p1, p2});
            }
        }
    }
    sos.front().b0 *= zpk.gain;
    sos.front().b1 *= zpk.gain;
    sos.front().b2 *= zpk.gain;
    return sos;
}

//=============================================================================================================

Expected<IirOrder> mne::iir_order(IirFamily family, const std::vector<double>& wp, const std::vector<double>& ws, double gpass, double gstop)
{
    // Adapted from scipy.signal buttord, cheb1ord, cheb2ord, ellipord and _find_nat_freq (BSD-3-Clause), digital
    if (family == IirFamily::Bessel) {
        return fail(ErrorCode::InvalidArgument, "Bessel filters have no order selection; give the order");
    }
    if (gpass <= 0.0 || gstop <= 0.0 || gpass > gstop) {
        return fail(ErrorCode::InvalidArgument, "need 0 < gpass <= gstop, got gpass {} dB and gstop {} dB", gpass, gstop);
    }
    if (wp.size() != ws.size() || wp.empty() || wp.size() > 2) {
        return fail(ErrorCode::InvalidArgument, "need one or two pass-band edges and as many stop-band edges");
    }
    for (std::size_t i = 0; i < wp.size(); ++i) {
        if (!(wp[i] > 0.0 && wp[i] < 1.0 && ws[i] > 0.0 && ws[i] < 1.0)) {
            return fail(ErrorCode::InvalidArgument, "the pass- and stop-band edges must be within (0, Nyquist)");
        }
    }
    if (wp.size() == 2 && !((ws[0] < wp[0] && wp[1] < ws[1]) || (wp[0] < ws[0] && ws[1] < wp[1]))) {
        return fail(ErrorCode::InvalidArgument, "the pass band must lie strictly inside the stop band or vice versa");
    }
    int type = 2 * (static_cast<int>(wp.size()) - 1) + 1;
    if (wp[0] >= ws[0]) {
        ++type;
    }
    std::vector<double> passb;
    std::vector<double> stopb;
    for (std::size_t i = 0; i < wp.size(); ++i) {
        passb.push_back(std::tan(kPi * wp[i] / 2.0));
        stopb.push_back(std::tan(kPi * ws[i] / 2.0));
    }
    double nat = 0.0;
    switch (type) {
        case 1:
            nat = stopb[0] / passb[0];
            break;
        case 2:
            nat = passb[0] / stopb[0];
            break;
        case 3: {
            const IirFamily kind = family == IirFamily::ChebyshevII ? IirFamily::ChebyshevI : family;
            const double wp0 = fminbound([&](double w) { return band_stop_obj(w, 0, passb, stopb, gpass, gstop, kind); }, passb[0], stopb[0] - 1e-12);
            const double wp1 = fminbound([&](double w) { return band_stop_obj(w, 1, passb, stopb, gpass, gstop, kind); }, stopb[1] + 1e-12, passb[1]);
            passb = {wp0, wp1};
            nat = std::numeric_limits<double>::infinity();
            for (const double s : stopb) {
                nat = std::min(nat, std::abs((s * (passb[0] - passb[1])) / (s * s - passb[0] * passb[1])));
            }
            break;
        }
        default:
            nat = std::numeric_limits<double>::infinity();
            for (const double s : stopb) {
                nat = std::min(nat, std::abs((s * s - passb[0] * passb[1]) / (s * (passb[0] - passb[1]))));
            }
            break;
    }
    IirOrder out;
    out.band = type == 1 ? FilterBand::LowPass : type == 2 ? FilterBand::HighPass
        : type == 3                                        ? FilterBand::BandStop
                                                           : FilterBand::BandPass;
    const double gs = std::pow(10.0, 0.1 * std::abs(gstop));
    const double gp = std::pow(10.0, 0.1 * std::abs(gpass));
    std::vector<double> wnAnalog;
    switch (family) {
        case IirFamily::Butterworth: {
            out.order = static_cast<int>(std::ceil(std::log10((gs - 1.0) / (gp - 1.0)) / (2.0 * std::log10(nat))));
            const double w0 = out.order > 0 ? std::pow(gp - 1.0, -1.0 / (2.0 * out.order)) : 1.0;
            if (type == 1) {
                wnAnalog = {w0 * passb[0]};
            } else if (type == 2) {
                wnAnalog = {passb[0] / w0};
            } else if (type == 3) {
                const double discr = std::sqrt((passb[1] - passb[0]) * (passb[1] - passb[0]) + 4.0 * w0 * w0 * passb[0] * passb[1]);
                wnAnalog = {std::abs(((passb[1] - passb[0]) + discr) / (2.0 * w0)), std::abs(((passb[1] - passb[0]) - discr) / (2.0 * w0))};
                std::ranges::sort(wnAnalog);
            } else {
                for (const double s : {-w0, w0}) {
                    wnAnalog.push_back(std::abs(-s * (passb[1] - passb[0]) / 2.0 + std::sqrt(s * s / 4.0 * (passb[1] - passb[0]) * (passb[1] - passb[0]) + passb[0] * passb[1])));
                }
                std::ranges::sort(wnAnalog);
            }
            break;
        }
        case IirFamily::ChebyshevI:
            out.order = static_cast<int>(std::ceil(std::acosh(std::sqrt((gs - 1.0) / (gp - 1.0))) / std::acosh(nat)));
            wnAnalog = passb;
            break;
        case IirFamily::ChebyshevII: {
            const double v = std::acosh(std::sqrt((gs - 1.0) / (gp - 1.0)));
            out.order = static_cast<int>(std::ceil(v / std::acosh(nat)));
            const double newFreq = 1.0 / std::cosh(1.0 / out.order * v);
            if (type == 1) {
                wnAnalog = {passb[0] / newFreq};
            } else if (type == 2) {
                wnAnalog = {passb[0] * newFreq};
            } else if (type == 3) {
                const double nat0 = newFreq / 2.0 * (passb[0] - passb[1]) + std::sqrt(newFreq * newFreq * (passb[1] - passb[0]) * (passb[1] - passb[0]) / 4.0 + passb[1] * passb[0]);
                wnAnalog = {nat0, passb[1] * passb[0] / nat0};
            } else {
                const double nat0 = 1.0 / (2.0 * newFreq) * (passb[0] - passb[1]) +
                    std::sqrt((passb[1] - passb[0]) * (passb[1] - passb[0]) / (4.0 * newFreq * newFreq) + passb[1] * passb[0]);
                wnAnalog = {nat0, passb[0] * passb[1] / nat0};
            }
            break;
        }
        case IirFamily::Elliptic: {
            const double arg1Sq = pow10m1(0.1 * gpass) / pow10m1(0.1 * gstop);
            const double arg0 = 1.0 / nat;
            const double d00 = ellipk(arg0 * arg0);
            const double d01 = ellipkm1(arg0 * arg0);
            const double d10 = ellipk(arg1Sq);
            const double d11 = ellipkm1(arg1Sq);
            out.order = static_cast<int>(std::ceil(d00 * d11 / (d01 * d10)));
            wnAnalog = passb;
            break;
        }
        case IirFamily::Bessel:
            break;
    }
    for (const double w : wnAnalog) {
        out.wn.push_back(std::atan(w) * 2.0 / kPi);
    }
    if (out.order < 1) {
        return fail(ErrorCode::InvalidArgument, "the specification needs no filter (order {})", out.order);
    }
    return out;
}

//=============================================================================================================

IIRBiquad mne::iirnotch(double frequency, double quality, double sfreq)
{
    // Adapted from scipy.signal.iirnotch / _design_notch_peak_filter (BSD-3-Clause)
    double w0 = 2.0 * frequency / sfreq;
    double bw = w0 / quality;
    bw *= kPi;
    w0 *= kPi;
    const double beta = std::tan(bw / 2.0);
    const double gain = 1.0 / (1.0 + beta);
    IIRBiquad s;
    s.b0 = gain;
    s.b1 = gain * -2.0 * std::cos(w0);
    s.b2 = gain;
    s.a1 = -2.0 * gain * std::cos(w0);
    s.a2 = 2.0 * gain - 1.0;
    return s;
}

//=============================================================================================================

std::complex<double> mne::sos_response(const std::vector<IIRBiquad>& sos, double frequency, double sfreq)
{
    const double w = 2.0 * kPi * frequency / sfreq;
    const Complex zi = std::exp(Complex(0.0, -w));
    const Complex zi2 = zi * zi;
    Complex h(1.0, 0.0);
    for (const IIRBiquad& s : sos) {
        h *= (s.b0 + s.b1 * zi + s.b2 * zi2) / (1.0 + s.a1 * zi + s.a2 * zi2);
    }
    return h;
}

//=============================================================================================================

double mne::sos_group_delay(const std::vector<IIRBiquad>& sos, double frequency, double sfreq)
{
    // tau of a polynomial c_0 + c_1 z^-1 + c_2 z^-2 on the unit circle: Re(sum k c_k z^-k / sum c_k z^-k)
    const double w = 2.0 * kPi * frequency / sfreq;
    const Complex zi = std::exp(Complex(0.0, -w));
    const Complex zi2 = zi * zi;
    const auto delay = [&](double c0, double c1, double c2) {
        const Complex den = c0 + c1 * zi + c2 * zi2;
        return std::abs(den) > 0.0 ? ((c1 * zi + 2.0 * c2 * zi2) / den).real() : 0.0;
    };
    double total = 0.0;
    for (const IIRBiquad& s : sos) {
        total += delay(s.b0, s.b1, s.b2) - delay(1.0, s.a1, s.a2);
    }
    return total;
}

//=============================================================================================================

std::vector<std::complex<double>> mne::sos_poles(const std::vector<IIRBiquad>& sos)
{
    Roots poles;
    for (const IIRBiquad& s : sos) {
        if (s.a2 == 0.0) {
            if (s.a1 != 0.0) {
                poles.emplace_back(-s.a1, 0.0);
            }
            continue;
        }
        const Complex root = std::sqrt(Complex(s.a1 * s.a1 - 4.0 * s.a2, 0.0));
        poles.push_back((-s.a1 + root) / 2.0);
        poles.push_back((-s.a1 - root) / 2.0);
    }
    return poles;
}
