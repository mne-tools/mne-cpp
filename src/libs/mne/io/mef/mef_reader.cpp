//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mef_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of MEFReader and read_raw_mef(), after the MEF 3.0 specification (Mayo Systems
 *           Electrophysiology Laboratory, 2013) and MNE-Python 1.13 (mne/io/mef/mef.py, _utils.py).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mef_reader.h"
#include <mne/io/annotations_crop_p.h>
#include <mne/io/channel_kinds_p.h>

#include "aes128_p.h"
#include <mne/base/endian.h>
#include <mne/base/log.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <span>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

// MEF 3.0 file layout (specification, "Universal Header", "Metadata", "Time Series Indices", "RED Block Format",
// "Records")
constexpr std::size_t kUniversalHeaderBytes = 1024;
constexpr std::size_t kHeaderStartTime = 16;
constexpr std::size_t kHeaderNumberOfEntries = 32;
constexpr std::size_t kHeaderLevel1Validation = 868;
constexpr std::size_t kHeaderLevel2Validation = 884;
constexpr std::size_t kMetadataBytes = 16384;
constexpr std::size_t kSection2Encryption = 1024;
constexpr std::size_t kSection3Encryption = 1025;
constexpr std::size_t kSection2Offset = 2560;
constexpr std::size_t kSection2Bytes = 10752;
constexpr std::size_t kSessionDescription = 4608;
constexpr std::size_t kDescriptionBytes = 2048;
constexpr std::size_t kSamplingFrequency = 8720;
constexpr std::size_t kUnitsConversionFactor = 8760;
constexpr std::size_t kUnitsDescription = 8768;
constexpr std::size_t kUnitsDescriptionBytes = 128;
constexpr std::size_t kStartSample = 8912;
constexpr std::size_t kNumberOfSamples = 8920;
constexpr std::size_t kMaximumBlockSamples = 8944;
constexpr std::size_t kSection3Offset = 13312;
constexpr std::size_t kSection3Bytes = 3072;
constexpr std::size_t kRecordingTimeOffset = 13312;
constexpr std::size_t kGmtOffset = 13336;
constexpr std::size_t kSubjectName1 = 13340;
constexpr std::size_t kSubjectName2 = 13468;
constexpr std::size_t kSubjectId = 13596;
constexpr std::size_t kSubjectBytes = 128;
constexpr std::size_t kIndexBytes = 56;
constexpr std::size_t kRedHeaderBytes = 304;
constexpr std::size_t kRedFlags = 4;
constexpr std::size_t kRedDetrendSlope = 16;
constexpr std::size_t kRedDetrendIntercept = 20;
constexpr std::size_t kRedScaleFactor = 24;
constexpr std::size_t kRedDifferenceBytes = 28;
constexpr std::size_t kRedNumberOfSamples = 32;
constexpr std::size_t kRedBlockBytes = 36;
constexpr std::size_t kRedStatistics = 48;
constexpr std::size_t kRecordHeaderBytes = 24;

constexpr std::uint8_t kRedLevel1Encryption = 2;
constexpr std::uint8_t kRedLevel2Encryption = 4;
constexpr std::int32_t kRedNaN = std::numeric_limits<std::int32_t>::min();
constexpr std::int32_t kRedPositiveInfinity = 0x7FFFFFFF;
constexpr std::int32_t kRedNegativeInfinity = -0x7FFFFFFF;
constexpr std::int64_t kUutcNoEntry = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMnePythonUutcNoEntry = 0x800000000000; // the value mne/io/mef/_utils.py compares with
constexpr std::int32_t kGmtNoEntry = -86401;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
/** The most blocks and samples a file may claim before its size is checked. */
constexpr std::uint32_t kMaxBlockSamples = 1U << 26;

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("MEF: {}: {}", utf8_from_path(path), what)));
}

template<Swappable T>
T le(std::span<const std::byte> bytes, std::size_t offset)
{
    T value{};
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return from_little_endian(value);
}

/** The UTF-8 of a C string field, invalid bytes dropped and stripped as MNE-Python's _mef_get(kind="text"). */
std::string text_field(std::span<const std::byte> bytes, std::size_t offset, std::size_t size)
{
    std::string raw;
    for (std::size_t i = offset; i < offset + size && i < bytes.size() && bytes[i] != std::byte{0}; ++i) {
        raw += static_cast<char>(std::to_integer<unsigned char>(bytes[i]));
    }
    // decode("utf-8", errors="ignore")
    std::string text;
    for (std::size_t i = 0; i < raw.size();) {
        const auto c = static_cast<unsigned char>(raw[i]);
        const std::size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2
            : (c >> 4) == 0xE                                     ? 3
            : (c >> 3) == 0x1E                                    ? 4
                                                                  : 0;
        if (length == 0 || i + length > raw.size() || !is_utf8(std::string_view(raw).substr(i, length))) {
            ++i;
            continue;
        }
        text += raw.substr(i, length);
        i += length;
    }
    return std::string(trimmed(text));
}

/** The scale of a unit description to V, as MNE-Python's _get_mef_units_scale (1 for units it does not know). */
double unit_scale(const std::string& units)
{
    std::string normal;
    for (const char c : to_lower(units)) {
        if (c != ' ') {
            normal += c;
        }
    }
    for (const std::string_view micro : {std::string_view("\xC2\xB5"), std::string_view("\xCE\xBC")}) {
        for (std::size_t at = normal.find(micro); at != std::string::npos; at = normal.find(micro)) {
            normal.replace(at, micro.size(), "u");
        }
    }
    static const std::array<std::pair<std::string_view, double>, 20> kScales{{{"v", 1.0},
                                                                              {"volt", 1.0},
                                                                              {"volts", 1.0},
                                                                              {"uv", 1e-6},
                                                                              {"uvolt", 1e-6},
                                                                              {"uvolts", 1e-6},
                                                                              {"microv", 1e-6},
                                                                              {"microvolt", 1e-6},
                                                                              {"microvolts", 1e-6},
                                                                              {"mv", 1e-3},
                                                                              {"mvolt", 1e-3},
                                                                              {"millivolt", 1e-3},
                                                                              {"millivolts", 1e-3},
                                                                              {"nv", 1e-9},
                                                                              {"nvolt", 1e-9},
                                                                              {"nanovolt", 1e-9},
                                                                              {"nanovolts", 1e-9},
                                                                              {"kv", 1e3},
                                                                              {"kilovolt", 1e3},
                                                                              {"kilovolts", 1e3}}};
    for (const auto& [name, scale] : kScales) {
        if (name == normal) {
            return scale;
        }
    }
    return 1.0;
}

