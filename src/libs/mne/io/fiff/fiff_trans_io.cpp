//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_trans_io.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing coordinate transforms: FIFF files, MNE-C text files and MNI .xfm files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_trans_io.h"

#include "fiff_dir_node.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/transform.h>
#include <mne/core/transform_set.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::ErrorCode;
using mne::fail;
using Eigen::Matrix3f;
using Eigen::Vector3f;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

// The first transform among entries from @p from to @p to, inverted if stored the other way round.
mne::Expected<Transform> find_transform(FIFFStream& stream, const std::vector<FIFFDirEntry>& entries, int from, int to)
{
    for (const FIFFDirEntry& entry : entries) {
        if (entry.kind != FIFF_COORD_TRANS)
            continue;
        const auto tag = stream.read_tag(entry.pos);
        if (!tag)
            continue;
        Transform t = tag->to_coord_trans();
        if (t.empty())
            continue;
        if (t.from == from && t.to == to)
            return t;
        if (t.from == to && t.to == from)
            return t.inverted();
    }
    return fail(ErrorCode::NotFound, "No {} -> {} coordinate transform", Transform::frame_name(from), Transform::frame_name(to));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Transform> mne::read_trans(const std::filesystem::path& path)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    for (const FIFFDirEntry& entry : stream->dir()) {
        if (entry.kind != FIFF_COORD_TRANS) {
            continue;
        }
        if (const auto tag = stream->read_tag(entry.pos)) {
            return tag->to_coord_trans();
        }
    }
    return fail(ErrorCode::NotFound, "No coordinate transform in {}", mne::utf8_from_path(path));
}

//=============================================================================================================

mne::Expected<Transform> mne::read_trans(const std::filesystem::path& path, int from, int to)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    return find_transform(*stream, stream->dir(), from, to).transform_error([&path](const mne::Error& error) {
        return mne::Error(error.code, std::format("{} in {}", error.what(), mne::utf8_from_path(path)));
    });
}

//=============================================================================================================

mne::Expected<Transform> mne::read_trans(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& node, int from, int to)
{
    return find_transform(stream, node->dir, from, to);
}

//=============================================================================================================

mne::Expected<Transform> mne::read_trans_ascii(const std::filesystem::path& path, int from, int to)
{
    const std::string name = mne::utf8_from_path(path);
    std::ifstream in(path);
    if (!in) {
        return fail(ErrorCode::Io, "Cannot open {}", name);
    }
    Matrix3f rot;
    Vector3f move;
    int row = 0;
    std::string line;
    while (row < 4 && std::getline(in, line)) {
        line = line.substr(0, line.find('#'));
        if (line.find_first_not_of(" \t\r") == std::string::npos) {
            continue;
        }
        // The last row of the 4 x 4 matrix is read but not used.
        if (row < 3) {
            std::istringstream values(line);
            if (!(values >> rot(row, 0) >> rot(row, 1) >> rot(row, 2) >> move[row])) {
                return fail(ErrorCode::Format, "Bad number in the coordinate transform in {}", name);
            }
        }
        ++row;
    }
    if (row < 4) {
        return fail(ErrorCode::Format, "Fewer than 4 rows of coordinate transform in {}", name);
    }
    return Transform(from, to, rot, move / 1000.0f);
}

//=============================================================================================================

mne::Expected<void> mne::write_trans(const std::filesystem::path& path, const Transform& trans)
{
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "Cannot write {}", mne::utf8_from_path(path));
    }
    stream->write_coord_trans(trans);
    stream->end_file();
    stream->close();
    return {};
}

//=============================================================================================================

mne::Expected<Transform3D<double>> mne::read_xfm(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return fail(ErrorCode::Io, "cannot read {}", mne::utf8_from_path(path));
    }
    // "Transform_Type = Linear; Linear_Transform = <3 x 4 matrix, translation in mm> ;"
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const std::regex linear(R"(transform_type\s*=\s*linear\s*;\s*linear_transform\s*=([^;]*);)");
    std::smatch match;
    if (!std::regex_search(text, match, linear)) {
        return fail(ErrorCode::Format, "{} holds no linear transform", mne::utf8_from_path(path));
    }
    std::istringstream values(match[1].str());
    Transform3D<double> xfm{};
    const MatrixView<double> affine(xfm.data(), 4, 4);
    affine[3, 3] = 1.0;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 4; ++col) {
            if (!(values >> affine[row, col])) {
                return fail(ErrorCode::Format, "the linear transform of {} has fewer than 12 values", mne::utf8_from_path(path));
            }
        }
    }
    if (double extra = 0.0; values >> extra) {
        return fail(ErrorCode::Format, "the linear transform of {} has more than 12 values", mne::utf8_from_path(path));
    }
    return xfm;
}

//=============================================================================================================

Transform mne::read_mni_transform(const std::filesystem::path& path)
{
    const auto xfm = read_xfm(path);
    if (!xfm) {
        return Transform();
    }
    const MatrixView<const double> affine(xfm->data(), 4, 4);
    Matrix3f rot;
    Vector3f move;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            rot(row, col) = static_cast<float>(affine[row, col]);
        }
        move[row] = static_cast<float>(affine[row, 3] / 1000.0);
    }
    return Transform(FIFFV_MNE_COORD_RAS, FIFFV_MNE_COORD_MNI_TAL, rot, move);
}

//=============================================================================================================

int mne::read_trans_chain(const std::filesystem::path& path, TransformSet& chain)
{
    auto opened = FIFFStream::open(path);
    if (!opened) {
        return -1;
    }
    FIFFStream& stream = *opened;
    int count = 0;
    for (const auto& entry : stream.dir()) {
        if (entry.kind != FIFF_COORD_TRANS) {
            continue;
        }
        const auto tag = stream.read_tag(entry.pos);
        if (!tag) {
            continue;
        }
        count += chain.add(tag->to_coord_trans());
    }
    stream.close();
    return count;
}

//=============================================================================================================

void mne::write_trans_chain(FIFFStream& stream, const TransformSet& chain)
{
    for (const Transform& t : chain.links()) {
        stream.write_coord_trans(t);
    }
}
