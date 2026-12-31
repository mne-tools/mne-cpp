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
 * @brief    Toggle skip tags in raw data (in-place).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <format>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Toggle skip tags in raw FIFF data.\n\n"
                             "This modifies the file in-place, toggling FIFF_DATA_SKIP tags\n"
                             "between active (skip) and inactive (unskip) states.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"raw"}, "Input raw FIFF file (modified in-place).", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"disabled", JSONObject{{"type", "integer"}}},
                                                  {"enabled", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "disabled", "enabled"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_toggle_skips", PROGRAM_VERSION);

    const std::string rawFile = parser.value("raw");
    if (rawFile.empty()) {
        return parser.fail("usage", "--raw is required.");
    }

    // Open file for update
    auto stream = FIFFStream::open_update(path_from_utf8(rawFile));
    if (!stream) {
        return parser.fail("io", std::format("Cannot open FIFF file for update: {}", rawFile));
    }

    // As MNE-C: a skip is turned off by renaming it FIFF_MNE_DATA_SKIP_NOP, which readers ignore, and on again
    int turnedOff = 0;
    int turnedOn = 0;
    for (const FIFFDirEntry& entry : stream->dir()) {
        if (entry.kind != FIFF_DATA_SKIP && entry.kind != FIFF_MNE_DATA_SKIP_NOP) {
            continue;
        }
        std::optional<FIFFTag> tag = stream->read_tag(entry.pos);
        if (!tag) {
            return parser.fail("format", std::format("Cannot read the tag at position {}.", static_cast<long long>(entry.pos)));
        }
        const bool on = tag->kind == FIFF_DATA_SKIP;
        tag->kind = on ? FIFF_MNE_DATA_SKIP_NOP : FIFF_DATA_SKIP;
        if (stream->write_tag(*tag, entry.pos) != entry.pos) {
            return parser.fail("io", std::format("Cannot update the skip at position {}.", static_cast<long long>(entry.pos)));
        }
        ++(on ? turnedOff : turnedOn);
    }
    stream->close();

    Log::info("{} skips turned off, {} skips turned on in {}", turnedOff, turnedOn, rawFile);
    parser.print_result(JSONObject{{"file", rawFile},
                                   {"disabled", turnedOff},
                                   {"enabled", turnedOn}});
    return 0;
}
