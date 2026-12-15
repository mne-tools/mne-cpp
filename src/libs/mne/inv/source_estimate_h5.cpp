//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_estimate_h5.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_source_estimate_h5() and write_source_estimate_h5(), after MNE-Python 1.13
 *           (mne/source_estimate.py: read_source_estimate and _BaseSourceEstimate.save).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_estimate_h5.h"

#include <mne/base/string_utils.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <format>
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

constexpr std::string_view kTitle = "mnepython";

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

SourceSpaceType space_type_of(std::string_view name)
{
    if (name == "volume") {
        return SourceSpaceType::Volume;
    }
    if (name == "mixed") {
        return SourceSpaceType::Mixed;
    }
    if (name == "discrete") {
        return SourceSpaceType::Discrete;
    }
    return SourceSpaceType::Surface;
}

std::string_view name_of(SourceSpaceType type)
{
    switch (type) {
        case SourceSpaceType::Volume:
            return "volume";
        case SourceSpaceType::Mixed:
            return "mixed";
        case SourceSpaceType::Discrete:
            return "discrete";
        default:
            return "surface";
    }
}

/** The vertex numbers of one source space. */
Expected<std::vector<std::int64_t>> vertices_of(const H5ioValue& array, const std::filesystem::path& path)
{
    if (array.kind() != H5ioKind::Array) {
        return damaged(path, "the vertices are not arrays");
    }
    if (!array.array().integers().empty() || array.array().size() == 0) {
        return array.array().integers();
    }
    auto values = array.array().toDoubles();
    if (!values) {
        return damaged(path, "the vertices are not numbers");
    }
    return std::vector<std::int64_t>(values->begin(), values->end());
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<SourceEstimate> mne::read_source_estimate_h5(const std::filesystem::path& path)
{
    auto state = read_h5io(path, kTitle);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (state->kind() != H5ioKind::Dict) {
        return damaged(path, "the \"mnepython\" data is not a source estimate");
    }
    const H5ioValue* data = state->find("data");
    const H5ioValue* vertices = state->find("vertices");
    const H5ioValue* tmin = state->find("tmin");
    const H5ioValue* tstep = state->find("tstep");
    if (data == nullptr || vertices == nullptr || tmin == nullptr || tstep == nullptr || data->kind() != H5ioKind::Array) {
        return damaged(path, "a source estimate needs data, vertices, tmin and tstep");
    }
    const H5ioValue* srcType = state->find("src_type");
    const SourceSpaceType type = srcType != nullptr && srcType->kind() == H5ioKind::String ? space_type_of(srcType->text()) : SourceSpaceType::Surface;

    // One array (estimates of MNE-Python before 0.21) or a list of one array per source space
    std::vector<std::vector<std::int64_t>> spaces;
    if (vertices->kind() == H5ioKind::Array) {
        auto v = vertices_of(*vertices, path);
        if (!v) {
            return std::unexpected(v.error());
        }
        spaces.push_back(*std::move(v));
    } else {
        for (const H5ioValue& element : vertices->elements()) {
            auto v = vertices_of(element, path);
            if (!v) {
                return std::unexpected(v.error());
            }
            spaces.push_back(*std::move(v));
        }
    }
    std::size_t nVertices = 0;
    for (const auto& space : spaces) {
        nVertices += space.size();
    }

    const HDF5Value& array = data->array();
    if (array.kind() == HDF5ValueKind::Complex) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: complex source estimates are not supported", utf8_from_path(path.filename()))));
    }
    auto values = array.toDoubles();
    const std::vector<std::uint64_t>& shape = array.shape();
    const bool vector = shape.size() == 3 && shape[1] == 3;
    if (!values || !(shape.size() == 2 || vector) || shape[0] != nVertices) {
        return damaged(path, std::format("the data do not match the {} vertices", nVertices));
    }
    const auto rowsPerVertex = static_cast<Eigen::Index>(vector ? 3 : 1);
    const auto rows = static_cast<Eigen::Index>(nVertices) * rowsPerVertex;
    const auto cols = static_cast<Eigen::Index>(shape.back());

    // The rows in C order, then each space's vertices sorted with their rows (not for a volume estimate)
    std::vector<std::size_t> order(nVertices);
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::vector<std::int64_t> sorted;
    sorted.reserve(nVertices);
    std::size_t offset = 0;
    for (const auto& space : spaces) {
        std::vector<std::size_t> idx(space.size());
        std::iota(idx.begin(), idx.end(), std::size_t{0});
        if (type != SourceSpaceType::Volume) {
            std::stable_sort(idx.begin(), idx.end(), [&space](std::size_t a, std::size_t b) { return space[a] < space[b]; });
        }
        for (std::size_t i = 0; i < idx.size(); ++i) {
            order[offset + i] = offset + idx[i];
            sorted.push_back(space[idx[i]]);
        }
        offset += space.size();
    }

    SourceEstimate stc;
    stc.data.resize(rows, cols);
    for (std::size_t v = 0; v < nVertices; ++v) {
        for (Eigen::Index k = 0; k < rowsPerVertex; ++k) {
            const auto from = static_cast<Eigen::Index>(order[v]) * rowsPerVertex + k;
            for (Eigen::Index t = 0; t < cols; ++t) {
                stc.data(static_cast<Eigen::Index>(v) * rowsPerVertex + k, t) = (*values)[static_cast<std::size_t>(from * cols + t)];
            }
        }
    }
    for (const std::int64_t vertex : sorted) {
        stc.vertices.emplace_back(static_cast<int>(vertex));
    }
    stc.tmin = static_cast<float>(tmin->toDouble());
    stc.tstep = static_cast<float>(tstep->toDouble());
    stc.times.resize(cols);
    for (Eigen::Index i = 0; i < cols; ++i) {
        stc.times[i] = stc.tmin + static_cast<float>(i) * stc.tstep;
    }
    for (const auto& space : spaces) {
        stc.spaceSizes.push_back(static_cast<int>(space.size()));
    }
    stc.sourceSpaceType = type;
    if ((type == SourceSpaceType::Surface || type == SourceSpaceType::Mixed) && spaces.size() >= 2) {
        stc.nVerticesLh = stc.spaceSizes.front();
    }
    if (vector) {
        stc.orientationType = SourceOrientation::Free;
    }
    if (const H5ioValue* subject = state->find("subject"); subject != nullptr && subject->kind() == H5ioKind::String) {
        stc.subject = subject->text();
    }
    return stc;
}

