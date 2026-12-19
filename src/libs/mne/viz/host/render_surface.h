//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     render_surface.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    RenderSurface and RenderSurfaceClient connect a view of mne_viz to the window of a backend.
 *
 * A backend hosts a view in a window: it measures the window, translates its input to the events of
 * views/input_event.h, asks the view for a GPUFrame and executes it with its renderer. The view in turn asks the
 * host for a clock, a redraw and a pointer shape. RenderSurface is the host's side of that contract, RenderSurfaceClient the
 * view's, so any view runs in any backend (Qt, SDL, ...) without knowing which.
 */

#ifndef VIZ_RENDER_SURFACE_H
#define VIZ_RENDER_SURFACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/geometry.h>
#include "../gpu/gpu_frame.h"
#include "../views/input_event.h"
#include "../viz_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class SettingsForm;
class TextMetrics;

//=============================================================================================================
/**
 * @brief A filter of a file dialog: a name and the file name extensions it shows.
 *
 * @since 3.0.0
 */
struct FileDialogFilter
{
    std::string name;    /**< Shown name, e.g. "FIFF files". */
    std::string pattern; /**< Extensions without dots, separated by semicolons, e.g. "fif;fiff"; "*" for all. */
};

//=============================================================================================================
/**
 * @brief What a view asks of the host's native file dialog.
 *
 * @since 3.0.0
 */
struct FileDialogRequest
{
    /** What the dialog chooses. */
    enum class Kind
    {
        Open,  /**< Existing files. */
        Save,  /**< A file to write. */
        Folder /**< A folder. */
    };

    Kind kind = Kind::Open;                /**< What the dialog chooses. */
    std::string title;                     /**< Title of the dialog; empty for the host's default. */
    std::vector<FileDialogFilter> filters; /**< Filters; empty for all files. */
    std::string location;                  /**< Folder or file the dialog starts at; empty for the host's choice. */
    bool many = false;                     /**< Whether several files may be chosen (Kind::Open). */
};

/** Called with the chosen paths in UTF-8, none when the dialog was cancelled or failed. */
using FileDialogCallback = std::function<void(const std::vector<std::string>& paths)>;

//=============================================================================================================
/**
 * @brief Size of a surface in logical units and in pixels.
 *
 * @since 3.0.0
 */
struct RenderSurfaceSize
{
    int width = 0;                   /**< Width in logical units, the unit of the input events. */
    int height = 0;                  /**< Height in logical units. */
    int pixel_width = 0;             /**< Width in pixels. */
    int pixel_height = 0;            /**< Height in pixels. */
    double device_pixel_ratio = 1.0; /**< Pixels per logical unit. */
};

//=============================================================================================================
/**
 * @brief The host's side: what a view may ask of the window it is shown in.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT RenderSurface
{
public:
    //=========================================================================================================
    /**
     * Destroys the surface.
     *
     * @since 3.0.0
     */
    virtual ~RenderSurface();

    //=========================================================================================================
    /**
     * Asks for a new frame; the host calls RenderSurfaceClient::frame() soon, at most once per display refresh.
     *
     * @since 3.0.0
     */
    virtual void request_update() = 0;

    //=========================================================================================================
    /**
     * Shows another pointer shape over the surface.
     *
     * @param[in] shape     The pointer shape.
     *
     * @since 3.0.0
     */
    virtual void set_cursor(CursorShape shape);

    //=========================================================================================================
    /**
     * @return Milliseconds of a monotonic clock, the time base of the input events and animations.
     *
     * @since 3.0.0
     */
    virtual std::int64_t now_ms() const = 0;

    //=========================================================================================================
    /**
     * Shows the host's native file dialog without blocking.
     *
     * @param[in] request   What to choose.
     * @param[in] done      Called once on the thread that draws the client, with the chosen paths.
     *
     * @return Whether the host shows dialogs; false (the default) when @p done is never called.
     *
     * @since 3.0.0
     */
    virtual bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done);

    //=========================================================================================================
    /**
     * Puts text on the system clipboard; the default does nothing.
     *
     * @param[in] text  UTF-8 text.
     *
     * @since 3.0.0
     */
    virtual void set_clipboard_text(const std::string& text);

    //=========================================================================================================
    /**
     * @return The text on the system clipboard in UTF-8; empty when there is none (the default).
     *
     * @since 3.0.0
     */
    virtual std::string clipboard_text() const;

    //=========================================================================================================
    /**
     * Tells the host whether a text field has the focus, so it turns on its input methods (IME, on-screen
     * keyboards) and places their candidate window at the caret; the default does nothing.
     *
     * @param[in] active    Whether text is being edited.
     * @param[in] caret     The caret (or the field) in logical units of the surface.
     *
     * @since 3.0.0
     */
    virtual void set_text_input(bool active, const Rect& caret);
};

