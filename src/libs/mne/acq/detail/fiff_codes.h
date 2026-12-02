//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_codes.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FIFF channel kinds and units as numbers, and their StreamChannelKind and StreamUnit, without the FIFF library.
 */

#ifndef ACQ_FIFF_CODES_H
#define ACQ_FIFF_CODES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../stream_info.h"

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

/** FIFF channel kinds (FIFFV_*_CH). */
namespace fiff_kind
{
inline constexpr int kMeg = 1;
inline constexpr int kEeg = 2;
inline constexpr int kStim = 3;
inline constexpr int kEog = 202;
inline constexpr int kRefMeg = 301;
inline constexpr int kEmg = 302;
inline constexpr int kEcg = 402;
inline constexpr int kMisc = 502;
inline constexpr int kResp = 602;
inline constexpr int kSeeg = 802;
inline constexpr int kDbs = 803;
inline constexpr int kEcog = 902;
inline constexpr int kFnirs = 1100;
inline constexpr int kTemperature = 1200;
inline constexpr int kGalvanic = 1300;
} // namespace fiff_kind

/** FIFF units (FIFF_UNIT_*). */
namespace fiff_unit
{
inline constexpr int kNone = -1;
inline constexpr int kMeter = 1;
inline constexpr int kSecond = 3;
inline constexpr int kAmpere = 4;
inline constexpr int kMol = 6;
inline constexpr int kPascal = 103;
inline constexpr int kWatt = 105;
inline constexpr int kVolt = 107;
inline constexpr int kOhm = 109;
inline constexpr int kTesla = 112;
inline constexpr int kCelsius = 114;
inline constexpr int kTeslaPerMeter = 201;
inline constexpr int kAmpereMeter = 202;
} // namespace fiff_unit

/** FIFF coordinate frames (FIFFV_COORD_*). */
namespace fiff_coord
{
inline constexpr int kUnknown = 0;
inline constexpr int kDevice = 1;
inline constexpr int kHead = 4;
} // namespace fiff_coord

struct FIFFKindCode
{
    StreamChannelKind kind;
    int fiff;
};

/** First match wins in both directions, so the canonical FIFF kind of a StreamChannelKind comes first. */
inline constexpr FIFFKindCode kAcqFiffKinds[] = {
    {StreamChannelKind::Eeg, fiff_kind::kEeg},
    {StreamChannelKind::Meg, fiff_kind::kMeg},
    {StreamChannelKind::Meg, fiff_kind::kRefMeg},
    {StreamChannelKind::Opm, fiff_kind::kMeg},
    {StreamChannelKind::Ecg, fiff_kind::kEcg},
    {StreamChannelKind::Eog, fiff_kind::kEog},
    {StreamChannelKind::Emg, fiff_kind::kEmg},
    {StreamChannelKind::Seeg, fiff_kind::kSeeg},
    {StreamChannelKind::Ecog, fiff_kind::kEcog},
    {StreamChannelKind::Dbs, fiff_kind::kDbs},
    {StreamChannelKind::Fnirs, fiff_kind::kFnirs},
    {StreamChannelKind::Respiration, fiff_kind::kResp},
    {StreamChannelKind::Gsr, fiff_kind::kGalvanic},
    {StreamChannelKind::Stim, fiff_kind::kStim},
    {StreamChannelKind::Marker, fiff_kind::kStim},
    {StreamChannelKind::Temperature, fiff_kind::kTemperature},
    {StreamChannelKind::Misc, fiff_kind::kMisc},
};

struct FIFFUnitCode
{
    StreamUnit unit;
    int fiff;
};

inline constexpr FIFFUnitCode kAcqFiffUnits[] = {
    {StreamUnit::None, fiff_unit::kNone},
    {StreamUnit::Volt, fiff_unit::kVolt},
    {StreamUnit::Ampere, fiff_unit::kAmpere},
    {StreamUnit::Tesla, fiff_unit::kTesla},
    {StreamUnit::TeslaPerMeter, fiff_unit::kTeslaPerMeter},
    {StreamUnit::AmpereMeter, fiff_unit::kAmpereMeter},
    {StreamUnit::DegreeCelsius, fiff_unit::kCelsius},
    {StreamUnit::Second, fiff_unit::kSecond},
    {StreamUnit::Ohm, fiff_unit::kOhm},
    {StreamUnit::Watt, fiff_unit::kWatt},
    {StreamUnit::Pascal, fiff_unit::kPascal},
    {StreamUnit::Molar, fiff_unit::kMol},
    {StreamUnit::Meter, fiff_unit::kMeter},
};

/** @return The FIFF kind of @p kind, FIFFV_MISC_CH if it has none. */
constexpr int fiff_kind_of(StreamChannelKind kind) noexcept
{
    for (const FIFFKindCode& m : kAcqFiffKinds) {
        if (m.kind == kind) {
            return m.fiff;
        }
    }
    return fiff_kind::kMisc;
}

/** @return The StreamChannelKind of FIFF kind @p fiff, Unknown if it has none. */
constexpr StreamChannelKind acq_kind_of(int fiff) noexcept
{
    for (const FIFFKindCode& m : kAcqFiffKinds) {
        if (m.fiff == fiff) {
            return m.kind;
        }
    }
    return StreamChannelKind::Unknown;
}

/** @return The FIFF unit of @p unit, FIFF_UNIT_NONE if it has none. */
constexpr int fiff_unit_of(StreamUnit unit) noexcept
{
    for (const FIFFUnitCode& m : kAcqFiffUnits) {
        if (m.unit == unit) {
            return m.fiff;
        }
    }
    return fiff_unit::kNone;
}

/** @return The StreamUnit of FIFF unit @p fiff, Unknown if it has none. */
constexpr StreamUnit acq_unit_of(int fiff) noexcept
{
    for (const FIFFUnitCode& m : kAcqFiffUnits) {
        if (m.fiff == fiff) {
            return m.unit;
        }
    }
    return StreamUnit::Unknown;
}

/** @return The coordinate frame FIFF readers give a channel of kind @p fiff, as MNE-Python does. */
constexpr int fiff_coord_frame_of(int fiff) noexcept
{
    switch (fiff) {
        case fiff_kind::kMeg:
        case fiff_kind::kRefMeg:
            return fiff_coord::kDevice;
        case fiff_kind::kEeg:
        case fiff_kind::kEcog:
        case fiff_kind::kSeeg:
        case fiff_kind::kDbs:
        case fiff_kind::kFnirs:
            return fiff_coord::kHead;
        default:
            return fiff_coord::kUnknown;
    }
}

} // namespace mne::detail

#endif // ACQ_FIFF_CODES_H
