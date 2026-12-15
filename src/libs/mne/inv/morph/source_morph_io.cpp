//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_morph_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_source_morph() and write_source_morph(), after MNE-Python 1.13 (mne/morph.py:
 *           SourceMorph.save, read_source_morph, _apply_morph_data).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_morph_io.h"

#include <mne/base/string_utils.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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

using Sparse = Eigen::SparseMatrix<double>;

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

const H5ioValue* member(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = dict.find(key);
    return value == nullptr || value->isNone() ? nullptr : value;
}

std::vector<VertexIndex> vertices_of(const H5ioValue& array)
{
    std::vector<VertexIndex> out;
    for (const double v : array.array().toDoubles().value_or(std::vector<double>())) {
        out.emplace_back(static_cast<int>(v));
    }
    return out;
}

/** The arrays of a list of arrays, or of one array (files of older MNE-Python). */
std::vector<const H5ioValue*> arrays_of(const H5ioValue& value)
{
    std::vector<const H5ioValue*> out;
    if (value.kind() == H5ioKind::Array) {
        out.push_back(&value);
    } else {
        for (const H5ioValue& element : value.elements()) {
            out.push_back(&element);
        }
    }
    return out;
}

std::vector<int> ints_of(const H5ioValue* value)
{
    std::vector<int> out;
    if (value == nullptr) {
        return out;
    }
    if (value->kind() == H5ioKind::Array) {
        for (const double v : value->array().toDoubles().value_or(std::vector<double>())) {
            out.push_back(static_cast<int>(v));
        }
        return out;
    }
    for (const H5ioValue& element : value->elements()) {
        out.push_back(static_cast<int>(element.toInteger()));
    }
    return out;
}

/** The block-diagonal matrix of a surface and a volume morph matrix. */
Sparse block_diagonal(const Sparse& top, const Sparse& bottom)
{
    std::vector<Eigen::Triplet<double>> entries;
    for (int k = 0; k < top.outerSize(); ++k) {
        for (Sparse::InnerIterator it(top, k); it; ++it) {
            entries.emplace_back(it.row(), it.col(), it.value());
        }
    }
    for (int k = 0; k < bottom.outerSize(); ++k) {
        for (Sparse::InnerIterator it(bottom, k); it; ++it) {
            entries.emplace_back(top.rows() + it.row(), top.cols() + it.col(), it.value());
        }
    }
    Sparse out(top.rows() + bottom.rows(), top.cols() + bottom.cols());
    out.setFromTriplets(entries.begin(), entries.end());
    return out;
}

/** A matrix as the csr_array scipy gives MNE-Python (float64 data, int32 indices and pointers). */
H5ioValue csr_value(const Sparse& matrix)
{
    const Eigen::SparseMatrix<double, Eigen::RowMajor> csr(matrix);
    std::vector<double> data;
    std::vector<std::int64_t> indices;
    std::vector<std::int64_t> indptr{0};
    for (Eigen::Index r = 0; r < csr.outerSize(); ++r) {
        for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(csr, r); it; ++it) {
            data.push_back(it.value());
            indices.push_back(it.col());
        }
        indptr.push_back(static_cast<std::int64_t>(data.size()));
    }
    const std::uint64_t nnz = data.size();
    const std::uint64_t nPtr = indptr.size();
    return H5ioValue::sparse("csr_array", csr.rows(), csr.cols(), HDF5Value::fromFloats(std::move(data), {nnz}), HDF5Value::fromIntegers(std::move(indices), {nnz}, HDF5Datatype::integer(4, true)), HDF5Value::fromIntegers(std::move(indptr), {nPtr}, HDF5Datatype::integer(4, true)));
}

H5ioValue int_tuple(const std::vector<int>& values)
{
    H5ioValue tuple = H5ioValue::tuple();
    for (const int v : values) {
        tuple.append(H5ioValue::integer(v));
    }
    return tuple;
}

