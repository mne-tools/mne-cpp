//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     snirf_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_raw_snirf() and write_raw_snirf(): fNIRS recordings in SNIRF files (HDF5), as MNE-Python's
 *           read_raw_snirf and MNE-NIRS's write_raw_snirf (TASK 29, T29.3).
 */

#ifndef IO_SNIRF_SNIRF_READER_H
#define IO_SNIRF_SNIRF_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_reader.h>

#include <mne/base/error.h>
#include <mne/core/annotations.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class HDF5File;

//=============================================================================================================
/**
 * Reads continuous-wave, time-domain and processed (optical density, HbO, HbR) fNIRS data of SNIRF files as
 * mne.io.read_raw_snirf: the channels of the measurement lists of data1 ("S1_D2 760", "S1_D2 hbo", ...) with
 * their kinds, coil types and calibrations (the dataUnit), the source and detector positions in loc (scaled
 * by LengthUnit), the wavelength, time delay or moment order in loc[9] and loc[10], the coordinate frame
 * (MNE_coordFrame, head for Gowerlabs), the landmarks or MNE-Python's fsaverage fiducials and channel midpoints
 * as digitization points, the measurement date, the sampling rate from the time stamps and the stimuli as
 * annotations. Only the first data block is read, as MNE-Python does.
 *
 * Landmarks are scaled by LengthUnit as the optodes; MNE-Python 1.13 divides them by it (landmarks in mm end up
 * 10^6 times too far away).
 *
 * @brief Raw fNIRS data of SNIRF files.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT SNIRFReader : public RawReader
{
public:
    SNIRFReader();
    ~SNIRFReader() override;

    bool open(const std::filesystem::path& path) override;
    mne::Info info() const override;
    Eigen::MatrixXf read_raw_segment(long first, long last) const override;
    Eigen::MatrixXd read_raw_segment_double(long first, long last) const override;
    long sample_count() const override;
    float sfreq() const override;
    int channel_count() const override;
    std::string_view format_name() const override;
    bool supports_extension(std::string_view extension) const override;

    /** @param[in] path   The .snirf file. @return Nothing, or why the file cannot be read. */
    Expected<void> load(const std::filesystem::path& path);

    /** @return The stimuli of the file as annotations (onsets from the first sample). */
    const Annotations& annotations() const
    {
        return m_annotations;
    }

    /** @return The sampling rate in double precision (Info keeps it in single precision). */
    double sampling_rate() const
    {
        return m_sfreq;
    }

private:
    Info m_info;
    Annotations m_annotations;
    std::filesystem::path m_path;
    std::shared_ptr<const HDF5File> m_file;
    std::vector<double> m_cals;
    double m_sfreq = 0.0;
    long m_samples = 0;
    bool m_loaded = false;
};

//=============================================================================================================
/**
 * Opens a SNIRF file, like mne.io.read_raw_snirf(path, preload=False).
 *
 * @param[in] path   The .snirf file.
 *
 * @return The raw data with its annotations; Unsupported for data types MNE-Python does not read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_snirf(const std::filesystem::path& path);

/**
 * Writes fNIRS raw data as mne_nirs.io.write_raw_snirf does (SNIRF 1.1, one data block in SI units, LengthUnit
 * m, the optode positions of loc, the digitization points as landmarks, one stimulus per annotation
 * description), so that mne.io.read_raw_snirf reads the same channels, positions, data and annotations.
 *
 * @param[in] path   The .snirf file (replaced if it exists).
 * @param[in] raw    Raw data whose channels are all continuous-wave amplitude or optical density, or HbO and
 *                   HbR, named "S<source>_D<detector> <wavelength or type>". Sources and detectors are numbered
 *                   by their place among the distinct ones, as MNE-NIRS does.
 * @param[in] sfreq  The sampling rate of the time stamps in double precision (SNIRFReader::sampling_rate());
 *                   0 for raw.info.sfreq, which Info keeps in single precision.
 *
 * @return Nothing, or InvalidArgument for other channels or names.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_raw_snirf(const std::filesystem::path& path, const Raw& raw, double sfreq = 0.0);

} // namespace mne

#endif // IO_SNIRF_SNIRF_READER_H
