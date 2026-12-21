//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     snirf_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of SNIRFReader, read_raw_snirf() and write_raw_snirf(), after MNE-Python 1.13
 *           (mne/io/snirf/_snirf.py) and MNE-NIRS 0.7 (mne_nirs/io/snirf/_snirf.py).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "snirf_reader.h"
#include "snirf_channels_p.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/raw.h>
#include <mne/io/annotations_crop_p.h>
#include <mne/io/channel_kinds_p.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>
#include <mne/io/hdf5/hdf5_writer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int kCwAmplitude = 1;
constexpr int kTdGatedAmplitude = 201;
constexpr int kTdMomentsAmplitude = 301;
constexpr int kProcessed = 99999;

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

/** A dataset of the file, read; nothing if it is missing. */
std::optional<HDF5Value> value_at(const HDF5Group& root, const std::string& path)
{
    if (!root.contains(path)) {
        return std::nullopt;
    }
    auto dataset = root.dataset(path);
    if (!dataset) {
        return std::nullopt;
    }
    auto value = dataset->read();
    return value ? std::optional<HDF5Value>(*std::move(value)) : std::nullopt;
}

/** The first element as a number (MNE-Python's _correct_shape(...)[0]). */
std::optional<double> number_at(const HDF5Group& root, const std::string& path)
{
    const auto value = value_at(root, path);
    if (!value) {
        return std::nullopt;
    }
    const auto numbers = value->toDoubles();
    return numbers && !numbers->empty() ? std::optional<double>(numbers->front()) : std::nullopt;
}

/**
 * A number of the file truncated to an int as Python's int(), or nothing unless it is finite and within the range of
 * an int: a cast of NaN or of a value beyond the range is undefined (and gives other values on x86 than on ARM).
 */
std::optional<int> int_of(double value)
{
    return std::abs(value) < 2147483648.0 ? std::optional<int>(static_cast<int>(value)) : std::nullopt;
}

/** The first number of a dataset as int_of(), or @p fallback if there is none. */
std::optional<int> int_at(const HDF5Group& root, const std::string& path, int fallback)
{
    const std::optional<double> value = number_at(root, path);
    return value ? int_of(*value) : std::optional<int>(fallback);
}

/** The first string of a dataset (bytes decoded as UTF-8). */
std::optional<std::string> text_at(const HDF5Group& root, const std::string& path)
{
    const auto value = value_at(root, path);
    if (!value || value->strings().empty()) {
        return std::nullopt;
    }
    return value->strings().front();
}

std::vector<double> numbers_at(const HDF5Group& root, const std::string& path)
{
    const auto value = value_at(root, path);
    return value ? value->toDoubles().value_or(std::vector<double>()) : std::vector<double>();
}

/** Python's str() of a float (repr: shortest round trip, ".0" for integral values). */
std::string python_str(double value)
{
    if (std::isfinite(value) && value == std::floor(value) && std::abs(value) < 1e16) {
        return std::format("{:.1f}", value);
    }
    return std::format("{}", value);
}

/** MNE-Python's natural sort of the measurement lists ("measurementList2" before "measurementList10"). */
bool natural_less(const std::string& a, const std::string& b)
{
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t ie = i;
            std::size_t je = j;
            while (ie < a.size() && std::isdigit(static_cast<unsigned char>(a[ie]))) {
                ++ie;
            }
            while (je < b.size() && std::isdigit(static_cast<unsigned char>(b[je]))) {
                ++je;
            }
            unsigned long long x = 0;
            unsigned long long y = 0;
            std::from_chars(a.data() + i, a.data() + ie, x);
            std::from_chars(b.data() + j, b.data() + je, y);
            if (x != y) {
                return x < y;
            }
            i = ie;
            j = je;
        } else {
            if (a[i] != b[j]) {
                return a[i] < b[j];
            }
            ++i;
            ++j;
        }
    }
    return a.size() - i < b.size() - j;
}

/** numpy's pairwise sum of float64 (np.add.reduce of a contiguous array). */
double pairwise_sum(const double* v, std::size_t n)
{
    if (n < 8) {
        double s = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            s += v[i];
        }
        return s;
    }
    if (n <= 128) {
        std::array<double, 8> r{};
        for (std::size_t k = 0; k < 8; ++k) {
            r[k] = v[k];
        }
        std::size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (std::size_t k = 0; k < 8; ++k) {
                r[k] += v[i + k];
            }
        }
        double s = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) {
            s += v[i];
        }
        return s;
    }
    std::size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwise_sum(v, n2) + pairwise_sum(v + n2, n - n2);
}

