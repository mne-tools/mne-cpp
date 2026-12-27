//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_coordinate_system.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of @ref mne::BIDSCoordinateSystem — JSON I/O and @c Transform bridge for ``_coordsystem.json``.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_coordinate_system.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/transform.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC METHODS
//=============================================================================================================

BIDSCoordinateSystem BIDSCoordinateSystem::read_json(const std::filesystem::path& path)
{
    BIDSCoordinateSystem cs;

    const mne::Expected<std::string> text = mne::read_text_file(path);
    if (!text) {
        mne::Log::warning("[BIDSCoordinateSystem::read_json] Cannot open {}", mne::utf8_from_path(path));
        return cs;
    }

    mne::JSONParseError error;
    const mne::JSONDocument doc = mne::JSONDocument::from_json(*text, &error);
    if (error.error != mne::JSONParseError::NoError) {
        mne::Log::warning("[BIDSCoordinateSystem::read_json] Parse error in {} : {}", mne::utf8_from_path(path), error.error_string());
        return cs;
    }

    const mne::JSONObject& json = doc.object();

    // iEEG fields first, then EEG, then MEG
    const auto field = [&json](std::string_view name) {
        for (const char* prefix : {"iEEG", "EEG", "MEG"}) {
            const std::string_view value = json.value(std::string(prefix).append(name)).to_string();
            if (!value.empty())
                return std::string(value);
        }
        return std::string();
    };
    cs.system = field("CoordinateSystem");
    cs.units = field("CoordinateUnits");
    cs.description = field("CoordinateSystemDescription");

    cs.processingDescription = json.value("iEEGCoordinateProcessingDescription").to_string();
    if (cs.processingDescription.empty())
        cs.processingDescription = json.value("EEGCoordinateProcessingDescription").to_string();

    cs.associatedImagePath = json.value("IntendedFor").to_string();

    // Parse 4x4 transform if provided as "iEEGCoordinateProcessingTransform" or "Transform"
    const std::string_view transformKey = json.contains("iEEGCoordinateProcessingTransform") ? "iEEGCoordinateProcessingTransform"
        : json.contains("Transform")                                                         ? "Transform"
                                                                                             : "";
    if (!transformKey.empty()) {
        const mne::JSONArray& rows = json.value(transformKey).to_array();
        if (rows.size() == 4) {
            const MatrixView<double> affine(cs.transform.data(), 4, 4);
            for (std::size_t r = 0; r < 4; ++r) {
                const mne::JSONArray& cols = rows[r].to_array();
                if (cols.size() == 4) {
                    for (std::size_t c = 0; c < 4; ++c)
                        affine[r, c] = cols[c].to_double();
                }
            }
        }
    }

    return cs;
}

//=============================================================================================================

bool BIDSCoordinateSystem::write_json(const std::filesystem::path& path,
                                      const BIDSCoordinateSystem& cs,
                                      std::string_view sModality)
{
    const std::string modality(sModality);
    mne::JSONObject json{{modality + "CoordinateSystem", cs.system},
                         {modality + "CoordinateUnits", cs.units}};

    if (!cs.description.empty())
        json.insert(modality + "CoordinateSystemDescription", cs.description);
    if (!cs.processingDescription.empty() && sModality == "iEEG")
        json.insert("iEEGCoordinateProcessingDescription", cs.processingDescription);
    if (!cs.associatedImagePath.empty())
        json.insert("IntendedFor", cs.associatedImagePath);

    const auto nearlyEqual = [](double a, double b) {
        return std::abs(a - b) <= 1e-15;
    };
    if (sModality == "iEEG" && !std::ranges::equal(cs.transform, BIDSCoordinateSystem{}.transform, nearlyEqual)) {
        const MatrixView<const double> affine(cs.transform.data(), 4, 4);
        mne::JSONArray rows;
        rows.reserve(4);
        for (std::size_t r = 0; r < 4; ++r) {
            mne::JSONArray cols;
            cols.reserve(4);
            for (std::size_t c = 0; c < 4; ++c)
                cols.push_back(affine[r, c]);
            rows.push_back(std::move(cols));
        }
        json.insert("iEEGCoordinateProcessingTransform", std::move(rows));
    }

    if (!mne::write_text_file(path, mne::JSONDocument(std::move(json)).to_json())) {
        mne::Log::warning("[BIDSCoordinateSystem::write_json] Cannot open {} for writing", mne::utf8_from_path(path));
        return false;
    }
    return true;
}

//=============================================================================================================

mne::Transform BIDSCoordinateSystem::to_fiff_coord_trans(int fromFrame, int toFrame) const
{
    double metresPerUnit = 1.0;
    if (iequals(units, "mm"))
        metresPerUnit = 0.001;
    else if (iequals(units, "cm"))
        metresPerUnit = 0.01;

    const MatrixView<const double> affine(transform.data(), 4, 4);
    Transform result = Transform::identity(fromFrame, toFrame);
    for (std::size_t c = 0; c < 4; ++c) {
        for (std::size_t r = 0; r < 4; ++r) {
            const double scale = c == 3 && r < 3 ? metresPerUnit : 1.0;
            result.trans(r, c) = static_cast<float>(affine[r, c] * scale);
        }
    }
    Transform::add_inverse(result);
    return result;
}
