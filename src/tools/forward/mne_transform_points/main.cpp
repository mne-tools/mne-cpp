//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2002
 * @brief    Transform 3D points between coordinate frames using a FIFF coordinate transform.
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

#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <system_error>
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

static int frameFromName(const std::string& name)
{
    const std::string lower = to_lower(name);
    if (lower == "head")
        return FIFFV_COORD_HEAD;
    if (lower == "mri")
        return FIFFV_COORD_MRI;
    if (lower == "device")
        return FIFFV_COORD_DEVICE;
    if (lower == "isotrak")
        return FIFFV_COORD_ISOTRAK;
    if (lower == "hpi")
        return FIFFV_COORD_HPI;
    return -1;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Transform 3D points between coordinate frames.\n\nReads a FIFF coordinate transform and applies it to a set of 3D points.");
    parser.add_help_option();
    parser.add_version_option();

    auto frame = CommandLineValueInfo::one_of({"head", "mri", "device", "isotrak", "hpi"});
    frame.required = true;
    parser.add_option({{"trans"}, "FIFF coordinate transform file.", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"in"}, "Input text file (one x y z point per line in metres).", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output text file (x y z in metres).", "name", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"from"}, "Source frame (head, mri, device, isotrak, hpi).", "name", {}, frame});
    parser.add_option({{"to"}, "Target frame (head, mri, device, isotrak, hpi).", "name", {}, frame});

    const JSONObject frameSchema{{"type", "string"}, {"enum", JSONArray::from_string_list(frame.choices)}};
    const JSONObject path{{"type", "string"}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties", JSONObject{{"trans", path}, {"in", path}, {"out", path}, {"from", frameSchema}, {"to", frameSchema}, {"from_id", JSONObject{{"type", "integer"}, {"description", "Applied source FIFF coordinate frame ID."}}}, {"to_id", JSONObject{{"type", "integer"}, {"description", "Applied destination FIFF coordinate frame ID."}}}, {"unit", JSONObject{{"type", "string"}, {"enum", JSONArray{"m"}}}}, {"points", JSONObject{{"type", "integer"}, {"minimum", 0}, {"description", "Number of transformed points written."}}}}},
                                      {"required", JSONArray{"trans", "in", "out", "from", "to", "from_id", "to_id", "unit", "points"}}});
    parser.set_effects({"observe", "write_file"});
    parser.process(argc, argv, "mne_transform_points", PROGRAM_VERSION);

    const std::string transName = parser.value("trans");
    const std::string inName = parser.value("in");
    const std::string outName = parser.value("out");
    const std::string fromName = parser.value("from");
    const std::string toName = parser.value("to");

    if (transName.empty() || inName.empty() || outName.empty() || fromName.empty() || toName.empty()) {
        if (!parser.json_output()) {
            std::print("{}", parser.help_text("mne_transform_points"));
        }
        return parser.fail("usage", "All options --trans, --in, --out, --from, and --to are required.");
    }

    int fromFrame = frameFromName(fromName);
    int toFrame = frameFromName(toName);

    if (fromFrame < 0) {
        return parser.fail("usage", std::format("Unknown source frame: {}", fromName));
    }
    if (toFrame < 0) {
        return parser.fail("usage", std::format("Unknown target frame: {}", toName));
    }

    const auto output = path_from_utf8(outName);
    std::error_code error;
    if (std::filesystem::equivalent(output, path_from_utf8(transName), error) || std::filesystem::equivalent(output, path_from_utf8(inName), error)) {
        return parser.fail("usage", "The output would overwrite the transform or input points.", "Choose a separate file for --out.");
    }

    // Read the transform between the requested frames (inverted if stored the other way round)
    const auto read = read_trans(path_from_utf8(transName), fromFrame, toFrame);
    if (!read) {
        return parser.fail(read.error());
    }
    const mne::Transform& trans = *read;

    if (!parser.json_output()) {
        Log::info("Read transform: {} -> {}", std::string(mne::Transform::frame_name(trans.from)), std::string(mne::Transform::frame_name(trans.to)));
    }

    // Read input points
    std::ifstream inFile(path_from_utf8(inName));
    if (!inFile) {
        return parser.fail("io", std::format("Cannot open input file: {}", inName));
    }

    std::vector<Vector3f> points;
    std::string rawLine;
    while (std::getline(inFile, rawLine)) {
        const std::string_view line = trimmed(rawLine);
        if (line.empty() || line.starts_with('#'))
            continue;
        const std::vector<std::string_view> parts = split_whitespace(line);
        if (parts.size() < 3) {
            return parser.fail("format", std::format("Invalid line in input file: {}", line));
        }
        const std::optional<double> x = to_double(parts[0]);
        const std::optional<double> y = to_double(parts[1]);
        const std::optional<double> z = to_double(parts[2]);
        if (!x || !y || !z) {
            return parser.fail("format", std::format("Cannot parse coordinates: {}", line));
        }
        const auto valid = [](double value) {
            return std::abs(value) <= std::numeric_limits<float>::max();
        };
        if (!valid(*x) || !valid(*y) || !valid(*z)) {
            return parser.fail("format", std::format("Coordinates must be finite and in range: {}", line));
        }
        points.emplace_back(static_cast<float>(*x), static_cast<float>(*y), static_cast<float>(*z));
    }

    if (inFile.bad()) {
        return parser.fail("io", std::format("Cannot read input file: {}", inName));
    }
    if (!parser.json_output()) {
        Log::info("Read {} points from {}", static_cast<long long>(points.size()), inName);
    }

    // Build matrix from points
    MatrixX3f rr(std::ssize(points), 3);
    for (Eigen::Index i = 0; i < std::ssize(points); ++i)
        rr.row(i) = points[static_cast<std::size_t>(i)].transpose();

    const MatrixX3f transformed = trans.apply_trans(rr);
    if (!transformed.allFinite()) {
        return parser.fail("format", "The transform produced non-finite coordinates.", "Check the transform and the input points in metres.");
    }

    // Write output
    std::ofstream outFile(output);
    if (!outFile) {
        return parser.fail("io", std::format("Cannot open output file: {}", outName));
    }

    for (Eigen::Index i = 0; i < transformed.rows(); ++i)
        outFile << std::format("{:.8f} {:.8f} {:.8f}\n", transformed(i, 0), transformed(i, 1), transformed(i, 2));
    outFile.close();

    if (!outFile) {
        return parser.fail("io", std::format("Cannot write output file: {}", outName));
    }
    if (parser.json_output()) {
        parser.print_result(JSONObject{{"trans", transName}, {"in", inName}, {"out", outName}, {"from", to_lower(fromName)}, {"to", to_lower(toName)}, {"from_id", trans.from}, {"to_id", trans.to}, {"unit", "m"}, {"points", points.size()}});
    } else {
        Log::info("Wrote {} transformed points to {}", static_cast<int>(transformed.rows()), outName);
    }

    return 0;
}
