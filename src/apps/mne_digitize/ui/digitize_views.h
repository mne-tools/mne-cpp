//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_views.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The 2-D views of MNE Digitize: the next point to take with the progress, and the list of points with their
 *           head positions, distances and checks.
 */

#ifndef MNE_DIGITIZE_VIEWS_H
#define MNE_DIGITIZE_VIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <digitize_session.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The base of the views: the session, the theme and the size of the view, which it fills.
 *
 * @since 3.0.0
 */
class DigitizeFigure : public viz::SceneFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit DigitizeFigure(const DigitizeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** Draws the session again. */
    void refresh();

    viz::Rect bounds() const override;
    bool zoomable() const override;
    void resize(double width, double height) override;

protected:
    /** @param[in] height  Height of what was drawn; a change refits the host. */
    void set_content_height(double height) const;

    const DigitizeSession& m_session;     /**< The session shown. */
    viz::Theme m_theme;                   /**< The window's theme. */
    double m_width = 600.0;               /**< Width of the view. */
    double m_height = 400.0;              /**< Height of the view. */
    mutable double m_contentHeight = 0.0; /**< Height of what was drawn last, so the host scrolls it. */
};

//=============================================================================================================
/**
 * @brief The next point to take, large: its name and kind, where to put the stylus, how far the stylus is from it, the
 * progress through fiducials, coils, electrodes and head shape, and the checks that found something.
 *
 * @since 3.0.0
 */
class DigitizeNextFigure : public DigitizeFigure
{
public:
    using DigitizeFigure::DigitizeFigure;

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
};

//=============================================================================================================
/**
 * @brief The points taken, newest first: label, kind, head position in mm, the distance from the head shape of the
 * other points and from the montage place, and the check that found it; a click selects a point.
 *
 * @since 3.0.0
 */
class DigitizePointsFigure : public DigitizeFigure
{
public:
    using DigitizeFigure::DigitizeFigure;

    /** @param[in] clicked  Called with the label of a point clicked. */
    void set_click_handler(std::function<void(const std::string& label)> clicked);

    /** @param[in] label    The point shown selected; empty for none. */
    void set_selected(std::string label);

    /** @return The point shown selected. */
    [[nodiscard]] const std::string& selected() const
    {
        return m_selected;
    }

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    bool press(viz::Point point, viz::Modifier modifiers) override;

private:
    std::function<void(const std::string&)> m_clicked;
    std::string m_selected;
    mutable std::vector<std::pair<viz::Rect, std::string>> m_rows;
};

} // namespace mne

#endif // MNE_DIGITIZE_VIEWS_H
