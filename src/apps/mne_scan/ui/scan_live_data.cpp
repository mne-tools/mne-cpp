//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_live_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Live streams read from display rings and published results decoded from CBOR.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_live_data.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <complex>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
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

/** @return A float64 little-endian, column-major matrix of a CBOR byte string. */
Eigen::MatrixXd matrix_of(const CBORValue& bytes, std::int64_t rows, std::int64_t cols)
{
    const CborByteArray& data = bytes.to_byte_array();
    if (rows <= 0 || cols <= 0 || data.size() != static_cast<std::size_t>(rows * cols) * sizeof(double)) {
        return {};
    }
    Eigen::MatrixXd matrix(rows, cols);
    std::memcpy(matrix.data(), data.data(), data.size());
    return matrix;
}

/** @return A float64 vector of a CBOR byte string. */
Eigen::VectorXd vector_of(const CBORValue& bytes)
{
    const CborByteArray& data = bytes.to_byte_array();
    Eigen::VectorXd vector(static_cast<Eigen::Index>(data.size() / sizeof(double)));
    if (vector.size() > 0) {
        std::memcpy(vector.data(), data.data(), static_cast<std::size_t>(vector.size()) * sizeof(double));
    }
    return vector;
}

std::vector<std::string> strings_of(const CBORValue& value)
{
    std::vector<std::string> list;
    const CBORArray& array = value.to_array();
    list.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        list.emplace_back(array.at(i).to_string());
    }
    return list;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

ScanChannelType mne::scan_channel_type(std::string_view type)
{
    static constexpr std::array<std::pair<std::string_view, ScanChannelType>, 11> kTypes = {
        std::pair{"grad", ScanChannelType::Grad}, std::pair{"mag", ScanChannelType::Mag}, std::pair{"eeg", ScanChannelType::EEG},
        std::pair{"eog", ScanChannelType::EOG}, std::pair{"ecg", ScanChannelType::ECG}, std::pair{"emg", ScanChannelType::EMG},
        std::pair{"stim", ScanChannelType::Stim}, std::pair{"hbo", ScanChannelType::HbO}, std::pair{"hbr", ScanChannelType::HbR},
        std::pair{"fnirs", ScanChannelType::FNIRS}, std::pair{"voxel", ScanChannelType::Voxel}};
    const auto it = std::ranges::find(kTypes, type, &std::pair<std::string_view, ScanChannelType>::first);
    return it == kTypes.end() ? ScanChannelType::Misc : it->second;
}

//=============================================================================================================

viz::Theme::TraceType mne::scan_trace_type(ScanChannelType type)
{
    switch (type) {
        case ScanChannelType::Grad:
            return viz::Theme::TraceType::MEGGradiometer;
        case ScanChannelType::Mag:
            return viz::Theme::TraceType::MEGMagnetometer;
        case ScanChannelType::EEG:
            return viz::Theme::TraceType::EEG;
        case ScanChannelType::EOG:
            return viz::Theme::TraceType::EOG;
        case ScanChannelType::ECG:
            return viz::Theme::TraceType::ECG;
        case ScanChannelType::EMG:
            return viz::Theme::TraceType::EMG;
        case ScanChannelType::Stim:
            return viz::Theme::TraceType::Stimulus;
        case ScanChannelType::HbO:
            return viz::Theme::TraceType::HbO;
        case ScanChannelType::HbR:
            return viz::Theme::TraceType::HbR;
        case ScanChannelType::FNIRS:
        case ScanChannelType::Voxel:
        case ScanChannelType::Misc:
            break;
    }
    return viz::Theme::TraceType::Misc;
}

//=============================================================================================================

double mne::scan_default_scale(ScanChannelType type)
{
    switch (type) {
        case ScanChannelType::Grad:
            return 6.0e-11;
        case ScanChannelType::Mag:
            return 2.5e-12;
        case ScanChannelType::EEG:
            return 6.0e-5;
        case ScanChannelType::EOG:
            return 1.5e-4;
        case ScanChannelType::ECG:
            return 5.0e-4;
        case ScanChannelType::EMG:
            return 1.0e-3;
        case ScanChannelType::HbO:
        case ScanChannelType::HbR:
            return 4.0e-6;
        case ScanChannelType::Stim:
        case ScanChannelType::FNIRS:
        case ScanChannelType::Voxel:
        case ScanChannelType::Misc:
            break;
    }
    return 1.0;
}

