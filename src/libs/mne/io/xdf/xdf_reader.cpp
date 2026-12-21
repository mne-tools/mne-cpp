//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     xdf_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    XDFReader: the chunks of XDF 1.0, the time stamps and clock offsets of its streams, read_raw_xdf().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "xdf_reader.h"
#include "xdf_format_p.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/base/xml.h>
#include <mne/io/channel_kinds_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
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

/** Reads little-endian values from the bytes of a file; every read fails past the end. */
class Cursor
{
public:
    explicit Cursor(std::span<const std::byte> bytes)
    : m_bytes(bytes)
    {
    }

    std::size_t position() const
    {
        return m_at;
    }

    std::size_t remaining() const
    {
        return m_bytes.size() - m_at;
    }

    void seek(std::size_t position)
    {
        m_at = std::min(position, m_bytes.size());
    }

    template<typename T>
    std::optional<T> read()
    {
        if (remaining() < sizeof(T)) {
            return std::nullopt;
        }
        T value;
        std::memcpy(&value, m_bytes.data() + m_at, sizeof(T));
        if constexpr (std::endian::native == std::endian::big && sizeof(T) > 1) {
            value = std::byteswap(value);
        }
        m_at += sizeof(T);
        return value;
    }

    std::optional<std::uint64_t> varlen()
    {
        const auto width = read<std::uint8_t>();
        if (!width) {
            return std::nullopt;
        }
        switch (*width) {
            case 1:
                if (auto v = read<std::uint8_t>()) {
                    return *v;
                }
                return std::nullopt;
            case 4:
                if (auto v = read<std::uint32_t>()) {
                    return *v;
                }
                return std::nullopt;
            case 8:
                return read<std::uint64_t>();
            default:
                return std::nullopt;
        }
    }

    std::optional<std::string_view> text(std::size_t count)
    {
        if (remaining() < count) {
            return std::nullopt;
        }
        std::string_view view(reinterpret_cast<const char*>(m_bytes.data() + m_at), count);
        m_at += count;
        return view;
    }

private:
    std::span<const std::byte> m_bytes;
    std::size_t m_at = 0;
};

double xml_number(std::string_view text, double fallback = 0.0)
{
    const std::string_view value = trimmed(text);
    double parsed = fallback;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return ec == std::errc() ? parsed : fallback;
}

std::string child_text(const XMLElement& element, std::string_view name)
{
    const XMLElement* child = element.child(name);
    return child ? std::string(trimmed(child->text)) : std::string();
}

/** The UTC time of an ISO 8601 date of a file header (2026-12-21T12:00:00.623456+0000, LabRecorder's form). */
std::optional<std::chrono::sys_time<std::chrono::microseconds>> parse_datetime(std::string_view text)
{
    int year = 0;
    unsigned month = 0;
    unsigned day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (text.size() < 19 || std::sscanf(std::string(text.substr(0, 19)).c_str(), "%d-%u-%uT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) {
        return std::nullopt;
    }
    std::chrono::microseconds fraction{0};
    std::size_t at = 19;
    if (at < text.size() && text[at] == '.') {
        std::size_t digits = 0;
        std::int64_t value = 0;
        for (++at; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at, ++digits) {
            if (digits < 6) {
                value = value * 10 + (text[at] - '0');
            }
        }
        for (; digits < 6; ++digits) {
            value *= 10;
        }
        fraction = std::chrono::microseconds(value);
    }
    std::chrono::minutes zone{0};
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
        const std::string digits(text.substr(at + 1));
        int hh = 0;
        int mm = 0;
        if (std::sscanf(digits.c_str(), "%2d:%2d", &hh, &mm) == 2 || std::sscanf(digits.c_str(), "%2d%2d", &hh, &mm) == 2) {
            zone = std::chrono::minutes(hh * 60 + mm) * (text[at] == '-' ? -1 : 1);
        }
    }
    const std::chrono::sys_days date = std::chrono::year{year} / std::chrono::month{month} / std::chrono::day{day};
    return date + std::chrono::hours(hour) + std::chrono::minutes(minute) + std::chrono::seconds(second) + fraction - zone;
}

