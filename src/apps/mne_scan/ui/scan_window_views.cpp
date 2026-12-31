//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanWindow: live streams, published results, views, layouts per modality, the workspace in the project,
 *           the review of a recording, inspection and offscreen screenshots.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_modality_views.h"
#include "scan_panels.h"
#include "scan_signal_views.h"
#include "scan_source_view.h"
#include "scan_window.h"
#include "scan_window_private.h"

#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Result kinds the window fetches in their binary form. */
bool binary_result(std::string_view kind)
{
    // The kinds of the summaries of observe.results (engine ResultKind names), fetched in their binary form
    return kind == "evoked" || kind == "covariance" || kind == "head_position" || kind == "image_frame" || kind == "connectivity" || kind == "source_estimate";
}

QuickControl quick(std::string id, QuickControl::Kind kind, std::string label, std::optional<Icon> icon = std::nullopt)
{
    QuickControl q;
    q.id = std::move(id);
    q.kind = kind;
    q.label = std::move(label);
    q.icon = icon;
    return q;
}

/** @return The count of channels of each sensor type, e.g. "MEG 306 · EEG 60". */
std::string channel_badge(const ScanStreamData& stream)
{
    int meg = 0;
    int eeg = 0;
    int fnirs = 0;
    int other = 0;
    for (const ScanChannel& channel : stream.channels()) {
        switch (channel.type) {
            case ScanChannelType::Grad:
            case ScanChannelType::Mag:
                ++meg;
                break;
            case ScanChannelType::EEG:
                ++eeg;
                break;
            case ScanChannelType::HbO:
            case ScanChannelType::HbR:
            case ScanChannelType::FNIRS:
                ++fnirs;
                break;
            default:
                ++other;
                break;
        }
    }
    std::string badge;
    const auto add = [&badge](const char* name, int count) {
        if (count > 0) {
            badge += (badge.empty() ? "" : " \xC2\xB7 ") + std::format("{} {}", name, count);
        }
    };
    add("MEG", meg);
    add("EEG", eeg);
    add("fNIRS", fnirs);
    if (badge.empty()) {
        add("ch", other);
    }
    return badge + std::format(" \xC2\xB7 {:.0f} Hz", stream.sfreq());
}

} // namespace

//=============================================================================================================
// Streams and results
//=============================================================================================================

ScanStreamData* ScanWindow::main_stream() const
{
    // The display ring of the sensor data: the first one without an image geometry
    for (const auto& [node, stream] : m_streams) {
        if (stream->geometry().kind == "none" && !stream->channels().empty()) {
            return stream.get();
        }
    }
    return m_streams.empty() ? nullptr : m_streams.begin()->second.get();
}

//=============================================================================================================

void ScanWindow::attach_streams()
{
    call("stream.list", {}, [this](const JSONValue& result) {
        for (const JSONValue& listed : result["streams"].to_array()) {
            const std::string node(listed["node"].to_string());
            const std::string segment(listed["segment"].to_string());
            if (segment.empty()) {
                continue;
            }
            call("stream.info", JSONObject{{"node", node}}, [this, node, segment](const JSONValue& info) {
                auto memory = SharedDisplayMemory::attach(segment);
                if (!memory) {
                    show_error("Cannot show " + node, command_error(memory.error()));
                    return;
                }
                auto ring = DisplayRing::attach(std::move(*memory));
                if (!ring) {
                    show_error("Cannot show " + node, command_error(ring.error()));
                    return;
                }
                auto& stream = m_streams[node];
                if (!stream) {
                    stream = std::make_unique<ScanStreamData>();
                }
                // fNIRS keeps two minutes for the block average, sensors twelve seconds
                const bool slow = info["sfreq"].to_double(0.0) < 50.0;
                stream->configure(node, info.to_object(), slow ? 150.0 : 12.0);
                stream->attach(std::move(*ring));
                // Triggers of this run logged before the stream was shown, e.g. when the window attached to a running
                // acquisition
                if (!stream->has_stimulus_channel()) {
                    for (const JSONObject& event : std::ranges::subrange(run_events(), m_events.cend())) {
                        if (event["kind"].to_string() == "trigger" && event["sample"].to_integer(-1) >= 0) {
                            stream->add_trigger(event["sample"].to_integer(), event["data"]["code"].to_int(0), event["data"]["duration_samples"].to_integer(0));
                        }
                    }
                }
                m_modality = detect_modality();
                if (!m_layoutApplied && (m_step == "record" || m_step == "check")) {
                    const std::string step = m_step;
                    m_step.clear();
                    go_to_step(step);
                }
                for (auto& [id, view] : m_views) {
                    view->changed();
                }
                update_chrome();
            });
        }
    });
}

//=============================================================================================================

void ScanWindow::refresh_live_views(std::int64_t now_ms)
{
    if (now_ms - m_lastRepaint < 50) {
        return;
    }
    m_lastRepaint = now_ms;
    for (auto& [id, view] : m_views) {
        const std::string& kind = m_tileKinds[id];
        if (auto* traces = dynamic_cast<ScanTraceView*>(view.get())) {
            traces->pull();
        } else if (kind == "haemoglobin" || (kind == "spectrum" && now_ms - m_lastQuality > 500)) {
            view->changed();
        } else if (kind == "doppler" || kind == "slices") {
            if (ScanStreamData* stream = main_image_stream()) {
                if (auto* image = dynamic_cast<ScanImageView*>(view.get()); image && stream->revision() != m_imageRevision[id]) {
                    m_imageRevision[id] = stream->revision();
                    image->set_frame(*stream);
                }
            }
        }
    }
    if (now_ms - m_lastQuality > 2000) {
        m_lastQuality = now_ms;
        for (auto& [id, view] : m_views) {
            if (auto* optodes = dynamic_cast<ScanOptodeView*>(view.get())) {
                const auto quality = optodes->update_quality();
                WorkbenchTile tile = *m_workspace.tile(id);
                const int poor = optodes->poor_channels();
                const bool measured = std::ranges::any_of(quality, [](const auto& q) { return q.second >= 0.0; });
                tile.status = !measured ? StatusSeverity::Neutral : (poor > 0 ? StatusSeverity::Warning : StatusSeverity::Positive);
                tile.status_text = !measured ? "Measuring" : (poor > 0 ? std::format("{} poor", poor) : "Good");
                m_workspace.update_tile(tile);
            } else if (m_tileKinds[id] == "block_average") {
                view->changed();
            }
        }
        update_strip();
        update_inspector_quality();
    }
}

//=============================================================================================================

ScanStreamData* ScanWindow::main_image_stream() const
{
    for (const auto& [node, stream] : m_streams) {
        if (stream->geometry().kind == "image" || stream->geometry().kind == "volume") {
            return stream.get();
        }
    }
    return nullptr;
}

//=============================================================================================================

