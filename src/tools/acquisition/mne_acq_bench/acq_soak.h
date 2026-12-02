//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_soak.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Soak runs of mne_acq_bench: sources opened by URI at their nominal rate, checked sample by sample.
 *
 * Each run opens synthetic://, fiff:// (a looped replay of a raw FIFF file) or lsl:// (fed by an in-process
 * outlet of the in-tree LSL over loopback, whose payload is the sample index) at its nominal rate with real-time
 * pacing, reads it through a lossless reader and checks: sample indices are contiguous except where the reader
 * reports lost samples; every missing sample is reported (unreported loss 0); delivered plus lost samples equal
 * the committed ones; and the data are right (synthetic: equal to an unpaced session of the same seed; fiff:
 * equal to the file; lsl: the payload index). A gap run also drops a known number of samples on purpose: the
 * checked reader stalls while the producer is let run exactly one ring plus the gap ahead of it (held by a
 * gating reader that moves with the checked reader, or for lsl:// by its outlet), and the run checks that exactly
 * these samples are reported, as one discontinuity. Gap runs do not check the rate, which the hold delays.
 */

#ifndef MNE_ACQ_BENCH_ACQ_SOAK_H
#define MNE_ACQ_BENCH_ACQ_SOAK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace acqbench
{

//=============================================================================================================
/**
 * What the soak runs and for how long.
 *
 * @since 3.0.0
 */
struct SoakSettings
{
    std::vector<std::string> sources; /**< "synthetic", "fiff" and "lsl", in the order to run them. */
    double seconds = 10.0;            /**< Duration of each run. */
    std::uint64_t gap = 0;            /**< Samples to drop on purpose in each run (gap runs); 0 = none. */
    double minRate = 0.98;            /**< Soak runs: least committed samples per second, as a fraction of the nominal rate; 0 = not checked. */
    std::string fiffPath;             /**< Raw FIFF file of the fiff:// runs, replayed in a loop. */
};

//=============================================================================================================
/**
 * The counts of one soak run and what it violated.
 *
 * @since 3.0.0
 */
struct SoakResult
{
    std::string source;                  /**< "synthetic", "fiff" or "lsl". */
    std::string uri;                     /**< URI the run opened. */
    bool gapRun = false;                 /**< Whether samples were dropped on purpose. */
    std::size_t channels = 0;            /**< Channels of the stream. */
    double nominalRate = 0.0;            /**< Nominal samples per second and channel. */
    double rate = 0.0;                   /**< Committed samples per second and channel, over the run. */
    double seconds = 0.0;                /**< Duration of the run. */
    std::uint64_t committed = 0;         /**< Samples the source committed. */
    std::uint64_t samples = 0;           /**< Samples the reader delivered. */
    std::uint64_t blocks = 0;            /**< Views the reader acquired. */
    std::uint64_t lost = 0;              /**< Samples missing from the delivered sequence (lsl: from the payload index). */
    std::uint64_t reported = 0;          /**< Samples the reader reported as lost. */
    std::uint64_t upstream = 0;          /**< lsl: samples pushed to the outlet that never became stream samples (lsl:// does not report them). */
    std::uint64_t gaps = 0;              /**< Discontinuities: views whose first sample index skipped samples. */
    std::uint64_t skippedByIndex = 0;    /**< Samples skipped by the sample index at the discontinuities. */
    std::uint64_t requestedGap = 0;      /**< Samples the gap run was asked to drop. */
    std::uint64_t injected = 0;          /**< Samples the gap run dropped, as the held producer overwrote them (synthetic, fiff: the request in whole blocks). */
    std::uint64_t mismatched = 0;        /**< Delivered samples whose data differ from the reference. */
    std::uint64_t overruns = 0;          /**< Views overwritten while they were held. */
    std::vector<std::string> violations; /**< Every failed check, empty if the run passed. */

    /** @return Samples missing from the sequence that the reader did not report (negative: over-reported). */
    [[nodiscard]] std::int64_t unreported() const noexcept
    {
        return static_cast<std::int64_t>(lost) - static_cast<std::int64_t>(reported);
    }
};

//=============================================================================================================
/**
 * @param[in] source   "synthetic", "fiff" or "lsl".
 *
 * @return Empty if this build can soak @p source, else why not.
 *
 * @since 3.0.0
 */
std::string soakUnavailable(std::string_view source);

//=============================================================================================================
/**
 * Runs every source of @p settings once, one after the other.
 *
 * @param[in] settings   Sources, duration, gap and FIFF file.
 *
 * @return One result per source, in the order of SoakSettings::sources.
 *
 * @since 3.0.0
 */
std::vector<SoakResult> runSoak(const SoakSettings& settings);

//=============================================================================================================
/**
 * @param[in] result   A soak run.
 *
 * @return The run as a JSON object (source, uri, samples, blocks, lost, reported, unreported, gaps, ...).
 *
 * @since 3.0.0
 */
mne::JSONObject soakJson(const SoakResult& result);

} // namespace acqbench

#endif // MNE_ACQ_BENCH_ACQ_SOAK_H
