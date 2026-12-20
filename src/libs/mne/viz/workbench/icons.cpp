//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     icons.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the icon set: path data on a 24-unit grid and a small reader of SVG path syntax.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "icons.h"
#include <mne/viz/figures/canvas.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

/** An icon: strokes and fills in SVG path syntax on a 24 x 24 grid (own drawings). */
struct IconData
{
    Icon icon;
    std::string_view name;
    std::string_view stroke;
    std::string_view fill;
};

constexpr std::string_view kFrame = "M5.5 4h13A1.5 1.5 0 0 1 20 5.5v13a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18.5v-13A1.5 1.5 0 0 1 5.5 4z";

constexpr std::array kIcons = {
    IconData{Icon::Record, "record", "", "M12 5.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 1 0 0-13z"},
    IconData{Icon::Stop, "stop", "", "M8 6h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2z"},
    IconData{Icon::Pause, "pause", "M9 5.5v13M15 5.5v13", ""},
    IconData{Icon::Play, "play", "M7.5 5v14l11.5-7z", ""},
    IconData{Icon::Plus, "plus", "M12 5v14M5 12h14", ""},
    IconData{Icon::Minus, "minus", "M5 12h14", ""},
    IconData{Icon::Close, "close", "M6.5 6.5l11 11M17.5 6.5l-11 11", ""},
    IconData{Icon::Check, "check", "M5 12.5l4.5 4.5L19 7.5", ""},
    IconData{Icon::ChevronDown, "chevron_down", "M6 9l6 6 6-6", ""},
    IconData{Icon::ChevronUp, "chevron_up", "M6 15l6-6 6 6", ""},
    IconData{Icon::ChevronLeft, "chevron_left", "M15 6l-6 6 6 6", ""},
    IconData{Icon::ChevronRight, "chevron_right", "M9 6l6 6-6 6", ""},
    IconData{Icon::Maximize, "maximize", "M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5", ""},
    IconData{Icon::Restore, "restore", "M9 4v5H4M15 4v5h5M20 15h-5v5M4 15h5v5", ""},
    IconData{Icon::Detach, "detach", "M14 4h6v6M20 4l-8.5 8.5M18 13.5V18a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h4.5", ""},
    IconData{Icon::Dock, "dock", "M6 4h12a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2zM15 9l-5.5 5.5M9 10.5v4.5h4.5", ""},
    IconData{Icon::More, "more", "",
             "M6 10.4a1.6 1.6 0 1 0 0 3.2a1.6 1.6 0 1 0 0-3.2zM12 10.4a1.6 1.6 0 1 0 0 3.2a1.6 1.6 0 1 0 0-3.2zM18 10.4a1.6 1.6 0 1 0 0 "
             "3.2a1.6 1.6 0 1 0 0-3.2z"},
    IconData{Icon::Search, "search", "M18 11a7 7 0 1 1-14 0a7 7 0 1 1 14 0zM16 16l4.5 4.5", ""},
    IconData{Icon::Sliders, "sliders", "M4 7h9M17 7h3M15 4.5v5M4 17h3M11 17h9M9 14.5v5", ""},
    IconData{Icon::Activity, "activity", "M3 12h4l2.5-6.5 5 13 2.5-6.5h4", ""},
    IconData{Icon::Wave, "wave", "M2 12c1.75-4.5 3.25-4.5 5 0s3.25 4.5 5 0 3.25-4.5 5 0 3.25 4.5 5 0", ""},
    IconData{Icon::Plug, "plug", "M9 3v5M15 3v5M6.5 8h11v3a5.5 5.5 0 0 1-11 0zM12 16.5V21", ""},
    IconData{Icon::Layers, "layers", "M12 3.5l8.5 4.5L12 12.5 3.5 8zM3.5 12l8.5 4.5 8.5-4.5M3.5 16l8.5 4.5 8.5-4.5", ""},
    IconData{Icon::Pipeline, "pipeline", "M4 4h6v6H4zM14 14h6v6h-6zM7 10v4a3 3 0 0 0 3 3h4", ""},
    IconData{Icon::Bell, "bell", "M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 1.5h-15zM10 20.5a2 2 0 0 0 4 0", ""},
    IconData{Icon::AlertTriangle, "alert_triangle", "M10.3 4.2a2 2 0 0 1 3.4 0l7.6 13.3a2 2 0 0 1-1.7 3H4.4a2 2 0 0 1-1.7-3zM12 9.5v4.5M12 17.25v.01", ""},
    IconData{Icon::AlertOctagon, "alert_octagon", "M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.8V8.2zM12 8v5M12 16.25v.01", ""},
    IconData{Icon::Info, "info", "M21 12a9 9 0 1 1-18 0a9 9 0 1 1 18 0zM12 11.5v5M12 7.75v.01", ""},
    IconData{Icon::CheckCircle, "check_circle", "M21 12a9 9 0 1 1-18 0a9 9 0 1 1 18 0zM8 12.2l2.8 2.8L16 9.5", ""},
    IconData{Icon::User, "user", "M16 8a4 4 0 1 1-8 0a4 4 0 1 1 8 0zM4.5 20.5a7.5 7.5 0 0 1 15 0", ""},
    IconData{Icon::Folder, "folder", "M3.5 7a2 2 0 0 1 2-2h3.6l2 2.2h7.4a2 2 0 0 1 2 2V17a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z", ""},
    IconData{Icon::Clock, "clock", "M21 12a9 9 0 1 1-18 0a9 9 0 1 1 18 0zM12 7v5l3.2 2", ""},
    IconData{Icon::Flag, "flag", "M5.5 21V4M5.5 4.5h11l-2.2 4 2.2 4h-11", ""},
    IconData{Icon::Magnet, "magnet", "M5 4h4v8a3 3 0 0 0 6 0V4h4v8a7 7 0 0 1-14 0zM5 8h4M15 8h4", ""},
    IconData{Icon::Head, "head",
             "M8 21v-3.5A7.5 7.5 0 0 1 4.5 11A7.5 7.5 0 0 1 12 3.5a7 7 0 0 1 7 6.8l1.6 2.6a0.6 0.6 0 0 1-0.4 0.9H19v2.7a1.5 1.5 0 0 "
             "1-1.5 1.5H15V21",
             ""},
    IconData{Icon::Grid, "grid", "M5.5 4h13A1.5 1.5 0 0 1 20 5.5v13a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18.5v-13A1.5 1.5 0 0 1 5.5 4zM4 12h16M12 4v16", ""},
    IconData{Icon::SplitHorizontal, "split_horizontal", "", ""},
    IconData{Icon::SplitVertical, "split_vertical", "", ""},
    IconData{Icon::Notes, "notes", "M7 3h7l4.5 4.5V19a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM14 3v4.5h4.5M8.5 12.5h7M8.5 16.5h7", ""},
    IconData{Icon::Protocol, "protocol",
             "M9 3.5h6v3H9zM7.5 5H7a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V7a2 2 0 0 0-2-2h-0.5M9 12l1.5 1.5L14 10M9 17h6", ""},
    IconData{Icon::Command, "command",
             "M9 9V6.5A2.5 2.5 0 1 0 6.5 9H9zM15 9V6.5A2.5 2.5 0 1 1 17.5 9H15zM9 15v2.5A2.5 2.5 0 1 1 6.5 15H9zM15 15v2.5A2.5 2.5 0 1 0 "
             "17.5 15H15zM9 9h6v6H9z",
             ""},
    IconData{Icon::Sun, "sun",
             "M16 12a4 4 0 1 1-8 0a4 4 0 1 1 8 0zM12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 "
             "18.7l1.4-1.4M17.3 6.7l1.4-1.4",
             ""},
    IconData{Icon::Moon, "moon", "M20 14.5A8.5 8.5 0 1 1 9.5 4a6.8 6.8 0 0 0 10.5 10.5z", ""},
    IconData{Icon::Eye, "eye", "M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12zM15 12a3 3 0 1 1-6 0a3 3 0 1 1 6 0z", ""},
    IconData{Icon::Filter, "filter", "M3.5 5h17l-6.5 7.8V19l-4 2v-8.2z", ""},
    IconData{Icon::Zap, "zap", "M13 2.5L4.5 13.5H11l-1 8 8.5-11H12z", ""},
    IconData{Icon::Signal, "signal", "M5 19v-3M10 19v-7M15 19V8M20 19V4", ""},
    IconData{Icon::Target, "target", "M20 12a8 8 0 1 1-16 0a8 8 0 1 1 16 0zM15 12a3 3 0 1 1-6 0a3 3 0 1 1 6 0zM12 1.5v3M12 19.5v3M1.5 12h3M19.5 12h3", ""},
    IconData{Icon::Refresh, "refresh", "M20 11a8 8 0 0 0-14.5-4.5L3.5 8.5M3.5 4v4.5H8M4 13a8 8 0 0 0 14.5 4.5l2-2M20.5 20v-4.5H16", ""},
    IconData{Icon::Download, "download", "M12 4v11M7 10.5l5 5 5-5M5 20h14", ""},
    IconData{Icon::Keyboard, "keyboard",
             "M4.5 6h15A1.5 1.5 0 0 1 21 7.5v9a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 16.5v-9A1.5 1.5 0 0 1 4.5 6zM7 10v.01M10.5 "
             "10v.01M14 10v.01M17.5 10v.01M8 14.5h8",
             ""},
    IconData{Icon::Home, "home", "M4 10.5L12 4l8 6.5V19a1 1 0 0 1-1 1h-4.5v-6h-5v6H5a1 1 0 0 1-1-1z", ""},
    IconData{Icon::Cube, "cube", "M12 3l8 4.5v9L12 21l-8-4.5v-9zM12 12l8-4.5M12 12v9M12 12L4 7.5", ""},
    IconData{Icon::Image, "image",
             "M5.5 4.5h13A1.5 1.5 0 0 1 20 6v12a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18V6a1.5 1.5 0 0 1 1.5-1.5zM4 16l4.5-4.5 4 4 "
             "3-3L20 17M15.5 9v.01",
             ""},
    IconData{Icon::Droplet, "droplet", "M12 3.5s6 6.3 6 10.5a6 6 0 0 1-12 0c0-4.2 6-10.5 6-10.5z", ""},
    IconData{Icon::Ultrasound, "ultrasound", "M12 20.5L5.2 8.7a13 13 0 0 1 13.6 0zM8.5 12.5a7 7 0 0 1 7 0M10.3 16a3.5 3.5 0 0 1 3.4 0", ""},
    IconData{Icon::Bookmark, "bookmark", "M6.5 3.5h11v17l-5.5-4-5.5 4z", ""},
    IconData{Icon::Trash, "trash", "M4 7h16M10 11v6M14 11v6M6 7l1 12.5a1.5 1.5 0 0 0 1.5 1.5h7a1.5 1.5 0 0 0 1.5-1.5L18 7M9 7V4.5h6V7", ""},
    IconData{Icon::Grip, "grip", "",
             "M9 4.7a1.3 1.3 0 1 0 0 2.6a1.3 1.3 0 1 0 0-2.6zM15 4.7a1.3 1.3 0 1 0 0 2.6a1.3 1.3 0 1 0 0-2.6zM9 10.7a1.3 1.3 0 1 0 0 "
             "2.6a1.3 1.3 0 1 0 0-2.6zM15 10.7a1.3 1.3 0 1 0 0 2.6a1.3 1.3 0 1 0 0-2.6zM9 16.7a1.3 1.3 0 1 0 0 2.6a1.3 1.3 0 1 0 0-2.6zM15 "
             "16.7a1.3 1.3 0 1 0 0 2.6a1.3 1.3 0 1 0 0-2.6z"},
    IconData{Icon::Help, "help", "M21 12a9 9 0 1 1-18 0a9 9 0 1 1 18 0zM9.5 9.5a2.5 2.5 0 1 1 3.6 2.2c-0.7 0.4-1.1 1-1.1 1.8v0.5M12 17v.01", ""},
    IconData{Icon::Lock, "lock",
             "M6.5 11h11a1.5 1.5 0 0 1 1.5 1.5v6a1.5 1.5 0 0 1-1.5 1.5h-11A1.5 1.5 0 0 1 5 18.5v-6A1.5 1.5 0 0 1 6.5 11zM8 11V8a4 4 0 0 "
             "1 8 0v3",
             ""},
    IconData{Icon::Topomap, "topomap", "M19.5 13a7.5 7.5 0 1 1-15 0a7.5 7.5 0 1 1 15 0zM10 5.8L12 3l2 2.8M9 11v.01M15 11v.01M12 14v.01M9 17v.01M15 17v.01", ""},
    IconData{Icon::Database, "database",
             "M19 6c0 1.4-3.1 2.5-7 2.5S5 7.4 5 6s3.1-2.5 7-2.5 7 1.1 7 2.5zM5 6v12c0 1.4 3.1 2.5 7 2.5s7-1.1 7-2.5V6M5 12c0 1.4 3.1 2.5 "
             "7 2.5s7-1.1 7-2.5",
             ""},
    IconData{Icon::Sparkle, "sparkle", "M12 3l1.8 5.2L19 10l-5.2 1.8L12 17l-1.8-5.2L5 10l5.2-1.8zM18.5 15.5l0.8 2.2 2.2 0.8-2.2 0.8-0.8 2.2-0.8-2.2-2.2-0.8 2.2-0.8z", ""},
    IconData{Icon::Monitor, "monitor",
             "M4.5 4.5h15A1.5 1.5 0 0 1 21 6v9.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 15.5V6a1.5 1.5 0 0 1 1.5-1.5zM9 21h6M12 17v4",
             ""},
    IconData{Icon::Brain, "brain",
             "M12 5.5a3 3 0 0 0-5.5-1.6A3 3 0 0 0 3.8 8a3 3 0 0 0 0.2 4.6A3.2 3.2 0 0 0 6.8 18a3 3 0 0 0 5.2 1.2zM12 5.5a3 3 0 0 1 5.5-1.6A3 3 0 0 "
             "1 20.2 8a3 3 0 0 1-0.2 4.6A3.2 3.2 0 0 1 17.2 18a3 3 0 0 1-5.2 1.2zM12 5.5v13.7M7.5 9.5a2.5 2.5 0 0 1 2.5 2M16.5 9.5a2.5 2.5 0 0 0-2.5 2",
             ""},
    IconData{Icon::EyeOff, "eye_off",
             "M10.2 5.7A9.4 9.4 0 0 1 12 5.5c6 0 9.5 6.5 9.5 6.5a16.5 16.5 0 0 1-2.3 3.1M6.5 6.9C4 8.6 2.5 12 2.5 12S6 18.5 12 18.5a9 9 0 0 0 5-1.5M9.9 9.9a3 3 0 0 0 "
             "4.2 4.2M3.5 3.5l17 17",
             ""},
    IconData{Icon::Panels, "panels", "M5.5 4h13A1.5 1.5 0 0 1 20 5.5v13a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18.5v-13A1.5 1.5 0 0 1 5.5 4zM9.5 4v16M14.5 4v16", ""},
    IconData{Icon::PanelLeft, "panel_left", "M5.5 4h13A1.5 1.5 0 0 1 20 5.5v13a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18.5v-13A1.5 1.5 0 0 1 5.5 4zM9.5 4v16", ""},
    IconData{Icon::PanelRight, "panel_right", "M5.5 4h13A1.5 1.5 0 0 1 20 5.5v13a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 18.5v-13A1.5 1.5 0 0 1 5.5 4zM14.5 4v16", ""},
    IconData{Icon::Pointer, "pointer", "M6.5 3.5v14.5l3.9-3.6 2.7 6.1 2.6-1.2-2.7-6h5.3z", ""},
    IconData{Icon::ZoomIn, "zoom_in", "M18 11a7 7 0 1 1-14 0a7 7 0 1 1 14 0zM16 16l4.5 4.5M11 8v6M8 11h6", ""},
    IconData{Icon::Span, "span", "M4.5 4v16M19.5 4v16M8 12h8M10.5 9l-3 3 3 3M13.5 9l3 3-3 3", ""},
    IconData{Icon::Ruler, "ruler", "M3.5 15.8L15.8 3.5l4.7 4.7L8.2 20.5zM7.2 12.1l2 2M10 9.3l1.4 1.4M12.6 6.7l2 2", ""},
    IconData{Icon::Tag, "tag", "M4 4.5h7l9 9-6.5 6.5-9-9zM8.25 8.25v.01", ""},
    IconData{Icon::ChannelBad, "channel_bad", "M2 12c1.5-4 3-4 4.5 0s3 4 4.5 0M15 9l6 6M21 9l-6 6", ""},
    IconData{Icon::Crosshair, "crosshair", "M19 12a7 7 0 1 1-14 0a7 7 0 1 1 14 0zM12 2.5v5M12 16.5v5M2.5 12h5M16.5 12h5", ""},
    IconData{Icon::Move, "move", "M12 3v18M3 12h18M9.5 5.5L12 3l2.5 2.5M9.5 18.5L12 21l2.5-2.5M5.5 9.5L3 12l2.5 2.5M18.5 9.5L21 12l-2.5 2.5", ""},
    IconData{Icon::Orbit, "orbit", "M20.5 12c0 2.5-3.8 4.5-8.5 4.5S3.5 14.5 3.5 12 7.3 7.5 12 7.5c1.9 0 3.6.3 5 .9M15.4 5.8l2.2 2.6-2.8 1.6",
             "M12 10.3a1.7 1.7 0 1 0 0 3.4a1.7 1.7 0 1 0 0-3.4z"},
    IconData{Icon::Lasso, "lasso",
             "M7.4 15.6C5 14.6 3.5 12.9 3.5 11c0-3.3 3.8-6 8.5-6s8.5 2.7 8.5 6-3.8 6-8.5 6c-1 0-1.9-.1-2.8-.3M7.4 15.6a1.6 1.6 0 1 0 2.3 1.1M8.6 17.4c-.6 1.3-.2 2.4 1 "
             "3.1",
             ""},
    IconData{Icon::Pin, "pin", "M12 21s-6.5-6-6.5-11a6.5 6.5 0 0 1 13 0c0 5-6.5 11-6.5 11zM14.5 10a2.5 2.5 0 1 1-5 0a2.5 2.5 0 1 1 5 0z", ""},
    IconData{Icon::Slice, "slice", "M3.5 15l6-5.5h11l-6 5.5zM12 2.5v7M12 15v6.5", ""},
};

