//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tool_registry.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ToolRegistry: the tools of a window's tool palette (Navigate, Zoom, Measure, ...), the active one and the
 *           options of each, and ToolTarget, through which a view does what the active tool does.
 */

#ifndef VIZ_TOOL_REGISTRY_H
#define VIZ_TOOL_REGISTRY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "icons.h"
#include <mne/base/json.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/views/input_event.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A tool of the tool palette: what it is called, its icon and key, the cursor over a view it works on, and the
 * slot of the palette it shares with related tools.
 *
 * @since 3.0.0
 */
struct ToolDescription
{
    std::string id;                            /**< Unique id, e.g. "measure"; the command "tool.<id>" chooses it. */
    std::string label;                         /**< Name, e.g. "Measure". */
    Icon icon = Icon::Command;                 /**< Icon of its palette button. */
    char32_t key = 0;                          /**< The key that chooses it, without modifiers, e.g. U'M'; 0 for none. */
    CursorShape cursor = CursorShape::Default; /**< The cursor over a view it works on. */
    std::string slot;                          /**< Tools of the same slot share a palette button with a flyout of them; empty for a slot of its own. */
    std::string help;                          /**< What it does, in one sentence, e.g. "Two cursors: time and amplitude differences". */
};

//=============================================================================================================
/**
 * @brief A live value the active tool reads from the view, shown in the context bar, e.g. "Δt" "120.0 ms".
 *
 * @since 3.0.0
 */
struct ToolReadout
{
    std::string label;   /**< What it is, e.g. "Δt". */
    std::string value;   /**< The value with its unit, e.g. "120.0 ms". */
    std::string tooltip; /**< How it is computed, e.g. "Time between the cursors"; empty for none. */

    friend bool operator==(const ToolReadout&, const ToolReadout&) = default;
};

