//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     surface_compositor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SurfaceCompositor and EmbeddedSurface: compose the frames of child render-surface clients and drawn layers
 *           into one frame.
 */

#ifndef VIZ_SURFACE_COMPOSITOR_H
#define VIZ_SURFACE_COMPOSITOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief The surface a composing client gives each child client: requests for frames and cursors go to the
 * composing client's own surface, so a child does not know that it is embedded.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT EmbeddedSurface : public RenderSurface
{
public:
    //=========================================================================================================
    /**
     * Forwards to the surface of a composing client.
     *
     * @param[in] owner     The composing client; it outlives this surface.
     *
     * @since 3.0.0
     */
    explicit EmbeddedSurface(const RenderSurfaceClient& owner);

    //=========================================================================================================
    /**
     * Forwards the request to the owner's surface and remembers it until take_update().
     *
     * @since 3.0.0
     */
    void request_update() override;

    //=========================================================================================================
    /**
     * Forwards the cursor to the owner's surface.
     *
     * @param[in] shape     The pointer shape.
     *
     * @since 3.0.0
     */
    void set_cursor(CursorShape shape) override;

    //=========================================================================================================
    /**
     * @return The owner's surface clock, or 0 without a surface.
     *
     * @since 3.0.0
     */
    std::int64_t now_ms() const override;

    //=========================================================================================================
    /**
     * Forwards the dialog to the owner's surface.
     *
     * @param[in] request   What to choose.
     * @param[in] done      Called with the chosen paths.
     *
     * @return Whether the owner's host shows dialogs.
     *
     * @since 3.0.0
     */
    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override;

    //=========================================================================================================
    /**
     * Forwards the text to the owner's surface.
     *
     * @param[in] text  UTF-8 text.
     *
     * @since 3.0.0
     */
    void set_clipboard_text(const std::string& text) override;

    //=========================================================================================================
    /**
     * @return The clipboard text of the owner's surface.
     *
     * @since 3.0.0
     */
    std::string clipboard_text() const override;

    //=========================================================================================================
    /**
     * Forwards text input to the owner's surface, with the caret moved by the child's offset.
     *
     * @param[in] active    Whether text is being edited.
     * @param[in] caret     The caret in the child's logical units.
     *
     * @since 3.0.0
     */
    void set_text_input(bool active, const Rect& caret) override;

    //=========================================================================================================
    /**
     * Sets where the child lies in the owner, so positions the child reports reach the owner's surface in its
     * units; SurfaceCompositor::add_client() keeps it up to date.
     *
     * @param[in] offset    Top left corner of the child in the owner's logical units.
     *
     * @since 3.0.0
     */
    void set_offset(const Point& offset);

    //=========================================================================================================
    /**
     * @return Whether the child asked for a frame since the last call; clears the request.
     *
     * @since 3.0.0
     */
    bool take_update();

    //=========================================================================================================
    /**
     * @return The cursor the child asked for last.
     *
     * @since 3.0.0
     */
    CursorShape cursor() const;

private:
    const RenderSurfaceClient& m_owner;
    bool m_update = true;
    CursorShape m_cursor = CursorShape::Default;
    Point m_offset; /**< The child's top left corner in the owner. */
};

