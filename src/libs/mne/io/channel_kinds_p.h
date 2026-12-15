//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_kinds_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: the channel of a channel type as mne.create_info makes it, for the readers of mne_io.
 */

#ifndef IO_CHANNEL_KINDS_P_H
#define IO_CHANNEL_KINDS_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/channel_info.h>
#include <mne/core/constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne::detail
{

/** Kind, coil type, unit and coordinate frame of a channel type, as mne.create_info (MNE-Python 1.13). */
struct ChannelKind
{
    std::string_view type;
    std::int32_t kind;
    std::int32_t coil;
    std::int32_t unit;
    std::int32_t frame;
};

inline constexpr std::array<ChannelKind, 29> kChannelKinds{{{"eeg", 2, 1, 107, 4},
                                                            {"eog", 202, 0, 107, 0},
                                                            {"ecg", 402, 0, 107, 0},
                                                            {"emg", 302, 0, 107, 0},
                                                            {"misc", 502, 0, -1, 0},
                                                            {"stim", 3, 0, 107, 0},
                                                            {"seeg", 802, 1, 107, 4},
                                                            {"ecog", 902, 1, 107, 4},
                                                            {"dbs", 803, 1, 107, 4},
                                                            {"resp", 602, 0, 107, 0},
                                                            {"bio", 102, 0, 107, 0},
                                                            {"gsr", 1300, 0, 110, 0},
                                                            {"temperature", 1200, 0, 114, 0},
                                                            {"hbo", 1100, 300, 6, 4},
                                                            {"hbr", 1100, 301, 6, 4},
                                                            {"fnirs_cw_amplitude", 1100, 302, 107, 4},
                                                            {"fnirs_od", 1100, 303, -1, 4},
                                                            {"fnirs_fd_ac_amplitude", 1100, 304, 107, 4},
                                                            {"fnirs_fd_phase", 1100, 305, 7, 4},
                                                            {"fnirs_td_gated_amplitude", 1100, 306, 0, 4},
                                                            {"fnirs_td_moments_intensity", 1100, 307, 0, 4},
                                                            {"fnirs_td_moments_mean", 1100, 308, 3, 4},
                                                            {"fnirs_td_moments_variance", 1100, 309, 118, 4},
                                                            {"syst", 900, 0, -1, 0},
                                                            {"exci", 920, 0, -1, 0},
                                                            {"ias", 910, 0, -1, 0},
                                                            {"chpi", 700, 0, -1, 0},
                                                            {"eyegaze", 1400, 400, 210, 0},
                                                            {"pupil", 1400, 401, -1, 0}}};

/** @param[in] type   A channel type of MNE-Python. @return Its kind, or none for a type create_info does not know. */
inline std::optional<ChannelKind> channel_kind(std::string_view type)
{
    for (const ChannelKind& k : kChannelKinds) {
        if (k.type == type) {
            return k;
        }
    }
    return std::nullopt;
}

/**
 * @param[in] name    The channel name.
 * @param[in] type    A channel type create_info knows (else EEG).
 * @param[in] index   The index of the channel (scanno and logno are index + 1).
 *
 * @return The channel as mne.create_info makes it: cal and range 1, location unknown (NaN).
 */
inline ChannelInfo make_channel(const std::string& name, std::string_view type, int index)
{
    const ChannelKind k = channel_kind(type).value_or(kChannelKinds.front());
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = k.kind;
    ch.chpos.coil_type = k.coil;
    ch.unit = k.unit;
    ch.unit_mul = 0;
    ch.coord_frame = k.frame;
    ch.cal = 1.0f;
    ch.range = 1.0f;
    ch.scanNo = index + 1;
    ch.logNo = index + 1;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    ch.chpos.r0.setConstant(nan);
    ch.chpos.ex.setConstant(nan);
    ch.chpos.ey.setConstant(nan);
    ch.chpos.ez.setConstant(nan);
    return ch;
}

} // namespace mne::detail

#endif // IO_CHANNEL_KINDS_P_H
