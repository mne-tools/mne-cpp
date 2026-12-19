//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_result_summary.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of evoked_peaks_json() and estimate_peak_json().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_result_summary.h"
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return "grad", "mag" or "eeg" for the channels get_peak tells apart; empty for every other channel. */
std::string_view peak_type(const ChannelInfo& channel)
{
    if (channel.kind == FIFFV_MEG_CH) {
        return channel.unit == FIFF_UNIT_T_M ? "grad" : "mag";
    }
    return channel.kind == FIFFV_EEG_CH ? "eeg" : std::string_view();
}

/** @return The aparc label of a vertex, e.g. "superiortemporal-lh"; empty if the annotation leaves it unlabelled. */
std::string label_of(const FreeSurferAnnotation& annotation, int vertex, std::string_view hemisphere)
{
    const Eigen::VectorXi labels = annotation.getLabelIds();
    const FreeSurferColorTable table = annotation.getColortable();
    const Eigen::VectorXi ids = table.getLabelIds();
    const bool onSurface = vertex >= 0 && vertex < labels.size();
    for (Eigen::Index i = 0; onSurface && i < ids.size() && i < static_cast<Eigen::Index>(table.getNames().size()); ++i) {
        if (ids(i) == labels(vertex)) {
            return std::string(table.getNames()[static_cast<std::size_t>(i)]) + "-" + std::string(hemisphere);
        }
    }
    return {};
}

/**
 * @return The aparc annotation of a hemisphere of @p subject in @p subjects_dir; without a subject, that of the first
 *         subject whose annotation covers @p vertices vertices (a forward solution need not name its subject), with the
 *         subject found; nullopt if there is none.
 */
std::optional<std::pair<std::string, FreeSurferAnnotation>> find_aparc(const std::filesystem::path& subjects_dir, const std::string& subject, std::string_view hemisphere,
                                                                       Eigen::Index vertices)
{
    std::error_code error;
    std::vector<std::string> candidates;
    if (!subject.empty()) {
        candidates.push_back(subject);
    } else if (!subjects_dir.empty()) {
        for (const auto& entry : std::filesystem::directory_iterator(subjects_dir, error)) {
            candidates.push_back(utf8_from_path(entry.path().filename()));
        }
        std::ranges::sort(candidates);
    }
    for (const std::string& candidate : candidates) {
        const std::filesystem::path file = subjects_dir / path_from_utf8(candidate) / "label" / path_from_utf8(std::string(hemisphere) + ".aparc.annot");
        FreeSurferAnnotation annotation;
        if (!subjects_dir.empty() && std::filesystem::exists(file, error) && FreeSurferAnnotation::read(file, annotation) &&
            (!subject.empty() || annotation.getLabelIds().size() == vertices)) {
            return std::pair<std::string, FreeSurferAnnotation>{candidate, std::move(annotation)};
        }
    }
    return std::nullopt;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONArray mne::evoked_peaks_json(const EvokedSet& set)
{
    JSONArray responses;
    for (const Evoked& response : set.evoked) {
        const Info& info = response.info.chs.empty() ? set.info : response.info;
        JSONObject peaks;
        for (const std::string_view type : {std::string_view("grad"), std::string_view("mag"), std::string_view("eeg")}) {
            double largest = -1.0;
            Eigen::Index channel = -1;
            Eigen::Index sample = -1;
            for (Eigen::Index c = 0; c < response.data.rows() && c < static_cast<Eigen::Index>(info.chs.size()); ++c) {
                const ChannelInfo& ch = info.chs[static_cast<std::size_t>(c)];
                if (peak_type(ch) != type || std::ranges::find(info.bads, ch.ch_name) != info.bads.end()) {
                    continue;
                }
                Eigen::Index at = 0;
                const double value = response.data.row(c).cwiseAbs().maxCoeff(&at);
                if (value > largest) {
                    largest = value;
                    channel = c;
                    sample = at;
                }
            }
            if (channel < 0) {
                continue;
            }
            const double time = sample < response.times.size() ? static_cast<double>(response.times(sample)) : 0.0;
            peaks.insert(std::string(type), JSONObject{{"channel", info.chs[static_cast<std::size_t>(channel)].ch_name}, {"time", time}, {"sample", static_cast<std::int64_t>(sample)}, {"value", response.data(channel, sample)}});
        }
        const double tmin = response.times.size() > 0 ? static_cast<double>(response.times(0)) : 0.0;
        const double tmax = response.times.size() > 0 ? static_cast<double>(response.times(response.times.size() - 1)) : 0.0;
        responses.append(JSONObject{{"comment", response.comment},
                                    {"nave", static_cast<std::int64_t>(response.nave)},
                                    {"tmin", tmin},
                                    {"tmax", tmax},
                                    {"samples", static_cast<std::int64_t>(response.data.cols())},
                                    {"peaks", peaks}});
    }
    return responses;
}

//=============================================================================================================

JSONObject mne::estimate_peak_json(const Eigen::VectorXd& values, const SourceSpaces& spaces, const std::filesystem::path& subjects_dir)
{
    Eigen::Index total = 0;
    for (std::int32_t h = 0; h < spaces.size(); ++h) {
        total += static_cast<Eigen::Index>(spaces[h].vertno.size());
    }
    if (values.size() == 0 || values.size() != total) {
        return {};
    }
    Eigen::Index source = 0;
    const double largest = values.cwiseAbs().maxCoeff(&source);
    Eigen::Index offset = 0;
    std::int32_t h = 0;
    while (source >= offset + static_cast<Eigen::Index>(spaces[h].vertno.size())) {
        offset += static_cast<Eigen::Index>(spaces[h].vertno.size());
        ++h;
    }
    const SourceSpace& space = spaces[h];
    const int vertex = space.vertno[static_cast<std::size_t>(source - offset)].value();
    const Eigen::Vector3d millimetres = space.rr.row(vertex).cast<double>().transpose() * 1000.0;
    const JSONArray position{millimetres.x(), millimetres.y(), millimetres.z()};
    const std::string frame = space.coord_frame == FIFFV_COORD_HEAD ? "head" : "MRI (surface RAS)";
    if (space.type == FIFFV_MNE_SPACE_VOLUME) {
        // A point of the volume grid: no hemisphere, no cortical label
        return JSONObject{{"source", static_cast<std::int64_t>(source)}, {"value", values(source)}, {"magnitude", largest}, {"space", "volume"}, {"vertex", vertex}, {"position_mm", position}, {"frame", frame}, {"subject", space.subject}};
    }
    const std::string hemisphere = space.id == FIFFV_MNE_SURF_RIGHT_HEMI ? "rh" : "lh";
    JSONObject peak{{"source", static_cast<std::int64_t>(source)},
                    {"value", values(source)},
                    {"magnitude", largest},
                    {"hemisphere", hemisphere},
                    {"vertex", vertex},
                    {"position_mm", position},
                    {"space", "surface"},
                    {"frame", frame},
                    {"subject", space.subject}};
    if (auto aparc = find_aparc(subjects_dir, space.subject, hemisphere, space.np)) {
        peak["subject"] = aparc->first;
        if (const std::string label = label_of(aparc->second, vertex, hemisphere); !label.empty()) {
            peak.insert("label", label);
        }
    }
    return peak;
}
