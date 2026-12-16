//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_epochs_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EpochsFile and read_epochs(): epochs of MNE-Python's FIFF files (-epo.fif), as mne.read_epochs.
 */

#ifndef IO_FIFF_EPOCHS_IO_H
#define IO_FIFF_EPOCHS_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/core/annotations.h>
#include <mne/core/epochs.h>
#include <mne/core/info.h>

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
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Epochs read from a file with what mne.Epochs holds beside their data: the measurement info, the events and
 * event_id, the times, the baseline, the metadata, the annotations and the rejection limits. The epochs (each the
 * channels x times in SI units with its event) keep selection and drop_log as mne.Epochs.selection and drop_log.
 *
 * @brief Epochs of a file with their events, metadata and annotations.
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT EpochsFile
{
    Info info;                                        /**< The channels, sfreq, projectors (active once applied). */
    Epochs epochs;                                    /**< The epochs; their selection and drop_log. */
    Eigen::MatrixXi events;                           /**< Sample, previous event id and event id of each epoch. */
    std::vector<std::pair<std::string, int>> eventId; /**< The names of the event ids, in the order of the file. */
    Eigen::RowVectorXd times;                         /**< Time of each sample of an epoch in s. */
    double tmin = 0.0;                                /**< Time of the first sample in s. */
    double tmax = 0.0;                                /**< Time of the last sample in s. */
    std::optional<double> baselineMin;                /**< Start of the baseline in s; none for None (or no baseline). */
    std::optional<double> baselineMax;                /**< End of the baseline in s; none for None (or no baseline). */
    std::optional<JSONDocument> metadata;             /**< The records of the metadata as MNE-Python stores them (a column "index" is the index). */
    Annotations annotations;                          /**< The annotations of the epochs (onsets relative to orig_time). */
    std::map<std::string, double> reject;             /**< Peak-to-peak rejection limits by channel type. */
    std::map<std::string, double> flat;               /**< Flatness limits by channel type. */
    double rawSfreq = 0.0;                            /**< Sampling frequency of the raw data they were cut from (0: unknown). */
};

//=============================================================================================================
/**
 * Reads the epochs of a FIFF file of MNE-Python (-epo.fif), like mne.read_epochs(path, proj=proj): the measurement
 * info, the data of FIFF_EPOCH (float or double) calibrated by cal, the events and their names (event_id), tmin and
 * tmax from the first and last sample, the baseline, selection, drop_log, the metadata, the annotations, the
 * rejection limits and the sampling frequency of the raw data. With proj the projector of all projection vectors is
 * applied to every epoch and the vectors become active, as MNE-Python does.
 *
 * @param[in] path   The file.
 * @param[in] proj   Whether to apply the projectors.
 *
 * @return The epochs; Io if the file cannot be read, Format if it holds no epochs or a damaged block, Unsupported
 *         for complex data and for epochs split over several files.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<EpochsFile> read_epochs(const std::filesystem::path& path, bool proj = true);

} // namespace mne

#endif // IO_FIFF_EPOCHS_IO_H
