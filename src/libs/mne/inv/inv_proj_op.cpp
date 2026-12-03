//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     inv_proj_op.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::InvProjOp.
 *
 * Implements list management, the orthonormalisation that turns the
 * user-supplied SSP vectors into a projector and the in-place application
 * to dense matrices or @ref mne::FwdNamedMatrix instances.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_proj_op.h"

#include "inv_cov_matrix.h"
#include <mne/fwd/fwd_named_matrix.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/channel_name.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <algorithm>
#include <span>
#include <sstream>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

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
        for (Eigen::Index p = 0; p < item.data.data.cols(); ++p) {
            if (item.data.col_names[p] == name && (item.data.data.col(p).array() != 0.0).any())
                return true;
        }
    }
    return false;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InvProjOp::InvProjOp()
: nvec(0)
{
}

//=============================================================================================================

InvProjOp::~InvProjOp()
{
}

//=============================================================================================================

void InvProjOp::free_proj()
{
    proj_data.resize(0, 0);

    names.clear();
    nvec = 0;
}

//=============================================================================================================

void InvProjOp::combine(const InvProjOp& from)
{
    for (const auto& it : from.items) {
        add_item(it.data, it.kind, it.desc);
    }
}

//=============================================================================================================

void InvProjOp::add_item(const FwdNamedMatrix& vecs, int kind, const std::string& desc, bool is_active)
{
    add_item(NamedMatrix(vecs.nrow(), vecs.ncol(), vecs.rowlist, vecs.collist, vecs.data.cast<double>()), kind, desc, is_active);
}

//=============================================================================================================

void InvProjOp::add_item(const NamedMatrix& vecs, int kind, const std::string& desc, bool is_active)
{
    Projection& new_item = items.emplace_back();
    new_item.active = is_active;
    new_item.data = vecs;
    new_item.desc = desc;
    new_item.kind = kind;

    free_proj(); /* These data are not valid any more */
}

//=============================================================================================================

std::unique_ptr<InvProjOp> InvProjOp::dup() const
/*
 * Provide a duplicate (item data only)
 */
{
    auto res = std::make_unique<InvProjOp>();

    for (const auto& it : items) {
        res->add_item(it.data, it.kind, it.desc, it.active);
    }
    return res;
}

//=============================================================================================================

std::unique_ptr<InvProjOp> InvProjOp::create_average_eeg_ref(std::span<const ChannelInfo> chs)
{
    StringList names;
    for (const auto& ch : chs)
        if (ch.kind == FIFFV_EEG_CH)
            names.push_back(ch.ch_name);
    const auto eegcount = static_cast<int>(names.size());
    if (eegcount == 0) {
        mne::Log::critical("No EEG channels specified for average reference.");
        return nullptr;
    }

    Eigen::MatrixXf vec_data = Eigen::MatrixXf::Constant(1, eegcount, 1.0f / sqrt(static_cast<double>(eegcount)));

    StringList emptyList;
    auto vecs = FwdNamedMatrix::build(emptyList, names, vec_data);

    auto op = std::make_unique<InvProjOp>();
    op->add_item(*vecs, FIFFV_MNE_PROJ_ITEM_EEG_AVREF, "Average EEG reference");

    return op;
}

//=============================================================================================================

int InvProjOp::affect(std::span<const std::string> list) const
{
    int naff = 0;
    for (const auto& item : items)
        if (item.active && itemAffects(item, list))
            naff += itemVectorCount(item);
    return naff;
}

//=============================================================================================================

int InvProjOp::affect_chs(std::span<const ChannelInfo> chs) const
{
    StringList list;
    list.reserve(chs.size());
    for (const auto& ch : chs)
        list.push_back(ch.ch_name);
    return affect(list);
}

//=============================================================================================================

bool InvProjOp::project_vector(Eigen::Ref<Eigen::VectorXf> vec, bool do_complement) const
{
    if (items.empty() || nvec <= 0)
        return true;

    if (names.size() != static_cast<std::size_t>(vec.size())) {
        mne::Log::critical("Data vector size does not match projection operator");
        return false;
    }

    const Eigen::VectorXf proj = proj_data.transpose() * (proj_data * vec);
    if (do_complement)
        vec -= proj;
    else
        vec = proj;
    return true;
}

//=============================================================================================================