void ScanWindow::refresh_alpha(std::int64_t now_ms)
{
    const auto tile = m_tileKinds.find("alpha");
    if (tile == m_tileKinds.end() || tile->second != "alpha") {
        return;
    }
    auto& alpha = static_cast<ScanAlphaView&>(*m_views.at(tile->first));
    if (m_linkState != ScanServiceLink::State::Connected || m_serviceState != "running") {
        m_lastAlpha = -1;
        alpha.clear(m_linkState != ScanServiceLink::State::Connected ? "lost" : (m_serviceState == "stopped" ? "stopped" : "waiting"));
        return;
    }
    // A failed request or a repeated version cannot leave an old reading visible.
    alpha.expire(now_ms);
    if (m_lastAlpha >= 0 && now_ms - m_lastAlpha < 125) {
        return;
    }
    m_lastAlpha = now_ms;
    call("observe.result", JSONObject{{"node", result_node("alpha")}, {"name", "alpha"}}, [this, now_ms](const JSONValue& result) {
            // A setup change can replace the tile while the request is in flight.
            if (m_lastAlpha == now_ms && m_now - now_ms < 1000 && m_serviceState == "running") {
                if (const auto view = m_views.find("alpha"); view != m_views.end() && view->second->kind() == "alpha") {
                    static_cast<ScanAlphaView&>(*view->second).set_result(result["summary"].to_object(), now_ms);
                }
            } }, true);
}

//=============================================================================================================

void ScanWindow::fetch_results(std::int64_t now_ms)
{
    if (m_setupName.empty() || (m_serviceState != "running" && m_serviceState != "stopped")) {
        return;
    }
    const bool images = now_ms - m_lastImages > 250 && !result_node("image").empty();
    if (now_ms - m_lastResults < 1000 && !images) {
        return;
    }
    if (images) {
        m_lastImages = now_ms;
    }
    if (now_ms - m_lastResults >= 1000) {
        m_lastResults = now_ms;
    }
    call(
        "observe.results", {},
        [this](const JSONValue& all) {
            for (const std::string& node : all.to_object().keys()) {
                const JSONObject& published = all[node].to_object();
                for (const std::string& name : published.keys()) {
                    const JSONObject& summary = published[name].to_object();
                    const std::string kind(summary["kind"].to_string());
                    const std::string key = std::format("{}/{}", node, name);
                    const std::int64_t version = summary["version"].to_integer(0);
                    const auto previous = m_results.find(key);
                    const bool skipsChanged = kind == "head_position" && previous != m_results.end() &&
                        previous->second->scalars["skipped_fits"].to_integer(0) != summary["skipped_fits"].to_integer(0);
                    if (!binary_result(kind) || version <= 0 || (m_resultVersions[key] == version && !skipsChanged) || m_pendingResults.contains(key)) {
                        continue;
                    }
                    m_pendingResults.insert(key);
                    call(
                        "observe.result", JSONObject{{"node", node}, {"name", name}, {"encoding", "cbor"}},
                        [this, key, version](const JSONValue& result) {
                            m_pendingResults.erase(key);
                            m_resultVersions[key] = version;
                            if (std::optional<ScanResultData> decoded = decode_scan_result(result.to_object())) {
                                if (decoded->kind == "head_position") {
                                    // The fit may have advanced between the summary and the payload.
                                    m_resultVersions[key] = decoded->scalars["version"].to_integer(version);
                                } else {
                                    decoded->scalars.insert("version", version);
                                }
                                apply_result(std::make_shared<ScanResultData>(std::move(*decoded)));
                            }
                        },
                        true);
                }
            }
        },
        true);
}

//=============================================================================================================

void ScanWindow::apply_result(const std::shared_ptr<ScanResultData>& result)
{
    m_results[result->node + "/" + result->name] = result;
    if (result->kind == "evoked") {
        // One tile per condition, as tabs of the first
        if (m_step == "record" && m_workspace.tile("evoked_0") != nullptr) {
            const std::string focused = m_workspace.layout().focused_tile();
            bool added = false;
            for (std::size_t i = 1; i < result->evoked.size(); ++i) {
                const std::string id = std::format("evoked_{}", i);
                if (m_workspace.tile(id) == nullptr) {
                    added = add_tile(TileSpec{id, "evoked", "evoked_0", DockSide::Center, static_cast<int>(i), 0}) || added;
                }
            }
            if (added) {
                // The first condition stays the front tab; the view the person works in keeps the focus and its tool
                m_workspace.focus_tile("evoked_0");
                if (!focused.empty() && m_workspace.tile(focused) != nullptr) {
                    m_workspace.focus_tile(focused);
                }
            }
        }
    }
    for (auto& [id, view] : m_views) {
        const std::string& kind = m_tileKinds[id];
        if (result->kind == "evoked") {
            if (auto* evoked = dynamic_cast<ScanEvokedView*>(view.get())) {
                const int condition = m_tileConditions[id];
                const int before = evoked->averages();
                evoked->set_result(result, condition);
                if (const WorkbenchTile* existing = m_workspace.tile(id)) {
                    WorkbenchTile tile = *existing;
                    const std::string name = condition_name(evoked->condition_name());
                    tile.title = name.empty() ? "Evoked" : "Evoked \xC2\xB7 " + name;
                    tile.badge = std::format("{} averages", evoked->averages());
                    tile.short_badge = std::format("{} avg", evoked->averages());
                    tile.status = evoked->averages() > before ? StatusSeverity::Positive : StatusSeverity::Neutral;
                    tile.status_text = evoked->averages() > 0 ? std::string() : "Waiting";
                    m_workspace.update_tile(tile);
                }
            } else if (auto* topo = dynamic_cast<ScanTopographyView*>(view.get())) {
                topo->set_result(result, m_tileConditions[id]);
            }
        } else if (result->kind == "covariance" && kind == "covariance") {
            static_cast<ScanCovarianceView*>(view.get())->set_result(result);
        } else if (result->kind == "estimate" && kind == "sources") {
            // The estimate of the averages when the node localizes them, else the live one
            auto* sources = static_cast<ScanSourceView*>(view.get());
            const bool averaged = result->name == "evoked_estimate";
            const auto evoked = m_results.find(result->node + "/evoked_estimate");
            if (!averaged && evoked != m_results.end()) {
                continue;
            }
            std::string method("dSPM");
            std::string condition;
            for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
                if (node["id"].to_string() == result->node) {
                    method = std::string(node["attributes"]["method"].to_string("dSPM"));
                    condition = averaged ? condition_name(std::to_string(node["attributes"]["event_code"].to_integer(1))) : std::string();
                }
            }
            sources->set_estimate(*result, method, condition);
            if (const WorkbenchTile* existing = m_workspace.tile(id)) {
                WorkbenchTile tile = *existing;
                tile.badge = averaged ? std::format("{} \xC2\xB7 {} averages", method, sources->averages()) : method + " \xC2\xB7 live";
                tile.short_badge = averaged ? std::format("{} avg", sources->averages()) : method;
                tile.status = StatusSeverity::Positive;
                tile.status_text = averaged ? "Averaged" : "Live";
                m_workspace.update_tile(tile);
            }
        } else if (result->kind == "network" && kind == "connectivity") {
            static_cast<ScanConnectivityView*>(view.get())->set_result(result);
        } else if (result->kind == "head_position" && kind == "head_position") {
            auto* hpi = static_cast<ScanHeadPositionView*>(view.get());
            const ScanStreamData* stream = main_stream();
            hpi->add_fit(*result, stream && stream->frames() > 0 ? stream->time_of(stream->frames() - 1) : static_cast<double>(m_now) / 1000.0);
            if (const WorkbenchTile* existing = m_workspace.tile(id)) {
                WorkbenchTile tile = *existing;
                const auto skipped = result->scalars["skipped_fits"].to_integer(0);
                tile.badge = skipped > 0 ? std::format("{} skipped", skipped) : "cHPI";
                tile.status = hpi->above_limit() ? StatusSeverity::AlarmMedium : StatusSeverity::Positive;
                tile.status_text = hpi->above_limit() ? "Above limit" : "Within limit";
                m_workspace.update_tile(tile);
            }
            update_health();
        } else if (result->kind == "image" && (kind == "kspace" || kind == "image")) {
            auto* image = static_cast<ScanImageView*>(view.get());
            image->set_image(*result);
            const std::int64_t frame = result->scalars["frame"].to_integer(0);
            const std::int64_t lines = result->scalars["lines"].to_integer(0);
            image->set_captions(kind == "kspace" ? std::vector<std::string>{"k-space", std::format("line {} / {}", lines, result->matrix.rows()), "Cartesian \xC2\xB7 FLASH", ""}
                                                 : std::vector<std::string>{"magnitude", std::format("frame {}", frame), std::format("{} \xC3\x97 {}", result->matrix.cols(), result->matrix.rows()), ""});
        }
    }
    if (result->kind == "evoked" || result->kind == "head_position") {
        update_inspector_quality();
    }
}

