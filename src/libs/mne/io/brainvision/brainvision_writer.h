//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainvision_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainVisionWriter: the RawWriter of BrainVision files (.vhdr, .vmrk, .eeg), as pybv writes them.
 *
 * The header (.vhdr) holds no sample count, so it is complete when begin() returns; the samples (.eeg,
 * multiplexed, little-endian) and the markers (.vmrk) are appended, so a file cut off by a crash reads up to
 * its last complete block. Layout and units follow pybv 0.8 and mne.export.export_raw: voltages in uV,
 * degrees Celsius in degC, other units unscaled; every channel with the resolution RawWriterOptions::resolution
 * (0.1 uV for voltages by default) in its unit, so a stored value times the resolution is the value in the
 * unit. RawSampleType::Float32 (IEEE_FLOAT_32, MNE-Python's choice) keeps 24 significant bits of every value;
 * RawSampleType::Int16 (INT_16) rounds to the resolution (pybv truncates; rounding halves the error to at most
 * half the resolution) and saturates at +-32767 resolutions. The measurement date is the New Segment marker;
 * annotations become Stimulus and Response markers when described as "Stimulus/S  1" or "Response/R  1", as
 * MNE-Python exports them, and Comment markers otherwise, at the sample nearest their onset.
 */

#ifndef IO_BRAINVISION_WRITER_H
#define IO_BRAINVISION_WRITER_H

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
 * @brief Writes raw data to BrainVision files, as pybv does; see the file description.
 *
 * @snippet ex_io_write_raw/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT BrainVisionWriter : public RawWriter
{
public:
    BrainVisionWriter();
    ~BrainVisionWriter() override;
    BrainVisionWriter(const BrainVisionWriter&) = delete;
    BrainVisionWriter& operator=(const BrainVisionWriter&) = delete;

    /** @copydoc RawWriter::begin */
    [[nodiscard]] Expected<void> begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options) override;
    /** @copydoc RawWriter::append */
    [[nodiscard]] Expected<void> append(std::size_t stream, const RawBlockView& block) override;
    /** @copydoc RawWriter::annotate */
    [[nodiscard]] Expected<void> annotate(std::span<const Annotation> annotations) override;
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

#endif // IO_BRAINVISION_WRITER_H
