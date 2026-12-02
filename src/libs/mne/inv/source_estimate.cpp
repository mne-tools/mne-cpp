//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     source_estimate.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     February 2013
 * @brief    Implementation of @ref mne::SourceEstimate including STC / W binary I/O and label-based subset access.
 *
 * Provides the constructors, assignment operators, deep-copy helpers and
 * the @c read / @c write methods for the STC and W binary formats. STC
 * serialisation matches the MNE-Python layout (big-endian 4-byte tmin /
 * tstep, vertex index list, then the row-major data matrix) so round-trip
 * parity with mne-python and mne-c is preserved. Label access uses the
 * vertex index list to materialise per-ROI sub-matrices without copying
 * the full data block.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_estimate.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <vector>
#include <string_view>
#include <charconv>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using mne::ErrorCode;
using mne::Expected;
using mne::fail;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

// Big-endian 4-byte values, as MNE-C and mne-python store .stc and .w files.
template<typename T>
bool readBig(std::istream& in, T& value)
{
    static_assert(sizeof(T) == 4);
    std::array<char, 4> bytes{};
    if (!in.read(bytes.data(), 4)) {
        return false;
    }
    if constexpr (std::endian::native == std::endian::little) {
        std::ranges::reverse(bytes);
    }
    value = std::bit_cast<T>(bytes);
    return true;
}

template<typename T>
void writeBig(std::ostream& out, T value)
{
    static_assert(sizeof(T) == 4);
    auto bytes = std::bit_cast<std::array<char, 4>>(value);
    if constexpr (std::endian::native == std::endian::little) {
        std::ranges::reverse(bytes);
    }
    out.write(bytes.data(), 4);
}

// 3-byte big-endian unsigned integers of .w files
bool readBig24(std::istream& in, std::int32_t& value)
{
    std::array<unsigned char, 3> bytes{};
    if (!in.read(reinterpret_cast<char*>(bytes.data()), 3)) {
        return false;
    }
    value = (std::int32_t{bytes[0]} << 16) | (std::int32_t{bytes[1]} << 8) | std::int32_t{bytes[2]};
    return true;
}

void writeBig24(std::ostream& out, std::int32_t value)
{
    const std::array<char, 3> bytes{static_cast<char>((value >> 16) & 0xFF), static_cast<char>((value >> 8) & 0xFF), static_cast<char>(value & 0xFF)};
    out.write(bytes.data(), 3);
}

//=============================================================================================================

void put_number(std::ofstream& out, double value)
{
    std::array<char, 32> buffer{};
    const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    out.write(buffer.data(), end - buffer.data());
}

//=============================================================================================================
/**
 * Splits @p line at @p delim, skipping empty fields, and parses every field
 * as a number. Returns false if a field is not a number.
 */
template<typename T>
bool parse_fields(std::string_view line, char delim, std::vector<T>& values)
{
    values.clear();
    while (!line.empty()) {
        const std::size_t cut = line.find(delim);
        std::string_view field = line.substr(0, cut);
        line = (cut == std::string_view::npos) ? std::string_view{} : line.substr(cut + 1);
        while (!field.empty() && (field.front() == ' ' || field.front() == '\t' || field.front() == '\r')) {
            field.remove_prefix(1);
        }
        while (!field.empty() && (field.back() == ' ' || field.back() == '\t' || field.back() == '\r')) {
            field.remove_suffix(1);
        }
        if (field.empty()) {
            continue;
        }
        T value{};
        const auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), value);
        if (ec != std::errc{} || ptr != field.data() + field.size()) {
            return false;
        }
        values.push_back(value);
    }
    return true;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SourceEstimate::SourceEstimate(MatrixXd data, VectorXi vertices, float tmin, float tstep)
: data(std::move(data))
, vertices(std::move(vertices))
, tmin(tmin)
, tstep(tstep)
{
    update_times();
}

//=============================================================================================================

SourceEstimate::SourceEstimate(const std::filesystem::path& path)
: SourceEstimate(read(path).value())
{
}

//=============================================================================================================

void SourceEstimate::clear()
{
    *this = SourceEstimate();
}

//=============================================================================================================

SourceEstimate SourceEstimate::reduce(int start, int n) const
{
    SourceEstimate reduced = *this;
    reduced.data = data.middleCols(start, n);
    reduced.times = times.segment(start, n);
    reduced.tmin = reduced.times(0);
    return reduced;
}

//=============================================================================================================

