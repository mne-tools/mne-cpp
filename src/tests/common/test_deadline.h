//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_deadline.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The deadline of a test's long waits, derived from its TIMEOUT (MNE_TEST_TIMEOUT, set by mne_add_test()).
 *
 * A wait that may take long on a slow runner (a replay to its end, a job of an application) ends at deadline(), nine
 * tenths of the test's TIMEOUT after the test started, rather than after a fixed time: a slow runner gets the time the
 * TIMEOUT gives, and the test still reports what it waited for before CTest ends it. A test with MNE_TEST_MAIN starts
 * the clock before its first function; another test calls started() at the beginning of main().
 */

#ifndef TESTS_COMMON_TEST_DEADLINE_H
#define TESTS_COMMON_TEST_DEADLINE_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * The time limit of the test: MNE_TEST_TIMEOUT, which mne_add_test() sets to the test's TIMEOUT.
 *
 * @return The time limit; 3600 s, the longest TIMEOUT, when the test runs without CTest.
 *
 * @since 3.0.0
 */
inline std::chrono::seconds time_limit()
{
    const char* variable = std::getenv("MNE_TEST_TIMEOUT"); // NOLINT(concurrency-mt-unsafe): read-only
    const std::string value = variable != nullptr ? variable : "";
    char* end = nullptr;
    const long seconds = std::strtol(value.c_str(), &end, 10);
    return std::chrono::seconds(!value.empty() && end != nullptr && *end == '\0' && seconds > 0 ? seconds : 3600);
}

//=============================================================================================================
/**
 * @return When the test started: the time of the first call.
 *
 * @since 3.0.0
 */
inline std::chrono::steady_clock::time_point started()
{
    static const std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now();
    return at;
}

//=============================================================================================================
/**
 * @return The deadline of a long wait: nine tenths of the test's time limit after it started.
 *
 * @since 3.0.0
 */
inline std::chrono::steady_clock::time_point deadline()
{
    return started() + time_limit() * 9 / 10;
}

//=============================================================================================================
/**
 * @return The time until deadline(); zero once it has passed.
 *
 * @since 3.0.0
 */
inline std::chrono::seconds time_left()
{
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(deadline() - std::chrono::steady_clock::now());
    return std::max(left, std::chrono::seconds(0));
}

} // namespace mne::test

#endif // TESTS_COMMON_TEST_DEADLINE_H
