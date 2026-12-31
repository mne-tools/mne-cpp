//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_design.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Windows, firwin, firwin2, MNE-Python's firwin design, Parks-McClellan and minimum phase.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fir_design.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPi = std::numbers::pi;

/** The modified Bessel function of the first kind and order 0 by its power series (exact to rounding). */
double bessel_i0(double x)
{
    double sum = 1.0;
    double term = 1.0;
    const double quarter = x * x / 4.0;
    for (int k = 1; k < 1000 && term > sum * 1e-18; ++k) {
        term *= quarter / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
    }
    return sum;
}

/** scipy.signal.windows.general_cosine(length, a) with fftbins=False: sum of a[k] cos(k fac), fac = linspace(-pi, pi). */
Vector<double> general_cosine(std::ptrdiff_t length, const std::vector<double>& a)
{
    Vector<double> w(length);
    const double step = length > 1 ? 2.0 * kPi / static_cast<double>(length - 1) : 0.0;
    for (std::ptrdiff_t n = 0; n < length; ++n) {
        const double fac = n == length - 1 && length > 1 ? kPi : -kPi + static_cast<double>(n) * step;
        for (std::size_t k = 0; k < a.size(); ++k) {
            w[n] += a[k] * std::cos(static_cast<double>(k) * fac);
        }
    }
    return w;
}

//=============================================================================================================
// The Remez exchange of scipy/signal/_sigtoolsmodule.cc (scipy 1.18, BSD-3-Clause), after the C translation by
// Egil Kvaleberg of the Fortran program of McClellan, Parks and Rabiner. The arrays start at 1 as in the original.

constexpr double kTwoPi = 2.0 * kPi;

double lagrange_interp(int k, int n, int m, const double* x)
{
    double retval = 1.0;
    const double q = x[k];
    for (int l = 1; l <= m; ++l) {
        for (int j = l; j <= n; j += m) {
            if (j != k) {
                retval *= 2.0 * (q - x[j]);
            }
        }
    }
    return 1.0 / retval;
}

double freq_eval(int k, int n, const double* grid, const double* x, const double* y, const double* ad)
{
    double d = 0.0;
    double p = 0.0;
    const double xf = std::cos(kTwoPi * grid[k]);
    for (int j = 1; j <= n; ++j) {
        const double c = ad[j] / (xf - x[j]);
        d += c;
        p += c * y[j];
    }
    return p / d;
}

