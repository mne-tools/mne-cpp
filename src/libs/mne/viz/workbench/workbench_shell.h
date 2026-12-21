//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_shell.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WorkbenchShell: the application chrome of MNE Scan and MNE Analyze around a TileWorkspace (top bar with
 *           workflow stepper and record control, icon rail, side panel, inspector, event strip, status bar, toasts,
 *           alert centre, dialogs, command palette and welcome screen), with the descriptions it shows.
 */

#ifndef VIZ_WORKBENCH_SHELL_H
#define VIZ_WORKBENCH_SHELL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "chrome_painter.h"
#include "command_palette.h"
#include "hit_regions.h"
#include "icons.h"
#include "popup_menu.h"
#include "surface_compositor.h"
#include "tile_workspace.h"
#include "tool_registry.h"
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;
class PanelDock;
struct DockGroupSlot;

//=============================================================================================================
/**
 * @brief One step of the workflow stepper in the top bar.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct WorkflowStep
{
    /** Progress of a step. */
    enum class State
    {
        Done,     /**< Completed: a lime check. */
        Current,  /**< The step being worked on. */
        Upcoming, /**< Not reached yet. */
        Blocked   /**< Cannot be reached until an earlier step is fixed. */
    };

    std::string id;                /**< Reported as command "step.<id>". */
    std::string label;             /**< Shown name, e.g. "Devices". */
    State state = State::Upcoming; /**< Progress. */
};

//=============================================================================================================
/**
 * @brief A global health chip of the top bar, e.g. acquisition rate, head position or disk space.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct HealthIndicator
{
    std::string id;                                     /**< Reported as command "health.<id>". */
    std::string label;                                  /**< Short name, e.g. "HPI". */
    std::string value;                                  /**< Value, e.g. "4/5 coils". */
    StatusSeverity severity = StatusSeverity::Positive; /**< How healthy it is. */
    std::string tooltip;                                /**< Longer explanation. */
};

//=============================================================================================================
/**
 * @brief State of the one Record control.
 *
 * @since 3.0.0
 */
enum class RecordingState
{
    Idle,      /**< Not recording: "Record". */
    Armed,     /**< Waiting for a trigger or for checks to pass. */
    Recording, /**< Writing data, with the elapsed time. */
    Paused     /**< Writing suspended, with the elapsed time. */
};

//=============================================================================================================
/**
 * @brief An entry of the icon rail that switches the side panel.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct RailEntry
{
    std::string id;           /**< Reported as command "rail.<id>". */
    Icon icon = Icon::Layers; /**< Icon. */
    std::string label;        /**< Name shown as tooltip and under the icon. */
    int badge = 0;            /**< A count shown on the icon, 0 for none. */
    bool bottom = false;      /**< Placed at the bottom of the rail (settings, help). */
};

//=============================================================================================================
/**
 * @brief A row of an inspector section: a label and a value, optionally with a severity and a level bar.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct InspectorRow
{
    std::string label;                                 /**< Name, e.g. "Sampling rate". */
    std::string value;                                 /**< Value, e.g. "1000 Hz". */
    StatusSeverity severity = StatusSeverity::Neutral; /**< Mark before the value; Neutral for none. */
    bool mono = true;                                  /**< Whether the value is a number in tabular figures. */
    double level = -1.0;                               /**< A level bar 0..1 under the value; negative for none. */
};

//=============================================================================================================
/**
 * @brief A collapsible section of the inspector: rows, or a child client such as a FormView of generated controls.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct InspectorSection
{
    std::string id;                                         /**< Reported as command "inspector.toggle.<id>". */
    std::string title;                                      /**< Heading. */
    bool expanded = true;                                   /**< Whether its content is shown. */
    std::string chip;                                       /**< Status chip in the heading; empty for none. */
    StatusSeverity chip_severity = StatusSeverity::Neutral; /**< Severity of the chip. */
    std::vector<InspectorRow> rows;                         /**< Rows. */
    RenderSurfaceClient* client = nullptr;                  /**< Content drawn by a child client below the rows; it outlives the shell. */
    double client_height = 0.0;                             /**< Height of the child client; a client that tells its height (RenderSurfaceClient::preferred_height(), e.g. a FormView) takes that. */
};

//=============================================================================================================
/**
 * @brief When the inspector at the right of the shell is shown, unless the person keeps it closed: their close wins
 * over every mode until they open it again (WorkbenchShell describes the rule).
 *
 * @since 3.0.0
 */
enum class InspectorMode
{
    Automatic, /**< When the application asks for it: something is picked or a step shows details (the default). */
    Always,    /**< Whenever it has sections. */
    Hidden     /**< Never. */
};

//=============================================================================================================
/**
 * @param[in] mode  An inspector mode.
 *
 * @return Its name: "automatic", "always" or "hidden".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view inspector_mode_name(InspectorMode mode);

//=============================================================================================================
/**
 * @param[in] name  A name as inspector_mode_name() returns it.
 *
 * @return The mode of that name, or none.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::optional<InspectorMode> inspector_mode_from_name(std::string_view name);

//=============================================================================================================
/**
 * @brief A marker key: the key that adds an event of one type, with its name and colour.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct MarkerKey
{
    std::string key;   /**< The key, e.g. "1". */
    std::string label; /**< The event type, e.g. "Standard". */
    Color color;       /**< Colour of its markers. */
};

//=============================================================================================================
/**
 * @brief An event on the event strip.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct TimelineMarker
{
    double time = 0.0;     /**< Time in seconds. */
    std::string label;     /**< Short label, e.g. "1" or "Blink". */
    Color color;           /**< Colour. */
    bool manual = false;   /**< Added by the operator (drawn as a flag) rather than by a trigger (a tick). */
    double duration = 0.0; /**< Length in seconds, e.g. of a task block, drawn as a box from the onset; 0 for an instant. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Content of the event strip: a time window with the latest events and the marker keys.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct EventStripContent
{
    double start = 0.0;                  /**< Left edge in seconds. */
    double end = 60.0;                   /**< Right edge in seconds. */
    double now = 60.0;                   /**< Current time, drawn as a cursor. */
    std::vector<MarkerKey> keys;         /**< Marker keys, shown on the left. */
    std::vector<TimelineMarker> markers; /**< Events in the window. */
    std::string summary;                 /**< Text on the right, e.g. "214 events". */
};

