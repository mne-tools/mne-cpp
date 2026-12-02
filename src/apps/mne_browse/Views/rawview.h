//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rawview.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @date     March, 2026
 * @version  2.1.0
 * @brief    Declaration of the RawView class.
 */

#ifndef RAWVIEW_H
#define RAWVIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/host/trace_browser_client.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QColor>
#include <QImage>
#include <QRect>
#include <QString>
#include <QWidget>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

namespace mne::viz::qt
{
class ChannelDataModel;
class RenderSurfaceView;
} // namespace mne::viz::qt

//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * @brief The raw-data browser of mne_browse: a qt::RenderSurfaceView showing a toolkit-free viz::TraceBrowserClient.
 *
 * The view owns the ChannelDataModel whose TraceBuffer the browser draws, keeps the window size, zoom and colours
 * under "<settings path>/..." and turns the browser's callbacks into Qt signals; the right-click menu of the time
 * ruler is a QMenu here. Display settings are made on browser() directly.
 */
class RawView : public QWidget
{
    Q_OBJECT

public:
    /** An event line in the traces and the ruler. */
    struct EventMarker
    {
        int sample = 0;    /**< Absolute sample of the onset. */
        int type = 1;      /**< Event code. */
        QColor color;      /**< Line colour. */
        std::string label; /**< Short label; the code by default. */
    };

    /** An annotation span over the traces. */
    struct AnnotationSpan
    {
        int startSample = 0; /**< First covered absolute sample. */
        int endSample = 0;   /**< Last covered absolute sample. */
        QColor color;        /**< Fill and border colour. */
        std::string label;   /**< Description. */
    };

    /** A persistent marker shown in the time ruler. */
    struct ReferenceMark
    {
        int sample = 0;    /**< Absolute sample. */
        QColor color;      /**< Line and chip colour. */
        std::string label; /**< Chip text. */
    };

