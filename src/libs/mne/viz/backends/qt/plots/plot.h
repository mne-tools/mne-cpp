//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     plot.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     June 2013
 * @brief    MATLAB-style line plot for an Eigen vector, built on @ref mne::viz::qt::AxesWidget.
 *
 * Plot turns an @c Eigen::VectorXd into an axis-labelled 2-D line
 * drawing inside a @c QWidget, mirroring the basic behaviour of
 * MATLAB's @c plot(y) command. It is mainly used by demo applications
 * and quick-look windows where a single-trace preview is sufficient;
 * richer plots that need a real coordinate transform use @ref mne::viz::qt::LinePlot
 * or the application-side Qt Charts backends instead.
 */

#ifndef PLOT_H
#define PLOT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_qt_global.h"
#include "axes_widget.h"
#include <mne/viz/figures/vector_plot.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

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
 * @brief MATLAB-style line plot for an Eigen vector, derived from @ref AxesWidget.
 *
 * Draws an mne::viz::VectorPlot, which renders without Qt as well.
 * @c updateData() replaces the visible curve in place.
 *
 * @snippet ex_plot_widgets/main.cpp plot_usage
 */
class VIZQTSHARED_EXPORT Plot : public AxesWidget
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Creates the plot.
     *
     * @param[in] parent     Parent QObject (optional).
     */
    explicit Plot(QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * Creates the plot using a given double vector.
     *
     * @param[in] p_dVec     The double data vector.
     * @param[in] parent     Parent QObject (optional).
     */
    explicit Plot(Eigen::VectorXd& p_dVec,
                  QWidget* parent = 0);

    //=========================================================================================================
    /**
     * Destructs the Plot object
     */
    ~Plot();

    //=========================================================================================================
    /**
     * Initializes the Plot object
     */
    void init();

    //=========================================================================================================
    /**
     * Updates the plot using a given double vector without given X data.
     *
     * @param[in] p_dVec     The double data vector.
     */
    void updateData(Eigen::VectorXd& p_dVec);

protected:
    //=========================================================================================================
    /**
     * The reimplemented paintEvent
     *
     * @param[in] event    The event.
     */
    void paintEvent(QPaintEvent* event);

    viz::VectorPlot m_plot; /**< The plot, drawn through the QPainter backend. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE

#endif // PLOT_H