//=============================================================================================================
/**
 * @brief A tick of the event strip's time axis, as event_strip_ticks() places it.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct EventStripTick
{
    double offset = 0.0; /**< Seconds from EventStripContent::now, at most 0. */
    double x = 0.0;      /**< Distance from the left edge of the axis. */
    std::string label;   /**< E.g. "-30 s"; empty for the current time and for a label without room. */
};

//=============================================================================================================
/**
 * Places the ticks of the event strip's time axis like a time axis of a plot: back from the current time in whole
 * steps, the step the shortest of 1, 2, 5, 10, 15 and 30 s, 1, 2, 5, 10, 15 and 30 min and 1 h whose labels keep a
 * gap between them. A label lies right of its tick; one that would run into its left neighbour or out of the axis
 * is left out, so narrow strips show fewer labels instead of overlapping ones.
 *
 * @param[in] strip     The time window (start, end, now).
 * @param[in] width     Width of the axis.
 * @param[in] measure   Width of a label in the font it is drawn with.
 *
 * @return The ticks inside the window, from left to right.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::vector<EventStripTick> event_strip_ticks(const EventStripContent& strip, double width,
                                                               const std::function<double(const std::string&)>& measure);

//=============================================================================================================
/**
 * @brief A field of the status bar.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct StatusItem
{
    std::string id;                                    /**< Reported as command "status.<id>". */
    std::string text;                                  /**< Text. */
    std::optional<Icon> icon;                          /**< Icon before the text. */
    StatusSeverity severity = StatusSeverity::Neutral; /**< Mark before the text; Neutral for none. */
    bool mono = false;                                 /**< Whether the text is numeric. */
    bool right = false;                                /**< Placed on the right side. */
    std::string tooltip;                               /**< Longer explanation. */
};

//=============================================================================================================
/**
 * @brief A transient notification in the bottom-right corner.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct ToastMessage
{
    std::string id;                                 /**< Identifies the toast; "toast.action.<id>" reports its action. */
    std::string title;                              /**< Headline. */
    std::string message;                            /**< One or two lines. */
    StatusSeverity severity = StatusSeverity::Info; /**< Severity. */
    std::string action_label;                       /**< Text of an action button; empty for none. */
    int duration_ms = 5000;                         /**< Time it stays; 0 until closed. */
};

//=============================================================================================================
/**
 * @brief An alarm or notice of the alert centre.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct AlertEntry
{
    std::string id;                                     /**< Identifies it; "alert.acknowledge.<id>" acknowledges it. */
    StatusSeverity priority = StatusSeverity::AlarmLow; /**< Priority (alarm levels or semantic levels). */
    std::string title;                                  /**< Headline. */
    std::string detail;                                 /**< Explanation and what to do. */
    std::string time;                                   /**< When it happened, e.g. "12:04:31". */
    bool acknowledged = false;                          /**< Whether the operator acknowledged it. */
};

//=============================================================================================================
/**
 * @brief A banner above the workspace, for what the person must see while it lasts, e.g. that an
 * agent records or that a stimulation runs, with one button, e.g. to stop it.
 *
 * @since 3.0.0
 */
struct ShellBanner
{
    std::string id;                                    /**< Identifies it; its button reports "banner.action.<id>". */
    std::string title;                                 /**< Headline, e.g. "Recording by agent". */
    std::string detail;                                /**< One line after it, e.g. the agent and the file. */
    StatusSeverity severity = StatusSeverity::Warning; /**< Its colour and icon. */
    std::string action_label;                          /**< Text of its button, e.g. "Stop"; empty for none. */
    bool destructive = true;                           /**< Whether the button stops or destroys something (a red button). */
};

//=============================================================================================================
/**
 * @brief A modal confirmation, e.g. before stopping a recording or turning off a stimulator.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct ConfirmationDialog
{
    std::string id;                                    /**< "dialog.confirm.<id>", "dialog.cancel.<id>" or "dialog.alternative.<id>" is reported. */
    std::string title;                                 /**< Headline. */
    std::string message;                               /**< Explanation. */
    StatusSeverity severity = StatusSeverity::Warning; /**< Severity: its icon and colour. */
    std::string confirm_label = "Confirm";             /**< Text of the confirming button. */
    std::string cancel_label = "Cancel";               /**< Text of the cancelling button. */
    std::string alternative_label;                     /**< Text of a third button at the left, e.g. "Save…"; empty for none. It reports "dialog.alternative.<id>". @since 3.0.0 */
    bool destructive = false;                          /**< Whether confirming destroys or stops something (red button). */
    std::string acknowledgement;                       /**< A statement to tick before confirming; empty for none. */
    std::vector<InspectorRow> details;                 /**< Facts shown in the dialog, e.g. file and duration. */
};

//=============================================================================================================
/**
 * @brief A recently used setup on the welcome screen.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct RecentSetup
{
    std::string id;                /**< Reported as command "welcome.recent.<id>". */
    std::string title;             /**< Name. */
    std::string subtitle;          /**< E.g. the device and protocol. */
    std::vector<std::string> tags; /**< Modalities, e.g. "MEG", "EEG". */
    std::string when;              /**< E.g. "Yesterday, 16:20". */
    Icon icon = Icon::Folder;      /**< Icon. */
};

//=============================================================================================================
/**
 * @brief A preset card on the welcome screen, e.g. "Replay sample data".
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct PresetCard
{
    std::string id;           /**< Reported as command "welcome.preset.<id>". */
    std::string title;        /**< Name. */
    std::string description;  /**< One or two lines. */
    Icon icon = Icon::Play;   /**< Icon. */
    bool primary = false;     /**< The suggested first action (accent). */
    std::string action_label; /**< Text of the card's button. */
};

//=============================================================================================================
/**
 * @brief The welcome screen shown while no tile is open.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
struct WelcomeContent
{
    std::string title;                                /**< Headline, e.g. "Welcome to MNE Scan". */
    std::string subtitle;                             /**< A line below it. */
    std::vector<RecentSetup> recent;                  /**< Recent setups. */
    std::vector<PresetCard> presets;                  /**< Preset cards. */
    std::string footer;                               /**< A hint at the bottom, e.g. about the palette. */
    std::string recent_title{"Recent setups"};        /**< Heading of the recent entries, e.g. "Recent sessions". @since 3.0.0 */
    std::string recent_empty{"No recent setups yet"}; /**< Shown without recent entries. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief A button of the version popover: a command the shell reports, e.g. "app.update.check".
 *
 * @since 3.0.0
 */
