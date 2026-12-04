//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     axes_widget.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     June 2013
 * @brief    Abstract base widget providing title, axis labels and resize handling for the in-house 2-D plots.
 *
 * AxesWidget centralises the boilerplate shared by @ref mne::viz::qt::Plot, @ref mne::viz::qt::HeatmapPlot
 * and any other small @c QPainter-based plot widget in mne_disp:
 * storing the plot title and x/y axis label strings, performing the
 * minimal resize bookkeeping that keeps tick spacing readable, and
 * drawing the label band around the actual plot area. Concrete
 * subclasses paint inside the content rectangle that @ref mne::viz::qt::AxesWidget leaves
 * free after the labels and title.
 */

#ifndef VIZ_QT_AXES_WIDGET_H
#define VIZ_QT_AXES_WIDGET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QWidget>
#include <QPen>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
// mne::viz::qt FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * @brief Common base widget providing title, axis labels and resize handling for mne_disp's QPainter plots.
 *
 * Subclasses such as @ref Plot and @ref HeatmapPlot paint inside the
 * content rectangle that @ref AxesWidget leaves free after stamping the
 * title bar at the top and the x / y axis labels on the bottom and
 * left margins.
 *
 * @snippet ex_plot_widgets/main.cpp plot_usage
 */
class VIZQTSHARED_EXPORT AxesWidget : public QWidget
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * The constructor.
     *
     * @param[in] parent   The parent widget.
     */
    explicit AxesWidget(QWidget* parent = 0);

    //=========================================================================================================
    /**
     * Init this class.
     */
    void init();

    //=========================================================================================================
    /**
     * Sets the scaled image view title.
     *
     * @param[in] p_sTitle   The title.
     */
    void setTitle(const QString& p_sTitle);

    //=========================================================================================================
    /**
     * Sets the label of the y axes
     *
     * @param[in] p_sXLabel   The x axes label.
     */
    void setXLabel(const QString& p_sXLabel);

    //=========================================================================================================
    /**
     * Sets the label of the y axes
     *
     * @param[in] p_sYLabel   The y axes label.
     */
    void setYLabel(const QString& p_sYLabel);

protected:
    //    void paintEvent(QPaintEvent*);
    //=========================================================================================================
    /**
     * Reimplemented resizeEvent
     *
     * @param[in] event   The resize event.
     */
    void resizeEvent(QResizeEvent* event);

    QSize m_qSizeWidget; /**< current widget size. */

    QString m_sTitle;   /**< Title. */
    QFont m_qFontTitle; /**< Title font. */
    QPen m_qPenTitle;   /**< Title pen. */

    qint32 m_iBorderTopBottom; /**< distance to top and bottom. */
    qint32 m_iBorderLeftRight; /**< distance to left and right. */

    QString m_sXLabel; /**< X axes label. */
    QString m_sYLabel; /**< Y axes label. */
    QFont m_qFontAxes; /**< Axes font. */
    QPen m_qPenAxes;   /**< Axes pen. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE

#endif // VIZ_QT_AXES_WIDGET_H