//=============================================================================================================

Expected<void> mne::write_source_estimate_h5(const std::filesystem::path& path, const SourceEstimate& stc)
{
    const auto nVertices = static_cast<Eigen::Index>(stc.vertices.size());
    const bool vector = nVertices > 0 && stc.data.rows() == 3 * nVertices;
    if (!vector && stc.data.rows() != nVertices) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("the data have {} rows for {} vertices", stc.data.rows(), nVertices)));
    }
    SourceSpaceType type = stc.sourceSpaceType;
    if (type == SourceSpaceType::Unknown) {
        type = stc.nVerticesLh >= 0 || stc.spaceSizes.size() == 2 ? SourceSpaceType::Surface : SourceSpaceType::Volume;
    }
    std::vector<int> sizes = stc.spaceSizes;
    if (sizes.empty()) {
        if (type == SourceSpaceType::Surface && stc.nVerticesLh >= 0 && stc.nVerticesLh <= nVertices) {
            sizes = {stc.nVerticesLh, static_cast<int>(nVertices) - stc.nVerticesLh};
        } else if (type == SourceSpaceType::Volume || type == SourceSpaceType::Discrete) {
            sizes = {static_cast<int>(nVertices)};
        }
    }
    if (sizes.empty() || std::any_of(sizes.begin(), sizes.end(), [](int n) { return n < 0; }) || std::accumulate(sizes.begin(), sizes.end(), Eigen::Index{0}) != nVertices || (type == SourceSpaceType::Surface && sizes.size() != 2) || (type == SourceSpaceType::Mixed && sizes.size() < 3)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("the {} vertices cannot be split into the source spaces of a {} estimate", nVertices, name_of(type))));
    }

    H5ioValue spaces = H5ioValue::list();
    std::size_t offset = 0;
    for (const int n : sizes) {
        std::vector<std::int64_t> v;
        for (std::size_t i = offset; i < offset + static_cast<std::size_t>(n); ++i) {
            v.push_back(stc.vertices[i].value());
        }
        offset += static_cast<std::size_t>(n);
        spaces.append(H5ioValue::array(HDF5Value::fromIntegers(v, {v.size()})));
    }
    std::vector<double> values;
    values.reserve(static_cast<std::size_t>(stc.data.size()));
    for (Eigen::Index r = 0; r < stc.data.rows(); ++r) {
        for (Eigen::Index c = 0; c < stc.data.cols(); ++c) {
            values.push_back(stc.data(r, c));
        }
    }
    std::vector<std::uint64_t> shape{static_cast<std::uint64_t>(nVertices)};
    if (vector) {
        shape.push_back(3);
    }
    shape.push_back(static_cast<std::uint64_t>(stc.data.cols()));

    H5ioValue state = H5ioValue::dict();
    state.insert("data", H5ioValue::array(HDF5Value::fromFloats(std::move(values), std::move(shape))));
    state.insert("src_type", H5ioValue::string(std::string(name_of(type))));
    state.insert("subject", stc.subject.empty() ? H5ioValue::none() : H5ioValue::string(stc.subject));
    state.insert("tmin", H5ioValue::real(stc.tmin));
    state.insert("tstep", H5ioValue::real(stc.tstep));
    state.insert("vertices", std::move(spaces));
    return write_h5io(path, state, kTitle);
}
