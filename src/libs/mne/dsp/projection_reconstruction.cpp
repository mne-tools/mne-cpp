//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     projection_reconstruction.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of reconstruct_proj.
 *
 * Adapted from the reconstruct_proj of mne/_fiff/proj.py and _map_meg_or_eeg_channels of
 * mne/forward/_field_interpolation.py of MNE-Python (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "projection_reconstruction.h"
#include "sss/maxwell_filter.h"

#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>
#include <mne/core/epochs.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/fwd/compute/sensor_coil.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/field_map.h>
#include <mne/fwd/forward.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <limits>
#include <regex>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// LOCAL DEFINITIONS
//=============================================================================================================

namespace
{

/** Whether two projectors are the same apart from being active, as _proj_equal(check_active=False). */
bool same_projection(const Projection& a, const Projection& b)
{
    return a.kind == b.kind && a.desc == b.desc && a.data.nrow == b.data.nrow && a.data.ncol == b.data.ncol && a.data.row_names == b.data.row_names && a.data.col_names == b.data.col_names && a.data.data == b.data.data;
}

//=============================================================================================================

/** The projectors marked active, as make_projector of MNE-Python takes every projector it is given. */
std::vector<Projection> activated(std::vector<Projection> projs)
{
    for (Projection& proj : projs) {
        proj.active = true;
    }
    return projs;
}

//=============================================================================================================

/** Whether average reference projectors cover all of @p eeg_names, as _has_eeg_average_ref_proj. */
bool has_average_reference(const std::vector<Projection>& projs, const StringList& eeg_names)
{
    static const std::regex average("^Average .* reference$");
    StringList found;
    for (const Projection& proj : projs) {
        if (proj.kind == FIFFV_PROJ_ITEM_EEG_AVREF || std::regex_match(proj.desc, average)) {
            found.insert(found.end(), proj.data.col_names.begin(), proj.data.col_names.end());
        }
    }
    return !eeg_names.empty() && std::ranges::all_of(eeg_names, [&found](const std::string& name) { return std::ranges::contains(found, name); });
}

//=============================================================================================================

/** The projected data, the rows of the channels of @p info. */
void apply_projector(const std::vector<Projection>& projs, const Info& info, const std::vector<MatrixXd*>& blocks)
{
    MatrixXd projector;
    if (Projection::make_projector(activated(projs), info.ch_names, projector, info.bads) == 0) {
        return;
    }
    for (MatrixXd* block : blocks) {
        *block = projector * *block;
    }
}

//=============================================================================================================

constexpr double kGradStd = 5e-13;
constexpr double kMagStd = 20e-15;
constexpr double kEegStd = 1e-6;

bool is_gradiometer(const ChannelInfo& ch)
{
    return ch.unit == FIFF_UNIT_T_M;
}

/** The ad hoc noise of the field mapping, as _make_field_mapping_noise. */
VectorXd field_mapping_noise(const std::vector<ChannelInfo>& chs)
{
    VectorXd stds(static_cast<Index>(chs.size()));
    for (std::size_t k = 0; k < chs.size(); ++k) {
        stds(static_cast<Index>(k)) = chs[k].kind == FIFFV_EEG_CH ? kEegStd : (is_gradiometer(chs[k]) ? kGradStd : kMagStd);
    }
    return stds;
}

//=============================================================================================================

/** The rank of the field covariance @p cov of the channels @p chs, as _compute_rank_int(Covariance, rank, info). */
Expected<int> field_covariance_rank(const MatrixXd& cov, const std::vector<ChannelInfo>& chs, const std::vector<Projection>& projs, const ReconstructionRank& rank)
{
    // The channel types of _picks_by_type(meg_combined=True, ref_meg=False): MEG when there are magnetometers and
    // gradiometers, else either; EEG
    std::vector<int> mags;
    std::vector<int> grads;
    std::vector<int> eegs;
    for (int k = 0; k < static_cast<int>(chs.size()); ++k) {
        if (chs[k].kind == FIFFV_MEG_CH) {
            (is_gradiometer(chs[k]) ? grads : mags).push_back(k);
        } else if (chs[k].kind == FIFFV_EEG_CH) {
            eegs.push_back(k);
        }
    }
    std::vector<std::pair<std::string, std::vector<int>>> types;
    if (!mags.empty() && !grads.empty()) {
        std::vector<int> meg;
        std::ranges::merge(mags, grads, std::back_inserter(meg));
        types.emplace_back("meg", meg);
    } else if (!mags.empty()) {
        types.emplace_back("mag", mags);
    } else if (!grads.empty()) {
        types.emplace_back("grad", grads);
    }
    if (!eegs.empty()) {
        types.emplace_back("eeg", eegs);
    }

    int total = 0;
    for (const auto& [type, picks] : types) {
        const int n = static_cast<int>(picks.size());
        if (const auto given = rank.ranks.find(type); given != rank.ranks.end()) {
            if (given->second > n || given->second < 0) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reconstruct_proj: the rank {} of {} is not in 0 ... {} channels", given->second, type, n)));
            }
            total += given->second;
            continue;
        }
        StringList names;
        for (const int k : picks) {
            names.push_back(chs[static_cast<std::size_t>(k)].ch_name);
        }
        MatrixXd proj_op;
        const int nproj = Projection::make_projector(projs, names, proj_op);
        if (rank.from_info) {
            total += (type != "eeg" && rank.sss_rank >= 0 ? rank.sss_rank : n) - nproj;
            continue;
        }
        // Estimated: the projected covariance scaled per channel type (magnetometers 1e12, gradiometers 1e11, EEG 1e5),
        // its singular values above n * max * eps
        MatrixXd sub = cov(picks, picks);
        if (nproj > 0) {
            sub = proj_op * sub * proj_op.transpose();
        }
        VectorXd scales(n);
        for (int i = 0; i < n; ++i) {
            const ChannelInfo& ch = chs[static_cast<std::size_t>(picks[static_cast<std::size_t>(i)])];
            scales(i) = ch.kind == FIFFV_EEG_CH ? 1e5 : (is_gradiometer(ch) ? 1e11 : 1e12);
        }
        sub = scales.asDiagonal() * sub * scales.asDiagonal();
        const VectorXd singular = JacobiSVD<MatrixXd>(sub).singularValues();
        const double tol = static_cast<double>(n) * singular.maxCoeff() * std::numeric_limits<double>::epsilon();
        total += static_cast<int>((singular.array() > tol).count());
    }
    return total;
}

//=============================================================================================================

/** The rows of the gain matrix of @p forward of the channels @p names, in that order. */
Expected<MatrixXd> gain_rows(const Forward& forward, const StringList& names)
{
    MatrixXd gain(static_cast<Index>(names.size()), forward.sol.data.cols());
    for (std::size_t k = 0; k < names.size(); ++k) {
        const auto row = std::ranges::find_if(forward.sol.row_names, [&names, k](const std::string& name) { return same_channel(name, names[k]); });
        if (row == forward.sol.row_names.end() || forward.sol.data.rows() != static_cast<Index>(forward.sol.row_names.size())) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reconstruct_proj: the forward solution has no channel {}", names[k])));
        }
        gain.row(static_cast<Index>(k)) = forward.sol.data.row(row - forward.sol.row_names.begin());
    }
    return gain;
}

