//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     edf_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>
 * @since    2.1.0
 * @date     March 2019
 * @brief    Implementation of @ref mne::EDFReader — European Data Format (EDF / EDF+) parser behind @ref mne::RawReader.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "edf_reader.h"
#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

#include <mne/core/constants.h>
#include <mne/io/annotations_crop_p.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

/** Splits "a.b.c" (dots or dashes) into three fields; empty when the text has another shape. */
std::optional<std::array<std::string, 3>> splitTriple(std::string_view text, char separator)
{
    std::array<std::string, 3> fields;
    std::size_t start = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        const std::size_t end = k < 2 ? text.find(separator, start) : text.size();
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        fields[k] = std::string(mne::trimmed(text.substr(start, end - start)));
        start = end + 1;
    }
    return fields;
}

/** A calendar date from day, month and year, or empty when it does not exist. */
std::optional<std::chrono::sys_days> civilDate(std::optional<int> day, std::optional<int> month, std::optional<int> year)
{
    if (!day || !month || !year) {
        return std::nullopt;
    }
    const std::chrono::year_month_day date{std::chrono::year{*year}, std::chrono::month(static_cast<unsigned>(*month)),
                                           std::chrono::day(static_cast<unsigned>(*day))};
    return date.ok() ? std::optional(std::chrono::sys_days{date}) : std::nullopt;
}

} // namespace

//=============================================================================================================

