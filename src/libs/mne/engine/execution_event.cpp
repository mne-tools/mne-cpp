//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     execution_event.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ExecutionEvent definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "execution_event.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(ExecutionEventKind kind) noexcept
{
    switch (kind) {
        case ExecutionEventKind::Overrun:
            return "Overrun";
        case ExecutionEventKind::Bypassed:
            return "Bypassed";
        case ExecutionEventKind::Stopped:
            return "Stopped";
        case ExecutionEventKind::Hang:
            return "Hang";
        case ExecutionEventKind::Dropped:
            return "Dropped";
        case ExecutionEventKind::Degraded:
            return "Degraded";
        case ExecutionEventKind::Recovered:
            return "Recovered";
        case ExecutionEventKind::SilencedByFault:
            return "SilencedByFault";
        case ExecutionEventKind::SilencedByDeadline:
            return "SilencedByDeadline";
        case ExecutionEventKind::SilencedByConfidence:
            return "SilencedByConfidence";
        case ExecutionEventKind::Resumed:
            return "Resumed";
    }
    return "Unknown";
}
