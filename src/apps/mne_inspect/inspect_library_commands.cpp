//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect on the application's thread and its inspect.library.* commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library_commands.h"

#include <analyze_schema.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** At most this many files are listed in the result of inspect.library.list, unless its limit says otherwise. */
constexpr std::size_t kListedInResult = 500;

/** @return The schema of the parameter naming a file of the library. */
JSONObject item_property(const std::string& description)
{
    return JSONObject{{"type", "string"}, {"description", description + " Its id: the path below the library's root with '/' (inspect.library.list)."}};
}

/** @return A short entry of a listed file: what the grid, the list and an agent need. */
JSONObject listed_entry(const InspectLibraryItem& item, const InspectAnnotation& annotation)
{
    JSONObject entry{{"id", item.id},
                     {"title", item.title()},
                     {"folder", item.folder()},
                     {"kind", std::string(analyze_file_kind_name(item.kind))},
                     {"subject", item.subject},
                     {"session", item.session},
                     {"task", item.task},
                     {"run", item.run},
                     {"datatype", item.datatype},
                     {"sfreq", item.info.sfreq ? JSONValue(*item.info.sfreq) : JSONValue(nullptr)},
                     {"channels", item.info.channel_types.empty() ? JSONValue(nullptr) : JSONValue(item.info.channel_count())},
                     {"bads", static_cast<std::int64_t>(item.info.bads.size())},
                     {"read", item.read},
                     {"flag", std::string(inspect_flag_name(annotation.flag))},
                     {"rating", annotation.rating}};
    return entry;
}

/** @return The error of a file the library does not have. */
CommandError unknown_item(std::string_view id)
{
    return CommandError{"unknown_item", std::format("the library has no file '{}'", id), "list its files with inspect.library.list and give one's id"};
}

