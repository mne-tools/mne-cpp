//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     dipole_fit_data.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Johannes Behrens <behrens@neoscan-solutions.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     2005
 * @brief    Implementation of the dipole-fit workspace setup, noise-covariance scaling and forward-function selection.
 *
 * Implements @c setup_dipole_fit_data (read forward model, channel
 * list, noise covariance, SSP projectors and CTF compensation from
 * disk), @c setup_forward_model (pick MEG/EEG sphere vs. BEM function
 * pointers), @c ad_hoc_noise (build a diagonal covariance from
 * per-channel-type standard deviations) and @c scale_noise_cov (rescale
 * the noise covariance for a given number of averages). Refactored from
 * @c dipole_fit_setup.c in MNE-C.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dipole_fit_data.h"
#include <mne/base/placement_issue.h>

#include "dipole_guess_grid.h"
#include "ecd.h"
#include <mne/fwd/fwd_types.h>
#include <mne/base/log.h>
#include <mne/core/evoked.h>
#include "detail/evoked_values.h"
#include "detail/noise_covariance.h"
#include "detail/fit_projections.h"
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/compute/forward_compensator.h>
#include <mne/math/simplex_algorithm.h>
#include <mne/math/interop/eigen.h>
#include <mne/math/sphere.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_info_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <memory>
#include <vector>
#include <cassert>
#include <limits>
#include <cmath>
#include <numbers>

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE INTERNAL STRUCTURES
//=============================================================================================================

namespace mne
{

// (Replaces *dipoleFitFuncs,dipoleFitFuncsRec struct of MNE-C fit_types.h).

/**
 * @brief Forward field computation function pointers and client data for MEG and EEG dipole fitting.
 */
struct dipoleFitFuncsRec
{
    fwdFieldFunc meg_field = nullptr;                  /**< MEG forward calculation function. */
    fwdVecFieldFunc meg_vec_field = nullptr;           /**< MEG vectorized forward calculation function. */
    void* meg_client = nullptr;                        /**< Client data for MEG field computations. */
    std::unique_ptr<mne::ForwardCompensator> meg_comp; /**< Owns @ref meg_client when it is a compensation wrapper. */

    fwdFieldFunc eeg_pot = nullptr;        /**< EEG forward calculation function. */
    fwdVecFieldFunc eeg_vec_pot = nullptr; /**< EEG vectorized forward calculation function. */
    void* eeg_client = nullptr;            /**< Client data for EEG field computations (not owned). */
};

/**
 * @brief Workspace for the dipole fitting objective function, holding forward model, measured field, and fit limits.
 */
struct FitDipUserRec
{
    float limit;
    int report_dim;
    float* B;
    double B2;
    std::unique_ptr<DipoleForward> fwd;
};

} // namespace mne

constexpr int FAIL = -1;
constexpr int OK = 0;