/** The CRC-32 of MEF 3 (Koopman's polynomial, reflected 0xEB31D82E, start 0xFFFFFFFF, no final xor). */
consteval std::array<std::uint32_t, 256> make_crc_table()
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = (c & 1U) != 0 ? (c >> 1U) ^ 0xEB31D82EU : c >> 1U;
        }
        table[i] = c;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> kCrcTable = make_crc_table();
static_assert(kCrcTable[1] == 0x9695C4CAU, "the CRC table of the MEF 3 library");

std::uint32_t mef_crc(std::span<const std::byte> bytes)
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::byte b : bytes) {
        crc = (crc >> 8U) ^ kCrcTable[(crc ^ std::to_integer<std::uint32_t>(b)) & 0xFFU];
    }
    return crc;
}

/** The access a password gives and the keys of the levels it opens. */
struct Keys
{
    int access = 0;
    std::optional<AES128> level1;
    std::optional<AES128> level2;

    const AES128* key(int level) const
    {
        if (level > access) {
            return nullptr;
        }
        return level == 1 ? (level1 ? &*level1 : nullptr) : (level2 ? &*level2 : nullptr);
    }

    /** Decrypts whole blocks of 16 bytes in place; false without access to the level. */
    bool decrypt(std::span<std::byte> bytes, int level) const
    {
        const AES128* aes = key(level);
        if (aes == nullptr) {
            return false;
        }
        for (std::size_t at = 0; at + 16 <= bytes.size(); at += 16) {
            aes->decrypt(std::span<std::byte, 16>(bytes.data() + at, 16));
        }
        return true;
    }
};

/** The password bytes of MEF 3: the low byte of each Unicode character, up to 16 (meflib's extract_terminal_password_bytes). */
std::optional<AES128::Block> password_bytes(std::string_view password)
{
    AES128::Block out{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < password.size();) {
        const auto c = static_cast<unsigned char>(password[i]);
        std::uint32_t code = c;
        std::size_t length = 1;
        if (c >= 0xF0) {
            code = c & 0x07U;
            length = 4;
        } else if (c >= 0xE0) {
            code = c & 0x0FU;
            length = 3;
        } else if (c >= 0xC0) {
            code = c & 0x1FU;
            length = 2;
        }
        for (std::size_t k = 1; k < length && i + k < password.size(); ++k) {
            code = (code << 6U) | (static_cast<unsigned char>(password[i + k]) & 0x3FU);
        }
        i += length;
        if (n == 15) {
            return std::nullopt; // MEF passwords have at most 15 characters
        }
        out[n++] = static_cast<std::byte>(code & 0xFFU);
    }
    return out;
}

std::array<std::byte, 16> first16_of_sha256(const AES128::Block& bytes)
{
    SHA256 sha;
    sha.update(std::span<const std::byte>(bytes));
    const SHA256::Digest digest = sha.digest();
    std::array<std::byte, 16> out{};
    std::copy_n(digest.begin(), 16, out.begin());
    return out;
}

/** The access of a password, validated against the validation fields of a universal header (meflib's process_password_data). */
Expected<Keys> keys_of(std::string_view password, std::span<const std::byte> header)
{
    std::array<std::byte, 16> level1Field{};
    std::array<std::byte, 16> level2Field{};
    std::copy_n(header.begin() + kHeaderLevel1Validation, 16, level1Field.begin());
    std::copy_n(header.begin() + kHeaderLevel2Validation, 16, level2Field.begin());
    Keys keys;
    const bool encrypted = std::ranges::any_of(level1Field, [](std::byte b) { return b != std::byte{0}; });
    if (!encrypted) {
        return keys; // a password of an unencrypted session is ignored, as pymef does
    }
    const auto bytes = password_bytes(password);
    if (password.empty() || !bytes) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "MEF password is invalid: the session is encrypted; pass its level 1 or level 2 password (at most 15 characters)"));
    }
    const auto hash = first16_of_sha256(*bytes);
    if (hash == level1Field) {
        keys.access = 1;
        keys.level1.emplace(*bytes);
        return keys;
    }
    AES128::Block putative{};
    for (std::size_t i = 0; i < 16; ++i) {
        putative[i] = hash[i] ^ level2Field[i];
    }
    if (first16_of_sha256(putative) == level1Field) {
        keys.access = 2;
        keys.level1.emplace(putative);
        keys.level2.emplace(*bytes);
        return keys;
    }
    return std::unexpected(Error(ErrorCode::InvalidArgument, "MEF password is invalid: it opens neither level 1 nor level 2 of the session"));
}

/** A µUTC time with the recording time offset removed (meflib's remove_recording_time_offset). */
std::int64_t remove_offset(std::int64_t time, std::int64_t offset)
{
    if (time == kUutcNoEntry || time >= 0) {
        return time;
    }
    return offset == kUutcNoEntry ? -time : -time + offset;
}

Expected<std::vector<std::byte>> read_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (!in || ec) {
        return std::unexpected(Error(ErrorCode::Io, std::format("MEF: cannot read {}", utf8_from_path(path))));
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        return std::unexpected(Error(ErrorCode::Io, std::format("MEF: cannot read {}", utf8_from_path(path))));
    }
    return bytes;
}

