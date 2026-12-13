//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_editing.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Editing a recording held in memory as the methods of mne.io.Raw do: picking, dropping, reordering,
 *           adding and rescaling channels, cropping and appending in time, cropping by annotations.
 *
 * A recording is its measurement info and its data (channels x samples, column 0 the first sample); the functions
 * change both in place, as MNE-Python's methods change a preloaded Raw:
 *
 * | Function | MNE-Python |
 * |---|---|
 * | pick_raw() | raw.pick(picks) with the indices of InfoBase::pick() |
 * | drop_channels() | raw.drop_channels(ch_names) |
 * | reorder_channels() | raw.reorder_channels(ch_names) |
 * | add_channels() | raw.add_channels([other]) |
 * | rescale_channels() | raw.rescale(scalings) |
 * | crop_raw() | raw.crop(tmin, tmax, include_tmax) |
 * | append_raw() | raw.append(other) |
 * | crop_by_annotations() | raw.crop_by_annotations(annotations) |
 * | set_annotations() | raw.set_annotations(annotations) |
 * | add_proj(), del_proj() | raw.add_proj(projs, remove_existing), raw.del_proj(idx) |
 * | load_bad_channels() | raw.load_bad_channels(bad_file, force) |
 *
 * Adapted from mne/io/base.py and mne/channels/channels.py of MNE-Python (BSD-3-Clause).
 */

#ifndef DSP_RAW_EDITING_H
#define DSP_RAW_EDITING_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Annotations;
class Info;
class Projection;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Keeps the channels of @p sel in that order, as raw.pick(picks): the info picked (Info::pick_info, the bad channels
 * kept that remain) and the rows of the data.
 *
 * @param[in, out] info   The measurement info.
 * @param[in, out] data   The recording, one row per channel of @p info.
 * @param[in]      sel    The channel indices, e.g. of InfoBase::pick().
 *
 * @return Nothing, or why not (rows that are not the channels, an index out of range, nothing picked).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> pick_raw(Info& info, Eigen::MatrixXd& data, const Eigen::RowVectorXi& sel);

