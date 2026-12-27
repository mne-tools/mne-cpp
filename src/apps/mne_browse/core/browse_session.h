//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseSession: the open recording of MNE Browse and everything done with it - bad channels, filter,
 *           events, annotations, projectors, averages and the noise covariance - without a user interface.
 *
 * The session is what MNE-C's mne_browse_raw keeps of a raw data file: the data in memory (as MNE-Python's
 * preload), the bad channels, the filter, the events of the stimulus channel and those added by hand, annotations,
 * the SSP projectors and which are on, the averages and the noise covariance computed from it. Every computation is
 * defined as its MNE-Python counterpart (raw_processing.h of mne_dsp); the window, the control channel and the headless
 * runner of mne_browse change the session only through the browse.* commands.
 */

#ifndef MNE_BROWSE_SESSION_H
#define MNE_BROWSE_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================


#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/dsp/raw_filter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A condition to average: its name and the event ids whose epochs are averaged together, as a key of the
 * event_id of mne.Epochs, or several keys selected together (epochs[["auditory/left", "auditory/right"]]).
 *
 * @since 3.0.0
 */
struct BrowseCondition
{
    std::string name;           /**< E.g. "auditory/left"; the comment of its average. */
    std::vector<int> event_ids; /**< The event ids, e.g. {1} or {1, 2} for both auditory conditions. */

    friend bool operator==(const BrowseCondition&, const BrowseCondition&) = default;
};

//=============================================================================================================
/**
 * @brief An averaged condition of the session: its event ids, how many events it had, the evoked response and why
 * epochs were dropped.
 *
 * @since 3.0.0
 */
struct BrowseAverage
{
    std::string name;                                              /**< The condition, e.g. "auditory/left"; the comment of the evoked response. */
    std::vector<int> event_ids;                                    /**< The event ids averaged together; empty for averages read from a file. */
    int events = 0;                                                /**< The number of events of the ids. */
    std::vector<std::pair<int, std::vector<std::string>>> dropped; /**< The event sample and drop_log entry of each dropped epoch (EpochGroup::dropped). */
    Evoked evoked;                                                 /**< The average; nave the number of good epochs. */
};

//=============================================================================================================
/**
 * @brief The whole recording as the traces show it, reduced to the smallest and largest value of every channel in
 * each of a number of bins, for the overview bar below the traces.
 *
 * Bin b covers the absolute samples [bin_start(b), bin_start(b + 1)), bin_start(b) = first_sample + b * sample_count /
 * bins (integer division).
 *
 * @since 3.0.0
 */
struct BrowseOverview
{
    int first_sample = 0;    /**< First sample of the first bin (absolute, FIFF first_samp). */
    int sample_count = 0;    /**< Samples covered: the whole recording. */
    int bins = 0;            /**< Number of bins. */
    Eigen::MatrixXf minimum; /**< The smallest value of each channel (rows) in each bin (columns). */
    Eigen::MatrixXf maximum; /**< The largest value of each channel (rows) in each bin (columns). */

    /** @param[in] bin A bin, 0..bins. @return Its first sample; bin_start(bins) is one past the last sample. @since 3.0.0 */
    [[nodiscard]] int bin_start(int bin) const
    {
        return first_sample + static_cast<int>(static_cast<std::int64_t>(bin) * sample_count / bins);
    }
};

//=============================================================================================================
/**
 * @brief What computing the samples the traces show needs - the recording, the filter and the projector - taken from
 * a session (BrowseSession::trace_input()) so that another thread can compute them (browse_segment(),
 * browse_overview()) while the session goes on.
 *
 * @since 3.0.0
 */
struct BrowseTraceInput
{
    std::shared_ptr<const Eigen::MatrixXd> data; /**< The recording in memory, unfiltered and unprojected; null without one. */
    std::vector<int> filtered;                   /**< The rows the filter applies to (data channels); empty without a filter. */
    RawFilter filter;                            /**< The filter that applies. */
    double sfreq = 0.0;                          /**< The sampling frequency in Hz. */
    Eigen::MatrixXd removed_u;                   /**< The projector of the projectors that are on as I - removed_u removed_w. */
    Eigen::MatrixXd removed_w;                   /**< See removed_u; both empty without projectors on. */
    int first_sample = 0;                        /**< The first sample of the recording. */
    int bins = 0;                                /**< The number of bins of browse_overview(). */
    std::string key;                             /**< What the samples depend on; empty without a recording. */
};

