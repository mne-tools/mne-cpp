//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     evoked.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July 2012
 * @brief    Implementation of @ref Evoked: read / write of one FIFFB_EVOKED block plus baseline / projector / pick operations.
 *
 * Drop-in counterpart of @c mne.Evoked in MNE-Python.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "evoked.h"

#include "channel_name.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/math/numerics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <utility>
#include <cmath>
#include <format>
#include <iterator>
#include <string_view>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Evoked::Evoked()
: nave(-1)
, aspect_kind(-1)
, first(-1)
, last(-1)
, baseline(std::make_pair(-1.0f, -1.0f))
{
}

//=============================================================================================================

Evoked::Evoked(const Evoked& p_Evoked)
: info(p_Evoked.info)
, nave(p_Evoked.nave)
, aspect_kind(p_Evoked.aspect_kind)
, first(p_Evoked.first)
, last(p_Evoked.last)
, comment(p_Evoked.comment)
, times(p_Evoked.times)
, data(p_Evoked.data)
, proj(p_Evoked.proj)
, baseline(p_Evoked.baseline)
{
}

//=============================================================================================================

Evoked::~Evoked()
{
}

//=============================================================================================================

void Evoked::clear()
{
    info.clear();
    nave = -1;
    aspect_kind = -1;
    first = -1;
    last = -1;
    comment.clear();
    times = RowVectorXf();
    data = MatrixXd();
    proj = MatrixXd();
}

//=============================================================================================================

Evoked Evoked::pick_channels(const StringList& include,
                             const StringList& exclude) const
{
    if (include.size() == 0 && exclude.size() == 0)
        return Evoked(*this);

    RowVectorXi sel = Info::pick_channels(this->info.ch_names, include, exclude);
    if (sel.cols() == 0) {
        Log::warning("Warning : No channels match the selection.\n");
        return Evoked(*this);
    }

    Evoked res(*this);
    //
    //   Modify the measurement info
    //
    res.info = Info(res.info.pick_info(sel));
    //
    //   Create the reduced data set
    //
    MatrixXd selBlock = MatrixXd::Zero(sel.cols(), res.data.cols());
    for (std::int32_t l = 0; l < sel.cols(); ++l) {
        if (sel(0, l) < res.data.rows()) {
            selBlock.block(l, 0, 1, selBlock.cols()) = res.data.block(sel(0, l), 0, 1, selBlock.cols());
        } else {
            Log::warning("Evoked::pick_channels - Warning : Selected channel index out of bound.\n");
        }
    }
    res.data.resize(sel.cols(), res.data.cols());
    res.data = selBlock;

    return res;
}

//=============================================================================================================

mne::Expected<Evoked> Evoked::crop(double tmin, double tmax) const
{
    if (tmin > tmax) {
        return mne::fail(mne::ErrorCode::InvalidArgument, "tmin ({}) must be less than or equal to tmax ({})", tmin, tmax);
    }
    // Each bound a half sample past its nearest sample, as mne.utils._time_mask
    const double sfreq = info.sfreq;
    const double from = std::round(tmin * sfreq) / sfreq - 0.5 / sfreq;
    const double to = std::round(tmax * sfreq) / sfreq + 0.5 / sfreq;
    Eigen::Index begin = 0;
    while (begin < times.size() && times[begin] < from) {
        ++begin;
    }
    Eigen::Index end = begin;
    while (end < times.size() && times[end] <= to) {
        ++end;
    }
    if (end == begin) {
        return mne::fail(mne::ErrorCode::InvalidArgument, "no samples remain between tmin {} and tmax {} (the data span {} to {} s)", tmin, tmax,
                         times.size() > 0 ? times[0] : 0.0f, times.size() > 0 ? times[times.size() - 1] : 0.0f);
    }
    Evoked res(*this);
    res.data = data.middleCols(begin, end - begin);
    res.times = times.segment(begin, end - begin);
    res.first = first + static_cast<std::int32_t>(begin);
    res.last = res.first + static_cast<std::int32_t>(end - begin) - 1;
    return res;
}

//=============================================================================================================