//=============================================================================================================

std::string ScanWindow::result_node(std::string_view kind) const
{
    static const std::map<std::string, std::string, std::less<>> kTypes = {{"alpha", "alpha_feedback"}, {"evoked", "evoked_stream"}, {"covariance", "covariance_stream"}, {"head_position", "head_position_stream"}, {"image", "mri_reconstruction_stream"}, {"network", "connectivity_stream"}, {"estimate", "source_estimate_stream"}};
    const auto type = kTypes.find(kind);
    if (type == kTypes.end()) {
        return {};
    }
    for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
        if (node["op_type"].to_string() == type->second) {
            return std::string(node["id"].to_string());
        }
    }
    return {};
}

//=============================================================================================================

void ScanWindow::fetch_source_space()
{
    const std::string node = result_node("estimate");
    if (node.empty() || m_sourceSpace || m_sourceSpaceRequested || m_linkState != ScanServiceLink::State::Connected) {
        return;
    }
    m_sourceSpaceRequested = true;
    call("stream.source_space", JSONObject{{"node", node}}, [this](const JSONValue& answer) {
        std::optional<ScanSourceSpace> space = decode_scan_source_space(answer.to_object());
        if (!space) {
            return;
        }
        m_sourceSpace = std::make_shared<const ScanSourceSpace>(std::move(*space));
        for (auto& [id, view] : m_views) {
            if (auto* sources = dynamic_cast<ScanSourceView*>(view.get())) {
                sources->set_source_space(m_sourceSpace, m_options.sample_data / "subjects");
            }
        }
        for (const auto& [key, result] : m_results) {
            if (result->kind == "estimate") {
                apply_result(result);
            }
        }
    });
}

//=============================================================================================================

std::string ScanWindow::detect_modality() const
{
    if (!result_node("image").empty()) {
        return "mri";
    }
    for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
        if (node["op_type"].to_string() == "volume_folder_source") {
            return "rtfmri";
        }
    }
    for (const JSONValue& source : m_setup["sources"].to_array()) {
        if (source["type"].to_string() == "volume_folder_source") {
            return "rtfmri";
        }
    }
    if (const ScanStreamData* image = main_image_stream()) {
        return image->geometry().kind == "volume" ? "rtfmri" : "fus";
    }
    if (const ScanStreamData* stream = main_stream()) {
        if (stream->first_of(ScanChannelType::HbO) >= 0 || stream->first_of(ScanChannelType::FNIRS) >= 0) {
            return "fnirs";
        }
    }
    const bool evoked = !result_node("evoked").empty();
    if (!result_node("head_position").empty() && !evoked) {
        return "hpi";
    }
    if (const ScanStreamData* stream = main_stream()) {
        if (stream->first_of(ScanChannelType::Grad) >= 0 || stream->first_of(ScanChannelType::Mag) >= 0) {
            return "meg";
        }
    }
    return "eeg";
}

//=============================================================================================================
// Views and layouts
//=============================================================================================================

ScanView* ScanWindow::view(const std::string& tile) const
{
    const auto it = m_views.find(tile);
    return it == m_views.end() ? nullptr : it->second.get();
}

//=============================================================================================================

void ScanWindow::clear_tiles()
{
    std::vector<std::string> ids;
    ids.reserve(m_tileKinds.size());
    for (const auto& [id, kind] : m_tileKinds) {
        ids.push_back(id);
    }
    for (const std::string& id : {std::string("device"), std::string("preset"), std::string("review"), std::string("impedance"), std::string("digitize_head"),
                                  std::string("digitize_next"), std::string("digitize_points")}) {
        if (m_workspace.tile(id) != nullptr && std::ranges::find(ids, id) == ids.end()) {
            ids.push_back(id);
        }
    }
    for (const std::string& id : ids) {
        m_workspace.remove_tile(id);
    }
    m_views.clear();
    m_lastAlpha = -1;
    m_tileKinds.clear();
    m_tileConditions.clear();
    m_imageRevision.clear();
}

//=============================================================================================================

