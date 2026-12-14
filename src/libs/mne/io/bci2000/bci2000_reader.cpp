//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bci2000_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of BCI2000Reader and read_raw_bci2k().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bci2000_reader.h"

#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXf;

namespace
{

//=============================================================================================================
/**
 * The whitespace-separated words of a line.
 */
std::vector<std::string> words_of(std::string_view line)
{
    std::vector<std::string> words;
    std::istringstream in{std::string(line)};
    for (std::string word; in >> word;) {
        words.push_back(word);
    }
    return words;
}

//=============================================================================================================
/**
 * A BCI2000 parameter value decoded: %20 and the other %xx escapes; "%" alone is an empty value.
 */
std::string decoded(const std::string& value)
{
    if (value == "%") {
        return {};
    }
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size() && std::isxdigit(static_cast<unsigned char>(value[i + 1])) && std::isxdigit(static_cast<unsigned char>(value[i + 2]))) {
            out += static_cast<char>(std::stoi(value.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += value[i];
        }
    }
    return out;
}

//=============================================================================================================
/**
 * The number at the start of a BCI2000 value and its unit, e.g. "0.1muV" -> (0.1, "muV"), "256Hz" -> (256, "Hz").
 */
std::optional<std::pair<double, std::string>> number_with_unit(const std::string& value)
{
    std::size_t end = 0;
    while (end < value.size() && (std::isdigit(static_cast<unsigned char>(value[end])) || std::strchr("+-.eE", value[end]) != nullptr)) {
        // An e is an exponent only when a digit or sign follows it
        if ((value[end] == 'e' || value[end] == 'E') && !(end + 1 < value.size() && (std::isdigit(static_cast<unsigned char>(value[end + 1])) || value[end + 1] == '+' || value[end + 1] == '-'))) {
            break;
        }
        ++end;
    }
    const std::optional<double> number = mne::to_double(std::string_view(value).substr(0, end));
    if (!number) {
        return std::nullopt;
    }
    return std::pair{*number, value.substr(end)};
}

//=============================================================================================================
/**
 * Volts per unit of a BCI2000 gain unit; BCI2000 gains without a unit are in microvolts.
 */
std::optional<double> volts_per(std::string_view unit)
{
    if (unit.empty() || unit == "muV" || unit == "uV" || unit == "\xC2\xB5V") {
        return 1e-6;
    }
    if (unit == "nV") {
        return 1e-9;
    }
    if (unit == "mV") {
        return 1e-3;
    }
    if (unit == "V") {
        return 1.0;
    }
    return std::nullopt;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BCI2000Reader::BCI2000Reader() = default;

//=============================================================================================================

BCI2000Reader::~BCI2000Reader() = default;

//=============================================================================================================

bool BCI2000Reader::open(const std::filesystem::path& path)
{
    m_file = mne::FileByteStream::open(path, mne::FileByteStream::Mode::Read);
    if (!m_file) {
        return false;
    }
    // The first line: HeaderLen= ... SourceCh= ... StatevectorLen= ... [DataFormat= ...]
    std::string first;
    for (char c = 0; m_file->read(&c, 1) == 1 && c != '\n';) {
        first += c;
    }
    std::map<std::string, std::string, std::less<>> fields;
    const std::vector<std::string> words = words_of(first);
    for (std::size_t k = 0; k + 1 < words.size(); ++k) {
        if (words[k].size() > 1 && words[k].back() == '=') {
            fields[words[k].substr(0, words[k].size() - 1)] = words[k + 1];
        }
    }
    const auto integer = [&fields](const char* key) -> std::optional<std::int64_t> {
        const auto it = fields.find(key);
        if (it == fields.end()) {
            return std::nullopt;
        }
        const std::optional<double> value = mne::to_double(it->second);
        return value ? std::optional<std::int64_t>(static_cast<std::int64_t>(*value)) : std::nullopt;
    };
    const std::optional<std::int64_t> headerLength = integer("HeaderLen");
    const std::optional<std::int64_t> sourceChannels = integer("SourceCh");
    const std::optional<std::int64_t> stateVectorLength = integer("StatevectorLen");
    if (!headerLength || !sourceChannels || !stateVectorLength || *sourceChannels <= 0 || *stateVectorLength < 0 || *headerLength <= 0 || static_cast<std::uint64_t>(*headerLength) > m_file->size()) {
        mne::Log::warning("[BCI2000Reader::open] {} has no BCI2000 header (HeaderLen, SourceCh, StatevectorLen)", mne::utf8_from_path(path));
        return false;
    }
    m_headerLength = *headerLength;
    m_sourceChannels = static_cast<int>(*sourceChannels);
    m_stateVectorLength = static_cast<int>(*stateVectorLength);
    m_dataFormat = fields.contains("DataFormat") ? fields.find("DataFormat")->second : std::string("int16");
    if (m_dataFormat != "int16" && m_dataFormat != "int32" && m_dataFormat != "float32") {
        mne::Log::warning("[BCI2000Reader::open] unsupported DataFormat {}", m_dataFormat);
        return false;
    }
    m_valueBytes = m_dataFormat == "int16" ? 2 : 4;

    // The sections of the header: the state vector definition and the parameters
    std::string header(static_cast<std::size_t>(m_headerLength) - first.size() - 1, '\0');
    m_file->read(header.data(), header.size());
    std::map<std::string, std::vector<std::string>, std::less<>> parameters;
    std::string section;
    std::istringstream lines(header);
    for (std::string line; std::getline(lines, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (line.front() == '[') {
            section = line;
            continue;
        }
        if (section.find("State Vector Definition") != std::string::npos) {
            // Name Length Value BytePosition BitPosition
            const std::vector<std::string> state = words_of(line);
            if (state.size() >= 5) {
                const std::optional<double> length = mne::to_double(state[1]);
                const std::optional<double> bytePosition = mne::to_double(state[3]);
                const std::optional<double> bitPosition = mne::to_double(state[4]);
                if (length && bytePosition && bitPosition) {
                    m_states.push_back({state[0], static_cast<int>(*length), static_cast<int>(*bytePosition), static_cast<int>(*bitPosition)});
                }
            }
        } else if (section.find("Parameter Definition") != std::string::npos) {
            // Section Type Name= Value(s) // comment; a list value starts with its count
            const std::size_t comment = line.find("//");
            const std::vector<std::string> parameter = words_of(std::string_view(line).substr(0, comment));
            for (std::size_t k = 0; k < parameter.size(); ++k) {
                if (parameter[k].size() > 1 && parameter[k].back() == '=') {
                    parameters[parameter[k].substr(0, parameter[k].size() - 1)] = std::vector<std::string>(parameter.begin() + static_cast<std::ptrdiff_t>(k) + 1, parameter.end());
                    break;
                }
            }
        }
    }
    const auto list_of = [&parameters](const char* name) -> std::vector<std::string> {
        const auto it = parameters.find(name);
        if (it == parameters.end() || it->second.empty()) {
            return {};
        }
        const std::optional<double> count = mne::to_double(it->second.front());
        std::vector<std::string> values;
        for (std::size_t k = 1; count && k <= static_cast<std::size_t>(*count) && k < it->second.size(); ++k) {
            values.push_back(decoded(it->second[k]));
        }
        return values;
    };

    // The sampling rate, e.g. 256Hz
    const auto rate = parameters.find("SamplingRate");
    const std::optional<std::pair<double, std::string>> sfreq = rate == parameters.end() || rate->second.empty() ? std::nullopt : number_with_unit(rate->second.front());
    if (!sfreq || !(sfreq->first > 0.0)) {
        mne::Log::warning("[BCI2000Reader::open] {} has no SamplingRate", mne::utf8_from_path(path));
        return false;
    }
    m_sfreq = static_cast<float>(sfreq->first);

    // Channel names, gains (volts per A/D unit) and offsets (A/D units)
    const std::vector<std::string> names = list_of("ChannelNames");
    const std::vector<std::string> gains = list_of("SourceChGain");
    const std::vector<std::string> offsets = list_of("SourceChOffset");
    m_names.clear();
    m_gains.assign(static_cast<std::size_t>(m_sourceChannels), 1e-6);
    m_offsets.assign(static_cast<std::size_t>(m_sourceChannels), 0.0);
    for (int c = 0; c < m_sourceChannels; ++c) {
        const std::size_t k = static_cast<std::size_t>(c);
        m_names.push_back(names.size() == static_cast<std::size_t>(m_sourceChannels) && !names[k].empty() ? names[k] : "EEG" + std::to_string(c + 1));
        if (k < gains.size()) {
            const std::optional<std::pair<double, std::string>> gain = number_with_unit(gains[k]);
            const std::optional<double> unit = gain ? volts_per(gain->second) : std::nullopt;
            if (!unit) {
                mne::Log::warning("[BCI2000Reader::open] cannot read the gain {} of channel {}", gains[k], m_names.back());
                return false;
            }
            m_gains[k] = gain->first * *unit;
        }
        if (k < offsets.size()) {
            const std::optional<std::pair<double, std::string>> offset = number_with_unit(offsets[k]);
            m_offsets[k] = offset ? offset->first : 0.0;
        }
    }
    m_stimulus = std::ranges::any_of(m_states, [](const BCI2000State& state) { return state.name == "StimulusCode"; });

    const std::int64_t frame = static_cast<std::int64_t>(m_sourceChannels) * m_valueBytes + m_stateVectorLength;
    m_sampleCount = static_cast<long>((static_cast<std::int64_t>(m_file->size()) - m_headerLength) / frame);
    return true;
}

//=============================================================================================================

mne::Info BCI2000Reader::info() const
{
    mne::Info info;
    info.sfreq = m_sfreq;
    const auto add = [&info](const std::string& name, int kind, int unit) {
        mne::ChannelInfo channel;
        channel.ch_name = name;
        channel.scanNo = static_cast<std::int32_t>(info.chs.size()) + 1;
        channel.logNo = channel.scanNo;
        channel.kind = kind;
        channel.unit = unit;
        channel.unit_mul = 0;
        channel.cal = 1.0f;
        channel.range = 1.0f;
        channel.coord_frame = kind == FIFFV_EEG_CH ? FIFFV_COORD_HEAD : FIFFV_COORD_UNKNOWN;
        channel.chpos.coil_type = kind == FIFFV_EEG_CH ? FIFFV_COIL_EEG : FIFFV_COIL_NONE;
        info.ch_names.push_back(name);
        info.chs.push_back(std::move(channel));
    };
    for (const std::string& name : m_names) {
        add(name, FIFFV_EEG_CH, FIFF_UNIT_V);
    }
    if (m_stimulus) {
        add("STI 014", FIFFV_STIM_CH, FIFF_UNIT_V);
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    return info;
}

//=============================================================================================================

Eigen::MatrixXf BCI2000Reader::read_raw_segment(long first, long last) const
{
    if (!m_file || first < 0 || last > m_sampleCount || last <= first) {
        mne::Log::warning("[BCI2000Reader::read_raw_segment] Invalid range: {} - {}", first, last);
        return MatrixXf();
    }
    const std::size_t frame = static_cast<std::size_t>(m_sourceChannels) * static_cast<std::size_t>(m_valueBytes) + static_cast<std::size_t>(m_stateVectorLength);
    std::vector<unsigned char> buffer(static_cast<std::size_t>(last - first) * frame);
    m_file->seek(static_cast<std::uint64_t>(m_headerLength) + static_cast<std::uint64_t>(first) * frame);
    if (m_file->read(buffer.data(), buffer.size()) != buffer.size()) {
        return MatrixXf();
    }
    MatrixXf data(channel_count(), last - first);
    for (Index s = 0; s < data.cols(); ++s) {
        const unsigned char* bytes = buffer.data() + static_cast<std::size_t>(s) * frame;
        for (int c = 0; c < m_sourceChannels; ++c, bytes += m_valueBytes) {
            double value = 0.0;
            if (m_dataFormat == "int16") {
                value = static_cast<std::int16_t>(static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8)));
            } else {
                const std::uint32_t word = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
                value = m_dataFormat == "int32" ? static_cast<double>(static_cast<std::int32_t>(word)) : static_cast<double>(std::bit_cast<float>(word));
            }
            const std::size_t k = static_cast<std::size_t>(c);
            data(c, s) = static_cast<float>((value - m_offsets[k]) * m_gains[k]);
        }
    }
    if (m_stimulus) {
        const std::vector<std::int64_t> codes = read_state("StimulusCode", first, last);
        for (Index s = 0; s < data.cols() && static_cast<std::size_t>(s) < codes.size(); ++s) {
            data(m_sourceChannels, s) = static_cast<float>(codes[static_cast<std::size_t>(s)]);
        }
    }
    return data;
}

//=============================================================================================================

std::vector<std::int64_t> BCI2000Reader::read_state(std::string_view name, long first, long last) const
{
    const auto state = std::ranges::find(m_states, name, &BCI2000State::name);
    if (!m_file || state == m_states.end() || first < 0 || last > m_sampleCount || last <= first) {
        return {};
    }
    const std::size_t samples = static_cast<std::size_t>(m_sourceChannels) * static_cast<std::size_t>(m_valueBytes);
    const std::size_t frame = samples + static_cast<std::size_t>(m_stateVectorLength);
    std::vector<unsigned char> buffer(static_cast<std::size_t>(last - first) * frame);
    m_file->seek(static_cast<std::uint64_t>(m_headerLength) + static_cast<std::uint64_t>(first) * frame);
    if (m_file->read(buffer.data(), buffer.size()) != buffer.size()) {
        return {};
    }
    // Bit k of the state is bit (bit_position + k) % 8 of byte byte_position + (bit_position + k) / 8
    std::vector<std::int64_t> values(static_cast<std::size_t>(last - first), 0);
    for (std::size_t s = 0; s < values.size(); ++s) {
        const unsigned char* vector = buffer.data() + s * frame + samples;
        for (int bit = 0; bit < state->length; ++bit) {
            const int offset = state->bit_position + bit;
            const int byte = state->byte_position + offset / 8;
            if (byte >= 0 && byte < m_stateVectorLength) {
                values[s] |= static_cast<std::int64_t>((vector[byte] >> (offset % 8)) & 1) << bit;
            }
        }
    }
    return values;
}

//=============================================================================================================

long BCI2000Reader::sample_count() const
{
    return m_sampleCount;
}

//=============================================================================================================

float BCI2000Reader::sfreq() const
{
    return m_sfreq;
}

//=============================================================================================================

int BCI2000Reader::channel_count() const
{
    return m_sourceChannels + (m_stimulus ? 1 : 0);
}

//=============================================================================================================

std::string_view BCI2000Reader::format_name() const
{
    return "BCI2000";
}

//=============================================================================================================

bool BCI2000Reader::supports_extension(std::string_view extension) const
{
    return mne::iequals(extension, ".dat");
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Raw> mne::read_raw_bci2k(const std::filesystem::path& path)
{
    return mne::open_raw(std::make_unique<BCI2000Reader>(), path);
}