/** Checks the universal header of a file: its size, type and MEF version 3 in little-endian byte order. */
Expected<void> check_header(const std::filesystem::path& path, std::span<const std::byte> bytes, std::string_view type)
{
    if (bytes.size() < kUniversalHeaderBytes) {
        return damaged(path, "it is shorter than its universal header");
    }
    if (text_field(bytes, 8, 5) != type) {
        return damaged(path, std::format("it is not a .{} file", type));
    }
    if (std::to_integer<int>(bytes[13]) != 3) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("MEF: {} is MEF version {}, not 3", utf8_from_path(path), std::to_integer<int>(bytes[13]))));
    }
    if (std::to_integer<int>(bytes[15]) != 1) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("MEF: {} is big-endian", utf8_from_path(path))));
    }
    return {};
}

/** Section 3 of a metadata file. */
struct Section3
{
    bool readable = false;
    std::int64_t recordingTimeOffset = kUutcNoEntry;
    std::int32_t gmtOffset = kGmtNoEntry;
    std::string name1;
    std::string name2;
    std::string id;
};

/** A block of a segment, as its index describes it. */
struct BlockIndex
{
    std::int64_t fileOffset = 0;
    std::int64_t startTime = 0;
    std::int64_t startSample = 0; // of the channel: the segment's start sample added
    std::uint32_t samples = 0;
};

struct Segment
{
    std::filesystem::path data;
    std::int64_t startTime = kUutcNoEntry;
    std::int64_t startSample = 0;
    std::int64_t samples = 0;
    std::uint32_t maxBlockSamples = 0;
    double sfreq = -1.0;
    double factor = 0.0;
    std::string units;
    std::string sessionDescription;
    Section3 section3;
    std::vector<BlockIndex> blocks;
};

struct Channel
{
    std::string name;
    std::filesystem::path directory;
    std::vector<Segment> segments;
    double sfreq = -1.0;
    double factor = 0.0;
    std::string units;
    std::int64_t samples = 0;
    std::int64_t earliestStart = kUutcNoEntry;
    std::uint32_t maxBlockSamples = 0;
};

/** A record of the session, a channel or a segment, as MNE-Python's _records_to_annotations takes it. */
struct Record
{
    std::string description;
    std::int64_t time = 0;
    double duration = 0.0; // µs
    int channel = -1;
};

/** The metadata of a segment from its .tmet file. */
Expected<Segment> read_metadata(const std::filesystem::path& path, std::string_view password, std::optional<Keys>& keys)
{
    auto bytes = read_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    if (auto ok = check_header(path, *bytes, "tmet"); !ok) {
        return std::unexpected(ok.error());
    }
    if (bytes->size() < kMetadataBytes) {
        return damaged(path, "the metadata is shorter than 16 kB");
    }
    if (!keys) {
        auto k = keys_of(password, *bytes);
        if (!k) {
            return std::unexpected(k.error());
        }
        keys = *std::move(k);
    }
    std::span<std::byte> all(*bytes);
    const auto encryption2 = static_cast<std::int8_t>(std::to_integer<int>(all[kSection2Encryption]));
    const auto encryption3 = static_cast<std::int8_t>(std::to_integer<int>(all[kSection3Encryption]));
    if (encryption2 > 0 && !keys->decrypt(all.subspan(kSection2Offset, kSection2Bytes), encryption2)) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("MEF: section 2 of {} needs the level {} password", utf8_from_path(path.filename()), static_cast<int>(encryption2))));
    }
    Segment segment;
    Section3& s3 = segment.section3;
    s3.readable = encryption3 <= 0 || keys->decrypt(all.subspan(kSection3Offset, kSection3Bytes), encryption3);
    if (s3.readable) {
        s3.recordingTimeOffset = le<std::int64_t>(all, kRecordingTimeOffset);
        s3.gmtOffset = le<std::int32_t>(all, kGmtOffset);
        s3.name1 = text_field(all, kSubjectName1, kSubjectBytes);
        s3.name2 = text_field(all, kSubjectName2, kSubjectBytes);
        s3.id = text_field(all, kSubjectId, kSubjectBytes);
    }
    segment.startTime = remove_offset(le<std::int64_t>(all, kHeaderStartTime), s3.readable ? s3.recordingTimeOffset : 0);
    segment.sfreq = le<double>(all, kSamplingFrequency);
    segment.factor = le<double>(all, kUnitsConversionFactor);
    segment.units = text_field(all, kUnitsDescription, kUnitsDescriptionBytes);
    segment.sessionDescription = text_field(all, kSessionDescription, kDescriptionBytes);
    segment.startSample = le<std::int64_t>(all, kStartSample);
    segment.samples = le<std::int64_t>(all, kNumberOfSamples);
    segment.maxBlockSamples = le<std::uint32_t>(all, kMaximumBlockSamples);
    if (segment.samples < 0 || segment.samples > (std::int64_t{1} << 40)) {
        return damaged(path, std::format("it claims {} samples", segment.samples));
    }
    if (segment.maxBlockSamples == 0 || segment.maxBlockSamples > kMaxBlockSamples) {
        return damaged(path, std::format("it claims blocks of {} samples", segment.maxBlockSamples));
    }
    return segment;
}

/** The block index of a segment from its .tidx file. */
Expected<std::vector<BlockIndex>> read_indices(const std::filesystem::path& path, std::int64_t offset, std::int64_t firstSample)
{
    auto bytes = read_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    if (auto ok = check_header(path, *bytes, "tidx"); !ok) {
        return std::unexpected(ok.error());
    }
    const std::int64_t entries = le<std::int64_t>(*bytes, kHeaderNumberOfEntries);
    const std::size_t available = (bytes->size() - kUniversalHeaderBytes) / kIndexBytes;
    if (entries < 0 || static_cast<std::uint64_t>(entries) > available) {
        return damaged(path, std::format("it claims {} indices, it holds {}", entries, available));
    }
    std::vector<BlockIndex> blocks(static_cast<std::size_t>(entries));
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const std::size_t at = kUniversalHeaderBytes + i * kIndexBytes;
        BlockIndex& b = blocks[i];
        b.fileOffset = le<std::int64_t>(*bytes, at);
        b.startTime = remove_offset(le<std::int64_t>(*bytes, at + 8), offset);
        b.startSample = le<std::int64_t>(*bytes, at + 16) + firstSample;
        b.samples = le<std::uint32_t>(*bytes, at + 24);
        if (b.fileOffset < static_cast<std::int64_t>(kUniversalHeaderBytes)) {
            return damaged(path, std::format("index {} points into the universal header", i));
        }
    }
    return blocks;
}

