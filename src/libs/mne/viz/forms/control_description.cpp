//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     control_description.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the generation of form fields from control descriptions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "control_description.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

// Segmented controls show all options side by side; more than this many get a select box
constexpr std::size_t kMaxSegments = 4;

std::string status_text(const SettingValue& value)
{
    if (const std::string* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    if (const bool* flag = std::get_if<bool>(&value)) {
        return *flag ? "Yes" : "No";
    }
    if (const int* number = std::get_if<int>(&value)) {
        return std::to_string(*number);
    }
    return std::to_string(std::get<double>(value));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

SettingField mne::viz::setting_field_of(const ControlDescription& control)
{
    SettingField field;
    field.key = control.id;
    field.label = control.label;
    field.group = control.group;
    field.tooltip = control.description;
    field.enabled = control.enabled;
    field.reason = control.enabled ? std::string() : control.reason;
    field.persistent = false;
    field.minimum = control.minimum;
    field.maximum = control.maximum;
    field.step = control.step;
    field.decimals = control.decimals;
    field.unit = control.unit.empty() ? std::string() : " " + control.unit;
    const bool bounded = std::isfinite(control.minimum) && std::isfinite(control.maximum) && control.maximum > control.minimum;
    switch (control.kind) {
        case ControlDescription::Kind::Bool:
            field.kind = SettingField::Kind::Bool;
            field.style = SettingField::Style::Switch;
            field.default_value = std::holds_alternative<bool>(control.value) ? control.value : SettingValue(false);
            break;
        case ControlDescription::Kind::Int:
            field.kind = SettingField::Kind::Int;
            field.style = bounded ? SettingField::Style::Slider : SettingField::Style::Default;
            field.decimals = 0;
            field.default_value = std::holds_alternative<int>(control.value) ? control.value
                : std::holds_alternative<double>(control.value)              ? SettingValue(static_cast<int>(std::lround(std::get<double>(control.value))))
                                                                             : SettingValue(static_cast<int>(control.minimum));
            break;
        case ControlDescription::Kind::Double:
            field.kind = SettingField::Kind::Double;
            field.style = bounded ? SettingField::Style::Slider : SettingField::Style::Default;
            field.default_value = std::holds_alternative<double>(control.value) ? control.value
                : std::holds_alternative<int>(control.value)                    ? SettingValue(static_cast<double>(std::get<int>(control.value)))
                                                                                : SettingValue(control.minimum);
            break;
        case ControlDescription::Kind::Choice:
            field.kind = SettingField::Kind::Choice;
            field.choices = control.choices;
            field.swatches = control.swatches;
            field.style = control.choices.size() <= kMaxSegments ? SettingField::Style::Segmented : SettingField::Style::Select;
            field.default_value = std::holds_alternative<std::string>(control.value) ? control.value
                : control.choices.empty()                                            ? SettingValue(std::string())
                                                                                     : SettingValue(control.choices.front().value);
            break;
        case ControlDescription::Kind::Text:
            field.kind = SettingField::Kind::Text;
            field.default_value = std::holds_alternative<std::string>(control.value) ? control.value : SettingValue(std::string());
            break;
        case ControlDescription::Kind::Command:
            field.kind = SettingField::Kind::Action;
            field.default_value = std::string();
            break;
        case ControlDescription::Kind::Status:
            field.kind = SettingField::Kind::Info;
            field.tone = control.severity;
            field.default_value = status_text(control.value);
            break;
    }
    return field;
}

//=============================================================================================================

void mne::viz::add_controls(SettingsForm& form, std::span<const ControlDescription> controls)
{
    for (const ControlDescription& control : controls) {
        if (form.field(control.id)) {
            update_control(form, control);
            continue;
        }
        form.add(setting_field_of(control));
    }
}

//=============================================================================================================

bool mne::viz::update_control(SettingsForm& form, const ControlDescription& control)
{
    const SettingField* field = form.field(control.id);
    if (!field) {
        return false;
    }
    const SettingField updated = setting_field_of(control);
    if (field->label != updated.label) {
        form.set_label(control.id, updated.label);
    }
    if (control.kind == ControlDescription::Kind::Choice && (field->choices != updated.choices || field->swatches != updated.swatches)) {
        form.set_choices(control.id, updated.choices, updated.swatches);
    }
    if ((control.kind == ControlDescription::Kind::Int || control.kind == ControlDescription::Kind::Double) &&
        (field->minimum != updated.minimum || field->maximum != updated.maximum)) {
        form.set_range(control.id, updated.minimum, updated.maximum);
    }
    if (control.kind == ControlDescription::Kind::Status) {
        form.set_tone(control.id, control.severity);
    }
    form.set_enabled(control.id, control.enabled, control.reason);
    if (control.kind != ControlDescription::Kind::Command) {
        form.set_value(control.id, updated.default_value);
    }
    return true;
}