Expected<SourceEstimate> SourceEstimate::read(const std::filesystem::path& path)
{
    const std::string file = mne::utf8_from_path(path);
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::Io, "cannot read {}", file);
    }
    // Times in ms, the vertex numbers, then the data time point by time point
    SourceEstimate stc;
    std::uint32_t nVertices = 0;
    if (!readBig(in, stc.tmin) || !readBig(in, stc.tstep) || !readBig(in, nVertices)) {
        return fail(ErrorCode::Format, "{} is not a source estimate", file);
    }
    stc.tmin /= 1000.0f;
    stc.tstep /= 1000.0f;
    stc.vertices.resize(static_cast<Index>(nVertices));
    for (Index i = 0; i < stc.vertices.size(); ++i) {
        if (!readBig(in, stc.vertices[i])) {
            return fail(ErrorCode::Format, "{} ends inside its vertex list", file);
        }
    }
    std::uint32_t nTimes = 0;
    if (!readBig(in, nTimes)) {
        return fail(ErrorCode::Format, "{} ends before its number of time points", file);
    }
    stc.data.resize(static_cast<Index>(nVertices), static_cast<Index>(nTimes));
    for (Index i = 0; i < stc.data.size(); ++i) {
        float value = 0.0f;
        if (!readBig(in, value)) {
            return fail(ErrorCode::Format, "{} ends inside its data", file);
        }
        stc.data.data()[i] = value;
    }
    stc.update_times();
    return stc;
}

//=============================================================================================================

Expected<void> SourceEstimate::write(const std::filesystem::path& path) const
{
    if (data.rows() != vertices.size()) {
        return fail(ErrorCode::Format, "the data have {} rows for {} vertices", data.rows(), vertices.size());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    writeBig(out, 1000.0f * tmin);
    writeBig(out, 1000.0f * tstep);
    writeBig(out, static_cast<std::uint32_t>(vertices.size()));
    for (const int vertex : vertices) {
        writeBig(out, static_cast<std::uint32_t>(vertex));
    }
    writeBig(out, static_cast<std::uint32_t>(data.cols()));
    for (Index i = 0; i < data.size(); ++i) {
        writeBig(out, static_cast<float>(data.data()[i]));
    }
    if (!out.flush()) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    return {};
}

//=============================================================================================================

Expected<void> SourceEstimate::write_hemisphere_pair(const std::filesystem::path& base) const
{
    if (nVerticesLh < 0 || nVerticesLh > vertices.size()) {
        return fail(ErrorCode::Format, "the left hemisphere has {} of {} vertices, so the estimate cannot be split into hemispheres", nVerticesLh, vertices.size());
    }
    if (data.rows() != vertices.size()) {
        return fail(ErrorCode::Format, "the data have {} rows for {} vertices", data.rows(), vertices.size());
    }
    // A name from a file dialog may already carry one of the suffixes
    std::string stem = mne::utf8_from_path(base);
    for (const std::string_view suffix : {"-lh.stc", "-rh.stc", ".stc"}) {
        if (stem.size() > suffix.size() && mne::iequals(std::string_view(stem).substr(stem.size() - suffix.size()), suffix)) {
            stem.resize(stem.size() - suffix.size());
            break;
        }
    }
    const Index nRh = vertices.size() - nVerticesLh;
    const struct
    {
        const char* suffix;
        Index offset;
        Index count;
    } hemispheres[] = {{"-lh.stc", 0, nVerticesLh}, {"-rh.stc", nVerticesLh, nRh}};
    for (const auto& hemi : hemispheres) {
        SourceEstimate part(data.middleRows(hemi.offset, hemi.count), vertices.segment(hemi.offset, hemi.count), tmin, tstep);
        if (Expected<void> written = part.write(mne::path_from_utf8(stem + hemi.suffix)); !written) {
            return written;
        }
    }
    return {};
}

//=============================================================================================================

Expected<SourceEstimate> SourceEstimate::read_w(const std::filesystem::path& path)
{
    const std::string file = mne::utf8_from_path(path);
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::Io, "cannot read {}", file);
    }
    // Two padding bytes, the number of vertices, then a 3-byte vertex and a 4-byte value each
    in.ignore(2);
    std::int32_t nVertices = 0;
    if (!readBig24(in, nVertices)) {
        return fail(ErrorCode::Format, "{} is not a .w file", file);
    }
    VectorXi vertices(nVertices);
    MatrixXd values(nVertices, 1);
    for (std::int32_t i = 0; i < nVertices; ++i) {
        float value = 0.0f;
        if (!readBig24(in, vertices[i]) || !readBig(in, value)) {
            return fail(ErrorCode::Format, "{} ends after {} of its {} vertices", file, i, nVertices);
        }
        values(i, 0) = value;
    }
    return SourceEstimate(std::move(values), std::move(vertices), 0.0f, 0.0f);
}

//=============================================================================================================

