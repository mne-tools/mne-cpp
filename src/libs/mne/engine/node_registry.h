//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_registry.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeRegistry: creates nodes by type from the attributes of an MNA pipeline node.
 */

#ifndef ENGINE_NODE_REGISTRY_H
#define ENGINE_NODE_REGISTRY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"
#include "engine_error.h"
#include "engine_global.h"
#include "node.h"
#include "node_parameter.h"
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class PipelineGraph;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The catalog of the node types an MNA graph can name in streaming mode. instance() holds the built-in nodes:
 *
 * | Type | Node | Attributes |
 * |---|---|---|
 * | stream_source | StreamSource::open() | uri, gating, low_latency |
 * | recording_source | RecordingSource::open() | path |
 * | filter_stream | FilterStream | type (lowpass, highpass, bandpass, bandstop), order, l_freq, h_freq, picks |
 * | filter_bandpass | FilterStream | l_freq, h_freq, order: the streaming form of the batch operation |
 * | evoked_stream | EvokedStream | pre_stim, post_stim, trigger_channel, trigger_threshold, averages, baseline, reject (or reject_grad, reject_mag, reject_eeg, reject_eog), event_codes |
 * | covariance_stream | CovarianceStream | half_life (seconds), publish_interval (seconds) |
 * | noise_psd_stream | NoisePSDStream | fft_length, blocks |
 * | display_output | DisplayOutput | decimation, picks, seconds |
 * | recording_output | RecordingOutput | file, split_size (MiB), recording, ring_seconds |
 * | noise_reduction_stream | NoiseReductionStream | ssp, compensator, filter, filter_type, l_freq, h_freq, taps, transition, design, filter_channels, sphara, sphara_system, sphara_first, sphara_second, sphara_dir |
 * | head_position_stream | HeadPositionStream | digitizer, asynchronous, coil_frequencies, window, hop, continuous, max_error, movement_threshold (mm), rotation_threshold (degrees), ssp, compensator |
 * | forward_stream | ForwardStream | meas, src, bem, mri_head, atlas, head_position_from, recompute, movement_threshold (mm), rotation_threshold (degrees), clustering, cluster_size, seed, include_meg, include_eeg, accurate, mindist |
 * | source_estimate_stream | SourceEstimateStream | forward or forward_from, covariance or covariance_from, evoked_from, method, lambda2, loose, depth, pick_normal, channel_types, time_point, reject_eog, event_code |
 * | connectivity_stream | ConnectivityStream | metric, trials, l_freq, h_freq, window, trial_length, channels |
 *
 * Each type also describes its live parameters (parameters()); their ids are attribute names, so a value changed
 * while the graph runs is saved into the setup's ParameterTree and a reloaded setup creates the node with it.
 *
 * An attribute that names a file is a path; an attribute "<data>_from" names the node of the graph that publishes the
 * data, which bind_observers() hands to the observing node (Node::observe) once every node exists.
 *
 * @brief Creates stream nodes by type; builds a NodeGraph from an MNA PipelineGraph.
 *
 * @snippet ex_engine/main.cpp engine_mna
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT NodeRegistry
{
public:
    /** Creates a node from the attributes of an MNA node. */
    using Factory = std::function<EngineExpected<std::shared_ptr<Node>>(const JSONObject& attributes)>;

    /** An empty registry. */
    NodeRegistry();

    /** @return The process-wide registry with the built-in nodes. */
    static NodeRegistry& instance();

    //=========================================================================================================
    /**
     * Registers a node type; replaces an earlier one of the same name.
     *
     * @param[in] type          Type name, as an MNA node's op_type names it.
     * @param[in] description   What the node does.
     * @param[in] factory       Creates the node.
     * @param[in] parameters    Its live parameters (Node::parameters()), so the command registry and generated panels
     *                          know them before a node exists; their ids are attribute names of the factory.
     */
    void register_node(std::string type, std::string description, Factory factory, std::vector<NodeParameterInfo> parameters = {});

    //=========================================================================================================
    /**
     * @param[in] type   A type name.
     *
     * @return The live parameters it was registered with; empty if it has none or is not registered.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters(std::string_view type) const;

    /** @param[in] type   A type name. @return Whether it is registered. */
    [[nodiscard]] bool has_node(std::string_view type) const;

    /** @return The registered types in ascending order. */
    [[nodiscard]] StringList registered_nodes() const;

    /** @param[in] type   A type name. @return Its description; empty if it is not registered. */
    [[nodiscard]] std::string description(std::string_view type) const;

    //=========================================================================================================
    /**
     * Creates a node.
     *
     * @param[in] type         Type name.
     * @param[in] attributes   Its attributes.
     *
     * @return The node, or UnknownType, InvalidParameter or the factory's error.
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> create(std::string_view type, const JSONObject& attributes) const;

    //=========================================================================================================
    /**
     * Builds the node graph of an MNA graph: one node per pipeline node, created by its op_type with its
     * attributes, connected as its ports are. A port name the node does not have maps to the node's only port of
     * that direction, so an operation's port names (filter_bandpass: raw_data, filtered) work. A node of @p running
     * with the same id, type and attributes is taken over instead of created, so it keeps its state when the new
     * graph is swapped in; this is how a parameter change replaces only the nodes it touches.
     *
     * @param[in] graph     The MNA graph; its parameter tree already applied.
     * @param[in] running   A graph that runs now, or nullptr.
     *
     * Attributes "<data>_from" name the node whose published result a node observes; instantiate() binds them with
     * bind_observers().
     *
     * @return The node graph, or UnknownType, InvalidGraph (a graph-level input) or a factory's error.
     */
    [[nodiscard]] EngineExpected<NodeGraph> instantiate(const PipelineGraph& graph, const CompiledGraph* running = nullptr) const;

    //=========================================================================================================
    /**
     * Lets every node of @p graph observe the published results its attributes "<data>_from" name: for an attribute
     * covariance_from = "cov", Node::observe("covariance", the node "cov"). Called by instantiate() and when a
     * restarted node replaces another, so observers follow the new node.
     *
     * @param[in] graph   A node graph with the attributes its nodes were created from.
     *
     * @return Nothing, or InvalidGraph (an unknown node) or the observer's error.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static EngineExpected<void> bind_observers(const NodeGraph& graph);

private:
    struct Entry
    {
        std::string description;
        Factory factory;
        std::vector<NodeParameterInfo> parameters;
    };

    std::map<std::string, Entry, std::less<>> m_entries;
};

} // namespace mne

#endif // ENGINE_NODE_REGISTRY_H
