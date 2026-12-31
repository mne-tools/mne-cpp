//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2006
 * @brief    Add tags from one FIFF file to the meas_info block of another.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <format>
#include <string>
#include <vector>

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
    CommandLineParser parser("Add tags from one FIFF file to the meas_info block of another.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"add"}, "FIFF file containing tags to add.", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"dest"}, "Destination FIFF file to receive additional tags.", "name", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"source", JSONObject{{"type", "string"}}},
                                                  {"tags_added", JSONObject{{"type", "integer"}}}}},
                                      {"required", JSONArray{"file", "source", "tags_added"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_add_to_meas_info", PROGRAM_VERSION);

    const std::string addName = parser.value("add");
    const std::string destName = parser.value("dest");

    if (addName.empty() || destName.empty()) {
        return parser.fail("usage", "Both --add and --dest are required.");
    }

    Log::info("Source file      : {}", addName);
    Log::info("Destination file : {}", destName);

    // Read all tags from the source file
    FIFFStream addStream(path_from_utf8(addName));
    if (!addStream.open()) {
        return parser.fail("io", std::format("Cannot open source file: {}", addName));
    }

    // As MNE-C: every tag but the file header and the NOPs, blocks included, chained sequentially; the directory
    // ends with a sentinel that is no tag
    std::vector<FIFFTag> tagsToAdd;
    for (const FIFFDirEntry& entry : addStream.dir()) {
        if (entry.pos < 0 || entry.kind == FIFF_FILE_ID || entry.kind == FIFF_DIR_POINTER || entry.kind == FIFF_DIR ||
            entry.kind == FIFF_FREE_LIST || entry.kind == FIFF_NOP) {
            continue;
        }
        std::optional<FIFFTag> tag = addStream.read_tag(entry.pos);
        if (!tag) {
            return parser.fail("format", std::format("Cannot read a tag of {}", addName));
        }
        tag->next = FIFFV_NEXT_SEQ;
        tagsToAdd.push_back(std::move(*tag));
    }
    addStream.close();

    Log::info("{} tags to add", static_cast<int>(tagsToAdd.size()));

    if (tagsToAdd.empty()) {
        Log::info("No tags to add.");
        parser.print_result(JSONObject{{"file", destName}, {"source", addName}, {"tags_added", 0}});
        return 0;
    }

    auto destStream = FIFFStream::open_update(path_from_utf8(destName));
    if (!destStream) {
        return parser.fail("io", std::format("Cannot open destination file for update: {}", destName));
    }

    // As MNE-C (fiff_insert_after): the tags go to the end of the file, and the tag before the end of the
    // measurement info block points to them, the last of them back to that block end
    const std::vector<FIFFDirEntry>& dir = destStream->dir();
    std::ptrdiff_t blockEnd = -1;
    for (std::ptrdiff_t k = 1; k < std::ssize(dir) && blockEnd < 0; ++k) {
        if (dir[k].kind != FIFF_BLOCK_END) {
            continue;
        }
        const std::optional<FIFFTag> tag = destStream->read_tag(dir[k].pos);
        const std::int32_t* block = tag ? tag->to_int() : nullptr;
        if (block && *block == FIFFB_MEAS_INFO) {
            blockEnd = k;
        }
    }
    if (blockEnd < 0) {
        return parser.fail("format", std::format("Meas info block not found in {}", destName));
    }
    const fiff_long_t afterPos = dir[blockEnd - 1].pos;
    const fiff_long_t blockEndPos = dir[blockEnd].pos;
    std::optional<FIFFTag> after = destStream->read_tag(afterPos);
    if (!after) {
        return parser.fail("format", std::format("Cannot read the destination file: {}", destName));
    }

    if (blockEndPos < 0 || blockEndPos > std::numeric_limits<fiff_int_t>::max()) {
        return parser.fail("format", "The measurement info offset cannot be represented in a FIFF tag.");
    }
    fiff_long_t first = -1;
    for (std::size_t k = 0; k < tagsToAdd.size(); ++k) {
        FIFFTag& tag = tagsToAdd[k];
        if (k + 1 == tagsToAdd.size()) {
            tag.next = static_cast<fiff_int_t>(blockEndPos);
        }
        const fiff_long_t pos = destStream->write_tag(tag);
        if (pos < 0 || (first < 0 && pos > std::numeric_limits<fiff_int_t>::max())) {
            return parser.fail("io", "Cannot link the new tags at this file position.");
        }
        if (first < 0) {
            first = pos;
        }
    }
    after->next = static_cast<fiff_int_t>(first);
    if (destStream->write_tag(*after, afterPos) != afterPos) {
        return parser.fail("io", "Cannot update the measurement info link.");
    }
    destStream->close();
    const int nAdded = static_cast<int>(tagsToAdd.size());

    Log::info("{} tags added to {}", nAdded, destName);
    Log::info("done.");

    parser.print_result(JSONObject{{"file", destName},
                                   {"source", addName},
                                   {"tags_added", nAdded}});
    return 0;
}
