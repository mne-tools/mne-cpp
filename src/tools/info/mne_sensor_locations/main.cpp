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
 * @brief    Export sensor locations from a measurement FIFF file to text.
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

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <string>
#include <system_error>
#include <utility>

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
    CommandLineParser parser("Export sensor locations to text.\n\n"
                             "Reads channel locations from a measurement FIFF file and writes\n"
                             "channel_name x y z in meters for MEG, reference MEG and EEG channels.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"meas"}, "Measurement FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output text file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"frame"}, "Coordinate frame: \"head\" (default) or \"device\".", "frame", "head", CommandLineValueInfo::one_of({"head", "device"})});
    const JSONObject coordinate{{"type", "number"}, {"x-unit", "m"}};
    const JSONObject sensor{{"type", "object"},
                            {"properties", JSONObject{{"name", JSONObject{{"type", "string"}}}, {"kind", JSONObject{{"type", "string"}, {"enum", JSONArray{"meg", "ref_meg", "eeg"}}}}, {"x", coordinate}, {"y", coordinate}, {"z", coordinate}}},
                            {"required", JSONArray{"name", "kind", "x", "y", "z"}}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}, {"output", JSONObject{{"type", "string"}}}, {"frame", JSONObject{{"type", "string"}, {"enum", JSONArray{"head", "device"}}}}, {"unit", JSONObject{{"type", "string"}, {"enum", JSONArray{"m"}}}}, {"sensors", JSONObject{{"type", "array"}, {"items", sensor}}}}},
                                      {"required", JSONArray{"file", "output", "frame", "unit", "sensors"}}});
    parser.process(argc, argv, "mne_sensor_locations", PROGRAM_VERSION);

    const std::string measFile = parser.value("meas");
    const std::string outFile = parser.value("out");
    const std::string frame = to_lower(parser.value("frame"));

    if (measFile.empty() || outFile.empty()) {
        return parser.fail("usage", "Both --meas and --out are required.", "mne_sensor_locations --help lists the options.");
    }
    if (frame != "head" && frame != "device") {
        return parser.fail("usage", "--frame must be \"head\" or \"device\".");
    }

    const auto input = path_from_utf8(measFile);
    const auto output = path_from_utf8(outFile);
    std::error_code error;
    if (std::filesystem::equivalent(input, output, error)) {
        return parser.fail("usage", "The output would overwrite the measurement file.", "Choose a separate text file for --out.");
    }
    FIFFStream stream(input);
    if (!stream.open()) {
        return parser.fail("io", std::format("Cannot open FIFF file: {}", measFile));
    }

    Info info;
    std::shared_ptr<FIFFDirNode> infoNode;
    if (!stream.read_meas_info(stream.dirtree(), info, infoNode)) {
        return parser.fail("format", std::format("Cannot read measurement info from: {}", measFile));
    }
    stream.close();

    // Validate all positions before touching the destination. A same-frame export needs no transform.
    const bool device = frame == "device";
    const auto& transform = info.dev_head_t;
    const bool canTransform = transform.from == FIFFV_COORD_DEVICE && transform.to == FIFFV_COORD_HEAD &&
        transform.trans.allFinite() && transform.invtrans.allFinite() &&
        (transform.trans * transform.invtrans).isIdentity();
    std::string text;
    JSONArray sensors;
    int count = 0;
    for (const auto& ch : info.chs) {
        const bool eeg = ch.kind == FIFFV_EEG_CH;
        if (!eeg && ch.kind != FIFFV_MEG_CH && ch.kind != FIFFV_REF_MEG_CH) {
            continue;
        }
        // FIFF stores EEG positions in the head frame and MEG coil origins in the device frame.
        std::array<float, 3> pos{ch.chpos.r0[0], ch.chpos.r0[1], ch.chpos.r0[2]};
        // Check the original location before translation can turn an undefined EEG position into a plausible one.
        if (eeg && std::hypot(pos[0], pos[1], pos[2]) < 1e-10f) {
            return parser.fail("invalid_position", std::format("Channel {} has an undefined EEG position.", ch.ch_name),
                               "Check the montage with mne_check_eeg_locations.");
        }
        const bool inDeviceFrame = ch.coord_frame == FIFFV_COORD_DEVICE;
        if (inDeviceFrame != device) {
            if (!canTransform) {
                return parser.fail("invalid_transform", std::format("Cannot place {} in the {} frame without a valid device-to-head transform.", ch.ch_name, frame),
                                   "Use a recording with a matching device-to-head transform or export sensors in their original frame.");
            }
            if (device) {
                Transform::apply_inverse_trans(pos.data(), transform, true);
            } else {
                Transform::apply_trans(pos.data(), transform, true);
            }
        }
        const auto [x, y, z] = pos;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
            return parser.fail("invalid_position", std::format("Channel {} has a non-finite position in the {} frame.", ch.ch_name, frame),
                               "Check the sensor locations in the measurement file.");
        }
        text += std::format("{:<20} {:12.6f} {:12.6f} {:12.6f}\n", ch.ch_name, tie_away_from_zero(x, 6), tie_away_from_zero(y, 6), tie_away_from_zero(z, 6));
        if (parser.json_output()) {
            sensors.append(JSONObject{{"name", ch.ch_name}, {"kind", eeg ? "eeg" : (ch.kind == FIFFV_REF_MEG_CH ? "ref_meg" : "meg")}, {"x", x}, {"y", y}, {"z", z}});
        }
        ++count;
    }

    std::ofstream out(output);
    out << text;
    out.close();
    if (!out) {
        return parser.fail("io", std::format("Cannot write sensor locations to {}", outFile), "Check the output directory and available space.");
    }
    if (parser.json_output()) {
        parser.print_result(JSONObject{{"file", measFile}, {"output", outFile}, {"frame", frame}, {"unit", "m"}, {"sensors", std::move(sensors)}});
    } else {
        Log::info("Wrote {} sensor locations to {} (frame: {}, meters)", count, outFile, frame);
    }
    return 0;
}
