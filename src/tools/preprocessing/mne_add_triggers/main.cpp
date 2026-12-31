//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2001
 * @brief    Add trigger events to raw data's STI channel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <cstdint>
#include <set>
#include <format>
#include <string>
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

struct TriggerEvent
{
    int sample;
    int value;
};

//=============================================================================================================

static Expected<std::vector<TriggerEvent>> read_trigger_file(const std::string& filename)
{
    std::vector<TriggerEvent> triggers;
    std::ifstream file(path_from_utf8(filename));
    if (!file) {
        return fail(ErrorCode::Io, "Cannot open trigger file: {}", filename);
    }
    std::string raw;
    int lineNumber = 0;
    std::set<int> samples;
    while (std::getline(file, raw)) {
        ++lineNumber;
        const std::string_view line = trimmed(raw);
        if (line.empty() || line.starts_with('#'))
            continue;
        const std::vector<std::string_view> parts = split_whitespace(line);
        if (parts.size() != 2) {
            return fail(ErrorCode::Format, "Expected sample and event value at line {}.", lineNumber);
        }
        const auto sample = to_int(parts[0]);
        const auto value = to_int(parts[1]);
        if (!sample || !value || static_cast<double>(static_cast<float>(*value)) != *value) {
            return fail(ErrorCode::Format, "Invalid sample or event value at line {}.", lineNumber);
        }
        if (!samples.insert(*sample).second) {
            return fail(ErrorCode::Format, "Duplicate trigger at sample {}.", *sample);
        }
        triggers.push_back({*sample, *value});
    }
    if (file.bad()) {
        return fail(ErrorCode::Io, "Read failed: {}", filename);
    }
    return triggers;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Add trigger events to raw data's STI channel.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"raw"}, "Input raw FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"trg"}, "Trigger file (absolute sample and integer event value per line).", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"channel", JSONObject{{"type", "string"}}},
                                                  {"first_sample", JSONObject{{"type", "integer"}}},
                                                  {"last_sample", JSONObject{{"type", "integer"}}},
                                                  {"triggers_added", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "channel", "first_sample", "last_sample", "triggers_added"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_add_triggers", PROGRAM_VERSION);

    const std::string rawFile = parser.value("raw");
    const std::string trgFile = parser.value("trg");
    const std::string outFile = parser.value("out");

    if (rawFile.empty()) {
        return parser.fail("usage", "--raw is required.");
    }
    if (trgFile.empty()) {
        return parser.fail("usage", "--trg is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }
    std::error_code pathError;
    if (std::filesystem::equivalent(path_from_utf8(rawFile), path_from_utf8(outFile), pathError)) {
        return parser.fail("usage", "Choose a separate output file to preserve the input recording.");
    }

    // Read trigger file
    const auto parsed = read_trigger_file(trgFile);
    if (!parsed) {
        return parser.fail(parsed.error());
    }
    const auto& triggers = *parsed;
    if (triggers.empty()) {
        return parser.fail("format", std::format("No triggers read from: {}", trgFile));
    }
    Log::info("Read {} trigger events from {}", static_cast<long long>(triggers.size()), trgFile);

    // Open raw data
    auto read = read_raw_fif(path_from_utf8(rawFile));
    if (!read || read->info.empty()) {
        return parser.fail("format", std::format("Cannot read raw data from: {}", rawFile));
    }

    Raw& raw = *read;

    // Find STI channel (prefer STI 014, fallback to first stim channel)
    int stiIdx = -1;
    for (int i = 0; i < std::ssize(raw.info.chs); ++i) {
        const auto& ch = raw.info.chs[i];
        if (ch.kind != FIFFV_STIM_CH)
            continue;
        if (stiIdx < 0)
            stiIdx = i;
        if (same_channel(ch.ch_name, "STI 014")) {
            stiIdx = i;
            break;
        }
    }

    if (stiIdx < 0) {
        return parser.fail("not_found", "No STI/stimulus channel found in data.");
    }
    Log::info("Using stimulus channel: {} (index {})", raw.info.chs[stiIdx].ch_name, stiIdx);

    // Read all data
    MatrixXd data;
    MatrixXd times;
    if (!raw.read_raw_segment(data, times)) {
        return parser.fail("format", "Cannot read raw data segment.");
    }

    // Add triggers
    int nAdded = 0;
    for (const TriggerEvent& evt : triggers) {
        const auto col = static_cast<std::int64_t>(evt.sample) - raw.first_samp;
        if (col < 0 || col >= data.cols()) {
            return parser.fail("usage", std::format("Trigger sample {} is outside the recording [{}, {}].", evt.sample, raw.first_samp, raw.last_samp));
        }
        data(stiIdx, col) = static_cast<double>(evt.value);
        ++nAdded;
    }
    Log::info("Added {} trigger events.", nAdded);

    // Write output
    RowVectorXd cals;
    auto outStream = FIFFStream::start_writing_raw(path_from_utf8(outFile), raw.info, cals);
    if (!outStream) {
        return parser.fail("io", std::format("Cannot open output file: {}", outFile));
    }

    fiff_int_t firstSample = raw.first_samp;
    outStream->write_int(FIFF_FIRST_SAMPLE, &firstSample);

    int chunkSize = 10000;
    for (int start = 0; start < data.cols(); start += chunkSize) {
        int end = std::min(start + chunkSize, static_cast<int>(data.cols()));
        MatrixXd chunk = data.block(0, start, data.rows(), end - start);
        if (!outStream->write_raw_buffer(chunk, cals)) {
            return parser.fail("io", std::format("Cannot write the raw buffer at sample {} to {}.", raw.first_samp + start, outFile));
        }
    }
    outStream->finish_writing_raw(&raw.annotations, raw.info.meas_date);

    Log::info("Written modified raw data to: {}", outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"channel", raw.info.chs[stiIdx].ch_name},
                                   {"first_sample", raw.first_samp},
                                   {"last_sample", raw.last_samp},
                                   {"triggers_added", nAdded}});
    return 0;
}
