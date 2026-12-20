//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_model.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CommandModel: the commands of an application window generated from a command registry (D40, D50):
 *           palette entries, menus with the window's own commands, shortcuts and the controls of generated panels.
 */

#ifndef VIZ_COMMAND_MODEL_H
#define VIZ_COMMAND_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/viz/forms/control_description.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/command_palette.h>
#include <mne/viz/workbench/icons.h>
#include <mne/viz/workbench/popup_menu.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief One entry of a command registry as a user interface sees it (CommandEntry::to_json()).
 *
 * @snippet ex_viz_application/main.cpp frame_usage
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT RegistryCommand
{
    std::string id;                   /**< E.g. "app.save", "scan.start", "pipeline/filter/h_freq". */
    std::string label;                /**< Short name. */
    std::string group;                /**< Group in the palette and in panels. */
    std::string menu_path;            /**< E.g. "File/Save"; empty for no menu entry. */
    std::string shortcut;             /**< Default shortcut, e.g. "Ctrl+S". */
    std::string description;          /**< What it does. */
    std::string kind;                 /**< "parameter", "command", "status", "instant", "dialog", ... */
    std::vector<std::string> effects; /**< E.g. {"configure"}. */
    JSONObject params;                /**< JSON Schema of its parameters. */
    JSONObject ui_hints;              /**< Hints for generated panels. */
    std::string when;                 /**< States it applies in. */
    bool enabled = true;              /**< Whether it applies now. */
    std::string source;               /**< "application", "device", "pipeline", ... */

    /** @return Whether it only reads (its only effect is "observe"). @since 3.0.0 */
    [[nodiscard]] bool observe_only() const;

    /** @return Whether it has parameters without defaults that must be given. @since 3.0.0 */
    [[nodiscard]] bool needs_arguments() const;

    /** @return The schema of a parameter entry's "value"; empty for other entries. @since 3.0.0 */
    [[nodiscard]] JSONObject value_schema() const;
};

//=============================================================================================================
/**
 * @brief A command of the window itself (views, layouts, theme), with its menu path and check mark.
 *
 * @since 3.0.0
 */
struct WindowCommand
{
    PaletteEntry entry;     /**< Id, label, group, shortcut, description and icon. */
    std::string menu_path;  /**< E.g. "View/Theme/Dark"; empty for no menu entry. */
    bool checkable = false; /**< Whether its menu entry shows a check mark. */
    bool checked = false;   /**< Its check mark. */
};

