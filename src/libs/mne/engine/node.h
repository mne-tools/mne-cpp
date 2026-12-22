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
#include "node_parameter.h"
#include <mne/base/json.h>
#include <mne/base/realtime.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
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
 * What the channels of one sample form in space, as mne_acq's StreamGeometryKind.
 *
 * @since 3.0.0
 */
enum class SignalGeometryKind : std::uint8_t
{
    None = 0,       /**< Channels are sensors (EEG, MEG, fNIRS); the default. */
    ImageFrame = 1, /**< Every sample is a 2-D image (functional ultrasound, camera): channels are pixels, nz is 1. */
    Volume = 2,     /**< Every sample is a 3-D volume (real-time fMRI): channels are voxels. */
    KSpace = 3      /**< MR raw data: channels are receive coils, samples readout points; shape is the encoding matrix. */
};

//=============================================================================================================
/**
 * The geometry of a signal whose samples are images, volumes or k-space readouts (D38), carried by a StreamSource
 * from mne_acq's StreamInfo::geometry. For ImageFrame and Volume the channels are voxels, x fastest, then y, then z
 * (channel c = x + nx * (y + ny * z), as NIfTI), so a block of N samples is a series of N frames; the affine maps
 * voxel indices (x, y, z, 1) to millimetres in @c frame. For KSpace the channels are receive coils and the
 * k-space position of each readout comes with the device's segment headers, read as @c trajectory names.
 *
 * @brief Optional geometry of a signal: kind, frame shape, voxel size and voxel to millimetre affine.
 *
 * @snippet ex_engine_live/main.cpp engine_live_geometry
 *
 * @since 3.0.0
 */
struct SignalGeometry
{
    SignalGeometryKind kind = SignalGeometryKind::None;                                                            /**< What a sample is. */
    std::array<std::uint32_t, 3> shape{0, 0, 0};                                                                   /**< nx, ny, nz; nz is 1 for an image frame. */
    std::array<double, 3> voxel_size{0.0, 0.0, 0.0};                                                               /**< Voxel edge lengths in mm. */
    std::array<double, 16> affine{1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0}; /**< Voxel (x, y, z, 1) -> mm, 4 x 4 row major. */
    std::string frame{};                                                                                           /**< Coordinate frame of the affine, e.g. "scanner"; empty if unknown. */
    std::string trajectory{};                                                                                      /**< KSpace: how segment headers give each readout's position. */

    /** @return Voxels of one frame, nx * ny * nz; 0 without a geometry. */
    [[nodiscard]] std::uint64_t voxel_count() const noexcept
    {
        return kind == SignalGeometryKind::None ? 0 : std::uint64_t{shape[0]} * shape[1] * shape[2];
    }

    /**
     * @param[in] other   Another geometry.
     *
     * @return Whether both are the same.
     */
    bool operator==(const SignalGeometry& other) const = default;
};

//=============================================================================================================
/**
 * @brief What flows through a port: channels, sampling rate and, where known, the measurement info and the geometry.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
struct SignalInfo
{
    Eigen::Index channels = 0;                         /**< Rows of every block. */
    double sfreq = 0.0;                                /**< Samples per second. */
    std::shared_ptr<const Info> info{};                /**< Measurement info of the channels; null if the signal has none. */
    SignalGeometry geometry{};                         /**< Images, volumes or k-space; SignalGeometryKind::None for sensor signals. @since 3.0.0 */
    std::optional<std::int32_t> replay_first_sample{}; /**< Original sample at graph zero, relative to info's measurement date; unset for live signals. @since 3.0.0 */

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
 * What kind of result a node publishes for readers on other threads.
 *
 * @since 3.0.0
 */
enum class ResultKind : std::uint8_t
{
    Evoked,         /**< Evoked responses, e.g. of EvokedStream. */
    Covariance,     /**< A covariance matrix, e.g. of CovarianceStream. */
    HeadPosition,   /**< A head position (device to head transformation). */
    SourceEstimate, /**< Source amplitudes. */
    Connectivity,   /**< A connectivity matrix. */
    Spectrum,       /**< A power spectrum. */
    ImageFrame,     /**< An image or volume frame (D38). */
    Other           /**< Anything else; its summary says what it is. */
};

//=============================================================================================================
/**
 * @param[in] kind   A result kind.
 *
 * @return Its name, e.g. "evoked", "covariance", "head_position".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(ResultKind kind) noexcept;

//=============================================================================================================
/**
 * A result a node publishes besides its output ports, e.g. the evoked responses of an averaging node. The node
 * writes it on the real-time thread into a preallocated latest-value slot (LatestValue), so any thread reads its
 * newest value without blocking the node; the node's own accessor gives the typed value, Node::result_summary() a
 * JSON summary for the registry and agents.
 *
 * @brief Name, kind and description of a result a node publishes for readers on other threads.
 *
 * @snippet ex_engine_live/main.cpp engine_live_results
 *
 * @since 3.0.0
 */
