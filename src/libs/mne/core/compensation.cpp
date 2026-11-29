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
 * @brief    Implementation of @ref Compensation: read / write of FIFFB_MNE_CTF_COMP_DATA blocks and the gradient-compensation matrix algebra.
 *
 * Implements the matrix lookups used by @c FiffRawData::compensate to
 * shift continuous data between CTF software-compensation grades.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compensation.h"

#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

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
    rowcals = MatrixXd();
    colcals = MatrixXd();
    data = NamedMatrix();
}

//=============================================================================================================

namespace
{

int uniqueChannel(const std::vector<ChannelInfo>& chs, const std::string& name)
{
    int found = -1;
    for (int i = 0; i < std::ssize(chs); ++i) {
        if (chs[i].ch_name == name) {
            if (found >= 0) {
                mne::Log::warning("Ambiguous channel {}", name);
                return -1;
            }
            found = i;
        }
    }
    if (found < 0)
        mne::Log::warning("Channel {} is not available in data", name);
    return found;
}

} // namespace

bool Compensation::calibrate(const std::vector<ChannelInfo>& chs)
{
    rowcals = MatrixXd::Ones(data.data.rows(), 1);
    colcals = MatrixXd::Ones(data.data.cols(), 1);
    if (save_calibrated)
        return true;
    for (Index col = 0; col < data.data.cols(); ++col) {
        const int p = uniqueChannel(chs, data.col_names[col]);
        if (p < 0)
            return false;
        colcals(col) = 1.0 / (static_cast<double>(chs[p].range) * chs[p].cal);
    }
    for (Index row = 0; row < data.data.rows(); ++row) {
        const int p = uniqueChannel(chs, data.row_names[row]);
        if (p < 0)
            return false;
        rowcals(row) = static_cast<double>(chs[p].range) * chs[p].cal;
    }
    data.data = rowcals.asDiagonal() * data.data * colcals.asDiagonal();
    return true;
}
