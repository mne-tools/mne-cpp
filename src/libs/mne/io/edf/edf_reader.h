//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     edf_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>
 * @since    2.1.0
 * @date     March 2019
 * @brief    @ref mne::RawReader implementation for European Data Format (EDF / EDF+) and BioSemi BDF files.
 *
 * EDF stores a recording as a fixed-size ASCII header followed by a
 * stream of @c duration_seconds-long "data records"; inside each
 * record the channels appear in order, with each channel contributing
 * @c samples_per_record little-endian @c int16 samples (24-bit integers
 * in a @c .bdf file). The header
 * additionally lists per-channel physical / digital min / max which
 * @ref mne::EDFReader uses to derive the affine calibration that
 * converts the on-disk integers back into the channel's physical unit
 * (volts, microvolts, degrees Celsius, …).
 *
 * The same parser feeds @ref mne::BIDSRawData and the @c mne_edf2fiff
 * converter. Each channel is scaled from its physical dimension
 * (µV, mV) into SI units, as in mne read_raw_edf, so voltages emerge
 * in volts, matching the MNE-CPP @c mne_io convention. A "Status" or
 * "Trigger" channel keeps the low 17 bits of its value (raw for BDF),
 * as in mne read_raw_edf / read_raw_bdf.
 *
 * Format reference: Kemp & Olivan, "European data format 'plus'
 * (EDF+)", Clin. Neurophysiol. 114 (2003) 1755–1761; spec at
 * https://www.edfplus.info/specs/edf.html.
 */

#ifndef IO_EDF_READER_H
#define IO_EDF_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_reader.h>
#include <mne/core/annotations.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class FileByteStream;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Channel-level metadata from the EDF header.
 *
 * @snippet ex_bids/main.cpp edf_channel_info
 */
struct IOSHARED_EXPORT EDFChannelInfo
{
    int channelNumber{-1};
    std::string label;             /**< Signal label, Latin-1 bytes as stored. */
    std::string transducerType;    /**< Transducer type. */
    std::string physicalDimension; /**< Physical dimension (e.g. "uV"), Latin-1 bytes as stored. */
    std::string prefiltering;      /**< Prefiltering description. */
    double physicalMin{0.0};       /**< Physical minimum (in double precision, as MNE-Python reads it). */
    double physicalMax{0.0};       /**< Physical maximum. */
    long digitalMin{0};
    long digitalMax{0};
    long samplesPerRecord{0};
    long sampleCount{0};
    float frequency{0.0f};
    bool isMeasurement{false};

    /** @return The FIFF channel description: kind from the label, volts for voltage dimensions. */
    mne::ChannelInfo to_channel_info() const;

    /** @return Factor from the physical dimension to SI (µV/uV 1e-6, mV 1e-3, otherwise 1; 1 for a "Status"/"Trigger" stim channel), as in mne read_raw_edf. */
    double to_si() const;
};

//=============================================================================================================
/**
 * @brief The EDFReader reads European Data Format (EDF/EDF+) files and exposes them through
 *        the RawReader interface.
 *
 *        EDF stores data as 16-bit (BDF: 24-bit) little-endian integers in fixed-duration
 *        "data records", with channels interleaved within each record. As mne.io.read_raw_edf(preload=True), every
 *        signal but the annotation signals is a channel at the highest sampling rate of a data channel: signals
 *        sampled lower are upsampled with mne.filter.resample (FFT, no padding) over the segment read, stimulus
 *        signals are held; the band comes from the "HP:"/"LP:" prefiltering fields (else 0 Hz to Nyquist).
 *
 * @snippet ex_bids/main.cpp edf_reader_usage
 */
class IOSHARED_EXPORT EDFReader : public RawReader
{
public:
    EDFReader();
    ~EDFReader() override;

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
     * @return The annotations of the EDF+/BDF+ annotation signals ("EDF Annotations", "BDF Annotations"), as
     *         mne.io.read_raw_edf sets them: onsets of the time-stamped annotation lists from the start of the first
     *         data record, "description@@channel" as an annotation of that channel, cropped to the recording.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Annotations annotations() const;

    /** @return Infos for every signal in the EDF header, including annotation/extra channels. */
    const std::vector<EDFChannelInfo>& all_channel_infos() const;

    /** @return Infos for the measurement channels only (every signal but the annotation signals), in channel order. */
    const std::vector<EDFChannelInfo>& measurement_channel_infos() const;

private:
    bool parse_header();

    /**
     * The recording start in UTC, as MNE-Python reads it: the EDF+ "Startdate dd-MMM-yyyy" recording field
     * when present, else the "dd.mm.yy" header date with years 85-99 in 1985-1999 and 00-84 in 2000-2084,
     * plus the "hh.mm.ss" header time. Empty when no valid date is found.
     */
    static std::optional<std::chrono::sys_time<std::chrono::microseconds>> parse_start_date(std::string_view recordingId,
                                                                                            std::string_view startDate,
                                                                                            std::string_view startTime);

    std::optional<std::chrono::sys_time<std::chrono::microseconds>> m_measDate;
    long m_numBytesInHeader{0};
    long m_numDataRecords{0};
    long m_numBytesPerDataRecord{0};

    std::vector<EDFChannelInfo> m_allChannels;
    std::vector<EDFChannelInfo> m_measChannels;
    long m_samplesPerRecord{0}; /**< Samples per record at the sampling rate of the recording (the highest of a data channel). */
    float m_recordDuration{0.0f};

    std::unique_ptr<mne::FileByteStream> m_file;
    int m_bytesPerSample{2}; // 3 for BDF
};

//=============================================================================================================
/**
 * Opens an EDF or EDF+ file, like mne.io.read_raw_edf(path, preload=False): reads the header and keeps the
 * file for reading segments through a @ref mne::RawReaderSource.
 *
 * @param[in] path   The EDF file; its extension must be .edf (in any letter case), as in MNE-Python.
 *
 * @return The raw data, or why the file cannot be read: Io if it does not exist, Format if it is not an
 *         EDF file.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_edf(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Opens a BDF (BioSemi 24-bit) file, like mne.io.read_raw_bdf(path, preload=False).
 *
 * @param[in] path   The BDF file; its extension must be .bdf (in any letter case), as in MNE-Python.
 *
 * @return The raw data, or why the file cannot be read: Io if it does not exist, Format if it is not a
 *         BDF file.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_bdf(const std::filesystem::path& path);

} // namespace mne

#endif // IO_EDF_READER_H