/** A subpath as cubic segments: the start, then two control points and the end of each segment. */
struct Subpath
{
    std::vector<Point> points;
    bool closed = false;
};

/** Reads SVG path data (M, L, H, V, C, S, Q, A, Z, absolute and relative) into cubic subpaths. */
class PathReader
{
public:
    explicit PathReader(std::string_view data)
    : m_data(data)
    {
    }

    std::vector<Subpath> read()
    {
        char command = 0;
        while (skip_separators()) {
            const char c = m_data[m_pos];
            if (std::isalpha(static_cast<unsigned char>(c)) != 0) {
                command = c;
                ++m_pos;
                if (command == 'Z' || command == 'z') {
                    close();
                    continue;
                }
            } else if (command == 0) {
                break;
            }
            if (!apply(command)) {
                break;
            }
            // Coordinates after a move continue as lines
            if (command == 'M') {
                command = 'L';
            } else if (command == 'm') {
                command = 'l';
            }
        }
        finish();
        return std::move(m_subpaths);
    }

private:
    bool skip_separators()
    {
        while (m_pos < m_data.size() && (m_data[m_pos] == ' ' || m_data[m_pos] == ',' || m_data[m_pos] == '\n')) {
            ++m_pos;
        }
        return m_pos < m_data.size();
    }

