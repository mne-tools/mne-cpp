//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_msh_display_surface_set.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Implementation of @ref mne::FwdMshDisplaySurfaceSet.
 *
 * Implements addition / lookup of named surfaces, the per-set apply of
 * a new colour scale and the broadcast of camera / light updates to all
 * members.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_msh_display_surface_set.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

#include "fwd_msh_display_surface.h"
#include <mne/mne/mne_surface.h>
#include "fwd_surface_patch.h"
#include <mne/mne/mne_source_space.h>
#include "fwd_msh_light_set.h"
#include "fwd_msh_light.h"
#include "fwd_msh_eyes.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <numbers>

//=============================================================================================================
// CONSTANTS
//=============================================================================================================

namespace
{

constexpr int SURF_LEFT_HEMI = FIFFV_MNE_SURF_LEFT_HEMI;
constexpr int SURF_RIGHT_HEMI = FIFFV_MNE_SURF_RIGHT_HEMI;
constexpr int SURF_LEFT_MORPH_HEMI = (1 << 16 | FIFFV_MNE_SURF_LEFT_HEMI);
constexpr int SURF_RIGHT_MORPH_HEMI = (1 << 16 | FIFFV_MNE_SURF_RIGHT_HEMI);

constexpr int SHOW_CURVATURE_NONE = 0;
constexpr int SHOW_OVERLAY_HEAT = 1;

// Curvature overlay mode and colours (kept for documentation).
[[maybe_unused]] constexpr int SHOW_CURVATURE_OVERLAY = 1;
[[maybe_unused]] constexpr float POS_CURV_COLOR = 0.25f;
[[maybe_unused]] constexpr float NEG_CURV_COLOR = 0.375f;
[[maybe_unused]] constexpr float EVEN_CURV_COLOR = 0.375f;

} // anonymous namespace

//=============================================================================================================
// STATIC DATA
//=============================================================================================================

static mne::FwdMshEyes default_eyes;
static mne::FwdMshEyes* all_eyes = nullptr;
static int neyes = 0;
static int current_eyes = -1;

static std::unique_ptr<mne::FwdMshLightSet> custom_lights;

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FwdMshDisplaySurfaceSet::FwdMshDisplaySurfaceSet(int nsurf)
{
    Eigen::Map<Eigen::Vector3f>(default_eyes.left) = Eigen::Vector3f(-0.2f, 0.0f, 0.0f);
    Eigen::Map<Eigen::Vector3f>(default_eyes.right) = Eigen::Vector3f(0.2f, 0.0f, 0.0f);
    Eigen::Map<Eigen::Vector3f>(default_eyes.left_up) = Eigen::Vector3f(0.0f, 0.0f, 1.0f);
    Eigen::Map<Eigen::Vector3f>(default_eyes.right_up) = Eigen::Vector3f(0.0f, 0.0f, 1.0f);

    this->nsurf = nsurf;
    if (nsurf > 0) {
        surfs.resize(nsurf);
        patches.resize(nsurf);
        patch_rot.resize(nsurf, 0.0f);
        active = Eigen::VectorXi::Zero(nsurf);
        drawable = Eigen::VectorXi::Ones(nsurf);
    }

    use_patches = false;

    Eigen::Vector3f::Map(rot) = Eigen::Vector3f::Zero();
    Eigen::Vector3f::Map(move) = Eigen::Vector3f::Zero();
    Eigen::Vector3f::Map(eye) = Eigen::Vector3f(1.0f, 0.0f, 0.0f);
    Eigen::Vector3f::Map(up) = Eigen::Vector3f(0.0f, 0.0f, 1.0f);

    Eigen::Vector3f::Map(bg_color) = Eigen::Vector3f::Zero();
    Eigen::Vector3f::Map(text_color) = Eigen::Vector3f::Ones();
}

//=============================================================================================================

FwdMshDisplaySurfaceSet::~FwdMshDisplaySurfaceSet() = default;

//=============================================================================================================

