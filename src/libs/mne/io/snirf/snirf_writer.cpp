//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     snirf_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SNIRFWriter: a FIFF spool while recording, write_raw_snirf() in finish().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "snirf_writer.h"
#include "snirf_channels_p.h"
#include "snirf_reader.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_raw_writer.h>
#include <mne/io/raw_writer_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct SNIRFWriter::Impl
{
    std::filesystem::path path;
    std::int64_t firstSample = 0;
    double sfreq = 0.0;
    FIFFRawWriter spool;
    bool begun = false;
    bool finished = false;
    bool converted = false;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SNIRFWriter::SNIRFWriter()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

SNIRFWriter::~SNIRFWriter()
{
    static_cast<void>(finish());
}

//=============================================================================================================

std::filesystem::path SNIRFWriter::spool_path(const std::filesystem::path& path)
{
    return path.parent_path() / path_from_utf8(utf8_from_path(path.stem()) + "_snirf-spool_raw.fif");
}

//=============================================================================================================

Expected<void> SNIRFWriter::begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options)
{
    Impl& d = *m_pImpl;
    if (d.begun) {
        return fail(ErrorCode::InvalidArgument, "the writer has begun already");
    }
    if (auto checked = check_snirf_channels(info); !checked) {
        return std::unexpected(Error(ErrorCode::Unsupported, checked.error().what()));
    }
    d.path = path;
    d.firstSample = options.firstSample;
    d.sfreq = static_cast<double>(info.sfreq);
    // The spool starts at the first sample, dated as the SNIRF file will be: first_samp 0, meas_date of that sample.
    Info spool = info;
    if (const auto start = file_start(info, options.firstSample)) {
        spool.set_meas_date(*start);
    }
    // SNIRF names a wavelength for HbO and HbR as well, and MNE-Python needs two: haemoglobin channels without one
    // (streams deliver none) get 1 (HbO) and 2 (HbR), as Kernel's SNIRF files of HbO and HbR have them.
    for (ChannelInfo& ch : spool.chs) {
        const bool hb = ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO || ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBR;
        if (hb && !(ch.chpos.ez[0] > 0.0f)) {
            ch.chpos.ez[0] = ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO ? 1.0f : 2.0f;
        }
    }
    RawWriterOptions spooled = options;
    spooled.firstSample = 0;
    spooled.sampleType = RawSampleType::Float64;
    spooled.splitBytes = 0;
    spooled.bidsSplitNames = false;
    d.begun = true;
    if (auto e = d.spool.begin(spool_path(path), spool, spooled); !e) {
        d.finished = true;
        return e;
    }
    return {};
}

//=============================================================================================================

Expected<void> SNIRFWriter::append(std::size_t stream, const RawBlockView& block)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    return d.spool.append(stream, block);
}

//=============================================================================================================

Expected<void> SNIRFWriter::annotate(std::span<const Annotation> annotations)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    // From the first sample, which the spool counts as sample 0.
    std::vector<Annotation> shifted(annotations.begin(), annotations.end());
    for (Annotation& a : shifted) {
        a.onset -= static_cast<double>(d.firstSample) / d.sfreq;
    }
    return d.spool.annotate(shifted);
}

//=============================================================================================================

Expected<void> SNIRFWriter::finish()
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return {};
    }
    d.finished = true;
    if (auto e = d.spool.finish(); !e) {
        return e;
    }
    const std::filesystem::path spool = spool_path(d.path);
    auto raw = read_raw_fif(spool);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    if (auto e = write_raw_snirf(d.path, *raw, d.sfreq); !e) {
        return e; // the spool stays: the recording is not lost
    }
    d.converted = true;
    std::error_code ec;
    std::filesystem::remove(spool, ec);
    return {};
}

//=============================================================================================================

RawWriterCapabilities SNIRFWriter::capabilities() const
{
    RawWriterCapabilities c;
    c.crashSafe = true;
    c.lossless = true;
    c.sizeLimit = 2147483648ULL; // the FIFF spool's, which SNIRFWriter does not split
    c.resolution = "float64 physical values (through a float64 FIFF spool): every double value";
    return c;
}

//=============================================================================================================

RawWriterStatus SNIRFWriter::status() const
{
    RawWriterStatus s = m_pImpl->spool.status();
    std::error_code ec;
    if (m_pImpl->converted) {
        s.bytes = std::filesystem::file_size(m_pImpl->path, ec);
    }
    return s;
}

//=============================================================================================================

std::vector<std::filesystem::path> SNIRFWriter::files() const
{
    return m_pImpl->begun ? std::vector<std::filesystem::path>{m_pImpl->path} : std::vector<std::filesystem::path>{};
}

//=============================================================================================================

std::string_view SNIRFWriter::format_name() const
{
    return "SNIRF";
}

//=============================================================================================================

bool SNIRFWriter::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".snirf");
}
