//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fit_projections.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Definition of the SSP projection items of a dipole fit (MNE-C mne_lin_proj.c, dipole_fit_setup.c).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fit_projections.h"

#include <mne/base/log.h>
#include <mne/core/channel_name.h>
#include <mne/core/named_matrix.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

/** The number of projection vectors of an item. */
int itemVectorCount(const Projection& item)
{
    return static_cast<int>(item.data.data.rows());
}

/**
 * Whether an item projects MEG (true) or EEG (false) channels, as MNE-C mne_proj_op_add_item decides it:
 * the average EEG reference is EEG; otherwise an item naming EEG but no MEG channels is EEG, any other is MEG.
 */
bool itemIsMeg(const Projection& item)
{
    if (item.kind == FIFFV_MNE_PROJ_ITEM_EEG_AVREF)
        return false;
    bool has_meg = false;
    bool has_eeg = false;
    for (const auto& name : item.data.col_names) {
        if (name.starts_with("EEG"))
            has_eeg = true;
        if (name.starts_with("MEG"))
            has_meg = true;
    }
    return has_meg || !has_eeg;
}

/** Whether an item has a non-zero entry for at least one of the channels (MNE-C mne_proj_item_affect). */
bool itemAffects(const Projection& item, std::span<const std::string> list)
{
    if (itemVectorCount(item) == 0)
        return false;

    for (const auto& name : list) {
        for (Index p = 0; p < item.data.data.cols(); ++p) {
            if (item.data.col_names[p] == name && (item.data.data.col(p).array() != 0.0).any())
                return true;
        }
    }
    return false;
}

/** The number of active projection vectors with a non-zero entry for one of the channels (MNE-C mne_proj_op_affect). */
int affectedVectorCount(const std::vector<Projection>& projs, std::span<const std::string> names)
{
    int naff = 0;
    for (const auto& item : projs)
        if (item.active && itemAffects(item, names))
            naff += itemVectorCount(item);
    return naff;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<std::vector<Projection>> detail::read_fit_projections(const std::vector<std::filesystem::path>& files,
                                                                    std::span<const ChannelInfo> chs)
{
    const bool has_eeg = std::ranges::any_of(chs, [](const ChannelInfo& ch) { return ch.kind == FIFFV_EEG_CH; });

    std::vector<Projection> all;
    if (files.empty() && !has_eeg)
        return all;

    for (const auto& file : files) {
        FIFFStream stream(file);
        if (!stream.open())
            return mne::fail(mne::ErrorCode::Io, "cannot read the projection in {}", mne::utf8_from_path(file));
        std::vector<Projection> one = stream.read_proj(stream.dirtree());
        stream.close();
        if (one.empty()) {
            mne::Log::info("No linear projection information in {}.", mne::utf8_from_path(file));
        } else {
            mne::Log::info("Loaded projection from {}:", mne::utf8_from_path(file));
            mne::Log::info("{}", report_projections(one, "\t"));
            for (Projection& item : one) {
                item.active = true;
                all.push_back(std::move(item));
            }
        }
    }

    if (has_eeg && std::ranges::none_of(all, [](const Projection& it) { return it.kind == FIFFV_MNE_PROJ_ITEM_EEG_AVREF; })) {
        if (auto avref = average_eeg_reference(chs)) {
            mne::Log::info("Average EEG reference projection added:");
            mne::Log::info("{}", report_projections({*avref}, "\t"));
            all.push_back(std::move(*avref));
        }
    }
    StringList names;
    names.reserve(chs.size());
    for (const auto& ch : chs)
        names.push_back(ch.ch_name);
    if (!all.empty() && affectedVectorCount(all, names) == 0) {
        mne::Log::info("Projection will not have any effect on selected channels. Projection omitted.");
        all.clear();
    }
    return all;
}

//=============================================================================================================

std::optional<Projection> detail::average_eeg_reference(std::span<const ChannelInfo> chs)
{
    StringList names;
    for (const auto& ch : chs)
        if (ch.kind == FIFFV_EEG_CH)
            names.push_back(ch.ch_name);
    const auto eegcount = static_cast<int>(names.size());
    if (eegcount == 0) {
        mne::Log::critical("No EEG channels specified for average reference.");
        return std::nullopt;
    }

    // The single-precision value of MNE-C
    const auto value = static_cast<float>(1.0f / std::sqrt(static_cast<double>(eegcount)));
    NamedMatrix vectors(1, eegcount, StringList(), names, MatrixXd::Constant(1, eegcount, value));
    return Projection(FIFFV_MNE_PROJ_ITEM_EEG_AVREF, true, "Average EEG reference", vectors);
}

//=============================================================================================================

std::string detail::report_projections(const std::vector<Projection>& projs, const std::string& tag, bool list_data, const StringList& exclude)
{
    std::ostringstream out;
    if (projs.empty()) {
        out << "Empty operator\n";
        return out.str();
    }

    for (std::size_t k = 0; k < projs.size(); k++) {
        const auto& it = projs[k];
        if (list_data && !tag.empty())
            out << tag << "\n";
        if (!tag.empty())
            out << tag;
        out << "# " << (k + 1) << " : " << it.desc << " : " << itemVectorCount(it) << " vecs : " << it.data.data.cols() << " chs "
            << (itemIsMeg(it) ? "MEG" : "EEG") << " "
            << (it.active ? "active" : "idle") << "\n";
        if (list_data && !tag.empty())
            out << tag << "\n";
        if (list_data) {
            const NamedMatrix& vecs = it.data;
            const auto ncol = static_cast<int>(vecs.data.cols());
            for (int q = 0; q < ncol; q++) {
                out << std::format("{:<10}", vecs.col_names[q]);
                out << (q < ncol - 1 ? " " : "\n");
            }
            for (int p = 0; p < vecs.data.rows(); p++)
                for (int q = 0; q < ncol; q++) {
                    const bool found = mne::has_channel(exclude, vecs.col_names[q]);
                    out << std::format("{:10.5g} ", found ? 0.0 : vecs.data(p, q));
                    out << (q < ncol - 1 ? " " : "\n");
                }
            if (!tag.empty())
                out << tag << "\n";
        }
    }
    return out.str();
}