void ScanWindow::apply_layout(const std::string& modality)
{
    clear_tiles();
    m_modality = modality;
    std::vector<TileSpec> specs;
    const bool hpi = !result_node("head_position").empty();
    const bool covariance = !result_node("covariance").empty();
    const bool evoked = !result_node("evoked").empty();
    const bool estimate = !result_node("estimate").empty();
    if (modality == "mri") {
        // Two by two: k-space and image above, EEG in the scanner and the closed loop below
        specs = {TileSpec{"kspace", "kspace", {}, DockSide::Center, 0, 0}};
        if (main_stream() != nullptr) {
            specs.push_back(TileSpec{"raw", "traces", "kspace", DockSide::Bottom, 0, 0});
            specs.push_back(TileSpec{"image", "image", "kspace", DockSide::Right, 0, 0});
            specs.push_back(TileSpec{"loop", "closed_loop", "raw", DockSide::Right, 0, 0});
        } else {
            specs.push_back(TileSpec{"loop", "closed_loop", "kspace", DockSide::Bottom, 0, 0});
            specs.push_back(TileSpec{"image", "image", "kspace", DockSide::Right, 0, 0});
        }
    } else if (modality == "rtfmri") {
        specs = {TileSpec{"axial", "slices", {}, DockSide::Center, 0, 0}, TileSpec{"sagittal", "slices", "axial", DockSide::Right, 0, 1},
                 TileSpec{"coronal", "slices", "sagittal", DockSide::Bottom, 0, 2}};
    } else if (modality == "fnirs") {
        specs = {TileSpec{"optodes", "optodes", {}, DockSide::Center, 0, 0}, TileSpec{"hb", "haemoglobin", "optodes", DockSide::Right, 0, 0},
                 TileSpec{"block", "block_average", "optodes", DockSide::Bottom, 0, 0}};
    } else if (modality == "fus") {
        specs = {TileSpec{"doppler", "doppler", {}, DockSide::Center, 0, 0}};
        if (main_stream() != nullptr && main_stream() != main_image_stream()) {
            specs.push_back(TileSpec{"raw", "traces", "doppler", DockSide::Right, 0, 0});
        }
    } else if (modality == "hpi") {
        specs = {TileSpec{"raw", "traces", {}, DockSide::Center, 0, 0}, TileSpec{"hpi", "head_position", "raw", DockSide::Right, 0, 0},
                 TileSpec{"spectrum", "spectrum", "hpi", DockSide::Bottom, 0, 0}};
    } else {
        specs = {TileSpec{"raw", "traces", {}, DockSide::Center, 0, 0}};
        if (evoked) {
            specs.push_back(TileSpec{"evoked_0", "evoked", "raw", DockSide::Right, 0, 0});
            if (modality == "meg") {
                specs.push_back(TileSpec{"topo", "topography", "evoked_0", DockSide::Bottom, 0, 0});
                if (estimate) {
                    // The source estimate on the cortex next to the field map
                    specs.push_back(TileSpec{"sources", "sources", "topo", DockSide::Right, 0, 0});
                } else if (hpi) {
                    specs.push_back(TileSpec{"hpi", "head_position", "topo", DockSide::Right, 0, 0});
                } else if (covariance) {
                    specs.push_back(TileSpec{"covariance", "covariance", "topo", DockSide::Right, 0, 0});
                }
            } else {
                specs.push_back(TileSpec{"spectrum", "spectrum", "evoked_0", DockSide::Bottom, 0, 0});
                if (estimate) {
                    specs.push_back(TileSpec{"sources", "sources", "spectrum", DockSide::Right, 0, 0});
                }
            }
        } else {
            specs.push_back(TileSpec{"spectrum", "spectrum", "raw", DockSide::Right, 0, 0});
            if (hpi) {
                specs.push_back(TileSpec{"hpi", "head_position", "spectrum", DockSide::Bottom, 0, 0});
            } else if (covariance) {
                specs.push_back(TileSpec{"covariance", "covariance", "spectrum", DockSide::Bottom, 0, 0});
            }
        }
    }
    if (!result_node("alpha").empty()) {
        if (main_stream() == nullptr && main_image_stream() == nullptr && result_node("image").empty()) {
            specs = {TileSpec{"alpha", "alpha", {}, DockSide::Center, 0, 0}};
        } else {
            specs.push_back(TileSpec{"alpha", "alpha", "raw", DockSide::Bottom, 0, 0});
        }
    }
    for (const TileSpec& spec : specs) {
        add_tile(spec);
    }
    // Results that arrived before the tiles
    for (const auto& [key, result] : m_results) {
        apply_result(result);
    }
    m_layoutApplied = true;
    m_layoutChangedAt = m_now;
    enter_layout();
}

//=============================================================================================================

void ScanWindow::add_view(const std::string& kind, const std::string& target, DockSide side)
{
    std::string id = kind == "traces" ? "raw" : (kind == "butterfly" || kind == "layout" ? "evoked" : kind);
    for (int n = 2; m_workspace.tile(id) != nullptr; ++n) {
        id = std::format("{}_{}", kind, n);
    }
    std::string anchor = target;
    if (anchor.empty() && !m_tileKinds.empty()) {
        anchor = m_workspace.layout().to_json().empty() ? std::string() : m_tileKinds.rbegin()->first;
    }
    TileSpec spec{id, kind == "butterfly" || kind == "layout" ? "evoked" : kind, anchor, anchor.empty() ? DockSide::Center : side, 0, kind == "layout" ? 1 : 0};
    if (add_tile(spec)) {
        enter_layout();
        m_workspace.focus_tile(id);
        for (const auto& [key, result] : m_results) {
            apply_result(result);
        }
        m_layoutApplied = true;
        m_layoutChangedAt = m_now;
    }
}

//=============================================================================================================

