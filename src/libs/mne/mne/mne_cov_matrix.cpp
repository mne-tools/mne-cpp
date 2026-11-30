//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     mne_cov_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::MNECovMatrix.
 *
 * Provides the constructors, eigen-decomposition cache and FIFF read/write
 * helpers that round-trip the @c FIFFB_MNE_COV block exactly the way the
 * MNE C tools wrote it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mne_cov_matrix.h"

#include "mne_sss_data.h"
#include "mne_proj_item.h"
#include "mne_proj_op.h"
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <format>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

constexpr int FAIL = -1;
constexpr int OK = 0;

//============================= mne_decompose.c =============================

int mne_decompose_eigen(const VectorXd& mat,
                        VectorXd& lambda,
                        Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>& vectors,
                        int dim)
/*
      * Compute the eigenvalue decomposition of
      * a symmetric matrix using the LAPACK routines
      *
      * 'mat' contains the lower triangle of the matrix
      */
{
    int np = dim * (dim + 1) / 2;
    int maxi;
    double scale;

    // idamax workaround begin
    maxi = 0;
    for (int i = 0; i < np; ++i)
        if (std::fabs(mat[i]) > std::fabs(mat[maxi]))
            maxi = i;
    // idamax workaround end

    scale = 1.0 / mat[maxi];

    // dspev workaround begin
    MatrixXd dmat_full = MatrixXd::Zero(dim, dim);
    int idx = 0;
    for (int i = 0; i < dim; ++i) {
        for (int j = 0; j <= i; ++j) {
            double val = mat[idx] * scale;
            dmat_full(i, j) = val;
            dmat_full(j, i) = val;
            ++idx;
        }
    }
    SelfAdjointEigenSolver<MatrixXd> es;
    es.compute(dmat_full);
    // dspev workaround end

    scale = 1.0 / scale;
    lambda = es.eigenvalues() * scale;
    vectors = es.eigenvectors().transpose().cast<float>();

    return 0;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MNECovMatrix::MNECovMatrix(int p_kind,
                           int p_ncov,
                           const StringList& p_names,
                           const VectorXd& p_cov,
                           const VectorXd& p_cov_diag,
                           FiffSparseMatrix* p_cov_sparse)
: kind(p_kind)
, ncov(p_ncov)
, nfree(1)
, nproj(0)
, nzero(0)
, names(p_names)
, cov(p_cov)
, cov_diag(p_cov_diag)
, cov_sparse(p_cov_sparse)
, proj(nullptr)
, sss(nullptr)
{
}

//=============================================================================================================

MNECovMatrix::~MNECovMatrix()
{
}

//=============================================================================================================

std::unique_ptr<MNECovMatrix> MNECovMatrix::read(const std::filesystem::path& name, int kind)
{
    FiffStream stream(name);

    std::optional<FiffTag> t_pTag;
    std::vector<std::shared_ptr<FiffDirNode>> nodes;
    std::shared_ptr<FiffDirNode> covnode;

    StringList names;
    int nnames = 0;
    Eigen::VectorXd cov;
    Eigen::VectorXd cov_diag;
    std::unique_ptr<FiffSparseMatrix> cov_sparse_owner;
    Eigen::VectorXd lambda;
    Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> eigen;
    MatrixXf tmp_eigen;
    StringList bads;
    int ncov = 0;
    int nfree = 1;
    std::unique_ptr<MNECovMatrix> res;

    int k, p, nn;
    const float* f;
    const double* d;
    std::unique_ptr<MNEProjOp> op;
    std::unique_ptr<MNESssData> sss;

    if (!stream.open())
        return nullptr;

    nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_COV);

    if (nodes.size() == 0) {
        mne::Log::warning("No covariance matrix available in {}", mne::utf8_from_path(name));
        stream.close();
        return nullptr;
    }
    /*
     * Locate the desired matrix
     */
    for (k = 0; k < std::ssize(nodes); ++k) {
        if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_KIND); !t_pTag)
            continue;

        if (*t_pTag->to_int() == kind) {
            covnode = nodes[k];
            break;
        }
    }
    if (!covnode || covnode->empty()) {
        mne::Log::warning("Desired covariance matrix not found from {}", mne::utf8_from_path(name));
        stream.close();
        return nullptr;
    }
    /*
     * Read the data
     */
    if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_DIM); !t_pTag) {
        stream.close();
        return nullptr;
    }
    ncov = *t_pTag->to_int();

    if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_NFREE); t_pTag) {
        nfree = *t_pTag->to_int();
    }
    if (t_pTag = covnode->find_tag(stream, FIFF_MNE_ROW_NAMES); t_pTag) {
        names = FiffStream::split_name_list(t_pTag->to_string());
        nnames = static_cast<int>(names.size());
        if (nnames != ncov) {
            mne::Log::critical("Incorrect number of channel names for a covariance matrix");
            stream.close();
            return nullptr;
        }
    }
    if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV); !t_pTag) {
        if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_DIAG); !t_pTag) {
            stream.close();
            return nullptr;
        } else {
            if (t_pTag->data_type() == FIFFT_DOUBLE) {
                cov_diag.resize(ncov);
                d = t_pTag->to_double();
                for (p = 0; p < ncov; p++)
                    cov_diag[p] = d[p];
                /*
                 * Check for all-zero data
                 */
                if (cov_diag.sum() == 0.0) {
                    mne::Log::critical("Sum of covariance matrix elements is zero!");
                    stream.close();
                    return nullptr;
                }
            } else if (t_pTag->data_type() == FIFFT_FLOAT) {
                cov_diag.resize(ncov);
                f = t_pTag->to_float();
                for (p = 0; p < ncov; p++)
                    cov_diag[p] = f[p];
            } else {
                mne::Log::warning("Illegal data type for covariance matrix");
                stream.close();
                return nullptr;
            }
        }
    } else {
        nn = ncov * (ncov + 1) / 2;
        if (t_pTag->data_type() == FIFFT_DOUBLE) {
            cov.resize(nn);
            d = t_pTag->to_double();
            for (p = 0; p < nn; p++)
                cov[p] = d[p];
            if (cov.sum() == 0.0) {
                mne::Log::critical("Sum of covariance matrix elements is zero!");
                stream.close();
                return nullptr;
            }
        } else if (t_pTag->data_type() == FIFFT_FLOAT) {
            cov.resize(nn);
            f = t_pTag->to_float();
            for (p = 0; p < nn; p++)
                cov[p] = f[p];
        } else {
            cov_sparse_owner = FiffSparseMatrix::fiff_get_float_sparse_matrix(*t_pTag);
            if (!cov_sparse_owner) {
                stream.close();
                return nullptr;
            }
        }

        if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_EIGENVALUES); t_pTag) {
            const double* lambda_data = static_cast<const double*>(t_pTag->to_double());
            lambda = Eigen::Map<const Eigen::VectorXd>(lambda_data, ncov);
            if (t_pTag = nodes[k]->find_tag(stream, FIFF_MNE_COV_EIGENVECTORS); !t_pTag) {
                stream.close();
                return nullptr;
            }

            tmp_eigen = t_pTag->to_float_matrix().transpose();
            eigen.resize(tmp_eigen.rows(), tmp_eigen.cols());
            for (int r = 0; r < tmp_eigen.rows(); ++r)
                for (int c = 0; c < tmp_eigen.cols(); ++c)
                    eigen(r, c) = tmp_eigen(r, c);
        }
        /*
         * Read the optional projection operator
         */
        op = MNEProjOp::read_from_node(stream, nodes[k]);
        if (!op) {
            stream.close();
            return nullptr;
        }
        /*
         * Read the optional SSS data
         */
        sss = MNESssData::read_from_node(stream, nodes[k]);
        if (!sss) {
            stream.close();
            return nullptr;
        }
        /*
         * Read the optional bad channel list
         */
        bads = stream.read_bad_channels(nodes[k]);
    }
    if (cov_sparse_owner)
        res = create_sparse(kind, ncov, names, cov_sparse_owner.release());
    else if (cov.size() > 0)
        res = create_dense(kind, ncov, names, cov);
    else if (cov_diag.size() > 0)
        res = create_diag(kind, ncov, names, cov_diag);
    else {
        mne::Log::critical("MNECovMatrix::read : covariance matrix data is not defined.");
        stream.close();
        return nullptr;
    }
    res->eigen = std::move(eigen);
    res->lambda = std::move(lambda);
    res->nfree = nfree;
    res->bads = bads;
    /*
     * Count the non-zero eigenvalues
     */
    if (res->lambda.size() > 0) {
        res->nzero = 0;
        for (k = 0; k < res->ncov; k++, res->nzero++)
            if (res->lambda[k] > 0)
                break;
    }

    if (op && !op->items.empty()) {
        res->proj = std::move(op);
    }
    if (sss && sss->comp_info.size() > 0 && sss->job != FIFFV_SSS_JOB_NOTHING) {
        res->sss = std::move(sss);
    }

    stream.close();
    return res;
}

