//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_connectivity_directed.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests GrangerCausality, PartialDirectedCoherence and DirectedTransferFunction on simulated VAR(1)
 *           processes against their closed forms and against mne-connectivity.
 *
 * Two VAR(1) processes x(t) = A x(t-1) + L z(t), 100 trials of 1000 samples, simulated with the random numbers of
 * numpy.random.RandomState: a bivariate one where channel 0 drives channel 1 with correlated innovations, and the
 * trivariate chain 0 -> 1 -> 2. Their spectral measures follow in closed form from A(f) = I - A e^{-i 2 pi f},
 * H(f) = A(f)^{-1} and Sigma = L L^T: Geweke's GC, PDC (Baccala & Sameshima 2001) and DTF (Kaminski & Blinowska
 * 1991). The metrics, which fit the VAR to the trials, agree with them at every frequency within kTolGcClosedForm,
 * kTolPdcClosedForm and kTolDtfClosedForm, and vanish where there is no causal link (PDC: no direct link; DTF and GC: no
 * path). The expected values of Granger causality were generated with MNE-Python
 * 1.13.2 and mne-connectivity 0.9.0 (data/make_directed_oracle.py, directed_oracle.json):
 * mne_connectivity.spectral_connectivity_epochs(method='gc') of the same trials, an estimate by another method
 * (state-space GC of the multitaper cross-spectral density), which agrees within kTolMneConnectivity per frequency.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/metrics/directed_transfer_function.h>
#include <mne/connectivity/metrics/granger_causality.h>
#include <mne/connectivity/metrics/partial_directed_coherence.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/connectivity/network/network_edge.h>
#include <mne/math/matrix.h>
#include <mne/math/random_state.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <format>
#include <numbers>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

