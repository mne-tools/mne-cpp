//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sweep_trace_source.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SweepTraceSource, the streamed raw data of a real-time sweep view as a TraceSource.
 */

#ifndef VIZ_SWEEP_TRACE_SOURCE_H
#define VIZ_SWEEP_TRACE_SOURCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "../views/sweep_buffer.h"
#include "../views/trace_source.h"
#include <mne/engine/nodes/raw_display_buffer.h>
#include <mne/core/projection.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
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

/**
 * @brief The streamed raw data of a real-time sweep view: corrected, filtered and written into a sweeping window.
 *
 * Every incoming block is corrected with the SSP projectors and the CTF compensator, optionally reduced with
 * SPHARA and filtered (mne::RawDisplayBuffer), then written into a SweepBuffer whose columns are the samples the view
 * shows: new samples overwrite the previous sweep from the left. Trigger flanks on one stimulus channel are
 * detected and kept as columns of the current and the previous sweep. Freezing keeps showing a copy while data
 * go on streaming.
 *
 * As a TraceSource the channels are those of the Info, the samples are the columns 0 .. window() - 1 and the
 * values those of the displayed layer (filtered while a filter is active, the frozen copy while frozen).
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT SweepTraceSource : public TraceSource
{
public:
    /** Trigger flanks per channel: buffer column and value. */
    using TriggerMap = std::map<int, std::vector<std::pair<int, double>>>;

    /** Reports the number of triggers detected since the last reset and the flanks of the current sweep. */
    using TriggerCallback = std::function<void(int, const TriggerMap&)>;

    //=========================================================================================================
    /**
     * Creates an empty source with a window of 10 s at 1024 Hz.
     *
     * @since 3.0.0
     */
    SweepTraceSource();

    //=========================================================================================================
    /**
     * Sets the channels and clears the sweep; resets projection, compensator, filter state and SPHARA channels.
     *
     * @param[in] info  Measurement info, shared with the host: marking a channel bad edits its bads.
     *
     * @since 3.0.0
     */
    void set_info(std::shared_ptr<Info> info);

    //=========================================================================================================
    /**
     * @return The measurement info, never null.
     *
     * @since 3.0.0
     */
    const std::shared_ptr<Info>& info() const
    {
        return m_info;
    }

    //=========================================================================================================
    /**
     * Loads the SPHARA bases from a directory and builds the default BabyMEG operator (270 and 105 basis
     * functions).
     *
     * @param[in] directory     Directory of the SPHARA basis files.
     *
     * @since 3.0.0
     */
    void load_sphara(const std::string& directory);

    //=========================================================================================================
    /**
     * Sets the window of the sweep: sfreq times seconds samples, rounded up.
     *
     * @param[in] sfreq     Sampling frequency in Hz.
     * @param[in] seconds   Window length in seconds.
     * @param[in] zero      Whether to zero the stored samples; otherwise those that remain are kept.
     *
     * @since 3.0.0
     */
    void set_sampling(double sfreq, int seconds, bool zero = false);

    //=========================================================================================================
    /**
     * @return The sampling frequency in Hz.
     *
     * @since 3.0.0
     */
    double sfreq() const
    {
        return m_sfreq;
    }

    //=========================================================================================================
    /**
     * @return The window length in seconds.
     *
     * @since 3.0.0
     */
    int window_seconds() const
    {
        return m_seconds;
    }

    //=========================================================================================================
    /**
     * @return The samples per sweep.
     *
     * @since 3.0.0
     */
    int window() const
    {
        return m_sweep.window();
    }

    //=========================================================================================================
    /**
     * Corrects, filters and writes blocks into the sweep and detects their trigger flanks.
     *
     * @param[in] blocks    Blocks of channels x samples; processing stops at a block whose row count does not
     *                      match the channels.
     *
     * @return Whether any block was written.
     *
     * @since 3.0.0
     */
    bool add_data(std::span<const Eigen::MatrixXd> blocks);

    //=========================================================================================================
    /**
     * @return The last written block of the displayed layer, unwrapped.
     *
     * @since 3.0.0
     */
    Eigen::MatrixXd last_block() const;

    //=========================================================================================================
    /**
     * @return The column of the sweep cursor: the write position, less the filter delay while filtering, or the
     *         frozen write position while frozen.
     *
     * @since 3.0.0
     */
    int cursor() const;

    //=========================================================================================================
    /**
     * @return The stream sample at column 0 of the current sweep.
     *
     * @since 3.0.0
     */
    int sweep_start() const
    {
        return m_sweep.sweep_start();
    }

    //=========================================================================================================
    /**
     * @param[in] column    Column of the window.
     *
     * @return The stream sample shown at @p column, -1 outside the window or before the first sample.
     *
     * @since 3.0.0
     */
    int sample_at_column(int column) const
    {
        return m_sweep.sample_at_column(column);
    }

    //=========================================================================================================
    /**
     * @param[in] channel   Channel index.
     * @param[in] column    Column of the window.
     *
     * @return The displayed value, 0 for an invalid channel or column.
     *
     * @since 3.0.0
     */
    double value(int channel, int column) const;

    // ── Display ───────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * Freezes or thaws the display; freezing keeps a copy of the sweep and its triggers.
     *
     * @param[in] frozen    Whether to freeze.
     *
     * @since 3.0.0
     */
    void set_frozen(bool frozen);

    //=========================================================================================================
    /**
     * @return Whether the display is frozen.
     *
     * @since 3.0.0
     */
    bool frozen() const
    {
        return m_sweep.frozen();
    }

    //=========================================================================================================
    /**
     * Sets the amplitude of a full half row per channel type: keys are FIFF_UNIT_T_M (gradiometers), FIFF_UNIT_T
     * (magnetometers and reference MEG) and the channel kinds FIFFV_EEG_CH, FIFFV_EOG_CH, FIFFV_STIM_CH and
     * FIFFV_MISC_CH; channels of other kinds (e.g. FIFFV_FNIRS_CH) look up their kind.
     *
     * @param[in] scale_map     Amplitudes in physical units.
     *
     * @since 3.0.0
     */
    void set_scale_map(std::map<int, float> scale_map);

    //=========================================================================================================
    /**
     * @return The amplitudes per channel type.
     *
     * @since 3.0.0
     */
    const std::map<int, float>& scale_map() const
    {
        return m_scaleMap;
    }

    //=========================================================================================================
    /**
     * @param[in] channel   Channel index.
     *
     * @return The amplitude that fills half the row of the channel: its scale or the default of its type.
     *
     * @since 3.0.0
     */
    double amplitude_max(int channel) const;

    //=========================================================================================================
    /**
     * @param[in] color     Colour of the traces while not frozen.
     *
     * @since 3.0.0
     */
    void set_signal_color(Color color)
    {
        m_signalColor = color;
    }

    //=========================================================================================================
    /**
     * @return The colour of the traces while not frozen.
     *
     * @since 3.0.0
     */
    Color signal_color() const
    {
        return m_signalColor;
    }

    //=========================================================================================================
    /**
     * Gives channels their own colours while not frozen, e.g. by channel type.
     *
     * @param[in] colors    Colours by channel index; channels beyond the list use the signal colour.
     *
     * @since 3.0.0
     */
    void set_channel_colors(std::vector<Color> colors)
    {
        m_channelColors = std::move(colors);
    }

    //=========================================================================================================
    /**
     * @return The colours by channel index of set_channel_colors().
     *
     * @since 3.0.0
     */
    const std::vector<Color>& channel_colors() const
    {
        return m_channelColors;
    }

    //=========================================================================================================
    /**
     * @return The colour of the traces while frozen.
     *
     * @since 3.0.0
     */
    static constexpr Color frozen_color()
    {
        return {128, 128, 128};
    }

    //=========================================================================================================
    /**
     * Marks a channel bad or good in the info and recomputes the projection without the bad channels.
     *
     * @param[in] channel   Channel index.
     * @param[in] bad       Whether the channel is bad.
     *
     * @return Whether the marking changed.
     *
     * @since 3.0.0
     */
    bool set_channel_bad(int channel, bool bad);

    // ── Processing ────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * @param[in] projs     The SSP projectors; stored in the info.
     *
     * @since 3.0.0
     */
    void update_projection(const std::vector<Projection>& projs);

    //=========================================================================================================
    /**
     * @param[in] to    Compensator, as Compensation.kind.
     *
     * @since 3.0.0
     */
    void update_compensator(int to);

    //=========================================================================================================
    /**
     * @param[in] active    Whether SPHARA is applied.
     *
     * @since 3.0.0
     */
    void set_sphara_active(bool active);

    //=========================================================================================================
    /**
     * @param[in] system    Acquisition system: "VectorView", "BabyMEG" or "EEG".
     * @param[in] first     Basis functions of the first operator.
     * @param[in] second    Basis functions of the second operator.
     *
     * @since 3.0.0
     */
    void update_sphara_options(const std::string& system, int first, int second);

    //=========================================================================================================
    /**
     * @param[in] kernels   The filters.
     *
     * @since 3.0.0
     */
    void set_filters(std::vector<FilterKernel> kernels);

    //=========================================================================================================
    /**
     * @param[in] active    Whether the filters are applied.
     *
     * @since 3.0.0
     */
    void set_filter_active(bool active);

    //=========================================================================================================
    /**
     * @param[in] type  Channel type to filter: "MEG", "EEG" or "All".
     *
     * @since 3.0.0
     */
    void set_filter_channel_type(const std::string& type);

    //=========================================================================================================
    /**
     * @return The block processing: correction, SPHARA, filters and trigger detection.
     *
     * @since 3.0.0
     */
    const RawDisplayBuffer& display() const
    {
        return m_display;
    }

    // ── Triggers ──────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * Sets the trigger detection; a new channel forgets the flanks detected so far.
     *
     * @param[in] active        Whether flanks are detected.
     * @param[in] channel       Name of the stimulus channel.
     * @param[in] threshold     Threshold of a flank.
     *
     * @since 3.0.0
     */
    void set_trigger_detection(bool active, const std::string& channel, double threshold);

    //=========================================================================================================
    /**
     * @return Whether trigger flanks are detected.
     *
     * @since 3.0.0
     */
    bool trigger_detection_active() const
    {
        return m_display.trigger_detection_active();
    }

    //=========================================================================================================
    /**
     * @return The name of the stimulus channel.
     *
     * @since 3.0.0
     */
    const std::string& trigger_channel_name() const
    {
        return m_triggerChannel;
    }

    //=========================================================================================================
    /**
     * @return The flanks of the current sweep (of the frozen copy while frozen), empty while detection is off.
     *
     * @since 3.0.0
     */
    std::vector<std::pair<int, double>> detected_triggers() const;

    //=========================================================================================================
    /**
     * @return The flanks of the previous sweep (of the frozen copy while frozen), empty while detection is off.
     *
     * @since 3.0.0
     */
    std::vector<std::pair<int, double>> previous_triggers() const;

    //=========================================================================================================
    /**
     * @return The flanks on screen: those of the current sweep left of the cursor, those of the previous sweep
     *         from the cursor on.
     *
     * @since 3.0.0
     */
    std::vector<std::pair<int, double>> visible_triggers() const;

    //=========================================================================================================
    /**
     * @return The number of triggers detected since the last reset.
     *
     * @since 3.0.0
     */
    int detected_trigger_count() const
    {
        return m_detectedCount;
    }

    //=========================================================================================================
    /**
     * Restarts counting the detected triggers.
     *
     * @since 3.0.0
     */
    void reset_trigger_counter()
    {
        m_detectedCount = 0;
    }

    //=========================================================================================================
    /**
     * @param[in] callback  Called after a block with trigger flanks; may be empty.
     *
     * @since 3.0.0
     */
    void set_trigger_callback(TriggerCallback callback)
    {
        m_triggerCallback = std::move(callback);
    }

    //=========================================================================================================
    /**
     * Zeroes the sweep and the filter state.
     *
     * @since 3.0.0
     */
    void clear();

    // ── TraceSource ───────────────────────────────────────────────────

    int channel_count() const override;
    std::optional<Channel> channel(int index) const override;
    float value_at(int index, int sample) const override;
    int sample_count() const override;
    TraceVertices vertices(int index, int first, int last, int pixel_width) const override;

private:
    void start_sweep();
    const SweepBuffer::Matrix& layer() const;

    double m_sfreq = 1024.0;
    int m_seconds = 10;
    int m_detectedCount = 0;
    std::string m_triggerChannel;

    std::shared_ptr<Info> m_info;
    RawDisplayBuffer m_display;
    SweepBuffer m_sweep;

    TriggerMap m_triggers;
    TriggerMap m_previousTriggers;
    TriggerMap m_frozenTriggers;
    TriggerMap m_frozenPreviousTriggers;
    std::map<int, float> m_scaleMap;
    Color m_signalColor{0, 0, 139};
    std::vector<Color> m_channelColors;
    TriggerCallback m_triggerCallback;
};

} // namespace mne::viz

#endif // VIZ_SWEEP_TRACE_SOURCE_H
