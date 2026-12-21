//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     xdf_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    XDFWriter: the RawWriter of XDF files (Extensible Data Format 1.0), as LSL's LabRecorder writes them.
 *
 * An XDF file is a sequence of chunks: the FileHeader, a StreamHeader per stream (the stream's LSL description:
 * name, type, channel count, nominal rate, channel format, channel labels, units and types), Samples chunks with
 * the time stamp of their first sample (the others follow from the nominal rate), ClockOffset chunks, Boundary
 * chunks every 10 s and a StreamFooter per stream (first and last time stamp, sample count, clock offsets) at
 * finish(). Every chunk is appended whole, so a file cut off by a crash reads up to its last complete chunk (the
 * footers are then missing, which readers tolerate).
 *
 * Several streams at their own rates share a file (add_stream()); every stream keeps its own time stamps in seconds
 * of its clock, which for blocks without a time (RawBlockView::time()) are first_samp / sfreq + the sample index
 * / sfreq, seconds from meas_date. Values are physical: voltages in microvolts (the LSL convention), other channels
 * in SI units, as float32 (RawSampleType::Float32, LabRecorder's usual format, 24 significant bits) or double64
 * (RawSampleType::Float64, lossless for double input). Annotations are a marker stream of two string channels,
 * the description and the duration in seconds, with the time stamp of the onset in the clock of stream 0.
 */

#ifndef IO_XDF_WRITER_H
#define IO_XDF_WRITER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/io/raw_writer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Writes raw data to XDF, several streams at their own rates; see the file description.
 *
 * @snippet ex_io_write_raw/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT XDFWriter : public RawWriter
{
public:
    XDFWriter();
    ~XDFWriter() override;
    XDFWriter(const XDFWriter&) = delete;
    XDFWriter& operator=(const XDFWriter&) = delete;

    /** @copydoc RawWriter::begin */
    [[nodiscard]] Expected<void> begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options) override;
    /** @copydoc RawWriter::add_stream */
    [[nodiscard]] Expected<std::size_t> add_stream(const Info& info) override;
    /** @copydoc RawWriter::append */
    [[nodiscard]] Expected<void> append(std::size_t stream, const RawBlockView& block) override;
    /** @copydoc RawWriter::annotate */
    [[nodiscard]] Expected<void> annotate(std::span<const Annotation> annotations) override;
    /** @copydoc RawWriter::clock_offset */
    [[nodiscard]] Expected<void> clock_offset(std::size_t stream, double collectionTime, double offset) override;
    /** @copydoc RawWriter::finish */
    [[nodiscard]] Expected<void> finish() override;
    /** @copydoc RawWriter::capabilities */
    [[nodiscard]] RawWriterCapabilities capabilities() const override;
    /** @copydoc RawWriter::status */
    [[nodiscard]] RawWriterStatus status() const override;
    /** @copydoc RawWriter::files */
    [[nodiscard]] std::vector<std::filesystem::path> files() const override;
    /** @copydoc RawWriter::format_name */
    [[nodiscard]] std::string_view format_name() const override;
    /** @copydoc RawWriter::supports_extension */
    [[nodiscard]] bool supports_extension(std::string_view extension) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_pImpl;
};

} // namespace mne

#endif // IO_XDF_WRITER_H
