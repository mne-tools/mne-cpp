//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     forward_compensator.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Johannes Behrens <behrens@neoscan-solutions.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2017
 * @brief    ForwardCompensator implementation — wraps a base field/grad function pair, evaluates it on both primary and reference coils, and emits the CTF/4D software-gradiometer compensated result.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "forward_compensator.h"

#include <mne/base/log.h>
#include <mne/fwd/fwd_ctf_comp_data_set.h>
#include <mne/io/fiff/fiff_types.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

namespace
{
constexpr int FAIL = -1;
constexpr int OK = 0;
}

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ForwardCompensator::ForwardCompensator()
: field(nullptr)
, vec_field(nullptr)
, field_grad(nullptr)
, client(nullptr)
{
}

//=============================================================================================================

ForwardCompensator::~ForwardCompensator() = default;

//=============================================================================================================

int ForwardCompensator::fwd_comp_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> res, void* client)
{
    ForwardCompensator* comp = static_cast<ForwardCompensator*>(client);

    if (!comp->field) {
        mne::Log::warning("Field computation function is missing in fwd_comp_field");
        return FAIL;
    }
    /*
       * First compute the field in the primary set of coils
       */
    if (comp->field(rd, Q, coils, res, comp->client) == FAIL)
        return FAIL;
    /*
       * Compensation needed?
       */
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->set || !comp->set->current)
        return OK;
    /*
       * Workspace needed?
       */
    if (comp->work.size() == 0)
        comp->work.resize(comp->comp_coils->ncoil());
    /*
       * Compute the field in the compensation coils
       */
    if (comp->field(rd, Q, *comp->comp_coils, comp->work, comp->client) == FAIL)
        return FAIL;
    /*
       * Compute the compensated field
       */
    return comp->set->apply(true, res, comp->work);
}

//=============================================================================================================

int ForwardCompensator::fwd_make_ctf_comp_coils(FwdCTFCompDataSet* set,
                                                SensorCoilSet* coils,
                                                SensorCoilSet* comp_coils)
{
    std::vector<ChannelInfo> chs;
    std::vector<ChannelInfo> compchs;
    int nchan = 0;
    int ncomp = 0;
    int k, res;

    if (!set)
        return OK;
    if (!coils || coils->ncoil() <= 0) {
        mne::Log::warning("Coil data missing in fwd_make_ctf_comp_coils");
        return FAIL;
    }

    for (k = 0; k < coils->ncoil(); k++) {
        chs.push_back(ChannelInfo());
        SensorCoil* coil = coils->coils[k].get();
        chs[k].ch_name = coil->chname;
        chs[k].chpos.coil_type = coil->type;
        chs[k].kind = (coil->coil_class == FWD_COILC_EEG) ? FIFFV_EEG_CH : FIFFV_MEG_CH;
    }
    nchan = coils->ncoil();
    if (comp_coils && comp_coils->ncoil() > 0) {
        for (k = 0; k < comp_coils->ncoil(); k++) {
            compchs.push_back(ChannelInfo());
            SensorCoil* coil = comp_coils->coils[k].get();
            compchs[k].ch_name = coil->chname;
            compchs[k].chpos.coil_type = coil->type;
            compchs[k].kind = (coil->coil_class == FWD_COILC_EEG) ? FIFFV_EEG_CH : FIFFV_MEG_CH;
        }
        ncomp = comp_coils->ncoil();
    }
    res = set->make_comp(chs, nchan, compchs, ncomp);

    return res;
}

//=============================================================================================================

std::unique_ptr<ForwardCompensator> ForwardCompensator::fwd_make_comp_data(FwdCTFCompDataSet* set,
                                                                           SensorCoilSet* coils,
                                                                           SensorCoilSet* comp_coils,
                                                                           fwdFieldFunc field,
                                                                           fwdVecFieldFunc vec_field,
                                                                           fwdFieldGradFunc field_grad,
                                                                           void* client)
{
    auto comp = std::make_unique<ForwardCompensator>();

    if (set)
        comp->set = std::make_shared<FwdCTFCompDataSet>(*set);

    if (comp_coils)
        comp->comp_coils = comp_coils->dup_coil_set();
    else
        mne::Log::warning("No coils to duplicate");
    comp->field = field;
    comp->vec_field = vec_field;
    comp->field_grad = field_grad;
    comp->client = client;

    if (fwd_make_ctf_comp_coils(comp->set.get(), coils, comp->comp_coils.get()) != OK)
        return nullptr;
    return comp;
}

