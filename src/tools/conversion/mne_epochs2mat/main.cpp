//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2006
 * @brief    Export epochs from a raw FIFF file to MATLAB Level 5 MAT files.
 *
 *           Reads events from a text file, extracts epochs around matching events,
 *           and writes each epoch as a separate MAT file containing the data matrix,
 *           sampling frequency, and time vector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/math/math.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

struct EventEntry
{
    int sample;
    int prev;
    int id;
};

static std::vector<EventEntry> readEvents(const std::string& filename)
{
    std::vector<EventEntry> events;
    std::ifstream in(mne::path_from_utf8(filename));
    if (!in) {
        Log::critical("Cannot open event file: {}", filename);
        return events;
    }

    std::string rawLine;
    while (std::getline(in, rawLine)) {
        const std::string_view line = mne::trimmed(rawLine);
        if (line.empty() || line.starts_with('#'))
            continue;

        const std::vector<std::string_view> parts = mne::split_whitespace(line);
        if (parts.size() < 3)
            return {};
        const auto sample = mne::to_int(parts[0]);
        const auto prev = mne::to_int(parts[1]);
        const auto id = mne::to_int(parts[2]);
        if (!sample || !prev || !id)
            return {};
        events.push_back({*sample, *prev, *id});
    }
    if (in.bad())
        return {};
    return events;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Export epochs to MATLAB .mat format.\n\n"
                             "Reads events from a text file, extracts epochs from raw data\n"
                             "around matching events, and writes each epoch as a MAT5 file.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"raw"}, "Raw FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"event"}, "Event file (text: sample prev event_id).", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"tmin"}, "Epoch start time in seconds (e.g. -0.2).", "sec", {}, CommandLineValueInfo::number()});
    parser.add_option({{"tmax"}, "Epoch end time in seconds (e.g. 0.5).", "sec", {}, CommandLineValueInfo::number()});
    parser.add_option({{"event-id"}, "Event ID to extract.", "id", {}, CommandLineValueInfo::integer()});
    parser.add_option({{"out"}, "Output directory for .mat files.", "dir", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"directory", JSONObject{{"type", "string"}}},
                                                  {"files", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}}},
                                                  {"event_samples", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "integer"}}}}},
                                                  {"skipped_samples", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "integer"}}}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"samples_per_epoch", JSONObject{{"type", "integer"}}},
                                                  {"sfreq_hz", JSONObject{{"type", "number"}, {"x-unit", "Hz"}, {"exclusiveMinimum", 0}}},
                                                  {"event_id", JSONObject{{"type", "integer"}}},
                                                  {"first_offset", JSONObject{{"type", "integer"}}},
                                                  {"last_offset", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"directory", "files", "event_samples", "skipped_samples", "channels", "samples_per_epoch", "sfreq_hz", "event_id", "first_offset", "last_offset"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_epochs2mat", PROGRAM_VERSION);

    const std::string rawFile = parser.value("raw");
    const std::string eventFile = parser.value("event");
    const std::string outDir = parser.value("out");
    const auto tmin = mne::to_double(parser.value("tmin"));
    const auto tmax = mne::to_double(parser.value("tmax"));
    const auto eventId = mne::to_int(parser.value("event-id"));
    if (rawFile.empty() || eventFile.empty() || outDir.empty() || !parser.is_set("tmin") || !parser.is_set("tmax") || !parser.is_set("event-id")) {
        return parser.fail("usage", "--raw, --event, --tmin, --tmax, --event-id, and --out are required.");
    }

    if (!eventId || !tmin || !tmax || !std::isfinite(*tmin) || !std::isfinite(*tmax)) {
        return parser.fail("usage", "Specify finite times in seconds and an integer event id.");
    }
    if (*tmin >= *tmax) {
        return parser.fail("usage", "--tmin must be less than --tmax.");
    }

    std::error_code fileError;
    if (!std::filesystem::is_regular_file(mne::path_from_utf8(rawFile), fileError) || !std::ifstream(mne::path_from_utf8(rawFile))) {
        return parser.fail("format", std::format("Cannot read raw data: {}", rawFile));
    }

    // Create output directory
    const std::filesystem::path dir = mne::path_from_utf8(outDir);
    std::error_code dirError;
    if (!std::filesystem::is_directory(dir, dirError)) {
        std::filesystem::create_directories(dir, dirError);
        if (!std::filesystem::is_directory(dir, dirError)) {
            return parser.fail("io", std::format("Cannot create output directory: {}", outDir));
        }
    }

    // Load raw data
    Log::info("Loading raw: {}", rawFile);
    auto input = read_raw_fif(mne::path_from_utf8(rawFile));
    if (!input || input->info.empty()) {
        return parser.fail("format", std::format("Cannot read raw data: {}", rawFile));
    }

    Raw& raw = *input;
    double sfreq = raw.info.sfreq;
    int nChan = raw.info.nchan;
    Log::info("  {} channels, {:.1f} Hz", nChan, sfreq);

    // Read events
    std::vector<EventEntry> events = readEvents(eventFile);
    if (events.empty()) {
        return parser.fail("format", std::format("No valid event table read from: {}", eventFile));
    }
    Log::info("Read {} events", static_cast<long long>(events.size()));

    // Compute sample offsets for epoch
    // MNE-Python rounds each inclusive endpoint to the nearest sample, ties to even.
    const double firstOffset = std::nearbyint(*tmin * sfreq);
    const double lastOffset = std::nearbyint(*tmax * sfreq);
    if (!std::isfinite(sfreq) || sfreq <= 0 || firstOffset < std::numeric_limits<int>::min() || lastOffset > std::numeric_limits<int>::max() || lastOffset - firstOffset + 1 > std::numeric_limits<int>::max() || lastOffset - firstOffset > static_cast<double>(raw.last_samp) - raw.first_samp) {
        return parser.fail("usage", "The epoch window exceeds the recording or sample index range.");
    }
    const int sminOffset = static_cast<int>(firstOffset);
    const int smaxOffset = static_cast<int>(lastOffset);
    const int epochLen = smaxOffset - sminOffset + 1;
    Log::info("Epoch: {:.3f} to {:.3f} s ({} samples), event ID = {}", sminOffset / sfreq, smaxOffset / sfreq, epochLen, *eventId);
    JSONArray paths, accepted, skipped;
    mne::Matrix<double> timesMat(1, epochLen);
    for (int i = 0; i < epochLen; ++i)
        timesMat[0, i] = (sminOffset + i) / sfreq;
    const MatrixView<const double> sfreqMat(&sfreq, 1, 1);

    // Extract and write epochs
    int epochCount = 0;
    for (std::size_t e = 0; e < events.size(); ++e) {
        if (events[e].id != *eventId)
            continue;

        int eventSample = events[e].sample;
        const auto fromSamp = static_cast<std::int64_t>(eventSample) + sminOffset;
        const auto toSamp = static_cast<std::int64_t>(eventSample) + smaxOffset;

        // Check bounds
        if (fromSamp < raw.first_samp || toSamp > raw.last_samp) {
            skipped.append(eventSample);
            Log::info("  Skipping event at sample {} (out of bounds)", eventSample);
            continue;
        }

        MatrixXd data;
        MatrixXd times;
        if (!raw.read_raw_segment(data, times, static_cast<int>(fromSamp), static_cast<int>(toSamp)) || data.cols() != epochLen) {
            return parser.fail("io", std::format("Cannot read the complete epoch at sample {}.", eventSample));
        }

        ++epochCount;

        // Write MAT file
        const std::string matFile = mne::utf8_from_path(dir / std::format("epoch_{:03}.mat", epochCount));
        if (std::filesystem::equivalent(path_from_utf8(matFile), path_from_utf8(rawFile), fileError) ||
            std::filesystem::equivalent(path_from_utf8(matFile), path_from_utf8(eventFile), fileError))
            return parser.fail("usage", "Choose an output directory where MAT files cannot overwrite the recording or event file.");
        const MatrixView<const double> epoch(data.data(), data.rows(), data.cols());
        if (auto written = write_mat_file(mne::path_from_utf8(matFile), "mne_epochs2mat", {{"data", epoch}, {"sfreq", sfreqMat}, {"times", timesMat.view()}});
            !written) {
            return parser.fail(written.error());
        }

        paths.append(matFile);
        accepted.append(eventSample);
        Log::info("  Wrote epoch {} -> {} ({} x {})", epochCount, matFile, nChan, epochLen);
    }

    if (epochCount == 0) {
        return parser.fail("not_found", std::format("No complete epochs for event id {}. Check event samples and time bounds.", *eventId));
    }
    Log::info("Done. Extracted {} epochs for event ID {}.", epochCount, *eventId);
    parser.print_result(JSONObject{{"directory", outDir},
                                   {"files", paths},
                                   {"event_samples", accepted},
                                   {"skipped_samples", skipped},
                                   {"channels", nChan},
                                   {"samples_per_epoch", epochLen},
                                   {"sfreq_hz", sfreq},
                                   {"event_id", *eventId},
                                   {"first_offset", sminOffset},
                                   {"last_offset", smaxOffset}});
    return 0;
}