H5ioValue vertices_value(const std::vector<VertexIndex>& vertices, std::size_t begin, int n)
{
    std::vector<std::int64_t> v;
    for (std::size_t i = begin; i < begin + static_cast<std::size_t>(n); ++i) {
        v.push_back(vertices[i].value());
    }
    return H5ioValue::array(HDF5Value::fromIntegers(v, {v.size()}));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<SourceMorph> mne::read_source_morph(const std::filesystem::path& path)
{
    auto state = read_h5io(path, "h5io");
    if (!state) {
        return std::unexpected(state.error());
    }
    const H5ioValue* kindValue = state->kind() == H5ioKind::Dict ? member(*state, "kind") : nullptr;
    const H5ioValue* verticesTo = state->kind() == H5ioKind::Dict ? member(*state, "vertices_to") : nullptr;
    const H5ioValue* srcData = state->kind() == H5ioKind::Dict ? member(*state, "src_data") : nullptr;
    if (kindValue == nullptr || verticesTo == nullptr || srcData == nullptr) {
        return damaged(path, "it is not a source morph (kind, vertices_to, src_data)");
    }
    SourceMorphSettings settings;
    settings.kind = kindValue->text();
    if (settings.kind != "surface" && settings.kind != "volume" && settings.kind != "mixed") {
        return damaged(path, std::format("the morph is of kind \"{}\"", settings.kind));
    }
    if (const H5ioValue* s = member(*state, "subject_from")) {
        settings.subjectFrom = s->text();
    }
    if (const H5ioValue* s = member(*state, "subject_to")) {
        settings.subjectTo = s->text();
    }
    const H5ioValue* spacing = member(*state, "spacing");
    settings.spacing = spacing != nullptr && (spacing->kind() == H5ioKind::Int || spacing->kind() == H5ioKind::NumpyScalar) ? std::optional<int>(static_cast<int>(spacing->toInteger())) : std::nullopt;
    const H5ioValue* smooth = member(*state, "smooth");
    settings.smooth = smooth != nullptr && (smooth->kind() == H5ioKind::Int || smooth->kind() == H5ioKind::NumpyScalar) ? std::optional<int>(static_cast<int>(smooth->toInteger())) : std::nullopt;
    const H5ioValue* xhemi = member(*state, "xhemi");
    settings.xhemi = xhemi != nullptr && xhemi->toBool();
    if (const H5ioValue* zooms = member(*state, "zooms"); zooms != nullptr && zooms->kind() != H5ioKind::String) {
        std::vector<double> z;
        for (const H5ioValue& e : zooms->elements()) {
            z.push_back(e.toDouble());
        }
        if (zooms->kind() == H5ioKind::Array) {
            z = zooms->array().toDoubles().value_or(std::vector<double>());
        }
        if (z.size() == 3) {
            settings.zooms = Eigen::Vector3d(z[0], z[1], z[2]);
        }
    }
    settings.niterAffine = ints_of(member(*state, "niter_affine"));
    settings.niterSdr = ints_of(member(*state, "niter_sdr"));
    const std::vector<int> shape = ints_of(member(*state, "shape"));
    if (shape.size() == 3) {
        settings.shape = Eigen::Vector3i(shape[0], shape[1], shape[2]);
    }
    if (const H5ioValue* affine = member(*state, "affine"); affine != nullptr && affine->kind() == H5ioKind::Array) {
        const Eigen::MatrixXd a = affine->toMatrix().value_or(Eigen::MatrixXd());
        if (a.rows() == 4 && a.cols() == 4) {
            settings.affine = a;
        }
    }

    std::vector<std::vector<VertexIndex>> to;
    for (const H5ioValue* space : arrays_of(*verticesTo)) {
        to.push_back(vertices_of(*space));
    }
    std::vector<std::vector<VertexIndex>> from;
    Sparse surface;
    Sparse volume;
    const bool hasSurface = settings.kind != "volume";
    const bool hasVolume = settings.kind != "surface";
    if (hasSurface) {
        const H5ioValue* verticesFrom = member(*srcData, "vertices_from");
        const H5ioValue* morphMat = member(*state, "morph_mat");
        if (verticesFrom == nullptr || morphMat == nullptr || morphMat->kind() != H5ioKind::Sparse) {
            return damaged(path, "the surface morph has no vertices_from or morph_mat");
        }
        for (const H5ioValue* space : arrays_of(*verticesFrom)) {
            from.push_back(vertices_of(*space));
        }
        auto m = morphMat->toSparseMatrix();
        if (!m) {
            return std::unexpected(m.error());
        }
        surface = *std::move(m);
    }
    if (hasVolume) {
        const H5ioValue* volMat = member(*state, "vol_morph_mat");
        if (volMat == nullptr) {
            return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: the volume morph has no vol_morph_mat; MNE-CPP does not evaluate dipy's warps (call morph.compute_vol_morph_mat() before morph.save in MNE-Python)", utf8_from_path(path.filename()))));
        }
        const H5ioValue* inuse = member(*srcData, "inuse");
        if (inuse == nullptr || volMat->kind() != H5ioKind::Sparse) {
            return damaged(path, "the volume morph has no inuse or vol_morph_mat");
        }
        for (const H5ioValue* space : arrays_of(*inuse)) {
            const std::vector<double> used = space->array().toDoubles().value_or(std::vector<double>());
            std::vector<VertexIndex> vertices;
            for (std::size_t i = 0; i < used.size(); ++i) {
                if (used[i] != 0.0) {
                    vertices.emplace_back(static_cast<int>(i));
                }
            }
            from.push_back(std::move(vertices));
            settings.volumePointsFrom.push_back(static_cast<int>(used.size()));
        }
        auto m = volMat->toSparseMatrix();
        if (!m) {
            return std::unexpected(m.error());
        }
        volume = *std::move(m);
    }
    Sparse matrix = settings.kind == "surface" ? surface : (settings.kind == "volume" ? volume : block_diagonal(surface, volume));
    SourceMorph morph = SourceMorph::fromMatrix(std::move(settings), from, to, std::move(matrix));
    if (!morph.isComputed()) {
        return damaged(path, "the morph matrix does not match the vertices");
    }
    return morph;
}

//=============================================================================================================

Expected<void> mne::write_source_morph(const std::filesystem::path& path, const SourceMorph& morph)
{
    const SourceMorphSettings& s = morph.settings();
    const std::vector<int>& sizesFrom = morph.spaceSizesFrom();
    const std::vector<int>& sizesTo = morph.spaceSizesTo();
    const bool hasSurface = s.kind != "volume";
    const bool hasVolume = s.kind != "surface";
    const std::size_t nSurfaceSpaces = hasSurface ? 2 : 0;
    if (!morph.isComputed() || sizesFrom.size() < nSurfaceSpaces || sizesTo.size() < nSurfaceSpaces || (hasVolume && s.volumePointsFrom.size() != sizesFrom.size() - nSurfaceSpaces)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "the morph is not computed or its source spaces are unknown"));
    }
    const int surfaceFrom = hasSurface ? sizesFrom[0] + sizesFrom[1] : 0;
    const int surfaceTo = hasSurface ? sizesTo[0] + sizesTo[1] : 0;
    const Sparse& matrix = morph.matrix();

    H5ioValue state = H5ioValue::dict();
    if (s.kind == "volume" && s.shape.prod() > 0) {
        state.insert("affine", H5ioValue::matrix(s.affine));
    } else {
        state.insert("affine", H5ioValue::none());
    }
    state.insert("kind", H5ioValue::string(s.kind));
    state.insert("morph_mat", hasSurface ? csr_value(matrix.topLeftCorner(surfaceTo, surfaceFrom)) : H5ioValue::none());
    state.insert("niter_affine", int_tuple(s.niterAffine));
    state.insert("niter_sdr", int_tuple(s.niterSdr));
    state.insert("pre_affine", H5ioValue::none());
    state.insert("sdr_morph", H5ioValue::none());
    state.insert("shape", s.kind == "volume" && s.shape.prod() > 0 ? int_tuple({s.shape[0], s.shape[1], s.shape[2]}) : H5ioValue::none());
    state.insert("smooth", s.smooth ? H5ioValue::integer(*s.smooth) : H5ioValue::none());
    state.insert("spacing", s.spacing ? H5ioValue::integer(*s.spacing) : H5ioValue::none());

    H5ioValue srcData = H5ioValue::dict();
    std::size_t offset = 0;
    if (hasSurface) {
        H5ioValue verticesFrom = H5ioValue::list();
        for (std::size_t i = 0; i < 2; ++i) {
            verticesFrom.append(vertices_value(morph.verticesFrom(), offset, sizesFrom[i]));
            offset += static_cast<std::size_t>(sizesFrom[i]);
        }
        srcData.insert("vertices_from", std::move(verticesFrom));
    }
    if (hasVolume) {
        H5ioValue inuse = H5ioValue::list();
        for (std::size_t i = nSurfaceSpaces; i < sizesFrom.size(); ++i) {
            std::vector<std::int64_t> used(static_cast<std::size_t>(s.volumePointsFrom[i - nSurfaceSpaces]), 0);
            for (std::size_t k = offset; k < offset + static_cast<std::size_t>(sizesFrom[i]); ++k) {
                const int v = morph.verticesFrom()[k].value();
                if (v < 0 || v >= std::ssize(used)) {
                    return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("volume vertex {} lies outside its {} grid points", v, used.size())));
                }
                used[static_cast<std::size_t>(v)] = 1;
            }
            offset += static_cast<std::size_t>(sizesFrom[i]);
            const std::uint64_t n = used.size();
            inuse.append(H5ioValue::array(HDF5Value::fromIntegers(std::move(used), {n})));
        }
        srcData.insert("inuse", std::move(inuse));
        // The destination grid is the morph's own (shape, affine), as MNE-Python's morphs without mri_space
        srcData.insert("to_vox_map", H5ioValue::none());
    }
    state.insert("src_data", std::move(srcData));
    state.insert("subject_from", H5ioValue::string(s.subjectFrom));
    state.insert("subject_to", H5ioValue::string(s.subjectTo));
    H5ioValue verticesTo = H5ioValue::list();
    offset = 0;
    for (const int n : sizesTo) {
        verticesTo.append(vertices_value(morph.verticesTo(), offset, n));
        offset += static_cast<std::size_t>(n);
    }
    state.insert("vertices_to", std::move(verticesTo));
    state.insert("vol_morph_mat", hasVolume ? csr_value(matrix.bottomRightCorner(matrix.rows() - surfaceTo, matrix.cols() - surfaceFrom)) : H5ioValue::none());
    state.insert("xhemi", H5ioValue::boolean(s.xhemi));
    if (s.zooms) {
        H5ioValue zooms = H5ioValue::tuple();
        for (int i = 0; i < 3; ++i) {
            zooms.append(H5ioValue::real((*s.zooms)[i]));
        }
        state.insert("zooms", std::move(zooms));
    } else {
        state.insert("zooms", H5ioValue::string("auto"));
    }
    return write_h5io(path, state, "h5io");
}
