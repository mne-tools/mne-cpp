//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NodeRegistry definitions and the built-in node types.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "node_registry.h"

#include "nodes/connectivity_stream.h"
#include "nodes/covariance_stream.h"
#include "nodes/display_output.h"
#include "nodes/evoked_stream.h"
#include "nodes/filter_stream.h"
#include "nodes/forward_stream.h"
#include "nodes/head_position_stream.h"
#include "nodes/inference_stream.h"
#include "nodes/mri_reconstruction_stream.h"
#include "nodes/noise_psd_stream.h"
#include "nodes/recording_output.h"
#include "nodes/noise_reduction_stream.h"
#include "nodes/recording_source.h"
#include "nodes/sequence_feedback_output.h"
#include "nodes/signal_output.h"
#include "nodes/source_estimate_stream.h"
#include "nodes/stream_source.h"
#include "nodes/trigger_output.h"
#include "nodes/volume_folder_source.h"
#include <mne/acq/acquisition_device.h>
#include <mne/acq/sample_stream.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/ml/inference_backend_registry.h>
#include <mne/ml/inference_model.h>
#include <mne/mna/pipeline_graph.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <format>
#include <limits>
#include <optional>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

std::vector<int> int_list(const JSONValue& value)
{
    std::vector<int> list;
    if (value.is_array()) {
        const JSONArray& array = value.to_array();
        for (std::size_t i = 0; i < array.size(); ++i) {
            list.push_back(array[i].to_int());
        }
    }
    return list;
}

EngineExpected<IIRFilter::FilterType> filter_type(const std::string& name)
{
    if (name == "lowpass") {
        return IIRFilter::LowPass;
    }
    if (name == "highpass") {
        return IIRFilter::HighPass;
    }
    if (name == "bandpass") {
        return IIRFilter::BandPass;
    }
    if (name == "bandstop") {
        return IIRFilter::BandStop;
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown filter type '{}'", name));
}

/** What an output node delivers to a person, by name; nullopt for an empty name. */
EngineExpected<std::optional<PersonOutput>> person_output(const std::string& name)
{
    for (const PersonOutput output : {PersonOutput::None, PersonOutput::Sensory, PersonOutput::Stimulation}) {
        std::string lower(to_string(output));
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name == lower) {
            return std::optional<PersonOutput>(output);
        }
    }
    if (name.empty()) {
        return std::optional<PersonOutput>();
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown person_output '{}'; none, sensory or stimulation", name));
}

/** Opens the device of an output node by its "uri" and finds its output stream "stream", or the first one. */
EngineExpected<std::pair<std::unique_ptr<AcquisitionDevice>, SampleStream>> open_output(const JSONObject& attributes, const char* type)
{
    const std::string uri = attributes["uri"].to_std_string();
    if (uri.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} needs a uri", type));
    }
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        return engine_error(EngineErrorCode::Source, std::format("cannot open {}: {}", uri, device.error().text()));
    }
    auto owned = std::make_unique<AcquisitionDevice>(std::move(*device));
    const std::string name = attributes["stream"].to_std_string();
    SampleStream stream;
    for (const SampleStream& candidate : owned->streams()) {
        const auto info = candidate.info();
        if (candidate.direction() == StreamDirection::Output && (name.empty() || (info && info->name == name))) {
            stream = candidate;
            break;
        }
    }
    if (!stream.isValid()) {
        return engine_error(EngineErrorCode::Source, std::format("{} has no output stream{}", uri, name.empty() ? std::string() : " '" + name + "'"));
    }
    return std::pair{std::move(owned), stream};
}

/** The margin and declared hold of an output node. */
StreamOutputSettings output_settings(const JSONObject& attributes)
{
    return {.lead_samples = attributes["lead_samples"].to_int(0), .hold_on_underrun = attributes["hold_on_underrun"].to_bool(false)};
}

