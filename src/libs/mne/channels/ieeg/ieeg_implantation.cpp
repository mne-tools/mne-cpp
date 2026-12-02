//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ieeg_implantation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Lead grouping, ordering and typing of sEEG / ECoG contacts.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ieeg_implantation.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

struct NameParts
{
    bool numbered = false;
    std::string prefix;
    int number = 0;
};

bool isDigit(char c)
{
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool isSpace(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

// "LA 12" -> ("LA", 12): the trailing number and the name before it without separators
NameParts splitName(const std::string& name)
{
    std::size_t digits = name.size();
    while (digits > 0 && isDigit(name[digits - 1]))
        --digits;
    if (digits == name.size())
        return {};
    std::size_t prefixEnd = digits;
    while (prefixEnd > 0 && (isSpace(name[prefixEnd - 1]) || name[prefixEnd - 1] == '_' || name[prefixEnd - 1] == '-'))
        --prefixEnd;
    return {true, name.substr(0, prefixEnd), mne::to_int(std::string_view(name).substr(digits)).value_or(0)};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

IEEGImplantation::IEEGImplantation(const std::vector<IEEGContact>& contacts, const std::string& coordinateSystem)
: m_contacts(contacts)
, m_coordinateSystem(coordinateSystem)
{
    std::unordered_map<std::string, std::size_t> leadIndex;
    std::vector<std::vector<std::pair<int, int>>> members; // per lead: (number along the lead, contact index)
    for (std::size_t i = 0; i < m_contacts.size(); ++i) {
        IEEGContact& contact = m_contacts[i];
        const NameParts parts = splitName(contact.name);
        if (contact.lead.empty())
            contact.lead = (parts.numbered && !parts.prefix.empty()) ? parts.prefix : contact.name;
        auto [it, inserted] = leadIndex.try_emplace(contact.lead, m_leads.size());
        if (inserted) {
            IEEGLead lead;
            lead.name = contact.lead;
            m_leads.push_back(lead);
            members.emplace_back();
        }
        members[it->second].emplace_back(parts.number, static_cast<int>(i));
    }

    for (std::size_t l = 0; l < m_leads.size(); ++l) {
        std::vector<std::pair<int, int>>& lead = members[l];
        std::stable_sort(lead.begin(), lead.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        float spacing = std::numeric_limits<float>::max();
        m_leads[l].contacts.reserve(lead.size());
        for (std::size_t k = 0; k < lead.size(); ++k) {
            m_leads[l].contacts.push_back(lead[k].second);
            if (k > 0)
                spacing = std::min(spacing, (m_contacts[std::size_t(lead[k].second)].position - m_contacts[std::size_t(lead[k - 1].second)].position).norm());
        }
        m_leads[l].type = spacing < kMaxDepthSpacing ? IEEGLeadType::Depth : IEEGLeadType::Strip;
    }
}

//=============================================================================================================

bool IEEGImplantation::setLeadType(const std::string& lead, IEEGLeadType type, int rows, int cols)
{
    for (IEEGLead& l : m_leads) {
        if (l.name != lead)
            continue;
        l.type = type;
        const bool shapeFits = rows > 0 && cols > 0 && std::int64_t{rows} * cols == std::int64_t(l.contacts.size());
        l.rows = shapeFits ? rows : 0;
        l.cols = shapeFits ? cols : 0;
        return true;
    }
    return false;
}

//=============================================================================================================

int IEEGImplantation::index_of(const std::string& name) const
{
    const auto it = std::find_if(m_contacts.begin(), m_contacts.end(), [&](const IEEGContact& c) { return c.name == name; });
    return it == m_contacts.end() ? -1 : static_cast<int>(it - m_contacts.begin());
}

//=============================================================================================================

bool IEEGImplantation::isScannerRas() const
{
    return mne::iequals(m_coordinateSystem, "ACPC") || mne::iequals(m_coordinateSystem, "ScanRAS");
}

//=============================================================================================================

IEEGImplantation IEEGImplantation::transformed(const Eigen::Matrix4f& trans, const std::string& frame) const
{
    IEEGImplantation result = *this;
    for (IEEGContact& contact : result.m_contacts)
        contact.position = trans.topLeftCorner<3, 3>() * contact.position + trans.topRightCorner<3, 1>();
    result.m_coordinateSystem = frame;
    return result;
}

//=============================================================================================================

Eigen::MatrixX3f IEEGImplantation::positions() const
{
    Eigen::MatrixX3f rr(Eigen::Index(m_contacts.size()), 3);
    for (std::size_t i = 0; i < m_contacts.size(); ++i)
        rr.row(Eigen::Index(i)) = m_contacts[i].position.transpose();
    return rr;
}
