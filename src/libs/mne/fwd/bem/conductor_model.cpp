//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     conductor_model.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           1DIce <lars.debor@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2017
 * @brief    BEM model implementation — FIFF I/O for layered surfaces and pre-inverted potential-solution matrices, IP-approach setup, and the dipole-field/potential evaluators that drive the BEM forward solver.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "conductor_model.h"
#include <mne/base/placement_issue.h>

#include "bem_coil_solution.h"
#include "eeg_sphere_model.h"
#include <mne/fwd/compute/forward_compensator.h>
#include <mne/fwd/fwd_types.h>
#include <mne/base/log.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/fwd/surface/mesh_triangle.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/named_matrix.h>
#include <mne/base/string_utils.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <functional>
#include <memory>
#include <string_view>
#include <thread>
#include <cmath>
#include <numbers>

static const Eigen::Vector3f Qx(1.0f, 0.0f, 0.0f);
static const Eigen::Vector3f Qy(0.0f, 1.0f, 0.0f);
static const Eigen::Vector3f Qz(0.0f, 0.0f, 1.0f);

//=============================================================================================================
// Local constants
//=============================================================================================================

namespace
{
constexpr int X = 0;
constexpr int Z = 2;
constexpr int FAIL = -1;
constexpr int OK = 0;
constexpr int LOADED = 1;    // fwd_bem_load_solution: successfully loaded
constexpr int NOT_FOUND = 0; // fwd_bem_load_solution: solution not available

// BEM file suffixes (kept for documentation).
[[maybe_unused]] constexpr auto BEM_SUFFIX = "-bem.fif";
constexpr auto BEM_SOL_SUFFIX = "-bem-sol.fif";
constexpr float EPS = 1e-5f; // Minimum magnetic dipole to integration point distance (m)
constexpr float CEPS = 1e-5f;
}

namespace mne
{

struct SurfExpl
{
    int kind;
    const std::string name;
};

struct MethodExpl
{
    int method;
    const std::string name;
};

} // namespace mne

static mne::SurfExpl surf_expl[] = {{FIFFV_BEM_SURF_ID_BRAIN, "inner skull"},
                                    {FIFFV_BEM_SURF_ID_SKULL, "outer skull"},
                                    {FIFFV_BEM_SURF_ID_HEAD, "scalp"},
                                    {-1, "unknown"}};

static mne::MethodExpl method_expl[] = {{mne::FWD_BEM_CONSTANT_COLL, "constant collocation"},
                                        {mne::FWD_BEM_LINEAR_COLL, "linear collocation"},
                                        {-1, "unknown"}};

static std::string_view strip_from(std::string_view s, std::string_view suffix)
{
    return s.ends_with(suffix) ? s.substr(0, s.size() - suffix.size()) : s;
}


namespace mne
{

/**
 * @brief Lookup record mapping a FIFF coordinate frame integer ID to its human-readable name.
 */
struct FrameNameRec
{
    int frame;
    std::string_view name;
};

}

std::string_view mne_coord_frame_name_40(int frame)

{
    static const mne::FrameNameRec frames[] = {
        {FIFFV_COORD_UNKNOWN, "unknown"},
        {FIFFV_COORD_DEVICE, "MEG device"},
        {FIFFV_COORD_ISOTRAK, "isotrak"},
        {FIFFV_COORD_HPI, "hpi"},
        {FIFFV_COORD_HEAD, "head"},
        {FIFFV_COORD_MRI, "MRI (surface RAS)"},
        {FIFFV_MNE_COORD_MRI_VOXEL, "MRI voxel"},
        {FIFFV_COORD_MRI_SLICE, "MRI slice"},
        {FIFFV_COORD_MRI_DISPLAY, "MRI display"},
        {FIFFV_MNE_COORD_CTF_DEVICE, "CTF MEG device"},
        {FIFFV_MNE_COORD_CTF_HEAD, "CTF/4D/KIT head"},
        {FIFFV_MNE_COORD_RAS, "RAS (non-zero origin)"},
        {FIFFV_MNE_COORD_MNI_TAL, "MNI Talairach"},
        {FIFFV_MNE_COORD_FS_TAL_GTZ, "Talairach (MNI z > 0)"},
        {FIFFV_MNE_COORD_FS_TAL_LTZ, "Talairach (MNI z < 0)"},
        {-1, "unknown"}};
    int k;
    for (k = 0; frames[k].frame != -1; k++) {
        if (frame == frames[k].frame)
            return frames[k].name;
    }
    return frames[k].name;
}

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

// The inverse of a square matrix: one LU decomposition, the columns of the identity solved in parallel blocks
Eigen::MatrixXf parallel_inverse(const Eigen::MatrixXf& matrix)
{
    const Eigen::PartialPivLU<Eigen::MatrixXf> lu(matrix);
    const Eigen::Index n = matrix.rows();
    constexpr Eigen::Index kBlock = 64;
    Eigen::MatrixXf inverse(n, n);
    const auto blocks = static_cast<std::size_t>((n + kBlock - 1) / kBlock);
    ThreadPool::global().parallel_for(0, blocks, [&](std::size_t block) {
        const Eigen::Index first = static_cast<Eigen::Index>(block) * kBlock;
        const Eigen::Index width = std::min(kBlock, n - first);
        inverse.middleCols(first, width) = lu.solve(Eigen::MatrixXf::Identity(n, n).middleCols(first, width));
    });
    return inverse;
}

struct ForwardThreadArg
{
    //=========================================================================================================
    /**
     * Constructs the Forward Thread Argument
     */
    ForwardThreadArg();

    //=========================================================================================================
    /**
     * Destroys the Forward Thread Argument
     */
    ~ForwardThreadArg();

    //=========================================================================================================
    /**
     * Create a thread-safe duplicate for EEG parallel forward computation.
     *
     * @param[in] one         Template thread argument to duplicate.
     * @param[in] bem_model   Whether to duplicate the BEM model sub-object.
     *
     * @return Thread-safe duplicate.
     */
    static std::unique_ptr<ForwardThreadArg> create_eeg_multi_thread_duplicate(ForwardThreadArg& one, bool bem_model);

    //=========================================================================================================
    /**
     * Create a thread-safe duplicate for MEG parallel forward computation.
     *
     * @param[in] one         Template thread argument to duplicate.
     * @param[in] bem_model   Whether to duplicate the BEM model sub-object.
     *
     * @return Thread-safe duplicate.
     */
    static std::unique_ptr<ForwardThreadArg> create_meg_multi_thread_duplicate(ForwardThreadArg& one, bool bem_model);

    Eigen::MatrixXf* res;              /**< Destination for the solution (ncoil x nsources). */
    Eigen::MatrixXf* res_grad;         /**< Gradient result (ncoil x 3*nsources). */
    int off;                           /**< Offset within the result to the first source space vertex solution. */
    fwdFieldFunc field_pot;            /**< Computes the field or potential for one dipole orientation. */
    fwdVecFieldFunc vec_field_pot;     /**< Computes the field or potential for all dipole orientations. */
    fwdFieldGradFunc field_pot_grad;   /**< Computes the gradient of field or potential for one dipole orientation. */
    SensorCoilSet* coils_els;          /**< The coil definitions. */
    void* client;                      /**< Client data for the field computation function. */
    mne::SourceSpace* s;               /**< The source space to process. */
    bool fixed_ori;                    /**< Compute fixed orientation solution? */
    int comp;                          /**< Which component to compute for free orientations. */
    int stat;                          /**< Result status (OK or FAIL). */
    std::function<void()> client_free; /**< Releases owned client sub-objects. */
};

ForwardThreadArg::ForwardThreadArg()
: res(nullptr)
, res_grad(nullptr)
, off(0)
, field_pot(nullptr)
, vec_field_pot(nullptr)
, field_pot_grad(nullptr)
, coils_els(nullptr)
, client(nullptr)
, s(nullptr)
, fixed_ori(false)
, comp(-1)
, stat(-1)
{
}

//=============================================================================================================

ForwardThreadArg::~ForwardThreadArg()
{
    if (client_free)
        client_free();
}

//=============================================================================================================

std::unique_ptr<ForwardThreadArg> ForwardThreadArg::create_eeg_multi_thread_duplicate(ForwardThreadArg& one, bool bem_model)
{
    auto res = std::make_unique<ForwardThreadArg>();

    *res = one;
    res->client_free = nullptr; /* Don't copy the source's deleter */
    if (bem_model) {
        auto bem = std::make_shared<ConductorModel>();
        *bem = *static_cast<ConductorModel*>(res->client);
        bem->v0.resize(0);
        res->client = bem.get();
        res->client_free = [bem]() {
        }; /* shared_ptr releases ConductorModel on destruction */
    }
    return res;
}

//=============================================================================================================

std::unique_ptr<ForwardThreadArg> ForwardThreadArg::create_meg_multi_thread_duplicate(ForwardThreadArg& one, bool bem_model)
{
    auto res = std::make_unique<ForwardThreadArg>();
    ForwardCompensator* orig = static_cast<ForwardCompensator*>(one.client);

    *res = one;
    res->client_free = nullptr; /* Don't copy the source's deleter */

    // Each thread gets its own work buffers; the compensation and its coils are read-only and shared.
    auto comp = std::make_shared<ForwardCompensator>(*orig);
    comp->work.resize(0);
    comp->vec_work.resize(0, 0);

    res->client = comp.get();

    if (bem_model) {
        auto bem = std::make_shared<ConductorModel>();
        *bem = *static_cast<ConductorModel*>(comp->client);
        bem->v0.resize(0);
        comp->client = bem.get();
        /* shared_ptrs release their objects when client_free is destroyed */
        res->client_free = [comp, bem]() {
        };
    } else {
        res->client_free = [comp]() {
        };
    }
    return res;
}

//=============================================================================================================

