//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainvision_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainVisionWriter: the header, the markers and the multiplexed samples of pybv 0.8.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainvision_writer.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/io/direct_file_p.h>
#include <mne/io/raw_writer_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <string>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

constexpr double kDefaultResolution = 1e-7; // 0.1 uV, as MNE-Python exports

/** @p text with commas coded as "\1", as the BrainVision specification asks. */
std::string escape_commas(std::string_view text)
{
    std::string out;
    for (char ch : text) {
        if (ch == ',') {
            out += "\\1";
        } else {
            out += ch;
        }
    }
    return out;
}

/** The time of the first sample as the date of the New Segment marker (YYYYMMDDhhmmssuuuuuu), or empty if unknown. */
std::string marker_date(const Info& info, std::int64_t firstSample)
{
    const auto start = file_start(info, firstSample);
    if (!start) {
        return {};
    }
    const auto seconds = std::chrono::floor<std::chrono::seconds>(*start);
    return std::format("{:%Y%m%d%H%M%S}{:06}", seconds, (*start - seconds).count());
}

/** The marker type and description of an annotation, as mne.export._brainvision._mne_annots2pybv_events triages it. */
std::pair<std::string, std::string> marker_of(const std::string& description)
{
    for (const auto& [prefix, type] : {std::pair<std::string_view, std::string_view>{"Stimulus/S", "Stimulus"}, {"Response/R", "Response"}}) {
        if (description.starts_with(prefix)) {
            const std::string code(trimmed(std::string_view(description).substr(prefix.size())));
            if (!code.empty() && std::all_of(code.begin(), code.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
                return {std::string(type), std::format("{}{:>3}", type.front(), code)};
            }
            return {"Comment", description.substr(prefix.size())};
        }
    }
    if (description.starts_with("Comment/")) {
        return {"Comment", description.substr(8)};
    }
    return {"Comment", description};
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct BrainVisionWriter::Impl
{
    RawWriterOptions options;
    std::filesystem::path header;
    std::vector<double> cals;    // stored values to SI units
    std::vector<double> factors; // SI units to stored values: unit scale / resolution
    std::size_t channels = 0;
    double sfreq = 0.0;
    bool begun = false;
    bool finished = false;
    DirectFile eeg;
    DirectFile vmrk;
    std::uint64_t eegBytes = 0;
    std::uint64_t vmrkBytes = 0;
    std::size_t markers = 0;
    std::vector<std::byte> buffer;
    RawWriterStatus status;

    Expected<void> write_text(DirectFile& file, std::uint64_t& offset, const std::string& text)
    {
        if (auto e = file.writeAt(offset, reinterpret_cast<const std::byte*>(text.data()), text.size()); !e) {
            return e;
        }
        offset += text.size();
        status.bytes += text.size();
        return {};
    }

    Expected<void> sync(DirectFile& file) const
    {
        return options.durable ? file.barrier() : Expected<void>();
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrainVisionWriter::BrainVisionWriter()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

BrainVisionWriter::~BrainVisionWriter()
{
    static_cast<void>(finish());
}

//=============================================================================================================

Expected<void> BrainVisionWriter::begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options)
{
    Impl& d = *m_pImpl;
    if (d.begun) {
        return fail(ErrorCode::InvalidArgument, "the writer has begun already");
    }
    if (!(info.sfreq > 0.0f)) {
        return fail(ErrorCode::Unsupported, "BrainVision data need a sampling rate");
    }
    if (options.sampleType != RawSampleType::Float32 && options.sampleType != RawSampleType::Int16) {
        return fail(ErrorCode::Unsupported, "BrainVision files store float32 or int16 samples");
    }
    if (options.resolution < 0.0 || !std::isfinite(options.resolution)) {
        return fail(ErrorCode::InvalidArgument, "the resolution must be positive");
    }
    d.options = options;
    d.channels = info.chs.size();
    d.sfreq = static_cast<double>(info.sfreq);
    d.cals = stored_calibrations(info);
    const double resolution = options.resolution > 0.0 ? options.resolution : kDefaultResolution;

    const std::string base = utf8_from_path(path.stem());
    d.header = path;
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::filesystem::path eegPath = path.parent_path() / path_from_utf8(base + ".eeg");
    const std::filesystem::path vmrkPath = path.parent_path() / path_from_utf8(base + ".vmrk");

    // The header, as pybv writes it: voltages in uV, degrees Celsius in degC, other units unscaled.
    std::string vhdr = "Brain Vision Data Exchange Header File Version 1.0\n; Written using MNE-CPP\n\n[Common Infos]\nCodepage=UTF-8\n";
    vhdr += std::format("DataFile={}.eeg\nMarkerFile={}.vmrk\nDataFormat=BINARY\n", base, base);
    vhdr += "; Data orientation: MULTIPLEXED=ch1,pt1, ch2,pt1 ...\nDataOrientation=MULTIPLEXED\n";
    std::string interval = format_positional(1e6 / d.sfreq);
    if (interval.find('.') == std::string::npos) {
        interval += ".0"; // Python's repr of a float
    }
    vhdr += std::format("NumberOfChannels={}\n; Sampling interval in microseconds\nSamplingInterval={}\n\n", d.channels, interval);
    vhdr += std::format("[Binary Infos]\nBinaryFormat={}\n\n", options.sampleType == RawSampleType::Int16 ? "INT_16" : "IEEE_FLOAT_32");
    vhdr += "[Channel Infos]\n; Each entry: Ch<Channel number>=<Name>,<Reference channel name>,\n";
    vhdr += "; <Resolution in \"Unit\">,<Unit>, Future extensions..\n; Fields are delimited by commas, some fields might be omitted (empty).\n";
    vhdr += "; Commas in channel names are coded as \"\\1\".\n";
    d.factors.resize(d.channels);
    for (std::size_t c = 0; c < d.channels; ++c) {
        const ChannelInfo& ch = info.chs[c];
        std::string unit;
        double scale = 1.0;
        if (ch.unit == FIFF_UNIT_V) {
            unit = "\xC2\xB5V"; // uV
            scale = 1e6;
        } else if (ch.unit == FIFF_UNIT_CEL) {
            unit = "\xC2\xB0"
                   "C"; // degC
        } else {
            unit = unit_symbol(ch.unit);
        }
        // The resolution in the unit, to 15 significant digits (0.1 uV, not 0.09999999999999999 uV), as the header says it.
        const double inUnit = std::stod(std::format("{:.15g}", resolution * scale));
        d.factors[c] = scale / inUnit;
        vhdr += std::format("Ch{}={},,{},{}\n", c + 1, escape_commas(ch.ch_name), format_positional(inUnit), unit);
    }
    vhdr += "\n[Comment]\n\n";

    std::string marker = "Brain Vision Data Exchange Marker File, Version 1.0\n; Written using MNE-CPP\n\n[Common Infos]\nCodepage=UTF-8\n";
    marker += std::format("DataFile={}.eeg\n\n[Marker Infos]\n", base);
    marker += "; Each entry: Mk<Marker number>=<Type>,<Description>,<Position in data points>,\n";
    marker += ";             <Size in data points>, <Channel number (0 = marker is related to all channels)>\n";
    marker += ";             <Date (YYYYMMDDhhmmssuuuuuu)>\n; Fields are delimited by commas, some fields might be omitted (empty).\n";
    marker += "; Commas in type or description text are coded as \"\\1\".\n";
    if (const std::string date = marker_date(info, options.firstSample); !date.empty()) {
        marker += std::format("Mk1=New Segment,,1,1,0,{}\n", date);
        d.markers = 1;
    }

    d.begun = true;
    d.finished = true; // until every file is open
    DirectFile vhdrFile;
    std::uint64_t vhdrBytes = 0;
    if (auto e = vhdrFile.open(utf8_from_path(path), false); !e) {
        return e;
    }
    if (auto e = d.write_text(vhdrFile, vhdrBytes, vhdr); !e) {
        return e;
    }
    if (auto e = d.sync(vhdrFile); !e) {
        return e;
    }
    vhdrFile.close();
    if (auto e = d.vmrk.open(utf8_from_path(vmrkPath), false); !e) {
        return e;
    }
    if (auto e = d.write_text(d.vmrk, d.vmrkBytes, marker); !e) {
        return e;
    }
    if (auto e = d.eeg.open(utf8_from_path(eegPath), false); !e) {
        return e;
    }
    d.finished = false;
    d.status.files = 1;
    return {};
}

//=============================================================================================================

Expected<void> BrainVisionWriter::append(std::size_t stream, const RawBlockView& block)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (stream != 0 || static_cast<std::size_t>(block.channels()) != d.channels) {
        return fail(ErrorCode::InvalidArgument, "a block of {} channels for {} channels of stream 0", block.channels(), d.channels);
    }
    const bool int16 = d.options.sampleType == RawSampleType::Int16;
    const std::size_t bytes = static_cast<std::size_t>(block.samples()) * d.channels * (int16 ? 2U : 4U);
    d.buffer.resize(bytes);
    std::byte* out = d.buffer.data();
    for_each_physical(block, d.cals, [&](Eigen::Index s, Eigen::Index c, double value) {
        const std::size_t at = static_cast<std::size_t>(s) * d.channels + static_cast<std::size_t>(c);
        const double stored = value * d.factors[static_cast<std::size_t>(c)];
        if (int16) {
            const double rounded = std::isnan(stored) ? 0.0 : std::clamp(std::nearbyint(stored), -32767.0, 32767.0);
            auto word = std::bit_cast<std::uint16_t>(static_cast<std::int16_t>(rounded));
            if constexpr (std::endian::native == std::endian::big) {
                word = std::byteswap(word);
            }
            std::memcpy(out + at * 2, &word, 2);
        } else {
            auto word = std::bit_cast<std::uint32_t>(static_cast<float>(stored));
            if constexpr (std::endian::native == std::endian::big) {
                word = std::byteswap(word);
            }
            std::memcpy(out + at * 4, &word, 4);
        }
    });
    if (auto e = d.eeg.writeAt(d.eegBytes, out, bytes); !e) {
        return e;
    }
    d.eegBytes += bytes;
    d.status.bytes += bytes;
    d.status.samples += static_cast<std::uint64_t>(block.samples());
    return d.sync(d.eeg);
}

//=============================================================================================================

Expected<void> BrainVisionWriter::annotate(std::span<const Annotation> annotations)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (annotations.empty()) {
        return {};
    }
    std::string lines;
    for (const Annotation& a : annotations) {
        // 1-based positions from the first sample of the file
        const std::int64_t position = std::max<std::int64_t>(std::llround(a.onset * d.sfreq) - d.options.firstSample, 0) + 1;
        const std::int64_t size = std::max<std::int64_t>(std::llround(a.duration * d.sfreq), 0);
        const auto [type, text] = marker_of(a.description);
        lines += std::format("Mk{}={},{},{},{},0\n", ++d.markers, type, escape_commas(text), position, size);
    }
    if (auto e = d.write_text(d.vmrk, d.vmrkBytes, lines); !e) {
        return e;
    }
    return d.sync(d.vmrk);
}

//=============================================================================================================

Expected<void> BrainVisionWriter::finish()
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return {};
    }
    d.finished = true;
    auto e = d.eeg.barrier();
    auto m = d.vmrk.barrier();
    d.eeg.close();
    d.vmrk.close();
    return !e ? e : m;
}

//=============================================================================================================

RawWriterCapabilities BrainVisionWriter::capabilities() const
{
    RawWriterCapabilities c;
    c.crashSafe = true;
    c.resolution = m_pImpl->options.sampleType == RawSampleType::Int16
        ? "int16 in steps of the resolution (0.1 uV by default), rounded to nearest: an error of at most half a step, saturated at +-32767 steps"
        : "float32 in units of the resolution (0.1 uV for voltages): 24 significant bits, a relative error of at most 2^-24";
    return c;
}

//=============================================================================================================

RawWriterStatus BrainVisionWriter::status() const
{
    return m_pImpl->status;
}

//=============================================================================================================

std::vector<std::filesystem::path> BrainVisionWriter::files() const
{
    return m_pImpl->begun ? std::vector<std::filesystem::path>{m_pImpl->header} : std::vector<std::filesystem::path>{};
}

//=============================================================================================================

std::string_view BrainVisionWriter::format_name() const
{
    return "BrainVision";
}

//=============================================================================================================

bool BrainVisionWriter::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".vhdr");
}
