//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     edf_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EDFWriter: the RawWriter of EDF+ (16 bit) and BDF+ (24 bit) files, as edfio writes them for
 *           mne.export.export_raw.
 *
 * The header says -1 data records until finish() writes their number, which the EDF+ specification allows
 * for a recording in progress; the data records are appended whole, so a file cut off by a crash reads up to its
 * last complete record (MNE-Python infers the number from the file size). A data record lasts 1 s, or the
 * shortest whole number of seconds that holds a whole number of samples (at most 100 s). The last record is
 * padded with the last value of each channel and the padding annotated BAD_ACQ_SKIP, as MNE-Python does.
 *
 * Resolution: every channel is stored as integers of 16 (EDF) or 24 (BDF) bits over its physical range
 * (RawWriterOptions::physicalRange, written with the 8 characters the header has, rounded outwards), with the
 * symmetric digital range +-32767 or +-8388607 of mne.export.export_raw; a value is rounded to the nearest step
 * (pmax - pmin) / (dmax - dmin), an error of at most half a step, and saturates outside the range. A channel
 * without a range gets 0.1 uV steps if it is a voltage, else steps of 1 in its unit. Voltages are stored in uV
 * (physical dimension "uV"), other channels in SI units with an empty dimension, as MNE-Python exports them.
 *
 * Annotations are EDF+ TALs in an "EDF Annotations" ("BDF Annotations") signal, the last signal: every data
 * record starts with its time-keeping TAL (its onset plus the sub-second part of the start time, which the
 * header cannot hold), followed by the annotations given since the previous record; annotations that do not fit
 * go into the next records, and those left at finish() into the free space of the records written before.
 * Labels have at most 16 characters (the specification's limit).
 */

#ifndef IO_EDF_WRITER_H
#define IO_EDF_WRITER_H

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
 * @brief Writes raw data to EDF+ or BDF+, append-only; see the file description.
 *
 * @snippet ex_io_write_raw/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT EDFWriter : public RawWriter
{
public:
    /** The variant of the format. */
    enum class Variant : std::uint8_t
    {
        EDF, /**< EDF+, 16-bit samples. */
        BDF  /**< BDF+, 24-bit samples. */
    };

    /** @param[in] variant   EDF+ or BDF+. */
    explicit EDFWriter(Variant variant = Variant::EDF);
    ~EDFWriter() override;
    EDFWriter(const EDFWriter&) = delete;
    EDFWriter& operator=(const EDFWriter&) = delete;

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

#endif // IO_EDF_WRITER_H
