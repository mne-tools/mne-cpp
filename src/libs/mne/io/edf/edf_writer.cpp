//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     edf_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EDFWriter: EDF+ and BDF+ headers, data records and TALs, as edfio 0.4 writes them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "edf_writer.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/io/direct_file_p.h>
#include <mne/io/raw_writer_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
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

constexpr std::size_t kAnnotationSamples = 64; // samples of the annotation signal per data record
constexpr int kMaxRecordSeconds = 100;
constexpr std::size_t kHeaderRecordsOffset = 236;

/** @p value as Python's repr() prints a float: shortest digits, positional for exponents in [-4, 16). */
std::string python_repr(double value)
{
    if (value == 0.0) {
        return std::signbit(value) ? "-0.0" : "0.0";
    }
    const int exponent = static_cast<int>(std::floor(std::log10(std::abs(value))));
    if (exponent >= -4 && exponent < 16) {
        std::string text = format_positional(value);
        if (text.find('.') == std::string::npos) {
            text += ".0";
        }
        return text;
    }
    std::string text = std::format("{:e}", value); // replaced by the shortest digits below
    char buffer[64];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::scientific);
    if (ec == std::errc()) {
        text.assign(buffer, end);
    }
    // 1e-05 as Python writes it: the exponent with a sign and at least two digits
    const std::size_t e = text.find('e');
    std::string mantissa = text.substr(0, e);
    const int exp = std::atoi(text.c_str() + e + 1);
    return std::format("{}e{}{:02}", mantissa, exp < 0 ? '-' : '+', std::abs(exp));
}

/** edfio's encode_float(): an integral value without a fraction, else Python's repr(). */
std::string encode_float(double value)
{
    if (std::trunc(value) == value && std::abs(value) < 1e15) {
        return std::format("{}", static_cast<long long>(value));
    }
    return python_repr(value);
}

/** edfio's _round_float_to_8_characters(): @p value rounded down (or up) to the digits 8 characters hold. */
double round_to_8_characters(double value, bool up)
{
    if (std::trunc(value) == value) {
        return value;
    }
    const std::string text = python_repr(value);
    const std::size_t point = text.find('.');
    const auto integerLength = static_cast<int>(point == std::string::npos ? std::string::npos : point);
    if (point == std::string::npos || text.find('e') != std::string::npos) {
        // Scientific notation: fewer digits until it fits, rounded outwards.
        for (int digits = 6; digits > 0; --digits) {
            const double scale = std::pow(10.0, std::floor(std::log10(std::abs(value))) - (digits - 1));
            const double rounded = (up ? std::ceil(value / scale) : std::floor(value / scale)) * scale;
            if (encode_float(rounded).size() <= 8) {
                return rounded;
            }
        }
        return up ? std::ceil(value) : std::floor(value);
    }
    if (integerLength == 8) {
        return up ? std::ceil(value) : std::floor(value);
    }
    const double factor = std::pow(10.0, 8 - 1 - integerLength);
    return (up ? std::ceil(value * factor) : std::floor(value * factor)) / factor;
}

/** A header field: @p value padded with spaces to @p width. */
std::string field(std::string value, std::size_t width)
{
    value.resize(width, ' ');
    return value;
}

/** A float of Info (single precision) as Python prints it: its shortest digits, with ".0" if integral. */
std::string python_float(float value)
{
    std::string text = std::format("{}", value);
    if (text.find_first_of(".en") == std::string::npos) {
        text += ".0";
    }
    return text;
}

/** One TAL: onset (with its sign), the duration if any, the text. */
std::string tal(double onset, double duration, std::string_view text)
{
    std::string out = (onset < 0.0 ? "" : "+") + format_positional(onset);
    if (duration > 0.0) {
        out += '\x15' + format_positional(duration);
    }
    out += '\x14';
    out += text;
    out += "\x14";
    out += '\0';
    return out;
}