//=============================================================================================================

std::unique_ptr<MNECovMatrix> MNECovMatrix::dup() const
{
    auto res = cov_diag.size() > 0
        ? create(kind, ncov, names, VectorXd(), VectorXd(cov_diag))
        : create(kind, ncov, names, VectorXd(cov), VectorXd());
    /*
        * Duplicate additional items
        */
    if (ch_class.size() > 0) {
        res->ch_class = ch_class;
    }
    res->bads = bads;
    res->proj = proj ? proj->dup() : nullptr;
    if (sss)
        res->sss = std::make_unique<MNESssData>(*sss);

    return res;
}

//=============================================================================================================

int MNECovMatrix::is_diag() const
{
    return cov_diag.size() > 0;
}

//=============================================================================================================

int MNECovMatrix::add_inv()
/*
          * Calculate the inverse square roots for whitening
          */
{
    const VectorXd& src = lambda.size() > 0 ? lambda : cov_diag;
    int k;

    if (src.size() == 0) {
        mne::Log::critical("Covariance matrix is not diagonal or not decomposed.");
        return FAIL;
    }
    inv_lambda.resize(ncov);
    for (k = 0; k < ncov; k++) {
        if (src[k] <= 0.0)
            inv_lambda[k] = 0.0;
        else
            inv_lambda[k] = 1.0 / sqrt(src[k]);
    }
    return OK;
}

