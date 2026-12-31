//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2007
 * @brief    Convert CTF marker files to MNE event format.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <limits>
#include <ostream>
#include <print>
#include <format>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================


//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

/** One marker: a trial and the time from its sync point. */
struct CtfMarkerSample
{
    int trial = 0;
    double time = 0.0; // s
};

struct CtfMarker
{
    std::string name;
    int eventId = 0;
    std::vector<CtfMarkerSample> samples;
};

/** What the event samples are computed from: sample = trial * nSamples + preTrigger + round(time * sfreq). */
struct CtfTiming
{
    double sfreq = 0.0;
    int nSamples = 0;   // samples per trial, 0 if unknown
    int preTrigger = 0; // samples before the sync point of each trial
    int trials = 0;
};

//=============================================================================================================

/**
 * Parse a CTF MarkerFile.mrk.
 *
 * Each key stands on its own line and its value on the next one, as in MarkerFile.mrk (MNE-C read_marker_file.c,
 * mne/io/ctf/markers.py); a value on the key line itself is accepted as well:
 *   NUMBER OF MARKERS:      (classes)
 *   NAME:
 *   marker_name
 *   CLASSID:
 *   N
 *   NUMBER OF SAMPLES:      (markers of this class; NUMBER OF MARKERS after NAME means the same)
 *   M
 *   LIST OF SAMPLES:        (or LIST OF MARKERS)
 *   TRIAL NUMBER       TIME FROM SYNC POINT (in seconds)
 *   trial_num           time
 *   ...
 */
static std::vector<CtfMarker> parseCtfMarkers(const std::string& filename)
{
    std::vector<CtfMarker> markers;
    std::ifstream in(mne::path_from_utf8(filename));
    if (!in) {
        mne::Log::critical("Cannot open CTF marker file: {}", filename);
        return markers;
    }

    std::vector<std::string> lines;
    for (std::string rawLine; std::getline(in, rawLine);)
        lines.emplace_back(mne::trimmed(rawLine));

    CtfMarker current;
    int nSamples = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        // The value of a key: the rest of its line, or else the next line
        const auto value = [&lines, &i, line](std::size_t keyLength) -> std::string_view {
            const std::string_view rest = mne::trimmed(line.substr(keyLength));
            if (!rest.empty() || i + 1 >= lines.size())
                return rest;
            return lines[++i];
        };

        if (line.starts_with("NAME:")) {
            current = CtfMarker{};
            current.name = std::string(value(5));
            nSamples = 0;
        } else if (line.starts_with("CLASSID:")) {
            current.eventId = mne::to_int(value(8)).value_or(0);
        } else if (line.starts_with("NUMBER OF SAMPLES:") || line.starts_with("NUMBER OF MARKERS:")) {
            const int count = mne::to_int(value(18)).value_or(0);
            // Before the first NAME, NUMBER OF MARKERS is the number of classes
            if (!current.name.empty())
                nSamples = count;
        } else if (line.starts_with("LIST OF SAMPLES:") || line.starts_with("LIST OF MARKERS:")) {
            ++i; // column header
            for (int k = 0; k < nSamples && i + 1 < lines.size(); ++k) {
                const std::vector<std::string_view> parts = mne::split_whitespace(lines[++i]);
                const std::optional<int> trial = parts.size() >= 2 ? mne::to_int(parts[0]) : std::nullopt;
                const std::optional<double> time = parts.size() >= 2 ? mne::to_double(parts[1]) : std::nullopt;
                if (!trial || !time) {
                    mne::Log::warning("Skipping marker line '{}' in {}", lines[i], filename);
                    continue;
                }
                current.samples.push_back({*trial, *time});
            }
            if (!current.name.empty() && !current.samples.empty())
                markers.push_back(current);
            current = CtfMarker{};
            nSamples = 0;
        }
    }

    return markers;
}

//=============================================================================================================

/**
 * Reads the timing of a CTF dataset from its res4 file (MNE-C read_res4.c, mne/io/ctf/res4.py): samples per trial
 * (int32 at 1288), sampling rate (double at 1296) and pre-trigger samples (int32 at 1316), all big-endian.
 */
static std::filesystem::path ctf_res4_path(const std::string& dsPath)
{
    const std::filesystem::path dir = mne::path_from_utf8(dsPath);
    std::string stem = mne::utf8_from_path(dir.filename());
    if (stem.empty())
        stem = mne::utf8_from_path(dir.parent_path().filename());
    if (stem.ends_with(".ds"))
        stem.resize(stem.size() - 3);
    return dir / mne::path_from_utf8(stem + ".res4");
}

