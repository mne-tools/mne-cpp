//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     beamformer_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_beamformer() and write_beamformer(), after MNE-Python 1.13
 *           (mne/beamformer/_compute_beamformer.py: Beamformer.save, read_beamformer).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "beamformer_io.h"

#include <mne/base/string_utils.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstdint>
#include <format>
#include <functional>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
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

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

const H5ioValue* member(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = dict.find(key);
    return value == nullptr || value->isNone() ? nullptr : value;
}

std::string text_of(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = member(dict, key);
    return value != nullptr && value->kind() == H5ioKind::String ? value->text() : std::string();
}

/** The values and shape of an array that MNE-Python may store complex; the imaginary parts are empty for a real one. */
struct ArrayValues
{
    std::vector<double> real;
    std::vector<double> imag;
    std::vector<std::uint64_t> shape;
};

/** The values of an array, complex ones with their imaginary parts unless all of them are 0. */
Expected<ArrayValues> array_of(const H5ioValue& value, const std::filesystem::path& path, std::string_view key)
{
    if (value.kind() != H5ioKind::Array) {
        return damaged(path, std::format("{} is not an array", key));
    }
    const HDF5Value& array = value.array();
    ArrayValues values;
    values.shape = array.shape();
    if (array.kind() == HDF5ValueKind::Complex) {
        bool imaginary = false;
        for (const std::complex<double> v : array.complexes()) {
            values.real.push_back(v.real());
            values.imag.push_back(v.imag());
            imaginary |= v.imag() != 0.0;
        }
        if (!imaginary) {
            values.imag.clear();
        }
        return values;
    }
    auto doubles = array.toDoubles();
    if (!doubles) {
        return damaged(path, std::format("{} is not numeric", key));
    }
    values.real = *std::move(doubles);
    return values;
}

/** The real values and shape of an array that MNE-Python may store complex; Unsupported if it is complex. */
Expected<std::pair<std::vector<double>, std::vector<std::uint64_t>>> real_array(const H5ioValue& value, const std::filesystem::path& path, std::string_view key)
{
    Expected<ArrayValues> values = array_of(value, path, key);
    if (!values) {
        return std::unexpected(values.error());
    }
    if (!values->imag.empty()) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: {} is complex; MNE-CPP's beamformers are real (real_filter=True)", utf8_from_path(path.filename()), key)));
    }
    return std::pair(std::move(values->real), std::move(values->shape));
}

Eigen::MatrixXd matrix_from(const double* values, Eigen::Index rows, Eigen::Index cols)
{
    Eigen::MatrixXd m(rows, cols);
    for (Eigen::Index r = 0; r < rows; ++r) {
        for (Eigen::Index c = 0; c < cols; ++c) {
            m(r, c) = values[r * cols + c];
        }
    }
    return m;
}

/** A square matrix of a key, or an empty one when it is None. */
Expected<Eigen::MatrixXd> optional_matrix(const H5ioValue& state, const std::filesystem::path& path, std::string_view key)
{
    const H5ioValue* value = member(state, key);
    if (value == nullptr) {
        return Eigen::MatrixXd();
    }
    auto array = real_array(*value, path, key);
    if (!array) {
        return std::unexpected(array.error());
    }
    const auto& [values, shape] = *array;
    if (shape.size() != 2 || values.size() != shape[0] * shape[1]) {
        return damaged(path, std::format("{} is not a matrix", key));
    }
    return matrix_from(values.data(), static_cast<Eigen::Index>(shape[0]), static_cast<Eigen::Index>(shape[1]));
}

BeamformerWeightNorm weight_norm_of(std::string_view name)
{
    if (name == "unit-noise-gain") {
        return BeamformerWeightNorm::UnitNoiseGain;
    }
    if (name == "nai") {
        return BeamformerWeightNorm::NAI;
    }
    if (name == "unit-noise-gain-invariant") {
        return BeamformerWeightNorm::UnitNoiseGainInv;
    }
    return BeamformerWeightNorm::None;
}

H5ioValue weight_norm_value(BeamformerWeightNorm norm)
{
    switch (norm) {
        case BeamformerWeightNorm::UnitNoiseGain:
            return H5ioValue::string("unit-noise-gain");
        case BeamformerWeightNorm::NAI:
            return H5ioValue::string("nai");
        case BeamformerWeightNorm::UnitNoiseGainInv:
            return H5ioValue::string("unit-noise-gain-invariant");
        default:
            return H5ioValue::none();
    }
}

