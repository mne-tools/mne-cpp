//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eeglab_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of EEGLABReader, read_raw_eeglab() and read_epochs_eeglab(), after MNE-Python 1.13
 *           (mne/io/eeglab/eeglab.py: _get_info, _get_montage_information, _read_annotations_eeglab,
 *           RawEEGLAB, EpochsEEGLAB).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "eeglab_reader.h"
#include <mne/io/annotations_crop_p.h>
#include <mne/io/channel_kinds_p.h>

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/io/matlab/matlab_file.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The most channels and samples (per channel and epoch) a file may claim before the data is checked. */
constexpr double kMaxChannels = 1 << 20;
constexpr double kMaxSamples = 1ULL << 40;

/** EEGLAB stores µV; MNE-Python's CAL. */
constexpr double kCal = 1e-6;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

/** The fields of an EEGLAB data set: those of the variable EEG, or the variables themselves. */
class EEGStruct
{
public:
    explicit EEGStruct(std::vector<std::pair<std::string, MATLABValue>> variables)
    : m_variables(std::move(variables))
    {
        for (const auto& [name, value] : m_variables) {
            if (name == "EEG" && value.matlabClass() == MATLABClass::Struct) {
                m_eeg = &value;
            }
        }
    }

    bool has(std::string_view name) const
    {
        return get(name) != nullptr;
    }

    const MATLABValue* get(std::string_view name) const
    {
        if (m_eeg != nullptr) {
            return m_eeg->field(name);
        }
        for (const auto& [n, value] : m_variables) {
            if (n == name) {
                return &value;
            }
        }
        return nullptr;
    }

    double number(std::string_view name, double fallback) const
    {
        const MATLABValue* v = get(name);
        return v != nullptr ? v->scalar(fallback) : fallback;
    }

    /**
     * A count of the file (EEG.nbchan, EEG.pnts, EEG.trials) truncated as Python's int(), or nothing unless it is
     * finite and within [0, @p max]: a cast of NaN or of a value beyond the range is undefined (and gives other values
     * on x86 than on ARM), and a damaged count must not size an allocation.
     */
    std::optional<Eigen::Index> count(std::string_view name, double fallback, double max) const
    {
        const double value = std::trunc(number(name, fallback));
        if (!std::isfinite(value) || value < 0.0 || value > max) {
            return std::nullopt;
        }
        return static_cast<Eigen::Index>(value);
    }

private:
    std::vector<std::pair<std::string, MATLABValue>> m_variables;
    const MATLABValue* m_eeg = nullptr;
};

/** A number of a struct array element, NaN when it is empty or not numeric (MNE-Python's _to_loc). */
double number_of(const MATLABValue* value)
{
    return value != nullptr && value->isNumeric() && !value->isEmpty() ? value->scalar() : kNaN;
}

std::string lower_trimmed(std::string text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    std::size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }
    text = text.substr(start);
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/** Python's str() of a float (repr: shortest round trip, ".0" for integral values). */
std::string python_str(double value)
{
    if (std::isfinite(value) && value == std::floor(value) && std::abs(value) < 1e16) {
        return std::format("{:.1f}", value);
    }
    return std::format("{}", value);
}

/** The text of an event field: a char array, or str() of a number. */
std::string text_of(const MATLABValue* value)
{
    if (value == nullptr) {
        return {};
    }
    if (value->matlabClass() == MATLABClass::Char) {
        return value->text();
    }
    if (value->isNumeric() && !value->isEmpty()) {
        return python_str(value->scalar());
    }
    return {};
}

/** The channels EEGLAB positions: those set_montage positions in MNE-Python. */
bool positioned(const ChannelInfo& ch)
{
    return ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_SEEG_CH || ch.kind == FIFFV_ECOG_CH || ch.kind == FIFFV_DBS_CH;
}

/** The scale of the positions to m, as MNE-Python's _handle_montage_units. */
std::optional<double> units_scale(const std::string& units, double meanRadius)
{
    std::string u = units;
    if (u == "auto") {
        u = meanRadius < 0.25 ? "m" : (meanRadius < 2.5 ? "dm" : (meanRadius < 25.0 ? "cm" : "mm"));
    }
    if (u == "m") {
        return 1.0;
    }
    if (u == "dm") {
        return 0.1;
    }
    if (u == "cm") {
        return 0.01;
    }
    if (u == "mm") {
        return 0.001;
    }
    return std::nullopt;
}