//=============================================================================================================

int MNECovMatrix::condition(float rank_threshold, int use_rank)
{
    VectorXd scale_vec;
    VectorXd cov_local;
    VectorXd lambda_local;
    Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> local_eigen;
    MatrixXd data1;
    double magscale, gradscale, eegscale;
    int nmag, ngrad, neeg, nok;
    int j, k;
    int res = FAIL;

    if (cov_diag.size() > 0)
        return OK;
    if (ch_class.size() == 0) {
        mne::Log::critical("Channels not classified. Rank cannot be determined.");
        return FAIL;
    }
    magscale = gradscale = eegscale = 0.0;
    nmag = ngrad = neeg = 0;
    for (k = 0; k < ncov; k++) {
        if (ch_class[k] == MNE_COV_CH_MEG_MAG) {
            magscale += this->cov[lt_packed_index(k, k)];
            nmag++;
        } else if (ch_class[k] == MNE_COV_CH_MEG_GRAD) {
            gradscale += this->cov[lt_packed_index(k, k)];
            ngrad++;
        } else if (ch_class[k] == MNE_COV_CH_EEG) {
            eegscale += this->cov[lt_packed_index(k, k)];
            neeg++;
        }
    }
#ifdef DEBUG
    {
        std::string classes;
        for (k = 0; k < ncov; k++)
            classes += std::format("{} ", ch_class[k]);
        mne::Log::debug("{}", classes);
    }
#endif
    if (nmag > 0)
        magscale = magscale > 0.0 ? sqrt(nmag / magscale) : 0.0;
    if (ngrad > 0)
        gradscale = gradscale > 0.0 ? sqrt(ngrad / gradscale) : 0.0;
    if (neeg > 0)
        eegscale = eegscale > 0.0 ? sqrt(neeg / eegscale) : 0.0;
#ifdef DEBUG
    mne::Log::info("{} {:g}", nmag, magscale);
    mne::Log::info("{} {:g}", ngrad, gradscale);
    mne::Log::info("{} {:g}", neeg, eegscale);
#endif
    scale_vec.resize(ncov);
    for (k = 0; k < ncov; k++) {
        if (ch_class[k] == MNE_COV_CH_MEG_MAG)
            scale_vec[k] = magscale;
        else if (ch_class[k] == MNE_COV_CH_MEG_GRAD)
            scale_vec[k] = gradscale;
        else if (ch_class[k] == MNE_COV_CH_EEG)
            scale_vec[k] = eegscale;
        else
            scale_vec[k] = 1.0;
    }
    cov_local.resize(ncov * (ncov + 1) / 2);
    lambda_local.resize(ncov);
    local_eigen.resize(ncov, ncov);
    for (j = 0; j < ncov; j++)
        for (k = 0; k <= j; k++)
            cov_local[lt_packed_index(j, k)] = this->cov[lt_packed_index(j, k)] * scale_vec[j] * scale_vec[k];
    if (mne_decompose_eigen(cov_local, lambda_local, local_eigen, ncov) == 0) {
#ifdef DEBUG
        std::string ratios;
        for (k = 0; k < ncov; k++)
            ratios += std::format("{:g} ", lambda_local[k] / lambda_local[ncov - 1]);
        mne::Log::debug("{}", ratios);
#endif
        nok = 0;
        for (k = ncov - 1; k >= 0; k--) {
            if (lambda_local[k] >= rank_threshold * lambda_local[ncov - 1])
                nok++;
            else
                break;
        }
        mne::Log::info("\n\tEstimated covariance matrix rank = {} ({:g})\n", nok, lambda_local[ncov - nok] / lambda_local[ncov - 1]);
        if (use_rank > 0 && use_rank < nok) {
            nok = use_rank;
            mne::Log::info("\tUser-selected covariance matrix rank = {} ({:g})\n", nok, lambda_local[ncov - nok] / lambda_local[ncov - 1]);
        }
        /*
         * Put it back together
         */
        for (j = 0; j < ncov - nok; j++)
            lambda_local[j] = 0.0;
        data1.resize(ncov, ncov);
        for (j = 0; j < ncov; j++) {
#ifdef DEBUG
            mne_print_vector(stdout, nullptr, local_eigen.row(j).data(), ncov);
#endif
            for (k = 0; k < ncov; k++)
                data1(j, k) = sqrt(lambda_local[j]) * local_eigen(j, k);
        }
        MatrixXd data2 = data1.transpose() * data1;
#ifdef DEBUG
        mne::Log::info(">>>\n");
        for (j = 0; j < ncov; j++)
            mne_print_dvector(stdout, nullptr, data2.row(j).data(), ncov);
        mne::Log::info(">>>\n");
#endif
        /*
         * Scale back
         */
        for (k = 0; k < ncov; k++)
            if (scale_vec[k] > 0.0)
                scale_vec[k] = 1.0 / scale_vec[k];
        for (j = 0; j < ncov; j++)
            for (k = 0; k <= j; k++)
                if (this->cov[lt_packed_index(j, k)] != 0.0)
                    this->cov[lt_packed_index(j, k)] = scale_vec[j] * scale_vec[k] * data2(j, k);
        res = nok;
    }
    return res;
}