BeamformerPickOri pick_ori_of(std::string_view name)
{
    if (name == "normal") {
        return BeamformerPickOri::Normal;
    }
    if (name == "max-power") {
        return BeamformerPickOri::MaxPower;
    }
    if (name == "vector") {
        return BeamformerPickOri::Vector;
    }
    return BeamformerPickOri::None;
}

H5ioValue pick_ori_value(BeamformerPickOri ori)
{
    switch (ori) {
        case BeamformerPickOri::Normal:
            return H5ioValue::string("normal");
        case BeamformerPickOri::MaxPower:
            return H5ioValue::string("max-power");
        case BeamformerPickOri::Vector:
            return H5ioValue::string("vector");
        default:
            return H5ioValue::none();
    }
}

H5ioValue matrix_value(const Eigen::MatrixXd& m)
{
    return m.size() == 0 ? H5ioValue::none() : H5ioValue::matrix(m);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Beamformer> mne::read_beamformer(const std::filesystem::path& path)
{
    auto state = read_h5io(path, "mnepython");
    if (!state) {
        return std::unexpected(state.error());
    }
    const H5ioValue* weights = state->kind() == H5ioKind::Dict ? member(*state, "weights") : nullptr;
    const H5ioValue* names = state->kind() == H5ioKind::Dict ? member(*state, "ch_names") : nullptr;
    const H5ioValue* vertices = state->kind() == H5ioKind::Dict ? member(*state, "vertices") : nullptr;
    const std::string kind = state->kind() == H5ioKind::Dict ? text_of(*state, "kind") : std::string();
    if (weights == nullptr || names == nullptr || vertices == nullptr || (kind != "LCMV" && kind != "DICS")) {
        return damaged(path, "it is not an LCMV or DICS beamformer (kind, weights, ch_names, vertices)");
    }
    Beamformer filters;
    filters.kind = kind;
    for (const H5ioValue& name : names->elements()) {
        filters.chNames.push_back(name.text());
    }
    const auto nCh = static_cast<Eigen::Index>(filters.chNames.size());

    // Complex weights (MNE-Python's make_lcmv with pick_ori="max-power" and a unit-noise-gain weight normalization)
    // are kept as they are, for their metadata: MNE-CPP applies real filters only
    auto w = array_of(*weights, path, "weights");
    if (!w) {
        return std::unexpected(w.error());
    }
    const std::vector<std::uint64_t>& wShape = w->shape;
    const bool perFrequency = wShape.size() == 3;
    if ((wShape.size() != 2 && !perFrequency) || wShape.back() != static_cast<std::uint64_t>(nCh) || w->real.size() != std::accumulate(wShape.begin(), wShape.end(), std::uint64_t{1}, std::multiplies<>())) {
        return damaged(path, "the weights do not match the channels");
    }
    const std::uint64_t nFreqs = perFrequency ? wShape[0] : 1;
    const auto rows = static_cast<Eigen::Index>(wShape[wShape.size() - 2]);
    for (std::uint64_t f = 0; f < nFreqs; ++f) {
        const std::uint64_t offset = f * static_cast<std::uint64_t>(rows * nCh);
        if (w->imag.empty()) {
            filters.weights.push_back(matrix_from(w->real.data() + offset, rows, nCh));
        } else {
            Eigen::MatrixXcd complex(rows, nCh);
            complex.real() = matrix_from(w->real.data() + offset, rows, nCh);
            complex.imag() = matrix_from(w->imag.data() + offset, rows, nCh);
            filters.complexWeights.push_back(std::move(complex));
        }
    }

    auto whitener = optional_matrix(*state, path, "whitener");
    auto proj = optional_matrix(*state, path, "proj");
    if (!whitener || !proj) {
        return std::unexpected(!whitener ? whitener.error() : proj.error());
    }
    filters.whitener = *std::move(whitener);
    filters.proj = *std::move(proj);

    // One array (filters of MNE-Python before 0.21) or one per source space
    std::vector<const H5ioValue*> spaces;
    if (vertices->kind() == H5ioKind::Array) {
        spaces.push_back(vertices);
    } else {
        for (const H5ioValue& space : vertices->elements()) {
            spaces.push_back(&space);
        }
    }
    for (const H5ioValue* space : spaces) {
        const std::vector<double> v = space->array().toDoubles().value_or(std::vector<double>());
        for (const double vertex : v) {
            filters.vertices.emplace_back(static_cast<int>(vertex));
        }
        filters.spaceSizes.push_back(static_cast<int>(v.size()));
    }
    filters.srcType = text_of(*state, "src_type");
    filters.subject = text_of(*state, "subject");
    if ((filters.srcType == "surface" || filters.srcType == "mixed" || filters.srcType.empty()) && filters.spaceSizes.size() >= 2) {
        filters.nVerticesLh = filters.spaceSizes.front();
    }
    const H5ioValue* freeOri = member(*state, "is_free_ori");
    filters.isFreOri = freeOri != nullptr && freeOri->toBool();
    const H5ioValue* nSources = member(*state, "n_sources");
    filters.nSourcesTotal = nSources != nullptr ? static_cast<int>(nSources->toInteger()) : static_cast<int>(filters.vertices.size());
    if (rows != static_cast<Eigen::Index>(filters.nSourcesTotal) * filters.nOrient() || filters.nSourcesTotal != static_cast<int>(filters.vertices.size())) {
        return damaged(path, "the weights do not match the sources and their orientations");
    }
    filters.pickOri = pick_ori_of(text_of(*state, "pick_ori"));
    filters.weightNorm = weight_norm_of(text_of(*state, "weight_norm"));
    filters.inversion = text_of(*state, "inversion") == "single" ? BeamformerInversion::Single : BeamformerInversion::Matrix;
    const H5ioValue* rank = member(*state, "rank");
    filters.rank = rank != nullptr && rank->kind() != H5ioKind::Dict ? static_cast<int>(rank->toInteger()) : 0;

    if (const H5ioValue* nn = member(*state, "source_nn")) {
        auto a = real_array(*nn, path, "source_nn");
        if (!a || a->second.size() != 2 || a->second[1] != 3 || a->first.size() != a->second[0] * 3) {
            return damaged(path, "source_nn is not n x 3");
        }
        filters.sourceNn = matrix_from(a->first.data(), static_cast<Eigen::Index>(a->second[0]), 3).cast<float>();
    }
    // max_power_ori: (n_sources, 3) for LCMV, (n_freqs, n_sources, 3) for DICS, of which MNE-CPP keeps the first
    // (complex with complex weights: left out, as they are)
    if (const H5ioValue* mpo = member(*state, "max_power_ori")) {
        auto a = array_of(*mpo, path, "max_power_ori");
        if (!a) {
            return std::unexpected(a.error());
        }
        if (a->imag.empty() && a->shape.size() >= 2 && a->shape.back() == 3 && a->real.size() >= a->shape[a->shape.size() - 2] * 3) {
            filters.maxPowerOri = matrix_from(a->real.data(), static_cast<Eigen::Index>(a->shape[a->shape.size() - 2]), 3);
        }
    }
    // The frequencies of a DICS filter are those of its CSD (the mean of a frequency bin)
    if (const H5ioValue* csd = member(*state, "csd")) {
        if (const H5ioValue* frequencies = member(*csd, "frequencies")) {
            std::vector<double> freqs;
            if (frequencies->kind() == H5ioKind::Array) {
                freqs = frequencies->array().toDoubles().value_or(std::vector<double>());
            } else {
                for (const H5ioValue& f : frequencies->elements()) {
                    if (f.kind() == H5ioKind::List || f.kind() == H5ioKind::Tuple) {
                        double sum = 0.0;
                        for (const H5ioValue& g : f.elements()) {
                            sum += g.toDouble();
                        }
                        freqs.push_back(f.elements().empty() ? 0.0 : sum / static_cast<double>(f.elements().size()));
                    } else {
                        freqs.push_back(f.toDouble());
                    }
                }
            }
            filters.frequencies = Eigen::Map<const Eigen::VectorXd>(freqs.data(), static_cast<Eigen::Index>(freqs.size()));
        }
    }
    return filters;
}

//=============================================================================================================

Expected<void> mne::write_beamformer(const std::filesystem::path& path, const Beamformer& filters)
{
    const auto nCh = static_cast<Eigen::Index>(filters.chNames.size());
    const Eigen::Index rows = static_cast<Eigen::Index>(filters.vertices.size()) * filters.nOrient();
    if ((filters.kind != "LCMV" && filters.kind != "DICS") || filters.weights.empty() || (filters.kind == "LCMV" && filters.weights.size() != 1)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "the filter is not an LCMV (one weight matrix) or DICS beamformer"));
    }
    for (const Eigen::MatrixXd& w : filters.weights) {
        if (w.rows() != rows || w.cols() != nCh) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("the weights are {} x {} for {} sources and {} channels", w.rows(), w.cols(), rows, nCh)));
        }
    }
    std::vector<int> sizes = filters.spaceSizes;
    if (sizes.empty()) {
        if (filters.nVerticesLh >= 0 && filters.nVerticesLh <= std::ssize(filters.vertices)) {
            sizes = {filters.nVerticesLh, static_cast<int>(filters.vertices.size()) - filters.nVerticesLh};
        } else {
            sizes = {static_cast<int>(filters.vertices.size())};
        }
    }
    if (std::accumulate(sizes.begin(), sizes.end(), std::size_t{0}) != filters.vertices.size()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "the source spaces do not hold the vertices"));
    }

    H5ioValue state = H5ioValue::dict();
    H5ioValue names = H5ioValue::list();
    for (const std::string& name : filters.chNames) {
        names.append(H5ioValue::string(name));
    }
    state.insert("ch_names", std::move(names));
    state.insert("inversion", H5ioValue::string(filters.inversion == BeamformerInversion::Single ? "single" : "matrix"));
    state.insert("is_free_ori", H5ioValue::boolean(filters.isFreOri));
    state.insert("is_ssp", H5ioValue::boolean(true));
    state.insert("kind", H5ioValue::string(filters.kind));
    if (filters.maxPowerOri.rows() == static_cast<Eigen::Index>(filters.vertices.size()) && filters.maxPowerOri.size() > 0 && (filters.kind == "LCMV" || filters.weights.size() == 1)) {
        std::vector<double> values;
        for (Eigen::Index r = 0; r < filters.maxPowerOri.rows(); ++r) {
            for (Eigen::Index c = 0; c < 3; ++c) {
                values.push_back(filters.maxPowerOri(r, c));
            }
        }
        std::vector<std::uint64_t> shape{static_cast<std::uint64_t>(filters.maxPowerOri.rows()), 3};
        if (filters.kind == "DICS") {
            shape.insert(shape.begin(), 1);
        }
        state.insert("max_power_ori", H5ioValue::array(HDF5Value::fromFloats(std::move(values), std::move(shape))));
    } else {
        state.insert("max_power_ori", H5ioValue::none());
    }
    state.insert("n_sources", H5ioValue::integer(static_cast<std::int64_t>(filters.vertices.size())));
    state.insert("pick_ori", pick_ori_value(filters.pickOri));
    state.insert("proj", filters.proj.size() > 0 ? H5ioValue::matrix(filters.proj) : H5ioValue::matrix(Eigen::MatrixXd::Identity(nCh, nCh)));
    if (filters.kind == "LCMV") {
        state.insert("rank", H5ioValue::integer(filters.rank));
    }
    state.insert("source_nn", H5ioValue::matrix(filters.sourceNn.cast<double>()));
    state.insert("src_type", H5ioValue::string(filters.srcType.empty() ? (sizes.size() == 2 ? "surface" : "volume") : filters.srcType));
    state.insert("subject", filters.subject.empty() ? H5ioValue::none() : H5ioValue::string(filters.subject));
    H5ioValue spaces = H5ioValue::list();
    std::size_t offset = 0;
    for (const int n : sizes) {
        std::vector<std::int64_t> v;
        for (std::size_t i = offset; i < offset + static_cast<std::size_t>(n); ++i) {
            v.push_back(filters.vertices[i].value());
        }
        offset += static_cast<std::size_t>(n);
        spaces.append(H5ioValue::array(HDF5Value::fromIntegers(v, {v.size()})));
    }
    state.insert("vertices", std::move(spaces));
    state.insert("weight_norm", weight_norm_value(filters.weightNorm));
    if (filters.kind == "LCMV") {
        state.insert("weights", H5ioValue::matrix(filters.weights.front()));
    } else {
        std::vector<double> values;
        for (const Eigen::MatrixXd& w : filters.weights) {
            for (Eigen::Index r = 0; r < w.rows(); ++r) {
                for (Eigen::Index c = 0; c < w.cols(); ++c) {
                    values.push_back(w(r, c));
                }
            }
        }
        state.insert("weights", H5ioValue::array(HDF5Value::fromFloats(std::move(values), {filters.weights.size(), static_cast<std::uint64_t>(rows), static_cast<std::uint64_t>(nCh)})));
    }
    state.insert("whitener", matrix_value(filters.whitener));
    return write_h5io(path, state, "mnepython");
}