    //=========================================================================================================
    /**
     * Constructs the raw browser view and restores its settings.
     *
     * @param[in] sSettingsPath  QSettings prefix of the window size, zoom and colours; empty keeps nothing.
     * @param[in] parent         Parent widget.
     */
    explicit RawView(const QString& sSettingsPath = QString(), QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * Saves the settings and detaches the browser from the surface.
     */
    ~RawView() override;

    //=========================================================================================================
    /**
     * @return The browser drawn in the view, for display settings such as butterfly mode or the crosshair.
     */
    mne::viz::TraceBrowserClient& browser()
    {
        return *m_browser;
    }

    //=========================================================================================================
    /**
     * @return The browser drawn in the view.
     */
    const mne::viz::TraceBrowserClient& browser() const
    {
        return *m_browser;
    }

    //=========================================================================================================
    /**
     * @return The model holding the samples, scales and bad flags of the channels.
     */
    mne::viz::qt::ChannelDataModel* model() const
    {
        return m_pModel.get();
    }

    //=========================================================================================================
    /**
     * @return The QRhiWidget the browser is drawn in.
     */
    mne::viz::qt::RenderSurfaceView* surfaceView() const
    {
        return m_pSurfaceView;
    }

    //=========================================================================================================
    /**
     * Describes the channels of a recording and sets the sampling rate; the stored samples are dropped.
     *
     * @param[in] pInfo  The measurement info.
     */
    void init(const std::shared_ptr<mne::Info>& pInfo);

    //=========================================================================================================
    /**
     * Replaces the stored samples.
     *
     * @param[in] matData      Channels x samples.
     * @param[in] firstSample  Absolute sample of the first column.
     */
    void setData(const Eigen::MatrixXd& matData, int firstSample = 0);

    //=========================================================================================================
    /**
     * Appends samples behind the stored ones.
     *
     * @param[in] matData  Channels x samples.
     */
    void addData(const Eigen::MatrixXd& matData);

    //=========================================================================================================
    /**
     * Drops the samples and the reference marks and scrolls to sample 0.
     */
    void clearView();

    //=========================================================================================================
    /**
     * Sets the amplitude scales per FIFF channel kind (-1 MEG grad, -2 MEG mag).
     *
     * @param[in] scaleMap  Kind to the amplitude of a full row.
     */
    void setScalingMap(const std::map<int, float>& scaleMap);

    //=========================================================================================================
    /**
     * Sets the event lines.
     *
     * @param[in] events  Events; an invalid colour draws black.
     */
    void setEvents(const std::vector<EventMarker>& events);

    //=========================================================================================================
    /**
     * Sets the annotation spans.
     *
     * @param[in] annotations  Spans.
     */
    void setAnnotations(const std::vector<AnnotationSpan>& annotations);

    //=========================================================================================================
    /**
     * Sets the markers of the time ruler.
     *
     * @param[in] marks  Markers.
     */
    void setReferenceMarkers(const std::vector<ReferenceMark>& marks);

    //=========================================================================================================
    /**
     * Sets and saves the visible time span.
     *
     * @param[in] seconds  Span, at least 0.01 s.
     */
    void setWindowSize(float seconds);

    //=========================================================================================================
    /**
     * @return The visible time span in seconds at zoom 1.
     */
    float windowSize() const
    {
        return m_windowSizeSeconds;
    }

    //=========================================================================================================
    /**
     * Sets and saves the zoom factor of the time axis.
     *
     * @param[in] factor  Factor, at least 0.001; above 1 shows less time.
     */
    void setZoom(double factor);

    //=========================================================================================================
    /**
     * @return The zoom factor of the time axis.
     */
    double zoom() const
    {
        return m_zoomFactor;
    }

    //=========================================================================================================
    /**
     * Sets and saves the background colour of the traces.
     *
     * @param[in] color  Colour.
     */
    void setBackgroundColor(const QColor& color);

    //=========================================================================================================
    /**
     * @return The background colour of the traces.
     */
    QColor backgroundColor() const
    {
        return m_bgColor;
    }

    //=========================================================================================================
    /**
     * Sets and saves the colour of channels without a type colour.
     *
     * @param[in] color  Colour.
     */
    void setSignalColor(const QColor& color);

    //=========================================================================================================
    /**
     * @return The colour of channels without a type colour.
     */
    QColor signalColor() const
    {
        return m_signalColor;
    }

    //=========================================================================================================
    /**
     * Cycles the detrending of the traces: none, mean, linear, none.
     */
    void cycleDetrendMode();

    //=========================================================================================================
    /**
     * Scrolls the left edge to a sample.
     *
     * @param[in] sample   Absolute sample.
     * @param[in] animate  Whether to ease to it.
     */
    void scrollToSample(int sample, bool animate = true);

    //=========================================================================================================
    /**
     * @return The absolute sample at the left edge of the traces.
     */
    int firstVisibleSample() const;

    //=========================================================================================================
    /**
     * @return The number of samples across the traces.
     */
    int visibleSampleCount() const;

    //=========================================================================================================
    /**
     * @return The rectangle of the traces in the coordinates of this widget.
     */
    QRect signalViewportRect() const;

    //=========================================================================================================
    /**
     * Maps a sample to an x coordinate of this widget inside the traces.
     *
     * @param[in] sample  Absolute sample.
     *
     * @return The x coordinate, clamped to the traces.
     */
    int sampleToViewportX(int sample) const;

    //=========================================================================================================
    /**
     * Maps an x coordinate of this widget to the sample under it.
     *
     * @param[in] x  x coordinate, clamped to the traces.
     *
     * @return The absolute sample.
     */
    int viewportXToSample(int x) const;

    //=========================================================================================================
    /**
     * Draws the traces as shown, with the grid, annotations and events, into an image without the GPU.
     *
     * @param[in] size  Output size; an invalid size uses the size of the traces. The time span is kept.
     *
     * @return The image, or a null image if the size is empty.
     */
    QImage renderToImage(const QSize& size = QSize()) const;

    //=========================================================================================================
    /**
     * Saves the window size, zoom and colours under the settings path.
     */
    void saveSettings() const;

    //=========================================================================================================
    /**
     * Restores the window size, zoom and colours from the settings path.
     */
    void loadSettings();

signals:
    //=========================================================================================================
    /**
     * Emitted when the sample at the left edge changes.
     *
     * @param[in] sample  Absolute sample.
     */
    void scrollPositionChanged(int sample);

    //=========================================================================================================
    /**
     * Emitted when the user selected a range for a new annotation.
     *
     * @param[in] startSample  First sample.
     * @param[in] endSample    Last sample.
     */
    void sampleRangeSelected(int startSample, int endSample);

    //=========================================================================================================
    /**
     * Emitted when the user dragged an annotation boundary.
     *
     * @param[in] annotationIndex  Index in the spans of setAnnotations().
     * @param[in] isStartBoundary  Whether the start moved.
     * @param[in] newSample        New boundary sample.
     */
    void annotationBoundaryMoved(int annotationIndex, bool isStartBoundary, int newSample);

    //=========================================================================================================
    /**
     * Emitted by "Add Marker Here" in the ruler menu.
     *
     * @param[in] sample  Sample under the click.
     */
    void referenceMarkerAddRequested(int sample);

    //=========================================================================================================
    /**
     * Emitted by "Remove Nearest Marker" in the ruler menu.
     *
     * @param[in] sample  Sample under the click.
     */
    void referenceMarkerRemoveRequested(int sample);

    //=========================================================================================================
    /**
     * Emitted by "Clear All Markers" in the ruler menu.
     */
    void referenceMarkersClearRequested();

    //=========================================================================================================
    /**
     * Emitted when a key or the scroll-mode button toggled a display setting.
     *
     * @param[in] toggle  The setting.
     * @param[in] on      Its new state.
     */
    void settingToggled(mne::viz::TraceBrowserClient::Toggle toggle, bool on);

    //=========================================================================================================
    /**
     * Emitted when the keys [ and ] changed the scroll speed.
     *
     * @param[in] factor  New factor.
     */
    void scrollSpeedChanged(double factor);

    //=========================================================================================================
    /**
     * Emitted when the crosshair moved.
     *
     * @param[in] timeSec      Time from the first file sample in seconds.
     * @param[in] amplitude    Value under the cursor.
     * @param[in] channelName  Channel, or type in butterfly mode.
     * @param[in] unitLabel    Unit.
     */
    void cursorDataChanged(float timeSec, float amplitude, const QString& channelName, const QString& unitLabel);

private:
    void setupCallbacks();
    void showRulerMenu(const mne::viz::TraceBrowserClient::RulerMenu& request);
    void applyWindow();

    QString m_sSettingsPath;
    std::unique_ptr<mne::viz::qt::ChannelDataModel> m_pModel;
    std::unique_ptr<mne::viz::TraceBrowserClient> m_browser;
    mne::viz::qt::RenderSurfaceView* m_pSurfaceView = nullptr;

    float m_windowSizeSeconds = 10.f;
    double m_zoomFactor = 1.0;
    QColor m_bgColor{250, 250, 250};
    QColor m_signalColor{Qt::darkGreen};
};

} // namespace MNEBROWSE

#endif // RAWVIEW_H
