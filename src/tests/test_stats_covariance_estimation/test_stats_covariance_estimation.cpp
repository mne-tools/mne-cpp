//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_stats_covariance_estimation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the noise covariance estimators of mne.compute_covariance(method=...) against MNE-Python.
 *
 * data/covariance_oracle.json was generated with MNE-Python 1.11 (data/make_covariance_oracle.py in the pinned
 * reference environment) on the epochs of the tutorial "Source localization with MNE, dSPM, sLORETA, and eLORETA":
 * the left-ear tones of sample_audvis_filt-0-40_raw.fif, -0.2 to 0.5 s, baseline (None, 0), the covariance up to 0 s.
 * Each case compares the methods in the order of their cross-validated log-likelihood (the chosen one first), the
 * log-likelihoods, nfree, the shrinkage MNE-Python chose per channel type, the numbers of components, and the whole
 * covariance through its diagonal and its product with three fixed vectors.
 *
 * With the projectors of the recording the rank is below the number of channels; there MNE-Python's shrunk,
 * ledoit_wolf, oas and diagonal_fixed depend on an arbitrary basis of the subspace (its own two LAPACK drivers give
 * shrunk covariances 0.8 % apart, recorded in the oracle as basis_spread) and are compared within 5 %; the empirical
 * covariance and every method on data of full rank are compared to rounding.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/events.h>
#include <mne/core/info.h>
#include <mne/dsp/raw_processing.h>
#include <mne/io/raw_reader.h>
#include <mne/stats/covariance_estimation.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

/** @return The relative difference of two vectors, |a - b| / |b|. */
double relative(const VectorXd& a, const VectorXd& b)
{
    return (a - b).norm() / b.norm();
}

VectorXd vector_of(const JSONValue& values)
{
    const JSONArray array = values.to_array(JSONArray());
    VectorXd v(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        v(static_cast<Index>(i)) = array.at(i).to_double();
    }
    return v;
}

/** @return C V for V(i, j) = cos(0.7 (i + 1) (j + 1)), j < 3, one column after the other, as the oracle's sketch. */
VectorXd sketch_of(const MatrixXd& c)
{
    MatrixXd v(c.rows(), 3);
    for (Index i = 0; i < v.rows(); ++i) {
        for (Index j = 0; j < 3; ++j) {
            v(i, j) = std::cos(0.7 * static_cast<double>((i + 1) * (j + 1)));
        }
    }
    const MatrixXd product = c * v;
    return Map<const VectorXd>(product.data(), product.size());
}

/** The recording with the channels of the wanted kinds (and every channel that is not MEG or EEG), as mne.Epochs(picks=...). */
struct Recording
{
    Info info;
    MatrixXd data;
    int first_samp = 0;
    MatrixXi events;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestStatsCovarianceEstimation
 *
 * @brief Tests the covariance estimators against MNE-Python.
 */
class TestStatsCovarianceEstimation
{
public:
    void initTestCase();
    void testMethodNames();
    void testRejectedArguments();
    void testTutorial();
    void testAuto();
    void testMegEeg();
    void testFullRank();
    void testRaw();

private:
    /** @return The recording with the types @p types ("mag", "grad", "eeg") kept. */
    Recording recording(const std::set<std::string>& types) const;

    /** Compares the estimates of a case with the oracle within @p tolerance for the methods that depend on the basis. */
    void compare(const std::string& name, const std::vector<CovarianceEstimate>& estimates, double basis_tolerance, double exact_tolerance) const;

    /** Estimates the covariance of the epochs of event 1 up to 0 s into @p estimates. */
    void epochs_estimates(const Recording& rec,
                          bool proj,
                          const std::map<std::string, double>& reject,
                          const CovarianceEstimation& estimation,
                          int* used,
                          std::vector<CovarianceEstimate>& estimates) const;

