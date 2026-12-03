//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     parameter_binding.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Formula-driven binding that recomputes one MNA parameter from an expression whenever its triggers fire.
 *
 * @ref mne::ParameterBinding turns the otherwise static @ref mne::ParameterTree
 * into a reactive system. Each binding links a @c target_path
 * (typically @c nodeId/attrKey) to an @c expression that references
 * upstream results or other parameters through the @c ref("…")
 * helper — for example @c "clamp(ref('noise_est_01/snr') * 0.1,
 * @c 0.01, @c 1.0)" — so a downstream node's regularisation can be
 * derived live from an SNR estimate produced earlier in the graph.
 *
 * The @c trigger field selects when the formula is re-evaluated:
 * @c on_change fires whenever any path in @c dependencies updates,
 * @c periodic re-evaluates every @c period_ms (useful for streaming
 * pipelines), and @c manual leaves evaluation to explicit user
 * action. JSON/CBOR round-trip is symmetric so bindings survive
 * project save/load without loss of semantics.
 */

#ifndef MNA_PARAMETER_BINDING_H
#define MNA_PARAMETER_BINDING_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_global.h"

#include <mne/base/cbor.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Formula that recomputes one parameter of an @ref ParameterTree.
 *
 * @brief Dynamic parameter binding for the MNA parameter tree.
 *
 * @snippet ex_mna/main.cpp mna_param_tree_binding
 */
struct MNASHARED_EXPORT ParameterBinding
{
    std::string target_path; ///< Parameter to control: "nodeId/attrKey"
    std::string expression;  ///< Formula string, e.g. "clamp(ref('noise_est_01/snr') * 0.1, 0.01, 1.0)"
    std::string trigger;     ///< "on_change", "periodic", "manual"
    int period_ms = 0;       ///< Evaluation period when trigger == "periodic" (ignored otherwise)
    StringList dependencies; ///< Paths this binding reads from

    /** @return The binding as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   A binding as written by to_json(). @return The binding. */
    static ParameterBinding from_json(const JSONObject& json);

    /** @return The binding as a CBOR map. */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A binding as written by to_cbor(). @return The binding. */
    static ParameterBinding from_cbor(const CBORMap& cbor);
};

} // namespace mne

#endif // MNA_PARAMETER_BINDING_H