/** The node's port of @p ports named @p name, or "" for its only port; nullopt if there is neither. */
std::optional<std::string> port_name(const std::vector<std::string>& ports, const std::string& name)
{
    if (std::ranges::find(ports, name) != ports.end()) {
        return name;
    }
    if (ports.size() == 1) {
        return std::string();
    }
    return std::nullopt;
}

/** The value of a parameter from the attribute of its id, checked, or its default; InvalidParameter for a bad attribute. */
EngineExpected<NodeParameterValue> attribute_value(const JSONObject& attributes, const NodeParameterInfo& info)
{
    if (!attributes.contains(info.id) || attributes[info.id].is_null()) {
        return info.default_value;
    }
    auto value = parameter_from_json(info, attributes[info.id]);
    if (!value) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("attribute {}: {}", info.id, value.error().message));
    }
    return value;
}

/** attribute_value() of the parameter @p id of @p infos, in its type. */
template<class T>
EngineExpected<T> attribute_value(const JSONObject& attributes, const std::vector<NodeParameterInfo>& infos, std::string_view id)
{
    const auto info = std::ranges::find(infos, id, &NodeParameterInfo::id);
    if (info == infos.end()) {
        return engine_error(EngineErrorCode::Failed, std::format("no parameter '{}' is described", id));
    }
    auto value = attribute_value(attributes, *info);
    if (!value) {
        return std::unexpected(value.error());
    }
    return std::get<T>(*value);
}

/**
 * Sets every parameter of a node that is not applied by restart from its attribute, or to its default, before the
 * node is prepared: the attributes of a setup and the live parameters are one set of names (D40). The restart
 * parameters are the factory's, which builds the node with them.
 */
EngineExpected<void> apply_attributes(Node& node, const JSONObject& attributes)
{
    for (const NodeParameterInfo& info : node.parameters()) {
        if (info.apply == ParameterApply::Restart) {
            continue;
        }
        auto value = attribute_value(attributes, info);
        if (!value) {
            return std::unexpected(value.error());
        }
        if (std::holds_alternative<std::monostate>(*value)) {
            continue;
        }
        auto staged = node.stage_parameter(info.id, *value);
        if (!staged) {
            return std::unexpected(staged.error());
        }
        if (*staged) {
            // Not running yet: the change takes effect here, on the thread that creates the node
            (*staged)->commit();
        }
    }
    return {};
}

