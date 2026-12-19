//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     control_description.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ControlDescription: a typed control described as data (device controls, node parameters), from which
 *           a SettingsForm and so a panel is generated.
 */

#ifndef VIZ_CONTROL_DESCRIPTION_H
#define VIZ_CONTROL_DESCRIPTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "settings_form.h"
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A control described as data: what it edits, its range, unit and options, and whether it is enabled.
 *
 * Device controls and node parameters are listed as descriptions; add_controls() turns them into the fields of a
 * SettingsForm, which FormView shows as a panel: bool as a switch, numbers with a range as a slider with a numeric
 * field and the unit, a choice as a segmented control (up to four options) or a select box, text as a text field,
 * a command as a button and a status as a read-only value with a severity.
 *
 * @snippet ex_viz_workbench/mockups.cpp control_description_usage
 *
 * @since 3.0.0
 */
struct ControlDescription
{
    /** What a control edits. */
    enum class Kind
    {
        Bool,    /**< On or off. */
        Int,     /**< A whole number in [minimum, maximum]. */
        Double,  /**< A number in [minimum, maximum] with decimals. */
        Choice,  /**< One of the choices. */
        Text,    /**< Free text. */
        Command, /**< A button that runs something. */
        Status   /**< A read-only value with a severity. */
    };

    std::string id;                                           /**< Unique id; the key of the form field. */
    Kind kind = Kind::Bool;                                   /**< What it edits. */
    std::string label;                                        /**< Shown name. */
    std::string group;                                        /**< Group the control is shown in; empty for none. */
    std::string description;                                  /**< Longer explanation, shown as tooltip. */
    SettingValue value;                                       /**< Current value (for Status the shown text). */
    double minimum = 0.0;                                     /**< Lowest number. */
    double maximum = 100.0;                                   /**< Highest number. */
    double step = 1.0;                                        /**< Step of numbers. */
    int decimals = 2;                                         /**< Decimals of Double controls. */
    std::string unit;                                         /**< Unit of numbers, e.g. "Hz". */
    std::vector<SettingChoice> choices;                       /**< Options of Choice controls. */
    std::map<std::string, std::vector<Color>> swatches;       /**< Colours of the gradient swatch of a choice, by its value, e.g. of a colour map (since 3.0.0). */
    SettingField::Tone severity = SettingField::Tone::Normal; /**< Severity of Status controls. */
    bool enabled = true;                                      /**< Whether it takes input now. */
    std::string reason;                                       /**< While disabled: why, and what makes it available; shown under it (since 3.0.0). */
};

//=============================================================================================================
/**
 * @param[in] control   A control description.
 *
 * @return The form field that shows it, with the editor style of its kind.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT SettingField setting_field_of(const ControlDescription& control);

//=============================================================================================================
/**
 * Adds fields for controls to a form and sets their values and enabled states.
 *
 * @param[in, out] form     The form.
 * @param[in] controls      The controls; ids are unique within the form.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT void add_controls(SettingsForm& form, std::span<const ControlDescription> controls);

//=============================================================================================================
/**
 * Updates a control from outside, e.g. a value a device reports, its status or whether it is enabled.
 *
 * @param[in, out] form     The form the control was added to.
 * @param[in] control       The control's new description; its id names the field.
 *
 * @return Whether the field exists.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT bool update_control(SettingsForm& form, const ControlDescription& control);

} // namespace mne::viz

#endif // VIZ_CONTROL_DESCRIPTION_H
