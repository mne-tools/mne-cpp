//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     raw.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Ruben Doerfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref Raw: a continuous recording that reads its samples from a @ref RawSource.
 *
 * @ref Raw::read_raw_segment hands the requested sample window to the
 * source of the file format, which decodes it through the channel cals,
 * the compensator and the active projectors into a contiguous Eigen matrix.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Raw::~Raw()
{
}

//=============================================================================================================

void Raw::clear()
{
    info.clear();
    first_samp = -1;
    last_samp = -1;
    cals = RowVectorXd();
    source.reset();
    proj = MatrixXd();
    comp.clear();
    annotations.clear();
}

//=============================================================================================================

std::pair<VectorXd, VectorXd> Raw::get_annotation_spans() const
{
    const double firstTime = static_cast<double>(first_samp) / static_cast<double>(info.sfreq);
    VectorXd onsets(static_cast<Eigen::Index>(annotations.size()));
    VectorXd ends(onsets.size());
    for (std::size_t k = 0; k < annotations.size(); ++k) {
        onsets(static_cast<Eigen::Index>(k)) = annotations[k].onset - firstTime;
        ends(static_cast<Eigen::Index>(k)) = onsets(static_cast<Eigen::Index>(k)) + annotations[k].duration;
    }
    return {onsets, ends};
}

//=============================================================================================================

RawSource::~RawSource() = default;

//=============================================================================================================

bool Raw::read_raw_segment(MatrixXd& data,
                           MatrixXd& times,
                           std::int32_t from,
                           std::int32_t to,
                           const RowVectorXi& sel,
                           bool do_debug) const
{
    if (from == -1)
        from = this->first_samp;
    if (to == -1)
        to = this->last_samp;
    if (from < this->first_samp)
        from = this->first_samp;
    if (to > this->last_samp)
        to = this->last_samp;
    if (from > to) {
        mne::Log::warning("No data in this range {} ... {}  =  {:9.3f} ... {:9.3f} secs...", from, to, (static_cast<float>(from)) / this->info.sfreq, (static_cast<float>(to)) / this->info.sfreq);
        return false;
    }
    SparseMatrix<double> multSegment;
    return read_raw_segment(data, times, multSegment, from, to, sel, do_debug);
}

//=============================================================================================================

bool Raw::read_raw_segment(MatrixXd& data,
                           MatrixXd& times,
                           SparseMatrix<double>& multSegment,
                           std::int32_t from,
                           std::int32_t to,
                           const RowVectorXi& sel,
                           bool do_debug) const
{
    if (!source) {
        mne::Log::warning("No data source to read from");
        return false;
    }
    return source->read_segment(*this, data, times, multSegment, from, to, sel, do_debug);
}

//=============================================================================================================

bool Raw::read_raw_segment_times(MatrixXd& data,
                                 MatrixXd& times,
                                 float from,
                                 float to,
                                 const RowVectorXi& sel) const
{
    //
    //   Convert to samples
    //
    from = floor(static_cast<double>(from) * this->info.sfreq);
    to = ceil(static_cast<double>(to) * this->info.sfreq);
    //
    //   Read it
    //
    return this->read_raw_segment(data, times, static_cast<std::int32_t>(from), static_cast<std::int32_t>(to), sel);
}

//=============================================================================================================

int Raw::activate_projections()
{
    if (info.projs.empty()) {
        return 0;
    }
    for (Projection& projection : info.projs) {
        projection.active = true;
    }
    return info.make_projector(proj);
}

//=============================================================================================================

mne::Expected<void> Raw::apply_gradient_compensation(int grade)
{
    const int current = info.get_current_comp();
    if (current == grade) {
        return {};
    }
    if (!info.make_compensator(current, grade, comp)) {
        return mne::fail(mne::ErrorCode::Format, "cannot compensate from grade {} to grade {}", current, grade);
    }
    info.set_current_comp(grade);
    return {};
}

//=============================================================================================================