void Evoked::setInfo(const Info& p_info,
                     bool applyProj)
{
    info = p_info;
    //
    // Set up projection
    //
    if (info.projs.size() == 0 || !applyProj) {
        Log::info("\tNo projector specified for these data.\n");
        this->proj = MatrixXd();
    } else {
        //   Create the projector
        MatrixXd projection;
        std::int32_t nproj = info.make_projector(projection);
        if (nproj == 0) {
            Log::warning("\tThe projection vectors do not apply to these channels\n");
            this->proj = MatrixXd();
        } else {
            Log::info("\tCreated an SSP operator (subspace dimension = {})\n", nproj);
            this->proj = projection;
        }

        //   The projection items have been activated
        Projection::activate_projs(info.projs);
    }
}

//=============================================================================================================

Evoked& Evoked::operator+=(const MatrixXd& newData)
{
    //Init matrix if necessary
    if (nave == -1 || nave == 0) {
        data = MatrixXd::Zero(newData.rows(), newData.cols());
    }

    if (data.cols() == newData.cols() && data.rows() == newData.rows()) {
        //Revert old averaging
        data = data * nave;

        //Do new averaging
        data += newData;
        if (nave <= 0) {
            nave = 1;
        } else {
            nave++;
        }

        data /= nave;
    }

    return *this;
}

//=============================================================================================================

Evoked Evoked::combine(const std::vector<Evoked>& evokeds, CombineWeights weights)
{
    VectorXd w(evokeds.size());
    double naveSum = 0.0;
    for (const Evoked& e : evokeds) {
        naveSum += e.nave;
    }
    for (int i = 0; i < std::ssize(evokeds); ++i) {
        w(i) = weights == CombineWeights::Nave ? evokeds[i].nave / naveSum
                                               : 1.0 / static_cast<double>(evokeds.size());
    }
    return combine(evokeds, w);
}

//=============================================================================================================

Evoked Evoked::combine(const std::vector<Evoked>& evokeds, const VectorXd& weights)
{
    if (evokeds.empty() || weights.size() != std::ssize(evokeds)) {
        Log::warning("[Evoked::combine] weights must be the same size as the evoked list.");
        return Evoked();
    }
    const Evoked& ref = evokeds.front();
    for (const Evoked& e : evokeds) {
        if (e.info.ch_names != ref.info.ch_names || e.times.size() != ref.times.size() || (e.times - ref.times).cwiseAbs().maxCoeff() > 1e-6f) {
            Log::warning("[Evoked::combine] All evoked data must have the same channels and times.");
            return Evoked();
        }
    }

    Evoked res(ref);
    res.data = MatrixXd::Zero(ref.data.rows(), ref.data.cols());
    double invNave = 0.0;
    std::string comment;
    for (int i = 0; i < std::ssize(evokeds); ++i) {
        const Evoked& e = evokeds[i];
        const double w = weights(i);
        res.data += w * e.data;
        invNave += w * w / e.nave;
        for (const std::string& bad : e.info.bads) {
            if (!mne::has_channel(res.info.bads, bad)) {
                res.info.bads.push_back(bad);
            }
        }

        const bool unitWeight = std::abs(std::abs(w) - 1.0) <= 1e-8 + 1e-5;
        const std::string weight = unitWeight ? std::string() : std::format("{:.3f} \u00d7 ", std::abs(w));
        const std::string_view sign = w >= 0.0 ? (i == 0 ? "" : " + ") : (i == 0 ? "-" : " - ");
        if (e.comment.contains(" + ")) {
            std::format_to(std::back_inserter(comment), "{}{}({})", sign, weight, e.comment);
        } else {
            std::format_to(std::back_inserter(comment), "{}{}{}", sign, weight, e.comment.empty() ? std::string_view("unknown") : std::string_view(e.comment));
        }
    }
    for (std::size_t at = comment.find(" - - "); at != std::string::npos; at = comment.find(" - - ", at + 3)) {
        comment.replace(at, 5, " + ");
    }
    res.comment = std::move(comment);
    res.nave = static_cast<std::int32_t>(std::lround(1.0 / invNave));
    return res;
}

//=============================================================================================================

void Evoked::applyBaselineCorrection(std::pair<float, float>& p_baseline)
{
    // Skip baseline correction if sentinel value (-1, -1) or equal bounds are passed
    if (p_baseline.first == p_baseline.second) {
        Log::info("\tNo baseline correction applied\n");
        return;
    }

    // Run baseline correction
    Log::info("Applying baseline correction ... (mode: mean)\n");
    static_assert(!decltype(data)::IsRowMajor);
    Numerics::rescale(MatrixView<double>(data.data(), data.rows(), data.cols()), {this->times.data(), static_cast<std::size_t>(this->times.size())}, p_baseline, "mean");
    this->baseline = p_baseline;
}
