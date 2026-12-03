//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     epochreview.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The epochs MNE Browse reviews: their order, inclusion, status and summary.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "epochreview.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void EpochReview::setEpochs(const std::vector<mne::Epochs>& epochLists, const std::vector<int>& eventCodes, int firstSample, float sfreq)
{
    m_entries.clear();
    for (std::size_t eventIndex = 0; eventIndex < epochLists.size(); ++eventIndex) {
        const int eventCode = eventIndex < eventCodes.size() ? eventCodes[eventIndex] : 0;
        for (const auto& epoch : epochLists[eventIndex]) {
            if (!epoch) {
                continue;
            }
            Entry entry;
            entry.epoch = epoch;
            entry.eventCode = eventCode;
            entry.absoluteSample = static_cast<int>(epoch->eventSample);
            entry.sample = entry.absoluteSample - firstSample;
            entry.timeSeconds = sfreq > 0.0f ? static_cast<double>(entry.sample) / static_cast<double>(sfreq) : 0.0;
            m_entries.push_back(entry);
        }
    }
    std::sort(m_entries.begin(), m_entries.end(), [](const Entry& left, const Entry& right) {
        if (left.sample == right.sample) {
            return left.eventCode < right.eventCode;
        }
        return left.sample < right.sample;
    });
}

//=============================================================================================================

void EpochReview::clear()
{
    m_entries.clear();
}

//=============================================================================================================

int EpochReview::size() const
{
    return static_cast<int>(m_entries.size());
}

//=============================================================================================================

const EpochReview::Entry& EpochReview::entry(int row) const
{
    return m_entries[static_cast<std::size_t>(row)];
}

//=============================================================================================================

bool EpochReview::setRespectAutoRejects(bool respect)
{
    if (m_bRespectAutoRejects == respect) {
        return false;
    }
    m_bRespectAutoRejects = respect;
    return true;
}

//=============================================================================================================

bool EpochReview::respectAutoRejects() const
{
    return m_bRespectAutoRejects;
}

//=============================================================================================================

bool EpochReview::canToggle(int row) const
{
    const Entry& e = entry(row);
    return !m_bRespectAutoRejects || !e.epoch || !e.epoch->bReject;
}

//=============================================================================================================

bool EpochReview::setIncluded(int row, bool included)
{
    if (row < 0 || row >= size()) {
        return false;
    }
    const Entry& e = entry(row);
    if (!e.epoch || (m_bRespectAutoRejects && e.epoch->bReject)) {
        return false;
    }
    const bool userReject = !included;
    if (e.epoch->bUserReject == userReject) {
        return false;
    }
    e.epoch->bUserReject = userReject;
    return true;
}

//=============================================================================================================

bool EpochReview::resetManualExclusions()
{
    bool changed = false;
    for (Entry& e : m_entries) {
        if (e.epoch && e.epoch->bUserReject) {
            e.epoch->bUserReject = false;
            changed = true;
        }
    }
    return changed;
}

//=============================================================================================================

bool EpochReview::isIncluded(int row) const
{
    return entryIsIncluded(entry(row));
}

//=============================================================================================================

std::string EpochReview::statusText(int row) const
{
    const Entry& e = entry(row);
    if (!e.epoch) {
        return "missing";
    }
    if (e.epoch->bUserReject) {
        return e.epoch->bReject ? "auto + manual" : "manual drop";
    }
    if (m_bRespectAutoRejects && e.epoch->bReject) {
        return "auto drop";
    }
    return "kept";
}

//=============================================================================================================

int EpochReview::sampleAt(int row) const
{
    if (row < 0 || row >= size()) {
        return 0;
    }
    return entry(row).absoluteSample;
}

//=============================================================================================================

std::string EpochReview::summaryText() const
{
    int keptCount = 0;
    int autoRejectCount = 0;
    int manualRejectCount = 0;
    for (const Entry& e : m_entries) {
        if (e.epoch && e.epoch->bReject) {
            ++autoRejectCount;
        }
        if (e.epoch && e.epoch->bUserReject) {
            ++manualRejectCount;
        }
        if (entryIsIncluded(e)) {
            ++keptCount;
        }
    }
    return std::format("{} / {} epochs currently contribute to the evoked response. {} auto-rejected, {} manually excluded.", keptCount,
                       m_entries.size(), autoRejectCount, manualRejectCount);
}

//=============================================================================================================

std::vector<double> EpochReview::ptpAmplitudes() const
{
    std::vector<double> result;
    result.reserve(m_entries.size());
    for (const Entry& e : m_entries) {
        if (!entryIsIncluded(e) || e.epoch->data.cols() == 0) {
            continue;
        }
        // Peak to peak per channel, the largest over the channels
        const Eigen::MatrixXd& data = e.epoch->data;
        const Eigen::VectorXd ptp = data.rowwise().maxCoeff() - data.rowwise().minCoeff();
        result.push_back(ptp.maxCoeff());
    }
    return result;
}

//=============================================================================================================

bool EpochReview::entryIsIncluded(const Entry& entry) const
{
    return entry.epoch && !entry.epoch->isRejected(m_bRespectAutoRejects);
}