/** @return The library's filter from the parameters of inspect.library.list. */
std::expected<InspectLibraryFilter, CommandError> filter_of(const JSONObject& params)
{
    InspectLibraryFilter filter;
    filter.text = params["text"].to_std_string();
    filter.subject = params["subject"].to_std_string();
    filter.session = params["session"].to_std_string();
    filter.task = params["task"].to_std_string();
    filter.datatype = params["datatype"].to_std_string();
    filter.kind = params["kind"].to_std_string();
    if (filter.subject.starts_with("sub-")) {
        filter.subject.erase(0, 4);
    }
    if (filter.session.starts_with("ses-")) {
        filter.session.erase(0, 4);
    }
    if (params.contains("has_bads")) {
        filter.has_bads = params["has_bads"].to_bool();
    }
    if (params.contains("sfreq")) {
        filter.sfreq = params["sfreq"].to_double();
    }
    if (params.contains("flag")) {
        filter.flag = inspect_flag_from_name(params["flag"].to_string());
        if (!filter.flag) {
            return std::unexpected(CommandError{"invalid_params", std::format("no flag '{}'", params["flag"].to_string()), "flag is none, pick or reject"});
        }
    }
    filter.min_rating = params["min_rating"].to_int(0);
    return filter;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InspectLibrarySession::InspectLibrarySession(Dispatcher dispatcher, std::size_t threads)
: m_dispatcher(std::move(dispatcher))
, m_previews(std::make_unique<InspectPreviews>(threads))
{
    // A preview drawn on its thread is handed to the application's thread, for the library it was asked for
    m_previews->set_listener([this, alive = std::weak_ptr<bool>(m_alive)](const std::string& id, const InspectPreviewOutcome& outcome) {
        auto take = [this, alive, id, outcome]() {
            if (!alive.expired()) {
                take_preview(id, outcome);
            }
        };
        if (m_dispatcher) {
            m_dispatcher(std::move(take));
        } else {
            take();
        }
    });
}

//=============================================================================================================

InspectLibrarySession::~InspectLibrarySession()
{
    m_alive.reset();
    m_previews.reset();
}

//=============================================================================================================

void InspectLibrarySession::show(std::optional<InspectLibrary> library)
{
    m_previews->clear();
    m_ready.clear();
    m_library = std::move(library);
    ++m_generation;
    m_scanJob.clear();
    m_scanRead = 0;
    m_scanTotal = 0;
    m_filter = {};
    m_selected.clear();
    m_compared.reset();
    m_cache = m_library ? InspectPreviewCache(InspectPreviewCache::folder_of(m_library->root())) : InspectPreviewCache();
    relist();
    if (m_library) {
        // Previews of files that changed or went are of no use any more
        static_cast<void>(m_cache.prune(m_library->items()));
        for (const InspectLibraryItem& item : m_library->items()) {
            if (inspect_has_preview(item.kind)) {
                m_previews->request(item, m_cache);
            }
        }
    }
    notify(Change::Opened);
}

//=============================================================================================================

void InspectLibrarySession::set_filter(InspectLibraryFilter filter)
{
    m_filter = std::move(filter);
    relist();
    notify(Change::Listed);
}

//=============================================================================================================

void InspectLibrarySession::select(std::string id)
{
    m_selected = std::move(id);
    notify(Change::Selected);
}

//=============================================================================================================

void InspectLibrarySession::compare(std::optional<std::pair<std::string, std::string>> pair)
{
    m_compared = std::move(pair);
    notify(Change::Compared);
}

//=============================================================================================================

void InspectLibrarySession::set_list_mode(bool list)
{
    m_listMode = list;
    notify(Change::Layout);
}

//=============================================================================================================

void InspectLibrarySession::annotated()
{
    relist();
    notify(Change::Annotated);
}

//=============================================================================================================

void InspectLibrarySession::begin_scan(std::string job, std::size_t total)
{
    m_scanJob = std::move(job);
    m_scanRead = 0;
    m_scanTotal = total;
    notify(Change::Read);
}

//=============================================================================================================

void InspectLibrarySession::take_metadata(std::uint64_t generation, const std::vector<InspectLibraryItem>& items)
{
    if (generation != m_generation || !m_library || items.empty()) {
        return;
    }
    for (const InspectLibraryItem& item : items) {
        m_library->update(item);
    }
    m_scanRead += items.size();
    relist();
    notify(Change::Read);
}

//=============================================================================================================

void InspectLibrarySession::end_scan(std::uint64_t generation)
{
    if (generation != m_generation || m_scanJob.empty()) {
        return;
    }
    m_scanJob.clear();
    notify(Change::Read);
}

//=============================================================================================================

JSONValue InspectLibrarySession::scan_json() const
{
    if (m_scanJob.empty()) {
        return JSONValue(nullptr);
    }
    return JSONObject{{"job", m_scanJob}, {"read", static_cast<std::int64_t>(m_scanRead)}, {"total", static_cast<std::int64_t>(m_scanTotal)}};
}

//=============================================================================================================

std::optional<InspectPreviewOutcome> InspectLibrarySession::preview(const std::string& id) const
{
    const auto found = m_ready.find(id);
    return found == m_ready.end() ? std::nullopt : std::optional<InspectPreviewOutcome>(found->second);
}

//=============================================================================================================

void InspectLibrarySession::take_preview(const std::string& id, InspectPreviewOutcome outcome)
{
    const InspectLibraryItem* item = m_library ? m_library->find(id) : nullptr;
    if (item == nullptr || item->path != outcome.source) {
        return;
    }
    m_ready.insert_or_assign(id, std::move(outcome));
    notify(Change::Previewed);
}

//=============================================================================================================

JSONObject InspectLibrarySession::preview_counts() const
{
    std::int64_t ready = 0;
    std::int64_t cached = 0;
    std::int64_t failed = 0;
    for (const auto& [id, outcome] : m_ready) {
        ready += outcome.ok() ? 1 : 0;
        cached += outcome.ok() && outcome.cached ? 1 : 0;
        failed += outcome.ok() ? 0 : 1;
    }
    return JSONObject{{"ready", ready}, {"cached", cached}, {"failed", failed}, {"pending", static_cast<std::int64_t>(m_previews->pending())}};
}

//=============================================================================================================

int InspectLibrarySession::add_listener(std::function<void(Change)> listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void InspectLibrarySession::remove_listener(int id)
{
    m_listeners.erase(id);
}

//=============================================================================================================

JSONObject InspectLibrarySession::to_json() const
{
    if (!m_library) {
        return JSONObject{{"open", false}};
    }
    JSONValue compared(nullptr);
    if (m_compared) {
        compared = JSONArray{m_compared->first, m_compared->second};
    }
    return JSONObject{{"open", true},
                      {"root", utf8_from_path(m_library->root())},
                      {"name", m_library->name()},
                      {"bids", m_library->bids()},
                      {"items", static_cast<std::int64_t>(m_library->items().size())},
                      {"listed", static_cast<std::int64_t>(m_listed.size())},
                      {"filter", m_filter.to_json()},
                      {"selected", m_selected.empty() ? JSONValue(nullptr) : JSONValue(m_selected)},
                      {"compared", std::move(compared)},
                      {"layout", m_listMode ? "list" : "grid"},
                      {"previews", preview_counts()},
                      {"scan", scan_json()},
                      {"unread", static_cast<std::int64_t>(std::ranges::count_if(m_library->items(), [](const InspectLibraryItem& item) { return !item.read; }))},
                      {"annotated", static_cast<std::int64_t>(m_library->annotations().items().size())}};
}

//=============================================================================================================

void InspectLibrarySession::notify(Change change)
{
    // A listener may add or remove listeners
    const std::map<int, std::function<void(Change)>> listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        listener(change);
    }
}

//=============================================================================================================

void InspectLibrarySession::relist()
{
    m_listed = m_library ? m_library->list(m_filter) : std::vector<const InspectLibraryItem*>();
}

//=============================================================================================================

InspectLibraryCommands::InspectLibraryCommands(viz::Application& application, InspectLibrarySession& library)
: m_application(application)
, m_library(library)
{
    register_browsing();
    register_scan();
    if (!kInspectBrowser) {
        register_annotations();
    }
    register_previews();
}

//=============================================================================================================

InspectLibraryCommands::~InspectLibraryCommands()
{
    m_alive.reset();
    if (!m_library.scan_job().empty()) {
        m_application.cancel_job(m_library.scan_job());
    }
}

//=============================================================================================================

void InspectLibraryCommands::add(CommandEntry entry)
{
    const std::string id = entry.id;
    entry.group = "Library";
    if (!entry.enabled) {
        entry.enabled = [this]() {
            return m_library.library() != nullptr;
        };
    }
    if (EngineExpected<void> added = m_application.add_command(std::move(entry)); !added) {
        m_errors.push_back(std::format("{}: {}", id, added.error().message));
    }
}

//=============================================================================================================

std::expected<const InspectLibraryItem*, CommandError> InspectLibraryCommands::item_of(const JSONObject& params, std::string_view key) const
{
    const std::string id = params[key].to_std_string();
    const InspectLibraryItem* item = m_library.library() != nullptr ? m_library.library()->find(id) : nullptr;
    if (item == nullptr) {
        return std::unexpected(unknown_item(id));
    }
    return item;
}

//=============================================================================================================

void InspectLibraryCommands::register_browsing()
{
    // Listing a dataset reads its sidecars and the headers they leave out: off the application's thread
    CommandEntry open;
    open.id = "inspect.library.open";
    open.label = "Open library";
    open.group = "Library";
    open.menu_path = "File/Open Library\xE2\x80\xA6";
    open.default_shortcut = "Ctrl+Shift+L";
    open.description = "Opens a folder or a BIDS dataset as the library: every recording and file MNE reads, listed at once; their metadata - subject, "
                       "session, task, run, datatype, duration, channels by type, bad channels, sampling rate, line frequency, digitization, events and what "
                       "their kind tells beside - from the BIDS sidecars, else from each file, are read afterwards by inspect.library.scan, a job with "
                       "progress (app.job) that can be cancelled (app.cancel), and kept in the user's cache so that the library opens again at once; the "
                       "previews are computed in the background and cached.";
    if (kInspectBrowser) {
        open.description = "Choose a small local folder or BIDS dataset. Its files, metadata and previews stay in this page's memory.";
    }
    open.kind = CommandKind::Dialog;
    open.params = analyze_object_schema(JSONObject{{"folder", JSONObject{{"type", "string"}, {"description", "The folder or the root of the BIDS dataset."}}}}, {"folder"});
    open.result = analyze_result_schema("{\"name\", \"root\", \"bids\", \"items\", \"unread\", \"scan\": the job reading the metadata or null, \"facets\", \"seconds\"}");
    open.effects = EffectConfigure;
    open.examples = {JSONObject{{"folder", "ds000248"}}};
    if (EngineExpected<void> added = m_application.add_compute_command(std::move(open), [this](const JSONObject& params) -> std::expected<viz::ComputePlan, CommandError> {
            const std::filesystem::path folder = path_from_utf8(params["folder"].to_std_string());
            auto opened = std::make_shared<std::optional<Expected<InspectLibrary>>>();
            auto seconds = std::make_shared<double>(0.0);
            viz::ComputePlan plan;
            plan.compute = [folder, opened, seconds]() -> std::expected<void, CommandError> {
                const auto started = std::chrono::steady_clock::now();
                opened->emplace(InspectLibrary::list(folder));
                *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                return {};
            };
            plan.commit = [this, opened, seconds]() -> CommandOutcome {
                Expected<InspectLibrary>& library = **opened;
                if (!library) {
                    return std::unexpected(analyze_error_of(library.error(), "give a folder of recordings or the root of a BIDS dataset (with dataset_description.json or sub-* folders)"));
                }
                // A scan of the library shown before has nothing to read any more
                if (!m_library.scan_job().empty()) {
                    m_application.cancel_job(m_library.scan_job());
                }
                m_library.show(std::move(*library));
                const InspectLibrary& shown = *m_library.library();
                const JSONValue scan = start_scan();
                return JSONValue(JSONObject{{"name", shown.name()},
                                            {"root", utf8_from_path(shown.root())},
                                            {"bids", shown.bids()},
                                            {"items", static_cast<std::int64_t>(shown.items().size())},
                                            {"unread", static_cast<std::int64_t>(shown.unread().size())},
                                            {"scan", scan},
                                            {"facets", shown.facets()},
                                            {"previews", m_library.preview_counts()},
                                            {"seconds", *seconds}});
            };
            return plan;
        });
        !added) {
        m_errors.push_back(std::format("inspect.library.open: {}", added.error().message));
    }

    CommandEntry close;
    close.id = "inspect.library.close";
    close.label = "Close library";
    close.menu_path = "File/Close Library";
    close.description = "Closes the library; the files opened from it stay open.";
    close.kind = CommandKind::Instant;
    close.params = analyze_object_schema();
    close.result = analyze_result_schema("{\"closed\"}");
    close.effects = EffectConfigure;
    close.handler = [this](const JSONObject&) -> CommandOutcome {
        if (!m_library.scan_job().empty()) {
            m_application.cancel_job(m_library.scan_job());
        }
        m_library.show(std::nullopt);
        return JSONValue(JSONObject{{"closed", true}});
    };
    add(std::move(close));

    CommandEntry list;
    list.id = "inspect.library.list";
    list.label = "Filter library";
    list.menu_path = "View/Filter Library\xE2\x80\xA6";
    list.default_shortcut = "Ctrl+F";
    list.description = "Lists the files of the library that match every criterion given - words of their name or metadata, subject, session, task, datatype, "
                       "kind, bad channels, sampling rate, flag and stars - and shows only them; no criterion lists every file.";
    list.kind = CommandKind::Command;
    std::vector<std::string> kinds;
    for (const AnalyzeFileKind kind : analyze_file_kinds()) {
        kinds.emplace_back(analyze_file_kind_name(kind));
    }
    list.params = analyze_object_schema(
        JSONObject{{"text", JSONObject{{"type", "string"}, {"description", "Words that must all occur in the file's name or metadata (case-insensitive), e.g. 'audvis 02'."}}},
                   {"subject", JSONObject{{"type", "string"}, {"description", "The subject, e.g. '01' or 'sub-01'."}}},
                   {"session", JSONObject{{"type", "string"}, {"description", "The session, e.g. '01' or 'ses-01'."}}},
                   {"task", JSONObject{{"type", "string"}, {"description", "The task, e.g. 'audvis'."}}},
                   {"datatype", JSONObject{{"type", "string"}, {"description", "The datatype: meg, eeg, ieeg, anat, ..."}}},
                   {"kind", JSONObject{{"type", "string"}, {"enum", JSONArray::from_string_list(kinds)}, {"description", "The kind of file."}}},
                   {"has_bads", JSONObject{{"type", "boolean"}, {"description", "Only files with (true) or without (false) bad channels."}}},
                   {"sfreq", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"description", "The sampling rate, Hz, within 0.5 Hz."}}},
                   {"flag", JSONObject{{"type", "string"}, {"enum", JSONArray{"none", "pick", "reject"}}, {"description", "The flag."}}},
                   {"min_rating", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 5}, {"description", "At least this many stars."}}},
                   {"offset", JSONObject{{"type", "integer"}, {"minimum", 0}, {"default", 0}, {"description", "The first of the files listed to return, for the next page."}}},
                   {"limit",
                    JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 5000}, {"default", static_cast<std::int64_t>(kListedInResult)}, {"description", "At most this many files returned."}}}});
    list.result = analyze_result_schema("{\"listed\", \"total\", \"offset\", \"returned\", \"more\": whether files listed follow (offset + returned < listed), \"filter\", "
                                        "\"items\": [{\"id\", \"title\", \"folder\", \"kind\", \"subject\", ..., \"read\", \"flag\", \"rating\"}]}");
    list.effects = EffectConfigure;
    list.ui_hints = JSONObject{{"reveals", "library"}};
    list.examples = {JSONObject{}, JSONObject{{"subject", "01"}, {"datatype", "meg"}}, JSONObject{{"has_bads", true}, {"min_rating", 3}}};
    if (kInspectBrowser) {
        list.description = "Filter the library by name, kind or recording metadata.";
        JSONObject properties = list.params["properties"].to_object();
        properties.remove("flag");
        properties.remove("min_rating");
        list.params.insert("properties", properties);
        list.examples = {JSONObject{}, JSONObject{{"subject", "01"}, {"datatype", "meg"}}};
    }
    list.handler = [this](const JSONObject& params) -> CommandOutcome {
        std::expected<InspectLibraryFilter, CommandError> filter = filter_of(params);
        if (!filter) {
            return std::unexpected(filter.error());
        }
        m_library.set_filter(std::move(*filter));
        // A page of the files listed: an agent asks for the next one while "more" says there is one
        const std::size_t offset = static_cast<std::size_t>(std::max(0, params["offset"].to_int(0)));
        const std::size_t limit = static_cast<std::size_t>(std::clamp(params["limit"].to_int(static_cast<int>(kListedInResult)), 1, 5000));
        JSONArray items;
        for (std::size_t i = offset; i < m_library.listed().size() && items.size() < limit; ++i) {
            const InspectLibraryItem& item = *m_library.listed()[i];
            items.append(listed_entry(item, m_library.library()->annotations().of(item.id)));
        }
        return JSONValue(JSONObject{{"listed", static_cast<std::int64_t>(m_library.listed().size())},
                                    {"total", static_cast<std::int64_t>(m_library.library()->items().size())},
                                    {"offset", static_cast<std::int64_t>(offset)},
                                    {"returned", static_cast<std::int64_t>(items.size())},
                                    {"more", offset + items.size() < m_library.listed().size()},
                                    {"filter", m_library.filter().to_json()},
                                    {"items", items}});
    };
    add(std::move(list));

    CommandEntry select;
    select.id = "inspect.library.select";
    select.label = "Select in library";
    select.description = kInspectBrowser ? "Selects a file and shows its metadata and preview."
                                         : "Selects a file of the library and shows all its metadata, its flag, stars and note and its preview in the inspector.";
    select.kind = CommandKind::Command;
    select.params = analyze_object_schema(JSONObject{{"item", item_property("The file.")}}, {"item"});
    select.result = analyze_result_schema("the file with its metadata, \"annotation\" and \"preview\"");
    select.ui_hints = JSONObject{{"reveals", "library"}};
    select.effects = EffectConfigure;
    select.examples = {JSONObject{{"item", "sub-01/meg/sub-01_task-rest_meg.fif"}}};
    select.handler = [this](const JSONObject& params) -> CommandOutcome {
        const std::expected<const InspectLibraryItem*, CommandError> item = item_of(params);
        if (!item) {
            return std::unexpected(item.error());
        }
        m_library.select((*item)->id);
        JSONObject json = (*item)->to_json();
        json.insert("annotation", m_library.library()->annotations().of((*item)->id).to_json());
        const std::optional<InspectPreviewOutcome> preview = m_library.preview((*item)->id);
        json.insert("preview", preview && preview->ok() ? JSONValue(utf8_from_path(preview->file)) : JSONValue(nullptr));
        return JSONValue(std::move(json));
    };
    add(std::move(select));

    CommandEntry view;
    view.id = "inspect.library.view";
    view.label = "View in quick viewer";
    view.description = "Opens a file of the library in the quick viewer, in the view that suits it (as analyze.file.open), as a double click on it does.";
    view.kind = CommandKind::Command;
    view.params = analyze_object_schema(JSONObject{{"item", item_property("The file.")}}, {"item"});
    view.result = analyze_result_schema("the result of analyze.file.open: {\"ids\", \"kind\"}");
    view.effects = EffectConfigure;
    view.examples = {JSONObject{{"item", "sub-01/meg/sub-01_task-rest_meg.fif"}}};
    view.handler = [this](const JSONObject& params) -> CommandOutcome {
        const std::expected<const InspectLibraryItem*, CommandError> item = item_of(params);
        if (!item) {
            return std::unexpected(item.error());
        }
        m_library.select((*item)->id);
        const std::string kind = (*item)->kind == AnalyzeFileKind::Unknown ? std::string("auto") : std::string(analyze_file_kind_name((*item)->kind));
        return m_application.run("analyze.file.open", JSONObject{{"file", utf8_from_path((*item)->path)}, {"kind", kind}});
    };
    add(std::move(view));

    CommandEntry compare;
    compare.id = "inspect.library.compare";
    compare.label = "Compare two files";
    compare.description = "Shows two files of the library side by side: their previews and their metadata row by row, the differences marked, and the bad "
                          "channels of one that are good in the other.";
    compare.kind = CommandKind::Command;
    compare.params = analyze_object_schema(JSONObject{{"a", item_property("One file.")}, {"b", item_property("The other file.")}}, {"a", "b"});
    compare.result = analyze_result_schema("{\"a\", \"b\", \"rows\": [{\"field\", \"label\", \"a\", \"b\", \"differs\"}], \"differences\", \"bads_only_a\", \"bads_only_b\", \"previews\"}");
    compare.effects = EffectConfigure;
    compare.examples = {JSONObject{{"a", "sub-01/meg/sub-01_task-rest_meg.fif"}, {"b", "sub-02/meg/sub-02_task-rest_meg.fif"}}};
    compare.handler = [this](const JSONObject& params) -> CommandOutcome {
        const std::expected<const InspectLibraryItem*, CommandError> a = item_of(params, "a");
        const std::expected<const InspectLibraryItem*, CommandError> b = item_of(params, "b");
        if (!a || !b) {
            return std::unexpected(!a ? a.error() : b.error());
        }
        if (*a == *b) {
            return std::unexpected(CommandError{"invalid_params", "a file is compared with another one, not with itself", "give two different files"});
        }
        m_library.compare(std::pair((*a)->id, (*b)->id));
        JSONObject json = inspect_compare(**a, **b);
        JSONObject previews;
        for (const InspectLibraryItem* item : {*a, *b}) {
            const std::optional<InspectPreviewOutcome> preview = m_library.preview(item->id);
            previews.insert(item->id, preview && preview->ok() ? JSONValue(utf8_from_path(preview->file)) : JSONValue(nullptr));
        }
        json.insert("previews", previews);
        return JSONValue(std::move(json));
    };
    add(std::move(compare));

    CommandEntry layout;
    layout.id = "inspect.library.layout";
    layout.label = "Grid or list";
    layout.description = "Shows the library's files as a grid of previews with badges, or as a list with a column per metadata field.";
    layout.kind = CommandKind::Command;
    layout.params = analyze_object_schema(JSONObject{{"mode", analyze_enum_schema({"grid", "list"}, "Grid of previews, or list of metadata.", "grid")}});
    layout.result = analyze_result_schema("{\"mode\"}");
    layout.effects = EffectConfigure;
    // The library shows its new layout, also when another tile was in front of it
    layout.ui_hints = JSONObject{{"reveals", "library"}};
    layout.examples = {JSONObject{{"mode", "list"}}};
    layout.handler = [this](const JSONObject& params) -> CommandOutcome {
        const bool list = params["mode"].to_string("grid") == "list";
        m_library.set_list_mode(list);
        return JSONValue(JSONObject{{"mode", list ? "list" : "grid"}});
    };
    add(std::move(layout));
}

