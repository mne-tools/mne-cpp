//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect: listing a folder or BIDS dataset, filters, annotations and comparison.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library.h"

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/eeglab/eeglab_reader.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The middle dot between the parts of a title. */
constexpr std::string_view kDot = " \xC2\xB7 ";

/** Extensions of the sidecars of recordings and of the data files a header names; they are no items of their own. */
constexpr std::array<std::string_view, 6> kSidecarExtensions = {".json", ".tsv", ".vmrk", ".eeg", ".fdt", ".md"};

/** @return A number as JSON, or null. */
JSONValue json_of(const std::optional<double>& value)
{
    return value ? JSONValue(*value) : JSONValue(nullptr);
}

/** @return The id of a file below a root: its relative path with '/'. */
std::string id_of(const std::filesystem::path& root, const std::filesystem::path& file)
{
    std::string id = utf8_from_path(file.lexically_relative(root));
    std::ranges::replace(id, '\\', '/');
    return id;
}

/** Sets the size and the last write time of an item from its file. */
void stat_item(InspectLibraryItem& item)
{
    std::error_code error;
    item.size = std::filesystem::is_regular_file(item.path, error) ? std::filesystem::file_size(item.path, error) : 0;
    if (error) {
        item.size = 0;
    }
    const std::filesystem::file_time_type written = std::filesystem::last_write_time(item.path, error);
    item.modified = error ? 0 : static_cast<std::int64_t>(written.time_since_epoch().count());
}

/** @return The time now as ISO 8601 UTC. */
std::string now_iso()
{
    return format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
}

/** @return Whether the walk below a root skips this entry: hidden ones and the source data. */
bool skipped(const std::filesystem::recursive_directory_iterator& it)
{
    const std::string name = utf8_from_path(it->path().filename());
    return name.starts_with('.') || (it.depth() == 0 && name == "sourcedata") || it.depth() > 8;
}

/** @return What a file holds as MNE reads it, without opening a file whose kind its name does not say. */
AnalyzeFileKind kind_of(const std::filesystem::path& file)
{
    const std::string extension = to_lower(utf8_from_path(file.extension()));
    if (std::ranges::find(kSidecarExtensions, extension) != kSidecarExtensions.end()) {
        return AnalyzeFileKind::Unknown;
    }
    return detect_analyze_file_kind(file);
}

/** The words of a filter's text, lower case. */
std::vector<std::string> words_of(std::string_view text)
{
    std::vector<std::string> words;
    for (const std::string_view word : split_whitespace(text)) {
        words.push_back(to_lower(word));
    }
    return words;
}

/** @return What a search finds an item by: its id, kind, entities, metadata and note, lower case. */
std::string haystack_of(const InspectLibraryItem& item, const InspectAnnotation& annotation)
{
    std::string text = item.id + " " + std::string(analyze_file_kind_name(item.kind)) + " " + std::string(analyze_file_kind_label(item.kind)) + " " + item.subject + " " +
        item.session + " " + item.task + " " + item.run + " " + item.datatype + " " + annotation.note + " " + std::string(inspect_flag_name(annotation.flag));
    for (const auto& [type, count] : item.info.channel_types) {
        text += " " + type;
    }
    for (const std::string& bad : item.info.bads) {
        text += " " + bad;
    }
    return to_lower(text);
}