//=============================================================================================================

std::string mne::scan_amplitude_text(ScanChannelType type, double value)
{
    switch (type) {
        case ScanChannelType::Grad:
            return std::format("{:.0f} fT/cm", value * 1e13);
        case ScanChannelType::Mag:
            return value < 1e-12 ? std::format("{:.0f} fT", value * 1e15) : std::format("{:.1f} pT", value * 1e12);
        case ScanChannelType::EEG:
        case ScanChannelType::EOG:
        case ScanChannelType::ECG:
        case ScanChannelType::EMG:
            return value < 1e-3 ? std::format("{:.0f} \xC2\xB5V", value * 1e6) : std::format("{:.1f} mV", value * 1e3);
        case ScanChannelType::HbO:
        case ScanChannelType::HbR:
            return std::format("{:.1f} \xC2\xB5M", value * 1e6);
        case ScanChannelType::Stim:
        case ScanChannelType::FNIRS:
        case ScanChannelType::Voxel:
        case ScanChannelType::Misc:
            break;
    }
    return std::format("{:.3g}", value);
}

//=============================================================================================================

std::optional<ScanResultData> mne::decode_scan_result(const JSONObject& result)
{
    if (result["encoding"].to_string() != "cbor") {
        return std::nullopt;
    }
    const std::optional<std::vector<std::byte>> bytes = from_base64(result["data"].to_string());
    if (!bytes) {
        return std::nullopt;
    }
    CBORParseError error;
    const CBORValue value = CBORValue::from_cbor(*bytes, &error);
    if (!value.is_map()) {
        return std::nullopt;
    }
    const CBORMap& map = value.to_map();
    ScanResultData data;
    data.node = std::string(result["node"].to_string());
    data.name = std::string(result["name"].to_string());
    data.kind = std::string(map["kind"].to_string());
    data.channels = strings_of(map["channels"]);
    if (data.kind == "evoked") {
        const CBORArray& list = map["evoked"].to_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const CBORValue& response = list.at(i);
            ScanEvokedResponse evoked;
            evoked.comment = std::string(response["comment"].to_string());
            evoked.nave = static_cast<int>(response["nave"].to_integer());
            evoked.tmin = response["tmin"].to_double();
            evoked.sfreq = response["sfreq"].to_double();
            evoked.data = matrix_of(response["data"], response["rows"].to_integer(), response["cols"].to_integer());
            data.evoked.push_back(std::move(evoked));
        }
    } else if (data.kind == "head_position") {
        data.transform = matrix_of(map["dev_head_t"], 4, 4);
        data.values = vector_of(map["gof"]);
        data.errors = vector_of(map["errors"]);
    } else {
        const std::int64_t rows = map["rows"].to_integer();
        const std::int64_t cols = map["cols"].to_integer();
        data.matrix = matrix_of(map["data"], rows, cols);
        const Eigen::MatrixXd real = matrix_of(map["real"], rows, cols);
        const Eigen::MatrixXd imag = matrix_of(map["imag"], rows, cols);
        if (real.size() > 0 && imag.size() == real.size()) {
            data.image = real.cast<std::complex<double>>() + std::complex<double>(0.0, 1.0) * imag.cast<std::complex<double>>();
        }
        if (data.kind == "estimate") {
            data.course = vector_of(map["course"]);
            data.largest = vector_of(map["largest"]);
        }
    }
    for (const char* key : {"version", "movement", "rotation", "large_movement", "movement_threshold_mm", "rotation_threshold_deg", "completed_fits", "skipped_fits", "frame", "lines", "complete", "nave", "nfree", "trial", "sample", "time", "tmin", "sfreq", "source"}) {
        const CBORValue& member = map[key];
        if (member.is_double()) {
            data.scalars.insert(key, member.to_double());
        } else if (member.is_integer()) {
            data.scalars.insert(key, member.to_integer());
        } else if (member.is_bool()) {
            data.scalars.insert(key, member.to_bool());
        }
    }
    return data;
}

//=============================================================================================================