//=============================================================================================================

void InspectLibraryCommands::register_scan()
{
    CommandEntry scan;
    scan.id = "inspect.library.scan";
    scan.label = "Read library metadata";
    scan.group = "Library";
    scan.description = "Reads the metadata of the library's files that are not read yet (inspect.library.open starts it): the header of raw data, the "
                       "measurement info and facts of the other kinds. A job: its progress in app.job, cancelled by app.cancel (the files read so far "
                       "keep their metadata); what is read is kept in the user's cache, so that the library opens again at once.";
    if (kInspectBrowser) {
        scan.description = "Read missing metadata from local files in the background. The cache lasts until the page closes.";
    }
    scan.params = analyze_object_schema();
    scan.effects = EffectConfigure;
    scan.examples = {JSONObject{}};
    scan.enabled = [this]() {
        return m_library.library() != nullptr && m_library.scan_job().empty();
    };
    if (EngineExpected<void> added = m_application.add_job_command(std::move(scan), [this](const JSONObject&) -> std::expected<viz::JobPlan, CommandError> {
            const InspectLibrary* library = m_library.library();
            if (library == nullptr) {
                return std::unexpected(CommandError{"no_library", "no library is open", "open a folder or BIDS dataset with inspect.library.open"});
            }
            // Copies of the files: the work reads nothing the application's thread changes, and hands what it read
            // back to it in batches
            auto items = std::make_shared<std::vector<InspectLibraryItem>>(library->unread());
            const std::uint64_t generation = m_library.generation();
            viz::JobPlan plan;
            plan.label = std::format("Reading the metadata of {}", library->name());
            // The work may outlive the commands (it ends soon after the cancel of their destructor): it reaches the
            // application, which outlives every job, and the session only while the commands live
            plan.work = [application = &m_application, session = &m_library, items, generation, root = library->root(), alive = std::weak_ptr<bool>(m_alive)](const viz::JobContext& job) -> std::expected<JSONValue, CommandError> {
                const auto started = std::chrono::steady_clock::now();
                auto last = started;
                std::vector<InspectLibraryItem> batch;
                std::vector<InspectLibraryItem> read;
                std::int64_t failed = 0;
                const auto hand_over = [application, session, &batch, generation, alive]() {
                    application->post([session, generation, alive, read = std::exchange(batch, {})]() {
                        if (!alive.expired()) {
                            session->take_metadata(generation, read);
                        }
                    });
                };
                for (std::size_t i = 0; i < items->size() && !job.cancelled(); ++i) {
                    InspectLibraryItem item = (*items)[i];
                    failed += inspect_read_metadata(item) ? 0 : 1;
                    batch.push_back(item);
                    read.push_back(std::move(item));
                    job.progress(static_cast<double>(i + 1) / static_cast<double>(items->size()), std::format("{} of {} files", i + 1, items->size()));
                    const auto now = std::chrono::steady_clock::now();
                    if (batch.size() >= 64 || now - last > std::chrono::milliseconds(250)) {
                        hand_over();
                        last = now;
                    }
                }
                hand_over();
                static_cast<void>(InspectLibrary::cache_headers(root, read));
                // The scan ends for the session once its headers are cached; the job ends right after
                application->post([session, generation, alive]() {
                    if (!alive.expired()) {
                        session->end_scan(generation);
                    }
                });
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                if (job.cancelled()) {
                    return std::unexpected(CommandError{"cancelled", std::format("reading the metadata was cancelled after {} of {} files", read.size(), items->size()),
                                                        "run inspect.library.scan to read the rest"});
                }
                return JSONValue(JSONObject{{"read", static_cast<std::int64_t>(read.size())}, {"failed", failed}, {"seconds", seconds}});
            };
            return plan;
        });
        !added) {
        m_errors.push_back(std::format("inspect.library.scan: {}", added.error().message));
    }
}

