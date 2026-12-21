//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_channel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of @ref mne::BIDSChannel — TSV read/write for the BIDS ``_channels.tsv`` sidecar.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_channel.h"
#include "bids_tsv_file.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// LOCAL HELPERS
//=============================================================================================================

namespace
{

std::string naToEmpty(std::string_view s)
{
    return s == "n/a" ? std::string() : std::string(s);
}

} // anonymous namespace

//=============================================================================================================
// STATIC METHODS
//=============================================================================================================

std::vector<BIDSChannel> BIDSChannel::read_tsv(const std::filesystem::path& path)
{
    std::vector<std::string> headers;
    const std::vector<BIDSTSVRow> rawRows = BIDSTSVFile::read_tsv(path, headers);

    std::vector<BIDSChannel> channels;
    channels.reserve(rawRows.size());

    for (const BIDSTSVRow& row : rawRows) {
        BIDSChannel ch;
        ch.name = BIDSTSVFile::value(row, "name");
        ch.type = BIDSTSVFile::value(row, "type");
        ch.units = BIDSTSVFile::value(row, "units");
        ch.samplingFreq = naToEmpty(BIDSTSVFile::value(row, "sampling_frequency"));
        ch.lowCutoff = naToEmpty(BIDSTSVFile::value(row, "low_cutoff"));
        ch.highCutoff = naToEmpty(BIDSTSVFile::value(row, "high_cutoff"));
        ch.notch = naToEmpty(BIDSTSVFile::value(row, "notch"));
        ch.status = naToEmpty(BIDSTSVFile::value(row, "status"));
        ch.description = naToEmpty(BIDSTSVFile::value(row, "description"));
        ch.source = naToEmpty(BIDSTSVFile::value(row, "source"));
        ch.detector = naToEmpty(BIDSTSVFile::value(row, "detector"));
        ch.wavelengthNominal = naToEmpty(BIDSTSVFile::value(row, "wavelength_nominal"));
        channels.push_back(std::move(ch));
    }

    return channels;
}

//=============================================================================================================

bool BIDSChannel::write_tsv(const std::filesystem::path& path,
                            std::span<const BIDSChannel> channels)
{
    const bool nirs = std::ranges::any_of(channels, [](const BIDSChannel& ch) { return !ch.source.empty(); });
    std::vector<std::string> headers{"name", "type", "units", "sampling_frequency", "low_cutoff",
                                     "high_cutoff", "notch", "status", "description"};
    if (nirs) {
        std::erase(headers, "notch"); // Not a standard NIRS column.
        headers.insert(headers.begin() + 2, {"source", "detector", "wavelength_nominal"});
    }

    std::vector<BIDSTSVRow> rows;
    rows.reserve(channels.size());

    for (const BIDSChannel& ch : channels) {
        rows.push_back({{"name", ch.name},
                        {"type", ch.type},
                        {"units", ch.units},
                        {"sampling_frequency", ch.samplingFreq},
                        {"low_cutoff", ch.lowCutoff},
                        {"high_cutoff", ch.highCutoff},
                        {"notch", ch.notch},
                        {"status", ch.status},
                        {"description", ch.description}});
        if (nirs) {
            rows.back()["source"] = ch.source.empty() ? std::string("n/a") : ch.source;
            rows.back()["detector"] = ch.detector.empty() ? std::string("n/a") : ch.detector;
            rows.back()["wavelength_nominal"] = ch.wavelengthNominal.empty() ? std::string("n/a") : ch.wavelengthNominal;
        }
    }

    return BIDSTSVFile::write_tsv(path, headers, rows);
}
