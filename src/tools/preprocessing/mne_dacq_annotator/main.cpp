//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2009
 * @brief    CLI event annotation tool for FIFF measurement files.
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
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <limits>
#include <string>
#include <string_view>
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

// Parses a number as QString::toDouble: an infinity when it overflows, 0 when it is no number
static double toDouble(std::string_view text)
{
    if (const std::optional<double> value = to_double(text)) {
        return *value;
    }
    // to_double rejects a number beyond the double range, for which QString returns an infinity
    const std::string number(trimmed(text));
    char* end = nullptr;
    const double parsed = std::strtod(number.c_str(), &end);
    return !number.empty() && end == number.c_str() + number.size() && std::isinf(parsed) ? parsed : 0.0;
}

//=============================================================================================================

struct EventEntry
{
    int sample;
    int before;
    int after;
    std::string comment;
};

//=============================================================================================================

static Expected<std::vector<EventEntry>> read_event_file(const std::string& fileName, bool overwriting)
{
    std::vector<EventEntry> events;
    std::ifstream file(path_from_utf8(fileName));
    if (!file)
        return fail(ErrorCode::Io, "Cannot open event file: {}", fileName);

    std::string raw;
    int lineNumber = 0;
    while (std::getline(file, raw)) {
        ++lineNumber;
        const std::string_view line = trimmed(raw);
        if (line.empty() || line.starts_with('#'))
            continue;

        const std::vector<std::string_view> parts = split_whitespace(line);
        if (parts.size() < 3) {
            if (overwriting) {
                return fail(ErrorCode::Format, "Incomplete event on line {} of {}. The file was left unchanged.", lineNumber, fileName);
            }
            Log::warning("Skipping an incomplete event on line {} of {}.", lineNumber, fileName);
            continue;
        }
        const auto sample = to_int(parts[0]);
        const auto before = to_int(parts[1]);
        const auto after = to_int(parts[2]);
        if (!sample || !before || !after) {
            return fail(ErrorCode::Format, "Invalid sample or event code on line {} of {}.", lineNumber, fileName);
        }
        EventEntry ev{*sample, *before, *after, {}};
        ev.comment = join(StringList(parts.begin() + 3, parts.end()), " ");
        events.push_back(ev);
    }
    if (file.bad())
        return fail(ErrorCode::Io, "Cannot read event file: {}", fileName);
    return events;
}

//=============================================================================================================

