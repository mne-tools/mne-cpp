//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     electrode_tables.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The electrode tables of MNE Inspect: contacts from CSV, values per contact name.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "electrode_tables.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace ELECTRODESPLUGIN;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

mne::IEEGLeadType parseLeadType(std::string_view raw)
{
    const std::string s = mne::to_lower(mne::trimmed(raw));
    if (s == "strip") {
        return mne::IEEGLeadType::Strip;
    }
    if (s == "grid") {
        return mne::IEEGLeadType::Grid;
    }
    return mne::IEEGLeadType::Depth;
}

// A number as QString::toFloat() reads it: nothing for text and for values beyond the range of float
std::optional<float> toFloat(std::string_view text)
{
    const std::optional<double> value = mne::to_double(text);
    if (!value || (std::isfinite(*value) && std::fabs(*value) > static_cast<double>(std::numeric_limits<float>::max()))) {
        return std::nullopt;
    }
    return static_cast<float>(*value);
}

// The file name up to its first dot, as QFileInfo::baseName()
std::string baseName(const std::filesystem::path& path)
{
    const std::string name = mne::utf8_from_path(path.filename());
    return name.substr(0, name.find('.'));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::expected<mne::IEEGImplantation, std::string> ELECTRODESPLUGIN::readElectrodeCsv(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return std::unexpected(std::format("cannot open {}", mne::utf8_from_path(path)));
    }
    const std::string fallbackLead = baseName(path);

    std::vector<mne::IEEGContact> contacts;
    std::map<std::string, mne::IEEGLeadType> declared;
    std::map<std::string, int> leadSize;
    std::string rawLine;
    while (std::getline(file, rawLine)) {
        const std::string_view line = mne::trimmed(rawLine);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const mne::StringList parts = mne::split(line, ',');
        if (parts.size() < 4) {
            continue;
        }
        // A header row has no numbers
        const std::optional<float> x = toFloat(parts[1]);
        const std::optional<float> y = x ? toFloat(parts[2]) : std::nullopt;
        const std::optional<float> z = y ? toFloat(parts[3]) : std::nullopt;
        if (!z) {
            continue;
        }

        const std::string name(mne::trimmed(parts[0]));
        const std::string lead = (parts.size() >= 5 && !mne::trimmed(parts[4]).empty()) ? std::string(mne::trimmed(parts[4])) : fallbackLead;
        // The first non-depth declaration for a lead wins
        if (parts.size() >= 6) {
            const mne::IEEGLeadType type = parseLeadType(parts[5]);
            const auto it = declared.find(lead);
            if (it == declared.end() || it->second == mne::IEEGLeadType::Depth) {
                declared[lead] = type;
            }
        }

        mne::IEEGContact contact;
        contact.name = name.empty() ? std::format("{}_{}", lead, leadSize[lead]) : name;
        contact.position = Eigen::Vector3f(*x, *y, *z);
        contact.lead = lead;
        contacts.push_back(contact);
        leadSize[lead] += 1;
    }

    if (contacts.empty()) {
        return std::unexpected(std::format("no contact rows parsed from {}", mne::utf8_from_path(path)));
    }
    mne::IEEGImplantation implantation(contacts);
    for (const auto& [lead, type] : declared) {
        implantation.setLeadType(lead, type);
    }
    return implantation;
}

//=============================================================================================================

std::expected<std::map<std::string, float>, std::string> ELECTRODESPLUGIN::readContactValues(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return std::unexpected(std::format("Cannot open {}", mne::utf8_from_path(path)));
    }

    std::map<std::string, float> values;
    bool firstRow = true;
    int lineNumber = 0;
    std::string rawLine;
    while (std::getline(file, rawLine)) {
        const std::string_view line = mne::trimmed(rawLine);
        ++lineNumber;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const mne::StringList parts = mne::split(line, line.find('\t') != std::string_view::npos ? '\t' : ',');
        // NaN for a missing or unreadable value, so one finiteness test rejects all three
        const float value = parts.size() >= 2 ? toFloat(parts[1]).value_or(std::numeric_limits<float>::quiet_NaN())
                                              : std::numeric_limits<float>::quiet_NaN();
        const std::string name(mne::trimmed(parts[0]));
        if (name.empty() || !std::isfinite(value)) {
            if (firstRow && parts.size() >= 2) {
                firstRow = false;
                continue;
            }
            return std::unexpected(std::format("Line {} is not 'name, value': {}", lineNumber, line));
        }
        firstRow = false;
        values[name] = value;
    }
    return values;
}
