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

#include "engine_setup.h"
#include "mna_file.h"
#include "mna_global.h"
#include "mna_types.h"
#include "parameter_binding.h"
#include "parameter_tree.h"
#include "pipeline_graph.h"
#include "pipeline_node.h"
#include "pipeline_port.h"
#include "pipeline_script.h"
#include "project.h"
#include "project_file_ref.h"
#include "project_verification.h"
#include "recording.h"
#include "session.h"
#include "subject.h"

#endif // MNA_MNA_H