bool ScanWindow::add_tile(const TileSpec& spec)
{
    ScanStreamData* stream = main_stream();
    ScanStreamData* image = main_image_stream();
    static const ScanStreamData kEmpty;
    const ScanStreamData& sensors = stream != nullptr ? *stream : kEmpty;
    std::unique_ptr<ScanView> view;
    WorkbenchTile tile;
    tile.id = spec.id;
    tile.view_kind = spec.view_kind;
    const bool running = m_serviceState == "running";
    if (spec.kind == "traces") {
        auto traces = std::make_unique<ScanTraceView>(m_theme, sensors);
        traces->set_window(m_traceWindow);
        traces->set_gain(m_traceGain);
        tile.title = m_modality == "mri" ? "EEG in the scanner" : (m_modality == "fnirs" ? "fNIRS raw" : "Raw data");
        tile.short_title = m_modality == "mri" ? "EEG" : (m_modality == "fnirs" ? "fNIRS" : "Raw");
        tile.icon = Icon::Wave;
        tile.badge = stream != nullptr ? channel_badge(*stream) : std::string();
        tile.view_kinds = {"Traces", "Spectrum"};
        tile.status = running ? StatusSeverity::Positive : StatusSeverity::Neutral;
        tile.status_text = running ? "Live" : "Stopped";
        QuickControl scale = quick("scale", QuickControl::Kind::Stepper, "Scale");
        scale.value = traces->scale_text();
        QuickControl window = quick("window", QuickControl::Kind::Stepper, "Window");
        window.value = std::format("{:.0f} s", traces->window());
        tile.quick_controls = {scale, window};
        // The tools of the palette that read live traces: Probe while they run, the others on frozen ones
        tile.tools = &traces->traces();
        for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
            if (node["op_type"].to_string() == "filter_stream") {
                const JSONObject& a = node["attributes"].to_object();
                const std::string type(a["type"].to_string("lowpass"));
                const std::string label = type == "lowpass" ? std::format("\xE2\x89\xA4 {:g} Hz", a["h_freq"].to_double(40.0))
                                                            : (type == "highpass" ? std::format("\xE2\x89\xA5 {:g} Hz", a["l_freq"].to_double(1.0))
                                                                                  : std::format("{:g}\xE2\x80\x93{:g} Hz", a["l_freq"].to_double(1.0), a["h_freq"].to_double(40.0)));
                QuickControl filter = quick("filter." + std::string(node["id"].to_string()), QuickControl::Kind::Action, label, Icon::Filter);
                filter.tooltip = "Filter settings";
                tile.quick_controls.push_back(filter);
                break;
            }
        }
        tile.closable = m_tileKinds.contains("raw") || spec.id != "raw";
        view = std::move(traces);
    } else if (spec.kind == "spectrum") {
        auto spectrum = std::make_unique<ScanSpectrumView>(m_theme, sensors);
        spectrum->set_line_frequency(std::stod(m_settingsForm->get<std::string>("line", "50")));
        tile.title = "Spectrum";
        tile.short_title = "PSD";
        tile.icon = Icon::Wave;
        tile.badge = "Welch \xC2\xB7 last seconds";
        view = std::move(spectrum);
    } else if (spec.kind == "evoked") {
        auto evoked = std::make_unique<ScanEvokedView>(m_theme, sensors);
        evoked->set_mode(spec.view_kind == 1 ? ScanEvokedView::Mode::Layout : ScanEvokedView::Mode::Butterfly);
        tile.title = "Evoked";
        tile.icon = Icon::Activity;
        tile.badge = "0 averages";
        tile.short_badge = "0 avg";
        tile.view_kinds = {"Butterfly", "Layout"};
        QuickControl sensorsControl = quick("sensors", QuickControl::Kind::Choice, "Sensors");
        sensorsControl.options = {"Grad", "Mag", "EEG"};
        tile.quick_controls = {sensorsControl};
        view = std::move(evoked);
    } else if (spec.kind == "topography") {
        view = std::make_unique<ScanTopographyView>(m_theme, sensors);
        tile.title = "Topography";
        tile.short_title = "Topo";
        tile.icon = Icon::Topomap;
        tile.badge = "peak \xC2\xB7 field map";
        QuickControl sensorsControl = quick("sensors", QuickControl::Kind::Choice, "Sensors");
        sensorsControl.options = {"Mag", "Grad", "EEG"};
        tile.quick_controls = {sensorsControl};
    } else if (spec.kind == "covariance") {
        view = std::make_unique<ScanCovarianceView>(m_theme);
        tile.title = "Covariance";
        tile.short_title = "Cov";
        tile.icon = Icon::Grid;
        tile.badge = "running";
    } else if (spec.kind == "head_position") {
        view = std::make_unique<ScanHeadPositionView>(m_theme);
        tile.title = "Head position";
        tile.short_title = "HPI";
        tile.icon = Icon::Head;
        tile.badge = "cHPI";
    } else if (spec.kind == "kspace" || spec.kind == "image") {
        auto mri = std::make_unique<ScanImageView>(m_theme, spec.kind == "kspace" ? ScanImageView::Mode::KSpace : ScanImageView::Mode::Frame);
        if (spec.kind == "kspace") {
            tile.title = "k-space";
            tile.icon = Icon::Cube;
            tile.status = running ? StatusSeverity::Info : StatusSeverity::Neutral;
            tile.status_text = running ? "Acquiring" : std::string();
            QuickControl scale = quick("scale", QuickControl::Kind::Choice, "Scale");
            scale.options = {"Log", "Linear"};
            tile.quick_controls = {scale};
        } else {
            tile.title = "Reconstructed frame";
            tile.short_title = "Frame";
            tile.icon = Icon::Image;
        }
        tile.badge = result_node("image");
        view = std::move(mri);
    } else if (spec.kind == "doppler" || spec.kind == "slices") {
        auto frames = std::make_unique<ScanImageView>(m_theme, spec.kind == "doppler" ? ScanImageView::Mode::Doppler : ScanImageView::Mode::Slices);
        if (spec.kind == "slices") {
            frames->set_plane(spec.view_kind == 1 ? ScanImageView::Plane::Sagittal : (spec.view_kind == 2 ? ScanImageView::Plane::Coronal : ScanImageView::Plane::Axial));
            tile.view_kinds = {"Axial", "Sagittal", "Coronal"};
            tile.title = tile.view_kinds.at(static_cast<std::size_t>(std::clamp(spec.view_kind, 0, 2)));
            frames->set_captions({"rt-fMRI \xC2\xB7 BOLD", "activation z > 4", "", ""});
        } else {
            tile.title = "Power Doppler";
            tile.short_title = "Doppler";
            frames->set_captions({"power Doppler", "", "", ""});
        }
        tile.icon = spec.kind == "doppler" ? Icon::Ultrasound : Icon::Image;
        if (image != nullptr) {
            const ScanStreamGeometry& g = image->geometry();
            tile.badge = std::format("{} \xC3\x97 {}{} \xC2\xB7 {:.1f} Hz", g.shape[0], g.shape[1], g.shape[2] > 1 ? std::format(" \xC3\x97 {}", g.shape[2]) : std::string(), image->sfreq());
            frames->set_frame(*image);
        }
        view = std::move(frames);
    } else if (spec.kind == "optodes") {
        view = std::make_unique<ScanOptodeView>(m_theme, sensors);
        tile.title = "Optodes";
        tile.icon = Icon::Target;
        tile.badge = stream != nullptr ? channel_badge(*stream) : std::string();
    } else if (spec.kind == "haemoglobin") {
        view = std::make_unique<ScanHaemoglobinView>(m_theme, sensors);
        tile.title = "Haemoglobin";
        tile.short_title = "Hb";
        tile.icon = Icon::Droplet;
        tile.badge = "HbO \xC2\xB7 HbR";
        tile.short_badge = "HbO/HbR";
        tile.status = running ? StatusSeverity::Positive : StatusSeverity::Neutral;
        tile.status_text = running ? "Live" : std::string();
    } else if (spec.kind == "block_average") {
        auto block = std::make_unique<ScanBlockAverageView>(m_theme, sensors);
        block->set_block(task_block_seconds());
        view = std::move(block);
        tile.title = "Block average";
        tile.short_title = "Blocks";
        tile.icon = Icon::Activity;
        tile.badge = "task blocks";
    } else if (spec.kind == "alpha" && spec.id == "alpha" && !result_node("alpha").empty()) {
        view = std::make_unique<ScanAlphaView>(m_theme);
        tile.title = "Alpha feedback";
        tile.short_title = "Alpha";
        tile.icon = Icon::Activity;
        tile.badge = "Operator preview";
        tile.closable = false;
    } else if (spec.kind == "closed_loop") {
        auto loop = std::make_unique<ScanClosedLoopView>(m_theme);
        loop->set_loop(closed_loop_stages(), "Sequence feedback \xC2\xB7 flip angle and motion correction", 100.0);
        view = std::move(loop);
        tile.title = "Closed loop";
        tile.short_title = "Loop";
        tile.icon = Icon::Zap;
        tile.badge = "sequence feedback";
    } else if (spec.kind == "sources") {
        auto sources = std::make_unique<ScanSourceView>(m_theme);
        sources->set_side(spec.view_kind == 1 ? ScanSourceView::Side::Right : (spec.view_kind == 2 ? ScanSourceView::Side::Top : (spec.view_kind == 3 ? ScanSourceView::Side::Free : ScanSourceView::Side::Left)));
        if (m_sourceSpace) {
            sources->set_source_space(m_sourceSpace, m_options.sample_data / "subjects");
        }
        view = std::move(sources);
        tile.title = "Source estimate";
        tile.short_title = "Sources";
        tile.icon = Icon::Brain;
        tile.badge = result_node("estimate").empty() ? std::string("no estimate in the setup") : std::string("waiting");
        tile.view_kinds = {"Left", "Right", "Top", "Free"};
        fetch_source_space();
    } else if (spec.kind == "connectivity") {
        view = std::make_unique<ScanConnectivityView>(m_theme);
        tile.title = "Connectivity";
        tile.short_title = "Network";
        tile.icon = Icon::Pipeline;
        tile.badge = result_node("network");
    } else {
        return false;
    }
    view->set_text_metrics(m_metrics.get());
    tile.client = view.get();
    const std::string target = spec.target.empty() || m_workspace.tile(spec.target) == nullptr ? std::string() : spec.target;
    if (!m_workspace.add_tile(tile, target, target.empty() && !m_tileKinds.empty() ? DockSide::Right : spec.side)) {
        return false;
    }
    m_views[spec.id] = std::move(view);
    m_tileKinds[spec.id] = spec.kind;
    m_tileConditions[spec.id] = spec.condition;
    return true;
}

//=============================================================================================================