/** The measurement info of a data set: channels, sfreq, positions and digitization points (MNE-Python's _get_info). */
Expected<Info> info_of(const EEGStruct& eeg, const EEGLABOptions& options, const std::filesystem::path& path)
{
    const std::optional<Eigen::Index> channels = eeg.count("nbchan", 1, kMaxChannels);
    const auto nbchan = static_cast<int>(channels.value_or(0));
    const double srate = eeg.number("srate", 0.0);
    if (!(srate > 0.0) || !std::isfinite(srate) || nbchan <= 0) {
        return damaged(path, "it has no sampling rate or channels (EEG.srate, EEG.nbchan)");
    }
    const MATLABValue* chanlocs = eeg.get("chanlocs");
    const bool hasNames = chanlocs != nullptr && chanlocs->matlabClass() == MATLABClass::Struct && chanlocs->numel() > 0;
    const auto& fields = hasNames ? chanlocs->fieldNames() : std::vector<std::string>();
    const bool hasPos = hasNames && std::ranges::find(fields, "X") != fields.end() && std::ranges::find(fields, "Y") != fields.end() && std::ranges::find(fields, "Z") != fields.end();

    Info info;
    info.sfreq = static_cast<float>(srate);
    info.highpass = 0.0f;
    info.lowpass = static_cast<float>(srate / 2.0);
    std::vector<Eigen::Vector3d> positions;
    const int n = hasNames ? static_cast<int>(chanlocs->numel()) : nbchan;
    for (int i = 0; i < n; ++i) {
        std::string name = std::format("EEG {:03d}", i);
        std::string type = "eeg";
        if (hasNames) {
            name = text_of(chanlocs->field("labels", static_cast<std::size_t>(i)));
            const MATLABValue* t = chanlocs->field("type", static_cast<std::size_t>(i));
            if (t != nullptr && t->matlabClass() == MATLABClass::Char) {
                const std::string candidate = lower_trimmed(t->text());
                if (detail::channel_kind(candidate)) {
                    type = candidate;
                } else if (!candidate.empty()) {
                    Log::warning("EEGLAB: unknown channel type \"{}\" of {}, set as EEG", candidate, name);
                }
            }
            if (hasPos) {
                const double x = number_of(chanlocs->field("X", static_cast<std::size_t>(i)));
                const double y = number_of(chanlocs->field("Y", static_cast<std::size_t>(i)));
                const double z = number_of(chanlocs->field("Z", static_cast<std::size_t>(i)));
                positions.emplace_back(-y, x, z);
            }
        }
        ChannelInfo ch = detail::make_channel(name, type, i);
        ch.cal = static_cast<float>(kCal);
        const std::string upper = [&name] {
            std::string u = name;
            std::transform(u.begin(), u.end(), u.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            return u;
        }();
        const bool eog = std::ranges::find(options.eog, name) != options.eog.end() || (options.eogAuto && (upper.find("EOG") != std::string::npos || upper.find("EYE") != std::string::npos));
        if (eog) {
            ch.kind = FIFFV_EOG_CH;
            ch.chpos.coil_type = FIFFV_COIL_NONE;
        }
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    if (!hasPos) {
        return info;
    }

    // Units from the mean distance of the positions from the origin, as MNE-Python's montage_units="auto"
    double sum = 0.0;
    int count = 0;
    for (const Eigen::Vector3d& p : positions) {
        if (p.allFinite()) {
            sum += p.norm();
            ++count;
        }
    }
    double scale = 1.0;
    if (count > 0) {
        const auto s = units_scale(options.montageUnits, sum / count);
        if (!s) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("montage units \"{}\" are not m, dm, cm, mm or auto", options.montageUnits)));
        }
        scale = *s;
    }

    // Fiducials of EEG.chaninfo.nodatchans, in the same frame and unit as the channels. MNE-Python 1.13 takes
    // them as stored (EEGLAB's X anterior, Y left, in the file's unit), unlike the channels next to them.
    std::array<std::optional<Eigen::Vector3d>, 3> fiducials; // LPA, nasion, RPA (idents 1, 2, 3)
    if (const MATLABValue* chaninfo = eeg.get("chaninfo"); chaninfo != nullptr && chaninfo->matlabClass() == MATLABClass::Struct) {
        if (const MATLABValue* nodat = chaninfo->field("nodatchans"); nodat != nullptr && nodat->matlabClass() == MATLABClass::Struct) {
            for (std::size_t k = 0; k < nodat->numel(); ++k) {
                if (text_of(nodat->field("type", k)) != "FID") {
                    continue;
                }
                const Eigen::Vector3d p(-number_of(nodat->field("Y", k)), number_of(nodat->field("X", k)), number_of(nodat->field("Z", k)));
                const std::string description = text_of(nodat->field("description", k));
                if (description == "Left periauricular point") {
                    fiducials[0] = p * scale;
                } else if (description == "Nasion") {
                    fiducials[1] = p * scale;
                } else if (description == "Right periauricular point") {
                    fiducials[2] = p * scale;
                }
            }
        }
    }

    std::vector<DigPoint> eegPoints;
    double radius = 0.0;
    int nRadius = 0;
    for (std::size_t i = 0; i < info.chs.size(); ++i) {
        ChannelInfo& ch = info.chs[i];
        if (!positioned(ch)) {
            continue;
        }
        const Eigen::Vector3d p = positions[i] * scale;
        DigPoint d;
        d.kind = FIFFV_POINT_EEG;
        d.ident = static_cast<std::int32_t>(i + 1);
        d.coord_frame = FIFFV_COORD_HEAD;
        for (int k = 0; k < 3; ++k) {
            d.r[k] = static_cast<float>(p[k]);
        }
        eegPoints.push_back(d);
        if (p.allFinite()) {
            ch.chpos.r0 = p.cast<float>();
            ch.chpos.ex.setZero();
            ch.eeg_loc.col(0) = ch.chpos.r0;
            radius += p.norm();
            ++nRadius;
        }
    }
    // Missing fiducials on the mean radius of the head points, as MNE-Python's _ensure_fiducials_head
    const std::array<Eigen::Vector3d, 3> directions{Eigen::Vector3d(-1, 0, 0), Eigen::Vector3d(0, 1, 0), Eigen::Vector3d(1, 0, 0)};
    for (int k = 0; k < 3; ++k) {
        if (!fiducials[k] && nRadius > 0) {
            fiducials[k] = directions[k] * (radius / nRadius);
        }
        if (fiducials[k]) {
            DigPoint d;
            d.kind = FIFFV_POINT_CARDINAL;
            d.ident = k + 1;
            d.coord_frame = FIFFV_COORD_HEAD;
            for (int j = 0; j < 3; ++j) {
                d.r[j] = static_cast<float>((*fiducials[k])[j]);
            }
            info.dig.push_back(d);
        }
    }
    for (const DigPoint& d : eegPoints) {
        info.dig.push_back(d);
    }
    return info;
}

