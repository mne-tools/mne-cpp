//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_mri, MRI volumes and voxel geometry, in a single include.
 *
 * mne_mri reads MRI volumes (MGH, NIfTI, FreeSurfer COR) into an MriVolume with its voxel geometry, slices them and
 * writes COR sets to FIFF.
 */

#ifndef MRI_MRI_H
#define MRI_MRI_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "cor_fiff_writer.h"
#include "freesurfer_cor_reader.h"
#include "kspace_reconstruction.h"
#include "mgh_reader.h"
#include "mri_deface.h"
#include "mri_global.h"
#include "mri_slicer.h"
#include "mri_types.h"
#include "mri_volume.h"
#include "nifti_reader.h"

#endif // MRI_MRI_H
