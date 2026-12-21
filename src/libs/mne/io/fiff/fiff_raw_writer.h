//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_raw_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FIFFRawWriter: the RawWriter of FIFF raw data, append-only and crash-safe, split into parts.
 *
 * Every append() is one FIFF data buffer: a block of whole 4 KiB pages holding the FIFF_DATA_BUFFER tag, a
 * FIFF_NOP padding it to a page boundary, and a page holding only a terminating FIFF_NOP whose next field is
 * FIFFV_NEXT_NONE, so readers stop there. With RawWriterOptions::durable the block is made durable before the
 * terminator page of the previous block is rewritten to link it (FIFFV_NEXT_SEQ); a page with samples is never
 * rewritten, so a file cut off by a crash or power loss ends at the last complete buffer and reads without
 * warnings. With RawWriterOptions::directIo the blocks bypass the page cache (aligned direct I/O).
 *
 * Samples are stored in RawWriterOptions::sampleType: Int16 as FIFFT_DAU_PACK16, Int32 as FIFFT_INT, Float32 as
 * FIFFT_FLOAT, Float64 as FIFFT_DOUBLE. Stored values (RawBlockUnits::Stored) of an integer type are kept
 * bit-exactly; physical values are divided by each channel's cal * range first, as mne.io.Raw.save does.
 * Files are split at RawWriterOptions::splitBytes (at most 2 GiB, FIFF positions are int32) into linked parts
 * named like those of MNE-Python (raw.fif, raw-1.fif, ...; split-01, split-02 with bidsSplitNames); the first
 * part keeps 1 MiB free for the annotations, which finish() writes into it.
 */

#ifndef IO_FIFF_RAW_WRITER_H
#define IO_FIFF_RAW_WRITER_H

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
 * @brief Writes raw data to FIFF, append-only and crash-safe; see the file description.
 *
 * @snippet ex_io_write_raw/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT FIFFRawWriter : public RawWriter
{
public:
    FIFFRawWriter();
    ~FIFFRawWriter() override;
    FIFFRawWriter(const FIFFRawWriter&) = delete;
    FIFFRawWriter& operator=(const FIFFRawWriter&) = delete;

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

#endif // IO_FIFF_RAW_WRITER_H