static bool readCtfTiming(const std::string& dsPath, CtfTiming& timing)
{
    const auto res4 = ctf_res4_path(dsPath);
    auto stream = mne::FileByteStream::open(res4, mne::FileByteStream::Mode::Read);
    std::int32_t nSamples = 0;
    std::int32_t preTrigger = 0;
    double sfreq = 0.0;
    if (!stream || !stream->seek(1288) || !stream->read_big_endian(nSamples) || !stream->seek(1296) || !stream->read_big_endian(sfreq) || !stream->seek(1316) || !stream->read_big_endian(preTrigger)) {
        mne::Log::critical("Cannot read the res4 file {}", mne::utf8_from_path(res4));
        return false;
    }
    std::int16_t trials = 0;
    if (!stream->seek(1312) || !stream->read_big_endian(trials) || nSamples <= 0 || trials <= 0 || preTrigger < 0 || preTrigger > nSamples)
        return false;
    timing = {sfreq, nSamples, preTrigger, trials};
    return true;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    mne::CommandLineParser parser("Convert CTF marker files to MNE event format.\n\n"
                                  "Output format: sample 0 event_id (one event per line), where sample counts from the\n"
                                  "start of the data: trial * samples per trial + pre-trigger samples + time * sfreq.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"markers"}, "CTF marker file (default: MarkerFile.mrk of --ds).", "file", {}, mne::CommandLineValueInfo::input_file()});
    parser.add_option({{"ds"}, "CTF .ds directory; its res4 file gives the timing of the markers.", "dir", {}, mne::CommandLineValueInfo::input_file()});
    parser.add_option({{"sfreq"}, "Sampling frequency, for marker files of continuous (single-trial) data.", "Hz", {}, mne::CommandLineValueInfo::number(0)});
    parser.add_option({{"out"}, "Output event file (text format).", "file", {}, mne::CommandLineValueInfo::output_file(true)});
    parser.add_json_option(mne::JSONObject{{"type", "object"}, {"properties", mne::JSONObject{{"file", mne::JSONObject{{"type", "string"}}}, {"sfreq_hz", mne::JSONObject{{"type", "number"}, {"x-unit", "Hz"}, {"exclusiveMinimum", 0}}}, {"samples_per_trial", mne::JSONObject{{"type", "integer"}}}, {"pretrigger_samples", mne::JSONObject{{"type", "integer"}}}, {"event_samples", mne::JSONObject{{"type", "array"}, {"items", mne::JSONObject{{"type", "integer"}}}}}, {"event_ids", mne::JSONObject{{"type", "array"}, {"items", mne::JSONObject{{"type", "integer"}}}}}}}, {"required", mne::JSONArray{"file", "sfreq_hz", "samples_per_trial", "pretrigger_samples", "event_samples", "event_ids"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_convert_ctf_markers", PROGRAM_VERSION);

    const std::string dsPath = parser.value("ds");
    std::string markersFile = parser.value("markers");
    const std::string outFile = parser.value("out");
    if (markersFile.empty() && !dsPath.empty())
        markersFile = mne::utf8_from_path(mne::path_from_utf8(dsPath) / "MarkerFile.mrk");

    if (markersFile.empty()) {
        return parser.fail("usage", "--markers or --ds is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    CtfTiming timing;
    if (!dsPath.empty()) {
        if (!readCtfTiming(dsPath, timing))
            return parser.fail("format", std::format("Cannot read trial timing from {}", dsPath));
    } else if (parser.is_set("sfreq")) {
        timing.sfreq = mne::to_double(parser.value("sfreq")).value_or(0.0);
    }
    if (!std::isfinite(timing.sfreq) || !(timing.sfreq > 0.0)) {
        return parser.fail("usage", "A positive sampling frequency is required: give --ds or --sfreq.");
    }

    // Parse CTF markers
    std::vector<CtfMarker> markers = parseCtfMarkers(markersFile);
    if (markers.empty()) {
        return parser.fail("format", std::format("No markers parsed from: {}", markersFile));
    }

    // Event samples, in file order
    std::vector<std::array<int, 2>> events; // sample, event id
    for (const CtfMarker& marker : markers) {
        mne::Log::info("Marker '{}' (id={}): {} events", marker.name, marker.eventId, static_cast<long long>(marker.samples.size()));
        for (const CtfMarkerSample& sample : marker.samples) {
            if (sample.trial != 0 && timing.nSamples <= 0) {
                return parser.fail("usage", std::format("Marker '{}' is in trial {}; the samples per trial come from --ds.", marker.name, sample.trial));
            }
            const long long offset = static_cast<long long>(sample.trial) * timing.nSamples + timing.preTrigger;
            const double relative = std::round(sample.time * timing.sfreq);
            // An event may coincide with the start of the next trial.
            const double index = relative + static_cast<double>(offset);
            if (sample.trial < 0 || (timing.trials > 0 && sample.trial >= timing.trials) || !std::isfinite(index) || index < 0 || index > std::numeric_limits<int>::max() || (timing.trials > 0 && index >= static_cast<double>(timing.trials) * timing.nSamples)) {
                return parser.fail("format", std::format("Marker '{}' from trial {} lies outside the recording or event sample range.", marker.name, sample.trial));
            }
            events.push_back({static_cast<int>(index), marker.eventId});
        }
    }
    std::ranges::stable_sort(events, {}, [](const std::array<int, 2>& event) { return event[0]; });

    const auto output = mne::path_from_utf8(outFile);
    std::error_code fileError;
    if (std::filesystem::equivalent(output, mne::path_from_utf8(markersFile), fileError) ||
        (!dsPath.empty() && std::filesystem::equivalent(output, ctf_res4_path(dsPath), fileError))) {
        return parser.fail("usage", "Choose an output path distinct from the CTF marker and timing files.");
    }

    // Write MNE event format
    std::ofstream out(mne::path_from_utf8(outFile));
    if (!out) {
        return parser.fail("io", std::format("Cannot open output file: {}", outFile));
    }
    for (const auto& [sample, eventId] : events)
        std::print(out, "{} 0 {}\n", sample, eventId);

    out.close();
    if (!out)
        return parser.fail("io", std::format("Cannot write events to: {}", outFile));
    mne::JSONArray samples, ids;
    if (parser.json_output()) {
        for (const auto& [sample, eventId] : events) {
            samples.append(sample);
            ids.append(eventId);
        }
    }
    mne::Log::info("Written {} events to: {}", static_cast<long long>(events.size()), outFile);
    parser.print_result(mne::JSONObject{{"file", outFile},
                                        {"sfreq_hz", timing.sfreq},
                                        {"samples_per_trial", timing.nSamples},
                                        {"pretrigger_samples", timing.preTrigger},
                                        {"event_samples", samples},
                                        {"event_ids", ids}});
    return 0;
}