struct VersionAction
{
    std::string command;   /**< Reported when clicked; the popover closes. */
    std::string label;     /**< E.g. "Check for updates". */
    bool primary = false;  /**< Filled with the accent (one at most), else outlined. */
    bool external = false; /**< Opens a web page: drawn with "↗". */
};

//=============================================================================================================
/**
 * @brief The version of the application after its name in the top bar, with the channel as a badge, and the popover
 * that opens from it: the version and the build, the channel and the last update check, what is new, the update check.
 *
 * @since 3.0.0
 */
struct VersionCard
{
    std::string version{};                                      /**< After the name in the top bar, e.g. "3.0.0"; empty: neither it nor the popover. */
    std::string channel{};                                      /**< The badge, e.g. "Stable"; empty: none. */
    StatusSeverity channel_severity = StatusSeverity::Positive; /**< The badge's colour. */
    std::string title{};                                        /**< Heading of the popover, e.g. "MNE-CPP 3.0.0". */
    std::string subtitle{};                                     /**< Under it, e.g. "Stable channel · checked today, 15:02". */
    std::string notice{};                                       /**< A line in front, e.g. "MNE-CPP 3.0.1 is available"; empty: none. */
    StatusSeverity notice_severity = StatusSeverity::Info;      /**< Its mark. */
    std::vector<InspectorRow> rows{};                           /**< The build: commit, built, platform, backend. */
    std::string notes{};                                        /**< A line about what is new, e.g. "What changed in 3.0.0"; empty: no section. */
    std::vector<VersionAction> notes_actions{};                 /**< Its buttons, e.g. "What's new in 3.0.0 ↗". */
    std::vector<VersionAction> actions{};                       /**< The buttons at the foot, e.g. "Check for updates". */
};

