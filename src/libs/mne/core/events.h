//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     events.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     July 2012
 * @brief    Stim-channel event list (sample, previous value, new value triples) with detection and selection helpers.
 *
 * Events are the standard integer representation of trigger / stim
 * information: each event is a @c (sample, previous_value, new_value)
 * triple. The @ref mne::Events class owns one such list and exposes the
 * operations on it: detect events on a stim channel of a @ref mne::Raw
 * (parity with @c mne.find_events), select, merge and count them by code,
 * and make events at regular intervals. Reading and writing event files
 * (FIFF or text) is done by read_events() and write_events() in
 * @c fiff_events_io.h.
 */

#ifndef CORE_EVENTS_H
#define CORE_EVENTS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class Raw;
struct AverageCategory;

//=============================================================================================================
/**
 * @brief Event list: (sample, prev, new) integer triples with detect / select / merge helpers.
 *
 * The events of @c mne.find_events and @c mne.read_events; read_events()
 * and write_events() in @c fiff_events_io.h read and write them as
 * @c -eve.fif or text files. Used by @ref Epochs and the batch-averaging
 * path in @ref FiffEvokedSet to drive epoch extraction.
 *
 * @snippet ex_fiff_api/main.cpp fiff_events_usage
 */
class CORESHARED_EXPORT Events
{
public:
    /** Constructs an empty event list. */
    Events() = default;

    //=========================================================================================================
    /**
     * Constructs an event list.
     *
     * @param[in] events   Events, one row [sample, before, after] each.
     */
    explicit Events(Eigen::MatrixXi events)
    : events(std::move(events))
    {
    }

    //=========================================================================================================
    /**
     * Finds the trigger events of a stimulus channel, like mne.find_events.
     *
     * @param[in] raw            The recording.
     * @param[in] stim_channel   Name of the stimulus channel; matched as same_channel() does ("STI014" finds "STI 014").
     * @param[in] mask           Bits of the channel value that count.
     * @param[in] leading_edge   Only changes from 0 to a non-zero value, rather than every change.
     *
     * @return The events, which may be none, or why there are none: NotFound if the channel is
     *         missing, Io if its data cannot be read.
     */
    [[nodiscard]] static mne::Expected<Events> find_events(const Raw& raw,
                                                           std::string_view stim_channel = "STI 014",
                                                           unsigned int mask = 0xFFFFFFFF,
                                                           bool leading_edge = true);

    /** @return The number of events. */
    int num_events() const
    {
        return static_cast<int>(events.rows());
    }

    /** @return Whether there is no event. */
    bool empty() const
    {
        return events.rows() == 0;
    }

    //=========================================================================================================
    /**
     * Checks whether an event matches an averaging category, as MNE-C's mne_process_raw does.
     *
     * @param[in] cat         The category.
     * @param[in] events      Events, one row [sample, before, after] each.
     * @param[in] event_idx   Row of the event.
     *
     * @return Whether the event matches, including the category's conditions on the events around it.
     */
    static bool match_event(const AverageCategory& cat, const Eigen::MatrixXi& events, int event_idx);

    //=========================================================================================================
    /**
     * Selects events by code, like mne.pick_events.
     *
     * @param[in] include   Codes to keep; if none, all codes except @\p exclude are kept.
     * @param[in] exclude   Codes to drop when @p include is empty.
     * @param[in] step      Also match the code before the step (column 1).
     *
     * @return The selected events in their original order.
     */
    Events pick(const std::vector<int>& include, const std::vector<int>& exclude = {}, bool step = false) const;

    //=========================================================================================================
    /**
     * Replaces codes in both code columns by a new one, like mne.merge_events.
     *
     * @param[in] ids               Codes to replace.
     * @param[in] new_id            The new code.
     * @param[in] replace_events    If false, the original events are kept as well, sorted by row.
     *
     * @return The merged events.
     */
    Events merge(const std::vector<int>& ids, int new_id, bool replace_events = true) const;

    //=========================================================================================================
    /**
     * Counts the events per code (column 2), like mne.count_events.
     *
     * @param[in] ids   Codes to report (0 if absent); if none, every code that occurs.
     *
     * @return The number of events with each code.
     */
    std::map<int, int> count(const std::vector<int>& ids = {}) const;

    //=========================================================================================================
    /**
     * Concatenates the events of consecutive recordings, like mne.concatenate_events.
     *
     * @param[in] events        Events of each recording.
     * @param[in] first_samps   First sample of each recording.
     * @param[in] last_samps    Last sample of each recording.
     *
     * @return Events on the sample axis of the concatenated recording (none if the list lengths differ).
     */
    static Events concatenate(const std::vector<Events>& events, const std::vector<int>& first_samps, const std::vector<int>& last_samps);

    //=========================================================================================================
    /**
     * Find the samples where all stimulus channels change at once, like mne.find_stim_steps.
     *
     * @param[in] stim_data   Stimulus channel data (channels x samples); steps carry the values of the first row.
     * @param[in] first_samp  Sample number of the first column.
     * @param[in] pad_start   If set, a step from this value at sample 0 is added when the data start elsewhere.
     * @param[in] pad_stop    If set, a step to this value after the last sample is added.
     * @param[in] merge      Merge steps at most |merge| samples apart (> 0: into the later, < 0: into the earlier).
     *
     * @return Steps as [sample, value before, value after].
     */
    static Events find_stim_steps(const Eigen::MatrixXi& stim_data,
                                  int first_samp,
                                  std::optional<int> pad_start = std::nullopt,
                                  std::optional<int> pad_stop = std::nullopt,
                                  int merge = 0);

    //=========================================================================================================
    /**
     * Events at regular intervals, like mne.make_fixed_length_events.
     *
     * @param[in] raw        The recording.
     * @param[in] id         Event code.
     * @param[in] start      First event time in s.
     * @param[in] stop       Time in s after which no event may start (negative: end of the recording).
     * @param[in] duration   Duration of each segment in s.
     * @param[in] first_samp  Whether times count from the recording's first sample (true) or from 0.
     * @param[in] overlap    Overlap of consecutive segments in s, 0 <= overlap < duration.
     *
     * @return The events (empty if none fit or the overlap is invalid).
     */
    static Events make_fixed_length(const Raw& raw,
                                    int id = 1,
                                    double start = 0.0,
                                    double stop = -1.0,
                                    double duration = 1.0,
                                    bool first_samp = true,
                                    double overlap = 0.0);

    Eigen::MatrixXi events; /**< Event matrix (nEvents x 3): [sample, before, after]. */
};

} // NAMESPACE

#endif // CORE_EVENTS_H
