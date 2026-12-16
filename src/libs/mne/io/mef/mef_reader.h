//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mef_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MEFReader and read_raw_mef(): MEF 3.0 sessions (Multiscale Electrophysiology Format, Mayo Systems
 *           Electrophysiology Laboratory), as mne.io.read_raw_mef reads them with pymef.
 */

#ifndef IO_MEF_MEF_READER_H
#define IO_MEF_MEF_READER_H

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
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The subject of a MEF 3 session (section 3 of its metadata), as subject_info of mne.io.read_raw_mef. @since 3.0.0 */
struct IOSHARED_EXPORT MEFSubject
{
    std::string id;        /**< subject_ID (MNE-Python's his_id); empty if not entered or not readable. */
    std::string firstName; /**< subject_name_1 (first_name). */
    std::string lastName;  /**< subject_name_2 (last_name). */
};

//=============================================================================================================
/**
 * Reads MEF 3.0 sessions: a directory (.mefd) of time series channels (.timd) of segments (.segd), each segment with
 * its metadata (.tmet: sections 1, 2 and 3), its data (.tdat: RED-compressed blocks of range-encoded differences)
 * and the index of its blocks (.tidx), and records (.rdat) of the session, of channels and of segments.
 *
 * As mne.io.read_raw_mef: the time series channels sorted by name, all sEEG, which must have one sampling frequency
 * and one number of samples; cal is the units conversion factor times the scale of the units to V (uV, mV, ...);
 * meas_date is the earliest start time, utc_offset the GMT offset, description the session description; the records
 * become annotations ("<type>: <text>", with the channel of records of a channel or a segment). The data of the
 * segments follow one another, sample by sample.
 *
 * Unlike MNE-Python 1.13 (whose values differ there):
 * - a negative units conversion factor inverts the values, as the MEF 3 specification states (MNE-Python takes it
 *   as missing);
 * - a record after a time discontinuity is placed at the sample it belongs to: its time from the start of its
 *   contiguous run of blocks added to the first sample of that run (MNE-Python counts the gap as if it were data).
 *
 * Encrypted sessions (AES-128, levels 1 and 2) are read with a level 1 password (technical data: usually section 2
 * and the data) or a level 2 password (everything: also section 3 with the subject and the recording time offset).
 * Without access to section 3 the times stay offset (de-identified) and the subject is unknown. Blocks whose CRC
 * does not match are read as NaN, as pymef reads them. Video channels are not read.
 *
 * @brief Raw data of MEF 3.0 sessions.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT MEFReader : public RawReader
{
public:
    MEFReader();
    ~MEFReader() override;

    MEFReader(const MEFReader&) = delete;
    MEFReader& operator=(const MEFReader&) = delete;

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
     * @param[in] path       The session directory (.mefd).
     * @param[in] password   Empty for an unencrypted session, else its level 1 or level 2 password.
     * @return Nothing, or why the session cannot be read: Io if it is no directory, Format if it is damaged,
     *         InvalidArgument for a wrong password or for channels of different sampling frequencies or lengths,
     *         Unsupported for parts encrypted beyond the access of the password.
     */
    Expected<void> load(const std::filesystem::path& path, std::string_view password);

    /** @return The records of the session as annotations (onsets from the first sample). */
    const Annotations& annotations() const;

    /** @return The subject of section 3. */
    const MEFSubject& subject() const;

    /** @return The access level of the password: 0 (none), 1 or 2. */
    int accessLevel() const;

    /** @return The calibration of each channel in double precision (Info holds it as float). */
    const std::vector<double>& calibrations() const;

    /**
     * The samples of a channel as the file stores them (pymef's read_ts_channels_sample): the decoded integers, NaN
     * for RED NaN and for blocks that cannot be read.
     *
     * @param[in] channel   The channel (an index of info().chs).
     * @param[in] first     The first sample (0-based, inclusive).
     * @param[in] last      The last sample (exclusive).
     * @return The samples; empty for an invalid channel or range.
     */
    std::vector<double> readNativeSamples(int channel, long first, long last) const;

private:
    struct Session;
    std::unique_ptr<Session> m_session;
};

//=============================================================================================================
/**
 * Opens a MEF 3.0 session, like mne.io.read_raw_mef(path, password=password, preload=False).
 *
 * @param[in] path       The session directory (.mefd).
 * @param[in] password   Empty for an unencrypted session, else its level 1 or level 2 password.
 *
 * @return The raw data with the records as annotations, or why the session cannot be read (see MEFReader::load).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_mef(const std::filesystem::path& path, std::string_view password = "");

} // namespace mne

#endif // IO_MEF_MEF_READER_H
