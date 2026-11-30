//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     inv_meas_data.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::InvMeasData.
 *
 * Implements construction, ownership of the contained measurement data
 * sets and the projection bookkeeping that the MNE C tools expected.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_meas_data.h"

#include "inv_meas_data_set.h"
#include <mne/mne/mne_inverse_operator.h>
#include <mne/mne/mne_types.h>
#include <mne/mne/mne_named_matrix.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_types.h>
#include <mne/core/transform.h>
#include <mne/core/channel_name.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <vector>
#include <sstream>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;


//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InvMeasData::InvMeasData()
: sfreq(0.0f)
, nchan(0)
, highpass(0.0f)
, lowpass(0.0f)
, op(nullptr)
, fwd(nullptr)
, ch_major(false)
, nset(0)
, current(nullptr)
{
    meas_date.secs = 0;
    meas_date.usecs = 0;
}

//=============================================================================================================

InvMeasData::~InvMeasData() = default;

//=============================================================================================================

void InvMeasData::adjust_baselines(float bmin, float bmax)
{
    if (!current)
        return;

    const float currentSfreq = 1.0f / current->tstep;
    const float tmin = current->tmin;
    const float tmax = current->tmin + (current->np - 1) / currentSfreq;

    int b1, b2;
    if (bmin < tmin)
        b1 = 0;
    else if (bmin > tmax)
        b1 = current->np;
    else {
        for (b1 = 0; b1 / currentSfreq + tmin < bmin; b1++)
            ;
        b1 = std::clamp(b1, 0, current->np);
    }
    if (bmax < tmin)
        b2 = 0;
    else if (bmax > tmax)
        b2 = current->np;
    else {
        for (b2 = current->np; b2 / currentSfreq + tmin > bmax; b2--)
            ;
        b2 = std::clamp(b2, 0, current->np);
    }

    Eigen::MatrixXf& bdata = current->data;
    if (b2 > b1) {
        for (int c = 0; c < nchan; c++) {
            float ave = 0.0f;
            for (int s = b1; s < b2; s++)
                ave += bdata(s, c);
            ave /= (b2 - b1);
            current->baselines[c] += ave;
            for (int s = 0; s < current->np; s++)
                bdata(s, c) -= ave;
        }
        mne::Log::info("\t{} : using baseline {:7.1f} ... {:7.1f} ms\n", current->comment.c_str() ? current->comment.c_str() : "unknown", 1000 * (tmin + b1 / sfreq), 1000 * (tmin + b2 / sfreq));
    }
}

//=============================================================================================================

bool InvMeasData::read_evoked_set(const std::filesystem::path& name,
                                  int set,
                                  MNEInverseOperator* op,
                                  MNENamedMatrix* fwd,
                                  const StringList& namesp,
                                  int nnamesp,
                                  InvMeasData& target,
                                  bool fresh)