/** The events of EEG.event as annotations, as MNE-Python's _read_annotations_eeglab. */
Annotations annotations_of(const EEGStruct& eeg, double srate)
{
    Annotations annotations;
    const MATLABValue* events = eeg.get("event");
    if (events == nullptr || events->matlabClass() != MATLABClass::Struct) {
        return annotations;
    }
    const auto& fields = events->fieldNames();
    const bool hasDuration = std::ranges::find(fields, "duration") != fields.end();
    int dropped = 0;
    for (std::size_t i = 0; i < events->numel(); ++i) {
        const double latency = number_of(events->field("latency", i));
        if (std::isnan(latency)) {
            ++dropped;
            continue;
        }
        const double duration = hasDuration ? number_of(events->field("duration", i)) : 0.0;
        annotations.append((latency - 1.0) / srate, duration / srate, text_of(events->field("type", i)));
    }
    if (dropped > 0) {
        Log::warning("EEGLAB: {} events have an onset that is NaN; they are dropped from the annotations", dropped);
    }
    return annotations;
}

/** The .fdt file a data set names, as MNE-Python's _check_eeglab_fname. */
Expected<std::filesystem::path> fdt_of(const std::filesystem::path& set, const std::string& name)
{
    const std::filesystem::path given = set.parent_path() / path_from_utf8(name);
    std::error_code ec;
    if (std::filesystem::exists(given, ec)) {
        return given;
    }
    std::filesystem::path sibling = set;
    sibling.replace_extension(".fdt");
    if (std::filesystem::exists(sibling, ec)) {
        Log::warning("EEGLAB: EEG.data names {}, which is missing; reading {}", name, utf8_from_path(sibling.filename()));
        return sibling;
    }
    return std::unexpected(Error(ErrorCode::Io, std::format("could not find the .fdt data file, tried {} and {}", utf8_from_path(given), utf8_from_path(sibling))));
}

