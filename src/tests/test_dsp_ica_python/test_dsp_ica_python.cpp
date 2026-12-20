//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_ica_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ICA on the MNE sample data against MNE-Python's mne.preprocessing.ICA (fastica and infomax).
 *
 * The expected values were generated with MNE-Python 1.13 (data/make_ica_oracle.py) along the tutorial "Repairing
 * artifacts with ICA": sample_audvis_raw.fif cropped to 60 s, picked to magnetometers, EEG, stimulus and EOG, a copy
 * high-pass filtered at 1 Hz, ICA(n_components=15, max_iter="auto", random_state=97) fitted with fastica, infomax and
 * extended infomax. Compared are ICA.fit (pre_whitener_, pca_mean_, pca_explained_variance_, pca_components_,
 * unmixing_matrix_, mixing_matrix_, n_iter_), ICA.get_components, ICA.get_channel_types, ICA.get_explained_variance_ratio,
 * ICA.get_sources,
 * ICA.score_sources, ICA.find_bads_eog, ICA.find_bads_ecg (ctps and correlation), ICA.apply,
 * mne.preprocessing.infomax (through ICA.fit) and mne.preprocessing.ica_find_ecg_events / ica_find_eog_events.
 *
 * Both sides compute in double from the same random numbers (numpy.random.RandomState(97)) and agree to about 1e-13
 * (the oracle keeps 13 digits); the tolerance is 1e-10 relative to the largest value of each quantity (per channel for
 * the cleaned data), the room the different order of floating point sums (BLAS, LAPACK and Eigen) might need on other
 * platforms. The labelled components (indices) and the iterations (n_iter_) are equal. What lands where (D45): the EOG component and the
 * ECG component found are MNE-Python's, and their topographies peak on the same channels: the EOG component on the
 * frontal EEG electrodes (EEG 001 - EEG 007) and frontal magnetometers, the ECG component on MNE-Python's magnetometers.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/named_matrix.h>
#include <mne/core/projection.h>
#include <mne/core/raw.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/ica/ica.h>
#include <mne/dsp/ica/infomax.h>
#include <mne/io/raw_reader.h>
#include <mne/math/random_state.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::RowVectorXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

MatrixXd matrix_of(const JSONValue& rows)
{
    const JSONArray& array = rows.to_array();
    if (array.size() == 0) {
        return {};
    }
    MatrixXd matrix(static_cast<Index>(array.size()), static_cast<Index>(array[0].to_array().size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        const JSONArray& row = array[i].to_array();
        for (std::size_t j = 0; j < row.size() && static_cast<Index>(j) < matrix.cols(); ++j) {
            matrix(static_cast<Index>(i), static_cast<Index>(j)) = row[j].to_double();
        }
    }
    return matrix;
}

VectorXd vector_of(const JSONValue& values)
{
    const JSONArray& array = values.to_array();
    VectorXd vector(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Index>(i)) = array[i].to_double();
    }
    return vector;
}

std::vector<int> ints_of(const JSONValue& values)
{
    std::vector<int> ints;
    for (const JSONValue& value : values.to_array()) {
        ints.push_back(static_cast<int>(value.to_integer()));
    }
    return ints;
}

std::vector<std::string> strings_of(const JSONValue& values)
{
    std::vector<std::string> strings;
    for (const JSONValue& value : values.to_array()) {
        strings.emplace_back(value.to_std_string());
    }
    return strings;
}

/** Largest absolute difference relative to the largest absolute expected value. */
double relative_error(const MatrixXd& actual, const MatrixXd& expected)
{
    if (actual.rows() != expected.rows() || actual.cols() != expected.cols()) {
        return std::numeric_limits<double>::infinity();
    }
    return (actual - expected).cwiseAbs().maxCoeff() / std::max(expected.cwiseAbs().maxCoeff(), 1e-300);
}

/** The five channels of the largest absolute weight of a component, among the fitted channels of one type. */
std::vector<std::string> largest(const ICA& ica, int component, const std::string& type)
{
    const MatrixXd components = ica.get_components();
    std::vector<int> picks;
    for (int k = 0; k < ica.info.nchan; ++k) {
        if (ica.info.channel_type(k) == type) {
            picks.push_back(k);
        }
    }
    std::ranges::stable_sort(picks, [&](int a, int b) { return std::abs(components(a, component)) > std::abs(components(b, component)); });
    std::vector<std::string> names;
    for (std::size_t k = 0; k < 5 && k < picks.size(); ++k) {
        names.push_back(ica.info.ch_names[static_cast<std::size_t>(picks[k])]);
    }
    return names;
}

} // namespace

