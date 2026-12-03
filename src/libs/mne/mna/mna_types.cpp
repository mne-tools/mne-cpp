//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mna_types.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Names of the MNA file roles and data kinds.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_types.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::array<std::pair<ProjectFileRole, std::string_view>, 15> kFileRoles{{
    {ProjectFileRole::Raw, "raw"},
    {ProjectFileRole::Forward, "forward"},
    {ProjectFileRole::Inverse, "inverse"},
    {ProjectFileRole::Covariance, "covariance"},
    {ProjectFileRole::SourceEstimate, "source_estimate"},
    {ProjectFileRole::Bem, "bem"},
    {ProjectFileRole::Surface, "surface"},
    {ProjectFileRole::Annotation, "annotation"},
    {ProjectFileRole::Digitizer, "digitizer"},
    {ProjectFileRole::Transform, "transform"},
    {ProjectFileRole::SourceSpace, "source_space"},
    {ProjectFileRole::Evoked, "evoked"},
    {ProjectFileRole::Event, "event"},
    {ProjectFileRole::VirtualChannel, "virtual_channel"},
    {ProjectFileRole::Custom, "custom"},
}};

/** Data kind, registry name, file name. */
struct DataKindName
{
    PortDataKind kind;
    std::string_view name;
    std::string_view key;
};

constexpr std::array<DataKindName, 15> kDataKinds{{
    {PortDataKind::FiffRaw, "FiffRaw", "fiff_raw"},
    {PortDataKind::Forward, "Forward", "forward"},
    {PortDataKind::Inverse, "Inverse", "inverse"},
    {PortDataKind::Covariance, "Covariance", "covariance"},
    {PortDataKind::SourceEstimate, "SourceEstimate", "source_estimate"},
    {PortDataKind::Epochs, "Epochs", "epochs"},
    {PortDataKind::Evoked, "Evoked", "evoked"},
    {PortDataKind::Matrix, "Matrix", "matrix"},
    {PortDataKind::Volume, "Volume", "volume"},
    {PortDataKind::Surface, "Surface", "surface"},
    {PortDataKind::Bem, "Bem", "bem"},
    {PortDataKind::Annotation, "Annotation", "annotation"},
    {PortDataKind::Label, "Label", "label"},
    {PortDataKind::RealTimeStream, "RealTimeStream", "real_time_stream"},
    {PortDataKind::Custom, "Custom", "custom"},
}};

const DataKindName& entry(PortDataKind kind)
{
    const auto it = std::ranges::find(kDataKinds, kind, &DataKindName::kind);
    return it != kDataKinds.end() ? *it : kDataKinds.back();
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(ProjectFileRole role)
{
    const auto it = std::ranges::find(kFileRoles, role, &std::pair<ProjectFileRole, std::string_view>::first);
    return it != kFileRoles.end() ? it->second : "custom";
}

//=============================================================================================================

ProjectFileRole mne::file_role_from_string(std::string_view text)
{
    const auto it = std::ranges::find(kFileRoles, text, &std::pair<ProjectFileRole, std::string_view>::second);
    return it != kFileRoles.end() ? it->first : ProjectFileRole::Custom;
}

//=============================================================================================================

std::string_view mne::to_string(PortDataKind kind)
{
    return entry(kind).name;
}

//=============================================================================================================

std::string_view mne::data_kind_key(PortDataKind kind)
{
    return entry(kind).key;
}

//=============================================================================================================

PortDataKind mne::data_kind_from_string(std::string_view text)
{
    const auto it = std::ranges::find_if(kDataKinds, [&](const DataKindName& e) {
        return e.name == text || e.key == text;
    });
    return it != kDataKinds.end() ? it->kind : PortDataKind::Custom;
}
