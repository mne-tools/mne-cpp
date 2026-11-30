//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     projection.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref Projection: read / write of one FIFFB_PROJ_ITEM block and the projector-combination helpers.
 *
 * Multiple @ref Projection instances form @c info['projs'] and are
 * combined into one projection operator by @c make_projector at raw /
 * evoked load time.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "projection.h"

#include "channel_name.h"
#include "constants.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <stdio.h>
#include <mne/math/linalg.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <map>
#include <string>
#include <algorithm>
#include <iterator>
#include <vector>
#include <set>
#include <cmath>
#include <array>
#include <stdexcept>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;


//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Projection::Projection()
: kind(-1)
, active(false)
, desc("")
{
}

//=============================================================================================================

Projection::Projection(const Projection& p_Projection)
: kind(p_Projection.kind)
, active(p_Projection.active)
, desc(p_Projection.desc)
, data(p_Projection.data)
{
}

//=============================================================================================================

Projection::Projection(std::int32_t p_kind, bool p_active, std::string p_desc, NamedMatrix& p_data)
: kind(p_kind)
, active(p_active)
, desc(std::move(p_desc))
, data(p_data)
{
}

//=============================================================================================================

Projection::~Projection()
{
}

//=============================================================================================================

void Projection::activate_projs(std::vector<Projection>& p_qListProjection)
{
    // Activate the projection items
    for (Projection& proj : p_qListProjection)
        proj.active = true;

    Log::info("\t{} projection items activated.\n", p_qListProjection.size());
}

//=============================================================================================================

std::int32_t Projection::make_projector(const std::vector<Projection>& projs, const StringList& ch_names, MatrixXd& proj, const StringList& bads, MatrixXd& U)
{
    std::int32_t nchan = static_cast<int>(ch_names.size());
    if (nchan == 0) {
        throw std::invalid_argument("No channel names specified");
    }

    //    if(proj)
    //        delete proj;
    proj = MatrixXd::Identity(nchan, nchan);
    std::int32_t nproj = 0;
    U = MatrixXd();

    //
    //   Check trivial cases first
    //
    if (projs.size() == 0)
        return 0;

    std::int32_t nvec = 0;
    std::int32_t k;
    for (k = 0; k < std::ssize(projs); ++k) {
        if (projs[k].active) {
            ++nproj;
            nvec += projs[k].data.nrow;
        }
    }

    if (nproj == 0) {
        Log::warning("Projection::make_projector - No projectors nproj=0\n");
        return 0;
    }

    if (nvec <= 0) {
        Log::warning("Projection::make_projector - No rows in projector matrices found nvec<=0\n");
        return 0;
    }

    //
    //   Pick the appropriate entries
    //
    MatrixXd vecs = MatrixXd::Zero(nchan, nvec);
    nvec = 0;
    std::int32_t nonzero = 0;
    std::int32_t p, c, i, j, v;
    double onesize;
    bool isBad = false;
    RowVectorXi sel(nchan);
    RowVectorXi vecSel(nchan);
    sel.setConstant(-1);
    vecSel.setConstant(-1);
    for (k = 0; k < std::ssize(projs); ++k) {
        if (projs[k].active) {
            Projection one = projs[k];

            const std::set<std::string> unique(one.data.col_names.begin(), one.data.col_names.end());
            if (one.data.col_names.size() != unique.size()) {
                Log::warning("Channel name list in projection item {} contains duplicate items", k);
                return 0;
            }

            //
            // Get the two selection vectors to pick correct elements from
            // the projection vectors omitting bad channels
            //
            sel.resize(nchan);
            vecSel.resize(nchan);
            sel.setConstant(-1);
            vecSel.setConstant(-1);
            p = 0;
            for (c = 0; c < nchan; ++c) {
                for (i = 0; i < static_cast<int>(one.data.col_names.size()); ++i) {
                    if (same_channel(ch_names[c], one.data.col_names[i])) {
                        isBad = false;
                        for (j = 0; j < static_cast<int>(bads.size()); ++j) {
                            if (same_channel(ch_names[c], bads[j])) {
                                isBad = true;
                            }
                        }

                        if (!isBad && sel[p] != c) {
                            sel[p] = c;
                            vecSel[p] = i;
                            ++p;
                        }
                    }
                }
            }
            sel.conservativeResize(p);
            vecSel.conservativeResize(p);
            //
            // If there is something to pick, pickit
            //
            if (sel.cols() > 0)
                for (v = 0; v < one.data.nrow; ++v)
                    for (i = 0; i < p; ++i)
                        vecs(sel[i], nvec + v) = one.data.data(v, vecSel[i]);

            //
            //   Rescale for more straightforward detection of small singular values
            //
            for (v = 0; v < one.data.nrow; ++v) {
                onesize = sqrt((vecs.col(nvec + v).transpose() * vecs.col(nvec + v))(0, 0));
                if (onesize > 0.0) {
                    vecs.col(nvec + v) = vecs.col(nvec + v) / onesize;
                    ++nonzero;
                }
            }
            nvec += one.data.nrow;
        }
    }
    //
    //   Check whether all of the vectors are exactly zero
    //
    if (nonzero == 0)
        return 0;

    //
    //   Reorthogonalize the vectors
    //
    JacobiSVD<MatrixXd> svd(vecs.block(0, 0, vecs.rows(), nvec), ComputeFullU);
    //Sort singular values and singular vectors
    VectorXd S = svd.singularValues();
    MatrixXd t_U = svd.matrixU();
    Linalg::sort<double>(S, t_U);

    //
    //   Throw away the linearly dependent guys
    //
    nproj = 0;
    for (k = 0; k < S.size(); ++k)
        if (S[k] / S[0] > 1e-2)
            ++nproj;

    U = t_U.block(0, 0, t_U.rows(), nproj);

    //
    //   Here is the celebrated result
    //
    proj -= U * U.transpose();

    return nproj;
}

//=============================================================================================================

std::int32_t Projection::make_projector(const std::vector<Projection>& projs, const StringList& ch_names, MatrixXd& proj, const StringList& bads)
{
    MatrixXd U;
    return make_projector(projs, ch_names, proj, bads, U);
}

//=============================================================================================================
