//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_editing.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of pick_raw(), drop_channels(), reorder_channels(), add_channels(), rescale_channels(),
 *           crop_span(), crop_raw(), append_raw(), crop_by_annotations(), set_annotations(), add_proj(), del_proj()
 *           and load_bad_channels().
 *
 * Adapted from mne/io/base.py, mne/channels/channels.py and mne/utils/numerics.py of MNE-Python (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_editing.h"

#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>
#include <mne/core/annotations.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::RowVectorXi;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

Expected<void> check_rows(const Info& info, const MatrixXd& data, std::string_view what)
{
    if (data.rows() != info.nchan || static_cast<Index>(info.chs.size()) != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: {} rows of data for {} channels", what, data.rows(), info.nchan)));
    }
    return {};
}

/** Python's round(): half to even. */
Index round_half_even(double value)
{
    return static_cast<Index>(std::nearbyint(value));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<void> mne::pick_raw(Info& info, MatrixXd& data, const RowVectorXi& sel)
{
    if (Expected<void> rows = check_rows(info, data, "pick_raw"); !rows) {
        return rows;
    }
    if (sel.size() == 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "pick_raw: no channel picked"));
    }
    if (sel.minCoeff() < 0 || sel.maxCoeff() >= info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("pick_raw: a channel index outside 0 ... {}", info.nchan - 1)));
    }
    MatrixXd picked(sel.size(), data.cols());
    for (Index k = 0; k < sel.size(); ++k) {
        picked.row(k) = data.row(sel(k));
    }
    info = info.pick_info(sel);
    data = std::move(picked);
    return {};
}

//=============================================================================================================

Expected<void> mne::drop_channels(Info& info, MatrixXd& data, const std::vector<std::string>& ch_names)
{
    for (const std::string& name : ch_names) {
        if (info.channelIndex(name) < 0) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("drop_channels: no channel '{}'", name)));
        }
    }
    std::vector<int> keep;
    for (int k = 0; k < info.nchan; ++k) {
        if (!has_channel(ch_names, info.ch_names[static_cast<std::size_t>(k)])) {
            keep.push_back(k);
        }
    }
    return pick_raw(info, data, Eigen::Map<const RowVectorXi>(keep.data(), static_cast<Index>(keep.size())));
}

//=============================================================================================================

Expected<void> mne::reorder_channels(Info& info, MatrixXd& data, const std::vector<std::string>& ch_names)
{
    std::vector<int> order;
    for (const std::string& name : ch_names) {
        const int index = info.channelIndex(name);
        if (index < 0) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("reorder_channels: no channel '{}'", name)));
        }
        if (std::ranges::find(order, index) != order.end()) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reorder_channels: '{}' listed twice", name)));
        }
        order.push_back(index);
    }
    return pick_raw(info, data, Eigen::Map<const RowVectorXi>(order.data(), static_cast<Index>(order.size())));
}

//=============================================================================================================

Expected<void> mne::add_channels(Info& info, MatrixXd& data, const Info& other_info, const MatrixXd& other)
{
    if (Expected<void> rows = check_rows(info, data, "add_channels"); !rows) {
        return rows;
    }
    if (Expected<void> rows = check_rows(other_info, other, "add_channels"); !rows) {
        return rows;
    }
    if (other.cols() != data.cols()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("add_channels: {} samples to add to {}", other.cols(), data.cols())));
    }
    if (other_info.sfreq != info.sfreq) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("add_channels: {} Hz to add to {} Hz", other_info.sfreq, info.sfreq)));
    }
    for (const std::string& name : other_info.ch_names) {
        if (info.channelIndex(name) >= 0) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("add_channels: '{}' is a channel of both", name)));
        }
    }
    MatrixXd joined(data.rows() + other.rows(), data.cols());
    joined.topRows(data.rows()) = data;
    joined.bottomRows(other.rows()) = other;
    info.chs.insert(info.chs.end(), other_info.chs.begin(), other_info.chs.end());
    info.ch_names.insert(info.ch_names.end(), other_info.ch_names.begin(), other_info.ch_names.end());
    for (const std::string& bad : other_info.bads) {
        if (!has_channel(info.bads, bad)) {
            info.bads.push_back(bad);
        }
    }
    info.nchan = static_cast<int>(info.chs.size());
    data = std::move(joined);
    return {};
}