//=============================================================================================================

JSONValue InspectLibraryCommands::start_scan()
{
    const InspectLibrary* library = m_library.library();
    if (library == nullptr || library->unread().empty()) {
        return JSONValue(nullptr);
    }
    const std::size_t total = library->unread().size();
    const CommandOutcome started = m_application.run("inspect.library.scan");
    if (!started) {
        return JSONValue(nullptr);
    }
    m_library.begin_scan((*started)["job"].to_std_string(), total);
    return (*started)["job"];
}

//=============================================================================================================

CommandOutcome InspectLibraryCommands::annotate(const JSONObject& params, const std::function<void(InspectAnnotation&)>& change)
{
    const std::expected<const InspectLibraryItem*, CommandError> item = item_of(params);
    if (!item) {
        return std::unexpected(item.error());
    }
    InspectLibrary& library = *m_library.library();
    InspectAnnotation annotation = library.annotations().of((*item)->id);
    change(annotation);
    if (Expected<void> written = library.annotate((*item)->id, annotation); !written) {
        return std::unexpected(analyze_error_of(written.error(), std::format("MNE Inspect keeps flags, stars and notes in {}; make that folder writable", utf8_from_path(InspectAnnotations::file_of(library.root()).parent_path()))));
    }
    m_library.annotated();
    JSONObject json = library.annotations().of((*item)->id).to_json();
    json.insert("item", (*item)->id);
    json.insert("file", utf8_from_path(InspectAnnotations::file_of(library.root())));
    return JSONValue(std::move(json));
}