//=============================================================================================================
/**
 * Computes the samples [first, last] (absolute, clipped to the recording) as BrowseSession::segment() gives them:
 * filtered with a margin of the kernel's length on both sides (so they equal the filtered recording) and projected.
 * Reads only @p input: safe on any thread.
 *
 * @param[in] input     What it needs (BrowseSession::trace_input()).
 * @param[in] first     First sample.
 * @param[in] last      Last sample.
 *
 * @return The samples, a row per channel; no columns without data or for an empty range.
 *
 * @since 3.0.0
 */
[[nodiscard]] Eigen::MatrixXd browse_segment(const BrowseTraceInput& input, int first, int last);

//=============================================================================================================
/**
 * Computes an overview: the recording filtered in pieces with a margin of the kernel's length on both sides, as
 * BrowseSession::segment() filters (so the samples equal those of the whole recording filtered), projected, and
 * reduced to the smallest and largest value of every channel in each bin. Reads only @p input: safe on any thread.
 *
 * @param[in] input     What it needs (BrowseSession::trace_input()).
 * @param[in] cancel    Checked between the pieces; the computation stops when it turns true. nullptr for none.
 *
 * @return The overview; none without data or when cancelled.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::optional<BrowseOverview> browse_overview(const BrowseTraceInput& input, const std::atomic<bool>* cancel = nullptr);

//=============================================================================================================
/**
 * @brief The noise covariance of the session and how it was computed.
 *
 * @since 3.0.0
 */
struct BrowseCovariance
{
    std::string source;         /**< "raw" (compute_raw_covariance) or "epochs" (compute_covariance). */
    int segments = 0;           /**< The number of raw segments or epochs used. */
    Covariance covariance;      /**< The covariance. */
    std::vector<int> event_ids; /**< The event ids of the epochs; empty for "raw". */
};

//=============================================================================================================
/**
 * @brief What the traces and the averages show: the time window, the channel selection, the amplitude scales and
 * the display options; part of the session document, changed only through the browse.* commands.
 *
 * @since 3.0.0
 */
struct BrowseView
{
    double start = 0.0;                      /**< Start of the time window in s from the first sample. */
    double duration = 10.0;                  /**< Length of the time window in s. */
    std::string selection = "All";           /**< The channel selection (browse_selections()). */
    std::map<std::string, double> scales{};  /**< Amplitude scales by type in display units (browse_default_scales()). */
    bool butterfly = false;                  /**< Overlay the channels of a type in one lane. */
    bool hide_bads = false;                  /**< Hide the bad channels. */
    bool events = true;                      /**< Show the events. */
    bool annotations = true;                 /**< Show the annotations. */
    std::string evoked_type = "grad";        /**< Channel type of the averages: "grad", "mag" or "eeg". */
    std::string evoked_layout = "butterfly"; /**< How the averages are drawn: "butterfly" or "topography". */
    std::string evoked_condition{};          /**< The condition of the butterfly plot; empty for the first. */

    friend bool operator==(const BrowseView&, const BrowseView&) = default;
};

//=============================================================================================================
/**
 * @return The amplitude at the edge of a channel's lane by type in display units, as the scales dialog of
 *         mne_browse_raw names them ("grad" fT/cm, "mag" fT, "eeg", "eog" uV, "ecg", "emg" mV, "stim" and "misc" in
 *         their units), with the values of MNE-Python's raw.plot (400 fT/cm, 1200 fT, 30 uV, 150 uV, 1 mV, 1 mV).
 *
 * @since 3.0.0
 */
[[nodiscard]] std::map<std::string, double> browse_default_scales();

//=============================================================================================================
/**
 * @return The factor from the display unit of a type of browse_default_scales() to SI units (e.g. 1e-13 for fT/cm).
 *
 * @param[in] type  The type, e.g. "grad".
 *
 * @since 3.0.0
 */
[[nodiscard]] double browse_display_unit(const std::string& type);