//=============================================================================================================

int MNECovMatrix::decompose_eigen_small(float p_small, int use_rank)
/*
          * Do the eigenvalue decomposition
          */
{
    int k, p, rank;
    float rank_threshold = 1e-6f;

    if (p_small < 0)
        p_small = 1.0;

    if (cov_diag.size() > 0)
        return add_inv();
    if (lambda.size() > 0 && eigen.size() > 0) {
        mne::Log::info("\n\tEigenvalue decomposition had been precomputed.\n");
        nzero = 0;
        for (k = 0; k < ncov; k++, nzero++)
            if (lambda[k] > 0)
                break;
    } else {
        lambda.resize(0);
        eigen.resize(0, 0);

        if ((rank = condition(rank_threshold, use_rank)) < 0)
            return FAIL;

        lambda.resize(ncov);
        eigen.resize(ncov, ncov);
        if (mne_decompose_eigen(cov, lambda, eigen, ncov) != 0) {
            lambda.resize(0);
            eigen.resize(0, 0);
            return FAIL;
        }
        nzero = ncov - rank;
        for (k = 0; k < nzero; k++)
            lambda[k] = 0.0;
        /*
         * Find which eigenvectors correspond to EEG/MEG
         */
        {
            float meglike, eeglike;
            int nmeg, neeg;

            nmeg = neeg = 0;
            for (k = nzero; k < ncov; k++) {
                meglike = eeglike = 0.0;
                for (p = 0; p < ncov; p++) {
                    if (ch_class[p] == MNE_COV_CH_EEG)
                        eeglike += std::fabs(eigen(k, p));
                    else if (ch_class[p] == MNE_COV_CH_MEG_MAG || ch_class[p] == MNE_COV_CH_MEG_GRAD)
                        meglike += std::fabs(eigen(k, p));
                }
                if (meglike > eeglike)
                    nmeg++;
                else
                    neeg++;
            }
            mne::Log::info("\t{} MEG and {} EEG-like channels remain in the whitened data\n", nmeg, neeg);
        }
    }
    return add_inv();
}