    bool number(double& value)
    {
        if (!skip_separators()) {
            return false;
        }
        std::size_t p = m_pos;
        bool negative = false;
        if (m_data[p] == '-' || m_data[p] == '+') {
            negative = m_data[p] == '-';
            ++p;
        }
        double result = 0.0;
        bool digits = false;
        while (p < m_data.size() && std::isdigit(static_cast<unsigned char>(m_data[p])) != 0) {
            result = result * 10.0 + (m_data[p] - '0');
            digits = true;
            ++p;
        }
        if (p < m_data.size() && m_data[p] == '.') {
            ++p;
            double scale = 0.1;
            while (p < m_data.size() && std::isdigit(static_cast<unsigned char>(m_data[p])) != 0) {
                result += (m_data[p] - '0') * scale;
                scale *= 0.1;
                digits = true;
                ++p;
            }
        }
        if (!digits) {
            return false;
        }
        m_pos = p;
        value = negative ? -result : result;
        return true;
    }

    bool point(Point& p, bool relative)
    {
        double x = 0.0;
        double y = 0.0;
        if (!number(x) || !number(y)) {
            return false;
        }
        p = relative ? Point{m_current.x + x, m_current.y + y} : Point{x, y};
        return true;
    }

    void line_to(Point to)
    {
        cubic_to(m_current + (to - m_current) * (1.0 / 3.0), m_current + (to - m_current) * (2.0 / 3.0), to);
        m_lastControl = to;
    }

