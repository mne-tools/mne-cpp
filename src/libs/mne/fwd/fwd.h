//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fwd.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     December 2012
 * @brief    Umbrella include header that exposes the full mne_fwd public surface in a single include.
 *
 * Pulls in forward-solution computation (@ref mne::ComputeFwd and its settings), the BEM and
 * spherical head models, the coil definitions and field mapping, together with
 * @ref mne::FwdSolution, the solution they produce and read back from -fwd.fif files.
 */

#ifndef FWD_H
#define FWD_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_bem.h"
#include "fwd_bem_model.h"
#include "fwd_bem_solution.h"
#include "fwd_bem_surface.h"
#include "fwd_cluster_info.h"
#include "fwd_coil.h"
#include "fwd_coil_set.h"
#include "fwd_comp_data.h"
#include "fwd_ctf_comp_data.h"
#include "fwd_ctf_comp_data_set.h"
#include "fwd_eeg_sphere_layer.h"
#include "fwd_eeg_sphere_model.h"
#include "fwd_eeg_sphere_model_set.h"
#include "fwd_field_map.h"
#include "fwd_filter_thread_arg.h"
#include "fwd_global.h"
#include "fwd_hemisphere.h"
#include "fwd_icp.h"
#include "fwd_mgh_tag.h"
#include "fwd_mgh_tag_group.h"
#include "fwd_morph_map.h"
#include "fwd_msh_color_scale_def.h"
#include "fwd_msh_display_surface.h"
#include "fwd_msh_display_surface_set.h"
#include "fwd_msh_eyes.h"
#include "fwd_msh_light.h"
#include "fwd_msh_light_set.h"
#include "fwd_msh_picked.h"
#include "fwd_named_matrix.h"
#include "fwd_nearest.h"
#include "fwd_patch_info.h"
#include "fwd_proj_data.h"
#include "fwd_project_to_surface.h"
#include "fwd_solution.h"
#include "fwd_source_space.h"
#include "fwd_source_spaces.h"
#include "fwd_surface.h"
#include "fwd_surface_or_volume.h"
#include "fwd_surface_patch.h"
#include "fwd_thread_arg.h"
#include "fwd_triangle.h"
#include "fwd_types.h"
#include "fwd_vol_geom.h"

#include "compute_fwd/compute_fwd.h"
#include "compute_fwd/compute_fwd_settings.h"

#endif // FWD_H
