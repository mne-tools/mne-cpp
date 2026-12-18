//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dsp.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_dsp, filtering, artifacts, ICA and time-frequency analysis, in a single include.
 *
 * mne_dsp processes signals, as mne.preprocessing and mne.time_frequency do: filters (dsp/filter), artifact detection
 * and repair (dsp/artifacts), independent component analysis (dsp/ica), Maxwell filtering (dsp/sss) and spectra and
 * time-frequency representations (dsp/tfr), with re-referencing, SPHARA, xDAWN, simulation and the preprocessing of the
 * Universal Brain Model (UniversalBrainPreprocessor) at the root.
 */

#ifndef DSP_DSP_H
#define DSP_DSP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channel_interpolation.h"
#include "dsp_global.h"
#include "eeg_reference.h"
#include "peak_finder.h"
#include "projection_reconstruction.h"
#include "rank_one_update.h"
#include "raw_editing.h"
#include "raw_processing.h"
#include "recursive_covariance.h"
#include "simulate.h"
#include "sphara.h"
#include "surface_laplacian.h"
#include "trigger_edge.h"
#include "universal_brain_preprocessor.h"
#include "xdawn.h"

#include "artifacts/annotate_artifact.h"
#include "artifacts/artifact_detector.h"
#include "artifacts/bad_channel_detector.h"
#include "artifacts/bad_channels_lof.h"
#include "artifacts/bridged_electrodes.h"
#include "artifacts/eog_regression.h"
#include "artifacts/gradient_remover.h"
#include "artifacts/stim_artifact.h"

#include "filter/cosine_filter.h"
#include "filter/filter_chpi.h"
#include "filter/filter_design.h"
#include "filter/filter_kernel.h"
#include "filter/filter_kernel_file.h"
#include "filter/fir_design.h"
#include "filter/fir_filter.h"
#include "filter/fir_stream_filter.h"
#include "filter/iir_design.h"
#include "filter/iir_filter.h"
#include "filter/overlap_add_filter.h"
#include "filter/parks_mcclellan.h"
#include "filter/resample.h"
#include "filter/signal_transforms.h"

#include "ica/extended_infomax.h"
#include "ica/ica.h"
#include "ica/infomax.h"
#include "ica/picard_ica.h"

#include "sss/bad_channels_maxwell.h"
#include "sss/fine_calibration.h"
#include "sss/maxwell_filter.h"
#include "sss/movement_compensation.h"

#include "tfr/average_tfr.h"
#include "tfr/cross_spectral_density.h"
#include "tfr/dpss.h"
#include "tfr/spectrogram.h"
#include "tfr/spectrum.h"

#endif // DSP_DSP_H