void ScanWindow::on_view_kind(const std::string& tile, int kind)
{
    if (tile == "impedance" && m_impedanceView) {
        m_impedanceView->set_list(kind == 1);
        return;
    }
    const auto it = m_tileKinds.find(tile);
    if (it == m_tileKinds.end()) {
        return;
    }
    if (auto* evoked = dynamic_cast<ScanEvokedView*>(view(tile))) {
        evoked->set_mode(kind == 1 ? ScanEvokedView::Mode::Layout : ScanEvokedView::Mode::Butterfly);
    } else if (auto* sources = dynamic_cast<ScanSourceView*>(view(tile))) {
        static constexpr std::array<ScanSourceView::Side, 4> kSides = {ScanSourceView::Side::Left, ScanSourceView::Side::Right, ScanSourceView::Side::Top, ScanSourceView::Side::Free};
        sources->set_side(kSides.at(static_cast<std::size_t>(std::clamp(kind, 0, 3))));
        WorkbenchTile updated = *m_workspace.tile(tile);
        updated.view_kind = kind;
        m_workspace.update_tile(updated);
    } else if (auto* image = dynamic_cast<ScanImageView*>(view(tile)); image && it->second == "slices") {
        image->set_plane(kind == 1 ? ScanImageView::Plane::Sagittal : (kind == 2 ? ScanImageView::Plane::Coronal : ScanImageView::Plane::Axial));
        // The tile is named after its plane, also where the header has no room for the switcher
        WorkbenchTile updated = *m_workspace.tile(tile);
        updated.view_kind = std::clamp(kind, 0, 2);
        updated.title = updated.view_kinds.at(static_cast<std::size_t>(updated.view_kind));
        m_workspace.update_tile(updated);
    } else if (it->second == "traces" || it->second == "spectrum") {
        // The raw tile switches between its traces and their spectrum: a new view in the same place
        ScanStreamData* stream = main_stream();
        if (stream == nullptr) {
            return;
        }
        std::unique_ptr<ScanView> replacement;
        if (kind == 1) {
            replacement = std::make_unique<ScanSpectrumView>(m_theme, *stream);
        } else {
            auto traces = std::make_unique<ScanTraceView>(m_theme, *stream);
            traces->set_window(m_traceWindow);
            traces->set_gain(m_traceGain);
            replacement = std::move(traces);
        }
        replacement->set_text_metrics(m_metrics.get());
        WorkbenchTile updated = *m_workspace.tile(tile);
        updated.client = replacement.get();
        auto* traceView = dynamic_cast<ScanTraceView*>(replacement.get());
        updated.tools = traceView != nullptr ? &traceView->traces() : nullptr;
        updated.view_kind = kind;
        if (kind == 1) {
            updated.quick_controls.clear();
        }
        m_workspace.update_tile(updated);
        m_views[tile] = std::move(replacement);
        m_tileKinds[tile] = kind == 1 ? "spectrum" : "traces";
        if (kind == 0) {
            // The quick controls of the traces come back with them
            WorkbenchTile restored = *m_workspace.tile(tile);
            auto* traces = static_cast<ScanTraceView*>(m_views[tile].get());
            QuickControl scale = quick("scale", QuickControl::Kind::Stepper, "Scale");
            scale.value = traces->scale_text();
            QuickControl window = quick("window", QuickControl::Kind::Stepper, "Window");
            window.value = std::format("{:.0f} s", traces->window());
            restored.quick_controls = {scale, window};
            m_workspace.update_tile(restored);
        }
    }
    m_layoutChangedAt = m_now;
}

//=============================================================================================================

void ScanWindow::on_quick_control(const std::string& tile, const std::string& control, QuickControlAction action, int value)
{
    if (tile == "device" && control == "impedances") {
        measure_impedances();
        return;
    }
    ScanView* v = view(tile);
    if (auto* traces = dynamic_cast<ScanTraceView*>(v)) {
        if (control == "scale") {
            m_traceGain = traces->gain() * (action == QuickControlAction::Increment ? 0.5 : 2.0);
            traces->set_gain(m_traceGain);
        } else if (control == "window") {
            static constexpr std::array<double, 6> kWindows = {2.0, 5.0, 10.0, 20.0, 30.0, 60.0};
            auto it = std::ranges::lower_bound(kWindows, traces->window());
            if (action == QuickControlAction::Increment && it != kWindows.end() && std::next(it) != kWindows.end()) {
                ++it;
            } else if (action == QuickControlAction::Decrement && it != kWindows.begin()) {
                --it;
            }
            m_traceWindow = it == kWindows.end() ? kWindows.back() : *it;
            traces->set_window(m_traceWindow);
        } else if (control.starts_with("filter.")) {
            m_shell.set_inspector("Session", {}, true);
            update_inspector();
            return;
        }
        WorkbenchTile updated = *m_workspace.tile(tile);
        for (QuickControl& q : updated.quick_controls) {
            if (q.id == "scale") {
                q.value = traces->scale_text();
            } else if (q.id == "window") {
                q.value = std::format("{:.0f} s", traces->window());
            }
        }
        m_workspace.update_tile(updated);
    } else if (auto* evoked = dynamic_cast<ScanEvokedView*>(v); evoked && control == "sensors") {
        static constexpr std::array<ScanChannelType, 3> kTypes = {ScanChannelType::Grad, ScanChannelType::Mag, ScanChannelType::EEG};
        evoked->set_sensor_type(kTypes.at(static_cast<std::size_t>(std::clamp(value, 0, 2))));
        WorkbenchTile updated = *m_workspace.tile(tile);
        for (QuickControl& q : updated.quick_controls) {
            if (q.id == "sensors") {
                q.selected = value;
            }
        }
        m_workspace.update_tile(updated);
    } else if (auto* topo = dynamic_cast<ScanTopographyView*>(v); topo && control == "sensors") {
        static constexpr std::array<ScanChannelType, 3> kTypes = {ScanChannelType::Mag, ScanChannelType::Grad, ScanChannelType::EEG};
        topo->set_sensor_type(kTypes.at(static_cast<std::size_t>(std::clamp(value, 0, 2))));
        WorkbenchTile updated = *m_workspace.tile(tile);
        for (QuickControl& q : updated.quick_controls) {
            if (q.id == "sensors") {
                q.selected = value;
            }
        }
        m_workspace.update_tile(updated);
    } else if (auto* image = dynamic_cast<ScanImageView*>(v); image && control == "scale") {
        image->set_logarithmic(value == 0);
        WorkbenchTile updated = *m_workspace.tile(tile);
        for (QuickControl& q : updated.quick_controls) {
            if (q.id == "scale") {
                q.selected = value;
            }
        }
        m_workspace.update_tile(updated);
    }
}

//=============================================================================================================

double ScanWindow::task_block_seconds() const
{
    for (const JSONValue& source : m_setup["sources"].to_array()) {
        const std::string uri(source["attributes"]["uri"].to_string());
        if (const std::size_t at = uri.find("task_block="); at != std::string::npos) {
            return std::strtod(uri.c_str() + at + 11, nullptr);
        }
    }
    return 15.0;
}

//=============================================================================================================

