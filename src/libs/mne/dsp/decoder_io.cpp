//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     decoder_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_csp(), read_spoc(), read_ssd(), read_xdawn_transformer() and their writers, after
 *           MNE-Python 1.13 (mne/decoding/base.py: _GEDTransformer.save and _read_ged).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "decoder_io.h"
#include "xdawn.h"

#include <mne/base/string_utils.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/hdf5_value.h>
#include <mne/ml/decoding/csp.h>
#include <mne/ml/decoding/spoc.h>
#include <mne/ml/decoding/ssd.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kTitle = "mnepython";

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::string(what)));
}

/** The saved attributes, after checking the keys MNE-Python's __setstate__ requires. */
Expected<H5ioValue> read_state(const std::filesystem::path& path, std::string_view type, std::initializer_list<std::string_view> required)
{
    auto state = read_h5io(path, kTitle);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (state->kind() != H5ioKind::Dict) {
        return damaged(std::format("{}: the \"mnepython\" data is not a dict of {} attributes", utf8_from_path(path.filename()), type));
    }
    std::string missing;
    for (const std::string_view key : required) {
        if (state->find(key) == nullptr) {
            missing += std::format("{}'{}'", missing.empty() ? "" : ", ", key);
        }
    }
    if (!missing.empty()) {
        return damaged(std::format("Cannot read file as type {}, it is missing required keys: [{}]", type, missing));
    }
    return state;
}

Expected<Eigen::MatrixXd> matrix_of(const H5ioValue& state, std::string_view key)
{
    const H5ioValue* value = state.find(key);
    if (value == nullptr || value->kind() != H5ioKind::Array) {
        return damaged(std::format("the decoder has no array {}", key));
    }
    return value->toMatrix();
}

Expected<Eigen::VectorXd> vector_of(const H5ioValue& state, std::string_view key)
{
    const H5ioValue* value = state.find(key);
    if (value == nullptr || value->isNone()) {
        return Eigen::VectorXd();
    }
    if (value->kind() != H5ioKind::Array) {
        return damaged(std::format("the decoder's {} is not an array", key));
    }
    return value->toVector();
}

std::int64_t integer_of(const H5ioValue& state, std::string_view key, std::int64_t fallback)
{
    const H5ioValue* value = state.find(key);
    return value == nullptr || value->isNone() ? fallback : value->toInteger();
}

std::string text_of(const H5ioValue& state, std::string_view key)
{
    const H5ioValue* value = state.find(key);
    return value != nullptr && value->kind() == H5ioKind::String ? value->text() : std::string();
}

/** The fitted filters_, patterns_, mean_, std_ and options of a CSP or SPoC. */
template<class Decoder>
Expected<Decoder> read_power_decoder(const std::filesystem::path& path, std::string_view type, std::initializer_list<std::string_view> required)
{
    auto state = read_state(path, type, required);
    if (!state) {
        return std::unexpected(state.error());
    }
    auto filters = matrix_of(*state, "filters_");
    auto patterns = matrix_of(*state, "patterns_");
    auto mean = vector_of(*state, "mean_");
    auto stddev = vector_of(*state, "std_");
    if (!filters || !patterns || !mean || !stddev) {
        return std::unexpected(!filters ? filters.error() : (!patterns ? patterns.error() : (!mean ? mean.error() : stddev.error())));
    }
    if (filters->rows() == 0 || filters->rows() != patterns->rows() || filters->cols() != patterns->cols()) {
        return damaged(std::format("{}: filters_ and patterns_ differ in shape", utf8_from_path(path.filename())));
    }
    const std::string into = text_of(*state, "transform_into");
    if (into != "average_power" && into != "csp_space") {
        return damaged(std::format("{}: transform_into is \"{}\"", utf8_from_path(path.filename()), into));
    }
    const H5ioValue* log = state->find("log");
    const bool useLog = log == nullptr || log->isNone() || log->toBool();
    const auto nComponents = static_cast<int>(integer_of(*state, "n_components", filters->rows()));
    const auto mode = into == "csp_space" ? Decoder::TransformMode::CspSpace : Decoder::TransformMode::AveragePower;
    try {
        return Decoder::fromDecomposition(*std::move(filters), *std::move(patterns), *std::move(mean), *std::move(stddev), nComponents, mode, useLog);
    } catch (const std::invalid_argument& error) {
        return damaged(std::format("{}: {}", utf8_from_path(path.filename()), error.what()));
    }
}

H5ioValue int64_array(const std::vector<std::int64_t>& values)
{
    return H5ioValue::array(HDF5Value::fromIntegers(values, {values.size()}));
}

H5ioValue identity_order(Eigen::Index n)
{
    std::vector<std::int64_t> order(static_cast<std::size_t>(n));
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = static_cast<std::int64_t>(i);
    }
    return int64_array(order);
}