    void cubic_to(Point c1, Point c2, Point to)
    {
        if (m_open.points.empty()) {
            m_open.points.push_back(m_current);
        }
        m_open.points.push_back(c1);
        m_open.points.push_back(c2);
        m_open.points.push_back(to);
        m_lastControl = c2;
        m_current = to;
    }

    void arc_to(double rx, double ry, double rotation, bool large, bool sweep, Point to)
    {
        // Endpoint to centre parameterisation (SVG 1.1, appendix F.6), then segments of at most 90 degrees
        const Point from = m_current;
        if (rx == 0.0 || ry == 0.0 || (from.x == to.x && from.y == to.y)) {
            line_to(to);
            return;
        }
        rx = std::abs(rx);
        ry = std::abs(ry);
        const double phi = rotation * std::numbers::pi / 180.0;
        const double cosPhi = std::cos(phi);
        const double sinPhi = std::sin(phi);
        const double dx = (from.x - to.x) / 2.0;
        const double dy = (from.y - to.y) / 2.0;
        const double x1 = cosPhi * dx + sinPhi * dy;
        const double y1 = -sinPhi * dx + cosPhi * dy;
        const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1.0) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const double numerator = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double denominator = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        double factor = std::sqrt(std::max(0.0, numerator / denominator));
        if (large == sweep) {
            factor = -factor;
        }
        const double cx1 = factor * rx * y1 / ry;
        const double cy1 = -factor * ry * x1 / rx;
        const double cx = cosPhi * cx1 - sinPhi * cy1 + (from.x + to.x) / 2.0;
        const double cy = sinPhi * cx1 + cosPhi * cy1 + (from.y + to.y) / 2.0;
        const auto angle = [](double ux, double uy, double vx, double vy) {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const double theta = angle(1.0, 0.0, (x1 - cx1) / rx, (y1 - cy1) / ry);
        double delta = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
        if (!sweep && delta > 0.0) {
            delta -= 2.0 * std::numbers::pi;
        } else if (sweep && delta < 0.0) {
            delta += 2.0 * std::numbers::pi;
        }
        const int segments = std::max(1, static_cast<int>(std::ceil(std::abs(delta) / (std::numbers::pi / 2.0) - 1e-9)));
        const double step = delta / segments;
        const double k = 4.0 / 3.0 * std::tan(step / 4.0);
        const auto at = [&](double a) {
            return Point{cx + rx * std::cos(a) * cosPhi - ry * std::sin(a) * sinPhi, cy + rx * std::cos(a) * sinPhi + ry * std::sin(a) * cosPhi};
        };
        const auto derivative = [&](double a) {
            return Point{-rx * std::sin(a) * cosPhi - ry * std::cos(a) * sinPhi, -rx * std::sin(a) * sinPhi + ry * std::cos(a) * cosPhi};
        };
        double a = theta;
        for (int i = 0; i < segments; ++i) {
            const double b = a + step;
            const Point p0 = at(a);
            const Point p1 = i + 1 == segments ? to : at(b);
            cubic_to(p0 + derivative(a) * k, p1 - derivative(b) * k, p1);
            a = b;
        }
    }

