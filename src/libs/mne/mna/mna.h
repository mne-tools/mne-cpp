//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mna.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_mna, MNA project documents, in a single include.
 *
 * mne_mna describes a project in the .mna format: projects, subjects, sessions and recordings, the files they
 * reference, and the processing graphs with their nodes, ports, parameters and scripts. mne_engine executes them.
 */

#ifndef MNA_MNA_H
#define MNA_MNA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_codec.h"
#include "mna_file.h"
#include "mna_file_ref.h"
#include "mna_global.h"
#include "mna_graph.h"
#include "mna_node.h"
#include "mna_param_binding.h"
#include "mna_param_tree.h"
#include "mna_port.h"
#include "mna_project.h"
#include "mna_recording.h"
#include "mna_script.h"
#include "mna_session.h"
#include "mna_subject.h"
#include "mna_types.h"
#include "mna_verification.h"

#endif // MNA_MNA_H
