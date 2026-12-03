//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_implantation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading of BIDS iEEG electrodes and their coordinate system into an IEEGImplantation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_implantation.h"

#include <mne/base/string_utils.h>
#include <mne/io/bids/bids_coordinate_system.h>
#include <mne/io/bids/bids_electrode.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

bool isDigit(char c)
{
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool isSpace(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

// "[4x8]", "4 x 8" -> (4, 8)
std::optional<std::pair<int, int>> parseDimension(std::string_view text)
{
    std::size_t i = 0;
    auto skipSpace = [&] {
        while (i < text.size() && isSpace(text[i]))
            ++i;
    };
    auto number = [&]() -> std::optional<int> {
        const std::size_t start = i;
        while (i < text.size() && isDigit(text[i]))
            ++i;
        if (i == start)
            return std::nullopt;
        return mne::to_int(text.substr(start, i - start)).value_or(0);
    };
    if (i < text.size() && text[i] == '[')
        ++i;
    skipSpace();
    const std::optional<int> rows = number();
    skipSpace();
    if (!rows || i >= text.size() || text[i] != 'x')
        return std::nullopt;
    ++i;
    skipSpace();
    const std::optional<int> cols = number();
    skipSpace();
    if (cols && i < text.size() && text[i] == ']')
        ++i;
    if (!cols || i != text.size())
        return std::nullopt;
    return std::make_pair(*rows, *cols);
}

std::optional<float> toCoordinate(std::string_view text)
{
    const std::optional<double> value = mne::to_double(mne::trimmed(text));
    if (!value || !std::isfinite(static_cast<float>(*value)))
        return std::nullopt;
    return static_cast<float>(*value);
}

bool endsWithIgnoreCase(const std::string& text, std::string_view suffix)
{
    return text.size() >= suffix.size() && mne::iequals(std::string_view(text).substr(text.size() - suffix.size()), suffix);
}

void setError(std::string* error, std::string message)
{
    if (error)
        *error = std::move(message);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

IEEGImplantation mne::read_implantation_bids(const std::string& electrodesTsv, std::string* error)
{
    const std::filesystem::path tsvPath = mne::path_from_utf8(electrodesTsv);
    const std::string tsvName = mne::utf8_from_path(tsvPath.filename());
    // The coordsystem sidecar sharing the longest name prefix, so sessions are never mixed
    std::vector<std::pair<std::string, std::string>> candidates; // (lower-case name, name), sorted like QDir
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(tsvPath.parent_path().empty() ? "." : tsvPath.parent_path(), ec)) {
        std::error_code typeError;
        const std::string name = mne::utf8_from_path(entry.path().filename());
        if (entry.is_regular_file(typeError) && endsWithIgnoreCase(name, "_coordsystem.json"))
            candidates.emplace_back(mne::to_lower(name), name);
    }
    std::sort(candidates.begin(), candidates.end());
    std::string coordPath;
    std::ptrdiff_t bestPrefix = -1;
    for (const auto& [lower, candidate] : candidates) {
        const auto prefix = std::mismatch(candidate.begin(), candidate.end(), tsvName.begin(), tsvName.end()).first - candidate.begin();
        if (prefix > bestPrefix) {
            bestPrefix = prefix;
            coordPath = mne::utf8_from_path(tsvPath.parent_path() / mne::path_from_utf8(candidate));
        }
    }
    if (coordPath.empty()) {
        setError(error, "no *_coordsystem.json next to " + electrodesTsv + ", so the units are unknown");
        return {};
    }
    const mne::BIDSCoordinateSystem coordSystem = mne::BIDSCoordinateSystem::read_json(mne::path_from_utf8(coordPath));
    const std::string& units = coordSystem.units;
    const float scale = units == "m" ? 1.0f
        : units == "cm"              ? 0.01f
        : units == "mm"              ? 0.001f
                                     : 0.0f;
    if (scale == 0.0f) {
        setError(error, "unsupported iEEGCoordinateUnits \"" + units + "\" in " + coordPath);
        return {};
    }

    std::vector<IEEGContact> contacts;
    std::unordered_map<std::string, std::string> declaredTypes;
    std::unordered_map<std::string, std::string> declaredDimensions;
    for (const mne::BIDSElectrode& e : mne::BIDSElectrode::read_tsv(mne::path_from_utf8(electrodesTsv))) {
        const std::optional<float> x = toCoordinate(e.x);
        const std::optional<float> y = toCoordinate(e.y);
        const std::optional<float> z = toCoordinate(e.z);
        if (!x || !y || !z)
            continue;
        IEEGContact contact;
        contact.name = e.name;
        contact.position = Eigen::Vector3f(*x, *y, *z) * scale;
        contact.lead = e.group;
        // Declarations are per lead; contacts without a group take their lead from the name later
        const std::string key = contact.lead.empty() ? contact.name : contact.lead;
        if (!e.type.empty())
            declaredTypes.insert_or_assign(key, mne::to_lower(e.type));
        if (!e.dimension.empty())
            declaredDimensions.insert_or_assign(key, e.dimension);
        contacts.push_back(std::move(contact));
    }
    if (contacts.empty()) {
        setError(error, "no contacts with coordinates in " + electrodesTsv);
        return {};
    }

    auto lookup = [](const std::unordered_map<std::string, std::string>& map, const std::string& key) {
        const auto it = map.find(key);
        return it == map.end() ? std::string() : it->second;
    };
    IEEGImplantation implantation(contacts, coordSystem.system);
    for (std::size_t l = 0; l < implantation.leads().size(); ++l) {
        const IEEGLead lead = implantation.leads()[l];
        // A declaration on any contact of the lead applies to the lead
        std::string type = lookup(declaredTypes, lead.name);
        std::string shape = lookup(declaredDimensions, lead.name);
        for (const int c : lead.contacts) {
            const std::string& name = implantation.contacts()[std::size_t(c)].name;
            if (type.empty())
                type = lookup(declaredTypes, name);
            if (shape.empty())
                shape = lookup(declaredDimensions, name);
        }
        const std::optional<std::pair<int, int>> dimension = parseDimension(shape);
        const int rows = dimension ? dimension->first : 0;
        const int cols = dimension ? dimension->second : 0;
        IEEGLeadType leadType = (rows > 1 && cols > 1 && std::int64_t{rows} * cols == std::int64_t(lead.contacts.size())) ? IEEGLeadType::Grid : lead.type;
        if (type.find("depth") != std::string::npos || type.find("seeg") != std::string::npos)
            leadType = IEEGLeadType::Depth;
        else if (type.find("strip") != std::string::npos)
            leadType = IEEGLeadType::Strip;
        else if (type.find("grid") != std::string::npos)
            leadType = IEEGLeadType::Grid;
        implantation.setLeadType(lead.name, leadType, rows, cols);
    }
    return implantation;
}