struct PublishedResultInfo
{
    std::string name{};                  /**< Unique within the node, e.g. "evoked". */
    ResultKind kind = ResultKind::Other; /**< What it is. */
    std::string description{};           /**< One sentence. */
};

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

    //=========================================================================================================
    /**
     * Describes the node's live parameters, e.g. the cut-offs of a filter; control path.
     *
     * @return One description per parameter; empty (the default) for a node without live parameters.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<NodeParameterInfo> parameters() const;

    //=========================================================================================================
    /**
     * Reads a parameter back on the control path: the value the node was created with, or the last one staged.
     *
     * @param[in] id   A parameter id of parameters().
     *
     * @return Its value, or InvalidParameter if the node has no such parameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual EngineExpected<NodeParameterValue> parameter(std::string_view id) const;

    //=========================================================================================================
    /**
     * Stage phase of a live change, on the caller's thread while the node may be processing a block on another
     * one: checks the value against the node's state, computes and allocates what it needs, and returns the change
     * that commit() swaps in at a block boundary. Touches nothing process() uses. Control threads stage one change at
     * a time (CompiledGraph::set_parameter() serialises them). Only for parameters that are not ParameterApply::Restart.
     *
     * @param[in] id      A parameter id of parameters().
     * @param[in] value   The new value, already checked against its description (check_parameter_value()).
     *
     * @return The change; nullptr if nothing needs to be committed (a node that is not prepared applies it at
     *         once). InvalidParameter if the node has no such parameter or rejects the value.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value);

    //=========================================================================================================
    /**
     * For a ParameterApply::Restart parameter: a new node, not prepared, like this one but with the new value; the
     * engine prepares it in a rebuilt graph and swaps that in between two blocks (BlockExecutor::set_parameter()).
     *
     * @param[in] id      A parameter id of parameters().
     * @param[in] value   The new value, already checked against its description.
     *
     * @return The new node, or InvalidParameter (no such parameter, the value is rejected) or Failed (the default:
     *         the node cannot be replaced).
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const;

    //=========================================================================================================
    /**
     * @return The results the node publishes for readers on other threads; empty (the default) for none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<PublishedResultInfo> published_results() const;

    //=========================================================================================================
    /**
     * A JSON summary of the newest value of a published result, readable on any thread while the node runs: at
     * least "name", "kind", "version" (values published, 0 before the first) and "sample" (the sample it was
     * computed at), plus what describes it (shape, averages).
     *
     * @param[in] name   A result name of published_results().
     *
     * @return The summary, or UnknownData if the node publishes no such result.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual EngineExpected<JSONObject> result_summary(std::string_view name) const;

    //=========================================================================================================
    /**
     * Lets the node follow a result another node of the graph publishes (published_results()), e.g. a source estimate
     * the covariance of a CovarianceStream. A setup names the publisher with the attribute "<data>_from" of the
     * observing node; NodeRegistry::instantiate() calls observe(<data>, publisher) after it created every node of the
     * graph and before any is prepared, also for a node it keeps from the running graph. The observer reads the
     * publication on a thread of its own, never on the real-time thread, and hands what it derives from it (an
     * operator, a forward solution) to process() at a block boundary.
     *
     * @param[in] data        What the node observes, e.g. "covariance", "forward", "head_position", "evoked".
     * @param[in] publisher   The node of the graph that publishes it.
     *
     * @return Nothing, or InvalidParameter: the node observes no such data, or the publisher does not publish it.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual EngineExpected<void> observe(std::string_view data, const std::shared_ptr<Node>& publisher);

    //=========================================================================================================
    /**
     * Tells the node which of its outputs anyone reads: a node of its graph, or the application through the outputs
     * CompileOptions::read_outputs names (a setup's outputs). CompiledGraph::compile() calls it once the graph is
     * prepared, also for a node it keeps from the running graph, whose process() may run meanwhile. A node may then
     * leave an output nobody reads unwritten, e.g. a source estimate of every sample when only its published results
     * are used. The default writes every output, and a graph compiled without read_outputs reads every output.
     *
     * @param[in] read   Per output port, in the order of NodeSpec::outputs, whether anyone reads it.
     *
     * @since 3.0.0
     */
    virtual void set_outputs_read(const std::vector<bool>& read) noexcept;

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