//=============================================================================================================

int MNECovMatrix::decompose_eigen()

{
    return decompose_eigen_small(-1.0, -1);
}

//=============================================================================================================

int MNECovMatrix::lt_packed_index(int j, int k)

{
    if (j >= k)
        return k + j * (j + 1) / 2;
    else
        return j + k * (k + 1) / 2;
}

//=============================================================================================================

int MNECovMatrix::classify_channels(const std::vector<ChannelInfo>& chs, int nchan)
{
    int k, p;
    ChannelInfo ch;

    if (chs.empty()) {
        mne::Log::critical("Channel information not available in classify_channels");
        return FAIL;
    }
    ch_class.resize(ncov);
    for (k = 0; k < ncov; k++) {
        ch_class[k] = MNE_COV_CH_UNKNOWN;
        for (p = 0; p < nchan; p++) {
            if ((chs[p].ch_name == names[k])) {
                ch = chs[p];
                if (ch.kind == FIFFV_MEG_CH) {
                    if (ch.unit == FIFF_UNIT_T)
                        ch_class[k] = MNE_COV_CH_MEG_MAG;
                    else
                        ch_class[k] = MNE_COV_CH_MEG_GRAD;
                } else if (ch.kind == FIFFV_EEG_CH)
                    ch_class[k] = MNE_COV_CH_EEG;
                break;
            }
        }
    }
    return OK;
}

//=============================================================================================================

int MNECovMatrix::whiten_vector(Eigen::Ref<Eigen::VectorXf> data, Eigen::Ref<Eigen::VectorXf> whitened_data, int nchan) const
{
    if (ncov != nchan) {
        mne::Log::warning("Incompatible covariance matrix. Cannot whiten the data.");
        return FAIL;
    }
    const double* inv = inv_lambda.data();
    if (is_diag()) {
        for (int k = 0; k < nchan; k++)
            whitened_data[k] = data[k] * inv[k];
    } else {
        Eigen::VectorXf tmp(nchan);
        for (int k = nzero; k < nchan; k++)
            tmp[k] = eigen.row(k).dot(data.cast<float>());
        for (int k = 0; k < nzero; k++)
            whitened_data[k] = 0.0;
        for (int k = nzero; k < nchan; k++)
            whitened_data[k] = tmp[k] * inv[k];
    }
    return OK;
}

//=============================================================================================================

