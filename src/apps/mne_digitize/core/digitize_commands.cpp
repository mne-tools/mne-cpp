//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The digitize.* commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_commands.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <format>
#include <numbers>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kListHint = "digitize.points lists the points taken and digitize.status names the next one.";
constexpr const char* kConnectHint = "Connect a digitizer with digitize.connect: device \"simulated\", or polhemus://<serial port> for a Polhemus Fastrak.";

JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject string_property(const char* description)
{
    return JSONObject{{"type", "string"}, {"description", description}};
}

JSONObject vector_property(const char* description, const char* unit)
{
    return JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}, {"description", description}, {"x-unit", unit}};
}

CommandEntry entry(std::string id, std::string label, std::string group, CommandKind kind, std::uint32_t effects, std::string description)
{
    CommandEntry made;
    made.id = std::move(id);
    made.label = std::move(label);
    made.group = std::move(group);
    made.kind = kind;
    made.effects = effects;
    made.description = std::move(description);
    made.source = "application";
    return made;
}

/** A failure of the session as a structured error with a hint. */
CommandError error_of(const Error& error, const std::string& hint)
{
    const char* code = "failed";
    switch (error.code) {
        case ErrorCode::InvalidArgument:
            code = "invalid_params";
            break;
        case ErrorCode::NotFound:
            code = "not_found";
            break;
        case ErrorCode::Io:
        case ErrorCode::Format:
            code = "io_error";
            break;
        case ErrorCode::Unsupported:
        case ErrorCode::Cancelled:
            break;
    }
    return CommandError{code, error.what(), hint};
}

JSONArray json_of(const Vector3d& r, double scale = 1.0)
{
    return JSONArray{r.x() * scale, r.y() * scale, r.z() * scale};
}