namespace
{

/** Applies an SSP projector to the columns of single-precision data; an empty projector leaves them as they are. */
bool apply_projector(const Eigen::MatrixXd& proj, Eigen::Ref<Eigen::MatrixXf> data)
{
    if (proj.size() == 0)
        return true;
    if (proj.cols() != data.rows()) {
        mne::Log::critical("Data vector size does not match projection operator");
        return false;
    }
    const Eigen::MatrixXf projected = (proj * data.cast<double>()).cast<float>();
    data = projected;
    return true;
}

/** A copy of a noise covariance without its eigen decomposition, to be decomposed again (MNE-C mne_dup_cov). */
Covariance undecomposed(const Covariance& cov)
{
    Covariance res = cov;
    res.eig.resize(0);
    res.eigvec.resize(0, 0);
    return res;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DipoleFitData::DipoleFitData()
: coord_frame(FIFFV_COORD_UNKNOWN)
, nmeg(0)
, neeg(0)
, r0(Eigen::Vector3f::Zero())
, funcs(nullptr)
, fixed_noise(false)
, nave(1)
, column_norm(COLUMN_NORM_NONE)
, fit_mag_dipoles(false)
, user(nullptr)
{
}

//=============================================================================================================

DipoleFitData::~DipoleFitData()
{
    // unique_ptr members auto-cleanup (including sphere_funcs, bem_funcs, mag_dipole_funcs)
}

//=============================================================================================================

/**
 * @brief Set up forward model including BEM and sphere models, coil definitions, and compensation.
 */
int DipoleFitData::setup_forward_model(DipoleFitData* d, const std::vector<Compensation>& comps, SensorCoilSet* comp_coils)
{
    dipoleFitFuncsRec* f;
    int fit_sphere_to_bem = true;

    if (!d->bemname.empty()) {
        /*
         * Set up the boundary-element model
         */
        d->bemname = mne::utf8_from_path(ConductorModel::fwd_bem_make_bem_sol_name(mne::path_from_utf8(d->bemname)));

        mne::Log::info("\nSetting up the BEM model using {}...", d->bemname);
        mne::Log::info("\nLoading surfaces...");
        d->bem_model = ConductorModel::fwd_bem_load_three_layer_surfaces(mne::path_from_utf8(d->bemname));
        if (d->bem_model) {
            mne::Log::info("Three-layer model surfaces loaded.");
        } else {
            d->bem_model = ConductorModel::fwd_bem_load_homog_surface(mne::path_from_utf8(d->bemname));
            if (!d->bem_model)
                return FAIL;
            mne::Log::info("Homogeneous model surface loaded.");
        }
        if (d->neeg > 0 && d->bem_model->nsurf == 1) {
            mne::Log::critical("Cannot use a homogeneous model in EEG calculations.");
            return FAIL;
        }
        mne::Log::info("\nLoading the solution matrix...");
        if (d->bem_model->fwd_bem_load_recompute_solution(mne::path_from_utf8(d->bemname), FWD_BEM_UNKNOWN, false) == FAIL)
            return FAIL;
        mne::Log::info("Employing the head->MRI coordinate transform with the BEM model.");
        assert(d->mri_head_t);
        if (d->bem_model->fwd_bem_set_head_mri_t(*d->mri_head_t) == FAIL)
            return FAIL;
        mne::Log::info("BEM model {} is now set up", d->bem_model->sol_name);
        /*
         * Find the best-fitting sphere
         */
        if (fit_sphere_to_bem) {
            const MeshSurface* inner_skull = d->bem_model->fwd_bem_find_surface(FIFFV_BEM_SURF_ID_BRAIN);
            if (!inner_skull)
                return FAIL;

            const float simplex_size = 2e-2f;
            float R = 0.0f;
            Vec3<float> r0_vec{};
            const MatrixX3f points = inner_skull->rr; // Pack the row-major surface into contiguous columns.
            if (!mne::Sphere::fit_sphere_to_points(interop::from_eigen(points), simplex_size, r0_vec, R))
                return FAIL;
            d->r0 = Eigen::Map<const Vector3f>(r0_vec.data());

            mne::Transform::apply_trans(d->r0.data(), *d->mri_head_t, true);
            mne::Log::info("Fitted sphere model origin : {:6.1f} {:6.1f} {:6.1f} mm rad = {:6.1f} mm.", 1000 * d->r0[0], 1000 * d->r0[1], 1000 * d->r0[2], 1000 * R);
        }
        d->bem_funcs = std::make_unique<dipoleFitFuncsRec>();
        f = d->bem_funcs.get();
        if (d->nmeg > 0) {
            /*
           * Use the new compensated field computation
           * It works the same way independent of whether or not the compensation is in effect
           */
            auto comp = ForwardCompensator::fwd_make_comp_data(comps, d->meg_coils.get(), comp_coils,
                                                               ConductorModel::fwd_bem_field, nullptr, nullptr, d->bem_model.get());
            if (!comp)
                return FAIL;
            mne::Log::info("Compensation setup done.");

            mne::Log::info("MEG solution matrix...");
            if (d->bem_model->fwd_bem_specify_coils(d->meg_coils.get()) == FAIL)
                return FAIL;
            if (d->bem_model->fwd_bem_specify_coils(comp->comp_coils.get()) == FAIL)
                return FAIL;
            mne::Log::info("[done]");

            f->meg_field = ForwardCompensator::fwd_comp_field;
            f->meg_vec_field = nullptr;
            f->meg_client = comp.get();
            f->meg_comp = std::move(comp);
        }
        if (d->neeg > 0) {
            mne::Log::info("\tEEG solution matrix...");
            if (d->bem_model->fwd_bem_specify_els(d->eeg_els.get()) == FAIL)
                return FAIL;
            mne::Log::info("[done]");
            f->eeg_pot = ConductorModel::fwd_bem_pot_els;
            f->eeg_vec_pot = nullptr;
            f->eeg_client = d->bem_model.get();
        }
    }
    if (d->neeg > 0 && !d->eeg_model) {
        mne::Log::critical("EEG sphere model not defined.");
        return FAIL;
    }
    d->sphere_funcs = std::make_unique<dipoleFitFuncsRec>();
    f = d->sphere_funcs.get();
    if (d->neeg > 0) {
        d->eeg_model->r0 = d->r0;
        f->eeg_pot = EEGSphereModel::fwd_eeg_spherepot_coil;
        f->eeg_vec_pot = EEGSphereModel::fwd_eeg_spherepot_coil_vec;
        f->eeg_client = d->eeg_model.get();
    }
    if (d->nmeg > 0) {
        /*
         * Use the new compensated field computation
         * It works the same way independent of whether or not the compensation is in effect
         */
        auto comp = ForwardCompensator::fwd_make_comp_data(comps, d->meg_coils.get(), comp_coils,
                                                           ConductorModel::fwd_sphere_field,
                                                           ConductorModel::fwd_sphere_field_vec,
                                                           nullptr,
                                                           d->r0.data());
        if (!comp)
            return FAIL;
        f->meg_field = ForwardCompensator::fwd_comp_field;
        f->meg_vec_field = ForwardCompensator::fwd_comp_field_vec;
        f->meg_client = comp.get();
        f->meg_comp = std::move(comp);
    }
    mne::Log::info("Sphere model origin : {:6.1f} {:6.1f} {:6.1f} mm.", 1000 * d->r0[0], 1000 * d->r0[1], 1000 * d->r0[2]);
    /*
       * Finally add the magnetic dipole fitting functions (for special purposes)
       */
    d->mag_dipole_funcs = std::make_unique<dipoleFitFuncsRec>();
    f = d->mag_dipole_funcs.get();
    if (d->nmeg > 0) {
        /*
         * Use the new compensated field computation
         * It works the same way independent of whether or not the compensation is in effect
         */
        auto comp = ForwardCompensator::fwd_make_comp_data(comps, d->meg_coils.get(), comp_coils,
                                                           ConductorModel::fwd_mag_dipole_field,
                                                           ConductorModel::fwd_mag_dipole_field_vec,
                                                           nullptr,
                                                           nullptr);
        if (!comp)
            return FAIL;
        f->meg_field = ForwardCompensator::fwd_comp_field;
        f->meg_vec_field = ForwardCompensator::fwd_comp_field_vec;
        f->meg_client = comp.get();
        f->meg_comp = std::move(comp);
    }
    f->eeg_pot = ConductorModel::fwd_mag_dipole_field;
    f->eeg_vec_pot = ConductorModel::fwd_mag_dipole_field_vec;
    /*
        * Select the appropriate fitting function
        */
    d->funcs = !d->bemname.empty() ? d->bem_funcs.get() : d->sphere_funcs.get();

    return OK;
}

//=============================================================================================================

/**
 * @brief Specify constant ad-hoc noise standard deviations for MEG and EEG channels.
 */
Covariance DipoleFitData::ad_hoc_noise(SensorCoilSet* meg, SensorCoilSet* eeg, float grad_std, float mag_std, float eeg_std)
{
    int nchan;
    Eigen::VectorXd stds;
    StringList ch_names;
    int k, n;

    mne::Log::info("Using standard noise values (MEG grad : {:6.1f} fT/cm MEG mag : {:6.1f} fT EEG : {:6.1f} uV)\n", 1e13 * grad_std, 1e15 * mag_std, 1e6 * eeg_std);

    nchan = 0;
    if (meg)
        nchan = nchan + meg->ncoil();
    if (eeg)
        nchan = nchan + eeg->ncoil();

    stds.resize(nchan);

    n = 0;
    if (meg) {
        for (k = 0; k < meg->ncoil(); k++, n++) {
            if (meg->coils[k]->is_axial_coil()) {
                stds[n] = static_cast<double>(mag_std) * mag_std;
#ifdef TEST_REF
                if (meg->coils[k]->type == FIFFV_COIL_CTF_REF_MAG ||
                    meg->coils[k]->type == FIFFV_COIL_CTF_REF_GRAD ||
                    meg->coils[k]->type == FIFFV_COIL_CTF_REF_GOFF)
                    stds[n] = 1e6 * stds[n];
#endif
            } else
                stds[n] = static_cast<double>(grad_std) * grad_std;
            ch_names.push_back(meg->coils[k]->chname);
        }
    }
    if (eeg) {
        for (k = 0; k < eeg->ncoil(); k++, n++) {
            stds[n] = static_cast<double>(eeg_std) * eeg_std;
            ch_names.push_back(eeg->coils[k]->chname);
        }
    }
    Covariance cov;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.diag = true;
    cov.dim = nchan;
    cov.names = ch_names;
    cov.data = stds;
    cov.nfree = 1;
    return cov;
}

//=============================================================================================================

int DipoleFitData::scale_noise_cov(DipoleFitData* f, int nave)
{
    const float nave_ratio = static_cast<float>(f->nave) / static_cast<float>(nave);

    if (!f->noise)
        return OK;

    Covariance& noise = *f->noise;
    if (!noise.diag) {
        mne::Log::info("Decomposing the sensor noise covariance matrix...");
        if (!detail::decompose_noise_cov(noise))
            return FAIL;
        noise.data *= static_cast<double>(nave_ratio);
        for (Eigen::Index k = 0; k < noise.eig.size(); k++)
            noise.eig[k] = std::max(nave_ratio * noise.eig[k], 0.0);
    } else {
        noise.data *= static_cast<double>(nave_ratio);
        mne::Log::info("Decomposition not needed for a diagonal noise covariance matrix.");
    }
    f->whitener = detail::noise_whitener(noise);
    if (f->whitener.size() == 0)
        return FAIL;
    mne::Log::info("Effective nave is now {}", nave);
    f->nave = nave;
    return OK;
}

//=============================================================================================================

int DipoleFitData::scale_dipole_fit_noise_cov(DipoleFitData* f, int nave)
{
    if (!f->noise)
        return OK;
    if (f->fixed_noise)
        return OK;

    const float nave_ratio = static_cast<float>(f->nave) / static_cast<float>(nave);
    Covariance& noise = *f->noise;
    if (!noise.diag) {
        /*
         * Do the decomposition and check that the matrix is positive definite
         */
        mne::Log::info("Decomposing the noise covariance...");
        if (!detail::decompose_noise_cov(noise))
            return FAIL;
        noise.data *= static_cast<double>(nave_ratio);
        for (Eigen::Index k = 0; k < noise.eig.size(); k++)
            noise.eig[k] = std::max(nave_ratio * std::max(noise.eig[k], 0.0), 0.0);
    } else {
        noise.data *= static_cast<double>(nave_ratio);
        mne::Log::info("Decomposition not needed for a diagonal noise covariance matrix.");
    }
    f->whitener = detail::noise_whitener(noise);
    if (f->whitener.size() == 0)
        return FAIL;
    mne::Log::info("Effective nave is now {}", nave);
    f->nave = nave;
    return OK;
}

//=============================================================================================================

/**
 * @brief Select channels and scale the noise covariance for the dipole fit.
 *
 * When @p meas is non-null, channels not selected in @p sels receive
 * an increased weight (nonsel_w) in the noise covariance, effectively
 * down-weighting their contribution during fitting.
 *
 * Refactored: select_dipole_fit_noise_cov (dipole_fit_setup.c, SVN MNE)
 */
int DipoleFitData::select_dipole_fit_noise_cov(DipoleFitData* f,
                                               const Evoked* meas,
                                               int nave_in,
                                               const int* sels)
{
    int nave, j, k;
    float nonsel_w = 30;
    int min_nchan = 20;

    if (!f || !f->noise_orig)
        return OK;
    if (!meas)
        nave = 1;
    else {
        if (nave_in < 0)
            nave = meas->nave;
        else
            nave = nave_in;
    }
    /*
     * Channel selection
     */
    if (meas && sels) {
        const Covariance& orig = *f->noise_orig;
        std::vector<float> wVec(orig.dim);
        float* w = wVec.data();
        int nomit_meg, nomit_eeg, nmeg, neeg;

        nmeg = neeg = 0;
        nomit_meg = nomit_eeg = 0;
        for (k = 0; k < orig.dim; k++) {
            if (orig.chClass[k] == FIFFV_MNE_COV_CH_EEG)
                neeg++;
            else
                nmeg++;
            /* Check whether this channel is selected in the measurement */
            bool selected = false;
            for (int c = 0; c < std::ssize(meas->info.chs); c++) {
                if (mne::iequals(orig.names[k], meas->info.chs[c].ch_name)) {
                    selected = sels[c] != 0;
                    break;
                }
            }
            if (selected)
                w[k] = 1.0;
            else {
                w[k] = nonsel_w;
                if (orig.chClass[k] == FIFFV_MNE_COV_CH_EEG)
                    nomit_eeg++;
                else
                    nomit_meg++;
            }
        }
        f->noise.reset();
        if (nmeg > 0 && nmeg - nomit_meg > 0 && nmeg - nomit_meg < min_nchan) {
            mne::Log::critical("Too few MEG channels remaining");
            return FAIL;
        }
        if (neeg > 0 && neeg - nomit_eeg > 0 && neeg - nomit_eeg < min_nchan) {
            mne::Log::critical("Too few EEG channels remaining");
            return FAIL;
        }
        f->noise = undecomposed(orig);
        if (nomit_meg + nomit_eeg > 0) {
            Covariance& noise = *f->noise;
            if (!noise.diag) {
                for (j = 0; j < noise.dim; j++)
                    for (k = 0; k <= j; k++) {
                        noise.data(j, k) *= static_cast<double>(w[j]) * w[k];
                        noise.data(k, j) = noise.data(j, k);
                    }
            } else {
                for (j = 0; j < noise.dim; j++) {
                    noise.data(j, 0) *= static_cast<double>(w[j]) * w[j];
                }
            }
        }
    } else {
        if (f->noise && f->nave == nave)
            return OK;
        f->noise = undecomposed(*f->noise_orig);
    }

    return scale_dipole_fit_noise_cov(f, nave);
}

//=============================================================================================================

/**
 * @brief Set up all resources needed for dipole fitting: channels, covariance, projection, and forward model.
 */
DipoleFitData* DipoleFitData::setup_dipole_fit_data(const std::string& mriname,
                                                    const std::string& measname,
                                                    const std::string& bemname,
                                                    Vector3f* r0,
                                                    EEGSphereModel* eeg_model,
                                                    int accurate_coils,
                                                    const std::string& badname,
                                                    const std::string& noisename,
                                                    float grad_std,
                                                    float mag_std,
                                                    float eeg_std,
                                                    float mag_reg,
                                                    float grad_reg,
                                                    float eeg_reg,
                                                    int diagnoise,
                                                    const std::vector<std::string>& projnames,
                                                    int include_meg,
                                                    int include_eeg,
                                                    const std::vector<std::string>& ch_names)
{
    auto res = std::make_unique<DipoleFitData>();
    // Owned from the start, so that it is freed once, also when the setup fails
    res->eeg_model.reset(eeg_model);
    StringList badlist;
    int nbad = 0;
    StringList file_bads;
    int file_nbad = 0;
    int coord_frame = FIFFV_COORD_HEAD;
    std::optional<Covariance> cov;
    std::unique_ptr<SensorCoilSet> templates;
    std::vector<Compensation> comps;
    std::unique_ptr<SensorCoilSet> comp_coils;

    /*
       * Read the coordinate transformations
       */
    if (!mriname.empty()) {
        const auto mriHead = read_trans(mne::path_from_utf8(mriname), FIFFV_COORD_MRI, FIFFV_COORD_HEAD);
        if (!mriHead) {
            mne::Log::critical("{}", mriHead.error().what());
            return nullptr;
        }
        res->mri_head_t = std::make_unique<mne::Transform>(*mriHead);
    } else if (!bemname.empty()) {
        mne::Log::warning("{} Source of MRI / head transform required for the BEM model is missing", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
        return nullptr;
    } else {
        float move[] = {0.0, 0.0, 0.0};
        float rot[3][3] = {{1.0, 0.0, 0.0},
                           {0.0, 1.0, 0.0},
                           {0.0, 0.0, 1.0}};
        Eigen::Matrix3f rotMat;
        rotMat << rot[0][0], rot[0][1], rot[0][2],
            rot[1][0], rot[1][1], rot[1][2],
            rot[2][0], rot[2][1], rot[2][2];
        Eigen::Vector3f moveVec = Eigen::Map<Eigen::Vector3f>(move);
        res->mri_head_t = std::make_unique<mne::Transform>(FIFFV_COORD_MRI, FIFFV_COORD_HEAD, rotMat, moveVec);
    }

    res->mri_head_t->print();
    const auto megHead = read_trans(mne::path_from_utf8(measname), FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD);
    if (!megHead) {
        mne::Log::critical("{}", megHead.error().what());
        return nullptr;
    }
    res->meg_head_t = std::make_unique<mne::Transform>(*megHead);
    res->meg_head_t->print();
    /*
       * Read the bad channel lists
       */
    if (!badname.empty()) {
        if (!read_bad_channels_file(badname, badlist))
            return nullptr;
        nbad = static_cast<int>(badlist.size());
        mne::Log::info("{} bad channels read from {}.", nbad, badname);
    }
    {
        FIFFStream measStream(mne::path_from_utf8(measname));
        if (measStream.open()) {
            file_bads = measStream.read_bad_channels(measStream.dirtree());
            file_nbad = static_cast<int>(file_bads.size());
            measStream.close();
        }
    }
    if (file_nbad > 0) {
        if (badlist.empty())
            nbad = 0;
        for (int k = 0; k < file_nbad; k++) {
            badlist.push_back(file_bads[k]);
            nbad++;
        }
        file_bads.clear();
        mne::Log::info("{} bad channels read from the data file.", file_nbad);
    }
    mne::Log::info("{} bad channels total.", nbad);
    /*
       * Read the channel information
       */
    if (!read_meg_eeg_channels(measname,
                               include_meg,
                               include_eeg,
                               badlist,
                               res->chs,
                               res->nmeg,
                               res->neeg))
        return nullptr;

    if (!ch_names.empty()) {
        // Only the channels asked for, MEG before EEG as read, as mne.fit_dipole fits evoked.pick(ch_names)
        std::vector<ChannelInfo> chosen;
        int nmeg = 0;
        for (int i = 0; i < res->nmeg + res->neeg; ++i) {
            if (std::ranges::find(ch_names, res->chs[static_cast<std::size_t>(i)].ch_name) != ch_names.end()) {
                chosen.push_back(res->chs[static_cast<std::size_t>(i)]);
                nmeg += i < res->nmeg ? 1 : 0;
            }
        }
        res->neeg = static_cast<int>(chosen.size()) - nmeg;
        res->nmeg = nmeg;
        res->chs = std::move(chosen);
        if (res->chs.empty()) {
            mne::Log::critical("None of the {} channels asked for is a good MEG or EEG channel of {}", ch_names.size(), measname);
            return nullptr;
        }
    }
    if (res->nmeg > 0)
        mne::Log::info("Will use {:3} MEG channels from {}", res->nmeg, measname);
    if (res->neeg > 0)
        mne::Log::info("Will use {:3} EEG channels from {}", res->neeg, measname);
    {
        int nch_total = res->nmeg + res->neeg;
        res->ch_names.clear();
        for (int i = 0; i < nch_total; i++)
            res->ch_names.push_back(res->chs[i].ch_name);
    }
    /*
       * Make coil definitions
       */
    res->coord_frame = coord_frame;
    if (coord_frame == FIFFV_COORD_HEAD) {
        templates = SensorCoilSet::read_coil_defs(mne::resource_path("general/coilDefinitions/coil_def.dat"));
        if (!templates) {
            return nullptr;
        }

        assert(res->meg_head_t);
        res->meg_coils = templates->create_meg_coils(res->chs,
                                                     res->nmeg,
                                                     accurate_coils ? FWD_COIL_ACCURACY_ACCURATE : FWD_COIL_ACCURACY_NORMAL,
                                                     *res->meg_head_t);
        if (!res->meg_coils)
            return nullptr;
        res->eeg_els = SensorCoilSet::create_eeg_els({res->chs.begin() + res->nmeg, res->chs.end()},
                                                     res->neeg);
        if (!res->eeg_els)
            return nullptr;
        mne::Log::info("Head coordinate coil definitions created.");
    } else {
        mne::Log::warning("{} Cannot handle computations in {} coordinates", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), std::string(mne::Transform::frame_name(coord_frame)));
        return nullptr;
    }
    /*
       * Forward model setup
       */
    res->bemname = bemname;
    if (r0) {
        res->r0 = *r0;
    }
    /*
       * Compensation data
       */
    Info compInfo;
    {
        FIFFStream compStream(mne::path_from_utf8(measname));
        if (!compStream.open())
            return nullptr;
        std::shared_ptr<FIFFDirNode> compInfoNode;
        if (!compStream.read_meas_info(compStream.dirtree(), compInfo, compInfoNode)) {
            compStream.close();
            return nullptr;
        }
        compStream.close();
    }
    comps = compInfo.comps;
    if (!comps.empty()) { /* Compensation channel information may be needed */
        std::vector<ChannelInfo> comp_chs;
        int ncomp = 0;

        mne::Log::info("{} compensation data sets in {}", comps.size(), measname);
        for (int k = 0; k < std::ssize(compInfo.chs); k++) {
            if (compInfo.chs[k].kind == FIFFV_REF_MEG_CH) {
                comp_chs.push_back(compInfo.chs[k]);
                ncomp++;
            }
        }
        if (ncomp > 0) {
            comp_coils = templates->create_meg_coils(comp_chs,
                                                     ncomp,
                                                     FWD_COIL_ACCURACY_NORMAL,
                                                     *res->meg_head_t);
            if (!comp_coils) {
                return nullptr;
            }
            mne::Log::info("{} compensation channels in {}", comp_coils->ncoil(), measname);
        }
    }
    /*
       * Ready to set up the forward model
       */
    if (setup_forward_model(res.get(), comps, comp_coils.get()) == FAIL)
        return nullptr;
    res->column_norm = COLUMN_NORM_LOC;
    /*
       * Projection data should go here
       */
    std::vector<std::filesystem::path> projPaths;
    projPaths.reserve(projnames.size());
    for (const std::string& projname : projnames)
        projPaths.emplace_back(mne::path_from_utf8(projname));
    auto projection = detail::read_fit_projections(projPaths, std::span(res->chs).first(static_cast<std::size_t>(res->nmeg) + static_cast<std::size_t>(res->neeg)));
    if (!projection) {
        mne::Log::critical("{}", projection.error().what());
        return nullptr;
    }
    res->projs = std::move(*projection);
    if (!res->projs.empty()) {
        mne::Log::info("Final projection operator is:");
        mne::Log::info("{}", detail::report_projections(res->projs, "\t"));

        res->nproj = Projection::make_projector(res->projs, res->ch_names, res->proj);
        if (res->nproj == 0)
            res->proj.resize(0, 0);
    } else
        mne::Log::info("No projection will be applied to the data.");

    /*
        * Noise covariance
        */
    if (!noisename.empty()) {
        auto read = mne::read_cov(mne::path_from_utf8(noisename));
        if (!read) {
            mne::Log::critical("{}", read.error().what());
            return nullptr;
        }
        cov = std::move(*read);
        if (!cov->diag && cov->data.rows() != cov->dim) {
            mne::Log::critical("The noise covariance in {} is not stored as a full or diagonal matrix", noisename);
            return nullptr;
        }
        if (cov->data.sum() == 0.0) {
            mne::Log::critical("Sum of covariance matrix elements is zero!");
            return nullptr;
        }
        mne::Log::info("Read a {} noise-covariance matrix from {}", cov->diag ? "diagonal" : "full", noisename);
    } else {
        cov = ad_hoc_noise(res->meg_coils.get(), res->eeg_els.get(), grad_std, mag_std, eeg_std);
    }
    res->noise = detail::pick_noise_cov(*cov, res->ch_names, true, res->chs);
    if (!res->noise) {
        return nullptr;
    }

    mne::Log::info("Picked appropriate channels from the noise-covariance matrix.");
    cov.reset();
    Covariance& noise = *res->noise;

    /*
       * Apply the projection operator to the noise-covariance matrix
       */
    if (res->nproj > 0) {
        if (!detail::project_noise_cov(noise, res->proj))
            return nullptr;
        mne::Log::info("Projection applied to the covariance matrix.");
    }

    /*
       * Force diagonal noise covariance?
       */
    if (diagnoise) {
        detail::revert_noise_cov_to_diag(noise);
        mne::Log::info("Using only the main diagonal of the noise-covariance matrix.");
    }

    /*
       * Regularize the possibly deficient noise-covariance matrix
       */
    if (!noise.diag) {
        Eigen::Vector3f regs;
        int do_it;

        regs[FIFFV_MNE_COV_CH_MEG_MAG] = mag_reg;
        regs[FIFFV_MNE_COV_CH_MEG_GRAD] = grad_reg;
        regs[FIFFV_MNE_COV_CH_EEG] = eeg_reg;
        /*
         * Classify the channels
         */
        if (!detail::classify_noise_channels(noise, std::span(res->chs).first(static_cast<std::size_t>(res->nmeg) + static_cast<std::size_t>(res->neeg))))
            return nullptr;
        /*
         * Do we need to do anything?
         */
        do_it = 0;
        for (int k = 0; k < noise.dim; k++) {
            if (noise.chClass[k] != FIFFV_MNE_COV_CH_UNKNOWN &&
                regs[noise.chClass[k]] > 0.0)
                do_it++;
        }
        /*
         * Apply regularization if necessary
         */
        if (do_it > 0)
            detail::regularize_noise_cov(noise, regs);
        else
            mne::Log::info("No regularization applied to the noise-covariance matrix");
    }

    /*
       * Do the decomposition and check that the matrix is positive definite
       */
    mne::Log::info("Decomposing the noise covariance...");
    if (!noise.diag) {
        if (!detail::decompose_noise_cov(noise))
            return nullptr;
        mne::Log::info("Eigenvalue decomposition done.");
        noise.eig = noise.eig.cwiseMax(0.0);
    } else {
        mne::Log::info("Decomposition not needed for a diagonal covariance matrix.");
    }
    res->whitener = detail::noise_whitener(noise);
    if (res->whitener.size() == 0)
        return nullptr;

    badlist.clear();
    return res.release();
}

//=============================================================================================================

bool DipoleFitData::print_fields(const Eigen::Vector3f& rd,
                                 const Eigen::Vector3f& Q,
                                 float time,
                                 float integ,
                                 DipoleFitData& fit,
                                 const Evoked& data,
                                 std::ostream& out)
{
    const int nch = fit.nmeg + fit.neeg;
    const auto values = detail::EvokedValues::pick(data, std::span(fit.ch_names).first(static_cast<std::size_t>(nch)));
    if (!values) {
        mne::Log::warning("print_fields: the data do not hold the {} fit channels", nch);
        return false;
    }
    Eigen::VectorXf measured(nch);
    if (values->values_at_time(time, integ, false, measured) == FAIL) {
        mne::Log::warning("Cannot pick time: {:7.1f} ms", 1000 * time);
        return false;
    }
    if (!apply_projector(fit.proj, measured))
        return false;

    Eigen::MatrixXf fwd(nch, 3);
    if (compute_dipole_field(fit, rd, false, fwd) == FAIL)
        return false;
    const Eigen::VectorXf predicted = fwd * Q;

    for (int k = 0; k < nch; ++k) {
        const double scale = k < fit.nmeg ? 1e15 : 1e6;
        out << fit.ch_names[k] << '\t' << scale * measured[k] << '\t' << scale * predicted[k] << '\n';
    }
    return true;
}

//=============================================================================================================

/**
 * @brief Compute the forward solution for one or more dipoles, applying projections and whitening.
 */
std::unique_ptr<DipoleForward> dipole_forward(DipoleFitData* d,
                                              float** rd,
                                              int ndip,
                                              std::unique_ptr<DipoleForward> old)
{
    std::unique_ptr<DipoleForward> res;
    float S[3];
    int k;
    /*
   * Allocate data if necessary
   */
    if (old && old->ndip == ndip && old->nch == d->nmeg + d->neeg) {
        res = std::move(old);
    } else {
        res = std::make_unique<DipoleForward>();
        int nch = d->nmeg + d->neeg;
        int m = 3 * ndip;
        res->fwd.resize(m, nch);
        res->uu.resize(m, nch);
        res->vv.resize(m, m);
        res->sing.resize(m);
        res->scales.resize(m);
        res->rd.resize(ndip, 3);
        res->nch = nch;
        res->ndip = ndip;
    }

    for (k = 0; k < ndip; k++) {
        res->rd.row(k) = Eigen::Map<const Eigen::Vector3f>(rd[k]).transpose();
        /*
     * Calculate the field of three orthogonal dipoles
     */
        Eigen::MatrixXf this_fwd(d->nmeg + d->neeg, 3);
        Eigen::Map<const Eigen::Vector3f> rd_k(rd[k]);
        if ((DipoleFitData::compute_dipole_field(*d, rd_k, true, this_fwd)) == FAIL)
            return nullptr;
        for (int p = 0; p < 3; p++)
            res->fwd.row(3 * k + p) = this_fwd.col(p).transpose();
        /*
     * Choice of column normalization
     * (componentwise normalization is not recommended)
     */
        if (d->column_norm == COLUMN_NORM_LOC || d->column_norm == COLUMN_NORM_COMP) {
            for (int p = 0; p < 3; p++)
                S[p] = res->fwd.row(3 * k + p).squaredNorm();
            if (d->column_norm == COLUMN_NORM_COMP) {
                for (int p = 0; p < 3; p++)
                    res->scales[3 * k + p] = std::sqrt(static_cast<double>(S[p]));
            } else {
                /*
     * Divide by three or not?
     */
                res->scales[3 * k + 0] = res->scales[3 * k + 1] = res->scales[3 * k + 2] = std::sqrt(static_cast<double>(S[0] + S[1] + S[2])) / 3.0;
            }
            for (int p = 0; p < 3; p++) {
                if (res->scales[3 * k + p] > 0.0) {
                    res->scales[3 * k + p] = 1.0 / res->scales[3 * k + p];
                    res->fwd.row(3 * k + p) *= res->scales[3 * k + p];
                } else
                    res->scales[3 * k + p] = 1.0;
            }
        } else {
            res->scales[3 * k] = 1.0;
            res->scales[3 * k + 1] = 1.0;
            res->scales[3 * k + 2] = 1.0;
        }
    }

    /*
   * SVD: A = U · Σ · V^T  where A is m×n (3*ndip × nch)
   *   uu stores right singular vectors (V^T rows, length nch) for data-space projections
   *   vv stores left  singular vectors (U^T rows, length m)   for dipole-moment reconstruction
   */
    {
        int m = 3 * ndip;
        int n = d->nmeg + d->neeg;
        int udim = std::min(m, n);
        JacobiSVD<MatrixXf> svd(res->fwd, ComputeFullU | ComputeFullV);
        res->sing = svd.singularValues();
        res->uu = svd.matrixV().transpose().topRows(udim);
        res->vv = svd.matrixU().transpose().topRows(udim);
    }

    return res;
}

//=============================================================================================================

/**
 * @brief Convenience function to compute the forward field of a single dipole.
 */
std::unique_ptr<DipoleForward> DipoleFitData::dipole_forward_one(DipoleFitData* d,
                                                                 const Eigen::Vector3f& rd,
                                                                 std::unique_ptr<DipoleForward> old)
{
    float* rds[1];
    rds[0] = const_cast<float*>(rd.data());
    return dipole_forward(d, rds, 1, std::move(old));
}

//=============================================================================================================
// Dipole fitting - evaluation
/**
 * @brief Calculate the residual sum of squares for dipole fit evaluation.
 */
static float fit_eval(const VectorXf& rd, const void* user)
{
    DipoleFitData* fit = const_cast<DipoleFitData*>(static_cast<const DipoleFitData*>(user));
    DipoleForward* fwd;
    FitDipUserRec* fuser = fit->user;
    double Bm2, one;
    int ncomp, c;

    fuser->fwd = DipoleFitData::dipole_forward_one(fit, rd.head<3>(), std::move(fuser->fwd));
    fwd = fuser->fwd.get();
    ncomp = fwd->sing[2] / fwd->sing[0] > fuser->limit ? 3 : 2;
    if (fuser->report_dim)
        mne::Log::info("ncomp = {}", ncomp);

    Eigen::Map<const VectorXf> Bmap(fuser->B, fwd->nch);
    for (c = 0, Bm2 = 0.0; c < ncomp; c++) {
        one = fwd->uu.row(c).dot(Bmap);
        Bm2 = Bm2 + one * one;
    }
    return fuser->B2 - Bm2;
}

/**
 * @brief Find the best initial guess using precomputed SVD of the forward solutions.
 */
static int find_best_guess(const Eigen::Ref<const Eigen::VectorXf>& B,
                           int nch,
                           DipoleGuessGrid* guess,
                           float limit,
                           int& bestp,
                           float& goodp)
{
    int k, c;
    double B2, Bm2, this_good, one;
    int best = -1;
    float good = 0.0;
    DipoleForward* fwd;
    int ncomp;

    B2 = B.squaredNorm();
    for (k = 0; k < guess->nguess; k++) {
        fwd = guess->guess_fwd[k].get();
        if (fwd->nch == nch) {
            ncomp = fwd->sing[2] / fwd->sing[0] > limit ? 3 : 2;
            for (c = 0, Bm2 = 0.0; c < ncomp; c++) {
                one = fwd->uu.row(c).dot(B);
                Bm2 = Bm2 + one * one;
            }
            this_good = 1.0 - (B2 - Bm2) / B2;
            if (this_good > good) {
                best = k;
                good = this_good;
            }
        }
    }
    if (best < 0) {
        mne::Log::warning("No reasonable initial guess found.");
        return FAIL;
    }
    bestp = best;
    goodp = good;
    return OK;
}

/**
 * @brief Create the initial tetrahedron simplex for dipole position search.
 */
static MatrixXf make_initial_dipole_simplex(const Eigen::Vector3f& r0,
                                            float size)
{
    /*
   * For this definition of a regular tetrahedron, see
   *
   * http://mathworld.wolfram.com/Tetrahedron.html
   *
   */
    float x = std::sqrt(3.0) / 3.0f;
    float r = std::sqrt(6.0) / 12.0f;
    float R = 3 * r;
    float d = x / 2.0f;
    float rr[][3] = {{x, 0.0f, -r},
                     {-d, 0.5f, -r},
                     {-d, -0.5f, -r},
                     {0.0f, 0.0f, R}};

    MatrixXf simplex = MatrixXf::Zero(4, 3);

    for (int j = 0; j < 4; j++) {
        simplex.row(j) = Eigen::Map<const Vector3f>(rr[j]).transpose() * size + r0.transpose();
    }
    return simplex;
}

static bool dipole_report_func(int loop,
                               const VectorXf& fitpar,
                               double fval_lo,
                               double fval_hi,
                               double par_diff)
{
    mne::Log::info("loop {} rd {:7.2f} {:7.2f} {:7.2f} fval {:g} {:g} par diff {:g}", loop, 1000 * fitpar[0], 1000 * fitpar[1], 1000 * fitpar[2], fval_lo, fval_hi, 1000 * par_diff);

    return true;
}

/**
 * @brief Fit the dipole moment once the location is known.
 */
static int fit_Q(DipoleFitData* fit,
                 const Eigen::Ref<const Eigen::VectorXf>& B,
                 const Eigen::Vector3f& rd,
                 float limit,
                 Eigen::Vector3f& Q,
                 int& ncomp,
                 float& res)
{
    int c;
    const auto fwd = DipoleFitData::dipole_forward_one(fit, rd, nullptr);
    float Bm2, one;

    if (!fwd)
        return FAIL;

    ncomp = fwd->sing[2] / fwd->sing[0] > limit ? 3 : 2;

    Q.setZero();
    for (c = 0, Bm2 = 0.0; c < ncomp; c++) {
        one = fwd->uu.row(c).dot(B);
        Q += (one / fwd->sing[c]) * fwd->vv.row(c).head(3).transpose();
        Bm2 = Bm2 + one * one;
    }
    /*
   * Counteract the effect of column normalization
   */
    for (c = 0; c < 3; c++)
        Q[c] = fwd->scales[c] * Q[c];
    res = B.squaredNorm() - Bm2;

    return OK;
}

/**
 * @brief The volume of the 95 % confidence ellipsoid of a fitted position, as xfit and mne.fit_dipole compute it.
 *
 * The model is linearised at the fit: the Jacobian of the whitened field by the position along the moment, across it
 * and towards the origin (central differences of 0.1 mm) and by the moment along the same axes (1 % of it);
 * C = (J^T J)^+ and v = 4 pi / 3 sqrt(7.81^3 l1 l2 l3) with l the eigenvalues of the position block of C.
 *
 * @return The volume in m^3; 0 if a field cannot be computed.
 */
static float confidence_volume(DipoleFitData* fit, const Eigen::Vector3f& rd, const Eigen::Vector3f& Q)
{
    const int nch = fit->nmeg + fit->neeg;
    const double amplitude = Q.cast<double>().norm();
    if (amplitude <= 0.0)
        return 0.0f;
    Eigen::Matrix3d direction;
    const Eigen::Vector3d ori = Q.cast<double>() / amplitude;
    const Eigen::Vector3d rvec = rd.cast<double>() - fit->r0.cast<double>();
    direction.row(0) = ori.transpose();
    Eigen::Vector3d depth = rvec - ori * ori.dot(rvec);
    if (depth.norm() <= 0.0)
        return 0.0f;
    depth.normalize();
    direction.row(2) = depth.transpose();
    direction.row(1) = depth.cross(ori).transpose();

    Eigen::MatrixXf field(nch, 3);
    Eigen::MatrixXd J(nch, 6);
    constexpr double delta = 1e-4;
    for (int i = 0; i < 3; ++i) {
        Eigen::VectorXd sides[2];
        for (int side = 0; side < 2; ++side) {
            const Eigen::Vector3f at = rd + ((side == 0 ? -delta : delta) * direction.row(i).transpose()).cast<float>();
            if (DipoleFitData::compute_dipole_field(*fit, at, true, field) != OK)
                return 0.0f;
            sides[side] = field.cast<double>() * Q.cast<double>();
        }
        J.col(i) = (sides[1] - sides[0]) / (2.0 * delta);
    }
    if (DipoleFitData::compute_dipole_field(*fit, rd, true, field) != OK)
        return 0.0f;
    // The field is linear in the moment: its derivative along each axis is exact
    for (int i = 0; i < 3; ++i)
        J.col(3 + i) = field.cast<double>() * direction.row(i).transpose();
    // The units of position and moment differ by orders: normalised for the inversion, then reverted
    const double positionNorm = J.leftCols(3).norm();
    const double momentNorm = J.middleCols(3, 2).norm();
    if (positionNorm <= 0.0 || momentNorm <= 0.0)
        return 0.0f;
    Eigen::Matrix<double, 6, 1> norm;
    norm << positionNorm, positionNorm, positionNorm, momentNorm, momentNorm, momentNorm;
    const Eigen::MatrixXd normalized = J * norm.cwiseInverse().asDiagonal();
    const Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double, 6, 6>> solver(normalized.transpose() * normalized);
    const Eigen::Matrix<double, 6, 1> values = solver.eigenvalues();
    const double cutoff = 1e-14 * values.cwiseAbs().maxCoeff();
    Eigen::Matrix<double, 6, 1> inverse;
    for (int i = 0; i < 6; ++i)
        inverse(i) = std::abs(values(i)) > cutoff ? 1.0 / values(i) : 0.0;
    Eigen::Matrix<double, 6, 6> C = solver.eigenvectors() * inverse.asDiagonal() * solver.eigenvectors().transpose();
    C = norm.cwiseInverse().asDiagonal() * C * norm.cwiseInverse().asDiagonal();
    const Eigen::Vector3d positionValues = Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d>(C.topLeftCorner<3, 3>(), Eigen::EigenvaluesOnly).eigenvalues();
    const double product = 476.379541 * positionValues.prod();
    return product > 0.0 ? static_cast<float>(4.0 * std::numbers::pi / 3.0 * std::sqrt(product)) : 0.0f;
}

//=============================================================================================================
// Dipole fitting - main entry point
/**
 * @brief Fit a single dipole to the measured field at a given time point using simplex optimization.
 *
 * @param[in] fit       Precomputed fitting data (forward model, noise, projection).
 * @param[in] guess     Initial guess positions for the dipole search.
 * @param[in] time      Time point being fitted (seconds).
 * @param[in,out] B     Measured field vector (whitened in-place).
 * @param[in] verbose   If non-zero, print intermediate results.
 * @param[out] res      The fitted dipole result.
 * @return true if fit succeeded, false on failure.
 */
bool DipoleFitData::fit_one(DipoleFitData* fit,
                            DipoleGuessGrid* guess,
                            float time,
                            Eigen::Ref<Eigen::VectorXf> B,
                            int verbose,
                            ECD& res)
{
    VectorXf vals(4);                  /* Values at the vertices */
    float limit = 0.2f;                /* (pseudo) radial component omission limit */
    float size = 1e-2f;                /* Size of the initial simplex */
    float ftol[] = {1e-2f, 1e-2f};     /* Tolerances on the the two passes */
    float atol[] = {0.2e-3f, 0.2e-3f}; /* If dipole movement between two iterations is less than this,
                                                  we consider to have converged */
    int ntol = 2;
    int max_eval = 1000;                    /* Limit for fit function evaluations */
    int report_interval = verbose ? 1 : -1; /* How often to report the intermediate result */

    int best;
    float good = 0.0f;
    float final_val = std::numeric_limits<float>::max();
    Eigen::Vector3f rd_final, Q;
    FitDipUserRec user;
    int k, neval, neval_tot, nchan, ncomp;
    int fit_fail;
    Vector3f rd_guess;

    nchan = fit->nmeg + fit->neeg;
    user.fwd = nullptr;

    if (!apply_projector(fit->proj, B))
        return false;

    if (fit->whitener.cols() != nchan) {
        mne::Log::warning("Incompatible covariance matrix. Cannot whiten the data.");
        return false;
    }
    const Eigen::VectorXf whitened = (fit->whitener * B.cast<double>()).cast<float>();
    B = whitened;
    /*
   * Get the initial guess
   */
    if (find_best_guess(B, nchan, guess, limit, best, good) < 0)
        return false;

    user.limit = limit;
    user.B = B.data();
    user.B2 = B.squaredNorm();
    user.fwd = nullptr;
    user.report_dim = false;
    fit->user = &user;

    rd_guess = guess->rr.row(best).transpose();
    rd_final = rd_guess;

    neval_tot = 0;
    fit_fail = false;
    for (k = 0; k < ntol; k++) {
        /*
     * Do first pass with the sphere model
     */
        if (fit->fit_mag_dipoles)
            fit->funcs = fit->mag_dipole_funcs.get(); // the guesses were computed with these too
        else if (k == 0)
            fit->funcs = fit->sphere_funcs.get();
        else
            fit->funcs = !fit->bemname.empty() ? fit->bem_funcs.get() : fit->sphere_funcs.get();

        MatrixXf simplexMat = make_initial_dipole_simplex(rd_guess, size);
        for (int p = 0; p < 4; p++)
            vals[p] = fit_eval(simplexMat.row(p), fit);

        // Capture fit pointer in type-safe lambda — no void* needed
        auto cost = [fit](const VectorXf& x) -> float {
            return fit_eval(x, fit);
        };

        if (!mne::SimplexAlgorithm::simplex_minimize<float>(
                simplexMat,      /* The initial simplex */
                vals,            /* Function values at the vertices */
                ftol[k],         /* Relative convergence tolerance for the target function */
                atol[k],         /* Absolute tolerance for the change in the parameters */
                cost,            /* The cost function (captures fit data) */
                max_eval,        /* Maximum number of function evaluations */
                neval,           /* Number of function evaluations */
                report_interval, /* How often to report (-1 = no_reporting) */
                dipole_report_func)) {
            if (k == 0) {
                return false;
            } else {
                float rv = 2.0f * (vals.maxCoeff() - vals.minCoeff()) / (vals.maxCoeff() + vals.minCoeff());
                mne::Log::warning("Warning (t = {:8.1f} ms) : g = {:6.1f} % final val = {:7.3f} rtol = {:f}", 1000 * time, 100 * (1 - vals[0] / user.B2), vals[0], rv);
                fit_fail = true;
            }
        }
        rd_final = simplexMat.row(0).transpose();
        rd_guess = simplexMat.row(0).transpose();

        neval_tot += neval;
        final_val = vals[0];
    }
    /*
     * The two passes stop at 1 % of the residual, some millimetres from its minimum: restarts on the full model, each
     * from the best point so far, refine the position until the simplex shrinks to fit_tol without moving it further
     */
    if (fit->fit_tol > 0.0f && !fit_fail) {
        if (!fit->fit_mag_dipoles)
            fit->funcs = !fit->bemname.empty() ? fit->bem_funcs.get() : fit->sphere_funcs.get();
        constexpr int max_restarts = 6;
        float restart = 2e-3f;
        auto cost = [fit](const VectorXf& x) -> float {
            return fit_eval(x, fit);
        };
        for (int pass = 0; pass < max_restarts; ++pass) {
            MatrixXf simplexMat = make_initial_dipole_simplex(rd_guess, std::max(restart, 2.0f * fit->fit_tol));
            for (int p = 0; p < 4; p++)
                vals[p] = fit_eval(simplexMat.row(p), fit);
            const bool converged = mne::SimplexAlgorithm::simplex_minimize<float>(simplexMat, vals, 0.0f, fit->fit_tol, cost, max_eval, neval, report_interval, dipole_report_func);
            neval_tot += neval;
            const float moved = (simplexMat.row(0).transpose() - rd_guess).norm();
            if (vals[0] <= final_val) {
                rd_guess = simplexMat.row(0).transpose();
                final_val = vals[0];
            }
            if (!converged)
                mne::Log::warning("t = {:8.1f} ms : the refinement of the position did not converge in {} evaluations", 1000 * time, max_eval);
            if (moved < fit->fit_tol)
                break;
            restart = moved;
        }
        rd_final = rd_guess;
    }
    /*
   * Confidence limits should be computed here
   */
    /*
   * Compute the dipole moment at the final point
   */
    if (fit_Q(fit, B, rd_final, user.limit, Q, ncomp, final_val) == OK) {
        res.time = time;
        res.valid = true;
        res.rd = rd_final;
        res.Q = Q;
        res.good = 1.0 - final_val / user.B2;
        if (fit_fail)
            res.good = -res.good;
        res.khi2 = final_val;
        res.nfree = nchan - 3 - ncomp - fit->nproj;
        res.neval = neval_tot;
        res.conf_vol = confidence_volume(fit, rd_final, Q);
    } else {
        return false;
    }

    return true;
}

//=============================================================================================================

/**
 * @brief Compute the forward field for a dipole at position rd, applying projection and whitening.
 *
 * The output matrix fwd is nch x 3, with columns corresponding to X, Y, Z orientations.
 */
int DipoleFitData::compute_dipole_field(DipoleFitData& d, const Eigen::Vector3f& rd, int whiten, Eigen::Ref<Eigen::MatrixXf> fwd)
{
    static const Eigen::Vector3f Qx(1.0f, 0.0f, 0.0f);
    static const Eigen::Vector3f Qy(0.0f, 1.0f, 0.0f);
    static const Eigen::Vector3f Qz(0.0f, 0.0f, 1.0f);
    int nch = d.nmeg + d.neeg;
    /*
   * Compute the fields
   */
    if (d.nmeg > 0) {
        int nmeg = d.meg_coils->ncoil();
        if (d.funcs->meg_vec_field) {
            /*
             * Use the vector field function: computes all three dipole
             * orientations at once. Output is 3 x ncoil, we need nch x 3.
             */
            Eigen::MatrixXf vec_meg(3, nmeg);
            if (d.funcs->meg_vec_field(rd, *d.meg_coils, vec_meg, d.funcs->meg_client) != OK)
                return FAIL;
            fwd.topRows(nmeg) = vec_meg.transpose();
        } else {
            auto fwd0 = fwd.col(0).head(nmeg);
            auto fwd1 = fwd.col(1).head(nmeg);
            auto fwd2 = fwd.col(2).head(nmeg);
            if (d.funcs->meg_field(rd, Qx, *d.meg_coils, fwd0, d.funcs->meg_client) != OK)
                return FAIL;
            if (d.funcs->meg_field(rd, Qy, *d.meg_coils, fwd1, d.funcs->meg_client) != OK)
                return FAIL;
            if (d.funcs->meg_field(rd, Qz, *d.meg_coils, fwd2, d.funcs->meg_client) != OK)
                return FAIL;
        }
    }

    if (d.neeg > 0) {
        int neeg = d.eeg_els->ncoil();
        if (d.funcs->eeg_vec_pot) {
            /*
             * Use the vector potential function: computes all three dipole
             * orientations at once. Output is 3 x ncoil, we need nch x 3.
             */
            Eigen::MatrixXf vec_eeg(3, neeg);
            if (d.funcs->eeg_vec_pot(rd, *d.eeg_els, vec_eeg, d.funcs->eeg_client) != OK)
                return FAIL;
            fwd.block(d.nmeg, 0, neeg, 3) = vec_eeg.transpose();
        } else {
            auto fwd0 = fwd.col(0).segment(d.nmeg, neeg);
            auto fwd1 = fwd.col(1).segment(d.nmeg, neeg);
            auto fwd2 = fwd.col(2).segment(d.nmeg, neeg);
            if (d.funcs->eeg_pot(rd, Qx, *d.eeg_els, fwd0, d.funcs->eeg_client) != OK)
                return FAIL;
            if (d.funcs->eeg_pot(rd, Qy, *d.eeg_els, fwd1, d.funcs->eeg_client) != OK)
                return FAIL;
            if (d.funcs->eeg_pot(rd, Qz, *d.eeg_els, fwd2, d.funcs->eeg_client) != OK)
                return FAIL;
        }
    }

    /*
   * Apply projection
   */
    if (!apply_projector(d.proj, fwd))
        return FAIL;

    /*
   * Whiten
   */
    if (d.noise && whiten) {
        if (d.whitener.cols() != nch) {
            mne::Log::warning("Incompatible covariance matrix. Cannot whiten the data.");
            return FAIL;
        }
        const Eigen::MatrixXf whitened = (d.whitener * fwd.cast<double>()).cast<float>();
        fwd = whitened;
    }

    return OK;
}