//=============================================================================================================
/**
 * @brief The commands of an application window: the entries of a command registry plus the window's own commands,
 * turned into palette entries, menus and generated controls. A registry change (a file opened, a device connected)
 * updates every generated part without code per command.
 *
 * @snippet ex_viz_application/main.cpp frame_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT CommandModel
{
public:
    /** Whether a registry entry belongs in the palette. @since 3.0.0 */
    using PaletteFilter = std::function<bool(const RegistryCommand& command)>;

    /** The icon of a registry entry in the palette and in drawn menus. @since 3.0.0 */
    using IconResolver = std::function<Icon(const RegistryCommand& command)>;

    CommandModel();
    virtual ~CommandModel();

    CommandModel(const CommandModel&) = default;
    CommandModel& operator=(const CommandModel&) = default;
    CommandModel(CommandModel&&) = default;
    CommandModel& operator=(CommandModel&&) = default;

    //=========================================================================================================
    /**
     * Reads a registry.
     *
     * @param[in] registry   CommandRegistry::to_json() or the result of control.registry: {"version", "commands": [...]}.
     *
     * @since 3.0.0
     */
    void set_registry(const JSONObject& registry);

    //=========================================================================================================
    /**
     * @param[in] commands   The window's own commands; they come first in the palette and replace registry entries
     *                       with the same id in the menus.
     *
     * @since 3.0.0
     */
    void set_window_commands(std::vector<WindowCommand> commands);

    //=========================================================================================================
    /**
     * @param[in] order     The top-level menus in their order; "*" marks the place of every other menu (in the order
     *                      the entries name them). By default File, Edit, View, *, Window, Help, as on every desktop.
     *
     * @since 3.0.0
     */
    void set_menu_order(std::vector<std::string> order);

    //=========================================================================================================
    /**
     * Orders the entries of a menu: by default they come in the order of their ids.
     *
     * @param[in] menu      The menu's path, e.g. "File" or "View/Tiles".
     * @param[in] entries   Command ids and labels of submenus in their order; "-" is a separator, "*" the place of
     *                      every entry not listed (in the order of their ids, at the end without a "*"). A separator
     *                      is never doubled, first or last.
     *
     * @since 3.0.0
     */
    void set_menu_layout(const std::string& menu, std::vector<std::string> entries);

    /** @param[in] menu A menu's path. @return Its layout (set_menu_layout()); empty for none. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> menu_layout(const std::string& menu) const;

    //=========================================================================================================
    /**
     * Gives the shortcut of a command whose id starts with one of @p prefixes to another command with the same
     * shortcut: a shortcut of the application wins over one of the shared frame, e.g. Ctrl+O opens the application's
     * file rather than the session. By default "app.", "edit.", "view." and "ui." yield.
     *
     * @param[in] prefixes  The id prefixes of the commands that yield.
     *
     * @since 3.0.0
     */
    void set_yielding_shortcuts(std::vector<std::string> prefixes);

    //=========================================================================================================
    /**
     * @param[in] filter    Whether a registry entry belongs in the palette; by default every entry that is neither a
     *                      parameter nor a status.
     *
     * @since 3.0.0
     */
    void set_palette_filter(PaletteFilter filter);

    //=========================================================================================================
    /**
     * @param[in] icons     The icon of a registry entry; by default Icon::Command.
     *
     * @since 3.0.0
     */
    void set_icon_resolver(IconResolver icons);

    //=========================================================================================================
    /** @return The version of the registry last read; 0 before. @since 3.0.0 */
    [[nodiscard]] std::uint64_t version() const
    {
        return m_version;
    }

    //=========================================================================================================
    /** @return The registry's entries in ascending order of their ids. @since 3.0.0 */
    [[nodiscard]] const std::vector<RegistryCommand>& registry_commands() const
    {
        return m_commands;
    }

    //=========================================================================================================
    /** @return The window's own commands. @since 3.0.0 */
    [[nodiscard]] const std::vector<WindowCommand>& window_commands() const
    {
        return m_windowCommands;
    }

    //=========================================================================================================
    /**
     * @param[in] id    An id of the registry.
     *
     * @return The entry, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const RegistryCommand* find(std::string_view id) const;

    //=========================================================================================================
    /**
     * @param[in] id    An id of a window command.
     *
     * @return The command, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const WindowCommand* find_window_command(std::string_view id) const;

    //=========================================================================================================
    /**
     * @return The palette: the window's commands, then the registry's entries the palette filter admits (entries with
     *         arguments end in an ellipsis); disabled entries stay listed but cannot run.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<PaletteEntry> palette_entries() const;

    //=========================================================================================================
    /**
     * @return The menus by the entries' menu paths in the menu order: the window's commands with their check marks,
     *         then the registry's entries.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<MenuItemDescription> menus() const;

    //=========================================================================================================
    /** @return The shortcuts of the window's own commands, which registry entries of the same key give up. @since 3.0.0 */
    [[nodiscard]] std::set<std::string, std::less<>> window_shortcuts() const;

    //=========================================================================================================
    /**
     * The control of a generated panel for an entry: its kind from the value's schema (boolean, integer or number
     * with minimum, maximum, x-step and x-unit, enum, string, a list of numbers as text), a command as a button, a
     * status as a value.
     *
     * @param[in] command   An entry.
     * @param[in] value     Its current value; null if unknown.
     *
     * @return The control; its id is the entry's id.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static ControlDescription control_of(const RegistryCommand& command, const JSONValue& value);

    //=========================================================================================================
    /**
     * @param[in] unit  An SI unit of a schema's x-unit, e.g. "T/m".
     *
     * @return The factor and the unit a window shows values in, e.g. 1e13 and "fT/cm"; 1 and @p unit for others.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::pair<double, std::string> display_unit(std::string_view unit);

    //=========================================================================================================
    /**
     * @param[in] command   A parameter entry.
     * @param[in] value     A value of its control (in the display unit; lists as text).
     *
     * @return The value as the entry's schema wants it (integers as integers, numbers as numbers).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static JSONValue json_of(const RegistryCommand& command, const SettingValue& value);

    //=========================================================================================================
    /**
     * @param[in] result    The result of reading an entry: {"value": v} or v.
     *
     * @return The value.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static JSONValue value_of_result(const JSONValue& result);

    //=========================================================================================================
    /**
     * The controls of a form that asks for a command's arguments: one per property of its parameter schema, each
     * generated as control_of() generates a parameter's (a value without a schema type as text), ids the names.
     *
     * @param[in] command   A command with parameters.
     *
     * @return The controls, in the order of the schema's properties.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<ControlDescription> argument_controls(const RegistryCommand& command);

    //=========================================================================================================
    /**
     * @param[in] command   A command with parameters.
     * @param[in] values    The values of a form made from argument_controls(), by name; other names are ignored.
     *
     * @return The parameters of the command; empty texts are left out.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static JSONObject arguments_of(const RegistryCommand& command, const std::map<std::string, SettingValue>& values);

private:
    std::vector<RegistryCommand> m_commands;
    std::vector<WindowCommand> m_windowCommands;
    void resolve_shortcuts();

    std::vector<std::string> m_menuOrder;
    std::map<std::string, std::vector<std::string>> m_menuLayouts;
    std::vector<std::string> m_yielding;
    PaletteFilter m_paletteFilter;
    IconResolver m_icons;
    std::uint64_t m_version = 0;
};

} // namespace mne::viz

#endif // VIZ_COMMAND_MODEL_H