struct Signal
{
    std::string label;
    std::string dimension;
    double scale = 1.0; // SI units to the stored physical unit
    double physicalMin = 0.0;
    double physicalMax = 0.0;
    double gain = 1.0;
    double offset = 0.0;
};

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct EDFWriter::Impl
{
    Variant variant = Variant::EDF;
    RawWriterOptions options;
    std::filesystem::path path;
    std::vector<double> cals;
    std::vector<Signal> signals;
    std::size_t channels = 0;
    double sfreq = 0.0;
    int recordSeconds = 1;
    std::size_t samplesPerRecord = 0;
    std::size_t bytesPerSample = 2;
    std::int32_t digitalMax = 32767;
    std::size_t recordBytes = 0;
    double subsecond = 0.0; // the start time's fraction of a second, which the header cannot hold
    bool begun = false;
    bool finished = false;

    DirectFile file;
    std::uint64_t dataOffset = 0;
    std::uint64_t records = 0;
    std::vector<std::int32_t> digital; // channels x samplesPerRecord, planar
    std::size_t filled = 0;
    std::vector<std::byte> record;
    std::deque<std::string> pending; // TALs not written yet
    std::vector<std::uint16_t> tals; // bytes of the annotation slot used per record
    RawWriterStatus status;

    std::size_t slotBytes() const
    {
        return kAnnotationSamples * bytesPerSample;
    }

    void put_sample(std::byte* out, std::int32_t value) const
    {
        const auto bits = static_cast<std::uint32_t>(value);
        out[0] = static_cast<std::byte>(bits & 0xFFU);
        out[1] = static_cast<std::byte>((bits >> 8U) & 0xFFU);
        if (bytesPerSample == 3) {
            out[2] = static_cast<std::byte>((bits >> 16U) & 0xFFU);
        }
    }

    /** Fills the annotation slot of a record from @p used on with pending TALs that fit; returns the bytes used. */
    std::size_t fill_slot(std::byte* slot, std::size_t used)
    {
        while (!pending.empty() && used + pending.front().size() <= slotBytes()) {
            std::memcpy(slot + used, pending.front().data(), pending.front().size());
            used += pending.front().size();
            pending.pop_front();
        }
        return used;
    }

    Expected<void> write_record()
    {
        std::byte* out = record.data();
        for (std::size_t c = 0; c < channels; ++c) {
            for (std::size_t s = 0; s < samplesPerRecord; ++s) {
                put_sample(out, digital[c * samplesPerRecord + s]);
                out += bytesPerSample;
            }
        }
        std::memset(out, 0, slotBytes());
        const std::string keeping = tal(static_cast<double>(records) * recordSeconds + subsecond, 0.0, "");
        std::memcpy(out, keeping.data(), keeping.size());
        const std::size_t used = fill_slot(out, keeping.size());
        if (auto e = file.writeAt(dataOffset, record.data(), recordBytes); !e) {
            return e;
        }
        dataOffset += recordBytes;
        status.bytes += recordBytes;
        tals.push_back(static_cast<std::uint16_t>(used));
        ++records;
        filled = 0;
        return options.durable ? file.barrier() : Expected<void>();
    }

    /** Writes the TALs left at the end into the free space of the records written before. */
    Expected<void> place_pending()
    {
        std::vector<std::byte> slot(slotBytes());
        for (std::uint64_t r = 0; r < records && !pending.empty(); ++r) {
            const std::size_t used = tals[r];
            const std::size_t now = fill_slot(slot.data(), used);
            if (now == used) {
                continue;
            }
            const std::uint64_t at = dataOffset - (records - r) * recordBytes + (recordBytes - slotBytes()) + used;
            if (auto e = file.writeAt(at, slot.data() + used, now - used); !e) {
                return e;
            }
            tals[r] = static_cast<std::uint16_t>(now);
        }
        if (!pending.empty()) {
            return fail(ErrorCode::InvalidArgument, "{} annotations do not fit into the annotation signal of {}", pending.size(), utf8_from_path(path));
        }
        return {};
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EDFWriter::EDFWriter(Variant variant)
: m_pImpl(std::make_unique<Impl>())
{
    m_pImpl->variant = variant;
    m_pImpl->bytesPerSample = variant == Variant::BDF ? 3U : 2U;
    m_pImpl->digitalMax = variant == Variant::BDF ? 8388607 : 32767;
}

//=============================================================================================================

EDFWriter::~EDFWriter()
{
    static_cast<void>(finish());
}

//=============================================================================================================

Expected<void> EDFWriter::begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options)
{
    Impl& d = *m_pImpl;
    const std::string_view name = format_name();
    if (d.begun) {
        return fail(ErrorCode::InvalidArgument, "the writer has begun already");
    }
    if (!(info.sfreq > 0.0f)) {
        return fail(ErrorCode::Unsupported, "{} data need a sampling rate", name);
    }
    d.options = options;
    d.path = path;
    d.channels = info.chs.size();
    d.sfreq = static_cast<double>(info.sfreq);
    d.cals = stored_calibrations(info);
    // The shortest record of whole seconds with whole samples.
    d.samplesPerRecord = 0;
    for (int seconds = 1; seconds <= kMaxRecordSeconds; ++seconds) {
        const double samples = d.sfreq * seconds;
        if (std::abs(samples - std::round(samples)) < 1e-6 * samples) {
            d.recordSeconds = seconds;
            d.samplesPerRecord = static_cast<std::size_t>(std::llround(samples));
            break;
        }
    }
    if (d.samplesPerRecord == 0) {
        return fail(ErrorCode::Unsupported, "{} data records hold whole samples; {} Hz has none in up to {} s", name, d.sfreq, kMaxRecordSeconds);
    }
    if (!options.physicalRange.empty() && options.physicalRange.size() != d.channels) {
        return fail(ErrorCode::InvalidArgument, "{} physical ranges for {} channels", options.physicalRange.size(), d.channels);
    }

    // Signals: voltages in uV, other channels in SI units, as mne.export.export_raw writes them.
    const double dmax = d.digitalMax;
    d.signals.resize(d.channels);
    for (std::size_t c = 0; c < d.channels; ++c) {
        const ChannelInfo& ch = info.chs[c];
        Signal& s = d.signals[c];
        s.label = ch.ch_name;
        if (s.label.size() > 16 || !std::all_of(s.label.begin(), s.label.end(), [](char x) { return x >= 32 && x < 127; })) {
            return fail(ErrorCode::Unsupported, "the channel name \"{}\" is not up to 16 printable ASCII characters, as {} labels are", ch.ch_name, name);
        }
        const bool voltage = ch.unit == FIFF_UNIT_V && ch.kind != FIFFV_STIM_CH;
        s.scale = voltage ? 1e6 : 1.0;
        s.dimension = voltage ? "uV" : "";
        double low = std::numeric_limits<double>::quiet_NaN();
        double high = low;
        if (!options.physicalRange.empty()) {
            low = options.physicalRange[c].first;
            high = options.physicalRange[c].second;
        }
        if (!std::isfinite(low) || !std::isfinite(high) || low > high) {
            // 0.1 uV steps for voltages, steps of 1 in the unit otherwise
            const double step = voltage ? 1e-7 : 1.0;
            low = -dmax * step;
            high = dmax * step;
        }
        s.physicalMin = round_to_8_characters(low * s.scale, false);
        s.physicalMax = round_to_8_characters(high * s.scale, true);
        if (s.physicalMin == s.physicalMax) {
            s.physicalMax += 1.0; // physical min and max must differ (flat channels)
        }
        // edfio's _calculate_gain_and_offset() on the values the header gives
        const double pmin = std::stod(encode_float(s.physicalMin));
        const double pmax = std::stod(encode_float(s.physicalMax));
        s.gain = (pmax - pmin) / (2.0 * dmax);
        s.offset = pmax / s.gain - dmax;
    }

    // The header: -1 data records until finish().
    const auto start = file_start(info, options.firstSample);
    std::string recording = "Startdate X X X X";
    std::string date = "01.01.85";
    std::string time = "00.00.00";
    if (start) {
        const auto seconds = std::chrono::floor<std::chrono::seconds>(*start);
        d.subsecond = static_cast<double>((*start - seconds).count()) * 1e-6;
        const auto day = std::chrono::floor<std::chrono::days>(seconds);
        const std::chrono::year_month_day ymd{day};
        const std::chrono::hh_mm_ss hms{seconds - day};
        static constexpr const char* kMonths[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
        std::string equipment = info.device_info.type.empty() ? std::string("X") : info.device_info.type;
        std::ranges::replace(equipment, ' ', '_');
        recording = std::format("Startdate {:02}-{}-{} X X {}", static_cast<unsigned>(ymd.day()), kMonths[static_cast<unsigned>(ymd.month()) - 1],
                                static_cast<int>(ymd.year()), equipment);
        date = std::format("{:02}.{:02}.{:02}", static_cast<unsigned>(ymd.day()), static_cast<unsigned>(ymd.month()), static_cast<int>(ymd.year()) % 100);
        time = std::format("{:02}.{:02}.{:02}", hms.hours().count(), hms.minutes().count(), hms.seconds().count());
    }
    const std::size_t ns = d.channels + 1;
    std::string header;
    header += d.variant == Variant::BDF ? std::string("\xFF"
                                                      "BIOSEMI")
                                        : field("0", 8);
    header += field("X X X X", 80);
    header += field(recording.substr(0, 80), 80);
    header += date + time;
    header += field(std::to_string(256 * (ns + 1)), 8);
    header += field(d.variant == Variant::BDF ? "BDF+C" : "EDF+C", 44);
    header += field("-1", 8);
    header += field(std::to_string(d.recordSeconds), 8);
    header += field(std::to_string(ns), 4);
    const std::string annotationLabel = d.variant == Variant::BDF ? "BDF Annotations " : "EDF Annotations ";
    std::string prefilter = std::format("HP:{}Hz LP:{}Hz", python_float(info.highpass), python_float(info.lowpass));
    if (info.linefreq > 0.0f) {
        prefilter += std::format(" N:{}Hz", python_float(info.linefreq));
    }
    const std::string annotationRange = encode_float(-(dmax + 1.0));
    for (const Signal& s : d.signals) {
        header += field(s.label, 16);
    }
    header += field(annotationLabel, 16);
    header += std::string(80 * ns, ' '); // transducer types
    for (const Signal& s : d.signals) {
        header += field(s.dimension, 8);
    }
    header += field("", 8);
    for (const Signal& s : d.signals) {
        header += field(encode_float(s.physicalMin), 8);
    }
    header += field(annotationRange, 8);
    for (const Signal& s : d.signals) {
        header += field(encode_float(s.physicalMax), 8);
    }
    header += field(encode_float(dmax), 8);
    for (std::size_t c = 0; c < d.channels; ++c) {
        header += field(std::to_string(-d.digitalMax), 8);
    }
    header += field(annotationRange, 8);
    for (std::size_t c = 0; c < ns; ++c) {
        header += field(std::to_string(d.digitalMax), 8);
    }
    for (std::size_t c = 0; c < d.channels; ++c) {
        header += field(prefilter, 80);
    }
    header += field("", 80);
    for (std::size_t c = 0; c < d.channels; ++c) {
        header += field(std::to_string(d.samplesPerRecord), 8);
    }
    header += field(std::to_string(kAnnotationSamples), 8);
    header += std::string(32 * ns, ' ');

    d.recordBytes = (d.channels * d.samplesPerRecord + kAnnotationSamples) * d.bytesPerSample;
    d.record.resize(d.recordBytes);
    d.digital.assign(d.channels * d.samplesPerRecord, 0);
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    d.begun = true;
    d.finished = true; // until the file is open
    if (auto e = d.file.open(utf8_from_path(path), false); !e) {
        return e;
    }
    if (auto e = d.file.writeAt(0, reinterpret_cast<const std::byte*>(header.data()), header.size()); !e) {
        return e;
    }
    d.dataOffset = header.size();
    d.status.bytes = header.size();
    d.status.files = 1;
    d.finished = false;
    return {};
}

//=============================================================================================================

Expected<void> EDFWriter::append(std::size_t stream, const RawBlockView& block)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (stream != 0 || static_cast<std::size_t>(block.channels()) != d.channels) {
        return fail(ErrorCode::InvalidArgument, "a block of {} channels for {} channels of stream 0", block.channels(), d.channels);
    }
    const double dmax = d.digitalMax;
    Expected<void> written;
    for_each_physical(block, d.cals, [&](Eigen::Index /*s*/, Eigen::Index c, double value) {
        if (!written) {
            return;
        }
        const Signal& signal = d.signals[static_cast<std::size_t>(c)];
        double digital = std::nearbyint(value * signal.scale / signal.gain - signal.offset);
        digital = std::isnan(digital) ? 0.0 : std::clamp(digital, -dmax, dmax);
        d.digital[static_cast<std::size_t>(c) * d.samplesPerRecord + d.filled] = static_cast<std::int32_t>(digital);
        if (static_cast<std::size_t>(c) + 1 == d.channels && ++d.filled == d.samplesPerRecord) {
            written = d.write_record();
        }
    });
    if (!written) {
        d.file.close();
        d.finished = true;
        return written;
    }
    d.status.samples += static_cast<std::uint64_t>(block.samples());
    return {};
}

//=============================================================================================================

Expected<void> EDFWriter::annotate(std::span<const Annotation> annotations)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    for (const Annotation& a : annotations) {
        // Onsets from the start in the header: from the first sample, plus the start time's fraction of a second.
        const double onset = a.onset - static_cast<double>(d.options.firstSample) / d.sfreq + d.subsecond;
        std::string text = tal(onset, a.duration, a.description);
        if (text.size() + tal(0.0, 0.0, "").size() + 16 > d.slotBytes()) {
            return fail(ErrorCode::InvalidArgument, "the annotation \"{}\" is too long for the annotation signal", a.description);
        }
        d.pending.push_back(std::move(text));
    }
    return {};
}

