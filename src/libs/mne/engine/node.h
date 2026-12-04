//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Node, the one interface of everything that processes blocks in the engine, and its block views.
 *
 * A node follows the real-time standard of MNE-CPP (T14.2): prepare() allocates and configures and may fail;
 * process() runs once per block, is noexcept and MNE_NONBLOCKING, allocates nothing, takes no lock and returns
 * its errors as values. The same nodes run offline (as fast as a recording can be read) and in real time (paced
 * by an acquisition stream), and see the same blocks either way.
 *
 * A block is a view of samples in physical units and double precision (D1, D22): channels by samples, column
 * major and contiguous, so a node computes on it with Eigen without a copy. The engine owns the memory; it is
 * allocated when a graph is compiled. Each block carries the index of its first sample in the source stream
 * and the sampling rate, so its time is known in samples and in seconds. Acquisition rings hold samples in the
 * device's native format (int16, int24, float32, ...) and may wrap; the stream source decodes them once into
 * the engine's block, so no node deals with formats or wrap-around.
 */

#ifndef ENGINE_NODE_H
#define ENGINE_NODE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/realtime.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
class CompiledGraph;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What flows through a port: channels, sampling rate and, where known, the measurement info.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
struct SignalInfo
{
    Eigen::Index channels = 0;          /**< Rows of every block. */
    double sfreq = 0.0;                 /**< Samples per second. */
    std::shared_ptr<const Info> info{}; /**< Measurement info of the channels; null if the signal has none. */

    /**
     * @param[in] other   Another signal.
     *
     * @return Whether both describe the same signal (the same measurement info object, not an equal one).
     */
    bool operator==(const SignalInfo& other) const = default;
};

//=============================================================================================================
/**
 * @brief Read-only view of one block: channels by samples, contiguous and column major, with its first sample.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
class BlockView
{
public:
    /** An empty view. */
    BlockView() noexcept = default;

    //=========================================================================================================
    /**
     * @param[in] data           Channel 0 of sample 0; channels follow each other, then samples.
     * @param[in] channels       Rows.
     * @param[in] samples        Columns.
     * @param[in] first_sample   Index of column 0 in the source stream.
     * @param[in] sfreq          Samples per second.
     */
    BlockView(const double* data, Eigen::Index channels, Eigen::Index samples, std::uint64_t first_sample, double sfreq) noexcept
    : m_data(data)
    , m_channels(channels)
    , m_samples(samples)
    , m_firstSample(first_sample)
    , m_sfreq(sfreq)
    {
    }

    /** @return The samples as an Eigen matrix, channels by samples; no copy. */
    [[nodiscard]] Eigen::Map<const Eigen::MatrixXd> data() const noexcept
    {
        return {m_data, m_channels, m_samples};
    }

    /** @return Rows. */
    [[nodiscard]] Eigen::Index channels() const noexcept
    {
        return m_channels;
    }

    /** @return Columns. */
    [[nodiscard]] Eigen::Index samples() const noexcept
    {
        return m_samples;
    }

    /** @return Index of the first sample in the source stream; 0 is the first sample the source delivered. */
    [[nodiscard]] std::uint64_t first_sample() const noexcept
    {
        return m_firstSample;
    }

    /** @return Samples per second. */
    [[nodiscard]] double sfreq() const noexcept
    {
        return m_sfreq;
    }

    /** @return Time of the first sample in seconds since the first sample of the source stream. */
    [[nodiscard]] double time() const noexcept
    {
        return m_sfreq > 0.0 ? static_cast<double>(m_firstSample) / m_sfreq : 0.0;
    }

private:
    const double* m_data = nullptr;
    Eigen::Index m_channels = 0;
    Eigen::Index m_samples = 0;
    std::uint64_t m_firstSample = 0;
    double m_sfreq = 0.0;
};

//=============================================================================================================
/**
 * @brief Writable view of one output block of a node, laid out like BlockView; the engine owns the memory.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
class BlockWriteView
{
public:
    /** An empty view. */
    BlockWriteView() noexcept = default;

    //=========================================================================================================
    /**
     * @param[in] data           Channel 0 of sample 0.
     * @param[in] channels       Rows.
     * @param[in] samples        Columns.
     * @param[in] first_sample   Index of column 0 in the source stream.
     * @param[in] sfreq          Samples per second.
     */
    BlockWriteView(double* data, Eigen::Index channels, Eigen::Index samples, std::uint64_t first_sample, double sfreq) noexcept
    : m_data(data)
    , m_channels(channels)
    , m_samples(samples)
    , m_firstSample(first_sample)
    , m_sfreq(sfreq)
    {
    }

    /** @return The samples to write, channels by samples; no copy. */
    [[nodiscard]] Eigen::Map<Eigen::MatrixXd> data() const noexcept
    {
        return {m_data, m_channels, m_samples};
    }

    /** @return Rows. */
    [[nodiscard]] Eigen::Index channels() const noexcept
    {
        return m_channels;
    }

    /** @return Columns; equal to the samples of the node's inputs. */
    [[nodiscard]] Eigen::Index samples() const noexcept
    {
        return m_samples;
    }

    /** @return Index of the first sample in the source stream. */
    [[nodiscard]] std::uint64_t first_sample() const noexcept
    {
        return m_firstSample;
    }

    /** @return Samples per second. */
    [[nodiscard]] double sfreq() const noexcept
    {
        return m_sfreq;
    }

    /** @return The same block, read-only. */
    [[nodiscard]] BlockView view() const noexcept
    {
        return {m_data, m_channels, m_samples, m_firstSample, m_sfreq};
    }

