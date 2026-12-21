//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_catalog.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherCatalog: the components as the window shows them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_catalog.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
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

/** The order of the kinds: what people open first, the runtime last. */
int kind_rank(std::string_view kind)
{
    static constexpr std::array<std::string_view, 7> kOrder{"application", "tool", "sdk", "data", "model", "python-env", "runtime"};
    const auto found = std::ranges::find(kOrder, kind);
    return static_cast<int>(found - kOrder.begin());
}

bool before(const LauncherCard* a, const LauncherCard* b)
{
    if (kind_rank(a->kind) != kind_rank(b->kind)) {
        return kind_rank(a->kind) < kind_rank(b->kind);
    }
    return to_lower(a->name) < to_lower(b->name);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::catalog_layout_name(CatalogLayout layout) noexcept
{
    return layout == CatalogLayout::List ? "list" : "grid";
}

//=============================================================================================================

std::string_view mne::catalog_state_name(CatalogState state) noexcept
{
    switch (state) {
        case CatalogState::Current:
            return "current";
        case CatalogState::Stale:
            return "stale";
        case CatalogState::Unavailable:
            return "unavailable";
        case CatalogState::Unchecked:
            break;
    }
    return "unchecked";
}

//=============================================================================================================

std::optional<CatalogLayout> mne::parse_catalog_layout(std::string_view name) noexcept
{
    if (name == "grid") {
        return CatalogLayout::Grid;
    }
    if (name == "list") {
        return CatalogLayout::List;
    }
    return std::nullopt;
}

//=============================================================================================================

std::string mne::launcher_size_text(std::int64_t bytes)
{
    constexpr double kKilo = 1000.0;
    const auto value = static_cast<double>(std::max<std::int64_t>(bytes, 0));
    if (value >= kKilo * kKilo * kKilo) {
        return std::format("{:.1f} GB", value / (kKilo * kKilo * kKilo));
    }
    if (value >= kKilo * kKilo) {
        return std::format("{:.1f} MB", value / (kKilo * kKilo));
    }
    if (value >= kKilo) {
        return std::format("{:.0f} KB", value / kKilo);
    }
    return std::format("{} B", bytes);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool LauncherCard::is_installed() const noexcept
{
    return !installed.empty();
}

//=============================================================================================================

bool LauncherCard::opens() const noexcept
{
    return kind == "application";
}

//=============================================================================================================

bool LauncherCard::busy() const noexcept
{
    return !job.empty();
}

//=============================================================================================================

std::string LauncherCard::primary() const
{
    if (is_installed()) {
        if (update) {
            return "update";
        }
        return opens() ? "open" : "installed";
    }
    return for_this_computer && !available.empty() ? "install" : "unavailable";
}

//=============================================================================================================

JSONObject LauncherCard::to_json() const
{
    return JSONObject{{"id", id},
                      {"name", name},
                      {"kind", kind},
                      {"installed", installed},
                      {"available", available},
                      {"previous", previous},
                      {"origin", origin},
                      {"scope", scope},
                      {"size", size},
                      {"update", update},
                      {"downloaded", downloaded},
                      {"running", JSONArray::from_string_list(running)},
                      {"primary", primary()},
                      {"job", job},
                      {"stage", stage},
                      {"fraction", fraction}};
}

//=============================================================================================================

void LauncherCatalog::set_status(const JSONObject& status)
{
    std::vector<LauncherCard> fresh;
    m_self.reset();
    for (const JSONValue& row : status["components"].to_array()) {
        LauncherCard card;
        card.id = row["id"].to_std_string();
        card.name = row["name"].to_string().empty() ? card.id : row["name"].to_std_string();
        card.description = row["description"].to_std_string();
        card.kind = row["kind"].to_std_string();
        card.available = row["available"].is_string() ? row["available"].to_std_string() : std::string();
        card.size = row["download_size"].to_integer(0);
        card.for_this_computer = row["for_this_computer"].to_bool(false);
        card.release_notes_url = row["release_notes_url"].to_std_string();
        card.manual_url = row["manual_url"].to_std_string();
        card.source_url = row["source_url"].to_std_string();
        card.update = row["update_available"].to_bool(false);
        card.downloaded = row["update_downloaded"].to_bool(false);
        card.running = row["running"].to_array().to_string_list();
        if (const JSONValue& installed = row["installed"]; installed.is_object()) {
            card.installed = installed["current"].to_string().empty() ? std::string("unknown") : installed["current"].to_std_string();
            card.previous = installed["previous"].to_std_string();
            card.origin = installed["origin"].to_std_string();
            card.scope = installed["scope"].to_std_string();
            if (card.name == card.id && !installed["name"].to_string().empty()) {
                card.name = installed["name"].to_std_string();
            }
        }
        // The progress of a job goes on
        if (const LauncherCard* before = find(card.id); before != nullptr) {
            card.job = before->job;
            card.stage = before->stage;
            card.fraction = before->fraction;
            card.message = before->message;
        }
        // MNE Launcher itself (Launcher::kSelfId) is kept apart
        if (card.id == "launcher") {
            m_self = std::move(card);
        } else {
            fresh.push_back(std::move(card));
        }
    }
    m_cards = std::move(fresh);
    const std::string channel(status["channel"].to_string("stable"));
    if (channel != m_channel) {
        m_state = CatalogState::Unchecked;
        m_manifestError.clear();
        m_manifestHint.clear();
        m_unpublished = false;
    }
    m_channel = channel;
    m_channelManaged = status["channel_managed"].to_bool(false);
    m_scope = status["default_scope"].to_string("user");
    const bool shown = status["manifest"].is_object();
    m_published = shown ? status["manifest"]["published"].to_std_string() : std::string();
    if (status["online"].to_bool(false)) {
        const JSONValue& failure = status["manifest_error"];
        m_manifestError = failure.is_object() ? failure["message"].to_std_string() : std::string();
        m_manifestHint = failure.is_object() ? failure["hint"].to_std_string() : std::string();
        m_unpublished = failure.is_object() && failure["details"]["reason"].to_string() == "not_published";
        m_state = !failure.is_object() ? CatalogState::Current : (shown ? CatalogState::Stale : CatalogState::Unavailable);
    } else if (m_state == CatalogState::Unavailable && shown) {
        m_state = CatalogState::Stale;
    }
    m_lockedOut = status["locked_out"].to_std_string();
    m_version = status["launcher_version"].to_std_string();
    for (const JSONValue& layout : status["layouts"].to_array()) {
        if (layout["scope"].to_string() == "user") {
            m_folder = layout["components"].to_std_string();
        }
    }
    if (!m_selected.empty() && find(m_selected) == nullptr) {
        m_selected.clear();
    }
}

//=============================================================================================================

const std::vector<LauncherCard>& LauncherCatalog::cards() const noexcept
{
    return m_cards;
}

//=============================================================================================================

bool LauncherCatalog::matches(const LauncherCard& card) const
{
    if (m_show == "applications" && card.kind != "application") {
        return false;
    }
    if (m_show == "tools" && card.kind != "tool" && card.kind != "sdk" && card.kind != "runtime") {
        return false;
    }
    if (m_show == "data" && card.kind != "data" && card.kind != "model" && card.kind != "python-env") {
        return false;
    }
    const std::string haystack = to_lower(card.name + " " + card.id + " " + card.kind + " " + card.description);
    for (const std::string_view word : split_whitespace(m_query)) {
        if (haystack.find(to_lower(word)) == std::string::npos) {
            return false;
        }
    }
    return true;
}

//=============================================================================================================

std::vector<const LauncherCard*> LauncherCatalog::installed() const
{
    std::vector<const LauncherCard*> out;
    for (const LauncherCard& card : m_cards) {
        if (card.is_installed() && matches(card)) {
            out.push_back(&card);
        }
    }
    std::ranges::sort(out, before);
    return out;
}

//=============================================================================================================

std::vector<const LauncherCard*> LauncherCatalog::available() const
{
    std::vector<const LauncherCard*> out;
    for (const LauncherCard& card : m_cards) {
        if (!card.is_installed() && matches(card)) {
            out.push_back(&card);
        }
    }
    std::ranges::sort(out, before);
    return out;
}

//=============================================================================================================

const LauncherCard* LauncherCatalog::find(std::string_view id) const
{
    const auto found = std::ranges::find(m_cards, id, &LauncherCard::id);
    return found == m_cards.end() ? nullptr : &*found;
}

//=============================================================================================================

LauncherCard* LauncherCatalog::find_mutable(std::string_view id)
{
    const auto found = std::ranges::find(m_cards, id, &LauncherCard::id);
    return found == m_cards.end() ? nullptr : &*found;
}

//=============================================================================================================

std::vector<std::string> LauncherCatalog::updates() const
{
    std::vector<std::string> out;
    for (const LauncherCard& card : m_cards) {
        if (card.is_installed() && card.update) {
            out.push_back(card.id);
        }
    }
    return out;
}

//=============================================================================================================

const LauncherCard* LauncherCatalog::self() const noexcept
{
    return m_self ? &*m_self : nullptr;
}

//=============================================================================================================

std::string LauncherCatalog::self_update() const
{
    return m_self && m_self->is_installed() && m_self->update ? m_self->available : std::string();
}

//=============================================================================================================

const std::string& LauncherCatalog::channel() const noexcept
{
    return m_channel;
}

//=============================================================================================================

bool LauncherCatalog::channel_managed() const noexcept
{
    return m_channelManaged;
}

//=============================================================================================================

const std::string& LauncherCatalog::default_scope() const noexcept
{
    return m_scope;
}

//=============================================================================================================

const std::string& LauncherCatalog::published() const noexcept
{
    return m_published;
}

//=============================================================================================================

const std::string& LauncherCatalog::manifest_error() const noexcept
{
    return m_manifestError;
}

//=============================================================================================================

const std::string& LauncherCatalog::manifest_hint() const noexcept
{
    return m_manifestHint;
}

//=============================================================================================================

bool LauncherCatalog::manifest_unpublished() const noexcept
{
    return m_unpublished;
}

//=============================================================================================================

CatalogState LauncherCatalog::state() const noexcept
{
    return m_state;
}

//=============================================================================================================

const std::string& LauncherCatalog::locked_out() const noexcept
{
    return m_lockedOut;
}

//=============================================================================================================

const std::string& LauncherCatalog::launcher_version() const noexcept
{
    return m_version;
}

//=============================================================================================================

const std::string& LauncherCatalog::components_folder() const noexcept
{
    return m_folder;
}

//=============================================================================================================

void LauncherCatalog::set_query(std::string query)
{
    m_query = std::move(query);
}

//=============================================================================================================

const std::string& LauncherCatalog::query() const noexcept
{
    return m_query;
}

//=============================================================================================================

void LauncherCatalog::set_show(std::string show)
{
    m_show = show == "applications" || show == "tools" || show == "data" ? std::move(show) : std::string("all");
}

//=============================================================================================================

const std::string& LauncherCatalog::show() const noexcept
{
    return m_show;
}

//=============================================================================================================

void LauncherCatalog::set_layout(CatalogLayout layout) noexcept
{
    m_layout = layout;
}

//=============================================================================================================

CatalogLayout LauncherCatalog::layout() const noexcept
{
    return m_layout;
}

//=============================================================================================================

void LauncherCatalog::set_selected(std::string id)
{
    m_selected = find(id) != nullptr ? std::move(id) : std::string();
}

//=============================================================================================================

const std::string& LauncherCatalog::selected() const noexcept
{
    return m_selected;
}

//=============================================================================================================

void LauncherCatalog::begin(const std::vector<std::string>& ids, const std::string& job)
{
    for (const std::string& id : ids) {
        if (LauncherCard* card = find_mutable(id)) {
            card->job = job;
            card->stage = "queued";
            card->fraction = -1.0;
            card->message.clear();
        }
    }
}

//=============================================================================================================

void LauncherCatalog::progress(std::string_view id, std::string stage, double fraction, std::string message)
{
    // A dependency that was switched is done once the next component reports
    for (LauncherCard& other : m_cards) {
        if (other.id != id && other.job == "dependency" && other.stage == "switch") {
            other.job.clear();
            other.stage.clear();
            other.fraction = -1.0;
            other.message.clear();
        }
    }
    if (LauncherCard* card = find_mutable(id)) {
        if (card->job.empty()) {
            // A dependency installed along with what was asked for
            card->job = "dependency";
        }
        card->stage = std::move(stage);
        card->fraction = fraction < 0.0 ? -1.0 : std::min(fraction, 1.0);
        card->message = std::move(message);
    }
}

//=============================================================================================================

void LauncherCatalog::end(std::string_view job)
{
    for (LauncherCard& card : m_cards) {
        if (card.job == job || card.job == "dependency") {
            card.job.clear();
            card.stage.clear();
            card.fraction = -1.0;
            card.message.clear();
        }
    }
}

//=============================================================================================================

bool LauncherCatalog::busy() const
{
    return std::ranges::any_of(m_cards, &LauncherCard::busy);
}

//=============================================================================================================

JSONObject LauncherCatalog::to_json() const
{
    JSONArray installedIds;
    for (const LauncherCard* card : installed()) {
        installedIds.append(card->id);
    }
    JSONArray availableIds;
    for (const LauncherCard* card : available()) {
        availableIds.append(card->id);
    }
    JSONArray busyIds;
    for (const LauncherCard& card : m_cards) {
        if (card.busy()) {
            busyIds.append(card.id);
        }
    }
    return JSONObject{{"channel", m_channel},
                      {"catalog", std::string(catalog_state_name(m_state))},
                      {"layout", std::string(catalog_layout_name(m_layout))},
                      {"show", m_show},
                      {"query", m_query},
                      {"selected", m_selected},
                      {"installed", installedIds},
                      {"available", availableIds},
                      {"updates", JSONArray::from_string_list(updates())},
                      {"busy", busyIds},
                      {"self", m_self ? JSONValue(m_self->to_json()) : JSONValue(nullptr)}};
}