    bool apply(char command)
    {
        const bool relative = std::islower(static_cast<unsigned char>(command)) != 0;
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
        Point p;
        switch (upper) {
            case 'M':
                if (!point(p, relative)) {
                    return false;
                }
                finish();
                m_current = p;
                m_start = p;
                m_lastControl = p;
                return true;
            case 'L':
                if (!point(p, relative)) {
                    return false;
                }
                line_to(p);
                return true;
            case 'H': {
                double x = 0.0;
                if (!number(x)) {
                    return false;
                }
                line_to({relative ? m_current.x + x : x, m_current.y});
                return true;
            }
            case 'V': {
                double y = 0.0;
                if (!number(y)) {
                    return false;
                }
                line_to({m_current.x, relative ? m_current.y + y : y});
                return true;
            }
            case 'C': {
                Point c1;
                Point c2;
                if (!point(c1, relative) || !point(c2, relative) || !point(p, relative)) {
                    return false;
                }
                cubic_to(c1, c2, p);
                return true;
            }
            case 'S': {
                Point c2;
                if (!point(c2, relative) || !point(p, relative)) {
                    return false;
                }
                const Point c1 = m_current * 2.0 - m_lastControl;
                cubic_to(c1, c2, p);
                return true;
            }
            case 'Q': {
                Point c;
                if (!point(c, relative) || !point(p, relative)) {
                    return false;
                }
                cubic_to(m_current + (c - m_current) * (2.0 / 3.0), p + (c - p) * (2.0 / 3.0), p);
                return true;
            }
            case 'A': {
                double rx = 0.0;
                double ry = 0.0;
                double rotation = 0.0;
                double large = 0.0;
                double sweep = 0.0;
                if (!number(rx) || !number(ry) || !number(rotation) || !number(large) || !number(sweep) || !point(p, relative)) {
                    return false;
                }
                arc_to(rx, ry, rotation, large != 0.0, sweep != 0.0, p);
                return true;
            }
            default:
                return false;
        }
    }