/** @return A recording-relative annotation including its provenance, for the registry and session document. @since 3.0.0 */
[[nodiscard]] JSONObject browse_annotation_json(const Annotation& annotation);

//=============================================================================================================
/**
 * @brief The open recording of MNE Browse and what was done with it.
 *
 * @since 3.0.0
 */
class BrowseSession
{
public:
    /** Samples per processing block: eight FIFF buffers, about 46 MiB for the 376 sample channels. @since 3.0.0 */
    static constexpr Eigen::Index processing_columns = 16000;

    /** What changed, for the listeners. @since 3.0.0 */
    enum class Change
    {
        Recording,   /**< A recording was opened or closed. */
        Bads,        /**< The bad channels. */
        Filter,      /**< The filter. */
        Events,      /**< The events. */
        Annotations, /**< The annotations. */
        Projectors,  /**< The projectors or which are on. */
        Averages,    /**< The averages, the conditions or the epoch parameters. */
        Covariance,  /**< The noise covariance. */
        View         /**< The view. */
    };

    /** Called after a change. @since 3.0.0 */
    using Listener = std::function<void(Change change)>;

    /** Makes a session without a recording. @since 3.0.0 */
    BrowseSession();

    ~BrowseSession();

    BrowseSession(const BrowseSession&) = delete;
    BrowseSession& operator=(const BrowseSession&) = delete;
    BrowseSession(BrowseSession&&) = delete;
    BrowseSession& operator=(BrowseSession&&) = delete;

    //=========================================================================================================
    /**
     * Opens a recording in any format of mne_io (FIFF, EDF, BDF, BrainVision, ...) and reads all its data into
     * memory; turns every SSP projector of the file on (as mne.Epochs and raw.plot do by default), reads the events
     * of "<file>-eve.fif" if it exists (as mne_browse_raw), else finds them on the stimulus channel.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be read; the open recording and everything done with it stay then.
     *
     * @since 3.0.0
     */
    Expected<void> open(const std::filesystem::path& path);

    /** Closes the recording and forgets everything done with it. @since 3.0.0 */
    void close();

    //=========================================================================================================
    /**
     * @param[in] listener  Called after every change on the thread that made it.
     *
     * @return Its id for remove_listener().
     *
     * @since 3.0.0
     */
    int add_listener(Listener listener);

    /** @param[in] id  A listener of add_listener(). @since 3.0.0 */
    void remove_listener(int id);

    //=========================================================================================================
    /**
     * @return What was done with the recording and is in no file yet, one entry per kind with a short value, e.g.
     *         {"Averages", "4"}: bad channels, annotations, events, projectors changed since the recording was opened,
     *         averages and the noise covariance computed; each kind counts as saved once a file holds it.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> unsaved() const;

    //=========================================================================================================
    /**
     * Counts kinds of work as saved, e.g. after the session document that holds them was written.
     *
     * @param[in] changes   The kinds.
     *
     * @since 3.0.0
     */
    void set_saved(std::initializer_list<Change> changes) const;

    /** @param[in] listener  Called after work was saved (unsaved() shrank); empty for none. @since 3.0.0 */
    void set_saved_listener(std::function<void()> listener);