/** A RED sample rounded as meflib's RED_round. */
std::int32_t red_round(double value)
{
    if (value >= 0.0) {
        value += 0.5;
        if (value >= static_cast<double>(kRedPositiveInfinity)) {
            return kRedPositiveInfinity;
        }
    } else {
        value -= 0.5;
        if (value <= static_cast<double>(kRedNegativeInfinity)) {
            return kRedNegativeInfinity;
        }
    }
    return static_cast<std::int32_t>(value);
}

/**
 * Decodes a RED block (range-encoded differences; MEF 3 specification, "RED Blocks"): the statistics are the
 * counts of the 256 difference bytes, the differences are range-decoded with them (7 extra bits, renormalised
 * below 2^23), -128 flags a keysample whose 4 bytes follow; then unscaled and retrended as the header asks.
 *
 * @return The samples, or nothing for a damaged block.
 */
std::optional<std::vector<std::int32_t>> red_decode(std::span<const std::byte> block, std::uint32_t maxSamples)
{
    const auto samples = le<std::uint32_t>(block, kRedNumberOfSamples);
    const auto differenceBytes = le<std::uint32_t>(block, kRedDifferenceBytes);
    const auto blockBytes = le<std::uint32_t>(block, kRedBlockBytes);
    if (samples > maxSamples || static_cast<std::uint64_t>(differenceBytes) > static_cast<std::uint64_t>(maxSamples) * 5U || blockBytes > block.size()) {
        return std::nullopt;
    }
    std::array<std::uint32_t, 257> cumulative{};
    for (std::size_t i = 0; i < 256; ++i) {
        cumulative[i + 1] = cumulative[i] + std::to_integer<std::uint32_t>(block[kRedStatistics + i]);
    }
    const std::uint32_t total = cumulative[256];
    std::vector<std::int8_t> differences;
    differences.reserve(static_cast<std::size_t>(differenceBytes) + 1);
    differences.push_back(-128); // the first keysample flag is not coded
    if (differenceBytes > 0) {
        if (total == 0) {
            return std::nullopt;
        }
        std::size_t in = kRedHeaderBytes;
        auto next = [&in, &block, blockBytes]() -> std::uint32_t {
            if (in <= static_cast<std::size_t>(blockBytes) - 1) {
                return std::to_integer<std::uint32_t>(block[in++]);
            }
            return 0; // past the coded bytes, as meflib reads it
        };
        std::uint32_t inByte = next();
        std::uint32_t low = inByte >> 1U;
        std::uint32_t range = 1U << 7U;
        for (std::uint32_t k = 0; k < differenceBytes; ++k) {
            while (range <= 0x800000U) {
                low = (low << 8U) | ((inByte << 7U) & 0xFFU);
                inByte = next();
                low |= inByte >> 1U;
                range <<= 8U;
            }
            const std::uint32_t perCount = range / total;
            if (perCount == 0) {
                return std::nullopt;
            }
            const std::uint32_t quotient = low / perCount;
            const std::uint32_t cc = quotient >= total ? total - 1 : quotient;
            // the last symbol whose cumulative count is not above cc
            const auto symbol = static_cast<std::size_t>(std::upper_bound(cumulative.begin(), cumulative.end() - 1, cc) - cumulative.begin() - 1);
            const std::uint32_t below = perCount * cumulative[symbol];
            low -= below;
            range = symbol < 255 ? perCount * std::to_integer<std::uint32_t>(block[kRedStatistics + symbol]) : range - below;
            differences.push_back(static_cast<std::int8_t>(static_cast<std::uint8_t>(symbol)));
        }
    }
    std::vector<std::int32_t> out(samples);
    std::uint32_t current = 0;
    std::size_t at = 0;
    for (std::uint32_t s = 0; s < samples; ++s) {
        if (at >= differences.size()) {
            return std::nullopt;
        }
        if (differences[at] == -128) {
            if (at + 4 >= differences.size()) {
                return std::nullopt;
            }
            current = 0;
            for (std::size_t b = 0; b < 4; ++b) {
                current |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(differences[at + 1 + b])) << (8U * b);
            }
            at += 5;
        } else {
            current += static_cast<std::uint32_t>(static_cast<std::int32_t>(differences[at]));
            ++at;
        }
        out[s] = static_cast<std::int32_t>(current);
    }
    const auto scale = le<float>(block, kRedScaleFactor);
    if (scale > 1.0F) {
        for (std::int32_t& v : out) {
            v = red_round(static_cast<double>(v) * static_cast<double>(scale));
        }
    }
    const auto slope = le<float>(block, kRedDetrendSlope);
    const auto intercept = le<float>(block, kRedDetrendIntercept);
    if (slope != 0.0F || intercept != 0.0F) {
        double c = 0.0;
        for (std::int32_t& v : out) {
            c += 1.0;
            v = red_round(static_cast<double>(v) + static_cast<double>(slope) * c + static_cast<double>(intercept));
        }
    }
    return out;
}

