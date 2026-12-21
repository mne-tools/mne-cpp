//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Interface of the raw-data readers of the file formats (EDF, BrainVision, …) of mne_io, and read_raw().
 *
 * Electrophysiology raw data come in several formats besides FIFF
 * (BrainVision @c .vhdr triplets and @c .edf are by far the most common
 * for iEEG; @c .set and @c .nwb are also permitted in BIDS). @ref
 * mne::RawReader is the polymorphic interface every concrete reader
 * implements so its users (@ref mne::BIDSRawData among them) can drive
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
 * readers keep the underlying file open for lazy segment reads. @ref
 * mne::open_raw "open_raw" hands an opened reader to a @c mne::Raw as its @ref mne::RawReaderSource, so
 * @c Raw::read_raw_segment reads the format as it reads FIFF; @c read_raw_edf, @c read_raw_brainvision and
 * @c read_raw use it. @ref mne::read_raw "read_raw" chooses the reader from the extension of the file, as
 * mne.io.read_raw does.
 */

#ifndef IO_RAW_READER_H
#define IO_RAW_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "io_global.h"
#include <mne/base/error.h>

#include <mne/core/info.h>
#include <mne/core/raw.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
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

    //=========================================================================================================
    /**
     * Read a segment of raw data in double precision, which RawReaderSource gives its callers. Formats that store
     * doubles, or whose scaling to SI units MNE-Python does in double precision (EEGLAB, SNIRF), override it so the
     * values are MNE-Python's; the default widens read_raw_segment().
     *
     * @param[in] first   First sample index (0-based, inclusive).
     * @param[in] last    Last sample index (0-based, exclusive).
     *
     * @return Matrix of shape (n_channels x n_samples) in SI units; empty for an invalid range.
     *
     * @since 3.0.0
     */
    virtual Eigen::MatrixXd read_raw_segment_double(long first, long last) const
    {
        return read_raw_segment(first, last).cast<double>();
    }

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

//=============================================================================================================
/**
 * @brief The source of raw data read by a @ref mne::RawReader; Raw::read_raw_segment() reads its segments from
 *        the reader, in physical units, and applies the compensator and the projector of the raw data.
 *
 * @snippet ex_bids/main.cpp read_raw_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT RawReaderSource : public RawSource
{
public:
    //=========================================================================================================
    /**
     * @param[in] reader   An opened reader; the source owns it and keeps its file open.
     */
    explicit RawReaderSource(std::unique_ptr<RawReader> reader);

    /** @return The reader the segments are read from. */
    const RawReader& reader() const
    {
        return *m_reader;
    }

    //=========================================================================================================
    /**
     * Reads a segment from the reader. The reader returns physical units, so the multiplication matrix holds
     * only the compensator and the projector of the raw data (the identity if neither is set); the
     * calibrations of the raw data are not applied again.
     *
     * @param[in] raw          The raw data the source belongs to.
     * @param[out] data        The data matrix (channels x samples).
     * @param[out] times       The time values corresponding to the samples.
     * @param[out] multSegment The multiplication matrix used (compensator and projection).
     * @param[in] from         First sample to include; -1 for the first sample of the data.
     * @param[in] to           Last sample to include; -1 for the last sample of the data.
     * @param[in] sel          Channel selection; empty for all channels.
     * @param[in] do_debug     Unused; the readers have no diagnostic output.
     *
     * @return Whether the segment could be read.
     */
    bool read_segment(const Raw& raw,
                      Eigen::MatrixXd& data,
                      Eigen::MatrixXd& times,
                      Eigen::SparseMatrix<double>& multSegment,
                      std::int32_t from,
                      std::int32_t to,
                      const Eigen::RowVectorXi& sel,
                      bool do_debug) const override;

private:
    std::unique_ptr<RawReader> m_reader; /**< The opened reader. */
};

//=============================================================================================================
/**
 * Opens a file with a reader and returns its raw data, read lazily through a @ref mne::RawReaderSource.
 *
 * @param[in] reader   The reader of the format of the file.
 * @param[in] path     The file.
 *
 * @return The raw data, or why the file cannot be read: Io if it does not exist, Format if the reader
 *         cannot parse it.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> open_raw(std::unique_ptr<RawReader> reader, const std::filesystem::path& path);

//=============================================================================================================
/**
 * Opens raw data in any format of mne_io, like mne.io.read_raw(path, preload=False): the reader is chosen
 * from the extension of the file name (in any letter case):
 *
 * | Extension         | Reader                   |
 * |-------------------|--------------------------|
 * | .fif              | read_raw_fif()           |
 * | .edf              | read_raw_edf()           |
 * | .bdf              | read_raw_bdf()           |
 * | .vhdr, .ahdr      | read_raw_brainvision()   |
 * | .dat              | read_raw_bci2k()         |
 * | .set              | read_raw_eeglab()        |
 * | .snirf            | read_raw_snirf()         |
 * | .mefd (directory) | read_raw_mef()           |
 * | .xdf              | read_raw_xdf()           |
 *
 * @param[in] path   The raw data file (for BrainVision its header file).
 *
 * @return The raw data, or why the file cannot be read: Format if the extension is not supported, else the
 *         error of the reader.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw(const std::filesystem::path& path);

} // namespace mne

#endif // IO_RAW_READER_H