//=============================================================================================================

/** The mapping of the channels @p chs onto themselves through the field of a sphere about @p center (fitted to the
 *  head shape when none), as the geometry-based _map_meg_or_eeg_channels. */
Expected<MatrixXd> sphere_mapping(const Info& info,
                                  const std::vector<ChannelInfo>& chs,
                                  bool meg,
                                  std::optional<Vector3d>& center,
                                  std::unique_ptr<SensorCoilSet>& templates,
                                  const MatrixXd& proj_op,
                                  bool average_reference,
                                  bool fast)
{
    if (!center) {
        const Expected<std::pair<double, Vector3d>> sphere = fit_sphere_to_headshape(info);
        if (!sphere) {
            return std::unexpected(sphere.error());
        }
        center = sphere->second;
    }
    std::unique_ptr<SensorCoilSet> coils;
    if (meg) {
        if (!templates) {
            templates = SensorCoilSet::read_coil_defs(resource_path("general/coilDefinitions/coil_def.dat"));
            if (!templates) {
                return std::unexpected(Error(ErrorCode::NotFound, "reconstruct_proj: the coil definitions coil_def.dat cannot be read"));
            }
        }
        coils = templates->create_meg_coils(chs, static_cast<int>(chs.size()), FWD_COIL_ACCURACY_NORMAL, info.dev_head_t);
    } else {
        coils = SensorCoilSet::create_eeg_els(chs, static_cast<int>(chs.size()));
    }
    if (!coils || coils->ncoil() != static_cast<int>(chs.size())) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("reconstruct_proj: no sensor definitions of the {} channels", meg ? "MEG" : "EEG")));
    }
    return FieldMap::computeSensorMapping(*coils, *coils, *center, proj_op, meg, average_reference, fast ? 50 : 100);
}