Eigen::Index ScanSourceSpace::sources() const
{
    Eigen::Index count = 0;
    for (const Hemisphere& hemisphere : hemispheres) {
        count += hemisphere.nuse;
    }
    return count;
}

//=============================================================================================================

std::optional<ScanSourceSpace> mne::decode_scan_source_space(const JSONObject& result)
{
    if (result["encoding"].to_string() != "cbor") {
        return std::nullopt;
    }
    const std::optional<std::vector<std::byte>> bytes = from_base64(result["data"].to_string());
    if (!bytes) {
        return std::nullopt;
    }
    CBORParseError error;
    const CBORValue value = CBORValue::from_cbor(*bytes, &error);
    if (!value.is_map()) {
        return std::nullopt;
    }
    // int32 and float32 little-endian, as many as the byte string holds
    const auto copy = [](const CBORValue& member, void* target, std::size_t size) {
        const CborByteArray& data = member.to_byte_array();
        if (data.size() != size) {
            return false;
        }
        if (size > 0) {
            std::memcpy(target, data.data(), size);
        }
        return true;
    };
    ScanSourceSpace space;
    space.subject = std::string(value["subject"].to_string());
    const CBORArray& list = value["hemispheres"].to_array();
    for (std::size_t i = 0; i < list.size(); ++i) {
        const CBORValue& entry = list.at(i);
        ScanSourceSpace::Hemisphere hemisphere;
        hemisphere.hemi = static_cast<int>(entry["hemi"].to_integer());
        hemisphere.volume = entry["volume"].to_bool(false);
        hemisphere.np = static_cast<int>(entry["np"].to_integer());
        hemisphere.nuse = static_cast<int>(entry["nuse"].to_integer());
        const auto count = static_cast<Eigen::Index>(entry["vertices"].to_byte_array().size() / sizeof(std::int32_t));
        const auto triangles = static_cast<Eigen::Index>(entry["triangles"].to_byte_array().size() / (3 * sizeof(std::int32_t)));
        hemisphere.vertices.resize(count);
        Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> positions(count, 3);
        Eigen::Matrix<int, Eigen::Dynamic, 3, Eigen::RowMajor> corners(triangles, 3);
        if (count == 0 || hemisphere.nuse <= 0 || hemisphere.nuse > count || !copy(entry["vertices"], hemisphere.vertices.data(), static_cast<std::size_t>(count) * sizeof(std::int32_t)) ||
            !copy(entry["positions"], positions.data(), static_cast<std::size_t>(count) * 3 * sizeof(float)) ||
            !copy(entry["triangles"], corners.data(), static_cast<std::size_t>(triangles) * 3 * sizeof(std::int32_t))) {
            return std::nullopt;
        }
        if ((corners.size() > 0 && (corners.minCoeff() < 0 || corners.maxCoeff() >= count)) || hemisphere.vertices.minCoeff() < 0 || hemisphere.vertices.maxCoeff() >= hemisphere.np) {
            return std::nullopt;
        }
        hemisphere.positions = positions;
        hemisphere.triangles = corners;
        space.hemispheres.push_back(std::move(hemisphere));
    }
    if (space.hemispheres.empty()) {
        return std::nullopt;
    }
    return space;
}

//=============================================================================================================