//=============================================================================================================
/**
 * @brief Composes one frame from drawn layers and the frames of child clients, each in a rectangle of the target.
 *
 * Layers are display lists rasterised as textures; a layer is drawn again only when its revision or size changes.
 * The buffers, textures and pipelines of child frames are copied into the compositor's resources when their
 * revision changes; their draws get viewports and scissors inside the child's rectangle, and a child pass that
 * clears is drawn as a fill of its rectangle, so children of any kind (2-D figures, trace views, 3-D views) share one
 * target. Compositors nest: a composing client may itself be a child.
 *
 * The composed frame carries its damage (GPUFrame::damage): the rectangles of layers drawn again, of items that
 * appeared, went, moved or changed their order, and of children whose frames changed - the child's own damage when
 * it reports one, else its whole rectangle when its draws, uniforms or resource revisions differ from its last
 * frame. The first frame and frames after a change of size, pixel ratio or clear colour have no damage, so they are
 * drawn whole.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT SurfaceCompositor
{
public:
    //=========================================================================================================
    /**
     * Creates the pipeline and quad of the layers.
     *
     * @since 3.0.0
     */
    SurfaceCompositor();

    SurfaceCompositor(const SurfaceCompositor&) = delete;
    SurfaceCompositor& operator=(const SurfaceCompositor&) = delete;

    //=========================================================================================================
    /**
     * Starts a frame.
     *
     * @param[in] target    The render target.
     * @param[in] clear     Colour the frame starts with, or none to keep the target.
     *
     * @since 3.0.0
     */
    void begin(const GPUFrameTarget& target, std::optional<Color> clear);

    //=========================================================================================================
    /**
     * Adds a layer drawn by a function.
     *
     * @param[in] key           Identifies the layer across frames.
     * @param[in] rect          Its rectangle in logical units; the display list has its size.
     * @param[in] revision      Changes whenever the content changes; @p draw is called only then or when the size
     *                          or the device pixel ratio changed.
     * @param[in] draw          Draws the layer with its origin at the top left of @p rect.
     *
     * @since 3.0.0
     */
    void add_layer(std::string_view key, const Rect& rect, std::uint64_t revision, const std::function<DisplayList()>& draw);

    //=========================================================================================================
    /**
     * Fills a rectangle with a colour, blended by its opacity.
     *
     * @param[in] rect      The rectangle in logical units.
     * @param[in] color     The colour.
     *
     * @since 3.0.0
     */
    void add_fill(const Rect& rect, Color color);

    //=========================================================================================================
    /**
     * Embeds the next frame of a child client.
     *
     * @param[in] client    The child; call forget() before it is destroyed.
     * @param[in] rect      Its rectangle in logical units; the child was resized to it.
     *
     * @since 3.0.0
     */
    void add_client(RenderSurfaceClient& client, const Rect& rect);

    //=========================================================================================================
    /**
     * Embeds the next frame of a child client of which only a part is shown, e.g. a child scrolled partly out of
     * a panel: the child draws at its full size and the compositor keeps what lies inside @p clip.
     *
     * @param[in] client    The child; call forget() before it is destroyed.
     * @param[in] rect      Its rectangle in logical units; the child was resized to it.
     * @param[in] clip      The part of the target the child may draw into, in logical units.
     *
     * @since 3.0.0
     */
    void add_client(RenderSurfaceClient& client, const Rect& rect, const Rect& clip);

    //=========================================================================================================
    /**
     * @return The frame composed since begin().
     *
     * @since 3.0.0
     */
    GPUFrame finish();

    //=========================================================================================================
    /**
     * @return The resources the composed frames refer to.
     *
     * @since 3.0.0
     */
    const GPUResources& resources() const;

    //=========================================================================================================
    /**
     * Releases the copies of a child's resources.
     *
     * @param[in] client    The child.
     *
     * @since 3.0.0
     */
    void forget(const RenderSurfaceClient& client);

    //=========================================================================================================
    /**
     * Releases a layer.
     *
     * @param[in] key   The layer's key.
     *
     * @since 3.0.0
     */
    void forget_layer(std::string_view key);

    //=========================================================================================================
    /**
     * Marks a rectangle of the next composed frame as changed, e.g. for content the compositor cannot see change.
     *
     * @param[in] rect      The rectangle in logical units.
     *
     * @since 3.0.0
     */
    void add_damage_rect(const Rect& rect);

    //=========================================================================================================
    /**
     * @return How many layers were drawn again since the compositor was made, for tests and measurements.
     *
     * @since 3.0.0
     */
    std::uint64_t layer_draws() const;

    //=========================================================================================================
    /**
     * @param[in] rect      A rectangle in logical units.
     * @param[in] ratio     Device pixels per logical unit.
     *
     * @return The device pixels the rectangle covers, rounded to whole pixels.
     *
     * @since 3.0.0
     */
    static GPURect pixel_rect(const Rect& rect, double ratio);

private:
    struct Layer
    {
        GpuHandle texture = 0;
        std::uint64_t revision = 0;
        int pixel_width = 0;
        int pixel_height = 0;
    };

    struct Copy
    {
        GpuHandle handle = 0;
        std::uint64_t revision = 0;
    };

    /** Something drawn in a frame, compared with the last frame for the damage. */
    struct Item
    {
        std::string id;               /**< "L" + layer key, "F" + colour and occurrence, "C" + client. */
        GPURect rect;                 /**< Pixels it covers. */
        std::vector<GPURect> changed; /**< Pixels that changed although it stayed. */
    };

    GpuHandle copy_of(const RenderSurfaceClient& client, const GPUResources& source, GpuHandle handle);
    void quad(GpuHandle texture, const GPURect& viewport);
    void fill_quad(const GPURect& pixels, Color color);
    std::vector<std::uint64_t> signature(const GPUFrame& frame, const GPUResources& source, const GPURect& area) const;
    std::optional<std::vector<GPURect>> frame_damage() const;

    GPUResources m_resources;
    GpuHandle m_pipeline = 0;
    GpuHandle m_quad = 0;
    GPUFrameTarget m_target;
    GPUFrame m_frame;
    std::map<std::string, Layer, std::less<>> m_layers;
    std::map<std::pair<const RenderSurfaceClient*, GpuHandle>, Copy> m_copies;
    std::map<std::uint32_t, GpuHandle> m_fills;
    std::uint64_t m_layerDraws = 0;
    std::vector<Item> m_items;                                                     /**< Items of the frame being composed. */
    std::vector<Item> m_previousItems;                                             /**< Items of the last frame. */
    std::vector<GPURect> m_extraDamage;                                            /**< From add_damage_rect(). */
    std::map<const RenderSurfaceClient*, std::vector<std::uint64_t>> m_signatures; /**< Last frame of each child without damage. */
    std::optional<GPUFrameTarget> m_previousTarget;                                /**< Target of the last frame. */
    std::optional<Color> m_clear;                                                  /**< Clear colour of the frame. */
    std::optional<Color> m_previousClear;                                          /**< Clear colour of the last frame. */
    bool m_composed = false;                                                       /**< Whether a frame was finished before. */
};

} // namespace mne::viz

#endif // VIZ_SURFACE_COMPOSITOR_H