Expected<void> SourceEstimate::write_w(const std::filesystem::path& path) const
{
    if (data.size() == 0) {
        return fail(ErrorCode::Format, "the source estimate is empty");
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    out.write("\0\0", 2);
    writeBig24(out, static_cast<std::int32_t>(vertices.size()));
    for (Index i = 0; i < vertices.size(); ++i) {
        writeBig24(out, vertices[i]);
        writeBig(out, static_cast<float>(data(i, 0)));
    }
    if (!out.flush()) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    return {};
}

//=============================================================================================================

void SourceEstimate::update_times()
{
    times.resize(data.cols());
    for (Index i = 0; i < times.size(); ++i) {
        times[i] = tmin + static_cast<float>(i) * tstep;
    }
}

//=============================================================================================================

VectorXi SourceEstimate::indices_by_label(std::span<const Label> labels, bool clustered) const
{
    std::vector<int> rows;
    // Without clustering the vertex numbers restart at the first right-hemisphere row
    int hemi = 0;
    for (Index i = 0; i < vertices.size(); ++i) {
        if (i > 0 && vertices(i) < vertices(i - 1)) {
            hemi = 1;
        }
        const bool inside = std::ranges::any_of(labels, [&](const Label& label) {
            if (clustered) {
                return vertices(i) == label.label_id;
            }
            return label.hemi == hemi && (label.vertices.array() == vertices(i)).any();
        });
        if (inside) {
            rows.push_back(static_cast<int>(i));
        }
    }
    return Map<const VectorXi>(rows.data(), static_cast<Index>(rows.size()));
}

//=============================================================================================================

bool SourceEstimate::write_csv(const std::filesystem::path& path, char delim) const
{
    const SourceEstimate& stc = *this;
    if (stc.empty()) {
        mne::Log::warning("[SourceEstimate::write_csv] Source estimate is empty.");
        return false;
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        mne::Log::warning("[SourceEstimate::write_csv] Cannot open: {}", path.string());
        return false;
    }

    // Header: time, vertex_0, vertex_1, ...
    out << "time";
    for (Index v = 0; v < stc.vertices.size(); ++v) {
        out << delim << stc.vertices(v);
    }
    out << '\n';

    // Data rows: one per time point
    for (Index t = 0; t < stc.data.cols(); ++t) {
        put_number(out, static_cast<double>(stc.tmin) + static_cast<double>(t) * static_cast<double>(stc.tstep));
        for (Index v = 0; v < stc.data.rows(); ++v) {
            out << delim;
            put_number(out, stc.data(v, t));
        }
        out << '\n';
    }

    return static_cast<bool>(out.flush());
}

//=============================================================================================================

SourceEstimate SourceEstimate::read_csv(const std::filesystem::path& path, char delim)
{
    std::ifstream in(path);
    if (!in) {
        mne::Log::warning("[SourceEstimate::read_csv] Cannot open: {}", path.string());
        return {};
    }

    // Header: "time" followed by the vertex indices
    std::string line;
    std::getline(in, line);
    const std::string_view header(line);
    const std::size_t first = header.find(delim);
    std::vector<int> header_vertices;
    if (first == std::string_view::npos || !parse_fields(header.substr(first + 1), delim, header_vertices) || header_vertices.empty()) {
        mne::Log::warning("[SourceEstimate::read_csv] Invalid header.");
        return {};
    }
    const auto n_vertices = static_cast<Index>(header_vertices.size());

    // Data rows: time followed by one value per vertex
    std::vector<double> values;
    std::vector<double> fields;
    std::vector<double> times;
    while (std::getline(in, line)) {
        if (!parse_fields(std::string_view(line), delim, fields)) {
            mne::Log::warning("[SourceEstimate::read_csv] Malformed row {}.", times.size() + 1);
            return {};
        }
        if (fields.empty()) {
            continue;
        }
        if (static_cast<Index>(fields.size()) != n_vertices + 1) {
            mne::Log::warning("[SourceEstimate::read_csv] Row {} has {} values, expected {}.",
                              times.size() + 1, fields.size(), n_vertices + 1);
            return {};
        }
        times.push_back(fields.front());
        values.insert(values.end(), fields.begin() + 1, fields.end());
    }

    if (times.empty()) {
        return {};
    }

    const MatrixXd data = Map<const MatrixXd>(values.data(), n_vertices, static_cast<Index>(times.size()));
    const auto tmin = static_cast<float>(times.front());
    const float tstep = (times.size() > 1) ? static_cast<float>(times[1] - times[0]) : 0.001f;

    return SourceEstimate(data, Map<const VectorXi>(header_vertices.data(), n_vertices), tmin, tstep);
}

//=============================================================================================================

bool SourceEstimate::write_matrix(const std::filesystem::path& path) const
{
    const SourceEstimate& stc = *this;
    if (stc.empty()) {
        mne::Log::warning("[SourceEstimate::write_matrix] Source estimate is empty.");
        return false;
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        mne::Log::warning("[SourceEstimate::write_matrix] Cannot open: {}", path.string());
        return false;
    }

    for (Index v = 0; v < stc.data.rows(); ++v) {
        for (Index t = 0; t < stc.data.cols(); ++t) {
            if (t > 0) {
                out << '\t';
            }
            put_number(out, stc.data(v, t));
        }
        out << '\n';
    }

    return static_cast<bool>(out.flush());
}