/** The kind of a channel from its LSL type, as an MNE-Python channel type. */
std::string_view channel_type(std::string_view type)
{
    const std::string lower = to_lower(std::string(type));
    if (lower == "eeg" || lower.empty()) {
        return "eeg";
    }
    if (lower == "eog" || lower == "ecg" || lower == "emg" || lower == "misc") {
        return lower == "eog" ? "eog" : (lower == "ecg" ? "ecg" : (lower == "emg" ? "emg" : "misc"));
    }
    if (lower == "stim" || lower == "trigger" || lower == "trig") {
        return "stim";
    }
    if (lower == "hbo") {
        return "hbo";
    }
    if (lower == "hbr") {
        return "hbr";
    }
    return "misc";
}

/** The factor from an LSL unit to SI units. */
double unit_factor(std::string_view unit)
{
    const std::string lower = to_lower(std::string(trimmed(unit)));
    if (lower == "microvolts" || lower == "microvolt" || lower == "uv" || lower == "\xc2\xb5v") {
        return 1e-6;
    }
    if (lower == "millivolts" || lower == "millivolt" || lower == "mv") {
        return 1e-3;
    }
    if (lower == "nanovolts" || lower == "nv") {
        return 1e-9;
    }
    return 1.0;
}

struct Stream
{
    XDFStreamInfo info;
    XMLElement header;
    std::vector<double> values; // samples x channels
    std::vector<std::string> strings;
    std::vector<double> stamps;
    std::vector<std::pair<double, double>> offsets;
};

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct XDFReader::Impl
{
    std::vector<Stream> streams;
    std::vector<XDFStreamInfo> infos;
    std::optional<std::chrono::sys_time<std::chrono::microseconds>> start;
    std::size_t selected = std::numeric_limits<std::size_t>::max();
    std::vector<double> factors; // of the selected stream: stored unit to SI

    bool parse_samples(Stream& s, Cursor& in, std::size_t end)
    {
        const auto count = in.varlen();
        if (!count) {
            return false;
        }
        const std::size_t channels = s.info.channelCount;
        const std::string& format = s.info.channelFormat;
        const double interval = s.info.nominalSrate > 0.0 ? 1.0 / s.info.nominalSrate : 0.0;
        for (std::uint64_t i = 0; i < *count; ++i) {
            const auto stampBytes = in.read<std::uint8_t>();
            if (!stampBytes) {
                return false;
            }
            double stamp = s.stamps.empty() ? 0.0 : s.stamps.back() + interval;
            if (*stampBytes == 8) {
                const auto value = in.read<std::uint64_t>();
                if (!value) {
                    return false;
                }
                stamp = std::bit_cast<double>(*value);
            }
            s.stamps.push_back(stamp);
            for (std::size_t c = 0; c < channels; ++c) {
                std::optional<double> value;
                if (format == "float32") {
                    if (auto v = in.read<std::uint32_t>()) {
                        value = static_cast<double>(std::bit_cast<float>(*v));
                    }
                } else if (format == "double64") {
                    if (auto v = in.read<std::uint64_t>()) {
                        value = std::bit_cast<double>(*v);
                    }
                } else if (format == "int8") {
                    if (auto v = in.read<std::int8_t>()) {
                        value = *v;
                    }
                } else if (format == "int16") {
                    if (auto v = in.read<std::int16_t>()) {
                        value = *v;
                    }
                } else if (format == "int32") {
                    if (auto v = in.read<std::int32_t>()) {
                        value = *v;
                    }
                } else if (format == "int64") {
                    if (auto v = in.read<std::int64_t>()) {
                        value = static_cast<double>(*v);
                    }
                } else if (format == "string") {
                    const auto length = in.varlen();
                    const auto text = length ? in.text(static_cast<std::size_t>(*length)) : std::nullopt;
                    if (!text) {
                        return false;
                    }
                    s.strings.emplace_back(*text);
                    continue;
                } else {
                    return false;
                }
                if (!value) {
                    return false;
                }
                s.values.push_back(*value);
            }
            if (in.position() > end) {
                return false;
            }
        }
        s.info.samples = s.stamps.size();
        return true;
    }

    bool parse(std::span<const std::byte> bytes)
    {
        Cursor in(bytes);
        const auto magic = in.text(4);
        if (!magic || *magic != "XDF:") {
            return false;
        }
        while (in.remaining() > 0) {
            const auto length = in.varlen();
            if (!length || *length < 2 || *length > in.remaining()) {
                break; // cut off: the file ends at the last complete chunk
            }
            const std::size_t end = in.position() + static_cast<std::size_t>(*length);
            const std::uint16_t tag = *in.read<std::uint16_t>();
            if (tag == kTagFileHeader) {
                const auto text = in.text(end - in.position());
                if (auto xml = parse_xml(*text)) {
                    start = parse_datetime(child_text(*xml, "datetime"));
                }
            } else if (tag == kTagStreamHeader || tag == kTagSamples || tag == kTagClockOffset || tag == kTagStreamFooter) {
                const auto id = in.read<std::uint32_t>();
                if (!id) {
                    break;
                }
                auto it = std::find_if(streams.begin(), streams.end(), [&](const Stream& s) { return s.info.id == *id; });
                if (tag == kTagStreamHeader) {
                    auto xml = parse_xml(*in.text(end - in.position()));
                    if (!xml) {
                        return false;
                    }
                    Stream s;
                    s.info.id = *id;
                    s.info.name = child_text(*xml, "name");
                    s.info.type = child_text(*xml, "type");
                    s.info.channelFormat = child_text(*xml, "channel_format");
                    s.info.channelCount = static_cast<std::size_t>(xml_number(child_text(*xml, "channel_count")));
                    s.info.nominalSrate = xml_number(child_text(*xml, "nominal_srate"));
                    s.header = std::move(*xml);
                    streams.push_back(std::move(s));
                } else if (it == streams.end()) {
                    // samples of a stream without a header cannot be read
                } else if (tag == kTagSamples) {
                    if (!parse_samples(*it, in, end)) {
                        break;
                    }
                } else if (tag == kTagClockOffset) {
                    const auto collection = in.read<std::uint64_t>();
                    const auto offset = in.read<std::uint64_t>();
                    if (collection && offset) {
                        it->offsets.emplace_back(std::bit_cast<double>(*collection), std::bit_cast<double>(*offset));
                        it->info.clockOffsets = it->offsets.size();
                    }
                }
            }
            in.seek(end); // the next chunk
        }
        for (Stream& s : streams) {
            infos.push_back(s.info);
        }
        return true;
    }

    /** Time stamps corrected by the straight line through the stream's clock offsets (least squares). */
    std::vector<double> corrected(const Stream& s) const
    {
        std::vector<double> stamps = s.stamps;
        if (s.offsets.empty()) {
            return stamps;
        }
        double slope = 0.0;
        double intercept = s.offsets.front().second;
        if (s.offsets.size() > 1) {
            double mt = 0.0;
            double mv = 0.0;
            for (const auto& [t, v] : s.offsets) {
                mt += t;
                mv += v;
            }
            mt /= static_cast<double>(s.offsets.size());
            mv /= static_cast<double>(s.offsets.size());
            double stt = 0.0;
            double stv = 0.0;
            for (const auto& [t, v] : s.offsets) {
                stt += (t - mt) * (t - mt);
                stv += (t - mt) * (v - mv);
            }
            slope = stt > 0.0 ? stv / stt : 0.0;
            intercept = mv - slope * mt;
        }
        for (double& t : stamps) {
            t += intercept + slope * t;
        }
        return stamps;
    }

    bool readable(std::size_t index) const
    {
        return index < streams.size() && streams[index].info.nominalSrate > 0.0 && streams[index].info.channelFormat != "string" &&
            streams[index].info.channelCount > 0;
    }

    void choose(std::size_t index)
    {
        selected = index;
        factors.clear();
        const XMLElement* desc = streams[index].header.child("desc");
        const XMLElement* channels = desc ? desc->child("channels") : nullptr;
        std::size_t c = 0;
        if (channels) {
            for (const XMLElement& ch : channels->children) {
                if (ch.local_name() == "channel" && c < streams[index].info.channelCount) {
                    factors.push_back(unit_factor(child_text(ch, "unit")));
                    ++c;
                }
            }
        }
        factors.resize(streams[index].info.channelCount, 1.0);
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

XDFReader::XDFReader()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

XDFReader::~XDFReader() = default;

//=============================================================================================================

bool XDFReader::open(const std::filesystem::path& path)
{
    m_pImpl = std::make_unique<Impl>();
    const auto bytes = read_file_bytes(path);
    if (!bytes || !m_pImpl->parse(*bytes)) {
        return false;
    }
    for (std::size_t i = 0; i < m_pImpl->streams.size(); ++i) {
        if (m_pImpl->readable(i)) {
            m_pImpl->choose(i);
            return true;
        }
    }
    return false;
}

//=============================================================================================================

mne::Info XDFReader::info() const
{
    Info info;
    const Impl& d = *m_pImpl;
    if (d.selected >= d.streams.size()) {
        return info;
    }
    const Stream& s = d.streams[d.selected];
    info.sfreq = static_cast<float>(s.info.nominalSrate);
    const XMLElement* desc = s.header.child("desc");
    const XMLElement* channels = desc ? desc->child("channels") : nullptr;
    std::vector<const XMLElement*> described;
    if (channels) {
        for (const XMLElement& ch : channels->children) {
            if (ch.local_name() == "channel") {
                described.push_back(&ch);
            }
        }
    }
    for (std::size_t c = 0; c < s.info.channelCount; ++c) {
        std::string name = c < described.size() ? child_text(*described[c], "label") : std::string();
        if (name.empty()) {
            name = "Ch" + std::to_string(c + 1);
        }
        const std::string type = c < described.size() ? child_text(*described[c], "type") : s.info.type;
        ChannelInfo ch = make_channel(name, channel_type(type), static_cast<int>(c));
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    if (d.start) {
        info.set_meas_date(*d.start);
    }
    info.device_info.model = s.info.name;
    return info;
}

//=============================================================================================================

Eigen::MatrixXd XDFReader::read_raw_segment_double(long first, long last) const
{
    const Impl& d = *m_pImpl;
    if (d.selected >= d.streams.size() || first < 0 || last > sample_count() || first > last) {
        return {};
    }
    const Stream& s = d.streams[d.selected];
    const auto channels = static_cast<Eigen::Index>(s.info.channelCount);
    Eigen::MatrixXd data(channels, last - first);
    for (long t = first; t < last; ++t) {
        for (Eigen::Index c = 0; c < channels; ++c) {
            data(c, t - first) = s.values[static_cast<std::size_t>(t) * s.info.channelCount + static_cast<std::size_t>(c)] * d.factors[static_cast<std::size_t>(c)];
        }
    }
    return data;
}

//=============================================================================================================

Eigen::MatrixXf XDFReader::read_raw_segment(long first, long last) const
{
    return read_raw_segment_double(first, last).cast<float>();
}

//=============================================================================================================

long XDFReader::sample_count() const
{
    const Impl& d = *m_pImpl;
    return d.selected < d.streams.size() ? static_cast<long>(d.streams[d.selected].stamps.size()) : 0;
}

//=============================================================================================================

float XDFReader::sfreq() const
{
    const Impl& d = *m_pImpl;
    return d.selected < d.streams.size() ? static_cast<float>(d.streams[d.selected].info.nominalSrate) : 0.0f;
}

//=============================================================================================================

int XDFReader::channel_count() const
{
    const Impl& d = *m_pImpl;
    return d.selected < d.streams.size() ? static_cast<int>(d.streams[d.selected].info.channelCount) : 0;
}

//=============================================================================================================

std::string_view XDFReader::format_name() const
{
    return "XDF";
}

//=============================================================================================================

bool XDFReader::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".xdf");
}

//=============================================================================================================

const std::vector<XDFStreamInfo>& XDFReader::streams() const
{
    return m_pImpl->infos;
}

//=============================================================================================================

bool XDFReader::select_stream(std::size_t index)
{
    if (!m_pImpl->readable(index)) {
        return false;
    }
    m_pImpl->choose(index);
    return true;
}

//=============================================================================================================

bool XDFReader::select_stream(std::string_view nameOrType)
{
    for (const bool byName : {true, false}) {
        for (std::size_t i = 0; i < m_pImpl->streams.size(); ++i) {
            const XDFStreamInfo& s = m_pImpl->streams[i].info;
            if ((byName ? s.name : s.type) == nameOrType && m_pImpl->readable(i)) {
                m_pImpl->choose(i);
                return true;
            }
        }
    }
    return false;
}

//=============================================================================================================

std::size_t XDFReader::selected() const
{
    return m_pImpl->selected;
}

//=============================================================================================================

std::vector<double> XDFReader::time_stamps(std::size_t index) const
{
    return index < m_pImpl->streams.size() ? m_pImpl->corrected(m_pImpl->streams[index]) : std::vector<double>();
}

//=============================================================================================================

std::vector<std::string> XDFReader::strings(std::size_t index) const
{
    return index < m_pImpl->streams.size() ? m_pImpl->streams[index].strings : std::vector<std::string>();
}

//=============================================================================================================

Annotations XDFReader::annotations() const
{
    Annotations annotations;
    const Impl& d = *m_pImpl;
    if (d.selected >= d.streams.size() || d.streams[d.selected].stamps.empty()) {
        return annotations;
    }
    const double first = d.corrected(d.streams[d.selected]).front();
    for (const Stream& s : d.streams) {
        if (s.info.channelFormat != "string" || s.info.channelCount == 0) {
            continue;
        }
        // The channels "description" and "duration" of XDFWriter's annotations, else the strings joined.
        const XMLElement* desc = s.header.child("desc");
        const XMLElement* channels = desc ? desc->child("channels") : nullptr;
        bool withDuration = false;
        if (channels && s.info.channelCount == 2) {
            std::vector<std::string> labels;
            for (const XMLElement& ch : channels->children) {
                labels.push_back(child_text(ch, "label"));
            }
            withDuration = labels.size() == 2 && labels[0] == "description" && labels[1] == "duration";
        }
        const std::vector<double> stamps = d.corrected(s);
        for (std::size_t i = 0; i < stamps.size(); ++i) {
            const auto row = s.strings.begin() + static_cast<std::ptrdiff_t>(i * s.info.channelCount);
            std::string description = *row;
            double duration = 0.0;
            if (withDuration) {
                duration = xml_number(*(row + 1));
            } else {
                for (std::size_t c = 1; c < s.info.channelCount; ++c) {
                    description += "," + *(row + static_cast<std::ptrdiff_t>(c));
                }
            }
            annotations.append(stamps[i] - first, duration, std::move(description));
        }
    }
    return annotations;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Raw> mne::read_raw_xdf(const std::filesystem::path& path, std::string_view stream)
{
    auto reader = std::make_unique<XDFReader>();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return fail(ErrorCode::Io, "cannot open {}", utf8_from_path(path));
    }
    if (!reader->open(path)) {
        return fail(ErrorCode::Format, "cannot read {} as XDF", utf8_from_path(path));
    }
    if (!stream.empty() && !reader->select_stream(stream)) {
        return fail(ErrorCode::NotFound, "{} has no stream {} with a nominal rate and numbers", utf8_from_path(path), stream);
    }
    Annotations annotations = reader->annotations();
    Raw raw = reader->to_raw();
    raw.info.filename = utf8_from_path(path);
    raw.annotations = std::move(annotations);
    raw.source = std::make_unique<RawReaderSource>(std::move(reader));
    return raw;
}
