//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_panel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ButterflyPanel class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "butterfly_panel.h"
#include <mne/fiff/fiff_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ButterflyPanel::ButterflyPanel()
: Panel("ButterflyView", "Butterfly")
, m_butterfly(std::make_shared<ButterflyFigure>())
{
    set_figure(m_butterfly);
}

//=============================================================================================================

ButterflyPanel::~ButterflyPanel() = default;

//=============================================================================================================

void ButterflyPanel::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
    m_butterfly->set_double_click_handler(m_callbacks.double_clicked);
}

//=============================================================================================================

void ButterflyPanel::set_info(std::shared_ptr<const FiffInfo> info)
{
    m_info = std::move(info);
    update_channels();
}

//=============================================================================================================

void ButterflyPanel::set_evoked(EvokedAverages evoked, ButterflyFigure::Timing timing)
{
    m_evoked = std::move(evoked);
    m_butterfly->set_timing(timing);
    update_channels();
}

//=============================================================================================================

void ButterflyPanel::clear_evoked()
{
    m_evoked.reset();
    m_butterfly->set_timing({});
    update_channels();
}

//=============================================================================================================

void ButterflyPanel::set_scale_map(std::map<int, float> scales)
{
    m_butterfly->set_scale_map(std::move(scales));
}

//=============================================================================================================

void ButterflyPanel::set_modality_map(std::map<std::string, bool> modalities)
{
    m_butterfly->set_modality_map(std::move(modalities));
}

//=============================================================================================================

void ButterflyPanel::set_selected_channels(std::vector<int> rows)
{
    m_showAll = false;
    m_butterfly->set_selected_channels(std::move(rows));
}

//=============================================================================================================

void ButterflyPanel::show_all_channels()
{
    m_showAll = true;
    update_channels();
}

//=============================================================================================================

void ButterflyPanel::set_average_colors(std::map<std::string, Color> colors)
{
    m_colors = std::move(colors);
    m_butterfly->set_average_colors(m_colors);
}

//=============================================================================================================

void ButterflyPanel::set_single_average_color(Color color)
{
    for (auto& [comment, average] : m_colors) {
        average = color;
    }
    m_butterfly->set_average_colors(m_colors);
    m_butterfly->set_signal_color(color);
}

//=============================================================================================================

void ButterflyPanel::set_average_activation(std::map<std::string, bool> activation)
{
    m_activation = std::move(activation);
    m_butterfly->set_average_activation(m_activation);
}

//=============================================================================================================

void ButterflyPanel::update_channels()
{
    std::vector<ButterflyFigure::Channel> channels;
    if (m_evoked && m_info) {
        // The averages hold a column per sample and a row per channel
        std::size_t rows = m_info->chs.size();
        if (!m_evoked->averages.empty()) {
            rows = std::min(rows, static_cast<std::size_t>(std::max(m_evoked->averages.front().stride, 0)));
        }
        channels.reserve(rows);
        for (std::size_t row = 0; row < rows; ++row) {
            ButterflyFigure::Channel channel;
            channel.kind = m_info->chs[row].kind;
            channel.unit = m_info->chs[row].unit;
            channel.bad = row < m_evoked->bad.size() && m_evoked->bad[row];
            channel.averages.reserve(m_evoked->averages.size());
            for (const ButterflyFigure::Average& average : m_evoked->averages) {
                ButterflyFigure::Average shown = average;
                if (shown.data) {
                    shown.data += row;
                }
                channel.averages.push_back(std::move(shown));
            }
            channels.push_back(std::move(channel));
        }
    }
    if (m_showAll) {
        std::vector<int> all;
        all.reserve(channels.size());
        for (int row = 0; row < static_cast<int>(channels.size()); ++row) {
            all.push_back(row);
        }
        m_butterfly->set_selected_channels(std::move(all));
    }
    m_butterfly->set_channels(std::move(channels));
}