/** @return 0 when finished, -1 when the deviation stopped growing (no convergence). */
int remez_exchange(double& dev, const double* des, double* grid, const double* edge, const double* wt, int ngrid, int nbands, int* iext, double* alpha,
                   int nfcns, int itrmax, double* work, int dimsize)
{
    int k = 0;
    int k1 = 0;
    int kkk = 0;
    int kn = 0;
    int knz = 0;
    int klow = 0;
    int kup = 0;
    int nz = 0;
    int nzz = 0;
    int nm1 = 0;
    int cn = 0;
    int j = 0;
    int jchnge = 0;
    int jet = 0;
    int jm1 = 0;
    int jp1 = 0;
    int l = 0;
    int luck = 0;
    int nu = 0;
    int nut = 0;
    int nut1 = 0;
    int niter = 0;
    double ynz = 0.0;
    double comp = 0.0;
    double devl = 0.0;
    double gtemp = 0.0;
    double fsh = 0.0;
    double y1 = 0.0;
    double err = 0.0;
    double dtemp = 0.0;
    double delf = 0.0;
    double dnum = 0.0;
    double dden = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    double ft = 0.0;
    double xe = 0.0;
    double xt = 0.0;

    double* a = work;
    double* p = a + dimsize + 1;
    double* q = p + dimsize + 1;
    double* ad = q + dimsize + 1;
    double* x = ad + dimsize + 1;
    double* y = x + dimsize + 1;
    devl = -1.0;
    nz = nfcns + 1;
    nzz = nfcns + 2;
    niter = 0;

    do {
    L100:
        iext[nzz] = ngrid + 1;
        ++niter;
        if (niter > itrmax) {
            break;
        }
        for (j = 1; j <= nz; ++j) {
            x[j] = std::cos(grid[iext[j]] * kTwoPi);
        }
        jet = (nfcns - 1) / 15 + 1;
        for (j = 1; j <= nz; ++j) {
            ad[j] = lagrange_interp(j, nz, jet, x);
        }
        dnum = 0.0;
        dden = 0.0;
        k = 1;
        for (j = 1; j <= nz; ++j) {
            l = iext[j];
            dnum += ad[j] * des[l];
            dden += static_cast<double>(k) * ad[j] / wt[l];
            k = -k;
        }
        dev = dnum / dden;
        nu = 1;
        if (dev > 0.0) {
            nu = -1;
        }
        dev = -static_cast<double>(nu) * dev;
        k = nu;
        for (j = 1; j <= nz; ++j) {
            l = iext[j];
            y[j] = des[l] + static_cast<double>(k) * dev / wt[l];
            k = -k;
        }
        if (dev <= devl) {
            return -1;
        }
        devl = dev;
        jchnge = 0;
        k1 = iext[1];
        knz = iext[nz];
        klow = 0;
        nut = -nu;
        j = 1;

        // Search for the extremal frequencies of the best approximation
    L200:
        if (j == nzz) {
            ynz = comp;
        }
        if (j >= nzz) {
            goto L300;
        }
        kup = iext[j + 1];
        l = iext[j] + 1;
        nut = -nut;
        if (j == 2) {
            y1 = comp;
        }
        comp = dev;
        if (l >= kup) {
            goto L220;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L220;
        }
        comp = static_cast<double>(nut) * err;
    L210:
        if (++l >= kup) {
            goto L215;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L215;
        }
        comp = static_cast<double>(nut) * err;
        goto L210;
    L215:
        iext[j++] = l - 1;
        klow = l - 1;
        ++jchnge;
        goto L200;
    L220:
        --l;
    L225:
        if (--l <= klow) {
            goto L250;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) > 0.0) {
            goto L230;
        }
        if (jchnge <= 0) {
            goto L225;
        }
        goto L260;
    L230:
        comp = static_cast<double>(nut) * err;
    L235:
        if (--l <= klow) {
            goto L240;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L240;
        }
        comp = static_cast<double>(nut) * err;
        goto L235;
    L240:
        klow = iext[j];
        iext[j] = l + 1;
        ++j;
        ++jchnge;
        goto L200;
    L250:
        l = iext[j] + 1;
        if (jchnge > 0) {
            goto L215;
        }
    L255:
        if (++l >= kup) {
            goto L260;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L255;
        }
        comp = static_cast<double>(nut) * err;
        goto L210;
    L260:
        klow = iext[j++];
        goto L200;
    L300:
        if (j > nzz) {
            goto L320;
        }
        if (k1 > iext[1]) {
            k1 = iext[1];
        }
        if (knz < iext[nz]) {
            knz = iext[nz];
        }
        nut1 = nut;
        nut = -nu;
        l = 0;
        kup = k1;
        comp = ynz * (1.00001);
        luck = 1;
    L310:
        if (++l >= kup) {
            goto L315;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L310;
        }
        comp = static_cast<double>(nut) * err;
        j = nzz;
        goto L210;
    L315:
        luck = 6;
        goto L325;
    L320:
        if (luck > 9) {
            goto L350;
        }
        if (comp > y1) {
            y1 = comp;
        }
        k1 = iext[nzz];
    L325:
        l = ngrid + 1;
        klow = knz;
        nut = -nut1;
        comp = y1 * (1.00001);
    L330:
        if (--l <= klow) {
            goto L340;
        }
        err = (freq_eval(l, nz, grid, x, y, ad) - des[l]) * wt[l];
        if ((static_cast<double>(nut) * err - comp) <= 0.0) {
            goto L330;
        }
        j = nzz;
        comp = static_cast<double>(nut) * err;
        luck = luck + 10;
        goto L235;
    L340:
        if (luck == 6) {
            goto L370;
        }
        for (j = 1; j <= nfcns; ++j) {
            iext[nzz - j] = iext[nz - j];
        }
        iext[1] = k1;
        goto L100;
    L350:
        kn = iext[nzz];
        for (j = 1; j <= nfcns; ++j) {
            iext[j] = iext[j + 1];
        }
        iext[nz] = kn;
        goto L100;
    L370:;
    } while (jchnge > 0);

    // The coefficients of the best approximation by the inverse discrete Fourier transform
    nm1 = nfcns - 1;
    fsh = 1.0e-06;
    gtemp = grid[1];
    x[nzz] = -2.0;
    cn = 2 * nfcns - 1;
    delf = 1.0 / cn;
    l = 1;
    kkk = 0;
    if (edge[1] == 0.0 && edge[2 * nbands] == 0.5) {
        kkk = 1;
    }
    if (nfcns <= 3) {
        kkk = 1;
    }
    if (kkk != 1) {
        dtemp = std::cos(kTwoPi * grid[1]);
        dnum = std::cos(kTwoPi * grid[ngrid]);
        aa = 2.0 / (dtemp - dnum);
        bb = -(dtemp + dnum) / (dtemp - dnum);
    }
    for (j = 1; j <= nfcns; ++j) {
        ft = (j - 1) * delf;
        xt = std::cos(kTwoPi * ft);
        if (kkk != 1) {
            xt = (xt - bb) / aa;
            ft = std::acos(xt) / kTwoPi;
        }
    L410:
        xe = x[l];
        if (xt > xe) {
            goto L420;
        }
        if ((xe - xt) < fsh) {
            goto L415;
        }
        ++l;
        goto L410;
    L415:
        a[j] = y[l];
        goto L425;
    L420:
        if ((xt - xe) < fsh) {
            goto L415;
        }
        grid[1] = ft;
        a[j] = freq_eval(1, nz, grid, x, y, ad);
    L425:
        if (l > 1) {
            l = l - 1;
        }
    }
    grid[1] = gtemp;
    dden = kTwoPi / cn;
    for (j = 1; j <= nfcns; ++j) {
        dtemp = 0.0;
        dnum = (j - 1) * dden;
        if (nm1 >= 1) {
            for (k = 1; k <= nm1; ++k) {
                dtemp += a[k + 1] * std::cos(dnum * k);
            }
        }
        alpha[j] = 2.0 * dtemp + a[1];
    }
    for (j = 2; j <= nfcns; ++j) {
        alpha[j] *= 2.0 / cn;
    }
    alpha[1] /= cn;
    if (kkk != 1) {
        p[1] = 2.0 * alpha[nfcns] * bb + alpha[nm1];
        p[2] = 2.0 * aa * alpha[nfcns];
        q[1] = alpha[nfcns - 2] - alpha[nfcns];
        for (j = 2; j <= nm1; ++j) {
            if (j >= nm1) {
                aa *= 0.5;
                bb *= 0.5;
            }
            p[j + 1] = 0.0;
            for (k = 1; k <= j; ++k) {
                a[k] = p[k];
                p[k] = 2.0 * bb * a[k];
            }
            p[2] += a[1] * 2.0 * aa;
            jm1 = j - 1;
            for (k = 1; k <= jm1; ++k) {
                p[k] += q[k] + aa * a[k + 1];
            }
            jp1 = j + 1;
            for (k = 3; k <= jp1; ++k) {
                p[k] += aa * a[k - 1];
            }
            if (j != nm1) {
                for (k = 1; k <= j; ++k) {
                    q[k] = -a[k];
                }
                q[1] += alpha[nfcns - 1 - j];
            }
        }
        for (j = 1; j <= nfcns; ++j) {
            alpha[j] = p[j];
        }
    }
    if (nfcns <= 3) {
        alpha[nfcns + 1] = alpha[nfcns + 2] = 0.0;
    }
    return 0;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::filter_window_name(FilterWindow window)
{
    switch (window) {
        case FilterWindow::Hamming:
            return "hamming";
        case FilterWindow::Hann:
            return "hann";
        case FilterWindow::Blackman:
            return "blackman";
        case FilterWindow::Kaiser:
            break;
    }
    return "kaiser";
}

