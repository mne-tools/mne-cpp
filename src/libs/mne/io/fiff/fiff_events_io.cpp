//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_events_io.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing event files: FIFFB_MNE_EVENTS in FIFF and the text format of MNE-C.
 *
 * The (sample, prev, new) triples are written under @c FIFFB_MNE_EVENTS so
 * ``-eve.fif'' files round-trip through MNE-Python unchanged.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_events_io.h"

#include "fiff_constants.h"
#include "fiff_dir_node.h"
#include "fiff_file.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

using mne::ErrorCode;
using mne::Expected;
using mne::fail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

// Pads to |width|, right-aligned for a positive width and left-aligned for a negative one.
std::string padded(const std::string& text, int width)
{
    const std::size_t size = static_cast<std::size_t>(std::abs(width));
    if (text.size() >= size)
        return text;
    const std::string fill(size - text.size(), ' ');
    return width < 0 ? text + fill : fill + text;
}

bool isFif(const std::filesystem::path& path)
{
    return mne::utf8_from_path(path.filename()).find(".fif") != std::string::npos;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Events> mne::read_events(const std::filesystem::path& path)
{
    return isFif(path) ? read_events_fif(path) : read_events_ascii(path);
}

//=============================================================================================================

Expected<Events> mne::read_events_fif(const std::filesystem::path& path)
{
    auto stream = FiffStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    const std::vector<std::shared_ptr<FiffDirNode>> blocks = stream->dirtree()->dir_tree_find(FIFFB_MNE_EVENTS);
    if (blocks.empty()) {
        return fail(ErrorCode::NotFound, "{} holds no events", mne::utf8_from_path(path));
    }
    for (const FiffDirEntry& entry : blocks.front()->dir) {
        if (entry.kind != FIFF_MNE_EVENT_LIST) {
            continue;
        }
        const std::optional<FiffTag> tag = stream->read_tag(entry.pos);
        if (!tag || (tag->type != FIFFT_INT && tag->type != FIFFT_UINT)) {
            break;
        }
        // Stored row by row (sample, before, after); unsigned lists are read as their bit patterns
        const Eigen::Index rows = tag->size() / 12;
        return Events(Eigen::Map<const Eigen::Matrix<int, Eigen::Dynamic, 3, Eigen::RowMajor>>(reinterpret_cast<const int*>(tag->data()), rows, 3));
    }
    return fail(ErrorCode::NotFound, "{} holds no event list", mne::utf8_from_path(path));
}

//=============================================================================================================

Expected<Events> mne::read_events_ascii(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return fail(ErrorCode::Io, "cannot read {}", mne::utf8_from_path(path));
    }
    std::vector<Eigen::RowVector3i> rows;
    std::string line;
    for (int number = 1; std::getline(file, line); ++number) {
        // "sample time before after" as written by write_events_ascii, or just "sample before after"
        std::vector<std::string> fields;
        std::istringstream words(line);
        for (std::string word; words >> word;)
            fields.push_back(word);
        if (fields.empty() || fields.front().starts_with('%') || fields.front().starts_with('#'))
            continue;
        const std::size_t offset = fields.size() >= 4 ? 1 : 0;
        const auto field = [&fields](std::size_t i) {
            return i < fields.size() ? mne::to_int(fields[i]) : std::optional<int>(0);
        };
        const std::optional<int> sample = field(0), before = field(1 + offset), after = field(2 + offset);
        if (!sample || !before || !after) {
            return fail(ErrorCode::Format, "{} line {} is not 'sample [time] before after': {}", mne::utf8_from_path(path), number, line);
        }
        rows.emplace_back(*sample, *before, *after);
    }
    Events out;
    out.events.resize(static_cast<Eigen::Index>(rows.size()), 3);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        out.events.row(static_cast<Eigen::Index>(i)) = rows[i];
    }
    return out;
}

//=============================================================================================================

Expected<void> mne::write_events(const std::filesystem::path& path, const Events& events, float sfreq)
{
    return isFif(path) ? write_events_fif(path, events) : write_events_ascii(path, events, sfreq);
}

//=============================================================================================================

Expected<void> mne::write_events_fif(const std::filesystem::path& path, const Events& events)
{
    if (events.events.rows() == 0 || events.events.cols() < 3) {
        return fail(ErrorCode::Format, "no events to write to {}", mne::utf8_from_path(path));
    }
    auto stream = FiffStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    // FIFF stores the list row by row (sample, before, after).
    const Eigen::Matrix<int, Eigen::Dynamic, 3, Eigen::RowMajor> rows = events.events.leftCols(3);
    stream->start_block(FIFFB_MNE_EVENTS);
    stream->write_int(FIFF_MNE_EVENT_LIST, rows.data(), rows.rows() * 3);
    stream->end_block(FIFFB_MNE_EVENTS);
    stream->end_file();
    stream->close();
    return {};
}

//=============================================================================================================

Expected<void> mne::write_events_ascii(const std::filesystem::path& path, const Events& events, float sfreq)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    const Eigen::MatrixXi& list = events.events;
    for (Eigen::Index k = 0; k < list.rows(); ++k) {
        const int sample = list(k, 0);
        const int before = list.cols() > 1 ? list(k, 1) : 0;
        const int after = list.cols() > 2 ? list(k, 2) : 0;
        const float time = sfreq > 0.0f ? static_cast<float>(sample) / sfreq : 0.0f;
        char digits[64];
        const auto result = std::to_chars(digits, digits + sizeof(digits), static_cast<double>(time), std::chars_format::fixed, 3);
        out << padded(std::to_string(sample), 6) << ' '
            << padded(std::string(digits, result.ptr), -10) << ' '
            << padded(std::to_string(before), 3) << ' '
            << padded(std::to_string(after), 3) << '\n';
    }
    if (!out.flush()) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    return {};
}