std::vector<ScanClosedLoopView::Stage> ScanWindow::closed_loop_stages() const
{
    std::vector<ScanClosedLoopView::Stage> stages;
    const JSONObject nodes = m_latency["nodes"].to_object(JSONObject());
    const auto latency_of = [&](const std::string& node) {
        return nodes.contains(node) ? nodes[node]["mean_us"].to_double(0.0) / 1000.0 : -1.0;
    };
    for (const JSONValue& source : m_setup["sources"].to_array()) {
        const std::string uri(source["attributes"]["uri"].to_string());
        if (uri.starts_with("blochsim://")) {
            stages.push_back(ScanClosedLoopView::Stage{Icon::Magnet, "Scanner", "blochsim:// \xC2\xB7 FLASH", -1.0, m_serviceState == "running" ? StatusSeverity::Positive : StatusSeverity::Neutral});
        }
    }
    for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
        const std::string type(node["op_type"].to_string());
        const std::string id(node["id"].to_string());
        if (type == "mri_reconstruction_stream") {
            stages.push_back(ScanClosedLoopView::Stage{Icon::Cube, "Reconstruction", id, latency_of(id), StatusSeverity::Positive});
        } else if (type == "sequence_feedback_output") {
            stages.push_back(ScanClosedLoopView::Stage{Icon::Zap, "Feedback", id, latency_of(id), StatusSeverity::Positive});
        } else if (type == "filter_stream" || type == "evoked_stream") {
            stages.push_back(ScanClosedLoopView::Stage{Icon::Activity, type == "filter_stream" ? "EEG filter" : "EEG trigger", id, latency_of(id), StatusSeverity::Positive});
        }
    }
    if (stages.size() > 4) {
        stages.resize(4);
    }
    return stages;
}

//=============================================================================================================
// Workspace in the project (D42)
//=============================================================================================================

void ScanWindow::save_workspace()
{
    if (m_setupName.empty() || m_linkState != ScanServiceLink::State::Connected || m_step != "record" || !m_layoutApplied) {
        return;
    }
    JSONArray tiles;
    for (const auto& [id, kind] : m_tileKinds) {
        const WorkbenchTile* tile = m_workspace.tile(id);
        tiles.append(JSONObject{{"id", id}, {"kind", kind}, {"condition", m_tileConditions[id]}, {"view_kind", tile ? tile->view_kind : 0}});
    }
    JSONObject workspace{{"version", 1},
                         {"modality", m_modality},
                         {"theme", std::string(m_theme.is_dark ? "dark" : "light")},
                         {"tiles", tiles},
                         {"layout", JSONDocument::from_json(m_workspace.layout().to_json()).object()},
                         {"trace_window", m_traceWindow},
                         {"trace_gain", m_traceGain}};
    m_savedWorkspace = workspace;
    call("workspace.set", JSONObject{{"workspace", workspace}}, {}, true);
}

//=============================================================================================================

void ScanWindow::take_saved_workspace(JSONObject workspace, std::uint64_t theme_revision)
{
    // A theme the operator chose while the request was under way wins over the one stored with the workspace
    if (theme_revision != m_themeRevision && !workspace.empty()) {
        workspace.insert("theme", std::string(m_theme.is_dark ? "dark" : "light"));
    }
    m_savedWorkspace = std::move(workspace);
}

//=============================================================================================================

void ScanWindow::restore_workspace(const JSONObject& workspace)
{
    clear_tiles();
    m_traceWindow = workspace["trace_window"].to_double(m_traceWindow);
    m_traceGain = workspace["trace_gain"].to_double(m_traceGain);
    if (const std::string theme(workspace["theme"].to_string()); !theme.empty()) {
        set_dark(theme == "dark");
    }
    for (const JSONValue& tile : workspace["tiles"].to_array()) {
        add_tile(TileSpec{std::string(tile["id"].to_string()), std::string(tile["kind"].to_string()), {}, DockSide::Right, tile["condition"].to_int(0), tile["view_kind"].to_int(0)});
    }
    const std::string layout = JSONDocument(workspace["layout"].to_object(JSONObject())).to_json(JSONDocument::Compact);
    if (std::optional<TileLayout> restored = TileLayout::from_json(layout); !restored || !m_workspace.set_layout(std::move(*restored))) {
        apply_layout(std::string(workspace["modality"].to_string(m_modality)));
        return;
    }
    for (const auto& [key, result] : m_results) {
        apply_result(result);
    }
    m_layoutApplied = true;
    enter_layout();
}

//=============================================================================================================
// Review
//=============================================================================================================

void ScanWindow::open_review()
{
    if (m_reviewFile.empty()) {
        m_reviewFile = std::string(m_status["recording"]["file"].to_string());
    }
    if (m_reviewFile.empty() || !std::filesystem::exists(m_reviewFile)) {
        m_workspace.set_empty_text("Nothing to review yet", "Record a run; its file opens here with the results of the session.");
        return;
    }
    Expected<Raw> raw = read_raw(path_from_utf8(m_reviewFile));
    if (!raw) {
        ToastMessage toast;
        toast.id = "review";
        toast.title = "Cannot open the recording";
        toast.message = raw.error().what();
        toast.severity = StatusSeverity::Negative;
        m_shell.show_toast(toast);
        m_workspace.set_empty_text("Cannot open the recording", std::filesystem::path(m_reviewFile).filename().string());
        return;
    }
    // At most about 100 MB of samples in memory
    const auto channels = static_cast<std::int64_t>(raw->info.nchan);
    const std::int64_t available = raw->last_samp - raw->first_samp + 1;
    const std::int64_t samples = std::min<std::int64_t>(available, std::max<std::int64_t>(1000, 12'000'000 / std::max<std::int64_t>(1, channels)));
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (samples <= 0 || !raw->read_raw_segment(data, times, static_cast<std::int32_t>(raw->first_samp), static_cast<std::int32_t>(raw->first_samp + samples - 1))) {
        m_workspace.set_empty_text("The recording has no samples", std::filesystem::path(m_reviewFile).filename().string());
        return;
    }
    m_reviewBuffer = std::make_unique<TraceBuffer>();
    std::vector<std::pair<TraceBuffer::ChannelSpec, ScanChannelType>> specs;
    specs.reserve(static_cast<std::size_t>(channels));
    for (std::size_t c = 0; c < raw->info.chs.size(); ++c) {
        const ChannelInfo& ch = raw->info.chs[c];
        ScanChannelType type = ScanChannelType::Misc;
        if (ch.kind == FIFFV_MEG_CH) {
            type = ch.unit == FIFF_UNIT_T_M ? ScanChannelType::Grad : ScanChannelType::Mag;
        } else if (ch.kind == FIFFV_EEG_CH) {
            type = ScanChannelType::EEG;
        } else if (ch.kind == FIFFV_EOG_CH) {
            type = ScanChannelType::EOG;
        } else if (ch.kind == FIFFV_ECG_CH) {
            type = ScanChannelType::ECG;
        } else if (ch.kind == FIFFV_STIM_CH) {
            type = ScanChannelType::Stim;
        }
        TraceBuffer::ChannelSpec spec;
        spec.name = ch.ch_name;
        spec.type_label = type == ScanChannelType::Grad || type == ScanChannelType::Mag ? "MEG" : (type == ScanChannelType::Stim ? "STIM" : (type == ScanChannelType::Misc ? "MISC" : "EEG"));
        spec.default_scale = static_cast<float>(scan_default_scale(type) * 2.0);
        spec.bad = std::ranges::find(raw->info.bads, spec.name) != raw->info.bads.end();
        specs.emplace_back(std::move(spec), type);
    }
    // The colours of the channel types follow the theme, also after a later switch (set_dark reloads them)
    m_reviewBuffer->set_spec_provider([this, reviewSpecs = std::move(specs)]() {
        std::vector<TraceBuffer::ChannelSpec> themed;
        themed.reserve(reviewSpecs.size());
        for (const auto& [spec, type] : reviewSpecs) {
            themed.push_back(spec);
            themed.back().color = m_theme.trace_color(scan_trace_type(type));
        }
        return themed;
    });
    m_reviewBuffer->reload_channels(true);
    m_reviewBuffer->set_sample_rate(static_cast<float>(raw->info.sfreq));
    m_reviewBuffer->set_data(data, static_cast<int>(raw->first_samp));
    m_reviewBrowser = std::make_unique<TraceBrowserClient>();
    m_reviewBrowser->set_source(m_reviewBuffer.get());
    m_reviewBrowser->set_sfreq(raw->info.sfreq);
    m_reviewBrowser->set_window_seconds(10.0);
    m_reviewBrowser->set_file_bounds(static_cast<int>(raw->first_samp), static_cast<int>(raw->first_samp + samples - 1));
    m_reviewBrowser->scroll_to_sample(static_cast<int>(raw->first_samp), false);
    m_reviewBrowser->set_text_metrics(m_metrics.get());
    scan_apply_trace_theme(*m_reviewBrowser, m_theme);
    WorkbenchTile tile;
    tile.id = "review";
    tile.title = "Recording";
    tile.badge = std::format("{} \xC2\xB7 {:.0f} s", std::filesystem::path(m_reviewFile).filename().string(), static_cast<double>(available) / raw->info.sfreq);
    tile.icon = Icon::Eye;
    tile.client = m_reviewBrowser.get();
    tile.tools = m_reviewBrowser.get();
    tile.closable = false;
    m_workspace.add_tile(tile);
    // The results of the session next to it
    if (!m_results.empty()) {
        for (const auto& [key, result] : m_results) {
            if (result->kind == "evoked" && m_workspace.tile("evoked_0") == nullptr) {
                add_tile(TileSpec{"evoked_0", "evoked", "review", DockSide::Right, 0, 0});
            } else if (result->kind == "covariance" && m_workspace.tile("covariance") == nullptr) {
                add_tile(TileSpec{"covariance", "covariance", m_workspace.tile("evoked_0") ? "evoked_0" : "review", DockSide::Bottom, 0, 0});
            }
        }
        for (const auto& [key, result] : m_results) {
            apply_result(result);
        }
    }
}

