//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August 2012
 * @brief    Access header of mne_io, the file formats of the data model, in a single include.
 *
 * mne_io holds the data model of mne_core at rest: it reads and writes it in file formats and datasets, as mne.io
 * does. io/fiff holds the Neuromag FIFF format: the tag stream and directory, and the measurement info, raw data,
 * evoked responses, covariances, coordinate transformations, digitization, events and annotations stored in it;
 * io/edf and io/brainvision read EDF/BDF and BrainVision recordings; io/bids reads and writes BIDS datasets
 * (paths, sidecars, channels, events, electrodes and coordinate systems), as MNE-BIDS does.
 */

#ifndef IO_IO_H
#define IO_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "io_global.h"
#include "raw_reader.h"

#include "bci2000/bci2000_reader.h"

#include "bids/bids_channel.h"
#include "bids/bids_const.h"
#include "bids/bids_coordinate_system.h"
#include "bids/bids_copyfiles.h"
#include "bids/bids_dataset.h"
#include "bids/bids_dataset_description.h"
#include "bids/bids_electrode.h"
#include "bids/bids_event.h"
#include "bids/bids_participants.h"
#include "bids/bids_path.h"
#include "bids/bids_raw_data.h"
#include "bids/bids_tsv_file.h"

#include "brainvision/brainvision_reader.h"

#include "dicom/dicom_file.h"

#include "edf/edf_reader.h"

#include "fiff/fiff_annotations_io.h"
#include "fiff/fiff_byte_swap.h"
#include "fiff/fiff_constants.h"
#include "fiff/fiff_cov_io.h"
#include "fiff/fiff_data_ref.h"
#include "fiff/fiff_dig_io.h"
#include "fiff/fiff_dir_entry.h"
#include "fiff/fiff_dir_node.h"
#include "fiff/fiff_events_io.h"
#include "fiff/fiff_evoked_io.h"
#include "fiff/fiff_explain.h"
#include "fiff/fiff_file.h"
#include "fiff/fiff_file_sharer.h"
#include "fiff/fiff_id.h"
#include "fiff/fiff_info_io.h"
#include "fiff/fiff_raw_dir.h"
#include "fiff/fiff_raw_io.h"
#include "fiff/fiff_sparse_matrix.h"
#include "fiff/fiff_stream.h"
#include "fiff/fiff_tag.h"
#include "fiff/fiff_time.h"
#include "fiff/fiff_trans_io.h"
#include "fiff/fiff_types.h"

#endif // IO_IO_H