/** The records of a .rdat file. */
std::vector<Record> read_records(const std::filesystem::path& path, const Keys& keys, std::int64_t offset, int channel)
{
    std::vector<Record> out;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return out;
    }
    auto file = read_file(path);
    if (!file || !check_header(path, *file, "rdat")) {
        Log::warning("MEF: the records of {} cannot be read", utf8_from_path(path));
        return out;
    }
    std::span<std::byte> bytes(*file);
    const std::int64_t entries = le<std::int64_t>(bytes, kHeaderNumberOfEntries);
    std::size_t at = kUniversalHeaderBytes;
    for (std::int64_t r = 0; entries < 0 || r < entries; ++r) {
        if (at + kRecordHeaderBytes > bytes.size()) {
            if (entries >= 0) {
                Log::warning("MEF: {} ends before its {} records", utf8_from_path(path), entries);
            }
            break;
        }
        const std::string type = text_field(bytes, at + 4, 4);
        const auto encryption = static_cast<std::int8_t>(std::to_integer<int>(bytes[at + 11]));
        const auto size = le<std::uint32_t>(bytes, at + 12);
        const std::int64_t time = remove_offset(le<std::int64_t>(bytes, at + 16), offset);
        if (at + kRecordHeaderBytes + size > bytes.size()) {
            Log::warning("MEF: record {} of {} is cut short", r, utf8_from_path(path));
            break;
        }
        std::span<std::byte> body = bytes.subspan(at + kRecordHeaderBytes, size);
        at += kRecordHeaderBytes + size;
        if (encryption > 0 && !keys.decrypt(body, encryption)) {
            Log::warning("MEF: a {} record of {} needs the level {} password", type, utf8_from_path(path), static_cast<int>(encryption));
            continue;
        }
        // The fields pymef maps (mefrec.h, version 1.0): the detail of "text", "annotation", "epoch_type", "name"
        // and the onset of "time", "timestamp", "earliest_onset", the duration
        std::string detail;
        std::optional<std::int64_t> duration;
        std::optional<std::int64_t> timestamp;
        std::optional<std::int64_t> endTimestamp;
        std::optional<std::int64_t> earliestOnset;
        std::optional<std::int64_t> latestOffset;
        auto i64 = [&body](std::size_t o) -> std::optional<std::int64_t> {
            if (o + 8 > body.size()) {
                return std::nullopt;
            }
            return le<std::int64_t>(body, o);
        };
        if (type == "Note" || type == "SyLg") {
            detail = text_field(body, 0, body.size());
        } else if (type == "EDFA") {
            duration = i64(0);
            detail = body.size() > 8 ? text_field(body, 8, body.size() - 8) : std::string();
        } else if (type == "Seiz") {
            earliestOnset = i64(0);
            latestOffset = i64(8);
            duration = i64(16);
            detail = text_field(body, 288, 1024);
        } else if (type == "Epoc") {
            timestamp = i64(8);
            endTimestamp = i64(16);
            duration = i64(24);
            detail = text_field(body, 64, 128);
            if (detail.empty()) {
                detail = text_field(body, 32, 32);
            }
        } else if (type == "Curs") {
            detail = text_field(body, 32, 128);
        } else if (type != "LNTP" && type != "CSti" && type != "ESti") {
            Log::warning("MEF: {} holds a record of the unknown type \"{}\"", utf8_from_path(path), type);
            continue;
        }
        Record record;
        record.channel = channel;
        record.description = detail.empty() ? (type.empty() ? std::string("MEF") : type) : std::format("{}: {}", type, detail);
        // time or timestamp or earliest_onset: the first that is not 0
        record.time = time != 0 ? time : timestamp.value_or(0) != 0 ? *timestamp
                                                                    : earliestOnset.value_or(0);
        if (record.time == 0 || record.time == kUutcNoEntry || record.time == kMnePythonUutcNoEntry) {
            continue;
        }
        if (duration) {
            record.duration = static_cast<double>(*duration);
        } else if (endTimestamp && timestamp) {
            record.duration = static_cast<double>(*endTimestamp - *timestamp);
        } else if (latestOffset && earliestOnset) {
            record.duration = static_cast<double>(*latestOffset - *earliestOnset);
        }
        record.duration = std::max(record.duration, 0.0);
        out.push_back(std::move(record));
    }
    return out;
}

/** The sorted subdirectories of a directory with an extension. */
std::vector<std::filesystem::path> subdirectories(const std::filesystem::path& directory, std::string_view extension)
{
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (entry.is_directory(ec) && iequals(utf8_from_path(entry.path().extension()), extension)) {
            out.push_back(entry.path());
        }
    }
    std::ranges::sort(out, [](const auto& a, const auto& b) { return utf8_from_path(a.filename()) < utf8_from_path(b.filename()); });
    return out;
}