    /** @return The view. @since 3.0.0 */
    [[nodiscard]] const BrowseView& view() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] view  The new view; the window is kept within the recording, unknown selections and types refused.
     *
     * @return Nothing, or InvalidArgument.
     *
     * @since 3.0.0
     */
    Expected<void> set_view(BrowseView view);

    //=========================================================================================================
    /**
     * @return The channel selections: "All", the channel types present ("MEG", "Gradiometers", "Magnetometers", "EEG",
     *         "EOG", "ECG", "Stimulus") and the groups of mne_browse_raw's selection file of the system
     *         (resources/general/selectionGroups) that have channels of the recording, each with its channel names.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::vector<std::pair<std::string, StringList>>& selections() const noexcept;

    //=========================================================================================================
    /**
     * @return The 2-D positions of the channels for the topographic display of averages, from the layout file of the
     *         system (resources/general/2DLayouts) or, for EEG without one, from the electrode positions; by name.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::map<std::string, std::pair<double, double>>& layout() const noexcept;

    /** @return The name of the layout: the file, "electrode positions" or empty. @since 3.0.0 */
    [[nodiscard]] const std::string& layout_name() const noexcept;

    /** @return Whether a recording is open. @since 3.0.0 */
    [[nodiscard]] bool is_open() const noexcept;

    /** @return The file of the recording; empty if none. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& file() const noexcept;

    /** @return The measurement info with the current bad channels and projectors (active: on). @since 3.0.0 */
    [[nodiscard]] const Info& info() const noexcept;

    /** @return The first sample of the recording (FIFF first_samp). @since 3.0.0 */
    [[nodiscard]] int first_sample() const noexcept;

    /** @return The last sample of the recording. @since 3.0.0 */
    [[nodiscard]] int last_sample() const noexcept;

    /** @return The number of samples. @since 3.0.0 */
    [[nodiscard]] int samples() const noexcept;

    /** @return The sampling frequency in Hz. @since 3.0.0 */
    [[nodiscard]] double sfreq() const noexcept;

    /** @return The data in memory, every channel x samples, calibrated, unfiltered and unprojected. @since 3.0.0 */
    [[nodiscard]] const Eigen::MatrixXd& data() const noexcept;

    //=========================================================================================================
    /**
     * @return The samples [first, last] (absolute, clipped to the recording) as the traces show them: filtered with
     *         the active filter (computed with margins, so they equal the filtered recording) and projected with the
     *         projectors that are on.
     *
     * @param[in] first     First sample.
     * @param[in] last      Last sample.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Eigen::MatrixXd segment(int first, int last) const;

    //=========================================================================================================
    /**
     * @return The whole recording as segment() gives it - filtered with the active filter and projected with the
     *         projectors that are on - reduced to the smallest and largest value of every channel in each of
     *         @p bins bins (fewer for a recording of fewer samples); computed when the recording, the filter, the
     *         projectors that are on or the bad channels changed since the last call. Empty without a recording.
     *
     * @param[in] bins  The number of bins, at least 1.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const BrowseOverview& overview(int bins = 4096);

    //=========================================================================================================
    /**
     * @param[in] bins  The number of bins of an overview, at least 1.
     *
     * @return What computing the samples the traces show needs, for browse_segment() and browse_overview() on
     *         another thread; with an empty key without a recording.
     *
     * @since 3.0.0
     */
    [[nodiscard]] BrowseTraceInput trace_input(int bins = 4096) const;

    //=========================================================================================================
    /**
     * Keeps an overview computed on another thread as overview() returns it, if the session has not changed since.
     *
     * @param[in] overview  The overview browse_overview() computed.
     * @param[in] key       The key of the input it was computed from.
     *
     * @return Whether it was kept: false if the recording, the filter, the projectors or the bad channels changed.
     *
     * @since 3.0.0
     */
    bool adopt_overview(BrowseOverview overview, const std::string& key);

    // Bad channels

    /** @return The bad channels. @since 3.0.0 */
    [[nodiscard]] const StringList& bads() const noexcept;

    //=========================================================================================================
    /**
     * Marks a channel bad or good.
     *
     * @param[in] channel   Its name.
     * @param[in] bad       Bad or good.
     *
     * @return Whether it changed, or NotFound for an unknown channel.
     *
     * @since 3.0.0
     */
    Expected<bool> set_bad(const std::string& channel, bool bad);

    //=========================================================================================================
    /**
     * Replaces the bad channels.
     *
     * @param[in] bads  The names; each must be a channel of the recording.
     *
     * @return Nothing, or NotFound naming an unknown channel.
     *
     * @since 3.0.0
     */
    Expected<void> set_bads(const StringList& bads);

    //=========================================================================================================
    /**
     * Writes the bad channels as a text file, one name per line, as mne_mark_bad_channels and
     * mne.io.Raw.load_bad_channels read it.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> write_bads(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes the bad channels into the FIFF file of the recording as MNE-C's mne_mark_bad_channels (mne_io's
     * replace_bad_channels()): in place into the open file, or into a copy of it. Only the list of bad channels changes;
     * the data in their format, the annotations, projectors, events and every other tag keep their bytes.
     *
     * @param[in] copy  The copy to write; empty to change the open file itself.
     *
     * @return Nothing, or why nothing was written (InvalidArgument for a recording that is not a FIFF file).
     *
     * @since 3.0.0
     */
    Expected<void> apply_bads(const std::filesystem::path& copy = {}) const;

    //=========================================================================================================
    /**
     * @return The bad channels of a text file (one name per line), each a channel of the recording.
     *
     * @param[in] path  The file.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<StringList> read_bads(const std::filesystem::path& path) const;

    // Filter

    /** @return The filter. @since 3.0.0 */
    [[nodiscard]] const RawFilter& filter() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] filter    The new filter.
     *
     * @return Nothing, or InvalidArgument if it cannot be realised (raw_filter_problem()).
     *
     * @since 3.0.0
     */
    Expected<void> set_filter(const RawFilter& filter);

    // Events

    /** @return The events [sample, before, id], sorted by sample. @since 3.0.0 */
    [[nodiscard]] const Eigen::MatrixXi& events() const noexcept;

    /** @return The stimulus channel events are found on: STI 101 or STI 014 if present, else the first stim channel. @since 3.0.0 */
    [[nodiscard]] std::string default_stim_channel() const;

    //=========================================================================================================
    /**
     * Finds the events of a stimulus channel as mne.find_events with its defaults and replaces the events.
     *
     * @param[in] stim_channel  The channel; empty for default_stim_channel().
     *
     * @return The number of events, or why there are none.
     *
     * @since 3.0.0
     */
    Expected<int> find_events(const std::string& stim_channel = {});

    /** @param[in] events  Replaces the events; they are sorted by sample. @since 3.0.0 */
    void set_events(Eigen::MatrixXi events);

    //=========================================================================================================
    /**
     * Adds an event by hand, as mne_browse_raw's user-defined events.
     *
     * @param[in] sample    Its absolute sample, within the recording.
     * @param[in] id        Its id (the value after).
     *
     * @return Its index among the sorted events, or InvalidArgument outside the recording.
     *
     * @since 3.0.0
     */
    Expected<int> add_event(int sample, int id);

    //=========================================================================================================
    /**
     * @param[in] index     The event.
     *
     * @return The removed event [sample, before, id], or InvalidArgument for an unknown index.
     *
     * @since 3.0.0
     */
    Expected<Eigen::RowVector3i> remove_event(int index);

    //=========================================================================================================
    /**
     * Writes the events as "-eve.fif" or, for another extension, as MNE's text event file.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> write_events(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * @return The events of a FIFF or text event file.
     *
     * @param[in] path  The file.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::MatrixXi> read_events(const std::filesystem::path& path) const;

    // Annotations

    /** @return The annotations; onsets in seconds from the first sample. @since 3.0.0 */
    [[nodiscard]] const Annotations& annotations() const noexcept;

    /** @param[in] annotations     Replaces the annotations. @since 3.0.0 */
    void set_annotations(Annotations annotations);

    //=========================================================================================================
    /**
     * Reads an annotation file (-annot.fif, MNE text, MNE CSV or JSON, mne_io's read_annotations()) and places its
     * annotations in the recording as raw.set_annotations(mne.read_annotations(path)) does.
     *
     * @param[in] path  The file.
     *
     * @return The annotations (onsets in seconds from the first sample) and how many lay outside the recording, or
     *         why there are none: the file cannot be read, holds no annotations, all lie outside the recording, or
     *         they name channels the recording lacks.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<std::pair<Annotations, std::size_t>> read_annotations(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes the annotations as raw.annotations.save does: -annot.fif, MNE text (.txt) or MNE CSV (.csv), onsets from
     * the measurement date; without one from the first sample (MNE CSV files cannot hold those).
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> write_annotations(const std::filesystem::path& path) const;

    /** @return The segments of the annotations whose description starts with "bad" (any case). @since 3.0.0 */
    [[nodiscard]] std::vector<BadSpan> bad_spans() const;

    // Projectors

    /** @return The SSP projectors; active means on. @since 3.0.0 */
    [[nodiscard]] const std::vector<Projection>& projectors() const noexcept;

    //=========================================================================================================
    /**
     * Turns a projector on or off.
     *
     * @param[in] index     The projector.
     * @param[in] on        On or off.
     *
     * @return Whether it changed, or InvalidArgument for an unknown index.
     *
     * @since 3.0.0
     */
    Expected<bool> set_projector(int index, bool on);

    /** @param[in] projectors  Replaces the projectors (their active flags say which are on). @since 3.0.0 */
    void set_projectors(std::vector<Projection> projectors);

    /** @return The SSP operator of the projectors that are on (ssp_projector()). @since 3.0.0 */
    [[nodiscard]] const Eigen::MatrixXd& projector() const;

    //=========================================================================================================
    /**
     * @return The projectors of a FIFF file (a "-proj.fif" or any file with projectors in its info), inactive.
     *
     * @param[in] path  The file.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<std::vector<Projection>> read_projectors(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes the projectors as a "-proj.fif" file, all inactive, as mne.write_proj.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> write_projectors(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * @return The average EEG reference projector of the good EEG channels, inactive, as
     *         mne.make_eeg_average_ref_proj; none without good EEG channels.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<Projection> eeg_reference_projector() const;

    /** @return A detached computation session sharing the immutable recording, without views, listeners or prior results. @since 3.0.0 */
    [[nodiscard]] std::shared_ptr<BrowseSession> analysis_snapshot() const;

    /** Encode held-out windows of the original recording with Analyze's frozen training calibration. @since 3.0.0 */
    [[nodiscard]] Expected<JSONObject> extract_ubm_windows(const JSONObject& params) const;

    /** Called by the snapshot's worker after reading an epoch or encoding a window. Set before starting it. @since 3.0.0 */
    void set_epoch_listener(std::function<void()> listener)
    {
        m_epochListener = std::move(listener);
    }

    /** @return The revision of the analysis inputs and outputs. Navigation alone does not invalidate a computation. @since 3.0.0 */
    [[nodiscard]] std::uint64_t analysis_revision() const noexcept
    {
        return m_analysisRevision;
    }

    /** Publish the computed averages, covariance or projectors of a current snapshot as one unsaved change. @since 3.0.0 */
    void adopt_analysis(BrowseSession& snapshot, Change result);

    // Averaging and covariance

    /** @return The epoch parameters of averaging and the epochs covariance. @since 3.0.0 */
    [[nodiscard]] const EpochParameters& epoch_parameters() const noexcept;

    //=========================================================================================================
    /**
     * Sets the epoch parameters if mne.Epochs would take them on this recording (epoch_parameters_problem()).
     *
     * @param[in] parameters  The epoch parameters.
     *
     * @return Nothing, or InvalidArgument saying why they are refused; the parameters stay then.
     *
     * @since 3.0.0
     */
    Expected<void> set_epoch_parameters(const EpochParameters& parameters);

    //=========================================================================================================
    /**
     * @return Why mne.Epochs would refuse @p parameters on the samples of this recording (its sampling frequency;
     *         without a recording on the times as given): an epoch that ends before it starts, a baseline that starts
     *         after it ends, lies outside the epoch (by more than a sample, as mne.baseline's _check_baseline), holds
     *         no sample, or is the single sample (None, 0) of an epoch starting at 0 s; empty if they are fine.
     *
     * @param[in] parameters  The epoch parameters.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string epoch_parameters_problem(const EpochParameters& parameters) const;

    //=========================================================================================================
    /**
     * @return The name of an event id: that of the condition of this id alone, else the name MNE-Python's tutorials
     *         give it in the MNE sample data (1 "auditory/left", 2 "auditory/right", 3 "visual/left", 4
     *         "visual/right", 5 "smiley", 32 "buttonpress"; recognised by its measurement date, also in a copy), else
     *         "Event <id>".
     *
     * @param[in] id    The event id.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string event_name(int id) const;

    //=========================================================================================================
    /**
     * @return The conditions to average and whose epochs give the noise covariance: those chosen
     *         (set_conditions()), else default_conditions().
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<BrowseCondition> conditions() const;

    //=========================================================================================================
    /**
     * @return The conditions without a choice: in the MNE sample data its four stimulus conditions (not 5, the
     *         smiley, nor 32, the button press), else every event id by itself; each named by event_name().
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<BrowseCondition> default_conditions() const;

    /** @return The conditions chosen with set_conditions(); none for the defaults. @since 3.0.0 */
    [[nodiscard]] const std::optional<std::vector<BrowseCondition>>& chosen_conditions() const noexcept;

    //=========================================================================================================
    /**
     * Chooses the conditions, checked as average() checks them; the choice holds until another recording is opened.
     *
     * @param[in] conditions    The conditions; none for default_conditions().
     *
     * @return Nothing, or why they are refused (NotFound for an event id without events, InvalidArgument else); the
     *         choice stays then.
     *
     * @since 3.0.0
     */
    Expected<void> set_conditions(std::optional<std::vector<BrowseCondition>> conditions);

    //=========================================================================================================
    /**
     * Averages the epochs of each condition (active filter, then baseline and the projectors that are on), as
     * mne.Epochs(raw, events, event_id, ...)[name].average(), and replaces the averages.
     *
     * @param[in] conditions    The conditions: unique, non-empty names, each with event ids that have events and that
     *                          no other condition has.
     *
     * @return The number of averages, or why there are none: NotFound for an event id without events (the message
     *         lists the ids present) or a condition whose every epoch was dropped (with the reasons, as
     *         mne.Epochs.average() refuses empty epochs), InvalidArgument without a condition, for an invalid condition
     *         or epoch parameters; the averages stay then.
     *
     * @since 3.0.0
     */
    Expected<int> average(const std::vector<BrowseCondition>& conditions);

    /** @return The averages. @since 3.0.0 */
    [[nodiscard]] const std::vector<BrowseAverage>& averages() const noexcept;

    /** @param[in] averages    Replaces the averages, e.g. those read from a file. @since 3.0.0 */
    void set_averages(std::vector<BrowseAverage> averages);

    //=========================================================================================================
    /**
     * Writes the averages as an "-ave.fif" file, as mne.write_evokeds.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written (also without averages).
     *
     * @since 3.0.0
     */
    Expected<void> write_averages(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Computes the noise covariance of the epochs of the event ids (epoch_parameters(), processed data) within
     * [tmin, tmax], as mne.compute_covariance, and keeps it.
     *
     * @param[in] event_ids     The event ids, e.g. those of conditions(); each must have events.
     * @param[in] tmin          Start of the window in s; none for the start of the epoch.
     * @param[in] tmax          End of the window in s; none for the end.
     *
     * @return Nothing, or why there is no covariance (NotFound for an event id without events, listing the ids
     *         present).
     *
     * @since 3.0.0
     */
    Expected<void> compute_epochs_covariance(const std::vector<int>& event_ids, std::optional<double> tmin, std::optional<double> tmax);

    //=========================================================================================================
    /**
     * Computes the noise covariance of continuous data (processed data) as mne.compute_raw_covariance and keeps it.
     *
     * @param[in] tmin      Start in s from the first sample.
     * @param[in] tmax      End in s; none for the end of the recording.
     * @param[in] tstep     Length of the segments in s.
     * @param[in] reject    Peak-to-peak rejection by channel type.
     * @param[in] flat      Peak-to-peak minimum by channel type.
     *
     * @return Nothing, or why there is no covariance.
     *
     * @since 3.0.0
     */
    Expected<void> compute_raw_covariance(double tmin,
                                          std::optional<double> tmax,
                                          double tstep,
                                          const std::map<std::string, double>& reject,
                                          const std::map<std::string, double>& flat);

    /** @return The noise covariance; none before one was computed. @since 3.0.0 */
    [[nodiscard]] const std::optional<BrowseCovariance>& covariance() const noexcept;

    /** @param[in] covariance  Replaces the noise covariance, e.g. by edit.undo; none for no covariance. @since 3.0.0 */
    void set_covariance(std::optional<BrowseCovariance> covariance);

    //=========================================================================================================
    /**
     * Writes the noise covariance as a "-cov.fif" file, as mne.write_cov.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why it cannot be written (also without a covariance).
     *
     * @since 3.0.0
     */
    Expected<void> write_covariance(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Computes SSP projectors of continuous data (processed data) as mne.compute_proj_raw and adds them, off.
     *
     * @param[in] start     Start in s from the first sample.
     * @param[in] stop      End in s; none for the end.
     * @param[in] duration  Segment length in s.
     * @param[in] n_grad    Gradiometer vectors.
     * @param[in] n_mag     Magnetometer vectors.
     * @param[in] n_eeg     EEG vectors.
     * @param[in] reject    Peak-to-peak rejection by channel type.
     * @param[in] flat      Peak-to-peak minimum by channel type.
     *
     * @return The number of projectors added, or why there are none.
     *
     * @since 3.0.0
     */
    Expected<int> compute_projectors(double start,
                                     std::optional<double> stop,
                                     double duration,
                                     int n_grad,
                                     int n_mag,
                                     int n_eeg,
                                     const std::map<std::string, double>& reject,
                                     const std::map<std::string, double>& flat);

    // Saving

    //=========================================================================================================
    /**
     * Writes the recording as a raw FIFF file with the current bad channels, projectors and annotations, as raw.save:
     * in blocks of double-precision samples, filtered if @p filtered and the filter is active (as the traces show it; the band is stored in the info),
     * projected with the projectors that are on if @p projected. As in MNE-Python a projector is stored active only
     * if it was applied to the data: with @p projected those that are on, without it none; MNE-Python applies the
     * inactive ones by default when it reads the file, so @p drop_off leaves out those that are off.
     *
     * @param[in] path          The file.
     * @param[in] filtered      Filter the data with the active filter; nothing is filtered without one.
     * @param[in] projected     Apply the projectors that are on.
     * @param[in] double_precision  Store 64-bit samples instead of 32-bit ones.
     * @param[in] drop_off      Leave out the projectors that are off.
     * @param[in] range         Only the samples [first, last] (absolute, both included), as raw.crop(tmin, tmax).save:
     *                          filtered before the crop, the first sample of the file is the first of the range, the
     *                          annotations are clipped to it and those outside it left out; none for the whole recording.
     *
     * @return Nothing, or why it cannot be written.
     *
     * @since 3.0.0
     */
    Expected<void> write_raw(const std::filesystem::path& path, bool filtered, bool projected, bool double_precision, bool drop_off = false,
                             std::optional<std::pair<int, int>> range = std::nullopt) const;

private:
    using EpochReader = std::function<void(Eigen::Index first, const std::vector<int>& rows, Eigen::Ref<Eigen::MatrixXd> destination)>;

    void reset();
    [[nodiscard]] EpochReader epoch_reader() const;
    void notify(Change change);
    void changed(Change change);
    [[nodiscard]] std::string saved_form(Change change) const;
    [[nodiscard]] bool is_unsaved(Change change) const;
    void load_selections();
    void load_layout();
    [[nodiscard]] Expected<void> check_conditions(const std::vector<BrowseCondition>& conditions) const;

    std::filesystem::path m_file;
    std::shared_ptr<const Raw> m_raw;
    std::uint64_t m_analysisRevision = 0;
    std::uint64_t m_traceRevision = 0;
    std::function<void()> m_epochListener;
    Info m_info;
    std::shared_ptr<const Eigen::MatrixXd> m_data = std::make_shared<const Eigen::MatrixXd>();
    RawFilter m_filter;
    BrowseOverview m_overview;
    std::string m_overviewKey;
    Eigen::MatrixXi m_events;
    Annotations m_annotations;
    mutable std::optional<Eigen::MatrixXd> m_projector;
    mutable std::optional<std::pair<Eigen::MatrixXd, Eigen::MatrixXd>> m_projectorRemoval; // I - projector() as U W
    EpochParameters m_epochParameters;
    std::optional<std::vector<BrowseCondition>> m_conditions;
    std::vector<BrowseAverage> m_averages;
    std::optional<BrowseCovariance> m_covariance;
    BrowseView m_view;
    std::vector<std::pair<std::string, StringList>> m_selections;
    std::map<std::string, std::pair<double, double>> m_layout;
    std::string m_layoutName;
    std::vector<std::pair<int, Listener>> m_listeners;
    mutable std::set<Change> m_unsaved;
    mutable std::map<Change, std::string> m_savedForms; // What the file or the last save holds of the bad channels, events, annotations, projectors
    std::function<void()> m_savedListener;
    int m_nextListener = 1;
};

} // namespace mne

#endif // MNE_BROWSE_SESSION_H