std::vector<viz::Point> mne::scan_head_plane(const std::vector<Eigen::Vector3f>& positions)
{
    Eigen::Vector3f center = Eigen::Vector3f::Zero();
    for (const Eigen::Vector3f& p : positions) {
        center += p;
    }
    center /= static_cast<float>(std::max<std::size_t>(1, positions.size()));
    center.z() -= 0.04f;
    std::vector<viz::Point> plane;
    plane.reserve(positions.size());
    for (const Eigen::Vector3f& p : positions) {
        const Eigen::Vector3f d = (p - center).normalized();
        const double theta = std::acos(std::clamp(static_cast<double>(d.z()), -1.0, 1.0));
        const double phi = std::atan2(static_cast<double>(d.y()), static_cast<double>(d.x()));
        plane.push_back({theta * std::cos(phi), theta * std::sin(phi)});
    }
    return plane;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void ScanStreamData::configure(std::string node, const JSONObject& info, double seconds)
{
    m_node = std::move(node);
    m_sfreq = info["sfreq"].to_double(0.0);
    m_decimation = std::max(1.0, info["decimation"].to_double(1.0));
    m_channels.clear();
    const JSONArray& channels = info["channels"].to_array();
    m_channels.reserve(channels.size());
    for (const JSONValue& value : channels) {
        ScanChannel channel;
        channel.name = std::string(value["name"].to_string());
        channel.type = scan_channel_type(value["type"].to_string());
        channel.index = value["index"].to_int(static_cast<int>(m_channels.size()));
        channel.bad = value["bad"].to_bool(false);
        const JSONArray& loc = value["loc"].to_array();
        if (loc.size() >= 3) {
            channel.position = Eigen::Vector3f(static_cast<float>(loc.at(0).to_double()), static_cast<float>(loc.at(1).to_double()), static_cast<float>(loc.at(2).to_double()));
            channel.has_position = channel.position.norm() > 1e-6f;
        }
        const auto vector_at = [&](std::size_t first) {
            return Eigen::Vector3f(static_cast<float>(loc.at(first).to_double()), static_cast<float>(loc.at(first + 1).to_double()), static_cast<float>(loc.at(first + 2).to_double()));
        };
        if (loc.size() >= 9) {
            channel.source = vector_at(3);
            channel.detector = vector_at(6);
        }
        m_channels.push_back(std::move(channel));
    }
    const JSONObject geometry = info["geometry"].to_object(JSONObject());
    m_geometry.kind = std::string(geometry["kind"].to_string("none"));
    const JSONArray& shape = geometry["shape"].to_array();
    for (std::size_t i = 0; i < 3 && i < shape.size(); ++i) {
        m_geometry.shape.at(i) = shape.at(i).to_int();
    }
    const JSONArray& voxel = geometry["voxel_size"].to_array();
    for (std::size_t i = 0; i < 3 && i < voxel.size(); ++i) {
        m_geometry.voxel_size.at(i) = voxel.at(i).to_double();
    }
    // Image streams keep a few frames, sensor streams the seconds asked for
    const bool image = m_geometry.kind == "image" || m_geometry.kind == "volume";
    m_capacity = image ? 4 : std::max<std::int64_t>(16, std::llround(std::max(1.0, m_sfreq) * seconds));
    m_history.assign(m_channels.size() * static_cast<std::size_t>(m_capacity), 0.f);
    m_frames = 0;
    m_lastSample = 0;
    m_triggers.clear();
    m_pending.clear();
    m_triggerFrames = std::max<std::int64_t>(m_capacity, std::llround(std::max(1.0, m_sfreq) * 60.0));
    m_stim = index_of("STI 014");
    if (m_stim < 0) {
        m_stim = first_of(ScanChannelType::Stim);
    }
    m_lastStim = 0.f;
    ++m_revision;
}

//=============================================================================================================

void ScanStreamData::attach(std::shared_ptr<DisplayRing> ring)
{
    m_ring = std::move(ring);
}

//=============================================================================================================

void ScanStreamData::store(const double* frame, std::uint64_t sample)
{
    const std::size_t channels = m_channels.size();
    const std::size_t slot = static_cast<std::size_t>(m_frames % m_capacity) * channels;
    for (std::size_t c = 0; c < channels; ++c) {
        m_history[slot + c] = static_cast<float>(frame[c]);
    }
    if (m_stim >= 0) {
        const auto v = static_cast<float>(frame[m_stim]);
        if (v > 0.f && m_lastStim <= 0.f) {
            m_triggers.push_back(Trigger{m_frames, static_cast<int>(std::lround(v)), 0});
        }
        m_lastStim = v;
    }
    while (!m_pending.empty() && m_pending.front().sample <= static_cast<std::int64_t>(sample)) {
        place_trigger(m_pending.front(), m_frames, sample);
        m_pending.pop_front();
    }
    m_lastSample = sample;
    ++m_frames;
}

//=============================================================================================================

void ScanStreamData::place_trigger(const PendingTrigger& trigger, std::int64_t frame, std::uint64_t sample)
{
    // The frame of the trigger's sample, counted back from a frame whose sample is known
    const auto back = std::llround(static_cast<double>(static_cast<std::int64_t>(sample) - trigger.sample) / m_decimation);
    const Trigger placed{frame - back, trigger.code, std::llround(static_cast<double>(trigger.duration) / m_decimation)};
    if (placed.frame < m_frames - m_triggerFrames) {
        return;
    }
    const auto at = std::ranges::upper_bound(m_triggers, placed.frame, std::less<>(), &Trigger::frame);
    m_triggers.insert(at, placed);
}

//=============================================================================================================

void ScanStreamData::add_trigger(std::int64_t sample, int code, std::int64_t duration)
{
    if (m_capacity == 0) {
        return;
    }
    const PendingTrigger trigger{sample, code, duration};
    if (m_frames > 0 && sample <= static_cast<std::int64_t>(m_lastSample)) {
        place_trigger(trigger, m_frames - 1, m_lastSample);
        ++m_revision;
        return;
    }
    const auto at = std::ranges::upper_bound(m_pending, sample, std::less<>(), &PendingTrigger::sample);
    m_pending.insert(at, trigger);
}

//=============================================================================================================

void ScanStreamData::drop_old_triggers()
{
    while (!m_triggers.empty() && m_triggers.front().frame < m_frames - m_triggerFrames) {
        m_triggers.pop_front();
    }
}

//=============================================================================================================

void ScanStreamData::append(const Eigen::MatrixXd& frames)
{
    if (frames.rows() != static_cast<Eigen::Index>(m_channels.size()) || m_capacity == 0) {
        return;
    }
    for (Eigen::Index f = 0; f < frames.cols(); ++f) {
        store(frames.col(f).data(), m_lastSample + static_cast<std::uint64_t>(m_decimation));
    }
    drop_old_triggers();
    ++m_revision;
}

//=============================================================================================================

std::size_t ScanStreamData::pull()
{
    if (!m_ring || m_capacity == 0 || m_ring->channels() != static_cast<Eigen::Index>(m_channels.size())) {
        return 0;
    }
    const Eigen::Index chunk = 256;
    const auto channels = static_cast<std::size_t>(m_ring->channels());
    m_readBuffer.resize(channels * static_cast<std::size_t>(chunk));
    m_readSamples.resize(static_cast<std::size_t>(chunk));
    std::size_t total = 0;
    for (;;) {
        const Eigen::Index got = m_ring->read(m_readBuffer.data(), m_readSamples.data(), chunk);
        if (got <= 0) {
            break;
        }
        for (Eigen::Index f = 0; f < got; ++f) {
            store(m_readBuffer.data() + static_cast<std::size_t>(f) * channels, m_readSamples[static_cast<std::size_t>(f)]);
        }
        total += static_cast<std::size_t>(got);
        if (got < chunk) {
            break;
        }
    }
    if (total > 0) {
        drop_old_triggers();
        ++m_revision;
    }
    return total;
}

//=============================================================================================================

float ScanStreamData::value(int channel, std::int64_t frame) const
{
    if (channel < 0 || channel >= static_cast<int>(m_channels.size()) || frame < oldest() || frame >= m_frames) {
        return 0.f;
    }
    return m_history[static_cast<std::size_t>(frame % m_capacity) * m_channels.size() + static_cast<std::size_t>(channel)];
}

//=============================================================================================================

double ScanStreamData::time_of(std::int64_t frame) const
{
    if (m_sfreq <= 0.0) {
        return 0.0;
    }
    const double newest = static_cast<double>(m_lastSample) / (m_sfreq * m_decimation);
    return newest - static_cast<double>(m_frames - 1 - frame) / m_sfreq;
}

//=============================================================================================================

std::uint64_t ScanStreamData::overruns() const
{
    return m_ring ? m_ring->overruns() : 0;
}

//=============================================================================================================

int ScanStreamData::first_of(ScanChannelType type) const
{
    const auto it = std::ranges::find(m_channels, type, &ScanChannel::type);
    return it == m_channels.end() ? -1 : static_cast<int>(std::distance(m_channels.begin(), it));
}

//=============================================================================================================

int ScanStreamData::index_of(std::string_view name) const
{
    const auto it = std::ranges::find(m_channels, name, &ScanChannel::name);
    return it == m_channels.end() ? -1 : static_cast<int>(std::distance(m_channels.begin(), it));
}
