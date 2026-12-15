//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eeglab_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_raw_eeglab() and read_epochs_eeglab(): EEGLAB .set files in MATLAB v7.3 format, as MNE-Python's
 *           readers (TASK 29, T29.3).
 */

#ifndef IO_EEGLAB_EEGLAB_READER_H
#define IO_EEGLAB_EEGLAB_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_reader.h>

#include <mne/base/error.h>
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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** How read_raw_eeglab() and read_epochs_eeglab() set up the channels, as the options of MNE-Python's readers. @since 3.0.0 */
struct IOSHARED_EXPORT EEGLABOptions
{
    std::vector<std::string> eog;      /**< Channels to make EOG channels (MNE-Python's eog=[...]). */
    bool eogAuto = false;              /**< Make the channels whose names contain EOG or EYE EOG channels (eog="auto"). */
    std::string montageUnits = "auto"; /**< Unit of the channel positions: "m", "dm", "cm", "mm" or "auto" (from the head radius). */
};

/** The epochs of an EEGLAB file, as mne.read_epochs_eeglab gives them. @since 3.0.0 */
struct IOSHARED_EXPORT EEGLABEpochs
{
    Info info;                                        /**< The channels, sfreq and positions. */
    Epochs epochs;                                    /**< One epoch per trial (channels x times, in V). */
    Eigen::MatrixXi events;                           /**< Sample, previous event id and event id of each epoch. */
    std::vector<std::pair<std::string, int>> eventId; /**< Event names (several joined with "/") and their ids. */
    Eigen::RowVectorXd times;                         /**< Time of each sample of an epoch in s. */
};

//=============================================================================================================
/**
 * Reads EEGLAB .set files saved in MATLAB v7.3 format (HDF5; EEGLAB uses it for large data sets), as
 * mne.io.read_raw_eeglab: the channels of EEG.chanlocs (labels, type, positions X, Y, Z turned into MNE-Python's
 * head frame as (-Y, X, Z) and scaled by montageUnits), cal 1e-6 (EEGLAB stores µV), the data of EEG.data or of
 * the .fdt file it names, and the events of EEG.event as annotations. Older .set files (MAT v5 to v7) give
 * Unsupported.
 *
 * @brief Raw data of EEGLAB .set files in MATLAB v7.3 format.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT EEGLABReader : public RawReader
{
public:
    EEGLABReader();
    ~EEGLABReader() override;

    bool open(const std::filesystem::path& path) override;
    mne::Info info() const override;
    Eigen::MatrixXf read_raw_segment(long first, long last) const override;
    Eigen::MatrixXd read_raw_segment_double(long first, long last) const override;
    long sample_count() const override;
    float sfreq() const override;
    int channel_count() const override;
    std::string_view format_name() const override;
    bool supports_extension(std::string_view extension) const override;

    /**
     * @param[in] path      The .set file.
     * @param[in] options   EOG channels and the unit of the positions.
     * @return Nothing, or why the file cannot be read.
     */
    Expected<void> load(const std::filesystem::path& path, const EEGLABOptions& options);

    /** @return The events of the file as annotations (onsets from the first sample). */
    const Annotations& annotations() const
    {
        return m_annotations;
    }

private:
    Info m_info;
    Annotations m_annotations;
    Eigen::MatrixXd m_data;      // the data in the .set file (V), or empty
    std::filesystem::path m_fdt; // the .fdt file, or empty
    long m_samples = 0;
    bool m_loaded = false;
};

//=============================================================================================================
/**
 * Opens an EEGLAB .set file in MATLAB v7.3 format, like mne.io.read_raw_eeglab(path, preload=False).
 *
 * @param[in] path      The .set file (its .fdt next to it).
 * @param[in] options   EOG channels and the unit of the positions.
 *
 * @return The raw data with its annotations; Unsupported for MAT-files before v7.3 and for epoched files.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_eeglab(const std::filesystem::path& path, const EEGLABOptions& options = {});

/**
 * Reads the epochs of an EEGLAB .set file in MATLAB v7.3 format, like mne.read_epochs_eeglab(path): the events
 * from EEG.epoch and EEG.event (several events of an epoch joined with "/", the latency of the first), event ids
 * in the order the names appear, tmin from EEG.xmin.
 *
 * @param[in] path      The .set file (its .fdt next to it).
 * @param[in] options   EOG channels and the unit of the positions.
 *
 * @return The epochs; Unsupported for MAT-files before v7.3, InvalidArgument for a file of one trial.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<EEGLABEpochs> read_epochs_eeglab(const std::filesystem::path& path, const EEGLABOptions& options = {});

} // namespace mne

#endif // IO_EEGLAB_EEGLAB_READER_H