/*
          * Read an evoked-response data file
          */
{
    /*
       * Read evoked data via Evoked (no baseline correction, no projection
       * — InvMeasData handles projections separately via MNEProjOp).
       */
    auto read = read_evoked(name, set - 1, {}, false);
    if (!read) {
        mne::Log::critical("{}", read.error().what());
        return false;
    }
    const Evoked& evoked = *read;

    /*
       * Extract fields from the Evoked object
       */
    const int nchan_file = evoked.info.nchan;
    const int nsamp = evoked.last - evoked.first + 1;
    const float sfreq = evoked.info.sfreq;
    const float dtmin = static_cast<float>(evoked.first) / sfreq;
    const float highpass = evoked.info.highpass;
    const float lowpass = evoked.info.lowpass;
    const int nave = evoked.nave;
    const int aspect_kind = evoked.aspect_kind;
    const std::vector<ChannelInfo>& chs = evoked.info.chs;
    const FiffId& id = evoked.info.meas_id;
    const MatrixXf data = evoked.data.cast<float>(); /* nchan × nsamp, already calibrated */
    const mne::Transform& devHeadT = evoked.info.dev_head_t;

    /*
     * Desired channels
     */
    StringList names;
    int nchan = 0;
    /*
       * Selected channels
       */
    Eigen::VectorXi sel;
    int stim14 = -1;
    /*
       * Other stuff
       */
    float tmin, tmax;
    int k, p, c, np, n1, n2;

    const char* trigger = std::getenv(MNE_ENV_TRIGGER_CH);
    const std::string_view stim14_name = trigger && *trigger ? trigger : MNE_DEFAULT_TRIGGER_CH;

    if (!fresh) {
        for (int i = 0; i < target.nchan; i++)
            names.push_back(target.chs[i].ch_name);
        nchan = target.nchan;
    } else {
        if (op) {
            names = op->eigen_fields.col_names;
            nchan = op->nchan;
        } else if (fwd) {
            names = fwd->collist;
            nchan = fwd->ncol();
        } else {
            names = namesp;
            nchan = nnamesp;
        }
        if (names.empty())
            nchan = 0;
    }

    if (!id.empty())
        mne::Log::info("\tMeasurement file id: {}\n", id.to_string());

    /*
       * Pick out the necessary channels
       */
    if (nchan > 0) {
        sel = Eigen::VectorXi::Constant(nchan, -1);
        for (c = 0; c < nchan_file; c++) {
            for (k = 0; k < nchan; k++) {
                if (sel[k] == -1 && (chs[c].ch_name == names[k])) {
                    sel[k] = c;
                    break;
                }
            }
            if (mne::same_channel(chs[c].ch_name, stim14_name)) {
                stim14 = c;
            }
        }
        for (k = 0; k < nchan; k++)
            if (sel[k] == -1) {
                mne::Log::critical("All channels needed were not in the MEG/EEG data file (first missing: {}).", names[k]);
                return false;
            }
    } else { /* Load all channels */
        sel.resize(nchan_file);
        sel.setZero();
        for (c = 0, nchan = 0; c < nchan_file; c++) {
            if (chs[c].kind == FIFFV_MEG_CH || chs[c].kind == FIFFV_EEG_CH) {
                sel[nchan] = c;
                nchan++;
            }
            if (mne::same_channel(chs[c].ch_name, stim14_name)) {
                stim14 = c;
            }
        }
    }
    /*
       * Cut the data to the analysis time range
       */
    n1 = 0;
    n2 = nsamp;
    np = n2 - n1;
    tmin = dtmin;
    tmax = dtmin + (np - 1) / sfreq;
    mne::Log::info("\tData time range: {:8.1f} ... {:8.1f} ms\n", 1000 * tmin, 1000 * tmax);
    /*
       * Just put it together
       */
    if (fresh) {
        target.filename = utf8_from_path(name);
        target.meas_id = id;
        /*
         * Getting starting time from measurement ID is not too accurate...
         */
        {
            FiffTime md;
            md.secs = evoked.info.meas_date[0];
            md.usecs = evoked.info.meas_date[1];
            if (md.secs != 0)
                target.meas_date = md;
            else if (!target.meas_id.empty())
                target.meas_date = target.meas_id.time;
            else {
                target.meas_date.secs = 0;
                target.meas_date.usecs = 0;
            }
        }
        target.lowpass = lowpass;
        target.highpass = highpass;
        target.nchan = nchan;
        target.sfreq = sfreq;

        if (!devHeadT.empty()) {
            target.meg_head_t = std::make_unique<mne::Transform>(devHeadT);
            mne::Log::info("\tUsing MEG <-> head transform from the present data set\n");
        }
        if (op != nullptr && !op->mri_head_t.empty()) { /* Copy if available */
            target.mri_head_t = std::make_unique<mne::Transform>(op->mri_head_t);
            mne::Log::info("\tPicked MRI <-> head transform from the inverse operator\n");
        }
        /*
         * Channel list
         */
        for (k = 0; k < nchan; k++) {
            target.chs.push_back(ChannelInfo());
            target.chs[k] = chs[sel[k]];
        }

        target.op = op;   /* Attach inverse operator */
        target.fwd = fwd; /* ...or a fwd operator */
        if (op) {         /* Attach the projection operator and CTF compensation info to the data, too */
            target.proj = MNEProjOp::read(name);
            if (target.proj && !target.proj->items.empty()) {
                mne::Log::info("\tLoaded projection from {}:\n", mne::utf8_from_path(name));
                std::ostringstream report;
                target.proj->report(report, "\t\t");
                mne::Log::info("{}", report.str());
            }
        } else {
            target.proj = MNEProjOp::read(name);
            if (target.proj && !target.proj->items.empty()) {
                mne::Log::info("\tLoaded projection from {}:\n", mne::utf8_from_path(name));
                std::ostringstream report;
                target.proj->report(report, "\t\t");
                mne::Log::info("{}", report.str());
            }
            target.comp = MNECTFCompDataSet::read(name);
            if (!target.comp) {
                return false;
            }
            if (target.comp->ncomp > 0)
                mne::Log::info("\tRead {} compensation data sets from {}\n", target.comp->ncomp, mne::utf8_from_path(name));
        }
        /*
         * Bad channels — already read by Evoked via FiffStream::read_meas_info()
         */
        {
            target.badlist = evoked.info.bads;
            target.bad = Eigen::VectorXi::Zero(target.nchan);

            for (const auto& bad_name : target.badlist) {
                for (k = 0; k < target.nchan; k++) {
                    if (mne::iequals(target.chs[k].ch_name, bad_name)) {
                        target.bad[k] = 1;
                        break;
                    }
                }
            }
            mne::Log::info("\t{} bad channels read from {}{}{}", target.badlist.size(), mne::utf8_from_path(name),
                           target.badlist.empty() ? "" : ": ", mne::join(target.badlist, " "));
        }
    }
    /*
       * New data set is created anyway
       */
    auto dataset = std::make_unique<InvMeasDataSet>();
    dataset->tmin = tmin;
    dataset->tstep = 1.0 / sfreq;
    dataset->first = n1;
    dataset->np = np;
    dataset->nave = nave;
    dataset->kind = aspect_kind;
    dataset->data = Eigen::MatrixXf::Zero(np, nchan);
    dataset->comment = evoked.comment;
    dataset->baselines = Eigen::VectorXf::Zero(nchan);
    /*
       * Pick data from all channels
       */
    for (k = 0; k < nchan; k++) {
        /*
         * Shift the response
         */
        for (p = 0; p < np; p++)
            dataset->data(p, k) = data(sel[k], p + n1);
    }
    /*
       * Pick the digital trigger channel, too
       */
    if (stim14 >= 0) {
        dataset->stim14 = Eigen::VectorXf(np);
        for (p = 0; p < np; p++) /* Copy the data and correct for the possible non-unit calibration */
            dataset->stim14[p] = data(stim14, p + n1) / chs[stim14].cal;
    }
    const std::string comment = dataset->comment.empty() ? std::string("unknown") : dataset->comment;
    target.sets.push_back(std::move(dataset));
    target.nset++;
    if (fresh)
        target.current = target.sets.front().get();
    mne::Log::info("\t{} dataset {} from {}", fresh ? "Loaded" : "Added", comment, mne::utf8_from_path(name));
    return true;
}

//=============================================================================================================

std::unique_ptr<InvMeasData> InvMeasData::mne_read_meas_data(const std::filesystem::path& name,
                                                             int set,
                                                             MNEInverseOperator* op,
                                                             MNENamedMatrix* fwd,
                                                             const StringList& namesp,
                                                             int nnamesp)
{
    auto data = std::make_unique<InvMeasData>();
    if (!read_evoked_set(name, set, op, fwd, namesp, nnamesp, *data, true))
        return nullptr;
    return data;
}

//=============================================================================================================

bool InvMeasData::mne_read_meas_data_add(const std::filesystem::path& name,
                                         int set,
                                         MNEInverseOperator* op,
                                         MNENamedMatrix* fwd,
                                         const StringList& namesp,
                                         int nnamesp,
                                         InvMeasData& add_to)
{
    return read_evoked_set(name, set, op, fwd, namesp, nnamesp, add_to, false);
}