/** @return A value of the compare view as text. */
std::string text_of(const JSONValue& value)
{
    if (value.is_null() || value.is_undefined()) {
        return "\xE2\x80\x94";
    }
    if (value.is_bool()) {
        return value.to_bool() ? "yes" : "no";
    }
    if (value.is_integer()) {
        return std::to_string(value.to_integer());
    }
    if (value.is_double()) {
        return std::format("{:g}", value.to_double());
    }
    return value.to_std_string();
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::inspect_flag_name(InspectFlag flag) noexcept
{
    switch (flag) {
        case InspectFlag::Pick:
            return "pick";
        case InspectFlag::Reject:
            return "reject";
        case InspectFlag::None:
            break;
    }
    return "none";
}

//=============================================================================================================

std::optional<InspectFlag> mne::inspect_flag_from_name(std::string_view name) noexcept
{
    for (const InspectFlag flag : {InspectFlag::None, InspectFlag::Pick, InspectFlag::Reject}) {
        if (inspect_flag_name(flag) == name) {
            return flag;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

Expected<void> mne::inspect_read_header(const std::filesystem::path& path, InspectRecordingInfo& info)
{
    Expected<Raw> raw = read_raw(path);
    const std::string extension = to_lower(utf8_from_path(path.extension()));
    // An epoched EEGLAB file is no raw data: its trials, one after another
    std::optional<EEGLABEpochs> epochs;
    if (!raw) {
        if (raw.error().code != ErrorCode::Unsupported || extension != ".set") {
            return std::unexpected(raw.error());
        }
        Expected<EEGLABEpochs> trials = read_epochs_eeglab(path);
        if (!trials) {
            return std::unexpected(trials.error());
        }
        epochs = std::move(*trials);
    }
    const Info& header = raw ? raw->info : epochs->info;
    const double samples = raw ? static_cast<double>(raw->last_samp - raw->first_samp) : static_cast<double>(epochs->epochs.size()) * static_cast<double>(epochs->times.size());
    const auto from_header = [&info](const std::string& field) {
        info.source[field] = "header";
    };
    if (!info.sfreq && header.sfreq > 0.0f) {
        info.sfreq = static_cast<double>(header.sfreq);
        from_header("sfreq");
    }
    if (!info.line_freq && header.linefreq > 0.0f) {
        info.line_freq = static_cast<double>(header.linefreq);
        from_header("line_freq");
    }
    if (!info.duration && header.sfreq > 0.0f && samples >= 0.0) {
        info.duration = samples / static_cast<double>(header.sfreq);
        from_header("duration");
    }
    if (info.channel_types.empty()) {
        for (std::int32_t i = 0; i < static_cast<std::int32_t>(header.chs.size()); ++i) {
            ++info.channel_types[header.channel_type(i)];
        }
        info.bads = header.bads;
        from_header("channel_types");
        from_header("bads");
    }
    if (!info.digitized) {
        info.digitized = !header.dig.empty();
        from_header("digitized");
    }
    if (!info.events && epochs) {
        info.events = static_cast<int>(epochs->epochs.size());
        from_header("events");
    }
    // The markers of a BrainVision recording are its events, but for the "New Segment" it starts with, as MNE-Python
    // reads them; EDF+ annotations and those of FIFF files are not read
    if (!info.events && (extension == ".vhdr" || extension == ".ahdr")) {
        BrainVisionReader reader;
        if (reader.open(path)) {
            const std::vector<BrainVisionMarker>& markers = reader.markers();
            const bool segment = !markers.empty() && markers.front().type == "New Segment";
            info.events = static_cast<int>(markers.size()) - (segment ? 1 : 0);
            from_header("events");
        }
    }
    if (info.acq_time.empty() && header.meas_date[0] != 0) {
        const UtcTime time{std::chrono::seconds(header.meas_date[0]) + std::chrono::milliseconds(header.meas_date[1] / 1000)};
        info.acq_time = format_iso8601(time, true);
        from_header("acq_time");
    }
    return {};
}

//=============================================================================================================

InspectRecordingInfo mne::inspect_info_of(const BIDSRecording& recording)
{
    InspectRecordingInfo info;
    const auto from_sidecar = [&info](const std::string& field) {
        info.source[field] = "sidecar";
    };
    if (recording.sfreq) {
        info.sfreq = recording.sfreq;
        from_sidecar("sfreq");
    }
    if (recording.line_freq) {
        info.line_freq = recording.line_freq;
        from_sidecar("line_freq");
    }
    if (recording.duration) {
        info.duration = recording.duration;
        from_sidecar("duration");
    }
    if (!recording.channel_types.empty()) {
        info.channel_types = recording.channel_types;
        info.bads = recording.bads;
        from_sidecar("channel_types");
        from_sidecar("bads");
    }
    if (recording.events) {
        info.events = recording.events;
        from_sidecar("events");
    }
    if (recording.digitized) {
        info.digitized = recording.digitized;
        from_sidecar("digitized");
    }
    if (!recording.acq_time.empty()) {
        info.acq_time = recording.acq_time;
        from_sidecar("acq_time");
    }
    return info;
}

//=============================================================================================================

JSONObject mne::inspect_compare(const InspectLibraryItem& a, const InspectLibraryItem& b)
{
    const JSONObject left = a.to_json();
    const JSONObject right = b.to_json();
    JSONArray rows;
    int differences = 0;
    const auto row = [&rows, &differences](std::string field, std::string label, JSONValue first, JSONValue second) {
        const bool differs = text_of(first) != text_of(second);
        differences += differs ? 1 : 0;
        rows.append(JSONObject{{"field", std::move(field)}, {"label", std::move(label)}, {"a", std::move(first)}, {"b", std::move(second)}, {"differs", differs}});
    };
    const JSONObject& infoA = left.value("info").to_object();
    const JSONObject& infoB = right.value("info").to_object();
    row("kind", "Kind", left.value("kind"), right.value("kind"));
    for (const auto& [field, label] : std::array<std::pair<const char*, const char*>, 5>{
             {{"subject", "Subject"}, {"session", "Session"}, {"task", "Task"}, {"run", "Run"}, {"datatype", "Datatype"}}}) {
        row(field, label, left.value(field), right.value(field));
    }
    row("sfreq", "Sampling rate (Hz)", infoA.value("sfreq"), infoB.value("sfreq"));
    row("line_freq", "Line frequency (Hz)", infoA.value("line_freq"), infoB.value("line_freq"));
    row("duration", "Duration (s)", infoA.value("duration"), infoB.value("duration"));
    row("channels", "Channels", infoA.value("channels"), infoB.value("channels"));
    std::set<std::string> types;
    for (const auto& [type, count] : a.info.channel_types) {
        types.insert(type);
    }
    for (const auto& [type, count] : b.info.channel_types) {
        types.insert(type);
    }
    for (const std::string& type : types) {
        const auto countA = a.info.channel_types.find(type);
        const auto countB = b.info.channel_types.find(type);
        row("channels." + type, std::format("Channels: {}", type), countA == a.info.channel_types.end() ? 0 : countA->second, countB == b.info.channel_types.end() ? 0 : countB->second);
    }
    row("bads", "Bad channels", static_cast<std::int64_t>(a.info.bads.size()), static_cast<std::int64_t>(b.info.bads.size()));
    row("events", "Events", infoA.value("events"), infoB.value("events"));
    row("digitized", "Digitization", infoA.value("digitized"), infoB.value("digitized"));
    row("acq_time", "Acquired", infoA.value("acq_time"), infoB.value("acq_time"));
    row("size", "Size (bytes)", left.value("size"), right.value("size"));
    std::vector<std::string> onlyA;
    std::vector<std::string> onlyB;
    std::ranges::copy_if(a.info.bads, std::back_inserter(onlyA), [&b](const std::string& bad) { return std::ranges::find(b.info.bads, bad) == b.info.bads.end(); });
    std::ranges::copy_if(b.info.bads, std::back_inserter(onlyB), [&a](const std::string& bad) { return std::ranges::find(a.info.bads, bad) == a.info.bads.end(); });
    return JSONObject{{"a", a.id},
                      {"b", b.id},
                      {"rows", rows},
                      {"differences", differences},
                      {"bads_only_a", JSONArray::from_string_list(onlyA)},
                      {"bads_only_b", JSONArray::from_string_list(onlyB)}};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

int InspectRecordingInfo::channel_count() const
{
    int count = 0;
    for (const auto& [type, channels] : channel_types) {
        count += channels;
    }
    return count;
}

//=============================================================================================================

JSONObject InspectRecordingInfo::to_json() const
{
    JSONObject types;
    for (const auto& [type, count] : channel_types) {
        types.insert(type, count);
    }
    JSONObject sources;
    for (const auto& [field, from] : source) {
        sources.insert(field, from);
    }
    return JSONObject{{"sfreq", json_of(sfreq)},
                      {"line_freq", json_of(line_freq)},
                      {"duration", json_of(duration)},
                      {"channels", channel_types.empty() ? JSONValue(nullptr) : JSONValue(channel_count())},
                      {"channel_types", types},
                      {"bads", JSONArray::from_string_list(bads)},
                      {"events", events ? JSONValue(*events) : JSONValue(nullptr)},
                      {"digitized", digitized ? JSONValue(*digitized) : JSONValue(nullptr)},
                      {"acq_time", acq_time.empty() ? JSONValue(nullptr) : JSONValue(acq_time)},
                      {"source", sources}};
}

//=============================================================================================================

std::string InspectLibraryItem::title() const
{
    if (subject.empty()) {
        return utf8_from_path(path.filename());
    }
    std::string text = "sub-" + subject;
    if (!session.empty()) {
        text += std::string(kDot) + "ses-" + session;
    }
    if (!task.empty()) {
        text += std::string(kDot) + task;
    }
    if (!acquisition.empty()) {
        text += std::string(kDot) + "acq " + acquisition;
    }
    if (!run.empty()) {
        text += std::string(kDot) + "run " + run;
    }
    if (!bids) {
        text += std::string(kDot) + utf8_from_path(path.filename());
    }
    return text;
}

//=============================================================================================================

JSONObject InspectLibraryItem::to_json() const
{
    const auto entity = [](const std::string& value) {
        return value.empty() ? JSONValue(nullptr) : JSONValue(value);
    };
    return JSONObject{{"id", id},
                      {"file", utf8_from_path(path)},
                      {"title", title()},
                      {"kind", std::string(analyze_file_kind_name(kind))},
                      {"bids", bids},
                      {"subject", entity(subject)},
                      {"session", entity(session)},
                      {"task", entity(task)},
                      {"acquisition", entity(acquisition)},
                      {"run", entity(run)},
                      {"datatype", entity(datatype)},
                      {"size", static_cast<std::int64_t>(size)},
                      {"info", info.to_json()},
                      {"error", error.empty() ? JSONValue(nullptr) : JSONValue(error)}};
}

//=============================================================================================================

bool InspectAnnotation::empty() const
{
    return flag == InspectFlag::None && rating == 0 && note.empty();
}

//=============================================================================================================

JSONObject InspectAnnotation::to_json() const
{
    return JSONObject{{"flag", std::string(inspect_flag_name(flag))}, {"rating", rating}, {"note", note}, {"changed", changed.empty() ? JSONValue(nullptr) : JSONValue(changed)}};
}

//=============================================================================================================

Expected<InspectAnnotations> InspectAnnotations::read(const std::filesystem::path& root)
{
    InspectAnnotations annotations;
    const std::filesystem::path file = root / std::string(kFileName);
    std::error_code error;
    if (!std::filesystem::exists(file, error)) {
        return annotations;
    }
    const Expected<std::string> text = read_text_file(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    JSONParseError parseError;
    const JSONDocument document = JSONDocument::from_json(*text, &parseError);
    if (!document.is_object() || document.object().value("schema").to_string() != kSchema) {
        return fail(ErrorCode::Format, "{} is no sidecar of MNE Inspect (schema {})", utf8_from_path(file), kSchema);
    }
    for (const auto& member : document.object()) {
        if (member.key() != "schema" && member.key() != "items") {
            annotations.m_extra.insert(member.key(), member.value());
        }
    }
    for (const auto& member : document.object().value("items").to_object()) {
        const JSONObject& entry = member.value().to_object();
        InspectAnnotation annotation;
        annotation.flag = inspect_flag_from_name(entry.value("flag").to_string("none")).value_or(InspectFlag::None);
        annotation.rating = std::clamp(entry.value("rating").to_int(0), 0, 5);
        annotation.note = entry.value("note").to_std_string();
        annotation.changed = entry.value("changed").to_std_string();
        annotations.set(member.key(), std::move(annotation));
    }
    return annotations;
}

//=============================================================================================================

Expected<void> InspectAnnotations::write(const std::filesystem::path& root) const
{
    const std::filesystem::path file = root / std::string(kFileName);
    const std::filesystem::path partial = root / (std::string(kFileName) + ".partial");
    if (Expected<void> written = write_text_file(partial, JSONDocument(to_json()).to_json()); !written) {
        return written;
    }
    std::error_code error;
    std::filesystem::rename(partial, file, error);
    if (error) {
        std::filesystem::remove(partial, error);
        return fail(ErrorCode::Io, "cannot replace {}", utf8_from_path(file));
    }
    return {};
}

//=============================================================================================================

InspectAnnotation InspectAnnotations::of(std::string_view id) const
{
    const auto found = m_items.find(id);
    return found == m_items.end() ? InspectAnnotation() : found->second;
}

//=============================================================================================================

void InspectAnnotations::set(const std::string& id, InspectAnnotation annotation)
{
    if (annotation.empty()) {
        m_items.erase(id);
        return;
    }
    m_items[id] = std::move(annotation);
}

//=============================================================================================================

JSONObject InspectAnnotations::to_json() const
{
    JSONObject items;
    for (const auto& [id, annotation] : m_items) {
        items.insert(id, annotation.to_json());
    }
    JSONObject json = m_extra;
    json.insert("schema", std::string(kSchema));
    json.insert("items", items);
    return json;
}

//=============================================================================================================

bool InspectLibraryFilter::empty() const
{
    return text.empty() && subject.empty() && session.empty() && task.empty() && datatype.empty() && kind.empty() && !has_bads && !sfreq && !flag && min_rating <= 0;
}

//=============================================================================================================

bool InspectLibraryFilter::matches(const InspectLibraryItem& item, const InspectAnnotation& annotation) const
{
    if ((!subject.empty() && item.subject != subject) || (!session.empty() && item.session != session) || (!task.empty() && item.task != task) ||
        (!datatype.empty() && item.datatype != datatype) || (!kind.empty() && analyze_file_kind_name(item.kind) != kind)) {
        return false;
    }
    if (has_bads && *has_bads == item.info.bads.empty()) {
        return false;
    }
    if (sfreq && (!item.info.sfreq || std::abs(*item.info.sfreq - *sfreq) > 0.5)) {
        return false;
    }
    if ((flag && annotation.flag != *flag) || annotation.rating < min_rating) {
        return false;
    }
    if (!text.empty()) {
        const std::string haystack = haystack_of(item, annotation);
        for (const std::string& word : words_of(text)) {
            if (!haystack.contains(word)) {
                return false;
            }
        }
    }
    return true;
}

//=============================================================================================================

JSONObject InspectLibraryFilter::to_json() const
{
    JSONObject json;
    for (const auto& [key, value] : std::array<std::pair<const char*, const std::string*>, 6>{
             {{"text", &text}, {"subject", &subject}, {"session", &session}, {"task", &task}, {"datatype", &datatype}, {"kind", &kind}}}) {
        if (!value->empty()) {
            json.insert(key, *value);
        }
    }
    if (has_bads) {
        json.insert("has_bads", *has_bads);
    }
    if (sfreq) {
        json.insert("sfreq", *sfreq);
    }
    if (flag) {
        json.insert("flag", std::string(inspect_flag_name(*flag)));
    }
    if (min_rating > 0) {
        json.insert("min_rating", min_rating);
    }
    return json;
}

//=============================================================================================================

Expected<InspectLibrary> InspectLibrary::open(const std::filesystem::path& root)
{
    std::error_code error;
    if (!std::filesystem::is_directory(root, error)) {
        return fail(ErrorCode::NotFound, "{} is no folder", utf8_from_path(root));
    }
    InspectLibrary library;
    library.m_root = root;
    library.m_name = utf8_from_path(root.filename().empty() ? root.parent_path().filename() : root.filename());
    std::set<std::filesystem::path> listed;
    if (BIDSDataset::is_dataset(root)) {
        Expected<BIDSDataset> dataset = BIDSDataset::read(root);
        if (!dataset) {
            return std::unexpected(dataset.error());
        }
        library.m_bids = true;
        if (!dataset->description().name.empty() && dataset->description().name != "[Unspecified]") {
            library.m_name = dataset->description().name;
        }
        for (const BIDSRecording& recording : dataset->recordings()) {
            InspectLibraryItem item;
            item.path = recording.path.file_path();
            item.id = id_of(root, item.path);
            item.kind = AnalyzeFileKind::Raw;
            item.bids = true;
            item.subject = recording.path.subject();
            item.session = recording.path.session();
            item.task = recording.path.task();
            item.acquisition = recording.path.acquisition();
            item.run = recording.path.run();
            item.datatype = recording.path.datatype();
            item.info = inspect_info_of(recording);
            // Only what the sidecars do not say is read from the header
            if (!item.info.sfreq || !item.info.duration || item.info.channel_types.empty() || !item.info.digitized || !item.info.line_freq || !item.info.events) {
                if (Expected<void> read = inspect_read_header(item.path, item.info); !read) {
                    item.error = read.error().what();
                }
            }
            stat_item(item);
            listed.insert(item.path);
            library.m_items.push_back(std::move(item));
        }
    }
    // Every other file MNE reads: derived data and MRI of a dataset, everything of a folder
    for (auto it = std::filesystem::recursive_directory_iterator(root, error); it != std::filesystem::recursive_directory_iterator() && library.m_items.size() < kMaxFiles;
         it.increment(error)) {
        if (skipped(it)) {
            if (it->is_directory(error)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(error) || listed.contains(it->path())) {
            continue;
        }
        const AnalyzeFileKind kind = kind_of(it->path());
        if (kind == AnalyzeFileKind::Unknown) {
            continue;
        }
        InspectLibraryItem item;
        item.path = it->path();
        item.id = id_of(root, item.path);
        item.kind = kind;
        if (const std::optional<BIDSPath> entities = BIDSPath::from_file(root, item.path)) {
            item.subject = entities->subject();
            item.session = entities->session();
            item.task = entities->task();
            item.acquisition = entities->acquisition();
            item.run = entities->run();
            item.datatype = entities->datatype();
        }
        if (kind == AnalyzeFileKind::Raw) {
            if (Expected<void> read = inspect_read_header(item.path, item.info); !read) {
                item.error = read.error().what();
            }
        }
        stat_item(item);
        library.m_items.push_back(std::move(item));
    }
    std::ranges::sort(library.m_items, {}, &InspectLibraryItem::id);
    Expected<InspectAnnotations> annotations = InspectAnnotations::read(root);
    if (!annotations) {
        return std::unexpected(annotations.error());
    }
    library.m_annotations = std::move(*annotations);
    return library;
}

//=============================================================================================================

const InspectLibraryItem* InspectLibrary::find(std::string_view id) const
{
    const auto found = std::ranges::find(m_items, id, &InspectLibraryItem::id);
    return found == m_items.end() ? nullptr : &*found;
}

//=============================================================================================================

std::vector<const InspectLibraryItem*> InspectLibrary::list(const InspectLibraryFilter& filter) const
{
    std::vector<const InspectLibraryItem*> listed;
    for (const InspectLibraryItem& item : m_items) {
        if (filter.matches(item, m_annotations.of(item.id))) {
            listed.push_back(&item);
        }
    }
    return listed;
}

//=============================================================================================================

JSONObject InspectLibrary::facets() const
{
    std::set<std::string> subjects;
    std::set<std::string> sessions;
    std::set<std::string> tasks;
    std::set<std::string> datatypes;
    std::set<std::string> kinds;
    std::set<double> rates;
    for (const InspectLibraryItem& item : m_items) {
        for (const auto& [set, value] : std::array<std::pair<std::set<std::string>*, const std::string*>, 4>{
                 {{&subjects, &item.subject}, {&sessions, &item.session}, {&tasks, &item.task}, {&datatypes, &item.datatype}}}) {
            if (!value->empty()) {
                set->insert(*value);
            }
        }
        kinds.insert(std::string(analyze_file_kind_name(item.kind)));
        if (item.info.sfreq) {
            rates.insert(std::round(*item.info.sfreq * 100.0) / 100.0);
        }
    }
    const auto list = [](const std::set<std::string>& values) {
        return JSONArray::from_string_list(std::vector<std::string>(values.begin(), values.end()));
    };
    JSONArray sfreqs;
    for (const double rate : rates) {
        // A named value: moving a JSONValue temporary into the array trips GCC 14's -Wmaybe-uninitialized at -O1
        const JSONValue value(rate);
        sfreqs.append(value);
    }
    return JSONObject{{"subject", list(subjects)}, {"session", list(sessions)}, {"task", list(tasks)}, {"datatype", list(datatypes)}, {"kind", list(kinds)}, {"sfreq", sfreqs}};
}

//=============================================================================================================

Expected<void> InspectLibrary::annotate(std::string_view id, InspectAnnotation annotation)
{
    if (find(id) == nullptr) {
        return fail(ErrorCode::NotFound, "the library has no file '{}'", id);
    }
    annotation.rating = std::clamp(annotation.rating, 0, 5);
    annotation.changed = now_iso();
    InspectAnnotations changed = m_annotations;
    changed.set(std::string(id), std::move(annotation));
    if (Expected<void> written = changed.write(m_root); !written) {
        return written;
    }
    m_annotations = std::move(changed);
    return {};
}
