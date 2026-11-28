//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     control_3d_panel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Control3DPanel class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "control_3d_panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

constexpr const char* kShowData = "showData";
constexpr const char* kShowView = "showView";
constexpr const char* kShowLight = "showLight";
constexpr const char* kFullScreen = "showFullScreen";
constexpr const char* kRotate = "rotate";
constexpr const char* kCoordAxis = "coordAxis";
constexpr const char* kViewMode = "viewMode";
constexpr const char* kSceneColor = "sceneColor";
constexpr const char* kScreenshot = "takeScreenshot";
constexpr const char* kLightColor = "lightColor";
constexpr const char* kLightIntensity = "lightIntensity";

constexpr const char* kSingle = "single";
constexpr const char* kMulti = "multi";
constexpr const char* kBlack = "#000000";
constexpr const char* kWhite = "#ffffff";

constexpr const char* kViewGroup = "View options";
constexpr const char* kLightGroup = "Light options";

bool contains(const std::vector<std::string>& flags, const char* flag)
{
    return std::ranges::any_of(flags, [flag](const std::string& name) { return name == flag; });
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Control3DPanel::Control3DPanel(const std::vector<std::string>& flags)
: Panel("Control3DView", "3D Control")
{
    SettingsForm& f = form();
    f.add_flag(kShowData, contains(flags, "Data"));
    f.add_flag(kShowView, contains(flags, "View"));
    f.add_flag(kShowLight, contains(flags, "Light"));

    SettingField data;
    data.key = data_key;
    data.kind = SettingField::Kind::Custom;
    data.visible_if = kShowData;
    f.add(std::move(data));

    const auto option = [](const char* key, SettingField::Kind kind, const char* label, SettingValue value, const char* group,
                           const char* shownWith) {
        SettingField field;
        field.key = key;
        field.kind = kind;
        field.label = label;
        field.default_value = std::move(value);
        field.group = group;
        field.visible_if = shownWith;
        field.persistent = false;
        return field;
    };
    f.add(option(kFullScreen, SettingField::Kind::Bool, "Show full screen", false, kViewGroup, kShowView));
    f.add(option(kRotate, SettingField::Kind::Bool, "Automated rotation", false, kViewGroup, kShowView));
    f.add(option(kCoordAxis, SettingField::Kind::Bool, "Show coord. axis", false, kViewGroup, kShowView));
    SettingField viewMode = option(kViewMode, SettingField::Kind::Choice, "View:", std::string(kSingle), kViewGroup, kShowView);
    viewMode.choices = {{kSingle, "Single View"}, {kMulti, "Multiview"}};
    f.add(std::move(viewMode));
    f.add(option(kSceneColor, SettingField::Kind::Color, "Change scene color:", std::string(kBlack), kViewGroup, kShowView));
    f.add(option(kScreenshot, SettingField::Kind::Action, "Take screenshot", false, kViewGroup, kShowView));

    f.add(option(kLightColor, SettingField::Kind::Color, "Change light color:", std::string(kWhite), kLightGroup, kShowLight));
    SettingField intensity = option(kLightIntensity, SettingField::Kind::Double, "Change light intensity:", 0.0, kLightGroup, kShowLight);
    intensity.minimum = 0.0;
    intensity.maximum = 99.99;
    intensity.step = 0.01;
    intensity.decimals = 3;
    f.add(std::move(intensity));

    m_listener = f.add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (!m_updating && (value || key == kScreenshot)) {
            changed(key);
        }
    });
}

//=============================================================================================================

Control3DPanel::~Control3DPanel()
{
    form().remove_listener(m_listener);
}

//=============================================================================================================

void Control3DPanel::set_flags(const std::vector<std::string>& flags)
{
    set_silently(kShowData, contains(flags, "Data"));
    set_silently(kShowView, contains(flags, "View"));
    set_silently(kShowLight, contains(flags, "Light"));
}

//=============================================================================================================

bool Control3DPanel::shows_data() const
{
    return form().get<bool>(kShowData);
}

//=============================================================================================================

bool Control3DPanel::shows_view() const
{
    return form().get<bool>(kShowView);
}

//=============================================================================================================

bool Control3DPanel::shows_light() const
{
    return form().get<bool>(kShowLight);
}

//=============================================================================================================

Color Control3DPanel::scene_color() const
{
    return parse_setting_color(form().get<std::string>(kSceneColor)).value_or(Color::black());
}

//=============================================================================================================

void Control3DPanel::set_scene_color(const Color& color)
{
    set_silently(kSceneColor, setting_color(color));
}

//=============================================================================================================

Color Control3DPanel::light_color() const
{
    return parse_setting_color(form().get<std::string>(kLightColor)).value_or(Color::white());
}

//=============================================================================================================

void Control3DPanel::set_light_color(const Color& color)
{
    set_silently(kLightColor, setting_color(color));
}

//=============================================================================================================

double Control3DPanel::light_intensity() const
{
    return form().get<double>(kLightIntensity);
}

//=============================================================================================================

void Control3DPanel::set_light_intensity(double value)
{
    set_silently(kLightIntensity, value);
}

//=============================================================================================================

bool Control3DPanel::full_screen() const
{
    return form().get<bool>(kFullScreen);
}

//=============================================================================================================

void Control3DPanel::set_full_screen(bool on)
{
    set_silently(kFullScreen, on);
}

//=============================================================================================================

bool Control3DPanel::rotation() const
{
    return form().get<bool>(kRotate);
}

//=============================================================================================================

void Control3DPanel::set_rotation(bool on)
{
    set_silently(kRotate, on);
}

//=============================================================================================================

bool Control3DPanel::coord_axis() const
{
    return form().get<bool>(kCoordAxis);
}

//=============================================================================================================

void Control3DPanel::set_coord_axis(bool on)
{
    set_silently(kCoordAxis, on);
}

//=============================================================================================================

bool Control3DPanel::multi_view() const
{
    return form().get<std::string>(kViewMode) == kMulti;
}

//=============================================================================================================

void Control3DPanel::set_multi_view(bool on)
{
    set_silently(kViewMode, std::string(on ? kMulti : kSingle));
}

//=============================================================================================================

void Control3DPanel::set_silently(const std::string& key, const SettingValue& value)
{
    const bool updating = std::exchange(m_updating, true);
    form().set_value(key, value);
    m_updating = updating;
}

//=============================================================================================================

void Control3DPanel::changed(const std::string& key)
{
    if (key == kSceneColor && m_callbacks.scene_color_changed) {
        m_callbacks.scene_color_changed(scene_color());
    } else if (key == kFullScreen && m_callbacks.full_screen_changed) {
        m_callbacks.full_screen_changed(full_screen());
    } else if (key == kRotate && m_callbacks.rotation_changed) {
        m_callbacks.rotation_changed(rotation());
    } else if (key == kCoordAxis && m_callbacks.coord_axis_changed) {
        m_callbacks.coord_axis_changed(coord_axis());
    } else if (key == kLightColor && m_callbacks.light_color_changed) {
        m_callbacks.light_color_changed(light_color());
    } else if (key == kLightIntensity && m_callbacks.light_intensity_changed) {
        m_callbacks.light_intensity_changed(light_intensity());
    } else if (key == kScreenshot && m_callbacks.screenshot_wanted) {
        m_callbacks.screenshot_wanted();
    } else if (key == kViewMode) {
        if (multi_view() && m_callbacks.multi_view_wanted) {
            m_callbacks.multi_view_wanted();
        } else if (!multi_view() && m_callbacks.single_view_wanted) {
            m_callbacks.single_view_wanted();
        }
    }
}
