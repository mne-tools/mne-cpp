//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_dig_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing digitizer points and digitizer data in FIFF files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_dig_io.h"

#include "fiff_dir_node.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<DigPointSet> mne::read_dig_fif(const std::filesystem::path& path)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    return read_dig_fif(*stream);
}

//=============================================================================================================

mne::Expected<DigPointSet> mne::read_dig_fif(FIFFStream& stream)
{
    const bool openHere = !stream.is_open();
    if (openHere && !stream.open()) {
        return mne::fail(mne::ErrorCode::Io, "cannot open {}", stream.stream_name());
    }

    DigPointSet dig;
    fiff_int_t coordFrame = FIFFV_COORD_HEAD;
    const std::vector<std::shared_ptr<FIFFDirNode>> isotrak = stream.dirtree()->dir_tree_find(FIFFB_ISOTRAK);
    if (isotrak.size() == 1) {
        for (const FIFFDirEntry& entry : isotrak[0]->dir) {
            if (entry.kind != FIFF_DIG_POINT && entry.kind != FIFF_MNE_COORD_FRAME) {
                continue;
            }
            const std::optional<FIFFTag> tag = stream.read_tag(entry.pos);
            if (!tag) {
                return mne::fail(mne::ErrorCode::Format, "cannot read the digitizer tag at {}", entry.pos);
            }
            if (entry.kind == FIFF_DIG_POINT) {
                dig.push_back(tag->to_dig_point());
            } else {
                // Applies to every point of the block, as mne's _read_dig_fif
                coordFrame = *tag->to_int();
            }
        }
    }
    for (DigPoint& point : dig) {
        point.coord_frame = coordFrame;
    }

    if (openHere) {
        stream.close();
    }
    return dig;
}

//=============================================================================================================

mne::Expected<void> mne::write_dig(const std::filesystem::path& path, const DigPointSet& dig)
{
    if (path.empty()) {
        return mne::fail(mne::ErrorCode::Io, "the output path is empty");
    }
    std::error_code ec;
    const std::filesystem::path dir = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    if (!std::filesystem::is_directory(dir, ec)) {
        return mne::fail(mne::ErrorCode::NotFound, "the directory {} does not exist", mne::utf8_from_path(dir));
    }
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return mne::fail(mne::ErrorCode::Io, "cannot open {} for writing", mne::utf8_from_path(path));
    }
    write_dig(*stream, dig);
    stream->end_file();
    stream->close();
    return {};
}

//=============================================================================================================

void mne::write_dig(FIFFStream& stream, const DigPointSet& dig)
{
    stream.start_block(FIFFB_MEAS);
    stream.start_block(FIFFB_MEAS_INFO);
    stream.start_block(FIFFB_ISOTRAK);
    for (const DigPoint& point : dig) {
        stream.write_dig_point(point);
    }
    stream.end_block(FIFFB_ISOTRAK);
    stream.end_block(FIFFB_MEAS_INFO);
    stream.end_block(FIFFB_MEAS);
}

//=============================================================================================================

mne::Expected<DigitizerData> mne::read_digitizer_data(const std::filesystem::path& path)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    return stream->read_digitizer_data(stream->dirtree());
}
