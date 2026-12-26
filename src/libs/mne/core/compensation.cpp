//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     compensation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Calibration of named CTF gradient-compensation weights in channel units.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compensation.h"

#include "channel_info.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Compensation::Compensation()
: ctfkind(-1)
, kind(-1)
, save_calibrated(false)
{
}

//=============================================================================================================

Compensation::Compensation(const Compensation& p_Compensation)
: ctfkind(p_Compensation.ctfkind)
, kind(p_Compensation.kind)
, save_calibrated(p_Compensation.save_calibrated)
, rowcals(p_Compensation.rowcals)
, colcals(p_Compensation.colcals)
, data(p_Compensation.data)
{
}

//=============================================================================================================

Compensation::~Compensation()
{
}

//=============================================================================================================

void Compensation::clear()
{
    ctfkind = -1;
    kind = -1;
    save_calibrated = false;
    rowcals.clear();
    colcals.clear();
    data = NamedMatrix();
}

//=============================================================================================================

bool Compensation::calibrate(const std::vector<ChannelInfo>& chs)
{
    const MatrixView<double> weights(data.data.data(), data.data.rows(), data.data.cols());
    if (save_calibrated) {
        rowcals.assign(weights.extent(0), 1.0);
        colcals.assign(weights.extent(1), 1.0);
        return true;
    }
    if (data.row_names.size() != weights.extent(0) || data.col_names.size() != weights.extent(1)) {
        Log::warning("[Compensation::calibrate] Channel names do not match the compensation matrix shape");
        return false;
    }

    // Only duplicates referenced by the matrix make calibration ambiguous.
    std::unordered_map<std::string_view, const ChannelInfo*> channels;
    channels.reserve(chs.size());
    for (const auto& ch : chs) {
        auto [entry, inserted] = channels.emplace(ch.ch_name, &ch);
        if (!inserted)
            entry->second = nullptr;
    }
    const auto factors = [&channels](const StringList& names, VectorView<double> scales, bool reciprocal) {
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto entry = channels.find(names[i]);
            if (entry == channels.end() || !entry->second) {
                Log::warning("[Compensation::calibrate] Missing or ambiguous channel {}", names[i]);
                return false;
            }
            const auto& ch = *entry->second;
            const double gain = static_cast<double>(ch.range) * ch.cal;
            if (!std::isfinite(gain) || gain == 0.0) {
                Log::warning("[Compensation::calibrate] Invalid calibration for channel {}", names[i]);
                return false;
            }
            scales[i] = reciprocal ? 1.0 / gain : gain;
        }
        return true;
    };
    std::vector<double> rows(weights.extent(0)), cols(weights.extent(1));
    if (!factors(data.row_names, rows, false) || !factors(data.col_names, cols, true))
        return false;

    for (std::size_t col = 0; col < cols.size(); ++col)
        for (std::size_t row = 0; row < rows.size(); ++row)
            weights[row, col] = rows[row] * weights[row, col] * cols[col];
    rowcals = std::move(rows);
    colcals = std::move(cols);
    return true;
}