//=============================================================================================================
/**
 * @brief The view's side: what a host drives.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * Destroys the client.
     *
     * @since 3.0.0
     */
    virtual ~RenderSurfaceClient();

    //=========================================================================================================
    /**
     * Connects the client to the surface that shows it, or disconnects it with nullptr.
     *
     * @param[in] surface   The host's surface; it outlives the connection.
     *
     * @since 3.0.0
     */
    virtual void attach(RenderSurface* surface);

    //=========================================================================================================
    /**
     * @return The surface the client is shown in, or nullptr.
     *
     * @since 3.0.0
     */
    RenderSurface* surface() const
    {
        return m_surface;
    }

    //=========================================================================================================
    /**
     * The surface changed its size.
     *
     * @param[in] size  The new size.
     *
     * @since 3.0.0
     */
    virtual void resize(const RenderSurfaceSize& size);

    //=========================================================================================================
    /**
     * A pointer pressed, moved, released or double-clicked over the surface.
     *
     * @param[in] event     The pointer event.
     *
     * @return Whether the client used the event.
     *
     * @since 3.0.0
     */
    virtual bool handle_pointer(const PointerEvent& event);

    //=========================================================================================================
    /**
     * The wheel turned or the touchpad scrolled over the surface.
     *
     * @param[in] event     The wheel event.
     *
     * @return Whether the client used the event.
     *
     * @since 3.0.0
     */
    virtual bool handle_wheel(const WheelEvent& event);

    //=========================================================================================================
    /**
     * A key was pressed while the surface had the focus.
     *
     * @param[in] event     The key event.
     *
     * @return Whether the client used the event.
     *
     * @since 3.0.0
     */
    virtual bool handle_key(const KeyEvent& event);

    //=========================================================================================================
    /**
     * Text is being composed with an input method; the default ignores it.
     *
     * @param[in] event     The composition.
     *
     * @return Whether the client used the event.
     *
     * @since 3.0.0
     */
    virtual bool handle_text_editing(const TextEditingEvent& event);

    //=========================================================================================================
    /**
     * Advances animations before a frame.
     *
     * @param[in] now_ms    The surface's clock.
     *
     * @return Whether an animation still runs, so the host should draw another frame.
     *
     * @since 3.0.0
     */
    virtual bool tick(std::int64_t now_ms);

    //=========================================================================================================
    /**
     * Sets the metrics of the font the host draws text with, so the client lays out text as it is drawn.
     *
     * @param[in] metrics   Metrics that outlive the client or are replaced first; nullptr restores the client's
     *                      own metrics. The default ignores them.
     *
     * @since 3.0.0
     */
    virtual void set_text_metrics(const TextMetrics* metrics);

    /** Tells the client which part of it its owner shows, in its logical units, e.g. of a form taller than the panel that shows it; the default ignores it. @param[in] visible The part shown. @since 3.0.0 */
    virtual void set_visible_rect(const Rect& visible);

    //=========================================================================================================
    /**
     * Describes what lies under the pointer, for a host that shows tooltips.
     *
     * @param[in] x     Horizontal position in logical units.
     * @param[in] y     Vertical position in logical units.
     *
     * @return Plain text with line breaks, empty for no tooltip (the default).
     *
     * @since 3.0.0
     */
    virtual std::string tooltip(double x, double y) const;

    //=========================================================================================================
    /**
     * @return The form of generated controls the client shows (a FormView, a PanelView), so ui.controls.list and
     *         ui.controls.set reach its fields as the person does; nullptr for none (the default).
     *
     * @since 3.0.0
     */
    virtual SettingsForm* settings_form();

    //=========================================================================================================
    /**
     * The height the client's content takes at a width, for an owner that lays it out at its full height, e.g. an
     * inspector section, which has a fixed layout and does not scroll by itself.
     *
     * @param[in] width     The width it is given, in logical units.
     *
     * @return The height in logical units; 0 if the client takes the height it is given (the default).
     *
     * @since 3.0.0
     */
    virtual double preferred_height(double width);

    //=========================================================================================================
    /**
     * Describes the next frame.
     *
     * @param[in] target    Pixel size and clip-space correction of the host's render target.
     *
     * @return The frame, referring to resources().
     *
     * @since 3.0.0
     */
    virtual GPUFrame frame(const GPUFrameTarget& target) = 0;

    //=========================================================================================================
    /**
     * @return Buffers, textures and pipelines the frames refer to.
     *
     * @since 3.0.0
     */
    virtual const GPUResources& resources() const = 0;

private:
    RenderSurface* m_surface = nullptr;
};

} // namespace mne::viz

#endif // VIZ_RENDER_SURFACE_H