/** The first sample and the time of each contiguous run of blocks (a discontinuity: a jump of a sample or more). */
std::vector<std::pair<std::int64_t, std::int64_t>> runs_of(const Channel& channel)
{
    std::vector<std::pair<std::int64_t, std::int64_t>> runs;
    const BlockIndex* previous = nullptr;
    for (const Segment& segment : channel.segments) {
        for (const BlockIndex& block : segment.blocks) {
            if (previous == nullptr) {
                runs.emplace_back(block.startSample, block.startTime);
            } else {
                const double jump = static_cast<double>(block.startTime - previous->startTime) - 1e6 * static_cast<double>(block.startSample - previous->startSample) / channel.sfreq;
                if (jump >= 1e6 / channel.sfreq) {
                    runs.emplace_back(block.startSample, block.startTime);
                }
            }
            previous = &block;
        }
    }
    return runs;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct MEFReader::Session
{
    std::filesystem::path path;
    Keys keys;
    std::vector<Channel> channels;
    std::vector<double> cals;
    Info info;
    Annotations annotations;
    MEFSubject subject;
    long samples = 0;
};

MEFReader::MEFReader() = default;

MEFReader::~MEFReader() = default;

//=============================================================================================================

Expected<void> MEFReader::load(const std::filesystem::path& path, std::string_view password)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(path, ec)) {
        return std::unexpected(Error(ErrorCode::Io, std::format("MEF: {} is no MEF 3 session directory (.mefd)", utf8_from_path(path))));
    }
    auto session = std::make_unique<Session>();
    session->path = path;
    std::optional<Keys> keys;
    for (const std::filesystem::path& directory : subdirectories(path, ".timd")) {
        Channel channel;
        channel.directory = directory;
        channel.name = utf8_from_path(directory.stem());
        for (const std::filesystem::path& segmentDirectory : subdirectories(directory, ".segd")) {
            const std::string base = utf8_from_path(segmentDirectory.stem());
            auto segment = read_metadata(segmentDirectory / path_from_utf8(base + ".tmet"), password, keys);
            if (!segment) {
                return std::unexpected(segment.error());
            }
            // a missing start sample (pymef's writer leaves it at -1) continues the previous segment
            if (segment->startSample < 0) {
                segment->startSample = channel.segments.empty() ? 0 : channel.segments.back().startSample + channel.segments.back().samples;
            }
            const std::int64_t offset = segment->section3.readable ? segment->section3.recordingTimeOffset : 0;
            auto blocks = read_indices(segmentDirectory / path_from_utf8(base + ".tidx"), offset, segment->startSample);
            if (!blocks) {
                return std::unexpected(blocks.error());
            }
            // the samples a segment claims must be in its blocks, so a damaged count cannot size the data read
            std::int64_t held = 0;
            for (const BlockIndex& block : *blocks) {
                held += static_cast<std::int64_t>(std::min(block.samples, segment->maxBlockSamples));
            }
            if (segment->samples > held) {
                return damaged(segmentDirectory / path_from_utf8(base + ".tmet"), std::format("it claims {} samples, its blocks hold {}", segment->samples, held));
            }
            segment->blocks = *std::move(blocks);
            segment->data = segmentDirectory / path_from_utf8(base + ".tdat");
            channel.segments.push_back(*std::move(segment));
        }
        if (channel.segments.empty()) {
            return damaged(directory, "the channel has no segments");
        }
        // The channel metadata of meflib: of the first segment; differing values are no entry
        const Segment& first = channel.segments.front();
        channel.sfreq = first.sfreq;
        channel.factor = first.factor;
        channel.units = first.units;
        for (const Segment& segment : channel.segments) {
            channel.sfreq = segment.sfreq == channel.sfreq ? channel.sfreq : -1.0;
            channel.factor = segment.factor == channel.factor ? channel.factor : 0.0;
            channel.units = segment.units == channel.units ? channel.units : std::string();
            channel.samples += segment.samples;
            channel.maxBlockSamples = std::max(channel.maxBlockSamples, segment.maxBlockSamples);
            if (segment.startTime != kUutcNoEntry && (channel.earliestStart == kUutcNoEntry || segment.startTime < channel.earliestStart)) {
                channel.earliestStart = segment.startTime;
            }
        }
        session->channels.push_back(std::move(channel));
    }
    if (session->channels.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MEF: no time series channels found in {}", utf8_from_path(path))));
    }
    session->keys = keys.value_or(Keys{});
    const Channel& first = session->channels.front();
    for (const Channel& channel : session->channels) {
        if (!(channel.sfreq > 0.0) || !std::isfinite(channel.sfreq)) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MEF: the sampling frequency of {} is not entered or differs between its segments", channel.name)));
        }
        if (channel.sfreq != first.sfreq) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MEF: the channels have different sampling frequencies ({} and {} Hz); this is not supported", first.sfreq, channel.sfreq)));
        }
        if (channel.samples != first.samples) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MEF: the channels have different numbers of samples ({} and {}); this is not supported", first.samples, channel.samples)));
        }
        // the data of the first block of each channel must be readable with the password
        if (!channel.segments.front().blocks.empty()) {
            std::ifstream in(channel.segments.front().data, std::ios::binary);
            std::array<char, kRedHeaderBytes> header{};
            in.seekg(channel.segments.front().blocks.front().fileOffset);
            if (!in.read(header.data(), header.size())) {
                return damaged(channel.segments.front().data, "the first block is cut short");
            }
            const auto flags = static_cast<std::uint8_t>(header[kRedFlags]);
            const int level = (flags & kRedLevel2Encryption) != 0 ? 2 : (flags & kRedLevel1Encryption) != 0 ? 1
                                                                                                            : 0;
            if (level > session->keys.access) {
                return std::unexpected(Error(ErrorCode::Unsupported, std::format("MEF: the data of {} needs the level {} password", channel.name, level)));
            }
        }
    }
    if (first.samples > std::numeric_limits<int>::max()) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("MEF: {} samples are more than a Raw holds", first.samples)));
    }
    const double sfreq = first.sfreq;
    session->samples = static_cast<long>(first.samples);

    // Info as mne.create_info(ch_names, sfreq, "seeg") with cal from the units
    Info& info = session->info;
    info.sfreq = static_cast<float>(sfreq);
    info.highpass = 0.0F;
    info.lowpass = static_cast<float>(sfreq / 2.0);
    for (std::size_t i = 0; i < session->channels.size(); ++i) {
        const Channel& channel = session->channels[i];
        const double factor = std::isfinite(channel.factor) && channel.factor != 0.0 ? channel.factor : 1.0;
        const double cal = factor * unit_scale(channel.units);
        ChannelInfo ch = detail::make_channel(channel.name, "seeg", static_cast<int>(i));
        ch.cal = static_cast<float>(cal);
        info.chs.push_back(ch);
        info.ch_names.push_back(channel.name);
        session->cals.push_back(cal);
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    info.filename = utf8_from_path(path);

    // The session metadata of meflib: section 3 and the session description where all segments agree
    std::optional<Section3> s3;
    std::optional<std::string> description;
    for (const Channel& channel : session->channels) {
        for (const Segment& segment : channel.segments) {
            const Section3& s = segment.section3;
            if (!s3) {
                s3 = s;
                description = segment.sessionDescription;
                continue;
            }
            s3->readable = s3->readable && s.readable;
            s3->gmtOffset = s.gmtOffset == s3->gmtOffset ? s3->gmtOffset : kGmtNoEntry;
            s3->name1 = s.name1 == s3->name1 ? s3->name1 : std::string();
            s3->name2 = s.name2 == s3->name2 ? s3->name2 : std::string();
            s3->id = s.id == s3->id ? s3->id : std::string();
            s3->recordingTimeOffset = s.recordingTimeOffset == s3->recordingTimeOffset ? s3->recordingTimeOffset : kUutcNoEntry;
            description = segment.sessionDescription == *description ? *description : std::string();
        }
    }
    std::int64_t start = kUutcNoEntry;
    for (const Channel& channel : session->channels) {
        if (channel.earliestStart != kUutcNoEntry && (start == kUutcNoEntry || channel.earliestStart < start)) {
            start = channel.earliestStart;
        }
    }
    const bool hasStart = start != kUutcNoEntry && start != 0 && start != kMnePythonUutcNoEntry;
    if (hasStart) {
        info.set_meas_date(std::chrono::sys_time<std::chrono::microseconds>(std::chrono::microseconds(start)));
    }
    if (s3->readable && s3->gmtOffset != kGmtNoEntry && std::abs(s3->gmtOffset) <= 86400) {
        const int gmt = std::abs(s3->gmtOffset);
        info.utc_offset = std::format("{}{:02d}{:02d}", s3->gmtOffset >= 0 ? '+' : '-', gmt / 3600, (gmt % 3600) / 60);
    }
    info.description = *description;
    if (s3->readable) {
        session->subject = MEFSubject{s3->id, s3->name1, s3->name2};
    }

    // The annotations: gaps between the blocks (in samples, as MNE-Python's _toc_to_gap_annotations) and the records
    std::vector<Record> records;
    const std::int64_t offset = s3->readable ? s3->recordingTimeOffset : 0;
    struct Entry
    {
        double onset;
        double duration;
        std::string description;
        std::vector<std::string> channels;
    };
    std::vector<Entry> entries;
    {
        std::vector<BlockIndex> toc;
        for (const Segment& segment : first.segments) {
            toc.insert(toc.end(), segment.blocks.begin(), segment.blocks.end());
        }
        std::ranges::stable_sort(toc, [](const BlockIndex& a, const BlockIndex& b) { return a.startSample < b.startSample; });
        for (std::size_t i = 1; i < toc.size(); ++i) {
            const std::int64_t expected = toc[i - 1].startSample + static_cast<std::int64_t>(toc[i - 1].samples);
            if (toc[i].startSample > expected) {
                entries.push_back({static_cast<double>(expected) / sfreq, static_cast<double>(toc[i].startSample - expected) / sfreq, "BAD_ACQ_SKIP", {}});
            }
        }
    }
    if (hasStart) {
        const std::filesystem::path sessionRecords = path / path_from_utf8(utf8_from_path(path.stem()) + ".rdat");
        records = read_records(sessionRecords, session->keys, offset, -1);
        for (std::size_t c = 0; c < session->channels.size(); ++c) {
            const Channel& channel = session->channels[c];
            auto own = read_records(channel.directory / path_from_utf8(channel.name + ".rdat"), session->keys, offset, static_cast<int>(c));
            records.insert(records.end(), own.begin(), own.end());
            for (const Segment& segment : channel.segments) {
                const std::filesystem::path segmentRecords = segment.data.parent_path() / path_from_utf8(utf8_from_path(segment.data.stem()) + ".rdat");
                auto ofSegment = read_records(segmentRecords, session->keys, offset, static_cast<int>(c));
                records.insert(records.end(), ofSegment.begin(), ofSegment.end());
            }
        }
        std::vector<std::vector<std::pair<std::int64_t, std::int64_t>>> runs;
        for (const Channel& channel : session->channels) {
            runs.push_back(runs_of(channel));
        }
        for (const Record& record : records) {
            const auto& own = runs[static_cast<std::size_t>(std::max(record.channel, 0))];
            // before the first discontinuity MNE-Python's (time - start), after one the time from the start of its
            // run; a record in the gap before a run is placed at the first sample of that run
            std::size_t run = 0;
            for (std::size_t r = 1; r < own.size(); ++r) {
                if (record.time >= own[r].second) {
                    run = r;
                }
            }
            double onset = run == 0 ? (static_cast<double>(record.time) - static_cast<double>(start)) / 1e6 : static_cast<double>(own[run].first) / sfreq + (static_cast<double>(record.time) - static_cast<double>(own[run].second)) / 1e6;
            if (run + 1 < own.size()) {
                onset = std::min(onset, static_cast<double>(own[run + 1].first) / sfreq);
            }
            std::vector<std::string> names;
            if (record.channel >= 0) {
                names.push_back(session->channels[static_cast<std::size_t>(record.channel)].name);
            }
            entries.push_back({onset, record.duration / 1e6, record.description, std::move(names)});
        }
    }
    std::ranges::stable_sort(entries, [](const Entry& a, const Entry& b) { return a.onset < b.onset; });
    Annotations annotations;
    for (Entry& e : entries) {
        annotations.append(e.onset, e.duration, std::move(e.description), std::move(e.channels));
    }
    session->annotations = detail::crop_annotations_as_set(annotations, static_cast<double>(session->samples) / sfreq);
    m_session = std::move(session);
    return {};
}