/** The attributes of a CSP or SPoC, as MNE-Python's __getstate__() gives them for the default parameters. */
template<class Decoder>
H5ioValue power_decoder_state(const Decoder& decoder)
{
    const Eigen::MatrixXd& filters = decoder.allFilters();
    const bool power = decoder.transformMode() == Decoder::TransformMode::AveragePower;
    H5ioValue state = H5ioValue::dict();
    state.insert("cov_method_params", H5ioValue::none());
    state.insert("dec_type", H5ioValue::string("single"));
    state.insert("evals_", H5ioValue::vector(Eigen::VectorXd::Zero(filters.rows())));
    state.insert("filters_", H5ioValue::matrix(filters));
    state.insert("info", H5ioValue::none());
    // None is MNE-Python's default: the log of the band power, which csp_space requires
    state.insert("log", power && !decoder.usesLog() ? H5ioValue::boolean(false) : H5ioValue::none());
    if (power) {
        state.insert("mean_", H5ioValue::vector(decoder.mean()));
        state.insert("std_", H5ioValue::vector(decoder.stddev()));
    }
    state.insert("n_components", H5ioValue::integer(decoder.filters().rows()));
    state.insert("n_features_in_", H5ioValue::integer(filters.cols()));
    state.insert("patterns_", H5ioValue::matrix(decoder.allPatterns()));
    state.insert("rank", H5ioValue::none());
    state.insert("reg", H5ioValue::none());
    state.insert("sorter_", identity_order(filters.rows()));
    state.insert("transform_into", H5ioValue::string(power ? "average_power" : "csp_space"));
    return state;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<CSP> mne::read_csp(const std::filesystem::path& path)
{
    return read_power_decoder<CSP>(path, "CSP", {"component_order", "cov_est", "cov_method_params", "info", "log", "n_components", "norm_trace", "rank", "reg", "restr_type", "transform_into"});
}

//=============================================================================================================

Expected<void> mne::write_csp(const std::filesystem::path& path, const CSP& csp)
{
    if (!csp.isFitted()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "write_csp: the CSP is not fitted"));
    }
    H5ioValue state = power_decoder_state(csp);
    state.insert("classes_", H5ioValue::vector(Eigen::Vector2d(0.0, 1.0)));
    state.insert("component_order", H5ioValue::string("mutual_info"));
    state.insert("cov_est", H5ioValue::string("concat"));
    state.insert("norm_trace", H5ioValue::boolean(false));
    state.insert("restr_type", H5ioValue::string("restricting"));
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<SPoC> mne::read_spoc(const std::filesystem::path& path)
{
    return read_power_decoder<SPoC>(path, "SPoC", {"cov_method_params", "info", "log", "n_components", "rank", "reg", "restr_type", "transform_into"});
}

//=============================================================================================================

Expected<void> mne::write_spoc(const std::filesystem::path& path, const SPoC& spoc)
{
    if (!spoc.isFitted()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "write_spoc: the SPoC is not fitted"));
    }
    H5ioValue state = power_decoder_state(spoc);
    state.insert("component_order", H5ioValue::string("mutual_info"));
    state.insert("restr_type", H5ioValue::none());
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<SSD> mne::read_ssd(const std::filesystem::path& path)
{
    auto state = read_state(path, "SSD", {"cov_method_params", "filt_params_noise", "filt_params_signal", "info", "n_components", "n_fft", "picks", "rank", "reg", "restr_type", "return_filtered", "sort_by_spectral_ratio"});
    if (!state) {
        return std::unexpected(state.error());
    }
    auto filters = matrix_of(*state, "filters_");
    auto patterns = matrix_of(*state, "patterns_");
    auto eigenvalues = vector_of(*state, "evals_");
    auto picks = vector_of(*state, "picks_");
    if (!filters || !patterns || !eigenvalues || !picks) {
        return std::unexpected(!filters ? filters.error() : (!patterns ? patterns.error() : (!eigenvalues ? eigenvalues.error() : picks.error())));
    }
    if (filters->rows() == 0 || filters->rows() != patterns->rows() || filters->cols() != patterns->cols()) {
        return damaged(std::format("{}: filters_ and patterns_ differ in shape", utf8_from_path(path.filename())));
    }
    // MNE-CPP's SSD transforms the channels it is given; MNE-Python's picks first
    bool allChannels = picks->size() == filters->cols();
    for (Eigen::Index i = 0; allChannels && i < picks->size(); ++i) {
        allChannels = (*picks)(i) == static_cast<double>(i);
    }
    if (!allChannels) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("read_ssd: {} was fitted on a subset of the channels (picks); pick them before transforming", utf8_from_path(path.filename()))));
    }
    if (const H5ioValue* filtered = state->find("return_filtered"); filtered != nullptr && filtered->toBool()) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("read_ssd: {} band-pass filters in transform (return_filtered), which MNE-CPP's SSD does not", utf8_from_path(path.filename()))));
    }
    const auto band = [&state](std::string_view key, std::string_view edge) {
        const H5ioValue* params = state->find(key);
        const H5ioValue* value = params != nullptr ? params->find(edge) : nullptr;
        return value != nullptr && !value->isNone() ? value->toDouble() : std::nan("");
    };
    const H5ioValue* sfreq = state->find("sfreq_");
    Eigen::Vector<double, 5> bands;
    bands << (sfreq != nullptr ? sfreq->toDouble() : std::nan("")), band("filt_params_signal", "l_freq"), band("filt_params_signal", "h_freq"), band("filt_params_noise", "l_freq"), band("filt_params_noise", "h_freq");
    const auto nComponents = static_cast<int>(integer_of(*state, "n_components", filters->rows()));
    return SSD::fromDecomposition(*std::move(filters), *std::move(patterns), *std::move(eigenvalues), nComponents, bands);
}

