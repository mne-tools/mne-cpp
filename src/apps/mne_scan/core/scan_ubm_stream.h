//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ubm_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Acquisition-driven native 200 Hz UBM contexts and frozen probe observations.
 */

#ifndef MNE_SCAN_UBM_STREAM_H
#define MNE_SCAN_UBM_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_ubm_windows.h"
#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/ml/universal_brain_encoder.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mne
{
/**
 * One producer after successful StreamReader::read, one inference worker, control-side observations only.
 * Native SI samples, no offline FIR or resampling: a different feature identity from Analyze's offline probe.
 * The context stays [-2, 6) s; only [0, 1) s of the resulting tokens enter the frozen discriminant.
 * @since 3.0.0
 */
class ScanUBMStream
{
public:
    /** Verified MNI305 features in stream order, never inferred from head or device coordinates. @since 3.0.0 */
    struct ChannelFeatures
    {
        std::string name;
        std::vector<float> position;
    };

    /** Frozen training statistics in SI and ordered MNI305 channel features (EEG 3, MEG 8). @since 3.0.0 */
    struct Channel
    {
        std::string name;
        double median;
        double iqr;
        std::vector<float> position;
        std::int64_t trainingEnd = 0; /**< Exclusive original sample from fitCalibration; zero for externally supplied statistics. */
    };

    /**
     * Control-side fit on decoded, column-major SI samples (channels x time) starting at stream sample zero.
     * Only [replayFirstSample or 0, trainingEnd) on the original 200 Hz clock is read, even if holdout follows.
     * Requires at least two finite training samples per row and positive raw IQR (linear quartiles).
     * Use recipe(result) and the same exclusive trainingEnd for the probe. No fitting occurs in push() or poll().
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<std::vector<Channel>> fitCalibration(const StreamInfo& info, std::span<const ChannelFeatures> features,
                                                                       std::span<const double> samples, std::int64_t trainingEnd);

    /** Trusted, preloaded encoder or a deterministic test double; never called by push(). @since 3.0.0 */
    struct Encoder
    {
        using Function = std::function<Expected<InferenceTensor>(const InferenceTensor&, const InferenceTensor&)>;

        /** A bound encoder's scratch buffers must have a single owner. @since 3.0.0 */
        Encoder(detail::UniversalBrainProbe::Features features, Function run, std::int64_t channels);
        Encoder(Encoder&&) noexcept = default;
        Encoder(const Encoder&) = delete;

        detail::UniversalBrainProbe::Features identity;
        Function encode;
        std::int64_t capacity;
    };

    /**
     * Original 200 Hz sample clock. The anchor is window.sample; the context [begin, end) needs data
     * through end - 1. The completing push() can deliver more samples than inference uses.
     * @since 3.0.0
     */
    struct Decision
    {
        ScanUBMWindow window;
        std::int64_t blockEnd; /**< Exclusive end of the completing input block, including any replay offset. */
        int predicted;
        std::vector<double> scores; /**< Frozen probe condition order. */

        /** Extra samples delivered beyond the required lookahead, not elapsed time. @since 3.0.0 */
        [[nodiscard]] std::int64_t blockDelaySamples() const noexcept
        {
            return blockEnd - window.end;
        }
    };

    /**
     * Lookahead runs from the anchor to the exclusive context end on the sample clock. Separately,
     * host durations cover all completed jobs (including failed or invalidated jobs, not drops).
     * They exclude acquisition and any reader work before push(); they do not measure end-to-end latency.
     * @since 3.0.0
     */
    struct Report
    {
        /** Why a decision is unavailable. Cleared by a valid decision from the current stream. @since 3.0.0 */
        enum class Issue
        {
            None,
            Discontinuity,
            QueueFull,
            ReaderOverrun,
            MetadataChanged,
            EncoderFailed,
            InvalidTokens,
            ProbeRejected
        };

        Issue issue = Issue::None;
        static constexpr int lookaheadSamples = ScanUBMWindow::length - ScanUBMWindow::anchor;
        static constexpr std::chrono::seconds lookahead{lookaheadSamples / ScanUBMWindow::modelRate};
        bool replay = false;
        bool stale = false;                    /**< A reset, drop, unread overrun or committed metadata change invalidated this generation. */
        std::vector<int> conditionIds;         /**< Frozen probe order of the decision scores. */
        std::uint64_t discontinuities = 0;     /**< Context resets, including malformed input and unannounced gaps. */
        std::uint64_t reportedLostSamples = 0; /**< Reported loss of held-out samples only, excluding training and inferred index jumps. */
        std::uint64_t dropped = 0;             /**< Complete windows rejected by the full worker queue. */
        std::uint64_t failed = 0;
        DurationSummary queueWait; /**< After the context copy until the worker starts. */
        DurationSummary compute;   /**< Worker inference and scoring. */
        DurationSummary fromReady; /**< Completing push() entry to scoring finish, including scaling, copy and queue wait. */
        std::optional<Decision> latest;
    };

    /** Bind this native-rate recipe to the exact ordered training calibration. @since 3.0.0 */
    static std::string recipe(std::span<const Channel> channels);

    /** Transfer exclusive use of a verified local UBM export to the worker. @since 3.0.0 */
    static Expected<Encoder> bind(UniversalBrainEncoder encoder);

    /**
     * Validate an external reader and frozen probe on the same original sample clock and preallocate buffers.
     * Use only a probe trained with recipe(channels); supply verified MNI305 features, not head/device coordinates.
     * @since 3.0.0
     */
    static Expected<std::unique_ptr<ScanUBMStream>> prepare(const StreamInfo& info, std::vector<Channel> channels, int stride,
                                                            std::string_view probeJson, Encoder encoder);
    ~ScanUBMStream();

    /** Attach an independent, non-gating reader. Call poll() instead of supplying blocks with push(). @since 3.0.0 */
    static Expected<std::unique_ptr<ScanUBMStream>> attach(const SampleStream& source, std::vector<Channel> channels, int stride,
                                                           std::string_view probeJson, Encoder encoder);

    /** Consume up to 200 samples without waiting, skipping any training prefix. Return the number consumed (zero if idle). @since 3.0.0 */
    [[nodiscard]] StreamExpected<std::size_t> poll() noexcept;

    /**
     * Column-major physical values from the prepared reader. Reject malformed blocks and training overlap.
     * Lost/noncontiguous blocks restart the context. Drop new windows on saturation, preserving the stride.
     * @since 3.0.0
     */
    [[nodiscard]] bool push(const StreamReadResult& block, std::span<const double> samples) noexcept MNE_NONBLOCKING;

    /** Discard partial context and invalidate outstanding observations after a read error. @since 3.0.0 */
    void reset() noexcept MNE_NONBLOCKING;

    /** Control thread only. After stopping the producer, drain accepted work before reading final statistics. @since 3.0.0 */
    void drain();

    /**
     * Control thread only. A gap or dropped window hides all older decisions. For attached readers,
     * a committed overwrite of unread samples or a metadata change does the same before poll()
     * catches up. The reader reports the exact loss at the next successful read.
     * @since 3.0.0
     */
    [[nodiscard]] Report report() const;

private:
    struct State;
    explicit ScanUBMStream(std::unique_ptr<State> state);
    std::unique_ptr<State> m_state;
};
} // namespace mne

#endif // MNE_SCAN_UBM_STREAM_H