std::unique_ptr<InvProjOp> InvProjOp::read_from_node(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& start)
/*
     * Load all the linear projection data
     */
{
    std::vector<std::shared_ptr<FIFFDirNode>> proj;
    std::shared_ptr<FIFFDirNode> start_node;
    std::vector<std::shared_ptr<FIFFDirNode>> items;
    std::shared_ptr<FIFFDirNode> node;
    int k;
    std::string item_desc;
    int global_nchan, item_nchan;
    StringList item_names;
    int item_kind;
    int item_nvec;
    int item_active;
    std::optional<FIFFTag> t_pTag;

    if (!start || start->empty())
        start_node = stream.dirtree();
    else
        start_node = start;

    auto op = std::make_unique<InvProjOp>();
    proj = start_node->dir_tree_find(FIFFB_PROJ);
    if (proj.size() == 0 || proj[0]->empty()) /* The caller must recognize an empty projection */
        return op;
    /*
        * Only the first projection block is recognized
        */
    items = proj[0]->dir_tree_find(FIFFB_PROJ_ITEM);
    if (items.size() == 0 || items[0]->empty()) /* The caller must recognize an empty projection */
        return op;
    /*
        * Get a common number of channels
        */
    node = proj[0];
    if (t_pTag = node->find_tag(stream, FIFF_NCHAN); !t_pTag)
        global_nchan = 0;
    else {
        global_nchan = *t_pTag->to_int();
    }
    /*
       * Proceess each item
       */
    for (k = 0; k < std::ssize(items); k++) {
        node = items[k];
        /*
        * Complicated procedure for getting the description
        */
        item_desc.clear();

        if (t_pTag = node->find_tag(stream, FIFF_NAME); t_pTag) {
            item_desc += t_pTag->to_string();
        }

        /*
            * Take the first line of description if it exists
            */
        if (t_pTag = node->find_tag(stream, FIFF_DESCRIPTION); t_pTag) {
            const std::string desc_tag = t_pTag->to_string();
            if (!item_desc.empty())
                item_desc += ' ';
            item_desc += desc_tag.substr(0, desc_tag.find('\n'));
        }
        /*
        * Possibility to override number of channels here
        */
        if (t_pTag = node->find_tag(stream, FIFF_NCHAN); !t_pTag) {
            item_nchan = global_nchan;
        } else {
            item_nchan = *t_pTag->to_int();
        }
        if (item_nchan <= 0) {
            mne::Log::critical("Number of channels incorrectly specified for one of the projection items.");
            return nullptr;
        }
        /*
            * Take care of the channel names
            */
        if (t_pTag = node->find_tag(stream, FIFF_PROJ_ITEM_CH_NAME_LIST); !t_pTag) {
            return nullptr;
        }

        item_names = FIFFStream::split_name_list(t_pTag->to_string());

        if (static_cast<int>(item_names.size()) != item_nchan) {
            mne::Log::critical("Channel name list incorrectly specified for proj item # {}", k + 1);
            item_names.clear();
            return nullptr;
        }
        /*
            * Kind of item
            */
        if (t_pTag = node->find_tag(stream, FIFF_PROJ_ITEM_KIND); !t_pTag) {
            return nullptr;
        }
        item_kind = *t_pTag->to_int();
        /*
            * How many vectors
            */
        if (t_pTag = node->find_tag(stream, FIFF_PROJ_ITEM_NVEC); !t_pTag) {
            return nullptr;
        }
        item_nvec = *t_pTag->to_int();
        /*
            * The projection data
            */
        if (t_pTag = node->find_tag(stream, FIFF_PROJ_ITEM_VECTORS); !t_pTag) {
            return nullptr;
        }

        MatrixXf item_vectors = t_pTag->to_float_matrix().transpose();
        if (item_vectors.rows() != item_nvec || item_vectors.cols() != item_nchan) {
            mne::Log::critical("Projection item # {} stores a {} x {} matrix for {} vectors of {} channels",
                               k + 1, item_vectors.rows(), item_vectors.cols(), item_nvec, item_nchan);
            return nullptr;
        }

        /*
            * Is this item active?
            */
        if (t_pTag = node->find_tag(stream, FIFF_MNE_PROJ_ITEM_ACTIVE); t_pTag) {
            item_active = *t_pTag->to_int();
        } else
            item_active = false;
        /*
        * Ready to add
        */
        StringList emptyList;
        auto item = FwdNamedMatrix::build(emptyList, item_names, item_vectors);
        op->add_item(*item, item_kind, item_desc, item_active);
    }

    return op;
}

//=============================================================================================================