//=============================================================================================================

Expected<void> mne::write_ssd(const std::filesystem::path& path, const SSD& ssd)
{
    if (!ssd.isFitted()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "write_ssd: the SSD is not fitted"));
    }
    const Eigen::MatrixXd& filters = ssd.allFilters();
    const Eigen::Vector<double, 5>& bands = ssd.bands();
    const auto params = [](double low, double high) {
        H5ioValue p = H5ioValue::dict();
        p.insert("l_freq", H5ioValue::real(low));
        p.insert("h_freq", H5ioValue::real(high));
        return p;
    };
    const auto pair = [](double low, double high) {
        H5ioValue t = H5ioValue::tuple();
        t.append(H5ioValue::real(low));
        t.append(H5ioValue::real(high));
        return t;
    };
    H5ioValue state = H5ioValue::dict();
    state.insert("cov_method_params", H5ioValue::none());
    state.insert("dec_type", H5ioValue::string("single"));
    state.insert("evals_", H5ioValue::vector(ssd.eigenvalues().size() == filters.rows() ? ssd.eigenvalues() : Eigen::VectorXd::Zero(filters.rows())));
    state.insert("filt_params_noise", params(bands(3), bands(4)));
    state.insert("filt_params_signal", params(bands(1), bands(2)));
    state.insert("filters_", H5ioValue::matrix(filters));
    state.insert("freqs_noise_", pair(bands(3), bands(4)));
    state.insert("freqs_signal_", pair(bands(1), bands(2)));
    state.insert("info", H5ioValue::none());
    state.insert("n_components", H5ioValue::integer(ssd.filters().rows()));
    state.insert("n_fft", H5ioValue::none());
    state.insert("n_fft_", H5ioValue::integer(static_cast<std::int64_t>(bands(0))));
    state.insert("patterns_", H5ioValue::matrix(ssd.allPatterns()));
    state.insert("picks", H5ioValue::none());
    state.insert("picks_", identity_order(filters.cols()));
    state.insert("rank", H5ioValue::none());
    state.insert("reg", H5ioValue::none());
    state.insert("restr_type", H5ioValue::string("whitening"));
    state.insert("return_filtered", H5ioValue::boolean(false));
    state.insert("sfreq_", H5ioValue::real(bands(0)));
    state.insert("sort_by_spectral_ratio", H5ioValue::boolean(false));
    state.insert("sorter_", identity_order(filters.rows()));
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<XdawnTransformer> mne::read_xdawn_transformer(const std::filesystem::path& path)
{
    auto state = read_state(path, "XdawnTransformer", {"cov_method_params", "info", "n_components", "rank", "reg", "restr_type", "signal_cov"});
    if (!state) {
        return std::unexpected(state.error());
    }
    const H5ioValue* filters = state->find("filters_");
    const H5ioValue* patterns = state->find("patterns_");
    if (filters == nullptr || patterns == nullptr || filters->kind() != H5ioKind::Array || patterns->kind() != H5ioKind::Array) {
        return damaged(std::format("{}: no filters_ and patterns_", utf8_from_path(path.filename())));
    }
    const std::vector<std::uint64_t>& shape = filters->array().shape();
    auto f = filters->array().toDoubles();
    auto p = patterns->array().toDoubles();
    if (shape.size() != 3 || patterns->array().shape() != shape || !f || !p) {
        return damaged(std::format("{}: filters_ and patterns_ are not (classes, components, channels) arrays of one shape", utf8_from_path(path.filename())));
    }
    auto classes = vector_of(*state, "classes_");
    auto eigenvalues = matrix_of(*state, "evals_");
    if (!classes || !eigenvalues) {
        return std::unexpected(!classes ? classes.error() : eigenvalues.error());
    }
    const auto nClasses = static_cast<Eigen::Index>(shape[0]);
    const auto nEvecs = static_cast<Eigen::Index>(shape[1]);
    const auto nChannels = static_cast<Eigen::Index>(shape[2]);
    XdawnTransformer out;
    out.nComponents = static_cast<int>(integer_of(*state, "n_components", 2));
    out.matEigenvalues = *std::move(eigenvalues);
    out.vecClasses = *std::move(classes);
    for (Eigen::Index c = 0; c < nClasses; ++c) {
        Xdawn x;
        x.matFilters.resize(nChannels, nEvecs);
        x.matPatterns.resize(nChannels, nEvecs);
        for (Eigen::Index e = 0; e < nEvecs; ++e) {
            for (Eigen::Index ch = 0; ch < nChannels; ++ch) {
                const auto at = static_cast<std::size_t>((c * nEvecs + e) * nChannels + ch);
                x.matFilters(ch, e) = (*f)[at];
                x.matPatterns(ch, e) = (*p)[at];
            }
        }
        x.iTargetEvent = c < out.vecClasses.size() ? static_cast<int>(std::lround(out.vecClasses(c))) : static_cast<int>(c);
        x.bValid = true;
        out.classXdawns.push_back(std::move(x));
    }
    return out;
}

