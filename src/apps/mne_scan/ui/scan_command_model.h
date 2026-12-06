//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_command_model.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanCommandModel: the commands of the MNE Scan window generated from the service's command registry
 *           (D40): palette entries, menus, shortcuts and the controls of generated panels.
 */

#ifndef MNE_SCAN_COMMAND_MODEL_H
#define MNE_SCAN_COMMAND_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One entry of the service's registry as the window sees it (CommandEntry::to_json()).
 *
 * @since 3.0.0
 */
struct ScanCommand
{
    std::string id;                   /**< E.g. "scan.start", "pipeline/filter/h_freq". */
    std::string label;                /**< Short name. */
    std::string group;                /**< Group in the palette and in panels. */
    std::string menu_path;            /**< E.g. "Acquisition/Start"; empty for no menu entry. */
    std::string shortcut;             /**< Default shortcut, e.g. "Ctrl+R". */
    std::string description;          /**< What it does. */
    std::string kind;                 /**< "parameter", "command", "status", "instant", "dialog", ... */
    std::vector<std::string> effects; /**< E.g. {"configure"}. */
    JSONObject params;                /**< JSON Schema of its parameters. */
    JSONObject ui_hints;              /**< Hints for generated panels. */
    std::string when;                 /**< States it applies in. */
    bool enabled = true;              /**< Whether it applies now. */
    std::string source;               /**< "application", "device", "pipeline", ... */

    /** @return Whether it only reads (its only effect is "observe"). */
    [[nodiscard]] bool observe_only() const;

    /** @return Whether it has parameters without defaults that must be given. */
    [[nodiscard]] bool needs_arguments() const;

    /** @return The schema of a parameter entry's "value"; empty for other entries. */
    [[nodiscard]] JSONObject value_schema() const;
};

//=============================================================================================================
/**
 * @brief A command of the window itself (views, layouts, theme), with its menu path.
 *
 * @since 3.0.0
 */
struct ScanWindowCommand
{
    viz::PaletteEntry entry; /**< Id, label, group, shortcut, description and icon. */
    std::string menu_path;   /**< E.g. "View/Theme/Recording Dark"; empty for no menu entry. */
    bool checkable = false;  /**< Whether its menu entry shows a check mark. */
    bool checked = false;    /**< Its check mark. */
};

//=============================================================================================================
/**
 * @brief The commands of the MNE Scan window: the service's registry plus the window's own commands, turned into
 * palette entries, menus and generated controls. Registry changes (a device opened, a setup loaded) update every
 * generated part without code per device or node.
 *
 * @since 3.0.0
 */
class ScanCommandModel
{
public:
    //=========================================================================================================
    /**
     * Reads the service's registry.
     *
     * @param[in] registry   The result of control.registry: {"version", "commands": [...]}.
     *
     * @since 3.0.0
     */
    void set_service_registry(const JSONObject& registry);

    //=========================================================================================================
    /**
     * @param[in] commands   The window's own commands.
     *
     * @since 3.0.0
     */
    void set_window_commands(std::vector<ScanWindowCommand> commands);

    //=========================================================================================================
    /**
     * @return The version of the service's registry last read; 0 before.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::uint64_t version() const
    {
        return m_version;
    }

    //=========================================================================================================
    /**
     * @return The service's entries in ascending order of their ids.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::vector<ScanCommand>& service_commands() const
    {
        return m_commands;
    }

    //=========================================================================================================
    /**
     * @return The window's own commands.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::vector<ScanWindowCommand>& window_commands() const
    {
        return m_windowCommands;
    }

    //=========================================================================================================
    /**
     * @param[in] id    An id of the service's registry.
     *
     * @return The entry, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const ScanCommand* find(std::string_view id) const;

    //=========================================================================================================
    /**
     * @param[in] id    An id of a window command.
     *
     * @return The command, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const ScanWindowCommand* find_window_command(std::string_view id) const;

    //=========================================================================================================
    /**
     * @return The palette: the window's commands and the service's commands (not the live parameter and status
     *         entries, which the panels show); disabled entries stay listed but cannot run.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<viz::PaletteEntry> palette_entries() const;

    //=========================================================================================================
    /**
     * @return The menus by the entries' menu paths, in the order File, Acquisition, Recording, Devices, Pipeline, View,
     *         Window, Help (others after Pipeline).
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<viz::MenuItemDescription> menus() const;

    //=========================================================================================================
    /**
     * @param[in] prefix    "devices/<device>/" or "pipeline/<node>/".
     *
     * @return The ids of the live entries below @p prefix, parameters, commands and status values, in registry order;
     *         published results ("/results/") are left out.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::string> live_entries(std::string_view prefix) const;

    //=========================================================================================================
    /**
     * @return The nodes of the loaded setup with live parameters, from "pipeline/<node>/<parameter>".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::string> parameter_nodes() const;

    //=========================================================================================================
    /**
     * @return The opened devices with controls, from "devices/<device>/<control>".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::string> device_names() const;

    //=========================================================================================================
    /**
     * The control of a generated panel for a live entry: its kind from the value's schema (boolean, integer or
     * number with minimum, maximum, x-step and x-unit, enum, string), a command as a button, a status as a value.
     *
     * @param[in] command   A live entry.
     * @param[in] value     Its current value; null if unknown.
     *
     * @return The control; its id is the entry's id.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static viz::ControlDescription control_of(const ScanCommand& command, const JSONValue& value);

    //=========================================================================================================
    /**
     * @param[in] unit  An SI unit of a schema's x-unit, e.g. "T/m".
     *
     * @return The factor and the unit the window shows values in, e.g. 1e13 and "fT/cm"; 1 and @p unit for others.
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
    [[nodiscard]] static JSONValue json_of(const ScanCommand& command, const viz::SettingValue& value);

    //=========================================================================================================
    /**
     * @param[in] result    The result of reading a live entry: {"value": v} or v.
     *
     * @return The value.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static JSONValue value_of_result(const JSONValue& result);

    //=========================================================================================================
    /**
     * @param[in] id    A live entry id, e.g. "pipeline/filter/h_freq".
     *
     * @return Its owner, e.g. "filter"; empty for other ids.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::string owner_of(std::string_view id);

private:
    std::vector<ScanCommand> m_commands;
    std::vector<ScanWindowCommand> m_windowCommands;
    std::uint64_t m_version = 0;
};

} // namespace mne

#endif // MNE_SCAN_COMMAND_MODEL_H
