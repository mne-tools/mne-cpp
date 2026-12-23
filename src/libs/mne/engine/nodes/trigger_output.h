//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trigger_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TriggerOutput: a sink that writes a pulse into an mne_acq output stream when a channel crosses a threshold.
 */

#ifndef ENGINE_TRIGGER_OUTPUT_H
#define ENGINE_TRIGGER_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node_parameter.h>
#include "stream_output.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Watches one channel of its input and, at every rise from below a threshold to at or above it, writes a pulse into
 * an output stream of mne_acq (a trigger output, TriggerOut) and an event with it. The pulse goes out as early as
 * the device allows: at the stream's earliest writable sample (StreamWriter::earliestWritableSample()), after the
 * previous pulse, plus StreamOutputSettings::lead_samples; the samples before it are the stream's fill. It never
 * waits and shares the stream's writer with the other nodes of the StreamOutput family. A device that records its output back
 * (OutputCapture, synthetic://?trigger_out=1) then shows when the pulse was emitted, so the latency from the
 * triggering input sample to the output is measured on the device's clock. A trigger line is not an output to a
 * person (NodeSpec::person_output is PersonOutput::None), so the safety rules for outputs to a person do not apply.
 *
 * @brief Sink node: a threshold crossing on one channel becomes a pulse on an mne_acq trigger output.
 *
 * @snippet ex_engine/main.cpp engine_trigger_output
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT TriggerOutput : public StreamOutput
{
public:
    /** @brief Channel, threshold and pulse. */
    struct Settings
    {
        int channel = -1;              /**< Row to watch; -1 for the first stimulus channel of the input's measurement info, or row 0 without one. */
        double threshold = 0.5;        /**< A pulse fires when the channel rises from below this to at or above it. */
        int pulse_samples = 1;         /**< Samples of the pulse in the output stream, at least one. */
        double value = 1.0;            /**< Value of every channel of the output during the pulse, in physical units. */
        std::int32_t event_code = 1;   /**< Code of the event written with each pulse. */
        StreamOutputSettings output{}; /**< Delay of a pulse after the earliest writable sample, declared hold on underrun. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * @param[in] output     An output stream whose writer is free or held by another node of the StreamOutput
     *                       family; the node takes or shares it in prepare().
     * @param[in] settings   Channel, threshold and pulse.
     */
    TriggerOutput(const SampleStream& output, Settings settings);

    ~TriggerOutput() override;
    TriggerOutput(const TriggerOutput&) = delete;
    TriggerOutput& operator=(const TriggerOutput&) = delete;
    TriggerOutput(TriggerOutput&&) = delete;
    TriggerOutput& operator=(TriggerOutput&&) = delete;

    /**
     * @return Type "trigger_output", input "in", no output, allocation-free, no model, and PersonOutput::None: a
     *         trigger line marks time for devices (a recorder, a stimulus computer) and reaches no person by itself,
     *         so the safety rules for outputs to a person do not apply. A device that turns the pulses into
     *         stimulation is driven by a node that declares PersonOutput::Stimulation instead.
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes or shares the writer of the output stream and allocates the pulse.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No signal, or ShapeMismatch (not one input), InvalidParameter (a channel out of range, an empty pulse)
     *         or Source (the stream is no output stream, its writer is taken, or it has no channels).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Finds the rising crossings of the block and writes a pulse for each; never waits for the stream.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch. A pulse the stream has no space for is counted (missed()).
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Forgets the last sample, so the next block starts a new stream. */
    void reset() noexcept override;

    /** @return The settings, with the live parameters as set last. */
    [[nodiscard]] const Settings& settings() const;

    //=========================================================================================================
    /**
     * @return The live parameters: threshold and event_code, at a block boundary; the descriptions NodeRegistry gives
     *         for "trigger_output".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "threshold" or "event_code".
     *
     * @return The value set last, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "threshold" or "event_code".
     * @param[in] value   The new value.
     *
     * @return The change, nullptr before prepare(), or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return Pulses written; thread-safe. */
    [[nodiscard]] std::uint64_t fired() const noexcept;

    /** @return Crossings whose pulse could not be written (no space in the stream, or too late); thread-safe. */
    [[nodiscard]] std::uint64_t missed() const noexcept;

private:
    /** Writes one pulse at the earliest sample the device still takes; never waits, allocates nothing. */
    void fire() noexcept MNE_NONBLOCKING;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_TRIGGER_OUTPUT_H