//=============================================================================================================

Expected<void> mne::write_xdawn_transformer(const std::filesystem::path& path, const XdawnTransformer& xdawn)
{
    if (xdawn.classXdawns.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "write_xdawn_transformer: no classes"));
    }
    const Eigen::Index nChannels = xdawn.classXdawns.front().matFilters.rows();
    const Eigen::Index nEvecs = xdawn.classXdawns.front().matFilters.cols();
    const auto nClasses = static_cast<Eigen::Index>(xdawn.classXdawns.size());
    std::vector<double> filters;
    std::vector<double> patterns;
    for (const Xdawn& x : xdawn.classXdawns) {
        if (x.matFilters.rows() != nChannels || x.matFilters.cols() != nEvecs || x.matPatterns.rows() != nChannels || x.matPatterns.cols() != nEvecs) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, "write_xdawn_transformer: the classes differ in channels or components"));
        }
        for (Eigen::Index e = 0; e < nEvecs; ++e) {
            for (Eigen::Index ch = 0; ch < nChannels; ++ch) {
                filters.push_back(x.matFilters(ch, e));
                patterns.push_back(x.matPatterns(ch, e));
            }
        }
    }
    const std::vector<std::uint64_t> shape = {static_cast<std::uint64_t>(nClasses), static_cast<std::uint64_t>(nEvecs), static_cast<std::uint64_t>(nChannels)};
    Eigen::VectorXd classes = xdawn.vecClasses;
    if (classes.size() != nClasses) {
        classes.resize(nClasses);
        for (Eigen::Index c = 0; c < nClasses; ++c) {
            classes(c) = xdawn.classXdawns[static_cast<std::size_t>(c)].iTargetEvent;
        }
    }
    std::vector<std::int64_t> sorter;
    for (Eigen::Index c = 0; c < nClasses; ++c) {
        for (Eigen::Index e = 0; e < nEvecs; ++e) {
            sorter.push_back(e);
        }
    }
    const bool eigenvaluesFit = xdawn.matEigenvalues.rows() == nClasses && xdawn.matEigenvalues.cols() == nEvecs;
    H5ioValue state = H5ioValue::dict();
    state.insert("classes_", H5ioValue::vector(classes));
    state.insert("cov_method_params", H5ioValue::none());
    state.insert("dec_type", H5ioValue::string("multi"));
    state.insert("evals_", H5ioValue::matrix(eigenvaluesFit ? xdawn.matEigenvalues : Eigen::MatrixXd::Zero(nClasses, nEvecs)));
    state.insert("filters_", H5ioValue::array(HDF5Value::fromFloats(std::move(filters), shape)));
    state.insert("info", H5ioValue::none());
    state.insert("n_components", H5ioValue::integer(xdawn.nComponents));
    state.insert("n_features_in_", H5ioValue::integer(nChannels));
    state.insert("patterns_", H5ioValue::array(HDF5Value::fromFloats(std::move(patterns), shape)));
    state.insert("rank", H5ioValue::string("full"));
    state.insert("reg", H5ioValue::none());
    state.insert("restr_type", H5ioValue::none());
    state.insert("signal_cov", H5ioValue::none());
    state.insert("sorter_", H5ioValue::array(HDF5Value::fromIntegers(std::move(sorter), {shape[0], shape[1]})));
    return write_h5io(path, state, kTitle);
}
