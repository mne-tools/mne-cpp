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
 * Pulls in forward-solution computation (@ref mne::ForwardSolver and its settings), the BEM and
 * spherical head models, the coil definitions and field mapping, together with
 * @ref mne::Forward, the solution they produce and read back from -fwd.fif files.
 */

#ifndef FWD_H
#define FWD_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "field_map.h"
#include "forward.h"
#include "forward_cluster_info.h"
#include "fwd_global.h"
#include "fwd_types.h"

#include "bem/bem_coil_solution.h"
#include "bem/bem_model_setup.h"
#include "bem/bem_surface.h"
#include "bem/bem_surface_set.h"
#include "bem/conductor_model.h"
#include "bem/eeg_sphere_layer.h"
#include "bem/eeg_sphere_model.h"
#include "bem/eeg_sphere_model_set.h"

#include "compute/forward_compensator.h"
#include "compute/forward_solver.h"
#include "compute/forward_solver_settings.h"
#include "compute/sensor_coil.h"
#include "compute/sensor_coil_set.h"

#include "source_space/label_adjacency.h"
#include "source_space/nearest_source.h"
#include "source_space/source_patch.h"
#include "source_space/source_space.h"
#include "source_space/source_space_hemisphere.h"
#include "source_space/source_space_setup.h"
#include "source_space/source_spaces.h"

#include "surface/coregistration.h"
#include "surface/head_to_mri_fit.h"
#include "surface/mesh_surface.h"
#include "surface/mesh_triangle.h"
#include "surface/morph_map.h"
#include "surface/surface_or_volume.h"
#include "surface/surface_projector.h"

#endif // FWD_H