std::optional<std::chrono::sys_time<std::chrono::microseconds>> EDFReader::parse_start_date(std::string_view recordingId,
                                                                                            std::string_view startDate,
                                                                                            std::string_view startTime)
{
    using namespace std::chrono;
    // EDF+ "Startdate dd-MMM-yyyy ..." carries all four digits of the year and wins over the header date
    std::optional<sys_days> date;
    const std::vector<std::string> recording = mne::split(mne::trimmed(recordingId), ' ');
    if (recording.size() == 5) {
        if (const auto fields = splitTriple(recording[1], '-')) {
            static constexpr std::array<std::string_view, 12> months{"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                                                     "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
            const auto month = std::ranges::find_if(months, [&](std::string_view name) { return mne::iequals(name, (*fields)[1]); });
            if (month != months.end()) {
                date = civilDate(mne::to_int((*fields)[0]), static_cast<int>(month - months.begin()) + 1, mne::to_int((*fields)[2]));
            }
        }
    }
    // Otherwise the two-digit header year: 85-99 is 1985-1999, 00-84 is 2000-2084
    if (!date) {
        if (const auto fields = splitTriple(startDate, '.')) {
            std::optional<int> year = mne::to_int((*fields)[2]);
            if (year) {
                *year += *year < 85 ? 2000 : 1900;
            }
            date = civilDate(mne::to_int((*fields)[0]), mne::to_int((*fields)[1]), year);
        }
    }
    if (!date) {
        return std::nullopt;
    }
    sys_time<microseconds> time = *date;
    if (const auto fields = splitTriple(startTime, '.')) {
        const auto hour = mne::to_int((*fields)[0]);
        const auto minute = mne::to_int((*fields)[1]);
        const auto second = mne::to_int((*fields)[2]);
        if (hour && minute && second) {
            time += hours(*hour) + minutes(*minute) + seconds(*second);
        }
    }
    return time;
}

//=============================================================================================================
// EDFChannelInfo
//=============================================================================================================

namespace
{

// mne read_raw_edf stim_channel="auto"
bool isAutoStimLabel(std::string_view label)
{
    return mne::iequals(label, "status") || mne::iequals(label, "trigger");
}

// EDF header fields are space-padded Latin-1
std::string headerText(std::string_view field)
{
    return mne::latin1_to_utf8(mne::trimmed(field));
}

// mne.io.edf.edf._find_tal_idx: the time-stamped annotation lists of EDF+ and BDF+
bool isAnnotationLabel(std::string_view label)
{
    return label == "EDF Annotations" || label == "BDF Annotations";
}

/** @return The largest prime factor of @p n. */
Index largestPrimeFactor(Index n)
{
    Index largest = 1;
    for (Index f = 2; f * f <= n; ++f) {
        while (n % f == 0) {
            largest = f;
            n /= f;
        }
    }
    return std::max(largest, n);
}

/**
 * @return The discrete Fourier transform sum_n x_n exp(sign 2 pi i n k / N) of any length, without scaling: Eigen's
 *         FFT for lengths of small prime factors, Bluestein's chirp-z algorithm with power-of-two FFTs otherwise.
 */
VectorXcd dft(const VectorXcd& x, int sign)
{
    const Index n = x.size();
    if (n <= 1) {
        return x; // kissfft takes no transform of length 1
    }
    FFT<double> fft;
    fft.SetFlag(FFT<double>::Unscaled);
    VectorXcd y;
    if (largestPrimeFactor(n) <= 7) {
        if (sign < 0) {
            fft.fwd(y, x);
        } else {
            fft.inv(y, x);
        }
        return y;
    }
    Index m = 1;
    while (m < 2 * n - 1) {
        m <<= 1;
    }
    // c_k = exp(sign i pi k^2 / N), k^2 taken modulo 2 N to keep the phase exact
    VectorXcd chirp(n);
    for (Index k = 0; k < n; ++k) {
        const auto k2 = static_cast<long long>(k) * static_cast<long long>(k) % (2LL * static_cast<long long>(n));
        const double phase = sign * std::numbers::pi * static_cast<double>(k2) / static_cast<double>(n);
        chirp(k) = std::complex<double>(std::cos(phase), std::sin(phase));
    }
    VectorXcd a = VectorXcd::Zero(m);
    VectorXcd b = VectorXcd::Zero(m);
    a.head(n) = x.cwiseProduct(chirp);
    b(0) = std::conj(chirp(0));
    for (Index k = 1; k < n; ++k) {
        b(k) = std::conj(chirp(k));
        b(m - k) = std::conj(chirp(k));
    }
    VectorXcd fa;
    VectorXcd fb;
    fft.fwd(fa, a);
    fft.fwd(fb, b);
    VectorXcd product = fa.cwiseProduct(fb);
    VectorXcd convolved;
    fft.inv(convolved, product);
    y = convolved.head(n).cwiseProduct(chirp) / static_cast<double>(m);
    return y;
}

/**
 * @return @p x upsampled to @p length samples as mne.filter.resample(x, length, x.size(), npad=0) does: the real
 *         spectrum with its Nyquist bin halved, scaled by the ratio of the lengths and transformed back at the new
 *         length (mne.cuda._fft_resample with the boxcar window).
 */
VectorXd upsample(const VectorXd& x, Index length)
{
    const Index n = x.size();
    if (n == 0 || length == n) {
        return x;
    }
    VectorXcd spectrum = dft(x.cast<std::complex<double>>(), -1);
    if (n % 2 == 0) {
        spectrum(n / 2) *= 0.5;
    }
    const double ratio = static_cast<double>(length) / static_cast<double>(n);
    // irfft of the bins 0 ... n / 2 at the new length: Hermitian, the zero (and an even length's Nyquist) bin real
    VectorXcd full = VectorXcd::Zero(length);
    const Index half = length / 2 + 1;
    for (Index k = 0; k < std::min(half, n / 2 + 1); ++k) {
        full(k) = spectrum(k) * ratio;
    }
    full(0) = full(0).real();
    if (length % 2 == 0) {
        full(length / 2) = full(length / 2).real();
    }
    for (Index k = 1; k < half; ++k) {
        if (length - k != k) {
            full(length - k) = std::conj(full(k));
        }
    }
    return dft(full, 1).real() / static_cast<double>(length);
}

/** @return The value of "HP:" or "LP:" in a prefiltering field, as mne.io.edf.edf._parse_prefilter_string; empty for none. */
std::string prefilterText(std::string_view text, std::string_view type)
{
    std::string value;
    const std::string key = std::string(type) + ":";
    for (std::size_t at = text.find(key); at != std::string_view::npos; at = text.find(key, at + 1)) {
        std::size_t p = at + key.size();
        while (p < text.size() && std::isspace(static_cast<unsigned char>(text[p])) != 0) {
            ++p;
        }
        const std::size_t first = p;
        while (p < text.size() && (std::isalnum(static_cast<unsigned char>(text[p])) != 0 || text[p] == ',' || text[p] == '.')) {
            ++p;
        }
        if (p > first) {
            std::string found(text.substr(first, p - first));
            for (std::size_t hz = found.find("Hz"); hz != std::string::npos; hz = found.find("Hz")) {
                found.erase(hz, 2);
            }
            std::ranges::replace(found, ',', '.');
            value = found;
        }
    }
    return value;
}

/** @return The samples per record of the recording: the most of a data (not stimulus) channel, else of any channel. */
long samplesPerRecordOf(const std::vector<EDFChannelInfo>& channels)
{
    long data = 0;
    long any = 0;
    for (const EDFChannelInfo& ch : channels) {
        any = std::max(any, ch.samplesPerRecord);
        data = isAutoStimLabel(ch.label) ? data : std::max(data, ch.samplesPerRecord);
    }
    return data > 0 ? data : any;
}

/** @return A prefilter value as mne.io.edf.edf._prefilter_float: "DC" 0, a decimal number, else none (NaN). */
std::optional<double> prefilterValue(const std::string& text)
{
    if (text == "DC") {
        return 0.0;
    }
    std::string digits = text;
    if (const std::size_t dot = digits.find('.'); dot != std::string::npos) {
        digits.erase(dot, 1);
    }
    if (digits.empty() || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    return mne::to_double(text);
}

} // namespace

//=============================================================================================================

ChannelInfo EDFChannelInfo::to_channel_info() const
{
    ChannelInfo info;

    info.scanNo = channelNumber;
    info.logNo = channelNumber;

    const std::string lower = mne::to_lower(label);
    const auto has = [&lower](std::string_view part) {
        return lower.find(part) != std::string::npos;
    };
    if (!isMeasurement) {
        info.kind = has("stim") ? FIFFV_STIM_CH : FIFFV_MISC_CH;
    } else if (isAutoStimLabel(label)) {
        info.kind = FIFFV_STIM_CH;
    } else if (has("ecog")) {
        info.kind = FIFFV_ECOG_CH;
    } else if (has("seeg")) {
        info.kind = FIFFV_SEEG_CH;
    } else if (has("eeg")) {
        info.kind = FIFFV_EEG_CH;
    } else if (has("meg")) {
        info.kind = FIFFV_MEG_CH;
    } else if (has("ecg")) {
        info.kind = FIFFV_ECG_CH;
    } else if (has("eog")) {
        info.kind = FIFFV_EOG_CH;
    } else if (has("emg")) {
        info.kind = FIFFV_EMG_CH;
    } else {
        info.kind = FIFFV_EEG_CH;
    }

    // Samples are converted to SI by to_si(), so voltages are stored in V
    info.unit = (info.kind != FIFFV_STIM_CH && physicalDimension.ends_with('V')) ? FIFF_UNIT_V : FIFF_UNIT_NONE;
    info.unit_mul = FIFF_UNITM_NONE;

    info.cal = 1.0f;
    info.range = 1.0f;
    info.ch_name = label;

    return info;
}

//=============================================================================================================

double EDFChannelInfo::to_si() const
{
    // mne read_raw_edf: µV (micro sign, Greek mu, Shift-JIS mu) and uV are 1e-6, mV 1e-3, anything else 1
    if (isAutoStimLabel(label)) {
        return 1.0;
    }
    const std::string_view d = physicalDimension;
    if (d == "\xC2\xB5V" || d == "\xCE\xBCV" || d == "\xC2\x83\xC3\x8AV" || d == "uV") {
        return 1.0e-6;
    }
    if (d == "mV") {
        return 1.0e-3;
    }
    return 1.0;
}

//=============================================================================================================
// EDFReader
//=============================================================================================================

EDFReader::EDFReader() = default;

EDFReader::~EDFReader() = default;

//=============================================================================================================

bool EDFReader::open(const std::filesystem::path& path)
{
    m_file = mne::FileByteStream::open(path, mne::FileByteStream::Mode::Read);
    if (!m_file) {
        mne::Log::warning("[EDFReader::open] Could not open file: {}", mne::utf8_from_path(path));
        return false;
    }

    // Like mne, the extension decides between EDF (16 bit) and BDF (24 bit)
    m_bytesPerSample = mne::iequals(mne::utf8_from_path(path.extension()), ".bdf") ? 3 : 2;
    if (!parse_header()) {
        mne::Log::warning("[EDFReader::open] Not an EDF/BDF header: {}", mne::utf8_from_path(path));
        m_file.reset();
        return false;
    }
    return true;
}

//=============================================================================================================

bool EDFReader::parse_header()
{
    // Fixed part: version 8, patient 80, recording 80, start date 8, start time 8, header bytes 8, reserved 44,
    // record count 8, record duration 8, signal count 4
    constexpr std::size_t fixedBytes = 256;
    constexpr std::size_t bytesPerSignal = 256;
    std::string header(fixedBytes, '\0');
    if (!m_file->seek(0) || m_file->read(header.data(), fixedBytes) != fixedBytes) {
        return false;
    }
    std::size_t cursor = 0;
    const auto field = [&header, &cursor](std::size_t width) {
        const std::string_view value = std::string_view(header).substr(cursor, width);
        cursor += width;
        return value;
    };

    field(8);  // version
    field(80); // patient
    const std::string_view recordingId = field(80);
    const std::string_view startDate = field(8);
    const std::string_view startTime = field(8);
    m_measDate = parse_start_date(recordingId, startDate, startTime);
    m_numBytesInHeader = mne::to_int(field(8)).value_or(0);
    field(44); // reserved
    const int declaredRecords = mne::to_int(field(8)).value_or(0);
    const double recordDuration = mne::to_double(field(8)).value_or(0.0);
    const int numChannels = mne::to_int(field(4)).value_or(0);
    if (numChannels <= 0 || static_cast<std::uint64_t>(numChannels) * bytesPerSignal + fixedBytes > m_file->size()) {
        return false;
    }

    // Per-signal fields, each stored for all signals in turn: label 16, transducer 80, dimension 8, physical min 8,
    // physical max 8, digital min 8, digital max 8, prefiltering 80, samples per record 8, reserved 32
    const auto count = static_cast<std::size_t>(numChannels);
    header.resize(count * bytesPerSignal);
    if (m_file->read(header.data(), header.size()) != header.size()) {
        return false;
    }
    cursor = 0;
    m_allChannels.assign(count, EDFChannelInfo{});
    m_measChannels.clear();
    const auto column = [&](std::size_t width, auto assign) {
        for (EDFChannelInfo& ch : m_allChannels) {
            assign(ch, field(width));
        }
    };
    column(16, [](EDFChannelInfo& ch, std::string_view v) { ch.label = headerText(v); });
    column(80, [](EDFChannelInfo& ch, std::string_view v) { ch.transducerType = headerText(v); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.physicalDimension = headerText(v); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.physicalMin = mne::to_double(v).value_or(0.0); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.physicalMax = mne::to_double(v).value_or(0.0); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.digitalMin = mne::to_int(v).value_or(0); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.digitalMax = mne::to_int(v).value_or(0); });
    column(80, [](EDFChannelInfo& ch, std::string_view v) { ch.prefiltering = headerText(v); });
    column(8, [](EDFChannelInfo& ch, std::string_view v) { ch.samplesPerRecord = mne::to_int(v).value_or(0); });

    if (m_numBytesInHeader != static_cast<long>(fixedBytes + count * bytesPerSignal)) {
        mne::Log::warning("[EDFReader::parse_header] Header byte count mismatch: read {} expected {}", fixedBytes + count * bytesPerSignal, m_numBytesInHeader);
        return false;
    }
    if (!(recordDuration > 0.0)) {
        return false;
    }

    // A recording in progress declares -1. As in MNE-Python, use only complete records on disk,
    // including every annotation signal in the record stride but not in the sampling frequency.
    m_numBytesPerDataRecord = 0;
    for (const EDFChannelInfo& ch : m_allChannels) {
        if (ch.samplesPerRecord <= 0 || ch.samplesPerRecord > (std::numeric_limits<long>::max() - m_numBytesPerDataRecord) / m_bytesPerSample) {
            return false;
        }
        m_numBytesPerDataRecord += ch.samplesPerRecord * m_bytesPerSample;
    }
    const auto completeRecords = (m_file->size() - static_cast<std::uint64_t>(m_numBytesInHeader)) / static_cast<std::uint64_t>(m_numBytesPerDataRecord);
    if (completeRecords == 0 || completeRecords > std::numeric_limits<int>::max()) {
        return false;
    }
    m_numDataRecords = static_cast<long>(completeRecords);
    if (declaredRecords != m_numDataRecords) {
        mne::Log::warning("[EDFReader::parse_header] Header declares {} records; using {} complete records from the file size", declaredRecords, m_numDataRecords);
    }
    for (std::size_t i = 0; i < count; ++i) {
        EDFChannelInfo& ch = m_allChannels[i];
        if (ch.samplesPerRecord > std::numeric_limits<long>::max() / m_numDataRecords) {
            return false;
        }
        ch.channelNumber = static_cast<int>(i);
        ch.sampleCount = ch.samplesPerRecord * m_numDataRecords;
        ch.frequency = static_cast<float>(ch.samplesPerRecord / recordDuration);
        ch.isMeasurement = !isAnnotationLabel(ch.label);
        if (ch.isMeasurement) {
            if (ch.digitalMin == ch.digitalMax || ch.physicalMin == ch.physicalMax) {
                mne::Log::warning("[EDFReader::parse_header] {} has a zero calibration range; using one for each zero span", ch.label);
            }
            m_measChannels.push_back(ch);
        }
    }
    return !m_measChannels.empty() && sample_count() <= std::numeric_limits<int>::max();
}

//=============================================================================================================

Info EDFReader::info() const
{
    Info info;
    info.nchan = static_cast<int>(m_measChannels.size());
    info.chs.reserve(m_measChannels.size());
    info.ch_names.reserve(m_measChannels.size());
    for (const EDFChannelInfo& ch : m_measChannels) {
        info.chs.push_back(ch.to_channel_info());
        info.ch_names.push_back(info.chs.back().ch_name);
    }
    info.sfreq = sfreq();
    if (m_measDate) {
        info.set_meas_date(*m_measDate);
    }
    // mne.io.edf.edf._set_prefilter over the data channels: one value, or the highest high-pass and the lowest
    // low-pass when they differ; none, NaN or 0 leave 0 Hz and Nyquist
    info.highpass = 0.0f;
    info.lowpass = info.sfreq / 2.0f;
    for (const bool high : {true, false}) {
        std::vector<std::string> texts;
        for (const EDFChannelInfo& ch : m_measChannels) {
            if (!isAutoStimLabel(ch.label)) {
                texts.push_back(prefilterText(ch.prefiltering, high ? "HP" : "LP"));
            }
        }
        if (texts.empty()) {
            continue;
        }
        std::optional<double> value;
        if (std::set<std::string>(texts.begin(), texts.end()).size() > 1) {
            for (const std::string& text : texts) {
                if (const std::optional<double> v = prefilterValue(text)) {
                    value = !value ? *v : (high ? std::max(*value, *v) : std::min(*value, *v));
                }
            }
        } else {
            value = prefilterValue(texts.front());
        }
        if (value && *value != 0.0) {
            (high ? info.highpass : info.lowpass) = static_cast<float>(*value);
        }
    }
    if (!(info.lowpass > 0.0f)) {
        info.lowpass = info.sfreq / 2.0f;
    }
    if (info.highpass > info.lowpass) {
        mne::Log::warning("[EDFReader] the high-pass {} Hz lies above the low-pass {} Hz; 0 Hz and Nyquist are kept", info.highpass, info.lowpass);
        info.highpass = 0.0f;
        info.lowpass = info.sfreq / 2.0f;
    }
    return info;
}

//=============================================================================================================

MatrixXf EDFReader::read_raw_segment(long first, long last) const
{
    return read_raw_segment_double(first, last).cast<float>();
}

//=============================================================================================================

MatrixXd EDFReader::read_raw_segment_double(long first, long last) const
{
    if (!m_file) {
        mne::Log::warning("[EDFReader::read_raw_segment] File not open");
        return MatrixXd();
    }

    const long total = sample_count();
    if (first < 0 || first >= total || last < 0 || last > total) {
        mne::Log::warning("[EDFReader::read_raw_segment] Index out of bounds: {} - {}", first, last);
        return MatrixXd();
    }
    const long numSamples = last - first;
    const long perRecord = samplesPerRecordOf(m_measChannels);
    if (numSamples <= 0 || perRecord <= 0) {
        return MatrixXd();
    }

    // Read the data records that hold the segment in one go
    const long firstRecord = first / perRecord;
    const long offsetInRecord = first % perRecord;
    const long numRecords = (offsetInRecord + numSamples + perRecord - 1) / perRecord;
    const auto recordBytes = static_cast<std::size_t>(m_numBytesPerDataRecord);
    std::vector<unsigned char> records(static_cast<std::size_t>(numRecords) * recordBytes);
    if (!m_file->seek(static_cast<std::uint64_t>(m_numBytesInHeader) + static_cast<std::uint64_t>(firstRecord) * recordBytes) ||
        m_file->read(records.data(), records.size()) != records.size()) {
        mne::Log::warning("[EDFReader::read_raw_segment] File ends before sample {}", last);
        return MatrixXd();
    }

    // Channels are interleaved per record; demultiplex and scale them. Signals sampled lower are resampled over the
    // records read, as mne.io.read_raw_edf(preload=True) does over the whole recording, stimulus signals are held.
    MatrixXd result(static_cast<Index>(m_measChannels.size()), numSamples);
    Index row = 0;
    long channelOffset = 0;
    for (const EDFChannelInfo& ch : m_allChannels) {
        if (ch.isMeasurement) {
            const double digRange = ch.digitalMax == ch.digitalMin ? 1.0 : static_cast<double>(ch.digitalMax - ch.digitalMin);
            const double physRange = ch.physicalMax == ch.physicalMin ? 1.0 : ch.physicalMax - ch.physicalMin;
            const double si = ch.to_si();
            const bool stim = isAutoStimLabel(ch.label);
            // Form the gain before multiplying, as in MNE-Python. Dividing each sample first can
            // move an integer trigger just below its code before the truncation to 17 bits.
            const bool rawStim = stim && m_bytesPerSample == 3;
            const double gain = rawStim ? 1.0 : physRange / digRange;
            const double offset = rawStim ? 0.0 : ch.physicalMin - ch.digitalMin * gain;
            const long own = ch.samplesPerRecord;
            VectorXd samples(numRecords * own);
            for (long r = 0; r < numRecords; ++r) {
                for (long j = 0; j < own; ++j) {
                    const unsigned char* bytes = records.data() + static_cast<std::size_t>(r) * recordBytes + static_cast<std::size_t>((channelOffset + j) * m_bytesPerSample);
                    // Little-endian signed integers: 16 bit (EDF) or 24 bit (BDF)
                    int raw = bytes[0] | (bytes[1] << 8);
                    if (m_bytesPerSample == 3) {
                        raw |= bytes[2] << 16;
                        raw = (raw & 0x800000) ? raw - 0x1000000 : raw;
                    } else {
                        raw = static_cast<std::int16_t>(raw);
                    }
                    double value = (raw * gain + offset) * si;
                    if (stim && own == perRecord) {
                        value = static_cast<int>(value) & 0x1FFFF;
                    }
                    samples(r * own + j) = value;
                }
            }
            VectorXd full;
            if (own == perRecord) {
                full = std::move(samples);
            } else if (stim) {
                // interp1d(kind="zero") within each record
                full.resize(numRecords * perRecord);
                for (long r = 0; r < numRecords; ++r) {
                    for (long j = 0; j < perRecord; ++j) {
                        full(r * perRecord + j) = samples(r * own + j * own / perRecord);
                    }
                }
            } else {
                full = upsample(samples, numRecords * perRecord);
            }
            result.row(row) = full.segment(offsetInRecord, numSamples).transpose();
            ++row;
        }
        channelOffset += ch.samplesPerRecord;
    }
    return result;
}

//=============================================================================================================

//=============================================================================================================

long EDFReader::sample_count() const
{
    return samplesPerRecordOf(m_measChannels) * m_numDataRecords;
}

//=============================================================================================================

float EDFReader::sfreq() const
{
    const long perRecord = samplesPerRecordOf(m_measChannels);
    const auto ch = std::ranges::find_if(m_measChannels, [perRecord](const EDFChannelInfo& c) { return c.samplesPerRecord == perRecord; });
    return ch != m_measChannels.end() ? ch->frequency : 0.0f;
}

//=============================================================================================================

int EDFReader::channel_count() const
{
    return static_cast<int>(m_measChannels.size());
}

//=============================================================================================================

std::string_view EDFReader::format_name() const
{
    return "EDF";
}

//=============================================================================================================

bool EDFReader::supports_extension(std::string_view extension) const
{
    return mne::iequals(extension, ".edf") || mne::iequals(extension, ".bdf");
}

//=============================================================================================================

const std::vector<EDFChannelInfo>& EDFReader::all_channel_infos() const
{
    return m_allChannels;
}

//=============================================================================================================

const std::vector<EDFChannelInfo>& EDFReader::measurement_channel_infos() const
{
    return m_measChannels;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/**
 * @return The annotations of the EDF+/BDF+ annotation signals of an opened file, as mne.io.read_raw_edf sets them:
 *         the time-stamped annotation lists from the start of the first data record, "description@@channel" as an
 *         annotation of that channel, sorted and cropped to the recording.
 */
Annotations annotationsOf(const std::filesystem::path& path, const EDFReader& reader)
{
    Annotations annotations;
    const std::vector<EDFChannelInfo>& all = reader.all_channel_infos();
    const int bytesPerSample = mne::iequals(mne::utf8_from_path(path.extension()), ".bdf") ? 3 : 2;
    const long numRecords = all.empty() || all.front().samplesPerRecord <= 0 ? 0 : all.front().sampleCount / all.front().samplesPerRecord;
    std::unique_ptr<mne::FileByteStream> file = mne::FileByteStream::open(path, mne::FileByteStream::Mode::Read);
    if (!file || numRecords <= 0 || std::ranges::none_of(all, [](const EDFChannelInfo& ch) { return isAnnotationLabel(ch.label); })) {
        return annotations;
    }
    // The bytes of the annotation signals, record after record (BDF: 3 bytes per sample)
    std::string tals;
    std::size_t recordBytes = 0;
    for (const EDFChannelInfo& ch : all) {
        recordBytes += static_cast<std::size_t>(ch.samplesPerRecord * bytesPerSample);
    }
    const std::uint64_t headerBytes = 256U * (all.size() + 1U);
    std::vector<unsigned char> record(recordBytes);
    for (long r = 0; r < numRecords; ++r) {
        file->seek(headerBytes + static_cast<std::uint64_t>(r) * recordBytes);
        if (file->read(record.data(), recordBytes) != recordBytes) {
            break;
        }
        long channelOffset = 0;
        for (const EDFChannelInfo& ch : all) {
            if (isAnnotationLabel(ch.label)) {
                const auto at = static_cast<std::size_t>(channelOffset * bytesPerSample);
                tals.append(reinterpret_cast<const char*>(record.data() + at), static_cast<std::size_t>(ch.samplesPerRecord * bytesPerSample));
            }
            channelOffset += ch.samplesPerRecord;
        }
    }
    if (tals.empty()) {
        return annotations;
    }

    // re.findall("([+-]\d+\.?\d*)(\x15(\d+\.?\d*))?(\x14.*?)\x14\x00") of mne.io.edf.edf._read_annotations_edf
    const auto digits = [&](std::size_t p) {
        while (p < tals.size() && tals[p] >= '0' && tals[p] <= '9') {
            ++p;
        }
        return p;
    };
    const auto number = [&](std::size_t p) -> std::size_t {
        std::size_t q = digits(p);
        if (q == p) {
            return std::string::npos;
        }
        if (q < tals.size() && tals[q] == '.') {
            q = digits(q + 1);
        }
        return q;
    };
    struct Entry
    {
        double onset;
        double duration;
        std::string description;
        std::vector<std::string> ch_names;
    };
    std::vector<Entry> entries;
    std::map<std::string, std::size_t> keys;
    double offset = 0.0;
    int k = 0;
    const std::vector<std::string> channels = reader.info().ch_names;
    for (std::size_t p = 0; p < tals.size();) {
        if (tals[p] != '+' && tals[p] != '-') {
            ++p;
            continue;
        }
        const std::size_t onsetEnd = number(p + 1);
        if (onsetEnd == std::string::npos) {
            ++p;
            continue;
        }
        std::size_t q = onsetEnd;
        std::string durationText;
        if (q < tals.size() && tals[q] == '\x15') {
            const std::size_t durationEnd = number(q + 1);
            if (durationEnd != std::string::npos) {
                durationText = tals.substr(q + 1, durationEnd - q - 1);
                q = durationEnd;
            }
        }
        if (q >= tals.size() || tals[q] != '\x14') {
            ++p;
            continue;
        }
        // The shortest text up to "\x14\x00" without a line break
        std::size_t close = q + 1;
        while (close + 1 < tals.size() && !(tals[close] == '\x14' && tals[close + 1] == '\0') && tals[close] != '\n') {
            ++close;
        }
        if (close + 1 >= tals.size() || tals[close] == '\n') {
            ++p;
            continue;
        }
        const double onset = mne::to_double(tals.substr(p, onsetEnd - p)).value_or(0.0) + offset;
        const double duration = durationText.empty() ? 0.0 : mne::to_double(durationText).value_or(0.0);
        const std::string_view middle = std::string_view(tals).substr(q + 1, close - q - 1);
        const mne::StringList descriptions = middle.empty() ? mne::StringList{std::string()} : mne::split(middle, '\x14');
        for (const std::string& description : descriptions) {
            if (!description.empty()) {
                const std::size_t at = description.find("@@");
                const std::string channel = at == std::string::npos ? std::string() : description.substr(at + 2);
                if (at != std::string::npos && channel.find("@@") == std::string::npos && std::ranges::find(channels, channel) != channels.end()) {
                    const std::string text = description.substr(0, at);
                    const std::string key = std::format("{}_{}_{}", onset, duration, text);
                    if (const auto found = keys.find(key); found != keys.end()) {
                        entries[found->second].ch_names.push_back(channel);
                    } else {
                        keys.emplace(key, entries.size());
                        entries.push_back({onset, duration, text, {channel}});
                    }
                } else {
                    std::string key = std::format("{}_{}_{}", onset, duration, description);
                    if (keys.contains(key)) {
                        key += std::format("_{}", k);
                    }
                    keys.insert_or_assign(key, entries.size());
                    entries.push_back({onset, duration, description, {}});
                }
            } else if (k == 0) {
                // The first list of the first record gives the start of the recording after the header's start time
                offset = -onset;
            }
        }
        ++k;
        p = close + 2;
    }
    for (Entry& entry : entries) {
        annotations.append(entry.onset, entry.duration, std::move(entry.description), std::move(entry.ch_names));
    }
    // As mne.Annotations (sorted by onset and duration) set on the raw data (cropped in microseconds)
    std::vector<std::size_t> order(annotations.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
        return annotations[a].onset != annotations[b].onset ? annotations[a].onset < annotations[b].onset : annotations[a].duration < annotations[b].duration;
    });
    Annotations sorted;
    for (const std::size_t i : order) {
        sorted.push_back(annotations[i]);
    }
    return mne::detail::crop_annotations_as_set(sorted, static_cast<double>(reader.sample_count()) / static_cast<double>(reader.sfreq()));
}

//=============================================================================================================

mne::Expected<Raw> readRawWithExtension(const std::filesystem::path& path, std::string_view extension, std::string_view format)
{
    if (!mne::iequals(mne::utf8_from_path(path.extension()), extension)) {
        return mne::fail(mne::ErrorCode::Format, "{} is not a {} file ({})", mne::utf8_from_path(path), format, extension);
    }
    // The annotation signals become the annotations of the raw data, as in mne.io.read_raw_edf
    auto reader = std::make_unique<EDFReader>();
    const EDFReader* edf = reader.get();
    mne::Expected<Raw> raw = mne::open_raw(std::move(reader), path);
    if (raw) {
        raw->annotations = annotationsOf(path, *edf);
    }
    return raw;
}

} // namespace

//=============================================================================================================

mne::Expected<Raw> mne::read_raw_edf(const std::filesystem::path& path)
{
    return readRawWithExtension(path, ".edf", "EDF");
}

//=============================================================================================================

mne::Expected<Raw> mne::read_raw_bdf(const std::filesystem::path& path)
{
    return readRawWithExtension(path, ".bdf", "BDF");
}