//=============================================================================================================
/**
 * @brief The application chrome of the workbench around a TileWorkspace, drawn entirely by mne_viz.
 *
 * Top bar (brand, session identity, workflow stepper, the layout button, command search, health chips, the Record
 * control), a context bar with the options of the active tool, the tool palette at the left (the rail: tools, and at
 * its foot Help and the like), the workspace or a welcome screen, the dock of panels at the right, an event strip
 * with marker keys, a status bar, toasts, an alert centre, modal confirmations and the command palette. Every user
 * action is reported as a command id through Callbacks::command (also those of palette entries and shortcuts), so
 * the same actions are available to menus, scripts and agents. The panels, inspector sections and tiles are child
 * render-surface clients composed into one frame.
 *
 * The dock (PanelDock) holds every panel of the window, as in Photoshop: the panel of the current step ("step"), the
 * inspector ("inspector"), the panels of the rail's entries above its foot and those the application adds with
 * set_panel(). Panels are tabs of groups stacked one above the other; by default the step's group lies above the
 * inspector's, so the inspector stays in sight while a step's form is edited. A tab shows its panel ("dock.tab.<id>")
 * and closes it ("dock.close.<id>": the step's panel collapses until its step is chosen again, the inspector closes,
 * a panel of the application goes; the rail's panels stay); dragged, it goes behind another tab, into another group
 * or into a group of its own above or below one. A group collapses to its header ("dock.group.<n>"), the edge
 * between two groups shares their height, the dock's left edge its width, and the whole dock collapses to a strip of
 * the panels' icons ("panel.dock", dock_shortcut). Choosing a step shows its panel; choosing the current step again
 * collapses it. Moves of the dock are reported as "dock.arranged", tabs shown as "dock.shown", so that the owner of
 * the layout (WindowLayout) remembers the dock and undoes its moves; "dock.reset" arranges it as at first.
 *
 * The step's panel and the inspector are also toggled by "panel.side_panel" (side_panel_shortcut) and
 * "panel.inspector" (inspector_shortcut), reported as "arrange.side_panel" and "arrange.inspector", as the rows of
 * the layout popover. The layout button ("arrange.open") opens a popover with every tile of the workspace and both
 * panels, each with a show/hide toggle ("arrange.tile.<id>", "arrange.side_panel", "arrange.inspector"), the
 * inspector mode ("arrange.inspector_mode.<name>", InspectorMode) and "arrange.reset", which the shell reports for
 * the owner of the step layouts (WindowLayout) to reset. The shell carries out the others itself and reports them
 * afterwards.
 *
 * When the inspector is shown: never while the person keeps it closed (inspector_closed()); else in
 * InspectorMode::Automatic while the application asks for it (set_inspector() with open) or the person opened it,
 * in InspectorMode::Always while it has sections or is asked for, in InspectorMode::Hidden never. The person closes it
 * with its tab ("dock.close.inspector", or "inspector.close"), inspector_shortcut, the Inspector row of the layout
 * popover or set_inspector_shown(false); it then stays closed in every mode, whatever the application asks, until
 * the person opens it again (the shortcut, the Inspector row, set_inspector_shown(true)) or picks a mode in the
 * layout popover. Opening shows it at once; opened from InspectorMode::Hidden it changes to InspectorMode::Automatic.
 * While it is closed, the application putting new content into it (a title or sections other than before) marks the
 * dock's toggle with a dot (inspector_has_unseen_content()) until it is opened.
 *
 * Keys: Ctrl+K (or Cmd+K) opens the palette; side_panel_shortcut and inspector_shortcut toggle the panels and
 * dock_shortcut the dock;
 * Tab and Shift+Tab move the focus through the chrome and Return or Space activate it; a click into a view gives
 * that view the keys, Escape returns them to the chrome; the shortcuts of enabled palette entries run their
 * commands; marker keys add events while the chrome has the keys.
 *
 * @snippet ex_viz_workbench/main.cpp workbench_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT WorkbenchShell : public RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * @brief Notifications; all are optional.
     *
     * @since 3.0.0
     */
    struct Callbacks
    {
        std::function<void(const std::string& command)> command; /**< A command was triggered. */
    };

    //=========================================================================================================
    /**
     * Makes a shell around a workspace.
     *
     * @param[in] workspace     The workspace; it outlives the shell.
     * @param[in] theme         The design tokens; the workspace gets them too.
     *
     * @since 3.0.0
     */
    explicit WorkbenchShell(TileWorkspace& workspace, Theme theme = Theme::light());

    //=========================================================================================================
    /**
     * Detaches the children.
     *
     * @since 3.0.0
     */
    ~WorkbenchShell() override;

    WorkbenchShell(const WorkbenchShell&) = delete;
    WorkbenchShell& operator=(const WorkbenchShell&) = delete;

    //=========================================================================================================
    /**
     * @return The workspace.
     *
     * @since 3.0.0
     */
    TileWorkspace& workspace() const;

    //=========================================================================================================
    /**
     * Sets the design tokens of the shell and the workspace.
     *
     * @param[in] theme     The tokens.
     *
     * @since 3.0.0
     */
    void set_theme(Theme theme);

    //=========================================================================================================
    /**
     * @return The design tokens.
     *
     * @since 3.0.0
     */
    const Theme& theme() const;

    //=========================================================================================================
    /**
     * Sets the callbacks.
     *
     * @param[in] callbacks     The callbacks.
     *
     * @since 3.0.0
     */
    void set_callbacks(Callbacks callbacks);

    //=========================================================================================================
    /**
     * Sets the application's name and the session identity in the top bar.
     *
     * @param[in] application   E.g. "MNE Scan".
     * @param[in] subject       E.g. "sub-07 · M, 34 y".
     * @param[in] protocol      E.g. "Auditory oddball · run 2".
     *
     * @since 3.0.0
     */
    void set_identity(std::string application, std::string subject, std::string protocol);

    /** Side of the brand mark at the left of the top bar, in logical pixels. @since 3.0.0 */
    static constexpr double brand_mark_size = 30.0;

    //=========================================================================================================
    /**
     * Sets the application's logo in the top bar, e.g. its icon, instead of the drawn wave mark.
     *
     * @param[in] image     A square image, drawn with rounded corners at brand_mark_size; one of twice that side in
     *                      pixels is sharp at device pixel ratios 1 and 2. nullptr restores the wave mark.
     *
     * @since 3.0.0
     */
    void set_brand_image(std::shared_ptr<const Image> image);

    /** @return The application's logo in the top bar; nullptr for the drawn wave mark. @since 3.0.0 */
    [[nodiscard]] const std::shared_ptr<const Image>& brand_image() const;

    //=========================================================================================================
    /**
     * Sets the version after the application's name in the top bar and the popover it opens ("version.open"; Escape,
     * a click elsewhere or "version.close" close it; a button reports its command and closes it).
     *
     * @param[in] card  The version, its badge and the popover's content.
     *
     * @since 3.0.0
     */
    void set_version_card(VersionCard card);

    /** @return The version of the top bar and its popover. @since 3.0.0 */
    [[nodiscard]] const VersionCard& version_card() const;

    /** @param[in] open Whether the version popover is open (only with a version). @since 3.0.0 */
    void set_version_popover_open(bool open);

    /** @return Whether the version popover is open. @since 3.0.0 */
    [[nodiscard]] bool version_popover_open() const;

    //=========================================================================================================
    /**
     * Sets the workflow steps.
     *
     * @param[in] steps     The steps in order.
     *
     * @since 3.0.0
     */
    void set_steps(std::vector<WorkflowStep> steps);

    /** @return The workflow steps in order. @since 3.0.0 */
    [[nodiscard]] const std::vector<WorkflowStep>& steps() const;

    //=========================================================================================================
    /**
     * Sets the health chips.
     *
     * @param[in] indicators    The chips.
     *
     * @since 3.0.0
     */
    void set_health(std::vector<HealthIndicator> indicators);

    //=========================================================================================================
    /**
     * Sets the state of the Record control.
     *
     * @param[in] state         The state.
     * @param[in] elapsed_ms    Recorded time.
     * @param[in] detail        A line under the time, e.g. the file name; empty for none.
     *
     * @since 3.0.0
     */
    void set_recording(RecordingState state, std::int64_t elapsed_ms = 0, std::string detail = {});

    //=========================================================================================================
    /**
     * Enables or disables the Record control, e.g. before a setup and devices are chosen.
     *
     * @param[in] enabled   Whether the control can be used.
     *
     * @since 3.0.0
     */
    void set_record_enabled(bool enabled);

    //=========================================================================================================
    /**
     * Shows or hides the Record control, e.g. hidden in applications that do not record.
     *
     * @param[in] shown     Whether the top bar shows it; shown by default.
     *
     * @since 3.0.0
     */
    void set_record_shown(bool shown);

    //=========================================================================================================
    /**
     * @return The state of the Record control.
     *
     * @since 3.0.0
     */
    RecordingState recording() const;

    //=========================================================================================================
    /**
     * Sets the rail.
     *
     * @param[in] entries   The entries.
     * @param[in] active    Id of the entry whose side panel is shown; empty for none.
     *
     * @since 3.0.0
     */
    void set_rail(std::vector<RailEntry> entries, std::string active = {});

    /** @return The entries of the rail. @since 3.0.0 */
    [[nodiscard]] const std::vector<RailEntry>& rail_entries() const;

    /** @return Id of the rail entry whose side panel is shown; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::string& rail_active() const;

    //=========================================================================================================
    /**
     * @return The tools of the palette at the top of the rail, which the owner sets (ToolRegistry::set_tools()). With
     *         tools the rail is the tool palette (a button per slot; right-click, a held press or its corner opens the
     *         flyout of the slot's tools; a tool's key chooses it) and a context bar under the top bar shows the
     *         active tool, its options (ToolRegistry::options()), what it reads from the focused view
     *         (ToolTarget::tool_readout()) or why it does not work there. Every view with a ToolTarget gets the
     *         active tool.
     *
     * @since 3.0.0
     */
    [[nodiscard]] ToolRegistry& tools();

    /** @copydoc tools() */
    [[nodiscard]] const ToolRegistry& tools() const;

    //=========================================================================================================
    /**
     * @param[in] tile  A tile; empty for the focused one.
     * @param[in] tool  A tool; empty for the active one.
     *
     * @return Empty if the tool works in the tile's view, else why not. The first tool, the plain pointer, works in
     *         every view.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string tool_unavailable(const std::string& tile = {}, const std::string& tool = {}) const;

    /** The height of the context bar under the top bar, shown with tools. @since 3.0.0 */
    static constexpr double context_bar_height = 40.0;

    //=========================================================================================================
    /**
     * Shows or hides the side panel; while the person keeps it collapsed (set_side_collapsed()) a new panel waits
     * collapsed.
     *
     * @param[in] title     Its heading.
     * @param[in] client    Its content; it outlives the shell or is replaced first; nullptr closes the panel.
     * @param[in] animate   Whether it slides in.
     *
     * @since 3.0.0
     */
    void set_side_panel(std::string title, RenderSurfaceClient* client, bool animate = true);

    //=========================================================================================================
    /**
     * Sets a panel of the dock at the right with its content, e.g. the opened files or the events of an application. A
     * panel the dock does not have yet goes into its top group and shows: an entry of the rail at its foot (Help,
     * Settings) opens its panel so. The entries of the rail that are not at its foot are panels of the dock, which asks
     * for their content with the command "rail.<id>" when it first shows them.
     *
     * @param[in] id        The panel, e.g. "files"; "step" (the step's panel, set_side_panel()) and "inspector" are the
     *                      shell's own.
     * @param[in] title     The label of its tab.
     * @param[in] client    Its content; it outlives the shell or is replaced first; nullptr until it is there.
     * @param[in] icon      Its icon in its tab and in the dock's strip; the rail entry's icon for a panel of the rail.
     *
     * @since 3.0.0
     */
    void set_panel(const std::string& id, std::string title, RenderSurfaceClient* client, std::optional<Icon> icon = std::nullopt);

    /** @param[in] id A panel set with set_panel(); it leaves the dock. @since 3.0.0 */
    void remove_panel(const std::string& id);

    /** Lets go of the content of every panel of set_panel(), e.g. before the views go with their window; nobody hears of it. @since 3.0.0 */
    void clear_panels();

    //=========================================================================================================
    /**
     * Shows a panel as a click on its tab does: its tab becomes the shown one, its group opens, the dock leaves its
     * strip; the step's panel and the inspector open if the person had closed them.
     *
     * @param[in] id    A panel: "step", "inspector" or one of set_panel() or the rail.
     *
     * @return Whether the dock has it.
     *
     * @since 3.0.0
     */
    bool show_panel(const std::string& id);

    /** @return The dock: its groups, their tabs and its width. @since 3.0.0 */
    [[nodiscard]] const PanelDock& dock() const noexcept;

    //=========================================================================================================
    /**
     * Changes the dock as the person does, e.g. a panel moved into another group; the owner of the layout hears
     * "dock.arranged" (WindowLayout remembers it and can undo it).
     *
     * @param[in] change    The change; it returns whether it changed anything.
     *
     * @return Whether it changed anything.
     *
     * @since 3.0.0
     */
    bool arrange_dock(const std::function<bool(PanelDock&)>& change);

    //=========================================================================================================
    /**
     * Arranges the dock as to_json() of PanelDock described it, e.g. as the window remembered it or to undo a change;
     * nobody hears of it.
     *
     * @param[in] json  The arrangement.
     *
     * @since 3.0.0
     */
    void set_dock_arrangement(const JSONObject& json);

    /** @return The panels the dock has now (the step's only with a panel, the inspector only while shown), in group and tab order. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> dock_panels() const;

    /** @param[in] id A panel. @return The label of its tab; empty for none. @since 3.0.0 */
    [[nodiscard]] std::string panel_title(const std::string& id) const;

    /** @param[in] id A panel. @return Its icon. @since 3.0.0 */
    [[nodiscard]] Icon panel_icon(const std::string& id) const;

    /** @param[in] id A panel. @return Its content, given with set_panel() (the step's with set_side_panel()); nullptr for none. @since 3.0.0 */
    [[nodiscard]] RenderSurfaceClient* panel_client(const std::string& id) const;

    /** @param[in] id A panel. @return Whether the person sees it now: the shown tab of an open group of the open dock. @since 3.0.0 */
    [[nodiscard]] bool panel_shown(const std::string& id) const;

    //=========================================================================================================
    /**
     * @param[in] listener  Called when the panels of the dock come or go, e.g. to name them in the View menu.
     *
     * @return A handle for unsubscribe_panels().
     *
     * @since 3.0.0
     */
    int subscribe_panels(std::function<void()> listener);

    /**
     * Asks the application for the content of the panels of the rail that are in front in the dock and have none yet,
     * by reporting "rail.\<id\>" as a click on its entry did; tick() does, and the owner of the shell in its update.
     *
     * @since 3.0.0
     */
    void request_panels();

    /** @param[in] handle What subscribe_panels() returned. @since 3.0.0 */
    void unsubscribe_panels(int handle);

    //=========================================================================================================
    /**
     * Sets the inspector.
     *
     * @param[in] title     Its heading: what it shows, e.g. the name of the selected node.
     * @param[in] sections  Its sections.
     * @param[in] open      Whether it is asked for (something is picked or the step shows details); it is shown so
     *                      in InspectorMode::Automatic, InspectorMode::Always shows it with sections, Hidden never.
     *
     * @since 3.0.0
     */
    void set_inspector(std::string title, std::vector<InspectorSection> sections, bool open = true);

    //=========================================================================================================
    /**
     * @return The inspector's sections, with their expanded state.
     *
     * @since 3.0.0
     */
    const std::vector<InspectorSection>& inspector_sections() const;

    /** @return The inspector's heading. @since 3.0.0 */
    [[nodiscard]] const std::string& inspector_title() const;

    //=========================================================================================================
    /**
     * Sets when the inspector is shown; set_inspector() asks for it to be open or closed in InspectorMode::Automatic.
     *
     * @param[in] mode  The mode.
     *
     * @since 3.0.0
     */
    void set_inspector_mode(InspectorMode mode);

    /** @return When the inspector is shown. @since 3.0.0 */
    [[nodiscard]] InspectorMode inspector_mode() const;

    /** @return Whether the inspector is shown or opening. @since 3.0.0 */
    [[nodiscard]] bool inspector_shown() const;

    //=========================================================================================================
    /**
     * Closes or opens the inspector as the person does with its toggle: closed, it stays closed in every mode until
     * opened again; opened, it is shown at once (InspectorMode::Hidden changes to InspectorMode::Automatic) and the
     * dot of unseen content goes.
     *
     * @param[in] shown     Whether it is shown.
     *
     * @since 3.0.0
     */
    void set_inspector_shown(bool shown);

    /** @return Whether the person keeps the inspector closed. @since 3.0.0 */
    [[nodiscard]] bool inspector_closed() const;

    /** @return Whether the application put new content into the closed inspector: its toggle shows a dot. @since 3.0.0 */
    [[nodiscard]] bool inspector_has_unseen_content() const;

    /** The shortcut of the side panel's toggle in portable form ("Ctrl" is Cmd on macOS). @since 3.0.0 */
    static constexpr std::string_view side_panel_shortcut = "Ctrl+Alt+S";

    /** The shortcut of the inspector's toggle in portable form ("Ctrl" is Cmd on macOS). @since 3.0.0 */
    static constexpr std::string_view inspector_shortcut = "Ctrl+Alt+I";

    /** The shortcut of the dock's toggle in the title bar: the dock open or collapsed to its strip. @since 3.0.0 */
    static constexpr std::string_view dock_shortcut = "Ctrl+Alt+P";

    /** @param[in] shortcut A shortcut in portable form ("Ctrl+Alt+I"). @return It as people read it here, with the symbols of the keys on macOS. @since 3.0.0 */
    [[nodiscard]] static std::string shortcut_label(std::string_view shortcut);

    //=========================================================================================================
    /**
     * Collapses or opens the side panel; a collapsed panel keeps its content and opens again where it was, and the
     * panels the application shows next stay collapsed until the person opens one (a rail entry, the layout popover).
     *
     * @param[in] collapsed     Whether the side panel is collapsed.
     *
     * @since 3.0.0
     */
    void set_side_collapsed(bool collapsed);

    /** @return Whether the side panel is collapsed. @since 3.0.0 */
    [[nodiscard]] bool side_collapsed() const;

    /** @return Whether the application shows a side panel, collapsed or not. @since 3.0.0 */
    [[nodiscard]] bool has_side_panel() const;

    /** @return Whether the side panel is shown or opening. @since 3.0.0 */
    [[nodiscard]] bool side_panel_shown() const;

    /** @return The heading of the side panel the application shows; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::string& side_panel_title() const;

    /** @return The content of the side panel the application shows; nullptr for none. @since 3.0.0 */
    [[nodiscard]] RenderSurfaceClient* side_panel_client() const;

    //=========================================================================================================
    /**
     * Gives the View menu's entries of the panels (the commands ui.sidebar.toggle and ui.inspector.toggle, or the
     * commands of their toggles in the title bar, panel.side_panel and panel.inspector) the check mark of their panel, as the toggles in the title bar show it; the side panel's entry is disabled while the step
     * shows none. A window asks for new menus when panel_menu_state() changes.
     *
     * @param[in, out] menus    The window's menus, e.g. CommandModel::menus().
     *
     * @since 3.0.0
     */
    void mark_panel_menu_items(std::vector<MenuItemDescription>& menus) const;

    /** @return What the panels' menu entries show (mark_panel_menu_items()), as bits that change with it. @since 3.0.0 */
    [[nodiscard]] unsigned panel_menu_state() const;

    //=========================================================================================================
    /**
     * Opens or closes the layout popover of the top bar.
     *
     * @param[in] open  Whether it is shown.
     *
     * @since 3.0.0
     */
    void set_layout_popover_open(bool open);

    /** @return Whether the layout popover is open. @since 3.0.0 */
    [[nodiscard]] bool layout_popover_open() const;

    //=========================================================================================================
    /**
     * Sets the event strip; empty keys and markers hide it.
     *
     * @param[in] content   The content.
     *
     * @since 3.0.0
     */
    void set_event_strip(EventStripContent content);

    /** @return The event strip; nullptr while it is hidden. @since 3.0.0 */
    [[nodiscard]] const EventStripContent* event_strip() const;

    //=========================================================================================================
    /**
     * Sets the status bar.
     *
     * @param[in] items     The fields.
     *
     * @since 3.0.0
     */
    void set_status(std::vector<StatusItem> items);

    //=========================================================================================================
    /**
     * Sets the fields the frame keeps in the status bar beside the application's (set_status()), e.g. whether agents
     * may act; they stand on the right.
     *
     * @param[in] items     The fields.
     *
     * @since 3.0.0
     */
    void set_frame_status(std::vector<StatusItem> items);

    /** @return The fields of the status bar: the application's, then the frame's. @since 3.0.0 */
    [[nodiscard]] std::vector<StatusItem> status_items() const;

    //=========================================================================================================
    /**
     * Sets the banners above the workspace, between the rail and the dock, one above the other; the views move down
     * by their height.
     *
     * @param[in] banners   The banners; empty for none.
     *
     * @since 3.0.0
     */
    void set_banners(std::vector<ShellBanner> banners);

    /** @return The banners shown. @since 3.0.0 */
    [[nodiscard]] const std::vector<ShellBanner>& banners() const;

    //=========================================================================================================
    /**
     * Shows a toast; one with the id of a shown toast replaces it.
     *
     * @param[in] toast     The toast.
     *
     * @since 3.0.0
     */
    void show_toast(ToastMessage toast);

    //=========================================================================================================
    /**
     * Closes a toast.
     *
     * @param[in] id    The toast.
     *
     * @since 3.0.0
     */
    void dismiss_toast(const std::string& id);

    //=========================================================================================================
    /**
     * @return Ids of the shown toasts, oldest first.
     *
     * @since 3.0.0
     */
    std::vector<std::string> toasts() const;

    /** @return The titles of the shown toasts, oldest first: a toast that replaces one of the same id says something new. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> toast_titles() const;

    //=========================================================================================================
    /**
     * Sets the alerts of the alert centre.
     *
     * @param[in] alerts    The alerts.
     *
     * @since 3.0.0
     */
    void set_alerts(std::vector<AlertEntry> alerts);

    /** @return The alerts of the alert centre, as acknowledged: an application adds one to them. @since 3.0.0 */
    [[nodiscard]] const std::vector<AlertEntry>& alerts() const noexcept;

    //=========================================================================================================
    /**
     * Opens or closes the alert centre.
     *
     * @param[in] open  Whether it is shown.
     *
     * @since 3.0.0
     */
    void set_alert_centre_open(bool open);

    //=========================================================================================================
    /**
     * @return Whether the alert centre is open.
     *
     * @since 3.0.0
     */
    bool alert_centre_open() const;

    //=========================================================================================================
    /**
     * Shows a modal confirmation; it blocks all other input until confirmed or cancelled.
     *
     * @param[in] dialog    The dialog.
     *
     * @since 3.0.0
     */
    void show_dialog(ConfirmationDialog dialog);

    //=========================================================================================================
    /**
     * Closes the modal dialog without reporting anything.
     *
     * @since 3.0.0
     */
    void close_dialog();

    //=========================================================================================================
    /**
     * @return The shown dialog, or nullptr.
     *
     * @since 3.0.0
     */
    const ConfirmationDialog* dialog() const;

    //=========================================================================================================
    /**
     * @return The command palette; set its entries here.
     *
     * @since 3.0.0
     */
    CommandPalette& palette();

    //=========================================================================================================
    /**
     * Opens the command palette.
     *
     * @since 3.0.0
     */
    void open_palette();

    //=========================================================================================================
    /**
     * Sets the welcome screen shown while the workspace has no tiles.
     *
     * @param[in] content   The content; nullopt shows the workspace's own empty state.
     *
     * @since 3.0.0
     */
    void set_welcome(std::optional<WelcomeContent> content);

    //=========================================================================================================
    /**
     * Runs a command as a click on its control would: chrome commands (palette, inspector sections, alert centre)
     * are handled by the shell, all are reported through Callbacks::command.
     *
     * @param[in] command   The command id.
     *
     * @since 3.0.0
     */
    void trigger(const std::string& command);

    //=========================================================================================================
    /**
     * @param[in] command   A command id.
     *
     * @return Whether the shell handles it itself (palette, layout popover, inspector, side panel, toasts, dialogs,
     *         alerts, its rail entries); the application handles the others.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool handles(std::string_view command) const;

    //=========================================================================================================
    /**
     * Sets the shell's size without a host, e.g. for headless rendering.
     *
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @since 3.0.0
     */
    void set_view_size(double width, double height);

    //=========================================================================================================
    /**
     * @param[in] id    A region id, e.g. "record.toggle".
     *
     * @return Where the control was drawn last, for tests and automation.
     *
     * @since 3.0.0
     */
    std::optional<Rect> region_rect(const std::string& id);

    //=========================================================================================================
    /**
     * @param[in] key   A child: "workspace", "side" (the side panel's content) or "section:<id>" (an inspector
     *                  section's client), or "inspector": the inspector's scrolled area below its heading.
     *
     * @return The part of it shown, an inspector section's clipped to the inspector; none if it is not shown.
     *
     * @since 3.0.0
     */
    std::optional<Rect> child_rect(const std::string& key);

    //=========================================================================================================
    /**
     * @return Id of the chrome control with the keyboard focus, empty for none.
     *
     * @since 3.0.0
     */
    const std::string& focused_control() const;

    //=========================================================================================================
    /**
     * @return Where the workspace is shown.
     *
     * @since 3.0.0
     */
    Rect workspace_rect() const;

    void attach(RenderSurface* surface) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool handle_text_editing(const TextEditingEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    void set_text_metrics(const TextMetrics* metrics) override;
    std::string tooltip(double x, double y) const override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

private:
    struct Areas
    {
        Rect top;
        Rect context;
        Rect banner;
        Rect rail;
        Rect side;
        Rect center;
        Rect inspector;
        Rect strip;
        Rect status;
        Rect dock;
    };

    /** A panel of the dock that is not the shell's own. */
    struct Panel
    {
        std::string title;
        Icon icon = Icon::Layers;
        int badge = 0;
        RenderSurfaceClient* client = nullptr;
        bool rail = false;      // An entry of the rail above its foot: always in the dock
        bool requested = false; // Its content was asked for with "rail.<id>"
    };

    /** A drag in the dock: a tab, the edge between two groups or the dock's left edge. */
    struct DockDrag
    {
        std::string kind; // "tab", "split" or "edge"; empty for none
        std::string panel;
        int group = -1;
        Point start;
        Point at;
        bool active = false;
        double first = 0.0;  // the dock's width, or the upper group's height, at the press
        double second = 0.0; // the lower group's height at the press
    };

    struct ShownToast
    {
        ToastMessage toast;
        std::int64_t shown_ms = -1;
        double appear = 0.0;
        bool leaving = false;
        std::uint64_t revision = 0;
    };

    struct Child
    {
        RenderSurfaceClient* client = nullptr;
        std::unique_ptr<EmbeddedSurface> surface;
        Rect rect;
        RenderSurfaceSize size;
    };

    Areas areas() const;
    void invalidate(const std::string& layer);
    void invalidate_all();
    void request_update();
    void refresh_regions();
    DisplayList draw_layer(const std::string& layer, const Areas& areas);
    void report_command(const std::string& command);
    void set_child(const std::string& key, RenderSurfaceClient* client);
    Child* child_at(Point p);
    void layout_children(double ratio);
    ControlState control_state(const std::string& id, bool enabled = true) const;
    std::string layer_of(const std::string& region) const;
    const HitRegion* region_at(Point p) const;
    bool match_shortcut(const KeyEvent& event);

    DisplayList draw_top(const Rect& r);
    DisplayList draw_rail(const Rect& r);
    DisplayList draw_context(const Rect& r);
    double draw_tool_options(const ChromePainter& painter, HitRegions& regions, const ToolDescription& tool, double x, double right, double cy, bool enabled);
    void use_tool_option(const std::string& region);
    void open_tool_flyout(const std::string& tool);
    void sync_tools();
    ToolTarget* tool_target(const std::string& tile) const;
    bool handle_tool_text_key(const KeyEvent& event);
    DisplayList draw_side(const Rect& r);
    DisplayList draw_dock(const Rect& r);
    [[nodiscard]] bool panel_available(const std::string& id) const;
    [[nodiscard]] bool panel_closable(const std::string& id) const;
    [[nodiscard]] double dock_width() const;
    [[nodiscard]] std::vector<DockGroupSlot> dock_slots(const Rect& dock) const;
    void dock_changed(bool arranged);
    bool drag_dock(const PointerEvent& event);
    void finish_dock_drag(Point p);
    struct DockDrop
    {
        int group = -1;
        int index = -1;
        bool own_group = false;
        Rect mark;
    };
    [[nodiscard]] std::optional<DockDrop> dock_drop_at(Point p) const;
    void notify_panels();
    DisplayList draw_inspector(const Rect& r);
    DisplayList draw_strip(const Rect& r);
    DisplayList draw_status(const Rect& r);
    DisplayList draw_banner(const Rect& r);
    DisplayList draw_welcome(const Rect& r);
    DisplayList draw_toast(const ShownToast& toast, const Rect& layer, const Rect& card);
    DisplayList draw_alerts(const Rect& layer, const Rect& card);
    DisplayList draw_dialog(const Rect& layer, const Rect& card);
    DisplayList draw_arrange(const Rect& layer, const Rect& card);
    Rect arrange_rect() const;
    DisplayList draw_version(const Rect& layer, const Rect& card);
    Rect version_rect() const;
    bool showing_welcome() const;
    void update_inspector_target();
    void update_side_target();
    DisplayList draw_tooltip(const Rect& layer, const std::string& text) const;
    Rect toast_rect(std::size_t index) const;
    Rect alerts_rect() const;
    Rect dialog_rect() const;
    double inspector_content_height() const;

    TileWorkspace& m_workspace;
    Theme m_theme;
    Callbacks m_callbacks;
    ApproximateTextMetrics m_approximateMetrics;
    const TextMetrics* m_metrics = &m_approximateMetrics;
    SurfaceCompositor m_compositor;
    std::map<std::string, HitRegions> m_layerRegions;
    std::map<std::string, std::uint64_t> m_layerRevisions;
    HitRegions m_overlayRegions;
    HitRegions m_alertRegions;
    HitRegions m_dialogRegions;
    std::map<std::string, std::uint64_t> m_regionRevisions;
    std::map<std::string, Child> m_children;
    std::string m_pointerChild;
    std::string m_keyChild;

    std::string m_application = "MNE Scan";
    std::shared_ptr<const Image> m_brandImage;
    ApplicationIcon m_brandIcon;
    std::string m_subject;
    std::string m_protocol;
    std::vector<WorkflowStep> m_steps;
    std::vector<HealthIndicator> m_health;
    RecordingState m_recording = RecordingState::Idle;
    bool m_recordEnabled = true;
    bool m_recordShown = true;
    std::int64_t m_elapsedMs = 0;
    std::string m_recordDetail;
    std::vector<RailEntry> m_rail;
    std::string m_railActive;
    ToolRegistry m_tools;
    std::uint64_t m_toolsRevision = 1;                                         /**< Changes with the active tool, the tools and their options. */
    std::map<std::string, std::pair<ToolTarget*, std::uint64_t>> m_toolsGiven; /**< The view of each tile and the revision of the tools it has. */
    std::vector<ToolReadout> m_readout;                                        /**< What the context bar shows the active tool read. */
    std::string m_readoutTile;                                                 /**< The tile it was read from. */
    bool m_routingToolOption = false;                                          /**< An option goes to the focused view, or comes from it: not back again. */
    std::string m_toolReason;                                                  /**< Why the active tool does not work in the focused view; empty if it does. */
    PopupMenu m_menu;                                                          /**< The flyout of a tool slot or the choices of a tool option. */
    std::string m_menuOwner;                                                   /**< "flyout" or the option ("<tool>/<key>") whose choices it lists. */
    std::string m_toolText;                                                    /**< The text option being typed ("<tool>/<key>"); empty for none. */
    std::string m_toolTextValue;                                               /**< What is typed. */
    std::int64_t m_pressedSince = -1;                                          /**< When the held tool slot was pressed, for its flyout. */
    std::string m_sideTitle;
    RenderSurfaceClient* m_sideClient = nullptr;
    bool m_sideRequested = false;
    bool m_sideCollapsed = false;
    double m_sideOpen = 0.0;
    double m_sideTarget = 0.0;
    std::string m_inspectorTitle;
    std::vector<InspectorSection> m_sections;
    InspectorMode m_inspectorMode = InspectorMode::Automatic;
    bool m_inspectorRequested = false;
    bool m_inspectorClosed = false;
    bool m_inspectorUnseen = false;
    std::size_t m_inspectorContent = 0;
    double m_inspectorOpen = 0.0;
    double m_inspectorTarget = 0.0;
    bool m_arrangeOpen = false;
    HitRegions m_arrangeRegions;
    VersionCard m_version;
    bool m_versionOpen = false;
    Rect m_versionButton;
    HitRegions m_versionRegions;
    Rect m_arrangeButton;
    double m_inspectorScroll = 0.0;
    std::unique_ptr<PanelDock> m_dock; /**< The dock of panels; its header is opt-in for the consumers. */
    std::map<std::string, Panel> m_panels;
    DockDrag m_dockDrag;
    std::map<std::string, Rect> m_dockTabs; // Where each tab was drawn
    bool m_focusStep = false;               // The next panel of the step shows: a step was chosen
    std::map<int, std::function<void()>> m_panelListeners;
    int m_nextPanelListener = 1;
    std::optional<EventStripContent> m_strip;
    std::vector<StatusItem> m_status;
    std::vector<StatusItem> m_frameStatus;
    std::vector<ShellBanner> m_banners;
    std::vector<ShownToast> m_toasts;
    std::vector<AlertEntry> m_alerts;
    bool m_alertsOpen = false;
    std::optional<ConfirmationDialog> m_dialog;
    bool m_dialogAcknowledged = false;
    CommandPalette m_palette;
    std::optional<WelcomeContent> m_welcome;

    std::string m_hovered;
    std::string m_pressed;
    std::string m_focus;
    Point m_pointer;
    std::int64_t m_hoverSince = 0;
    std::string m_tooltip;
    std::int64_t m_now = 0;
    std::int64_t m_lastTick = -1;
    double m_width = 0.0;
    double m_height = 0.0;
    double m_ratio = 1.0;
    std::uint64_t m_overlayRevision = 1;
};

} // namespace mne::viz

#endif // VIZ_WORKBENCH_SHELL_H