/** The scale of a SNIRF dataUnit to MNE-Python's units (mol/L, V), as its _get_dataunit_scaling. */
std::optional<double> data_unit_scale(const std::string& unit)
{
    static const std::map<std::string, double, std::less<>> prefixes{{"", 1.0}, {"m", 1e-3}, {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}};
    static const std::map<std::string, double, std::less<>> liters{{"L", 1.0}, {"l", 1.0}, {"dm^3", 1.0}, {"m^3", 1e3}};
    if (unit.empty()) {
        return 1.0;
    }
    if (unit.back() == 'M') {
        if (const auto it = prefixes.find(unit.substr(0, unit.size() - 1)); it != prefixes.end()) {
            return it->second;
        }
    }
    if (const auto at = unit.find("mol/"); at != std::string::npos) {
        const auto p = prefixes.find(unit.substr(0, at));
        const auto l = liters.find(unit.substr(at + 4));
        if (p != prefixes.end() && l != liters.end()) {
            return p->second / l->second;
        }
    }
    if (unit.back() == 'V') {
        if (const auto it = prefixes.find(unit.substr(0, unit.size() - 1)); it != prefixes.end()) {
            return it->second;
        }
    }
    return std::nullopt;
}

/** Seconds since the epoch of MeasurementDate and MeasurementTime (with a UTC offset converted to UTC). */
std::optional<std::pair<std::int64_t, std::int32_t>> parse_date(const std::string& date, const std::string& time)
{
    int y = 0;
    int mo = 0;
    int d = 0;
    int h = 0;
    int mi = 0;
    int s = 0;
    auto field = [](const std::string& text, std::size_t pos, std::size_t len, int& out) {
        return pos + len <= text.size() && std::from_chars(text.data() + pos, text.data() + pos + len, out).ec == std::errc();
    };
    if (date.size() != 10 || date[4] != '-' || date[7] != '-' || !field(date, 0, 4, y) || !field(date, 5, 2, mo) || !field(date, 8, 2, d)) {
        return std::nullopt;
    }
    if (time.size() < 8 || time[2] != ':' || time[5] != ':' || !field(time, 0, 2, h) || !field(time, 3, 2, mi) || !field(time, 6, 2, s)) {
        return std::nullopt;
    }
    std::size_t pos = 8;
    std::int32_t usecs = 0;
    if (pos < time.size() && time[pos] == '.') {
        std::size_t digits = 0;
        while (pos + 1 + digits < time.size() && std::isdigit(static_cast<unsigned char>(time[pos + 1 + digits]))) {
            ++digits;
        }
        int fraction = 0;
        if (digits == 0 || digits > 6 || !field(time, pos + 1, digits, fraction)) {
            return std::nullopt;
        }
        for (std::size_t k = digits; k < 6; ++k) {
            fraction *= 10;
        }
        usecs = fraction;
        pos += 1 + digits;
    }
    int offset = 0;
    if (pos < time.size() && time[pos] == 'Z') {
        ++pos;
    } else if (pos < time.size() && (time[pos] == '+' || time[pos] == '-')) {
        int oh = 0;
        int om = 0;
        const std::size_t minutes = time.size() > pos + 3 && time[pos + 3] == ':' ? pos + 4 : pos + 3;
        if (!field(time, pos + 1, 2, oh) || !field(time, minutes, 2, om)) {
            return std::nullopt;
        }
        offset = (time[pos] == '-' ? -1 : 1) * (oh * 3600 + om * 60);
        pos = minutes + 2;
    }
    if (pos != time.size()) {
        return std::nullopt;
    }
    const std::chrono::year_month_day ymd{std::chrono::year(y), std::chrono::month(static_cast<unsigned>(mo)), std::chrono::day(static_cast<unsigned>(d))};
    if (!ymd.ok()) {
        return std::nullopt;
    }
    const std::int64_t secs = std::chrono::sys_days(ymd).time_since_epoch().count() * 86400LL + h * 3600LL + mi * 60LL + s - offset;
    return std::pair(secs, usecs);
}

DigPoint dig_point(std::int32_t kind, std::int32_t ident, std::int32_t frame, const Eigen::Vector3d& r)
{
    DigPoint d;
    d.kind = kind;
    d.ident = ident;
    d.coord_frame = frame;
    for (int k = 0; k < 3; ++k) {
        d.r[k] = static_cast<float>(r[k]);
    }
    return d;
}