    void close()
    {
        if (!m_open.points.empty()) {
            if (m_current.x != m_start.x || m_current.y != m_start.y) {
                line_to(m_start);
            }
            m_open.closed = true;
        }
        finish();
        m_current = m_start;
    }

    void finish()
    {
        if (!m_open.points.empty()) {
            m_subpaths.push_back(std::move(m_open));
        }
        m_open = Subpath{};
    }

    std::string_view m_data;
    std::size_t m_pos = 0;
    Point m_current;
    Point m_start;
    Point m_lastControl;
    Subpath m_open;
    std::vector<Subpath> m_subpaths;
};

const IconData* data_of(Icon icon)
{
    const auto it = std::ranges::find(kIcons, icon, &IconData::icon);
    return it == kIcons.end() ? nullptr : &*it;
}

std::vector<Point> placed(const std::vector<Point>& points, const Rect& box)
{
    const double scale = std::min(box.width, box.height) / 24.0;
    const Point origin{box.x + (box.width - 24.0 * scale) / 2.0, box.y + (box.height - 24.0 * scale) / 2.0};
    std::vector<Point> result;
    result.reserve(points.size());
    for (const Point& p : points) {
        result.push_back(origin + p * scale);
    }
    return result;
}

double extent(const std::vector<Point>& points)
{
    double length = 0.0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        length += std::hypot(points[i].x - points[i - 1].x, points[i].y - points[i - 1].y);
    }
    return length;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