//=============================================================================================================

Vector<double> mne::fir_window(FilterWindow window, std::ptrdiff_t length, double beta)
{
    if (length <= 0) {
        return {};
    }
    if (length == 1) {
        Vector<double> single(1);
        single[0] = 1.0;
        return single;
    }
    switch (window) {
        case FilterWindow::Hamming:
            return general_cosine(length, {0.54, 0.46});
        case FilterWindow::Hann:
            return general_cosine(length, {0.5, 0.5});
        case FilterWindow::Blackman:
            return general_cosine(length, {0.42, 0.50, 0.08});
        case FilterWindow::Kaiser:
            break;
    }
    Vector<double> w(length);
    const double alpha = static_cast<double>(length - 1) / 2.0;
    const double norm = bessel_i0(beta);
    for (std::ptrdiff_t n = 0; n < length; ++n) {
        const double r = (static_cast<double>(n) - alpha) / alpha;
        w[n] = bessel_i0(beta * std::sqrt(std::max(1.0 - r * r, 0.0))) / norm;
    }
    return w;
}

//=============================================================================================================

double mne::kaiser_beta(double attenuation)
{
    // Adapted from scipy.signal.kaiser_beta (BSD-3-Clause)
    if (attenuation > 50.0) {
        return 0.1102 * (attenuation - 8.7);
    }
    if (attenuation > 21.0) {
        return 0.5842 * std::pow(attenuation - 21.0, 0.4) + 0.07886 * (attenuation - 21.0);
    }
    return 0.0;
}

