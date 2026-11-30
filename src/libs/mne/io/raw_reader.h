//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Interface of the raw-data readers of the file formats (EDF, BrainVision, …) of mne_io.
 *
 * Electrophysiology raw data come in several formats besides FIFF
 * (BrainVision @c .vhdr triplets and @c .edf are by far the most common
 * for iEEG; @c .set and @c .nwb are also permitted in BIDS). @ref
 * mne::RawReader is the polymorphic interface every concrete reader
 * implements so its users (@ref mne::BidsRawData among them) can drive
 * them uniformly: @ref mne::RawReader::open "open" parses the format-specific header,
 * @ref mne::RawReader::info "info" emits a populated @c mne::Info, @ref
 * mne::RawReader::read_raw_segment "read_raw_segment" returns a calibrated @c (n_channels × n_samples)
 * matrix in physical units, and @ref mne::RawReader::to_raw "to_raw" assembles the
 * whole recording into a @c mne::Raw ready to hand to MNE-CPP's
 * filtering / source-localisation stack. @ref mne::RawReader::format_name "format_name" and
 * @ref mne::RawReader::supports_extension "supports_extension" let a caller choose the reader
 * of a file.
 *
 * Readers are owned through @c std::unique_ptr because the concrete
 * readers keep the underlying file open for lazy segment reads.
 */

#ifndef IO_RAW_READER_H
#define IO_RAW_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "io_global.h"

#include <mne/core/info.h>
#include <mne/core/raw.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The RawReader class provides a common interface for reading raw neurophysiology
 *        data from various file formats (EDF, BrainVision, etc.).
 *
 *        Subclasses implement format-specific parsing and expose the data uniformly in the data model of
 *        mne_core (Info, Raw).
 *
 * @snippet ex_bids/main.cpp edf_reader_usage
 */
class IOSHARED_EXPORT RawReader
{
public:
    virtual ~RawReader() = default;

    //=========================================================================================================
    /**
     * @brief Open and parse the file header. Must be called before reading data.
     *
     * @param[in] path   Path to the primary data file.
     *
     * @return True if the file was opened and parsed successfully.
     */
    virtual bool open(const std::filesystem::path& path) = 0;

    /** @return Measurement metadata populated from the native format header. */
    virtual mne::Info info() const = 0;

    //=========================================================================================================
    /**
     * @brief Read a segment of raw data.
     *
     * @param[in] first   First sample index (0-based, inclusive).
     * @param[in] last    Last sample index (0-based, exclusive).
     *
     * @return Matrix of shape (n_channels x n_samples) in SI units; empty for an invalid range.
     */
    virtual Eigen::MatrixXf read_raw_segment(long first, long last) const = 0;

    /** @return Number of samples per channel in the whole recording. */
    virtual long sample_count() const = 0;

    /** @return Sampling frequency in Hz. */
    virtual float sfreq() const = 0;

    /** @return Number of measurement channels (rows returned by read_raw_segment). */
    virtual int channel_count() const = 0;

    /** @return Human-readable format name (e.g. "EDF", "BrainVision"). */
    virtual std::string_view format_name() const = 0;

    //=========================================================================================================
    /**
     * @param[in] extension   File extension including the dot (e.g. ".edf", ".vhdr"), in any letter case.
     *
     * @return True if this reader supports the extension.
     */
    virtual bool supports_extension(std::string_view extension) const = 0;

    /** @return The whole recording as Raw: info, calibrations and sample bounds. */
    mne::Raw to_raw() const
    {
        mne::Raw raw;
        raw.info = info();
        raw.first_samp = 0;
        raw.last_samp = static_cast<int>(sample_count()) - 1;
        raw.cals.resize(static_cast<Eigen::Index>(raw.info.chs.size()));
        for (Eigen::Index i = 0; i < raw.cals.size(); ++i) {
            raw.cals[i] = raw.info.chs[static_cast<std::size_t>(i)].cal;
        }
        return raw;
    }

protected:
    RawReader() = default;
};

} // namespace mne

#endif // IO_RAW_READER_H
