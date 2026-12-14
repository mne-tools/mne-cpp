//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bci2000_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Reader of BCI2000 .dat recordings, as mne.io.read_raw_bci2k.
 *
 * A BCI2000 data file is a text header (its first line gives HeaderLen, SourceCh, StatevectorLen and DataFormat; then
 * the state vector definition and the parameters) followed by frames of one sample of every channel (int16, int32 or
 * float32, little-endian) and the bytes of the state vector, in which every state is a bit field.
 */

#ifndef IO_BCI2000_READER_H
#define IO_BCI2000_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_reader.h>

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
 * @brief A state of the BCI2000 state vector: a bit field of every frame.
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT BCI2000State
{
    std::string name;      /**< The state, e.g. "StimulusCode". */
    int length = 0;        /**< Its bits. */
    int byte_position = 0; /**< The byte of the state vector its first bit is in. */
    int bit_position = 0;  /**< The bit of that byte its first bit is (0 the least significant). */
};

//=============================================================================================================
/**
 * Reads BCI2000 .dat recordings through the RawReader interface: the EEG channels in volts, (value -
 * SourceChOffset) x SourceChGain with the gain's unit (microvolts unless the parameter names another), named by the
 * ChannelNames parameter (EEG1, EEG2, ... without it), and the StimulusCode state as the stimulus channel STI 014.
 *
 * mne.io.read_raw_bci2k of MNE-Python 1.13.2 returns the A/D values as volts and names the channels EEG1, EEG2, ...
 * also when the file names them; MNE-CPP applies the gain and offset of the file and its channel names.
 *
 * @brief Reads BCI2000 .dat recordings.
 *
 * @snippet ex_read_raw/main.cpp bci2000_reader_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT BCI2000Reader : public RawReader
{
public:
    BCI2000Reader();
    ~BCI2000Reader() override;

    bool open(const std::filesystem::path& path) override;
    mne::Info info() const override;
    Eigen::MatrixXf read_raw_segment(long first, long last) const override;
    long sample_count() const override;
    float sfreq() const override;
    int channel_count() const override;
    std::string_view format_name() const override;
    bool supports_extension(std::string_view extension) const override;

    /** @return The states of the state vector, in the order of the header. */
    const std::vector<BCI2000State>& states() const
    {
        return m_states;
    }

    //=========================================================================================================
    /**
     * @param[in] name    A state of the header, e.g. "StimulusCode".
     * @param[in] first   First sample (0-based, inclusive).
     * @param[in] last    Last sample (0-based, exclusive).
     *
     * @return The value of the state at every sample; empty for an unknown state or an invalid range.
     */
    std::vector<std::int64_t> read_state(std::string_view name, long first, long last) const;

private:
    std::unique_ptr<mne::FileByteStream> m_file;
    std::int64_t m_headerLength = 0;
    int m_sourceChannels = 0;
    int m_stateVectorLength = 0;
    int m_valueBytes = 2;
    std::string m_dataFormat = "int16";
    float m_sfreq = 0.0f;
    long m_sampleCount = 0;
    std::vector<std::string> m_names;
    std::vector<double> m_gains;   /**< Volts per A/D unit of every source channel. */
    std::vector<double> m_offsets; /**< A/D units of every source channel. */
    std::vector<BCI2000State> m_states;
    bool m_stimulus = false; /**< Whether the StimulusCode state gives the channel STI 014. */
};

//=============================================================================================================
/**
 * Opens a BCI2000 recording, like mne.io.read_raw_bci2k(path): the header is parsed, the frames are read on demand
 * through a @ref mne::RawReaderSource.
 *
 * @param[in] path   The .dat file.
 *
 * @return The raw data, or why the file cannot be read: Io if it does not exist, Format if it is no BCI2000 file.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Raw> read_raw_bci2k(const std::filesystem::path& path);

} // namespace mne

#endif // IO_BCI2000_READER_H
