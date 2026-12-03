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
#include <mne/core/channel_name.h>
#include <mne/io/fiff/fiff_types.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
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
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->is_compensated())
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
    return comp->apply_compensation(res, comp->work);
}

//=============================================================================================================

int ForwardCompensator::make_compensation(const std::vector<Compensation>& comps,
                                          SensorCoilSet* coils,
                                          SensorCoilSet* comp_coils)
{
    comp_matrix.resize(0, 0);
    comp_sel.resize(0);
    comp_kind = MNE_CTFV_COMP_NONE;

    if (comps.empty())
        return OK;
    if (!coils || coils->ncoil() <= 0) {
        mne::Log::warning("Coil data missing in make_compensation");
        return FAIL;
    }
    // The coils stand for their channels; without compensation coils, the main coils are compensated from themselves
    SensorCoilSet* sources = comp_coils && comp_coils->ncoil() > 0 ? comp_coils : coils;

    mne::Log::info("Setting up compensation data...\n");
    const int ncoil = coils->ncoil();
    Eigen::VectorXi grades = Eigen::VectorXi::Constant(ncoil, MNE_CTFV_COMP_NONE);
    int need_comp = 0;
    int first_comp = MNE_CTFV_COMP_NONE;
    for (int k = 0; k < ncoil; k++) {
        const SensorCoil& coil = *coils->coils[k];
        if (coil.coil_class == FWD_COILC_EEG)
            continue;
        grades[k] = coil.type >> 16;
        if (grades[k] != MNE_CTFV_COMP_NONE) {
            if (first_comp == MNE_CTFV_COMP_NONE)
                first_comp = grades[k];
            else if (grades[k] != first_comp) {
                mne::Log::critical("We do not support nonuniform compensation yet.");
                return FAIL;
            }
            need_comp++;
        }
    }
    if (need_comp == 0) {
        mne::Log::info("\tNo compensation set. Nothing more to do.\n");
        return OK;
    }
    mne::Log::info("\t{} out of {} channels have the compensation set.\n", need_comp, ncoil);

    const auto found = std::ranges::find_if(comps, [first_comp](const Compensation& c) { return c.kind == first_comp; });
    if (found == comps.end()) {
        mne::Log::critical("Did not find the desired compensation data : grade {}", first_comp);
        return FAIL;
    }
    const NamedMatrix& data = found->data;
    mne::Log::info("\tDesired compensation data (grade {}) found.\n", first_comp);

    Eigen::VectorXi sel(data.data.cols());
    for (Eigen::Index j = 0; j < data.data.cols(); j++) {
        const std::string& name = data.col_names[static_cast<std::size_t>(j)];
        sel[j] = -1;
        for (int p = 0; p < sources->ncoil(); p++) {
            if (name == sources->coils[p]->chname) {
                sel[j] = p;
                break;
            }
        }
        if (sel[j] < 0) {
            mne::Log::critical("Compensation channel {} not found", name);
            return FAIL;
        }
    }
    mne::Log::info("\tAll compensation channels found.\n");

    Eigen::MatrixXf matrix = Eigen::MatrixXf::Zero(ncoil, data.data.cols());
    for (int k = 0; k < ncoil; k++) {
        if (grades[k] == MNE_CTFV_COMP_NONE)
            continue;
        const int row = mne::channel_index(data.row_names, coils->coils[k]->chname);
        if (row < 0) {
            mne::Log::critical("Channel {} not found in the compensation data.", coils->coils[k]->chname);
            return FAIL;
        }
        matrix.row(k) = data.data.row(row).cast<float>();
    }
    comp_matrix = std::move(matrix);
    comp_sel = std::move(sel);
    comp_kind = found->kind;
    mne::Log::info("\tCompensation set up.\n");
    return OK;
}

//=============================================================================================================

int ForwardCompensator::apply_compensation(Eigen::Ref<Eigen::VectorXf> res, const Eigen::Ref<const Eigen::VectorXf>& comp_res) const
{
    if (!is_compensated())
        return OK;
    if (res.size() != comp_matrix.rows() || (comp_sel.size() > 0 && comp_sel.maxCoeff() >= comp_res.size())) {
        mne::Log::critical("Compensation data dimension mismatch: {} fields and {} compensation fields for a {} x {} compensation.",
                           res.size(), comp_res.size(), comp_matrix.rows(), comp_matrix.cols());
        return FAIL;
    }
    const Eigen::VectorXf picked = comp_res(comp_sel);
    res -= comp_matrix * picked;
    return OK;
}

//=============================================================================================================

std::unique_ptr<ForwardCompensator> ForwardCompensator::fwd_make_comp_data(const std::vector<Compensation>& comps,
                                                                           SensorCoilSet* coils,
                                                                           SensorCoilSet* comp_coils,
                                                                           fwdFieldFunc field,
                                                                           fwdVecFieldFunc vec_field,
                                                                           fwdFieldGradFunc field_grad,
                                                                           void* client)
{
    auto comp = std::make_unique<ForwardCompensator>();

    if (comp_coils)
        comp->comp_coils = comp_coils->dup_coil_set();
    else
        mne::Log::warning("No coils to duplicate");
    comp->field = field;
    comp->vec_field = vec_field;
    comp->field_grad = field_grad;
    comp->client = client;

    if (comp->make_compensation(comps, coils, comp->comp_coils.get()) != OK)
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
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->is_compensated())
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
        if (comp->apply_compensation(resRow, workRow) == FAIL)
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
    if (!comp->comp_coils || comp->comp_coils->ncoil() <= 0 || !comp->is_compensated())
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
    if (comp->apply_compensation(res, comp->work) != OK)
        return FAIL;

    vw0 = comp->vec_work.row(0).transpose();
    if (comp->apply_compensation(xgrad, vw0) != OK)
        return FAIL;

    vw1 = comp->vec_work.row(1).transpose();
    if (comp->apply_compensation(ygrad, vw1) != OK)
        return FAIL;

    vw2 = comp->vec_work.row(2).transpose();
    if (comp->apply_compensation(zgrad, vw2) != OK)
        return FAIL;

    return OK;
}