Expected<EEGStruct> load_set(const std::filesystem::path& path)
{
    auto variables = read_mat_v73(path);
    if (!variables) {
        if (variables.error().code == ErrorCode::Unsupported) {
            return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} is an EEGLAB file before MATLAB v7.3 (MAT v5), which MNE-CPP does not read yet; resave it in EEGLAB with the v7.3 option", utf8_from_path(path.filename()))));
        }
        return std::unexpected(variables.error());
    }
    for (const auto& [name, value] : *variables) {
        if (name == "ALLEEG") {
            return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} holds an ALLEEG array", utf8_from_path(path.filename()))));
        }
    }
    return EEGStruct(*std::move(variables));
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EEGLABReader::EEGLABReader() = default;

EEGLABReader::~EEGLABReader() = default;

//=============================================================================================================

Expected<void> EEGLABReader::load(const std::filesystem::path& path, const EEGLABOptions& options)
{
    auto eeg = load_set(path);
    if (!eeg) {
        return std::unexpected(eeg.error());
    }
    if (eeg->count("trials", 1, kMaxSamples) != 1) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} holds {} trials; read it with read_epochs_eeglab", utf8_from_path(path.filename()), eeg->number("trials", 1))));
    }
    auto info = info_of(*eeg, options, path);
    if (!info) {
        return std::unexpected(info.error());
    }
    const auto nbchan = static_cast<Eigen::Index>(info->chs.size());
    // The samples are counted in a long (32 bits on Windows)
    const std::optional<Eigen::Index> samples = eeg->count("pnts", 1, std::min(kMaxSamples, static_cast<double>(std::numeric_limits<long>::max())));
    if (!samples) {
        return damaged(path, "EEG.pnts is not a number of samples");
    }
    const auto pnts = static_cast<long>(*samples);
    const MATLABValue* data = eeg->get("data");
    if (data == nullptr) {
        return damaged(path, "it has no EEG.data");
    }
    m_data.resize(0, 0);
    m_fdt.clear();
    if (data->matlabClass() == MATLABClass::Char) {
        auto fdt = fdt_of(path, data->text());
        if (!fdt) {
            return std::unexpected(fdt.error());
        }
        m_fdt = *std::move(fdt);
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(m_fdt, ec);
        if (ec || bytes < static_cast<std::uintmax_t>(nbchan) * static_cast<std::uintmax_t>(pnts) * 4U) {
            return damaged(m_fdt, std::format("it holds fewer than {} x {} samples", nbchan, pnts));
        }
    } else {
        if (!data->isNumeric() || data->dims().size() < 2 || data->dims()[0] != static_cast<std::uint64_t>(nbchan) || data->numbers().size() / static_cast<std::size_t>(nbchan) != static_cast<std::size_t>(pnts) || data->numbers().size() % static_cast<std::size_t>(nbchan) != 0) {
            return damaged(path, std::format("EEG.data is not {} channels x {} samples", nbchan, pnts));
        }
        m_data = Eigen::Map<const Eigen::MatrixXd>(data->numbers().data(), nbchan, pnts) * kCal;
    }
    m_info = *std::move(info);
    m_info.filename = utf8_from_path(path);
    m_samples = pnts;
    const double srate = eeg->number("srate", 1.0);
    m_annotations = detail::crop_annotations_as_set(annotations_of(*eeg, srate), static_cast<double>(pnts) / srate);
    m_loaded = true;
    return {};
}

//=============================================================================================================

bool EEGLABReader::open(const std::filesystem::path& path)
{
    if (m_loaded && m_info.filename == utf8_from_path(path)) {
        return true;
    }
    auto loaded = load(path, {});
    if (!loaded) {
        Log::warning("{}", loaded.error().what());
    }
    return loaded.has_value();
}

//=============================================================================================================

Info EEGLABReader::info() const
{
    return m_info;
}

//=============================================================================================================

