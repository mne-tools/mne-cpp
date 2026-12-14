//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_tool_oracle.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Command-line tests of mne_acq info, record and view on FIFF files written by MNE-Python.
 *           Reference values are generated with MNE-Python 1.13 (read_raw_fif, find_events) by
 *           data/make_acq_fixtures.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <mne/base/raster_image.h>
#include <mne/base/process.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <utility>
#include <format>
#include <string>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <string_view>

namespace
{

struct ToolResult
{
    int exitCode = -1;
    std::string out;
    std::string err;
};

/** Process output as text, with Windows line ends (\r\n) as \n. */
std::string outputText(std::string text)
{
    for (std::size_t pos = text.find("\r\n"); pos != std::string::npos; pos = text.find("\r\n", pos)) {
        text.erase(pos, 1);
    }
    return text;
}

std::string toolPath()
{
    return mne::utf8_from_path(mne::executable_dir()) + std::string("/../bin/mne_acq");
}

ToolResult run(const mne::StringList& arguments, const std::vector<std::pair<std::string, std::string>>& environment)
{
    mne::ProcessOptions options;
    options.environment = environment;
    options.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult process = mne::run_process(mne::path_from_utf8(toolPath()), arguments, options);
    ToolResult result;
    if (process.timed_out) {
        result.err = std::string("timed out");
        return result;
    }
    result.exitCode = process.started && !process.crashed ? process.exit_code : -1;
    result.out = outputText(process.std_out);
    result.err = outputText(process.std_err);
    return result;
}

ToolResult runTool(const mne::StringList& arguments)
{
    return run(arguments, {});
}

/** Runs mne_acq view offscreen: the window is an SDL3 window where mne_viz_sdl is built, otherwise a Qt window. */
ToolResult runView(const mne::StringList& arguments)
{
    mne::StringList viewArguments{std::string("view")};
    viewArguments.insert(viewArguments.end(), arguments.begin(), arguments.end());
    return run(viewArguments, {{"QT_QPA_PLATFORM", "offscreen"}, {"SDL_VIDEODRIVER", "dummy"}});
}

/** The description of the FIFF fixtures by MNE-Python (data/make_acq_fixtures.py). */
mne::JSONObject fixtureOracle()
{
    const auto text = mne::read_text_file(mne::path_from_utf8(MNE_ACQ_FIXTURES "/acq_fixtures.json"));
    return text.has_value() ? mne::JSONDocument::from_json(*text).object() : mne::JSONObject();
}

/** Whether @p text has a line of @p start, then the words of @p kind and @p unit apart by white space, as the
 *  multi-line regular expression "^  name\\s+kind\\s+unit$". */
bool hasLine(const std::string& text, const std::string& start, const std::string& kind, const std::string& unit)
{
    for (const std::string& line : mne::split(text, '\n')) {
        if (!line.starts_with(start)) {
            continue;
        }
        const std::string expected = kind + " " + unit;
        if (mne::split_whitespace(std::string_view(line).substr(start.size())) == mne::split_whitespace(expected)) {
            return true;
        }
    }
    return false;
}

std::string fixtureUri(const char* file, const char* query = "")
{
    return std::string("fiff://") + std::string(MNE_ACQ_FIXTURES "/") + file + query;
}

/** How mne_acq info names the kind of a channel MNE-Python reports as @p type. */
std::string kindLabel(const std::string& type)
{
    if (type == std::string("grad") || type == std::string("mag")) {
        return std::string("MEG");
    }
    if (type == std::string("stim")) {
        return std::string("stim");
    }
    if (type == std::string("misc")) {
        return std::string("other");
    }
    std::string upper = type;
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return upper;
}

/** How mne_acq info writes the FIFF @p unit with the power of ten @p unitMul. */
std::string unitLabel(int unit, int unitMul)
{
    std::string label;
    switch (unit) {
        case 201: // FIFF_UNIT_T_M
            label = std::string("T/m");
            break;
        case 112: // FIFF_UNIT_T
            label = std::string("T");
            break;
        case 107: // FIFF_UNIT_V
            label = std::string("V");
            break;
        default:
            return {};
    }
    return unitMul == 0 ? label : std::format("1e{} {}", unitMul, label);
}

} // namespace

//=============================================================================================================
/**
 * Runs the built mne_acq on the FIFF fixtures and compares its output with MNE-Python's description of them.
 */
class TestMneAcqToolOracle
{
public:
    void initTestCase();
    void infoDescribesFiffChannels();
    void recordKeepsFiffEvents();
    void viewShowsEveryChannelKind();
};

//=============================================================================================================

void TestMneAcqToolOracle::initTestCase()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath())) && !std::filesystem::exists(mne::path_from_utf8(toolPath() + std::string(".exe")))) {
        MNE_SKIP("mne_acq was not built");
    }
    MNE_VERIFY2(!fixtureOracle().empty(), "data/acq_fixtures.json is missing");
}

//=============================================================================================================