/** The source, detector and suffix of a channel name "S<n>_D<m> <suffix>", as MNE-NIRS's _match_channel_pattern. */
std::optional<std::tuple<int, int, std::string>> source_detector(const std::string& name)
{
    if (name.size() < 6 || name[0] != 'S') {
        return std::nullopt;
    }
    const std::size_t underscore = name.find("_D");
    const std::size_t space = name.find(' ');
    if (underscore == std::string::npos || space == std::string::npos || underscore > space || space + 1 >= name.size()) {
        return std::nullopt;
    }
    int source = 0;
    int detector = 0;
    if (std::from_chars(name.data() + 1, name.data() + underscore, source).ptr != name.data() + underscore || std::from_chars(name.data() + underscore + 2, name.data() + space, detector).ptr != name.data() + space) {
        return std::nullopt;
    }
    const std::string suffix = name.substr(space + 1);
    if (!std::ranges::all_of(suffix, [](unsigned char c) { return std::isalnum(c) || c == '_'; })) {
        return std::nullopt;
    }
    return std::tuple(source, detector, suffix);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SNIRFReader::SNIRFReader() = default;

SNIRFReader::~SNIRFReader() = default;

//=============================================================================================================

Expected<void> SNIRFReader::load(const std::filesystem::path& path)
{
    auto file = HDF5File::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const HDF5Group root = file->root();
    if (!root.contains("nirs/data1/dataTimeSeries") || !root.contains("nirs/probe")) {
        return damaged(path, "it is not a SNIRF file (nirs/data1/dataTimeSeries, nirs/probe)");
    }
    if (root.contains("nirs/data2")) {
        Log::warning("SNIRF: {} holds several data blocks; only the first is read, as MNE-Python does", utf8_from_path(path.filename()));
    }
    const int dataType = int_at(root, "nirs/data1/measurementList1/dataType", 0).value_or(0);
    if (dataType != kCwAmplitude && dataType != kTdGatedAmplitude && dataType != kTdMomentsAmplitude && dataType != kProcessed) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: SNIRF data type {} is not read (1, 201, 301, 99999)", utf8_from_path(path.filename()), dataType)));
    }
    auto series = root.dataset("nirs/data1/dataTimeSeries");
    if (!series || series->dataspace().dims().size() != 2) {
        return damaged(path, "dataTimeSeries is not samples x channels");
    }
    // The samples are counted in a long (32 bits on Windows)
    if (series->dataspace().dims()[0] > static_cast<std::uint64_t>(std::numeric_limits<long>::max())) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: {} samples are more than MNE-CPP counts", utf8_from_path(path.filename()), series->dataspace().dims()[0])));
    }
    const auto nSamples = static_cast<long>(series->dataspace().dims()[0]);
    const auto nColumns = static_cast<std::size_t>(series->dataspace().dims()[1]);

    // The sampling rate from the time stamps, as MNE-Python's _extract_sampling_rate
    const std::string timeUnit = text_at(root, "nirs/metaDataTags/TimeUnit").value_or(std::string());
    double timeScale = 0.0;
    if (timeUnit == "ms") {
        timeScale = 1000.0;
    } else if (timeUnit == "s" || timeUnit == "unknown") {
        timeScale = 1.0;
    } else {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: time unit \"{}\" is not supported", utf8_from_path(path.filename()), timeUnit)));
    }
    const std::vector<double> times = numbers_at(root, "nirs/data1/time");
    if (times.size() == 2) {
        m_sfreq = timeScale / times[1];
    } else if (times.size() > 2) {
        std::vector<double> rates(times.size() - 1);
        for (std::size_t i = 0; i + 1 < times.size(); ++i) {
            rates[i] = timeScale / (times[i + 1] - times[i]);
        }
        m_sfreq = pairwise_sum(rates.data(), rates.size()) / static_cast<double>(rates.size());
    }
    if (m_sfreq <= 0.0 || !std::isfinite(m_sfreq)) {
        return damaged(path, "the time stamps give no sampling rate");
    }

    std::vector<double> wavelengths;
    for (const double w : numbers_at(root, "nirs/probe/wavelengths")) {
        const std::optional<int> nm = int_of(w);
        if (!nm) {
            return damaged(path, "a wavelength is not a number of nanometres");
        }
        wavelengths.push_back(static_cast<double>(*nm));
    }
    if (wavelengths.size() < 2) {
        return damaged(path, std::format("it holds {} wavelengths; MNE-Python requires at least two", wavelengths.size()));
    }
    const std::vector<double> delays = numbers_at(root, "nirs/probe/timeDelays");
    const std::vector<double> delayWidths = numbers_at(root, "nirs/probe/timeDelayWidths");
    const std::vector<double> momentOrders = numbers_at(root, "nirs/probe/momentOrders");

    auto data1 = root.group("nirs/data1");
    if (!data1) {
        return std::unexpected(data1.error());
    }
    auto names = data1->linkNames();
    if (!names) {
        return std::unexpected(names.error());
    }
    std::vector<std::string> lists;
    for (const std::string& name : *names) {
        if (name.find("measurementList") != std::string::npos) {
            lists.push_back(name);
        }
    }
    std::ranges::sort(lists, natural_less);
    if (lists.size() != nColumns) {
        return damaged(path, std::format("{} measurement lists for {} data columns", lists.size(), nColumns));
    }

    // Optode positions in m
    std::vector<double> src = numbers_at(root, "nirs/probe/sourcePos3D");
    std::vector<double> det = numbers_at(root, "nirs/probe/detectorPos3D");
    std::size_t posColumns = 3;
    if (src.empty() || det.empty()) {
        src = numbers_at(root, "nirs/probe/sourcePos2D");
        det = numbers_at(root, "nirs/probe/detectorPos2D");
        posColumns = 2;
        if (src.empty() || det.empty()) {
            return damaged(path, "it has no optode positions");
        }
        Log::warning("SNIRF: {} holds only 2D optode positions", utf8_from_path(path.filename()));
    }
    const std::string lengthUnit = text_at(root, "nirs/metaDataTags/LengthUnit").value_or(std::string());
    double lengthScale = 0.0;
    if (lengthUnit == "m") {
        lengthScale = 1.0;
    } else if (lengthUnit == "cm") {
        lengthScale = 1e-2;
    } else if (lengthUnit == "mm") {
        lengthScale = 1e-3;
    } else {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: length unit \"{}\" is not supported", utf8_from_path(path.filename()), lengthUnit)));
    }
    auto position = [&](const std::vector<double>& p, int index) {
        Eigen::Vector3d r = Eigen::Vector3d::Zero();
        const auto i = static_cast<std::size_t>(index - 1);
        if ((i + 1) * posColumns <= p.size()) {
            for (std::size_t k = 0; k < posColumns; ++k) {
                r[static_cast<Eigen::Index>(k)] = p[i * posColumns + k];
            }
        }
        return Eigen::Vector3d(r * lengthScale);
    };

    const std::string manufacturer = text_at(root, "nirs/metaDataTags/ManufacturerName").value_or(std::string());
    std::int32_t frame = FIFFV_COORD_UNKNOWN;
    if (manufacturer == "Gowerlabs") {
        frame = FIFFV_COORD_HEAD;
    } else if (const auto f = number_at(root, "nirs/metaDataTags/MNE_coordFrame")) {
        frame = int_of(*f).value_or(FIFFV_COORD_UNKNOWN);
    }

    const std::optional<double> scale = data_unit_scale(text_at(root, "nirs/data1/measurementList1/dataUnit").value_or(std::string()));
    if (!scale) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: the data unit is not supported", utf8_from_path(path.filename()))));
    }
    static const std::map<std::string, int, std::less<>> labels{{"HbO", 1}, {"HbR", 2}, {"HbT", 3}, {"dOD", 4}, {"mua", 5}, {"musp", 6}, {"H2O", 7}, {"Lipid", 8}, {"BFi", 9}, {"HRF dOD", 10}, {"HRF HbO", 11}, {"HRF HbR", 12}, {"HRF HbT", 13}};

    Info info;
    info.sfreq = static_cast<float>(m_sfreq);
    info.highpass = 0.0f;
    info.lowpass = static_cast<float>(m_sfreq / 2.0);
    m_cals.clear();
    for (std::size_t c = 0; c < lists.size(); ++c) {
        const std::string base = "nirs/data1/" + lists[c] + "/";
        const int s = int_at(root, base + "sourceIndex", 0).value_or(0);
        const int d = int_at(root, base + "detectorIndex", 0).value_or(0);
        const int w = int_at(root, base + "wavelengthIndex", 1).value_or(0);
        if (s < 1 || d < 1) {
            return damaged(path, std::format("{} has no source or detector", lists[c]));
        }
        // The wavelength of the channel names (a NaN would have no int to show)
        const bool needsWavelength = dataType == kCwAmplitude || dataType == kTdGatedAmplitude || dataType == kTdMomentsAmplitude;
        if (needsWavelength && (w < 1 || static_cast<std::size_t>(w) > wavelengths.size())) {
            return damaged(path, std::format("{} has no wavelength (wavelengthIndex {})", lists[c], w));
        }
        std::string name = std::format("S{}_D{}", s, d);
        std::string type;
        double cal = *scale;
        double loc10 = std::numeric_limits<double>::quiet_NaN();
        double loc9 = std::numeric_limits<double>::quiet_NaN();
        const double wavelength = w >= 1 && static_cast<std::size_t>(w) <= wavelengths.size() ? wavelengths[static_cast<std::size_t>(w - 1)] : std::numeric_limits<double>::quiet_NaN();
        if (dataType == kCwAmplitude || dataType == kTdGatedAmplitude || dataType == kTdMomentsAmplitude) {
            name += std::format(" {}", static_cast<int>(wavelength));
            loc9 = wavelength;
            if (dataType == kCwAmplitude) {
                type = "fnirs_cw_amplitude";
            } else if (dataType == kTdGatedAmplitude) {
                const auto bin = static_cast<std::size_t>(std::max(int_at(root, base + "dataTypeIndex", 0).value_or(0), 0));
                if (bin < 1 || bin > delays.size() || bin > delayWidths.size()) {
                    return damaged(path, std::format("{} has no time delay", lists[c]));
                }
                name += " bin" + python_str(delays[bin - 1]);
                type = "fnirs_td_gated_amplitude";
                loc10 = delays[bin - 1] * delayWidths[bin - 1];
            } else {
                const auto moment = static_cast<std::size_t>(std::max(int_at(root, base + "dataTypeIndex", 0).value_or(0), 0));
                if (moment < 1 || moment > momentOrders.size()) {
                    return damaged(path, std::format("{} has no moment order", lists[c]));
                }
                const int order = int_of(momentOrders[moment - 1]).value_or(-1);
                if (order < 0 || order > 2) {
                    return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: moment order {} is not read", utf8_from_path(path.filename()), order)));
                }
                name += std::format(" moment{}", order);
                type = std::array<const char*, 3>{"fnirs_td_moments_intensity", "fnirs_td_moments_mean", "fnirs_td_moments_variance"}[static_cast<std::size_t>(order)];
                cal = order == 1 ? 1e-12 : (order == 2 ? 1e-24 : cal);
                loc10 = order;
            }
        } else {
            const std::string label = text_at(root, base + "dataTypeLabel").value_or(std::string());
            std::string id = label;
            std::ranges::transform(id, id.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (const auto at = id.find("dod"); at != std::string::npos) {
                id.replace(at, 3, "fnirs_od");
            }
            if (id == "fnirs_od") {
                if (std::isnan(wavelength)) {
                    return damaged(path, std::format("{} has no wavelength (wavelengthIndex {})", lists[c], w));
                }
                name += std::format(" {}", static_cast<int>(wavelength));
                loc9 = wavelength;
            } else if (id == "hbo" || id == "hbr") {
                name += " " + id;
                const auto it = labels.find(label);
                loc9 = it != labels.end() ? it->second : std::numeric_limits<double>::quiet_NaN();
            } else {
                return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: processed data of type {} are not read (optical density, HbO, HbR)", utf8_from_path(path.filename()), label)));
            }
            type = id;
        }
        ChannelInfo ch = detail::make_channel(name, type, static_cast<int>(c));
        ch.cal = static_cast<float>(cal);
        const Eigen::Vector3d sp = position(src, s);
        const Eigen::Vector3d dp = position(det, d);
        ch.chpos.ex = sp.cast<float>();
        ch.chpos.ey = dp.cast<float>();
        ch.chpos.r0 = ((sp + dp) / 2.0).cast<float>();
        ch.chpos.ez = Eigen::Vector3f(static_cast<float>(loc9), static_cast<float>(loc10), std::numeric_limits<float>::quiet_NaN());
        ch.coord_frame = frame;
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
        m_cals.push_back(cal);
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());

    // Digitization points: the landmarks, or MNE-Python's fsaverage fiducials and the channel midpoints
    const std::vector<double> landmarks = numbers_at(root, "nirs/probe/landmarkPos3D");
    if (!landmarks.empty()) {
        auto labelsValue = value_at(root, "nirs/probe/landmarkLabels");
        const std::vector<std::string> names2 = labelsValue ? labelsValue->strings() : std::vector<std::string>();
        auto landmarkDims = root.dataset("nirs/probe/landmarkPos3D");
        const std::size_t cols = landmarkDims && landmarkDims->dataspace().dims().size() == 2 ? static_cast<std::size_t>(landmarkDims->dataspace().dims()[1]) : 3;
        std::array<std::optional<Eigen::Vector3d>, 3> fids; // LPA, nasion, RPA
        std::vector<Eigen::Vector3d> extra;
        for (std::size_t i = 0; i < names2.size() && (i + 1) * cols <= landmarks.size(); ++i) {
            // Scaled to m as the optodes (MNE-Python 1.13 divides by the scale)
            const Eigen::Vector3d r = Eigen::Vector3d(landmarks[i * cols], landmarks[i * cols + 1], landmarks[i * cols + 2]) * lengthScale;
            std::string label = names2[i];
            std::ranges::transform(label, label.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (label == "lpa" || label == "al") {
                fids[0] = r;
            } else if (label == "nasion" || label == "nz") {
                fids[1] = r;
            } else if (label == "rpa" || label == "ar") {
                fids[2] = r;
            } else {
                extra.push_back(r);
            }
        }
        for (int k = 0; k < 3; ++k) {
            if (fids[k]) {
                info.dig.push_back(dig_point(FIFFV_POINT_CARDINAL, k + 1, frame, *fids[k]));
            }
        }
        for (std::size_t i = 0; i < extra.size(); ++i) {
            info.dig.push_back(dig_point(FIFFV_POINT_EEG, static_cast<std::int32_t>(i + 1), frame, extra[i]));
        }
        if (frame == FIFFV_COORD_HEAD && !fids[0] && !fids[1] && !fids[2] && !extra.empty()) {
            double radius = 0.0;
            int n = 0;
            for (const Eigen::Vector3d& r : extra) {
                if (r.allFinite()) {
                    radius += r.norm();
                    ++n;
                }
            }
            const std::array<Eigen::Vector3d, 3> directions{Eigen::Vector3d(-1, 0, 0), Eigen::Vector3d(0, 1, 0), Eigen::Vector3d(1, 0, 0)};
            for (int k = 0; k < 3 && n > 0; ++k) {
                info.dig.push_back(dig_point(FIFFV_POINT_CARDINAL, k + 1, FIFFV_COORD_HEAD, directions[static_cast<std::size_t>(k)] * (radius / n)));
            }
        }
    } else {
        // mne.get_mni_fiducials("fsaverage") (float32, MRI frame), taken as head coordinates
        const std::array<std::array<float, 3>, 3> fsaverage{{{-0.08061612f, -0.029088752f, -0.04131077f}, {0.0014676304f, 0.08506715f, -0.034836113f}, {0.08436285f, -0.028502764f, -0.041277435f}}};
        for (int k = 0; k < 3; ++k) {
            DigPoint d;
            d.kind = FIFFV_POINT_CARDINAL;
            d.ident = k + 1;
            d.coord_frame = FIFFV_COORD_HEAD;
            for (int j = 0; j < 3; ++j) {
                d.r[j] = fsaverage[static_cast<std::size_t>(k)][static_cast<std::size_t>(j)];
            }
            info.dig.push_back(d);
        }
        for (std::size_t i = 0; i < info.chs.size(); ++i) {
            info.dig.push_back(dig_point(FIFFV_POINT_EEG, static_cast<std::int32_t>(i + 1), FIFFV_COORD_HEAD, info.chs[i].chpos.r0.cast<double>()));
        }
    }

    // The measurement date (1 January 2000 when it is missing or not understood, as MNE-Python)
    const auto date = text_at(root, "nirs/metaDataTags/MeasurementDate");
    const auto time = text_at(root, "nirs/metaDataTags/MeasurementTime");
    std::pair<std::int64_t, std::int32_t> measDate{946684800, 0};
    if (date && time) {
        if (const auto parsed = parse_date(*date, *time)) {
            measDate = *parsed;
        } else {
            Log::warning("SNIRF: the measurement date {} {} is not understood; it is set to 1 January 2000", *date, *time);
        }
    }
    info.meas_date[0] = static_cast<std::int32_t>(measDate.first);
    info.meas_date[1] = measDate.second;
    info.filename = utf8_from_path(path);

    // Stimuli as annotations, in the order of the groups (stim1, stim10, stim2, ...), sorted by onset
    std::vector<Annotation> stims;
    if (auto nirs = root.group("nirs")) {
        std::vector<std::string> keys = nirs->linkNames().value_or(std::vector<std::string>());
        std::ranges::sort(keys);
        for (const std::string& key : keys) {
            if (key.find("stim") == std::string::npos) {
                continue;
            }
            auto data = value_at(root, "nirs/" + key + "/data");
            if (!data) {
                continue;
            }
            const std::vector<double> values = data->toDoubles().value_or(std::vector<double>());
            const std::size_t cols = data->shape().size() == 2 ? static_cast<std::size_t>(data->shape()[1]) : values.size();
            if (cols < 2) {
                continue;
            }
            const std::string description = text_at(root, "nirs/" + key + "/name").value_or(std::string());
            for (std::size_t r = 0; r + 1 <= values.size() / cols; ++r) {
                Annotation a;
                a.onset = values[r * cols];
                a.duration = values[r * cols + 1];
                a.description = description;
                stims.push_back(std::move(a));
            }
        }
    }
    // Sorted as mne.Annotations: by onset, then duration, then order
    std::ranges::stable_sort(stims, [](const Annotation& a, const Annotation& b) { return a.onset < b.onset || (a.onset == b.onset && a.duration < b.duration); });
    Annotations all;
    for (const Annotation& a : stims) {
        all.append(a.onset, a.duration, a.description);
    }
    m_annotations = detail::crop_annotations_as_set(all, static_cast<double>(nSamples) / m_sfreq);

    m_info = std::move(info);
    m_path = path;
    m_file = std::make_shared<const HDF5File>(*std::move(file));
    m_samples = nSamples;
    m_loaded = true;
    return {};
}

//=============================================================================================================

bool SNIRFReader::open(const std::filesystem::path& path)
{
    if (m_loaded && m_path == path) {
        return true;
    }
    auto loaded = load(path);
    if (!loaded) {
        Log::warning("{}", loaded.error().what());
    }
    return loaded.has_value();
}

//=============================================================================================================

Info SNIRFReader::info() const
{
    return m_info;
}

//=============================================================================================================

Eigen::MatrixXd SNIRFReader::read_raw_segment_double(long first, long last) const
{
    if (first < 0 || last > m_samples || first >= last) {
        return {};
    }
    if (m_file == nullptr) {
        return {};
    }
    auto series = m_file->root().dataset("nirs/data1/dataTimeSeries");
    if (!series) {
        return {};
    }
    const auto nCh = static_cast<std::uint64_t>(m_cals.size());
    const std::array<std::uint64_t, 2> start{static_cast<std::uint64_t>(first), 0};
    const std::array<std::uint64_t, 2> count{static_cast<std::uint64_t>(last - first), nCh};
    auto block = series->read(start, count);
    if (!block) {
        return {};
    }
    const std::vector<double> values = block->toDoubles().value_or(std::vector<double>());
    if (values.size() != count[0] * count[1]) {
        return {};
    }
    Eigen::MatrixXd out(static_cast<Eigen::Index>(nCh), last - first);
    for (Eigen::Index s = 0; s < out.cols(); ++s) {
        for (Eigen::Index c = 0; c < out.rows(); ++c) {
            out(c, s) = values[static_cast<std::size_t>(s) * nCh + static_cast<std::size_t>(c)] * m_cals[static_cast<std::size_t>(c)];
        }
    }
    return out;
}

//=============================================================================================================

Eigen::MatrixXf SNIRFReader::read_raw_segment(long first, long last) const
{
    return read_raw_segment_double(first, last).cast<float>();
}

//=============================================================================================================

long SNIRFReader::sample_count() const
{
    return m_samples;
}

//=============================================================================================================

float SNIRFReader::sfreq() const
{
    return m_info.sfreq;
}

//=============================================================================================================

int SNIRFReader::channel_count() const
{
    return static_cast<int>(m_info.chs.size());
}

//=============================================================================================================

std::string_view SNIRFReader::format_name() const
{
    return "SNIRF";
}

//=============================================================================================================

bool SNIRFReader::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".snirf");
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Raw> mne::read_raw_snirf(const std::filesystem::path& path)
{
    auto reader = std::make_unique<SNIRFReader>();
    if (auto loaded = reader->load(path); !loaded) {
        return std::unexpected(loaded.error());
    }
    Annotations annotations = reader->annotations();
    auto raw = open_raw(std::move(reader), path);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    raw->annotations = std::move(annotations);
    return raw;
}