// GCC 14 at -O3 takes the JSON values moved into the array below for uninitialised (as in MNE Browse's filter_json()
// and MNE Analyze's coregistration); no other compiler does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
JSONArray column_major_json(const Isometry3d& transform)
{
    JSONArray values;
    for (int i = 0; i < 16; ++i) {
        values.append(transform.matrix()(i % 4, i / 4));
    }
    return values;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

std::string kind_name(int kind)
{
    switch (kind) {
        case FIFFV_POINT_CARDINAL:
            return "fiducial";
        case FIFFV_POINT_HPI:
            return "hpi";
        case FIFFV_POINT_EEG:
            return "eeg";
        default:
            break;
    }
    return "head_shape";
}

JSONObject target_json(const DigitizeSession& session, const DigitizationTarget& target)
{
    JSONObject json{{"label", target.label}, {"kind", kind_name(target.kind)}, {"ident", target.ident}, {"phase", std::string(to_string(target.phase))}, {"repeat", target.repeat}};
    if (const std::optional<Vector3d> expected = session.expected_position(target)) {
        json.insert("expected_mm", json_of(*expected, 1000.0));
        json.insert("frame", "head");
    }
    return json;
}

JSONObject warning_json(const DigitizationWarning& warning)
{
    return JSONObject{{"code", warning.code},
                      {"message", warning.message},
                      {"hint", warning.hint},
                      {"label", warning.label},
                      {"distance_mm", warning.distance_mm},
                      {"threshold_mm", warning.threshold_mm}};
}

JSONArray warnings_json(const HeadDigitization& digitization)
{
    JSONArray warnings;
    for (const DigitizationWarning& warning : digitization.warnings()) {
        warnings.append(warning_json(warning));
    }
    return warnings;
}

/** A point of the digitization with its head position (mm, head frame), distances and the check that found it. */
JSONObject point_json(const HeadDigitization& digitization, std::size_t index, const std::vector<DigitizationDistances>& distances,
                      const std::vector<DigitizationWarning>& warnings)
{
    const DigitizationPoint& point = digitization.points()[index];
    JSONObject json{{"label", point.label}, {"kind", kind_name(point.kind)}, {"ident", point.ident}};
    if (const std::optional<Vector3d> position = digitization.head_position(point)) {
        json.insert("position_mm", json_of(*position, 1000.0));
        json.insert("frame", "head");
    } else {
        json.insert("frame", "reference sensor");
        json.insert("reference_mm", json_of(point.reference, 1000.0));
    }
    if (index < distances.size() && distances[index].head_shape_mm) {
        json.insert("head_shape_mm", *distances[index].head_shape_mm);
    }
    if (index < distances.size() && distances[index].montage_mm) {
        json.insert("montage_mm", *distances[index].montage_mm);
    }
    JSONArray found;
    for (const DigitizationWarning& warning : warnings) {
        if (warning.label == point.label || (point.kind == FIFFV_POINT_CARDINAL && warning.code == "fiducial_asymmetry" && point.ident != 2)) {
            found.append(warning.code);
        }
    }
    json.insert("warnings", found);
    return json;
}

JSONObject points_json(const HeadDigitization& digitization)
{
    const std::vector<DigitizationDistances> distances = digitization.distances();
    const std::vector<DigitizationWarning> warnings = digitization.warnings();
    JSONArray points;
    for (std::size_t i = 0; i < digitization.points().size(); ++i) {
        points.append(point_json(digitization, i, distances, warnings));
    }
    return JSONObject{{"count", static_cast<std::int64_t>(digitization.points().size())},
                      {"points", points},
                      {"skipped", JSONArray::from_string_list(digitization.skipped())},
                      {"head_frame", digitization.reference_to_head().has_value()}};
}

/** Runs an editing call of the session, its error with a hint. */
CommandOutcome edited(DigitizeSession& session, const Expected<void>& done, const std::string& hint)
{
    if (!done) {
        return std::unexpected(error_of(done.error(), hint));
    }
    return JSONValue(JSONObject{{"status", digitize_status(session)}});
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject mne::digitize_status(const DigitizeSession& session)
{
    const HeadDigitization& digitization = session.digitization();
    const DigitizationThresholds& thresholds = digitization.thresholds();
    return JSONObject{{"device", session.device()},
                      {"description", session.device_description()},
                      {"montage", digitization.montage().name},
                      {"montage_source", session.montage_source()},
                      {"electrodes", static_cast<std::int64_t>(digitization.montage().electrodes.size())},
                      {"hpi_coils", digitization.hpi_count()},
                      {"counts",
                       JSONObject{{"fiducials", digitization.count(FIFFV_POINT_CARDINAL)},
                                  {"hpi", digitization.count(FIFFV_POINT_HPI)},
                                  {"eeg", digitization.count(FIFFV_POINT_EEG)},
                                  {"head_shape", digitization.count(FIFFV_POINT_EXTRA)},
                                  {"skipped", static_cast<std::int64_t>(digitization.skipped().size())}}},
                      {"taken", static_cast<std::int64_t>(digitization.points().size())},
                      {"next", target_json(session, digitization.next_target())},
                      {"head_frame", digitization.reference_to_head().has_value()},
                      {"complete", digitization.complete()},
                      {"warnings", warnings_json(digitization)},
                      {"thresholds",
                       JSONObject{{"fiducial_asymmetry_mm", thresholds.fiducial_asymmetry_mm},
                                  {"head_shape_mm", thresholds.head_shape_mm},
                                  {"montage_mm", thresholds.montage_mm},
                                  {"reference_moved_mm", thresholds.reference_moved_mm}}},
                      {"surface", session.surface() ? session.surface()->source : std::string()},
                      {"view", session.view()}};
}

//=============================================================================================================

std::vector<CommandEntry> mne::digitize_commands(DigitizeSession& session)
{
    std::vector<CommandEntry> entries;
    DigitizeSession* const s = &session;

    CommandEntry connect = entry("digitize.connect", "Connect Digitizer", "Digitizer", CommandKind::Command, EffectAcquire,
                                 "Connects a digitizer: a Polhemus Fastrak with the stylus on station 1 and the head reference sensor on station 2 "
                                 "(polhemus://<serial port>, polhemus:// for the first USB-serial adapter), or a simulated one around the digitization of a "
                                 "FIFF file (head) or a head made of the montage.");
    connect.menu_path = "Digitizer/Connect";
    connect.params = object_schema(JSONObject{{"device", JSONObject{{"type", "string"}, {"default", "simulated"}, {"description", "\"simulated\" or polhemus://<serial port>."}}},
                                              {"head", string_property("Simulated: a FIFF file whose digitization is the head; a head made of the montage without it.")},
                                              {"seed", JSONObject{{"type", "integer"}, {"minimum", 0}, {"default", 1}, {"description", "Simulated: seed of the head's place."}}}});
    connect.result = JSONObject{{"type", "object"}, {"description", "{\"device\", \"description\", \"status\"}"}};
    connect.examples = {JSONObject{{"device", "simulated"}}, JSONObject{{"device", "polhemus:///dev/cu.usbserial-1"}}};
    connect.handler = [s](const JSONObject& params) -> CommandOutcome {
        const std::string device = params["device"].to_std_string();
        Expected<std::string> connected = fail(ErrorCode::InvalidArgument, "unknown digitizer {}", device);
        if (device == "simulated") {
            connected = s->connect_simulated(path_from_utf8(params["head"].to_std_string()), static_cast<std::uint64_t>(params["seed"].to_integer(1)));
        } else if (device.starts_with("polhemus://")) {
            connected = s->connect_polhemus(device.substr(std::string_view("polhemus://").size()));
        }
        if (!connected) {
            return std::unexpected(error_of(connected.error(), kConnectHint));
        }
        return JSONValue(JSONObject{{"device", s->device()}, {"description", *connected}, {"status", digitize_status(*s)}});
    };
    entries.push_back(std::move(connect));

    CommandEntry disconnect = entry("digitize.disconnect", "Disconnect Digitizer", "Digitizer", CommandKind::Instant, EffectAcquire, "Closes the digitizer.");
    disconnect.menu_path = "Digitizer/Disconnect";
    disconnect.params = object_schema(JSONObject());
    disconnect.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    disconnect.enabled = [s]() {
        return !s->device().empty();
    };
    disconnect.handler = [s](const JSONObject&) -> CommandOutcome {
        s->disconnect();
        return JSONValue(JSONObject{{"status", digitize_status(*s)}});
    };
    entries.push_back(std::move(disconnect));

    CommandEntry montage = entry("digitize.montage", "Montage", "Digitization", CommandKind::Command, EffectConfigure,
                                 "Sets the EEG electrodes to take, in their order: a standard montage of MNE-Python, none, or the EEG electrodes of a FIFF "
                                 "file's digitization (named EEG000 ... as mne.channels.read_dig_fif names them). Electrodes taken stay if the montage has them.");
    montage.params = object_schema(JSONObject{{"montage",
                                               JSONObject{{"type", "string"},
                                                          {"enum", JSONArray{"colin27_1020", "colin27_1010", "colin27_1005", "none"}},
                                                          {"default", "colin27_1020"},
                                                          {"description", "A standard montage."}}},
                                              {"file", string_property("A FIFF file whose EEG electrodes are the montage; wins over montage.")}});
    montage.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    montage.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "FIFF files"}, {"pattern", "fif"}}}}};
    montage.examples = {JSONObject{{"file", "sample_audvis_raw.fif"}}, JSONObject{{"montage", "colin27_1010"}}};
    montage.handler = [s](const JSONObject& params) -> CommandOutcome {
        return edited(*s, s->set_montage(params["montage"].to_std_string(), path_from_utf8(params["file"].to_std_string())),
                      "Use colin27_1020, colin27_1010, colin27_1005 or none, or a FIFF file with EEG electrodes in head coordinates.");
    };
    entries.push_back(std::move(montage));

    CommandEntry load = entry("digitize.load", "Use Digitization of File", "Digitization", CommandKind::Command, EffectConfigure,
                              "Uses the digitization of a file instead of digitizing: a -dig.fif or a FIFF recording (its digitizer points, as "
                              "mne.channels.read_dig_fif), a BIDS _electrodes.tsv with its _coordsystem.json in CapTrak, or a BIDS MEG _coordsystem.json in "
                              "ElektaNeuromag with its head coils and head shape. Its electrodes become the montage; the points replace those taken.");
    load.menu_path = "File/Use Digitization of File";
    load.params = object_schema(JSONObject{{"file", string_property("The file, e.g. sub-01-dig.fif, sample_audvis_raw.fif or sub-01_space-CapTrak_electrodes.tsv.")}}, {"file"});
    load.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    load.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "FIFF files"}, {"pattern", "fif"}}, JSONObject{{"name", "BIDS electrodes"}, {"pattern", "tsv"}}, JSONObject{{"name", "BIDS coordinate systems"}, {"pattern", "json"}}}}};
    load.examples = {JSONObject{{"file", "sub-01-dig.fif"}}};
    load.handler = [s](const JSONObject& params) -> CommandOutcome {
        return edited(*s, s->load(path_from_utf8(params["file"].to_std_string())),
                      "Use a FIFF file with the LPA, nasion and RPA in head coordinates, or a BIDS _electrodes.tsv or _coordsystem.json.");
    };
    entries.push_back(std::move(load));

    CommandEntry coils = entry("digitize.hpi_coils", "HPI Coils", "Digitization", CommandKind::Command, EffectConfigure,
                               "Sets the number of HPI coils to take after the fiducials; coils beyond it are removed.");
    coils.params = object_schema(JSONObject{{"count", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 32}, {"description", "Coils, 0 to 32."}}}}, {"count"});
    coils.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    coils.examples = {JSONObject{{"count", 5}}};
    coils.handler = [s](const JSONObject& params) -> CommandOutcome {
        const int count = params["count"].to_int();
        return edited(*s, s->edit("digitize.hpi_coils", std::format("Take {} HPI coils", count), [count](HeadDigitization& d) { return d.set_hpi_count(count); }),
                      "A head carries 0 to 32 HPI coils.");
    };
    entries.push_back(std::move(coils));

    CommandEntry thresholds = entry("digitize.thresholds", "Checks", "Digitization", CommandKind::Command, EffectConfigure,
                                    "Sets the thresholds of the checks, mm: the difference of the distances of LPA and RPA from the origin, the distance of a "
                                    "point from the head shape of the others, of an electrode from its montage place, and of a fiducial taken again.");
    thresholds.params = object_schema(JSONObject{{"fiducial_asymmetry_mm", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"x-unit", "mm"}}},
                                                 {"head_shape_mm", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"x-unit", "mm"}}},
                                                 {"montage_mm", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"x-unit", "mm"}}},
                                                 {"reference_moved_mm", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"x-unit", "mm"}}}});
    thresholds.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    thresholds.examples = {JSONObject{{"head_shape_mm", 30.0}}};
    thresholds.handler = [s](const JSONObject& params) -> CommandOutcome {
        return edited(*s, s->edit("digitize.thresholds", "Change the checks", [&params](HeadDigitization& d) -> Expected<void> {
            DigitizationThresholds next = d.thresholds();
            next.fiducial_asymmetry_mm = params["fiducial_asymmetry_mm"].to_double(next.fiducial_asymmetry_mm);
            next.head_shape_mm = params["head_shape_mm"].to_double(next.head_shape_mm);
            next.montage_mm = params["montage_mm"].to_double(next.montage_mm);
            next.reference_moved_mm = params["reference_moved_mm"].to_double(next.reference_moved_mm);
            d.set_thresholds(next);
            return {};
        }),
                      {});
    };
    entries.push_back(std::move(thresholds));

    CommandEntry take = entry("digitize.take", "Take Point", "Digitization", CommandKind::Command, EffectAcquire,
                              "Takes the next point - the stylus of a Fastrak where it is now, the simulated stylus on the point - or count points in a row. "
                              "Returns the points taken in head coordinates (mm) once the fiducials are there, the next point and the checks.");
    take.menu_path = "Digitization/Take Point";
    take.default_shortcut = "Space";
    take.params = object_schema(JSONObject{{"count", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}, {"default", 1}, {"description", "Points to take."}}}});
    take.result = JSONObject{{"type", "object"}, {"description", "{\"taken\": [points], \"point\": {label, kind, ident, position_mm, frame, ...}, \"next\", \"warnings\", \"complete\"}"}};
    take.examples = {JSONObject{{"count", 3}}};
    take.enabled = [s]() {
        return !s->device().empty();
    };
    take.handler = [s](const JSONObject& params) -> CommandOutcome {
        const int count = params["count"].to_int(1);
        std::vector<std::size_t> indices;
        // The points of one command are one change: one undo takes them back
        s->begin_changes("digitize.take", count == 1 ? std::format("Take {}", s->digitization().next_target().label) : std::format("Take {} points", count));
        for (int i = 0; i < count; ++i) {
            const Expected<std::size_t> taken = s->take();
            if (!taken) {
                if (!indices.empty() && taken.error().code == ErrorCode::NotFound) {
                    break; // the simulated head has no more points
                }
                s->end_changes();
                return std::unexpected(error_of(taken.error(), s->device().empty() ? kConnectHint : kListHint));
            }
            indices.push_back(*taken);
        }
        s->end_changes();
        const HeadDigitization& digitization = s->digitization();
        const std::vector<DigitizationDistances> distances = digitization.distances();
        const std::vector<DigitizationWarning> warnings = digitization.warnings();
        JSONArray taken;
        for (const std::size_t index : indices) {
            taken.append(point_json(digitization, index, distances, warnings));
        }
        JSONObject result{{"taken", taken},
                          {"point", point_json(digitization, indices.back(), distances, warnings)},
                          {"next", target_json(*s, digitization.next_target())},
                          {"warnings", warnings_json(digitization)},
                          {"complete", digitization.complete()}};
        return JSONValue(result);
    };
    entries.push_back(std::move(take));

    const auto label_command = [&entries, s](const char* id, const char* name, const char* description, const char* what,
                                             Expected<void> (HeadDigitization::*call)(std::string_view), const char* example) {
        CommandEntry made = entry(id, name, "Digitization", CommandKind::Command, EffectConfigure, description);
        made.params = object_schema(JSONObject{{"label", string_property("The point, e.g. \"Nasion\", \"HPI 2\", \"Cz\" or \"Extra 7\".")}}, {"label"});
        made.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
        made.examples = {JSONObject{{"label", example}}};
        const std::string command = id;
        const std::string verb = what;
        made.handler = [s, command, verb, call](const JSONObject& params) -> CommandOutcome {
            const std::string label = params["label"].to_std_string();
            return edited(*s, s->edit(command, std::format("{} {}", verb, label), [&label, call](HeadDigitization& d) { return (d.*call)(label); }), kListHint);
        };
        entries.push_back(std::move(made));
    };
    label_command("digitize.repeat", "Take Point Again", "Makes a point the next to take; taking it replaces it.", "Take again", &HeadDigitization::repeat, "Nasion");
    label_command("digitize.remove", "Remove Point", "Removes a point; a fiducial, coil or electrode is then taken again in its order, head shape points move up.",
                  "Remove", &HeadDigitization::remove, "Nasion");
    label_command("digitize.skip", "Skip Electrode", "Skips an electrode of the montage that is not on the head; it is written as n/a in BIDS.", "Skip",
                  &HeadDigitization::skip, "Cz");

    CommandEntry clear = entry("digitize.clear", "Clear Points", "Digitization", CommandKind::Instant, EffectConfigure, "Removes every point; the montage and coils stay.");
    clear.menu_path = "Digitization/Clear Points";
    clear.params = object_schema(JSONObject());
    clear.result = JSONObject{{"type", "object"}, {"description", "{\"status\"}"}};
    clear.handler = [s](const JSONObject&) -> CommandOutcome {
        return edited(*s, s->edit("digitize.clear", "Clear the points", [](HeadDigitization& d) -> Expected<void> {
            d.clear();
            return {};
        }),
                      {});
    };
    entries.push_back(std::move(clear));

    CommandEntry verify = entry("digitize.verify", "Check Reference Sensor", "Digitization", CommandKind::Command, EffectAcquire,
                                "Takes a fiducial again and compares it with where it was taken: more than the threshold apart (5 mm by default) means the "
                                "head reference sensor moved on the head, and digitize.status warns reference_moved.");
    verify.params = object_schema(JSONObject{{"label", JSONObject{{"type", "string"}, {"enum", JSONArray{"LPA", "Nasion", "RPA"}}, {"default", "Nasion"}}}});
    verify.result = JSONObject{{"type", "object"}, {"description", "{\"label\", \"distance_mm\", \"moved\", \"threshold_mm\", \"warnings\"}"}};
    verify.examples = {JSONObject{{"label", "Nasion"}}};
    verify.handler = [s](const JSONObject& params) -> CommandOutcome {
        const Expected<DigitizationVerification> verified = s->verify(params["label"].to_std_string());
        if (!verified) {
            return std::unexpected(error_of(verified.error(), s->device().empty() ? kConnectHint : "Take the LPA, nasion and RPA first."));
        }
        const double threshold = s->digitization().thresholds().reference_moved_mm;
        return JSONValue(JSONObject{{"label", verified->label},
                                    {"distance_mm", verified->distance_mm},
                                    {"moved", verified->distance_mm > threshold},
                                    {"threshold_mm", threshold},
                                    {"warnings", warnings_json(s->digitization())}});
    };
    entries.push_back(std::move(verify));

    CommandEntry points = entry("digitize.points", "Points", "Digitization", CommandKind::Status, EffectObserve,
                                "The points taken: label, kind, ident, position in head coordinates (mm), distance from the head shape of the others and "
                                "from the montage place, and the checks that found them.");
    points.params = object_schema(JSONObject());
    points.result = JSONObject{{"type", "object"}, {"description", "{\"count\", \"points\": [{label, kind, ident, position_mm, frame, head_shape_mm, montage_mm, warnings}], \"skipped\", \"head_frame\"}"}};
    points.handler = [s](const JSONObject&) -> CommandOutcome {
        return JSONValue(points_json(s->digitization()));
    };
    entries.push_back(std::move(points));

    CommandEntry status = entry("digitize.status", "Status", "Digitization", CommandKind::Status, EffectObserve,
                                "The session in short: digitizer, montage, coils, counts, the next point, whether the head frame is there, the checks.");
    status.params = object_schema(JSONObject());
    status.result = JSONObject{{"type", "object"}, {"description", "{\"device\", \"montage\", \"hpi_coils\", \"counts\", \"next\", \"head_frame\", \"complete\", \"warnings\", ...}"}};
    status.handler = [s](const JSONObject&) -> CommandOutcome {
        return JSONValue(digitize_status(*s));
    };
    entries.push_back(std::move(status));

    CommandEntry mirror = entry("digitize.session", "Session", "Digitization", CommandKind::Status, EffectObserve,
                                "What another process needs to show the session, e.g. MNE Scan's window: the digitization as a session document keeps it "
                                "(montage, coils, checks, the points in the frame of the head reference sensor), the digitizer, the stylus and the view; "
                                "the digitization only when it changed since the revision given.");
    mirror.params = object_schema(JSONObject{{"since", JSONObject{{"type", "integer"}, {"minimum", 0}, {"default", 0}, {"description", "The revision the caller holds; 0 for none."}}}});
    mirror.result = JSONObject{{"type", "object"}, {"description", "{\"revision\", \"digitization\", \"device\", \"description\", \"stylus\", \"view\"}"}};
    mirror.examples = {JSONObject{}, JSONObject{{"since", 1}}};
    mirror.handler = [s](const JSONObject& params) -> CommandOutcome {
        return JSONValue(s->mirror_json(static_cast<std::uint64_t>(std::max<std::int64_t>(0, params["since"].to_integer(0)))));
    };
    entries.push_back(std::move(mirror));

    CommandEntry stylus = entry("digitize.stylus", "Stylus", "Digitizer", CommandKind::Status, EffectObserve,
                                "The live stylus: its tip in head coordinates (mm) once the fiducials are taken, and its distance from where the next point "
                                "should be.");
    stylus.params = object_schema(JSONObject());
    stylus.result = JSONObject{{"type", "object"}, {"description", "{\"connected\", \"position_mm\", \"frame\", \"next\", \"distance_mm\"}"}};
    stylus.handler = [s](const JSONObject&) -> CommandOutcome {
        JSONObject result{{"connected", !s->device().empty()}, {"next", target_json(*s, s->digitization().next_target())}};
        if (const std::optional<Vector3d> tip = s->stylus_head()) {
            result.insert("position_mm", json_of(*tip, 1000.0));
            result.insert("frame", "head");
            if (const std::optional<Vector3d> expected = s->expected_position(s->digitization().next_target())) {
                result.insert("distance_mm", (*tip - *expected).norm() * 1000.0);
            }
        }
        return JSONValue(result);
    };
    entries.push_back(std::move(stylus));

    CommandEntry surface = entry("digitize.surface", "Head Surface", "View", CommandKind::Command, EffectConfigure,
                                 "Shows the digitization on the subject's scalp (a BEM head surface with the head to MRI transform of a recording) or, "
                                 "without a surface, on the scalp of fsaverage scaled to the fiducials taken.");
    surface.params = object_schema(JSONObject{{"surface", string_property("A BEM file with the head surface, e.g. bem/sample-head.fif; fsaverage without it.")},
                                              {"trans", string_property("The head to MRI transform (-trans.fif); needed with surface.")}});
    surface.result = JSONObject{{"type", "object"}, {"description", "{\"surface\"}"}};
    surface.examples = {JSONObject{{"surface", "sample-head.fif"}, {"trans", "sample_audvis_raw-trans.fif"}}, JSONObject()};
    surface.handler = [s](const JSONObject& params) -> CommandOutcome {
        const std::string file = params["surface"].to_std_string();
        if (!file.empty() && !params.contains("trans")) {
            return std::unexpected(CommandError{"invalid_params", "a subject's scalp needs its head to MRI transform", "Pass trans with the -trans.fif of the recording."});
        }
        if (Expected<void> done = s->set_surface(path_from_utf8(file), path_from_utf8(params["trans"].to_std_string())); !done) {
            return std::unexpected(error_of(done.error(), "Pass a BEM file with a head surface in MRI coordinates and a -trans.fif."));
        }
        return JSONValue(JSONObject{{"surface", s->surface()->source}});
    };
    entries.push_back(std::move(surface));

    CommandEntry view = entry("digitize.view", "View From", "View", CommandKind::Command, EffectConfigure,
                              "Turns the head view to look from the front, the left (the LPA in front of the left ear), the right, the top or the back.");
    view.menu_path = "View/Look From";
    view.params = object_schema(JSONObject{{"direction", JSONObject{{"type", "string"}, {"enum", JSONArray{"front", "left", "right", "top", "back"}}, {"default", "front"}}}});
    view.result = JSONObject{{"type", "object"}, {"description", "{\"direction\"}"}};
    view.examples = {JSONObject{{"direction", "left"}}};
    view.ui_hints = JSONObject{{"reveals", "head"}};
    view.handler = [s](const JSONObject& params) -> CommandOutcome {
        if (Expected<void> done = s->set_view(params["direction"].to_std_string()); !done) {
            return std::unexpected(error_of(done.error(), "Use front, left, right, top or back."));
        }
        return JSONValue(JSONObject{{"direction", s->view()}});
    };
    entries.push_back(std::move(view));

    CommandEntry save = entry("digitize.save", "Save Digitization", "File", CommandKind::Command, EffectWriteFile,
                              "Writes the digitization in head coordinates to a FIFF file (-dig.fif), as mne.io.write_dig; mne.channels.read_dig_fif reads it.");
    save.menu_path = "File/Save Digitization";
    save.default_shortcut = "Ctrl+E";
    save.params = object_schema(JSONObject{{"file", string_property("The file, e.g. sub-01-dig.fif.")}}, {"file"});
    save.result = JSONObject{{"type", "object"}, {"description", "{\"files\": [...], \"points\": n}"}};
    save.ui_hints = JSONObject{{"file_save", true}, {"file_filters", JSONArray{JSONObject{{"name", "FIFF files"}, {"pattern", "fif"}}}}};
    save.examples = {JSONObject{{"file", "sub-01-dig.fif"}}};
    save.handler = [s](const JSONObject& params) -> CommandOutcome {
        const std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        if (Expected<void> saved = s->digitization().save_fif(file); !saved) {
            return std::unexpected(error_of(saved.error(), "Take the LPA, nasion and RPA, and write to a folder that exists."));
        }
        s->note_saved({file});
        return JSONValue(JSONObject{{"files", JSONArray{utf8_from_path(file)}}, {"points", static_cast<std::int64_t>(s->digitization().dig().size())}});
    };
    entries.push_back(std::move(save));

    CommandEntry bids = entry("digitize.save_bids", "Save into BIDS", "File", CommandKind::Command, EffectWriteFile,
                              "Writes the digitization into a BIDS dataset as MNE-BIDS writes it: for EEG the electrodes and the coordinate system "
                              "(CapTrak), for MEG the coordinate system (ElektaNeuromag) with the HPI coils and the head shape in a .pos file.");
    bids.menu_path = "File/Save into BIDS";
    bids.params = object_schema(JSONObject{{"root", string_property("The root of the BIDS dataset.")},
                                           {"subject", string_property("The subject label, without sub-.")},
                                           {"session", JSONObject{{"type", "string"}, {"default", ""}, {"description", "The session label, without ses-; none if empty."}}},
                                           {"datatype", JSONObject{{"type", "string"}, {"enum", JSONArray{"eeg", "meg"}}, {"default", "eeg"}}}},
                                {"root", "subject"});
    bids.result = JSONObject{{"type", "object"}, {"description", "{\"files\": [...]}"}};
    bids.examples = {JSONObject{{"root", "bids"}, {"subject", "01"}, {"datatype", "meg"}}};
    bids.handler = [s](const JSONObject& params) -> CommandOutcome {
        const Expected<std::vector<std::filesystem::path>> saved = s->digitization().save_bids(path_from_utf8(params["root"].to_std_string()), params["subject"].to_std_string(),
                                                                                               params["session"].to_std_string(), params["datatype"].to_std_string());
        if (!saved) {
            return std::unexpected(error_of(saved.error(), "Take the LPA, nasion and RPA; labels are letters and digits."));
        }
        s->note_saved(*saved);
        JSONArray files;
        for (const std::filesystem::path& file : *saved) {
            files.append(utf8_from_path(file));
        }
        return JSONValue(JSONObject{{"files", files}});
    };
    entries.push_back(std::move(bids));

    CommandEntry simulate = entry("digitize.simulate", "Move Simulated Head", "Digitizer", CommandKind::Command, EffectConfigure,
                                  "With the simulated digitizer: turns and moves the head in front of the transmitter (the reference sensor moves with it), or "
                                  "lets the head reference sensor slip on the head, which digitize.verify then finds.");
    simulate.params = object_schema(JSONObject{{"head_rotation_deg", vector_property("Rotation of the head about x, y and z of the transmitter.", "deg")},
                                               {"head_motion_mm", vector_property("Translation of the head in the transmitter frame.", "mm")},
                                               {"reference_slip_mm", vector_property("Slip of the reference sensor on the head, head frame.", "mm")}});
    simulate.result = JSONObject{{"type", "object"}, {"description", "{\"head_to_device\": [16, column-major], \"reference_to_head\": [16]}"}};
    simulate.examples = {JSONObject{{"head_motion_mm", JSONArray{10.0, 0.0, -5.0}}}, JSONObject{{"reference_slip_mm", JSONArray{0.0, 8.0, 0.0}}}};
    simulate.handler = [s](const JSONObject& params) -> CommandOutcome {
        if (s->simulated() == nullptr) {
            return std::unexpected(CommandError{"not_connected", "no simulated digitizer is connected", "Connect one with digitize.connect (device \"simulated\")."});
        }
        const auto vector_of = [&params](const char* key, double scale) {
            const JSONArray& values = params[key].to_array();
            return values.size() == 3 ? Vector3d(Vector3d(values.at(0).to_double(), values.at(1).to_double(), values.at(2).to_double()) * scale) : Vector3d(Vector3d::Zero());
        };
        const Vector3d degrees = vector_of("head_rotation_deg", std::numbers::pi / 180.0);
        Isometry3d motion = Isometry3d::Identity();
        motion.translate(vector_of("head_motion_mm", 1e-3));
        motion.rotate(AngleAxisd(degrees.z(), Vector3d::UnitZ()) * AngleAxisd(degrees.y(), Vector3d::UnitY()) * AngleAxisd(degrees.x(), Vector3d::UnitX()));
        static_cast<void>(s->move_simulated_head(motion, vector_of("reference_slip_mm", 1e-3)));
        const SimulatedDigitizer* simulated = s->simulated();
        return JSONValue(JSONObject{{"head_to_device", column_major_json(simulated->head_to_device())},
                                    {"reference_to_head", column_major_json(simulated->reference_to_head())}});
    };
    entries.push_back(std::move(simulate));
    return entries;
}

//=============================================================================================================

EngineExpected<void> mne::add_digitize_commands(CommandRegistry& registry, DigitizeSession& session)
{
    return registry.add_all(digitize_commands(session));
}
