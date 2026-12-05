//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     evoked_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Felix Arndt <Felix.Arndt@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>
 * @since    0.1.3
 * @date     July, 2012
 * @brief    Streaming stimulus-locked averaging: the moving mean of the newest epochs of every event code.
 *
 * EvokedStream cuts an epoch around every onset on a stim channel of the incoming blocks and keeps the
 * mean of the newest epochs per event code, so the evoked responses follow the current state of the
 * subject. An epoch is averaged as soon as its last sample arrives; epochs may overlap and reach back
 * into earlier blocks. As an engine node (process()), it allocates nothing per block: the recent samples
 * are kept in a ring and the epochs of every declared event code in preallocated storage.
 */

#ifndef ENGINE_EVOKED_STREAM_H
#define ENGINE_EVOKED_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Streaming stimulus-locked averaging.
 *
 * An onset is a sample at which the stim channel reaches the trigger threshold from below; its value
 * rounded to an integer is the event code. Like mne.Epochs, an epoch whose pre-stimulus part lies
 * before the first sample is dropped, and an epoch exceeding a peak-to-peak limit is rejected.
 *
 * update() takes blocks on the control path and adds an event code when it first occurs. As a node of
 * a graph, prepare() allocates the storage of the declared event codes (Settings::event_codes) and
 * process() averages without allocating; onsets of other codes are ignored, and without declared codes
 * they are dropped and counted (dropped()). The evoked responses are computed when evoked() is read.
 *
 * Live (T14, D40): trigger_threshold, averages, baseline and the peak-to-peak limits reject_grad, reject_mag,
 * reject_eeg and reject_eog change at a block boundary; a new number of averages keeps the newest epochs. The epoch
 * definition (pre_stim, post_stim, trigger_channel, event_codes) needs a restart: a replacement node starts anew. As
 * a node, it publishes the evoked responses ("evoked") into a latest-value slot whenever an epoch is added, so
 * latest() reads them on any thread while the graph runs.
 *
 * @brief Moving mean of the newest epochs of every event code, updated with each block.
 *
 * @snippet ex_engine_streams/main.cpp rt_averaging_usage
 */
class ENGINESHARED_EXPORT EvokedStream : public Node
{
public:
    /** @brief Epoch definition, window length, baseline and rejection. */
    struct Settings
    {
        int pre_stim = 0;                       /**< Samples before the onset. */
        int post_stim = 1;                      /**< Samples from the onset on, at least one. */
        int trigger_channel = -1;               /**< Row of the stim channel in the data. */
        double trigger_threshold = 0.5;         /**< Value the stim channel reaches at an onset. */
        int averages = 1;                       /**< Newest epochs averaged per event code, at least one. */
        Evoked::Baseline baseline{};            /**< Interval in seconds around the onset whose mean is subtracted. */
        std::map<std::string, double> reject{}; /**< Peak-to-peak limits per channel type (mag, grad, eeg, eog). */
        std::vector<int> event_codes{};         /**< Event codes averaged, as mne.Epochs' event_id; empty for every code; new in 3.0.0. */
    };

    //=========================================================================================================
    /**
     * @param[in] info       Measurement info of the data.
     * @param[in] settings   Epoch definition, window length, baseline and rejection.
     */
    EvokedStream(std::shared_ptr<const Info> info, Settings settings);

    //=========================================================================================================
    /**
     * An averaging node that takes the measurement info from its input in prepare().
     *
     * @param[in] settings   Epoch definition, window length, baseline and rejection.
     *
     * @since 3.0.0
     */
    explicit EvokedStream(Settings settings);

    //=========================================================================================================
    /**
     * Cuts the epochs of the onsets in the block and averages those that are complete.
     *
     * @param[in] block   All channels of the measurement info by samples.
     *
     * @return The ascending event codes whose evoked response changed.
     */
    [[nodiscard]] std::vector<int> update(const Eigen::Ref<const Eigen::MatrixXd>& block);

    //=========================================================================================================
    /**
     * @return The evoked response of every event code seen so far, its comment the event code.
     */
    [[nodiscard]] const EvokedSet& evoked() const;

    //=========================================================================================================
    /**
     * @return The current settings, with the epoch length and the averages raised to their minimum.
     */
    [[nodiscard]] const Settings& settings() const;

    //=========================================================================================================
    /**
     * Applies new settings. Another epoch definition or other event codes drop all epochs; another window
     * length, baseline or rejection keeps the averaged epochs and updates the evoked responses at once.
     *
     * @param[in] settings   The new settings.
     */
    void set_settings(Settings settings);

    //=========================================================================================================
    /**
     * Drops all epochs and evoked responses and starts a new stream; allocates nothing.
     */
    void reset() noexcept override;

    /** @return Type "evoked_stream", input "in", no output, allocation-free. @since 3.0.0 */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the measurement info from the input if the node has none, and allocates the sample ring and the
     * epochs of every declared event code; drops all epochs.
     *
     * @param[in] inputs        One signal with measurement info.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (no measurement info, another channel count).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Averages the epochs that complete in the block, like update(), without allocating.
     *
     * @param[in] inputs    One block of all channels.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** @return Onsets dropped: of an undeclared code in process(), or more pending onsets than the ring holds. @since 3.0.0 */
    [[nodiscard]] std::uint64_t dropped() const noexcept;

    /** @return Epochs rejected by the peak-to-peak limits. @since 3.0.0 */
    [[nodiscard]] std::uint64_t rejected() const noexcept;

