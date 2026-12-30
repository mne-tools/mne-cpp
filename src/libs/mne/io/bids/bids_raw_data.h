//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_raw_data.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Central container for a BIDS raw recording — the BIDS-side analogue of @c mne::Raw, bundling raw signal I/O with every electrophysiology sidecar.
 *
 * @ref mne::BIDSRawData is the top-level object of io/bids: a single
 * @ref mne::BIDSRawData::read "BIDSRawData::read" call walks a @ref mne::BIDSPath, picks the right
 * format reader via @ref mne::BIDSRawData::create_reader "BIDSRawData::create_reader", parses the raw data
 * into a fully-populated @c mne::Raw, and then merges every
 * sidecar BIDS defines for an electrophysiology recording —
 * @c _channels.tsv (channel types, units, bad-channel marking),
 * @c _electrodes.tsv plus @c _coordsystem.json (digitizer points and
 * their reference frame), @c _events.tsv (trigger annotations) and the
 * `_<datatype>.json` sidecar (line frequency, manufacturer, reference
 * electrode, recording type) — into the resulting in-memory record.
 *
 * @ref mne::BIDSRawData::write "BIDSRawData::write" reverses the process: it materialises the
 * `sub-XX/[ses-YY/]<datatype>/` tree, optionally copies the source
 * raw file in, regenerates every TSV/JSON sidecar from the in-memory
 * state, and emits the mandatory @c dataset_description.json at the
 * root. Sidecar fields that are derivable from @c Info (sampling
 * frequency, channel counts) are recomputed on write and applied on
 * read so they cannot drift; only fields that carry information not
 * already present in @c Info are stored as explicit members. The
 * class is move-only because the embedded reader owns the open file
 * handle of the raw recording.
 */

#ifndef IO_BIDS_RAW_DATA_H
#define IO_BIDS_RAW_DATA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "bids_event.h"
#include "bids_electrode.h"
#include "bids_coordinate_system.h"
#include "bids_path.h"
#include <mne/io/raw_reader.h>
#include <mne/core/raw.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <filesystem>
#include <map>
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
 * @brief Central container for a BIDS raw dataset, bundling electrophysiological
 *        data with all associated sidecar metadata.
 *
 * BIDSRawData is the primary data object of io/bids, analogous to
 * Raw for the FIFF library.  It owns both the data and the I/O logic:
 *
 * - **read()** — static factory that loads a BIDS dataset from disk.
 * - **write()** — member that writes the current dataset to a BIDS directory.
 *
 * Sidecar and coordinate-system fields that are derivable from Info
 * (sampling frequency, channel counts) are computed on write and applied to
 * Info on read.  Only fields carrying independent information are stored
 * as explicit members.
 *
 * @snippet ex_bids/main.cpp bids_raw_data_read
 *
 * @snippet ex_bids/main.cpp bids_raw_data_write
 */
class IOSHARED_EXPORT BIDSRawData
{
public:
    //=========================================================================================================
    /**
     * @brief Options controlling how write() operates.
     */
    struct WriteOptions
    {
        bool overwrite{false};   /**< Overwrite existing files if true. */
        bool copyData{true};     /**< Copy the raw data file into the BIDS directory.
                                         If false, only sidecars are written. */
        std::string datasetName; /**< Name for dataset_description.json (defaults to "[Unspecified]"). */
    };

    //=========================================================================================================
    /**
     * Default constructor. Creates an empty, invalid BIDSRawData.
     */
    BIDSRawData() = default;

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~BIDSRawData() = default;

    // Move-only: the reader holds exclusive ownership of the open file.
    BIDSRawData(BIDSRawData&& other) noexcept;
    BIDSRawData& operator=(BIDSRawData&& other) noexcept;
    BIDSRawData(const BIDSRawData&) = delete;
    BIDSRawData& operator=(const BIDSRawData&) = delete;

    //=========================================================================================================
    // I/O — read
    //=========================================================================================================

    /**
     * @brief Read a BIDS dataset from disk.
     *
     * Static factory that orchestrates reading of:
     * 1. Raw data file via the appropriate format reader (EDF, BrainVision, …)
     * 2. *_channels.tsv  → channel types, units, bad-channel marking
     * 3. *_electrodes.tsv + *_coordsystem.json → digitization points
     * 4. *_events.tsv  → event annotations
     * 5. *_{datatype}.json → line frequency and recording metadata
     *
     * The BIDSPath must have at minimum: root, subject, datatype, suffix, extension.
     *
     * @param[in] bidsPath  Fully specified BIDSPath pointing to the raw data file.
     *
     * @return Populated BIDSRawData.  Check is_valid() to determine success.
     */
    static BIDSRawData read(const BIDSPath& bidsPath);