//=============================================================================================================

double mne::kaiser_attenuation(double beta)
{
    if (beta <= 0.0) {
        return 21.0;
    }
    if (beta > kaiser_beta(50.0)) {
        return beta / 0.1102 + 8.7;
    }
    // kaiser_beta increases from 0 at 21 dB to kaiser_beta(50) at 50 dB: bisection
    double low = 21.0;
    double high = 50.0;
    for (int i = 0; i < 200 && high - low > 1e-13; ++i) {
        const double mid = 0.5 * (low + high);
        (kaiser_beta(mid) < beta ? low : high) = mid;
    }
    return 0.5 * (low + high);
}

//=============================================================================================================

double mne::window_length_factor(FilterWindow window, double beta)
{
    switch (window) {
        case FilterWindow::Hamming:
            return 3.3;
        case FilterWindow::Hann:
            return 3.1;
        case FilterWindow::Blackman:
            return 5.0;
        case FilterWindow::Kaiser:
            break;
    }
    return (kaiser_attenuation(beta) - 7.95) / 14.36;
}

//=============================================================================================================

double mne::window_attenuation(FilterWindow window, double beta)
{
    switch (window) {
        case FilterWindow::Hamming:
            return 53.0;
        case FilterWindow::Hann:
            return 44.0;
        case FilterWindow::Blackman:
            return 74.0;
        case FilterWindow::Kaiser:
            break;
    }
    return kaiser_attenuation(beta);
}

//=============================================================================================================

Vector<double> mne::firwin(std::ptrdiff_t taps, double cutoff, FilterWindow window, double beta)
{
    // Adapted from scipy.signal.firwin (BSD-3-Clause), pass_zero=True, scale=True.
    // Reuse the window's storage for the impulse response.
    if (taps <= 0) {
        return {};
    }
    const double alpha = 0.5 * static_cast<double>(taps - 1);
    auto h = fir_window(window, taps, beta);
    double dc = 0.0;
    for (std::size_t n = 0; n < h.size(); ++n) {
        const double x = cutoff * (static_cast<double>(n) - alpha);
        h[n] *= cutoff * (x == 0.0 ? 1.0 : std::sin(kPi * x) / (kPi * x));
        dc += h[n];
    }
    for (double& value : h.view()) {
        value /= dc;
    }
    return h;
}

//=============================================================================================================

Expected<Vector<double>> mne::firwin_steps(std::ptrdiff_t taps, const std::vector<double>& freq, const std::vector<double>& gain, FilterWindow window, double beta)
{
    // Adapted from mne.filter._firwin_design (MNE-Python, BSD-3-Clause)
    if (taps % 2 != 1) {
        return fail(ErrorCode::InvalidArgument, "the firwin design needs an odd number of taps, got {}", taps);
    }
    if (freq.size() < 2 || freq.size() != gain.size() || freq.front() != 0.0) {
        return fail(ErrorCode::InvalidArgument, "the gain points must start at 0 Hz");
    }
    const double factor = window_length_factor(window, beta);
    Vector<double> h(taps);
    if (gain.back() == 1.0) {
        h[taps / 2] = 1.0;
    }
    double previousFreq = freq.back();
    double previousGain = gain.back();
    for (std::size_t i = freq.size() - 1; i-- > 0;) {
        if (gain[i] != previousGain) {
            const double transition = (previousFreq - freq[i]) / 2.0;
            if (!(transition > 0) || !std::isfinite(transition)) {
                return fail(ErrorCode::InvalidArgument, "the transition bandwidth must be positive and finite");
            }
            const double required = std::nearbyint(factor / transition);
            if (!(required >= 0 && required < static_cast<double>(std::numeric_limits<std::ptrdiff_t>::max()))) {
                return fail(ErrorCode::InvalidArgument, "the transition bandwidth requires an unrepresentable filter length");
            }
            auto stepTaps = static_cast<std::ptrdiff_t>(required);
            stepTaps += 1 - stepTaps % 2;
            if (stepTaps > taps) {
                return fail(ErrorCode::InvalidArgument,
                            "the filter length {} is too short for a transition band of {:.4g} (relative to Nyquist), which requires {} taps", taps,
                            2.0 * transition, stepTaps);
            }
            const auto step = firwin(stepTaps, (previousFreq + freq[i]) / 2.0, window, beta);
            const auto offset = (h.size() - step.size()) / 2;
            const double sign = gain[i] == 0.0 ? -1.0 : 1.0;
            for (std::size_t n = 0; n < step.size(); ++n) {
                h[offset + n] += sign * step[n];
            }
        }
        previousGain = gain[i];
        previousFreq = freq[i];
    }
    return h;
}