    //=========================================================================================================
    /**
     * @return The live parameters: trigger_threshold, averages, baseline, reject_grad, reject_mag, reject_eeg and
     *         reject_eog at a block boundary; pre_stim, post_stim, trigger_channel and event_codes by restart. The
     *         descriptions NodeRegistry gives for "evoked_stream".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   A parameter of parameter_infos().
     *
     * @return The value set last, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Stages a change applied at a block boundary: a threshold, a baseline or limits are swapped in; another number of
     * averages gets new rings, into which the commit moves the newest epochs.
     *
     * @param[in] id      A block-boundary parameter of parameter_infos().
     * @param[in] value   The new value.
     *
     * @return The change; nullptr when the node is not prepared (set_settings() applies it); InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    //=========================================================================================================
    /**
     * @param[in] id      pre_stim, post_stim, trigger_channel or event_codes.
     * @param[in] value   The new value.
     *
     * @return A new node with the same measurement info and the new epoch definition, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

    /** @return One result, "evoked" (ResultKind::Evoked). @since 3.0.0 */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "evoked".
     *
     * @return name, kind, version, sample (of the newest epoch's end), codes, nave per code, channels and samples per
     *         epoch; or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the evoked responses the node published last, on any thread, while the graph runs; baseline-corrected
     * like evoked(). Only event codes with at least one epoch are included.
     *
     * @param[out] evoked   Receives the evoked responses, their comments the event codes.
     *
     * @return The version of the publication (1 for the first), or 0 before the first epoch or before prepare().
     *
     * @since 3.0.0
     */
    std::uint64_t latest(EvokedSet& evoked) const;

    /** @brief The evoked responses as published on the real-time thread: per declared code its average and count. */
    struct Published
    {
        std::vector<int> codes;                         /**< The declared event codes, in order. */
        std::vector<int> nave;                          /**< Epochs averaged per code. */
        std::vector<Eigen::MatrixXd> data;              /**< Baseline-corrected average per code, channels by epoch samples. */
        std::pair<float, float> baseline{-1.0f, -1.0f}; /**< The baseline interval in seconds it is corrected for, as Evoked::baseline. */
    };

private:
    class AveragesChange;
    struct Run;
    /** The epochs of one event code: a ring of the newest ones and their sum. */
    struct Average
    {
        int code = 0;
        std::vector<Eigen::MatrixXd> epochs; /**< Ring of Settings::averages epochs, oldest at head. */
        Eigen::Index head = 0;
        Eigen::Index count = 0;
        Eigen::MatrixXd sum;
        int removed = 0;      /**< Epochs subtracted from the sum since it was last summed up. */
        bool changed = false; /**< Since update() last reported. */
        bool dirty = false;   /**< Since evoked() last computed the response. */
    };

    /** An onset whose epoch is not complete yet. */
    struct Onset
    {
        std::int64_t start = 0;  /**< First sample of the epoch. */
        std::size_t average = 0; /**< Index into m_averages. */
    };

    static Settings normalized(Settings settings);
    void allocate(bool everything);
    void select_reject_rows();
    [[nodiscard]] std::vector<std::pair<Eigen::Index, double>> reject_rows(const std::map<std::string, double>& reject) const;
    /** A baseline as the real-time path uses it: its columns [first, end), empty for none, and its interval in seconds. */
    struct RunBaseline
    {
        std::array<Eigen::Index, 2> columns{};
        std::pair<float, float> seconds{-1.0f, -1.0f};
    };
    [[nodiscard]] RunBaseline run_baseline(const Evoked::Baseline& baseline) const;
    void publish_latest() noexcept MNE_NONBLOCKING;
    std::size_t add_average(int code, bool everything);
    void consume(const Eigen::Ref<const Eigen::MatrixXd>& block);
    void consume(const BlockView& block) noexcept MNE_NONBLOCKING;
    [[nodiscard]] std::size_t find_average(int code);
    void add_epoch(Average& average);
    [[nodiscard]] bool rejects(const Eigen::MatrixXd& epoch) const noexcept;
    void trim(Average& average);
    void sum_up(Average& average);
    void publish() const;

    std::shared_ptr<const Info> m_info;
    Settings m_settings;
    mutable EvokedSet m_evoked;
    Eigen::RowVectorXf m_times;
    mutable std::vector<Average> m_averages;
    std::vector<Onset> m_onsets; /**< Ring of pending onsets. */
    std::size_t m_onsetHead = 0;
    std::size_t m_onsetCount = 0;
    Eigen::MatrixXd m_ring;                                    /**< The newest 2 * epoch length samples; sample s at column s mod cols. */
    Eigen::MatrixXd m_epoch;                                   /**< The epoch being added. */
    std::vector<std::pair<Eigen::Index, double>> m_rejectRows; /**< Rows with a peak-to-peak limit. */
    std::int64_t m_samples = 0;
    double m_lastTrigger = 0.0;
    std::uint64_t m_dropped = 0;
    std::uint64_t m_rejected = 0;
    bool m_allocated = false; /**< The ring and the declared codes are allocated. */
    bool m_prepared = false;  /**< prepare() allocated everything process() needs. */
    bool m_growing = false;   /**< update() runs: codes and epochs may be allocated. */

    /** What the real-time path reads of the settings; changed only by prepare(), set_settings() and commits. */
    struct Run
    {
        Eigen::Index pre = 0;      /**< Samples before the onset. */
        int trigger = -1;          /**< Row of the stim channel. */
        double threshold = 0.5;    /**< Value at an onset. */
        Eigen::Index averages = 1; /**< Newest epochs per code. */
        bool declared = false;     /**< Event codes are declared. */
        RunBaseline baseline{};    /**< The baseline of published averages. */
    };
    Run m_run;
    bool m_fresh = false;                                /**< An epoch was added since the last publication. */
    std::unique_ptr<LatestValue<Published>> m_published; /**< The latest-value slot; allocated by prepare(). */
};

} // namespace mne

#endif // ENGINE_EVOKED_STREAM_H