//=============================================================================================================
/**
 * @brief A view the tools work on: it says which tools apply, takes the active one and its options, reads values for
 * the context bar and carries out what an agent asks a tool to do.
 *
 * A view implements it for its kind (traces, a brain, MRI slices) and the tile hands it to the workspace
 * (WorkbenchTile::tools); the window gives every view the active tool.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ToolTarget
{
public:
    virtual ~ToolTarget();

    //=========================================================================================================
    /**
     * @param[in] tool  A tool id.
     *
     * @return Empty if the tool works on this view, else why not and what makes it available, e.g. "Needs a recording:
     *         open a raw file".
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::string tool_unavailable(const std::string& tool) const = 0;

    //=========================================================================================================
    /**
     * Takes the active tool; the view interprets the pointer by it from now on.
     *
     * @param[in] tool      The tool id; one the view does not know works as its navigation.
     * @param[in] options   The tool's options; nullptr for none. It outlives the next call. The view reads them and
     *                      may enable or disable those that depend on what the person did in it, e.g. Back after a
     *                      zoom.
     *
     * @since 3.0.0
     */
    virtual void set_tool(const std::string& tool, SettingsForm* options) = 0;

    //=========================================================================================================
    /**
     * @return What the active tool reads from the view now, for the context bar; none by default.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<ToolReadout> tool_readout() const;

    //=========================================================================================================
    /**
     * @param[in] tool  The tool id.
     * @param[in] key   An option of the tool.
     *
     * @return Whether the option means something in this view; the context bar shows only those of the focused view,
     *         e.g. no snapping to peaks of traces in a brain. All by default.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual bool tool_option_applies(const std::string& tool, const std::string& key) const;

    //=========================================================================================================
    /**
     * A button of the tool's options pressed, or a step of a number of them, in this view, the focused one.
     *
     * @param[in] tool      The tool id.
     * @param[in] action    The key of the option; "<key>:dec" or "<key>:inc" for the − and + of a number, e.g.
     *                      "rows:inc" for one step more channels of the Zoom tool.
     *
     * @return Whether the view did it; else the options form takes the press as it is (its listeners, or a number
     *         stepped by its step).
     *
     * @since 3.0.0
     */
    virtual bool tool_action(const std::string& tool, const std::string& action);

    //=========================================================================================================
    /**
     * An option of the tool was set to a value (by the context bar, ui.tool.options or ui.controls.set) while this
     * view has the focus; a view whose state the option shows, e.g. the channels per page of the Zoom tool, takes it.
     *
     * @param[in] tool      The tool id.
     * @param[in] key       The option.
     * @param[in] options   The options, with the new value.
     *
     * @since 3.0.0
     */
    virtual void tool_option_changed(const std::string& tool, const std::string& key, SettingsForm& options);

    //=========================================================================================================
    /**
     * Writes what the options of the tool show of this view, the focused one, e.g. the time and channels it shows
     * for the Zoom tool; called whenever the view or the focus changes.
     *
     * @param[in] tool      The tool id.
     * @param[in] options   The options.
     *
     * @since 3.0.0
     */
    virtual void sync_tool_options(const std::string& tool, SettingsForm& options) const;

    //=========================================================================================================
    /**
     * Does what the person does with a tool, for agents and scripts (ui.tool.apply), e.g. two measure cursors at given
     * times.
     *
     * @param[in] tool      The tool id.
     * @param[in] params    What to do; each tool documents its parameters.
     *
     * @return What it did or read, else why not.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::expected<JSONValue, std::string> apply_tool(const std::string& tool, const JSONObject& params);
};

//=============================================================================================================
/**
 * @brief The tools of a window's palette in their order, the active one, the tool each slot shows and the options
 * of each tool as a SettingsForm, which the context bar shows.
 *
 * @snippet ex_viz_application/main.cpp tool_registry_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ToolRegistry
{
public:
    using Listener = std::function<void()>;

    ToolRegistry() = default;
    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;

    //=========================================================================================================
    /**
     * Replaces the tools; each gets an empty options form, the first becomes active.
     *
     * @param[in] tools     The tools in palette order; tools of a slot follow the first of it in the flyout.
     *
     * @since 3.0.0
     */
    void set_tools(std::vector<ToolDescription> tools);

    /** @return The tools in palette order. @since 3.0.0 */
    [[nodiscard]] const std::vector<ToolDescription>& tools() const
    {
        return m_tools;
    }

    /** @return Whether there are tools. @since 3.0.0 */
    [[nodiscard]] bool empty() const
    {
        return m_tools.empty();
    }

    /** @param[in] id A tool id. @return The tool, or nullptr. @since 3.0.0 */
    [[nodiscard]] const ToolDescription* find(const std::string& id) const;

    //=========================================================================================================
    /**
     * @param[in] id    A tool id.
     *
     * @return Its options, which the owner fills (fields, values) and the context bar shows; nullptr for an unknown
     *         tool.
     *
     * @since 3.0.0
     */
    [[nodiscard]] SettingsForm* options(const std::string& id);

    /** @copydoc options(const std::string&) */
    [[nodiscard]] const SettingsForm* options(const std::string& id) const;

    /** @return The active tool; empty without tools. @since 3.0.0 */
    [[nodiscard]] const std::string& active() const
    {
        return m_active;
    }

    //=========================================================================================================
    /**
     * Makes a tool active; its slot shows it from now on.
     *
     * @param[in] id    A tool id.
     *
     * @return Whether it is a tool.
     *
     * @since 3.0.0
     */
    bool activate(const std::string& id);

    //=========================================================================================================
    /**
     * @return The slots in palette order, each with its tools: a tool without a slot alone, the tools of a slot
     *         together where the first of them is.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::vector<const ToolDescription*>> tool_slots() const;

    //=========================================================================================================
    /**
     * @param[in] tool  A tool of the slot.
     *
     * @return The tool the slot shows: the one last active in it, else its first.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string shown_in_slot(const std::string& tool) const;

    //=========================================================================================================
    /**
     * @param[in] key   A key pressed without modifiers.
     *
     * @return The tool it chooses: the next of the slot whose tools share the key if one of them is active (as
     *         Shift+key cycles in other editors), else the one the slot shows; empty for none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string tool_for_key(char32_t key) const;

    /** Called with the tool, the option and its value (none for a button) when an option of a tool changes. */
    using OptionHandler = std::function<void(const std::string& tool, const std::string& key, const std::optional<SettingValue>& value)>;

    //=========================================================================================================
    /**
     * @param[in] handler   Called when an option of a tool changes or one of its buttons is pressed, e.g. by the
     *                      shell, which hands it to the focused view.
     *
     * @since 3.0.0
     */
    void set_option_handler(OptionHandler handler);

    //=========================================================================================================
    /**
     * @param[in] listener  Called when the active tool, the tools or an option change.
     *
     * @return A handle for unsubscribe().
     *
     * @since 3.0.0
     */
    int subscribe(Listener listener);

    /** @param[in] handle What subscribe() returned. @since 3.0.0 */
    void unsubscribe(int handle);

private:
    void notify() const;

    std::vector<ToolDescription> m_tools;
    std::map<std::string, std::unique_ptr<SettingsForm>> m_options;
    std::map<std::string, std::string> m_shown; // slot -> tool
    std::map<int, Listener> m_listeners;
    OptionHandler m_optionHandler;
    std::string m_active;
    int m_nextListener = 1;
};

} // namespace mne::viz

#endif // VIZ_TOOL_REGISTRY_H
