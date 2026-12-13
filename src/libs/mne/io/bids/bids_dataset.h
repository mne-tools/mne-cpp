//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_dataset.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BIDSDataset: the recordings of a BIDS dataset with what their sidecars say, read without the data files.
 */

#ifndef IO_BIDS_DATASET_H
#define IO_BIDS_DATASET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "bids_dataset_description.h"
#include "bids_path.h"
#include "bids_tsv_file.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A recording of a BIDS dataset - a data file of MEG, EEG or iEEG - and what its sidecars say about it.
 *
 * Every value comes from the sidecars (the *_meg.json, *_eeg.json or *_ieeg.json, channels.tsv, events.tsv,
 * coordsystem.json, electrodes.tsv and the session's scans.tsv); one the sidecars do not give is unset, so a reader
 * can take it from the data file's header instead.
 *
 * @snippet ex_bids/main.cpp bids_dataset_read
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT BIDSRecording
{
    BIDSPath path{};                                         /**< The data file; its labels as written. */
    std::optional<double> sfreq{};                           /**< SamplingFrequency, Hz. */
    std::optional<double> line_freq{};                       /**< PowerLineFrequency, Hz; unset for "n/a". */
    std::optional<double> duration{};                        /**< RecordingDuration, s. */
    std::map<std::string, int, std::less<>> channel_types{}; /**< Channels of channels.tsv by MNE-Python's type (grad, mag, eeg, eog, stim, ...); empty without it. */
    std::vector<std::string> bads{};                         /**< Channels whose status in channels.tsv is "bad". */
    std::optional<int> events{};                             /**< Rows of events.tsv; unset without it. */
    std::optional<bool> digitized{};                         /**< MEG: DigitizedHeadPoints or DigitizedLandmarks of the sidecar; EEG, iEEG: electrodes.tsv with positions. */
    std::string acq_time{};                                  /**< The acq_time of the file in scans.tsv; empty if it is not listed. */
    std::filesystem::path sidecar{};                         /**< The sidecar JSON found; empty for none. */
    std::filesystem::path channels{};                        /**< The channels.tsv found; empty for none. */
    std::filesystem::path events_file{};                     /**< The events.tsv found; empty for none. */
    std::filesystem::path coordsystem{};                     /**< The coordsystem.json found; empty for none. */
    std::filesystem::path electrodes{};                      /**< The electrodes.tsv found; empty for none. */

    /** @return The number of channels channels.tsv lists. @since 3.0.0 */
    [[nodiscard]] int channel_count() const;
};

//=============================================================================================================
/**
 * @brief A BIDS dataset (mne-bids layout: sub-*\/[ses-*\/]\<datatype\>/\*_\<suffix\>.\<ext\>) read without its data
 * files: dataset_description.json, participants.tsv and every recording of MEG, EEG and iEEG with its sidecars.
 *
 * A sidecar is found as BIDS inherits it: the file of the same suffix and extension in the recording's folder whose
 * entities all equal the recording's, the one with the most entities first (so the session's coordsystem.json
 * serves every run). The derived and source data (derivatives/, sourcedata/) and hidden folders are not read, as
 * mne-bids ignores them.
 *
 * @snippet ex_bids/main.cpp bids_dataset_read
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT BIDSDataset
{
public:
    //=========================================================================================================
    /**
     * Reads a dataset.
     *
     * @param[in] root  Its root folder.
     *
     * @return The dataset, or an error: NotFound for a missing folder, InvalidArgument for a folder that is no BIDS
     *         dataset (neither dataset_description.json nor a sub-* folder).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<BIDSDataset> read(const std::filesystem::path& root);

    //=========================================================================================================
    /**
     * @param[in] folder    A folder.
     *
     * @return Whether it is the root of a BIDS dataset: it has dataset_description.json or a sub-* folder.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static bool is_dataset(const std::filesystem::path& folder);

    //=========================================================================================================
    /**
     * The values an entity takes in the file names of a dataset, as mne_bids.get_entity_vals gives them.
     *
     * @param[in] root      The root of the dataset.
     * @param[in] entity    "subject", "session", "task", "acquisition", "run", "processing", "space", "recording",
     *                      "split" or "description".
     *
     * @return The distinct values, sorted; empty for another entity.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<std::string> entity_values(const std::filesystem::path& root, std::string_view entity);

    /** @return The root folder. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& root() const noexcept
    {
        return m_root;
    }

    /** @return What dataset_description.json says; empty fields without it. @since 3.0.0 */
    [[nodiscard]] const BIDSDatasetDescription& description() const noexcept
    {
        return m_description;
    }

    /** @return The rows of participants.tsv; empty without it. @since 3.0.0 */
    [[nodiscard]] const std::vector<BIDSTSVRow>& participants() const noexcept
    {
        return m_participants;
    }

    //=========================================================================================================
    /**
     * @param[in] subject   A subject label, without "sub-".
     *
     * @return Its row of participants.tsv; nullptr if it has none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const BIDSTSVRow* participant(std::string_view subject) const;

    /** @return The recordings in the order of their file paths. @since 3.0.0 */
    [[nodiscard]] const std::vector<BIDSRecording>& recordings() const noexcept
    {
        return m_recordings;
    }

    //=========================================================================================================
    /**
     * Reads what the sidecars of one data file say.
     *
     * @param[in] path  The data file.
     *
     * @return The recording; values without a sidecar unset.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static BIDSRecording read_recording(const BIDSPath& path);

private:
    std::filesystem::path m_root;
    BIDSDatasetDescription m_description;
    std::vector<BIDSTSVRow> m_participants;
    std::vector<BIDSRecording> m_recordings;
};

} // namespace mne

#endif // IO_BIDS_DATASET_H