//=============================================================================================================
// Inspection and screenshots
//=============================================================================================================

JSONObject ScanWindow::inspect()
{
    JSONObject json;
    static constexpr std::array<const char*, 4> kStates = {"idle", "connecting", "connected", "failed"};
    json.insert("connection", kStates.at(static_cast<std::size_t>(m_linkState)));
    if (const std::optional<ApplicationInstance> instance = m_link.instance()) {
        json.insert("service", JSONObject{{"pid", instance->pid}, {"port", static_cast<std::int64_t>(instance->port)}});
    }
    json.insert("host", m_options.host);
    json.insert("step", m_step);
    json.insert("theme", m_theme.name);
    json.insert("modality", m_modality);
    json.insert("setup", m_setupName);
    json.insert("project", m_setupFile);
    json.insert("state", m_serviceState);
    json.insert("recording", m_status["recording"].to_object(JSONObject()));
    json.insert("agents_may_act", m_agentsMayAct);
    json.insert("agents_remembered", m_agentsRemembered);
    json.insert("registry_version", static_cast<std::int64_t>(m_commands.version()));
    json.insert("commands", static_cast<std::int64_t>(m_commands.palette_entries().size()));
    JSONArray tiles;
    for (const auto& [id, kind] : m_tileKinds) {
        const WorkbenchTile* tile = m_workspace.tile(id);
        JSONObject entry{{"id", id}, {"kind", kind}, {"title", tile ? tile->title : std::string()}, {"badge", tile ? tile->badge : std::string()}};
        if (const auto it = m_views.find(id); it != m_views.end()) {
            entry.insert("view", it->second->inspect());
        }
        tiles.append(entry);
    }
    for (const std::string id : {"device", "preset", "review", "impedance", "digitize_head", "digitize_next", "digitize_points"}) {
        if (const WorkbenchTile* tile = m_workspace.tile(id); tile && !m_tileKinds.contains(id)) {
            JSONObject entry{{"id", id}, {"kind", id}, {"title", tile->title}, {"badge", tile->badge}};
            if (id == "impedance" && m_impedanceView) {
                entry.insert("view", m_impedanceView->inspect());
            } else if (id.starts_with("digitize_")) {
                entry.insert("view", inspect_digitize());
            }
            tiles.append(entry);
        }
    }
    json.insert("tiles", tiles);
    JSONArray streams;
    for (const auto& [node, stream] : m_streams) {
        streams.append(JSONObject{{"node", node}, {"channels", static_cast<std::int64_t>(stream->channels().size())}, {"frames", stream->frames()}, {"sfreq", stream->sfreq()}});
    }
    json.insert("streams", streams);
    JSONArray results;
    for (const auto& [key, result] : m_results) {
        results.append(JSONObject{{"key", key}, {"kind", result->kind}, {"version", result->scalars["version"]}});
    }
    json.insert("results", results);
    json.insert("side_panel", m_railActive);
    json.insert("digitize", inspect_digitize());
    JSONArray sections;
    for (const InspectorSection& section : m_shell.inspector_sections()) {
        sections.append(JSONObject{{"id", section.id}, {"title", section.title}, {"chip", section.chip}});
    }
    json.insert("inspector", sections);
    JSONArray forms;
    for (const auto& [node, form] : m_nodeForms) {
        JSONObject values;
        for (const auto& [key, value] : form->form->values()) {
            std::visit([&](const auto& v) { values.insert(key, JSONValue(v)); }, value);
        }
        forms.append(JSONObject{{"prefix", form->prefix}, {"values", values}});
    }
    json.insert("forms", forms);
    const ConfirmationDialog* dialog = m_shell.dialog();
    json.insert("dialog", dialog ? JSONValue(JSONObject{{"id", dialog->id}, {"title", dialog->title}}) : JSONValue(nullptr));
    JSONArray banners;
    for (const ShellBanner& banner : m_shell.banners()) {
        banners.append(JSONObject{{"id", banner.id}, {"title", banner.title}, {"detail", banner.detail}, {"action", banner.action_label}});
    }
    json.insert("banners", banners);
    json.insert("agents", m_status["agents"].to_object(JSONObject()));
    json.insert("toasts", JSONArray::from_string_list(m_shell.toasts()));
    json.insert("toast_titles", JSONArray::from_string_list(m_shell.toast_titles()));
    json.insert("palette_open", m_shell.palette().is_open());
    json.insert("menu_open", m_root->menu_open());
    json.insert("events", static_cast<std::int64_t>(m_events.size()));
    if (const EventStripContent* strip = m_shell.event_strip()) {
        const auto blocks = std::ranges::count_if(strip->markers, [](const TimelineMarker& marker) { return marker.duration > 0.0; });
        json.insert("strip", JSONObject{{"markers", static_cast<std::int64_t>(strip->markers.size())}, {"blocks", static_cast<std::int64_t>(blocks)}, {"summary", strip->summary}});
    }
    return json;
}

//=============================================================================================================

std::optional<Image> ScanWindow::screenshot(const std::string& tile, int width, int height, double ratio)
{
    const RenderSurfaceSize host = m_hostSize;
    std::optional<Image> image = render_window_image(root(), m_workspace, *m_metrics, host, tile, width, height, ratio);
    m_hostSize = host;
    return image;
}
