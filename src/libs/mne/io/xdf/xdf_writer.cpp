//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     xdf_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    XDFWriter: the chunks of XDF 1.0 (https://github.com/sccn/xdf/wiki/Specifications), as LabRecorder writes them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "xdf_writer.h"
#include "xdf_format_p.h"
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
#include <utility>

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

constexpr double kBoundarySeconds = 10.0; // LabRecorder writes a boundary chunk every 10 s

/** A float as the LSL description writes numbers: the shortest digits that read back the same. */
std::string number(double value)
{
    return std::isfinite(value) ? format_positional(value) : std::string("0");
}

/** The LSL stream type of a recording: the kind most of its channels have. */
std::string stream_type(const Info& info)
{
    std::size_t eeg = 0;
    std::size_t meg = 0;
    std::size_t nirs = 0;
    for (const ChannelInfo& ch : info.chs) {
        eeg += ch.kind == FIFFV_EEG_CH ? 1U : 0U;
        meg += ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_REF_MEG_CH ? 1U : 0U;
        nirs += ch.kind == FIFFV_FNIRS_CH ? 1U : 0U;
    }
    if (nirs >= std::max(eeg, meg) && nirs > 0) {
        return "NIRS";
    }
    return meg > eeg ? "MEG" : "EEG";
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct XDFWriter::Impl
{
    struct Stream
    {
        std::uint32_t id = 0;
        Info info;
        std::vector<double> cals;
        std::vector<double> scales; // SI units to the stored unit
        double sfreq = 0.0;
        double start = 0.0; // time of sample 0 for blocks without a time
        std::uint64_t samples = 0;
        double firstTime = std::numeric_limits<double>::quiet_NaN();
        double lastTime = std::numeric_limits<double>::quiet_NaN();
        std::vector<std::pair<double, double>> offsets;
        bool markers = false;
    };

    RawWriterOptions options;
    std::filesystem::path path;
    std::vector<Stream> streams;
    std::size_t markerStream = std::numeric_limits<std::size_t>::max();
    std::vector<Annotation> pending; // until stream 0 has a time
    std::string fileStart;
    double nextBoundary = std::numeric_limits<double>::quiet_NaN();
    bool begun = false;
    bool finished = false;
    DirectFile file;
    std::uint64_t offset = 0;
    std::string chunk;
    RawWriterStatus status;

    Expected<void> write(const std::string& bytes)
    {
        if (auto e = file.writeAt(offset, reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()); !e) {
            return e;
        }
        offset += bytes.size();
        status.bytes += bytes.size();
        return {};
    }

    Expected<void> sync()
    {
        return options.durable ? file.barrier() : Expected<void>();
    }

    std::string header_xml(const Stream& s, const std::string& name) const
    {
        std::string xml = "<?xml version=\"1.0\"?>\n<info>\n";
        xml += std::format("\t<name>{}</name>\n", xml_escape(name));
        if (s.markers) {
            xml += "\t<type>Markers</type>\n\t<channel_count>2</channel_count>\n\t<nominal_srate>0</nominal_srate>\n\t<channel_format>string</channel_format>\n";
        } else {
            xml += std::format("\t<type>{}</type>\n\t<channel_count>{}</channel_count>\n\t<nominal_srate>{}</nominal_srate>\n", stream_type(s.info), s.info.chs.size(), number(s.sfreq));
            xml += std::format("\t<channel_format>{}</channel_format>\n", options.sampleType == RawSampleType::Float64 ? "double64" : "float32");
        }
        const std::string source = s.info.device_info.serial.empty() ? std::format("mnecpp-{}", s.id) : s.info.device_info.serial;
        xml += std::format("\t<source_id>{}</source_id>\n\t<version>1.1</version>\n\t<created_at>{}</created_at>\n", xml_escape(source), number(s.start));
        xml += std::format("\t<uid>mnecpp-{}-{}</uid>\n\t<session_id>default</session_id>\n\t<hostname>mnecpp</hostname>\n", s.id, xml_escape(name));
        xml += "\t<desc>\n\t\t<channels>\n";
        if (s.markers) {
            xml += "\t\t\t<channel>\n\t\t\t\t<label>description</label>\n\t\t\t\t<type>Markers</type>\n\t\t\t</channel>\n";
            xml += "\t\t\t<channel>\n\t\t\t\t<label>duration</label>\n\t\t\t\t<unit>seconds</unit>\n\t\t\t\t<type>Markers</type>\n\t\t\t</channel>\n";
        } else {
            for (const ChannelInfo& ch : s.info.chs) {
                xml += std::format("\t\t\t<channel>\n\t\t\t\t<label>{}</label>\n\t\t\t\t<unit>{}</unit>\n\t\t\t\t<type>{}</type>\n\t\t\t</channel>\n",
                                   xml_escape(ch.ch_name), xdf_unit(ch), xdf_channel_type(ch));
            }
        }
        xml += "\t\t</channels>\n\t\t<acquisition>\n\t\t\t<manufacturer>MNE-CPP</manufacturer>\n";
        if (!s.info.device_info.model.empty()) {
            xml += std::format("\t\t\t<model>{}</model>\n", xml_escape(s.info.device_info.model));
        }
        xml += "\t\t</acquisition>\n\t</desc>\n</info>\n";
        return xml;
    }

    Expected<void> write_header(const Stream& s, const std::string& name)
    {
        chunk.clear();
        std::string content;
        put_uint32(content, s.id);
        content += header_xml(s, name);
        put_chunk(chunk, kTagStreamHeader, content);
        return write(chunk);
    }

    Expected<void> write_boundary()
    {
        chunk.clear();
        put_chunk(chunk, kTagBoundary, std::string(reinterpret_cast<const char*>(kBoundaryUuid.data()), kBoundaryUuid.size()));
        return write(chunk);
    }

    /** The time of stream 0's sample at an annotation's onset, in the clock of stream 0. */
    double marker_time(const Annotation& a) const
    {
        const Stream& s = streams.front();
        const double first = std::isnan(s.firstTime) ? s.start : s.firstTime;
        return first + a.onset - static_cast<double>(options.firstSample) / s.sfreq;
    }

    Expected<void> write_markers()
    {
        if (pending.empty()) {
            return {};
        }
        if (markerStream == std::numeric_limits<std::size_t>::max()) {
            Stream markers;
            markers.id = static_cast<std::uint32_t>(streams.size() + 1);
            markers.markers = true;
            markers.start = streams.front().start;
            markerStream = streams.size();
            streams.push_back(markers);
            if (auto e = write_header(streams.back(), "Annotations"); !e) {
                return e;
            }
        }
        Stream& m = streams[markerStream];
        std::string content;
        put_uint32(content, m.id);
        put_varlen(content, pending.size());
        for (const Annotation& a : pending) {
            const double time = marker_time(a);
            content += static_cast<char>(8);
            put_double(content, time);
            put_string(content, a.description);
            put_string(content, format_positional(a.duration));
            m.firstTime = std::isnan(m.firstTime) ? time : std::min(m.firstTime, time);
            m.lastTime = std::isnan(m.lastTime) ? time : std::max(m.lastTime, time);
            ++m.samples;
        }
        pending.clear();
        chunk.clear();
        put_chunk(chunk, kTagSamples, content);
        if (auto e = write(chunk); !e) {
            return e;
        }
        return sync();
    }

    Expected<void> write_footer(const Stream& s)
    {
        std::string xml = "<?xml version=\"1.0\"?>\n<info>\n";
        xml += std::format("\t<first_timestamp>{}</first_timestamp>\n\t<last_timestamp>{}</last_timestamp>\n\t<sample_count>{}</sample_count>\n",
                           number(s.firstTime), number(s.lastTime), s.samples);
        xml += "\t<clock_offsets>";
        for (const auto& [time, value] : s.offsets) {
            xml += std::format("<offset><time>{}</time><value>{}</value></offset>", number(time), number(value));
        }
        xml += "</clock_offsets>\n</info>\n";
        std::string content;
        put_uint32(content, s.id);
        content += xml;
        chunk.clear();
        put_chunk(chunk, kTagStreamFooter, content);
        return write(chunk);
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

XDFWriter::XDFWriter()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

XDFWriter::~XDFWriter()
{
    static_cast<void>(finish());
}

//=============================================================================================================

Expected<void> XDFWriter::begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options)
{
    Impl& d = *m_pImpl;
    if (d.begun) {
        return fail(ErrorCode::InvalidArgument, "the writer has begun already");
    }
    if (options.sampleType != RawSampleType::Float32 && options.sampleType != RawSampleType::Float64) {
        return fail(ErrorCode::Unsupported, "XDF files of MNE-CPP store float32 or double64 physical values");
    }
    d.options = options;
    d.path = path;
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    // The file header with the UTC time of the first sample.
    std::string datetime = "1970-01-01T00:00:00+0000";
    if (const auto start = file_start(info, options.firstSample)) {
        const auto seconds = std::chrono::floor<std::chrono::seconds>(*start);
        datetime = std::format("{:%Y-%m-%dT%H:%M:%S}.{:06}+0000", seconds, (*start - seconds).count());
    }
    std::string content = std::format("<?xml version=\"1.0\"?>\n<info>\n\t<version>1.0</version>\n\t<datetime>{}</datetime>\n</info>\n", datetime);
    std::string bytes = "XDF:";
    put_chunk(bytes, kTagFileHeader, content);
    d.begun = true;
    d.finished = true; // until the file is open
    if (auto e = d.file.open(utf8_from_path(path), false); !e) {
        return e;
    }
    if (auto e = d.write(bytes); !e) {
        return e;
    }
    d.finished = false;
    d.status.files = 1;
    if (auto e = add_stream(info); !e) {
        return std::unexpected(e.error());
    }
    d.streams.front().start = info.sfreq > 0.0f ? static_cast<double>(options.firstSample) / static_cast<double>(info.sfreq) : 0.0;
    return d.sync();
}

//=============================================================================================================

Expected<std::size_t> XDFWriter::add_stream(const Info& info)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (!(info.sfreq > 0.0f)) {
        return fail(ErrorCode::Unsupported, "XDF streams of MNE-CPP have a nominal sampling rate");
    }
    Impl::Stream s;
    s.id = static_cast<std::uint32_t>(d.streams.size() + 1);
    s.info = info;
    s.sfreq = static_cast<double>(info.sfreq);
    s.cals = stored_calibrations(info);
    for (const ChannelInfo& ch : info.chs) {
        s.scales.push_back(xdf_scale(ch));
    }
    const std::string name = info.device_info.model.empty() ? std::format("{} {}", stream_type(info), s.id) : info.device_info.model;
    if (auto e = d.write_header(s, name); !e) {
        return std::unexpected(e.error());
    }
    d.streams.push_back(std::move(s));
    return d.streams.size() - 1;
}

//=============================================================================================================

Expected<void> XDFWriter::append(std::size_t stream, const RawBlockView& block)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (stream >= d.streams.size() || d.streams[stream].markers || static_cast<std::size_t>(block.channels()) != d.streams[stream].info.chs.size()) {
        return fail(ErrorCode::InvalidArgument, "a block of {} channels for no stream {} of as many channels", block.channels(), stream);
    }
    if (block.samples() == 0) {
        return {};
    }
    Impl::Stream& s = d.streams[stream];
    const double time = std::isnan(block.time()) ? s.start + static_cast<double>(s.samples) / s.sfreq : block.time();
    const bool doubles = d.options.sampleType == RawSampleType::Float64;
    std::string& content = d.chunk;
    content.clear();
    put_uint32(content, s.id);
    put_varlen(content, static_cast<std::uint64_t>(block.samples()));
    for_each_physical(block, s.cals, [&](Eigen::Index sample, Eigen::Index c, double value) {
        if (c == 0) {
            // The time stamp of the first sample; the others follow from the nominal rate.
            if (sample == 0) {
                content += static_cast<char>(8);
                put_double(content, time);
            } else {
                content += static_cast<char>(0);
            }
        }
        const double stored = value * s.scales[static_cast<std::size_t>(c)];
        if (doubles) {
            put_double(content, stored);
        } else {
            put_float(content, static_cast<float>(stored));
        }
    });
    std::string bytes;
    put_chunk(bytes, kTagSamples, content);
    if (auto e = d.write(bytes); !e) {
        return e;
    }
    s.firstTime = std::isnan(s.firstTime) ? time : s.firstTime;
    s.lastTime = time + static_cast<double>(block.samples() - 1) / s.sfreq;
    s.samples += static_cast<std::uint64_t>(block.samples());
    if (stream == 0) {
        d.status.samples = s.samples;
        if (auto e = d.write_markers(); !e) {
            return e;
        }
        // A boundary chunk every 10 s of the first stream, as LabRecorder writes them.
        if (std::isnan(d.nextBoundary)) {
            d.nextBoundary = s.firstTime + kBoundarySeconds;
        }
        if (s.lastTime >= d.nextBoundary) {
            if (auto e = d.write_boundary(); !e) {
                return e;
            }
            d.nextBoundary += kBoundarySeconds * std::floor((s.lastTime - d.nextBoundary) / kBoundarySeconds + 1.0);
        }
    }
    return d.sync();
}