static bool writeEventFile(const std::string& fileName, const std::vector<EventEntry>& events)
{
    std::ofstream out(path_from_utf8(fileName));
    if (!out)
        return false;
    out << "# MNE event file (mne_dacq_annotator)\n";
    out << "# sample  before  after  [comment]\n";
    for (const EventEntry& ev : events) {
        out << ev.sample << "\t" << ev.before << "\t" << ev.after;
        if (!ev.comment.empty()) {
            out << "\t" << ev.comment;
        }
        out << "\n";
    }
    out.close();
    return static_cast<bool>(out);
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "CLI event annotation tool for FIFF measurement files.\n\n"
        "Create, list, and edit event annotations associated with MEG/EEG\n"
        "recordings. Events are stored in the standard MNE event file format\n"
        "(three-column: sample, before, after) with optional comment fields.\n\n"
        "The original MNE-C mne_dacq_annotator was a Motif/X11 GUI for\n"
        "real-time annotation during MEG acquisition. This CLI port provides\n"
        "the same annotation management as a scriptable command-line tool.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"meas"}, "Input FIFF measurement file.", "file", {}, CommandLineValueInfo::input_file()});
    parser.add_option({{"events"}, "Text event file to read/edit (default: <meas>.eve).", "file", {}, CommandLineValueInfo::output_file()});
    CommandLineValueInfo add;
    add.repeatable = true;
    auto removeSampleInfo = CommandLineValueInfo::integer();
    removeSampleInfo.repeatable = true;
    parser.add_option({{"add"}, "Add event: sample:before:after[:comment] (repeatable).", "spec", {}, add});
    parser.add_option({{"remove"}, "Remove events at sample number (repeatable).", "sample", {}, removeSampleInfo});
    parser.add_option({{"list"}, "List all events.", {}, {}});
    parser.add_option({{"out"}, "Output event file (default: overwrite --events).", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_option({{"stim-ch"}, "Extract events from stimulus channel.", "name", {}});
    parser.add_option({{"thresh"}, "Threshold for stimulus channel extraction.", "value", "1.0", CommandLineValueInfo::number()});
    const JSONObject eventSchema{{"type", "object"},
                                 {"properties",
                                  JSONObject{{"sample", JSONObject{{"type", "integer"}}},
                                             {"before", JSONObject{{"type", "integer"}}},
                                             {"after", JSONObject{{"type", "integer"}}},
                                             {"comment", JSONObject{{"type", "string"}}}}},
                                 {"required", JSONArray{"sample", "before", "after", "comment"}}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"written", JSONObject{{"type", "boolean"}}},
                                                  {"events", JSONObject{{"type", "array"}, {"items", eventSchema}}}}},
                                      {"required", JSONArray{"file", "written", "events"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_dacq_annotator", PROGRAM_VERSION);

    const std::string measFile = parser.value("meas");
    std::string eventsFile = parser.value("events");
    std::string outFile = parser.value("out");
    bool doList = parser.is_set("list");
    const auto report = [&](const std::vector<EventEntry>& list, bool written) {
        if (!parser.json_output())
            return;
        JSONArray reported;
        for (const auto& event : list)
            reported.append(JSONObject{{"sample", event.sample}, {"before", event.before}, {"after", event.after}, {"comment", event.comment}});
        parser.print_result(JSONObject{{"file", written ? outFile : eventsFile}, {"written", written}, {"events", reported}});
    };

    if (measFile.empty() && eventsFile.empty() && !parser.is_set("add")) {
        return parser.fail("usage", "Give --meas or --events, or --add with --out.");
    }

    //=========================================================================
    // Read measurement info
    //=========================================================================
    float sfreq = 0.0f;
    std::optional<Raw> measurement;

    if (!measFile.empty()) {
        auto rawRead = read_raw_fif(path_from_utf8(measFile));
        if (!rawRead || rawRead->info.empty()) {
            return parser.fail("format", std::format("Cannot read measurement info from: {}", measFile));
        }
        Raw& rawData = measurement.emplace(std::move(*rawRead));
        sfreq = rawData.info.sfreq;
        Log::info("Measurement: {} channels, sfreq = {:.1f} Hz", rawData.info.nchan, sfreq);

        // Default events file: a text file, which MNE names .eve (-eve.fif is a FIFF event file)
        if (eventsFile.empty()) {
            const std::filesystem::path measPath = path_from_utf8(measFile);
            const std::filesystem::path dir = measPath.parent_path();
            eventsFile = (dir.empty() ? std::string(".") : utf8_from_path(dir)) + "/" + utf8_from_path(measPath.stem()) + ".eve";
        }
    }

    const bool extract = parser.is_set("stim-ch");
    const bool edit = parser.is_set("add") || parser.is_set("remove");
    if (extract && edit) {
        return parser.fail("usage", "Extract events first, then edit the resulting event file.");
    }
    const auto sameFile = [](const std::string& a, const std::string& b) {
        std::error_code error;
        return !a.empty() && !b.empty() && std::filesystem::equivalent(path_from_utf8(a), path_from_utf8(b), error);
    };
    if (extract || edit) {
        if (outFile.empty())
            outFile = eventsFile;
        if (outFile.empty())
            return parser.fail("usage", "Specify --out for output event file.");
        if (sameFile(measFile, outFile))
            return parser.fail("usage", "Choose an event file different from the input recording.");
    }

    //=========================================================================
    // Extract events from stimulus channel
    //=========================================================================
    if (parser.is_set("stim-ch")) {
        if (measFile.empty()) {
            return parser.fail("usage", "--meas is required with --stim-ch.");
        }

        const std::string stimName = parser.value("stim-ch");
        const double thresh = toDouble(parser.value("thresh"));
        if (!(thresh > 0.0)) {
            return parser.fail("usage", "--thresh must be a positive number.");
        }

        Raw& raw = *measurement;

        // Find stimulus channel
        int stimIdx = -1;
        for (int i = 0; i < raw.info.nchan; ++i) {
            if (raw.info.chs[i].ch_name == stimName) {
                stimIdx = i;
                break;
            }
        }
        if (stimIdx < 0) {
            return parser.fail("not_found", std::format("Stimulus channel '{}' not found.", stimName));
        }

        // Read all data for stimulus channel
        MatrixXd data;
        MatrixXd times;
        RowVectorXi sel(1);
        sel(0) = stimIdx;

        if (!raw.read_raw_segment(data, times, raw.first_samp, raw.last_samp, sel)) {
            return parser.fail("format", "Cannot read stimulus channel data.");
        }

        // Find threshold crossings (rising edges)
        std::vector<EventEntry> events;
        if (!data.allFinite()) {
            return parser.fail("format", "Non-finite data on the stimulus channel.");
        }
        for (int i = 1; i < data.cols(); ++i) {
            double prev = data(0, i - 1);
            double curr = data(0, i);
            if (prev < thresh && curr >= thresh) {
                if (std::round(curr) > std::numeric_limits<int>::max()) {
                    return parser.fail("format", "Stimulus channel value exceeds the event code range.");
                }
                int eventId = static_cast<int>(std::round(curr));
                EventEntry ev;
                ev.sample = raw.first_samp + i;
                ev.before = 0;
                ev.after = eventId;
                events.push_back(ev);
            }
        }

        Log::info("Found {} events from stimulus channel '{}'", static_cast<long long>(events.size()), stimName);


        if (!writeEventFile(outFile, events))
            return parser.fail("io", std::format("Cannot write events to: {}", outFile));
        Log::info("Written events to: {}", outFile);
        report(events, true);
        return 0;
    }

    //=========================================================================
    // Load existing events
    //=========================================================================
    std::vector<EventEntry> events;
    std::error_code existsError;
    if (!eventsFile.empty() && std::filesystem::exists(path_from_utf8(eventsFile), existsError)) {
        auto read = read_event_file(eventsFile, edit && sameFile(eventsFile, outFile));
        if (!read)
            return parser.fail(read.error());
        events = std::move(*read);
        Log::info("Loaded {} existing events from: {}", static_cast<long long>(events.size()), eventsFile);
    } else if (existsError || (parser.is_set("events") && !parser.is_set("add"))) {
        return parser.fail("io", std::format("Cannot open event file: {}", eventsFile));
    }

    //=========================================================================
    // Add events
    //=========================================================================
    for (const std::string& spec : parser.values("add")) {
        const StringList parts = split(spec, ':');
        if (parts.size() < 3 || !to_int(parts[0]) || !to_int(parts[1]) || !to_int(parts[2])) {
            return parser.fail("usage", std::format("Invalid event spec '{}'. Use sample:before:after[:comment].", spec));
        }

        EventEntry ev;
        ev.sample = to_int(parts[0]).value_or(0);
        ev.before = to_int(parts[1]).value_or(0);
        ev.after = to_int(parts[2]).value_or(0);
        ev.comment = join(StringList(parts.begin() + 3, parts.end()), ":");

        events.push_back(ev);
        Log::info("Added event: sample={}, before={}, after={}{}", ev.sample, ev.before, ev.after, ev.comment.empty() ? std::string() : ", comment=" + ev.comment);
    }
    // Sort by sample; events at the same sample keep their order
    if (parser.is_set("add")) {
        std::stable_sort(events.begin(), events.end(),
                         [](const EventEntry& a, const EventEntry& b) { return a.sample < b.sample; });
    }

    //=========================================================================
    // Remove events
    //=========================================================================
    for (const std::string& sample : parser.values("remove")) {
        const auto requested = to_int(sample);
        if (!requested) {
            return parser.fail("usage", std::format("Invalid sample to remove: {}", sample));
        }
        const int removeSample = *requested;
        int removed = 0;
        for (int i = static_cast<int>(events.size()) - 1; i >= 0; --i) {
            if (events[i].sample == removeSample) {
                events.erase(events.begin() + i);
                removed++;
            }
        }
        Log::info("Removed {} event(s) at sample {}", removed, removeSample);
    }

    //=========================================================================
    // List events
    //=========================================================================
    if (doList) {
        Log::info("\n{:<10}  {:<8}  {:<8}  {}", "Sample", "Before", "After", "Comment");
        Log::info("{:<10}  {:<8}  {:<8}  {}", "------", "------", "-----", "-------");
        for (const EventEntry& ev : events) {
            std::string line = std::format("{:<10}  {:<8}  {:<8}", ev.sample, ev.before, ev.after);
            if (sfreq > 0) {
                line += std::format("  (t={:.3f} s)", ev.sample / static_cast<double>(sfreq));
            }
            if (!ev.comment.empty()) {
                line += "  " + ev.comment;
            }
            Log::info("{}", line);
        }
        Log::info("\nTotal: {} event(s)", static_cast<long long>(events.size()));
    }

    //=========================================================================
    // Write output
    //=========================================================================
    if (parser.is_set("add") || parser.is_set("remove")) {
        if (!writeEventFile(outFile, events))
            return parser.fail("io", std::format("Cannot write events to: {}", outFile));
        Log::info("Written {} events to: {}", static_cast<long long>(events.size()), outFile);
    }

    report(events, edit);
    return 0;
}