//=============================================================================================================

Expected<std::vector<std::string>> reconstruct(Info& info,
                                               const std::vector<MatrixXd*>& blocks,
                                               const std::optional<std::vector<Projection>>& projs,
                                               bool fast,
                                               const std::optional<Vector3d>& origin,
                                               const Forward* forward = nullptr,
                                               const ReconstructionRank& rank = {})
{
    for (const MatrixXd* block : blocks) {
        if (block->rows() != info.nchan) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reconstruct_proj: {} rows of data for {} channels", block->rows(), info.nchan)));
        }
    }
    if (info.ch_names.empty()) {
        return std::vector<std::string>();
    }

    // Step 1: apply the projectors, as apply_proj(projs)
    std::vector<Projection> selected;
    if (!projs) {
        if (info.projs.empty()) {
            return std::vector<std::string>();
        }
        if (!std::ranges::all_of(info.projs, &Projection::active)) {
            apply_projector(info.projs, info, blocks);
            Projection::activate_projs(info.projs);
        }
    } else {
        if (projs->empty()) {
            return std::vector<std::string>();
        }
        std::vector<std::size_t> to_apply;
        for (const Projection& proj : *projs) {
            const auto found = std::ranges::find_if(info.projs, [&proj](const Projection& p) { return same_projection(p, proj); });
            if (found == info.projs.end()) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reconstruct_proj: the projector '{}' is not one of the info", proj.desc)));
            }
            const auto index = static_cast<std::size_t>(found - info.projs.begin());
            MatrixXd single;
            if (!found->active && Projection::make_projector(activated({*found}), info.ch_names, single, info.bads) > 0 && !std::ranges::contains(to_apply, index)) {
                to_apply.push_back(index);
            }
            selected.push_back(*found);
        }
        if (!to_apply.empty()) {
            std::vector<Projection> applied;
            for (std::size_t k = 0; k < info.projs.size(); ++k) {
                if (info.projs[k].active || std::ranges::contains(to_apply, k)) {
                    applied.push_back(info.projs[k]);
                }
            }
            apply_projector(applied, info, blocks);
            for (const std::size_t k : to_apply) {
                info.projs[k].active = true;
            }
        }
    }
    // All projectors when none are given, as the info itself; else the active ones
    std::vector<Projection> mapping_projs;
    for (const Projection& proj : info.projs) {
        if (!projs || proj.active) {
            mapping_projs.push_back(proj);
        }
    }
    mapping_projs = activated(std::move(mapping_projs));

    // Step 2: map the good MEG and the good EEG channels onto themselves, as _map_meg_or_eeg_channels
    std::unique_ptr<SensorCoilSet> templates;
    std::optional<Vector3d> center = origin;
    std::vector<std::string> reconstructed;
    for (const bool meg : {true, false}) {
        std::vector<int> picks;
        std::vector<ChannelInfo> chs;
        StringList names;
        for (int k = 0; k < info.nchan; ++k) {
            const ChannelInfo& ch = info.chs[k];
            const bool kind = meg ? (ch.kind == FIFFV_MEG_CH || (ch.kind == FIFFV_REF_MEG_CH && !info.comps.empty())) : ch.kind == FIFFV_EEG_CH;
            if (kind && !std::ranges::contains(info.bads, ch.ch_name)) {
                picks.push_back(k);
                chs.push_back(ch);
                names.push_back(ch.ch_name);
            }
        }
        if (picks.empty()) {
            continue;
        }
        MatrixXd unused;
        if (projs && Projection::make_projector(activated(selected), names, unused) == 0) {
            continue;
        }

        MatrixXd proj_op;
        Projection::make_projector(mapping_projs, names, proj_op);
        const bool average_reference = !meg && has_average_reference(mapping_projs, names);
        MatrixXd mapping;
        if (forward) {
            // The field covariance of the forward solution, as _map_meg_or_eeg_channels(forward=forward, rank=rank)
            const Expected<MatrixXd> gain = gain_rows(*forward, names);
            if (!gain) {
                return std::unexpected(gain.error());
            }
            const MatrixXd field_covariance = *gain * gain->transpose();
            const Expected<int> covariance_rank = field_covariance_rank(field_covariance, chs, mapping_projs, rank);
            if (!covariance_rank) {
                return std::unexpected(covariance_rank.error());
            }
            mapping = FieldMap::computeFieldCovarianceMapping(field_covariance, field_mapping_noise(chs), proj_op, *covariance_rank, average_reference);
        } else {
            const Expected<MatrixXd> sphere = sphere_mapping(info, chs, meg, center, templates, proj_op, average_reference, fast);
            if (!sphere) {
                return std::unexpected(sphere.error());
            }
            mapping = *sphere;
        }
        if (mapping.rows() != static_cast<Index>(picks.size()) || mapping.cols() != static_cast<Index>(picks.size())) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("reconstruct_proj: no field mapping of the {} channels", meg ? "MEG" : "EEG")));
        }

        for (MatrixXd* block : blocks) {
            const MatrixXd picked = (*block)(picks, Eigen::placeholders::all);
            (*block)(picks, Eigen::placeholders::all) = mapping * picked;
        }
        reconstructed.insert(reconstructed.end(), names.begin(), names.end());
    }
    return reconstructed;
}

