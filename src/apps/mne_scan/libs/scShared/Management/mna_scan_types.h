//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mna_scan_types.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Mapping functions between ConnectorDataType and PortDataKind.
 */

#ifndef MNA_SCAN_TYPES_H
#define MNA_SCAN_TYPES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../scshared_global.h"
#include "pluginconnectorconnection.h"
#include <mne/mna/mna_types.h>
#include <mne/base/json.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QVariantMap>

//=============================================================================================================
// DEFINE NAMESPACE mne::scan
//=============================================================================================================

namespace mne::scan
{

//=============================================================================================================

using mne::PortDataKind;

//=============================================================================================================
/**
 * Convert ConnectorDataType to PortDataKind.
 *
 * @param[in] t     The ConnectorDataType value.
 * @return The corresponding PortDataKind value.
 */
inline PortDataKind connectorDataTypeToPortDataKind(ConnectorDataType t)
{
    switch (t) {
        case _RTMSA:
            return PortDataKind::FiffRaw;
        case _RTES:
            return PortDataKind::Evoked;
        case _RTC:
            return PortDataKind::Covariance;
        case _RTSE:
            return PortDataKind::SourceEstimate;
        case _RTHR:
            return PortDataKind::Custom; // "hpi"
        case _RTFS:
            return PortDataKind::Forward;
        default:
            return PortDataKind::Custom;
    }
}

//=============================================================================================================
/**
 * Convert PortDataKind to ConnectorDataType.
 *
 * Note: PortDataKind::Custom is ambiguous — the caller must disambiguate.
 *
 * @param[in] k     The PortDataKind value.
 * @return The corresponding ConnectorDataType value.
 */
inline ConnectorDataType portDataKindToConnectorDataType(PortDataKind k)
{
    switch (k) {
        case PortDataKind::FiffRaw:
            return _RTMSA;
        case PortDataKind::Evoked:
            return _RTES;
        case PortDataKind::Covariance:
            return _RTC;
        case PortDataKind::SourceEstimate:
            return _RTSE;
        case PortDataKind::Forward:
            return _RTFS;
        case PortDataKind::Custom:
            return _N; // ambiguous — caller must disambiguate
        default:
            return _N;
    }
}

//=============================================================================================================
/**
 * @param[in] attributes   Plugin attributes.
 *
 * @return The same attributes as MNA node attributes.
 */
SCSHAREDSHARED_EXPORT JSONObject toNodeAttributes(const QVariantMap& attributes);

//=============================================================================================================
/**
 * @param[in] attributes   MNA node attributes.
 *
 * @return The same attributes as plugin attributes.
 */
SCSHAREDSHARED_EXPORT QVariantMap toPluginAttributes(const JSONObject& attributes);

} // namespace mne::scan

#endif // MNA_SCAN_TYPES_H
