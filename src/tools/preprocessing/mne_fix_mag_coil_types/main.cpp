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
 * @brief    Fix magnetometer coil types in FIFF files.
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

#include <format>
#include <cstring>
#include <optional>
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

static int process_file(const std::string& name, bool doMagnes, std::string& summary, JSONArray& reports)
{
    auto stream = FIFFStream::open_update(path_from_utf8(name));
    if (!stream) {
        Log::critical("Cannot open file for update: {}", name);
        return -1;
    }

    int found = 0;
    int nMagnes = 0;
    int nCoilNone = 0;

    for (int k = 0; k < stream->nent(); k++) {
        if (stream->dir()[k].kind == FIFF_CH_INFO) {
            std::optional<FIFFTag> tag;
            tag = stream->read_tag(stream->dir()[k].pos);
            // Preserve all bytes except coil_type, including the original channel name and next pointer.
            constexpr std::size_t coilOffset = 5 * sizeof(fiff_int_t);
            if (!tag || tag->type != FIFFT_CH_INFO_STRUCT || tag->size() != 96) {
                Log::critical("Cannot read channel info: {}", name);
                return -1;
            }
            ChannelInfo ch = tag->to_ch_info();

            bool modified = false;

            // Fix Vectorview magnetometer coil type
            if (ch.kind == FIFFV_MEG_CH && (ch.chpos.coil_type == FIFFV_COIL_VV_MAG_T1 || ch.chpos.coil_type == FIFFV_COIL_VV_MAG_T2)) {
                ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
                found++;
                modified = true;
            }

            // Optical, intracranial and other sensor types have their own valid coil ids.
            if (ch.kind == FIFFV_STIM_CH || ch.kind == FIFFV_EOG_CH || ch.kind == FIFFV_ECG_CH || ch.kind == FIFFV_EMG_CH || ch.kind == FIFFV_MISC_CH) {
                if (ch.chpos.coil_type != FIFFV_COIL_NONE) {
                    ch.chpos.coil_type = FIFFV_COIL_NONE;
                    nCoilNone++;
                    modified = true;
                }
            }

            // Fix Magnes coil types
            if (doMagnes && (ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_REF_MEG_CH)) {
                if (ch.chpos.coil_type == FIFFV_COIL_MAGNES_MAG) {
                    ch.chpos.coil_type = FIFFV_COIL_MAGNES_GRAD;
                    found++;
                    nMagnes++;
                    modified = true;
                }
            }

            if (modified) {
                const fiff_int_t coil = ch.chpos.coil_type;
                std::memcpy(tag->data() + coilOffset, &coil, sizeof(coil));
                if (stream->write_tag(*tag, stream->dir()[k].pos) != stream->dir()[k].pos)
                    return -1;
            }
        }
    }

    summary = found ? std::format("fixed {} magnetometer coil types", found)
                    : std::string("no magnetometer coil type fixes");
    if (nCoilNone)
        summary += std::format(" / fixed {} coil_type fields in non MEG/EEG channels", nCoilNone);
    if (doMagnes)
        summary += std::format(" / {} Magnes fixes", nMagnes);

    reports.append(JSONObject{{"file", name}, {"magnetometers", found}, {"magnes", nMagnes}, {"cleared", nCoilNone}});
    stream->close();
    return 0;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "Fix magnetometer coil types in FIFF files.\n\n"
        "Replaces Vectorview T1 and T2 magnetometer coil types with T3.\n"
        "Clears stray coil types on stimulus, EOG, ECG, EMG and miscellaneous channels.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"magnes"}, "Also fix Magnes WH magnetometer coil types.", {}, {}});
    auto paths = CommandLineValueInfo::output_file(true);
    paths.repeatable = true;
    parser.add_positional_argument("files", "FIFF files to process in place.", paths);
    const JSONObject fileSchema{{"type", "object"},
                                {"properties",
                                 JSONObject{{"file", JSONObject{{"type", "string"}}},
                                            {"magnetometers", JSONObject{{"type", "integer"}, {"minimum", 0}}},
                                            {"magnes", JSONObject{{"type", "integer"}, {"minimum", 0}}},
                                            {"cleared", JSONObject{{"type", "integer"}, {"minimum", 0}}}}},
                                {"required", JSONArray{"file", "magnetometers", "magnes", "cleared"}}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties", JSONObject{{"files", JSONObject{{"type", "array"}, {"minItems", 1}, {"items", fileSchema}}}}},
                                      {"required", JSONArray{"files"}}});
    parser.set_effects({"write_file"});
    parser.process(argc, argv, "mne_fix_mag_coil_types", PROGRAM_VERSION);

    bool doMagnes = parser.is_set("magnes");
    const StringList& files = parser.positional_arguments();

    if (files.empty()) {
        return parser.fail("usage", "No input files specified.");
    }
    JSONArray reports;
    int failed = 0;
    for (const std::string& fname : files) {
        std::string summary;
        if (process_file(fname, doMagnes, summary, reports) != 0) {
            Log::critical("{} ... [failed]", fname);
            ++failed;
        } else {
            Log::info("{} ... {} [ok]", fname, summary);
        }
    }

    // A file that could not be updated is a failure of the run, not a remark in
    // passing. Reporting success here made the tool unusable from a script: a
    // batch in which every single file failed still exited zero.
    if (failed) {
        return parser.fail("io", std::format("{} of {} file(s) could not be updated.", failed, files.size()));
    }

    parser.print_result(JSONObject{{"files", reports}});
    return 0;
}
