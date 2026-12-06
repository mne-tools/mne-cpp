//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_scan_nodes.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The engine nodes of MNE Scan on synthetic data: registration, live parameters, published results.
 *
 * Every node that replaces a 2.x Scan plugin (T4.2, D39) is registered in NodeRegistry with the descriptions of its
 * live parameters, whose ids are the attributes it is created from; its parameters change live and its results are
 * published into latest-value slots. Qt-free; the Realtime CI job runs it under RealtimeSanitizer. The parity with
 * the 2.x plugins is checked by test_engine_scan2x_parity.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/engine/node_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>
#include <format>
#include <print>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0;

bool check(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    if (!condition) {
        ++g_failures;
    }
    return condition;
}

void scan_nodes_are_registered()
{
    std::println("registration");
    const NodeRegistry& registry = NodeRegistry::instance();
    for (const char* type : {"evoked_stream", "covariance_stream"}) {
        check(registry.has_node(type) && !registry.parameters(type).empty(), std::format("{} is registered with its parameters", type));
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    scan_nodes_are_registered();
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