//=============================================================================================================

Expected<Vector<double>> mne::firwin2(std::ptrdiff_t taps, const std::vector<double>& freq, const std::vector<double>& gain, FilterWindow window, double beta)
{
    // Adapted from scipy.signal.firwin2 (BSD-3-Clause) for fs = 2 and a symmetric response
    if (taps < 1 || freq.size() < 2 || freq.size() != gain.size() || freq.front() != 0.0 || freq.back() != 1.0) {
        return fail(ErrorCode::InvalidArgument, "firwin2 needs frequencies from 0 to Nyquist");
    }
    if (taps % 2 == 0 && gain.back() != 0.0) {
        return fail(ErrorCode::InvalidArgument, "an even length (type II filter) needs zero gain at Nyquist");
    }
    std::vector<double> f = freq;
    const double eps = std::numeric_limits<double>::epsilon();
    for (std::size_t k = 0; k + 1 < f.size(); ++k) {
        if (f[k] == f[k + 1]) {
            f[k] -= eps;
            f[k + 1] += eps;
        }
    }
    const auto intervals = std::bit_ceil(static_cast<std::size_t>(taps));
    if (intervals > std::numeric_limits<int>::max() / 2) {
        return fail(ErrorCode::InvalidArgument, "firwin2 needs a shorter filter for the inverse FFT");
    }
    std::vector<std::complex<double>> fx(intervals + 1);
    std::size_t k = 0;
    for (std::size_t i = 0; i <= intervals; ++i) {
        const double x = static_cast<double>(i) / static_cast<double>(intervals);
        while (k + 2 < f.size() && x >= f[k + 1]) {
            ++k;
        }
        // numpy.interp: slope (x - xp) + fp
        const double slope = (gain[k + 1] - gain[k]) / (f[k + 1] - f[k]);
        const double g = x >= f[k + 1] ? gain[k + 1] : slope * (x - f[k]) + gain[k];
        const double phase = -static_cast<double>(taps - 1) / 2.0 * kPi * x;
        fx[i] = g * std::complex<double>(std::cos(phase), std::sin(phase));
    }
    Eigen::FFT<double> fft;
    fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
    std::vector<double> full(2 * intervals);
    fft.inv(full.data(), fx.data(), static_cast<std::ptrdiff_t>(full.size()));
    auto h = fir_window(window, taps, beta);
    for (std::size_t i = 0; i < h.size(); ++i) {
        h[i] *= full[i];
    }
    return h;
}

//=============================================================================================================

