//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     layout.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Implementation of @ref mne::Layout and @ref mne::LayoutPort (MNE-C mne_layout.c).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "layout.h"
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <ranges>
#include <sstream>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

bool isInside(const LayoutPort& port, const Eigen::AlignedBox2d& area)
{
    return area.contains(port.rect());
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::string LayoutPort::cleanName(std::string_view name)
{
    std::string clean;
    clean.reserve(name.size());
    for (const char c : name.substr(0, name.find('-'))) {
        if (c != ' ') {
            clean.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return clean;
}

//=============================================================================================================

bool LayoutPort::contains(std::string_view channel) const
{
    return std::ranges::contains(names, cleanName(channel));
}

//=============================================================================================================

std::optional<Layout> Layout::read(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        Log::warning("Layout::read - Cannot open {}", utf8_from_path(path));
        return std::nullopt;
    }

    Layout layout;
    layout.fileName = utf8_from_path(path);
    bool haveExtent = false;
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string line(trimmed(raw));
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        std::istringstream fields(line);
        if (!haveExtent) {
            double v[4];
            if (!(fields >> v[0] >> v[1] >> v[2] >> v[3])) {
                Log::warning("Layout::read - Illegal extent in {}", utf8_from_path(path));
                return std::nullopt;
            }
            layout.m_extent = Eigen::AlignedBox2d(Eigen::Vector2d(v[0], v[2]), Eigen::Vector2d(v[1], v[3]));
            haveExtent = true;
            continue;
        }
        LayoutPort port;
        double x0 = 0.0;
        double y0 = 0.0;
        double w = 0.0;
        double h = 0.0;
        if (!(fields >> port.portno >> x0 >> y0 >> w >> h)) {
            Log::warning("Layout::read - Bad layout item in {}: {}", utf8_from_path(path), line);
            return std::nullopt;
        }
        port.xmin = static_cast<float>(x0);
        port.xmax = static_cast<float>(x0 + std::fabs(w));
        port.ymin = static_cast<float>(y0);
        port.ymax = static_cast<float>(y0 + std::fabs(h));
        port.invert = h < 0;
        // The names are the rest of the line and may contain spaces ("MEG 0113:MEG 0112").
        std::string rest;
        std::getline(fields, rest);
        port.label = trimmed(rest);
        for (const std::string& name : split(port.label, ':', true)) {
            port.names.push_back(LayoutPort::cleanName(name));
        }
        layout.ports.push_back(std::move(port));
    }
    if (!haveExtent) {
        Log::warning("Layout::read - No extent in {}", utf8_from_path(path));
        return std::nullopt;
    }
    layout.m_visible = layout.m_extent;
    return layout;
}

//=============================================================================================================

std::map<std::string, Eigen::Vector2d> Layout::channelPositions() const
{
    std::map<std::string, Eigen::Vector2d> positions;
    for (const LayoutPort& port : ports) {
        for (const std::string& name : split(port.label, ':', true)) {
            positions.insert_or_assign(std::string(trimmed(name)), Eigen::Vector2d(port.xmin, port.ymin));
        }
    }
    return positions;
}

//=============================================================================================================

int Layout::matchPorts(std::string_view channel)
{
    int nmatch = 0;
    for (LayoutPort& port : ports) {
        port.matched = !channel.empty() && port.contains(channel) && isVisible(port);
        nmatch += port.matched ? 1 : 0;
    }
    return nmatch;
}

//=============================================================================================================

int Layout::matchPorts(const StringList& channels)
{
    m_matches = Eigen::MatrixXi::Zero(static_cast<Eigen::Index>(ports.size()), static_cast<Eigen::Index>(channels.size()));
    int nmatch = 0;
    for (std::size_t p = 0; p < ports.size(); ++p) {
        LayoutPort& port = ports[p];
        port.matched = false;
        if (!isVisible(port)) {
            continue;
        }
        for (std::size_t c = 0; c < channels.size(); ++c) {
            if (port.contains(channels[c])) {
                m_matches(static_cast<Eigen::Index>(p), static_cast<Eigen::Index>(c)) = 1;
                port.matched = true;
                ++nmatch;
            }
        }
    }
    return nmatch;
}

//=============================================================================================================

int Layout::portAt(const Eigen::Vector2d& point) const
{
    const auto it = std::find_if(ports.cbegin(), ports.cend(), [&point](const LayoutPort& port) {
        return point.x() > port.xmin && point.x() < port.xmax && point.y() > port.ymin && point.y() < port.ymax;
    });
    return it == ports.cend() ? -1 : static_cast<int>(it - ports.cbegin());
}

//=============================================================================================================

int Layout::confine(const Eigen::AlignedBox2d& area)
{
    Eigen::AlignedBox2d covered;
    int nmatch = 0;
    for (const LayoutPort& port : ports) {
        if (isInside(port, area)) {
            covered.extend(port.rect());
            ++nmatch;
        }
    }
    if (nmatch > 0) {
        const double margin = 0.01 * covered.sizes().x();
        m_visible = Eigen::AlignedBox2d(covered.min().array() - margin, covered.max().array() + margin);
    }
    return nmatch;
}

//=============================================================================================================

bool Layout::isVisible(const LayoutPort& port) const
{
    return isInside(port, m_visible);
}
