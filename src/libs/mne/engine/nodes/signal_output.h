//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SignalOutput: a sink that plays its input on a clocked mne_acq output stream (audio, analog output).
 */

#ifndef ENGINE_SIGNAL_OUTPUT_H
#define ENGINE_SIGNAL_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include "stream_output.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Writes rows of its input, scaled, into an output stream of mne_acq (an audio output such as
 * simulated-audio://, an analog output), sample after sample, so the stream plays the signal continuously on the
 * device's clock. It never waits (StreamOutput): when the stream has no space for a block (the device has stopped
 * or plays slower than the graph produces) the block is dropped and counted, and when the graph falls behind the
 * device plays the stream's underrun fill (zeros for audio) and the node counts the gap. StreamOutputSettings::
 * lead_samples of silence go before the first block and after every gap, so the device plays the signal that much
 * later and the graph's jitter up to that margin causes no gap: the latency budget of the output. The input and
 * the stream have the same sampling rate.
 *
 * What it delivers to a person (NodeSpec::person_output, for the safety rules of T14.6) follows from the stream's
 * channel kinds unless the settings say otherwise: electrical or magnetic stimulation and MR transmit or gradient
 * waveforms are Stimulation, sound and light Sensory, anything else (an analog output to a device) None.
 *
 * @brief Sink node: rows of the input played on a clocked mne_acq output stream; never waits.
 *
 * @snippet ex_engine_audio_output/main.cpp engine_signal_output
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SignalOutput : public StreamOutput
{
public:
    /** @brief Which rows are played, how loud, and what reaches a person. */
    struct Settings
    {
        std::vector<int> channels{};                 /**< Input row of each output channel, in order; empty: rows 0, 1, ... */
        double gain = 1.0;                           /**< Factor from the input's units to the stream's physical units. */
        std::optional<PersonOutput> person_output{}; /**< What reaches a person; none: from the stream's channel kinds (person_output_of()). */
        StreamOutputSettings output{};               /**< Margin of silence and declared hold on underrun. */
    };

    //=========================================================================================================
    /**
     * @param[in] output     An output stream whose writer is free or held by another node of the StreamOutput
     *                       family; the node takes or shares it in prepare().
     * @param[in] settings   Rows, gain, person output, margin.
     */
    SignalOutput(const SampleStream& output, Settings settings);

    ~SignalOutput() override;
    SignalOutput(const SignalOutput&) = delete;
    SignalOutput& operator=(const SignalOutput&) = delete;
    SignalOutput(SignalOutput&&) = delete;
    SignalOutput& operator=(SignalOutput&&) = delete;

    /** @return Type "signal_output", input "in", no output, allocation-free, what it delivers to a person. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes or shares the writer of the output stream, declares the hold on underrun if the settings say so, and
     * allocates one block of the output channels.
     *
     * @param[in] inputs        One signal at the stream's sampling rate.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No signal, or ShapeMismatch (not one input, a row out of range), InvalidParameter (another sampling
     *         rate, more rows than the stream has channels, a negative margin) or Source (no output stream, its
     *         writer is taken).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Writes the block into the stream, or drops it if the stream has no space; never waits, allocates nothing.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the stream: it continues with the next block, after the margin of silence. */
    void reset() noexcept override;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

//=============================================================================================================
/**
 * @param[in] info   A stream description.
 *
 * @return What an output stream with these channels delivers to a person: Stimulation if a channel stimulates
 *         (electrical, magnetic, MR transmit or gradient), else Sensory if a channel reaches a person (sound,
 *         light), else None.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT PersonOutput person_output_of(const StreamInfo& info) noexcept;

} // namespace mne

#endif // ENGINE_SIGNAL_OUTPUT_H