//=============================================================================================================
/**
 * Removes channels as raw.drop_channels(ch_names).
 *
 * @param[in, out] info       The measurement info.
 * @param[in, out] data       The recording, one row per channel of @p info.
 * @param[in]      ch_names   The channels to remove.
 *
 * @return Nothing, or why not (a channel that does not exist, every channel dropped).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> drop_channels(Info& info, Eigen::MatrixXd& data, const std::vector<std::string>& ch_names);

//=============================================================================================================
/**
 * Puts the channels in the order of @p ch_names as raw.reorder_channels(ch_names); channels not listed are dropped.
 *
 * @param[in, out] info       The measurement info.
 * @param[in, out] data       The recording, one row per channel of @p info.
 * @param[in]      ch_names   The channels in their new order.
 *
 * @return Nothing, or why not (a channel that does not exist or is listed twice).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> reorder_channels(Info& info, Eigen::MatrixXd& data, const std::vector<std::string>& ch_names);

//=============================================================================================================
/**
 * Appends the channels of another recording of the same samples as raw.add_channels([other]): its channel
 * descriptors after this one's, the bad channels of both, its rows after this one's.
 *
 * @param[in, out] info         The measurement info.
 * @param[in, out] data         The recording, one row per channel of @p info.
 * @param[in]      other_info   The measurement info of the channels to add.
 * @param[in]      other        Their data, one row per channel of @p other_info.
 *
 * @return Nothing, or why not (another sampling frequency or number of samples, a channel name in both).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> add_channels(Info& info, Eigen::MatrixXd& data, const Info& other_info, const Eigen::MatrixXd& other);

//=============================================================================================================
/**
 * Multiplies the channels of each type by its factor as raw.rescale(scalings).
 *
 * @param[in]      info       The measurement info.
 * @param[in, out] data       The recording, one row per channel of @p info.
 * @param[in]      scalings   Channel type ("eeg", "grad", ...) to factor.
 *
 * @return Nothing, or why not (a type the recording does not have).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> rescale_channels(const Info& info, Eigen::MatrixXd& data, const std::map<std::string, double>& scalings);

//=============================================================================================================
/**
 * @param[in] sfreq          The sampling frequency in Hz.
 * @param[in] n_times        The samples of the recording.
 * @param[in] tmin           Start in s from the first sample.
 * @param[in] tmax           End in s from the first sample; none for the end.
 * @param[in] include_tmax   Whether the sample at @p tmax is kept.
 *
 * @return The first and last sample (from 0) raw.crop(tmin, tmax, include_tmax) keeps (mne.utils._time_mask: the
 *         times rounded to samples), or why none (tmin after tmax, outside the recording).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::pair<Eigen::Index, Eigen::Index>> crop_span(double sfreq, Eigen::Index n_times, double tmin, std::optional<double> tmax, bool include_tmax = true);

//=============================================================================================================
/**
 * Crops a recording in time as raw.crop(tmin, tmax, include_tmax): the samples of crop_span(), first_samp moved to
 * the first one kept, and the annotations that overlap the kept span clipped to it, their onsets from the new first
 * sample.
 *
 * @param[in, out] data           The recording.
 * @param[in, out] first_samp     The first sample of the recording.
 * @param[in]      sfreq          The sampling frequency in Hz.
 * @param[in]      tmin           Start in s from the first sample.
 * @param[in]      tmax           End in s from the first sample; none for the end.
 * @param[in]      include_tmax   Whether the sample at @p tmax is kept.
 * @param[in, out] annotations    If given, the annotations (onsets in s from the first sample).
 *
 * @return Nothing, or why not.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> crop_raw(Eigen::MatrixXd& data,
                                         int& first_samp,
                                         double sfreq,
                                         double tmin,
                                         std::optional<double> tmax = std::nullopt,
                                         bool include_tmax = true,
                                         Annotations* annotations = nullptr);

//=============================================================================================================
/**
 * Appends another recording of the same channels in time as raw.append(other): its samples after this one's, its
 * annotations shifted behind this one's, and at the junction the annotations "BAD boundary" and "EDGE boundary"
 * of duration 0.
 *
 * @param[in, out] data                The recording.
 * @param[in]      other               The recording to append (the same channels).
 * @param[in]      sfreq               The sampling frequency in Hz.
 * @param[in, out] annotations         If given, the annotations of the recording (onsets in s from its first sample).
 * @param[in]      other_annotations   The annotations of @p other (onsets in s from its first sample).
 *
 * @return Nothing, or why not (another number of channels).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> append_raw(Eigen::MatrixXd& data, const Eigen::MatrixXd& other, double sfreq, Annotations* annotations = nullptr, const Annotations* other_annotations = nullptr);

//=============================================================================================================
/**
 * The spans raw.crop_by_annotations(annotations) cuts, one per annotation: crop(onset, onset + duration), an onset
 * before the first sample moved to it as MNE-Python does (by less than sfreq / 2 s).
 *
 * @param[in] annotations   The annotations (onsets in s from the first sample).
 * @param[in] sfreq         The sampling frequency in Hz.
 * @param[in] n_times       The samples of the recording.
 *
 * @return The first and last sample (from 0) of every crop, or why not (an annotation outside the recording).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::pair<Eigen::Index, Eigen::Index>>> crop_by_annotations(const Annotations& annotations, double sfreq, Eigen::Index n_times);

//=============================================================================================================
/**
 * The annotations of a recording as raw.set_annotations(annotations) keeps them: those that overlap the recording
 * (0 to n_times / sfreq s from its first sample) clipped to it.
 *
 * @param[in] annotations   The annotations (onsets in s from the first sample).
 * @param[in] info          The measurement info (sampling frequency, channel names).
 * @param[in] n_times       The samples of the recording.
 *
 * @return The annotations kept, or why none (an annotation of a channel the recording does not have).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Annotations> set_annotations(const Annotations& annotations, const Info& info, Eigen::Index n_times);

//=============================================================================================================
/**
 * Adds projectors as raw.add_proj(projs, remove_existing): inactive, after the existing ones (instead of them with
 * @p remove_existing), a projector equal to one there already (kind, description, channels and vector) not twice.
 *
 * @param[in, out] info              The measurement info.
 * @param[in]      projs             The projectors to add.
 * @param[in]      remove_existing   Whether the existing projectors go first.
 *
 * @return Nothing, or why not (removing projectors that are applied already).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> add_proj(Info& info, const std::vector<Projection>& projs, bool remove_existing = false);

//=============================================================================================================
/**
 * Removes projectors as raw.del_proj(idx): the one at @p index, or every one without an index.
 *
 * @param[in, out] info    The measurement info.
 * @param[in]      index   The projector to remove; none for all.
 *
 * @return Nothing, or why not (an index out of range, a projector that is applied already).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> del_proj(Info& info, std::optional<std::size_t> index = std::nullopt);

//=============================================================================================================
/**
 * Marks the bad channels of a file as raw.load_bad_channels(bad_file, force): one channel name per line (empty lines
 * skipped) replaces the bad channels of the info.
 *
 * @param[in, out] info       The measurement info.
 * @param[in]      bad_file   The file of channel names.
 * @param[in]      force      Whether names that are no channel are skipped (with a warning) instead of an error.
 *
 * @return Nothing, or why not (the file unreadable, a name that is no channel without @p force).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> load_bad_channels(Info& info, const std::filesystem::path& bad_file, bool force = false);

} // namespace mne

#endif // DSP_RAW_EDITING_H
