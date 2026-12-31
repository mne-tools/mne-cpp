//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2001
 * @brief    Mark or update bad channels in a FIFF file.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <format>
#include <string>
#include <string_view>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

static Expected<StringList> readBadChannelList(const std::string& filename)
{
    StringList bads;
    const auto path = path_from_utf8(filename);
    std::ifstream file(path, std::ios::binary);
    std::error_code error;
    if (!file || std::filesystem::is_directory(path, error)) {
        return fail(ErrorCode::Io, "Cannot open bad channel file: {}", filename);
    }
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string_view line = trimmed(raw);
        if (!line.empty() && !line.starts_with('#'))
            bads.emplace_back(line);
    }
    // Only a complete, deliberately empty list may clear the recording's existing marks.
    if (file.bad() || !file.eof()) {
        return fail(ErrorCode::Io, "Cannot read bad channel file: {}", filename);
    }
    return bads;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Mark or update bad channels in a FIFF file.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"bad"}, "Text file listing bad channel names (one per line). An empty list clears all marks.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"fif"}, "FIFF file to modify in place.", "file", {}, CommandLineValueInfo::output_file(true)});
    const JSONObject path{{"type", "string"}};
    const JSONObject channels{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Replacement bad channel names in list order. Empty when cleared."}};
    parser.add_json_option(JSONObject{
        {"type", "object"},
        {"properties", JSONObject{{"file", path}, {"bad_file", path}, {"bad_channels", channels}, {"count", JSONObject{{"type", "integer"}, {"minimum", 0}}}}},
        {"required", JSONArray{"file", "bad_file", "bad_channels", "count"}}});
    parser.process(argc, argv, "mne_mark_bad_channels", PROGRAM_VERSION);

    const std::string badName = parser.value("bad");
    const std::string fifName = parser.value("fif");

    if (fifName.empty() || badName.empty()) {
        return parser.fail("usage", "Both --fif and --bad are required.", "mne_mark_bad_channels --help lists the options.");
    }
    const auto recording = path_from_utf8(fifName);
    std::error_code error;
    if (std::filesystem::equivalent(recording, path_from_utf8(badName), error)) {
        return parser.fail("usage", "The channel list and recording are the same file.", "Choose a separate text file for --bad.");
    }
    const auto list = readBadChannelList(badName);
    if (!list) {
        return parser.fail(list.error());
    }
    if (!std::ifstream(recording)) {
        return parser.fail("io", "Cannot read FIFF file: " + fifName);
    }

    const auto& bads = *list;
    if (!parser.json_output()) {
        if (bads.empty()) {
            Log::warning("Bad channel list is empty.");
        }
        Log::info("Bad channels to mark ({}):", static_cast<long long>(bads.size()));
        for (const std::string& ch : bads) {
            Log::info("  {}", ch);
        }
    }

    // As MNE-C: only the list of bad channels in the file changes, every other tag keeps its bytes
    if (Expected<void> replaced = replace_bad_channels(recording, bads); !replaced) {
        return parser.fail(Error(replaced.error().code, std::format("Cannot update the bad channels of {}: {}", fifName, replaced.error().what())));
    }

    if (parser.json_output()) {
        parser.print_result(JSONObject{{"file", fifName}, {"bad_file", badName}, {"bad_channels", JSONArray::from_string_list(bads)}, {"count", static_cast<std::int64_t>(bads.size())}});
    } else {
        Log::info("Successfully updated bad channels in {}", fifName);
    }
    return 0;
}
