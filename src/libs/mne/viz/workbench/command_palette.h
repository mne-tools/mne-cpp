//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_palette.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PaletteEntry and CommandPalette: fuzzy search over the commands of an application, recent first,
 *           driven by the keyboard.
 */

#ifndef VIZ_COMMAND_PALETTE_H
#define VIZ_COMMAND_PALETTE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "icons.h"
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TextMetrics;

//=============================================================================================================
/**
 * @brief A command as the palette shows it. Applications fill entries from their command registry.
 *
 * @snippet ex_viz_workbench/mockups.cpp command_palette_usage
 *
 * @since 3.0.0
 */
struct PaletteEntry
{
    std::string id;                    /**< Command id reported when chosen, e.g. "record.start". */
    std::string label;                 /**< Shown name, e.g. "Start recording". */
    std::string group;                 /**< Group heading, e.g. "Recording". */
    std::string shortcut;              /**< Shortcut in portable form, e.g. "Ctrl+R"; empty for none. */
    std::string description;           /**< One line below the label; empty for none. */
    bool enabled = true;               /**< Whether it can run now. */
    std::optional<Icon> icon;          /**< Icon before the label. */
    std::vector<std::string> keywords; /**< Further words the search matches, e.g. synonyms. */
};

//=============================================================================================================
/**
 * Scores how well a query matches a text as a fuzzy subsequence: every character of the query must appear in
 * order, ignoring case; consecutive characters, word starts and a match at the start score higher.
 *
 * @param[in] query     What was typed.
 * @param[in] text      A label or keyword.
 *
 * @return The score, higher is better; -1 if @p query is no subsequence of @p text. An empty query scores 0.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT int fuzzy_match_score(std::string_view query, std::string_view text);

//=============================================================================================================
/**
 * @brief The command palette: an overlay with a search field over the entries of an application. Typing filters
 * them by fuzzy match (label, group and keywords); with no query the recently used entries come first. Up, Down,
 * Page Up, Page Down, Home and End move the selection, Return runs it, Escape closes.
 *
 * The palette is a model with drawing: WorkbenchShell shows it over the window; tests and agents drive it directly.
 *
 * @snippet ex_viz_workbench/mockups.cpp command_palette_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT CommandPalette
{
public:
    //=========================================================================================================
    /**
     * Sets the entries.
     *
     * @param[in] entries   The entries; ids are unique.
     *
     * @since 3.0.0
     */
    void set_entries(std::vector<PaletteEntry> entries);

    //=========================================================================================================
    /**
     * @return The entries.
     *
     * @since 3.0.0
     */
    const std::vector<PaletteEntry>& entries() const
    {
        return m_entries;
    }

    //=========================================================================================================
    /**
     * Records that an entry ran, so it comes first next time.
     *
     * @param[in] id    The entry.
     *
     * @since 3.0.0
     */
    void note_used(const std::string& id);

    //=========================================================================================================
    /**
     * @return Ids of recently used entries, most recent first.
     *
     * @since 3.0.0
     */
    const std::vector<std::string>& recent() const
    {
        return m_recent;
    }

    //=========================================================================================================
    /**
     * Opens the palette with an empty query.
     *
     * @since 3.0.0
     */
    void open();

    //=========================================================================================================
    /**
     * Closes the palette.
     *
     * @since 3.0.0
     */
    void close();

    //=========================================================================================================
    /**
     * @return Whether the palette is open.
     *
     * @since 3.0.0
     */
    bool is_open() const
    {
        return m_open;
    }

    //=========================================================================================================
    /**
     * Sets the query and filters again; the first result is selected.
     *
     * @param[in] query     The query.
     *
     * @since 3.0.0
     */
    void set_query(std::string query);

    //=========================================================================================================
    /**
     * @return The query.
     *
     * @since 3.0.0
     */
    const std::string& query() const
    {
        return m_query;
    }

    //=========================================================================================================
    /**
     * Shows what an input method composes after the query, until it is committed as characters.
     *
     * @param[in] text  The composition; empty when it ended.
     *
     * @since 3.0.0
     */
    void set_composition(std::string text);

    //=========================================================================================================
    /**
     * @return The composition of the input method.
     *
     * @since 3.0.0
     */
    const std::string& composition() const
    {
        return m_composition;
    }

    //=========================================================================================================
    /**
     * @return The search field of the open palette in window coordinates, where an input method shows its
     *         candidates.
     *
     * @since 3.0.0
     */
    Rect search_rect() const;

    //=========================================================================================================
    /**
     * @return Indices of the matching entries in their shown order.
     *
     * @since 3.0.0
     */
    const std::vector<int>& results() const
    {
        return m_results;
    }

    //=========================================================================================================
    /**
     * @return Position of the selection in results(), -1 for none.
     *
     * @since 3.0.0
     */
    int selected() const
    {
        return m_selected;
    }

    //=========================================================================================================
    /**
     * @return The selected entry, or nullptr.
     *
     * @since 3.0.0
     */
    const PaletteEntry* selected_entry() const;

    //=========================================================================================================
    /**
     * Moves the selection, skipping nothing and stopping at the ends.
     *
     * @param[in] step  Rows to move, negative upwards.
     *
     * @since 3.0.0
     */
    void move_selection(int step);

    //=========================================================================================================
    /**
     * A key while the palette is open: typing edits the query, the navigation keys move the selection.
     *
     * @param[in] event     The key.
     *
     * @return The id of the entry to run (Return on an enabled entry); empty otherwise. The palette closes when an
     *         entry runs or on Escape.
     *
     * @since 3.0.0
     */
    std::string handle_key(const KeyEvent& event);

    //=========================================================================================================
    /**
     * A pointer event in window coordinates, with the palette laid out by card_rect().
     *
     * @param[in] event     The event.
     *
     * @return The id of the entry to run when one was clicked; empty otherwise. A press outside the card closes it.
     *
     * @since 3.0.0
     */
    std::string handle_pointer(const PointerEvent& event);

    //=========================================================================================================
    /**
     * Places the palette's card in a window.
     *
     * @param[in] window    The window's rectangle.
     *
     * @return The card's rectangle.
     *
     * @since 3.0.0
     */
    Rect layout(const Rect& window);

    //=========================================================================================================
    /**
     * @return The card's rectangle from the last layout().
     *
     * @since 3.0.0
     */
    const Rect& card_rect() const
    {
        return m_card;
    }

    //=========================================================================================================
    /**
     * @return Changes whenever the drawn palette changes.
     *
     * @since 3.0.0
     */
    std::uint64_t revision() const
    {
        return m_revision;
    }

    //=========================================================================================================
    /**
     * Draws the card and its shadow into a display list of the size of @p layer.
     *
     * @param[in] layer     Rectangle of the display list in window coordinates; it holds card_rect() and its shadow.
     * @param[in] theme     Tokens.
     * @param[in] metrics   Text metrics.
     *
     * @return The display list.
     *
     * @since 3.0.0
     */
    DisplayList draw(const Rect& layer, const Theme& theme, const TextMetrics& metrics) const;

private:
    struct Row
    {
        int result = -1;
        std::string heading;
        Rect rect;
    };

    void filter();
    void reveal_selection();
    std::vector<Row> visible_rows() const;

    std::vector<PaletteEntry> m_entries;
    std::vector<std::string> m_recent;
    std::vector<int> m_results;
    std::vector<std::string> m_headings;
    std::string m_query;
    std::string m_composition;
    Rect m_card;
    int m_selected = -1;
    int m_hovered = -1;
    int m_first = 0;
    bool m_open = false;
    std::uint64_t m_revision = 0;
};

} // namespace mne::viz

#endif // VIZ_COMMAND_PALETTE_H
