//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_electrode.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of @ref mne::BIDSElectrode — TSV I/O and FIFF digitizer-point conversion for ``_electrodes.tsv``.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_electrode.h"

#include "bids_tsv_file.h"
#include <mne/core/constants.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// LOCAL HELPERS
//=============================================================================================================

namespace
{

std::string naToEmpty(std::string_view s)
{
    return s == "n/a" ? std::string() : std::string(s);
}

} // anonymous namespace

//=============================================================================================================
// STATIC METHODS
//=============================================================================================================

std::vector<BIDSElectrode> BIDSElectrode::read_tsv(const std::filesystem::path& path)
{
    std::vector<std::string> headers;
    const std::vector<BIDSTSVRow> rawRows = BIDSTSVFile::read_tsv(path, headers);

    std::vector<BIDSElectrode> electrodes;
    electrodes.reserve(rawRows.size());

    for (const BIDSTSVRow& row : rawRows) {
        BIDSElectrode elec;
        elec.name = BIDSTSVFile::value(row, "name");
        elec.x = BIDSTSVFile::value(row, "x", "n/a");
        elec.y = BIDSTSVFile::value(row, "y", "n/a");
        elec.z = BIDSTSVFile::value(row, "z", "n/a");
        elec.size = naToEmpty(BIDSTSVFile::value(row, "size"));
        elec.type = naToEmpty(BIDSTSVFile::value(row, "type"));
        elec.material = naToEmpty(BIDSTSVFile::value(row, "material"));
        elec.impedance = naToEmpty(BIDSTSVFile::value(row, "impedance"));
        elec.group = naToEmpty(BIDSTSVFile::value(row, "group"));
        elec.dimension = naToEmpty(BIDSTSVFile::value(row, "dimension"));
        electrodes.push_back(std::move(elec));
    }

    return electrodes;
}

//=============================================================================================================

bool BIDSElectrode::write_tsv(const std::filesystem::path& path,
                              std::span<const BIDSElectrode> electrodes)
{
    const std::vector<std::string> headers{"name", "x", "y", "z", "size",
                                           "type", "material", "impedance", "group", "dimension"};

    std::vector<BIDSTSVRow> rows;
    rows.reserve(electrodes.size());

    for (const BIDSElectrode& elec : electrodes) {
        rows.push_back({{"name", elec.name},
                        {"x", elec.x},
                        {"y", elec.y},
                        {"z", elec.z},
                        {"size", elec.size},
                        {"type", elec.type},
                        {"material", elec.material},
                        {"impedance", elec.impedance},
                        {"group", elec.group},
                        {"dimension", elec.dimension}});
    }

    return BIDSTSVFile::write_tsv(path, headers, rows);
}

//=============================================================================================================

mne::DigPointSet BIDSElectrode::to_fiff_dig_points(
    std::span<const BIDSElectrode> electrodes,
    const mne::Transform& trans)
{
    DigPointSet digSet;
    int ident = 1;

    const bool hasTransform = !trans.empty();

    for (const BIDSElectrode& elec : electrodes) {
        // Skip electrodes with "n/a" coordinates
        const std::optional<double> x = mne::to_double(elec.x);
        const std::optional<double> y = mne::to_double(elec.y);
        const std::optional<double> z = mne::to_double(elec.z);
        if (!x || !y || !z) {
            continue;
        }

        DigPoint point;
        point.kind = FIFFV_POINT_EEG;
        point.ident = ident++;
        point.coord_frame = hasTransform ? trans.to : FIFFV_COORD_UNKNOWN;
        point.r[0] = static_cast<float>(*x);
        point.r[1] = static_cast<float>(*y);
        point.r[2] = static_cast<float>(*z);

        // Apply coordinate transform if provided
        if (hasTransform) {
            Eigen::Vector3f pos(point.r[0], point.r[1], point.r[2]);
            Eigen::Vector3f transformed = (trans.trans.block<3, 3>(0, 0).cast<float>() * pos + trans.trans.block<3, 1>(0, 3).cast<float>());
            point.r[0] = transformed(0);
            point.r[1] = transformed(1);
            point.r[2] = transformed(2);
        }

        digSet.push_back(point);
    }

    return digSet;
}