//=============================================================================================================

std::vector<MatrixXd*> epoch_blocks(Epochs& epochs)
{
    std::vector<MatrixXd*> blocks;
    for (const std::shared_ptr<EpochData>& epoch : epochs) {
        if (epoch) {
            blocks.push_back(&epoch->data);
        }
    }
    return blocks;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Info& info, MatrixXd& data, const std::optional<std::vector<Projection>>& projs, bool fast, const std::optional<Vector3d>& origin)
{
    return reconstruct(info, {&data}, projs, fast, origin);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Evoked& evoked, const std::optional<std::vector<Projection>>& projs, bool fast, const std::optional<Vector3d>& origin)
{
    return reconstruct(evoked.info, {&evoked.data}, projs, fast, origin);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Epochs& epochs, Info& info, const std::optional<std::vector<Projection>>& projs, bool fast, const std::optional<Vector3d>& origin)
{
    return reconstruct(info, epoch_blocks(epochs), projs, fast, origin);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Info& info, MatrixXd& data, const Forward& forward, const std::optional<std::vector<Projection>>& projs, const ReconstructionRank& rank)
{
    return reconstruct(info, {&data}, projs, false, std::nullopt, &forward, rank);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Evoked& evoked, const Forward& forward, const std::optional<std::vector<Projection>>& projs, const ReconstructionRank& rank)
{
    return reconstruct(evoked.info, {&evoked.data}, projs, false, std::nullopt, &forward, rank);
}

//=============================================================================================================

Expected<std::vector<std::string>> mne::reconstruct_proj(Epochs& epochs, Info& info, const Forward& forward, const std::optional<std::vector<Projection>>& projs, const ReconstructionRank& rank)
{
    return reconstruct(info, epoch_blocks(epochs), projs, false, std::nullopt, &forward, rank);
}
