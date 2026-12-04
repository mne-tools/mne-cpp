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
#include <string_view>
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
 * What a node delivers to a person, for the safety rules of graph validation (T14.6).
 *
 * @since 3.0.0
 */
enum class PersonOutput : std::uint8_t
{
    None,       /**< Nothing reaches a person: processing, display for the operator, recording, triggers to devices. */
    Sensory,    /**< Reaches a person through the senses: sound, light, images, neurofeedback to a participant. */
    Stimulation /**< Stimulates the nervous system: electrical or magnetic stimulation (tACS, tDCS, TMS, DBS). */
};

//=============================================================================================================
/**
 * @param[in] output   What a node delivers to a person.
 *
 * @return Its name, e.g. "Stimulation".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(PersonOutput output) noexcept;

//=============================================================================================================
/**
 * What a node is: its type, its ports, its delay, whether its process() meets the real-time standard and, for
 * the safety rules of graph validation (T14.6), whether it is a model and what it delivers to a person.
 *
 * A model node computes a learned or estimated decision (ML inference, a decoder, a classifier); a compiled graph
 * lists every path from a model node to a stimulation output and refuses it if the application's SafetyPolicy says
 * so. An output to a person (sensory or stimulation) is essential, so it and the nodes it reads from are never
 * degraded, and is in an incident when a node it reads from fails, misses its budget, or is a model whose
 * confidence falls below its threshold (NodePolicy::confidence_threshold): by default it then receives zeros until
 * CompiledGraph::resume_person_outputs(); its OutputSafety may choose otherwise.
 *
 * @brief What a node is: type, ports, delay, real-time status, and whether it is a model or an output to a person.
 *
 * @snippet ex_engine/main.cpp engine_node
 * @snippet ex_engine/main.cpp engine_safety_nodes
 *
 * @since 3.0.0
 */
struct NodeSpec
{
    std::string type{};                              /**< Type name in the NodeRegistry, e.g. "filter_stream". */
    std::vector<std::string> inputs{};               /**< Names of the input ports; empty for a source. */
    std::vector<std::string> outputs{};              /**< Names of the output ports; empty for a sink. */
    Eigen::Index delay = 0;                          /**< Samples by which the outputs lag the inputs; 0 where it is not constant. */
    bool allocation_free = true;                     /**< process() allocates nothing (T14.2); false for nodes still to be converted. */
    bool model = false;                              /**< Its outputs are learned or estimated decisions: ML inference, decoders (T14.6). @since 3.0.0 */
    std::string confidence{};                        /**< Model nodes: the output port with its confidence in [0, 1]; empty if it has none. @since 3.0.0 */
    PersonOutput person_output = PersonOutput::None; /**< What it delivers to a person, e.g. a node that drives an output device (T14.6). @since 3.0.0 */
};

//=============================================================================================================
/**
 * One node of a graph. Implementations allocate only in prepare(); process() runs on the real-time thread.
 *
 * A node instance belongs to one compiled graph at a time, except while a graph is swapped: a node that the new
 * graph shares with the old one carries its state over. The engine calls prepare() once per node and graph,
 * then process() per block, never two calls at the same time; with a thread pool, successive blocks may run on
 * different threads, each call ordered after the previous one. Only process_partition() of a node that declares
 * partition_units() runs on several threads at once. A node's own accessors for its results (evoked(),
 * covariance(), ...) are read while the graph does not run, or on the thread that runs it without a pool.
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

    //=========================================================================================================
    /**
     * Declares that the node's work splits into independent units, e.g. its channels: units in disjoint ranges
     * share no state and no output element, so a team of threads may process the ranges at the same time
     * (process_partition()). Read after prepare().
     *
     * @return The number of units; 0 (the default) when the node runs on one thread.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual Eigen::Index partition_units() const noexcept;

    //=========================================================================================================
    /**
     * Processes the units [@p first, @p end) of one block. For a block, the executor calls it once for each of
     * fixed, disjoint ranges that together cover [0, partition_units()), possibly at the same time on several
     * threads, instead of calling process(). Together the calls must give what process() gives, bit for bit, and,
     * like process(), allocate nothing, take no lock and never block.
     *
     * @param[in] inputs    One view per input port, as for process().
     * @param[in] outputs   One view per output port, as for process().
     * @param[in] first     First unit.
     * @param[in] end       One past the last unit.
     *
     * @return Nothing, or the code of what went wrong; the default fails with NotPrepared.
     *
     * @since 3.0.0
     */
    virtual BlockResult process_partition(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs, Eigen::Index first,
                                          Eigen::Index end) noexcept MNE_NONBLOCKING;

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
 * Where the samples of a source lie in time: the clock domain the source belongs to and the domain tick of its
 * sample 0, in integer arithmetic as mne_acq's StreamTimebase. Sources that are phase-locked in the same domain
 * (one device, devices on one clock) are aligned sample-exactly (map_range_exact()); other sources are aligned
 * nominally, with their samples 0 at the same instant and their nominal rates.
 *
 * @brief The clock of a source: domain, tick rate, ticks per sample and the tick of sample 0.
 *
 * @snippet ex_engine_setup/main.cpp engine_setup_sources
 *
 * @since 3.0.0
 */
struct SourceClock
{
    std::uint64_t domain = 0;           /**< Clock domain id (mne_acq clock_domain_id() of its name); 0 for a free-running source. */
    std::uint64_t ticks_per_second = 0; /**< Domain ticks per second. */
    std::uint64_t ticks_per_sample = 1; /**< Domain ticks per sample. */
    std::int64_t origin_tick = 0;       /**< Domain tick of sample 0. */
    bool phase_locked = false;          /**< The origin is known: the mapping to other sources of the domain is sample-exact. */

    /**
     * @param[in] other   Another clock.
     *
     * @return Whether both describe the same clock.
     */
    bool operator==(const SourceClock& other) const = default;
};

//=============================================================================================================
/**
 * A node without inputs that brings samples into a graph: an acquisition stream, a recording, data in memory.
 * The executor calls acquire() before each block, which waits for the samples (a stream) or reads them (a
 * recording); then process() writes them to the output without waiting. acquire() is where a real-time thread
 * sleeps; it is not MNE_NONBLOCKING.
 *
 * In a graph with several sources, the reference source sets the blocks with acquire(); every other source
 * follows it with acquire_samples(), asked for the samples that lie in the time span of the reference's block.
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

    //=========================================================================================================
    /**
     * Makes the next @p samples samples ready, as acquire() does for a block of the prepared length; fewer only at
     * the end of the stream. This is how a source follows the reference source of a graph. A source that does not
     * override it (the default fails with Failed) can only be the reference source.
     *
     * @param[in] samples   Samples to make ready; at least one and at most the prepared block length.
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing when the samples are ready, else Timeout, EndOfStream, Source or Failed.
     *
     * @since 3.0.0
     */
    virtual BlockResult acquire_samples(Eigen::Index samples, std::chrono::nanoseconds timeout) noexcept;

    /**
     * @return The clock of the source; the default is free-running, so the source is aligned nominally.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual SourceClock clock() const noexcept;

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