std::unique_ptr<InvProjOp> InvProjOp::read(const std::filesystem::path& name)
{
    FIFFStream stream(name);

    if (!stream.open())
        return nullptr;

    std::shared_ptr<FIFFDirNode> t_default;
    auto res = read_from_node(stream, t_default);

    stream.close();

    return res;
}

//=============================================================================================================

void InvProjOp::report_data(std::ostream& out, const std::string& tag, bool list_data, const StringList& exclude) const
/*
     * Output info about the projection operator
     */
{
    int p, q;
    bool found;

    if (items.empty()) {
        out << "Empty operator\n";
        return;
    }

    for (std::size_t k = 0; k < items.size(); k++) {
        const auto& it = items[k];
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

            for (q = 0; q < ncol; q++) {
                out << std::format("{:<10}", vecs.col_names[q]);
                out << (q < ncol - 1 ? " " : "\n");
            }
            for (p = 0; p < vecs.data.rows(); p++)
                for (q = 0; q < ncol; q++) {
                    found = mne::has_channel(exclude, vecs.col_names[q]);
                    out << std::format("{:10.5g} ", found ? 0.0 : vecs.data(p, q));
                    out << (q < ncol - 1 ? " " : "\n");
                }
            if (list_data && !tag.empty())
                out << tag << "\n";
        }
    }
    return;
}

//=============================================================================================================

void InvProjOp::report(std::ostream& out, const std::string& tag) const
{
    report_data(out, tag, false, StringList());
}

//=============================================================================================================

void InvProjOp::assign_channels(std::span<const std::string> list)
{
    free_proj(); /* Compiled data is no longer valid */
    names.assign(list.begin(), list.end());
}

//=============================================================================================================

namespace
{

void clear_channel_group(Eigen::Ref<Eigen::VectorXf> data, const StringList& ch_names, std::string_view prefix)
{
    for (std::size_t k = 0; k < ch_names.size(); k++)
        if (ch_names[k].starts_with(prefix))
            data[static_cast<Eigen::Index>(k)] = 0.0;
}

constexpr float USE_LIMIT = 1e-5f;
constexpr float SMALL_VALUE = 1e-4f;

/**
 * Picks the values of one projection vector for the named channels, zero where the item has no
 * entry (MNE-C mne_pick_from_named_vector).
 */
bool pick_item_values(const Projection& item, Eigen::Index row, std::span<const std::string> pick_names, Eigen::Ref<Eigen::VectorXf> res)
{
    const StringList& item_names = item.data.col_names;
    if (item_names.empty()) {
        mne::Log::critical("No names present in vector. Cannot pick.");
        return false;
    }
    res.setZero();
    for (std::size_t k = 0; k < pick_names.size(); ++k) {
        const auto it = std::ranges::find(item_names, pick_names[k]);
        if (it != item_names.end())
            res[static_cast<Eigen::Index>(k)] = static_cast<float>(item.data.data(row, std::distance(item_names.begin(), it)));
    }
    return true;
}

} // anonymous namespace

