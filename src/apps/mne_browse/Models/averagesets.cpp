//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     averagesets.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The evoked responses MNE Browse shows: loading, saving and their table cells.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "averagesets.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;
using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

std::string baselineText(const Evoked& evoked)
{
    if (evoked.baseline.first == 0.0f && evoked.baseline.second == 0.0f) {
        return "off";
    }
    return "[" + format_number(evoked.baseline.first * 1000.0f, 'f', 0) + ", " + format_number(evoked.baseline.second * 1000.0f, 'f', 0) + "] ms";
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool AverageSets::set(const EvokedSet& evokedSet)
{
    m_evokedSet->clear();
    *m_evokedSet = evokedSet;
    m_loaded = !m_evokedSet->evoked.empty();
    if (!m_loaded) {
        Log::warning("AverageModel: ERROR! Data set does not contain any evoked data!");
    }
    return m_loaded;
}

//=============================================================================================================

bool AverageSets::save(const std::filesystem::path& path) const
{
    if (!m_loaded || m_evokedSet->evoked.empty()) {
        Log::warning("AverageModel: ERROR! No evoked data available for saving.");
        return false;
    }
    const auto saved = write_evokeds(path, *m_evokedSet);
    if (!saved) {
        Log::warning("AverageModel: {}", saved.error().what());
    }
    return saved.has_value();
}

//=============================================================================================================

void AverageSets::clear()
{
    m_evokedSet->clear();
    m_loaded = false;
    Log::info("AverageModel cleared.");
}

//=============================================================================================================

bool AverageSets::isLoaded() const
{
    return m_loaded;
}

//=============================================================================================================

int AverageSets::size() const
{
    return static_cast<int>(m_evokedSet->evoked.size());
}

//=============================================================================================================

const Evoked* AverageSets::evoked(int row) const
{
    if (!m_loaded || row < 0 || row >= size()) {
        return nullptr;
    }
    return &m_evokedSet->evoked[static_cast<std::size_t>(row)];
}

//=============================================================================================================

const Info& AverageSets::info() const
{
    return m_evokedSet->info;
}

//=============================================================================================================

std::string AverageSets::cellText(int row, int column) const
{
    const Evoked& evoked = m_evokedSet->evoked[static_cast<std::size_t>(row)];
    switch (column) {
        case 0:
            return evoked.comment;
        case 1:
            return std::to_string(evoked.nave);
        case 2:
            return baselineText(evoked);
        case 3:
            return std::to_string(evoked.first);
        case 4:
            return std::to_string(evoked.last);
        case 5:
            return "data";
        default:
            return {};
    }
}

//=============================================================================================================

std::string AverageSets::columnTitle(int column)
{
    static constexpr std::array<const char*, columnCount> kTitles{"Comment", "Epochs", "Baseline", "First sample", "Last sample", "Data types"};
    return column >= 0 && column < columnCount ? kTitles[static_cast<std::size_t>(column)] : "";
}