private:
    double* m_data = nullptr;
    Eigen::Index m_channels = 0;
    Eigen::Index m_samples = 0;
    std::uint64_t m_firstSample = 0;
    double m_sfreq = 0.0;
};

//=============================================================================================================
/**
 * @brief What a node is: its type, its ports, its delay and whether its process() meets the real-time standard.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
struct NodeSpec
{
    std::string type{};                 /**< Type name in the NodeRegistry, e.g. "filter_stream". */
    std::vector<std::string> inputs{};  /**< Names of the input ports; empty for a source. */
    std::vector<std::string> outputs{}; /**< Names of the output ports; empty for a sink. */
    Eigen::Index delay = 0;             /**< Samples by which the outputs lag the inputs; 0 where it is not constant. */
    bool allocation_free = true;        /**< process() allocates nothing (T14.2); false for nodes still to be converted. */
};

//=============================================================================================================
/**
 * One node of a graph. Implementations allocate only in prepare(); process() runs on the real-time thread.
 *
 * A node instance belongs to one compiled graph at a time, except while a graph is swapped: a node that the new
 * graph shares with the old one carries its state over. The engine calls prepare() once per node and graph,
 * then process() per block, all on one thread; a node's own accessors for its results (evoked(), covariance(),
 * ...) are read on that thread or while the graph does not run.
 *
 * @brief The node interface: prepare() allocates, process() runs per block without allocating.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT Node
{
public:
    virtual ~Node();

    //=========================================================================================================
    /**
     * @return The node's type, ports, delay and real-time status; control path.
     */
    [[nodiscard]] virtual NodeSpec spec() const = 0;

    //=========================================================================================================
    /**
     * Configures the node for its inputs and allocates everything process() needs. Called before the first
     * block and again when the inputs change; it may reset the node's state.
     *
     * @param[in] inputs        One signal per input port, in the order of spec().inputs.
     * @param[in] max_samples   Most samples a block will have.
     *
     * @return One signal per output port, or why the node cannot process these inputs.
     */
    [[nodiscard]] virtual EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) = 0;

    //=========================================================================================================
    /**
     * Processes one block: reads the inputs, writes every output and updates the node's state. Allocates nothing,
     * takes no lock and never blocks.
     *
     * @param[in] inputs    One view per input port, all with the same samples and first sample.
     * @param[in] outputs   One view per output port, with the samples of the inputs (sources: of the acquired block).
     *
     * @return Nothing, or the code of what went wrong; the engine then zeroes the outputs and counts the error.
     */
    virtual BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING = 0;

    //=========================================================================================================
    /**
     * Clears the state, so the next block starts a new stream; keeps what prepare() allocated and allocates
     * nothing.
     */
    virtual void reset() noexcept = 0;

    /** @return The inputs of the last prepare() through a compiled graph; empty before. */
    [[nodiscard]] const std::vector<SignalInfo>& prepared_inputs() const noexcept
    {
        return m_preparedInputs;
    }

    /** @return The outputs that prepare() returned for prepared_inputs(). */
    [[nodiscard]] const std::vector<SignalInfo>& prepared_outputs() const noexcept
    {
        return m_preparedOutputs;
    }

    /** @return The block length of the last prepare() through a compiled graph; 0 before. */
    [[nodiscard]] Eigen::Index prepared_samples() const noexcept
    {
        return m_preparedSamples;
    }

protected:
    Node() = default;
    Node(const Node&) = default;
    Node(Node&&) noexcept = default;
    Node& operator=(const Node&) = default;
    Node& operator=(Node&&) noexcept = default;

private:
    friend class CompiledGraph;

    std::vector<SignalInfo> m_preparedInputs;
    std::vector<SignalInfo> m_preparedOutputs;
    Eigen::Index m_preparedSamples = 0;
};

//=============================================================================================================
/**
 * A node without inputs that brings samples into a graph: an acquisition stream, a recording, data in memory.
 * The executor calls acquire() before each block, which waits for the samples (a stream) or reads them (a
 * recording); then process() writes them to the output without waiting. acquire() is where a real-time thread
 * sleeps; it is not MNE_NONBLOCKING.
 *
 * @brief A node that brings samples into a graph: acquire() waits for the next block, process() delivers it.
 *
 * @snippet ex_engine/main.cpp engine_graph
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SourceNode : public Node
{
public:
    //=========================================================================================================
    /**
     * Makes the next block ready: waits for it up to @p timeout, or reads it.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing when a block is ready, else Timeout, EndOfStream or Source.
     */
    virtual BlockResult acquire(std::chrono::nanoseconds timeout) noexcept = 0;

    /** @return Samples of the block acquire() made ready; at most the prepared block length. */
    [[nodiscard]] virtual Eigen::Index acquired_samples() const noexcept MNE_NONBLOCKING = 0;

    /** @return Index of its first sample in the source stream. */
    [[nodiscard]] virtual std::uint64_t acquired_first_sample() const noexcept MNE_NONBLOCKING = 0;

    /** @return Samples lost before the engine could take them since the source started; 0 for recordings. */
    [[nodiscard]] virtual std::uint64_t lost_samples() const noexcept
    {
        return 0;
    }
};

} // namespace mne

#endif // ENGINE_NODE_H