//=============================================================================================================

Expected<void> mne::rescale_channels(const Info& info, MatrixXd& data, const std::map<std::string, double>& scalings)
{
    if (Expected<void> rows = check_rows(info, data, "rescale_channels"); !rows) {
        return rows;
    }
    std::vector<std::string> types;
    for (int k = 0; k < info.nchan; ++k) {
        types.push_back(info.channel_type(k));
    }
    for (const auto& [type, factor] : scalings) {
        if (std::ranges::find(types, type) == types.end()) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("rescale_channels: the recording has no {} channel", type)));
        }
    }
    for (int k = 0; k < info.nchan; ++k) {
        if (const auto it = scalings.find(types[static_cast<std::size_t>(k)]); it != scalings.end()) {
            data.row(k) *= it->second;
        }
    }
    return {};
}

//=============================================================================================================

Expected<std::pair<Index, Index>> mne::crop_span(double sfreq, Index n_times, double tmin, std::optional<double> tmax, bool include_tmax)
{
    // _time_mask(times, tmin, tmax, sfreq, include_tmax): the bounds pushed half a sample past the nearest sample
    const double last = static_cast<double>(n_times - 1) / sfreq;
    const double end = tmax.value_or(last);
    if (!(sfreq > 0.0) || n_times < 1 || tmin < 0.0 || end > last + 0.5 / sfreq || tmin > end) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("crop: tmin {} s and tmax {} s for {} s of data", tmin, end, last)));
    }
    const double lower = static_cast<double>(round_half_even(tmin * sfreq)) / sfreq - 0.5 / sfreq;
    const double upper = static_cast<double>(round_half_even(end * sfreq)) / sfreq + ((include_tmax || !tmax) ? 0.5 : -0.5) / sfreq;
    Index first = -1;
    Index stop = -1;
    for (Index i = 0; i < n_times; ++i) {
        const double t = static_cast<double>(i) / sfreq;
        if (t >= lower && t <= upper) {
            first = first < 0 ? i : first;
            stop = i;
        }
    }
    if (first < 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("crop: no sample between {} s and {} s", tmin, end)));
    }
    return std::make_pair(first, stop);
}

//=============================================================================================================

Expected<void> mne::crop_raw(MatrixXd& data, int& first_samp, double sfreq, double tmin, std::optional<double> tmax, bool include_tmax, Annotations* annotations)
{
    Expected<std::pair<Index, Index>> span = crop_span(sfreq, data.cols(), tmin, tmax, include_tmax);
    if (!span) {
        return std::unexpected(span.error());
    }
    const auto [first, last] = *span;
    data = MatrixXd(data.middleCols(first, last - first + 1));
    first_samp += static_cast<int>(first);
    if (annotations) {
        const double start = static_cast<double>(first) / sfreq;
        Annotations kept = annotations->crop(start, static_cast<double>(last) / sfreq);
        for (Annotation& annotation : kept) {
            annotation.onset -= start;
        }
        *annotations = std::move(kept);
    }
    return {};
}

//=============================================================================================================

Expected<void> mne::append_raw(MatrixXd& data, const MatrixXd& other, double sfreq, Annotations* annotations, const Annotations* other_annotations)
{
    if (other.rows() != data.rows()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("append_raw: {} channels to append to {}", other.rows(), data.rows())));
    }
    const double junction = static_cast<double>(data.cols()) / sfreq;
    MatrixXd joined(data.rows(), data.cols() + other.cols());
    joined.leftCols(data.cols()) = data;
    joined.rightCols(other.cols()) = other;
    data = std::move(joined);
    if (annotations) {
        if (other_annotations) {
            for (Annotation annotation : *other_annotations) {
                annotation.onset += junction;
                annotations->push_back(std::move(annotation));
            }
        }
        annotations->append(junction, 0.0, "BAD boundary");
        annotations->append(junction, 0.0, "EDGE boundary");
    }
    return {};
}