//=============================================================================================================

Expected<void> mne::detail::check_snirf_channels(const Info& info)
{
    // The channels: all of one type of continuous-wave amplitude or optical density, or HbO and HbR
    std::set<std::int32_t> coils;
    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind != FIFFV_FNIRS_CH || !source_detector(ch.ch_name)) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{} is not an fNIRS channel named S<source>_D<detector> <wavelength or type>", ch.ch_name)));
        }
        coils.insert(ch.chpos.coil_type);
    }
    const bool hb = std::ranges::all_of(coils, [](std::int32_t c) { return c == FIFFV_COIL_FNIRS_HBO || c == FIFFV_COIL_FNIRS_HBR; });
    if (info.chs.empty() || (!hb && (coils.size() != 1 || (*coils.begin() != FIFFV_COIL_FNIRS_CW_AMPLITUDE && *coils.begin() != FIFFV_COIL_FNIRS_OD)))) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "the channels must all be continuous-wave amplitude, or all optical density, or HbO and HbR"));
    }
    return {};
}

//=============================================================================================================

Expected<void> mne::write_raw_snirf(const std::filesystem::path& path, const Raw& raw, double sfreq)
{
    const Info& info = raw.info;
    if (auto checked = detail::check_snirf_channels(info); !checked) {
        return checked;
    }
    std::vector<std::tuple<int, int, std::string>> parsed;
    for (const ChannelInfo& ch : info.chs) {
        parsed.push_back(*source_detector(ch.ch_name));
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw.read_raw_segment(data, times)) {
        return std::unexpected(Error(ErrorCode::Io, "the raw data cannot be read"));
    }
    std::set<int> sourceSet;
    std::set<int> detectorSet;
    std::set<double> wavelengthSet;
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        sourceSet.insert(std::get<0>(parsed[i]));
        detectorSet.insert(std::get<1>(parsed[i]));
        wavelengthSet.insert(static_cast<double>(info.chs[i].chpos.ez[0]));
    }
    const std::vector<int> sources(sourceSet.begin(), sourceSet.end());
    const std::vector<int> detectors(detectorSet.begin(), detectorSet.end());
    const std::vector<double> wavelengths(wavelengthSet.begin(), wavelengthSet.end());
    auto index_of = [](const auto& list, const auto& value) {
        return static_cast<std::int64_t>(std::ranges::find(list, value) - list.begin()) + 1;
    };
    auto bytes = [](std::string text) {
        return HDF5Value::fromString(text, HDF5Datatype::fixedString(std::max<std::size_t>(text.size(), 1)));
    };
    auto int32 = [](std::int64_t v) {
        return HDF5Value::fromIntegers({v}, {}, HDF5Datatype::integer(4, true));
    };

    HDF5Writer writer;
    HDF5WriteGroup& root = writer.root();
    HDF5WriteGroup& nirs = root.createGroup("nirs");
    root.createDataset("formatVersion", bytes("1.1"));

    HDF5WriteGroup& tags = nirs.createGroup("metaDataTags");
    const std::chrono::sys_seconds date{std::chrono::seconds(info.meas_date[0] < 0 ? 946684800 : info.meas_date[0])};
    tags.createDataset("MeasurementDate", bytes(std::format("{:%Y-%m-%d}", date)));
    tags.createDataset("MeasurementTime", bytes(std::format("{:%H:%M:%S}Z", date)));
    tags.createDataset("SubjectID", bytes(""));
    tags.createDataset("LengthUnit", bytes("m"));
    tags.createDataset("TimeUnit", bytes("s"));
    tags.createDataset("FrequencyUnit", bytes("Hz"));
    if (!info.dig.empty()) {
        tags.createDataset("MNE_coordFrame", HDF5Value::fromIntegers({info.dig.front().coord_frame}, {1}));
    }

    HDF5WriteGroup& block = nirs.createGroup("data1");
    block.createDataset("dataTimeSeries", HDF5Value::fromMatrix(data.transpose()));
    const double rate = sfreq > 0.0 ? sfreq : static_cast<double>(info.sfreq);
    Eigen::VectorXd t(data.cols());
    for (Eigen::Index i = 0; i < t.size(); ++i) {
        t[i] = static_cast<double>(i) / rate;
    }
    block.createDataset("time", HDF5Value::fromVector(t));
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        HDF5WriteGroup& list = block.createGroup(std::format("measurementList{}", i + 1));
        list.createDataset("sourceIndex", int32(index_of(sources, std::get<0>(parsed[i]))));
        list.createDataset("detectorIndex", int32(index_of(detectors, std::get<1>(parsed[i]))));
        list.createDataset("wavelengthIndex", int32(index_of(wavelengths, static_cast<double>(ch.chpos.ez[0]))));
        list.createDataset("dataType", int32(ch.chpos.coil_type == FIFFV_COIL_FNIRS_CW_AMPLITUDE ? kCwAmplitude : kProcessed));
        list.createDataset("dataTypeIndex", int32(1));
        if (ch.chpos.coil_type == FIFFV_COIL_FNIRS_OD) {
            list.createDataset("dataTypeLabel", HDF5Value::fromString("dOD"));
        } else if (ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO) {
            list.createDataset("dataTypeLabel", HDF5Value::fromString("HbO"));
        } else if (ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBR) {
            list.createDataset("dataTypeLabel", HDF5Value::fromString("HbR"));
        }
    }

    HDF5WriteGroup& probe = nirs.createGroup("probe");
    auto labelArray = [](const std::vector<int>& ids, char prefix) {
        std::vector<std::string> labels;
        std::size_t width = 1;
        for (const int id : ids) {
            labels.push_back(std::format("{}{}", prefix, id));
            width = std::max(width, labels.back().size());
        }
        const std::uint64_t n = labels.size();
        return HDF5Value::fromStrings(std::move(labels), {n}, HDF5Datatype::fixedString(width));
    };
    probe.createDataset("sourceLabels", labelArray(sources, 'S'));
    probe.createDataset("detectorLabels", labelArray(detectors, 'D'));
    probe.createDataset("wavelengths", HDF5Value::fromFloats(wavelengths, {wavelengths.size()}));
    Eigen::MatrixXd srcPos(static_cast<Eigen::Index>(sources.size()), 3);
    Eigen::MatrixXd detPos(static_cast<Eigen::Index>(detectors.size()), 3);
    for (std::size_t k = 0; k < sources.size(); ++k) {
        const auto i = static_cast<std::size_t>(std::ranges::find_if(parsed, [&](const auto& p) { return std::get<0>(p) == sources[k]; }) - parsed.begin());
        srcPos.row(static_cast<Eigen::Index>(k)) = info.chs[i].chpos.ex.cast<double>().transpose();
    }
    for (std::size_t k = 0; k < detectors.size(); ++k) {
        const auto i = static_cast<std::size_t>(std::ranges::find_if(parsed, [&](const auto& p) { return std::get<1>(p) == detectors[k]; }) - parsed.begin());
        detPos.row(static_cast<Eigen::Index>(k)) = info.chs[i].chpos.ey.cast<double>().transpose();
    }
    probe.createDataset("sourcePos3D", HDF5Value::fromMatrix(srcPos));
    probe.createDataset("detectorPos3D", HDF5Value::fromMatrix(detPos));
    if (!info.dig.empty()) {
        Eigen::MatrixXd positions(static_cast<Eigen::Index>(info.dig.size()), 3);
        std::vector<std::string> names;
        std::size_t width = 1;
        for (std::size_t i = 0; i < info.dig.size(); ++i) {
            const DigPoint& d = info.dig[i];
            // MNE-NIRS names the fiducials by their FIFF names and the other points HP_<ident>
            if (d.kind == FIFFV_POINT_CARDINAL && d.ident >= 1 && d.ident <= 3) {
                names.emplace_back(std::array<const char*, 3>{"LPA", "NASION", "RPA"}[static_cast<std::size_t>(d.ident - 1)]);
            } else {
                names.push_back(std::format("HP_{}", d.ident));
            }
            width = std::max(width, names.back().size());
            positions.row(static_cast<Eigen::Index>(i)) << d.r[0], d.r[1], d.r[2];
        }
        probe.createDataset("landmarkPos3D", HDF5Value::fromMatrix(positions));
        const std::uint64_t n = names.size();
        probe.createDataset("landmarkLabels", HDF5Value::fromStrings(std::move(names), {n}, HDF5Datatype::fixedString(width)));
    }

    // One stimulus per annotation description (sorted), [onset, duration, index] per occurrence
    std::set<std::string> descriptions;
    for (const Annotation& a : raw.annotations) {
        descriptions.insert(a.description);
    }
    int index = 1;
    for (const std::string& description : descriptions) {
        std::vector<double> rows;
        for (const Annotation& a : raw.annotations) {
            if (a.description == description) {
                rows.insert(rows.end(), {a.onset, a.duration, static_cast<double>(index)});
            }
        }
        HDF5WriteGroup& stim = nirs.createGroup(std::format("stim{}", index));
        const std::uint64_t n = rows.size() / 3;
        stim.createDataset("data", HDF5Value::fromFloats(std::move(rows), {n, 3}));
        stim.createDataset("name", bytes(description));
        ++index;
    }
    return writer.write(path);
}