void MNECovMatrix::regularize(const Eigen::Vector3f& regs)
{
    int j;
    float sums[3], nn[3];
    int nkind = 3;

    if (cov.size() == 0 || ch_class.size() == 0)
        return;

    for (j = 0; j < nkind; j++) {
        sums[j] = 0.0;
        nn[j] = 0;
    }
    for (j = 0; j < ncov; j++) {
        if (ch_class[j] >= 0) {
            sums[ch_class[j]] += cov[lt_packed_index(j, j)];
            nn[ch_class[j]]++;
        }
    }
    mne::Log::info("Average noise-covariance matrix diagonals:");
    for (j = 0; j < nkind; j++) {
        if (nn[j] > 0) {
            sums[j] = sums[j] / nn[j];
            if (j == MNE_COV_CH_MEG_MAG)
                mne::Log::info("\tMagnetometers       : {:<7.2f} fT    reg = {:<6.2f}", 1e15 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            else if (j == MNE_COV_CH_MEG_GRAD)
                mne::Log::info("\tPlanar gradiometers : {:<7.2f} fT/cm reg = {:<6.2f}", 1e13 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            else
                mne::Log::info("\tEEG                 : {:<7.2f} uV    reg = {:<6.2f}", 1e6 * std::sqrt(static_cast<double>(sums[j])), regs[j]);
            sums[j] = regs[j] * sums[j];
        }
    }
    for (j = 0; j < ncov; j++)
        if (ch_class[j] >= 0)
            cov[lt_packed_index(j, j)] += sums[ch_class[j]];

    mne::Log::info("Noise-covariance regularized as requested.");
}

//=============================================================================================================

void MNECovMatrix::revert_to_diag()
{
    int k, p;
    if (cov.size() == 0)
        return;

    cov_diag.resize(ncov);

    for (k = p = 0; k < ncov; k++) {
        cov_diag[k] = cov[p];
        p = p + k + 2;
    }
    cov.resize(0);

    lambda.resize(0);
    eigen.resize(0, 0);
}

//=============================================================================================================

std::unique_ptr<MNECovMatrix> MNECovMatrix::pick_chs_omit(std::span<const std::string> new_names,
                                                          bool omit_meg_eeg,
                                                          std::span<const ChannelInfo> chs) const
{
    const auto new_ncov = static_cast<int>(new_names.size());
    int j, k;
    Eigen::VectorXd cov_local;
    Eigen::VectorXd cov_diag_local;
    StringList picked_names;
    int from, to;
    std::unique_ptr<MNECovMatrix> res;

    if (new_ncov == 0) {
        mne::Log::critical("No channels specified for picking in pick_chs_omit");
        return nullptr;
    }
    if (names.empty()) {
        mne::Log::critical("No names in covariance matrix. Cannot do picking.");
        return nullptr;
    }
    if (!chs.empty() && chs.size() < new_names.size()) {
        mne::Log::critical("pick_chs_omit got {} channel infos for {} channels", chs.size(), new_names.size());
        return nullptr;
    }
    Eigen::VectorXi pickVec = Eigen::VectorXi::Constant(new_ncov, -1);
    for (j = 0; j < new_ncov; j++)
        for (k = 0; k < ncov; k++)
            if ((names[k] == new_names[j])) {
                pickVec[j] = k;
                break;
            }
    for (j = 0; j < new_ncov; j++) {
        if (pickVec[j] < 0) {
            mne::Log::warning("All desired channels not found in the covariance matrix (at least missing {}).", new_names[j]);
            return nullptr;
        }
    }
    Eigen::VectorXi isMegVec;
    if (omit_meg_eeg) {
        isMegVec.resize(new_ncov);
        if (!chs.empty()) {
            for (j = 0; j < new_ncov; j++)
                if (chs[j].kind == FIFFV_MEG_CH)
                    isMegVec[j] = true;
                else
                    isMegVec[j] = false;
        } else {
            for (j = 0; j < new_ncov; j++)
                if (new_names[j].starts_with("MEG"))
                    isMegVec[j] = true;
                else
                    isMegVec[j] = false;
        }
    }
    if (cov_diag.size() > 0) {
        cov_diag_local.resize(new_ncov);
        for (j = 0; j < new_ncov; j++) {
            cov_diag_local[j] = cov_diag[pickVec[j]];
            picked_names.push_back(names[pickVec[j]]);
        }
    } else {
        cov_local.resize(new_ncov * (new_ncov + 1) / 2);
        for (j = 0; j < new_ncov; j++) {
            picked_names.push_back(names[pickVec[j]]);
            for (k = 0; k <= j; k++) {
                from = lt_packed_index(pickVec[j], pickVec[k]);
                to = lt_packed_index(j, k);
                if (to < 0 || to > new_ncov * (new_ncov + 1) / 2 - 1) {
                    mne::Log::critical("Wrong destination index in pick_chs_omit : {} {} {}", j, k, to);
                    return nullptr;
                }
                if (from < 0 || from > ncov * (ncov + 1) / 2 - 1) {
                    mne::Log::critical("Wrong source index in pick_chs_omit : {} {} {}", pickVec[j], pickVec[k], from);
                    return nullptr;
                }
                cov_local[to] = cov[from];
                if (omit_meg_eeg)
                    if (isMegVec[j] != isMegVec[k])
                        cov_local[to] = 0.0;
            }
        }
    }

    res = MNECovMatrix::create(kind, new_ncov, picked_names, cov_local, cov_diag_local);

    res->bads = bads;
    res->proj = proj ? proj->dup() : nullptr;
    res->sss = sss ? std::make_unique<MNESssData>(*sss) : nullptr;

    if (ch_class.size() > 0) {
        res->ch_class.resize(res->ncov);
        for (k = 0; k < res->ncov; k++)
            res->ch_class[k] = ch_class[pickVec[k]];
    }
    return res;
}
