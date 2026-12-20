//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     icons.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Icon: the vector icon set of the workbench, drawn as stroked paths into a Canvas.
 */

#ifndef VIZ_ICONS_H
#define VIZ_ICONS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/geometry.h>
#include <mne/viz/figures/style.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;

//=============================================================================================================
/**
 * @brief The icons of the workbench: stroke icons on a 24-unit grid with round caps and joins, drawn in any colour
 * and size, so they stay sharp at every device pixel ratio.
 *
 * @since 3.0.0
 */
enum class Icon
{
    Record,          /**< A filled dot: start recording. */
    Stop,            /**< A filled square. */
    Pause,           /**< Two bars. */
    Play,            /**< A triangle. */
    Plus,            /**< Add. */
    Minus,           /**< Remove, zoom out. */
    Close,           /**< A cross. */
    Check,           /**< A tick. */
    ChevronDown,     /**< Opens a menu or section. */
    ChevronUp,       /**< Closes a section. */
    ChevronLeft,     /**< Back. */
    ChevronRight,    /**< Forward, a collapsed section. */
    Maximize,        /**< Enlarge a tile to the whole workspace. */
    Restore,         /**< Shrink a maximised tile back. */
    Detach,          /**< Move a tile into a window of its own. */
    Dock,            /**< Bring a detached tile back. */
    More,            /**< Three dots: the overflow menu. */
    Search,          /**< A magnifier. */
    Sliders,         /**< Settings and parameters. */
    Activity,        /**< A pulse line: live signals. */
    Wave,            /**< A sine: traces, signals. */
    Plug,            /**< A device, a source. */
    Layers,          /**< Stacked views. */
    Pipeline,        /**< Connected processing steps. */
    Bell,            /**< Alerts. */
    AlertTriangle,   /**< A warning. */
    AlertOctagon,    /**< A high-priority alarm. */
    Info,            /**< Information. */
    CheckCircle,     /**< Ready, passed. */
    User,            /**< The subject. */
    Folder,          /**< A project, a file. */
    Clock,           /**< Time, history. */
    Flag,            /**< An event marker. */
    Magnet,          /**< MRI. */
    Head,            /**< Head position, HPI. */
    Grid,            /**< A layout of tiles. */
    SplitHorizontal, /**< Split side by side. */
    SplitVertical,   /**< Split one above the other. */
    Notes,           /**< Notes, a document. */
    Protocol,        /**< A protocol checklist. */
    Command,         /**< The command key: the palette. */
    Sun,             /**< The light theme. */
    Moon,            /**< The dark theme. */
    Eye,             /**< Visible. */
    Filter,          /**< A filter. */
    Zap,             /**< Stimulation, a trigger. */
    Signal,          /**< Signal quality bars. */
    Target,          /**< A coil, an optode, a target. */
    Refresh,         /**< Again, reconnect. */
    Download,        /**< Save, export. */
    Keyboard,        /**< Shortcuts. */
    Home,            /**< The welcome screen. */
    Cube,            /**< A volume. */
    Image,           /**< An image frame. */
    Droplet,         /**< Haemoglobin, fNIRS. */
    Ultrasound,      /**< Functional ultrasound. */
    Bookmark,        /**< A preset. */
    Trash,           /**< Delete. */
    Grip,            /**< A drag handle. */
    Help,            /**< Help. */
    Lock,            /**< A safety-critical, locked action. */
    Topomap,         /**< A head seen from above: topographies. */
    Database,        /**< Sources, recordings. */
    Sparkle,         /**< Something new, an agent. */
    Monitor,         /**< A display, a window. */
    Brain,           /**< The cortex: source estimates. @since 3.0.0 */
    EyeOff,          /**< Hidden; hide. @since 3.0.0 */
    Panels,          /**< The window's layout: side panel, views and inspector. @since 3.0.0 */
    PanelLeft,       /**< The side panel at the left. @since 3.0.0 */
    PanelRight,      /**< The inspector at the right. @since 3.0.0 */
    Pointer,         /**< An arrow pointer: the navigation tool. @since 3.0.0 */
    ZoomIn,          /**< A magnifier with a plus: the zoom tool. @since 3.0.0 */
    Span,            /**< A span between two bars: selecting a time span. @since 3.0.0 */
    Ruler,           /**< A ruler: measuring. @since 3.0.0 */
    Tag,             /**< A label tag: annotating. @since 3.0.0 */
    ChannelBad,      /**< A trace crossed out: marking channels or spans bad. @since 3.0.0 */
    Crosshair,       /**< A crosshair: probing or picking a point. @since 3.0.0 */
    Move,            /**< Four arrows: panning. @since 3.0.0 */
    Orbit,           /**< An orbit around a point: rotating a 3D view. @since 3.0.0 */
    Lasso,           /**< A lasso: drawing a region. @since 3.0.0 */
    Pin,             /**< A map pin: placing a fiducial or an electrode. @since 3.0.0 */
    Slice            /**< A plane through a volume: clipping. @since 3.0.0 */
};

//=============================================================================================================
/**
 * Draws an icon.
 *
 * @param[in] canvas        The canvas; its pen, brush and antialiasing are kept.
 * @param[in] icon          The icon.
 * @param[in] box           Square the 24-unit grid is mapped to.
 * @param[in] color         Colour of strokes and fills.
 * @param[in] stroke_width  Width of the strokes in logical units; 0 scales 2 units of the grid with @p box.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT void draw_icon(Canvas& canvas, Icon icon, const Rect& box, Color color, double stroke_width = 0.0);

//=============================================================================================================
/**
 * @param[in] icon  An icon.
 *
 * @return Its name in snake case, e.g. "chevron_down", as used in JSON and command descriptions.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view icon_name(Icon icon);

//=============================================================================================================
/**
 * @param[in] name  A name as returned by icon_name().
 *
 * @return The icon of that name, or none.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::optional<Icon> icon_from_name(std::string_view name);

} // namespace mne::viz

#endif // VIZ_ICONS_H