/** The nodes that replace the processing plugins of MNE Scan 2.x, each with the descriptions of its live parameters. */
void register_scan_nodes(NodeRegistry& registry)
{
    registry.register_node(
        "head_position_stream", "Head position from the HPI coils over a sliding window, fitted on a side thread (2.x hpi).",
        [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            const auto infos = HeadPositionStream::parameter_infos();
            auto window = attribute_value<std::int64_t>(attributes, infos, "window");
            if (!window) {
                return std::unexpected(window.error());
            }
            HeadPositionStream::Settings settings;
            settings.window = static_cast<int>(*window);
            settings.hop = settings.window;
            settings.asynchronous = attributes["asynchronous"].to_bool(true);
            auto node = std::make_shared<HeadPositionStream>(settings);
            if (const std::string digitizer = attributes["digitizer"].to_std_string(); !digitizer.empty()) {
                auto points = read_dig_fif(digitizer);
                if (!points) {
                    return engine_error(EngineErrorCode::InvalidParameter, std::format("cannot read the digitizer {}: {}", digitizer, points.error().what()));
                }
                node->set_digitizers(std::move(*points));
            }
            if (auto applied = apply_attributes(*node, attributes); !applied) {
                return std::unexpected(applied.error());
            }
            return std::shared_ptr<Node>(std::move(node));
        },
        HeadPositionStream::parameter_infos());
    registry.register_node(
        "connectivity_stream", "Connectivity network of the newest trials, estimated on a worker thread (2.x neuronalconnectivity).",
        [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            const auto infos = ConnectivityStream::parameter_infos();
            auto window = attribute_value<std::string>(attributes, infos, "window");
            auto length = attribute_value<double>(attributes, infos, "trial_length");
            auto channels = attribute_value<std::string>(attributes, infos, "channels");
            if (!window || !length || !channels) {
                return std::unexpected(!window ? window.error() : (!length ? length.error() : channels.error()));
            }
            ConnectivityStream::Settings settings;
            settings.window = *window;
            settings.trial_length = *length;
            settings.channels = *channels;
            auto node = std::make_shared<ConnectivityStream>(std::move(settings));
            if (auto applied = apply_attributes(*node, attributes); !applied) {
                return std::unexpected(applied.error());
            }
            return std::shared_ptr<Node>(std::move(node));
        },
        ConnectivityStream::parameter_infos());
    registry.register_node(
        "noise_reduction_stream", "SSP, compensation, a causal FIR filter and SPHARA, each switchable live (2.x noisereduction).",
        [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            NoiseReductionStream::Settings settings;
            settings.sphara_dir = attributes["sphara_dir"].to_std_string();
            auto reference = attribute_value<bool>(attributes, NoiseReductionStream::parameter_infos(), "eeg_reference");
            if (!reference) {
                return std::unexpected(reference.error());
            }
            settings.eeg_reference = *reference;
            auto node = std::make_shared<NoiseReductionStream>(std::move(settings));
            if (auto applied = apply_attributes(*node, attributes); !applied) {
                return std::unexpected(applied.error());
            }
            return std::shared_ptr<Node>(std::move(node));
        },
        NoiseReductionStream::parameter_infos());
    registry.register_node(
        "forward_stream", "Forward solution that follows an observed head position, recomputed on a side thread (2.x rtfwd).",
        [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            ForwardStream::Settings settings;
            settings.bem = attributes["bem"].to_std_string();
            settings.src = attributes["src"].to_std_string();
            settings.mri_head = attributes["mri_head"].to_std_string();
            settings.meas = attributes["meas"].to_std_string();
            settings.atlas = attributes["atlas"].to_std_string();
            settings.eeg_model = attributes["eeg_model"].to_std_string().empty() ? settings.eeg_model : attributes["eeg_model"].to_std_string();
            auto node = std::make_shared<ForwardStream>(std::move(settings));
            if (auto applied = apply_attributes(*node, attributes); !applied) {
                return std::unexpected(applied.error());
            }
            // With the measurement file the solution is there before the graph is prepared, for its observers
            if (!attributes["meas"].to_std_string().empty()) {
                if (auto computed = node->compute(); !computed) {
                    return std::unexpected(computed.error());
                }
            }
            return std::shared_ptr<Node>(std::move(node));
        },
        ForwardStream::parameter_infos());
    registry.register_node(
        "source_estimate_stream", "MNE, dSPM or sLORETA source estimates with an operator that follows the covariance and forward solution (2.x rtclustmne).",
        [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            auto node = std::make_shared<SourceEstimateStream>(SourceEstimateStream::Settings{});
            if (auto applied = apply_attributes(*node, attributes); !applied) {
                return std::unexpected(applied.error());
            }
            if (const std::string path = attributes["forward"].to_std_string(); !path.empty()) {
                auto forward = Forward::read(path_from_utf8(path));
                if (!forward || forward->nsource <= 0) {
                    return engine_error(EngineErrorCode::InvalidParameter,
                                        std::format("cannot read the forward solution {}{}", path, forward ? std::string() : ": " + std::string(forward.error().what())));
                }
                node->set_forward(std::make_shared<const Forward>(std::move(*forward)));
            }
            if (const std::string path = attributes["covariance"].to_std_string(); !path.empty()) {
                auto cov = read_cov(path);
                if (!cov) {
                    return engine_error(EngineErrorCode::InvalidParameter, std::format("cannot read the covariance {}: {}", path, cov.error().what()));
                }
                node->set_covariance(*cov);
            }
            return std::shared_ptr<Node>(std::move(node));
        },
        SourceEstimateStream::parameter_infos());
}

