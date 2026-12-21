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
#include "raw_writer_p.h"
#include "brainvision/brainvision_writer.h"
#include "edf/edf_writer.h"
#include "fiff/fiff_raw_writer.h"
#include "snirf/snirf_writer.h"
#include "xdf/xdf_writer.h"
#include <mne/core/constants.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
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
// DEFINE PRIVATE FUNCTIONS
//=============================================================================================================

std::vector<double> mne::detail::stored_calibrations(const Info& info)
{
    std::vector<double> cals;
    cals.reserve(info.chs.size());
    for (const ChannelInfo& ch : info.chs) {
        cals.push_back(static_cast<double>(ch.cal) * static_cast<double>(ch.range));
    }
    return cals;
}

//=============================================================================================================

std::optional<std::chrono::sys_time<std::chrono::microseconds>> mne::detail::file_start(const Info& info, std::int64_t firstSample)
{
    if (info.meas_date[0] == -1 || (info.meas_date[0] == 0 && info.meas_date[1] == 0)) {
        return std::nullopt;
    }
    const std::chrono::sys_time<std::chrono::microseconds> sample0{std::chrono::seconds(info.meas_date[0]) + std::chrono::microseconds(info.meas_date[1])};
    const double offset = info.sfreq > 0.0f ? static_cast<double>(firstSample) * 1e6 / static_cast<double>(info.sfreq) : 0.0;
    return sample0 + std::chrono::microseconds(std::llround(offset));
}

//=============================================================================================================

std::string mne::detail::format_positional(double value)
{
    char buffer[64];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::scientific);
    if (ec != std::errc()) {
        return "0";
    }
    const std::string scientific(buffer, end);
    const std::size_t e = scientific.find('e');
    std::string mantissa = scientific.substr(0, e);
    const int exponent = std::atoi(scientific.c_str() + e + 1);
    const bool negative = mantissa.starts_with('-');
    if (negative) {
        mantissa.erase(0, 1);
    }
    std::string digits;
    for (char ch : mantissa) {
        if (ch != '.') {
            digits += ch;
        }
    }
    // digits d0 d1 d2 ... with the decimal point after d0, shifted by the exponent
    const int point = 1 + exponent;
    std::string text;
    if (point <= 0) {
        text = "0." + std::string(static_cast<std::size_t>(-point), '0') + digits;
    } else if (point >= static_cast<int>(digits.size())) {
        text = digits + std::string(static_cast<std::size_t>(point) - digits.size(), '0');
    } else {
        text = digits.substr(0, static_cast<std::size_t>(point)) + "." + digits.substr(static_cast<std::size_t>(point));
    }
    return negative ? "-" + text : text;
}

//=============================================================================================================

std::string mne::detail::unit_symbol(std::int32_t unit)
{
    switch (unit) {
        case FIFF_UNIT_V:
            return "V";
        case FIFF_UNIT_T:
            return "T";
        case FIFF_UNIT_T_M:
            return "T/m";
        case FIFF_UNIT_MOL:
            return "M";
        case FIFF_UNIT_CEL:
            return "C";
        case FIFF_UNIT_MHO:
            return "S";
        case FIFF_UNIT_SEC:
            return "s";
        case 210: // FIFF_UNIT_PX of MNE-Python, pixels of eye trackers
            return "px";
        default:
            return "n/a";
    }
}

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
    } else if (iequals(extension, ".vhdr")) {
        writer = std::make_unique<BrainVisionWriter>();
    } else if (iequals(extension, ".edf")) {
        writer = std::make_unique<EDFWriter>(EDFWriter::Variant::EDF);
    } else if (iequals(extension, ".bdf")) {
        writer = std::make_unique<EDFWriter>(EDFWriter::Variant::BDF);
    } else if (iequals(extension, ".xdf")) {
        writer = std::make_unique<XDFWriter>();
    } else if (iequals(extension, ".snirf")) {
        writer = std::make_unique<SNIRFWriter>();
    }
    if (!writer) {
        return fail(ErrorCode::Unsupported, "no writer for the format of {} (.fif, .vhdr, .edf, .bdf, .xdf, .snirf)", utf8_from_path(path));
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
