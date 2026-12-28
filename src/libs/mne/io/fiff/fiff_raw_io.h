//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_raw_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing raw data in FIFF files, as mne.io.read_raw_fif and Raw.save.
 *
 * read_raw_fif() gives the raw data of mne_core a @ref mne::FIFFRawSource, which reads segments from the data
 * buffers of the file on demand.
 */

#ifndef IO_FIFF_RAW_IO_H
#define IO_FIFF_RAW_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "fiff_raw_dir.h"
#include "fiff_stream.h"
#include "fiff_types.h"
#include <mne/base/byte_stream.h>
#include <mne/base/error.h>
#include <mne/core/raw.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The data buffers of a FIFF file that raw data reads its segments from.
 *
 * Holds the stream of the file and the directory of its FIFF_DATA_BUFFER tags and skips, so a segment read
 * jumps straight to the buffers that cover it.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT FIFFRawSource : public RawSource
{
public:
    //=========================================================================================================
    /**
     * Reads a segment from the data buffers of the file, calibrated, compensated and projected as the raw data
     * prescribes.
     *
     * @param[in] raw          The raw data.
     * @param[out] data        The data matrix (channels x samples).
     * @param[out] times       Acquisition time in seconds (1 x samples), absolute sample number divided by sfreq.
     * @param[out] multSegment The multiplication matrix used (compensator, projection, calibration).
     * @param[in] from         First sample to include; -1 for the first sample of the data.
     * @param[in] to           Last sample to include; -1 for the last sample of the data.
     * @param[in] sel          Channel selection; empty for all channels.
     * @param[in] do_debug     Print diagnostic output while reading.
     *
     * @return Whether the segment could be read.
     */
    bool read_segment(const Raw& raw,
                      Eigen::MatrixXd& data,
                      Eigen::MatrixXd& times,
                      Eigen::SparseMatrix<double>& multSegment,
                      fiff_int_t from,
                      fiff_int_t to,
                      const Eigen::RowVectorXi& sel,
                      bool do_debug) const override;

    std::unique_ptr<FIFFStream> file; /**< The FIFF file, closed between reads. */
    std::vector<FIFFRawDir> rawdir;   /**< The data buffers and skips, in sample order. */
};

//=============================================================================================================
/**
 * Opens a raw FIFF file, like mne.io.read_raw_fif(path, preload=False): reads the measurement info
 * and the directory of data buffers, and keeps the file for reading segments.
 *
 * @param[in] path              The raw data file.
 * @param[in] allow_maxshield   Accept unprocessed Internal Active Shielding (MaxShield) data.
 *
 * @return The raw data, or why the file cannot be read: Io if it cannot be opened, NotFound if it
 *         holds no raw data, Format if it is damaged or holds MaxShield data that is not allowed.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_fif(const std::filesystem::path& path, bool allow_maxshield = false);


//=============================================================================================================
/**
 * Opens raw FIFF data held in bytes that are not a file, e.g. in memory, like read_raw_fif(path).
 *
 * @param[in] bytes             The raw data; kept for reading segments.
 * @param[in] allow_maxshield   Accept unprocessed Internal Active Shielding (MaxShield) data.
 *
 * @return The raw data, or why it cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_fif(std::unique_ptr<mne::ByteStream> bytes, bool allow_maxshield = false);


//=============================================================================================================
/**
 * @param[in] raw   Raw data.
 *
 * @return The FIFF source of the raw data, or nullptr if it was not read from a FIFF file.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT FIFFRawSource* fiff_raw_source(Raw& raw);

//=============================================================================================================
/**
 * @param[in] raw   Raw data.
 *
 * @return The FIFF source of the raw data, or nullptr if it was not read from a FIFF file.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT const FIFFRawSource* fiff_raw_source(const Raw& raw);

//=============================================================================================================
/**
 * Save raw data to a FIFF file, optionally with decimation and channel picking, with every annotation of the
 * recording as raw.save writes them (mne.io.read_raw_fif crops them to the data written). Ported from save.c (MNE-C).
 *
 * @param[in] path      The file to write.
 * @param[in] raw       The raw data.
 * @param[in] picks     Channel indices to include (empty = all channels).
 * @param[in] decim     Decimation factor (1 = no decimation).
 * @param[in] from      First sample to save (-1 = from start of raw data).
 * @param[in] to        Last sample to save (-1 = to end of raw data).
 *
 * @return true on success.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT bool write_raw_fif(const std::filesystem::path& path,
                                   const Raw& raw,
                                   const Eigen::RowVectorXi& picks = Eigen::RowVectorXi(),
                                   int decim = 1,
                                   int from = -1,
                                   int to = -1);

//=============================================================================================================
/**
 * Writes a recording held in memory to a FIFF file as raw.save(fname, fmt="single") of a preloaded Raw: the
 * measurement info (its projectors as they are), FIFF_FIRST_SAMPLE and the data in buffers of 2000 samples, in
 * single precision divided by each channel's calibration, and the annotations as raw.save writes raw.annotations.
 *
 * @param[in] path         The file to write.
 * @param[in] info         The measurement info of @p data.
 * @param[in] first_samp   The first sample of the recording.
 * @param[in] data         The recording, one row per channel of @p info, in SI units.
 * @param[in] annotations  As Raw::annotations: onsets in acquisition time (from first_samp / sfreq). @since 3.0.0
 *
 * @return Nothing, or why the file was not written (rows that are not the channels, the file not writable).
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<void> save_raw(const std::filesystem::path& path, const Info& info, int first_samp, const Eigen::MatrixXd& data, const Annotations& annotations = {});

} // namespace mne

#endif // IO_FIFF_RAW_IO_H