//=============================================================================================================

Expected<void> EDFWriter::finish()
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return {};
    }
    d.finished = true;
    if (d.filled > 0) {
        // Whole records only: the last values repeated, the padding annotated as MNE-Python does.
        const std::size_t pad = d.samplesPerRecord - d.filled;
        const double onset = static_cast<double>(d.records * d.samplesPerRecord + d.filled) / d.sfreq + d.subsecond;
        d.pending.push_back(tal(onset, static_cast<double>(pad) / d.sfreq, "BAD_ACQ_SKIP"));
        for (std::size_t c = 0; c < d.channels; ++c) {
            std::int32_t* row = d.digital.data() + c * d.samplesPerRecord;
            std::fill(row + d.filled, row + d.samplesPerRecord, row[d.filled - 1]);
        }
        d.filled = d.samplesPerRecord;
        if (auto e = d.write_record(); !e) {
            d.file.close();
            return e;
        }
    }
    auto placed = d.place_pending();
    const std::string count = field(std::to_string(d.records), 8);
    if (auto e = d.file.writeAt(kHeaderRecordsOffset, reinterpret_cast<const std::byte*>(count.data()), count.size()); !e) {
        d.file.close();
        return e;
    }
    auto e = d.file.barrier();
    d.file.close();
    return !placed ? placed : e;
}

//=============================================================================================================

RawWriterCapabilities EDFWriter::capabilities() const
{
    RawWriterCapabilities c;
    c.crashSafe = true;
    c.physicalRange = true;
    c.resolution = m_pImpl->variant == Variant::BDF
        ? "24-bit integers over each channel's physical range (8388607 steps each way), rounded to nearest: an error of at most half a step, saturated outside the range"
        : "16-bit integers over each channel's physical range (32767 steps each way), rounded to nearest: an error of at most half a step, saturated outside the range";
    return c;
}

//=============================================================================================================

RawWriterStatus EDFWriter::status() const
{
    return m_pImpl->status;
}

//=============================================================================================================

std::vector<std::filesystem::path> EDFWriter::files() const
{
    return m_pImpl->begun ? std::vector<std::filesystem::path>{m_pImpl->path} : std::vector<std::filesystem::path>{};
}

//=============================================================================================================

std::string_view EDFWriter::format_name() const
{
    return m_pImpl->variant == Variant::BDF ? "BDF" : "EDF";
}

//=============================================================================================================

bool EDFWriter::supports_extension(std::string_view extension) const
{
    return iequals(extension, m_pImpl->variant == Variant::BDF ? ".bdf" : ".edf");
}