//=============================================================================================================

void InspectLibraryCommands::register_annotations()
{
    // The one file MNE Inspect writes: the library's flags, stars and notes in the user's settings, never a file of the
    // dataset
    const auto writer = [](std::string id, std::string label, std::string description) {
        CommandEntry entry;
        entry.id = std::move(id);
        entry.label = std::move(label);
        entry.description = std::move(description) + " Kept in the user's settings (file in the result), the only file MNE Inspect writes; nothing is written into the library.";
        entry.kind = CommandKind::Command;
        entry.result = analyze_result_schema("{\"item\", \"flag\", \"rating\", \"note\", \"changed\", \"file\"}");
        entry.effects = EffectWriteFile | EffectConfigure;
        return entry;
    };

    CommandEntry flag = writer("inspect.library.flag", "Flag file", "Picks or rejects a file of the library, or takes its flag away.");
    flag.params = analyze_object_schema(JSONObject{{"item", item_property("The file.")}, {"flag", analyze_enum_schema({"pick", "reject", "none"}, "The flag; none takes it away.")}},
                                        {"item", "flag"});
    flag.examples = {JSONObject{{"item", "sub-01/meg/sub-01_task-rest_meg.fif"}, {"flag", "pick"}}};
    flag.handler = [this](const JSONObject& params) -> CommandOutcome {
        const InspectFlag value = inspect_flag_from_name(params["flag"].to_string()).value_or(InspectFlag::None);
        return annotate(params, [value](InspectAnnotation& annotation) { annotation.flag = value; });
    };
    add(std::move(flag));

    CommandEntry rate = writer("inspect.library.rate", "Rate file", "Gives a file of the library 0 to 5 stars.");
    rate.params = analyze_object_schema(
        JSONObject{{"item", item_property("The file.")}, {"stars", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 5}, {"description", "Stars, 0 to 5; 0 takes them away."}}}},
        {"item", "stars"});
    rate.examples = {JSONObject{{"item", "sub-01/meg/sub-01_task-rest_meg.fif"}, {"stars", 4}}};
    rate.handler = [this](const JSONObject& params) -> CommandOutcome {
        const int stars = params["stars"].to_int();
        return annotate(params, [stars](InspectAnnotation& annotation) { annotation.rating = stars; });
    };
    add(std::move(rate));

    CommandEntry note = writer("inspect.library.note", "Note on file", "Notes something about a file of the library, e.g. what is wrong with it.");
    note.params = analyze_object_schema(JSONObject{{"item", item_property("The file.")}, {"note", JSONObject{{"type", "string"}, {"description", "The note; empty takes it away."}}}},
                                        {"item", "note"});
    note.examples = {JSONObject{{"item", "sub-01/meg/sub-01_task-rest_meg.fif"}, {"note", "EOG artefacts in the second half"}}};
    note.handler = [this](const JSONObject& params) -> CommandOutcome {
        std::string text = params["note"].to_std_string();
        return annotate(params, [text = std::move(text)](InspectAnnotation& annotation) { annotation.note = text; });
    };
    add(std::move(note));
}

