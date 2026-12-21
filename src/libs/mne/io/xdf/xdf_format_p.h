//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     xdf_format_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: the chunks of XDF 1.0 and the LSL conventions for channels, shared by XDFWriter and XDFReader.
 */

#ifndef IO_XDF_FORMAT_P_H
#define IO_XDF_FORMAT_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/channel_info.h>
#include <mne/core/constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

inline constexpr std::uint16_t kTagFileHeader = 1;   /**< XML with the file's version and date. */
inline constexpr std::uint16_t kTagStreamHeader = 2; /**< Stream id and the stream's LSL description (XML). */
inline constexpr std::uint16_t kTagSamples = 3;      /**< Stream id, sample count and samples. */
inline constexpr std::uint16_t kTagClockOffset = 4;  /**< Stream id, collection time and offset (two doubles). */
inline constexpr std::uint16_t kTagBoundary = 5;     /**< 16 bytes that let a reader find the next chunk. */
inline constexpr std::uint16_t kTagStreamFooter = 6; /**< Stream id and the stream's summary (XML). */

/** The content of every Boundary chunk. */
inline constexpr std::array<unsigned char, 16> kBoundaryUuid = {0x43, 0xA5, 0x46, 0xDC, 0xCB, 0xF5, 0x41, 0x0F, 0xB3, 0x0E, 0xD5, 0x46, 0x73, 0x83, 0xCB, 0xE4};

/** Appends @p value little-endian. */
template<typename T>
void put_le(std::string& out, T value)
{
    if constexpr (std::endian::native == std::endian::big) {
        value = std::byteswap(value);
    }
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    out.append(bytes, sizeof(T));
}

inline void put_uint32(std::string& out, std::uint32_t value)
{
    put_le(out, value);
}

inline void put_double(std::string& out, double value)
{
    put_le(out, std::bit_cast<std::uint64_t>(value));
}

inline void put_float(std::string& out, float value)
{
    put_le(out, std::bit_cast<std::uint32_t>(value));
}

/** A variable-length number: its width (1, 4 or 8 bytes), then the number. */
inline void put_varlen(std::string& out, std::uint64_t value)
{
    if (value <= 0xFFU) {
        out += static_cast<char>(1);
        out += static_cast<char>(value);
    } else if (value <= 0xFFFFFFFFU) {
        out += static_cast<char>(4);
        put_le(out, static_cast<std::uint32_t>(value));
    } else {
        out += static_cast<char>(8);
        put_le(out, value);
    }
}

/** A string value of a sample: its length as a variable-length number, then its bytes. */
inline void put_string(std::string& out, std::string_view text)
{
    put_varlen(out, text.size());
    out += text;
}

/** A chunk: its length (tag and content) as a variable-length number, the tag, the content. */
inline void put_chunk(std::string& out, std::uint16_t tag, std::string_view content)
{
    put_varlen(out, content.size() + 2);
    put_le(out, tag);
    out += content;
}

/** @p text with &, <, > and " escaped for XML. */
inline std::string xml_escape(std::string_view text)
{
    std::string out;
    for (char ch : text) {
        switch (ch) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            default:
                out += ch;
        }
    }
    return out;
}

/** The LSL unit of a channel: microvolts for voltages (the LSL convention), else its SI unit. */
inline std::string xdf_unit(const ChannelInfo& ch)
{
    switch (ch.unit) {
        case FIFF_UNIT_V:
            return ch.kind == FIFFV_STIM_CH ? "n/a" : "microvolts";
        case FIFF_UNIT_T:
            return "T";
        case FIFF_UNIT_T_M:
            return "T/m";
        case FIFF_UNIT_MOL:
            return "M";
        case FIFF_UNIT_CEL:
            return "C";
        default:
            return "n/a";
    }
}

/** The factor from SI units to the unit of xdf_unit(). */
inline double xdf_scale(const ChannelInfo& ch)
{
    return ch.unit == FIFF_UNIT_V && ch.kind != FIFFV_STIM_CH ? 1e6 : 1.0;
}

/** The LSL channel type of a channel. */
inline std::string xdf_channel_type(const ChannelInfo& ch)
{
    switch (ch.kind) {
        case FIFFV_EEG_CH:
            return "EEG";
        case FIFFV_MEG_CH:
        case FIFFV_REF_MEG_CH:
            return "MEG";
        case FIFFV_EOG_CH:
            return "EOG";
        case FIFFV_ECG_CH:
            return "ECG";
        case FIFFV_EMG_CH:
            return "EMG";
        case FIFFV_STIM_CH:
            return "Stim";
        case FIFFV_FNIRS_CH:
            return ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO ? "HbO" : (ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBR ? "HbR" : "NIRS");
        default:
            return "Misc";
    }
}

} // namespace mne::detail

#endif // IO_XDF_FORMAT_P_H