bool InvProjOp::make_proj(const StringList& bad)
{
    using RowMatrixXf = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

    int k, p, q, r, nvec_total;
    RowMatrixXf vv_meg_mat;
    Eigen::VectorXf sing_meg_vec;
    RowMatrixXf vv_eeg_mat;
    Eigen::VectorXf sing_eeg_vec;
    int nvec_meg;
    int nvec_eeg;
    float size;
    int nzero;

    proj_data.resize(0, 0);
    nvec = 0;

    const auto nch = static_cast<int>(names.size());
    if (nch == 0 || items.empty())
        return true;

    nvec_total = affect(names);
    if (nvec_total == 0)
        return true;

    RowMatrixXf mat_meg_mat = RowMatrixXf::Zero(nvec_total, nch);
    RowMatrixXf mat_eeg_mat = RowMatrixXf::Zero(nvec_total, nch);

    for (k = 0, nvec_meg = nvec_eeg = 0; k < static_cast<int>(items.size()); k++) {
        if (items[k].active && itemAffects(items[k], names)) {
            if (itemIsMeg(items[k])) {
                for (p = 0; p < itemVectorCount(items[k]); p++, nvec_meg++) {
                    Eigen::Map<Eigen::VectorXf> res_meg(mat_meg_mat.row(nvec_meg).data(), nch);
                    if (!pick_item_values(items[k], p, names, res_meg))
                        return false;
                }
            } else {
                for (p = 0; p < itemVectorCount(items[k]); p++, nvec_eeg++) {
                    Eigen::Map<Eigen::VectorXf> res_eeg(mat_eeg_mat.row(nvec_eeg).data(), nch);
                    if (!pick_item_values(items[k], p, names, res_eeg))
                        return false;
                }
            }
        }
    }
    /*
     * Replace bad channel entries with zeroes
     */
    for (q = 0; q < static_cast<int>(bad.size()); q++)
        for (r = 0; r < nch; r++)
            if (names[r] == bad[q]) {
                for (p = 0; p < nvec_meg; p++)
                    mat_meg_mat(p, r) = 0.0;
                for (p = 0; p < nvec_eeg; p++)
                    mat_eeg_mat(p, r) = 0.0;
            }
    /*
     * Scale the rows so that detection of linear dependence becomes easy
     */
    for (p = 0, nzero = 0; p < nvec_meg; p++) {
        size = mat_meg_mat.row(p).norm();
        if (size > 0) {
            mat_meg_mat.row(p) /= size;
        } else
            nzero++;
    }
    if (nzero == nvec_meg) {
        mat_meg_mat.resize(0, 0);
        nvec_meg = 0;
    }
    for (p = 0, nzero = 0; p < nvec_eeg; p++) {
        size = mat_eeg_mat.row(p).norm();
        if (size > 0) {
            mat_eeg_mat.row(p) /= size;
        } else
            nzero++;
    }
    if (nzero == nvec_eeg) {
        mat_eeg_mat.resize(0, 0);
        nvec_eeg = 0;
    }
    if (nvec_meg + nvec_eeg == 0) {
        mne::Log::warning("No projection remains after excluding bad channels. Omitting projection.");
        return true;
    }
    /*
     * Proceed to SVD
     */
    if (nvec_meg > 0) {
        Eigen::JacobiSVD<Eigen::MatrixXf> svd(mat_meg_mat.topRows(nvec_meg), Eigen::ComputeFullV);
        sing_meg_vec = svd.singularValues();
        vv_meg_mat = svd.matrixV().transpose().topRows(nvec_meg);
    }
    if (nvec_eeg > 0) {
        Eigen::JacobiSVD<Eigen::MatrixXf> svd(mat_eeg_mat.topRows(nvec_eeg), Eigen::ComputeFullV);
        sing_eeg_vec = svd.singularValues();
        vv_eeg_mat = svd.matrixV().transpose().topRows(nvec_eeg);
    }
    /*
     * Check for linearly dependent vectors
     */
    for (p = 0, nvec = 0; p < nvec_meg; p++, nvec++)
        if (sing_meg_vec[p] / sing_meg_vec[0] < USE_LIMIT)
            break;
    for (p = 0; p < nvec_eeg; p++, nvec++)
        if (sing_eeg_vec[p] / sing_eeg_vec[0] < USE_LIMIT)
            break;
    proj_data = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>::Zero(nvec, nch);
    for (p = 0, nvec = 0; p < nvec_meg; p++, nvec++) {
        if (sing_meg_vec[p] / sing_meg_vec[0] < USE_LIMIT)
            break;
        for (k = 0; k < nch; k++) {
            if (std::fabs(vv_meg_mat(p, k)) < SMALL_VALUE)
                proj_data(nvec, k) = 0.0;
            else
                proj_data(nvec, k) = vv_meg_mat(p, k);
        }
        clear_channel_group(Eigen::Map<Eigen::VectorXf>(proj_data.row(nvec).data(), nch), names, "EEG");
    }
    for (p = 0; p < nvec_eeg; p++, nvec++) {
        if (sing_eeg_vec[p] / sing_eeg_vec[0] < USE_LIMIT)
            break;
        for (k = 0; k < nch; k++) {
            if (std::fabs(vv_eeg_mat(p, k)) < SMALL_VALUE)
                proj_data(nvec, k) = 0.0;
            else
                proj_data(nvec, k) = vv_eeg_mat(p, k);
        }
        clear_channel_group(Eigen::Map<Eigen::VectorXf>(proj_data.row(nvec).data(), nch), names, "MEG");
    }
    /*
     * Make sure that the stimulus channels are not modified
     */
    for (k = 0; k < nch; k++)
        if (names[k].starts_with("STI")) {
            for (p = 0; p < nvec; p++)
                proj_data(p, k) = 0.0;
        }

    return true;
}

//=============================================================================================================

