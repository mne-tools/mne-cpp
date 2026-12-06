//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_panels.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The side panels of the MNE Scan window: a list of rows with icons, details and status marks (devices,
 *           pipeline nodes, events) and the About panel with the contributors of MNE Scan.
 */

#ifndef MNE_SCAN_PANELS_H
#define MNE_SCAN_PANELS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A row of a ScanListPanel.
 *
 * @since 3.0.0
 */
struct ScanListRow
{
    std::string id;                                            /**< Reported when the row is chosen. */
    std::string group;                                         /**< Heading the row is listed under. */
    std::string title;                                         /**< First line. */
    std::string detail;                                        /**< Second line. */
    viz::Icon icon = viz::Icon::Plug;                          /**< Icon. */
    viz::StatusSeverity status = viz::StatusSeverity::Neutral; /**< Mark on the right; Neutral for none. */
    std::string badge;                                         /**< Short text on the right, e.g. a time; empty for none. */
    bool selected = false;                                     /**< Highlighted. */
    std::string tooltip;                                       /**< Shown when the pointer rests on the row, e.g. a full URI; empty for none. */
};

//=============================================================================================================
/**
 * @brief A side panel listing rows in groups, with a filter field typed into while the panel has the keys; a click,
 * Return or Space on a row chooses it.
 *
 * @since 3.0.0
 */
class ScanListPanel : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme         The window's theme.
     * @param[in] name          What the panel lists, e.g. "devices", for ui.inspect.
     * @param[in] placeholder   Text of the empty filter field, e.g. "Filter devices"; empty for no field.
     *
     * @since 3.0.0
     */
    ScanListPanel(const viz::Theme& theme, std::string name, std::string placeholder);

    /** @param[in] rows  The rows, in order; groups follow their first row. @since 3.0.0 */
    void set_rows(std::vector<ScanListRow> rows);

    /** @return The rows. @since 3.0.0 */
    [[nodiscard]] const std::vector<ScanListRow>& rows() const
    {
        return m_rows;
    }

    /** @param[in] handler   Receives the id of a chosen row. @since 3.0.0 */
    void set_handler(std::function<void(const std::string& id)> handler);

    /** @param[in] text  Text shown when no row matches, e.g. "No events yet". @since 3.0.0 */
    void set_empty_text(std::string text);

    //=========================================================================================================
    /**
     * Chooses a row as a click would.
     *
     * @param[in] id    The row.
     *
     * @return Whether the row exists.
     *
     * @since 3.0.0
     */
    bool choose(const std::string& id);

    std::string kind() const override;
    JSONObject inspect() const override;
    bool handle_pointer(const viz::PointerEvent& event) override;
    bool handle_wheel(const viz::WheelEvent& event) override;
    bool handle_key(const viz::KeyEvent& event) override;
    std::string tooltip(double x, double y) const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    [[nodiscard]] bool matches(const ScanListRow& row) const;

    std::string m_name;
    std::string m_placeholder;
    std::string m_filter;
    std::string m_empty{"Nothing here yet"};
    std::vector<ScanListRow> m_rows;
    std::vector<std::pair<viz::Rect, std::string>> m_hits;
    std::function<void(const std::string&)> m_handler;
    std::string m_hovered;
    double m_scroll = 0.0;
    double m_contentHeight = 0.0;
};

//=============================================================================================================
/**
 * @brief The About panel: the logo, the version, what MNE Scan is, the keyboard essentials and the contributors of
 * MNE Scan of all eras, read from resources/mne_scan/contributors.json (scripts/generate_contributors.py --scan).
 *
 * @since 3.0.0
 */
class ScanAboutPanel : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] logo      The application's icon; may be nullptr.
     * @param[in] version   E.g. "3.0.0".
     *
     * @since 3.0.0
     */
    ScanAboutPanel(const viz::Theme& theme, std::shared_ptr<const viz::Image> logo, std::string version);

    //=========================================================================================================
    /**
     * @param[in] contributors   The contents of contributors.json: {"contributors": [{"name", "commits", "role"}],
     *                           "scientific": [names]}.
     *
     * @since 3.0.0
     */
    void set_contributors(const JSONObject& contributors);

    /** @return The names listed. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> names() const;

    std::string kind() const override;
    JSONObject inspect() const override;
    bool handle_wheel(const viz::WheelEvent& event) override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::shared_ptr<const viz::Image> m_logo;
    std::string m_version;
    std::vector<std::string> m_developers;
    std::vector<std::string> m_scientific;
    double m_scroll = 0.0;
    double m_contentHeight = 0.0;
};

} // namespace mne

#endif // MNE_SCAN_PANELS_H