Eigen::MatrixXd EEGLABReader::read_raw_segment_double(long first, long last) const
{
    if (first < 0 || last > m_samples || first >= last) {
        return {};
    }
    const auto nbchan = static_cast<Eigen::Index>(m_info.chs.size());
    if (m_fdt.empty()) {
        return m_data.middleCols(first, last - first);
    }
    // float32, the channels of a sample one after another
    std::ifstream in(m_fdt, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(first) * nbchan * 4);
    std::vector<float> values(static_cast<std::size_t>((last - first) * nbchan));
    if (!in.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(values.size() * 4))) {
        return {};
    }
    Eigen::MatrixXd out(nbchan, last - first);
    for (Eigen::Index s = 0; s < out.cols(); ++s) {
        for (Eigen::Index c = 0; c < nbchan; ++c) {
            out(c, s) = static_cast<double>(values[static_cast<std::size_t>(s * nbchan + c)]) * kCal;
        }
    }
    return out;
}

//=============================================================================================================

Eigen::MatrixXf EEGLABReader::read_raw_segment(long first, long last) const
{
    return read_raw_segment_double(first, last).cast<float>();
}

//=============================================================================================================

long EEGLABReader::sample_count() const
{
    return m_samples;
}

//=============================================================================================================

float EEGLABReader::sfreq() const
{
    return m_info.sfreq;
}

//=============================================================================================================

int EEGLABReader::channel_count() const
{
    return static_cast<int>(m_info.chs.size());
}

//=============================================================================================================

std::string_view EEGLABReader::format_name() const
{
    return "EEGLAB";
}

//=============================================================================================================