void register_builtin_nodes(NodeRegistry& registry)
{
    registry.register_node("stream_source", "Reads a device or replay by URI (mne_acq).", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
        const std::string uri = attributes["uri"].to_std_string();
        if (uri.empty()) {
            return engine_error(EngineErrorCode::InvalidParameter, "stream_source needs a uri");
        }
        StreamSource::Settings settings;
        settings.gating = attributes["gating"].to_bool(false);
        settings.low_latency = attributes["low_latency"].to_bool(false);
        auto source = StreamSource::open(uri, settings);
        if (!source) {
            return std::unexpected(source.error());
        }
        return std::shared_ptr<Node>(std::move(*source));
    });
    registry.register_node("recording_source", "Reads a raw FIFF file block by block, offline.",
                           [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               const std::string path = attributes["path"].to_std_string();
                               if (path.empty()) {
                                   return engine_error(EngineErrorCode::InvalidParameter, "recording_source needs a path");
                               }
                               auto source = RecordingSource::open(path);
                               if (!source) {
                                   return std::unexpected(source.error());
                               }
                               return std::shared_ptr<Node>(std::move(*source));
                           });
    registry.register_node("filter_stream", "Causal IIR filter (Butterworth, Chebyshev I and II, elliptic, Bessel), state carried across blocks.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               FilterStream::Settings settings;
                               if (attributes.contains("type")) {
                                   auto type = filter_type(attributes["type"].to_std_string());
                                   if (!type) {
                                       return std::unexpected(type.error());
                                   }
                                   settings.type = *type;
                               }
                               settings.order = attributes["order"].to_int(settings.order);
                               settings.l_freq = attributes["l_freq"].to_double(settings.l_freq);
                               settings.h_freq = attributes["h_freq"].to_double(settings.h_freq);
                               if (attributes.contains("family")) {
                                   const std::string family = attributes["family"].to_std_string();
                                   bool known = false;
                                   for (const IirFamily f : {IirFamily::Butterworth, IirFamily::ChebyshevI, IirFamily::ChebyshevII, IirFamily::Elliptic, IirFamily::Bessel}) {
                                       if (iir_family_name(f) == family) {
                                           settings.family = f;
                                           known = true;
                                       }
                                   }
                                   if (!known) {
                                       return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown filter family '{}'", family));
                                   }
                               }
                               settings.rp = attributes["rp"].to_double(settings.rp);
                               settings.rs = attributes["rs"].to_double(settings.rs);
                               settings.picks = int_list(attributes["picks"]);
                               return std::make_shared<FilterStream>(std::move(settings)); }, FilterStream::parameter_infos());
    registry.register_node("filter_bandpass", "The batch operation filter_bandpass, streamed: a causal Butterworth filter.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               const bool lower = attributes["l_freq"].is_number();
                               const bool upper = attributes["h_freq"].is_number();
                               if (!lower && !upper) {
                                   return engine_error(EngineErrorCode::InvalidParameter, "filter_bandpass needs l_freq, h_freq or both");
                               }
                               FilterStream::Settings settings;
                               settings.type = lower && upper ? IIRFilter::BandPass : (lower ? IIRFilter::HighPass : IIRFilter::LowPass);
                               settings.order = attributes["order"].to_int(settings.order);
                               settings.l_freq = attributes["l_freq"].to_double(0.0);
                               settings.h_freq = attributes["h_freq"].to_double(0.0);
                               return std::make_shared<FilterStream>(std::move(settings)); }, FilterStream::parameter_infos());
    registry.register_node("evoked_stream", "Moving average of the newest epochs per event code.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               EvokedStream::Settings settings;
                               settings.pre_stim = attributes["pre_stim"].to_int(settings.pre_stim);
                               settings.post_stim = attributes["post_stim"].to_int(settings.post_stim);
                               settings.trigger_channel = attributes["trigger_channel"].to_int(settings.trigger_channel);
                               settings.trigger_threshold = attributes["trigger_threshold"].to_double(settings.trigger_threshold);
                               settings.averages = attributes["averages"].to_int(settings.averages);
                               settings.event_codes = int_list(attributes["event_codes"]);
                               const JSONValue& baseline = attributes["baseline"];
                               if (baseline.is_array() && baseline.to_array().size() == 2) {
                                   settings.baseline = std::pair(static_cast<float>(baseline[0].to_double()), static_cast<float>(baseline[1].to_double()));
                               }
                               const JSONObject reject = attributes["reject"].to_object(JSONObject());
                               for (const std::string& key : reject.keys()) {
                                   settings.reject[key] = reject[key].to_double();
                               }
                               // The live parameters reject_<type> (0: no limit), as a ParameterTree saves them
                               for (const char* key : {"grad", "mag", "eeg", "eog"}) {
                                   const JSONValue& limit = attributes[std::string("reject_") + key];
                                   if (limit.is_number()) {
                                       if (limit.to_double() > 0.0) {
                                           settings.reject[key] = limit.to_double();
                                       } else {
                                           settings.reject.erase(key);
                                       }
                                   }
                               }
                               return std::make_shared<EvokedStream>(std::move(settings)); }, EvokedStream::parameter_infos());
    registry.register_node("covariance_stream", "Running (optionally exponentially weighted) covariance.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               const double halfLife = attributes["half_life"].to_double(0.0);
                               auto node = std::make_shared<CovarianceStream>(halfLife > 0.0 ? halfLife : std::numeric_limits<double>::infinity());
                               if (attributes["publish_interval"].is_number()) {
                                   const double interval = attributes["publish_interval"].to_double();
                                   if (interval < 0.0) {
                                       return engine_error(EngineErrorCode::InvalidParameter, std::format("publish_interval {} is negative", interval));
                                   }
                                   auto staged = node->stage_parameter("publish_interval", interval);
                                   if (!staged) {
                                       return std::unexpected(staged.error());
                                   }
                               }
                               return std::shared_ptr<Node>(std::move(node)); }, CovarianceStream::parameter_infos());
    registry.register_node("inference_stream", "A model (e.g. ONNX) per block, tensors bound once, state carried across blocks.",
                           [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               const std::string path = attributes["model"].to_std_string();
                               if (path.empty()) {
                                   return engine_error(EngineErrorCode::InvalidParameter, "inference_stream needs a model");
                               }
                               auto model = InferenceBackendRegistry::instance().load(path);
                               if (!model) {
                                   return engine_error(EngineErrorCode::InvalidParameter, model.error().what());
                               }
                               InferenceStream::Settings settings;
                               if (attributes.contains("input")) {
                                   settings.input = attributes["input"].to_std_string();
                               }
                               if (attributes.contains("output")) {
                                   settings.output = attributes["output"].to_std_string();
                               }
                               const JSONValue& states = attributes["states"];
                               if (states.is_array()) {
                                   const JSONArray& links = states.to_array();
                                   for (std::size_t i = 0; i < links.size(); ++i) {
                                       if (!links[i].is_array() || links[i].to_array().size() != 2) {
                                           return engine_error(EngineErrorCode::InvalidParameter, "inference_stream states are [output, input] pairs");
                                       }
                                       settings.states.push_back({links[i][0].to_std_string(), links[i][1].to_std_string()});
                                   }
                               }
                               const JSONValue& threads = attributes["threads"];
                               if (threads.is_array()) {
                                   settings.placements.clear();
                                   for (const int count : int_list(threads)) {
                                       settings.placements.push_back({.threads = count, .spinning = false});
                                   }
                               }
                               return std::make_shared<InferenceStream>(std::shared_ptr<const InferenceModel>(std::move(*model)), std::move(settings));
                           });
    registry.register_node("signal_output", "Plays rows of its input on an output stream of a device opened by URI (audio, analog output).",
                           [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               auto person = person_output(attributes["person_output"].to_std_string());
                               if (!person) {
                                   return std::unexpected(person.error());
                               }
                               auto opened = open_output(attributes, "signal_output");
                               if (!opened) {
                                   return std::unexpected(opened.error());
                               }
                               SignalOutput::Settings settings;
                               settings.channels = int_list(attributes["channels"]);
                               settings.gain = attributes["gain"].to_double(1.0);
                               settings.person_output = *person;
                               settings.output = output_settings(attributes);
                               auto node = std::make_shared<SignalOutput>(opened->second, std::move(settings));
                               node->own_device(std::move(opened->first));
                               return std::shared_ptr<Node>(std::move(node));
                           });
    registry.register_node("trigger_output", "A pulse on a trigger output of a device opened by URI when a channel crosses a threshold.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               auto opened = open_output(attributes, "trigger_output");
                               if (!opened) {
                                   return std::unexpected(opened.error());
                               }
                               TriggerOutput::Settings settings;
                               settings.channel = attributes["channel"].to_int(-1);
                               settings.threshold = attributes["threshold"].to_double(0.5);
                               settings.pulse_samples = attributes["pulse_samples"].to_int(1);
                               settings.value = attributes["value"].to_double(1.0);
                               settings.event_code = attributes["event_code"].to_int(1);
                               settings.output = output_settings(attributes);
                               auto node = std::make_shared<TriggerOutput>(opened->second, settings);
                               node->own_device(std::move(opened->first));
                               return std::shared_ptr<Node>(std::move(node)); }, TriggerOutput::parameter_infos());
    registry.register_node("display_output", "Hands its input, decimated and picked, to a view on another thread through a lock-free ring.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               DisplayOutput::Settings settings;
                               settings.decimation = attributes["decimation"].to_int(1);
                               settings.picks = int_list(attributes["picks"]);
                               settings.seconds = attributes["seconds"].to_double(settings.seconds);
                               settings.name = attributes["name"].to_std_string();
                               return std::make_shared<DisplayOutput>(std::move(settings)); }, DisplayOutput::parameter_infos());
    registry.register_node("recording_output", "Records its input to a FIFF file (FIFFRecorder), with pause, split size and annotations.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               RecordingOutput::Settings settings;
                               settings.file = attributes["file"].to_std_string();
                               settings.split_size = attributes["split_size"].to_double(settings.split_size);
                               settings.recording = attributes["recording"].to_bool(false);
                               settings.ring_seconds = attributes["ring_seconds"].to_double(settings.ring_seconds);
                               return std::make_shared<RecordingOutput>(std::move(settings)); }, RecordingOutput::parameter_infos());
    registry.register_node("noise_psd_stream", "Welch noise spectrum of every channel.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
        const int fftLength = attributes["fft_length"].to_int(256);
        if (fftLength < 1) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("fft_length {} is below one", fftLength));
        }
        return std::make_shared<NoisePSDStream>(fftLength, 0.0, attributes["blocks"].to_int(10)); }, NoisePSDStream::parameter_infos());
    // Modalities (D38): MR reconstruction and the closed loop of an MR sequence
    registry.register_node("mri_reconstruction_stream", "MR images reconstructed line by line from live k-space, with a trajectory check.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               MRIReconstructionStream::Settings settings;
                               settings.publish_every_line = attributes["publish_every_line"].to_bool(settings.publish_every_line);
                               settings.trajectory_tolerance = attributes["trajectory_tolerance"].to_double(settings.trajectory_tolerance);
                               if (settings.trajectory_tolerance < 0.0) {
                                   return engine_error(EngineErrorCode::InvalidParameter, std::format("trajectory_tolerance {} is negative", settings.trajectory_tolerance));
                               }
                               return std::make_shared<MRIReconstructionStream>(settings); }, MRIReconstructionStream::parameter_infos());
    registry.register_node("sequence_feedback_output", "Closed loop of an MR sequence: EEG triggers to flip-angle requests, head poses to motion correction.", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               auto person = person_output(attributes["person_output"].to_std_string());
                               if (!person) {
                                   return std::unexpected(person.error());
                               }
                               auto opened = open_output(attributes, "sequence_feedback_output");
                               if (!opened) {
                                   return std::unexpected(opened.error());
                               }
                               SequenceFeedbackOutput::Settings settings;
                               settings.trigger_channel = attributes["trigger_channel"].to_int(settings.trigger_channel);
                               settings.threshold = attributes["threshold"].to_double(settings.threshold);
                               settings.flip_deg = attributes["flip_deg"].to_double(settings.flip_deg);
                               settings.hold = attributes["hold"].to_double(settings.hold);
                               settings.correct_motion = attributes["correct_motion"].to_bool(settings.correct_motion);
                               const std::vector<int> pose = int_list(attributes["pose_channels"]);
                               if (!pose.empty() && pose.size() != settings.pose_channels.size()) {
                                   return engine_error(EngineErrorCode::InvalidParameter, std::format("pose_channels has {} rows, not 6", pose.size()));
                               }
                               std::ranges::copy(pose, settings.pose_channels.begin());
                               settings.person_output = *person;
                               settings.output = output_settings(attributes);
                               auto node = std::make_shared<SequenceFeedbackOutput>(opened->second, settings);
                               node->own_device(std::move(opened->first));
                               return std::shared_ptr<Node>(std::move(node)); }, SequenceFeedbackOutput::parameter_infos());
    registry.register_node("volume_folder_source", "Real-time fMRI: the DICOM or NIfTI volumes a scanner exports into a folder, one volume per sample.",
                           [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                               VolumeFolderSource::Settings settings;
                               settings.folder = attributes["folder"].to_std_string();
                               if (settings.folder.empty()) {
                                   return engine_error(EngineErrorCode::InvalidParameter, "volume_folder_source needs a folder");
                               }
                               settings.repetition_time = attributes["repetition_time"].to_double(settings.repetition_time);
                               settings.slices_per_volume = static_cast<std::uint32_t>(std::max(0, attributes["slices_per_volume"].to_int(0)));
                               settings.volumes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, attributes["volumes"].to_integer(0)));
                               settings.poll = std::chrono::milliseconds(std::max(1, attributes["poll_ms"].to_int(50)));
                               settings.first_volume = std::chrono::milliseconds(std::max(0, attributes["first_volume_ms"].to_int(10000)));
                               auto source = VolumeFolderSource::open(std::move(settings));
                               if (!source) {
                                   return std::unexpected(source.error());
                               }
                               return std::shared_ptr<Node>(std::move(*source));
                           });
    // The nodes of MNE Scan (T4.2, D39); attributes that name files (forward, covariance, digitizer, ...) are paths,
    // "<data>_from" attributes name the node of the graph whose published result the node observes
    register_scan_nodes(registry);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