//=============================================================================================================

bool MEFReader::open(const std::filesystem::path& path)
{
    if (m_session && m_session->path == path) {
        return true;
    }
    auto loaded = load(path, "");
    if (!loaded) {
        Log::warning("{}", loaded.error().what());
    }
    return loaded.has_value();
}

//=============================================================================================================

Info MEFReader::info() const
{
    return m_session ? m_session->info : Info();
}

//=============================================================================================================

std::vector<double> MEFReader::readNativeSamples(int channel, long first, long last) const
{
    if (!m_session || channel < 0 || static_cast<std::size_t>(channel) >= m_session->channels.size() || first < 0 || last > m_session->samples || first >= last) {
        return {};
    }
    const Channel& ch = m_session->channels[static_cast<std::size_t>(channel)];
    std::vector<double> out(static_cast<std::size_t>(last - first), kNaN);
    for (const Segment& segment : ch.segments) {
        std::ifstream in;
        std::uintmax_t fileSize = 0;
        for (const BlockIndex& block : segment.blocks) {
            if (block.startSample >= last || block.startSample + static_cast<std::int64_t>(block.samples) <= first) {
                continue;
            }
            if (!in.is_open()) {
                std::error_code ec;
                fileSize = std::filesystem::file_size(segment.data, ec);
                in.open(segment.data, std::ios::binary);
                if (!in || ec) {
                    Log::warning("MEF: cannot read {}", utf8_from_path(segment.data));
                    break;
                }
            }
            // As pymef's check_block_crc: the block must fit the file and its bound, and its CRC must match
            std::vector<std::byte> bytes(kRedHeaderBytes);
            in.clear();
            in.seekg(block.fileOffset);
            if (!in.read(reinterpret_cast<char*>(bytes.data()), kRedHeaderBytes)) {
                Log::warning("MEF: a block of {} is cut short", ch.name);
                continue;
            }
            const auto blockBytes = le<std::uint32_t>(bytes, kRedBlockBytes);
            const std::uint64_t bound = (static_cast<std::uint64_t>(ch.maxBlockSamples) * 5U) + kRedHeaderBytes + 7U;
            if (blockBytes < kRedHeaderBytes || blockBytes > bound || static_cast<std::uint64_t>(block.fileOffset) + blockBytes > fileSize) {
                Log::warning("MEF: a block of {} has an invalid size", ch.name);
                continue;
            }
            bytes.resize(blockBytes);
            if (!in.read(reinterpret_cast<char*>(bytes.data() + kRedHeaderBytes), static_cast<std::streamsize>(blockBytes - kRedHeaderBytes))) {
                continue;
            }
            if (mef_crc(std::span<const std::byte>(bytes).subspan(4)) != le<std::uint32_t>(bytes, 0)) {
                Log::warning("MEF: a block of {} fails its CRC; its samples are NaN", ch.name);
                continue;
            }
            const auto flags = std::to_integer<std::uint8_t>(bytes[kRedFlags]);
            const int level = (flags & kRedLevel2Encryption) != 0 ? 2 : (flags & kRedLevel1Encryption) != 0 ? 1
                                                                                                            : 0;
            if (level > 0 && !m_session->keys.decrypt(std::span<std::byte>(bytes).subspan(kRedStatistics, 16), level)) {
                Log::warning("MEF: a block of {} needs the level {} password", ch.name, level);
                continue;
            }
            const auto decoded = red_decode(bytes, ch.maxBlockSamples);
            if (!decoded) {
                Log::warning("MEF: a block of {} is damaged; its samples are NaN", ch.name);
                continue;
            }
            for (std::size_t s = 0; s < decoded->size(); ++s) {
                const std::int64_t sample = block.startSample + static_cast<std::int64_t>(s);
                if (sample >= first && sample < last) {
                    const std::int32_t v = (*decoded)[s];
                    out[static_cast<std::size_t>(sample - first)] = v == kRedNaN ? kNaN : static_cast<double>(v);
                }
            }
        }
    }
    return out;
}

