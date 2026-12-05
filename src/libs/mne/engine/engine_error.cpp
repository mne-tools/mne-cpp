//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_error.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EngineError definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(EngineErrorCode code) noexcept
{
    switch (code) {
        case EngineErrorCode::InvalidGraph:
            return "InvalidGraph";
        case EngineErrorCode::InvalidParameter:
            return "InvalidParameter";
        case EngineErrorCode::ShapeMismatch:
            return "ShapeMismatch";
        case EngineErrorCode::UnknownType:
            return "UnknownType";
        case EngineErrorCode::UnknownData:
            return "UnknownData";
        case EngineErrorCode::NotPrepared:
            return "NotPrepared";
        case EngineErrorCode::NotReady:
            return "NotReady";
        case EngineErrorCode::Source:
            return "Source";
        case EngineErrorCode::Timeout:
            return "Timeout";
        case EngineErrorCode::EndOfStream:
            return "EndOfStream";
        case EngineErrorCode::SamplesLost:
            return "SamplesLost";
        case EngineErrorCode::Failed:
            return "Failed";
        case EngineErrorCode::Busy:
            return "Busy";
    }
    return "Unknown";
}
