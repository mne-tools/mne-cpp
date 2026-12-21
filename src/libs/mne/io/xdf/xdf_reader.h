//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     xdf_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    XDFReader and read_raw_xdf(): the streams of XDF files (LSL's LabRecorder, MNE-CPP's XDFWriter).
 *
 * An XDF file holds several streams at their own rates, each with its LSL description, its samples with time stamps
 * and its clock offsets. XDFReader parses every chunk (a file cut off by a crash up to its last complete chunk),
 * deduces the time stamps a Samples chunk leaves out from the nominal rate, and corrects each stream's time stamps
 * by a straight line fitted to its clock offsets, as pyxdf.load_xdf(synchronize_clocks=True) does without jitter
 * removal. As a RawReader it reads one stream with a nominal rate and numeric samples, by default the first:
 * channels from the description (label, unit, type; voltages in microvolts, millivolts or volts become volts, HbO
 * and HbR fNIRS channels, Stim channels), sampling rate the nominal rate, the measurement date that of the file
 * header. The string streams (LSL marker streams) become its annotations, at their time stamps relative to the first
 * sample of the stream read; a marker stream of the channels "description" and "duration" (as XDFWriter writes
 * annotations) gives durations too.
 */

#ifndef IO_XDF_READER_H
#define IO_XDF_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_reader.h>
#include <mne/core/annotations.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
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
 * @brief One stream of an XDF file, as its header and footer describe it.
 *
 * @snippet ex_acq_record/main.cpp xdf_reader_usage
 *
 * @since 3.0.0
 */
struct XDFStreamInfo
{
    std::uint32_t id = 0;         /**< Stream id of the file. */
    std::string name;             /**< LSL name. */
    std::string type;             /**< LSL type (EEG, NIRS, Markers, ...). */
    std::string channelFormat;    /**< float32, double64, int8, int16, int32, int64 or string. */
    std::size_t channelCount = 0; /**< Channels. */
    double nominalSrate = 0.0;    /**< Nominal sampling rate in Hz; 0 for irregular streams. */
    std::uint64_t samples = 0;    /**< Samples read. */
    std::size_t clockOffsets = 0; /**< ClockOffset chunks read. */
};

//=============================================================================================================
/**
 * @brief Reads the streams of an XDF file; see the file description.
 *
 * @snippet ex_acq_record/main.cpp xdf_reader_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT XDFReader : public RawReader
{
public:
    XDFReader();
    ~XDFReader() override;
    XDFReader(const XDFReader&) = delete;
    XDFReader& operator=(const XDFReader&) = delete;

    /** @copydoc RawReader::open */
    bool open(const std::filesystem::path& path) override;
    /** @copydoc RawReader::info */
    mne::Info info() const override;
    /** @copydoc RawReader::read_raw_segment */
    Eigen::MatrixXf read_raw_segment(long first, long last) const override;
    /** @copydoc RawReader::read_raw_segment_double */
    Eigen::MatrixXd read_raw_segment_double(long first, long last) const override;
    /** @copydoc RawReader::sample_count */
    long sample_count() const override;
    /** @copydoc RawReader::sfreq */
    float sfreq() const override;
    /** @copydoc RawReader::channel_count */
    int channel_count() const override;
    /** @copydoc RawReader::format_name */
    std::string_view format_name() const override;
    /** @copydoc RawReader::supports_extension */
    bool supports_extension(std::string_view extension) const override;

    /** @return Every stream of the file, in the order of their headers. */
    const std::vector<XDFStreamInfo>& streams() const;

    //=========================================================================================================
    /**
     * Selects the stream that info() and read_raw_segment() read.
     *
     * @param[in] index   Index into streams() of a stream with a nominal rate and numeric samples.
     *
     * @return Whether there is such a stream.
     */
    bool select_stream(std::size_t index);

    //=========================================================================================================
    /**
     * Selects the first stream of a name or type, as select_stream(std::size_t).
     *
     * @param[in] nameOrType   LSL name, or else LSL type.
     *
     * @return Whether there is such a stream.
     */
    bool select_stream(std::string_view nameOrType);

    /** @return The index into streams() of the stream read. */
    std::size_t selected() const;

    /**
     * @param[in] index   Index into streams().
     * @return Each sample's time in seconds, corrected by the stream's clock offsets.
     */
    std::vector<double> time_stamps(std::size_t index) const;

    /**
     * @param[in] index   Index of a string stream in streams().
     * @return The values sample after sample, channel after channel.
     */
    std::vector<std::string> strings(std::size_t index) const;

    /** @return The marker streams as annotations of the stream read: onsets from its first sample, in seconds. */
    Annotations annotations() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_pImpl;
};

//=============================================================================================================
/**
 * Opens one stream of an XDF file as raw data, with the file's marker streams as annotations.
 *
 * @param[in] path     The .xdf file.
 * @param[in] stream   The LSL name or type of the stream; empty for the first stream with a nominal rate and numbers.
 *
 * @return The raw data, or Io, Format, NotFound (no such stream).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_xdf(const std::filesystem::path& path, std::string_view stream = {});

} // namespace mne

#endif // IO_XDF_READER_H