Expected<Vector<double>> mne::remez(int taps, const std::vector<double>& bands, const std::vector<double>& desired, const std::vector<double>& weight, double fs,
                                    int maxiter, int grid_density)
{
    // Adapted from scipy.signal.remez and pre_remez of scipy/signal/_sigtoolsmodule.cc (BSD-3-Clause), type
    // "bandpass" (jtype 1): no differentiator or Hilbert transformer
    if (taps < 2) {
        return fail(ErrorCode::InvalidArgument, "remez needs at least 2 taps");
    }
    const int numbands = static_cast<int>(desired.size());
    if (numbands < 1 || bands.size() != 2 * desired.size() || weight.size() != desired.size()) {
        return fail(ErrorCode::InvalidArgument, "remez needs two band edges and one weight per band");
    }
    std::vector<double> edge(bands.size() + 1, 0.0);
    double previous = 0.0;
    for (std::size_t i = 0; i < bands.size(); ++i) {
        if (bands[i] < previous) {
            return fail(ErrorCode::InvalidArgument, "the band edges must increase from 0");
        }
        if (bands[i] * 2.0 > fs) {
            return fail(ErrorCode::InvalidArgument, "the band edges must not exceed half the sampling frequency");
        }
        previous = bands[i];
        edge[i + 1] = bands[i] / fs;
    }
    std::vector<double> fx(desired.size() + 1, 0.0);
    std::vector<double> wtx(weight.size() + 1, 0.0);
    std::copy(desired.begin(), desired.end(), fx.begin() + 1);
    std::copy(weight.begin(), weight.end(), wtx.begin() + 1);

    const int lgrid = grid_density;
    const int dimsize = static_cast<int>(std::ceil(taps / 2.0 + 2));
    if (grid_density < 1 || grid_density > std::numeric_limits<int>::max() / dimsize) {
        return fail(ErrorCode::InvalidArgument, "remez needs a positive grid density and a representable grid size");
    }
    const int wrksize = grid_density * dimsize;
    const int nfilt = taps;
    std::vector<double> des(static_cast<std::size_t>(wrksize) + 1, 0.0);
    std::vector<double> grid(static_cast<std::size_t>(wrksize) + 1, 0.0);
    std::vector<double> wt(static_cast<std::size_t>(wrksize) + 1, 0.0);
    std::vector<double> alpha(static_cast<std::size_t>(dimsize) + 1, 0.0);
    std::vector<double> work((static_cast<std::size_t>(dimsize) + 1) * 6, 0.0);
    std::vector<int> iext(static_cast<std::size_t>(dimsize) + 1, 0);
    std::vector<double> h(static_cast<std::size_t>(taps) + 1, 0.0);

    const int nodd = nfilt % 2;
    int nfcns = nfilt / 2;
    if (nodd == 1) {
        nfcns = nfcns + 1;
    }
    // The dense grid of (taps + 1) * grid_density / 2 points with the desired response and the weight on it
    grid[1] = edge[1];
    const double delf = 0.5 / (lgrid * nfcns);
    int j = 1;
    int l = 1;
    int lband = 1;
    for (;;) {
        const double fup = edge[static_cast<std::size_t>(l) + 1];
        double temp = 0.0;
        do {
            temp = grid[static_cast<std::size_t>(j)];
            des[static_cast<std::size_t>(j)] = fx[static_cast<std::size_t>(lband)];
            wt[static_cast<std::size_t>(j)] = wtx[static_cast<std::size_t>(lband)];
            if (++j > wrksize) {
                return fail(ErrorCode::InvalidArgument, "remez: too many grid points");
            }
            grid[static_cast<std::size_t>(j)] = temp + delf;
        } while (grid[static_cast<std::size_t>(j)] <= fup);
        grid[static_cast<std::size_t>(j) - 1] = fup;
        des[static_cast<std::size_t>(j) - 1] = fx[static_cast<std::size_t>(lband)];
        wt[static_cast<std::size_t>(j) - 1] = wtx[static_cast<std::size_t>(lband)];
        ++lband;
        l += 2;
        if (lband > numbands) {
            break;
        }
        grid[static_cast<std::size_t>(j)] = edge[static_cast<std::size_t>(l)];
    }
    int ngrid = j - 1;
    if (nodd == 0 && grid[static_cast<std::size_t>(ngrid)] > (0.5 - delf)) {
        --ngrid;
    }
    if (ngrid < nfcns + 1) {
        return fail(ErrorCode::InvalidArgument,
                    "remez: the band edges are too close together for the dense grid ({} points, at least {} needed); widen the bands or reduce the taps",
                    ngrid, nfcns + 1);
    }
    // An equivalent problem for even lengths (type II)
    if (nodd != 1) {
        for (j = 1; j <= ngrid; ++j) {
            const double change = std::cos(kPi * grid[static_cast<std::size_t>(j)]);
            des[static_cast<std::size_t>(j)] = des[static_cast<std::size_t>(j)] / change;
            wt[static_cast<std::size_t>(j)] = wt[static_cast<std::size_t>(j)] * change;
        }
    }
    const double step = static_cast<double>(ngrid - 1) / static_cast<double>(nfcns);
    for (j = 1; j <= nfcns; ++j) {
        iext[static_cast<std::size_t>(j)] = static_cast<int>((j - 1) * step) + 1;
    }
    iext[static_cast<std::size_t>(nfcns) + 1] = ngrid;
    const int nm1 = nfcns - 1;
    const int nz = nfcns + 1;

    double dev = 0.0;
    if (remez_exchange(dev, des.data(), grid.data(), edge.data(), wt.data(), ngrid, numbands, iext.data(), alpha.data(), nfcns, maxiter, work.data(),
                       dimsize) < 0) {
        return fail(ErrorCode::InvalidArgument, "remez: failure to converge, try a wider transition band");
    }
    // The impulse response
    if (nodd != 0) {
        for (j = 1; j <= nm1; ++j) {
            h[static_cast<std::size_t>(j)] = 0.5 * alpha[static_cast<std::size_t>(nz - j)];
        }
        h[static_cast<std::size_t>(nfcns)] = alpha[1];
    } else {
        h[1] = 0.25 * alpha[static_cast<std::size_t>(nfcns)];
        for (j = 2; j <= nm1; ++j) {
            h[static_cast<std::size_t>(j)] = 0.25 * (alpha[static_cast<std::size_t>(nz - j)] + alpha[static_cast<std::size_t>(nfcns + 2 - j)]);
        }
        h[static_cast<std::size_t>(nfcns)] = 0.5 * alpha[1] + 0.25 * alpha[2];
    }
    for (j = 1; j <= nfcns; ++j) {
        h[static_cast<std::size_t>(nfilt + 1 - j)] = h[static_cast<std::size_t>(j)];
    }
    Vector<double> out(taps);
    std::copy_n(h.begin() + 1, out.size(), out.data_handle());
    return out;
}