std::unique_ptr<FwdMshDisplaySurfaceSet> FwdMshDisplaySurfaceSet::load(const std::string& subject_id, const std::string& surf, const std::filesystem::path& subjects_dir)
/*
      * Load new display surface data
      */
{
    const std::filesystem::path surfDir = subjects_dir / mne::path_from_utf8(subject_id) / "surf";
    const std::filesystem::path pathLh = surfDir / mne::path_from_utf8("lh." + surf);
    const std::filesystem::path pathLhCurv = surfDir / "lh.curv";
    const std::filesystem::path pathRh = surfDir / mne::path_from_utf8("rh." + surf);
    const std::filesystem::path pathRhCurv = surfDir / "rh.curv";

    mne::Log::info("Loading surface {} ...\n", mne::utf8_from_path(pathLh));
    auto left = MNESourceSpace::load_surface(pathLh, pathLhCurv);
    if (!left) {
        left = MNESourceSpace::load_surface(pathLh, {});
        if (!left)
            return nullptr;
        left->add_uniform_curv();
    }

    mne::Log::info("Loading surface {} ...\n", mne::utf8_from_path(pathRh));
    auto right = MNESourceSpace::load_surface(pathRh, pathRhCurv);
    if (!right) {
        right = MNESourceSpace::load_surface(pathRh, {});
        if (!right)
            return nullptr;
        right->add_uniform_curv();
    }

    auto result = std::make_unique<FwdMshDisplaySurfaceSet>(2);

    result->surfs[0] = std::make_unique<FwdMshDisplaySurface>();
    result->surfs[1] = std::make_unique<FwdMshDisplaySurface>();

    result->active[0] = true;
    result->active[1] = false;
    result->drawable[0] = true;
    result->drawable[1] = true;

    auto* pThis = result->surfs[0].get();
    pThis->filename = utf8_from_path(pathLh);
    static_cast<MNESurfaceOrVolume&>(*pThis) = std::move(static_cast<MNESurfaceOrVolume&>(*left));
    pThis->id = SURF_LEFT_HEMI;
    pThis->subj = subject_id;
    pThis->surf_name = surf;

    pThis->decide_surface_extent("Left hemisphere");
    pThis->decide_curv_display(surf);
    pThis->setup_curvature_colors();

    pThis = result->surfs[1].get();
    pThis->filename = utf8_from_path(pathRh);
    static_cast<MNESurfaceOrVolume&>(*pThis) = std::move(static_cast<MNESurfaceOrVolume&>(*right));
    pThis->id = SURF_RIGHT_HEMI;
    pThis->subj = subject_id;
    pThis->surf_name = surf;

    pThis->decide_surface_extent("Right hemisphere");
    pThis->decide_curv_display(surf);
    pThis->setup_curvature_colors();

    result->apply_left_right_eyes();
    result->setup_current_lights();

    return result;
}

//=============================================================================================================