void TestMneAcqToolOracle::infoDescribesFiffChannels()
{
    const mne::JSONObject oracle = fixtureOracle();
    MNE_VERIFY2(!oracle.empty(), "acq_fixtures.json is missing");
    const mne::JSONObject kinds = oracle.value(std::string("kinds")).to_object();
    const ToolResult info = runTool({std::string("info"), fixtureUri("acq_kinds_raw.fif")});
    MNE_VERIFY2(info.exitCode == 0, (info.out + info.err));
    MNE_VERIFY2(info.out.contains(std::format("float64, {} Hz", kinds.value(std::string("sfreq")).to_double())), info.out);
    const mne::JSONArray channels = kinds.value(std::string("channels")).to_array();
    MNE_COMPARE(channels.size(), 8);
    for (const auto& value : channels) {
        const mne::JSONObject channel = value.to_object();
        const std::string name = channel.value(std::string("name")).to_std_string();
        const std::string kind = kindLabel(channel.value(std::string("type")).to_std_string());
        const std::string unit = unitLabel(channel.value(std::string("unit")).to_int(), channel.value(std::string("unit_mul")).to_int());
        MNE_VERIFY2(hasLine(info.out, std::format("  {} ", name), kind, unit), (name + std::string(": ") + info.out));
    }

    const mne::JSONObject ints = oracle.value(std::string("int")).to_object();
    const ToolResult intInfo = runTool({std::string("info"), fixtureUri("acq_int_raw.fif")});
    MNE_VERIFY2(intInfo.exitCode == 0, (intInfo.out + intInfo.err));
    MNE_VERIFY2(intInfo.out.contains(std::format("int32, {} Hz", ints.value(std::string("sfreq")).to_double())), intInfo.out);
    for (const auto& value : ints.value(std::string("channels")).to_array()) {
        MNE_VERIFY2(intInfo.out.contains(value.to_object().value(std::string("name")).to_std_string()), intInfo.out);
    }
}

//=============================================================================================================

void TestMneAcqToolOracle::recordKeepsFiffEvents()
{
    // Every sample and every trigger of the stim channel, as mne.find_events finds them
    const mne::JSONObject kinds = fixtureOracle().value(std::string("kinds")).to_object();
    const int samples = kinds.value(std::string("n_times")).to_int();
    const std::size_t events = kinds.value(std::string("events")).to_array().size();
    MNE_VERIFY(samples > 0 && events > 0);
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string path = mne::utf8_from_path(dir.file_path("kinds_raw.fif"));
    const ToolResult record = runTool({std::string("record"), fixtureUri("acq_kinds_raw.fif", "?realtime=0"), path});
    MNE_VERIFY2(record.exitCode == 0, (record.out + record.err));
    MNE_VERIFY2(record.out.contains(std::format("Recorded {} samples (0 lost) and {} events", samples, events)), record.out);
}

//=============================================================================================================

void TestMneAcqToolOracle::viewShowsEveryChannelKind()
{
    // The file is replayed unpaced; the window closes when the source ends, after every sample of the file
    const mne::JSONObject kinds = fixtureOracle().value(std::string("kinds")).to_object();
    const int samples = kinds.value(std::string("n_times")).to_int();
    MNE_VERIFY(samples > 0);
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string shot = mne::utf8_from_path(dir.file_path("kinds.png"));
    const ToolResult view = runView({fixtureUri("acq_kinds_raw.fif", "?realtime=0"), std::string("--window"), std::string("2"),
                                     std::string("--screenshot"), shot});
    if (view.exitCode == 2 && view.err.contains(std::string("display library"))) {
        MNE_SKIP("mne_acq was built without a display library");
    }
    MNE_VERIFY2(view.exitCode == 0, (view.out + view.err));
    MNE_VERIFY2(view.out.contains(std::format("Showed {} samples", samples)), view.out);

    // Every channel kind is drawn in its own colour: MEG, EEG, EOG, ECG, EMG and the stimulus channel
    const auto image = mne::RasterImage::load_png(mne::path_from_utf8(shot));
    MNE_VERIFY(image.has_value());
    MNE_COMPARE(std::pair(image->width(), image->height()), std::pair(1200, 700));
    constexpr std::array<std::pair<const char*, mne::RGB>, 6> colors = {{{"MEG", mne::RGB{20, 90, 180}},
                                                                         {"EEG", mne::RGB{170, 55, 10}},
                                                                         {"EOG", mne::RGB{130, 0, 130}},
                                                                         {"ECG", mne::RGB{190, 15, 45}},
                                                                         {"EMG", mne::RGB{20, 110, 20}},
                                                                         {"STIM", mne::RGB{180, 100, 0}}}};
    std::array<int, colors.size()> counts{};
    for (int y = 0; y < image->height(); ++y) {
        for (int x = 0; x < image->width(); ++x) {
            const mne::RGB pixel = image->pixel(x, y);
            for (std::size_t k = 0; k < colors.size(); ++k) {
                counts[k] += pixel == colors[k].second ? 1 : 0;
            }
        }
    }
    for (std::size_t k = 0; k < colors.size(); ++k) {
        MNE_VERIFY2(counts[k] > 0, colors[k].first);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneAcqToolOracle, MNE_TEST(infoDescribesFiffChannels), MNE_TEST(recordKeepsFiffEvents), MNE_TEST(viewShowsEveryChannelKind))