//=============================================================================================================

Vector<double> mne::minimum_phase(VectorView<const double> h, bool half, std::ptrdiff_t n_fft)
{
    // Adapted from scipy.signal.minimum_phase (BSD-3-Clause), method "homomorphic".
    const auto taps = h.size();
    if (taps <= 2) {
        Vector<double> copy(taps);
        std::ranges::copy(h, copy.data_handle());
        return copy;
    }
    // The FFT backend takes int lengths. Bound the default 2^ceil(log2(200 * (taps - 1)))
    // before forming the product or allocating the transform buffers.
    constexpr auto maxLength = static_cast<std::size_t>(std::numeric_limits<int>::max());
    if (taps > maxLength || (n_fft <= 0 && taps - 1 > std::bit_floor(maxLength) / 200) || n_fft > std::numeric_limits<int>::max()) {
        throw std::length_error("minimum_phase exceeds the maximum FFT length");
    }
    const auto size = n_fft <= 0 ? std::bit_ceil(200 * (taps - 1)) : std::max(taps, static_cast<std::size_t>(n_fft));
    const auto length = static_cast<std::ptrdiff_t>(size);
    using Complex = std::complex<double>;
    Eigen::FFT<double> fft;
    // Reuse two workspaces throughout the four transforms.
    std::vector<Complex> time(size), spectrum(size);
    std::ranges::copy(h, time.begin());
    fft.fwd(spectrum.data(), time.data(), length);
    double smallest = std::numeric_limits<double>::infinity();
    for (auto& bin : spectrum) {
        const double magnitude = std::abs(bin);
        if (magnitude > 0.0) {
            smallest = std::min(smallest, magnitude);
        }
        bin = magnitude;
    }
    Vector<double> result(half ? (taps + 1) / 2 : taps);
    if (!std::isfinite(smallest)) {
        return result;
    }
    for (auto& bin : spectrum) {
        bin = (half ? 0.5 : 1.0) * std::log(bin.real() + 1e-7 * smallest);
    }
    fft.inv(time.data(), spectrum.data(), length);
    // Fold the real cepstrum onto positive quefrencies. Only even sizes have a Nyquist bin.
    const auto stop = size / 2;
    time[0] = time[0].real();
    for (std::size_t k = 1; k < stop; ++k) {
        time[k] = 2.0 * time[k].real();
    }
    time[stop] = static_cast<double>(1 + size % 2) * time[stop].real();
    std::fill(time.begin() + static_cast<std::ptrdiff_t>(stop + 1), time.end(), Complex{});
    fft.fwd(spectrum.data(), time.data(), length);
    for (auto& bin : spectrum) {
        bin = std::exp(bin);
    }
    fft.inv(time.data(), spectrum.data(), length);
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = time[i].real();
    }
    return result;
}