//=============================================================================================================

void InspectLibraryCommands::register_previews()
{
    CommandEntry preview;
    preview.id = "inspect.library.preview";
    preview.label = "Compute previews";
    preview.group = "Library";
    preview.description = "Computes the previews of files of the library off the application's thread, or takes them from the cache of the library under "
                          "the user's cache folder - a raw excerpt, the evoked butterfly, the estimate on the cortex, the MRI slices - and shows them.";
    if (kInspectBrowser) {
        preview.description = "Compute previews in the background, or reuse previews cached in this page's memory.";
    }
    preview.kind = CommandKind::Command;
    preview.params = analyze_object_schema(JSONObject{
        {"items", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"description", "The files; empty or left out for every file listed that has a preview."}}}});
    preview.result = analyze_result_schema("{\"previews\": [{\"item\", \"file\", \"cached\", \"seconds\", \"error\"}], \"drawn\", \"cached\", \"failed\", \"seconds\", \"cache\"}");
    preview.effects = EffectObserve;
    preview.examples = {JSONObject{}, JSONObject{{"items", JSONArray{"sub-01/meg/sub-01_task-rest_meg.fif"}}}};
    preview.enabled = [this]() {
        return m_library.library() != nullptr;
    };
    if (EngineExpected<void> added = m_application.add_compute_command(std::move(preview), [this](const JSONObject& params) -> std::expected<viz::ComputePlan, CommandError> {
            if (m_library.library() == nullptr) {
                return std::unexpected(CommandError{"no_library", "no library is open", "open a folder or BIDS dataset with inspect.library.open"});
            }
            // Copies of the files and the cache: the computation reads nothing the application's thread changes
            auto items = std::make_shared<std::vector<InspectLibraryItem>>();
            const JSONArray& asked = params["items"].to_array();
            if (asked.size() == 0) {
                for (const InspectLibraryItem* item : m_library.listed()) {
                    if (inspect_has_preview(item->kind)) {
                        items->push_back(*item);
                    }
                }
            }
            for (const JSONValue& id : asked) {
                const InspectLibraryItem* item = m_library.library()->find(id.to_string());
                if (item == nullptr) {
                    return std::unexpected(unknown_item(id.to_string()));
                }
                items->push_back(*item);
            }
            auto outcomes = std::make_shared<std::vector<InspectPreviewOutcome>>();
            auto seconds = std::make_shared<double>(0.0);
            viz::ComputePlan plan;
            // The service of the previews lives as long as the session, which outlives the commands
            plan.compute = [items, outcomes, seconds, cache = m_library.cache(), previews = &m_library.previews()]() -> std::expected<void, CommandError> {
                const auto started = std::chrono::steady_clock::now();
                // Those the background has not started are drawn here at once; one it draws now is taken from the
                // cache when it is done, not drawn twice
                std::vector<std::string> ids;
                for (const InspectLibraryItem& item : *items) {
                    ids.push_back(item.id);
                }
                static_cast<void>(previews->take_back(ids));
                static_cast<void>(previews->wait_for(ids, std::chrono::minutes(2)));
                for (const InspectLibraryItem& item : *items) {
                    outcomes->push_back(InspectPreviews::make(item, cache));
                }
                *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                return {};
            };
            plan.commit = [this, items, outcomes, seconds]() -> CommandOutcome {
                JSONArray previews;
                std::int64_t drawn = 0;
                std::int64_t cached = 0;
                std::int64_t failed = 0;
                for (std::size_t i = 0; i < items->size(); ++i) {
                    const InspectPreviewOutcome& outcome = (*outcomes)[i];
                    const std::string& id = (*items)[i].id;
                    if (outcome.ok()) {
                        (outcome.cached ? cached : drawn) += 1;
                        previews.append(JSONObject{{"item", id}, {"file", utf8_from_path(outcome.file)}, {"cached", outcome.cached}, {"seconds", outcome.seconds}});
                    } else {
                        ++failed;
                        previews.append(JSONObject{{"item", id}, {"error", outcome.error}});
                    }
                    m_library.take_preview(id, outcome);
                }
                return JSONValue(JSONObject{{"previews", previews},
                                            {"drawn", drawn},
                                            {"cached", cached},
                                            {"failed", failed},
                                            {"seconds", *seconds},
                                            {"cache", utf8_from_path(m_library.cache().folder())}});
            };
            return plan;
        });
        !added) {
        m_errors.push_back(std::format("inspect.library.preview: {}", added.error().message));
    }
}
