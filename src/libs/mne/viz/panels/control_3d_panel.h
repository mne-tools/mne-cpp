//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     control_3d_panel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Control3DPanel: view and light options of 3D views.
 */

#ifndef VIZ_CONTROL_3D_PANEL_H
#define VIZ_CONTROL_3D_PANEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Tool panel of 3D views: the loaded data, view options (full screen, automated rotation, coordinate axis,
 * single or multiple views, scene colour, screenshot) and light options (colour and intensity).
 *
 * The loaded data is a Custom field (data_key) the host fills with its own tree view of the 3D model, since that
 * model is hierarchical and edited in place. Which parts show is chosen with flags ("Data", "View", "Light"). The
 * options are not persisted, as hosts do not apply them on start. Setters are silent; user edits call the
 * callbacks.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT Control3DPanel : public Panel
{
public:
    /** Key of the Custom field the host puts its tree view of the loaded data in. */
    static constexpr const char* data_key = "loadedData";

    /** What the panel reports. */
    struct Callbacks
    {
        std::function<void(const Color& color)> scene_color_changed; /**< The scene colour changed. */
        std::function<void(bool on)> full_screen_changed;            /**< Full screen was switched. */
        std::function<void(bool on)> rotation_changed;               /**< The automated rotation was switched. */
        std::function<void(bool on)> coord_axis_changed;             /**< The coordinate axis was switched. */
        std::function<void(const Color& color)> light_color_changed; /**< The light colour changed. */
        std::function<void(double value)> light_intensity_changed;   /**< The light intensity changed. */
        std::function<void()> screenshot_wanted;                     /**< The user asked for a screenshot. */
        std::function<void()> single_view_wanted;                    /**< The user chose a single view. */
        std::function<void()> multi_view_wanted;                     /**< The user chose multiple views. */
    };

    //=========================================================================================================
    /**
     * Constructs the panel: black scene, white light of intensity 0, single view.
     *
     * @param[in] flags   Parts to show: "Data", "View" and "Light".
     */
    explicit Control3DPanel(const std::vector<std::string>& flags = {"Data", "View", "Light"});

    ~Control3DPanel() override;

    //=========================================================================================================
    /**
     * Chooses the parts shown.
     *
     * @param[in] flags   Parts to show: "Data", "View" and "Light".
     */
    void set_flags(const std::vector<std::string>& flags);

    /** @return Whether the loaded data shows. */
    bool shows_data() const;

    /** @return Whether the view options show. */
    bool shows_view() const;

    /** @return Whether the light options show. */
    bool shows_light() const;

    //=========================================================================================================
    /**
     * @param[in] callbacks   What to call on user edits.
     */
    void set_callbacks(Callbacks callbacks)
    {
        m_callbacks = std::move(callbacks);
    }

    /** @return The scene colour. */
    Color scene_color() const;

    /** @param[in] color   Scene colour, without a report. */
    void set_scene_color(const Color& color);

    /** @return The light colour. */
    Color light_color() const;

    /** @param[in] color   Light colour, without a report. */
    void set_light_color(const Color& color);

    /** @return The light intensity. */
    double light_intensity() const;

    /** @param[in] value   Light intensity, without a report. */
    void set_light_intensity(double value);

    /** @return Whether full screen is on. */
    bool full_screen() const;

    /** @param[in] on   Whether full screen is on, without a report. */
    void set_full_screen(bool on);

    /** @return Whether the automated rotation is on. */
    bool rotation() const;

    /** @param[in] on   Whether the automated rotation is on, without a report. */
    void set_rotation(bool on);

    /** @return Whether the coordinate axis shows. */
    bool coord_axis() const;

    /** @param[in] on   Whether the coordinate axis shows, without a report. */
    void set_coord_axis(bool on);

    /** @return Whether multiple views are chosen. */
    bool multi_view() const;

    /** @param[in] on   Whether multiple views are chosen, without a report. */
    void set_multi_view(bool on);

private:
    void set_silently(const std::string& key, const SettingValue& value);
    void changed(const std::string& key);

    Callbacks m_callbacks;
    bool m_updating = false;
    int m_listener = 0;
};

} // namespace mne::viz

#endif // VIZ_CONTROL_3D_PANEL_H