//=============================================================================================================

Expected<void> XDFWriter::annotate(std::span<const Annotation> annotations)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    d.pending.insert(d.pending.end(), annotations.begin(), annotations.end());
    // Markers wait for the time of the first sample of stream 0, from which their time stamps count.
    if (d.streams.front().samples > 0) {
        return d.write_markers();
    }
    return {};
}

//=============================================================================================================

Expected<void> XDFWriter::clock_offset(std::size_t stream, double collectionTime, double offset)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (stream >= d.streams.size()) {
        return fail(ErrorCode::InvalidArgument, "no stream {}", stream);
    }
    std::string content;
    put_uint32(content, d.streams[stream].id);
    put_double(content, collectionTime);
    put_double(content, offset);
    d.chunk.clear();
    put_chunk(d.chunk, kTagClockOffset, content);
    d.streams[stream].offsets.emplace_back(collectionTime, offset);
    if (auto e = d.write(d.chunk); !e) {
        return e;
    }
    return d.sync();
}

//=============================================================================================================

Expected<void> XDFWriter::finish()
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return {};
    }
    auto markers = d.write_markers();
    d.finished = true;
    if (!markers) {
        d.file.close();
        return markers;
    }
    for (const Impl::Stream& s : d.streams) {
        if (auto e = d.write_footer(s); !e) {
            d.file.close();
            return e;
        }
    }
    auto e = d.file.barrier();
    d.file.close();
    return e;
}

//=============================================================================================================

RawWriterCapabilities XDFWriter::capabilities() const
{
    RawWriterCapabilities c;
    c.multiRate = true;
    c.crashSafe = true;
    c.timeStamps = true;
    c.lossless = m_pImpl->options.sampleType == RawSampleType::Float64;
    c.resolution = c.lossless ? "double64 physical values (voltages in microvolts): every double value"
                              : "float32 physical values (voltages in microvolts): 24 significant bits, a relative error of at most 2^-24";
    return c;
}

//=============================================================================================================

RawWriterStatus XDFWriter::status() const
{
    return m_pImpl->status;
}

//=============================================================================================================

std::vector<std::filesystem::path> XDFWriter::files() const
{
    return m_pImpl->begun ? std::vector<std::filesystem::path>{m_pImpl->path} : std::vector<std::filesystem::path>{};
}

//=============================================================================================================

std::string_view XDFWriter::format_name() const
{
    return "XDF";
}

//=============================================================================================================

bool XDFWriter::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".xdf");
}
