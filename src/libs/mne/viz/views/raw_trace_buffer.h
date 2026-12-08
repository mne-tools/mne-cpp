//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_trace_buffer.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RawTraceBuffer: a TraceBuffer whose channels come from the measurement info of a recording.
 *           Replaces the Qt adapter ChannelDataModel of mne_viz_qt (2.x RtFiffRawViewModel lineage).
 */

#ifndef VIZ_RAW_TRACE_BUFFER_H
#define VIZ_RAW_TRACE_BUFFER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "trace_buffer.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A TraceBuffer whose channels are described by the measurement info of a recording: names, type labels
 * ("MEG grad", "MEG mag", "EEG", "EOG", "ECG", "EMG", "STIM", "MISC"), a dark colour per channel kind readable on a
 * light background, the bad channels, and the amplitude scales of MNE Browse and MNE Scan per kind, with separate
 * scales for gradiometers and magnetometers (@ref meg_grad_scale_key, @ref meg_mag_scale_key).
 *
 * Virtual channels of the host (derived traces without a recorded row) follow the recorded ones. mark_bad() also
 * updates the bad channels of the info. Hand the buffer to a TraceBrowserClient with set_source() and call its
 * data_changed() from a listener (add_listener()).
 *
 * @snippet ex_acq_devices/main.cpp raw_trace_buffer_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT RawTraceBuffer : public TraceBuffer
{
public:
    /** Scale map key of MEG gradiometers (unit T/m). */
    static constexpr int meg_grad_scale_key = -1;
    /** Scale map key of MEG magnetometers (unit T). */
    static constexpr int meg_mag_scale_key = -2;

    //=========================================================================================================
    /**
     * Constructs an empty buffer with the default scales and a dark green signal colour.
     *
     * @since 3.0.0
     */
    RawTraceBuffer();

    //=========================================================================================================
    /**
     * Describes the channels by a measurement info and takes its sampling frequency as the sample rate; the stored
     * samples are cleared.
     *
     * @param[in] info   The measurement info; its bad channels change with mark_bad().
     *
     * @since 3.0.0
     */
    void set_info(std::shared_ptr<Info> info);

    //=========================================================================================================
    /**
     * @return The measurement info, or nullptr before set_info().
     *
     * @since 3.0.0
     */
    std::shared_ptr<Info> info() const;

    //=========================================================================================================
    /**
     * Sets the virtual channels that follow the recorded ones; the stored samples stay.
     *
     * @param[in] channels   Their descriptions; default_scale is the amplitude of a full row, and they are marked
     *                       virtual.
     *
     * @since 3.0.0
     */
    void set_virtual_channels(std::vector<ChannelSpec> channels);

    //=========================================================================================================
    /**
     * Sets the scales by the names MNE Browse stores them under: "MEG_grad", "MEG_mag", "MEG_EEG", "MEG_EOG",
     * "MEG_EMG", "MEG_ECG", "MEG_MISC" and "MEG_STIM"; other names are ignored.
     *
     * @param[in] scales   Amplitude of a full row by name.
     *
     * @since 3.0.0
     */
    void set_scale_map_by_name(const std::map<std::string, double>& scales);

    //=========================================================================================================
    /**
     * Marks a channel bad or good, in the view and in the bad channels of the info.
     *
     * @param[in] channel   Index of the channel.
     * @param[in] bad       Whether it is bad.
     *
     * @since 3.0.0
     */
    void mark_bad(int channel, bool bad);

    //=========================================================================================================
    /**
     * @return The default amplitude scales by channel kind, and for MEG by @ref meg_grad_scale_key and
     *         @ref meg_mag_scale_key.
     *
     * @since 3.0.0
     */
    static std::map<int, float> default_scale_map();

    //=========================================================================================================
    /**
     * Describes the channels of a measurement info as the buffer shows them.
     *
     * @param[in] info   The measurement info.
     *
     * @return One description per channel of the info.
     *
     * @since 3.0.0
     */
    static std::vector<ChannelSpec> channel_specs(const Info& info);

private:
    std::vector<ChannelSpec> specs() const;

    mutable std::mutex m_lock;          /**< Guards the info and the virtual channels. */
    std::shared_ptr<Info> m_info;       /**< The measurement info. */
    std::vector<ChannelSpec> m_virtual; /**< The virtual channels. */
};

} // namespace mne::viz

#endif // VIZ_RAW_TRACE_BUFFER_H