    //=========================================================================================================
    // I/O — write
    //=========================================================================================================

    /**
     * @brief Write this dataset to a BIDS-compliant directory.
     *
     * Orchestrates writing of:
     * 1. Directory structure: root/sub-XX/[ses-YY/]&lt;datatype&gt;/
     * 2. Raw data file — copies the source file into the BIDS directory
     * 3. *_channels.tsv
     * 4. *_electrodes.tsv + *_coordsystem.json
     * 5. *_events.tsv
     * 6. *_{datatype}.json  (iEEG sidecar)
     * 7. participants.tsv (the subject) and the session's *_scans.tsv (the file and its acquisition time), as
     *    mne-bids writes them; MEG channels are typed by their coil in channels.tsv (MEGGRADPLANAR, MEGMAG, ...)
     * 8. dataset_description.json
     *
     * Unless coordinateSystem is supplied, MEG uses ElektaNeuromag for FIFF recordings with Neuromag
     * coils and Other for unrecognized systems, both in metres. Head digitizers do not define the MEG frame.
     *
     * @param[in] bidsPath   Target BIDSPath (root, subject, task, datatype, suffix, extension).
     * @param[in] sourcePath Path to the original raw data file to copy.
     *                       If empty, the raw data file is not copied.
     * @param[in] options    Write options (overwrite, dataset name, etc.).
     *
     * @return BIDSPath of the written data file, or empty BIDSPath on failure.
     */
    BIDSPath write(const BIDSPath& bidsPath,
                   const std::filesystem::path& sourcePath,
                   const WriteOptions& options) const;

    /**
     * @brief Convenience overload — write with default options.
     *
     * @param[in] bidsPath   Target BIDSPath (root, subject, task, datatype, suffix, extension).
     * @param[in] sourcePath Path to the original raw data file to copy; if empty, it is not copied.
     *
     * @return BIDSPath of the written data file, or empty BIDSPath on failure.
     */
    inline BIDSPath write(const BIDSPath& bidsPath,
                          const std::filesystem::path& sourcePath = {}) const
    {
        return write(bidsPath, sourcePath, WriteOptions());
    }

    //=========================================================================================================
    // Query
    //=========================================================================================================

    /**
     * @brief Returns true if the data was loaded successfully.
     *
     * @return True if the data is valid, false otherwise.
     */
    bool is_valid() const
    {
        return m_bIsValid;
    }

    /**
     * @brief Marks the data as valid or invalid.
     *
     * @param[in] bValid True to mark the data as valid, false to mark it invalid.
     */
    void set_valid(bool bValid)
    {
        m_bIsValid = bValid;
    }

    /**
     * @brief Clears all data members and resets to invalid state.
     */
    void clear();

    //=========================================================================================================
    // Static helpers
    //=========================================================================================================

    /**
     * @brief Create the appropriate format reader for a given file extension.
     *
     * @param[in] sExtension  File extension including dot (e.g. ".vhdr", ".edf").
     *
     * @return Shared pointer to the reader, or nullptr if unsupported.
     */
    static std::unique_ptr<RawReader> create_reader(std::string_view sExtension);

    //=========================================================================================================
    // Core data members (public, following mne-cpp convention)
    //=========================================================================================================

    mne::Raw raw;                          /**< Raw data with fully populated Info. */
    std::vector<BIDSEvent> events;         /**< Events from *_events.tsv. */
    std::map<std::string, int> eventIdMap; /**< trial_type string → numeric value mapping. */
    std::vector<BIDSElectrode> electrodes; /**< Electrode positions from *_electrodes.tsv. */
    BIDSCoordinateSystem coordinateSystem; /**< Coordinate system from *_coordsystem.json. */
    std::unique_ptr<RawReader> reader;     /**< The underlying format reader (keeps file open). */

    //=========================================================================================================
    // iEEG sidecar metadata (integrated from *_{datatype}.json)
    // Fields derivable from Info (sfreq, channel counts) are omitted —
    // they are computed on write and applied on read.
    //=========================================================================================================

    std::string ieegReference;         /**< Reference electrode name (RECOMMENDED). */
    std::string taskDescription;       /**< Task description (OPTIONAL). */
    std::string manufacturer;          /**< Amplifier manufacturer (RECOMMENDED). */
    std::string manufacturerModelName; /**< Amplifier model (RECOMMENDED). */
    std::string softwareVersions;      /**< Recording software versions (RECOMMENDED). */
    std::string recordingType;         /**< "continuous", "epoched", or "discontinuous" (RECOMMENDED). */

private:
    bool m_bIsValid{false}; /**< True if the data was loaded successfully. */
};

} // namespace mne

#endif // IO_BIDS_RAW_DATA_H
