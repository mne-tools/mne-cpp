//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the defaults of RawWriter, make_raw_writer() and write_raw().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_writer.h"
#include "fiff/fiff_raw_writer.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

constexpr std::int32_t kBlockSamples = 10000; // samples per block of write_raw()

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<std::size_t> RawWriter::add_stream(const Info& /*info*/)
{
    return fail(ErrorCode::Unsupported, "{} files hold one stream", format_name());
}

//=============================================================================================================

Expected<void> RawWriter::clock_offset(std::size_t /*stream*/, double /*collectionTime*/, double /*offset*/)
{
    return {};
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::unique_ptr<RawWriter>> mne::make_raw_writer(const std::filesystem::path& path)
{
    const std::string extension = utf8_from_path(path.extension());
    std::unique_ptr<RawWriter> writer;
    if (iequals(extension, ".fif")) {
        writer = std::make_unique<FIFFRawWriter>();
    }
    if (!writer) {
        return fail(ErrorCode::Unsupported, "no writer for the format of {} (.fif)", utf8_from_path(path));
    }
    return writer;
}

//=============================================================================================================

Expected<void> mne::write_raw(const std::filesystem::path& path, const Raw& raw, RawWriterOptions options)
{
    auto made = make_raw_writer(path);
    if (!made) {
        return std::unexpected(made.error());
    }
    RawWriter& writer = **made;
    if (raw.first_samp < 0 || raw.last_samp < raw.first_samp) {
        return fail(ErrorCode::InvalidArgument, "the raw data of {} hold no samples", raw.info.filename);
    }
    const std::int32_t first = raw.first_samp;
    const std::int32_t last = raw.last_samp;
    options.firstSample = first;
    options.bufferSamples = static_cast<std::size_t>(std::min(kBlockSamples, last - first + 1));
    const auto read = [&](std::int32_t from, MatrixXd& data) -> Expected<void> {
        MatrixXd times;
        if (!raw.read_raw_segment(data, times, from, std::min(from + kBlockSamples - 1, last))) {
            return fail(ErrorCode::Io, "cannot read samples {} to {} of {}", from, std::min(from + kBlockSamples - 1, last), raw.info.filename);
        }
        return {};
    };

    MatrixXd data;
    if (writer.capabilities().physicalRange && options.physicalRange.empty()) {
        // The range of each channel's data, as mne.export.export_raw gives EDF.
        const auto channels = static_cast<std::size_t>(raw.info.nchan);
        options.physicalRange.assign(channels, {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()});
        for (std::int32_t from = first; from <= last; from += kBlockSamples) {
            if (auto e = read(from, data); !e) {
                return e;
            }
            for (std::size_t c = 0; c < channels; ++c) {
                const auto row = data.row(static_cast<Index>(c));
                options.physicalRange[c].first = std::min(options.physicalRange[c].first, row.minCoeff());
                options.physicalRange[c].second = std::max(options.physicalRange[c].second, row.maxCoeff());
            }
        }
    }
    if (auto e = writer.begin(path, raw.info, options); !e) {
        return e;
    }
    for (std::int32_t from = first; from <= last; from += kBlockSamples) {
        if (auto e = read(from, data); !e) {
            return e;
        }
        if (auto e = writer.append(0, RawBlockView::of(data, RawBlockUnits::Physical)); !e) {
            return e;
        }
    }
    const std::vector<Annotation> annotations(raw.annotations.begin(), raw.annotations.end());
    if (auto e = writer.annotate(annotations); !e) {
        return e;
    }
    return writer.finish();
}
