//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     videooverlay.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     April 2026
 * @brief    Generic live-RGB video texture overlay rendered as a screen-aligned quad with chroma keying.
 *
 * VideoOverlay accepts a stream of QImage frames (e.g. from a
 * tracking webcam or a recorded video) and uploads each frame to a
 * QRhi RGBA texture sampled by a screen-aligned quad. The overlay
 * is composited after the 3-D scene with alpha blending so it can
 * be used as a picture-in-picture reference, an AR background, or
 * a chroma-keyed avatar overlay.
 */

#ifndef VIDEOOVERLAY_H
#define VIDEOOVERLAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../../viz_qt_global.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QImage>
#include <QVector3D>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * @brief Camera-facing textured quad rendered at a focus point in the 3-D scene.
 *
 * The overlay displays any live RGB/video frame "as a small cut-out view"
 * on top of the 3-D scene. It is a billboarded square positioned at
 * @p focusPosition with side length @p sizeMeters, textured with the latest
 * video frame.
 *
 * This class is a passive data holder: the brain view owns the GPU
 * resources (vertex buffer, texture, sampler, pipeline) and reads from
 * here each frame.
 *
 * @snippet ex_disp3d_scene/main.cpp video_overlay_usage
 */
class VIZQTSHARED_EXPORT VideoOverlay
{
public:
    VideoOverlay() = default;

    bool isEnabled() const
    {
        return m_enabled;
    }
    void setEnabled(bool enabled)
    {
        m_enabled = enabled;
    }

    /** @return World-space centre of the overlay quad (metres). */
    QVector3D focusPosition() const
    {
        return m_focusPosition;
    }
    void setFocusPosition(const QVector3D& pos)
    {
        m_focusPosition = pos;
    }

    /** @return Side length of the overlay quad (metres). */
    float sizeMeters() const
    {
        return m_size;
    }
    void setSizeMeters(float size)
    {
        m_size = size;
    }

    /** @return Latest video frame (CPU-side). Empty until a frame arrives. */
    const QImage& frame() const
    {
        return m_frame;
    }
    bool hasFrame() const
    {
        return !m_frame.isNull();
    }

    /**
     * Push a new video frame; bumps the generation counter so the GPU re-uploads.
     *
     * @param[in] image   New video frame; null images are ignored.
     */
    void setFrame(const QImage& image)
    {
        if (image.isNull())
            return;
        m_frame = image;
        ++m_frameGeneration;
    }

    /**
     * Monotonic counter, incremented on every setFrame() call.
     *
     * @return Current video frame generation.
     */
    quint64 frameGeneration() const
    {
        return m_frameGeneration;
    }

    /** @return Overall opacity of the overlay [0..1]. */
    float opacity() const
    {
        return m_opacity;
    }
    void setOpacity(float opacity)
    {
        m_opacity = opacity;
    }

    /**
     * @brief Hint direction used as the quad's "up" axis.
     * When set (non-zero), the quad's long edge is perpendicular to this
     * direction instead of using the default world-up billboard.
     *
     * @return Up-hint direction, or a zero vector if unset.
     */
    QVector3D upHint() const
    {
        return m_upHint;
    }
    void setUpHint(const QVector3D& dir)
    {
        m_upHint = dir;
    }

    // ── Depth / topographic relief ──────────────────────────────────

    /** @return Whether depth-based parallax relief is enabled. */
    bool isDepthEnabled() const
    {
        return m_depthEnabled;
    }
    void setDepthEnabled(bool enabled)
    {
        m_depthEnabled = enabled;
    }

    /**
     * Push a new monocular depth map (single-channel or RGBA grayscale).
     *
     * @param[in] image   New depth map; null images are ignored.
     */
    void setDepthFrame(const QImage& image)
    {
        if (image.isNull())
            return;
        m_depthFrame = image;
        ++m_depthFrameGeneration;
    }

    const QImage& depthFrame() const
    {
        return m_depthFrame;
    }
    bool hasDepthFrame() const
    {
        return !m_depthFrame.isNull();
    }
    quint64 depthFrameGeneration() const
    {
        return m_depthFrameGeneration;
    }

    /** @return POM displacement scale in UV space [0..1]. */
    float depthScale() const
    {
        return m_depthScale;
    }
    void setDepthScale(float scale)
    {
        m_depthScale = scale;
    }

    /** @return Number of POM ray-march steps (quality vs. performance). */
    int depthSteps() const
    {
        return m_depthSteps;
    }
    void setDepthSteps(int steps)
    {
        m_depthSteps = steps;
    }

private:
    bool m_enabled = false;
    QVector3D m_focusPosition = QVector3D(0.0f, 0.05f, 0.08f); // arbitrary default near the top of the head
    QVector3D m_upHint;                                        //!< Optional orientation hint (zero = default billboard)
    float m_size = 0.06f;                                      //!< 6 cm wide by default
    float m_opacity = 1.0f;
    QImage m_frame;
    quint64 m_frameGeneration = 0;

    // Depth / topographic relief
    bool m_depthEnabled = false;
    QImage m_depthFrame;
    quint64 m_depthFrameGeneration = 0;
    float m_depthScale = 0.25f; //!< POM height scale (UV space units)
    int m_depthSteps = 32;      //!< POM ray-march steps
};

} // namespace mne::viz::qt

#endif // VIDEOOVERLAY_H