//=============================================================================================================

Eigen::MatrixXd MEFReader::read_raw_segment_double(long first, long last) const
{
    if (!m_session || first < 0 || last > m_session->samples || first >= last) {
        return {};
    }
    Eigen::MatrixXd out(static_cast<Eigen::Index>(m_session->channels.size()), last - first);
    for (Eigen::Index c = 0; c < out.rows(); ++c) {
        const std::vector<double> native = readNativeSamples(static_cast<int>(c), first, last);
        const double cal = m_session->cals[static_cast<std::size_t>(c)];
        for (Eigen::Index s = 0; s < out.cols(); ++s) {
            out(c, s) = native[static_cast<std::size_t>(s)] * cal;
        }
    }
    return out;
}

//=============================================================================================================

Eigen::MatrixXf MEFReader::read_raw_segment(long first, long last) const
{
    return read_raw_segment_double(first, last).cast<float>();
}

//=============================================================================================================

long MEFReader::sample_count() const
{
    return m_session ? m_session->samples : 0;
}

//=============================================================================================================

float MEFReader::sfreq() const
{
    return m_session ? m_session->info.sfreq : 0.0F;
}

//=============================================================================================================

int MEFReader::channel_count() const
{
    return m_session ? static_cast<int>(m_session->channels.size()) : 0;
}

//=============================================================================================================

std::string_view MEFReader::format_name() const
{
    return "MEF3";
}

//=============================================================================================================

bool MEFReader::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".mefd");
}

//=============================================================================================================

const Annotations& MEFReader::annotations() const
{
    static const Annotations none;
    return m_session ? m_session->annotations : none;
}

//=============================================================================================================

const MEFSubject& MEFReader::subject() const
{
    static const MEFSubject none;
    return m_session ? m_session->subject : none;
}

//=============================================================================================================

int MEFReader::accessLevel() const
{
    return m_session ? m_session->keys.access : 0;
}

//=============================================================================================================

const std::vector<double>& MEFReader::calibrations() const
{
    static const std::vector<double> none;
    return m_session ? m_session->cals : none;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Raw> mne::read_raw_mef(const std::filesystem::path& path, std::string_view password)
{
    auto reader = std::make_unique<MEFReader>();
    if (auto loaded = reader->load(path, password); !loaded) {
        return std::unexpected(loaded.error());
    }
    Annotations annotations = reader->annotations();
    Raw raw = reader->to_raw();
    raw.source = std::make_unique<RawReaderSource>(std::move(reader));
    raw.annotations = std::move(annotations);
    return raw;
}