//=============================================================================================================
/**
 * @brief ICA of mne_dsp against mne.preprocessing.ICA on the sample data.
 */
class TestDspIcaPython
{
public:
    void initTestCase()
    {
        m_oracle = read_json(std::filesystem::path(DATA_DIR) / "ica_oracle.json");
        MNE_VERIFY(m_oracle.is_object());
        Expected<Raw> raw = read_raw(resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif");
        MNE_VERIFY(raw.has_value());
        const JSONValue& crop = m_oracle["raw"];
        const int first = static_cast<int>(crop["first_samp"].to_integer());
        const int nTimes = static_cast<int>(crop["n_times"].to_integer());
        MatrixXd all;
        MatrixXd times;
        MNE_VERIFY(raw->read_raw_segment(all, times, first, first + nTimes - 1));
        const std::vector<std::string> names = strings_of(crop["ch_names"]);
        Eigen::RowVectorXi sel(static_cast<Index>(names.size()));
        m_data.resize(sel.size(), all.cols());
        for (Index k = 0; k < sel.size(); ++k) {
            sel(k) = raw->info.channelIndex(names[static_cast<std::size_t>(k)]);
            MNE_VERIFY(sel(k) >= 0);
            m_data.row(k) = all.row(sel(k));
        }
        m_info = raw->info.pick_info(sel);
        MNE_COMPARE(m_info.bads, strings_of(crop["bads"]));
        // raw.filter(l_freq=1.0, h_freq=None) filters the data channels, bad ones too
        m_filtered = m_data;
        std::vector<int> dataRows;
        for (int k = 0; k < m_info.nchan; ++k) {
            const std::string type = m_info.channel_type(k);
            if (type == "mag" || type == "grad" || type == "eeg") {
                dataRows.push_back(k);
            }
        }
        MatrixXd rows(static_cast<Index>(dataRows.size()), m_data.cols());
        for (std::size_t k = 0; k < dataRows.size(); ++k) {
            rows.row(static_cast<Index>(k)) = m_data.row(dataRows[k]);
        }
        rows = FIRFilter::filterData(rows, m_info.sfreq, 1.0, -1.0);
        for (std::size_t k = 0; k < dataRows.size(); ++k) {
            m_filtered.row(dataRows[k]) = rows.row(static_cast<Index>(k));
        }
        m_first = first;
    }

    void fastica_matchesMnePython()
    {
        check_fit(m_oracle["fits"][0]);
    }

    void infomax_matchesMnePython()
    {
        check_fit(m_oracle["fits"][1]);
    }

    void extendedInfomax_matchesMnePython()
    {
        check_fit(m_oracle["fits"][2]);
    }

    void infomax_onWhitenedData()
    {
        // mne.preprocessing.infomax on its own: two Laplacian sources mixed, extended and not, as an unmixing that separates them
        RandomState rng(7);
        MatrixXd sources(2000, 2);
        for (Index i = 0; i < sources.rows(); ++i) {
            const double u1 = rng.random_sample() - 0.5;
            sources(i, 0) = (u1 < 0 ? 1.0 : -1.0) * std::log(1.0 - 2.0 * std::abs(u1));
            sources(i, 1) = std::sin(0.05 * static_cast<double>(i));
        }
        Eigen::Matrix2d mixing;
        mixing << 1.0, 0.5, 0.3, 1.0;
        const MatrixXd mixed = sources * mixing.transpose();
        for (const bool extended : {false, true}) {
            InfomaxParameters parameters;
            parameters.extended = extended;
            parameters.random_state = 3;
            int iterations = 0;
            Expected<MatrixXd> unmixing = infomax(mixed, parameters, &iterations);
            MNE_VERIFY(unmixing.has_value());
            MNE_VERIFY(iterations > 0 && iterations <= parameters.max_iter);
            // Each recovered source correlates with one true source
            const MatrixXd recovered = mixed * unmixing->transpose();
            for (Index c = 0; c < 2; ++c) {
                double best = 0.0;
                for (Index s = 0; s < 2; ++s) {
                    const VectorXd a = recovered.col(c).array() - recovered.col(c).mean();
                    const VectorXd b = sources.col(s).array() - sources.col(s).mean();
                    best = std::max(best, std::abs(a.dot(b)) / (a.norm() * b.norm()));
                }
                MNE_VERIFY2(best > (extended ? 0.95 : 0.8), std::format("extended {} component {} correlation {}", extended, c, best));
            }
        }
        MNE_VERIFY(!infomax(MatrixXd::Zero(2, 2)).has_value());
    }

    void fit_rejectsBadInput()
    {
        ICAParameters parameters;
        parameters.method = "picard";
        MNE_VERIFY(!ICA::fit(m_info, m_filtered, parameters).has_value());
        parameters.method = "fastica";
        parameters.n_components = 1;
        MNE_VERIFY(!ICA::fit(m_info, m_filtered, parameters).has_value());
        MNE_VERIFY(!ICA::fit(m_info, m_filtered.topRows(3), {}).has_value());
        MatrixXd broken = m_filtered;
        broken(3, 5) = std::numeric_limits<double>::quiet_NaN();
        MNE_VERIFY(!ICA::fit(m_info, broken, {}).has_value());
        const ICA unfitted;
        MNE_VERIFY(!unfitted.get_sources(m_info, m_data).has_value());
        MNE_COMPARE(ICA::CTPS_AUTO_THRESHOLD, m_oracle["fits"][0]["ecg_ctps"]["threshold"].to_double());
    }

    void fit_choosesComponentsByVariance()
    {
        // Four EEG channels of uncorrelated sinusoids of variances 8, 4, 2 and 1 (whole periods, so their PCA explained
        // variances are in exactly these ratios): MNE-Python's rule for a fraction n_components takes the components whose
        // cumulative ratio is at most the fraction, and one more (8/15, 12/15, 14/15, 1)
        std::vector<int> eeg;
        for (int k = 0; k < m_info.nchan && eeg.size() < 4; ++k) {
            if (m_info.channel_type(k) == "eeg" && std::ranges::find(m_info.bads, m_info.ch_names[static_cast<std::size_t>(k)]) == m_info.bads.end()) {
                eeg.push_back(k);
            }
        }
        MNE_COMPARE(eeg.size(), std::size_t{4});
        Info info = m_info.pick_info(Eigen::Map<const Eigen::RowVectorXi>(eeg.data(), 4));
        info.projs.clear();
        constexpr Index kSamples = 600;
        MatrixXd data(4, kSamples);
        const std::array<double, 4> variances{8.0, 4.0, 2.0, 1.0};
        for (Index k = 0; k < 4; ++k) {
            for (Index n = 0; n < kSamples; ++n) {
                data(k, n) = 1e-6 * std::sqrt(2.0 * variances[static_cast<std::size_t>(k)]) *
                    std::sin(2.0 * std::numbers::pi * static_cast<double>((k + 1) * n) / static_cast<double>(kSamples));
            }
        }
        ICAParameters parameters;
        parameters.random_state = 0;
        for (const auto& [fraction, components] : {std::pair{0.85, 3}, std::pair{0.95, 4}, std::pair{0.0, 4}}) {
            parameters.variance = fraction;
            Expected<ICA> fit = ICA::fit(info, data, parameters);
            MNE_VERIFY(fit.has_value());
            MNE_COMPARE(fit->n_components, components);
            MNE_VERIFY((fit->pca_explained_variance / fit->pca_explained_variance(3) - Eigen::Vector4d(8.0, 4.0, 2.0, 1.0)).cwiseAbs().maxCoeff() < 1e-9);
        }
        parameters.variance = 0.5;
        Expected<ICA> one = ICA::fit(info, data, parameters);
        MNE_VERIFY(!one.has_value() && std::string(one.error().what()).find("one PCA component") != std::string::npos);
        // The active average reference projects one dimension away: three components remain (the fourth explains none)
        NamedMatrix average(1, 4, StringList(), info.ch_names, MatrixXd::Constant(1, 4, 0.5));
        info.projs.push_back(Projection(FIFFV_PROJ_ITEM_EEG_AVREF, true, "Average EEG reference", average));
        parameters.variance = 0.0;
        Expected<ICA> projected = ICA::fit(info, data, parameters);
        MNE_VERIFY(projected.has_value());
        MNE_COMPARE(projected->n_components, 3);
    }

private:
    void check_fit(const JSONValue& expected)
    {
        const JSONValue& fitted = expected["fit"];
        ICAParameters parameters;
        parameters.n_components = 15;
        parameters.random_state = 97;
        parameters.method = expected["method"].to_std_string();
        parameters.extended = expected["extended"].to_bool();
        const std::string what = parameters.method + (parameters.extended ? " (extended)" : "");
        Expected<ICA> fit = ICA::fit(m_info, m_filtered, parameters);
        MNE_VERIFY2(fit.has_value(), what);
        ICA& ica = *fit;

        // ICA.fit
        MNE_COMPARE(std::vector<std::string>(ica.info.ch_names.begin(), ica.info.ch_names.end()), strings_of(fitted["ch_names"]));
        // ICA.get_channel_types: the type of every fitted channel
        MNE_COMPARE(ica.get_channel_types(), strings_of(fitted["channel_types"]));
        MNE_COMPARE(ica.n_components, static_cast<int>(fitted["n_components"].to_integer()));
        MNE_COMPARE(ica.n_samples, static_cast<int>(fitted["n_samples"].to_integer()));
        MNE_COMPARE(ica.n_iter, static_cast<int>(fitted["n_iter"].to_integer()));
        MNE_VERIFY2(relative_error(ica.pre_whitener, vector_of(fitted["pre_whitener"])) < 1e-11, what);
        MNE_VERIFY2(relative_error(ica.pca_mean, vector_of(fitted["pca_mean"])) < 1e-10, what);
        MNE_VERIFY2(relative_error(ica.pca_explained_variance, vector_of(fitted["pca_explained_variance"])) < 1e-11, what);
        const double pcaError = relative_error(ica.pca_components.topRows(ica.n_components), matrix_of(fitted["pca_components"]));
        MNE_VERIFY2(pcaError < 1e-10, std::format("{}: pca_components {}", what, pcaError));
        const double unmixingError = relative_error(ica.unmixing_matrix, matrix_of(fitted["unmixing"]));
        const double mixingError = relative_error(ica.mixing_matrix, matrix_of(fitted["mixing"]));
        MNE_VERIFY2(unmixingError < 1e-10 && mixingError < 1e-10, std::format("{}: unmixing {} mixing {}", what, unmixingError, mixingError));

        // ICA.get_explained_variance_ratio
        Expected<std::map<std::string, double>> ratio = ica.get_explained_variance_ratio(m_info, m_filtered);
        MNE_VERIFY(ratio.has_value());
        for (const auto& [type, value] : expected["explained_variance"]["all"].to_object()) {
            MNE_VERIFY2(std::abs(ratio->at(std::string(type)) - value.to_double()) < 1e-11, std::format("{}: explained variance {}", what, type));
            Expected<std::map<std::string, double>> first = ica.get_explained_variance_ratio(m_info, m_filtered, {0}, {std::string(type)});
            MNE_VERIFY(first.has_value());
            MNE_VERIFY2(std::abs(first->at(std::string(type)) - expected["explained_variance"]["component_0"][type].to_double()) < 1e-11,
                        std::format("{}: explained variance of component 0, {}", what, type));
        }

        // ICA.get_sources
        Expected<MatrixXd> sources = ica.get_sources(m_info, m_data);
        MNE_VERIFY(sources.has_value());
        const int stride = static_cast<int>(m_oracle["stride"].to_integer());
        const MatrixXd strided = Eigen::Map<const MatrixXd, 0, Eigen::OuterStride<>>(sources->data(), sources->rows(), (sources->cols() + stride - 1) / stride,
                                                                                     Eigen::OuterStride<>(sources->rows() * stride));
        const double sourceError = relative_error(strided, matrix_of(expected["sources"]));
        MNE_VERIFY2(sourceError < 1e-10, std::format("{}: sources {}", what, sourceError));

        // ICA.find_bads_eog, ICA.find_bads_ecg (correlation and ctps), ICA.score_sources
        Expected<ICABads> eog = ica.find_bads_eog(m_info, m_data);
        MNE_VERIFY(eog.has_value());
        MNE_COMPARE(eog->indices, ints_of(expected["eog"]["indices"]));
        MNE_VERIFY2(relative_error(eog->scores.front(), vector_of(expected["eog"]["scores"])) < 1e-11, what);
        Expected<ICABads> ecg = ica.find_bads_ecg(m_info, m_data, {}, -1.0, "correlation");
        MNE_VERIFY(ecg.has_value());
        MNE_COMPARE(ecg->indices, ints_of(expected["ecg_correlation"]["indices"]));
        MNE_VERIFY2(relative_error(ecg->scores.front(), vector_of(expected["ecg_correlation"]["scores"])) < 1e-11, what);
        Expected<ICABads> ctps = ica.find_bads_ecg(m_info, m_data);
        MNE_VERIFY(ctps.has_value());
        MNE_COMPARE(ctps->indices, ints_of(expected["ecg_ctps"]["indices"]));
        const double ctpsError = relative_error(ctps->scores.front(), vector_of(expected["ecg_ctps"]["scores"]));
        MNE_VERIFY2(ctpsError < 1e-10, std::format("{}: ctps {}", what, ctpsError));
        for (const auto& [key, value] : expected["labels"].to_object()) {
            MNE_COMPARE(ica.labels.at(std::string(key)), ints_of(value));
        }
        Expected<VectorXd> scores = ica.score_sources(m_info, m_data, m_data.row(m_info.channelIndex("EOG 061")));
        MNE_VERIFY(scores.has_value());
        MNE_VERIFY2(relative_error(*scores, vector_of(expected["score_sources"])) < 1e-11, what);

        // What lands where: the topographies of the EOG and ECG components
        const int eogComponent = eog->indices.front();
        const int ecgComponent = ecg->indices.front();
        for (const std::string type : {"mag", "eeg"}) {
            MNE_COMPARE(largest(ica, eogComponent, type), strings_of(expected["eog_largest"][type]));
            MNE_COMPARE(largest(ica, ecgComponent, type), strings_of(expected["ecg_largest"][type]));
        }
        for (const std::string& name : largest(ica, eogComponent, "eeg")) {
            const int number = std::stoi(name.substr(4));
            MNE_VERIFY2(number <= 8, std::format("{}: the EOG component peaks on {}, not on a frontal electrode", what, name));
        }

        // ICA.apply with the EOG and ECG components removed
        const std::vector<int> removed = ints_of(expected["apply"]["exclude"]);
        Expected<MatrixXd> cleaned = ica.apply(m_info, m_data, removed);
        MNE_VERIFY(cleaned.has_value());
        const VectorXd sums = cleaned->rowwise().sum();
        const VectorXd squares = cleaned->rowwise().squaredNorm();
        const VectorXd expectedSums = vector_of(expected["apply"]["sum"]);
        const VectorXd expectedSquares = vector_of(expected["apply"]["sum_squares"]);
        for (Index k = 0; k < sums.size(); ++k) {
            // The sum relative to the scale of the channel, sqrt(n sum of squares)
            const double scale = std::sqrt(expectedSquares(k) * static_cast<double>(m_data.cols()));
            MNE_VERIFY2(std::abs(squares(k) - expectedSquares(k)) <= 1e-10 * expectedSquares(k) && std::abs(sums(k) - expectedSums(k)) <= 1e-10 * scale,
                        std::format("{}: apply of {}", what, m_info.ch_names[static_cast<std::size_t>(k)]));
        }
        for (const auto& [name, values] : expected["apply"]["traces"].to_object()) {
            const RowVectorXd row = cleaned->row(m_info.channelIndex(name));
            const VectorXd trace = Eigen::Map<const VectorXd, 0, Eigen::InnerStride<>>(row.data(), (row.size() + stride - 1) / stride, Eigen::InnerStride<>(stride));
            MNE_VERIFY2(relative_error(trace, vector_of(values)) < 1e-10, std::format("{}: apply trace {}", what, name));
        }
        ica.exclude = removed;
        MNE_VERIFY(ica.apply(m_info, m_data)->isApprox(*cleaned));
        MNE_VERIFY(ica.apply(m_info, m_data, std::nullopt, {0, 1})->allFinite());
        MNE_VERIFY(!ica.apply(m_info, m_data, std::nullopt, {99}).has_value());

        // mne.preprocessing.ica_find_ecg_events and ica_find_eog_events on the ECG and EOG sources
        MNE_COMPARE(ica_find_ecg_events(m_info.sfreq, m_first, sources->row(ecgComponent)), ints_of(expected["ecg_events"]));
        MNE_COMPARE(ica_find_eog_events(m_info.sfreq, m_first, sources->row(eogComponent)), ints_of(expected["eog_events"]));

        // The sensor-space view: sources = matUnmixing (data - vecMean)
        MatrixXd fittedRows(ica.info.nchan, m_data.cols());
        for (int k = 0; k < ica.info.nchan; ++k) {
            fittedRows.row(k) = m_data.row(m_info.channelIndex(ica.info.ch_names[static_cast<std::size_t>(k)]));
        }
        MNE_VERIFY(relative_error(ica.applyUnmixing(fittedRows), *sources) < 1e-9);
    }

    JSONDocument m_oracle;
    Info m_info;
    MatrixXd m_data;
    MatrixXd m_filtered;
    int m_first = 0;
};

MNE_TEST_MAIN(TestDspIcaPython,
              MNE_TEST(fastica_matchesMnePython),
              MNE_TEST(infomax_matchesMnePython),
              MNE_TEST(extendedInfomax_matchesMnePython),
              MNE_TEST(infomax_onWhitenedData),
              MNE_TEST(fit_rejectsBadInput),
              MNE_TEST(fit_choosesComponentsByVariance))