bool EEGLABReader::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".set");
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Raw> mne::read_raw_eeglab(const std::filesystem::path& path, const EEGLABOptions& options)
{
    auto reader = std::make_unique<EEGLABReader>();
    if (auto loaded = reader->load(path, options); !loaded) {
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

Expected<EEGLABEpochs> mne::read_epochs_eeglab(const std::filesystem::path& path, const EEGLABOptions& options)
{
    auto eeg = load_set(path);
    if (!eeg) {
        return std::unexpected(eeg.error());
    }
    const Eigen::Index trials = eeg->count("trials", 1, kMaxSamples).value_or(0);
    if (trials <= 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{} holds no epochs (trials < 2); read it with read_raw_eeglab", utf8_from_path(path.filename()))));
    }
    auto info = info_of(*eeg, options, path);
    if (!info) {
        return std::unexpected(info.error());
    }
    const auto nbchan = static_cast<Eigen::Index>(info->chs.size());
    const Eigen::Index pnts = eeg->count("pnts", 1, kMaxSamples).value_or(0);
    const double srate = eeg->number("srate", 1.0);
    // The data before anything is sized from the counts: they must describe what the file holds
    const MATLABValue* data = eeg->get("data");
    if (data == nullptr) {
        return damaged(path, "it has no EEG.data");
    }
    const auto perTrial = static_cast<std::uint64_t>(nbchan) * static_cast<std::uint64_t>(pnts);
    if (pnts < 1 || perTrial > std::numeric_limits<std::uint64_t>::max() / 4 / static_cast<std::uint64_t>(trials)) {
        return damaged(path, std::format("EEG.data is not {} x {} x {}", nbchan, pnts, trials));
    }
    const std::uint64_t total = perTrial * static_cast<std::uint64_t>(trials);
    std::optional<std::filesystem::path> fdt;
    if (data->matlabClass() == MATLABClass::Char) {
        auto found = fdt_of(path, data->text());
        if (!found) {
            return std::unexpected(found.error());
        }
        std::error_code ec;
        if (std::filesystem::file_size(*found, ec) < total * 4 || ec) {
            return damaged(*found, std::format("it holds fewer than {} x {} x {} samples", nbchan, pnts, trials));
        }
        fdt = *std::move(found);
    } else if (!data->isNumeric() || data->numbers().size() != total) {
        return damaged(path, std::format("EEG.data is not {} x {} x {}", nbchan, pnts, trials));
    }

    // The events of the epochs, as EpochsEEGLAB: the event types of an epoch joined with "/", the latency of its
    // first event, ids in the order the names appear
    EEGLABEpochs out;
    const MATLABValue* epochs = eeg->get("epoch");
    const MATLABValue* events = eeg->get("event");
    out.events.resize(trials, 3);
    std::vector<std::string> names;
    std::vector<double> latencies;
    if (epochs == nullptr || events == nullptr || epochs->matlabClass() != MATLABClass::Struct || events->matlabClass() != MATLABClass::Struct || epochs->numel() == 0 || events->numel() == 0) {
        Log::warning("EEGLAB: the file has no event information; all epochs get the event 'unknown'");
        out.eventId = {{"unknown", 1}};
        for (Eigen::Index i = 0; i < trials; ++i) {
            out.events.row(i) << static_cast<int>(i), 0, 1;
        }
    } else {
        std::size_t eventIndex = 0;
        for (std::size_t e = 0; e < epochs->numel(); ++e) {
            const MATLABValue* type = epochs->field("eventtype", e);
            std::vector<std::string> types;
            if (type != nullptr && type->matlabClass() == MATLABClass::Cell) {
                for (const MATLABValue& t : type->cells()) {
                    types.push_back(text_of(&t));
                }
            } else {
                types.push_back(text_of(type));
            }
            std::string name;
            for (std::size_t k = 0; k < types.size(); ++k) {
                name += (k == 0 ? "" : "/") + types[k];
            }
            names.push_back(name);
            latencies.push_back(number_of(events->field("latency", eventIndex)) - 1.0);
            eventIndex += std::max<std::size_t>(types.size(), 1);
            if (std::ranges::none_of(out.eventId, [&name](const auto& id) { return id.first == name; })) {
                out.eventId.emplace_back(name, static_cast<int>(out.eventId.size()) + 1);
            }
        }
        if (static_cast<Eigen::Index>(names.size()) != trials) {
            return damaged(path, std::format("EEG.epoch has {} entries for {} trials", names.size(), trials));
        }
        auto idOf = [&out](const std::string& name) {
            return std::ranges::find_if(out.eventId, [&name](const auto& id) { return id.first == name; })->second;
        };
        for (Eigen::Index i = 0; i < trials; ++i) {
            const auto k = static_cast<std::size_t>(i);
            const int previous = i > 0 && latencies[k] - latencies[k - 1] == 1.0 ? idOf(names[k - 1]) : 0;
            // numpy's assignment of a float to an int array truncates toward zero; NaN and values beyond an int have
            // no such value (the cast would be undefined)
            if (!(std::abs(latencies[k]) < 2147483648.0)) {
                return damaged(path, std::format("the latency of epoch {} is not a sample", i + 1));
            }
            out.events.row(i) << static_cast<int>(latencies[k]), previous, idOf(names[k]);
        }
    }

    // The data: channels x samples x trials, column-major
    std::vector<double> values;
    if (fdt) {
        std::ifstream in(*fdt, std::ios::binary);
        std::vector<float> floats(static_cast<std::size_t>(total));
        if (!in.read(reinterpret_cast<char*>(floats.data()), static_cast<std::streamsize>(total * 4))) {
            return damaged(*fdt, std::format("it holds fewer than {} x {} x {} samples", nbchan, pnts, trials));
        }
        values.assign(floats.begin(), floats.end());
    } else {
        values = data->numbers();
    }
    const double xmin = eeg->number("xmin", 0.0);
    const double first = std::round(xmin * srate);
    out.times.resize(pnts);
    for (Eigen::Index s = 0; s < pnts; ++s) {
        out.times[s] = (first + static_cast<double>(s)) / srate;
    }
    for (Eigen::Index t = 0; t < trials; ++t) {
        auto epoch = std::make_shared<EpochData>();
        epoch->data.resize(nbchan, pnts);
        for (Eigen::Index s = 0; s < pnts; ++s) {
            for (Eigen::Index c = 0; c < nbchan; ++c) {
                epoch->data(c, s) = values[static_cast<std::size_t>(c + nbchan * (s + pnts * t))] * kCal;
            }
        }
        epoch->event = out.events(t, 2);
        epoch->eventSample = out.events(t, 0);
        epoch->tmin = out.times[0];
        epoch->tmax = out.times[pnts - 1];
        out.epochs.push_back(std::move(epoch));
        out.epochs.selection.push_back(static_cast<int>(t));
    }
    out.epochs.drop_log.assign(static_cast<std::size_t>(trials), {});
    out.info = *std::move(info);
    out.info.filename = utf8_from_path(path);
    return out;
}