namespace
{

// Fitted to 100 x 1000 samples, the metrics agree with their closed forms within these at every frequency (measured:
// GC 4.1e-4, PDC 7.8e-3, DTF 4.6e-3; PDC is linear in the error of the fitted coefficients, DTF and GC quadratic)
constexpr double kTolGcClosedForm = 0.002;
constexpr double kTolPdcClosedForm = 0.015;
constexpr double kTolDtfClosedForm = 0.01;
/** mne-connectivity's GC agrees with MNE-CPP's within this (nats) at every frequency. */
constexpr double kTolMneConnectivity = 0.025;
/** GC and DTF of a link that does not exist stay below this at every frequency (PDC below kTolPdcClosedForm). */
constexpr double kTolNoLink = 0.002;

constexpr int kFreqs = 501;

JSONObject oracle()
{
    return JSONDocument::from_json(read_text_file(DIRECTED_TEST_DATA_DIR "/directed_oracle.json").value_or(std::string())).object();
}

MatrixXd matrix_of(const JSONValue& value)
{
    const JSONArray rows = value.to_array();
    MatrixXd out(std::ssize(rows), std::ssize(rows.first().to_array()));
    for (Index r = 0; r < out.rows(); ++r) {
        const JSONArray row = rows[static_cast<std::size_t>(r)].to_array();
        for (Index c = 0; c < out.cols(); ++c) {
            out(r, c) = row[static_cast<std::size_t>(c)].to_double();
        }
    }
    return out;
}

/** The process of make_directed_oracle.py with its A, L and seed. */
struct Process
{
    MatrixXd a;
    MatrixXd lower;
    std::vector<MatrixXd> trials;
};

Process simulate(const JSONObject& o, int nTrials, int nTimes, int burnIn)
{
    Process p{matrix_of(o["A"]), matrix_of(o["L"]), {}};
    RandomState rs(static_cast<std::uint32_t>(o["seed"].to_integer()));
    const Index nCh = p.a.rows();
    for (int t = 0; t < nTrials; ++t) {
        const auto noise = rs.normal(static_cast<std::size_t>(nCh), static_cast<std::size_t>(nTimes + burnIn));
        const Eigen::Map<const MatrixXd> innovations(noise.data_handle(), noise.extent(0), noise.extent(1));
        const MatrixXd e = p.lower * innovations;
        MatrixXd x = MatrixXd::Zero(nCh, nTimes + burnIn);
        for (Index s = 1; s < x.cols(); ++s) {
            x.col(s) = p.a * x.col(s - 1) + e.col(s);
        }
        p.trials.push_back(x.rightCols(nTimes));
    }
    return p;
}

/** A(f) = I - A e^{-i 2 pi f} of a VAR(1) at the normalized frequency f. */
MatrixXcd a_of(const MatrixXd& a, double f)
{
    return MatrixXcd::Identity(a.rows(), a.cols()) - a.cast<std::complex<double>>() * std::exp(std::complex<double>(0.0, -2.0 * std::numbers::pi * f));
}

double pdc(const MatrixXd& a, double f, Index source, Index target)
{
    const MatrixXcd af = a_of(a, f);
    return std::abs(af(target, source)) / af.col(source).norm();
}

double dtf(const MatrixXd& a, double f, Index source, Index target)
{
    const MatrixXcd h = a_of(a, f).inverse();
    return std::norm(h(target, source)) / h.row(target).squaredNorm();
}

/** Geweke's GC from @p source to @p target of a bivariate VAR(1). */
double geweke(const MatrixXd& a, const MatrixXd& sigma, double f, Index source, Index target)
{
    const MatrixXcd h = a_of(a, f).inverse();
    const double s = (h * sigma.cast<std::complex<double>>() * h.adjoint())(target, target).real();
    const double gamma = sigma(source, source) - sigma(target, source) * sigma(target, source) / sigma(target, target);
    return std::log(s / (s - gamma * std::norm(h(target, source))));
}

/** The per-frequency weights of the edge from @p source to @p target. */
VectorXd weights_of(const ConnectivityNetwork& network, int source, int target)
{
    for (const NetworkEdge& edge : network.edges()) {
        if (edge.source() == source && edge.target() == target) {
            return edge.weights().col(0);
        }
    }
    return {};
}

ConnectivityData settings_of(const Process& p, int nTimes)
{
    ConnectivityData settings;
    settings.setFFTSize(nTimes);
    settings.setSamplingFrequency(nTimes);
    settings.append(std::span<const MatrixXd>(p.trials));
    return settings;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestConnectivityDirected
 *
 * @brief Tests the directed connectivity metrics against closed forms and mne-connectivity.
 */
class TestConnectivityDirected
{
public:
    void initTestCase();
    void simulatesTheOraclesProcesses();
    void grangerIsGewekesClosedForm();
    void grangerMatchesMneConnectivity();
    void pdcAndDtfAreTheirClosedForms();

private:
    JSONObject m_oracle;
    int m_nTrials = 0;
    int m_nTimes = 0;
    Process m_bivariate;
    Process m_trivariate;
};

//=============================================================================================================

void TestConnectivityDirected::initTestCase()
{
    m_oracle = oracle();
    MNE_COMPARE(m_oracle["mne_connectivity"].to_std_string(), std::string("0.9.0"));
    m_nTrials = m_oracle["n_trials"].to_int();
    m_nTimes = m_oracle["n_times"].to_int();
    const int burnIn = m_oracle["burn_in"].to_int();
    const JSONObject processes = m_oracle["processes"].to_object();
    m_bivariate = simulate(processes["bivariate"].to_object(), m_nTrials, m_nTimes, burnIn);
    m_trivariate = simulate(processes["trivariate"].to_object(), m_nTrials, m_nTimes, burnIn);
}

//=============================================================================================================

void TestConnectivityDirected::simulatesTheOraclesProcesses()
{
    const JSONObject processes = m_oracle["processes"].to_object();
    for (const auto& [name, p] : {std::pair{"bivariate", &m_bivariate}, std::pair{"trivariate", &m_trivariate}}) {
        const JSONObject o = processes[name].to_object();
        const MatrixXd first = matrix_of(o["first_samples"]);
        double sum = 0.0;
        for (const MatrixXd& trial : p->trials) {
            sum += trial.squaredNorm();
        }
        MNE_VERIFY2((p->trials.front().leftCols(4) - first).cwiseAbs().maxCoeff() < 1e-12, name);
        MNE_VERIFY2(std::abs(sum / o["sum_of_squares"].to_double() - 1.0) < 1e-12, name);
    }
}

//=============================================================================================================

void TestConnectivityDirected::grangerIsGewekesClosedForm()
{
    ConnectivityData settings = settings_of(m_bivariate, m_nTimes);
    const ConnectivityNetwork network = GrangerCausality::calculate(settings);
    const MatrixXd sigma = m_bivariate.lower * m_bivariate.lower.transpose();
    const VectorXd forward = weights_of(network, 0, 1);
    const VectorXd backward = weights_of(network, 1, 0);
    MNE_COMPARE(forward.size(), Index(kFreqs));
    double error = 0.0;
    for (int k = 0; k < kFreqs; ++k) {
        const double f = 0.5 * k / (kFreqs - 1);
        error = std::max(error, std::abs(forward[k] - geweke(m_bivariate.a, sigma, f, 0, 1)));
    }
    std::printf("GC 0->1: closed form within %.3g, peak %.4f; GC 1->0 at most %.3g\n", error, forward.maxCoeff(), backward.cwiseAbs().maxCoeff());
    MNE_VERIFY2(error < kTolGcClosedForm, std::format("GC 0->1 differs from the closed form by {:.3g}", error).c_str());
    MNE_VERIFY2(backward.cwiseAbs().maxCoeff() < kTolNoLink, "GC 1->0, a link that does not exist");
}

//=============================================================================================================

void TestConnectivityDirected::grangerMatchesMneConnectivity()
{
    const JSONObject processes = m_oracle["processes"].to_object();
    for (const auto& [name, p] : {std::pair{"bivariate", &m_bivariate}, std::pair{"trivariate", &m_trivariate}}) {
        ConnectivityData settings = settings_of(*p, m_nTimes);
        const ConnectivityNetwork network = GrangerCausality::calculate(settings);
        const JSONObject gc = processes[name].to_object()["gc"].to_object();
        const auto nCh = static_cast<int>(p->a.rows());
        MNE_COMPARE(gc.size(), static_cast<std::size_t>(nCh * (nCh - 1)));
        for (int source = 0; source < nCh; ++source) {
            for (int target = 0; target < nCh; ++target) {
                if (source == target) {
                    continue;
                }
                const std::string pair = std::format("{}->{}", source, target);
                const JSONArray expected = gc[pair].to_array();
                const VectorXd mine = weights_of(network, source, target);
                MNE_COMPARE(std::ssize(expected), mine.size());
                double error = 0.0;
                double mean = 0.0;
                for (std::size_t k = 0; k < expected.size(); ++k) {
                    error = std::max(error, std::abs(mine[static_cast<Index>(k)] - expected[k].to_double()));
                    mean += expected[k].to_double() / static_cast<double>(expected.size());
                }
                std::printf("%s GC %s: mean %.4f (mne-connectivity %.4f), per frequency within %.3g\n", name, pair.c_str(), mine.mean(), mean, error);
                MNE_VERIFY2(error < kTolMneConnectivity, std::format("{} GC {} differs from mne-connectivity by {:.3g}", name, pair, error).c_str());
                // Granger causality of each pair: the chain's 0 -> 2 is indirect but present, nothing flows back
                if (source > target) {
                    MNE_VERIFY2(mine.cwiseAbs().maxCoeff() < kTolNoLink, std::format("{} GC {}, a link that does not exist", name, pair).c_str());
                } else {
                    MNE_VERIFY2(mine.maxCoeff() > 0.1, std::format("{} GC {}, a link that exists", name, pair).c_str());
                }
            }
        }
    }
}

//=============================================================================================================

void TestConnectivityDirected::pdcAndDtfAreTheirClosedForms()
{
    ConnectivityData pdcSettings = settings_of(m_trivariate, m_nTimes);
    ConnectivityData dtfSettings = settings_of(m_trivariate, m_nTimes);
    const ConnectivityNetwork pdcNetwork = PartialDirectedCoherence::calculate(pdcSettings);
    const ConnectivityNetwork dtfNetwork = DirectedTransferFunction::calculate(dtfSettings);
    const MatrixXd& a = m_trivariate.a;
    double pdcError = 0.0;
    double dtfError = 0.0;
    for (int source = 0; source < 3; ++source) {
        for (int target = 0; target < 3; ++target) {
            if (source == target) {
                continue;
            }
            const VectorXd pdcValues = weights_of(pdcNetwork, source, target);
            const VectorXd dtfValues = weights_of(dtfNetwork, source, target);
            MNE_COMPARE(pdcValues.size(), Index(kFreqs));
            MNE_COMPARE(dtfValues.size(), Index(kFreqs));
            double pdcMax = 0.0;
            double dtfMax = 0.0;
            for (int k = 0; k < kFreqs; ++k) {
                const double f = 0.5 * k / (kFreqs - 1);
                pdcError = std::max(pdcError, std::abs(pdcValues[k] - pdc(a, f, source, target)));
                dtfError = std::max(dtfError, std::abs(dtfValues[k] - dtf(a, f, source, target)));
                pdcMax = std::max(pdcMax, pdc(a, f, source, target));
                dtfMax = std::max(dtfMax, dtf(a, f, source, target));
            }
            const std::string pair = std::format("{}->{}", source, target);
            std::printf("%s: PDC peak %.4f (closed form %.4f), DTF peak %.4f (closed form %.4f)\n", pair.c_str(), pdcValues.cwiseAbs().maxCoeff(), pdcMax, dtfValues.cwiseAbs().maxCoeff(), dtfMax);
            // PDC sees the direct links of the chain only, DTF also the indirect 0 -> 2; nothing flows back
            const bool direct = target == source + 1;
            const bool reachable = target > source;
            MNE_VERIFY2((pdcMax > 0.1) == direct, ("PDC " + pair + " of the closed form").c_str());
            MNE_VERIFY2((dtfMax > 0.1) == reachable, ("DTF " + pair + " of the closed form").c_str());
            if (!direct) {
                MNE_VERIFY2(pdcValues.cwiseAbs().maxCoeff() < kTolPdcClosedForm, ("PDC " + pair + ", a direct link that does not exist").c_str());
            }
            if (!reachable) {
                MNE_VERIFY2(dtfValues.cwiseAbs().maxCoeff() < kTolNoLink, ("DTF " + pair + ", a path that does not exist").c_str());
            }
        }
    }
    std::printf("PDC within %.3g and DTF within %.3g of their closed forms\n", pdcError, dtfError);
    MNE_VERIFY2(pdcError < kTolPdcClosedForm && dtfError < kTolDtfClosedForm, std::format("PDC differs by {:.3g}, DTF by {:.3g}", pdcError, dtfError).c_str());
}

//=============================================================================================================

MNE_TEST_MAIN(TestConnectivityDirected, MNE_TEST(simulatesTheOraclesProcesses), MNE_TEST(grangerIsGewekesClosedForm), MNE_TEST(grangerMatchesMneConnectivity), MNE_TEST(pdcAndDtfAreTheirClosedForms))
