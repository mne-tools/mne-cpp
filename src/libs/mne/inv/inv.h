//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inv.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_inv, inverse operators and methods, in a single include.
 *
 * mne_inv estimates sources, as mne.minimum_norm, mne.beamformer and mne.inverse_sparse do: the inverse operator and
 * minimum norm methods (inv/minimum_norm), beamformers (inv/beamformer), dipole fitting (inv/dipole_fit), RAP-MUSIC
 * (inv/rap_music), sparse solvers (inv/sparse), source morphing (inv/morph), HPI fitting (inv/hpi) and the source
 * estimates they produce.
 */

#ifndef INV_INV_H
#define INV_INV_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "focal_dipole.h"
#include "inv_convenience.h"
#include "inv_global.h"
#include "inv_types.h"
#include "inverse_operator.h"
#include "label_time_course.h"
#include "mixed_source_estimate.h"
#include "noise_whitener.h"
#include "resolution_matrix.h"
#include "source_connectivity.h"
#include "source_coupling.h"
#include "source_estimate.h"
#include "source_token.h"
#include "sss_info.h"
#include "vector_source_estimate.h"
#include "vol_source_estimate.h"

#include "beamformer/beamformer.h"
#include "beamformer/beamformer_settings.h"
#include "beamformer/dics.h"
#include "beamformer/lcmv.h"

#include "dipole_fit/dipole.h"
#include "dipole_fit/dipole_fit.h"
#include "dipole_fit/dipole_fit_data.h"
#include "dipole_fit/dipole_fit_filter_settings.h"
#include "dipole_fit/dipole_fit_settings.h"
#include "dipole_fit/dipole_forward.h"
#include "dipole_fit/dipole_guess_grid.h"
#include "dipole_fit/ecd.h"

#include "hpi/hpi_data_updater.h"
#include "hpi/hpi_dipole_fitter.h"
#include "hpi/hpi_fit.h"
#include "hpi/hpi_model_parameters.h"
#include "hpi/hpi_sensor_set.h"
#include "hpi/hpi_signal_model.h"

#include "minimum_norm/cmne.h"
#include "minimum_norm/cmne_settings.h"
#include "minimum_norm/minimum_norm.h"
#include "minimum_norm/snr_estimate.h"

#include "morph/source_morph.h"

#include "rap_music/music_dipole.h"
#include "rap_music/music_dipoles.h"
#include "rap_music/powell_rap_music.h"
#include "rap_music/rap_music.h"

#include "sparse/gamma_map.h"
#include "sparse/mxne.h"
#include "sparse/tf_mxne.h"

#endif // INV_INV_H
