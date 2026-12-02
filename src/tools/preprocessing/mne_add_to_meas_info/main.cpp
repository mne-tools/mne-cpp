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

#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_dir_entry.h>
#include <mne/base/command_line.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <optional>
#include <print>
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
    parser.add_option({{"add"}, "FIFF file containing tags to add.", "name", {}});
    parser.add_option({{"dest"}, "Destination FIFF file to receive additional tags.", "name", {}});
    parser.process(argc, argv, "mne_add_to_meas_info", PROGRAM_VERSION);

    const std::string addName = parser.value("add");
    const std::string destName = parser.value("dest");

    if (addName.empty() || destName.empty()) {
        Log::critical("Both --add and --dest are required.");
        std::print("{}", parser.help_text("mne_add_to_meas_info"));
        return 1;
    }

    Log::info("Source file      : {}", addName);
    Log::info("Destination file : {}", destName);

    // Read all tags from the source file
    FIFFStream addStream(path_from_utf8(addName));
    if (!addStream.open()) {
        Log::critical("Cannot open source file: {}", addName);
        return 1;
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
            Log::critical("Cannot read a tag of {}", addName);
            return 1;
        }
        tag->next = FIFFV_NEXT_SEQ;
        tagsToAdd.push_back(std::move(*tag));
    }
    addStream.close();

    Log::info("{} tags to add", static_cast<int>(tagsToAdd.size()));

    if (tagsToAdd.empty()) {
        Log::info("No tags to add.");
        return 0;
    }

    auto destStream = FIFFStream::open_update(path_from_utf8(destName));
    if (!destStream) {
        Log::critical("Cannot open destination file for update: {}", destName);
        return 1;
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
        Log::critical("Meas info block not found in {}", destName);
        return 1;
    }
    const fiff_long_t afterPos = dir[blockEnd - 1].pos;
    const fiff_long_t blockEndPos = dir[blockEnd].pos;
    std::optional<FIFFTag> after = destStream->read_tag(afterPos);
    if (!after) {
        Log::critical("Cannot read the destination file: {}", destName);
        return 1;
    }

    fiff_long_t first = -1;
    for (std::size_t k = 0; k < tagsToAdd.size(); ++k) {
        FIFFTag& tag = tagsToAdd[k];
        if (k + 1 == tagsToAdd.size()) {
            tag.next = static_cast<fiff_int_t>(blockEndPos);
        }
        const fiff_long_t pos = destStream->write_tag(tag);
        if (first < 0) {
            first = pos;
        }
    }
    after->next = static_cast<fiff_int_t>(first);
    destStream->write_tag(*after, afterPos);
    destStream->close();
    const int nAdded = static_cast<int>(tagsToAdd.size());

    Log::info("{} tags added to {}", nAdded, destName);
    Log::info("done.");

    return 0;
}