void meg_eeg_fwd_one_source_space(ForwardThreadArg* a)
/*
 * Compute the MEG or EEG forward solution for one source space
 * and possibly for only one source component
 */
{
    SourceSpace* s = a->s;
    int j, p, q;

    int ncoil = a->coils_els->ncoil();
    Eigen::MatrixXf tmp_vec_res(3, ncoil); /* Only needed for vec_field_pot (3 rows → 3 columns) */

    auto fail = [&]() {
        a->stat = FAIL;
    };

    p = a->off;
    q = 3 * a->off;
    if (a->fixed_ori) {                         /* The normal source component only */
        if (a->field_pot_grad && a->res_grad) { /* Gradient requested? */
            for (j = 0; j < s->np; j++) {
                if (s->inuse[j]) {
                    if (a->field_pot_grad(s->point(j),
                                          s->normal(j),
                                          *a->coils_els,
                                          a->res->col(p),
                                          a->res_grad->col(q),
                                          a->res_grad->col(q + 1),
                                          a->res_grad->col(q + 2),
                                          a->client) != OK) {
                        fail();
                        return;
                    }
                    q = q + 3;
                    p++;
                }
            }
        } else {
            for (j = 0; j < s->np; j++)
                if (s->inuse[j]) {
                    if (a->field_pot(s->point(j),
                                     s->normal(j),
                                     *a->coils_els,
                                     a->res->col(p),
                                     a->client) != OK) {
                        fail();
                        return;
                    }
                    p++;
                }
        }
    } else {                                    /* All source components */
        if (a->field_pot_grad && a->res_grad) { /* Gradient requested? */
            for (j = 0; j < s->np; j++) {
                if (s->inuse[j]) {
                    if (a->comp < 0) { /* Compute all components */
                        if (a->field_pot_grad(s->point(j),
                                              Qx, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                        if (a->field_pot_grad(s->point(j),
                                              Qy, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                        if (a->field_pot_grad(s->point(j),
                                              Qz, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                    } else if (a->comp == 0) { /* Compute x component */
                        if (a->field_pot_grad(s->point(j),
                                              Qx, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                        q = q + 3;
                        p++;
                        q = q + 3;
                        p++;
                    } else if (a->comp == 1) { /* Compute y component */
                        q = q + 3;
                        p++;
                        if (a->field_pot_grad(s->point(j),
                                              Qy, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                        q = q + 3;
                        p++;
                    } else if (a->comp == 2) { /* Compute z component */
                        q = q + 3;
                        p++;
                        q = q + 3;
                        p++;
                        if (a->field_pot_grad(s->point(j),
                                              Qz, *a->coils_els, a->res->col(p), a->res_grad->col(q), a->res_grad->col(q + 1), a->res_grad->col(q + 2),
                                              a->client) != OK) {
                            fail();
                            return;
                        }
                        q = q + 3;
                        p++;
                    }
                }
            }
        } else {
            for (j = 0; j < s->np; j++) {
                if (s->inuse[j]) {
                    if (a->vec_field_pot) {
                        if (a->vec_field_pot(s->point(j), *a->coils_els, tmp_vec_res, a->client) != OK) {
                            fail();
                            return;
                        }
                        a->res->col(p++) = tmp_vec_res.row(0).transpose();
                        a->res->col(p++) = tmp_vec_res.row(1).transpose();
                        a->res->col(p++) = tmp_vec_res.row(2).transpose();
                    } else {
                        if (a->comp < 0) { /* Compute all components here */
                            if (a->field_pot(s->point(j), Qx, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                            if (a->field_pot(s->point(j), Qy, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                            if (a->field_pot(s->point(j), Qz, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                        } else if (a->comp == 0) { /* Compute x component */
                            if (a->field_pot(s->point(j), Qx, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                            p++;
                            p++;
                        } else if (a->comp == 1) { /* Compute y component */
                            p++;
                            if (a->field_pot(s->point(j), Qy, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                            p++;
                        } else if (a->comp == 2) { /* Compute z component */
                            p++;
                            p++;
                            if (a->field_pot(s->point(j), Qz, *a->coils_els, a->res->col(p++), a->client) != OK) {
                                fail();
                                return;
                            }
                        }
                    }
                }
            }
        }
    }
    a->stat = OK;
    return;
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ConductorModel::ConductorModel()
: nsurf(0)
, bem_method(FWD_BEM_UNKNOWN)
, nsol(0)
, head_mri_t()
, ip_approach_limit(FWD_BEM_IP_APPROACH_LIMIT)
, use_ip_approach(false)
{
}

//=============================================================================================================

ConductorModel::~ConductorModel()
{
    // surfs cleaned up automatically via shared_ptr
    this->fwd_bem_free_solution();
}

//=============================================================================================================

void ConductorModel::fwd_bem_free_solution()
{
    this->solution.resize(0, 0);
    this->sol_name.clear();
    this->v0.resize(0);
    this->bem_method = FWD_BEM_UNKNOWN;
    this->nsol = 0;
}

//=============================================================================================================

std::filesystem::path ConductorModel::fwd_bem_make_bem_sol_name(const std::filesystem::path& name)
/*
     * Make a standard BEM solution file name
     */
{
    const std::string file = mne::utf8_from_path(name);
    return mne::path_from_utf8(std::string(strip_from(strip_from(strip_from(file, ".fif"), "-sol"), "-bem")) + BEM_SOL_SUFFIX);
}

//=============================================================================================================

const std::string& ConductorModel::fwd_bem_explain_surface(int kind)
{
    int k;

    for (k = 0; surf_expl[k].kind >= 0; k++)
        if (surf_expl[k].kind == kind)
            return surf_expl[k].name;

    return surf_expl[k].name;
}

//=============================================================================================================

const std::string& ConductorModel::fwd_bem_explain_method(int method)

{
    int k;

    for (k = 0; method_expl[k].method >= 0; k++)
        if (method_expl[k].method == method)
            return method_expl[k].name;

    return method_expl[k].name;
}

//=============================================================================================================

int ConductorModel::get_int(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& node, int what, int* res)
/*
     * Wrapper to get int's
     */
{
    std::optional<FIFFTag> t_pTag;
    if (t_pTag = node->find_tag(stream, what); t_pTag) {
        if (t_pTag->data_type() != FIFFT_INT) {
            mne::Log::warning("Expected an integer tag : {} (found data type {} instead)", what, t_pTag->data_type());
            return FAIL;
        }
        *res = *t_pTag->to_int();
        return OK;
    }
    return FAIL;
}

//=============================================================================================================

MeshSurface* ConductorModel::fwd_bem_find_surface(int kind)
{
    for (int k = 0; k < this->nsurf; k++)
        if (this->surfs[k]->id == kind)
            return this->surfs[k].get();
    mne::Log::warning("Desired surface ({} = {}) not found.", kind, fwd_bem_explain_surface(kind));
    return nullptr;
}

//=============================================================================================================

std::unique_ptr<ConductorModel> ConductorModel::fwd_bem_load_surfaces(const std::filesystem::path& name, const std::vector<int>& kinds)
/*
 * Load a set of surfaces
 */
{
    std::vector<std::shared_ptr<MeshSurface>> surfs;
    const int nkind = static_cast<int>(kinds.size());
    Eigen::VectorXf sigma_tmp(nkind);
    int j, k;

    if (nkind <= 0) {
        mne::Log::critical("No surfaces specified to fwd_bem_load_surfaces");
        return nullptr;
    }

    for (k = 0; k < nkind; k++) {
        float cond = -1.0f;
        auto s = MeshSurface::read_bem_surface(name, kinds[k], true, cond);
        if (!s)
            return nullptr;
        if (cond < 0.0) {
            mne::Log::critical("No conductivity available for surface {}", fwd_bem_explain_surface(kinds[k]));
            return nullptr;
        }
        if (s->coord_frame != FIFFV_COORD_MRI) {
            mne::Log::critical("{} FreeSurferSurface {} not specified in MRI coordinates.", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), fwd_bem_explain_surface(kinds[k]));
            return nullptr;
        }
        sigma_tmp[k] = cond;
        surfs.push_back(std::move(s));
    }
    auto m = std::make_unique<ConductorModel>();

    m->surf_name = utf8_from_path(name);
    m->nsurf = nkind;
    m->surfs = std::move(surfs);
    m->sigma = sigma_tmp;
    m->ntri.resize(nkind);
    m->np.resize(nkind);
    m->gamma.resize(nkind, nkind);
    m->source_mult.resize(nkind);
    m->field_mult.resize(nkind);
    /*
     * Build a shifted conductivity array with sigma[-1] = 0 (outside)
     */
    Eigen::VectorXf sigma1(nkind + 1);
    sigma1[0] = 0.0f;
    sigma1.tail(nkind) = m->sigma;
    // sigma[j] below refers to sigma1[j+1], sigma[j-1] to sigma1[j]
    /*
     * Gamma factors and multipliers
     */
    for (j = 0; j < m->nsurf; j++) {
        m->ntri[j] = m->surfs[j]->ntri;
        m->np[j] = m->surfs[j]->np;
        m->source_mult[j] = 2.0f / (sigma1[j + 1] + sigma1[j]);
        m->field_mult[j] = sigma1[j + 1] - sigma1[j];
        for (k = 0; k < m->nsurf; k++)
            m->gamma(j, k) = (sigma1[k + 1] - sigma1[k]) / (sigma1[j + 1] + sigma1[j]);
    }

    return m;
}

//=============================================================================================================

std::unique_ptr<ConductorModel> ConductorModel::fwd_bem_load_homog_surface(const std::filesystem::path& name)
/*
 * Load surfaces for the homogeneous model
 */
{
    return fwd_bem_load_surfaces(name, {FIFFV_BEM_SURF_ID_BRAIN});
}

//=============================================================================================================

std::unique_ptr<ConductorModel> ConductorModel::fwd_bem_load_three_layer_surfaces(const std::filesystem::path& name)
/*
 * Load surfaces for three-layer model
 */
{
    return fwd_bem_load_surfaces(name, {FIFFV_BEM_SURF_ID_HEAD, FIFFV_BEM_SURF_ID_SKULL, FIFFV_BEM_SURF_ID_BRAIN});
}

//=============================================================================================================

int ConductorModel::fwd_bem_load_solution(const std::filesystem::path& name, int bemMethod)
/*
     * Load the potential solution matrix and attach it to the model
     */
{
    FIFFStream stream(name);

    std::shared_ptr<FIFFDirNode> bem_node;
    int method;
    std::optional<FIFFTag> t_pTag;
    int nSolutions;

    if (!stream.open()) {
        stream.close();
        return NOT_FOUND;
    }

    /*
       * Find the BEM data
       */
    {
        std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_BEM);

        if (nodes.size() == 0) {
            mne::Log::warning("No BEM data in {}", mne::utf8_from_path(name));
            stream.close();
            return NOT_FOUND;
        }
        bem_node = nodes[0];
    }
    /*
        * Approximation method
        */
    if (get_int(stream, bem_node, FIFF_BEM_APPROX, &method) != OK) {
        stream.close();
        return NOT_FOUND;
    }
    if (method == FIFFV_BEM_APPROX_CONST)
        method = FWD_BEM_CONSTANT_COLL;
    else if (method == FIFFV_BEM_APPROX_LINEAR)
        method = FWD_BEM_LINEAR_COLL;
    else {
        mne::Log::warning("Cannot handle BEM approximation method : {}", method);
        stream.close();
        return FAIL;
    }
    if (bemMethod != FWD_BEM_UNKNOWN && method != bemMethod) {
        mne::Log::warning("Approximation method in file : {} desired : {}", method, bemMethod);
        stream.close();
        return NOT_FOUND;
    }
    {
        int dim, k;

        if (t_pTag = bem_node->find_tag(stream, FIFF_BEM_POT_SOLUTION); !t_pTag) {
            stream.close();
            return FAIL;
        }
        std::int32_t ndim;
        std::vector<std::int32_t> dims;
        t_pTag->matrix_dimensions(ndim, dims);

        if (ndim != 2) {
            mne::Log::warning("Expected a two-dimensional solution matrix instead of a {} dimensional one", ndim);
            stream.close();
            return FAIL;
        }
        for (k = 0, dim = 0; k < nsurf; k++)
            dim = dim + ((method == FWD_BEM_LINEAR_COLL) ? surfs[k]->np : surfs[k]->ntri);
        if (dims[0] != dim || dims[1] != dim) {
            mne::Log::warning("Expected a {} x {} solution matrix instead of a {} x {}  one", dim, dim, dims[0], dims[1]);
            stream.close();
            return NOT_FOUND;
        }

        MatrixXf tmp_sol = t_pTag->to_float_matrix().transpose();
        nSolutions = dims[1];
    }
    fwd_bem_free_solution();
    sol_name = utf8_from_path(name);
    solution = t_pTag->to_float_matrix().transpose();
    this->nsol = nSolutions;
    this->bem_method = method;
    stream.close();

    return LOADED;
}

//=============================================================================================================

int ConductorModel::fwd_bem_set_head_mri_t(const mne::Transform& t)
/*
     * Set the coordinate transformation
     */
{
    if (t.from == FIFFV_COORD_HEAD && t.to == FIFFV_COORD_MRI) {
        head_mri_t = t;
        return OK;
    } else if (t.from == FIFFV_COORD_MRI && t.to == FIFFV_COORD_HEAD) {
        head_mri_t = t.inverted();
        return OK;
    } else {
        mne::Log::warning("{} Improper coordinate transform delivered to fwd_bem_set_head_mri_t", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
        return FAIL;
    }
}

//=============================================================================================================

std::unique_ptr<SourceSpace> ConductorModel::make_guesses(MeshSurface* guess_surf, float guessrad, const Eigen::Vector3f& guess_r0, float grid, float exclude, float mindist)
{
    std::unique_ptr<MeshSurface> sphere_owner;
    std::unique_ptr<SourceSpace> res;
    int k;
    float dist;

    if (!guess_surf) {
        mne::Log::info("Making a spherical guess space with radius {:7.1f} mm...", 1000 * guessrad);

        const std::filesystem::path bemFile = mne::resource_path("general/surf2bem/icos.fif");
        std::error_code error;
        if (!std::filesystem::exists(bemFile, error)) {
            mne::Log::debug("{} does not exist.", mne::utf8_from_path(bemFile));
            return res;
        }

        sphere_owner = MeshSurface::read_bem_surface(bemFile, 9003, false);
        if (!sphere_owner)
            return res;

        for (k = 0; k < sphere_owner->np; k++) {
            dist = sphere_owner->point(k).norm();
            sphere_owner->rr.row(k) = (guessrad * sphere_owner->rr.row(k) / dist) + guess_r0.transpose();
        }
        if (sphere_owner->add_geometry_info(true) == FAIL)
            return res;
        guess_surf = sphere_owner.get();
    } else {
        mne::Log::info("Guess surface ({} = {}) is in {} coordinates", guess_surf->id, ConductorModel::fwd_bem_explain_surface(guess_surf->id), mne_coord_frame_name_40(guess_surf->coord_frame));
    }
    mne::Log::info("Filtering (grid = {:6.0f} mm)...", 1000 * grid);
    res = SourceSpace::make_volume_source_space(*guess_surf, grid, exclude, mindist);

    return res;
}

//=============================================================================================================

double ConductorModel::calc_beta(const Eigen::Vector3d& rk, const Eigen::Vector3d& rk1)

{
    Eigen::Vector3d rkk1 = rk1 - rk;
    double size = rkk1.norm();

    return log((rk.norm() * size + rk.dot(rkk1)) /
               (rk1.norm() * size + rk1.dot(rkk1))) /
        size;
}

//=============================================================================================================

void ConductorModel::lin_pot_coeff(const Eigen::Vector3f& from, MeshTriangle& to, Eigen::Vector3d& omega) /* The final result */
/*
          * The linear potential matrix element computations
          */
{
    Eigen::Vector3d y1, y2, y3; /* Corners with origin at from */
    double l1, l2, l3;          /* Lengths of y1, y2, and y3 */
    double solid;               /* The standard solid angle */
    Eigen::Vector3d vec_omega;  /* The cross-product integral */
    double triple;              /* (y1 x y2) . y3 */
    double ss;
    double beta[3], bbeta[3];
    int j, k;
    double n2, area2;
    static const double solid_eps = 4.0 * std::numbers::pi / 1.0E6;
    /*
       * Corners with origin at from (float → double)
       */
    y1 = (to.r1 - from).cast<double>();
    y2 = (to.r2 - from).cast<double>();
    y3 = (to.r3 - from).cast<double>();
    /*
       * Circular indexing for vertex access
       */
    const Eigen::Vector3d* y_arr[5] = {&y3, &y1, &y2, &y3, &y1};
    const Eigen::Vector3d** yy = y_arr + 1; /* yy can have index -1! */
    /*
       * The standard solid angle computation
       */
    Eigen::Vector3d cross = y1.cross(y2);
    triple = cross.dot(y3);

    l1 = y1.norm();
    l2 = y2.norm();
    l3 = y3.norm();
    ss = (l1 * l2 * l3 + y1.dot(y2) * l3 + y1.dot(y3) * l2 + y2.dot(y3) * l1);
    solid = 2.0 * atan2(triple, ss);
    if (std::fabs(solid) < solid_eps) {
        omega.setZero();
    } else {
        /*
         * Calculate the magic vector vec_omega
         */
        for (j = 0; j < 3; j++)
            beta[j] = calc_beta(*yy[j], *yy[j + 1]);
        bbeta[0] = beta[2] - beta[0];
        bbeta[1] = beta[0] - beta[1];
        bbeta[2] = beta[1] - beta[2];

        vec_omega.setZero();
        for (j = 0; j < 3; j++)
            vec_omega += bbeta[j] * (*yy[j]);
        /*
         * Put it all together...
         */
        area2 = 2.0 * to.area;
        n2 = 1.0 / (area2 * area2);
        Eigen::Vector3d nn_d = to.nn.cast<double>();
        for (k = 0; k < 3; k++) {
            Eigen::Vector3d z = yy[k + 1]->cross(*yy[k - 1]);
            Eigen::Vector3d diff = *yy[k - 1] - *yy[k + 1];
            omega[k] = n2 * (-area2 * z.dot(nn_d) * solid + triple * diff.dot(vec_omega));
        }
    }
#ifdef CHECK
    /*
       * Check it out!
       *
       * omega1 + omega2 + omega3 = solid
       */
    double rel1 = (solid + omega[0] + omega[1] + omega[2]) / solid;
    /*
       * The other way of evaluating...
       */
    Eigen::Vector3d check = Eigen::Vector3d::Zero();
    Eigen::Vector3d nn_check = to.nn.cast<double>();
    for (k = 0; k < 3; k++) {
        Eigen::Vector3d z = nn_check.cross(*yy[k]);
        check += omega[k] * z;
    }
    check *= -area2 / triple;
    mne::Log::info("({:g},{:g},{:g}) =? ({:g},{:g},{:g})", check[0], check[1], check[2], vec_omega[0], vec_omega[1], vec_omega[2]);
    check -= vec_omega;
    double rel2 = sqrt(check.dot(check) / vec_omega.dot(vec_omega));
    mne::Log::info("err1 = {:g}, err2 = {:g}", 100 * rel1, 100 * rel2);
#endif
    return;
}

//=============================================================================================================

void ConductorModel::correct_auto_elements(MeshSurface& surf, Eigen::MatrixXf& mat)
/*
          * Improve auto-element approximation...
          */
{
    float sum, miss;
    int nnode = surf.np;
    int ntri = surf.ntri;
    int nmemb;
    int j, k;
    float pi2 = static_cast<float>(2.0 * std::numbers::pi);
    MeshTriangle* tri;

#ifdef SIMPLE
    for (j = 0; j < nnode; j++) {
        sum = 0.0;
        for (k = 0; k < nnode; k++)
            sum = sum + mat(j, k);
        mne::Log::info("row {} sum = {:g} missing = {:g}", j + 1, sum / pi2, 1.0 - sum / pi2);
        mat(j, j) = pi2 - sum;
    }
#else
    for (j = 0; j < nnode; j++) {
        /*
         * How much is missing?
         */
        sum = 0.0;
        for (k = 0; k < nnode; k++)
            sum = sum + mat(j, k);
        miss = pi2 - sum;
        nmemb = surf.nneighbor_tri[j];
        /*
         * The node itself receives one half
         */
        mat(j, j) = miss / 2.0;
        /*
         * The rest is divided evenly among the member nodes...
         */
        miss = miss / (4.0 * nmemb);
        for (k = 0, tri = surf.tris.data(); k < ntri; k++, tri++) {
            if (tri->vert[0] == j) {
                mat(j, tri->vert[1]) = mat(j, tri->vert[1]) + miss;
                mat(j, tri->vert[2]) = mat(j, tri->vert[2]) + miss;
            } else if (tri->vert[1] == j) {
                mat(j, tri->vert[0]) = mat(j, tri->vert[0]) + miss;
                mat(j, tri->vert[2]) = mat(j, tri->vert[2]) + miss;
            } else if (tri->vert[2] == j) {
                mat(j, tri->vert[0]) = mat(j, tri->vert[0]) + miss;
                mat(j, tri->vert[1]) = mat(j, tri->vert[1]) + miss;
            }
        }
    }
#endif
    return;
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_lin_pot_coeff(const std::vector<MeshSurface*>& surfs, const std::function<bool(double, std::string_view)>& progress)
/*
 * Calculate the coefficients for linear collocation approach
 */
{
    // Rows in blocks, between which progress is told and may stop the computation (a cancelled job)
    constexpr int kRowsPerBlock = 256;
    int np1, np2, ntri, np_tot;
    int p, q;
    int joff, koff;
    MeshSurface* surf1;
    MeshSurface* surf2;

    for (p = 0, np_tot = 0; p < static_cast<int>(surfs.size()); p++)
        np_tot += surfs[p]->np;

    Eigen::MatrixXf mat = Eigen::MatrixXf::Zero(np_tot, np_tot);
    double rowsDone = 0.0;
    const double rowsTotal = static_cast<double>(np_tot) * static_cast<double>(surfs.size());
    for (p = 0, joff = 0; p < static_cast<int>(surfs.size()); p++, joff = joff + np1) {
        surf1 = surfs[p];
        np1 = surf1->np;
        for (q = 0, koff = 0; q < static_cast<int>(surfs.size()); q++, koff = koff + np2) {
            surf2 = surfs[q];
            np2 = surf2->np;
            ntri = surf2->ntri;

            mne::Log::info("\t\t{} ({}) -> {} ({}) ... ", fwd_bem_explain_surface(surf1->id), np1, fwd_bem_explain_surface(surf2->id), np2);

            // The rows are independent: each vertex of the first surface against every triangle of the second
            for (int first = 0; first < np1; first += kRowsPerBlock) {
                const int last = std::min(np1, first + kRowsPerBlock);
                ThreadPool::global().parallel_for(static_cast<std::size_t>(first), static_cast<std::size_t>(last), [&](std::size_t vertex) {
                    const int jv = static_cast<int>(vertex);
                    Eigen::VectorXd values = Eigen::VectorXd::Zero(np2);
                    Eigen::Vector3d coeffs;
                    for (int t = 0; t < ntri; t++) {
                        MeshTriangle& triangle = surf2->tris[static_cast<std::size_t>(t)];
                        // No contribution from a triangle that this vertex belongs to
                        if (p == q && (triangle.vert[0] == jv || triangle.vert[1] == jv || triangle.vert[2] == jv))
                            continue;
                        lin_pot_coeff(surf1->point(jv), triangle, coeffs);
                        for (int corner = 0; corner < 3; corner++)
                            values[triangle.vert[corner]] -= coeffs[corner];
                    }
                    for (int v = 0; v < np2; v++)
                        mat(jv + joff, v + koff) = static_cast<float>(values[v]);
                });
                rowsDone += static_cast<double>(last - first);
                if (progress && !progress(rowsDone / rowsTotal, "Computing the coefficients")) {
                    return {};
                }
            }
            if (p == q) {
                Eigen::MatrixXf sub_mat = mat.block(joff, koff, np1, np1);
                correct_auto_elements(*surf1, sub_mat);
                mat.block(joff, koff, np1, np1) = sub_mat;
            }
            mne::Log::info("[done]");
        }
    }
    return mat;
}

//=============================================================================================================

int ConductorModel::fwd_bem_linear_collocation_solution(const std::function<bool(double, std::string_view)>& progress)
/*
     * Compute the linear collocation potential solution
     */
{
    // The coefficients take most of the time, the inversion the rest; the IP approach repeats both for one surface
    const auto step = [&progress](double from, double to) -> std::function<bool(double, std::string_view)> {
        if (!progress) {
            return {};
        }
        return [&progress, from, to](double fraction, std::string_view message) {
            return progress(from + (to - from) * fraction, message);
        };
    };
    Eigen::MatrixXf coeff;
    float ip_mult;
    int k;

    fwd_bem_free_solution();

    // Extract raw surface pointers for coefficient functions
    std::vector<MeshSurface*> rawSurfs;
    rawSurfs.reserve(nsurf);
    for (auto& s : surfs)
        rawSurfs.push_back(s.get());

    mne::Log::info("\nComputing the linear collocation solution...");
    mne::Log::info("\tMatrix coefficients...");
    coeff = fwd_bem_lin_pot_coeff(rawSurfs, step(0.0, 0.7));
    if (coeff.size() == 0 || (progress && !progress(0.7, "Inverting the coefficient matrix"))) {
        fwd_bem_free_solution();
        return FAIL;
    }

    for (k = 0, nsol = 0; k < nsurf; k++)
        nsol += surfs[k]->np;

    mne::Log::info("\tInverting the coefficient matrix...");
    solution = fwd_bem_multi_solution(coeff, &gamma, nsurf, np);
    if (solution.size() == 0 || (progress && !progress(0.85, "The coefficient matrix is inverted"))) {
        fwd_bem_free_solution();
        return FAIL;
    }

    /*
       * IP approach?
       */
    if ((nsurf == 3) &&
        (ip_mult = sigma[nsurf - 2] / sigma[nsurf - 1]) <= ip_approach_limit) {
        Eigen::MatrixXf ip_solution;

        mne::Log::info("IP approach required...");

        mne::Log::info("\tMatrix coefficients (homog)...");
        std::vector<MeshSurface*> last_surfs = {surfs.back().get()};
        coeff = fwd_bem_lin_pot_coeff(last_surfs, step(0.85, 0.95));
        if (coeff.size() == 0 || (progress && !progress(0.95, "Inverting the coefficient matrix of the inner surface"))) {
            fwd_bem_free_solution();
            return FAIL;
        }

        mne::Log::info("\tInverting the coefficient matrix (homog)...");
        ip_solution = fwd_bem_homog_solution(coeff, surfs[nsurf - 1]->np);
        if (ip_solution.size() == 0) {
            fwd_bem_free_solution();
            return FAIL;
        }

        mne::Log::info("\tModify the original solution to incorporate IP approach...");

        fwd_bem_ip_modify_solution(solution, ip_solution, ip_mult, nsurf, this->np);
    }
    bem_method = FWD_BEM_LINEAR_COLL;
    mne::Log::info("Solution ready.");
    return OK;
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_multi_solution(Eigen::MatrixXf& solids, const Eigen::MatrixXf* gamma, int nsurf, const Eigen::VectorXi& ntri)
/*
          * Invert I - solids/(2*std::numbers::pi)
          * Take deflation into account
          * The matrix is destroyed after inversion
          * This is the general multilayer case
          */
{
    int j, k, p, q;
    float defl;
    float pi2 = static_cast<float>(1.0 / (2 * std::numbers::pi));
    float mult;
    int joff, koff, jup, kup, ntot;

    for (j = 0, ntot = 0; j < nsurf; j++)
        ntot += ntri[j];
    defl = 1.0 / ntot;
    /*
       * Modify the matrix
       */
    for (p = 0, joff = 0; p < nsurf; p++) {
        jup = ntri[p] + joff;
        for (q = 0, koff = 0; q < nsurf; q++) {
            kup = ntri[q] + koff;
            mult = (gamma == nullptr) ? pi2 : pi2 * (*gamma)(p, q);
            for (j = joff; j < jup; j++)
                for (k = koff; k < kup; k++)
                    solids(j, k) = defl - solids(j, k) * mult;
            koff = kup;
        }
        joff = jup;
    }
    for (k = 0; k < ntot; k++)
        solids(k, k) = solids(k, k) + 1.0;

    return parallel_inverse(solids);
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_homog_solution(Eigen::MatrixXf& solids, int ntri)
/*
          * Invert I - solids/(2*std::numbers::pi)
          * Take deflation into account
          * The matrix is destroyed after inversion
          * This is the homogeneous model case
          */
{
    return fwd_bem_multi_solution(solids, nullptr, 1, Eigen::VectorXi::Constant(1, ntri));
}

//=============================================================================================================

void ConductorModel::fwd_bem_ip_modify_solution(Eigen::MatrixXf& solution, Eigen::MatrixXf& ip_solution, float ip_mult, int nsurf, const Eigen::VectorXi& ntri)
/*
          * Modify the solution according to the IP approach
          */
{
    int s;
    int j, k, joff, koff, nlast;
    float mult;

    for (s = 0, koff = 0; s < nsurf - 1; s++)
        koff = koff + ntri[s];
    nlast = ntri[nsurf - 1];

    mult = (1.0 + ip_mult) / ip_mult;

    mne::Log::info("\t\tCombining...");
    for (s = 0, joff = 0; s < nsurf; s++) {
        // Each row of this surface block times the IP solution, subtracted twice
        auto block = solution.block(joff, koff, ntri[s], nlast);
        const Eigen::MatrixXf product = block * ip_solution;
        block -= 2.0f * product;
        joff = joff + ntri[s];
    }

    /*
     * The lower right corner is a special case
     */
    for (j = 0; j < nlast; j++)
        for (k = 0; k < nlast; k++)
            solution(j + koff, k + koff) += mult * ip_solution(j, k);
    /*
     * Final scaling
     */
    mne::Log::info("done.\n\t\tScaling...");
    solution *= ip_mult;
    mne::Log::info("done.");
    return;
}

//=============================================================================================================

int ConductorModel::fwd_bem_check_solids(const Eigen::MatrixXf& angles, int ntri1, int ntri2, float desired)
/*
 * Check the angle computations
 */
{
    float sum;
    int j, k;
    int res = 0;

    Eigen::VectorXf sums(ntri1);
    for (j = 0; j < ntri1; j++) {
        sum = 0;
        for (k = 0; k < ntri2; k++)
            sum = sum + angles(j, k);
        sums[j] = sum / (2 * std::numbers::pi);
    }
    for (j = 0; j < ntri1; j++)
        /*
        * Three cases:
        * same surface: sum = 2*pi
        * to outer:     sum = 4*pi
        * to inner:     sum = 0*pi;
        */
        if (std::fabs(sums[j] - desired) > 1e-4) {
            mne::Log::warning("solid angle matrix: rowsum[{}] = 2PI*{:g}", j + 1, sums[j]);
            res = -1;
            break;
        }
    return res;
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_solid_angles(const std::vector<MeshSurface*>& surfs)
/*
          * Compute the solid angle matrix
          */
{
    MeshSurface* surf1;
    MeshSurface* surf2;
    MeshTriangle* tri;
    int ntri1, ntri2, ntri_tot;
    int j, k, p, q;
    int joff, koff;
    float result;
    float desired;

    for (p = 0, ntri_tot = 0; p < static_cast<int>(surfs.size()); p++)
        ntri_tot += surfs[p]->ntri;

    Eigen::MatrixXf solids = Eigen::MatrixXf::Zero(ntri_tot, ntri_tot);
    for (p = 0, joff = 0; p < static_cast<int>(surfs.size()); p++, joff = joff + ntri1) {
        surf1 = surfs[p];
        ntri1 = surf1->ntri;
        for (q = 0, koff = 0; q < static_cast<int>(surfs.size()); q++, koff = koff + ntri2) {
            surf2 = surfs[q];
            ntri2 = surf2->ntri;
            mne::Log::info("\t\t{} ({}) -> {} ({}) ... ", fwd_bem_explain_surface(surf1->id), ntri1, fwd_bem_explain_surface(surf2->id), ntri2);
            for (j = 0; j < ntri1; j++)
                for (k = 0, tri = surf2->tris.data(); k < ntri2; k++, tri++) {
                    if (p == q && j == k)
                        result = 0.0;
                    else
                        result = SurfaceOrVolume::solid_angle(surf1->tris[j].cent, *tri);
                    solids(j + joff, k + koff) = result;
                }
            mne::Log::info("[done]");
            if (p == q)
                desired = 1;
            else if (p < q)
                desired = 0;
            else
                desired = 2;
            Eigen::MatrixXf sub_block = solids.block(joff, koff, ntri1, ntri2);
            if (fwd_bem_check_solids(sub_block, ntri1, ntri2, desired) == FAIL) {
                return Eigen::MatrixXf();
            }
        }
    }
    return solids;
}

//=============================================================================================================

int ConductorModel::fwd_bem_constant_collocation_solution()
/*
     * Compute the solution for the constant collocation approach
     */
{
    Eigen::MatrixXf solids;
    int k;
    float ip_mult;

    fwd_bem_free_solution();

    // Extract raw surface pointers for coefficient functions
    std::vector<MeshSurface*> rawSurfs;
    rawSurfs.reserve(nsurf);
    for (auto& s : surfs)
        rawSurfs.push_back(s.get());

    mne::Log::info("\nComputing the constant collocation solution...");
    mne::Log::info("\tSolid angles...");
    solids = fwd_bem_solid_angles(rawSurfs);
    if (solids.size() == 0) {
        fwd_bem_free_solution();
        return FAIL;
    }

    for (k = 0, nsol = 0; k < nsurf; k++)
        nsol += surfs[k]->ntri;

    mne::Log::info("\tInverting the coefficient matrix...");
    solution = fwd_bem_multi_solution(solids, &gamma, nsurf, ntri);
    if (solution.size() == 0) {
        fwd_bem_free_solution();
        return FAIL;
    }
    /*
       * IP approach?
       */
    if ((nsurf == 3) &&
        (ip_mult = sigma[nsurf - 2] / sigma[nsurf - 1]) <= ip_approach_limit) {
        Eigen::MatrixXf ip_solution;

        mne::Log::info("IP approach required...");

        mne::Log::info("\tSolid angles (homog)...");
        std::vector<MeshSurface*> last_surfs = {surfs.back().get()};
        solids = fwd_bem_solid_angles(last_surfs);
        if (solids.size() == 0) {
            fwd_bem_free_solution();
            return FAIL;
        }

        mne::Log::info("\tInverting the coefficient matrix (homog)...");
        ip_solution = fwd_bem_homog_solution(solids, surfs[nsurf - 1]->ntri);
        if (ip_solution.size() == 0) {
            fwd_bem_free_solution();
            return FAIL;
        }

        mne::Log::info("\tModify the original solution to incorporate IP approach...");
        fwd_bem_ip_modify_solution(solution, ip_solution, ip_mult, nsurf, this->ntri);
    }
    bem_method = FWD_BEM_CONSTANT_COLL;
    mne::Log::info("Solution ready.");

    return OK;
}

//=============================================================================================================

int ConductorModel::fwd_bem_compute_solution(int bemMethod, const std::function<bool(double, std::string_view)>& progress)
/*
 * Compute the solution
 */
{
    /*
        * Compute the solution
        */
    if (bemMethod == FWD_BEM_LINEAR_COLL)
        return fwd_bem_linear_collocation_solution(progress);
    else if (bemMethod == FWD_BEM_CONSTANT_COLL)
        return fwd_bem_constant_collocation_solution();

    fwd_bem_free_solution();
    mne::Log::warning("Unknown BEM method: {}", bemMethod);
    return FAIL;
}

//=============================================================================================================

int ConductorModel::fwd_bem_load_recompute_solution(const std::filesystem::path& name, int bemMethod, int force_recompute)
/*
 * Load or recompute the potential solution matrix
 */
{
    int solres;

    if (!force_recompute) {
        fwd_bem_free_solution();
        solres = fwd_bem_load_solution(name, bemMethod);
        if (solres == LOADED) {
            mne::Log::info("\nLoaded {} BEM solution from {}", fwd_bem_explain_method(this->bem_method), mne::utf8_from_path(name));
            return OK;
        } else if (solres == FAIL)
            return FAIL;
#ifdef DEBUG
        else
            mne::Log::warning("Desired BEM  solution not available in {} ({})", name, err_get_error());
#endif
    }
    if (bemMethod == FWD_BEM_UNKNOWN)
        bemMethod = FWD_BEM_LINEAR_COLL;
    return fwd_bem_compute_solution(bemMethod);
}

//=============================================================================================================

int ConductorModel::fwd_bem_save_model(const std::filesystem::path& name) const
{
    if (nsurf == 0) {
        mne::Log::warning("[ConductorModel::fwd_bem_save_model] No model to save");
        return FAIL;
    }
    if (solution.size() > 0 && bem_method != FWD_BEM_CONSTANT_COLL && bem_method != FWD_BEM_LINEAR_COLL) {
        mne::Log::warning("[ConductorModel::fwd_bem_save_model] Unknown BEM method : {}", bem_method);
        return FAIL;
    }
    auto stream = FIFFStream::start_file(name);
    if (!stream) {
        return FAIL;
    }
    stream->start_block(FIFFB_BEM);
    int coordFrame = surfs[0]->coord_frame;
    stream->write_int(FIFF_BEM_COORD_FRAME, &coordFrame);
    for (int k = 0; k < nsurf; ++k) {
        surfs[k]->sigma = sigma[k];
        stream->start_block(FIFFB_BEM_SURF);
        surfs[k]->write_to_stream(*stream);
        stream->end_block(FIFFB_BEM_SURF);
    }
    if (solution.size() > 0) {
        int approx = (bem_method == FWD_BEM_CONSTANT_COLL) ? FIFFV_BEM_APPROX_CONST : FIFFV_BEM_APPROX_LINEAR;
        stream->write_int(FIFF_BEM_APPROX, &approx);
        stream->write_float_matrix(FIFF_BEM_POT_SOLUTION, solution);
    }
    stream->end_block(FIFFB_BEM);
    stream->end_file();
    return OK;
}

//=============================================================================================================

float ConductorModel::fwd_bem_inf_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp, const Eigen::Vector3f& dir)
/*
     * Infinite-medium magnetic field
     * (without \mu_0/4\pi)
     */
{
    Eigen::Vector3f diff = rp - rd;
    float diff2 = diff.squaredNorm();
    Eigen::Vector3f cr = Q.cross(diff);

    return cr.dot(dir) / (diff2 * std::sqrt(diff2));
}

//=============================================================================================================

float ConductorModel::fwd_bem_inf_pot(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp)
/*
     * The infinite medium potential
     */
{
    Eigen::Vector3f diff = rp - rd;
    float diff2 = diff.squaredNorm();
    return Q.dot(diff) / (4.0 * std::numbers::pi * diff2 * std::sqrt(diff2));
}

//=============================================================================================================

int ConductorModel::fwd_bem_specify_els(SensorCoilSet* els)
/*
     * Set up for computing the solution at a set of electrodes
     */
{
    SensorCoil* el;
    MeshSurface* scalp;
    int k, p, q, v;
    float r[3], w[3], dist;
    int best;
    MeshTriangle* tri;
    float x, y, z;
    BEMCoilSolution* sol = nullptr;

    if (solution.size() == 0) {
        mne::Log::warning("Solution not computed in fwd_bem_specify_els");
        return FAIL;
    }
    if (!els || els->ncoil() == 0)
        return OK;
    els->user_data.reset();
    const bool headElectrodes = els->coord_frame == FIFFV_COORD_HEAD;
    if (headElectrodes && head_mri_t.empty()) {
        mne::Log::warning("{} Head-to-MRI transform missing in fwd_bem_specify_els", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
        return FAIL;
    }
    if (!headElectrodes && els->coord_frame != FIFFV_COORD_MRI) {
        mne::Log::warning("{} Incompatible electrode coordinate frame {} in fwd_bem_specify_els", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), els->coord_frame);
        return FAIL;
    }
    els->user_data = std::make_unique<BEMCoilSolution>();
    sol = els->user_data.get();

    sol->ncoil = els->ncoil();
    sol->np = nsol;
    sol->solution = Eigen::MatrixXf::Zero(sol->ncoil, sol->np);
    /*
       * Go through all coils
       */
    for (k = 0; k < els->ncoil(); k++) {
        el = els->coils[k].get();
        scalp = surfs[0].get();
        /*
         * Go through all 'integration points'
         */
        for (p = 0; p < el->np; p++) {
            r[0] = el->rmag(p, 0);
            r[1] = el->rmag(p, 1);
            r[2] = el->rmag(p, 2);
            if (headElectrodes)
                mne::Transform::apply_trans(r, head_mri_t, FIFFV_MOVE);
            best = scalp->project_to_surface(Eigen::Map<const Eigen::Vector3f>(r), dist);
            if (best < 0) {
                mne::Log::warning("One of the electrodes could not be projected onto the scalp surface. How come?");
                els->user_data.reset();
                return FAIL;
            }
            if (bem_method == FWD_BEM_CONSTANT_COLL) {
                /*
                 * Simply pick the value at the triangle
                 */
                for (q = 0; q < nsol; q++)
                    sol->solution(k, q) += el->w[p] * solution(best, q);
            } else if (bem_method == FWD_BEM_LINEAR_COLL) {
                /*
                 * Calculate a linear interpolation between the vertex values
                 */
                tri = &scalp->tris[best];
                scalp->triangle_coords(Eigen::Map<const Eigen::Vector3f>(r), best, x, y, z);

                w[0] = el->w[p] * (1.0 - x - y);
                w[1] = el->w[p] * x;
                w[2] = el->w[p] * y;
                for (v = 0; v < 3; v++) {
                    for (q = 0; q < nsol; q++)
                        sol->solution(k, q) += w[v] * solution(tri->vert[v], q);
                }
            } else {
                mne::Log::warning("Unknown BEM approximation method : {}", bem_method);
                els->user_data.reset();
                return FAIL;
            }
        }
    }
    return OK;
}

//=============================================================================================================

void ConductorModel::fwd_bem_pot_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet* els, int all_surfs, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad)
/*
 * Compute the potentials due to a current dipole
 */
{
    MeshTriangle* tri;
    int nTriangles;
    int s, k, p, nSolutions, pp;
    float mult;
    Eigen::Vector3f ee;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;

    Eigen::Ref<Eigen::VectorXf>* grads[] = {&xgrad, &ygrad, &zgrad};

    if (v0.size() == 0)
        v0.resize(this->nsol);
    float* v0p = v0.data();

    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (pp = X; pp <= Z; pp++) {
        Eigen::Ref<Eigen::VectorXf>& grad = *grads[pp];

        ee = Eigen::Vector3f::Unit(pp);
        if (!head_mri_t.empty())
            mne::Transform::apply_trans(ee.data(), head_mri_t, FIFFV_NO_MOVE);

        for (s = 0, p = 0; s < nsurf; s++) {
            nTriangles = surfs[s]->ntri;
            tri = surfs[s]->tris.data();
            mult = source_mult[s];
            for (k = 0; k < nTriangles; k++, tri++)
                v0p[p++] = mult * fwd_bem_inf_pot_der(mri_rd, mri_Q, tri->cent, ee);
        }
        if (els) {
            BEMCoilSolution* sol = els->user_data.get();
            nSolutions = sol->ncoil;
            grad.head(nSolutions).noalias() = sol->solution.topRows(nSolutions) * v0;
        } else {
            nSolutions = all_surfs ? this->nsol : surfs[0]->ntri;
            grad.head(nSolutions).noalias() = solution.topRows(nSolutions) * v0;
        }
    }
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_lin_pot_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet* els, int all_surfs, Eigen::Ref<Eigen::VectorXf> pot)
/*
 * Compute the potentials due to a current dipole
 * using the linear potential approximation
 */
{
    int nPoints;
    int s, k, p, nSolutions;
    float mult;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;

    if (v0.size() == 0)
        v0.resize(this->nsol);
    float* v0p = v0.data();

    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (s = 0, p = 0; s < nsurf; s++) {
        nPoints = surfs[s]->np;
        mult = source_mult[s];
        for (k = 0; k < nPoints; k++)
            v0p[p++] = mult * fwd_bem_inf_pot(mri_rd, mri_Q, surfs[s]->point(k));
    }
    if (els) {
        BEMCoilSolution* sol = els->user_data.get();
        nSolutions = sol->ncoil;
        pot.head(nSolutions).noalias() = sol->solution.topRows(nSolutions) * v0;
    } else {
        nSolutions = all_surfs ? this->nsol : surfs[0]->np;
        pot.head(nSolutions).noalias() = solution.topRows(nSolutions) * v0;
    }
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_lin_pot_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet* els, int all_surfs, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad)
/*
 * Compute the derivaties of potentials due to a current dipole with respect to the dipole position
 * using the linear potential approximation
 */
{
    int nPoints;
    int s, k, p, nSolutions, pp;
    float mult;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;
    Eigen::Vector3f ee;

    Eigen::Ref<Eigen::VectorXf>* grads[] = {&xgrad, &ygrad, &zgrad};

    if (v0.size() == 0)
        v0.resize(this->nsol);
    float* v0p = v0.data();

    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (pp = X; pp <= Z; pp++) {
        Eigen::Ref<Eigen::VectorXf>& grad = *grads[pp];

        ee = Eigen::Vector3f::Unit(pp);
        if (!head_mri_t.empty())
            mne::Transform::apply_trans(ee.data(), head_mri_t, FIFFV_NO_MOVE);

        for (s = 0, p = 0; s < nsurf; s++) {
            nPoints = surfs[s]->np;
            mult = source_mult[s];
            for (k = 0; k < nPoints; k++)
                v0p[p++] = mult * fwd_bem_inf_pot_der(mri_rd, mri_Q, surfs[s]->point(k), ee);
        }
        if (els) {
            BEMCoilSolution* sol = els->user_data.get();
            nSolutions = sol->ncoil;
            grad.head(nSolutions).noalias() = sol->solution.topRows(nSolutions) * v0;
        } else {
            nSolutions = all_surfs ? this->nsol : surfs[0]->np;
            grad.head(nSolutions).noalias() = solution.topRows(nSolutions) * v0;
        }
    }
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_pot_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet* els, int all_surfs, Eigen::Ref<Eigen::VectorXf> pot)
/*
          * Compute the potentials due to a current dipole
          */
{
    MeshTriangle* tri;
    int nTriangles;
    int s, k, p, nSolutions;
    float mult;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;

    if (v0.size() == 0)
        v0.resize(this->nsol);
    float* v0p = v0.data();

    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (s = 0, p = 0; s < nsurf; s++) {
        nTriangles = surfs[s]->ntri;
        tri = surfs[s]->tris.data();
        mult = source_mult[s];
        for (k = 0; k < nTriangles; k++, tri++)
            v0p[p++] = mult * fwd_bem_inf_pot(mri_rd, mri_Q, tri->cent);
    }
    if (els) {
        BEMCoilSolution* sol = els->user_data.get();
        nSolutions = sol->ncoil;
        pot.head(nSolutions).noalias() = sol->solution.topRows(nSolutions) * v0;
    } else {
        nSolutions = all_surfs ? this->nsol : surfs[0]->ntri;
        pot.head(nSolutions).noalias() = solution.topRows(nSolutions) * v0;
    }
    return;
}

//=============================================================================================================

int ConductorModel::fwd_bem_pot_els(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& els, Eigen::Ref<Eigen::VectorXf> pot, void* client) /* The model */
/*
     * This version calculates the potential on all surfaces
     */
{
    auto* m = static_cast<ConductorModel*>(client);
    BEMCoilSolution* sol = els.user_data.get();

    if (!m) {
        mne::Log::warning("No BEM model specified to fwd_bem_pot_els");
        return FAIL;
    }
    if (m->solution.size() == 0) {
        mne::Log::warning("No solution available for fwd_bem_pot_els");
        return FAIL;
    }
    if (!sol || sol->ncoil != els.ncoil()) {
        mne::Log::warning("No appropriate electrode-specific data available in fwd_bem_pot_coils");
        return FAIL;
    }
    if (m->bem_method == FWD_BEM_CONSTANT_COLL) {
        m->fwd_bem_pot_calc(rd, Q, &els, false, pot);
    } else if (m->bem_method == FWD_BEM_LINEAR_COLL) {
        m->fwd_bem_lin_pot_calc(rd, Q, &els, false, pot);
    } else {
        mne::Log::warning("Unknown BEM method : {}", m->bem_method);
        return FAIL;
    }
    return OK;
}

//=============================================================================================================

int ConductorModel::fwd_bem_pot_grad_els(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& els, Eigen::Ref<Eigen::VectorXf> pot, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad, void* client) /* The model */
/*
     * This version calculates the potential on all surfaces
     */
{
    auto* m = static_cast<ConductorModel*>(client);
    BEMCoilSolution* sol = els.user_data.get();

    if (!m) {
        mne::Log::critical("No BEM model specified to fwd_bem_pot_els");
        return FAIL;
    }
    if (m->solution.size() == 0) {
        mne::Log::critical("No solution available for fwd_bem_pot_els");
        return FAIL;
    }
    if (!sol || sol->ncoil != els.ncoil()) {
        mne::Log::critical("No appropriate electrode-specific data available in fwd_bem_pot_coils");
        return FAIL;
    }
    if (m->bem_method == FWD_BEM_CONSTANT_COLL) {
        m->fwd_bem_pot_calc(rd, Q, &els, false, pot);
        m->fwd_bem_pot_grad_calc(rd, Q, &els, false, xgrad, ygrad, zgrad);
    } else if (m->bem_method == FWD_BEM_LINEAR_COLL) {
        m->fwd_bem_lin_pot_calc(rd, Q, &els, false, pot);
        m->fwd_bem_lin_pot_grad_calc(rd, Q, &els, false, xgrad, ygrad, zgrad);
    } else {
        mne::Log::critical("Unknown BEM method : {}", m->bem_method);
        return FAIL;
    }
    return OK;
}

//=============================================================================================================

inline double arsinh(double x)
{
    return std::asinh(x);
}

void ConductorModel::calc_f(const Eigen::Vector3d& xx, const Eigen::Vector3d& yy, Eigen::Vector3d& f0, Eigen::Vector3d& fx, Eigen::Vector3d& fy)
{
    double det = -xx[1] * yy[0] + xx[2] * yy[0] +
        xx[0] * yy[1] - xx[2] * yy[1] - xx[0] * yy[2] + xx[1] * yy[2];

    f0[0] = -xx[2] * yy[1] + xx[1] * yy[2];
    f0[1] = xx[2] * yy[0] - xx[0] * yy[2];
    f0[2] = -xx[1] * yy[0] + xx[0] * yy[1];

    fx[0] = yy[1] - yy[2];
    fx[1] = -yy[0] + yy[2];
    fx[2] = yy[0] - yy[1];

    fy[0] = -xx[1] + xx[2];
    fy[1] = xx[0] - xx[2];
    fy[2] = -xx[0] + xx[1];

    f0 /= det;
    fx /= det;
    fy /= det;
}

//=============================================================================================================

void ConductorModel::calc_magic(double u, double z, double A, double B, Eigen::Vector3d& beta, double& D)
{
    double B2 = 1.0 + B * B;
    double ABu = A + B * u;
    D = sqrt(u * u + z * z + ABu * ABu);
    beta[0] = ABu / sqrt(u * u + z * z);
    beta[1] = (A * B + B2 * u) / sqrt(A * A + B2 * z * z);
    beta[2] = (B * z * z - A * u) / (z * D);
}

//=============================================================================================================

void ConductorModel::field_integrals(const Eigen::Vector3f& from, MeshTriangle& to, double& I1p, Eigen::Vector2d& T, Eigen::Vector2d& S1, Eigen::Vector2d& S2, Eigen::Vector3d& f0, Eigen::Vector3d& fx, Eigen::Vector3d& fy)
{
    double xx[4], yy[4];
    double A, B, z, dx;
    Eigen::Vector3d beta;
    double I1, Tx, Ty, Txx, Tyy, Sxx, mult;
    double S1x, S1y, S2x;
    double D1, B2;
    int k;
    /*
       * Preliminaries...
       *
       * 1. Move origin to viewpoint...
       *
       */
    Eigen::Vector3d y1 = (to.r1 - from).cast<double>();
    Eigen::Vector3d y2 = (to.r2 - from).cast<double>();
    Eigen::Vector3d y3 = (to.r3 - from).cast<double>();
    /*
       * 2. Calculate local xy coordinates...
       */
    Eigen::Vector3d ex_d = to.ex.cast<double>();
    Eigen::Vector3d ey_d = to.ey.cast<double>();
    xx[0] = y1.dot(ex_d);
    xx[1] = y2.dot(ex_d);
    xx[2] = y3.dot(ex_d);
    xx[3] = xx[0];

    yy[0] = y1.dot(ey_d);
    yy[1] = y2.dot(ey_d);
    yy[2] = y3.dot(ey_d);
    yy[3] = yy[0];

    calc_f(Eigen::Map<const Eigen::Vector3d>(xx), Eigen::Map<const Eigen::Vector3d>(yy), f0, fx, fy);
    /*
       * 3. Distance of the plane from origin...
       */
    z = y1.dot(to.nn.cast<double>());
    /*
       * Put together the line integral...
       * We use the convention where the local y-axis
       * is parallel to the last side and, therefore, dx = 0
       * on that side. We can thus omit the last side from this
       * computation in some cases.
       */
    I1 = 0.0;
    Tx = 0.0;
    Ty = 0.0;
    S1x = 0.0;
    S1y = 0.0;
    S2x = 0.0;
    for (k = 0; k < 2; k++) {
        dx = xx[k + 1] - xx[k];
        A = (yy[k] * xx[k + 1] - yy[k + 1] * xx[k]) / dx;
        B = (yy[k + 1] - yy[k]) / dx;
        B2 = (1.0 + B * B);
        /*
         * Upper limit
         */
        calc_magic(xx[k + 1], z, A, B, beta, D1);
        I1 = I1 - xx[k + 1] * arsinh(beta[0]) - (A / sqrt(1.0 + B * B)) * arsinh(beta[1]) - z * atan(beta[2]);
        Txx = arsinh(beta[1]) / sqrt(B2);
        Tx = Tx + Txx;
        Ty = Ty + B * Txx;
        Sxx = (D1 - A * B * Txx) / B2;
        S1x = S1x + Sxx;
        S1y = S1y + B * Sxx;
        Sxx = (B * D1 + A * Txx) / B2;
        S2x = S2x + Sxx;
        /*
         * Lower limit
         */
        calc_magic(xx[k], z, A, B, beta, D1);
        I1 = I1 + xx[k] * arsinh(beta[0]) + (A / sqrt(1.0 + B * B)) * arsinh(beta[1]) + z * atan(beta[2]);
        Txx = arsinh(beta[1]) / sqrt(B2);
        Tx = Tx - Txx;
        Ty = Ty - B * Txx;
        Sxx = (D1 - A * B * Txx) / B2;
        S1x = S1x - Sxx;
        S1y = S1y - B * Sxx;
        Sxx = (B * D1 + A * Txx) / B2;
        S2x = S2x - Sxx;
    }
    /*
       * Handle last side (dx = 0) in a special way;
       */
    mult = 1.0 / sqrt(xx[k] * xx[k] + z * z);
    /*
       * Upper...
       */
    Tyy = arsinh(mult * yy[k + 1]);
    Ty = Ty + Tyy;
    S1y = S1y + xx[k] * Tyy;
    /*
       * Lower...
       */
    Tyy = arsinh(mult * yy[k]);
    Ty = Ty - Tyy;
    S1y = S1y - xx[k] * Tyy;
    /*
       * Set return values
       */
    I1p = I1;
    T[0] = Tx;
    T[1] = Ty;
    S1[0] = S1x;
    S1[1] = S1y;
    S2[0] = S2x;
    S2[1] = -S1x;
}

//=============================================================================================================

double ConductorModel::one_field_coeff(const Eigen::Vector3f& dest, const Eigen::Vector3f& normal, MeshTriangle& tri)
{
    double beta[3];
    double bbeta[3];
    int j;

    Eigen::Vector3d y1 = (tri.r1 - dest).cast<double>();
    Eigen::Vector3d y2 = (tri.r2 - dest).cast<double>();
    Eigen::Vector3d y3 = (tri.r3 - dest).cast<double>();

    const Eigen::Vector3d* yy[4] = {&y1, &y2, &y3, &y1};
    for (j = 0; j < 3; j++)
        beta[j] = calc_beta(*yy[j], *yy[j + 1]);
    bbeta[0] = beta[2] - beta[0];
    bbeta[1] = beta[0] - beta[1];
    bbeta[2] = beta[1] - beta[2];

    Eigen::Vector3d coeff = Eigen::Vector3d::Zero();
    for (j = 0; j < 3; j++)
        coeff += bbeta[j] * (*yy[j]);
    return coeff.dot(normal.cast<double>());
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_field_coeff(SensorCoilSet* coils) /* Gradiometer coil positions */
/*
     * Compute the weighting factors to obtain the magnetic field
     */
{
    MeshSurface* surf;
    MeshTriangle* tri;
    SensorCoil* coil;
    std::unique_ptr<SensorCoilSet> tcoils;
    int nTriangles;
    int j, k, p, s, off;
    double res;
    double mult;

    if (solution.size() == 0) {
        mne::Log::warning("Solution matrix missing in fwd_bem_field_coeff");
        return Eigen::MatrixXf();
    }
    if (bem_method != FWD_BEM_CONSTANT_COLL) {
        mne::Log::warning("BEM method should be constant collocation for fwd_bem_field_coeff");
        return Eigen::MatrixXf();
    }
    if (coils->coord_frame != FIFFV_COORD_MRI) {
        if (coils->coord_frame == FIFFV_COORD_HEAD) {
            if (head_mri_t.empty()) {
                mne::Log::warning("{} head -> mri coordinate transform missing in fwd_bem_field_coeff", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
                return Eigen::MatrixXf();
            } else {
                /*
                    * Make a transformed duplicate
                    */
                if ((tcoils = coils->dup_coil_set(head_mri_t)) == nullptr)
                    return Eigen::MatrixXf();
                coils = tcoils.get();
            }
        } else {
            mne::Log::warning("{} Incompatible coil coordinate frame {} for fwd_bem_field_coeff", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), coils->coord_frame);
            return Eigen::MatrixXf();
        }
    }
    nTriangles = nsol;
    Eigen::MatrixXf coeff = Eigen::MatrixXf::Zero(coils->ncoil(), nTriangles);

    for (s = 0, off = 0; s < nsurf; s++) {
        surf = surfs[s].get();
        nTriangles = surf->ntri;
        tri = surf->tris.data();
        mult = field_mult[s];

        for (k = 0; k < nTriangles; k++, tri++) {
            for (j = 0; j < coils->ncoil(); j++) {
                coil = coils->coils[j].get();
                res = 0.0;
                for (p = 0; p < coil->np; p++)
                    res = res + coil->w[p] * one_field_coeff(coil->pos(p), coil->dir(p), *tri);
                coeff(j, k + off) = mult * res;
            }
        }
        off = off + nTriangles;
    }
    return coeff;
}

//=============================================================================================================

double ConductorModel::calc_gamma(const Eigen::Vector3d& rk, const Eigen::Vector3d& rk1)
{
    Eigen::Vector3d rkk1 = rk1 - rk;
    double size = rkk1.norm();

    return log((rk1.norm() * size + rk1.dot(rkk1)) /
               (rk.norm() * size + rk.dot(rkk1))) /
        size;
}

//=============================================================================================================

void ConductorModel::fwd_bem_one_lin_field_coeff_ferg(const Eigen::Vector3f& dest, const Eigen::Vector3f& dir, MeshTriangle& tri, Eigen::Vector3d& res)
{
    double triple, l1, l2, l3, solid, clen;
    double common, sum, beta, gamma;
    int k;

    Eigen::Vector3d rjk[3];
    rjk[0] = (tri.r3 - tri.r2).cast<double>();
    rjk[1] = (tri.r1 - tri.r3).cast<double>();
    rjk[2] = (tri.r2 - tri.r1).cast<double>();

    Eigen::Vector3d y1 = (tri.r1 - dest).cast<double>();
    Eigen::Vector3d y2 = (tri.r2 - dest).cast<double>();
    Eigen::Vector3d y3 = (tri.r3 - dest).cast<double>();

    const Eigen::Vector3d* yy[4] = {&y1, &y2, &y3, &y1};

    Eigen::Vector3d nn_d = tri.nn.cast<double>();
    clen = y1.dot(nn_d);
    Eigen::Vector3d c_vec = clen * nn_d;
    Eigen::Vector3d A_vec = dest.cast<double>() + c_vec;

    Eigen::Vector3d c1 = tri.r1.cast<double>() - A_vec;
    Eigen::Vector3d c2 = tri.r2.cast<double>() - A_vec;
    Eigen::Vector3d c3 = tri.r3.cast<double>() - A_vec;

    const Eigen::Vector3d* cc[4] = {&c1, &c2, &c3, &c1};
    /*
       * beta and gamma...
       */
    for (sum = 0.0, k = 0; k < 3; k++) {
        Eigen::Vector3d cross = cc[k]->cross(*cc[k + 1]);
        beta = cross.dot(nn_d);
        gamma = calc_gamma(*yy[k], *yy[k + 1]);
        sum = sum + beta * gamma;
    }
    /*
       * Solid angle...
       */
    Eigen::Vector3d cross = y1.cross(y2);
    triple = cross.dot(y3);

    l1 = y1.norm();
    l2 = y2.norm();
    l3 = y3.norm();
    solid = 2.0 * atan2(triple, (l1 * l2 * l3 + y1.dot(y2) * l3 + y1.dot(y3) * l2 + y2.dot(y3) * l1));
    /*
       * Now we are ready to assemble it all together
       */
    Eigen::Vector3d dir_d = dir.cast<double>();
    common = (sum - clen * solid) / (2.0 * tri.area);
    for (k = 0; k < 3; k++)
        res[k] = -rjk[k].dot(dir_d) * common;
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_one_lin_field_coeff_uran(const Eigen::Vector3f& dest, const Eigen::Vector3f& dir_in, MeshTriangle& tri, Eigen::Vector3d& res)
{
    double I1;
    Eigen::Vector2d T, S1, S2;
    Eigen::Vector3d f0, fx, fy;
    double res_x, res_y;
    double x_fac, y_fac;
    int k;
    /*
       * Compute the component integrals
       */
    field_integrals(dest, tri, I1, T, S1, S2, f0, fx, fy);
    /*
       * Compute the coefficient for each node...
       */
    Eigen::Vector3f dir = dir_in.normalized();

    x_fac = -dir.dot(tri.ex);
    y_fac = -dir.dot(tri.ey);
    for (k = 0; k < 3; k++) {
        res_x = f0[k] * T[0] + fx[k] * S1[0] + fy[k] * S2[0] + fy[k] * I1;
        res_y = f0[k] * T[1] + fx[k] * S1[1] + fy[k] * S2[1] - fx[k] * I1;
        res[k] = x_fac * res_x + y_fac * res_y;
    }
}

//=============================================================================================================

void ConductorModel::fwd_bem_one_lin_field_coeff_simple(const Eigen::Vector3f& dest, const Eigen::Vector3f& normal, MeshTriangle& source, Eigen::Vector3d& res)
{
    int k;
    const Eigen::Vector3f* rr[3] = {&source.r1, &source.r2, &source.r3};

    for (k = 0; k < 3; k++) {
        Eigen::Vector3f diff = dest - *rr[k];
        float dl = diff.squaredNorm();
        Eigen::Vector3f vec_result = diff.cross(source.nn);
        res[k] = source.area * vec_result.dot(normal) / (3.0 * dl * sqrt(dl));
    }
    return;
}

//=============================================================================================================

Eigen::MatrixXf ConductorModel::fwd_bem_lin_field_coeff(SensorCoilSet* coils, int method) /* Which integration formula to use */
/*
          * Compute the weighting factors to obtain the magnetic field
          * in the linear potential approximation
          */
{
    MeshSurface* surf;
    MeshTriangle* tri;
    SensorCoil* coil;
    std::unique_ptr<SensorCoilSet> tcoils;
    int nTriangles;
    int j, k, p, pp, off, s;
    Eigen::Vector3d res, one;
    float mult;
    linFieldIntFunc func;

    if (solution.size() == 0) {
        mne::Log::warning("Solution matrix missing in fwd_bem_lin_field_coeff");
        return Eigen::MatrixXf();
    }
    if (bem_method != FWD_BEM_LINEAR_COLL) {
        mne::Log::warning("BEM method should be linear collocation for fwd_bem_lin_field_coeff");
        return Eigen::MatrixXf();
    }
    if (coils->coord_frame != FIFFV_COORD_MRI) {
        if (coils->coord_frame == FIFFV_COORD_HEAD) {
            if (head_mri_t.empty()) {
                mne::Log::warning("{} head -> mri coordinate transform missing in fwd_bem_lin_field_coeff", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
                return Eigen::MatrixXf();
            } else {
                /*
                    * Make a transformed duplicate
                    */
                if ((tcoils = coils->dup_coil_set(head_mri_t)) == nullptr)
                    return Eigen::MatrixXf();
                coils = tcoils.get();
            }
        } else {
            mne::Log::warning("{} Incompatible coil coordinate frame {} for fwd_bem_lin_field_coeff", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), coils->coord_frame);
            return Eigen::MatrixXf();
        }
    }
    if (method == FWD_BEM_LIN_FIELD_FERGUSON)
        func = fwd_bem_one_lin_field_coeff_ferg;
    else if (method == FWD_BEM_LIN_FIELD_URANKAR)
        func = fwd_bem_one_lin_field_coeff_uran;
    else
        func = fwd_bem_one_lin_field_coeff_simple;

    Eigen::MatrixXf coeff = Eigen::MatrixXf::Zero(coils->ncoil(), nsol);
    /*
       * Process each of the surfaces
       */
    for (s = 0, off = 0; s < nsurf; s++) {
        surf = surfs[s].get();
        nTriangles = surf->ntri;
        tri = surf->tris.data();
        mult = field_mult[s];

        for (k = 0; k < nTriangles; k++, tri++) {
            for (j = 0; j < coils->ncoil(); j++) {
                coil = coils->coils[j].get();
                res.setZero();
                /*
             * Accumulate the coefficients for each triangle node...
             */
                for (p = 0; p < coil->np; p++) {
                    func(coil->pos(p), coil->dir(p), *tri, one);
                    res += coil->w[p] * one;
                }
                /*
             * Add these to the corresponding coefficient matrix
             * elements...
             */
                for (pp = 0; pp < 3; pp++)
                    coeff(j, tri->vert[pp] + off) = coeff(j, tri->vert[pp] + off) + mult * res[pp];
            }
        }
        off = off + surf->np;
    }
    /*
       * Discard the duplicate
       */
    return coeff;
}

//=============================================================================================================

int ConductorModel::fwd_bem_specify_coils(SensorCoilSet* coils)
/*
     * Set up for computing the solution at a set of coils
      */
{
    Eigen::MatrixXf sol;
    BEMCoilSolution* csol = nullptr;

    if (solution.size() == 0) {
        mne::Log::warning("Solution not computed in fwd_bem_specify_coils");
        return FAIL;
    }
    if (coils)
        coils->user_data.reset();
    if (!coils || coils->ncoil() == 0)
        return OK;
    if (bem_method == FWD_BEM_CONSTANT_COLL)
        sol = fwd_bem_field_coeff(coils);
    else if (bem_method == FWD_BEM_LINEAR_COLL)
        sol = fwd_bem_lin_field_coeff(coils, FWD_BEM_LIN_FIELD_SIMPLE);
    else {
        mne::Log::warning("Unknown BEM method in fwd_bem_specify_coils : {}", bem_method);
        return FAIL;
    }
    if (sol.size() == 0)
        return FAIL;
    coils->user_data = std::make_unique<BEMCoilSolution>();
    csol = coils->user_data.get();

    csol->ncoil = coils->ncoil();
    csol->np = nsol;
    csol->solution = sol * solution;

    return OK;
}

//=============================================================================================================

void ConductorModel::fwd_bem_lin_field_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B)
/*
     * Calculate the magnetic field in a set of coils
     */
{
    int s, k, p, nPoints;
    SensorCoil* coil;
    float mult;
    Eigen::Vector3f my_rd = rd;
    Eigen::Vector3f my_Q = Q;
    BEMCoilSolution* sol = coils.user_data.get();
    /*
       * Infinite-medium potentials
       */
    if (v0.size() == 0)
        v0.resize(nsol);
    float* v0p = v0.data();
    /*
       * The dipole location and orientation must be transformed
       */
    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(my_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(my_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    /*
       * Compute the inifinite-medium potentials at the vertices
       */
    for (s = 0, p = 0; s < nsurf; s++) {
        nPoints = surfs[s]->np;
        mult = source_mult[s];
        for (k = 0; k < nPoints; k++)
            v0p[p++] = mult * fwd_bem_inf_pot(my_rd, my_Q, surfs[s]->point(k));
    }
    // The primary field uses the original coil positions, not the MRI copy used for the volume currents.
    const bool mriCoils = coils.coord_frame == FIFFV_COORD_MRI;
    const auto& coilRd = mriCoils ? my_rd : rd;
    const auto& coilQ = mriCoils ? my_Q : Q;
    for (k = 0; k < coils.ncoil(); k++) {
        coil = coils.coils[k].get();
        B[k] = 0.0;
        for (p = 0; p < coil->np; p++)
            B[k] = B[k] + coil->w[p] * fwd_bem_inf_field(coilRd, coilQ, coil->pos(p), coil->dir(p));
    }
    /*
       * Volume current contribution
       */
    B.head(coils.ncoil()).noalias() += sol->solution * v0;
    /*
       * Scale correctly
       */
    for (k = 0; k < coils.ncoil(); k++)
        B[k] = MAG_FACTOR * B[k];
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_field_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B)
/*
     * Calculate the magnetic field in a set of coils
     */
{
    int s, k, p, nTriangles;
    SensorCoil* coil;
    MeshTriangle* tri;
    float mult;
    Eigen::Vector3f my_rd = rd;
    Eigen::Vector3f my_Q = Q;
    BEMCoilSolution* sol = coils.user_data.get();
    /*
       * Infinite-medium potentials
       */
    if (v0.size() == 0)
        v0.resize(nsol);
    float* v0p = v0.data();
    /*
       * The dipole location and orientation must be transformed
       */
    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(my_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(my_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    /*
       * Compute the inifinite-medium potentials at the centers of the triangles
       */
    for (s = 0, p = 0; s < nsurf; s++) {
        nTriangles = surfs[s]->ntri;
        tri = surfs[s]->tris.data();
        mult = source_mult[s];
        for (k = 0; k < nTriangles; k++, tri++)
            v0p[p++] = mult * fwd_bem_inf_pot(my_rd, my_Q, tri->cent);
    }
    // The primary field uses the original coil positions, not the MRI copy used for the volume currents.
    const bool mriCoils = coils.coord_frame == FIFFV_COORD_MRI;
    const auto& coilRd = mriCoils ? my_rd : rd;
    const auto& coilQ = mriCoils ? my_Q : Q;
    for (k = 0; k < coils.ncoil(); k++) {
        coil = coils.coils[k].get();
        B[k] = 0.0;
        for (p = 0; p < coil->np; p++)
            B[k] = B[k] + coil->w[p] * fwd_bem_inf_field(coilRd, coilQ, coil->pos(p), coil->dir(p));
    }
    /*
       * Volume current contribution
       */
    B.head(coils.ncoil()).noalias() += sol->solution * v0;
    /*
       * Scale correctly
       */
    for (k = 0; k < coils.ncoil(); k++)
        B[k] = MAG_FACTOR * B[k];
    return;
}

//=============================================================================================================

void ConductorModel::fwd_bem_field_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad)
/*
 * Calculate the magnetic field in a set of coils
 */
{
    BEMCoilSolution* sol = coils.user_data.get();
    int s, k, p, nTriangles, pp;
    SensorCoil* coil;
    MeshTriangle* tri;
    float mult;
    Eigen::Ref<Eigen::VectorXf>* grads[] = {&xgrad, &ygrad, &zgrad};
    Eigen::Vector3f ee, mri_ee;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;
    /*
       * Infinite-medium potentials
       */
    if (v0.size() == 0)
        v0.resize(nsol);
    float* v0p = v0.data();
    /*
       * The dipole location and orientation must be transformed
       */
    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (pp = X; pp <= Z; pp++) {
        Eigen::Ref<Eigen::VectorXf>& grad = *grads[pp];
        /*
         * Select the correct gradient component
         */
        ee = Eigen::Vector3f::Unit(pp);
        mri_ee = ee;
        if (!head_mri_t.empty())
            mne::Transform::apply_trans(mri_ee.data(), head_mri_t, FIFFV_NO_MOVE);
        /*
         * Compute the inifinite-medium potential derivatives at the centers of the triangles
         */
        for (s = 0, p = 0; s < nsurf; s++) {
            nTriangles = surfs[s]->ntri;
            tri = surfs[s]->tris.data();
            mult = source_mult[s];
            for (k = 0; k < nTriangles; k++, tri++) {
                v0p[p++] = mult * fwd_bem_inf_pot_der(mri_rd, mri_Q, tri->cent, mri_ee);
            }
        }
        // Express the source derivative axis in the same frame as the coil and dipole.
        const bool mriCoils = coils.coord_frame == FIFFV_COORD_MRI;
        const auto& coilRd = mriCoils ? mri_rd : rd;
        const auto& coilQ = mriCoils ? mri_Q : Q;
        const auto& coilAxis = mriCoils ? mri_ee : ee;
        for (k = 0; k < coils.ncoil(); k++) {
            coil = coils.coils[k].get();
            grad[k] = 0.0;
            for (p = 0; p < coil->np; p++)
                grad[k] = grad[k] + coil->w[p] * fwd_bem_inf_field_der(coilRd, coilQ, coil->pos(p), coil->dir(p), coilAxis);
        }
        /*
         * Volume current contribution
         */
        grad.head(coils.ncoil()).noalias() += sol->solution * v0;
        /*
         * Scale correctly
         */
        for (k = 0; k < coils.ncoil(); k++)
            grad[k] = MAG_FACTOR * grad[k];
    }
    return;
}

//=============================================================================================================

float ConductorModel::fwd_bem_inf_field_der(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp, const Eigen::Vector3f& dir, const Eigen::Vector3f& comp)
/*
 * Derivative of the infinite-medium magnetic field with respect to
 * one of the dipole position coordinates (without \mu_0/4\pi)
 */
{
    Eigen::Vector3f diff = rp - rd;
    float diff2 = diff.squaredNorm();
    float diff3 = std::sqrt(diff2) * diff2;
    float diff5 = diff3 * diff2;
    Eigen::Vector3f cr = Q.cross(diff);
    Eigen::Vector3f crn = dir.cross(Q);

    return 3 * cr.dot(dir) * comp.dot(diff) / diff5 - comp.dot(crn) / diff3;
}

//=============================================================================================================

float ConductorModel::fwd_bem_inf_pot_der(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp, const Eigen::Vector3f& comp)
/*
 * Derivative of the infinite-medium potential with respect to one of
 * the dipole position coordinates
 */
{
    Eigen::Vector3f diff = rp - rd;
    float diff2 = diff.squaredNorm();
    float diff3 = std::sqrt(diff2) * diff2;
    float diff5 = diff3 * diff2;

    float res = 3 * Q.dot(diff) * comp.dot(diff) / diff5 - comp.dot(Q) / diff3;
    return res / (4.0 * std::numbers::pi);
}

//=============================================================================================================

void ConductorModel::fwd_bem_lin_field_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad)
/*
     * Calculate the gradient with respect to dipole position coordinates in a set of coils
     */
{
    BEMCoilSolution* sol = coils.user_data.get();

    int s, k, p, nPoints, pp;
    SensorCoil* coil;
    float mult;
    Eigen::Vector3f ee, mri_ee;
    Eigen::Vector3f mri_rd = rd;
    Eigen::Vector3f mri_Q = Q;
    Eigen::Ref<Eigen::VectorXf>* grads[] = {&xgrad, &ygrad, &zgrad};
    /*
       * Space for infinite-medium potentials
       */
    if (v0.size() == 0)
        v0.resize(nsol);
    float* v0p = v0.data();
    /*
       * The dipole location and orientation must be transformed
       */
    if (!head_mri_t.empty()) {
        mne::Transform::apply_trans(mri_rd.data(), head_mri_t, FIFFV_MOVE);
        mne::Transform::apply_trans(mri_Q.data(), head_mri_t, FIFFV_NO_MOVE);
    }
    for (pp = X; pp <= Z; pp++) {
        Eigen::Ref<Eigen::VectorXf>& grad = *grads[pp];
        /*
         * Select the correct gradient component
         */
        ee = Eigen::Vector3f::Unit(pp);
        mri_ee = ee;
        if (!head_mri_t.empty())
            mne::Transform::apply_trans(mri_ee.data(), head_mri_t, FIFFV_NO_MOVE);
        /*
         * Compute the inifinite-medium potentials at the vertices
         */
        for (s = 0, p = 0; s < nsurf; s++) {
            nPoints = surfs[s]->np;
            mult = source_mult[s];

            for (k = 0; k < nPoints; k++)
                v0p[p++] = mult * fwd_bem_inf_pot_der(mri_rd, mri_Q, surfs[s]->point(k), mri_ee);
        }
        // Express the source derivative axis in the same frame as the coil and dipole.
        const bool mriCoils = coils.coord_frame == FIFFV_COORD_MRI;
        const auto& coilRd = mriCoils ? mri_rd : rd;
        const auto& coilQ = mriCoils ? mri_Q : Q;
        const auto& coilAxis = mriCoils ? mri_ee : ee;
        for (k = 0; k < coils.ncoil(); k++) {
            coil = coils.coils[k].get();
            grad[k] = 0.0;
            for (p = 0; p < coil->np; p++)
                grad[k] = grad[k] + coil->w[p] * fwd_bem_inf_field_der(coilRd, coilQ, coil->pos(p), coil->dir(p), coilAxis);
        }
        /*
         * Volume current contribution
         */
        grad.head(coils.ncoil()).noalias() += sol->solution * v0;
        /*
         * Scale correctly
         */
        for (k = 0; k < coils.ncoil(); k++)
            grad[k] = MAG_FACTOR * grad[k];
    }
    return;
}

//=============================================================================================================

int ConductorModel::fwd_bem_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B, void* client) /* The model */
/*
     * This version calculates the magnetic field in a set of coils
     * Call fwd_bem_specify_coils first to establish the coil-specific
     * solution matrix
     */
{
    auto* m = static_cast<ConductorModel*>(client);
    BEMCoilSolution* sol = coils.user_data.get();

    if (!m) {
        mne::Log::warning("No BEM model specified to fwd_bem_field");
        return FAIL;
    }
    if (!sol || sol->solution.size() == 0 || sol->ncoil != coils.ncoil()) {
        mne::Log::warning("No appropriate coil-specific data available in fwd_bem_field");
        return FAIL;
    }
    if (m->bem_method == FWD_BEM_CONSTANT_COLL) {
        m->fwd_bem_field_calc(rd, Q, coils, B);
    } else if (m->bem_method == FWD_BEM_LINEAR_COLL) {
        m->fwd_bem_lin_field_calc(rd, Q, coils, B);
    } else {
        mne::Log::warning("Unknown BEM method : {}", m->bem_method);
        return FAIL;
    }
    return OK;
}

//=============================================================================================================

int ConductorModel::fwd_bem_field_grad(const Eigen::Vector3f& rd,
                                       const Eigen::Vector3f& Q,
                                       SensorCoilSet& coils,
                                       Eigen::Ref<Eigen::VectorXf> Bval,
                                       Eigen::Ref<Eigen::VectorXf> xgrad,
                                       Eigen::Ref<Eigen::VectorXf> ygrad,
                                       Eigen::Ref<Eigen::VectorXf> zgrad,
                                       void* client) /* Client data to be passed to some foward modelling routines */
{
    auto* m = static_cast<ConductorModel*>(client);
    BEMCoilSolution* sol = coils.user_data.get();

    if (!m) {
        mne::Log::critical("No BEM model specified to fwd_bem_field");
        return FAIL;
    }

    if (!sol || sol->solution.size() == 0 || sol->ncoil != coils.ncoil()) {
        mne::Log::critical("No appropriate coil-specific data available in fwd_bem_field");
        return FAIL;
    }

    if (m->bem_method == FWD_BEM_CONSTANT_COLL) {
        m->fwd_bem_field_calc(rd, Q, coils, Bval);

        m->fwd_bem_field_grad_calc(rd, Q, coils, xgrad, ygrad, zgrad);
    } else if (m->bem_method == FWD_BEM_LINEAR_COLL) {
        m->fwd_bem_lin_field_calc(rd, Q, coils, Bval);

        m->fwd_bem_lin_field_grad_calc(rd, Q, coils, xgrad, ygrad, zgrad);
    } else {
        mne::Log::critical("Unknown BEM method : {}", m->bem_method);
        return FAIL;
    }

    return OK;
}


//=============================================================================================================

int ConductorModel::compute_forward_meg(std::vector<std::unique_ptr<SourceSpace>>& spaces,
                                        SensorCoilSet* coils,
                                        SensorCoilSet* comp_coils,
                                        const std::vector<Compensation>& comps,
                                        bool fixed_ori,
                                        const Vector3f& r0,
                                        bool use_threads,
                                        NamedMatrix& resp,
                                        NamedMatrix& resp_grad,
                                        bool bDoGrad)
/*
 * Compute the MEG forward solution
 * Use either the sphere model or BEM in the calculations
 */
{
    // A model without surfaces stands for the sphere model (MNE-C passed a null bem_model).
    const bool sphere = nsurf == 0;
    Eigen::Vector3f sphere_r0 = r0;

    Eigen::MatrixXf res_mat;      /* The forward solution matrix (ncoil x nsources) */
    Eigen::MatrixXf res_grad_mat; /* The gradient (ncoil x 3*nsources) */
    MatrixXd matRes;
    MatrixXd matResGrad;
    int nrow = 0;
    std::unique_ptr<ForwardCompensator> comp;
    fwdFieldFunc field;          /* Computes the field for one dipole orientation */
    fwdVecFieldFunc vec_field;   /* Computes the field for all dipole orientations */
    fwdFieldGradFunc field_grad; /* Computes the field and gradient with respect to dipole position
                                             * for one dipole orientation */
    int nmeg = coils->ncoil();   /* Number of channels */
    int nsource;                 /* Total number of sources */
    int nspace = static_cast<int>(spaces.size());
    int k, p, off;
    StringList names; /* Channel names */
    void* client;
    std::unique_ptr<ForwardThreadArg> one_arg;
    const int nproc = static_cast<int>(std::thread::hardware_concurrency());
    StringList emptyList;

    auto cleanup_fail = [&]() {
        one_arg.reset();
        comp.reset();
        return FAIL;
    };

    /*
     * Use the new compensated field computation
     * It works the same way independent of whether or not the compensation is in effect
     */
    if (sphere) {
        comp = ForwardCompensator::fwd_make_comp_data(comps,
                                                      coils,
                                                      comp_coils,
                                                      ConductorModel::fwd_sphere_field,
                                                      ConductorModel::fwd_sphere_field_vec,
                                                      ConductorModel::fwd_sphere_field_grad,
                                                      sphere_r0.data());
        if (!comp)
            return cleanup_fail();
        vec_field = ForwardCompensator::fwd_comp_field_vec;
    } else {
#ifdef TEST
        mne::Log::info("Using differences.");
        comp = ForwardCompensator::fwd_make_comp_data(comps,
                                                      coils, comp_coils,
                                                      ConductorModel::fwd_bem_field,
                                                      nullptr,
                                                      my_bem_field_grad,
                                                      this);
#else
        comp = ForwardCompensator::fwd_make_comp_data(comps,
                                                      coils,
                                                      comp_coils,
                                                      ConductorModel::fwd_bem_field,
                                                      nullptr,
                                                      ConductorModel::fwd_bem_field_grad,
                                                      this);
#endif
        if (!comp)
            return cleanup_fail();
        /*
        * Field computation matrices...
        */
        mne::Log::info("Composing the field computation matrix...");
        if (fwd_bem_specify_coils(coils) == FAIL)
            return cleanup_fail();
        mne::Log::info("[done]");

        if (comp->is_compensated()) { /* Test just to specify confusing output */
            mne::Log::info("Composing the field computation matrix (compensation coils)...");
            if (fwd_bem_specify_coils(comp->comp_coils.get()) == FAIL)
                return cleanup_fail();
            mne::Log::info("[done]");
        }
        vec_field = nullptr;
    }
    field = ForwardCompensator::fwd_comp_field;
    field_grad = ForwardCompensator::fwd_comp_field_grad;
    client = comp.get();
    /*
       * Count the sources
       */
    for (k = 0, nsource = 0; k < nspace; k++)
        nsource += spaces[k]->nuse;
    /*
       * Allocate space for the solution
       */
    {
        int ncols = fixed_ori ? nsource : 3 * nsource;
        res_mat = Eigen::MatrixXf::Zero(nmeg, ncols);
    }
    if (bDoGrad) {
        int ncols = fixed_ori ? 3 * nsource : 3 * 3 * nsource;
        res_grad_mat = Eigen::MatrixXf::Zero(nmeg, ncols);
    }
    /*
     * Set up the argument for the field computation
     */
    one_arg = std::make_unique<ForwardThreadArg>();
    one_arg->res = &res_mat;
    one_arg->res_grad = bDoGrad ? &res_grad_mat : nullptr;
    one_arg->off = 0;
    one_arg->coils_els = coils;
    one_arg->client = client;
    one_arg->s = nullptr;
    one_arg->fixed_ori = fixed_ori;
    one_arg->field_pot = field;
    one_arg->vec_field_pot = vec_field;
    one_arg->field_pot_grad = field_grad;

    if (nproc < 2)
        use_threads = false;

    if (use_threads) {
        int nthread = (fixed_ori || vec_field) ? nspace : 3 * nspace;
        std::vector<std::unique_ptr<ForwardThreadArg>> args;
        int stat;
        /*
        * We need copies to allocate separate workspace for each thread
        */
        if (fixed_ori || vec_field) {
            for (k = 0, off = 0; k < nthread; k++) {
                auto t_arg = ForwardThreadArg::create_meg_multi_thread_duplicate(*one_arg, !sphere);
                t_arg->s = spaces[k].get();
                t_arg->off = off;
                off = fixed_ori ? off + spaces[k]->nuse : off + 3 * spaces[k]->nuse;
                args.push_back(std::move(t_arg));
            }
            mne::Log::info("{} processors. I will use one thread for each of the {} source spaces.", nproc, nspace);
        } else {
            for (k = 0, off = 0; k < nspace; k++) {
                for (p = 0; p < 3; p++) {
                    auto t_arg = ForwardThreadArg::create_meg_multi_thread_duplicate(*one_arg, !sphere);
                    t_arg->s = spaces[k].get();
                    t_arg->off = off;
                    t_arg->comp = p;
                    args.push_back(std::move(t_arg));
                }
                off = fixed_ori ? off + spaces[k]->nuse : off + 3 * spaces[k]->nuse;
            }
            mne::Log::info("{} processors. I will use {} threads : {} source spaces x 3 source components.", nproc, nthread, nspace);
        }
        mne::Log::info("Computing MEG at {} source locations ({} orientations)...", nsource, fixed_ori ? "fixed" : "free");
        /*
        * Ready to start the threads & Wait for them to complete
        */
        ThreadPool::global().parallel_for(0, args.size(), [&args](std::size_t i) {
            meg_eeg_fwd_one_source_space(args[i].get());
        });
        /*
        * Check the results
        */
        for (k = 0, stat = OK; k < nthread; k++)
            if (args[k]->stat != OK) {
                stat = FAIL;
                break;
            }
        if (stat != OK)
            return cleanup_fail();
    } else {
        mne::Log::info("Computing MEG at {} source locations ({} orientations, no threads)...", nsource, fixed_ori ? "fixed" : "free");
        for (k = 0, off = 0; k < nspace; k++) {
            one_arg->s = spaces[k].get();
            one_arg->off = off;
            meg_eeg_fwd_one_source_space(one_arg.get());
            if (one_arg->stat != OK)
                return cleanup_fail();
            off = fixed_ori ? off + one_arg->s->nuse : off + 3 * one_arg->s->nuse;
        }
    }
    mne::Log::info("done.");
    {
        StringList orig_names;
        for (k = 0; k < nmeg; k++)
            orig_names.push_back(coils->coils[k]->chname);
        names = orig_names;
    }
    one_arg.reset();
    comp.reset();

    // Store solution: res_mat is (nmeg x nsources), transpose to (nsources x nmeg)
    nrow = fixed_ori ? nsource : 3 * nsource;
    resp.nrow = nrow;
    resp.ncol = nmeg;
    resp.row_names = emptyList;
    resp.col_names = names;
    resp.data = res_mat.transpose().cast<double>();
    resp.transpose_named_matrix();

    if (bDoGrad && res_grad_mat.size() > 0) {
        nrow = fixed_ori ? 3 * nsource : 3 * 3 * nsource;
        resp_grad.nrow = nrow;
        resp_grad.ncol = nmeg;
        resp_grad.row_names = emptyList;
        resp_grad.col_names = names;
        resp_grad.data = res_grad_mat.transpose().cast<double>();
        resp_grad.transpose_named_matrix();
    }
    return OK;
}

//=============================================================================================================

int ConductorModel::compute_forward_eeg(std::vector<std::unique_ptr<SourceSpace>>& spaces,
                                        SensorCoilSet* els,
                                        bool fixed_ori,
                                        EEGSphereModel* eeg_model,
                                        bool use_threads,
                                        NamedMatrix& resp,
                                        NamedMatrix& resp_grad,
                                        bool bDoGrad)
/*
     * Compute the EEG forward solution
     * Use either the sphere model or BEM in the calculations
     */
{
    const bool sphere = nsurf == 0;

    Eigen::MatrixXf res_mat;      /* The forward solution matrix (neeg x nsources) */
    Eigen::MatrixXf res_grad_mat; /* The gradient (neeg x 3*nsources) */
    MatrixXd matRes;
    MatrixXd matResGrad;
    int nrow = 0;
    fwdFieldFunc pot;          /* Computes the potentials for one dipole orientation */
    fwdVecFieldFunc vec_pot;   /* Computes the potentials for all dipole orientations */
    fwdFieldGradFunc pot_grad; /* Computes the potential and gradient with respect to dipole position
                                             * for one dipole orientation */
    int nsource;               /* Total number of sources */
    int nspace = static_cast<int>(spaces.size());
    int neeg = els->ncoil(); /* Number of channels */
    int k, p, off;
    StringList names; /* Channel names */
    void* client;
    std::unique_ptr<ForwardThreadArg> one_arg;
    const int nproc = static_cast<int>(std::thread::hardware_concurrency());
    StringList emptyList;
    /*
       * Count the sources
       */
    for (k = 0, nsource = 0; k < nspace; k++)
        nsource += spaces[k]->nuse;

    if (sphere) {
        if (!eeg_model) {
            mne::Log::critical("EEG sphere model not defined.");
            return FAIL;
        }
        if (eeg_model->nfit == 0) {
            mne::Log::info("Using the standard series expansion for a multilayer sphere model for EEG");
            pot = EEGSphereModel::fwd_eeg_multi_spherepot_coil1;
            vec_pot = nullptr;
            pot_grad = nullptr;
        } else {
            mne::Log::info("Using the equivalent source approach in the homogeneous sphere for EEG");
            pot = EEGSphereModel::fwd_eeg_spherepot_coil;
            vec_pot = EEGSphereModel::fwd_eeg_spherepot_coil_vec;
            pot_grad = EEGSphereModel::fwd_eeg_spherepot_grad_coil;
        }
        client = eeg_model;
    } else {
        if (fwd_bem_specify_els(els) == FAIL)
            return FAIL;
        client = this;
        pot = fwd_bem_pot_els;
        vec_pot = nullptr;
#ifdef TEST
        mne::Log::info("Using differences.");
        pot_grad = my_bem_pot_grad;
#else
        pot_grad = fwd_bem_pot_grad_els;
#endif
    }
    /*
     * Allocate space for the solution
     */
    {
        int ncols = fixed_ori ? nsource : 3 * nsource;
        res_mat = Eigen::MatrixXf::Zero(neeg, ncols);
    }
    if (bDoGrad) {
        if (!pot_grad) {
            mne::Log::critical("EEG gradient calculation function not available");
            return FAIL;
        }
        int ncols = fixed_ori ? 3 * nsource : 3 * 3 * nsource;
        res_grad_mat = Eigen::MatrixXf::Zero(neeg, ncols);
    }
    /*
       * Set up the argument for the field computation
       */
    one_arg = std::make_unique<ForwardThreadArg>();
    one_arg->res = &res_mat;
    one_arg->res_grad = bDoGrad ? &res_grad_mat : nullptr;
    one_arg->off = 0;
    one_arg->coils_els = els;
    one_arg->client = client;
    one_arg->s = nullptr;
    one_arg->fixed_ori = fixed_ori;
    one_arg->field_pot = pot;
    one_arg->vec_field_pot = vec_pot;
    one_arg->field_pot_grad = pot_grad;

    if (nproc < 2)
        use_threads = false;

    if (use_threads) {
        int nthread = (fixed_ori || vec_pot) ? nspace : 3 * nspace;
        std::vector<std::unique_ptr<ForwardThreadArg>> args;
        int stat;
        /*
        * We need copies to allocate separate workspace for each thread
        */
        if (fixed_ori || vec_pot) {
            for (k = 0, off = 0; k < nthread; k++) {
                auto t_arg = ForwardThreadArg::create_eeg_multi_thread_duplicate(*one_arg, !sphere);
                t_arg->s = spaces[k].get();
                t_arg->off = off;
                off = fixed_ori ? off + spaces[k]->nuse : off + 3 * spaces[k]->nuse;
                args.push_back(std::move(t_arg));
            }
            mne::Log::info("{} processors. I will use one thread for each of the {} source spaces.", nproc, nspace);
        } else {
            for (k = 0, off = 0; k < nspace; k++) {
                for (p = 0; p < 3; p++) {
                    auto t_arg = ForwardThreadArg::create_eeg_multi_thread_duplicate(*one_arg, !sphere);
                    t_arg->s = spaces[k].get();
                    t_arg->off = off;
                    t_arg->comp = p;
                    args.push_back(std::move(t_arg));
                }
                off = fixed_ori ? off + spaces[k]->nuse : off + 3 * spaces[k]->nuse;
            }
            mne::Log::info("{} processors. I will use {} threads : {} source spaces x 3 source components.", nproc, nthread, nspace);
        }
        mne::Log::info("Computing EEG at {} source locations ({} orientations)...", nsource, fixed_ori ? "fixed" : "free");
        /*
        * Ready to start the threads & Wait for them to complete
        */
        ThreadPool::global().parallel_for(0, args.size(), [&args](std::size_t i) {
            meg_eeg_fwd_one_source_space(args[i].get());
        });
        /*
        * Check the results
        */
        for (k = 0, stat = OK; k < nthread; k++)
            if (args[k]->stat != OK) {
                stat = FAIL;
                break;
            }
        if (stat != OK)
            return FAIL;
    } else {
        mne::Log::info("Computing EEG at {} source locations ({} orientations, no threads)...", nsource, fixed_ori ? "fixed" : "free");
        for (k = 0, off = 0; k < nspace; k++) {
            one_arg->s = spaces[k].get();
            one_arg->off = off;
            meg_eeg_fwd_one_source_space(one_arg.get());
            if (one_arg->stat != OK)
                return FAIL;
            off = fixed_ori ? off + one_arg->s->nuse : off + 3 * one_arg->s->nuse;
        }
    }
    mne::Log::info("done.");
    {
        StringList orig_names;
        for (k = 0; k < neeg; k++)
            orig_names.push_back(els->coils[k]->chname);
        names = orig_names;
    }
    one_arg.reset();

    // Store solution: res_mat is (neeg x nsources), transpose to (nsources x neeg)
    nrow = fixed_ori ? nsource : 3 * nsource;
    resp.nrow = nrow;
    resp.ncol = neeg;
    resp.row_names = emptyList;
    resp.col_names = names;
    resp.data = res_mat.transpose().cast<double>();
    resp.transpose_named_matrix();

    if (bDoGrad && res_grad_mat.size() > 0) {
        nrow = fixed_ori ? 3 * nsource : 3 * 3 * nsource;
        resp_grad.nrow = nrow;
        resp_grad.ncol = neeg;
        resp_grad.row_names = emptyList;
        resp_grad.col_names = names;
        resp_grad.data = res_grad_mat.transpose().cast<double>();
        resp_grad.transpose_named_matrix();
    }
    return OK;
}

//=============================================================================================================

int ConductorModel::fwd_sphere_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval, void* client) /* Client data will be the sphere model origin */
{
    /* This version uses Jukka Sarvas' field computation
         for details, see

         Jukka Sarvas:

         Basic mathematical and electromagnetic concepts
         of the biomagnetic inverse problem,

         Phys. Med. Biol. 1987, Vol. 32, 1, 11-22

         The formulas have been manipulated for efficient computation
         by Matti Hamalainen, February 1990

      */
    auto* r0 = static_cast<float*>(client);
    float a, a2, r, r2;
    float ar, ar0, rr0;
    float vr, ve, re, r0e;
    float F, g0, gr, sum;
    int j, k;
    SensorCoil* this_coil;
    int np;

    /*
       * Shift to the sphere model coordinates
       */
    Eigen::Vector3f myrd = rd - Eigen::Map<const Eigen::Vector3f>(r0);
    /*
       * Check for a dipole at the origin
       */
    for (k = 0; k < coils.ncoil(); k++)
        if (is_meg_coil(coils.coils[k]->coil_class))
            Bval[k] = 0.0;
    if (myrd.squaredNorm() > 0.0f) {
        Eigen::Vector3f v = Q.cross(myrd);

        for (k = 0; k < coils.ncoil(); k++) {
            this_coil = coils.coils[k].get();
            if (is_meg_coil(this_coil->coil_class)) {
                np = this_coil->np;

                for (j = 0, sum = 0.0; j < np; j++) {
                    Eigen::Map<const Eigen::Vector3f> this_pos_raw = this_coil->pos(j);
                    Eigen::Map<const Eigen::Vector3f> this_dir = this_coil->dir(j);

                    Eigen::Vector3f pos = this_pos_raw - Eigen::Map<const Eigen::Vector3f>(r0);

                    /* Vector from dipole to the field point */

                    Eigen::Vector3f a_vec = pos - myrd;

                    /* Compute the dot products needed */

                    a2 = a_vec.squaredNorm();
                    a = sqrt(a2);

                    if (a > 0.0) {
                        r2 = pos.squaredNorm();
                        r = sqrt(r2);
                        if (r > 0.0) {
                            rr0 = pos.dot(myrd);
                            ar = (r2 - rr0);
                            if (std::fabs(ar / (a * r) + 1.0) > CEPS) { /* There is a problem on the negative 'z' axis if the dipole location
                                                    * and the field point are on the same line */
                                ar0 = ar / a;

                                ve = v.dot(this_dir);
                                vr = v.dot(pos);
                                re = pos.dot(this_dir);
                                r0e = myrd.dot(this_dir);

                                /* The main ingredients */

                                F = a * (r * a + ar);
                                gr = a2 / r + ar0 + 2.0 * (a + r);
                                g0 = a + 2 * r + ar0;

                                /* Mix them together... */

                                sum = sum + this_coil->w[j] * (ve * F + vr * (g0 * r0e - gr * re)) / (F * F);
                            }
                        }
                    }
                } /* All points done */
                Bval[k] = MAG_FACTOR * sum;
            }
        }
    }
    return OK; /* Happy conclusion: this works always */
}

//=============================================================================================================

int ConductorModel::fwd_sphere_field_vec(const Eigen::Vector3f& rd, SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> Bval, void* client) /* Client data will be the sphere model origin */
{
    /* This version uses Jukka Sarvas' field computation
         for details, see

         Jukka Sarvas:

         Basic mathematical and electromagnetic concepts
         of the biomagnetic inverse problem,

         Phys. Med. Biol. 1987, Vol. 32, 1, 11-22

         The formulas have been manipulated for efficient computation
         by Matti Hamalainen, February 1990

         The idea of matrix kernels is from

         Mosher, Leahy, and Lewis: EEG and MEG: Forward Solutions for Inverse Methods

         which has been simplified here using standard vector notation

      */
    auto* r0 = static_cast<float*>(client);
    float a, a2, r, r2;
    float ar, ar0, rr0;
    float re, r0e;
    float F, g0, gr, g;
    int j, k, p;
    SensorCoil* this_coil;
    int np;
    Eigen::Map<const Eigen::Vector3f> r0_vec(r0);

    /*
       * Shift to the sphere model coordinates
       */
    Eigen::Vector3f myrd = rd - r0_vec;
    /*
       * Check for a dipole at the origin
       */
    const bool atCenter = myrd.squaredNorm() == 0.0f;
    for (k = 0; k < coils.ncoil(); k++) {
        this_coil = coils.coils[k].get();
        if (is_meg_coil(this_coil->coil_class)) {
            if (atCenter) {
                Bval(0, k) = Bval(1, k) = Bval(2, k) = 0.0;
            } else { /* The hard job */

                np = this_coil->np;
                Eigen::Vector3f sum = Eigen::Vector3f::Zero();

                for (j = 0; j < np; j++) {
                    Eigen::Map<const Eigen::Vector3f> this_pos_raw = this_coil->pos(j);
                    Eigen::Map<const Eigen::Vector3f> this_dir = this_coil->dir(j);

                    Eigen::Vector3f pos = this_pos_raw - r0_vec;

                    /* Vector from dipole to the field point */

                    Eigen::Vector3f a_vec = pos - myrd;

                    /* Compute the dot products needed */

                    a2 = a_vec.squaredNorm();
                    a = sqrt(a2);

                    if (a > 0.0) {
                        r2 = pos.squaredNorm();
                        r = sqrt(r2);
                        if (r > 0.0) {
                            rr0 = pos.dot(myrd);
                            ar = (r2 - rr0);
                            if (std::fabs(ar / (a * r) + 1.0) > CEPS) { /* There is a problem on the negative 'z' axis if the dipole location
                                                    * and the field point are on the same line */

                                /* The main ingredients */

                                ar0 = ar / a;
                                F = a * (r * a + ar);
                                gr = a2 / r + ar0 + 2.0 * (a + r);
                                g0 = a + 2 * r + ar0;

                                re = pos.dot(this_dir);
                                r0e = myrd.dot(this_dir);
                                Eigen::Vector3f v1 = myrd.cross(this_dir);
                                Eigen::Vector3f v2 = myrd.cross(pos);

                                g = (g0 * r0e - gr * re) / (F * F);
                                /*
                     * Mix them together...
                     */
                                sum += this_coil->w[j] * (v1 / F + v2 * g);
                            }
                        }
                    }
                } /* All points done */
                for (p = 0; p < 3; p++)
                    Bval(p, k) = MAG_FACTOR * sum[p];
            }
        }
    }
    return OK; /* Happy conclusion: this works always */
}

//=============================================================================================================

int ConductorModel::fwd_sphere_field_grad(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad, void* client) /* Client data to be passed to some foward modelling routines */
/*
 * Compute the derivatives of the sphere model field with respect to
 * dipole coordinates
 */
{
    /* This version uses Jukka Sarvas' field computation
         for details, see

         Jukka Sarvas:

         Basic mathematical and electromagnetic concepts
         of the biomagnetic inverse problem,

         Phys. Med. Biol. 1987, Vol. 32, 1, 11-22

         The formulas have been manipulated for efficient computation
         by Matti Hamalainen, February 1990

         */

    float vr, ve, re, r0e;
    float F, g0, gr, result, G, F2;

    int j, k;
    float huu;
    SensorCoil* this_coil;
    int np;
    auto* r0 = static_cast<float*>(client);
    Eigen::Map<const Eigen::Vector3f> r0_vec(r0);

    int ncoil = coils.ncoil();
    /*
       * Shift to the sphere model coordinates
       */
    Eigen::Vector3f myrd = rd - r0_vec;

    // Even at the sphere centre, the derivative of Q x myrd is nonzero.
    Eigen::Vector3f v = Q.cross(myrd);
    for (k = 0; k < ncoil; k++) {
        this_coil = coils.coils[k].get();
        if (is_meg_coil(this_coil->coil_class)) {
            Bval[k] = 0.0;
            xgrad[k] = 0.0;
            ygrad[k] = 0.0;
            zgrad[k] = 0.0;
            np = this_coil->np;

            for (j = 0; j < np; j++) {
                Eigen::Map<const Eigen::Vector3f> this_pos_raw = this_coil->pos(j);
                /*
           * Shift to the sphere model coordinates
           */
                Eigen::Vector3f pos = this_pos_raw - r0_vec;

                Eigen::Map<const Eigen::Vector3f> this_dir = this_coil->dir(j);

                /* Vector from dipole to the field point */

                Eigen::Vector3f a_vec = pos - myrd;

                /* Compute the dot and cross products needed */

                float a2 = a_vec.squaredNorm();
                float a = sqrt(a2);
                float r2 = pos.squaredNorm();
                const float r = sqrt(r2);
                float rr0 = pos.dot(myrd);
                const float projection = r2 - rr0;
                if (a == 0.0f || r == 0.0f || std::fabs(projection / (a * r) + 1.0) <= CEPS)
                    continue;
                float ar = projection / a;

                ve = v.dot(this_dir);
                vr = v.dot(pos);
                re = pos.dot(this_dir);
                r0e = myrd.dot(this_dir);

                /* eQ = this_dir x Q */

                Eigen::Vector3f eQ = this_dir.cross(Q);

                /* rQ = this_pos x Q */

                Eigen::Vector3f rQ = pos.cross(Q);

                /* The main ingredients */

                F = a * (r * a + projection);
                F2 = F * F;
                gr = a2 / r + ar + 2.0 * (a + r);
                g0 = a + 2.0 * r + ar;
                G = g0 * r0e - gr * re;

                /* Mix them together... */

                result = (ve * F + vr * G) / F2;

                /* The computation of the gradient... */

                huu = 2.0 + 2.0 * a / r;
                Eigen::Vector3f ga = -a_vec / a;
                Eigen::Vector3f gar = -(ga * ar + pos) / a;
                Eigen::Vector3f gg0 = ga + gar;
                Eigen::Vector3f ggr = huu * ga + gar;
                Eigen::Vector3f gFF = ga / a - (r * a_vec + a * pos) / F;
                Eigen::Vector3f gresult = -2.0f * result * gFF + (eQ + gFF * ve) / F +
                    (rQ * G + vr * (gg0 * r0e + g0 * this_dir - ggr * re)) / F2;

                Bval[k] = Bval[k] + this_coil->w[j] * result;
                xgrad[k] = xgrad[k] + this_coil->w[j] * gresult[0];
                ygrad[k] = ygrad[k] + this_coil->w[j] * gresult[1];
                zgrad[k] = zgrad[k] + this_coil->w[j] * gresult[2];
            }
            Bval[k] = MAG_FACTOR * Bval[k];
            xgrad[k] = MAG_FACTOR * xgrad[k];
            ygrad[k] = MAG_FACTOR * ygrad[k];
            zgrad[k] = MAG_FACTOR * zgrad[k];
        }
    }
    return OK; /* Happy conclusion: this works always */
}

//=============================================================================================================

int ConductorModel::fwd_mag_dipole_field(const Eigen::Vector3f& rm, const Eigen::Vector3f& M, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval, [[maybe_unused]] void* client) /* Client data will be the sphere model origin */
/*
 * This is for a specific dipole component
 */
{
    int j, k, np;
    SensorCoil* this_coil;
    float sum, dist, dist2, dist5;

    Bval.setZero();
    for (k = 0; k < coils.ncoil(); k++) {
        this_coil = coils.coils[k].get();
        if (is_meg_coil(this_coil->coil_class)) {
            np = this_coil->np;
            /*
           * Go through all points
           */
            for (j = 0, sum = 0.0; j < np; j++) {
                Eigen::Map<const Eigen::Vector3f> dir = this_coil->dir(j);
                Eigen::Vector3f diff = this_coil->pos(j) - rm;
                dist = diff.norm();
                if (dist > EPS) {
                    dist2 = dist * dist;
                    dist5 = dist2 * dist2 * dist;
                    sum = sum + this_coil->w[j] * (3 * M.dot(diff) * diff.dot(dir) - dist2 * M.dot(dir)) / dist5;
                }
            } /* All points done */
            Bval[k] = MAG_FACTOR * sum;
        } else if (this_coil->coil_class == FWD_COILC_EEG)
            Bval[k] = 0.0;
    }
    return OK;
}

//=============================================================================================================

int ConductorModel::fwd_mag_dipole_field_vec(const Eigen::Vector3f& rm, SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> Bval, [[maybe_unused]] void* client) /* Client data will be the sphere model origin */
/*
 * This is for all dipole components
 * For EEG this produces a zero result
 */
{
    int j, k, p, np;
    SensorCoil* this_coil;
    float dist, dist2, dist5;

    Bval.setZero();
    for (k = 0; k < coils.ncoil(); k++) {
        this_coil = coils.coils[k].get();
        if (is_meg_coil(this_coil->coil_class)) {
            np = this_coil->np;
            Eigen::Vector3f sum = Eigen::Vector3f::Zero();
            /*
           * Go through all points
           */
            for (j = 0; j < np; j++) {
                Eigen::Map<const Eigen::Vector3f> dir = this_coil->dir(j);
                Eigen::Vector3f diff = this_coil->pos(j) - rm;
                dist = diff.norm();
                if (dist > EPS) {
                    dist2 = dist * dist;
                    dist5 = dist2 * dist2 * dist;
                    for (p = 0; p < 3; p++)
                        sum[p] = sum[p] + this_coil->w[j] * (3 * diff[p] * diff.dot(dir) - dist2 * dir[p]) / dist5;
                }
            } /* All points done */
            for (p = 0; p < 3; p++)
                Bval(p, k) = MAG_FACTOR * sum[p];
        } else if (this_coil->coil_class == FWD_COILC_EEG) {
            for (p = 0; p < 3; p++)
                Bval(p, k) = 0.0;
        }
    }
    return OK;
}