    bool m_haveData = false;
    mutable StringList m_lastNames; /**< The channels of the covariance epochs_estimates() computed last. */
    JSONDocument m_oracle;
    Info m_info;
    MatrixXd m_data;
    int m_firstSamp = 0;
    MatrixXi m_events;
};

//=============================================================================================================

void TestStatsCovarianceEstimation::initTestCase()
{
    m_oracle = read_json(std::filesystem::path(DATA_DIR) / "covariance_oracle.json");
    MNE_VERIFY(m_oracle.is_object());
    const std::filesystem::path file = resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_filt-0-40_raw.fif";
    std::error_code error;
    if (!std::filesystem::exists(file, error)) {
        return;
    }
    Expected<Raw> raw = read_raw(file);
    MNE_VERIFY(raw.has_value());
    MatrixXd times;
    MNE_VERIFY(raw->read_raw_segment(m_data, times, raw->first_samp, raw->last_samp));
    m_info = raw->info;
    m_info.bads = {"MEG 2443", "EEG 053"};
    m_firstSamp = raw->first_samp;
    Expected<Events> events = Events::find_events(*raw, "STI 014");
    MNE_VERIFY(events.has_value());
    m_events = events->events;
    m_haveData = true;
}

//=============================================================================================================

Recording TestStatsCovarianceEstimation::recording(const std::set<std::string>& types) const
{
    std::vector<int> keep;
    for (int k = 0; k < m_info.nchan; ++k) {
        const std::int32_t kind = m_info.chs[static_cast<std::size_t>(k)].kind;
        if ((kind != FIFFV_MEG_CH && kind != FIFFV_EEG_CH) || types.contains(m_info.channel_type(k))) {
            keep.push_back(k);
        }
    }
    RowVectorXi sel(static_cast<Index>(keep.size()));
    Recording rec;
    rec.data.resize(sel.size(), m_data.cols());
    for (Index i = 0; i < sel.size(); ++i) {
        sel(i) = keep[static_cast<std::size_t>(i)];
        rec.data.row(i) = m_data.row(sel(i));
    }
    rec.info = m_info.pick_info(sel);
    std::erase_if(rec.info.projs, [&rec](const Projection& proj) {
        return std::ranges::none_of(proj.data.col_names, [&rec](const std::string& name) { return has_channel(rec.info.ch_names, name); });
    });
    rec.first_samp = m_firstSamp;
    rec.events = m_events;
    return rec;
}

//=============================================================================================================

void TestStatsCovarianceEstimation::epochs_estimates(const Recording& rec,
                                                     bool proj,
                                                     const std::map<std::string, double>& reject,
                                                     const CovarianceEstimation& estimation,
                                                     int* used,
                                                     std::vector<CovarianceEstimate>& estimates) const
{
    Info info = rec.info;
    for (Projection& projection : info.projs) {
        projection.active = proj;
    }
    EpochParameters parameters;
    parameters.tmin = -0.2;
    parameters.tmax = 0.5;
    parameters.baseline = true;
    parameters.baseline_min = std::nullopt;
    parameters.baseline_max = 0.0;
    parameters.reject = reject;
    parameters.proj = proj;
    estimates.clear();
    Expected<Covariance> cov = epochs_covariance(rec.data, info, rec.first_samp, rec.events, {1}, parameters, ssp_projector(info), {}, std::nullopt, 0.0, &estimation, used,
                                                 &estimates);
    MNE_VERIFY2(cov.has_value(), cov ? std::string() : std::string(cov.error().what()));
    // The covariance of the best estimate, its method and log-likelihood as MNE-Python's cov["method"] and cov["loglik"]
    MNE_COMPARE(cov->method, std::string(covariance_method_name(estimates.front().method)));
    MNE_VERIFY(cov->loglik == estimates.front().loglik);
    MNE_VERIFY(cov->data == estimates.front().data);
    MNE_COMPARE(cov->names.size(), static_cast<std::size_t>(estimates.front().data.rows()));
    m_lastNames = cov->names;
}

//=============================================================================================================

void TestStatsCovarianceEstimation::compare(const std::string& name, const std::vector<CovarianceEstimate>& estimates, double basis_tolerance, double exact_tolerance) const
{
    const JSONArray expected = m_oracle["cases"][name]["estimates"].to_array(JSONArray());
    MNE_COMPARE(estimates.size(), expected.size());
    for (std::size_t e = 0; e < expected.size(); ++e) {
        const JSONValue& want = expected.at(e);
        const CovarianceEstimate& cov = estimates[e];
        const std::string method = want["method"].to_std_string();
        // The chosen method first, the others in the order of their log-likelihood
        MNE_COMPARE(std::string(covariance_method_name(cov.method)), method);
        MNE_COMPARE(cov.nfree, want["nfree"].to_int());
        MNE_COMPARE(static_cast<int>(cov.data.rows()), want["channels"].to_int());
        const bool basisFree = method == "empirical" || method == "pca" || basis_tolerance == exact_tolerance;
        const double tolerance = basisFree ? exact_tolerance : basis_tolerance;
        const double diagonal = relative(cov.data.diagonal(), vector_of(want["diagonal"]));
        VectorXd wantSketch(3 * cov.data.rows());
        for (Index j = 0; j < 3; ++j) {
            wantSketch.segment(j * cov.data.rows(), cov.data.rows()) = vector_of(want["sketch"][static_cast<std::size_t>(j)]);
        }
        const double sketch = relative(sketch_of(cov.data), wantSketch);
        const double norm = std::abs(cov.data.norm() - want["norm"].to_double()) / want["norm"].to_double();
        std::string loglik = "-";
        if (want["loglik"].is_number()) {
            MNE_VERIFY(cov.loglik.has_value());
            const double wanted = want["loglik"].to_double();
            loglik = std::format("{:.4f} (MNE-Python {:.4f})", *cov.loglik, wanted);
            // The log-likelihood is a sum over the channels: relative to it the tolerance of the covariance shrinks
            MNE_VERIFY2(std::abs(*cov.loglik - wanted) <= tolerance * std::abs(wanted) * 0.2 + 1e-9, std::format("{} {} loglik {}", name, method, loglik));
        } else {
            MNE_VERIFY(!cov.loglik.has_value());
        }
        Log::info("{} {}: diagonal {:.2e}, C V {:.2e}, norm {:.2e}, loglik {}", name, method, diagonal, sketch, norm, loglik);
        MNE_VERIFY2(diagonal <= tolerance && sketch <= tolerance && norm <= tolerance, std::format("{} {}: {:.3e} {:.3e} {:.3e} > {:.1e}", name, method, diagonal, sketch, norm, tolerance));
        if (want["shrinkage"].is_array()) {
            const JSONArray shrinkage = want["shrinkage"].to_array(JSONArray());
            MNE_COMPARE(estimates[e].shrinkage.size(), shrinkage.size());
            for (std::size_t t = 0; t < shrinkage.size(); ++t) {
                MNE_COMPARE(estimates[e].shrinkage[t].first, shrinkage.at(t)[0].to_std_string());
                const double wanted = shrinkage.at(t)[1].to_double();
                Log::info("  {} shrinkage {:.6g} (MNE-Python {:.6g})", estimates[e].shrinkage[t].first, estimates[e].shrinkage[t].second, wanted);
                if (basisFree) {
                    MNE_VERIFY(std::abs(estimates[e].shrinkage[t].second - wanted) <= 1e-6 * std::max(wanted, 1e-12) + 1e-12);
                }
            }
        }
        if (want["n_components"].is_number()) {
            MNE_COMPARE(estimates[e].best_n_components, want["n_components"].to_int());
            const JSONArray scores = want["scores"].to_array(JSONArray());
            MNE_COMPARE(estimates[e].scores.size(), scores.size());
            double largest = 0.0;
            for (std::size_t i = 0; i < scores.size() && i < estimates[e].scores.size(); ++i) {
                // Candidates MNE-Python did not try (stopped early) are NaN in both
                MNE_COMPARE(std::isnan(estimates[e].scores[i]), !scores.at(i).is_number());
                if (scores.at(i).is_number()) {
                    largest = std::max(largest, std::abs(estimates[e].scores[i] - scores.at(i).to_double()) / std::abs(scores.at(i).to_double()));
                }
            }
            Log::info("  {} components (MNE-Python {}), scores within {:.2e}", estimates[e].best_n_components, want["n_components"].to_int(), largest);
            MNE_VERIFY(largest <= tolerance);
        }
    }
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testMethodNames()
{
    for (const std::string_view name : {"empirical", "diagonal_fixed", "shrinkage", "shrunk", "ledoit_wolf", "oas", "pca", "factor_analysis"}) {
        const std::optional<CovarianceMethod> method = covariance_method_of(name);
        MNE_VERIFY(method.has_value());
        MNE_COMPARE(covariance_method_name(*method), name);
    }
    MNE_VERIFY(!covariance_method_of("auto").has_value());
    // method="auto" as MNE-Python expands it: factor_analysis only with rank "full"
    MNE_VERIFY((auto_covariance_methods({}) == std::vector{CovarianceMethod::Shrunk, CovarianceMethod::DiagonalFixed, CovarianceMethod::Empirical}));
    CovarianceRank full;
    full.kind = CovarianceRank::Kind::Full;
    MNE_COMPARE(auto_covariance_methods(full).back(), CovarianceMethod::FactorAnalysis);
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testRejectedArguments()
{
    // Two channels of white noise with a known covariance
    Info info;
    for (const char* name : {"EEG 001", "EEG 002"}) {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = FIFFV_EEG_CH;
        ch.unit = FIFF_UNIT_V;
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
    }
    info.nchan = 2;
    MatrixXd data(2, 6);
    data << 1, -1, 2, -2, 0.5, -0.5, 1, 1, -1, -1, 0.0, 0.0;
    data *= 1e-6;
    CovarianceEstimation estimation;
    Expected<std::vector<CovarianceEstimate>> estimated = estimate_covariance(data, info, estimation);
    MNE_VERIFY(estimated.has_value());
    // The empirical covariance of centred samples: X X^T / (n - 1), whatever the scaling inside
    const MatrixXd expected = data * data.transpose() / 5.0;
    MNE_VERIFY((estimated->front().data - expected).norm() <= 1e-12 * expected.norm());
    MNE_VERIFY(estimated->front().method == CovarianceMethod::Empirical);
    MNE_COMPARE(estimated->front().nfree, 5);
    MNE_VERIFY(!estimated->front().loglik.has_value());
    MNE_COMPARE(estimated->front().rank.at("eeg"), 2);

    // pca and factor_analysis need rank "full", as MNE-Python
    estimation.methods = {CovarianceMethod::Pca};
    MNE_VERIFY(!estimate_covariance(data, info, estimation).has_value());
    estimation.methods = {CovarianceMethod::FactorAnalysis};
    MNE_VERIFY(!estimate_covariance(data, info, estimation).has_value());
    // A rank above the number of channels, too few samples for the folds, no method, rows that are not the channels
    estimation.methods = {CovarianceMethod::Empirical};
    estimation.rank.ranks["eeg"] = 3;
    MNE_VERIFY(!estimate_covariance(data, info, estimation).has_value());
    estimation.rank.ranks.clear();
    estimation.methods = {CovarianceMethod::Shrunk, CovarianceMethod::Empirical};
    MNE_VERIFY(!estimate_covariance(data.leftCols(2), info, estimation).has_value());
    estimation.methods.clear();
    MNE_VERIFY(!estimate_covariance(data, info, estimation).has_value());
    estimation.methods = {CovarianceMethod::Empirical};
    MNE_VERIFY(!estimate_covariance(data.topRows(1), info, estimation).has_value());
    info.chs[1].kind = FIFFV_STIM_CH;
    MNE_VERIFY(!estimate_covariance(data, info, estimation).has_value());
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testTutorial()
{
    if (!m_haveData) {
        MNE_SKIP("MNE-sample-data is not linked");
    }
    // mne.compute_covariance(epochs, tmax=0.0, method=["shrunk", "empirical"], rank=None) of the tutorial
    CovarianceEstimation estimation;
    estimation.methods = {CovarianceMethod::Shrunk, CovarianceMethod::Empirical};
    int used = 0;
    std::vector<CovarianceEstimate> estimates;
    epochs_estimates(recording({"mag", "grad"}), true, {{"grad", 4000e-13}, {"mag", 4e-12}, {"eog", 150e-6}}, estimation, &used, estimates);
    MNE_COMPARE(used, m_oracle["cases"]["tutorial"]["epochs"].to_int());
    MNE_COMPARE(estimates.front().rank.at("meg"), 302);
    compare("tutorial", estimates, 0.05, 1e-7);
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testAuto()
{
    if (!m_haveData) {
        MNE_SKIP("MNE-sample-data is not linked");
    }
    CovarianceEstimation estimation;
    estimation.methods = auto_covariance_methods(estimation.rank);
    std::vector<CovarianceEstimate> estimates;
    epochs_estimates(recording({"mag", "grad"}), true, {{"grad", 4000e-13}, {"mag", 4e-12}, {"eog", 150e-6}}, estimation, nullptr, estimates);
    compare("auto", estimates, 0.05, 1e-7);
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testMegEeg()
{
    if (!m_haveData) {
        MNE_SKIP("MNE-sample-data is not linked");
    }
    CovarianceEstimation estimation;
    estimation.methods = {CovarianceMethod::Shrunk, CovarianceMethod::Empirical};
    std::vector<CovarianceEstimate> estimates;
    epochs_estimates(recording({"mag", "grad", "eeg"}), true, {{"grad", 4000e-13}, {"mag", 4e-12}, {"eog", 150e-6}}, estimation, nullptr, estimates);
    MNE_COMPARE(estimates.front().rank.at("eeg"), 58);
    compare("meg_eeg", estimates, 0.05, 1e-7);
    // The EEG cross-covariances of shrunk are zero
    const CovarianceEstimate& shrunk = estimates.front().method == CovarianceMethod::Shrunk ? estimates.front() : estimates.back();
    const Index eeg = static_cast<Index>(std::ranges::find_if(m_lastNames, [](const std::string& n) { return n.starts_with("EEG"); }) - m_lastNames.begin());
    MNE_VERIFY(shrunk.data.block(0, eeg, eeg, shrunk.data.cols() - eeg).cwiseAbs().maxCoeff() == 0.0);
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testFullRank()
{
    if (!m_haveData) {
        MNE_SKIP("MNE-sample-data is not linked");
    }
    // Every method on magnetometers and EEG without projection, rank "full": no basis to choose, so every method equals MNE-Python
    CovarianceEstimation estimation;
    estimation.rank.kind = CovarianceRank::Kind::Full;
    estimation.methods = {CovarianceMethod::Empirical, CovarianceMethod::DiagonalFixed, CovarianceMethod::Shrinkage, CovarianceMethod::Shrunk,
                          CovarianceMethod::LedoitWolf, CovarianceMethod::Oas, CovarianceMethod::Pca, CovarianceMethod::FactorAnalysis};
    std::vector<CovarianceEstimate> estimates;
    epochs_estimates(recording({"mag", "eeg"}), false, {{"mag", 4e-12}, {"eog", 150e-6}}, estimation, nullptr, estimates);
    compare("full", estimates, 1e-6, 1e-6);
}

//=============================================================================================================

void TestStatsCovarianceEstimation::testRaw()
{
    if (!m_haveData) {
        MNE_SKIP("MNE-sample-data is not linked");
    }
    // mne.compute_raw_covariance(raw, tmin=0, tmax=30, method=["shrunk", "empirical"], rank=None)
    CovarianceEstimation estimation;
    estimation.methods = {CovarianceMethod::Shrunk, CovarianceMethod::Empirical};
    std::vector<CovarianceEstimate> estimates;
    int segments = 0;
    Expected<Covariance> cov = raw_covariance(m_data, m_info, m_firstSamp, 0.0, 30.0, 0.2, {}, {}, {}, &estimation, &segments, &estimates);
    MNE_VERIFY(cov.has_value());
    MNE_VERIFY(segments > 0);
    compare("raw", estimates, 0.05, 1e-7);
    // The empirical one alone is MNE-Python's sum of outer products, which keeps the subspace of the projectors that
    // compute_covariance removes from the empirical estimate of a list: as large on the diagonal, larger in total
    std::vector<CovarianceEstimate> alone{CovarianceEstimate{}};
    Expected<Covariance> empirical = raw_covariance(m_data, m_info, m_firstSamp, 0.0, 30.0, 0.2, {}, {}, {}, nullptr, nullptr, &alone);
    MNE_VERIFY(empirical.has_value());
    MNE_VERIFY(alone.empty());
    MNE_COMPARE(empirical->method, std::string("empirical"));
    MNE_VERIFY(!empirical->loglik.has_value());
    const auto listed = std::ranges::find_if(estimates, [](const CovarianceEstimate& e) { return e.method == CovarianceMethod::Empirical; });
    MNE_VERIFY(listed != estimates.end());
    MNE_VERIFY(empirical->data.trace() > listed->data.trace());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestStatsCovarianceEstimation,
              MNE_TEST(testMethodNames),
              MNE_TEST(testRejectedArguments),
              MNE_TEST(testTutorial),
              MNE_TEST(testAuto),
              MNE_TEST(testMegEeg),
              MNE_TEST(testFullRank),
              MNE_TEST(testRaw))