//=============================================================================================================

int ForwardCompensator::fwd_comp_field_vec(const Eigen::Vector3f& rd, SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> res, void* client)
{
    ForwardCompensator* comp = static_cast<ForwardCompensator*>(client);

    if (!comp->vec_field) {
        mne::Log::warning("Field computation function is missing in fwd_comp_field_vec");
        return FAIL;
    }
    /*
       * First compute the field in the primary set of coils
       */
    if (comp->vec_field(rd, coils, res, comp->client) == FAIL)
        return FAIL;
    /*
       * Compensation needed?
       */
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->set || !comp->set->current)
        return OK;
    /*
       * Need workspace?
       */
    if (comp->vec_work.size() == 0)
        comp->vec_work.resize(3, comp->comp_coils->ncoil());
    /*
       * Compute the field at the compensation sensors
       */
    if (comp->vec_field(rd, *comp->comp_coils, comp->vec_work, comp->client) == FAIL)
        return FAIL;
    /*
       * Compute the compensated field of three orthogonal dipoles
       */
    for (int k = 0; k < 3; k++) {
        Eigen::VectorXf resRow = res.row(k).transpose();
        Eigen::VectorXf workRow = comp->vec_work.row(k).transpose();
        if (comp->set->apply(true, resRow, workRow) == FAIL)
            return FAIL;
        res.row(k) = resRow.transpose();
    }
    return OK;
}

//=============================================================================================================

int ForwardCompensator::fwd_comp_field_grad(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> res, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad, void* client)
{
    ForwardCompensator* comp = static_cast<ForwardCompensator*>(client);

    if (!comp->field_grad) {
        mne::Log::critical("Field and gradient computation function is missing in fwd_comp_field_grad");
        return FAIL;
    }
    /*
     * First compute the field in the primary set of coils
     */
    if (comp->field_grad(rd, Q, coils, res, xgrad, ygrad, zgrad, comp->client) == FAIL)
        return FAIL;
    /*
     * Compensation needed?
     */
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->set || !comp->set->current)
        return OK;
    /*
     * Workspace needed?
     */
    if (comp->work.size() == 0)
        comp->work.resize(comp->comp_coils->ncoil());
    if (comp->vec_work.size() == 0)
        comp->vec_work.resize(3, comp->comp_coils->ncoil());
    /*
     * Compute the field in the compensation coils
     */
    Eigen::VectorXf vw0 = comp->vec_work.row(0).transpose();
    Eigen::VectorXf vw1 = comp->vec_work.row(1).transpose();
    Eigen::VectorXf vw2 = comp->vec_work.row(2).transpose();
    if (comp->field_grad(rd, Q, *comp->comp_coils, comp->work, vw0, vw1, vw2, comp->client) == FAIL)
        return FAIL;
    comp->vec_work.row(0) = vw0.transpose();
    comp->vec_work.row(1) = vw1.transpose();
    comp->vec_work.row(2) = vw2.transpose();
    /*
     * Compute the compensated field
     */
    if (comp->set->apply(true, res, comp->work) != OK)
        return FAIL;

    vw0 = comp->vec_work.row(0).transpose();
    if (comp->set->apply(true, xgrad, vw0) != OK)
        return FAIL;

    vw1 = comp->vec_work.row(1).transpose();
    if (comp->set->apply(true, ygrad, vw1) != OK)
        return FAIL;

    vw2 = comp->vec_work.row(2).transpose();
    if (comp->set->apply(true, zgrad, vw2) != OK)
        return FAIL;

    return OK;
}
