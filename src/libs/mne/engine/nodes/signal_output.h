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
#include <mne/engine/node.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <memory>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class SampleStream;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Writes rows of its input, scaled, into an output stream of mne_acq (an audio output such as
 * simulated-audio://, an analog output), sample after sample, so the stream plays the signal continuously on the
 * device's clock. The node never waits: when the stream has no space for a block (the device has stopped or plays
 * slower than the graph produces) the block is dropped and counted, and when the graph falls behind the device
 * plays the stream's underrun fill (zeros for audio) and the node counts the gap. Output to a person is never
 * late; it is dropped. The input and the stream have the same sampling rate. Settings::lead_samples of silence
 * go before the first block and after every gap, so the device plays the signal that much later and the graph's
 * jitter up to that margin causes no gap: the latency budget of the output.
 *
 * @brief Sink node: rows of the input played on a clocked mne_acq output stream; never waits.
 *
 * @snippet ex_engine_audio_output/main.cpp engine_signal_output
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SignalOutput : public Node
{
public:
    /** @brief Which rows are played, and how loud. */
    struct Settings
    {
        std::vector<int> channels{};   /**< Input row of each output channel, in order; empty: rows 0, 1, ... */
        double gain = 1.0;             /**< Factor from the input's units to the stream's physical units. */
        Eigen::Index lead_samples = 0; /**< Silence before the first block and after a gap: the margin against the graph's jitter. */
    };

    //=========================================================================================================
    /**
     * @param[in] output     An output stream whose writer is free; the node takes the writer in prepare().
     * @param[in] settings   Rows and gain.
     */
    SignalOutput(const SampleStream& output, Settings settings);

    ~SignalOutput() override;
    SignalOutput(const SignalOutput&) = delete;
    SignalOutput& operator=(const SignalOutput&) = delete;

    /** @return Type "signal_output", input "in", no output, allocation-free. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the writer of the output stream (once) and allocates one block of the output channels.
     *
     * @param[in] inputs        One signal at the stream's sampling rate.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No signal, or ShapeMismatch (not one input, a row out of range), InvalidParameter (another sampling
     *         rate, more rows than the stream has channels) or Source (no output stream, or its writer is taken).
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

    /** Keeps the stream: it continues with the next block, after Settings::lead_samples of silence. */
    void reset() noexcept override;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const;

    /** @return Samples written into the stream; thread-safe. */
    [[nodiscard]] std::uint64_t written_samples() const noexcept;

    /** @return Samples dropped because the stream had no space; thread-safe. */
    [[nodiscard]] std::uint64_t dropped_samples() const noexcept;

    /** @return Samples the device played as underrun fill before a block of the node arrived; thread-safe. */
    [[nodiscard]] std::uint64_t underrun_samples() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_SIGNAL_OUTPUT_H
