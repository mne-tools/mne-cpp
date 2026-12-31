//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2005
 * @brief    Create topographical EEG layout file from electrode positions in a FIFF file.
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
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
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

/**
 * Azimuthal equidistant projection from 3D electrode positions on a sphere.
 * Projects to a 2D plane preserving angles from the center.
 */
static void azimuthalProjection(const Vector3f& pos, const Vector3f& center,
                                [[maybe_unused]] float radius, float& x, float& y)
{
    const Vector3f d = pos - center;
    const float horizontal = std::hypot(d(0), d(1));
    const float theta = std::atan2(horizontal, d(2));
    // Scale the horizontal direction directly so a flat axis stays exactly flat.
    x = horizontal == 0 ? theta : theta * (d(0) / horizontal);
    y = horizontal == 0 ? 0 : theta * (d(1) / horizontal);
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Create a topographical EEG layout file from electrode positions in a FIFF file.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"fif"}, "FIFF file with EEG channel info.", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output layout file (.lout).", "name", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"width"}, "Channel box width in layout units.", "val", "5.0", CommandLineValueInfo::number(0.01)});
    parser.add_option({{"height"}, "Channel box height in layout units.", "val", "4.0", CommandLineValueInfo::number(0.01)});
    const JSONObject number{{"type", "number"}};
    const JSONObject channel{{"type", "object"},
                             {"properties", JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", 1}}}, {"name", JSONObject{{"type", "string"}}}, {"x", number}, {"y", number}}},
                             {"required", JSONArray{"index", "name", "x", "y"}}};
    parser.add_json_option(JSONObject{
        {"type", "object"},
        {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}, {"output", JSONObject{{"type", "string"}}}, {"unit", JSONObject{{"type", "string"}, {"enum", JSONArray{"layout"}}}}, {"width", number}, {"height", number}, {"channels", JSONObject{{"type", "array"}, {"items", channel}, {"minItems", 1}}}}},
        {"required", JSONArray{"file", "output", "unit", "width", "height", "channels"}}});
    parser.set_effects({"observe", "write_file"});
    parser.process(argc, argv, "mne_make_eeg_layout", PROGRAM_VERSION);

    const std::string fifName = parser.value("fif");
    const std::string outName = parser.value("out");
    const double width = to_double(parser.value("width")).value_or(0.0);
    const double height = to_double(parser.value("height")).value_or(0.0);
    if (fifName.empty() || outName.empty()) {
        return parser.fail("usage", "Both --fif and --out are required.");
    }
    if (!std::isfinite(width) || !std::isfinite(height) || width < 0.01 || height < 0.01) {
        return parser.fail("usage", "The layout requires finite --width and --height of at least 0.01 layout units.");
    }
    const auto input = path_from_utf8(fifName);
    const auto output = path_from_utf8(outName);
    std::error_code error;
    if (std::filesystem::equivalent(input, output, error)) {
        return parser.fail("usage", "The output would overwrite the FIFF recording.", "Choose a separate layout file for --out.");
    }
    auto rawRead = read_raw_fif(input);
    if (!rawRead || rawRead->info.empty()) {
        return parser.fail("io", "Cannot read FIFF file: " + fifName);
    }
    Raw& raw = *rawRead;

    // Collect EEG channel positions
    struct EegCh
    {
        std::string name;
        Vector3f pos;
    };
    std::vector<EegCh> eegChannels;

    for (int i = 0; i < raw.info.nchan; i++) {
        if (raw.info.chs[i].kind == FIFFV_EEG_CH) {
            EegCh ch;
            ch.name = raw.info.chs[i].ch_name;
            ch.pos = Vector3f(raw.info.chs[i].chpos.r0(0),
                              raw.info.chs[i].chpos.r0(1),
                              raw.info.chs[i].chpos.r0(2));
            if (!ch.pos.allFinite() || ch.pos.norm() < 1e-10f) {
                return parser.fail("invalid_position", "Undefined electrode position for " + ch.name + ".",
                                   "Check the montage with mne_check_eeg_locations before generating a layout.");
            }
            eegChannels.push_back(std::move(ch));
        }
    }

    if (eegChannels.empty()) {
        return parser.fail("not_found", "No EEG channels found in " + fifName);
    }
    const auto eegChannelCount = static_cast<long long>(eegChannels.size());

    if (!parser.json_output())
        Log::info("{} EEG channels found.", eegChannelCount);

    // Compute center of mass for a simple sphere fit
    Vector3f center = Vector3f::Zero();
    for (const EegCh& ch : eegChannels) {
        center += ch.pos;
    }
    center /= static_cast<float>(eegChannels.size());

    // Compute average radius
    float radius = 0.0f;
    for (const EegCh& ch : eegChannels) {
        radius += (ch.pos - center).norm();
    }
    radius /= static_cast<float>(eegChannels.size());

    if (!parser.json_output())
        Log::info("Sphere center: {:.3f} {:.3f} {:.3f} m, radius: {:.3f} m", center(0), center(1), center(2), radius);

    // Project to 2D
    std::vector<float> xs, ys;
    for (const EegCh& ch : eegChannels) {
        if (!std::isfinite(radius) || (ch.pos - center).norm() < 1e-10f) {
            return parser.fail("invalid_position", "Cannot determine a projection direction for " + ch.name + ".",
                               "Check the montage for missing or coincident electrodes.");
        }
        float x, y;
        azimuthalProjection(ch.pos, center, radius, x, y);
        xs.push_back(x);
        ys.push_back(y);
    }

    // Normalize to layout coordinates
    float xmin = *std::min_element(xs.begin(), xs.end());
    float xmax = *std::max_element(xs.begin(), xs.end());
    float ymin = *std::min_element(ys.begin(), ys.end());
    float ymax = *std::max_element(ys.begin(), ys.end());

    // A flat axis has no extent to scale. Centre it instead of placing it at one edge.
    const auto project = [](float value, float low, float high) {
        return high - low < 1e-10f ? 50.0f : 5.0f + 90.0f * (value - low) / (high - low);
    };

    std::ofstream out(output);
    if (!out) {
        return parser.fail("io", "Cannot open output file: " + outName);
    }
    JSONArray channels;
    for (std::size_t i = 0; i < eegChannels.size(); ++i) {
        const float nx = project(xs[i], xmin, xmax);
        const float ny = project(ys[i], ymin, ymax);
        out << std::format("{} {:.2f} {:.2f} {:.2f} {:.2f} {}\n", i + 1, tie_away_from_zero(nx, 2), tie_away_from_zero(ny, 2),
                           tie_away_from_zero(width, 2), tie_away_from_zero(height, 2), eegChannels[i].name);
        if (parser.json_output()) {
            channels.append(JSONObject{{"index", static_cast<std::int64_t>(i + 1)}, {"name", eegChannels[i].name}, {"x", nx}, {"y", ny}});
        }
    }
    out.close();
    if (!out) {
        return parser.fail("io", "Cannot write layout file: " + outName);
    }
    if (!parser.json_output()) {
        Log::info("Layout written to {} ({} channels)", outName, eegChannelCount);
        return 0;
    }
    parser.print_result(JSONObject{{"file", fifName}, {"output", outName}, {"unit", "layout"}, {"width", width}, {"height", height}, {"channels", std::move(channels)}});
    return 0;
}
