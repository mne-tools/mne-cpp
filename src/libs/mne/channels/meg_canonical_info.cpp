//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     meg_canonical_info.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_meg_canonical_info().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "meg_canonical_info.h"

#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <charconv>
#include <cstdint>
#include <cstddef>
#include <system_error>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

// MNE-Python's neuromag306.csv, ctf151.csv and ctf275.csv, embedded by CMake from data/canonical_meg
constexpr std::string_view neuromag306Csv =
#include "canonical_meg_neuromag306.inc"
    ;
constexpr std::string_view ctf151Csv =
#include "canonical_meg_ctf151.inc"
    ;
constexpr std::string_view ctf275Csv =
#include "canonical_meg_ctf275.inc"
    ;

constexpr std::array<std::pair<std::string_view, std::string_view>, 3> TABLES{{{"neuromag", neuromag306Csv}, {"ctf151", ctf151Csv}, {"ctf275", ctf275Csv}}};

std::vector<std::string_view> fields_of(std::string_view line)
{
    std::vector<std::string_view> fields;
    for (std::size_t start = 0;;) {
        const std::size_t comma = line.find(',', start);
        fields.push_back(line.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start));
        if (comma == std::string_view::npos) {
            return fields;
        }
        start = comma + 1;
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Info> mne::read_meg_canonical_info(std::string_view system)
{
    std::string_view table;
    for (const auto& [name, csv] : TABLES) {
        if (name == system) {
            table = csv;
        }
    }
    if (table.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("read_meg_canonical_info: unknown system {} (neuromag, ctf151 or ctf275)", system)));
    }
    // The columns: name, coil_type, x, y, z, ex_x, ex_y, ex_z, ey_x, ey_y, ey_z, ez_x, ez_y, ez_z
    std::vector<std::string_view> lines;
    for (std::size_t start = 0; start < table.size();) {
        const std::size_t end = table.find('\n', start);
        const std::string_view line = table.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (!line.empty() && line.front() != ',') {
            lines.push_back(line);
        }
        start = end == std::string_view::npos ? table.size() : end + 1;
    }
    Info info;
    info.sfreq = 1000.0f;
    for (std::size_t row = 1; row < lines.size(); ++row) {
        const std::vector<std::string_view> fields = fields_of(lines[row]);
        if (fields.size() < 14) {
            return std::unexpected(Error(ErrorCode::Format, std::format("read_meg_canonical_info: row {} of the {} table has {} fields", row, system, fields.size())));
        }
        std::array<float, 12> loc{};
        int coil = 0;
        bool parsed = std::from_chars(fields[1].data(), fields[1].data() + fields[1].size(), coil).ec == std::errc();
        for (std::size_t k = 0; k < 12; ++k) {
            const std::optional<double> value = mne::to_double(fields[2 + k]);
            parsed = parsed && value.has_value();
            loc[k] = static_cast<float>(value.value_or(0.0));
        }
        if (!parsed) {
            return std::unexpected(Error(ErrorCode::Format, std::format("read_meg_canonical_info: row {} of the {} table is not numeric", row, system)));
        }
        // As mne.create_info(ch_types="mag") with the coil, position and orientation of the table
        ChannelInfo channel;
        channel.ch_name = std::string(fields[0]);
        channel.scanNo = static_cast<std::int32_t>(row);
        channel.logNo = static_cast<std::int32_t>(row);
        channel.kind = FIFFV_MEG_CH;
        channel.range = 1.0f;
        channel.cal = 1.0f;
        channel.unit = coil == FIFFV_COIL_VV_PLANAR_T1 ? FIFF_UNIT_T_M : FIFF_UNIT_T;
        channel.unit_mul = 0;
        channel.coord_frame = FIFFV_COORD_DEVICE;
        channel.chpos.coil_type = coil;
        channel.chpos.r0 = Eigen::Vector3f(loc[0], loc[1], loc[2]);
        channel.chpos.ex = Eigen::Vector3f(loc[3], loc[4], loc[5]);
        channel.chpos.ey = Eigen::Vector3f(loc[6], loc[7], loc[8]);
        channel.chpos.ez = Eigen::Vector3f(loc[9], loc[10], loc[11]);
        info.ch_names.push_back(channel.ch_name);
        info.chs.push_back(std::move(channel));
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    // The canonical positions are those of the device; the transform is set when the data to map is known
    info.dev_head_t = Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix4f::Identity());
    return info;
}