int FwdMshDisplaySurfaceSet::add_bem_surface(const std::filesystem::path& filepath,
                                             int kind,
                                             const std::string& bemname,
                                             int full_geom,
                                             int check)
{
    mne::Log::info("Loading BEM surface {} (id = {}) from {} ...\n", bemname, kind, mne::utf8_from_path(filepath));

    std::unique_ptr<MNESurface> surf(MNESurface::read_bem_surface2(filepath, kind, full_geom));
    if (!surf)
        return -1;

    if (check) {
        surf->compute_surface_cm();
        double sum = surf->sum_solids(Eigen::Map<const Eigen::Vector3f>(surf->cm)) / (4 * std::numbers::pi);
        if (std::fabs(sum - 1.0) > 1e-4) {
            mne::Log::critical("{} surface is not closed (sum of solid angles = {:g} * 4*PI).", bemname, sum);
            return -1;
        }
    }

    auto newSurf = std::make_unique<FwdMshDisplaySurface>();
    newSurf->filename = utf8_from_path(filepath);
    //newSurf->time_loaded = time(nullptr); //Comment out due to unknown timestamp function ToDo
    static_cast<MNESurfaceOrVolume&>(*newSurf) = std::move(static_cast<MNESurfaceOrVolume&>(*surf));
    newSurf->id = kind;
    newSurf->surf_name = bemname;

    newSurf->curvature_color_mode = SHOW_CURVATURE_NONE;
    newSurf->overlay_color_mode = SHOW_OVERLAY_HEAT;

    newSurf->decide_surface_extent(bemname);
    add_replace_surface(std::move(newSurf), true, true);
    apply_left_eyes();
    setup_current_lights();

    return 0;
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::add_replace_surface(std::unique_ptr<FwdMshDisplaySurface> newSurf,
                                                  bool replace,
                                                  bool isDrawable)
{
    if (replace) {
        for (int k = 0; k < nsurf; k++) {
            auto& surf = surfs[k];
            if (surf->id == newSurf->id) {
                newSurf->transparent = surf->transparent;
                newSurf->show_aux_data = surf->show_aux_data;
                surfs[k] = std::move(newSurf);
                if (!isDrawable) {
                    active[k] = false;
                    this->drawable[k] = false;
                }
                return;
            }
        }
    }
    if (newSurf) { /* New surface */
        surfs.push_back(std::move(newSurf));
        patches.push_back(nullptr);
        patch_rot.push_back(0.0f);
        active.conservativeResize(nsurf + 1);
        this->drawable.conservativeResize(nsurf + 1);
        active[nsurf] = isDrawable;
        this->drawable[nsurf] = isDrawable;
        nsurf++;
    }
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::apply_left_right_eyes()
{
    FwdMshEyes* eyes = nullptr;

    if (neyes == 0 || current_eyes < 0 || current_eyes > neyes - 1) {
        eyes = &default_eyes;
    } else {
        eyes = all_eyes + current_eyes;
    }

    for (int k = 0; k < nsurf; k++) {
        auto* surf = surfs[k].get();
        switch (surf->id) {
            case SURF_LEFT_HEMI:
            case SURF_LEFT_MORPH_HEMI:
                surf->eye = Eigen::Vector3f::Map(eyes->left);
                surf->up = Eigen::Vector3f::Map(eyes->left_up);
                break;
            case SURF_RIGHT_HEMI:
            case SURF_RIGHT_MORPH_HEMI:
                surf->eye = Eigen::Vector3f::Map(eyes->right);
                surf->up = Eigen::Vector3f::Map(eyes->right_up);
                break;
            default:
                surf->eye = Eigen::Vector3f::Map(eyes->left);
                surf->up = Eigen::Vector3f::Map(eyes->left_up);
                break;
        }
    }
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::apply_left_eyes()
{
    for (int k = 0; k < nsurf; k++) {
        if (neyes == 0 || current_eyes < 0 || current_eyes > neyes - 1) {
            surfs[k]->eye = Eigen::Vector3f::Map(default_eyes.left);
            surfs[k]->up = Eigen::Vector3f::Map(default_eyes.left_up);
        } else {
            surfs[k]->eye = Eigen::Vector3f::Map(all_eyes[current_eyes].left);
            surfs[k]->up = Eigen::Vector3f::Map(all_eyes[current_eyes].left_up);
        }
    }
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::setup_current_lights()
{
    initialize_custom_lights();
    setup_lights(*custom_lights);
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::initialize_custom_lights()
{
    if (!custom_lights) {
        custom_lights = std::make_unique<FwdMshLightSet>();

        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, 0.0f, 0.0f, 1.0f, 0.8f, 0.8f, 0.8f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, 0.0f, 0.0f, -1.0f, 0.8f, 0.8f, 0.8f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, 0.6f, -1.0f, -1.0f, 0.6f, 0.6f, 0.6f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, -0.6f, -1.0f, -1.0f, 0.6f, 0.6f, 0.6f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, 1.0f, 0.0f, 0.0f, 0.8f, 0.8f, 0.8f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, -1.0f, 0.0f, 0.0f, 0.8f, 0.8f, 0.8f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(true, 0.0f, 1.0f, 0.5f, 0.6f, 0.6f, 0.6f));
        custom_lights->lights.push_back(std::make_unique<FwdMshLight>(false, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f, 1.0f));
    }
}

//=============================================================================================================

std::unique_ptr<FwdMshLightSet> FwdMshDisplaySurfaceSet::dup_light_set(const FwdMshLightSet& s)
{
    auto res = std::make_unique<FwdMshLightSet>();

    for (const auto& light : s.lights)
        res->lights.push_back(std::make_unique<FwdMshLight>(*light));

    return res;
}

//=============================================================================================================

void FwdMshDisplaySurfaceSet::setup_lights(const FwdMshLightSet& set)
{
    lights = dup_light_set(set);
}