//=============================================================================================================

Expected<std::vector<std::pair<Index, Index>>> mne::crop_by_annotations(const Annotations& annotations, double sfreq, Index n_times)
{
    std::vector<std::pair<Index, Index>> spans;
    for (const Annotation& annotation : annotations) {
        double onset = annotation.onset;
        // As MNE-Python: an onset slightly before the first sample (the bound is sfreq / 2, in seconds) is moved to it
        if (-sfreq / 2.0 < onset && onset < 0.0) {
            onset = 0.0;
        }
        Expected<std::pair<Index, Index>> span = crop_span(sfreq, n_times, onset, onset + annotation.duration);
        if (!span) {
            return std::unexpected(span.error());
        }
        spans.push_back(*span);
    }
    return spans;
}

//=============================================================================================================

Expected<Annotations> mne::set_annotations(const Annotations& annotations, const Info& info, Index n_times)
{
    for (const Annotation& annotation : annotations) {
        for (const std::string& name : annotation.ch_names) {
            if (info.channelIndex(name) < 0) {
                return std::unexpected(Error(ErrorCode::NotFound, std::format("set_annotations: '{}' of the annotation '{}' is no channel", name, annotation.description)));
            }
        }
    }
    // The recording spans its samples and one sample more (_last_time + 1 / sfreq)
    return annotations.crop(0.0, static_cast<double>(n_times) / info.sfreq);
}

//=============================================================================================================

Expected<void> mne::add_proj(Info& info, const std::vector<Projection>& projs, bool remove_existing)
{
    if (remove_existing) {
        if (std::ranges::any_of(info.projs, [](const Projection& proj) { return proj.active; })) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, "add_proj: projectors that are applied already cannot be removed"));
        }
        info.projs.clear();
    }
    // _uniquify_projs(check_active=False): the same kind, description, channels and vector once
    const auto same = [](const Projection& a, const Projection& b) {
        return a.kind == b.kind && a.desc == b.desc && a.data.col_names == b.data.col_names && a.data.data == b.data.data;
    };
    for (Projection proj : projs) {
        proj.active = false;
        if (std::ranges::none_of(info.projs, [&](const Projection& existing) { return same(existing, proj); })) {
            info.projs.push_back(std::move(proj));
        }
    }
    return {};
}

//=============================================================================================================

Expected<void> mne::del_proj(Info& info, std::optional<std::size_t> index)
{
    if (index && *index >= info.projs.size()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("del_proj: projector {} of {}", *index, info.projs.size())));
    }
    const auto applied = [&info, &index](std::size_t k) {
        return (!index || *index == k) && info.projs[k].active;
    };
    for (std::size_t k = 0; k < info.projs.size(); ++k) {
        if (applied(k)) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("del_proj: '{}' is applied already", info.projs[k].desc)));
        }
    }
    if (index) {
        info.projs.erase(info.projs.begin() + static_cast<std::ptrdiff_t>(*index));
    } else {
        info.projs.clear();
    }
    return {};
}

//=============================================================================================================

Expected<void> mne::load_bad_channels(Info& info, const std::filesystem::path& bad_file, bool force)
{
    Expected<std::string> text = read_text_file(bad_file);
    if (!text) {
        return std::unexpected(text.error());
    }
    std::vector<std::string> bads;
    std::string_view rest = *text;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        // str.splitlines(): the line terminators go, the rest of the line is the name
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            continue;
        }
        const std::string name(line);
        if (info.channelIndex(name) < 0) {
            if (!force) {
                return std::unexpected(Error(ErrorCode::NotFound, std::format("load_bad_channels: '{}' of {} is no channel", name, utf8_from_path(bad_file))));
            }
            Log::warning("load_bad_channels: '{}' of {} is no channel; skipped", name, utf8_from_path(bad_file));
            continue;
        }
        bads.push_back(name);
    }
    info.bads = std::move(bads);
    return {};
}
