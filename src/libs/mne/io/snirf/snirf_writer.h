//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     snirf_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SNIRFWriter: the RawWriter of SNIRF files, recorded into a crash-safe FIFF spool converted in finish().
 *
 * SNIRF is HDF5. A file written while it is recorded needs extensible chunked datasets whose B-trees grow in place;
 * MNE-CPP's HDF5 writer (D66) writes a whole file from a tree in memory and has neither, and an HDF5 file is not
 * readable until its metadata are complete, so a crash would lose the recording. SNIRFWriter therefore records
 * into a FIFF spool next to the file (FIFFRawWriter, float64, crash-safe; named &lt;name&gt;_snirf-spool_raw.fif) and
 * converts it with write_raw_snirf() in finish() (SNIRF 1.1 as MNE-NIRS writes it), then removes the spool. A
 * recording cut off by a crash is the spool, which mne.io.read_raw_fif reads and write_raw() converts later.
 *
 * The SNIRF file starts at the first sample: its measurement date is meas_date + first_samp / sfreq (whole seconds,
 * as MNE-NIRS writes MeasurementTime) and the stimuli count from the first sample. The channels are those
 * write_raw_snirf() stores: all continuous-wave amplitude, all optical density, or HbO and HbR, named
 * "S<source>_D<detector> <wavelength or type>", checked in begin(). SNIRF names a wavelength for HbO and HbR as well,
 * and MNE-Python needs two: haemoglobin channels without one (live streams deliver none) get 1 (HbO) and 2 (HbR),
 * as Kernel's SNIRF files of HbO and HbR have them.
 */

#ifndef IO_SNIRF_WRITER_H
#define IO_SNIRF_WRITER_H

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
 * @brief Writes fNIRS raw data to SNIRF through a crash-safe FIFF spool; see the file description.
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT SNIRFWriter : public RawWriter
{
public:
    SNIRFWriter();
    ~SNIRFWriter() override;
    SNIRFWriter(const SNIRFWriter&) = delete;
    SNIRFWriter& operator=(const SNIRFWriter&) = delete;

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

    //=========================================================================================================
    /**
     * @param[in] path   The SNIRF file.
     *
     * @return The FIFF spool a recording of @p path is written into until finish().
     */
    [[nodiscard]] static std::filesystem::path spool_path(const std::filesystem::path& path);

private:
    struct Impl;
    std::unique_ptr<Impl> m_pImpl;
};

} // namespace mne

#endif // IO_SNIRF_WRITER_H
