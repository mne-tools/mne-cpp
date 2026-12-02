//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq view: live traces of a source in a sweep display (viz::TraceBrowserClient in an SDL or Qt
 *           window).
 */

#ifndef MNE_ACQ_VIEW_H
#define MNE_ACQ_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/trace_buffer.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
/**
 * @brief The toolkit-free part of mne_acq view: reads the first stream of a source into a sweep display.
 *
 * The window that shows browser() and calls poll() regularly is the host's (acq_view_sdl.cpp or
 * acq_view_qt.cpp); everything else, the channels, the sweep, the events and the screenshot, is done here
 * without a toolkit.
 */
class AcqView
{
public:
    //=========================================================================================================
    /**
     * @param[in] device   Opened source; must outlive the view.
     * @param[in] window   Visible time window in seconds.
     */
    AcqView(mne::AcquisitionDevice& device, double window);

    //=========================================================================================================
    /**
     * Opens a reader of the first stream and shows its channels in an empty sweep.
     *
     * @return An empty string, or the message why the stream cannot be shown.
     */
    std::string open();

    //=========================================================================================================
    /**
     * Starts the source.
     *
     * @return An empty string, or the message why the source does not start.
     */
    std::string start();

    //=========================================================================================================
    /**
     * Writes the samples and events that have arrived since the last call into the sweep and redraws.
     */
    void poll();

    //=========================================================================================================
    /**
     * @return Whether the source has ended or stopped.
     */
    bool ended() const
    {
        return m_ended;
    }

    //=========================================================================================================
    /**
     * @return The number of samples shown so far, i.e. the absolute sample after the newest one.
     */
    std::uint64_t samples() const
    {
        return m_next;
    }

    //=========================================================================================================
    /**
     * @return The window title, naming the source.
     */
    std::string title() const;

    //=========================================================================================================
    /**
     * @return The browser to host in a window.
     */
    mne::viz::TraceBrowserClient& browser()
    {
        return m_browser;
    }

    //=========================================================================================================
    /**
     * Draws the whole browser, traces, labels, ruler and bars, on the CPU and writes it as a PNG file; works
     * without a GPU or a display.
     *
     * @param[in] path     Output file.
     * @param[in] width    Width in pixels.
     * @param[in] height   Height in pixels.
     *
     * @return Whether the file was written.
     */
    bool save_screenshot(const std::string& path, int width, int height);

private:
    mne::AcquisitionDevice& m_device;
    double m_window;
    std::optional<mne::StreamReader> m_reader;
    mne::viz::TraceBuffer m_buffer;
    mne::viz::TraceBrowserClient m_browser;
    Eigen::Index m_channels = 0;
    Eigen::Index m_width = 2;
    Eigen::MatrixXd m_sweep;
    Eigen::MatrixXd m_block;
    std::vector<mne::StreamEvent> m_events;
    std::uint64_t m_next = 0;
    bool m_ended = false;
};

//=============================================================================================================
/**
 * Shows the first stream of @p device as live traces until the window closes, the duration (0: none) has passed
 * or the source ends. Sets up the window toolkit itself, so the caller needs none.
 *
 * @param[in] argc         Argument count of main(); a Qt host keeps a reference to it.
 * @param[in] argv         Arguments of main().
 * @param[in] device       Opened source; started and closed here.
 * @param[in] window       Visible time window in seconds.
 * @param[in] duration     Seconds to run, 0 until the window is closed.
 * @param[in] screenshot   PNG written of the window when the run ends; empty for none.
 *
 * @return 0, or 2 when the source, the window or the screenshot fails.
 */
int runAcqView(int& argc, char** argv, mne::AcquisitionDevice& device, double window, double duration, const std::string& screenshot);

#endif // MNE_ACQ_VIEW_H