NodeRegistry::NodeRegistry() = default;

//=============================================================================================================

NodeRegistry& NodeRegistry::instance()
{
    static NodeRegistry registry = [] {
        NodeRegistry builtin;
        register_builtin_nodes(builtin);
        return builtin;
    }();
    return registry;
}

//=============================================================================================================

void NodeRegistry::register_node(std::string type, std::string description, Factory factory, std::vector<NodeParameterInfo> parameters)
{
    m_entries[std::move(type)] = {std::move(description), std::move(factory), std::move(parameters)};
}

//=============================================================================================================

std::vector<NodeParameterInfo> NodeRegistry::parameters(std::string_view type) const
{
    const auto it = m_entries.find(type);
    return it == m_entries.end() ? std::vector<NodeParameterInfo>{} : it->second.parameters;
}

//=============================================================================================================

bool NodeRegistry::has_node(std::string_view type) const
{
    return m_entries.contains(type);
}

//=============================================================================================================

StringList NodeRegistry::registered_nodes() const
{
    StringList types;
    for (const auto& [type, entry] : m_entries) {
        types.push_back(type);
    }
    return types;
}

//=============================================================================================================

std::string NodeRegistry::description(std::string_view type) const
{
    const auto it = m_entries.find(type);
    return it == m_entries.end() ? std::string() : it->second.description;
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> NodeRegistry::create(std::string_view type, const JSONObject& attributes) const
{
    const auto it = m_entries.find(type);
    if (it == m_entries.end()) {
        return engine_error(EngineErrorCode::UnknownType, std::format("no node type '{}' is registered", type));
    }
    auto node = it->second.factory(attributes);
    if (node && !*node) {
        return engine_error(EngineErrorCode::Failed, std::format("the factory of '{}' returned no node", type));
    }
    return node;
}

//=============================================================================================================

EngineExpected<NodeGraph> NodeRegistry::instantiate(const PipelineGraph& graph, const CompiledGraph* running) const
{
    NodeGraph nodes;
    for (const PipelineNode& pipelineNode : graph.nodes()) {
        std::shared_ptr<Node> node;
        if (running && running->node(pipelineNode.id) && running->type(pipelineNode.id) == pipelineNode.op_type &&
            running->attributes(pipelineNode.id) == pipelineNode.attributes) {
            node = running->node(pipelineNode.id);
        } else {
            auto created = create(pipelineNode.op_type, pipelineNode.attributes);
            if (!created) {
                return engine_error(created.error().code, std::format("node '{}': {}", pipelineNode.id, created.error().message));
            }
            node = std::move(*created);
        }
        nodes.add(pipelineNode.id, std::move(node), pipelineNode.attributes, pipelineNode.op_type);
    }
    if (auto bound = bind_observers(nodes); !bound) {
        return std::unexpected(bound.error());
    }
    for (const PipelineNode& pipelineNode : graph.nodes()) {
        const NodeSpec readerSpec = nodes.node(pipelineNode.id)->spec();
        for (const PipelinePort& port : pipelineNode.inputs) {
            if (port.source_node_id.empty()) {
                return engine_error(EngineErrorCode::InvalidGraph,
                                    std::format("input {}.{} is a graph input; a stream node reads from another node", pipelineNode.id, port.name));
            }
            const std::shared_ptr<Node> writer = nodes.node(port.source_node_id);
            if (!writer) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("input {}.{} reads from unknown node '{}'", pipelineNode.id, port.name, port.source_node_id));
            }
            const auto input = port_name(readerSpec.inputs, port.name);
            const auto output = port_name(writer->spec().outputs, port.source_port_name);
            if (!input || !output) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("connection {}.{} -> {}.{} names a port the nodes do not have", port.source_node_id, port.source_port_name, pipelineNode.id, port.name));
            }
            nodes.connect(port.source_node_id, *output, pipelineNode.id, *input);
        }
    }
    return nodes;
}

//=============================================================================================================

EngineExpected<void> NodeRegistry::bind_observers(const NodeGraph& graph)
{
    constexpr std::string_view kFrom = "_from";
    for (const std::string& id : graph.ids()) {
        const JSONObject& attributes = graph.attributes(id);
        for (const std::string& key : attributes.keys()) {
            if (key.size() <= kFrom.size() || !key.ends_with(kFrom) || !attributes[key].is_string()) {
                continue;
            }
            const std::string publisher = attributes[key].to_std_string();
            const std::shared_ptr<Node> published = graph.node(publisher);
            if (!published) {
                return engine_error(EngineErrorCode::InvalidGraph, std::format("{}.{} names unknown node '{}'", id, key, publisher));
            }
            const std::string data = key.substr(0, key.size() - kFrom.size());
            if (auto observed = graph.node(id)->observe(data, published); !observed) {
                return engine_error(observed.error().code, std::format("node '{}' observing {} of '{}': {}", id, data, publisher, observed.error().message));
            }
        }
    }
    return {};
}
