//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     time_frequency_panel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TimeFrequencyPanel class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "time_frequency_panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

constexpr const char* kTrial = "trialNumber";
constexpr const char* kRow = "rowNumber";

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TimeFrequencyPanel::TimeFrequencyPanel()
: Panel("TfSettingsView", "Time frequency Settings")
{
    set_width(330);
    form().add_int(kTrial, "Trial number", 0, 0, 10000);
    form().add_int(kRow, "Row number", 0, 0, 10000);
    m_listener = form().add_listener([this](const std::string&, const std::optional<SettingValue>& value) {
        if (value && m_callback && !m_selecting) {
            m_callback(trial(), row());
        }
    });
}

//=============================================================================================================

TimeFrequencyPanel::~TimeFrequencyPanel()
{
    form().remove_listener(m_listener);
}

//=============================================================================================================

void TimeFrequencyPanel::set_counts(int trials, int rows)
{
    const std::pair<int, int> before(trial(), row());
    const bool selecting = std::exchange(m_selecting, true);
    form().set_range(kTrial, 0.0, static_cast<double>(trials - 1));
    form().set_range(kRow, 0.0, static_cast<double>(rows - 1));
    m_selecting = selecting;
    if (std::pair(trial(), row()) != before && m_callback && !m_selecting) {
        m_callback(trial(), row());
    }
}

//=============================================================================================================

void TimeFrequencyPanel::select(int trial, int row)
{
    // Both at once: one report, not one per field
    const bool selecting = std::exchange(m_selecting, true);
    const bool trialChanged = form().set_value(kTrial, trial);
    const bool rowChanged = form().set_value(kRow, row);
    m_selecting = selecting;
    if ((trialChanged || rowChanged) && m_callback && !m_selecting) {
        m_callback(this->trial(), this->row());
    }
}

//=============================================================================================================

int TimeFrequencyPanel::trial() const
{
    return form().get<int>(kTrial);
}

//=============================================================================================================

int TimeFrequencyPanel::row() const
{
    return form().get<int>(kRow);
}