bool InvProjOp::project_dvector(Eigen::Ref<Eigen::VectorXd> vec, bool do_complement) const
{
    if (nvec <= 0)
        return true;

    if (names.size() != static_cast<std::size_t>(vec.size())) {
        mne::Log::critical("Data vector size does not match projection operator");
        return false;
    }

    const Eigen::MatrixXd u = proj_data.cast<double>();
    const Eigen::VectorXd proj = u.transpose() * (u * vec);
    if (do_complement)
        vec -= proj;
    else
        vec = proj;
    return true;
}

//=============================================================================================================

mne::Expected<std::unique_ptr<InvProjOp>> InvProjOp::make_projection(const std::vector<std::filesystem::path>& projnames,
                                                                     std::span<const ChannelInfo> chs)
{
    const bool has_eeg = std::ranges::any_of(chs, [](const ChannelInfo& ch) { return ch.kind == FIFFV_EEG_CH; });

    if (projnames.empty() && !has_eeg)
        return nullptr;

    std::unique_ptr<InvProjOp> all;

    for (const auto& projname : projnames) {
        std::unique_ptr<InvProjOp> one(InvProjOp::read(projname));
        if (!one)
            return mne::fail(mne::ErrorCode::Io, "cannot read the projection in {}", mne::utf8_from_path(projname));
        if (one->items.empty()) {
            mne::Log::info("No linear projection information in {}.", mne::utf8_from_path(projname));
        } else {
            mne::Log::info("Loaded projection from {}:", mne::utf8_from_path(projname));
            {
                std::ostringstream report;
                one->report(report, "\t");
                mne::Log::info("{}", report.str());
            }
            if (!all)
                all = std::make_unique<InvProjOp>();
            all->combine(*one);
        }
    }

    if (has_eeg) {
        const bool found = all && std::ranges::any_of(all->items, [](const Projection& it) { return it.kind == FIFFV_MNE_PROJ_ITEM_EEG_AVREF; });
        if (!found) {
            std::unique_ptr<InvProjOp> one(InvProjOp::create_average_eeg_ref(chs));
            if (one) {
                mne::Log::info("Average EEG reference projection added:");
                {
                    std::ostringstream report;
                    one->report(report, "\t");
                    mne::Log::info("{}", report.str());
                }
                if (!all)
                    all = std::make_unique<InvProjOp>();
                all->combine(*one);
            }
        }
    }
    if (all && all->affect_chs(chs) == 0) {
        mne::Log::info("Projection will not have any effect on selected channels. Projection omitted.");
        all.reset();
    }
    return all;
}

//=============================================================================================================

bool InvProjOp::apply_cov(InvCovMatrix& c) const
{
    using RowMatrixXd = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

    int j, k, p;
    bool do_complement = true;

    if (items.empty())
        return true;

    if (static_cast<int>(names.size()) != c.ncov || names != c.names) {
        mne::Log::critical("Incompatible data in apply_cov");
        return false;
    }

    RowMatrixXd dcovMat = RowMatrixXd::Zero(c.ncov, c.ncov);

    if (c.cov_diag.size() > 0) {
        for (j = 0, p = 0; j < c.ncov; j++)
            for (k = 0; k < c.ncov; k++)
                dcovMat(j, k) = (j == k) ? c.cov_diag[j] : 0;
    } else {
        for (j = 0, p = 0; j < c.ncov; j++)
            for (k = 0; k <= j; k++)
                dcovMat(j, k) = c.cov[p++];
        for (j = 0; j < c.ncov; j++)
            for (k = j + 1; k < c.ncov; k++)
                dcovMat(j, k) = dcovMat(k, j);
    }

    for (k = 0; k < c.ncov; k++) {
        Eigen::Map<Eigen::VectorXd> row_k(dcovMat.row(k).data(), c.ncov);
        if (!project_dvector(row_k, do_complement))
            return false;
    }

    dcovMat.transposeInPlace();

    for (k = 0; k < c.ncov; k++) {
        Eigen::Map<Eigen::VectorXd> row_k(dcovMat.row(k).data(), c.ncov);
        if (!project_dvector(row_k, do_complement))
            return false;
    }

    if (c.cov_diag.size() > 0) {
        for (j = 0; j < c.ncov; j++) {
            c.cov_diag[j] = dcovMat(j, j);
        }
        c.cov.resize(0);
    } else {
        for (j = 0, p = 0; j < c.ncov; j++)
            for (k = 0; k <= j; k++)
                c.cov[p++] = dcovMat(j, k);
    }

    c.nproj = affect(c.names);
    return true;
}