void mne::viz::draw_icon(Canvas& canvas, Icon icon, const Rect& box, Color color, double stroke_width)
{
    const IconData* data = data_of(icon);
    if (!data || box.empty()) {
        return;
    }
    const double scale = std::min(box.width, box.height) / 24.0;
    const double width = stroke_width > 0.0 ? stroke_width : 2.0 * scale;

    std::string stroke(data->stroke);
    if (icon == Icon::SplitHorizontal) {
        stroke = std::string(kFrame) + "M12 4v16";
    } else if (icon == Icon::SplitVertical) {
        stroke = std::string(kFrame) + "M4 12h16";
    }

    canvas.save();
    canvas.set_antialiasing(true);
    Pen pen{color, width};
    pen.cap = LineCap::Round;
    pen.join = LineJoin::Round;
    for (const Subpath& subpath : PathReader(stroke).read()) {
        const std::vector<Point> points = placed(subpath.points, box);
        if (extent(points) < 0.1 * scale) {
            // A dot, written as a segment without length
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(color));
            canvas.draw_ellipse(points.front(), width * 0.6, width * 0.6);
            continue;
        }
        canvas.set_pen(pen);
        canvas.set_brush(Brush{});
        if (subpath.closed) {
            canvas.draw_closed_bezier(points);
        } else {
            canvas.draw_bezier(points);
        }
    }
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(color));
    for (const Subpath& subpath : PathReader(data->fill).read()) {
        canvas.draw_closed_bezier(placed(subpath.points, box));
    }
    canvas.restore();
}

//=============================================================================================================

std::string_view mne::viz::icon_name(Icon icon)
{
    const IconData* data = data_of(icon);
    return data ? data->name : std::string_view();
}

//=============================================================================================================

std::optional<Icon> mne::viz::icon_from_name(std::string_view name)
{
    const auto it = std::ranges::find(kIcons, name, &IconData::name);
    if (it == kIcons.end()) {
        return std::nullopt;
    }
    return it->icon;
}
