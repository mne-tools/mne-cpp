//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2004
 * @brief    Copy processing history block between FIFF files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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
    CommandLineParser parser("Copy processing history block from one FIFF file to another.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"from"}, "Source FIFF file containing processing history.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"to"}, "Destination FIFF file (will be modified).", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"source", JSONObject{{"type", "string"}}},
                                                  {"file", JSONObject{{"type", "string"}}}}},
                                      {"required", JSONArray{"source", "file"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_copy_processing_history", PROGRAM_VERSION);

    const std::string fromFile = parser.value("from");
    const std::string toFile = parser.value("to");

    if (fromFile.empty()) {
        return parser.fail("usage", "--from is required.");
    }
    if (toFile.empty()) {
        return parser.fail("usage", "--to is required.");
    }

    if (!FIFFStream::copy_processing_history(path_from_utf8(fromFile), path_from_utf8(toFile))) {
        return parser.fail("io", std::format("Failed to copy processing history from {} to {}", fromFile, toFile));
    }

    Log::info("Successfully copied processing history from {} to {}", fromFile, toFile);
    parser.print_result(JSONObject{{"source", fromFile},
                                   {"file", toFile}});
    return 0;
}
