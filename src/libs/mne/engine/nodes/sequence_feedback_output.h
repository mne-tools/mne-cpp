//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sequence_feedback_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SequenceFeedbackOutput: the closed loop of an MR sequence - EEG triggers become flip-angle requests, head poses prospective motion correction.
 */

#ifndef ENGINE_SEQUENCE_FEEDBACK_OUTPUT_H
#define ENGINE_SEQUENCE_FEEDBACK_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include "stream_output.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The controller of a closed-loop MR acquisition: writes the sequence feedback of an MR device (blochsim:// of mne_acq,
 * D13) from a live signal. The output stream decides what it controls; its channel 0 is "valid" (1 for every sample the
 * node writes, so the device tells feedback from underrun):
 *
 * - a stream with an MR transmit channel (blochsim's "rf": valid, flip_deg) takes a flip-angle request: a rising edge
 *   of the input row trigger_channel over threshold requests flip_deg, for hold seconds or, with hold 0, until reset();
 *   without a trigger the request is 0, the protocol's flip angle. It reaches a person: PersonOutput::Stimulation.
 * - any other stream (blochsim's "pmc": valid, q1, q2, q3, x, y, z) takes the head pose of the newest input sample, rows
 *   pose_channels (q1, q2, q3 of a unit quaternion and x, y, z in metres, as HeadPositionStream and the tracker give
 *   them); with correct_motion off it sends the identity pose.
 *
 * Feedback is a state, not a signal: every block writes the current state for the next sample the device reads
 * (StreamOutput::write_state()), so the sequence applies it at its next TR boundary and never waits for the graph;
 * prepare() writes the first state, so a lockstep simulation knows the client. The input may run at any rate, e.g.
 * EEG at 1 kHz for TRs of 10 ms.
 *
 * @brief Sink node: the closed-loop controller of an MR sequence - EEG triggers to flip-angle requests, head poses to prospective motion correction.
 *
 * @snippet ex_acq_mri/main.cpp engine_sequence_feedback
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SequenceFeedbackOutput : public StreamOutput
{
public:
    /** @brief The trigger, the requested flip angle, the pose rows and the margin. */
    struct Settings
    {
        int trigger_channel = -1;                           /**< Flip requests: input row of the trigger; -1 for none. */
        double threshold = 0.5;                             /**< Flip requests: the trigger fires when the row rises above it. */
        double flip_deg = 30.0;                             /**< Flip requests: the flip angle requested after a trigger. */
        double hold = 0.0;                                  /**< Flip requests: seconds a request lasts; 0 until reset(). */
        std::array<int, 6> pose_channels{0, 1, 2, 3, 4, 5}; /**< Poses: input rows of q1, q2, q3, x, y, z. */
        bool correct_motion = true;                         /**< Poses: send the pose (on) or the identity (off). */
        std::optional<PersonOutput> person_output{};        /**< What reaches a person; none: from the stream's channel kinds. */
        StreamOutputSettings output{};                      /**< Margin (samples of the feedback stream written ahead) and declared hold. */
    };

    //=========================================================================================================
    /**
     * @param[in] output     A feedback output stream (channel 0 "valid"), its writer free or held by the StreamOutput family.
     * @param[in] settings   Trigger, flip angle, pose rows, margin.
     */
    SequenceFeedbackOutput(const SampleStream& output, Settings settings);

    ~SequenceFeedbackOutput() override;
    SequenceFeedbackOutput(const SequenceFeedbackOutput&) = delete;
    SequenceFeedbackOutput& operator=(const SequenceFeedbackOutput&) = delete;
    SequenceFeedbackOutput(SequenceFeedbackOutput&&) = delete;
    SequenceFeedbackOutput& operator=(SequenceFeedbackOutput&&) = delete;

    /** @return Type "sequence_feedback_output", input "in", no output, allocation-free, what it delivers to a person. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes or shares the writer of the feedback stream, checks the rows it reads and writes the first state.
     *
     * @param[in] inputs        One signal at any rate.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No signal, or ShapeMismatch (not one input, a row out of range), InvalidParameter (a stream without a
     *         "valid" channel 0, a pose stream without six pose channels) or Source (no output stream, its writer is taken).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Updates the state from the block and writes it for the device's next sample; never waits, allocates nothing.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Ends a latched flip request and forgets the last trigger level. */
    void reset() noexcept override;

    //=========================================================================================================
    /**
     * @return The live parameters: flip_deg, hold and correct_motion (all at the next block); the descriptions
     *         NodeRegistry gives for "sequence_feedback_output".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "flip_deg", "hold" or "correct_motion".
     *
     * @return The value set last, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "flip_deg", "hold" or "correct_motion".
     * @param[in] value   The new value.
     *
     * @return The change, nullptr before prepare(), or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return Whether the node writes flip-angle requests (an MR transmit stream), after prepare(). */
    [[nodiscard]] bool controls_flip() const noexcept;

    /** @return Triggers that started a flip request; thread-safe. */
    [[nodiscard]] std::uint64_t triggers() const noexcept;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_SEQUENCE_FEEDBACK_OUTPUT_H
